// SPDX-License-Identifier: GPL-2.0-only
/*
 * The PCI bus: settings registers, capabilities, reset, and finding other cards.
 * NT set every card up before we come in, so addresses and interrupts are its business. We only look.
 */
#include <linux/pci.h>
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/slab.h>
#include <linux/io.h>
#include <graft/host.h>

/* The registers a reset wipes, besides the first 64 bytes */
static const u8 kept[] = { PCI_EXP_DEVCTL, PCI_EXP_LNKCTL, PCI_EXP_RTCTL, PCI_EXP_DEVCTL2, PCI_EXP_LNKCTL2 };
struct pci_saved_state { u32 head[16]; u16 exp[ARRAY_SIZE(kept)]; };

/* Every card and bridge there is, found once. NT's own drivers run most of them; Linux code may read their settings. */
struct card { struct pci_dev p; struct list_head all; struct pci_saved_state saved; void *rom; /* a BIOS copied for it */ };
static LIST_HEAD(cards);
static LIST_HEAD(buses);
static DEFINE_MUTEX(cards_lock);
#define CARD(d) container_of(d, struct card, p)

/* ---- Settings registers ---- */

static int cfg(const struct pci_dev *d, int at, void *v, int size, int write)
{
	if (at < 0 || at & (size - 1) || at + size > PCI_CFG_SPACE_EXP_SIZE) return PCIBIOS_BAD_REGISTER_NUMBER;
	return host_pci_space(d->bus->number, d->devfn, at, v, size, write) == size ? PCIBIOS_SUCCESSFUL : PCIBIOS_DEVICE_NOT_FOUND;
}
#define REGISTER(name, type) \
	int pci_read_config_##name(const struct pci_dev *d, int at, type *v) { int r = cfg(d, at, v, sizeof(*v), 0); if (r) *v = ~0; return r; } \
	int pci_write_config_##name(const struct pci_dev *d, int at, type v) { return cfg(d, at, &v, sizeof(v), 1); }
REGISTER(byte, u8) REGISTER(word, u16) REGISTER(dword, u32)

u8 pci_find_capability(struct pci_dev *d, int cap)
{
	u16 status;
	u8 at, id;
	int n = 48;

	pci_read_config_word(d, PCI_STATUS, &status);
	if (status == 0xffff || !(status & PCI_STATUS_CAP_LIST)) return 0;
	for (pci_read_config_byte(d, PCI_CAPABILITY_LIST, &at); at >= 0x40 && n--; pci_read_config_byte(d, at + PCI_CAP_LIST_NEXT, &at)) {
		at &= ~3;
		pci_read_config_byte(d, at + PCI_CAP_LIST_ID, &id);
		if (id == cap) return at;
		if (id == 0xff) break;
	}
	return 0;
}
u8 pci_find_next_capability(struct pci_dev *d, u8 at, int cap)
{
	int left = 48; /* a broken list may go in circles */
	u8 id;
	while (left--) {
		pci_read_config_byte(d, at + PCI_CAP_LIST_NEXT, &at);
		at &= ~3;
		if (at < 0x40) break;
		pci_read_config_byte(d, at, &id);
		if (id == 0xff) break;
		if (id == cap) return at;
	}
	return 0;
}
/* Beyond the first 256 bytes. An NT without memory-mapped settings can't reach them: then there simply are none. */
u16 pci_find_ext_capability(struct pci_dev *d, int cap)
{
	int at = PCI_CFG_SPACE_SIZE, n = (PCI_CFG_SPACE_EXP_SIZE - PCI_CFG_SPACE_SIZE) / 8;
	u32 head;

	for (; at >= PCI_CFG_SPACE_SIZE && n--; at = PCI_EXT_CAP_NEXT(head)) {
		if (pci_read_config_dword(d, at, &head) || !head || head == ~0u) return 0;
		if (PCI_EXT_CAP_ID(head) == cap) return at;
	}
	return 0;
}
int pcie_capability_read_word(struct pci_dev *d, int at, u16 *v)
{
	*v = 0;
	return d->pcie_cap ? pci_read_config_word(d, d->pcie_cap + at, v) : 0;
}
int pcie_capability_read_dword(struct pci_dev *d, int at, u32 *v)
{
	*v = 0;
	return d->pcie_cap ? pci_read_config_dword(d, d->pcie_cap + at, v) : 0;
}
int pcie_capability_write_word(struct pci_dev *d, int at, u16 v) { return d->pcie_cap ? pci_write_config_word(d, d->pcie_cap + at, v) : 0; }
int pcie_capability_clear_and_set_word_unlocked(struct pci_dev *d, int at, u16 clear, u16 set)
{
	u16 v;
	int r = pcie_capability_read_word(d, at, &v);
	return r ? r : pcie_capability_write_word(d, at, (v & ~clear) | set);
}
int pcie_capability_clear_and_set_word_locked(struct pci_dev *d, int at, u16 clear, u16 set)
{
	unsigned long f;
	int r;
	spin_lock_irqsave(&d->pcie_cap_lock, f);
	r = pcie_capability_clear_and_set_word_unlocked(d, at, clear, set);
	spin_unlock_irqrestore(&d->pcie_cap_lock, f);
	return r;
}

/* ---- Who is there ---- */

void graft_pci_setup(struct pci_dev *d)
{
	u16 flags;
	spin_lock_init(&d->pcie_cap_lock);
	raw_spin_lock_init(&d->msi_lock);
	pci_read_config_byte(d, PCI_HEADER_TYPE, &d->hdr_type);
	d->multifunction = !!(d->hdr_type & 0x80);
	d->hdr_type &= 0x7f;
	d->pcie_cap = pci_find_capability(d, PCI_CAP_ID_EXP);
	if (d->pcie_cap) { pci_read_config_word(d, d->pcie_cap + PCI_EXP_FLAGS, &flags); d->pcie_flags_reg = flags; }
	d->msi_cap = pci_find_capability(d, PCI_CAP_ID_MSI);
	d->msix_cap = pci_find_capability(d, PCI_CAP_ID_MSIX);
	d->pm_cap = pci_find_capability(d, PCI_CAP_ID_PM);
	d->rom_base_reg = d->hdr_type == PCI_HEADER_TYPE_BRIDGE ? PCI_ROM_ADDRESS1 : PCI_ROM_ADDRESS;
}

static void card_release(struct device *dev)
{
	struct card *c = CARD(to_pci_dev(dev));
	if (c->rom) host_acpi_rom_free(c->rom);
	kfree(c);
}
void graft_rom_owner(struct pci_dev *d, void *rom) { CARD(d)->rom = rom; }
bool graft_rom_ours(u64 at, u64 size)
{
	struct card *c;
	list_for_each_entry(c, &cards, all)
		if (c->rom && at >= c->p.rom && at + size <= c->p.rom + c->p.romlen) return true;
	return false;
}
struct pci_dev *graft_pci_new(struct pci_bus *b, unsigned int devfn)
{
	struct card *c = kzalloc(sizeof(*c), GFP_KERNEL);
	if (!c) return NULL;
	c->p.bus = b;
	c->p.devfn = devfn;
	c->p.dma_mask = c->p.dev.coherent_dma_mask = DMA_BIT_MASK(32);
	c->p.current_state = PCI_D0;
	c->p.error_state = pci_channel_io_normal;
	device_initialize(&c->p.dev);
	c->p.dev.bus = &pci_bus_type;
	c->p.dev.release = card_release;
	c->p.dev.dma_mask = &c->p.dma_mask;
	c->p.dev.dma_parms = &c->p.dma_parms;
	c->p.dma_parms.max_segment_size = SZ_64K;
	c->p.dma_parms.segment_boundary_mask = U32_MAX;
	dev_set_name(&c->p.dev, "0000:%02x:%02x.%d", b->number, PCI_SLOT(devfn), PCI_FUNC(devfn));
	return &c->p;
}

static struct pci_bus *bus_find(int nr)
{
	struct pci_bus *b;
	list_for_each_entry(b, &buses, node) if (b->number == nr) return b;
	return NULL;
}
static struct pci_sysdata only_domain = { .node = NUMA_NO_NODE }; /* one tree of buses, as in every ordinary PC */
static void bus_look(int nr, struct pci_dev *bridge)
{
	struct pci_bus *b;
	int devfn;

	if (bus_find(nr) || !(b = kzalloc(sizeof(*b), GFP_KERNEL))) return;
	b->number = nr;
	b->sysdata = &only_domain;
	b->self = bridge;
	b->parent = bridge ? bridge->bus : NULL;
	INIT_LIST_HEAD(&b->devices);
	list_add_tail(&b->node, &buses);
	for (devfn = 0; devfn < 256; devfn++) {
		struct pci_dev probe = { .bus = b, .devfn = devfn }, *d;
		u32 id, class, sub;
		u8 type, below;
		if (pci_read_config_dword(&probe, PCI_VENDOR_ID, &id) || (u16)id == 0xffff || !id) {
			if (!(devfn & 7)) devfn |= 7;
			continue;
		}
		if (!(d = graft_pci_new(b, devfn))) return;
		d->vendor = id;
		d->device = id >> 16;
		pci_read_config_dword(d, PCI_CLASS_REVISION, &class);
		d->class = class >> 8;
		d->revision = class;
		pci_read_config_byte(d, PCI_HEADER_TYPE, &type);
		graft_pci_setup(d);
		if (d->hdr_type == PCI_HEADER_TYPE_NORMAL) {
			pci_read_config_dword(d, PCI_SUBSYSTEM_VENDOR_ID, &sub);
			d->subsystem_vendor = sub;
			d->subsystem_device = sub >> 16;
		}
		list_add_tail(&d->bus_list, &b->devices);
		list_add_tail(&CARD(d)->all, &cards);
		if (d->hdr_type == PCI_HEADER_TYPE_BRIDGE) {
			pci_read_config_byte(d, PCI_SECONDARY_BUS, &below);
			if (below > nr) bus_look(below, d);
		}
		if (!(devfn & 7) && !(type & 0x80)) devfn |= 7;
	}
}
static void look(void)
{
	mutex_lock(&cards_lock);
	if (list_empty(&buses)) bus_look(0, NULL);
	mutex_unlock(&cards_lock);
}
struct pci_bus *graft_pci_bus(int nr) { look(); if (!bus_find(nr)) { mutex_lock(&cards_lock); bus_look(nr, NULL); mutex_unlock(&cards_lock); } return bus_find(nr); }
struct pci_dev *graft_pci_find(int bus, unsigned int devfn)
{
	struct card *c;
	graft_pci_bus(bus);
	list_for_each_entry(c, &cards, all) if (c->p.bus->number == bus && c->p.devfn == devfn) return pci_dev_get(&c->p);
	return NULL;
}
void graft_pci_forget(void)
{
	struct card *c, *n;
	struct pci_bus *b, *m;
	list_for_each_entry_safe(c, n, &cards, all) { list_del(&c->all); put_device(&c->p.dev); }
	list_for_each_entry_safe(b, m, &buses, node) { list_del(&b->node); kfree(b); }
}

struct pci_dev *pci_dev_get(struct pci_dev *d) { if (d) get_device(&d->dev); return d; }
void pci_dev_put(struct pci_dev *d) { if (d) put_device(&d->dev); }
struct pci_dev *pci_get_domain_bus_and_slot(int domain, unsigned int bus, unsigned int devfn) { return domain ? NULL : graft_pci_find(bus, devfn); }
static struct pci_dev *next_card(struct pci_dev *from, unsigned int class, unsigned int mask)
{
	struct card *c = from ? CARD(from) : NULL;
	struct pci_dev *found = NULL;
	look();
	c = list_prepare_entry(c, &cards, all);
	list_for_each_entry_continue(c, &cards, all) if (!((c->p.class ^ class) & mask)) { found = pci_dev_get(&c->p); break; }
	pci_dev_put(from);
	return found;
}
struct pci_dev *pci_get_device(unsigned int vendor, unsigned int device, struct pci_dev *from)
{
	do from = next_card(from, 0, 0);
	while (from && ((vendor != PCI_ANY_ID && from->vendor != vendor) || (device != PCI_ANY_ID && from->device != device)));
	return from;
}
struct pci_dev *pci_get_class(unsigned int class, struct pci_dev *from) { return next_card(from, class, 0xffffff); }
struct pci_dev *pci_get_base_class(unsigned int class, struct pci_dev *from) { return next_card(from, class << 16, 0xff0000); }
bool pci_device_is_present(struct pci_dev *d) { u16 v; pci_read_config_word(d, PCI_VENDOR_ID, &v); return v != 0xffff && v; }

/* NT handed out the addresses and won't move them now, so nobody needs to know a bridge's windows */
struct resource *pci_bus_resource_n(const struct pci_bus *b, int n) { return NULL; }
int pci_rebar_bytes_to_size(u64 bytes) { return max(ilog2(roundup_pow_of_two(max(bytes, 1ULL << 20))) - 20, 0); }
int pci_rebar_get_max_size(struct pci_dev *d, int bar) { return -ENOTSUPP; }
int pci_resize_resource(struct pci_dev *d, int bar, int size, int exclude) { return -ENOTSUPP; }
int pci_wake_from_d3(struct pci_dev *d, bool on) { return 0; } /* NT decides who may wake the computer */

void __iomem *pci_ioremap_bar(struct pci_dev *d, int bar)
{
	return pci_resource_flags(d, bar) & IORESOURCE_MEM ? ioremap(pci_resource_start(d, bar), pci_resource_len(d, bar)) : NULL;
}
void __iomem *pci_iomap_range(struct pci_dev *d, int bar, unsigned long from, unsigned long most)
{
	resource_size_t n = pci_resource_len(d, bar);
	if (n <= from || !(pci_resource_flags(d, bar) & IORESOURCE_MEM)) return NULL;
	n -= from;
	return ioremap(pci_resource_start(d, bar) + from, most && n > most ? most : n);
}

/* ---- Switches ---- */

static void master(struct pci_dev *d, bool on)
{
	u16 old, cmd;
	pci_read_config_word(d, PCI_COMMAND, &old);
	cmd = on ? old | PCI_COMMAND_MASTER : old & ~PCI_COMMAND_MASTER;
	if (cmd != old) pci_write_config_word(d, PCI_COMMAND, cmd);
	d->is_busmaster = on;
}
void pci_set_master(struct pci_dev *d) { master(d, true); }
void pci_clear_master(struct pci_dev *d) { master(d, false); }

int pci_wait_for_pending_transaction(struct pci_dev *d)
{
	u16 v;
	int i;
	for (i = 0; i < 5; i++) {
		if (i) msleep(100 << (i - 1));
		pcie_capability_read_word(d, PCI_EXP_DEVSTA, &v);
		if (!(v & PCI_EXP_DEVSTA_TRPND)) return 1;
	}
	return 0;
}

static void save(struct pci_dev *d, struct pci_saved_state *s)
{
	int i;
	for (i = 0; i < 16; i++) pci_read_config_dword(d, i * 4, &s->head[i]);
	for (i = 0; i < ARRAY_SIZE(kept); i++) pcie_capability_read_word(d, kept[i], &s->exp[i]);
}
int pci_save_state(struct pci_dev *d) { save(d, &CARD(d)->saved); d->state_saved = true; return 0; }
void pci_restore_state(struct pci_dev *d)
{
	struct pci_saved_state *s = &CARD(d)->saved;
	int i;
	if (!d->state_saved) return;
	for (i = 0; i < ARRAY_SIZE(kept); i++) pcie_capability_write_word(d, kept[i], s->exp[i]);
	/* Backwards, so that the card is only switched on once its addresses are back */
	for (i = 15; i >= 0; i--) {
		u32 now;
		pci_read_config_dword(d, i * 4, &now);
		if (now != s->head[i]) pci_write_config_dword(d, i * 4, s->head[i]);
	}
	d->state_saved = false;
}
struct pci_saved_state *pci_store_saved_state(struct pci_dev *d) { return d->state_saved ? kmemdup(&CARD(d)->saved, sizeof(struct pci_saved_state), GFP_KERNEL) : NULL; }
int pci_load_saved_state(struct pci_dev *d, struct pci_saved_state *s)
{
	d->state_saved = false;
	if (!s) return 0;
	CARD(d)->saved = *s;
	d->state_saved = true;
	return 0;
}
int pci_load_and_free_saved_state(struct pci_dev *d, struct pci_saved_state **s) { int r = pci_load_saved_state(d, *s); kfree(*s); *s = NULL; return r; }

int pci_reset_function(struct pci_dev *d)
{
	u32 cap;
	int ms;
	pcie_capability_read_dword(d, PCI_EXP_DEVCAP, &cap);
	if (!(cap & PCI_EXP_DEVCAP_FLR)) return -ENOTTY;
	pci_save_state(d);
	pci_write_config_word(d, PCI_COMMAND, PCI_COMMAND_INTX_DISABLE);
	if (!pci_wait_for_pending_transaction(d)) dev_err(&d->dev, "still busy, resetting anyway\n");
	pcie_capability_set_word(d, PCI_EXP_DEVCTL, PCI_EXP_DEVCTL_BCR_FLR);
	for (ms = 100; ms < 60000; ms *= 2) {
		msleep(ms);
		if (pci_device_is_present(d)) { pci_restore_state(d); return 0; }
	}
	return -ENOTTY;
}

/* Lets a card change the processor's memory in one step, if every bridge on the way passes that on */
int pci_enable_atomic_ops_to_root(struct pci_dev *d, u32 want)
{
	struct pci_dev *b;
	u32 cap, ctl;
	if (!pci_is_pcie(d) || !d->bus->self) return -EINVAL;
	for (b = d->bus->self; b; b = b->bus->self) {
		pcie_capability_read_dword(b, PCI_EXP_DEVCAP2, &cap);
		if (pci_pcie_type(b) == PCI_EXP_TYPE_ROOT_PORT) {
			if ((cap & want) != want) return -EINVAL;
		} else {
			if (!(cap & PCI_EXP_DEVCAP2_ATOMIC_ROUTE)) return -EINVAL;
			if (pci_pcie_type(b) == PCI_EXP_TYPE_UPSTREAM) {
				pcie_capability_read_dword(b, PCI_EXP_DEVCTL2, &ctl);
				if (ctl & PCI_EXP_DEVCTL2_ATOMIC_EGRESS_BLOCK) return -EINVAL;
			}
		}
	}
	pcie_capability_set_word(d, PCI_EXP_DEVCTL2, PCI_EXP_DEVCTL2_ATOMIC_REQ);
	return 0;
}

/* ---- How fast ---- */

static const u32 mbps[] = { 0, 2000, 4000, 7877, 15754, 31508, 60500 }; /* one lane, without the packing */
int pcie_get_mps(struct pci_dev *d) { u16 v; pcie_capability_read_word(d, PCI_EXP_DEVCTL, &v); return 128 << FIELD_GET(PCI_EXP_DEVCTL_PAYLOAD, v); }
static int top_speed(struct pci_dev *d)
{
	u32 v;
	pcie_capability_read_dword(d, PCI_EXP_LNKCAP2, &v);
	v = (v & 0x7e) >> 1;
	if (v) return fls(v);
	pcie_capability_read_dword(d, PCI_EXP_LNKCAP, &v);
	return v & PCI_EXP_LNKCAP_SLS;
}
static enum pci_bus_speed speed_name(int s) { return s >= 1 && s <= 6 ? PCIE_SPEED_2_5GT + s - 1 : PCI_SPEED_UNKNOWN; }
enum pci_bus_speed pcie_get_speed_cap(struct pci_dev *d) { return speed_name(top_speed(d)); }
enum pcie_link_width pcie_get_width_cap(struct pci_dev *d)
{
	u32 v;
	pcie_capability_read_dword(d, PCI_EXP_LNKCAP, &v);
	return v ? FIELD_GET(PCI_EXP_LNKCAP_MLW, v) : PCIE_LNK_WIDTH_UNKNOWN;
}
u32 pcie_bandwidth_available(struct pci_dev *d, struct pci_dev **slowest, enum pci_bus_speed *speed, enum pcie_link_width *width)
{
	u32 best = 0;
	if (speed) *speed = PCI_SPEED_UNKNOWN;
	if (width) *width = PCIE_LNK_WIDTH_UNKNOWN;
	for (; d; d = pci_upstream_bridge(d)) {
		u16 sta;
		int s, w;
		pcie_capability_read_word(d, PCI_EXP_LNKSTA, &sta);
		s = min_t(int, sta & PCI_EXP_LNKSTA_CLS, ARRAY_SIZE(mbps) - 1);
		w = FIELD_GET(PCI_EXP_LNKSTA_NLW, sta);
		if (!s || !w || (best && mbps[s] * w > best)) continue;
		best = mbps[s] * w;
		if (slowest) *slowest = d;
		if (speed) *speed = speed_name(s);
		if (width) *width = w;
	}
	return best;
}

/* ---- The card's own start-up program ---- */

void __iomem *pci_map_rom(struct pci_dev *d, size_t *size)
{
	u32 was, mask;
	void __iomem *p;

	pci_read_config_dword(d, d->rom_base_reg, &was);
	pci_write_config_dword(d, d->rom_base_reg, PCI_ROM_ADDRESS_MASK);
	pci_read_config_dword(d, d->rom_base_reg, &mask);
	pci_write_config_dword(d, d->rom_base_reg, was);
	mask &= PCI_ROM_ADDRESS_MASK;
	if (!mask || !(was & PCI_ROM_ADDRESS_MASK)) return NULL; /* no chip, or nobody gave it an address */
	*size = ~mask + 1;
	pci_write_config_dword(d, d->rom_base_reg, was | PCI_ROM_ADDRESS_ENABLE);
	p = ioremap(was & PCI_ROM_ADDRESS_MASK, *size);
	if (!p || readw(p) != 0xaa55) {
		if (p) pci_unmap_rom(d, p); else pci_write_config_dword(d, d->rom_base_reg, was);
		return NULL;
	}
	return p;
}
void pci_unmap_rom(struct pci_dev *d, void __iomem *p)
{
	u32 v;
	iounmap(p);
	pci_read_config_dword(d, d->rom_base_reg, &v);
	pci_write_config_dword(d, d->rom_base_reg, v & ~PCI_ROM_ADDRESS_ENABLE);
}
int pci_enable_rom(struct pci_dev *d)
{
	u32 v;
	pci_read_config_dword(d, d->rom_base_reg, &v);
	if (!(v & PCI_ROM_ADDRESS_MASK)) return -1; /* nobody gave it an address */
	pci_write_config_dword(d, d->rom_base_reg, v | PCI_ROM_ADDRESS_ENABLE);
	return 0;
}
void pci_disable_rom(struct pci_dev *d)
{
	u32 v;
	pci_read_config_dword(d, d->rom_base_reg, &v);
	pci_write_config_dword(d, d->rom_base_reg, v & ~PCI_ROM_ADDRESS_ENABLE);
}

/* Puts the card itself to sleep or wakes it. The PC's own switches (ACPI) stay untouched */
int pci_set_power_state(struct pci_dev *d, pci_power_t want)
{
	u16 v;
	if (want > PCI_D3hot) want = PCI_D3hot;
	if (!d->pm_cap || want < PCI_D0) return want == PCI_D0 ? 0 : -EIO;
	pci_read_config_word(d, d->pm_cap + PCI_PM_CTRL, &v);
	if (PCI_POSSIBLE_ERROR(v)) return -EIO;
	if ((v & PCI_PM_CTRL_STATE_MASK) == want) { d->current_state = want; return 0; }
	pci_write_config_word(d, d->pm_cap + PCI_PM_CTRL, (v & ~PCI_PM_CTRL_STATE_MASK) | want);
	msleep(10);
	pci_read_config_word(d, d->pm_cap + PCI_PM_CTRL, &v);
	d->current_state = v & PCI_PM_CTRL_STATE_MASK;
	return d->current_state == want ? 0 : -EIO;
}

/* ---- Smaller questions, mostly from network cards ---- */

int pci_enable_device_mem(struct pci_dev *d) { return pci_enable_device(d); }
int pci_request_selected_regions_exclusive(struct pci_dev *d, int bars, const char *name) { return pci_request_selected_regions(d, bars, name); }
int pci_request_regions(struct pci_dev *d, const char *name) { return 0; }
int pci_select_bars(struct pci_dev *d, unsigned long flags)
{
	int i, bars = 0;
	for (i = 0; i < PCI_NUM_RESOURCES; i++) if (pci_resource_flags(d, i) & flags) bars |= 1 << i;
	return bars;
}
void __iomem *pci_iomap(struct pci_dev *d, int bar, unsigned long most) { return pci_iomap_range(d, bar, 0, most); }
static void unmap(void *p) { iounmap((void __iomem *)p); }
void __iomem *pcim_iomap_region(struct pci_dev *d, int bar, const char *name)
{
	void __iomem *p = pci_ioremap_bar(d, bar);
	int err;
	if (!p) return IOMEM_ERR_PTR(-ENOMEM);
	err = devm_add_action_or_reset(&d->dev, unmap, (void __force *)p);
	return err ? IOMEM_ERR_PTR(err) : p;
}
int pcim_set_mwi(struct pci_dev *d)
{
	u16 v;
	pci_read_config_word(d, PCI_COMMAND, &v);
	if (!(v & PCI_COMMAND_INVALIDATE)) pci_write_config_word(d, PCI_COMMAND, v | PCI_COMMAND_INVALIDATE);
	return 0;
}
int pci_bus_read_config_word(struct pci_bus *b, unsigned int devfn, int at, u16 *v) { struct pci_dev d = { .bus = b, .devfn = devfn }; return pci_read_config_word(&d, at, v); }
int pci_bus_write_config_word(struct pci_bus *b, unsigned int devfn, int at, u16 v) { struct pci_dev d = { .bus = b, .devfn = devfn }; return pci_write_config_word(&d, at, v); }
u8 pci_bus_find_capability(struct pci_bus *b, unsigned int devfn, int cap) { struct pci_dev d = { .bus = b, .devfn = devfn }; return pci_find_capability(&d, cap); }
int pcie_set_readrq(struct pci_dev *d, int rq)
{
	if (rq < 128 || rq > 4096 || !is_power_of_2(rq)) return -EINVAL;
	return pcibios_err_to_errno(pcie_capability_clear_and_set_word(d, PCI_EXP_DEVCTL, PCI_EXP_DEVCTL_READRQ, FIELD_PREP(PCI_EXP_DEVCTL_READRQ, ffs(rq) - 8)));
}
int pci_status_get_and_clear_errors(struct pci_dev *d)
{
	u16 v;
	if (pci_read_config_word(d, PCI_STATUS, &v)) return -EIO;
	v &= PCI_STATUS_ERROR_BITS;
	if (v) pci_write_config_word(d, PCI_STATUS, v);
	return v;
}
int pci_reset_bus(struct pci_dev *d) { return -ENOTTY; } /* others may sit on the same bus, and NT runs those */
void pcie_print_link_status(struct pci_dev *d) { }
/* Sleeping and waking the computer is NT's business */
bool pci_dev_run_wake(struct pci_dev *d) { return false; }
int pci_enable_wake(struct pci_dev *d, pci_power_t s, bool on) { return on ? -EINVAL : 0; }
int pci_prepare_to_sleep(struct pci_dev *d) { return pci_set_power_state(d, PCI_D3hot); }
