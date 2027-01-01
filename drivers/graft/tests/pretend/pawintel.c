/*
 * pawintel: a pretend Intel graphics chip for QEMU, to try Linux's i915 driver without a real one. Ours, GPL-2.0-or-later.
 *
 * It plays the part of Comet Lake (10th generation laptops): the right number on the door, registers that remember what was
 * written, the handful that must answer, page tables, the frame clock with its interrupts, and one HDMI screen on port B.
 * What the driver tells it to show is what QEMU's window shows. It has no 3D: work sent to an engine is never done,
 * unless work=on, which walks through the orders and does the few that report back, without drawing.
 * What must answer how was read in Linux's own i915 driver, its gvt folder above all.
 *
 * laptop=on adds a laptop's built-in screen on port A (eDP), and the letter in which a BIOS tells the driver about it (OpRegion, VBT).
 *
 *   -device pawintel,addr=2[,id=0x9bc4][,screen=off][,laptop=on][,work=on][,trace=FILE]
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/timer.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "hw/pci/pci_device.h"
#include "hw/pci/msi.h"
#include "hw/qdev-properties.h"
#include "hw/display/edid.h"
#include "exec/address-spaces.h"
#include "migration/vmstate.h"
#include "ui/console.h"
#include "ui/pixel_ops.h"
#include "qom/object.h"
#include "pawpanel.h"

#define TYPE_PAWINTEL "pawintel"
OBJECT_DECLARE_SIMPLE_TYPE(PawIntel, PAWINTEL)

#define REGS (8 * MiB)
#define GGTT REGS               /* the second half of the first window: one entry for each page the chip sees */
#define WINDOW (256 * MiB)
#define STOLEN 0xa0000000u      /* memory a BIOS would have set aside. QEMU's has nothing here */
#define STOLEN_SIZE (64 * MiB)
#define LETTER 0xa5000000u      /* what the BIOS wrote down for the driver */
#define LETTER_SIZE PAW_LETTER_SIZE
#define PIPES 3
#define FRAME (NANOSECONDS_PER_SECOND / 60)

struct PawIntel {
    PCIDevice pci;
    MemoryRegion bar0, bar2, bar4, stolen, letter;
    uint8_t *r;                 /* registers, then the page table */
    uint16_t id;
    bool screen, laptop, work;
    char *trace;
    FILE *log;
    uint64_t lines;
    QEMUTimer *clock;
    int64_t frame_start;
    QemuConsole *con[2]; /* the built-in screen and HDMI. In QEMU's monitor: screendump FILE intel 1 */
    uint8_t edid[128];
    uint32_t edid_at, edid_left;
    PawPanel panel;
};

static uint32_t get(PawIntel *g, uint32_t a) { return ldl_le_p(g->r + a); }
static void put(PawIntel *g, uint32_t a, uint32_t v) { stl_le_p(g->r + a, v); }

/* ---- Interrupts: ISR, IMR, IIR, IER in groups of four, and one switch above them ---- */

#define MASTER 0x44200
#define GT_IRQ(n) (0x44300 + 0x10 * (n))
#define PIPE_IRQ(p) (0x44400 + 0x10 * (p))
#define PORT_IRQ 0x44440
#define MISC_IRQ 0x44460
#define PCU_IRQ 0x444e0
#define PCH_IRQ 0xc4000

static uint32_t pending(PawIntel *g)
{
    uint32_t v = 0;
#define P(group, bits) if (get(g, (group) + 8) & get(g, (group) + 12)) v |= (bits)
    P(GT_IRQ(0), 3); P(GT_IRQ(1), 12); P(GT_IRQ(2), 0x30); P(GT_IRQ(3), 0x40);
    P(PIPE_IRQ(0), 1 << 16); P(PIPE_IRQ(1), 1 << 17); P(PIPE_IRQ(2), 1 << 18);
    P(PORT_IRQ, 1 << 20); P(MISC_IRQ, 1 << 22); P(PCH_IRQ, 1 << 23); P(PCU_IRQ, 1 << 30);
#undef P
    return v;
}
static void ring_bell(PawIntel *g)
{
    if ((get(g, MASTER) & 0x80000000) && pending(g)) {
        if (msi_enabled(&g->pci)) msi_notify(&g->pci, 0); else pci_set_irq(&g->pci, 1);
    } else if (!msi_enabled(&g->pci)) {
        pci_set_irq(&g->pci, 0);
    }
}
static void happened(PawIntel *g, uint32_t group, uint32_t bits)
{
    bits &= ~get(g, group + 4);
    if (!bits) return;
    put(g, group + 8, get(g, group + 8) | bits);
    ring_bell(g);
}

/* ---- Memory as the chip sees it ---- */

static bool ggtt(PawIntel *g, uint64_t a, uint64_t *bus)
{
    uint64_t e;
    if (a >> 12 >= REGS / 8) return false;
    e = ldq_le_p(g->r + GGTT + (a >> 12) * 8);
    *bus = (e & 0x7ffffff000ull) | (a & 0xfff);
    return e & 1;
}
static bool copy(PawIntel *g, uint64_t a, void *buf, uint64_t n, bool out)
{
    while (n) {
        uint64_t bus, part = MIN(n, 4096 - (a & 0xfff));
        if (!ggtt(g, a, &bus)) return false;
        pci_dma_rw(&g->pci, bus, buf, part, out ? DMA_DIRECTION_FROM_DEVICE : DMA_DIRECTION_TO_DEVICE, MEMTXATTRS_UNSPECIFIED);
        a += part; buf = (uint8_t *)buf + part; n -= part;
    }
    return true;
}
static uint64_t window_read(void *o, hwaddr a, unsigned size)
{
    uint64_t v = 0;
    copy(o, a, &v, size, false);
    return le64_to_cpu(v);
}
static void window_write(void *o, hwaddr a, uint64_t v, unsigned size)
{
    v = cpu_to_le64(v);
    copy(o, a, &v, size, true);
}
static const MemoryRegionOps window_ops = {
    .read = window_read, .write = window_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 }, .impl = { .min_access_size = 1, .max_access_size = 8 },
};

/* ---- The engines, without any drawing ---- */

typedef struct { uint32_t base, group, shift; } Engine;
static const Engine engines[] = { { 0x2000, 0, 0 }, { 0x22000, 0, 16 }, { 0x12000, 1, 0 }, { 0x1a000, 3, 0 } };

typedef struct { PawIntel *g; const Engine *e; uint64_t pml4; uint32_t *regs; uint64_t ring; } Work;

static bool own_page(Work *j, uint64_t a, uint64_t *bus) /* through the four floors of a program's own page table */
{
    uint64_t e = j->pml4;
    int s;
    for (s = 39; s >= 12; s -= 9) {
        uint64_t at = (e & 0x7ffffff000ull) + (a >> s & 511) * 8;
        pci_dma_read(&j->g->pci, at, &e, 8);
        e = le64_to_cpu(e);
        if (!(e & 1)) return false;
        if (s == 21 && (e & 0x80)) { *bus = (e & 0x7fffe00000ull) | (a & 0x1fffff); return true; }
    }
    *bus = (e & 0x7ffffff000ull) | (a & 0xfff);
    return true;
}
static uint32_t word(Work *j, uint64_t a, bool own)
{
    uint64_t bus;
    uint32_t v = 0;
    if (own ? own_page(j, a, &bus) : ggtt(j->g, a, &bus)) pci_dma_read(&j->g->pci, bus, &v, 4);
    return le32_to_cpu(v);
}
static void store(Work *j, uint64_t a, bool own, uint64_t v, int n)
{
    uint64_t bus;
    v = cpu_to_le64(v);
    if (own ? own_page(j, a, &bus) : ggtt(j->g, a, &bus)) pci_dma_write(&j->g->pci, bus, &v, n);
}
static uint64_t ticks(void) { return qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) * 12 / 1000; }

/* Follows a list of orders. Gives back false when it must wait: the driver's semaphore isn't there yet */
static bool orders(Work *j, uint64_t at, uint64_t end, uint32_t size, bool own, int deep)
{
    PawIntel *g = j->g;
    uint64_t base = size ? j->ring : 0; /* a ring needn't start at a multiple of its size */
    uint32_t n = 0;
    int fuel = 1 << 20;
#define W(i) word(j, size ? base + ((at + (i) * 4 - base) & (size - 1)) : at + (i) * 4, own)
    while (fuel-- && (!size || at != end)) {
        uint32_t c = W(0), k;
        if (g->log) fprintf(g->log, "%*sX %05x %08" PRIx64 " %08x %08x %08x %08x\n", deep * 2, "", j->e->base, at, c, W(1), W(2), W(3));
        if (c >> 29 == 0) { /* orders to the engine itself */
            uint32_t op = c >> 23 & 63;
            bool global = c & 1 << 22;
            n = op < 0x10 ? 1 : (c & (op == 0x26 ? 0x3f : 0xff)) + 2; /* a flush has other things to say in the upper two bits */
            switch (op) {
            case 0x02: happened(g, GT_IRQ(j->e->group), 1u << j->e->shift); break;
            case 0x0a: if (deep) return true; break; /* end of the batch */
            case 0x22: /* load registers */
                n = (c & 0xff) + 2;
                for (k = 1; k + 1 < n; k += 2) if ((W(k) & 0x7ffffc) < REGS) put(g, W(k) & 0x7ffffc, W(k + 1));
                break;
            case 0x20: store(j, W(1) | (uint64_t)W(2) << 32, !global && j->pml4, W(3) | (uint64_t)W(4) << 32, c & 1 << 21 ? 8 : 4); break;
            case 0x24: store(j, W(2) | (uint64_t)W(3) << 32, !global && j->pml4, get(g, W(1) & 0x7ffffc), 4); break;
            case 0x26: /* flush, and maybe write */
                if (c >> 14 & 3) {
                    uint64_t a = (W(1) & ~7u) | (uint64_t)W(2) << 32;
                    uint64_t v = (c >> 14 & 3) == 3 ? ticks() : W(3);
                    if (c & 1 << 21) a = (get(g, j->e->base + 0x80) & ~0xfffu) + (a & 0xff8);
                    store(j, a, !(W(1) & 4) && !(c & 1 << 21) && j->pml4, v, 8);
                }
                if (c & 1 << 8) happened(g, GT_IRQ(j->e->group), 1u << (j->e->shift + 4));
                break;
            case 0x31: /* another list. From a list it is a jump that never comes back, except when bit 22 asks for a visit */
                if (deep && !(c & 1 << 22)) { at = W(1) | (uint64_t)W(2) << 32; own = (c & 1 << 8) && j->pml4; continue; }
                if (deep < 3) orders(j, W(1) | (uint64_t)W(2) << 32, 0, 0, (c & 1 << 8) && j->pml4, deep + 1);
                break;
            }
        } else if (c >> 29 == 3 && (c & 0xffff0000) == 0x7a000000) { /* the 3D engine's flush */
            uint32_t f = W(1);
            n = (c & 0xff) + 2;
            if (f >> 14 & 3) {
                uint64_t a = W(2) | (uint64_t)W(3) << 32;
                if (f & 1 << 21) a = (get(g, j->e->base + 0x80) & ~0xfffu) + (a & 0xff8);
                store(j, a, !(f & 1 << 24) && !(f & 1 << 21) && j->pml4, (f >> 14 & 3) == 3 ? ticks() : W(4) | (uint64_t)W(5) << 32, 8);
            }
            if (f & 1 << 8) happened(g, GT_IRQ(j->e->group), 1u << (j->e->shift + 4));
        } else if (c >> 29 == 3 && (c >> 27 & 3) == 1) {
            n = 1;                              /* the one-word ones: PIPELINE_SELECT and its kind */
            if ((c >> 24 & 7) == 0 && (c >> 16 & 0xff) == 2) n = (c & 0xff) + 2;
        } else {
            n = (c & 0xff) + 2;
        }
        at += n * 4;
        if (size) at = base + ((at - base) & (size - 1));
    }
#undef W
    return true;
}
static void say(PawIntel *g, const Engine *e, uint32_t status, uint32_t id) /* a line in the diary the driver reads */
{
    uint32_t hws = get(g, e->base + 0x80) & ~0xfffu, at = (get(g, e->base + 0x3a0) & 7), v[2] = { cpu_to_le32(status), cpu_to_le32(id) };
    at = at >= 5 ? 0 : at + 1;
    put(g, e->base + 0x370 + at * 8, status);
    put(g, e->base + 0x374 + at * 8, id);
    put(g, e->base + 0x3a0, (get(g, e->base + 0x3a0) & ~7u) | at);
    copy(g, hws + (0x10 + at * 2) * 4, v, 8, true);
    v[0] = cpu_to_le32(at);
    copy(g, hws + 0x1f * 4, v, 4, true);
}
static void run(PawIntel *g, const Engine *e, uint32_t desc, uint32_t id)
{
    uint32_t image = (desc & 0xfffff000) + 4096, regs[0x40], v;
    Work j = { g, e };
    uint32_t head, tail, start, ctl;
    if (!(desc & 1) || !copy(g, image, regs, sizeof(regs), false)) return;
#define R(i) le32_to_cpu(regs[i])
    head = R(5) & 0x1ffffc; tail = R(7) & 0x1ffff8; start = R(9) & ~0xfffu; ctl = R(11);
    j.pml4 = (desc >> 3 & 3) >= 1 ? (uint64_t)R(0x31 - 0x00) << 32 : 0;
    j.pml4 = (desc >> 3 & 3) == 3 ? ((uint64_t)R(0x31) << 32 | R(0x33)) & ~0xfffull : 0;
#undef R
    if (g->log) fprintf(g->log, "RUN %05x desc %08x head %x tail %x start %x ctl %x tables %" PRIx64 "\n", e->base, desc, head, tail, start, ctl, j.pml4);
    if (ctl & 1) {
        uint32_t size = (ctl & 0x1ff000) + 4096;
        j.ring = start;
        orders(&j, start + head, start + tail, size, false, 0);
        v = cpu_to_le32(tail);
        copy(g, image + 5 * 4, &v, 4, true);
        put(g, e->base + 0x34, tail);
        put(g, e->base + 0x30, tail);
    }
}
static void submitted(PawIntel *g, const Engine *e, uint32_t v) /* four words: second context, then first */
{
    uint32_t *q = (uint32_t *)(g->r + e->base + 0x7f0); /* a corner of the page nobody uses: what came so far */
    int n = q[4]++;
    q[n] = v;
    if (n < 3) return;
    q[4] = 0;
    say(g, e, 1, 0);                            /* idle to active */
    run(g, e, q[3], q[2]);
    if (q[1] & 1) {
        say(g, e, 0x10 | 4, q[2]);              /* the first is done, on to the second. Not 2: that means "interrupted" */
        run(g, e, q[1], q[0]);
        say(g, e, 0x10 | 8, q[0]);
    } else {
        say(g, e, 0x10 | 8, q[2]);              /* done, and nothing left to do */
    }
    happened(g, GT_IRQ(e->group), 1u << (e->shift + 8));
}

/* ---- The wire to the screen that asks what it is (GMBUS) ---- */

#define GMBUS 0xc5100
static void gmbus(PawIntel *g, uint32_t v)
{
    uint32_t who = v >> 1 & 0x7f, n = v >> 16 & 0x1ff;
    if (v & 0x80000000) { put(g, GMBUS + 8, 0); return; }
    if (!(v & 1 << 30)) return;
    if (v & 7 << 25) {
        if ((v & 1 << 25) || (v & 1 << 26)) {
            if (!g->screen || (get(g, GMBUS) & 7) != 1 || who != 0x50) { put(g, GMBUS + 8, 1 << 10); return; } /* nobody there */
            if (v & 1 << 26) g->edid_at = v >> 8 & 0xff;
            if (v & 1) g->edid_left = n; else g->edid_at = get(g, GMBUS + 12) & 0xff;
            put(g, GMBUS + 8, 1 << 11 | 1 << 14 | 1 << 9);
        }
        if (v & 1 << 27) put(g, GMBUS + 8, 1 << 11 | 1 << 14);
    }
}
static uint32_t gmbus_data(PawIntel *g)
{
    uint32_t v = 0;
    int i;
    for (i = 0; i < 4 && g->edid_left; i++, g->edid_left--) v |= (uint32_t)g->edid[g->edid_at++ & 127] << (i * 8);
    return v;
}

/* ---- The laptop's own screen: DisplayPort's side wire (AUX) ---- */

static void aux(PawIntel *g, uint32_t ctl)
{
    uint8_t m[20], a[20] = { 0 };
    uint32_t i, out;

    for (i = 0; i < 20; i++) m[i] = get(g, 0x64014 + (i & ~3)) >> (24 - (i & 3) * 8);
    out = panel_answer(&g->panel, m, ctl >> 20 & 31, a);
    for (i = 0; i < 20; i += 4) put(g, 0x64014 + i, a[i] << 24 | a[i + 1] << 16 | a[i + 2] << 8 | a[i + 3]);
    put(g, 0x64010, (ctl & ~(0x80000000u | 31 << 20)) | 1 << 30 | out << 20);
}

/* ---- Registers ---- */

static int panel_pipe(PawIntel *g) /* which of the three feeds the built-in screen, or -1 */
{
    uint32_t from = get(g, 0x6f400) >> 12 & 7;
    return get(g, 0x7f008) & 0x80000000 ? (from == 5 ? 1 : from == 6 ? 2 : 0) : -1;
}
static bool pipe_on(PawIntel *g, int p) { return (get(g, 0x70008 + p * 0x1000) & 0x80000000) || panel_pipe(g) == p; }

static uint32_t reg_read(PawIntel *g, uint32_t a)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int p = (a - 0x70000) >> 12;

    switch (a) {
    case 0x70000: case 0x71000: case 0x72000: { /* which line is being shown */
        uint32_t lines = (get(g, panel_pipe(g) == p ? 0x6f00c : 0x6000c + p * 0x1000) >> 16 & 0x1fff) + 1;
        return pipe_on(g, p) ? (now - g->frame_start) * lines / FRAME % lines : 0;
    }
    case 0x64044: case 0x64144: case 0x64244: case 0x64344: return get(g, a) | 1 << 25; /* the cable is awake */
    case GMBUS + 12: return gmbus_data(g);
    case MASTER: return (get(g, a) & 0x80000000) | pending(g);
    case 0x2358: case 0x22358: case 0x12358: case 0x1a358: return ticks();
    case 0x235c: case 0x2235c: case 0x1235c: case 0x1a35c: return ticks() >> 32;
    }
    return get(g, a);
}

static void reg_write(PawIntel *g, uint32_t a, uint32_t v)
{
    uint32_t old = get(g, a);
    int i;

    /* registers whose upper half says which bits of the lower one count */
    switch (a) {
    case 0xa278: v = (old & ~(v >> 16)) | (v & v >> 16 & 0xffff); put(g, 0x0d84, v); break;   /* "stay awake", and it's awake */
    case 0xa188: v = (old & ~(v >> 16)) | (v & v >> 16 & 0xffff); put(g, 0x130044, v); break;
    case 0xa270: v = (old & ~(v >> 16)) | (v & v >> 16 & 0xffff); put(g, 0x0d88, v); break;
    }
    for (i = 0; i < ARRAY_SIZE(engines); i++) {
        uint32_t b = engines[i].base;
        if (a == b + 0x9c) { v = (old & ~(v >> 16)) | (v & v >> 16 & 0xffff); v = v & 0x100 ? v | 0x200 : v & ~0x200u; }
        if (a == b + 0xd0) { v = (old & ~(v >> 16)) | (v & v >> 16 & 0xffff); v = v & 1 ? v | 2 : v & ~2u; }
        if (a == b + 0x230 && g->work) { submitted(g, &engines[i], v); return; }
        if (a == b + 0x3a0) v = (old & ~(v >> 16) & 0xffff) | (v & v >> 16 & 0xffff);
        if (a == 0x941c) put(g, b + 0x800, 0);
    }
    switch (a) {
    case MASTER: put(g, a, v & 0x80000000); ring_bell(g); return;
    case 0xc4030: v = (v & ~0x03030303u) | (get(g, a) & ~v & 0x03030303); put(g, a, v); return; /* which cable moved, and whom to tell */
    case GT_IRQ(0) + 8: case GT_IRQ(1) + 8: case GT_IRQ(2) + 8: case GT_IRQ(3) + 8:
    case PIPE_IRQ(0) + 8: case PIPE_IRQ(1) + 8: case PIPE_IRQ(2) + 8:
    case PORT_IRQ + 8: case MISC_IRQ + 8: case PCU_IRQ + 8: case PCH_IRQ + 8: put(g, a, old & ~v); return;
    case 0x0d84: case 0x0d88: case 0x130044: case 0x9120: case 0x42000: case 0x6c060: case PCH_IRQ: return; /* only to read */
    case 0x941c: v = 0; break;                                  /* "start over", done */
    case 0x4260: case 0x4264: case 0x4268: case 0x426c: case 0x4270: case 0x4274: v = 0; break; /* "forget the old page tables", done */
    case 0x42300: v &= 0x7fffffff; break;                       /* no wrong address was used */
    case 0x45400: case 0x45404: v &= 0xaaaaaaaa; v |= v >> 1; put(g, 0x45400, 0); break; /* power for a part of the chip */
    case 0x45008: v = (v & 0x80000000) | (v & 0x80000000) >> 1; break;
    case 0x46010: case 0x46014: case 0x46040: case 0x46060: {   /* clocks: on is locked at once */
        uint32_t bit = a == 0x46010 ? 0 : a == 0x46014 ? 8 : a == 0x46040 ? 16 : 24;
        if (a < 0x46040) v = v & 0x80000000 ? v | 1 << 30 : v & ~(1u << 30);
        put(g, 0x6c060, v & 0x80000000 ? get(g, 0x6c060) | 1u << bit : get(g, 0x6c060) & ~(1u << bit));
        break;
    }
    case 0x138124:                                              /* questions to the power chip */
        switch (v & 0xff) {
        case 0x06: put(g, 0x138128, get(g, 0x138128) & 0xff ? 0x61514b3d : 0x1e1a1100); break;
        case 0x07: case 0x21: put(g, 0x138128, 1); break;       /* "may I change the clock", "leave the memory's speed alone": yes */
        }
        v &= 0x7fffff00;
        break;
    case 0x64000: case 0x64100: case 0x64200: case 0x64300: case 0x64400: v = v & 0x80000000 ? v & ~0x80u : v | 0x80; break;
    case 0x64010: case 0x64110: case 0x64210: case 0x64310:     /* DisplayPort's side wire: nobody answers */
        old &= ~v & (1u << 30 | 1 << 28 | 1 << 25);              /* these go off when written to */
        v = (v & ~(1u << 30 | 1 << 28 | 1 << 25)) | old;
        if ((v & 0x80000000) && a == 0x64010 && g->laptop) { aux(g, v); return; }
        if (v & 0x80000000) v = (v & 0x7fffffff) | 1 << 30 | 1 << 28;
        break;
    case 0x64838: v = old & ~v; break;                          /* a panel that refreshes itself: never happens here */
    case 0x70008: case 0x71008: case 0x72008: case 0x7f008: v = v & 0x80000000 ? v | 1 << 30 : v & ~(1u << 30); break;
    case GMBUS + 4: put(g, a, v); gmbus(g, v); return;
    case GMBUS + 8: v = old; break;
    case 0xc7204: put(g, 0xc7200, v & 1 ? 0x80000008 : 0); break; /* the panel's power */
    }
    put(g, a, v);
    if (a >= 0x44300 && a < 0x44500) ring_bell(g);
}

static uint64_t pawintel_read(void *o, hwaddr a, unsigned size)
{
    PawIntel *g = o;
    uint64_t v;

    if (a >= GGTT) return ldn_le_p(g->r + a, size);
    if (size == 8) v = reg_read(g, a) | (uint64_t)reg_read(g, a + 4) << 32;
    else v = reg_read(g, a & ~3u) >> (a & 3) * 8 & MAKE_64BIT_MASK(0, size * 8);
    if (g->log && g->lines++ < 4000000) fprintf(g->log, "%.2f R %06x %08x\n", qemu_clock_get_ns(QEMU_CLOCK_REALTIME) / 1e6, (unsigned)a, (unsigned)v);
    return v;
}
static void pawintel_write(void *o, hwaddr a, uint64_t v, unsigned size)
{
    PawIntel *g = o;

    if (a >= GGTT) { stn_le_p(g->r + a, size, v); return; }
    if (g->log && g->lines++ < 4000000) fprintf(g->log, "%.2f W %06x %08x\n", qemu_clock_get_ns(QEMU_CLOCK_REALTIME) / 1e6, (unsigned)a, (unsigned)v);
    if (size == 8) { reg_write(g, a, v); reg_write(g, a + 4, v >> 32); }
    else if (size == 4) reg_write(g, a, v);
    else reg_write(g, a & ~3u, deposit32(get(g, a & ~3u), (a & 3) * 8, size * 8, v));
}
static const MemoryRegionOps pawintel_ops = {
    .read = pawintel_read, .write = pawintel_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 }, .impl = { .min_access_size = 1, .max_access_size = 8 },
};

/* ---- The screen ---- */

static void frame(void *o) /* 60 times a second */
{
    PawIntel *g = o;
    int p, i;

    g->frame_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    for (p = 0; p < PIPES; p++) {
        uint32_t b = p * 0x1000, bits = 1;
        if (!pipe_on(g, p)) continue;
        put(g, 0x70040 + b, get(g, 0x70040 + b) + 1);
        for (i = 0; i < 4; i++) {
            uint32_t s = 0x7019c + b + i * 0x100;
            if (get(g, s + 0x10) != get(g, s)) { put(g, s + 0x10, get(g, s)); bits |= 1u << (3 + i); if (!i) put(g, 0x70044 + b, get(g, 0x70044 + b) + 1); }
        }
        happened(g, PIPE_IRQ(p), bits);
    }
    timer_mod(g->clock, g->frame_start + FRAME);
}

static void show(void *o)
{
    PawIntel *g = o;
    int c, p, y, w, h;

    for (c = 0; c < 2; c++) {
        QemuConsole *con = g->con[c];
        DisplaySurface *s;
        /* whatever isn't the built-in screen is HDMI */
        for (p = 0; p < PIPES && !(pipe_on(g, p) && (get(g, 0x70180 + p * 0x1000) & 0x80000000) && (g->laptop && panel_pipe(g) != p) == c); p++) ;
        if (p == PIPES) {
            qemu_console_resize(con, 640, 480);
            s = qemu_console_surface(con);
            memset(surface_data(s), 0, surface_stride(s) * surface_height(s));
        } else {
            uint32_t b = p * 0x1000, size = get(g, 0x70190 + b), surf = get(g, 0x701ac + b) & ~0xfffu, stride = (get(g, 0x70188 + b) & 0x3ff) * 64;
            w = (size & 0x1fff) + 1; h = (size >> 16 & 0x1fff) + 1;
            qemu_console_resize(con, w, h);
            s = qemu_console_surface(con);
            for (y = 0; y < h; y++) copy(g, surf + (uint64_t)y * stride, surface_data(s) + y * surface_stride(s), MIN(stride, w * 4), false);
        }
        dpy_gfx_update_full(con);
    }
}
static const GraphicHwOps screen_ops = { .gfx_update = show };

static void bios_settings(PawIntel *g)
{
    pci_set_word(g->pci.config + 0x50, 2 << 8 | 3 << 6);        /* 64 MB set aside, 8 MB of page table */
    pci_set_long(g->pci.config + 0x5c, STOLEN);
    pci_set_long(g->pci.config + 0xfc, g->laptop ? LETTER : 0);
}
static int after_load(void *o, int version) { bios_settings(o); return 0; } /* a snapshot may come from a machine with other options */

static void pawintel_reset(DeviceState *d)
{
    PawIntel *g = PAWINTEL(d);
    int i;

    memset(g->r, 0, 2 * REGS);
    put(g, 0x9120, 1 << 25 | 1 << 23);  /* one slice of the 3D engine, three of its four parts there */
    put(g, 0x42000, 0x8e000000);        /* power reached every part */
    put(g, 0xc000, 1);                  /* its small processor is held at its start line */
    put(g, 0xa01c, 63u << 23);          /* its clock right now: 1050 MHz */
    put(g, 0x145998, 0x00060715);       /* slowest, usual and fastest speed */
    put(g, 0x46000, 0x0c000000 | 0x2a2); /* the screen side's clock as after switching on */
    if (g->screen) { put(g, PCH_IRQ, 1 << 21); put(g, 0xc2014, 1 << 2); }
    for (i = 0; i < 5; i++) put(g, 0x64000 + i * 0x100, 0x80);
    for (i = 0; i < 16; i++) put(g, 0xc5010 + i * 4, 1 << 4 | 1 << 12);
    if (g->laptop) {
        put(g, PCH_IRQ, get(g, PCH_IRQ) | 1 << 24);
        put(g, 0x64000, get(g, 0x64000) | 1);
        panel_reset(&g->panel);
        write_letter(memory_region_get_ram_ptr(&g->letter), 1);
    }
    bios_settings(g);
}

static void pawintel_realize(PCIDevice *pci, Error **errp)
{
    PawIntel *g = PAWINTEL(pci);
    Object *o = OBJECT(g);
    qemu_edid_info info = { .vendor = "PAW", .name = "Pretend screen", .prefx = 1920, .prefy = 1080, .maxx = 1920, .maxy = 1080, .refresh_rate = 60000 };

    g->r = g_malloc0(2 * REGS);
    pci_config_set_device_id(pci->config, g->id);
    pci_config_set_interrupt_pin(pci->config, 1);
    memory_region_init_io(&g->bar0, o, &pawintel_ops, g, "pawintel-registers", 2 * REGS);
    memory_region_init_io(&g->bar2, o, &window_ops, g, "pawintel-window", WINDOW);
    memory_region_init_io(&g->bar4, o, &window_ops, g, "pawintel-ports", 64);
    memory_region_init_ram(&g->stolen, o, "pawintel-stolen", STOLEN_SIZE, &error_fatal);
    memory_region_add_subregion_overlap(get_system_memory(), STOLEN, &g->stolen, 1);
    memory_region_init_ram(&g->letter, o, "pawintel-letter", LETTER_SIZE, &error_fatal);
    memory_region_add_subregion_overlap(get_system_memory(), LETTER, &g->letter, 1);
    pci_register_bar(pci, 0, PCI_BASE_ADDRESS_MEM_TYPE_64, &g->bar0);
    pci_register_bar(pci, 2, PCI_BASE_ADDRESS_MEM_TYPE_64 | PCI_BASE_ADDRESS_MEM_PREFETCH, &g->bar2);
    pci_register_bar(pci, 4, PCI_BASE_ADDRESS_SPACE_IO, &g->bar4);
    if (msi_init(pci, 0xac, 1, false, false, errp)) return;
    qemu_edid_generate(g->edid, sizeof(g->edid), &info);
    panel_init(&g->panel);
    for (int c = 0; c < 2; c++) g->con[c] = graphic_console_init(DEVICE(pci), c, &screen_ops, g);
    g->clock = timer_new_ns(QEMU_CLOCK_VIRTUAL, frame, g);
    timer_mod(g->clock, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + FRAME);
    if (g->trace) g->log = fopen(g->trace, "w");
}

static const VMStateDescription pawintel_state = {
    .name = TYPE_PAWINTEL, .version_id = 1, .minimum_version_id = 1, .post_load = after_load,
    .fields = (VMStateField[]) { VMSTATE_PCI_DEVICE(pci, PawIntel), VMSTATE_END_OF_LIST() },
};
static Property pawintel_properties[] = {
    DEFINE_PROP_UINT16("id", PawIntel, id, 0x9bc4),
    DEFINE_PROP_BOOL("screen", PawIntel, screen, true),
    DEFINE_PROP_BOOL("laptop", PawIntel, laptop, false),
    DEFINE_PROP_BOOL("work", PawIntel, work, false),
    DEFINE_PROP_STRING("trace", PawIntel, trace),
    DEFINE_PROP_END_OF_LIST(),
};
/* The HDMI cable, while everything runs. In QEMU's monitor: qom-set /machine/peripheral/intel cable off */
static bool cable_get(Object *o, Error **e) { return PAWINTEL(o)->screen; }
static void cable_set(Object *o, bool on, Error **e)
{
    PawIntel *g = PAWINTEL(o);
    if (on == g->screen) return;
    g->screen = on;
    put(g, PCH_IRQ, on ? get(g, PCH_IRQ) | 1 << 21 : get(g, PCH_IRQ) & ~(1 << 21));
    put(g, 0xc2014, on ? 1 << 2 : 0);
    if (!(get(g, 0xc4030) & 1 << 4)) return;   /* nobody wants to hear of it */
    put(g, 0xc4030, get(g, 0xc4030) | 2);
    if (!(get(g, PCH_IRQ + 4) & 1 << 21)) put(g, PCH_IRQ + 8, get(g, PCH_IRQ + 8) | 1 << 21);
    ring_bell(g);
}

/* A BIOS lights the laptop's screen before any driver comes, out of the memory it set aside. Ours learns how from the driver:
 *   qom-set /machine/peripheral/intel bios save:FILE   while the driver shows a picture on the built-in screen
 *   qom-set /machine/peripheral/intel bios FILE        before the driver starts: lit like that, with coloured bands as the BIOS's picture */
static const uint32_t lit_parts[][2] = { { 0x42000, 0x44200 }, { 0x45000, 0x4ffff }, { 0x60000, 0x7ffff }, { 0xc2000, 0xc3fff }, { 0xc4030, 0xc403f }, { 0xc5000, 0xcffff }, { 0x138000, 0x13ffff } };
static char *bios_get(Object *o, Error **e) { return g_strdup(""); }
static void bios_set(Object *o, const char *name, Error **e)
{
    PawIntel *g = PAWINTEL(o);
    bool save = !strncmp(name, "save:", 5);
    FILE *f = fopen(save ? name + 5 : name, save ? "wb" : "rb");
    uint32_t i, p, stride, high;
    uint8_t *m = memory_region_get_ram_ptr(&g->stolen);

    if (!f) { error_setg(e, "no such file"); return; }
    for (i = 0; i < ARRAY_SIZE(lit_parts); i++) {
        uint8_t *at = g->r + lit_parts[i][0];
        size_t n = (lit_parts[i][1] - lit_parts[i][0]) & ~3u;
        if ((save ? fwrite(at, 1, n, f) : fread(at, 1, n, f)) != n) error_setg(e, "the file is too short");
    }
    if ((save ? fwrite(&g->panel, sizeof(g->panel), 1, f) : fread(&g->panel, sizeof(g->panel), 1, f)) != 1) error_setg(e, "the file is too short");
    fclose(f);
    if (save) return;
    for (p = 0; p < PIPES && !(pipe_on(g, p) && panel_pipe(g) == p); p++) ;
    if (p == PIPES) { error_setg(e, "the built-in screen isn't lit in there"); return; }
    stride = (get(g, 0x70188 + p * 0x1000) & 0x3ff) * 64;
    high = (get(g, 0x70190 + p * 0x1000) >> 16 & 0x1fff) + 1;
    put(g, 0x7019c + p * 0x1000, 0);
    put(g, 0x701ac + p * 0x1000, 0);
    for (i = 0; i < stride * high; i += 4) stl_le_p(m + i, (i / stride / 60 & 1 ? 0xffc040 : 0x2060c0) + (i % stride / 4 >> 5));
    for (i = 0; i < DIV_ROUND_UP(stride * high, 4096); i++) stq_le_p(g->r + GGTT + i * 8, (STOLEN + i * 4096ull) | 1);
}

static void pawintel_class_init(ObjectClass *c, void *data)
{
    DeviceClass *d = DEVICE_CLASS(c);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(c);

    k->realize = pawintel_realize;
    k->vendor_id = 0x8086;
    k->device_id = 0x9bc4;
    k->revision = 5;
    k->class_id = PCI_CLASS_DISPLAY_OTHER; /* not VGA, so that QEMU's own card stays the first screen */
    d->reset = pawintel_reset;
    d->vmsd = &pawintel_state;
    device_class_set_props(d, pawintel_properties);
    object_class_property_add_bool(c, "cable", cable_get, cable_set);
    object_class_property_add_str(c, "bios", bios_get, bios_set);
    set_bit(DEVICE_CATEGORY_DISPLAY, d->categories);
}
static const TypeInfo pawintel_info = {
    .name = TYPE_PAWINTEL, .parent = TYPE_PCI_DEVICE, .instance_size = sizeof(PawIntel), .class_init = pawintel_class_init,
    .interfaces = (InterfaceInfo[]) { { INTERFACE_CONVENTIONAL_PCI_DEVICE }, { } },
};
static void pawintel_register(void) { type_register_static(&pawintel_info); }
type_init(pawintel_register)
