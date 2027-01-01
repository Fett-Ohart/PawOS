/*
 * The part of pawgpu that takes orders (work=on). Ours, GPL-2.0-or-later. Written from what Linux's Nouveau and NVIDIA's own
 * published class headers say about a Turing card.
 *
 * It walks the card's page tables, reads the lists of work, does what the feeder itself does (wait, signal, ring the bell),
 * copies memory and reports back for the 3D, compute and copy units. It can't draw: orders for 3D are only remembered.
 * Its helper processors don't run NVIDIA's programs, they only say "done" the way the real programs do.
 */

/* ---- the card's own view of memory ---- */

static bool phys(PawGpu *g, int where, uint64_t a, void *p, unsigned n, bool write)
{
    if (!where) {
        if (a + n > VRAM) {
            return false;
        }
        write ? memcpy(g->vram + a, p, n) : memcpy(p, g->vram + a, n);
        return true;
    }
    return (write ? pci_dma_write(&g->pci, a, p, n) : pci_dma_read(&g->pci, a, p, n)) == MEMTX_OK;
}

static uint64_t phys64(PawGpu *g, int where, uint64_t a)
{
    uint64_t v = 0;
    phys(g, where, a, &v, 8, false);
    return le64_to_cpu(v);
}

/* An address of a channel (or of a window for the PC) to a place. inst: the page that says where the tables are */
static bool find(PawGpu *g, uint64_t inst, uint64_t va, int *where, uint64_t *at, unsigned *room)
{
    static const int shift[] = { 47, 38, 29 };
    uint64_t e = phys64(g, 0, inst + 0x200), big, table;
    int w = (e & 3) ? 1 : 0, i;

    table = e & ~0xfffull;
    for (i = 0; i < 3; i++) {
        e = phys64(g, w, table + ((va >> shift[i]) & (i ? 511 : 3)) * 8);
        if (!(e & 6)) {
            return false;
        }
        w = ((e >> 1) & 3) > 1;
        table = (e & 0x00ffffffffffff00ull) << 4;
    }
    table += ((va >> 21) & 255) * 16;
    big = phys64(g, w, table);
    e = phys64(g, w, table + 8);
    if (big & 1) { /* a whole piece of 2 MB */
        *where = ((big >> 1) & 3) > 1;
        *at = ((big >> 8 & 0xffffff) << 12) + (va & 0x1fffff);
        *room = 0x200000 - (va & 0x1fffff);
        return true;
    }
    if (big & 6) {
        uint64_t p = phys64(g, ((big >> 1) & 3) > 1, ((big & 0x00fffffffffffff0ull) << 4) + ((va >> 16) & 31) * 8);
        if (p & 1) {
            *where = ((p >> 1) & 3) > 1;
            *at = ((*where ? p >> 8 & 0x3ffffffffffull : p >> 8 & 0xffffff) << 12) + (va & 0xffff);
            *room = 0x10000 - (va & 0xffff);
            return true;
        }
    }
    if (e & 6) {
        uint64_t p = phys64(g, ((e >> 1) & 3) > 1, ((e & 0x00ffffffffffff00ull) << 4) + ((va >> 12) & 511) * 8);
        if (p & 1) {
            *where = ((p >> 1) & 3) > 1;
            *at = ((*where ? p >> 8 & 0x3ffffffffffull : p >> 8 & 0xffffff) << 12) + (va & 0xfff);
            *room = 0x1000 - (va & 0xfff);
            return true;
        }
    }
    return false;
}

static bool virt(PawGpu *g, uint64_t inst, uint64_t va, void *p, unsigned n, bool write)
{
    while (n) {
        int where;
        uint64_t at;
        unsigned room, k;
        if (!find(g, inst, va, &where, &at, &room)) {
            return false;
        }
        k = MIN(n, room);
        if (!phys(g, where, at, p, k, write)) {
            return false;
        }
        va += k;
        p = (uint8_t *)p + k;
        n -= k;
    }
    return true;
}

static void note(PawGpu *g, const char *what, uint64_t a, uint64_t b)
{
    if (g->log) {
        fprintf(g->log, "# %s %llx %llx\n", what, (unsigned long long)a, (unsigned long long)b);
        fflush(g->log);
    }
}

static uint64_t bar_io(PawGpu *g, uint32_t reg, const char *name, hwaddr a, uint64_t v, unsigned size, bool write)
{
    uint32_t bound = ldl_le_p(g->regs + reg);
    uint64_t data = cpu_to_le64(v);
    if (!(bound & 0x80000000) || !virt(g, (uint64_t)(bound & 0x3fffffff) << 12, a, &data, size, write)) {
        note(g, name, a, write);
        return ~0ull >> (64 - size * 8);
    }
    return write ? 0 : le64_to_cpu(data) & (~0ull >> (64 - size * 8));
}

static uint64_t bar1_read(void *o, hwaddr a, unsigned size) { return bar_io(o, 0xb80f40, "nothing at window 1", a, 0, size, false); }
static void bar1_write(void *o, hwaddr a, uint64_t v, unsigned size) { bar_io(o, 0xb80f40, "nothing at window 1", a, v, size, true); }
static uint64_t bar2_read(void *o, hwaddr a, unsigned size) { return bar_io(o, 0xb80f48, "nothing at window 2", a, 0, size, false); }
static void bar2_write(void *o, hwaddr a, uint64_t v, unsigned size) { bar_io(o, 0xb80f48, "nothing at window 2", a, v, size, true); }

#define WINDOW_OPS(n) static const MemoryRegionOps n##_ops = { \
    .read = n##_read, .write = n##_write, .endianness = DEVICE_LITTLE_ENDIAN, \
    .valid = { .min_access_size = 1, .max_access_size = 8 }, .impl = { .min_access_size = 1, .max_access_size = 8 } }
WINDOW_OPS(bar1);
WINDOW_OPS(bar2);

/* ---- ringing the PC's bell ---- */

static void bell(PawGpu *g)
{
    uint32_t up = 0;
    Falcon *sec2 = &g->falcon[2];
    if (g->fifo_says & ldl_le_p(g->regs + 0x2140)) {
        up |= 1 << 8;
    }
    if (sec2->running && (ldl_le_p(g->regs + sec2->at + 8) & 0x50)) {
        up |= 1 << 15;
    }
    if (screen_says(g)) {
        up |= 1 << 26;
    }
    if (g->screen && (ldl_le_p(g->regs + 0xdc00) & ldl_le_p(g->regs + 0xdc08))) { /* a monitor came or went */
        up |= 1 << 21;
    }
    g->lines_up = up;
    if (up & g->allowed) {
        msi_notify(&g->pci, 0);
    }
}

/* ---- the helper processors ---- */

static uint8_t *falcon_at(Falcon *f, int kind, uint32_t a) { return (kind == 2 ? f->mail : f->data) + (a & 0xfffc); }

static void sec2_say(PawGpu *g, Falcon *f, const void *m, unsigned n)
{
    uint32_t head = ldl_le_p(g->regs + f->at + 0xc80);
    if (head + n > 0x1100) {
        head = 0x1000;
    }
    memcpy(f->data + head, m, n);
    stl_le_p(g->regs + f->at + 0xc80, head + QEMU_ALIGN_UP(n, 4));
    stl_le_p(g->regs + f->at + 8, ldl_le_p(g->regs + f->at + 8) | 0x40);
    bell(g);
}

static void sec2_listen(PawGpu *g, Falcon *f)
{
    uint32_t head = ldl_le_p(g->regs + f->at + 0xc00), tail = ldl_le_p(g->regs + f->at + 0xc04);
    while (tail != head) {
        uint8_t *m = f->data + (tail & 0xfffc), answer[16] = { m[0], 4, m[2], m[3] };
        if (!m[0] || !m[1]) { /* start again at the beginning */
            tail = 0x800;
            continue;
        }
        tail += QEMU_ALIGN_UP(m[1], 4);
        stl_le_p(g->regs + f->at + 0xc04, tail);
        if (m[0] == 7) { /* please start the helper number ... */
            uint32_t id = ldl_le_p(m + 12);
            answer[1] = 16;
            stl_le_p(answer + 12, id);
            if (id == 2 || id == 3) {
                stl_le_p(g->regs + g->falcon[id + 1].at + 0x100, 0x40);
            }
            note(g, "helper made ready", id, 0);
        } else if (m[0] == 5) { /* please stop */
            stl_le_p(g->regs + f->at + 0x100, ldl_le_p(g->regs + f->at + 0x100) | 0x10);
        }
        sec2_say(g, f, answer, answer[1]);
    }
}

static void falcon_start(PawGpu *g, Falcon *f)
{
    uint32_t state = ldl_le_p(g->regs + f->at + 0x100);
    int n = f - g->falcon;

    note(g, "helper starts", f->at, state);
    if (state & 0x40) { /* one of the programs that stay */
        f->running = true;
        if (n == 2) {
            uint8_t hello[32] = { 1, 32, 0, 0, 0, 2 };
            stl_le_p(hello + 8, 0x800); stw_le_p(hello + 12, 0x100); hello[14] = 0; hello[15] = 0;
            stl_le_p(hello + 16, 0x1000); stw_le_p(hello + 20, 0x100); hello[22] = 0; hello[23] = 1;
            stl_le_p(g->regs + f->at + 0xc00, 0x800);
            stl_le_p(g->regs + f->at + 0xc04, 0x800);
            stl_le_p(g->regs + f->at + 0xc80, 0x1000);
            stl_le_p(g->regs + f->at + 0xc84, 0x1000);
            sec2_say(g, f, hello, 32);
        } else if (n == 3) {
            stl_le_p(g->regs + 0x409800, 1);
        }
        return;
    }
    /* One of the signed programs: it protects a piece of memory for the others, or lifts that. It reads its orders through
     * the page tables, and so do we, which shows whether the driver has put everything in place */
    if (n == 2) {
        uint64_t inst = (uint64_t)(ldl_le_p(g->regs + f->at + 0x54) & 0xfffffff) << 12;
        uint8_t region[8];
        if (virt(g, inst, ldq_le_p(f->data + 0x40) + 0x220, region, 8, false)) {
            g->wpr[0] = (uint64_t)ldl_le_p(region) << 8;
            g->wpr[1] = (uint64_t)ldl_le_p(region + 4) << 8;
        }
        note(g, "protected memory", g->wpr[0], g->wpr[1]);
    } else if (n == 1) { /* the last of the two: from now on the second helper may stay */
        stl_le_p(g->regs + g->falcon[2].at + 0x100, 0x40);
    }
    stl_le_p(g->regs + f->at + 0x40, 0);
    stl_le_p(g->regs + f->at + 0x100, 0x10);
}

static void gr_order(PawGpu *g, uint32_t order)
{
    uint8_t *answer = g->regs + 0x409800;
    switch (order) {
    case 0x03: stl_le_p(answer, ldl_le_p(answer) | 0x10); break;
    case 0x09: stl_le_p(answer, ldl_le_p(answer) | 1); break;
    case 0x10: stl_le_p(answer, 0x40000); break; /* how much one program's state takes */
    case 0x16: stl_le_p(answer, 0x10000); break;
    case 0x25: stl_le_p(answer, 0x1000); break;
    case 0x04: case 0x38: case 0x39: stl_le_p(answer + 4, 1); break;
    default: stl_le_p(answer, 1);
    }
}

/* ---- channels: lists of work ---- */

static uint64_t channel_inst(PawGpu *g, unsigned id) { return (uint64_t)(ldl_le_p(g->regs + 0x800000 + id * 8) & 0xfffffff) << 12; }

static void signal_(PawGpu *g, uint64_t inst, uint64_t va, uint64_t payload, bool wide, bool time)
{
    uint64_t data[2] = { cpu_to_le64(wide ? payload : (uint32_t)payload), cpu_to_le64(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)) };
    if (!virt(g, inst, va, data, time ? 16 : wide ? 8 : 4, true)) {
        note(g, "SIGNAL TO NOWHERE", va, payload);
    }
}

static void copy(PawGpu *g, uint64_t inst, uint32_t *m)
{
#define M(x) m[(x) / 4]
    uint32_t go = M(0x300), n = M(0x418), lines = go & 0x200 ? M(0x41c) : 1, i;
    uint64_t from = (uint64_t)(M(0x400) & 0x1ffff) << 32 | M(0x404), to = (uint64_t)(M(0x408) & 0x1ffff) << 32 | M(0x40c);
    uint64_t where = (uint64_t)(M(0x240) & 0x1ffff) << 32 | M(0x244);

    if (go & 3) {
        unsigned each = 1, out = 1;
        bool fill = false;
        if (go & 0x400) { /* rearranged, or one value again and again */
            uint32_t how = M(0x708);
            unsigned size = (how >> 16 & 3) + 1;
            each = size * ((how >> 20 & 3) + 1);
            out = size * ((how >> 24 & 3) + 1);
            fill = (how & 7) >= 4;
        }
        if ((uint64_t)n * out > 64 * MiB) {
            note(g, "copy too big", n, out);
        } else if ((go & 0x180) == 0x180 || fill) {
            g_autofree uint8_t *line = g_malloc((size_t)n * MAX(each, out) + 16);
            for (i = 0; i < lines; i++) {
                if (fill) {
                    uint32_t value[2] = { M(0x700), M(0x704) };
                    for (uint32_t k = 0; k < n * out; k += 4) {
                        memcpy(line + k, &value[0], 4);
                    }
                } else if (!virt(g, inst, from + (uint64_t)i * (int32_t)M(0x410), line, n * each, false)) {
                    note(g, "COPY FROM NOWHERE", from, n);
                    break;
                }
                if (!virt(g, inst, to + (uint64_t)i * (int32_t)M(0x414), line, n * out, true)) {
                    note(g, "COPY TO NOWHERE", to, n);
                    break;
                }
            }
        } else {
            note(g, "copy of a folded picture, left out", from, to);
        }
    }
    if (go >> 3 & 3) {
        signal_(g, inst, where, M(0x248), false, (go >> 3 & 3) == 2);
    }
#undef M
}

/* false: has to wait here */
static bool order(PawGpu *g, Chan *c, uint64_t inst, unsigned sub, uint32_t method, uint32_t v)
{
    uint32_t *h = c->host, *m = c->m[sub];

    g->orders++;
    if (method == 0) {
        c->class[sub] = v & 0xffff;
        note(g, "class", sub, v & 0xffff);
        return true;
    }
    if (method < 0x100) { /* for the feeder itself */
        uint64_t va;
        h[method / 4] = v;
        switch (method) {
        case 0x1c: /* the older words for the same */
            va = (uint64_t)(h[4] & 0x1ffff) << 32 | h[5];
            if ((v & 0x1f) == 2) {
                signal_(g, inst, va, h[6], false, !(v & 0x1000000));
            } else if ((v & 0x1f) == 1 || (v & 0x1f) == 4) {
                uint32_t now = 0;
                virt(g, inst, va, &now, 4, false);
                return (v & 0x1f) == 1 ? now == h[6] : (int32_t)(now - h[6]) >= 0;
            }
            break;
        case 0x6c:
            va = (uint64_t)h[0x18] << 32 | h[0x17];
            if ((v & 7) == 1) {
                signal_(g, inst, va, (uint64_t)h[0x1a] << 32 | h[0x19], v & 0x1000000, v & 0x2000000);
            } else {
                uint64_t now = 0, want = h[0x19];
                if (v & 0x1000000) {
                    want |= (uint64_t)h[0x1a] << 32;
                }
                virt(g, inst, va, &now, v & 0x1000000 ? 8 : 4, false);
                switch (v & 7) {
                case 0: return now == want;
                case 2: return now >= want;
                case 3: return v & 0x1000000 ? (int64_t)(now - want) >= 0 : (int32_t)(now - want) >= 0;
                }
            }
            break;
        case 0x20:
            g->fifo_says |= 0x80000000;
            bell(g);
            break;
        }
        return true;
    }
    m[method / 4] = v;
    switch (c->class[sub]) {
    case 0xc5b5:
        if (method == 0x300) {
            copy(g, inst, m);
        }
        break;
    case 0xc597: case 0xc5c0:
        if (method == 0x1b0c && !(v & 1)) {
            signal_(g, inst, (uint64_t)(m[0x1b00 / 4] & 0x1ffff) << 32 | m[0x1b04 / 4], m[0x1b08 / 4], false, !(v & 0x10000000));
        }
        if (c->class[sub] == 0xc597 && (method == 0x1614 || method == 0x1514)) {
            g->drawn++;
        }
        break;
    }
    return true;
}

/* One piece of a list. Returns how many bytes of it are left when it has to wait */
static uint32_t orders(PawGpu *g, Chan *c, uint64_t inst, uint64_t va, uint32_t n)
{
    g_autofree uint32_t *w = g_malloc0(n + 4);
    uint32_t i = 0, count = n / 4;

    if (!virt(g, inst, va, w, n, false)) {
        note(g, "ORDERS FROM NOWHERE", va, n);
        return 0;
    }
    while (i < count) {
        uint32_t head = le32_to_cpu(w[i]), at = i, kind = head >> 29, k = head >> 16 & 0x1fff, sub = head >> 13 & 7;
        uint32_t method = (head & 0xfff) << 2;
        i++;
        if (kind == 4) { /* the value is in the head */
            if (!order(g, c, inst, sub, method, k)) {
                return (count - at) * 4;
            }
        } else if (kind == 1 || kind == 3 || kind == 5) {
            for (uint32_t j = 0; j < k && i < count; j++, i++) {
                if (!order(g, c, inst, sub, method, le32_to_cpu(w[i]))) {
                    return (count - at) * 4;
                }
                if (kind == 1 || (kind == 5 && !j)) {
                    method += 4;
                }
            }
        } else if (head) {
            note(g, "UNKNOWN ORDER", head, va + at * 4);
            return 0;
        }
    }
    return 0;
}

static void channel(PawGpu *g, unsigned id)
{
    uint64_t inst = channel_inst(g, id), userd, list;
    uint32_t get, put, size;
    Chan *c;

    if (id >= CHANNELS || !(ldl_le_p(g->regs + 0x800000 + id * 8) & 0x80000000)) {
        return;
    }
    if (!g->chan[id]) {
        g->chan[id] = g_new0(Chan, 1);
    }
    c = g->chan[id];
    c->waits = false;
    userd = phys64(g, 0, inst + 8) & ~0x1ffull;
    list = phys64(g, 0, inst + 0x48);
    size = 1u << (list >> 48 & 31);
    list &= 0xffffffffffffull;
    phys(g, 0, userd + 0x88, &get, 4, false);
    phys(g, 0, userd + 0x8c, &put, 4, false);
    while (get != put) {
        uint64_t e = 0;
        uint32_t left;
        if (c->left) {
            left = orders(g, c, inst, c->piece, c->left);
            if (left) {
                c->piece += c->left - left;
            }
        } else {
            uint32_t n;
            if (!virt(g, inst, list + get * 8, &e, 8, false)) {
                note(g, "LIST IS NOWHERE", list, get);
                return;
            }
            e = le64_to_cpu(e);
            n = (e >> 42 & 0x1fffff) * 4;
            left = n ? orders(g, c, inst, e & 0xfffffffffcull, n) : 0;
            c->piece = (e & 0xfffffffffcull) + n - left;
            g->sent++;
        }
        c->left = left;
        if (left) {
            c->waits = true;
            timer_mod(g->again, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 1);
            return;
        }
        get = (get + 1) % size;
        phys(g, 0, userd + 0x88, &get, 4, true);
    }
}

static void again(void *o)
{
    PawGpu *g = o;
    for (unsigned i = 0; i < CHANNELS; i++) {
        if (g->chan[i] && g->chan[i]->waits) {
            channel(g, i);
        }
    }
}

/* ---- registers ---- */

static Falcon *falcon_of(PawGpu *g, hwaddr a)
{
    for (int i = 0; i < 5; i++) {
        if (a >= g->falcon[i].at && a < g->falcon[i].at + 0x1000) {
            return &g->falcon[i];
        }
    }
    return NULL;
}

static bool work_read(PawGpu *g, hwaddr a, uint64_t *v)
{
    static const uint32_t units[] = { /* drawing, two copiers (the first shares the drawing unit's list), the second helper */
        0x80000000 | 0 << 2 | 3, 0x80000000 | 0x400000 | 64 << 3 | 5, 0 << 26 | 0x20 | 0 << 21 | 0x10 | 12 << 15 | 8 | 12 << 9 | 4 | 2,
        0x80000000 | 0x13 << 2 | 3, 0x80000000 | 0x104000 | 1, 1 << 26 | 0x20 | 0 << 21 | 0x10 | 2,
        0x80000000 | 0x13 << 2 | 3, 0x80000000 | 1 << 26 | 0x105000 | 1, 2 << 26 | 0x20 | 1 << 21 | 0x10 | 2,
        0x80000000 | 0x0d << 2 | 3, 0x80000000 | 0x087000 | 1, 15 << 15 | 8 | 14 << 9 | 4 | 2,
    };
    Falcon *f = falcon_of(g, a);

    if (a >= 0x22700 && a < 0x22700 + 64 * 4) {
        unsigned i = (a - 0x22700) / 4;
        *v = i < ARRAY_SIZE(units) ? units[i] : 0;
        return true;
    }
    if (f) {
        uint32_t r = a - f->at;
        int i = (r & 4) ? (r - 4) : -1;
        if (i >= 0x1c0 && i < 0x200 && !(i & 7)) {
            i = (i - 0x1c0) / 8;
            *v = ldl_le_p(falcon_at(f, 1, f->port[1][i]));
            f->port[1][i] += f->port[1][i] & 1 << 25 ? 4 : 0;
            return true;
        }
        if (i >= 0xac0 && i < 0xae0 && !(i & 7)) {
            i = (i - 0xac0) / 8;
            *v = ldl_le_p(falcon_at(f, 2, f->port[2][i]));
            f->port[2][i] += f->port[2][i] & 1 << 25 ? 4 : 0;
            return true;
        }
        switch (r) {
        case 0x004: *v = 0; return true;
        case 0x01c: *v = f->running ? 0x50 : 0; return true;
        case 0x108: *v = 0x100 << 9 | 0x100; return true;
        case 0x10c: *v = 0; return true;
        }
    }
    switch (a) {
    case 0x000100: *v = g->lines_up; return true;
    case 0x000104: *v = 0; return true;
    case 0x002100: *v = g->fifo_says; return true;
    case 0x002004: *v = 2; return true;                          /* two feeders, one for each list of work */
    case 0x002390: *v = 1; return true;
    case 0x002394: *v = 2; return true;
    case 0x002634: *v = ldl_le_p(g->regs + a) & ~0x100000; return true; /* stopping a channel takes no time */
    case 0x100cd4: *v = g->wpr[ldl_le_p(g->regs + a) & 1] >> 8; 
        if ((ldl_le_p(g->regs + a) & 3) == 3) { *v = (g->wpr[1] - 0x20000) >> 8; }
        return true;
    case 0x12006c: *v = 2; return true;
    case 0x17e280: *v = 2u << 28; return true;
    case 0x400700: case 0x40060c: *v = 0; return true;
    case 0x404170: *v = ldl_le_p(g->regs + a) & ~0x10; return true;
    case 0x409604: *v = 2 << 16 | 2; return true;                /* seven pairs of shader units in two groups */
    case 0x502608: *v = 4; return true;
    case 0x50a608: *v = 3; return true;
    case 0x500c30: *v = 0x3; return true;
    case 0x500c34: *v = 0xc; return true;
    case 0x508c30: *v = 0x3; return true;
    case 0x508c34: *v = 0x4; return true;
    }
    return false;
}

static void work_write(PawGpu *g, hwaddr a, uint32_t v)
{
    Falcon *f = falcon_of(g, a);

    if (f) {
        uint32_t r = a - f->at;
        uint8_t *q = g->regs + f->at;
        if (r >= 0x1c0 && r < 0x200) {
            unsigned i = (r - 0x1c0) / 8;
            if (r & 4) {
                stl_le_p(falcon_at(f, 1, f->port[1][i]), v);
                f->port[1][i] += f->port[1][i] & 1 << 24 ? 4 : 0;
            } else {
                f->port[1][i] = v;
            }
        } else if (r >= 0xac0 && r < 0xae0) {
            unsigned i = (r - 0xac0) / 8;
            if (r & 4) {
                stl_le_p(falcon_at(f, 2, f->port[2][i]), v);
                f->port[2][i] += f->port[2][i] & 1 << 24 ? 4 : 0;
            } else {
                f->port[2][i] = v;
            }
        }
        switch (r) {
        case 0x004: stl_le_p(q + 8, ldl_le_p(q + 8) & ~v); bell(g); break;
        case 0x054: stl_le_p(q + 8, ldl_le_p(q + 8) | 8); stl_le_p(q + 0xdc, 5 << 12); break;
        case 0x058: if (v & 2) { stl_le_p(q + 0xdc, 0); } break;
        case 0x100: case 0x130:
            if (r == 0x100) { /* what was written isn't the state */
                stl_le_p(q + 0x100, f - g->falcon > 2 || (f - g->falcon == 2 && f->running) ? 0x40 : 0);
            }
            if (v & 2) {
                falcon_start(g, f);
            }
            break;
        case 0x3c0:
            if (v & 1) {
                f->running = false;
                stl_le_p(q + 8, 0);
                stl_le_p(q + 0x100, 0);
            }
            break;
        case 0xc00: if (f == &g->falcon[2] && f->running) { sec2_listen(g, f); } break;
        case 0x504: if (f == &g->falcon[3]) { gr_order(g, v); } break;
        }
    }
    switch (a) {
    case 0x000160: g->allowed |= v; bell(g); break;
    case 0x000180: g->allowed &= ~v; break;
    case 0x002100: g->fifo_says &= ~v; bell(g); break;
    case 0x002140: bell(g); break;
    case 0xbb0090: channel(g, v & 0xffff); break;
    }
    if (a >= 0x800000 && a < 0x800000 + CHANNELS * 8 && !(a & 4) && !(v & 0x80000000)) {
        unsigned id = (a - 0x800000) / 8;
        if (g->chan[id]) {
            note(g, "channel gone, orders and draws so far", g->orders, g->drawn);
        }
        g_free(g->chan[id]);
        g->chan[id] = NULL;
    }
}

static void work_start(PawGpu *g)
{
    static const uint32_t at[] = { 0x10a000, 0x110000, 0x840000, 0x409000, 0x41a000 };
    for (int i = 0; i < 5; i++) {
        g->falcon[i].at = at[i];
        g->falcon[i].data = g_malloc0(0x10000 + 16);
        g->falcon[i].mail = g_malloc0(0x10000 + 16);
    }
    g->again = timer_new_ms(QEMU_CLOCK_VIRTUAL, again, g);
}
