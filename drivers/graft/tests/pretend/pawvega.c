/*
 * pawvega: a pretend AMD "Picasso" (the Vega 8 inside a Ryzen 5 3550H) for QEMU, to rehearse Linux's amdgpu without a real chip.
 * Ours, GPL-2.0-or-later. It doesn't paint 3D pictures. It answers what the driver asks while it starts: the memory set aside for the chip, page
 * tables, the security processor (PSP) that takes the firmware, the power processor (SMU), the interrupt ring, the command
 * processor's queues (graphics, KIQ, compute) and the copy engine (SDMA). How they answer was read in Linux's own driver.
 * Firmware isn't run, only read and summed up, so that a wrong copy shows. The screen part is in pawvega_screen.h. Video (VCN) isn't here.
 *
 *   -device pawvega[,vram=2048][,carve=0x3c0000000][,trace=FILE][,names=FILE][,lose=N][,screens=0..2]
 *
 * vram: MB set aside. carve: where that memory lies in the PC's own addresses. trace: every register read and written.
 * names: "hexnumber name" per line. lose: every so many interrupts one never comes.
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
#include "exec/address-spaces.h"
#include "migration/vmstate.h"
#include "qom/object.h"
#include "hw/display/edid.h"
#include "ui/console.h"
#include "pawvega_regs.h"
#include "pawvega_dcn.h"
#include "pawpanel.h"

#define TYPE_PAWVEGA "pawvega"
OBJECT_DECLARE_SIMPLE_TYPE(PawVega, PAWVEGA)

#define REGS 0x20000
#define MQD 128 /* cp_mqd_base_addr_lo in the queue's description */
#define FB_BASE 0xF400000000ull

typedef struct { bool on; uint64_t base, report; uint32_t size, bell; uint64_t rptr, wptr; int me, pipe, queue; uint64_t stalls; const char *name; } Queue;

struct PawVega {
    PCIDevice pci;
    MemoryRegion io, bells, ports, vram, carve_alias, bar0;
    uint32_t r[REGS];
    GHashTable *smn, *seen;
    Queue gfx, kiq, kcq[16], sdma;
    int kcqs;
    uint32_t psp_done, smu_hi, smu_lo, ih_w;
    uint32_t vram_mb, lose;
    uint64_t carve, rings, lost_rings, faults, odds, jobs, copied, filled, fw_loads, draws;
    QEMUTimer *clock;
    char *trace, *names;
    char *name[REGS];
    FILE *log;
    PawPanel panel[2];
    QemuConsole *con[2];
    QEMUTimer *beam;
    uint32_t screens;
    int64_t frame_start;
    uint64_t flips, tiles;
    uint8_t aux[2][32], aux_at[2];
    bool flip[4], unplugged;
    uint32_t last_a, last_v, last_n; int last_w;
};

static const char *nm(PawVega *c, uint32_t a) { static char b[4][16]; static int i; if (a < REGS && c->name[a]) return c->name[a]; i = (i + 1) & 3; snprintf(b[i], 16, "%05x", a); return b[i]; }

static void say(PawVega *c, const char *f, ...)
{
    va_list l;
    if (!c->log) return;
    va_start(l, f); vfprintf(c->log, f, l); va_end(l); fflush(c->log);
}
#define odd(c, ...) do { if ((c)->odds++ < 200) { say(c, "ODD: " __VA_ARGS__); } } while (0)

/* Memory as the chip sees it. */
static bool where(PawVega *c, int vmid, uint64_t a, bool write, uint8_t **ram, uint64_t *phys, uint64_t *left)
{
    uint64_t size = (uint64_t)c->vram_mb * MiB, pte = 0, off;
    uint8_t *v = memory_region_get_ram_ptr(&c->vram);
    uint32_t ctl = c->r[R_VM_CONTEXT0_CNTL + vmid];
    uint64_t start, end, base;

    a &= 0xffffffffffffull; /* the page tables know 48 bits, the upper half of the addresses is written with ones in front */
    *left = 4096 - (a & 4095);
    if (vmid == 0 && a >= FB_BASE && a < FB_BASE + size) { *ram = v + (a - FB_BASE); return true; }
    start = ((uint64_t)c->r[R_VM_CONTEXT0_PAGE_TABLE_START_ADDR_HI32 + 2 * vmid] << 32 | c->r[R_VM_CONTEXT0_PAGE_TABLE_START_ADDR_LO32 + 2 * vmid]) << 12;
    end = ((uint64_t)c->r[R_VM_CONTEXT0_PAGE_TABLE_END_ADDR_HI32 + 2 * vmid] << 32 | c->r[R_VM_CONTEXT0_PAGE_TABLE_END_ADDR_LO32 + 2 * vmid]) << 12;
    base = (uint64_t)c->r[R_VM_CONTEXT0_PAGE_TABLE_BASE_ADDR_HI32 + 2 * vmid] << 32 | c->r[R_VM_CONTEXT0_PAGE_TABLE_BASE_ADDR_LO32 + 2 * vmid];
    if (!(ctl & 1) || a < start || a > end + 4095) goto fault;
    {
        int depth = (ctl >> 1) & 3, block = ((ctl >> 3) & 15) + 9, lvl;
        uint64_t rel = (a - start) >> 12, entry = base;
        for (lvl = depth; lvl >= 0; lvl--) {
            uint64_t table = entry & 0x0000fffffffff000ull, i;
            int shift = lvl == 0 ? 0 : block + 9 * (lvl - 1);
            i = rel >> shift;
            if (lvl != depth) i &= lvl == 0 ? (1ull << block) - 1 : 511;
            if (!(entry & 1)) goto fault;
            table += i * 8;
            if (entry & 2) pci_dma_read(&c->pci, table, &pte, 8);
            else {
                if (table < c->carve || table + 8 > c->carve + size) { odd(c, "page table outside the chip's memory: %" PRIx64 "\n", table); goto fault; }
                memcpy(&pte, v + (table - c->carve), 8);
            }
            entry = pte;
            if (lvl && (pte & (1ull << 54))) { /* a directory entry that is already the page */
                uint64_t span = 1ull << (12 + shift);
                pte += ((rel << 12) & (span - 1)) & ~4095ull;
                break;
            }
        }
    }
    if (!(pte & 1)) goto fault;
    if (vmid && !(pte & (write ? 0x40 : 0x20))) odd(c, "vmid %d: page %" PRIx64 " isn't allowed to be %s (%" PRIx64 ")\n", vmid, a, write ? "written" : "read", pte);
    off = (pte & 0x0000fffffffff000ull) + (a & 4095);
    if (pte & 2) { *ram = NULL; *phys = off; return true; }
    if (off < c->carve || off >= c->carve + size) { odd(c, "entry points outside the chip's memory: %" PRIx64 " for %" PRIx64 "\n", pte, a); goto fault; }
    *ram = v + (off - c->carve);
    return true;
fault:
    if (c->faults++ < 50) say(c, "PAGE FAULT: vmid %d address %" PRIx64 " %s, entry %" PRIx64 "\n", vmid, a, write ? "write" : "read", pte);
    return false;
}

static bool mem(PawVega *c, int vmid, uint64_t a, void *p, uint64_t n, bool write)
{
    uint8_t *b = p;
    while (n) {
        uint8_t *ram; uint64_t phys = 0, left;
        if (!where(c, vmid, a, write, &ram, &phys, &left)) { if (!write) memset(b, 0, n); return false; }
        left = MIN(left, n);
        if (ram) { if (write) memcpy(ram, b, left); else memcpy(b, ram, left); }
        else if (write) pci_dma_write(&c->pci, phys, b, left);
        else pci_dma_read(&c->pci, phys, b, left);
        a += left; b += left; n -= left;
    }
    return true;
}
static uint32_t rd(PawVega *c, int v, uint64_t a) { uint32_t x = 0; mem(c, v, a, &x, 4, false); return x; }
static void wr(PawVega *c, int v, uint64_t a, uint32_t x) { mem(c, v, a, &x, 4, true); }

/* The interrupt ring. Its address is one of the PC's own. */
static void tell(PawVega *c, int client, int src, int ring, int vmid, uint32_t data)
{
    uint32_t ctl = c->r[R_IH_RB_CNTL], e[8] = { client | src << 8 | ring << 16 | vmid << 24, 0, 0, 0, data };
    uint32_t bytes = 4u << ((ctl >> 1) & 31);
    uint64_t base = ((uint64_t)c->r[R_IH_RB_BASE_HI] << 40) | ((uint64_t)c->r[R_IH_RB_BASE] << 8);
    if (!(ctl & 1)) { odd(c, "interrupt %d/%d while the ring is off\n", client, src); return; }
    if (((ctl >> 28) & 7) != 1) odd(c, "interrupt ring in memory space %d\n", (ctl >> 28) & 7);
    pci_dma_write(&c->pci, base + c->ih_w, e, 32);
    c->ih_w = (c->ih_w + 32) & (bytes - 1);
    c->r[R_IH_RB_WPTR] = c->ih_w;
    if (ctl & (1 << 8)) pci_dma_write(&c->pci, (uint64_t)c->r[R_IH_RB_WPTR_ADDR_HI] << 32 | c->r[R_IH_RB_WPTR_ADDR_LO], &c->ih_w, 4);
    if (!(ctl & (1 << 17))) return;
    c->rings++;
    if (c->lose && c->rings % c->lose == 0) { c->lost_rings++; return; }
    if (msi_enabled(&c->pci)) msi_notify(&c->pci, 0);
    else { pci_set_irq(&c->pci, 1); }
}

static uint32_t reg_read(PawVega *c, uint32_t a);
static void reg_write(PawVega *c, uint32_t a, uint32_t v);

static bool compare(uint32_t f, uint32_t v, uint32_t ref) { switch (f) { case 0: return true; case 1: return v < ref; case 2: return v <= ref; case 3: return v == ref; case 4: return v != ref; case 5: return v >= ref; case 6: return v > ref; } return true; }

static uint32_t qread(PawVega *c, Queue *q, int vmid, uint64_t ib, uint64_t i) { return ib ? rd(c, vmid, ib + i * 4) : rd(c, 0, q->base + (i & (q->size - 1)) * 4); }

static void queue_start(PawVega *c, Queue *q, const char *name, uint64_t base, uint32_t size, uint64_t report, uint32_t bell)
{
    q->on = true; q->name = name; q->base = base; q->size = size; q->report = report; q->bell = bell; q->rptr = q->wptr = 0; q->stalls = 0;
    say(c, "queue %s starts: ring %" PRIx64 ", %u words, bell %u (me %d pipe %d queue %d)\n", name, base, size, bell, q->me, q->pipe, q->queue);
}

/* Command processor. Returns false when it has to wait. n words at i. */
static bool pm4(PawVega *c, Queue *q, int vmid, uint64_t ib, uint64_t i, uint64_t end)
{
    while (i < end) {
        uint32_t h = qread(c, q, vmid, ib, i), n = ((h >> 16) & 0x3fff) + 1, op = (h >> 8) & 255, k;
        uint32_t w[8];
        uint64_t a;
        if (h >> 30 == 2) { i++; if (!ib) q->rptr = i; continue; }
        if (h >> 30 != 3) { odd(c, "%s: word %08x at %" PRIu64 " is no command\n", q->name, h, i); return true; }
        if (op == 0x10 && n == 0x4000) { i++; if (!ib) q->rptr = i; continue; }
        for (k = 0; k < 8; k++) w[k] = k < n ? qread(c, q, vmid, ib, i + 1 + k) : 0;
        switch (op) {
        case 0x10: case 0x11: case 0x12: case 0x13: case 0x28: case 0x42: case 0x43: case 0x46: case 0x4a: case 0x58: case 0x59: case 0x8b: case 0x90: case 0x98: case 0xa0: break;
        case 0x22: case 0x2f: break;
        case 0x15: case 0x16: case 0x2d: case 0x27: c->draws++; break;
        case 0x33: case 0x3f:
            a = (uint64_t)w[1] << 32 | (w[0] & ~3u);
            c->jobs++;
            say(c, "%s: job at %" PRIx64 ", %u words, vmid %u\n", q->name, a, w[2] & 0xfffff, (w[2] >> 24) & 15);
            /* a job that leads on to the next one: same program, and there is no way back */
            if (a && !pm4(c, q, ib ? vmid : (w[2] >> 24) & 15, a, 0, w[2] & 0xfffff)) return false;
            if (ib && w[2] & (1 << 20)) return true;
            break;
        case 0x37: {
            uint32_t sel = (w[0] >> 8) & 15, m = n - 3;
            a = (uint64_t)w[2] << 32 | w[1];
            for (k = 0; k < m; k++) {
                uint32_t v = qread(c, q, vmid, ib, i + 4 + k), step = w[0] & (1 << 16) ? 0 : k;
                if (sel == 0) { say(c, "%s: ", q->name); reg_write(c, a + step, v); }
                else if (sel == 5 || sel == 1 || sel == 2) wr(c, vmid, a + step * 4, v);
                else if (sel != 8) odd(c, "WRITE_DATA to %u\n", sel); /* 8: notes for itself about an interrupted picture, in the program's own memory */
            }
            break; }
        case 0x3c: {
            uint32_t v;
            if (((w[0] >> 6) & 3) == 1) { reg_write(c, w[1], w[3]); v = reg_read(c, w[2]); w[3] &= w[4]; }
            else if (w[0] & 0x10) v = rd(c, vmid, (uint64_t)w[2] << 32 | (w[1] & ~3u));
            else v = reg_read(c, w[1]);
            if (!compare(w[0] & 7, v & w[4], w[3])) { if (q->stalls++ % 20000 == 0) say(c, "%s waits: %s %x/%x is %08x, wants %08x of %08x\n", q->name, w[0] & 0x10 ? "memory" : "register", w[1], w[2], v, w[3], w[4]); if (!ib) return false; }
            break; }
        case 0x40: {
            uint32_t ss = w[0] & 15, ds = (w[0] >> 8) & 15; uint64_t s = (uint64_t)w[2] << 32 | w[1], d = (uint64_t)w[4] << 32 | w[3], v;
            v = ss == 0 ? reg_read(c, s) : ss == 5 ? s : ss == 9 || ss == 6 ? qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 10 : rd(c, vmid, s);
            if (ds == 0) reg_write(c, d, v); else { wr(c, vmid, d, v); if (w[0] & (1 << 16)) wr(c, vmid, d + 4, ss == 1 || ss == 2 ? rd(c, vmid, s + 4) : v >> 32); }
            break; }
        case 0x49: {
            uint32_t ds = w[1] >> 29, is = (w[1] >> 24) & 7;
            a = (uint64_t)w[3] << 32 | w[2];
            if (ds == 1 || ds == 2) wr(c, vmid, a, w[4]);
            if (ds == 2) wr(c, vmid, a + 4, w[5]);
            if (ds == 3) { uint64_t t = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 10; wr(c, vmid, a, t); wr(c, vmid, a + 4, t >> 32); }
            say(c, "%s: done, %x to %" PRIx64 "%s\n", q->name, w[4], a, is ? ", interrupt" : "");
            if (is) tell(c, 0x14, 181, q->me << 2 | q->pipe | q->queue << 4, vmid, 0);
            break; }
        case 0x50: {
            uint64_t s = (uint64_t)w[2] << 32 | w[1], d = (uint64_t)w[4] << 32 | w[3]; uint32_t len = w[5] & 0x3ffffff, ss = (w[0] >> 29) & 3;
            if (((w[0] >> 20) & 3) == 2) { for (k = 0; k < len; k += 64) rd(c, vmid, s + k); break; } /* only reads ahead */
            for (k = 0; k < len; k += 4) wr(c, vmid, d + k, ss == 2 ? w[1] : rd(c, vmid, s + k));
            break; }
        case 0x69: case 0x76: case 0x79: case 0x7a: {
            uint32_t base = op == 0x69 ? 0xa000 : op == 0x76 ? 0x2c00 : 0xc000;
            for (k = 1; k < n; k++) if (base + (w[0] & 0xffff) + k - 1 < REGS) c->r[base + (w[0] & 0xffff) + k - 1] = qread(c, q, vmid, ib, i + 1 + k);
            break; }
        case 0xa2: {
            Queue *t; uint32_t m[200]; int me = w[0] & (1 << 18) ? 2 : 1;
            a = (uint64_t)w[3] << 32 | w[2];
            if (!mem(c, 0, a, m, sizeof(m), false)) { odd(c, "MAP_QUEUES: no queue at %" PRIx64 "\n", a); break; }
            if (c->kcqs >= 16) c->kcqs = 0;
            t = &c->kcq[c->kcqs++];
            t->me = me; t->pipe = (w[0] >> 16) & 3; t->queue = (w[0] >> 13) & 7;
            queue_start(c, t, "compute", ((uint64_t)m[MQD + 9] << 32 | m[MQD + 8]) << 8, 2u << (m[MQD + 17] & 0x3f), (uint64_t)m[MQD + 12] << 32 | m[MQD + 11], (w[1] >> 2) & 0x3ffffff);
            break; }
        case 0xa3: {
            int j; uint32_t b = (w[1] >> 2) & 0x3ffffff;
            for (j = 0; j < 16; j++) if (c->kcq[j].on && c->kcq[j].bell == b) { c->kcq[j].on = false; say(c, "queue with bell %u stops\n", b); }
            break; }
        case 0xa4: wr(c, 0, (uint64_t)w[3] << 32 | w[2], w[4]); break;
        default: odd(c, "%s: command %02x with %u words isn't known here\n", q->name, op, n);
        }
        i += n + 1;
        if (!ib) q->rptr = i;
    }
    return true;
}

/* Copy engine. */
static bool sdma(PawVega *c, Queue *q, int vmid, uint64_t ib, uint64_t i, uint64_t end)
{
    while (i < end) {
        uint32_t h = qread(c, q, vmid, ib, i), op = h & 255, sub = (h >> 8) & 255, n = 1, k, w[10];
        uint64_t a;
        for (k = 1; k < 10; k++) w[k] = qread(c, q, vmid, ib, i + k);
        a = (uint64_t)w[2] << 32 | w[1];
        switch (op) {
        case 0: n = 1 + ((h >> 16) & 0x3fff); break;
        case 1: {
            uint64_t s = (uint64_t)w[4] << 32 | w[3], d = (uint64_t)w[6] << 32 | w[5]; uint32_t len = (w[1] & 0x3fffff) + 1, j; static uint8_t b[4096];
            n = 7;
            if (sub == 5) { n = 14; c->tiles++; break; } /* a piece of a picture stored in tiles: nothing is painted here anyway */
            if (sub) { odd(c, "copy of kind %u\n", sub); break; }
            say(c, "sdma: copy %" PRIx64 " to %" PRIx64 ", %u bytes, vmid %d\n", s, d, len, vmid);
            for (j = 0; j < len; j += 4096) { uint32_t m = MIN(4096, len - j); if (!mem(c, vmid, s + j, b, m, false) || !mem(c, vmid, d + j, b, m, true)) break; }
            c->copied += len; break; }
        case 2: n = 4 + (w[3] & 0xfffff) + 1; if (sub) odd(c, "write of kind %u\n", sub); for (k = 0; k + 4 < n; k++) wr(c, vmid, a + k * 4, qread(c, q, vmid, ib, i + 4 + k)); break;
        case 4: n = 6; c->jobs++; say(c, "sdma: job at %" PRIx64 ", %u words, vmid %u\n", a, w[3], (h >> 16) & 15); if (ib) odd(c, "job in a job\n"); else sdma(c, q, (h >> 16) & 15, a, 0, w[3] & 0xfffff); break;
        case 5: n = 4; wr(c, vmid, a, w[3]); say(c, "sdma: done, %x to %" PRIx64 "\n", w[3], a); break;
        case 6: n = 2; tell(c, 8, 224, 0, vmid, w[1]); break;
        case 8: {
            uint32_t v; n = 6;
            if (h & (1 << 26)) { reg_write(c, w[2] >> 2, w[3]); v = reg_read(c, w[1] >> 2); }
            else if (h & (1u << 31)) v = rd(c, vmid, a & ~3ull); else v = reg_read(c, w[1] >> 2);
            if (!compare((h >> 28) & 7, v & w[4], w[3])) { if (q->stalls++ % 20000 == 0) say(c, "sdma waits: %x/%x is %08x, wants %08x of %08x\n", w[1], w[2], v, w[3], w[4]); if (!ib) return false; }
            break; }
        case 9: n = 5; break;
        case 11: { uint32_t len = (w[4] & 0x3fffff) + 1; n = 5; for (k = 0; k < len; k += 4096) { static uint32_t b[1024]; uint32_t m = MIN(4096, len - k), j; for (j = 0; j < 1024; j++) b[j] = w[3]; if (!mem(c, vmid, a + k, b, m, true)) break; }
            c->filled += len; say(c, "sdma: fill %" PRIx64 " with %x, %u bytes\n", a, w[3], len); break; }
        case 12: { uint64_t f = (uint64_t)w[4] << 32 | w[3], v = (uint64_t)w[6] << 32 | w[5]; n = 10; for (k = 0; k <= (w[9] & 0x7ffff); k++, v += w[7]) { uint64_t x = v | f; mem(c, vmid, a + k * 8, &x, 8, true); } break; }
        case 13: { uint64_t t = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 10; n = 3; mem(c, vmid, a, &t, 8, true); break; }
        case 14: n = 3; say(c, "sdma: "); reg_write(c, w[1] & 0x3ffff, w[2]); break;
        case 15: n = 2; break;
        default: odd(c, "sdma: command %u isn't known here (at %" PRIu64 ")\n", op, i);
        }
        i += n;
        if (!ib) q->rptr = i;
    }
    return true;
}

static void work(PawVega *c, Queue *q, bool copy)
{
    uint64_t was = q->rptr;
    uint32_t p;
    if (!q->on || q->rptr >= q->wptr) return;
    if (q->wptr - q->rptr > q->size) { odd(c, "%s: %" PRIu64 " words in a ring of %u\n", q->name, q->wptr - q->rptr, q->size); q->rptr = q->wptr; return; }
    if (copy) sdma(c, q, 0, 0, q->rptr, q->wptr); else pm4(c, q, 0, 0, q->rptr, q->wptr);
    if (q->rptr == was) return;
    p = copy ? q->rptr << 2 : q->rptr;
    if (q->report) wr(c, 0, q->report, p);
    if (copy) { wr(c, 0, q->report + 4, q->rptr >> 30); c->r[R_SDMA0_GFX_RB_RPTR] = p; }
}

static void busy(void *o)
{
    PawVega *c = o; int i; bool left;
    work(c, &c->kiq, false); work(c, &c->gfx, false); work(c, &c->sdma, true);
    for (i = 0; i < 16; i++) work(c, &c->kcq[i], false);
    left = (c->kiq.on && c->kiq.rptr < c->kiq.wptr) || (c->gfx.on && c->gfx.rptr < c->gfx.wptr) || (c->sdma.on && c->sdma.rptr < c->sdma.wptr);
    for (i = 0; i < 16; i++) left |= c->kcq[i].on && c->kcq[i].rptr < c->kcq[i].wptr;
    if (left) timer_mod(c->clock, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 100 * SCALE_US);
}
static void soon(PawVega *c) { if (!timer_pending(c->clock)) timer_mod(c->clock, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 20 * SCALE_US); }

/* The security processor: takes the firmware. */
static void psp(PawVega *c, uint32_t w)
{
    uint64_t ring = (uint64_t)c->r[R_MP0_SMN_C2PMSG_70] << 32 | c->r[R_MP0_SMN_C2PMSG_69];
    uint32_t size = c->r[R_MP0_SMN_C2PMSG_71] / 4;
    static const char *const what[] = { "?", "load TA", "unload TA", "call TA", "load ASD", "set up TMR", "load firmware", "end TMR", "save", "VMR", "end VMR", "register" };
    if (!size) { odd(c, "PSP: no ring\n"); return; }
    while (c->psp_done != w) {
        uint32_t f[16], cmd[256], sum = 0, n, i, got = 0;
        uint64_t a;
        if (!mem(c, 0, ring + c->psp_done * 4, f, 64, false)) return;
        a = (uint64_t)f[1] << 32 | f[0];
        if (!mem(c, 0, a, cmd, 1024, false)) return;
        if (cmd[2] == 6 || cmd[2] == 1 || cmd[2] == 4) {
            uint64_t p = (uint64_t)cmd[8] << 32 | cmd[7]; uint8_t *b = g_malloc0(cmd[9] + 4);
            n = cmd[9]; if (n && n < 16 * MiB && mem(c, 0, p, b, n, false)) for (i = 0; i < n; i++) { sum = sum * 31 + b[i]; got |= b[i]; }
            g_free(b);
            if (p & 4095) odd(c, "PSP: firmware at %" PRIx64 " isn't at the start of a page\n", p);
            if (!got) odd(c, "PSP: the firmware is empty\n");
            say(c, "PSP: %s, kind %u, %u bytes at %" PRIx64 ", sum %08x\n", what[cmd[2]], cmd[2] == 6 ? cmd[10] : 0, n, p, sum);
            c->fw_loads++;
        } else say(c, "PSP: %s (%x) %x %x %x %x\n", cmd[2] < 12 ? what[cmd[2]] : "?", cmd[2], cmd[7], cmd[8], cmd[9], cmd[10]);
        cmd[0] = 0; cmd[1] = 1;
        mem(c, 0, a + 864, cmd, 8, true);
        wr(c, 0, (uint64_t)f[4] << 32 | f[3], f[5]);
        c->psp_done = (c->psp_done + 16) % size;
    }
}

/* The power processor. */
static void smu(PawVega *c, uint32_t m)
{
    uint32_t arg = c->r[R_MP1_SMN_C2PMSG_82], back = arg;
    switch (m) {
    case 2: back = 0x001e5200; break;
    case 3: back = 6; break;
    case 0x1a: c->smu_hi = arg; break;
    case 0x1b: c->smu_lo = arg; break;
    case 0x1c: { uint32_t t[40] = { 0 }, i; for (i = 0; i < 20; i++) { t[2 * i] = 400 + (i < 4 ? i * 200 : i < 12 ? (i - 4) * 100 : (i & 3) * 300); t[2 * i + 1] = 3000 + i * 10; } mem(c, 0, (uint64_t)c->smu_hi << 32 | c->smu_lo, t, sizeof(t), true); break; }
    case 0x2a: back = 700; break;
    case 0x2b: back = 1200; break;
    case 0x2c: back = 200; break;
    case 0x2d: back = 1200; break;
    case 0x3d: back = 0; break;
    }
    say(c, "SMU: message %02x (%x) answers %x\n", m, arg, back);
    c->r[R_MP1_SMN_C2PMSG_82] = back;
    c->r[R_MP1_SMN_C2PMSG_90] = 1;
}

#include "pawvega_screen.h"

static uint32_t reg_read(PawVega *c, uint32_t a)
{
    uint32_t v;
    if (a >= REGS) return 0;
    if (screen_read(c, a, &v)) return v;
    switch (a) {
    case 0x16600: return (47 * 8) << 21; /* THM_TCON_CUR_TMP: 47 degrees */
    case R_PCIE_DATA2: { gpointer v; if (g_hash_table_lookup_extended(c->smn, GUINT_TO_POINTER(c->r[R_PCIE_INDEX2]), NULL, &v)) return GPOINTER_TO_UINT(v); return 0; }
    case 1: { uint64_t p = ((uint64_t)c->r[6] << 31) | (c->r[0] & 0x7fffffff); if (c->r[0] & 0x80000000 && p < (uint64_t)c->vram_mb * MiB) return ldl_le_p((uint8_t *)memory_region_get_ram_ptr(&c->vram) + p); return p / 4 > 1 && p / 4 < REGS ? c->r[p / 4] : 0; }
    case R_GPU_HDP_FLUSH_DONE: return c->r[R_GPU_HDP_FLUSH_REQ];
    case R_RLC_GPU_CLOCK_COUNT_LSB: return qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 10;
    case R_RLC_GPU_CLOCK_COUNT_MSB: return (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 10) >> 32;
    case R_IH_RB_WPTR: return c->ih_w;
    case R_SDMA0_STATUS_REG: return 1;
    }
    if (a >= R_VM_INVALIDATE_ENG0_SEM && a < R_VM_INVALIDATE_ENG0_SEM + 18) return 1;
    if (a >= M_VM_INVALIDATE_ENG0_SEM && a < M_VM_INVALIDATE_ENG0_SEM + 18) return 1;
    return c->r[a];
}

static void reg_write(PawVega *c, uint32_t a, uint32_t v)
{
    if (a >= REGS) { odd(c, "register %x\n", a); return; }
    if (screen_write(c, a, v)) return;
    if (a >= R_VM_INVALIDATE_ENG0_REQ && a < R_VM_INVALIDATE_ENG0_REQ + 18) c->r[a - R_VM_INVALIDATE_ENG0_REQ + R_VM_INVALIDATE_ENG0_ACK] = v & 0xffff;
    if (a >= M_VM_INVALIDATE_ENG0_REQ && a < M_VM_INVALIDATE_ENG0_REQ + 18) c->r[a - M_VM_INVALIDATE_ENG0_REQ + M_VM_INVALIDATE_ENG0_ACK] = v & 0xffff;
    switch (a) {
    case R_RCC_CONFIG_MEMSIZE: case R_MC_VM_FB_OFFSET: case M_MC_VM_FB_OFFSET: case M_MC_VM_FB_LOCATION_BASE: case M_MC_VM_FB_LOCATION_TOP: say(c, "(kept) %s = %x\n", nm(c, a), v); return;
    case R_PCIE_DATA2: g_hash_table_insert(c->smn, GUINT_TO_POINTER(c->r[R_PCIE_INDEX2]), GUINT_TO_POINTER(v)); say(c, "SMN %x = %x\n", c->r[R_PCIE_INDEX2], v); return;
    case 1: { uint64_t p = ((uint64_t)c->r[6] << 31) | (c->r[0] & 0x7fffffff); if (c->r[0] & 0x80000000 && p < (uint64_t)c->vram_mb * MiB) stl_le_p((uint8_t *)memory_region_get_ram_ptr(&c->vram) + p, v); return; }
    case R_RLC_SAFE_MODE: v &= ~1u; break;
    case R_MP0_SMN_C2PMSG_64: say(c, "PSP: ring command %x\n", v); c->psp_done = 0; c->r[R_MP0_SMN_C2PMSG_67] = 0; v = 0x80000000; break;
    case R_MP0_SMN_C2PMSG_67: c->r[a] = v; psp(c, v); return;
    case R_MP1_SMN_C2PMSG_66: c->r[a] = v; smu(c, v); return;
    case R_MP1_SMN_C2PMSG_66 + 1: say(c, "SMU for the screen: message %x (%u)\n", v, c->r[a + 16]); c->r[a] = v; c->r[a + 24] = 1; return;
    case R_IH_RB_CNTL: if (v & (1u << 31)) c->ih_w &= ~1u; break;
    case R_IH_RB_WPTR: c->ih_w = v; break;
    case R_IH_RB_RPTR: if (!msi_enabled(&c->pci)) pci_set_irq(&c->pci, 0); break;
    case R_CP_HQD_ACTIVE:
        c->r[a] = v;
        if (v & 1) { c->kiq.me = (c->r[R_GRBM_GFX_CNTL] >> 2) & 3; c->kiq.pipe = c->r[R_GRBM_GFX_CNTL] & 3; c->kiq.queue = (c->r[R_GRBM_GFX_CNTL] >> 8) & 7;
            queue_start(c, &c->kiq, "kiq", ((uint64_t)c->r[R_CP_HQD_PQ_BASE_HI] << 32 | c->r[R_CP_HQD_PQ_BASE]) << 8, 2u << (c->r[R_CP_HQD_PQ_CONTROL] & 0x3f), (uint64_t)c->r[R_CP_HQD_PQ_RPTR_REPORT_ADDR_HI] << 32 | c->r[R_CP_HQD_PQ_RPTR_REPORT_ADDR], (c->r[R_CP_HQD_PQ_DOORBELL_CONTROL] >> 2) & 0x3ffffff);
        } else c->kiq.on = false;
        return;
    case R_CP_HQD_DEQUEUE_REQUEST: if (v & 7) { c->r[R_CP_HQD_ACTIVE] = 0; c->kiq.on = false; } break;
    case R_CP_ME_CNTL:
        c->r[a] = v;
        if (v & 0x15000000) c->gfx.on = false;
        else { c->gfx.me = 0;
            queue_start(c, &c->gfx, "gfx", ((uint64_t)c->r[R_CP_RB0_BASE_HI] << 32 | c->r[R_CP_RB0_BASE]) << 8, 2u << (c->r[R_CP_RB0_CNTL] & 0x3f), (uint64_t)c->r[R_CP_RB0_RPTR_ADDR_HI] << 32 | c->r[R_CP_RB0_RPTR_ADDR], (c->r[R_CP_RB_DOORBELL_CONTROL] >> 2) & 0x3ffffff); }
        return;
    case R_SDMA0_GFX_RB_CNTL:
        c->r[a] = v;
        if ((v & 1) && !c->sdma.on) queue_start(c, &c->sdma, "sdma", ((uint64_t)c->r[R_SDMA0_GFX_RB_BASE_HI] << 40) | ((uint64_t)c->r[R_SDMA0_GFX_RB_BASE] << 8), 1u << ((v >> 1) & 0x3f), (uint64_t)c->r[R_SDMA0_GFX_RB_RPTR_ADDR_HI] << 32 | c->r[R_SDMA0_GFX_RB_RPTR_ADDR_LO], (c->r[R_SDMA0_GFX_DOORBELL_OFFSET] >> 2) & 0x3ffffff);
        if (!(v & 1)) c->sdma.on = false;
        return;
    }
    c->r[a] = v;
}

static void trace(PawVega *c, bool w, uint32_t a, uint32_t v)
{
    if (!c->log) return;
    if (c->last_n && a == c->last_a && v == c->last_v && w == c->last_w) { c->last_n++; return; }
    if (c->last_n > 1) fprintf(c->log, "   ... %u times\n", c->last_n);
    c->last_a = a; c->last_v = v; c->last_w = w; c->last_n = 1;
    say(c, "%10.3f %s %s %08x\n", qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 1e6, w ? "W" : "R", nm(c, a), v);
}

static uint64_t io_read(void *o, hwaddr a, unsigned n) { PawVega *c = o; uint32_t v = reg_read(c, a >> 2); trace(c, false, a >> 2, v); return v; }
static void io_write(void *o, hwaddr a, uint64_t v, unsigned n) { PawVega *c = o; trace(c, true, a >> 2, v); reg_write(c, a >> 2, v); if ((a >> 2) == R_SDMA0_GFX_RB_WPTR || (a >> 2) == R_CP_RB0_WPTR) soon(c); }
static const MemoryRegionOps io_ops = { .read = io_read, .write = io_write, .endianness = DEVICE_LITTLE_ENDIAN, .valid = { 4, 4 }, .impl = { 4, 4 } };

static uint64_t bell_read(void *o, hwaddr a, unsigned n) { return 0; }
static void bell(void *o, hwaddr a, uint64_t v, unsigned n)
{
    PawVega *c = o; uint32_t b = a >> 2; int i; Queue *q = NULL;
    say(c, "bell %u: %" PRIx64 " (%u bytes)\n", b, v, n);
    if (b == (c->r[R_IH_DOORBELL_RPTR] & 0x3ffffff) && c->r[R_IH_DOORBELL_RPTR] & (1 << 28)) { c->r[R_IH_RB_RPTR] = v; if (v != c->ih_w && msi_enabled(&c->pci)) msi_notify(&c->pci, 0); return; }
    if (n == 4) odd(c, "bell %u rung with half a number\n", b);
    if (c->kiq.on && c->kiq.bell == b) q = &c->kiq;
    if (c->gfx.on && c->gfx.bell == b) q = &c->gfx;
    if (c->sdma.on && c->sdma.bell == b) { q = &c->sdma; v >>= 2; }
    for (i = 0; i < 16; i++) if (c->kcq[i].on && c->kcq[i].bell == b) q = &c->kcq[i];
    if (!q) { odd(c, "nobody listens to bell %u\n", b); return; }
    q->wptr = v; soon(c);
}
static const MemoryRegionOps bell_ops = { .read = bell_read, .write = bell, .endianness = DEVICE_LITTLE_ENDIAN, .valid = { 4, 8 }, .impl = { 4, 8 } };

static void hello(PCIDevice *p, Error **e)
{
    PawVega *c = PAWVEGA(p); uint64_t size = (uint64_t)c->vram_mb * MiB;
    if (c->trace) c->log = fopen(c->trace, "w");
    if (c->names) { FILE *f = fopen(c->names, "r"); unsigned a; char n[200]; while (f && fscanf(f, "%x %199s", &a, n) == 2) if (a < REGS) c->name[a] = g_strdup(n); if (f) fclose(f); }
    c->smn = g_hash_table_new(NULL, NULL);
    memory_region_init_ram_nomigrate(&c->vram, OBJECT(c), "pawvega.vram", size, e);
    memory_region_init_alias(&c->carve_alias, OBJECT(c), "pawvega.carve", &c->vram, 0, size);
    memory_region_add_subregion_overlap(get_system_memory(), c->carve, &c->carve_alias, 1);
    memory_region_init_alias(&c->bar0, OBJECT(c), "pawvega.bar0", &c->vram, 0, 256 * MiB);
    memory_region_init_io(&c->bells, OBJECT(c), &bell_ops, c, "pawvega.bells", 2 * MiB);
    memory_region_init_io(&c->ports, OBJECT(c), &bell_ops, c, "pawvega.ports", 256);
    memory_region_init_io(&c->io, OBJECT(c), &io_ops, c, "pawvega.registers", REGS * 4);
    pci_register_bar(p, 0, PCI_BASE_ADDRESS_MEM_TYPE_64 | PCI_BASE_ADDRESS_MEM_PREFETCH, &c->bar0);
    pci_register_bar(p, 2, PCI_BASE_ADDRESS_MEM_TYPE_64 | PCI_BASE_ADDRESS_MEM_PREFETCH, &c->bells);
    pci_register_bar(p, 4, PCI_BASE_ADDRESS_SPACE_IO, &c->ports);
    pci_register_bar(p, 5, PCI_BASE_ADDRESS_SPACE_MEMORY, &c->io);
    p->config[PCI_INTERRUPT_PIN] = 1;
    pcie_endpoint_cap_init(p, 0x64);
    msi_init(p, 0xa0, 2, true, false, e);
    c->clock = timer_new_ns(QEMU_CLOCK_VIRTUAL, busy, c);
    screen_init(c);
}

static void fresh(DeviceState *d)
{
    PawVega *c = PAWVEGA(d);
    memset(c->r, 0, sizeof(c->r)); g_hash_table_remove_all(c->smn);
    c->r[R_RCC_CONFIG_MEMSIZE] = c->vram_mb;
    c->r[R_RCC_DEV0_EPF0_STRAP0] = 1 << 24;
    c->r[R_MC_VM_FB_OFFSET] = c->r[M_MC_VM_FB_OFFSET] = c->carve >> 24;
    c->r[R_MC_VM_FB_LOCATION_BASE] = c->r[M_MC_VM_FB_LOCATION_BASE] = FB_BASE >> 24;
    c->r[R_MC_VM_FB_LOCATION_TOP] = c->r[M_MC_VM_FB_LOCATION_TOP] = (FB_BASE + (uint64_t)c->vram_mb * MiB - 1) >> 24;
    c->r[R_BIOS_SCRATCH_7] = 0x200; /* "the BIOS has already started the chip" */
    c->r[R_MP0_SMN_C2PMSG_33] = 0x80000000;
    c->r[R_MP0_SMN_C2PMSG_64] = 0x80000000;
    c->r[R_MP1_SMN_C2PMSG_90] = 1;
    c->r[R_PWR_MISC_CNTL_STATUS] = 2 << 1;
    c->r[R_GB_ADDR_CONFIG] = 0x24000042;
    c->r[R_CP_ME_CNTL] = 0x15000000;
    c->r[R_RLC_CNTL] = 1;
    c->r[R_RLC_GPM_STAT] = 0x6;
    memset(&c->gfx, 0, sizeof(Queue)); memset(&c->kiq, 0, sizeof(Queue)); memset(&c->sdma, 0, sizeof(Queue)); memset(c->kcq, 0, sizeof(c->kcq));
    c->kcqs = 0; c->ih_w = 0; c->psp_done = 0;
    screen_reset(c);
}

static Property settings[] = {
    DEFINE_PROP_UINT32("vram", PawVega, vram_mb, 2048), DEFINE_PROP_UINT64("carve", PawVega, carve, 0x3c0000000ull), DEFINE_PROP_UINT32("lose", PawVega, lose, 0), DEFINE_PROP_UINT32("screens", PawVega, screens, 1),
    DEFINE_PROP_STRING("trace", PawVega, trace), DEFINE_PROP_STRING("names", PawVega, names), DEFINE_PROP_END_OF_LIST() };

static void counters(Object *o)
{
    PawVega *c = PAWVEGA(o);
    object_property_add_bool(o, "unplugged", cable_get, cable_set);
    PCI_DEVICE(o)->cap_present |= QEMU_PCI_CAP_EXPRESS;
#define SHOW(x) object_property_add_uint64_ptr(o, #x, &c->x, OBJ_PROP_FLAG_READ)
    SHOW(rings); SHOW(lost_rings); SHOW(faults); SHOW(odds); SHOW(jobs); SHOW(copied); SHOW(filled); SHOW(fw_loads); SHOW(draws); SHOW(flips); SHOW(tiles);
}

/* Only the PCI part: a saved VM is one where no driver has touched the card yet. */
static const VMStateDescription saved = { .name = "pawvega", .version_id = 1, .minimum_version_id = 1, .fields = (VMStateField[]) { VMSTATE_PCI_DEVICE(pci, PawVega), VMSTATE_END_OF_LIST() } };

static void kind(ObjectClass *k, void *d)
{
    PCIDeviceClass *p = PCI_DEVICE_CLASS(k); DeviceClass *dc = DEVICE_CLASS(k);
    p->realize = hello; p->vendor_id = 0x1002; p->device_id = 0x15d8; p->revision = 0xc1; p->class_id = PCI_CLASS_DISPLAY_OTHER;
    p->subsystem_vendor_id = 0x1043; p->subsystem_id = 0x18f1;
    dc->reset = fresh; dc->vmsd = &saved; dc->desc = "Pretend AMD Picasso graphics"; device_class_set_props(dc, settings); set_bit(DEVICE_CATEGORY_DISPLAY, dc->categories);
}
static const TypeInfo info = { .name = TYPE_PAWVEGA, .parent = TYPE_PCI_DEVICE, .instance_size = sizeof(PawVega), .instance_init = counters, .class_init = kind,
    .interfaces = (InterfaceInfo[]) { { INTERFACE_PCIE_DEVICE }, { INTERFACE_CONVENTIONAL_PCI_DEVICE }, { } } };
static void reg(void) { type_register_static(&info); }
type_init(reg)
