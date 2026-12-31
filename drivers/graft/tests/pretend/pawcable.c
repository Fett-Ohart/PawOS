/*
 * pawcable: a pretend Realtek network card for QEMU, to try Linux's r8169 driver without a real one. Ours, GPL-2.0-or-later.
 *
 * It plays the RTL8111H (1 gigabit, the commonest network chip on mainboards) or the RTL8125B (2.5 gigabit): the right number
 * on the door, registers that remember what was written, the handful that must answer, the chip behind the plug (PHY), both rings of
 * packets, the filter for addresses and the interrupt, as a message or a wire. How they answer was read in Linux's own driver.
 * Checksums and big packets cut by the card are not done, only counted, and so is everything that looks wrong.
 *
 *   -netdev user,id=n -device pawcable,netdev=n[,fast=on][,wobble=5000][,lose=100][,deaf=100][,trace=FILE]
 *
 * fast=on: RTL8125B. wobble: the cable falls out and in again every so many milliseconds. lose: every so many packets one is
 * broken (the card says so). deaf: every so many interrupts one never comes, as cheap cards do. QEMU's "set_link" pulls the cable too.
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/timer.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "hw/pci/pci_device.h"
#include "hw/pci/pcie.h"
#include "hw/pci/msi.h"
#include "hw/qdev-properties.h"
#include "migration/vmstate.h"
#include "net/net.h"
#include "net/eth.h"
#include "qom/object.h"

#define TYPE_PAWCABLE "pawcable"
OBJECT_DECLARE_SIMPLE_TYPE(PawCable, PAWCABLE)

#define REGS (64 * KiB)
#define FLAG 0x80000000u

enum { MULTI = 8, COUNTERS = 0x10, TX_RING = 0x20, COMMAND = 0x37, KICK = 0x38, TX_CONFIG = 0x40, RX_CONFIG = 0x44, PHY_STATE = 0x6c,
       ERI_DATA = 0x70, ERI = 0x74, CSI_DATA = 0x64, CSI = 0x68, EPHY = 0x80, OCP = 0xb0, PHY = 0xb8, MCU = 0xd3, FUSE = 0xdc,
       RX_RING = 0xe4, MISC = 0xf0, KICK_FAST = 0x90, MAC_FAST = 0x19e0 };
enum { RX_OK = 1, RX_BAD = 2, TX_OK = 4, NO_ROOM = 0x10, LINK = 0x20 };

struct PawCable {
    PCIDevice pci;
    MemoryRegion io, mem;
    NICState *nic;
    NICConf conf;
    uint8_t r[REGS];
    uint32_t eri[0x4000], csi[0x400];
    uint16_t ocp[0x8000], phy[0x8000], ephy[0x20];
    uint32_t events, mask, tx_at, rx_at;
    bool fast, up, line;
    uint32_t wobble, lose, deaf;
    uint64_t rings, arrived, sent, broken, full, filtered, lost_rings, odd;
    QEMUTimer *clock;
    char *trace;
    FILE *log;
};

static uint32_t get(PawCable *c, uint32_t a) { return ldl_le_p(c->r + a); }
static void put(PawCable *c, uint32_t a, uint32_t v) { stl_le_p(c->r + a, v); }

static void odd(PawCable *c, const char *what, uint32_t v)
{
    if (c->odd++ < 40) fprintf(stderr, "pawcable: %s (%08x)\n", what, v);
}

static void tell(PawCable *c)
{
    bool want = (c->events & c->mask) != 0;
    if (want == c->line) return;
    c->line = want;
    if (want) c->rings++;
    if (want && c->deaf && c->rings % c->deaf == 0) { c->lost_rings++; return; }
    if (msi_enabled(&c->pci)) { if (want) msi_notify(&c->pci, 0); }
    else pci_set_irq(&c->pci, want);
}

static void happened(PawCable *c, uint32_t what) { c->events |= what; tell(c); }

static void show_link(PawCable *c)
{
    c->r[PHY_STATE] = c->up ? (c->fast ? 0x80 : 0) | 0x73 : 0;
    if (c->up && c->fast) stw_le_p(c->r + PHY_STATE, 0x400 | 0x63); /* 2.5 gigabit */
    c->phy[0xa402 >> 1] = 0x7949 | (c->up ? 0x24 : 0);
    c->phy[0xa40a >> 1] = c->up ? 0xcde1 : 0;
    c->phy[0xa414 >> 1] = c->up ? 0x7c00 : 0;
    c->phy[0xa434 >> 1] = c->up ? (c->fast ? 0x021c : 0x002c) : 0x0008;
    c->phy[0xa5d6 >> 1] = c->up && c->fast ? 0x0020 : 0;
}

static void link_is(PawCable *c, bool up)
{
    if (c->up == up) return;
    c->up = up;
    show_link(c);
    happened(c, LINK);
}

static void reset_rings(PawCable *c)
{
    c->tx_at = c->rx_at = 0;
    c->events = c->mask = 0;
    tell(c);
}

static void start(DeviceState *d)
{
    PawCable *c = PAWCABLE(d);
    uint8_t *mac = c->conf.macaddr.a;
    memset(c->r, 0, REGS);
    memset(c->eri, 0, sizeof c->eri);
    memset(c->ocp, 0, sizeof c->ocp);
    memset(c->phy, 0, sizeof c->phy);
    memcpy(c->r, mac, 6);
    memcpy(c->r + MAC_FAST, mac, 6);
    c->eri[0xe0 >> 2] = ldl_le_p(mac);
    c->eri[0xe4 >> 2] = lduw_le_p(mac + 4);
    put(c, 0x60b0, 0);
    c->phy[0xa400 >> 1] = 0x1140;
    c->phy[0xa404 >> 1] = 0x001c;
    c->phy[0xa406 >> 1] = 0xc800;
    c->phy[0xa408 >> 1] = 0x01e1;
    c->phy[0xa412 >> 1] = 0x0200;
    c->phy[0xa41e >> 1] = 0x2000;
    if (c->fast) c->phy[0xa616 >> 1] = 0x2000;
    c->up = !qemu_get_queue(c->nic)->link_down;
    show_link(c);
    reset_rings(c);
}

/* ---- Packets ---- */

struct desc { uint32_t a, b; uint64_t at; };

static hwaddr ring(PawCable *c, int which) { return (get(c, which) | (uint64_t)get(c, which + 4) << 32) & ~255ull; }

static struct desc look(PawCable *c, hwaddr at)
{
    uint8_t b[16];
    pci_dma_read(&c->pci, at, b, 16);
    return (struct desc){ ldl_le_p(b), ldl_le_p(b + 4), ldq_le_p(b + 8) };
}

static void give(PawCable *c, hwaddr at, uint32_t a)
{
    uint8_t b[4];
    stl_le_p(b, a);
    smp_wmb();
    pci_dma_write(&c->pci, at, b, 4);
}

static void send_all(PawCable *c)
{
    static uint8_t frame[70000];
    uint32_t len = 0, first = c->tx_at, pieces = 0, n, i;
    hwaddr base = ring(c, TX_RING);
    bool some = false;

    if (!(c->r[COMMAND] & 4)) return;
    for (n = 0; n < 4096; n++) {
        struct desc d = look(c, base + c->tx_at * 16);
        uint32_t size = d.a & 0xffff, next = d.a & (1u << 30) ? 0 : c->tx_at + 1;
        if (!(d.a & FLAG)) break;
        if (d.a & (1u << 29)) { len = pieces = 0; first = c->tx_at; }
        else if (!pieces) odd(c, "a packet without a beginning", d.a);
        if (d.a & (7u << 25)) odd(c, "cutting big packets isn't done here", d.a);
        if (d.b & (0xfu << 28)) odd(c, "checksums aren't done here", d.b);
        if (!size || len + size > sizeof frame) { odd(c, "a piece of impossible size", d.a); size = 0; }
        pci_dma_read(&c->pci, d.at, frame + len, size);
        len += size;
        pieces++;
        c->tx_at = next;
        if (!(d.a & (1u << 28))) continue;
        while (len < 60) frame[len++] = 0;
        if (c->up) qemu_send_packet(qemu_get_queue(c->nic), frame, len);
        c->sent++;
        for (i = 0; i < pieces; i++) {
            struct desc e = look(c, base + first * 16);
            give(c, base + first * 16, e.a & ~FLAG);
            first = e.a & (1u << 30) ? 0 : first + 1;
        }
        pieces = len = 0;
        some = true;
    }
    if (pieces) c->tx_at = first; /* the rest isn't there yet */
    if (some) happened(c, TX_OK);
}

static bool wanted(PawCable *c, const uint8_t *p)
{
    static const uint8_t all[6] = { 255, 255, 255, 255, 255, 255 };
    uint32_t f = get(c, RX_CONFIG), h;
    if (f & 1) return true;
    if (!memcmp(p, all, 6)) return f & 8;
    if (!(p[0] & 1)) return (f & 2) && !memcmp(p, c->r, 6);
    h = net_crc32(p, 6) >> 26;
    return (f & 4) && (c->r[MULTI + 7 - (h >> 3)] >> (h & 7) & 1);
}

static bool listening(PawCable *c)
{
    return (c->r[COMMAND] & 8) && !(get(c, MISC) & (1u << 19)) && (c->pci.config[PCI_COMMAND] & PCI_COMMAND_MASTER);
}

static bool can_take(NetClientState *n)
{
    PawCable *c = qemu_get_nic_opaque(n);
    return !listening(c) || (look(c, ring(c, RX_RING) + c->rx_at * 16).a & FLAG);
}

static ssize_t take(NetClientState *n, const uint8_t *p, size_t len)
{
    static const uint8_t zero[64];
    PawCable *c = qemu_get_nic_opaque(n);
    hwaddr at = ring(c, RX_RING) + c->rx_at * 16;
    size_t whole = MAX(len, 60) + 4;
    struct desc d;
    uint32_t a;

    if (!listening(c) || !c->up || len < 14) return len;
    if (!wanted(c, p)) { c->filtered++; return len; }
    d = look(c, at);
    if (!(d.a & FLAG)) { c->full++; happened(c, NO_ROOM); return 0; }
    if (whole > (d.a & 0x3fff)) { odd(c, "a packet bigger than the driver's piece of memory", whole); return len; }
    c->arrived++;
    pci_dma_write(&c->pci, d.at, p, len);
    pci_dma_write(&c->pci, d.at + len, zero, whole - len);
    a = (d.a & (1u << 30)) | 3u << 28 | whole;
    if (c->lose && c->arrived % c->lose == 0) { a |= 1u << 21 | 1u << 19; c->broken++; }
    give(c, at, a);
    c->rx_at = d.a & (1u << 30) ? 0 : c->rx_at + 1;
    happened(c, RX_OK);
    return len;
}

static void cable(NetClientState *n) { link_is(qemu_get_nic_opaque(n), !n->link_down); }

static void wobble(void *opaque)
{
    PawCable *c = opaque;
    link_is(c, !c->up && !qemu_get_queue(c->nic)->link_down);
    timer_mod(c->clock, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + (c->up ? c->wobble : 700));
}

/* ---- Registers ---- */

static uint64_t rd(void *opaque, hwaddr a, unsigned size)
{
    PawCable *c = opaque;
    uint64_t v = 0;
    unsigned i;
    int events = c->fast ? 0x3c : 0x3e, mask = c->fast ? 0x38 : 0x3c;

    stl_le_p(c->r + 0x60, FLAG);
    for (i = 0; i < size; i++) {
        uint32_t at = (a + i) & (REGS - 1);
        uint8_t b = c->r[at];
        if (at == MCU) b |= 0x32;                                    /* everything has been moved, the list is ready */
        if (at == TX_CONFIG + 1) b |= 8;                             /* nothing waiting */
        if (c->fast && (at == 0xe2 || at == 0xe3)) b |= at == 0xe2 ? 3 : 1;    /* both directions are empty */
        if (at >= TX_CONFIG && at < TX_CONFIG + 4)
            b = ((ldl_le_p(c->r + TX_CONFIG) & ~0xfcf00000u) | (c->fast ? 0x64100000u : 0x54100000u) | 0x800) >> (at - TX_CONFIG) * 8;
        if (at >= events && at < events + (c->fast ? 4 : 2)) b = c->events >> (at - events) * 8;
        if (at >= mask && at < mask + (c->fast ? 4 : 2)) b = c->mask >> (at - mask) * 8;
        v |= (uint64_t)b << i * 8;
    }
    if (c->log) fprintf(c->log, "r %04x %llx\n", (int)a, (unsigned long long)v);
    return v;
}

static void wr(void *opaque, hwaddr a, uint64_t v, unsigned size)
{
    PawCable *c = opaque;
    int events = c->fast ? 0x3c : 0x3e, mask = c->fast ? 0x38 : 0x3c, width = c->fast ? 4 : 2, i;
    uint32_t w, reg;

    if (c->log) fprintf(c->log, "w %04x %llx\n", (int)a, (unsigned long long)v);
    if (size == 8) { wr(c, a, (uint32_t)v, 4); wr(c, a + 4, v >> 32, 4); return; }
    a &= REGS - 1;
    if (a >= mask && a < mask + width) { /* 8111: mask and events side by side */
        uint32_t keep = size >= 4 ? 0 : ((1u << size * 8) - 1) << (a - mask) * 8;
        if (!c->fast && size == 4) { c->events &= ~(v >> 16); v &= 0xffff; }
        c->mask = size >= 4 ? v : (c->mask & ~keep) | ((v << (a - mask) * 8) & keep);
        c->line = false; /* still something to say? Then say it again */
        if (!msi_enabled(&c->pci) && !(c->events & c->mask)) pci_set_irq(&c->pci, 0);
        tell(c);
        return;
    }
    if (a >= events && a < events + width) { c->events &= ~(v << (a - events) * 8); tell(c); if (!c->line && !msi_enabled(&c->pci)) pci_set_irq(&c->pci, 0); return; }
    if (a == (c->fast ? KICK_FAST : KICK)) { send_all(c); return; }
    for (i = 0; i < size; i++) c->r[(a + i) & (REGS - 1)] = v >> i * 8;
    if (a <= COMMAND && a + size > COMMAND) {
        if (c->r[COMMAND] & 0x10) { c->r[COMMAND] = 0; reset_rings(c); }
        if (c->r[COMMAND] & 8) qemu_flush_queued_packets(qemu_get_queue(c->nic));
    }
    w = get(c, a & ~3u);
    switch (a & ~3u) {
    case COUNTERS:
        if (w & 8) {
            uint8_t z[256] = {};
            stq_le_p(z, c->sent);
            stq_le_p(z + 8, c->arrived);
            pci_dma_write(&c->pci, (w & ~63u) | (uint64_t)get(c, COUNTERS + 4) << 32, z, c->fast ? 256 : 64);
        }
        put(c, COUNTERS, w & ~9u);
        break;
    case ERI:
        reg = (w & 0xfff) >> 2 | (w >> 16 & 3) << 10;
        if (w & FLAG) {
            uint32_t bytes = 0, m = w >> 12 & 15;
            for (i = 0; i < 4; i++) if (m >> i & 1) bytes |= 0xffu << i * 8;
            c->eri[reg] = (c->eri[reg] & ~bytes) | (get(c, ERI_DATA) & bytes);
            put(c, ERI, w & ~FLAG);
        } else { put(c, ERI_DATA, c->eri[reg]); put(c, ERI, w | FLAG); }
        break;
    case CSI:
        reg = (w & 0xfff) >> 2;
        if (w & FLAG) { c->csi[reg] = get(c, CSI_DATA); put(c, CSI, w & ~FLAG); }
        else { put(c, CSI_DATA, c->csi[reg]); put(c, CSI, w | FLAG); }
        break;
    case EPHY:
        reg = w >> 16 & 31;
        if (w & FLAG) { c->ephy[reg] = w; put(c, EPHY, w & ~FLAG); }
        else put(c, EPHY, FLAG | reg << 16 | c->ephy[reg]);
        break;
    case FUSE:
        put(c, FUSE, w & FLAG ? w & ~FLAG : w | FLAG | 0xff);
        break;
    case OCP:
        reg = w >> 16 & 0x7fff;
        if (w & FLAG) c->ocp[reg] = w;
        else put(c, OCP, c->ocp[reg]);
        break;
    case PHY:
        reg = w >> 16 & 0x7fff;
        if (!(w & FLAG)) { put(c, PHY, FLAG | c->phy[reg]); break; }
        put(c, PHY, w & ~FLAG);
        if (reg == 0xa402 >> 1 || reg == 0xa404 >> 1 || reg == 0xa406 >> 1 || reg == 0xa434 >> 1) break;
        c->phy[reg] = w;
        if (reg == 0xa400 >> 1) c->phy[reg] = w & ~0x8200; /* reset and "agree again" are done at once */
        if (reg == 0xa400 >> 1 && (w & 0x8200) && c->up) { show_link(c); happened(c, LINK); }
        break;
    case MISC:
        qemu_flush_queued_packets(qemu_get_queue(c->nic));
        break;
    }
}

static const MemoryRegionOps ops = {
    .read = rd, .write = wr, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8, .unaligned = true }, .impl = { .min_access_size = 1, .max_access_size = 8, .unaligned = true },
};

static NetClientInfo info = {
    .type = NET_CLIENT_DRIVER_NIC, .size = sizeof(NICState),
    .can_receive = can_take, .receive = take, .link_status_changed = cable,
};

static void make(PCIDevice *p, Error **e)
{
    PawCable *c = PAWCABLE(p);
    pci_config_set_device_id(p->config, c->fast ? 0x8125 : 0x8168);
    p->config[PCI_REVISION_ID] = c->fast ? 5 : 0x15;
    p->config[PCI_INTERRUPT_PIN] = 1;
    memory_region_init_io(&c->io, OBJECT(c), &ops, c, "pawcable-io", 256);
    memory_region_init_io(&c->mem, OBJECT(c), &ops, c, "pawcable", REGS);
    pci_register_bar(p, 0, PCI_BASE_ADDRESS_SPACE_IO, &c->io);
    pci_register_bar(p, 2, PCI_BASE_ADDRESS_MEM_TYPE_64, &c->mem);
    msi_init(p, 0x50, 1, true, false, NULL);
    if (pci_bus_is_express(pci_get_bus(p))) pcie_endpoint_cap_init(p, 0x70);
    if (c->trace) c->log = fopen(c->trace, "w");
    qemu_macaddr_default_if_unset(&c->conf.macaddr);
    c->nic = qemu_new_nic(&info, &c->conf, TYPE_PAWCABLE, DEVICE(p)->id, &DEVICE(p)->mem_reentrancy_guard, c);
    qemu_format_nic_info_str(qemu_get_queue(c->nic), c->conf.macaddr.a);
    c->clock = timer_new_ms(QEMU_CLOCK_VIRTUAL, wobble, c);
    if (c->wobble) timer_mod(c->clock, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + c->wobble);
}

static void gone(PCIDevice *p)
{
    PawCable *c = PAWCABLE(p);
    timer_free(c->clock);
    qemu_del_nic(c->nic);
    msi_uninit(p);
}

/* "info qtree" and "qom-get" show these */
static Property props[] = {
    DEFINE_NIC_PROPERTIES(PawCable, conf),
    DEFINE_PROP_BOOL("fast", PawCable, fast, false),
    DEFINE_PROP_UINT32("wobble", PawCable, wobble, 0),
    DEFINE_PROP_UINT32("lose", PawCable, lose, 0),
    DEFINE_PROP_UINT32("deaf", PawCable, deaf, 0),
    DEFINE_PROP_STRING("trace", PawCable, trace),
    DEFINE_PROP_UINT64("arrived", PawCable, arrived, 0),
    DEFINE_PROP_UINT64("sent", PawCable, sent, 0),
    DEFINE_PROP_UINT64("broken", PawCable, broken, 0),
    DEFINE_PROP_UINT64("full", PawCable, full, 0),
    DEFINE_PROP_UINT64("rings", PawCable, rings, 0),
    DEFINE_PROP_UINT64("lost_rings", PawCable, lost_rings, 0),
    DEFINE_PROP_UINT64("odd", PawCable, odd, 0),
    DEFINE_PROP_END_OF_LIST(),
};

static void class_init(ObjectClass *k, void *data)
{
    DeviceClass *d = DEVICE_CLASS(k);
    PCIDeviceClass *p = PCI_DEVICE_CLASS(k);
    p->realize = make;
    p->exit = gone;
    p->vendor_id = 0x10ec;
    p->device_id = 0x8168;
    p->class_id = PCI_CLASS_NETWORK_ETHERNET;
    p->subsystem_vendor_id = 0x10ec;
    p->subsystem_id = 0x0123;
    d->reset = start;
    d->user_creatable = true;
    set_bit(DEVICE_CATEGORY_NETWORK, d->categories);
    device_class_set_props(d, props);
}

static void born(Object *o) { PCI_DEVICE(o)->cap_present |= QEMU_PCI_CAP_EXPRESS; }
static const TypeInfo type = { .instance_init = born,
    .name = TYPE_PAWCABLE, .parent = TYPE_PCI_DEVICE, .instance_size = sizeof(PawCable), .class_init = class_init,
    .interfaces = (InterfaceInfo[]) { { INTERFACE_PCIE_DEVICE }, { INTERFACE_CONVENTIONAL_PCI_DEVICE }, {} },
};
static void reg(void) { type_register_static(&type); }
type_init(reg)
