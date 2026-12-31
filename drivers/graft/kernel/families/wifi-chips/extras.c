// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     Words that the drivers for Intel's, MediaTek's, Realtek's, Atheros' and Qualcomm's Wi-Fi chips ask for
 */
#include <linux/pci.h>
#include <linux/irq.h>
#include <linux/msi.h>
#include <linux/hwmon.h>
#include <linux/netdevice.h>
#include <linux/dma-mapping.h>
#include <linux/workqueue.h>
#include <linux/debugfs.h>
#include <net/ip.h>
#include <graft/host.h>

/* These drivers load the chip's firmware after their start and make the network card only then. NT waits that long, at most */
const int graft_net_patience = 15000;

/* ---- Processors ---- */

unsigned int __num_possible_cpus = 1;
#define ONE(x) [(x) + 1][0] = 1UL << (x)
#define FOUR(x) ONE(x), ONE((x) + 1), ONE((x) + 2), ONE((x) + 3)
#define SIXTEEN(x) FOUR(x), FOUR((x) + 4), FOUR((x) + 8), FOUR((x) + 12)
const unsigned long cpu_bit_bitmap[BITS_PER_LONG + 1][BITS_TO_LONGS(NR_CPUS)] = { SIXTEEN(0), SIXTEEN(16), SIXTEEN(32), SIXTEEN(48) };

/* Work for a "soft interrupt". Our threads may do it too: Linux only wants it done soon */
struct workqueue_struct *system_bh_wq;
static int __init chips_start(void)
{
	__num_possible_cpus = min(host_cpu_count(), NR_CPUS);
	system_bh_wq = system_highpri_wq;
	return 0;
}
core_initcall(chips_start);

/* ---- Interrupts ---- */

int irq_can_set_affinity(unsigned int irq) { return 0; } /* NT chooses the processor */
void irq_modify_status(unsigned int irq, unsigned long clear, unsigned long set) { } /* how to mute a line: ours is muted at the card */

/* Qualcomm's chips send the message themselves, so their driver wants to know what NT wrote into the card */
struct irq_data *irq_get_irq_data(unsigned int irq)
{
	static struct { struct irq_data data; struct irq_common_data common; struct msi_desc desc; } told[4];
	static DEFINE_SPINLOCK(lock);
	struct pci_dev *d = NULL;
	int i;
	while ((d = pci_get_device(PCI_ANY_ID, PCI_ANY_ID, d))) if (d->irq == irq && d->msi_enabled) break;
	if (!d) return NULL;
	for (i = 0; i < ARRAY_SIZE(told); i++) {
		struct msi_desc *m = &told[i].desc;
		u16 flags, v;
		spin_lock_bh(&lock);
		if (told[i].data.irq && told[i].data.irq != irq) { spin_unlock_bh(&lock); continue; }
		pci_read_config_word(d, d->msi_cap + PCI_MSI_FLAGS, &flags);
		m->irq = irq;
		m->nvec_used = 1;
		m->pci.msi_attrib.is_64 = !!(flags & PCI_MSI_FLAGS_64BIT);
		pci_read_config_dword(d, d->msi_cap + PCI_MSI_ADDRESS_LO, &m->msg.address_lo);
		if (m->pci.msi_attrib.is_64) pci_read_config_dword(d, d->msi_cap + PCI_MSI_ADDRESS_HI, &m->msg.address_hi);
		pci_read_config_word(d, d->msi_cap + (m->pci.msi_attrib.is_64 ? PCI_MSI_DATA_64 : PCI_MSI_DATA_32), &v);
		m->msg.data = v;
		told[i].common.msi_desc = m;
		told[i].data.common = &told[i].common;
		told[i].data.irq = irq;
		spin_unlock_bh(&lock);
		pci_dev_put(d);
		return &told[i].data;
	}
	pci_dev_put(d);
	return NULL;
}
void netif_threaded_enable(struct net_device *d) { } /* ours run in DPCs, wherever the interrupt was */

/* ---- The card ---- */

int pci_assign_resource(struct pci_dev *d, int i) { return pci_resource_len(d, i) ? 0 : -ENOSPC; } /* NT hands out the addresses */
void pci_clear_and_set_config_dword(const struct pci_dev *d, int at, u32 clear, u32 set)
{
	u32 v;
	pci_read_config_dword(d, at, &v);
	pci_write_config_dword(d, at, (v & ~clear) | set);
}
struct pci_dev *pci_get_slot(struct pci_bus *b, unsigned int devfn) { return pci_get_domain_bus_and_slot(0, b->number, devfn); }
bool pci_pme_capable(struct pci_dev *d, pci_power_t s) { return false; } /* waking the PC up isn't supported */

/* When a chip hangs beyond repair, Intel's driver takes the whole card off the bus and looks for it again. NT wouldn't know what happened */
void pci_lock_rescan_remove(void) { }
void pci_unlock_rescan_remove(void) { }
void pci_stop_and_remove_bus_device(struct pci_dev *d) { printk("graft: the Wi-Fi card hangs. It needs a restart of the PC\n"); }
unsigned int pci_rescan_bus(struct pci_bus *b) { return 0; }
int device_reprobe(struct device *d) { printk("graft: the Wi-Fi card wants to be started from scratch. That needs a restart of the PC\n"); return -EOPNOTSUPP; }

/* The older way to open the card's windows: a table of all of them, closed with the driver */
struct windows { void __iomem *at[PCI_STD_NUM_BARS]; };
static void windows_close(struct device *dev, void *res)
{
	struct windows *w = res;
	int i;
	for (i = 0; i < PCI_STD_NUM_BARS; i++) if (w->at[i]) iounmap(w->at[i]);
}
void __iomem * const *pcim_iomap_table(struct pci_dev *d)
{
	struct windows *w = devres_find(&d->dev, windows_close, NULL, NULL);
	if (w) return w->at;
	w = devres_alloc(windows_close, sizeof(*w), GFP_KERNEL);
	if (!w) return NULL;
	devres_add(&d->dev, w);
	return w->at;
}
void __iomem *pcim_iomap(struct pci_dev *d, int bar, unsigned long most)
{
	void __iomem **t = (void __iomem **)pcim_iomap_table(d);
	if (!t || bar < 0 || bar >= PCI_STD_NUM_BARS || t[bar]) return NULL;
	return t[bar] = pci_iomap(d, bar, most);
}
int pcim_iomap_regions(struct pci_dev *d, int mask, const char *name)
{
	int i;
	for (i = 0; i < PCI_STD_NUM_BARS; i++) if (mask & BIT(i) && !pcim_iomap(d, i, 0)) return -ENOMEM;
	return 0;
}
int pcim_request_all_regions(struct pci_dev *d, const char *name) { return 0; }

/* ---- Devices on a bus of Linux's own ---- */

static int child_of(struct device *d, const void *parent) { return d->parent == parent; }
/* Collected first, because the function may take the device away */
int device_for_each_child(struct device *parent, void *data, device_iter_t fn)
{
	struct device *all[32], *d = NULL;
	int n = 0, i, r = 0;
	while (n < ARRAY_SIZE(all) && (d = bus_find_device(parent->bus, d, parent, child_of))) all[n++] = d;
	if (n == ARRAY_SIZE(all)) printk("graft: %s has more devices than expected\n", dev_name(parent));
	for (i = 0; i < n; i++) {
		if (!r) r = fn(all[i], data);
		put_device(all[i]);
	}
	return r;
}
static void hwmon_gone(void *d) { hwmon_device_unregister(d); }
struct device *devm_hwmon_device_register_with_groups(struct device *p, const char *name, void *data, const struct attribute_group **g)
{
	struct device *d = hwmon_device_register_with_groups(p, name, data, g);
	int r = IS_ERR(d) ? 0 : devm_add_action_or_reset(p, hwmon_gone, d);
	return r ? ERR_PTR(r) : d;
}

/* ---- Memory and packets ---- */

DEFINE_STATIC_KEY_FALSE(init_on_alloc);

struct page *dma_alloc_pages(struct device *d, size_t n, dma_addr_t *a, enum dma_data_direction dir, gfp_t gfp)
{
	struct page *p = alloc_pages(gfp | __GFP_ZERO, get_order(n)); /* below 4 GB, as everything of a network driver */
	if (p) *a = page_to_phys(p);
	return p;
}
void dma_free_pages(struct device *d, size_t n, struct page *p, dma_addr_t a, enum dma_data_direction dir) { __free_pages(p, get_order(n)); }
void ip_send_check(struct iphdr *h) { h->check = 0; h->check = ip_fast_csum((unsigned char *)h, h->ihl); }

/* Files for whoever repairs drivers (debugfs). Nobody can open them here */
int simple_attr_open(struct inode *i, struct file *f, int (*get)(void *, u64 *), int (*set)(void *, u64), const char *fmt) { return -ENODEV; }
int simple_attr_release(struct inode *i, struct file *f) { return 0; }
