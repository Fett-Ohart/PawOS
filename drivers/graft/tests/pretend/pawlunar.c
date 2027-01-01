/*
 * pawlunar: a pretend newer Intel graphics chip for QEMU, to try Linux's xe driver without a real one. Ours, GPL-2.0-or-later.
 *
 * It plays the part of Lunar Lake (2024 laptops): two groups of engines (3D and video), each with a small processor (GuC) that
 * takes the driver's orders through letter boxes in memory and starts the engines. Intel's firmware for it is looked at but
 * never run; what it would answer is written down here. The engines do the orders that report back, copy and fill, but don't draw.
 * It shows its picture on a laptop's built-in screen, and on HDMI with screen=on.
 * What must answer how was read in Linux's own xe and i915 drivers. pawintel.c is its older sister.
 *
 *   -device pawlunar,addr=2[,id=0x64a0][,screen=on][,trace=FILE]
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

#define TYPE_PAWLUNAR "pawlunar"
OBJECT_DECLARE_SIMPLE_TYPE(PawLunar, PAWLUNAR)

#define REGS (8 * MiB)
#define GGTT REGS               /* the second half of the first window: one entry for each page the chip sees */
#define OWN_SIZE (128 * MiB)    /* the memory a BIOS sets aside: its first 8 MB belong to the page table */
#define FRAME (NANOSECONDS_PER_SECOND / 60)
#define LETTER 0xa5000000u      /* what the BIOS wrote down for the driver */
#define PIPES 4
#define MEDIA 0x380000          /* the video group's registers are the 3D group's, moved up */

typedef struct { bool known, on; uint8_t class; uint32_t lrca; bool waits; } Context;
typedef struct {                /* what the small processor of a group knows */
    bool talks;
    uint32_t orders_desc, orders, orders_n, news_desc, news, news_n;
    Context c[65536];
} Guc;

struct PawLunar {
    PCIDevice pci;
    MemoryRegion bar0, own, letter;
    uint8_t *r;                 /* registers, then the page table */
    uint16_t id;
    char *trace;
    FILE *log;
    uint16_t bells[2][32];      /* interrupts that wait to be read: two banks, one line for each engine */
    Guc *guc[2];
    bool working;
    QEMUTimer *clock;
    int64_t frame_start;
    bool screen;
    PawPanel panel;
    uint8_t edid[128];
    uint32_t edid_at, edid_left;
    uint8_t phy[6][2][4096];    /* registers inside the part that drives each socket, two lanes each */
    QemuConsole *con[2]; /* the built-in screen and HDMI. In QEMU's monitor: screendump FILE intel 1 */
};

static uint32_t get(PawLunar *g, uint32_t a) { return ldl_le_p(g->r + a); }
static void put(PawLunar *g, uint32_t a, uint32_t v) { stl_le_p(g->r + a, v); }
static uint64_t ticks(void) { return qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) * 12 / 625; } /* 19.2 MHz */

/* ---- Interrupts ---- */

#define TILE 0x190008
#define MASTER 0x190010
#define BANK(n) (0x190018 + (n) * 4)

#define SCREENS 0x44200         /* the screen side: status, mask, what happened, wanted, in groups of four */
#define PIPE_IRQ(p) (0x44400 + 0x10 * (p))
#define PORT_IRQ 0x44440
#define MISC_IRQ 0x44460
#define PCU_IRQ 0x444e0
#define GSE_IRQ 0x444f0
#define PCH_IRQ 0xc4000
#define PICA_IRQ 0x16fe50

static uint32_t screens(PawLunar *g)
{
    uint32_t v = 0;
    int p;
#define P(group, bits) if (get(g, (group) + 8) & get(g, (group) + 12)) v |= (bits)
    for (p = 0; p < PIPES; p++) P(PIPE_IRQ(p), 1u << (16 + p));
    P(PORT_IRQ, 1 << 20); P(PICA_IRQ, 1 << 21); P(MISC_IRQ, 1 << 22); P(PCH_IRQ, 1 << 23); P(PCU_IRQ, 1 << 30);
#undef P
    return v;
}
static uint32_t pending(PawLunar *g)
{
    uint32_t v = 0;
    if (get(g, BANK(0))) v |= 1;
    if (get(g, BANK(1))) v |= 2;
    if ((get(g, SCREENS) & 0x80000000) && screens(g)) v |= 1 << 16;
    return v;
}
static void ring_bell(PawLunar *g)
{
    bool now = (get(g, TILE) & 0x80000000) && pending(g);
    if (msi_enabled(&g->pci)) { if (now) msi_notify(&g->pci, 0); } else pci_set_irq(&g->pci, now);
}
static void happened(PawLunar *g, int bank, int line, uint16_t what)
{
    g->bells[bank][line] |= what;
    put(g, BANK(bank), get(g, BANK(bank)) | 1u << line);
    ring_bell(g);
}
static void seen(PawLunar *g, uint32_t group, uint32_t bits) /* something on the screen side */
{
    bits &= ~get(g, group + 4);
    if (!bits) return;
    put(g, group + 8, get(g, group + 8) | bits);
    ring_bell(g);
}
static uint32_t who_rang(int bank, int line) /* instance and class of the engine behind a line */
{
    if (bank == 0) {
        if (line == 0) return 0;
        if (line >= 4 && line < 8) return (line - 4) << 20 | 5 << 16;
        if (line == 15) return 3 << 16;
        if (line == 31) return 6 << 20 | 4 << 16;
        if (line == 24) return 16 << 20 | 4 << 16;
        return 4 << 16;
    }
    return line < 8 ? line << 20 | 1 << 16 : (31 - line) << 20 | 2 << 16;
}

/* ---- Memory as the chip sees it ---- */

static void dma(PawLunar *g, uint64_t entry, uint32_t off, void *buf, uint32_t n, bool out) /* a page table entry says where */
{
    uint64_t a = (entry & 0x3ffffffff000ull) + off;
    if (entry & 2) {            /* the chip's own memory */
        uint8_t *p = memory_region_get_ram_ptr(&g->own);
        if (a + n > OWN_SIZE) return;
        if (out) memcpy(p + a, buf, n); else memcpy(buf, p + a, n);
    } else {
        pci_dma_rw(&g->pci, a, buf, n, out ? DMA_DIRECTION_FROM_DEVICE : DMA_DIRECTION_TO_DEVICE, MEMTXATTRS_UNSPECIFIED);
    }
}
typedef struct { uint32_t base; int gt, bank, line, class; } Engine;
static const Engine engines[] = {
    { 0x2000, 0, 0, 0, 0 }, { 0x22000, 0, 0, 15, 3 }, { 0x1a000, 0, 0, 4, 4 }, { 0x1c0000, 1, 1, 0, 1 }, { 0x1c8000, 1, 1, 31, 2 },
    { 0x11a000, 1, 0, 31, 5 },  /* letters to the security processor */
}; /* the class is the small processor's way of counting */
typedef struct { PawLunar *g; const Engine *e; uint64_t top; uint64_t page, entry; uint64_t ring; } Work;

static bool where(Work *j, uint64_t a, bool own, uint64_t *entry, uint32_t *off)
{
    uint64_t e = j->top & ~2ull;
    int s;
    *off = a & 0xfff;
    if (!own) {
        if (a >> 12 >= REGS / 8) return false;
        *entry = ldq_le_p(j->g->r + GGTT + (a >> 12) * 8);
        return *entry & 1;
    }
    if (j->page == a >> 12 && j->entry) { *entry = j->entry; return true; }
    for (s = 48; s >= 12; s -= 9) {
        uint64_t up = e;
        dma(j->g, up, (a >> s & 511) * 8, &e, 8, false);
        e = le64_to_cpu(e);
        if (!(e & 1)) return false;
        e = (e & ~2ull) | (e >> 10 & 2); /* here bit 1 means that writing is allowed, and bit 11 says "own memory" */
        if ((s == 21 || s == 30) && (e & 0x80)) { /* a big page */
            uint64_t in = a & ((1ull << s) - 1) & ~0xfffull;
            e = (e & ~(((1ull << s) - 1) & ~0xfffull)) + in;
            break;
        }
        if (s == 21 && (e & 0x40)) { /* the last table has pages of 64 KB */
            uint64_t table = e;
            dma(j->g, table, (a >> 16 & 31) * 8, &e, 8, false);
            e = le64_to_cpu(e);
            if (!(e & 1)) return false;
            e = (((e & ~2ull) | (e >> 10 & 2)) & ~0xf000ull) + (a & 0xf000);
            break;
        }
    }
    j->page = a >> 12; j->entry = *entry = e;
    return true;
}
static bool move(Work *j, uint64_t a, bool own, void *buf, uint64_t n, bool out)
{
    while (n) {
        uint64_t e, part = MIN(n, 4096 - (a & 0xfff));
        uint32_t off;
        if (!where(j, a, own, &e, &off)) {
            if (j->g->log) fprintf(j->g->log, "NOWHERE %" PRIx64 " %s\n", a, own ? "own" : "global");
            return false;
        }
        dma(j->g, e, off, buf, part, out);
        a += part; buf = (uint8_t *)buf + part; n -= part;
    }
    return true;
}
static uint32_t word(Work *j, uint64_t a, bool own) { uint32_t v = 0; move(j, a, own, &v, 4, false); return le32_to_cpu(v); }
static void store(Work *j, uint64_t a, bool own, uint64_t v, int n) { v = cpu_to_le64(v); move(j, a, own, &v, n, true); }

/* ---- The engines ---- */

static void copy_rows(Work *j, uint64_t to, uint64_t from, uint32_t to_step, uint32_t from_step, uint32_t w, uint32_t h, int fill)
{
    uint8_t *row = g_malloc(w);
    uint32_t y;
    if (fill >= 0) memset(row, fill, w);
    for (y = 0; y < h; y++) {
        if (fill < 0 && !move(j, from + (uint64_t)y * from_step, true, row, w, false)) break;
        if (!move(j, to + (uint64_t)y * to_step, true, row, w, true)) break;
    }
    g_free(row);
}

#define HECI 0x116000
static void security(Work *j, uint64_t in, uint32_t in_size, uint64_t out, uint32_t out_size)
{
    uint8_t m[256] = { 0 };     /* a letter's head is 36 bytes */
    uint32_t n;
    if (in_size < 40 || out_size < 256 || !move(j, in, false, m, MIN(in_size, sizeof(m)), false)) return;
    n = MIN(in_size, sizeof(m));
    if (m[4] == 7) {            /* which version are you? */
        n = 36 + 20;
        m[39] = 0; stw_le_p(m + 40, 104); stw_le_p(m + 42, 1); stw_le_p(m + 44, 0);
    } else if (m[4] == 17) {
        n = 36 + 16;
        if (m[40] == 0x3f) put(j->g, HECI + 0xc68, 1 << 19); /* the video firmware is fine */
        stl_le_p(m + 44, 0); stl_le_p(m + 48, 0);
    }
    stl_le_p(m + 24, n); stl_le_p(m + 28, 0); stl_le_p(m + 32, 0);
    move(j, out, false, m, n, true);
}

/* Follows a list of orders. Says false when it must wait: the driver's flag isn't there yet */
static bool orders(Work *j, uint64_t at, uint64_t *stop, uint64_t end, uint32_t size, bool own, int deep)
{
    PawLunar *g = j->g;
    uint64_t base = size ? j->ring : 0; /* a ring needn't start at a multiple of its size */
    uint32_t n = 0;
    int fuel = 1 << 20, dull = 0;
#define W(i) word(j, size ? base + ((at + (i) * 4 - base) & (size - 1)) : at + (i) * 4, own)
#define A(i) (W(i) | (uint64_t)W((i) + 1) << 32)
    while (fuel-- && (!size || at != end)) {
        uint32_t c = W(0), k;
        if (c) dull = 0; else if (dull++ > 1000) return true; /* nothing but zeros: no list at all */
        if (g->log) fprintf(g->log, "%*sX %05x %08" PRIx64 " %08x %08x %08x %08x\n", deep * 2, "", j->e->base, at, c, W(1), W(2), W(3));
        if (c >> 29 == 0) {     /* orders to the engine itself */
            uint32_t op = c >> 23 & 63;
            bool mine = !(c & 1 << 22);
            n = op < 0x10 ? 1 : (c & (op == 0x26 ? 0x3f : op == 0x20 ? 0x3ff : 0xff)) + 2;
            switch (op) {
            case 0x02: happened(g, j->e->bank, j->e->line, 1); break;
            case 0x0a: if (deep) return true; break; /* end of the batch */
            case 0x1c: {        /* wait for a flag */
                uint32_t have, want = W(1);
                bool ok;
                if (c & 1 << 16) break;
                have = word(j, A(2), mine);
                switch (c >> 12 & 7) {
                case 0: ok = have > want; break;
                case 1: ok = have >= want; break;
                case 2: ok = have < want; break;
                case 3: ok = have <= want; break;
                case 4: ok = have == want; break;
                default: ok = have != want; break;
                }
                if (!ok) { if (stop) *stop = at; return false; }
                break;
            }
            case 0x20: {        /* store numbers */
                uint64_t to = A(1);
                for (k = 3; k < n; k++, to += 4) store(j, to, mine, W(k), 4);
                break;
            }
            case 0x22:          /* load registers */
                for (k = 1; k + 1 < n; k += 2) {
                    uint32_t a = (W(k) & 0x7ffffc) + (c & 1 << 19 ? j->e->base : 0);
                    if (a < REGS && a < 0x40000) put(g, a + (j->e->gt ? MEDIA : 0), W(k + 1));
                }
                break;
            case 0x24: {
                uint32_t a = (W(1) & 0x7ffffc) + (c & 1 << 19 ? j->e->base : 0);
                uint32_t v = (a & 0xfff) == 0x358 ? ticks() : (a & 0xfff) == 0x35c ? ticks() >> 32 : (a & 0xfff) == 0x3a8 ? ticks() : get(g, a);
                store(j, A(2), mine, v, 4);
                break;
            }
            case 0x2e: { uint32_t v = word(j, A(3), mine); store(j, A(1), !(c & 1 << 21), v, 4); break; }
            case 0x26:          /* flush, and maybe write */
                if (c >> 14 & 3) {
                    uint64_t a = (W(1) & ~7u) | (uint64_t)W(2) << 32;
                    uint64_t v = (c >> 14 & 3) == 3 ? ticks() : n > 4 ? A(3) : W(3);
                    bool index = c & 1 << 21;
                    if (index) a = (get(g, j->e->base + 0x80) & ~0xfffu) + (a & 0xff8);
                    store(j, a, !(W(1) & 4) && !index, v, n > 4 || (c >> 14 & 3) == 3 ? 8 : 4);
                }
                if (c & 1 << 8) happened(g, j->e->bank, j->e->line, 1 << 4);
                break;
            case 0x31: {        /* another list, from there on or in between */
                uint64_t to = A(1) & ~3ull;
                bool theirs = c & 1 << 8;
                if (deep) { at = to; own = theirs; j->entry = 0; continue; }
                if (!orders(j, to, NULL, 0, 0, theirs, deep + 1)) { if (stop) *stop = at; return false; }
                break;
            }
            }
        } else if (c >> 29 == 3 && (c >> 24 & 31) == 0x1a && !(c >> 16 & 0xff)) { /* the 3D engine's flush */
            uint32_t f = W(1);
            n = (c & 0xff) + 2;
            if (f >> 14 & 3) store(j, A(2), !(f & 1 << 24), (f >> 14 & 3) == 3 ? ticks() : A(4), 8);
            if (f & 1 << 8) happened(g, j->e->bank, j->e->line, 1 << 4);
        } else if (c >> 29 == 3 && (c >> 27 & 3) == 1) {
            n = 1;              /* the one-word ones: PIPELINE_SELECT and its kind */
            if ((c >> 24 & 7) == 0 && (c >> 16 & 0xff) == 2) n = (c & 0xff) + 2;
        } else if (c >> 29 == 2 && j->e->class == 5) { /* the security processor */
            n = (c & 0xff) + 2;
            if ((c >> 22 & 0x7f) == 1) put(g, HECI + 0xc40, 1 << 9 | 5); /* its firmware: taken, never run */
            else security(j, A(1), W(3), A(4), W(6));
        } else if (c >> 29 == 2) { /* the copying engine */
            n = (c & 0xff) + 2;
            switch (c >> 22 & 0x7f) {
            case 0x5a: {
                uint64_t from = A(5), to = A(7);
                if (c & 1 << 19) copy_rows(j, to, from, 256, 256, 256, W(1) + 1, -1);
                else if (c & 1 << 17) copy_rows(j, to, from, W(4) + 1, W(3) + 1, W(1) + 1, W(2) + 1, -1);
                else copy_rows(j, to, from, 0, 0, W(1) + 1, 1, -1);
                break;
            }
            case 0x5b: copy_rows(j, A(4), 0, W(3) + 1, 0, W(1) + 1, c & 1 << 17 ? W(2) + 1 : 1, W(6) >> 24); break;
            case 0x42: copy_rows(j, A(4), A(8), W(1) & 0xffff, W(7) & 0xffff, (W(3) & 0xffff) * 4, W(3) >> 16, -1); break;
            }
        } else {
            n = (c & 0xff) + 2;
        }
        at += (uint64_t)n * 4;
        if (size) at = base + ((at - base) & (size - 1));
        if (stop) *stop = at;
    }
#undef W
#undef A
    return true;
}

static void run(PawLunar *g, int gt, int id)
{
    Context *c = &g->guc[gt]->c[id];
    uint32_t state = c->lrca + 4096, start, head, tail, ctl, size, v;
    uint64_t stop;
    Work j = { g };
    int i;
    for (i = 0; i < ARRAY_SIZE(engines) && !(engines[i].gt == gt && engines[i].class == c->class); i++) ;
    if (i == ARRAY_SIZE(engines) || !c->known || !c->on) return;
    j.e = &engines[i];
#define R(i) word(&j, state + (i) * 4, false)
    head = R(5) & 0x1ffffc; tail = R(7) & 0x1ffff8; start = R(9) & ~0xfffu; ctl = R(11);
    j.top = ((uint64_t)R(0x31) << 32 | R(0x33)) & ~2ull;
    if (R(0x33) & 2) j.top |= 2;
#undef R
    if (!(ctl & 1)) return;
    size = (ctl & 0x1ff000) + 4096;
    if (g->log) fprintf(g->log, "RUN %05x context %d at %x head %x tail %x start %x tables %" PRIx64 "\n", j.e->base, id, c->lrca, head, tail, start, j.top);
    put(g, j.e->base + 0x80, c->lrca);
    j.ring = start; stop = start + head;
    c->waits = !orders(&j, start + head, &stop, start + (tail & (size - 1)), size, false, 0);
    v = stop - start;
    store(&j, state + 5 * 4, false, v, 4);
    store(&j, state + 0x23 * 4, false, ticks(), 4);
}

/* ---- The small processor ---- */

static uint32_t ggtt_word(PawLunar *g, uint32_t a) { Work j = { g }; return word(&j, a, false); }
static void ggtt_store(PawLunar *g, uint32_t a, uint32_t v) { Work j = { g }; store(&j, a, false, v, 4); }

static void news(PawLunar *g, int gt, uint32_t fence, const uint32_t *w, int n) /* a letter to the driver */
{
    Guc *u = g->guc[gt];
    uint32_t tail = ggtt_word(g, u->news_desc + 4);
    int i;
    if (!u->talks || !u->news_n) return;
    if (g->log) fprintf(g->log, "NEWS%d fence %x: %08x %08x %08x\n", gt, fence, w[0], n > 1 ? w[1] : 0, n > 2 ? w[2] : 0);
    ggtt_store(g, u->news + tail * 4, fence << 16 | n);
    for (i = 0; i < n; i++) ggtt_store(g, u->news + (tail + 1 + i) % u->news_n * 4, w[i]);
    ggtt_store(g, u->news_desc + 4, (tail + 1 + n) % u->news_n);
    happened(g, 0, gt ? 24 : 25, 1 << 15);
}
static void event(PawLunar *g, int gt, uint32_t what, uint32_t a, uint32_t b, int n)
{
    uint32_t w[3] = { 9u << 28 | what, a, b };
    news(g, gt, 0, w, n + 1);
}

static const uint32_t parts_list[] = { /* what the chip has, for programs: name, length, number */
    1, 1, 2,        /* slices, at most */
    70, 1, 8,       /* subslices, at most */
    2, 1, 4,        /* subslices in one */
    3, 1, 8,        /* execution units in one */
};

static uint32_t asked(PawLunar *g, int gt, const uint32_t *w, int n) /* does it, gives the number for the answer */
{
    Guc *u = g->guc[gt];
    uint32_t v = n > 1 ? w[1] : 0;
    int i;

    if (g->log) { fprintf(g->log, "ASKED%d", gt); for (i = 0; i < n; i++) fprintf(g->log, " %08x", w[i]); fputc('\n', g->log); }
    switch (w[0] & 0xffff) {
    case 0x0508:                                /* where the letter boxes are */
        switch (v >> 16) {
        case 0x902: u->orders = w[2]; break;
        case 0x903: u->orders_desc = w[2]; break;
        case 0x904: u->orders_n = w[2] / 4; break;
        case 0x905: u->news = w[2]; break;
        case 0x906: u->news_desc = w[2]; break;
        case 0x907: u->news_n = w[2] / 4; break;
        }
        return 1;
    case 0x4509: u->talks = v & 1; return 0;
    case 0x4100:
        if (n > 3 && w[3]) for (i = 0; i < ARRAY_SIZE(parts_list); i++) ggtt_store(g, v + i * 4, parts_list[i]);
        return sizeof(parts_list);
    case 0x4000: put(g, (gt ? MEDIA : 0) + 0xc1dc, 1); return 0; /* the video firmware is fine */
    case 0x4502:
        if (n > 11) u->c[w[2] & 0xffff] = (Context){ .known = true, .class = w[3], .lrca = w[10] & 0xfffff000 };
        return 0;
    case 0x4503: u->c[v & 0xffff].known = u->c[v & 0xffff].on = false; event(g, gt, 0x4600, v, 0, 1); return 0;
    case 0x1001:
        u->c[v & 0xffff].on = n > 2 && w[2];
        run(g, gt, v & 0xffff);
        event(g, gt, 0x1002, v, n > 2 ? w[2] : 0, 2);
        return 0;
    case 0x1000: run(g, gt, v & 0xffff); return 0;
    case 0x7000: case 0x7002: event(g, gt, 0x7001, v, 0, 1); return 0;
    case 0x7003: event(g, gt, 0x7004, v, 0, 1); return 0;
    case 0x3003:                                /* its keeper of speeds */
        if (n > 2 && (v >> 8 == 0 || v >> 8 == 5)) {
            ggtt_store(g, w[2] + 4, 3);         /* running */
            ggtt_store(g, w[2] + 128, 1);
            ggtt_store(g, w[2] + 132, 8 << 24 | 0x28 << 16 | 8 << 8 | 0x28);
        }
        return 0;
    }
    return 0;
}
static void read_mail(PawLunar *g, int gt)
{
    Guc *u = g->guc[gt];
    uint32_t flags = gt ? 0x190310 : 0x190240, w[256], head, tail;
    int i, n;

    if (!(get(g, flags) & 0x80000000) && (get(g, flags) & 0xffff)) { /* asked at the door, before there are letter boxes */
        for (i = 0; i < 4; i++) { w[i] = get(g, flags + i * 4); put(g, flags + i * 4, 0); }
        put(g, flags, 0xf0000000 | asked(g, gt, w, 4));
        return;
    }
    if (!u->talks || g->working) return;
    g->working = true;
    while ((head = ggtt_word(g, u->orders_desc)) != (tail = ggtt_word(g, u->orders_desc + 4)) && tail < u->orders_n) {
        uint32_t h = ggtt_word(g, u->orders + head * 4);
        n = h & 0xff;
        if (!n) { ggtt_store(g, u->orders_desc, (head + 1) % u->orders_n); continue; } /* filled up to the end */
        for (i = 0; i < n; i++) w[i] = ggtt_word(g, u->orders + (head + 1 + i) % u->orders_n * 4);
        ggtt_store(g, u->orders_desc, (head + 1 + n) % u->orders_n);
        i = asked(g, gt, w, n);
        if (!(w[0] >> 28 & 7)) { w[0] = 0xf0000000 | i; news(g, gt, h >> 16, w, 1); }
    }
    g->working = false;
}
static void forget(PawLunar *g, int gt) /* its small processor starts over */
{
    memset(g->guc[gt], 0, sizeof(Guc));
    put(g, (gt ? MEDIA : 0) + 0xc000, 1);
}

/* ---- The wire to the screen that asks what it is (GMBUS) ---- */

#define GMBUS 0xc5100
static void gmbus(PawLunar *g, uint32_t v)
{
    uint32_t who = v >> 1 & 0x7f, n = v >> 16 & 0x1ff;
    if (v & 0x80000000) { put(g, GMBUS + 8, 0); return; }
    if (!(v & 1 << 30)) return;
    if (v & 7 << 25) {
        if ((v & 1 << 25) || (v & 1 << 26)) {
            if (!g->screen || (get(g, GMBUS) & 31) != 2 || who != 0x50) { put(g, GMBUS + 8, 1 << 10); return; } /* nobody there */
            if (v & 1 << 26) g->edid_at = v >> 8 & 0xff;
            if (v & 1) g->edid_left = n; else g->edid_at = get(g, GMBUS + 12) & 0xff;
            put(g, GMBUS + 8, 1 << 11 | 1 << 14 | 1 << 9);
        }
        if (v & 1 << 27) put(g, GMBUS + 8, 1 << 11 | 1 << 14);
    }
}
static uint32_t gmbus_data(PawLunar *g)
{
    uint32_t v = 0;
    int i;
    for (i = 0; i < 4 && g->edid_left; i++, g->edid_left--) v |= (uint32_t)g->edid[g->edid_at++ & 127] << (i * 8);
    return v;
}

/* ---- The sockets: each has its registers, a side wire and a part that drives the cable ---- */

#define SOCKETS 0x16f200        /* four round ones, then the built-in screen (4) and HDMI (5) */
static bool socket_write(PawLunar *g, uint32_t a, uint32_t v)
{
    uint32_t n = (a - SOCKETS) >> 9, b = a & ~0x1ffu, o = a & 0x1ff, old = get(g, a);
    if (a < SOCKETS || n > 5) return false;
    switch (o) {
    case 0x00:
        v = (v & ~(1u << 28 | 1 << 24 | 1 << 4 | 1 << 7)) | (old & 1 << 7) | 1 << 24 | (v >> 1 & 1 << 28) | (v >> 1 & 1 << 4);
        break;
    case 0x04: v = (v & ~(3u << 28 | 3 << 24)) | (v >> 2 & 3 << 28); break; /* "change your power", done */
    case 0x60: v = (v & ~0x55040000u) | (v >> 1 & 0x55040000); break;       /* clocks: asked for is given */
    case 0x10:                                  /* the side wire */
        old &= ~v & (1u << 30 | 1 << 28 | 1 << 25);
        v = (v & ~(1u << 30 | 1 << 28 | 1 << 25 | 1 << 18)) | old | (v >> 1 & 1 << 18);
        if (v & 0x80000000) {
            uint8_t m[20], r[20] = { 0 };
            uint32_t i, out;
            if (n != 4) { v = (v & 0x7fffffff) | 1 << 30 | 1 << 28; break; } /* nobody answers */
            for (i = 0; i < 20; i++) m[i] = get(g, b + 0x14 + (i & ~3)) >> (24 - (i & 3) * 8);
            out = panel_answer(&g->panel, m, v >> 20 & 31, r);
            for (i = 0; i < 20; i += 4) put(g, b + 0x14 + i, r[i] << 24 | r[i + 1] << 16 | r[i + 2] << 8 | r[i + 3]);
            v = (v & ~(0x80000000u | 31 << 20)) | 1 << 30 | out << 20;
        }
        break;
    case 0x40: case 0x44:                       /* letters to the part that drives the cable */
        if (v & 1u << 31) {
            uint8_t *r = &g->phy[n][(o - 0x40) / 4][v & 0xfff];
            int what = v >> 27 & 15;
            if (what == 3) put(g, a + 8, 1u << 31 | 4 << 27 | *r << 16);
            else { *r = v >> 16; if (what == 2) put(g, a + 8, 1u << 31 | 5 << 27); }
        }
        v &= ~(1u << 31 | 1 << 15);
        break;
    case 0x48: case 0x4c: v = old & ~v; break;
    }
    put(g, a, v);
    return true;
}

/* ---- Registers ---- */

static bool pipe_on(PawLunar *g, int p) { return get(g, 0x70008 + p * 0x1000) & 0x80000000; }


static uint32_t reg_read(PawLunar *g, uint32_t a)
{
    switch (a) {
    case TILE: return (get(g, a) & 0x80000000) | (pending(g) ? 1 : 0);
    case MASTER: return pending(g);
    case SCREENS: return (get(g, a) & 0x80000000) | screens(g);
    case GMBUS + 12: return gmbus_data(g);
    case 0x70000: case 0x71000: case 0x72000: case 0x73000: { /* which line is being shown */
        int p = (a - 0x70000) >> 12;
        uint32_t lines = (get(g, 0x6000c + p * 0x1000) >> 16 & 0x1fff) + 1;
        return pipe_on(g, p) ? (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - g->frame_start) * lines / FRAME % lines : 0;
    }
    case 0x60544: case 0x61544: case 0x62544: case 0x63544: return get(g, a) | 1 << 25; /* the cable is awake */
    }
    if (a < 0x24000 || (a >= 0x1c0000 && a < 0x1c9000)) {
        uint32_t low = a & 0xfff;
        if (low == 0x358 || low == 0x3a8) return ticks();
        if (low == 0x35c) return ticks() >> 32;
    }
    return get(g, a);
}

static bool group_write(PawLunar *g, int gt, uint32_t a, uint32_t v) /* registers both groups have */
{
    uint32_t b = gt ? MEDIA : 0, old = get(g, b + a), masked = (old & ~(v >> 16)) | (v & v >> 16 & 0xffff);
    int ack = 0;

    if (a == 0xa188) ack = 0xdfc;               /* "stay awake", and it's awake */
    else if (a == 0xa278) ack = 0xd84;
    else if (a >= 0xa540 && a < 0xa560) ack = 0xd50 + a - 0xa540;
    else if (a >= 0xa560 && a < 0xa570) ack = 0xd70 + a - 0xa560;
    else if (a == 0xa618) ack = 0xdf8;
    if (ack) { put(g, b + a, masked); put(g, b + ack, masked); return true; }
    switch (a) {
    case 0x941c:                                /* "start over", done */
        if (v & 9) forget(g, gt);
        put(g, b + a, 0);
        return true;
    case 0xc314:                                /* firmware on its way in */
        if (v & 1 && v & 1 << 4) put(g, b + 0xc000, 2u << 30 | 0xf0 << 8 | 0x76 << 1);
        put(g, b + a, masked & ~1u);
        return true;
    case 0xcee8: case 0x4274: put(g, b + a, 0); return true;
    case 0xcf80: case 0xcf7c: put(g, b + a, v & ~0x41u); return true;
    case 0xc050: put(g, b + a, v | 1); return true; /* where its own memory is, settled */
    case 0xc340: put(g, b + a, v | 1); return true;
    case 0xc000: case 0xd8c: return true;
    }
    return false;
}

/* ---- Lists of changes to the screen side, which the chip carries out by itself at the right moment (DSB): three for each screen part ---- */

#define LIST(p, n) (0x70b00 + (p) * 0x1000 + (n) * 0x100)
static void reg_write(PawLunar *g, uint32_t a, uint32_t v);
static void changes(PawLunar *g, int p, int n, bool new_frame)
{
    uint32_t b = LIST(p, n), at = get(g, b + 0x2c), end = get(g, b + 4), i;

    if (!(get(g, b + 8) & 1)) return;           /* nothing to do */
    if (get(g, b + 8) & 1 << 28 && !new_frame) return; /* starts with a new frame */
    put(g, b + 8, get(g, b + 8) & ~(1u << 28));
    while (at < end) {
        uint32_t v = ggtt_word(g, at), o = ggtt_word(g, at + 4), a = o & 0xfffff, have, keep = 0;
        at += 8;
        put(g, b + 0x2c, at);
        switch (o >> 24) {
        case 1:                                 /* write, all of it or only some bytes */
            for (i = 0; i < 4; i++) if (!(o >> 20 & 1u << i)) keep |= 0xffu << (i * 8);
            have = get(g, a);
            reg_write(g, a, (v & ~keep) | (have & keep));
            break;
        case 4: put(g, b + 8, get(g, b + 8) | 1 << 28); return; /* go on in the next frame */
        case 7:
            put(g, b + 0x28, get(g, b + 0x28) | 1);
            if (get(g, b + 0x28) & 1 << 16) seen(g, PIPE_IRQ(p), 1u << (13 + n));
            break;
        case 9:
            for (i = 0; i < v && i < 4096; i++) reg_write(g, a, ggtt_word(g, at + i * 4));
            at += (v + 1) / 2 * 8;
            break;
        }
    }
    put(g, b + 8, get(g, b + 8) & ~1u);
}

static void reg_write(PawLunar *g, uint32_t a, uint32_t v)
{
    int i;
    if (a < 0x40000 && group_write(g, 0, a, v)) return;
    if (a >= MEDIA && a < MEDIA + 0x40000 && group_write(g, 1, a - MEDIA, v)) return;
    switch (a) {
    case TILE: put(g, a, v & 0x80000000 ? 0x80000000 : get(g, a) & (v ? 0x80000000 : 0)); ring_bell(g); return;
    case MASTER: return;
    case 0xc4030: v = (v & 0xccccccccu) | (get(g, a) & ~v & 0x33333333); put(g, a, v); return; /* which cable moved, and whom to tell */
    case BANK(0): case BANK(1):
        i = a == BANK(1);
        for (int k = 0; k < 32; k++) if ((v & 1u << k) && !g->bells[i][k]) put(g, a, get(g, a) & ~(1u << k));
        return;
    case 0x190060: case 0x190064: put(g, a, 0); return;
    case 0x190070: case 0x190074:
        i = a == 0x190074;
        if (v) { int k = ctz32(v); put(g, 0x190060 + i * 4, 0x80000000 | who_rang(i, k) | g->bells[i][k]); g->bells[i][k] = 0; }
        return;
    case 0x101010:                              /* the whole chip starts over */
        if (v & 0x80000000) { forget(g, 0); forget(g, 1); put(g, HECI + 0xc40, 0); put(g, HECI + 0xc68, 0); put(g, MEDIA + 0xc1dc, 0); put(g, 0x101018, get(g, 0x101018) | 0x80000000); }
        put(g, a, v & 0x7fffffff);
        return;
    case 0x101018: put(g, a, get(g, a) & ~v); return;
    case 0x138124: put(g, a, v & 0x7fffffff); return; /* questions to the power chip */
    case 0x60818: case 0x61818: case 0x62818: case 0x63818: put(g, a, get(g, a) & ~v); return;
    case PIPE_IRQ(0) + 8: case PIPE_IRQ(1) + 8: case PIPE_IRQ(2) + 8: case PIPE_IRQ(3) + 8: case PORT_IRQ + 8:
    case MISC_IRQ + 8: case PCU_IRQ + 8: case GSE_IRQ + 8: case PCH_IRQ + 8: case PICA_IRQ + 8: put(g, a, get(g, a) & ~v); ring_bell(g); return;
    case SCREENS: put(g, a, v & 0x80000000); ring_bell(g); return;
    case PCH_IRQ: case PICA_IRQ: case 0x42000: case 0x510a0: case 0x10100c: return; /* only to read */
    case 0x45400: case 0x45404: case 0x45450: case 0x45454: v &= 0xaaaaaaaa; v |= v >> 1; put(g, a & ~4u, 0); break; /* power for a part of the chip */
    case 0x45008: case 0x44fe8: case 0x44300: case 0x44304: case 0x16fe04: v = (v & 0xbfffffff) | (v & 0x80000000) >> 1; break;
    case 0x45234: v &= 0x7fffffff; break;       /* wishes to the power chip, granted */
    case 0x46070: v = (v & ~(1u << 30 | 1 << 22)) | (v & 0x80000000) >> 1 | (v & 1 << 23) >> 1; break; /* the screen side's clock */
    case 0x64000: case 0x64100: case 0x64200: case 0x64300: case 0x64400: case 0x64500: case 0x64600: {
        uint32_t n = (a - 0x64000) >> 8, s = SOCKETS + 0x200 * (n < 2 ? 4 + n : n >= 3 ? n - 3 : 0);
        put(g, s, v & 0x80000000 ? get(g, s) & ~(1u << 7) : get(g, s) | 1 << 7);
        v = (v & ~(1u << 28)) | (v >> 1 & 1 << 28);
        break;
    }
    case 0x70008: case 0x71008: case 0x72008: case 0x73008: v = (v & ~(1u << 30)) | (v & 0x80000000) >> 1; break;
    case 0x7019c: case 0x7119c: case 0x7219c: case 0x7319c:
        if (g->log) fprintf(g->log, "PICTURE of screen part %c begins at %" PRIx64 "\n", 'A' + (a >> 12 & 3), ldq_le_p(g->r + GGTT + (v >> 12) * 8));
        break;
    case GMBUS + 4: put(g, a, v); gmbus(g, v); return;
#define EACH(o) case LIST(0, 0) + (o): case LIST(0, 1) + (o): case LIST(0, 2) + (o): case LIST(1, 0) + (o): case LIST(1, 1) + (o): case LIST(1, 2) + (o): \
    case LIST(2, 0) + (o): case LIST(2, 1) + (o): case LIST(2, 2) + (o): case LIST(3, 0) + (o): case LIST(3, 1) + (o): case LIST(3, 2) + (o)
    EACH(0x28): put(g, a, (v & 0x3f0000) | (get(g, a) & 0x3f & ~v)); return;
    EACH(8): put(g, a, v & ~1u); return;
    EACH(4):
        put(g, a, v);
        if (get(g, a + 4) & 0x80000000) { put(g, a + 4, get(g, a + 4) | 1); put(g, a + 0x28, get(g, a - 4)); changes(g, (a - 0x70000) >> 12, (a >> 8 & 15) - 11, false); }
        return;
    case GMBUS + 8: return;
    case 0xc7204: put(g, 0xc7200, v & 1 ? 0x80000008 : 0); break; /* the panel's power */
    }
    if (socket_write(g, a, v)) return;
    put(g, a, v);
    if (a >= 0x44400 && a < 0x44500) ring_bell(g);
    if (a == 0x1901f0) read_mail(g, 0);
    if (a == 0x190304) read_mail(g, 1);
}

static uint64_t pawlunar_read(void *o, hwaddr a, unsigned size)
{
    PawLunar *g = o;
    uint64_t v;
    if (a >= GGTT) return size == 8 ? ldq_le_p(g->r + a) : extract64(ldq_le_p(g->r + (a & ~7ull)), (a & 7) * 8, size * 8);
    v = size == 8 ? reg_read(g, a) | (uint64_t)reg_read(g, a + 4) << 32 : extract32(reg_read(g, a & ~3u), (a & 3) * 8, size * 8);
    if (g->log) fprintf(g->log, "R %06x %" PRIx64 "\n", (uint32_t)a, v);
    return v;
}
static void pawlunar_write(void *o, hwaddr a, uint64_t v, unsigned size)
{
    PawLunar *g = o;
    if (a >= GGTT) { if (size == 8) stq_le_p(g->r + a, v); else if (size == 4) stl_le_p(g->r + a, v); return; }
    if (g->log) fprintf(g->log, "W %06x %" PRIx64 "\n", (uint32_t)a, v);
    if (size == 8) { reg_write(g, a, v); reg_write(g, a + 4, v >> 32); }
    else if (size == 4) reg_write(g, a, v);
    else reg_write(g, a & ~3u, deposit32(get(g, a & ~3u), (a & 3) * 8, size * 8, v));
}
static const MemoryRegionOps pawlunar_ops = {
    .read = pawlunar_read, .write = pawlunar_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 }, .impl = { .min_access_size = 1, .max_access_size = 8 },
};

/* ---- The clock and the screen ---- */

static void frame(void *o) /* 60 times a second */
{
    PawLunar *g = o;
    int gt, i, p;

    g->frame_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    for (p = 0; p < PIPES; p++) {
        uint32_t b = p * 0x1000, bits = 1;
        if (!pipe_on(g, p)) continue;
        put(g, 0x70040 + b, get(g, 0x70040 + b) + 1);
        for (i = 0; i < 4; i++) {
            uint32_t s = 0x7019c + b + i * 0x100;
            if (get(g, s + 0x10) != get(g, s)) { put(g, s + 0x10, get(g, s)); bits |= 1u << (3 + i); if (!i) put(g, 0x70044 + b, get(g, 0x70044 + b) + 1); }
        }
        seen(g, PIPE_IRQ(p), bits);
        for (i = 0; i < 3; i++) changes(g, p, i, true);
    }
    for (gt = 0; gt < 2; gt++) if (g->guc[gt]->talks && !g->working) for (i = 0; i < 65536; i++) if (g->guc[gt]->c[i].waits) run(g, gt, i);
    timer_mod(g->clock, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + FRAME);
}
static void show(void *o)
{
    PawLunar *g = o;
    Work j = { g };
    int c, p, y, w, h;

    for (c = 0; c < 2; c++) {
        QemuConsole *con = g->con[c];
        DisplaySurface *s;
        /* whatever isn't the built-in screen is HDMI */
        for (p = 0; p < PIPES && !(pipe_on(g, p) && (get(g, 0x70180 + p * 0x1000) & 0x80000000) && ((get(g, 0x60400 + p * 0x1000) >> 27 & 15) != 1) == c); p++) ;
        if (p == PIPES) {
            qemu_console_resize(con, 640, 480);
            s = qemu_console_surface(con);
            memset(surface_data(s), 0, surface_stride(s) * surface_height(s));
        } else {
            uint32_t b = p * 0x1000, size = get(g, 0x70190 + b), surf = get(g, 0x701ac + b) & ~0xfffu, stride = (get(g, 0x70188 + b) & 0x3ff) * 64;
            w = (size & 0x1fff) + 1; h = (size >> 16 & 0x1fff) + 1;
            qemu_console_resize(con, w, h);
            s = qemu_console_surface(con);
            for (y = 0; y < h; y++) move(&j, surf + (uint64_t)y * stride, false, surface_data(s) + y * surface_stride(s), MIN(stride, w * 4), false);
        }
        dpy_gfx_update_full(con);
    }
}
static const GraphicHwOps screen_ops = { .gfx_update = show };

static void bios_settings(PawLunar *g) { pci_set_long(g->pci.config + 0xfc, LETTER); }
static int after_load(void *o, int version) /* a snapshot of an older build brings the older letter along */
{
    write_letter(memory_region_get_ram_ptr(&((PawLunar *)o)->letter), 2);
    bios_settings(o);
    return 0;
}

static void pawlunar_reset(DeviceState *d)
{
    PawLunar *g = PAWLUNAR(d);
    int i;

    memset(g->r, 0, 2 * REGS);
    memset(g->bells, 0, sizeof(g->bells));
    forget(g, 0); forget(g, 1);
    for (i = 0; i < 2; i++) {
        uint32_t b = i ? MEDIA : 0;
        put(g, b + 0xd8c, 20u << 22 | (i ? 0 : 4) << 14 | 4); /* what kind of 3D, what kind of video: Xe2, second try */
        put(g, b + 0xd00, 1 << 3 | 3 << 1);     /* its clock: 19.2 MHz */
        put(g, b + 0xfd0, 1);                   /* nobody else is choosing a part right now */
        put(g, b + 0x9120, 1 << 2);             /* a chip from the shop, not a sample */
        put(g, b + 0x9114, 1 << 16);            /* one computing engine */
        put(g, b + 0x9118, 0xf << 16 | 0xf | 0xff << 4);
        put(g, b + 0x913c, 0xff); put(g, b + 0x9144, 0xff); put(g, b + 0x9134, 0xff);
        put(g, b + 0x9140, 1 << 16 | 1);        /* one engine that reads videos, one that makes them nicer */
    }
    for (i = 0; i < ARRAY_SIZE(engines); i++) { put(g, engines[i].base + 0x54, 100); put(g, engines[i].base + 0x23c, 33); } /* how long an engine waits before it naps */
    put(g, 0x3ee054, 100); put(g, 0x3ee23c, 33); /* the copying engine for the system itself, never used here */
    put(g, 0x108040, 2 << 8 | 3 << 6);          /* 64 MB set aside, 8 MB of page table */
    put(g, 0xc60, 84);                          /* its clock right now: 1400 MHz */
    put(g, 0x1082c0, 3 << 7);
    put(g, 0x138000, 8 << 16 | 0x28); put(g, 0x138020, 8 << 16 | 0x28);
    put(g, 0x138008, 0x18); put(g, 0x13800c, 0x10); put(g, 0x138028, 0x18); put(g, 0x13802c, 0x10);
    put(g, 0x510a0, 20u << 22 | 4);             /* what kind of screen side: Xe2 too */
    put(g, 0x10100c, 1 << 9);                   /* yes, it has one */
    put(g, 0x42000, 0xffffffff);                /* power reached every part */
    put(g, 0x51004, 2u << 29);                  /* its clock: 38.4 MHz */
    put(g, 0x45700, 2 << 0 | 2 << 4 | 1 << 8);  /* LPDDR5 memory */
    put(g, 0x45710, 0x00100190); put(g, 0x45714, 0x00200810);
    put(g, 0x45780, 0x000a0004); put(g, 0x45784, 0x00200010); put(g, 0x45788, 0x00400030); put(g, 0x4578c, 10);
    put(g, 0xc7200, 0);
    for (i = 0; i < 6; i++) put(g, SOCKETS + i * 0x200, 1 << 24 | 1 << 7);
    memset(g->phy, 0, sizeof(g->phy));
    put(g, PCH_IRQ, 1 << 16 | (g->screen ? 1 << 17 : 0));
    panel_reset(&g->panel);
    write_letter(memory_region_get_ram_ptr(&g->letter), 2);
    bios_settings(g);
}

static void pawlunar_realize(PCIDevice *pci, Error **errp)
{
    PawLunar *g = PAWLUNAR(pci);
    Object *o = OBJECT(g);
    qemu_edid_info info = { .vendor = "PAW", .name = "Pretend screen", .prefx = 1920, .prefy = 1080, .maxx = 1920, .maxy = 1080, .refresh_rate = 50000 }; /* 60 would need a faster cable than the driver trusts it with */

    g->r = g_malloc0(2 * REGS);
    g->guc[0] = g_new0(Guc, 1); g->guc[1] = g_new0(Guc, 1);
    pci_config_set_device_id(pci->config, g->id);
    pci_config_set_interrupt_pin(pci->config, 1);
    memory_region_init_io(&g->bar0, o, &pawlunar_ops, g, "pawlunar-registers", 2 * REGS);
    memory_region_init_ram(&g->own, o, "pawlunar-own", OWN_SIZE, &error_fatal);
    memory_region_init_ram(&g->letter, o, "pawlunar-letter", PAW_LETTER_SIZE, &error_fatal);
    memory_region_add_subregion_overlap(get_system_memory(), LETTER, &g->letter, 1);
    qemu_edid_generate(g->edid, sizeof(g->edid), &info);
    panel_init(&g->panel);
    pci_register_bar(pci, 0, PCI_BASE_ADDRESS_MEM_TYPE_64, &g->bar0);
    pci_register_bar(pci, 2, PCI_BASE_ADDRESS_MEM_TYPE_64 | PCI_BASE_ADDRESS_MEM_PREFETCH, &g->own);
    if (msi_init(pci, 0xac, 1, true, false, errp)) return;
    for (int c = 0; c < 2; c++) g->con[c] = graphic_console_init(DEVICE(pci), c, &screen_ops, g);
    g->clock = timer_new_ns(QEMU_CLOCK_VIRTUAL, frame, g);
    timer_mod(g->clock, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + FRAME);
    if (g->trace) g->log = fopen(g->trace, "w");
}

static const VMStateDescription pawlunar_state = {
    .name = TYPE_PAWLUNAR, .version_id = 1, .minimum_version_id = 1, .post_load = after_load,
    .fields = (VMStateField[]) { VMSTATE_PCI_DEVICE(pci, PawLunar), VMSTATE_END_OF_LIST() },
};
static Property pawlunar_properties[] = {
    DEFINE_PROP_UINT16("id", PawLunar, id, 0x64a0),
    DEFINE_PROP_BOOL("screen", PawLunar, screen, false),
    DEFINE_PROP_STRING("trace", PawLunar, trace),
    DEFINE_PROP_END_OF_LIST(),
};
/* The HDMI cable, while everything runs. In QEMU's monitor: qom-set /machine/peripheral/intel cable off */
static bool cable_get(Object *o, Error **e) { return PAWLUNAR(o)->screen; }
static void cable_set(Object *o, bool on, Error **e)
{
    PawLunar *g = PAWLUNAR(o);
    if (on == g->screen) return;
    g->screen = on;
    put(g, PCH_IRQ, on ? get(g, PCH_IRQ) | 1 << 17 : get(g, PCH_IRQ) & ~(1 << 17));
    if (!(get(g, 0xc4030) & 8 << 4)) return;   /* nobody wants to hear of it */
    put(g, 0xc4030, get(g, 0xc4030) | 2 << 4);
    if (!(get(g, PCH_IRQ + 4) & 1 << 17)) put(g, PCH_IRQ + 8, get(g, PCH_IRQ + 8) | 1 << 17);
    ring_bell(g);
}

static void pawlunar_class_init(ObjectClass *c, void *data)
{
    DeviceClass *d = DEVICE_CLASS(c);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(c);

    k->realize = pawlunar_realize;
    k->vendor_id = 0x8086;
    k->device_id = 0x64a0;
    k->revision = 4;
    k->class_id = PCI_CLASS_DISPLAY_OTHER; /* not VGA, so that QEMU's own card stays the first screen */
    d->reset = pawlunar_reset;
    d->vmsd = &pawlunar_state;
    device_class_set_props(d, pawlunar_properties);
    object_class_property_add_bool(c, "cable", cable_get, cable_set);
    set_bit(DEVICE_CATEGORY_DISPLAY, d->categories);
}
static const TypeInfo pawlunar_info = {
    .name = TYPE_PAWLUNAR, .parent = TYPE_PCI_DEVICE, .instance_size = sizeof(PawLunar), .class_init = pawlunar_class_init,
    .interfaces = (InterfaceInfo[]) { { INTERFACE_CONVENTIONAL_PCI_DEVICE }, { } },
};
static void pawlunar_register(void) { type_register_static(&pawlunar_info); }
type_init(pawlunar_register)
