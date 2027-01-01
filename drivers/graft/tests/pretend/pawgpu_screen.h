/*
 * The part of pawgpu with a screen on it (work=on,screen=on). Ours, GPL-2.0-or-later. Written from what Linux's Nouveau and NVIDIA's own
 * published class headers say about a Turing card.
 *
 * One HDMI socket with a 1920x1080 monitor. Its "who are you" wire, the lists of orders for the picture (one for the whole, one for each
 * layer), the three questions the card asks before it changes a mode, the signal of every new picture, and layers and mouse pointer on
 * QEMU's screen. Only 32-bit layers without tiles, no colour curves, no stretching.
 */
#define HEADS 4
#define LAYERS 8
#define CORE 0x680000       /* the whole: what was asked for. What counts now is 0x8000 further on */
#define LAYER(n) (0x690000 + (n) * 0x1000)
#define PLACE(n) (0x6b0000 + (n) * 0x1000)
#define POINTER(h) (0x6d8000 + (h) * 0x1000)
#define HPD_LINE 3          /* the wire that says a monitor is there */
#define DDC (0xd014 + 0x20)

static uint32_t rg(PawGpu *g, uint32_t a) { return ldl_le_p(g->regs + a); }
static void wg(PawGpu *g, uint32_t a, uint32_t v) { stl_le_p(g->regs + a, v); }

static uint32_t *list_state(PawGpu *g, unsigned list) { return &g->lists[list]; } /* bits: 1 on, 2 stuck at a change, 4 wants the next picture */

static bool lit(PawGpu *g, int h)
{
    uint32_t out = rg(g, CORE + 0x8300) | rg(g, CORE + 0x8320) | rg(g, CORE + 0x8340) | rg(g, CORE + 0x8360);
    return (out >> h & 1) && (rg(g, CORE + 0xa064 + h * 0x400) & 0xffff);
}

static uint32_t screen_says(PawGpu *g) /* what the PC should hear about */
{
    uint32_t up = 0;
    if (!g->screen) {
        return 0;
    }
    for (int h = 0; h < HEADS; h++) {
        if (rg(g, 0x611800 + h * 4) & rg(g, 0x611d80 + h * 4)) {
            up |= 1 << h;
        }
    }
    if (((g->asks | (rg(g, 0x611858) || rg(g, 0x61185c) ? 0x100 : 0)) & rg(g, 0x611db0))) {
        up |= 0x1000;
    }
    return up;
}

/* A name that a list uses for a piece of memory: where it starts */
static bool named(PawGpu *g, unsigned list, uint32_t name, int *where, uint64_t *at)
{
    uint64_t inst = (uint64_t)rg(g, 0x610014) << 16;
    for (unsigned i = 0; i < 0x2000; i += 8) {
        uint32_t e[2], d[5];
        phys(g, 0, inst + i, e, 8, false);
        if (le32_to_cpu(e[0]) != name || le32_to_cpu(e[1]) >> 25 != list || !le32_to_cpu(e[1])) {
            continue;
        }
        phys(g, 0, inst + (le32_to_cpu(e[1]) >> 9 & 0xffff), d, sizeof(d), false);
        *where = (le32_to_cpu(d[0]) & 3) != 1;
        *at = (le32_to_cpu(d[1]) | (uint64_t)le32_to_cpu(d[2]) << 32) << 8;
        return true;
    }
    note(g, "screen: unknown name, list", name, list);
    return false;
}

static void tell(PawGpu *g, unsigned list, uint32_t name, uint32_t offset, uint32_t state) /* "begun" or "done" into the PC's memory */
{
    uint64_t ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), at;
    uint32_t v[4] = { cpu_to_le32(state << 30), 0, cpu_to_le32((uint32_t)ns), cpu_to_le32(ns >> 32) };
    int where;
    if (name && named(g, list, name, &where, &at)) {
        phys(g, where, at + offset, v, 16, true);
    }
}

static void whole_counts(PawGpu *g) /* the whole's new state counts from now on */
{
    uint32_t c = rg(g, CORE + 0x20c);
    memcpy(g->regs + CORE + 0x8200, g->regs + CORE + 0x200, 0x8000 - 0x200);
    if (c & 1 << 12) {
        tell(g, 0, rg(g, CORE + 0x208), c & 0xff0, 2);
        if (c & 1) {
            wg(g, 0x61185c, rg(g, 0x61185c) | 1);
        }
    }
    note(g, "screen: the whole counts, heads lit", lit(g, 0) | lit(g, 1) << 1 | lit(g, 2) << 2 | lit(g, 3) << 3, rg(g, CORE + 0x8300));
}

static void layer_counts(PawGpu *g, int n)
{
    uint8_t *q = g->regs + LAYER(n);
    uint32_t c = ldl_le_p(q + 0x220), name = ldl_le_p(q + 0x21c);
    memcpy(g->layer[n], q, sizeof(g->layer[n]));
    if (name) {
        tell(g, 1 + n, name, c & 0xff0, 1);
        if (c & 1) {
            wg(g, 0x611858, rg(g, 0x611858) | 1 << n);
        }
    }
    if (ldl_le_p(q + 0x218)) {
        note(g, "screen: a layer with a semaphore, not done", n, ldl_le_p(q + 0x218));
    }
    g->layer_changes++;
}

static void ask(PawGpu *g, int question) /* before a mode changes, the card asks the driver three times */
{
    g->question = question;
    g->asks = (g->asks & ~7) | 1 << (question - 1);
    wg(g, 0x6107a8, question);
    for (int h = 0; h < HEADS; h++) {
        wg(g, 0x6107ac + h * 4, g->changed >> h & 1 ? 0x11000 : 0);
    }
    note(g, "screen: question, heads", question, g->changed);
}

static uint32_t heads_changed(PawGpu *g)
{
    static const uint16_t matters[] = { 0x04, 0x0c, 0x64, 0x68, 0x6c, 0x70 };
    uint32_t which = 0;
    for (int s = 0; s < 4; s++) {
        uint32_t a = rg(g, CORE + 0x300 + s * 0x20), b = rg(g, CORE + 0x8300 + s * 0x20);
        if (a != b) {
            which |= (a | b) & 0xf;
        }
    }
    for (int h = 0; h < HEADS; h++) {
        for (int i = 0; i < ARRAY_SIZE(matters); i++) {
            uint32_t a = CORE + 0x2000 + h * 0x400 + matters[i];
            if (rg(g, a) != rg(g, a + 0x8000)) {
                which |= 1 << h;
            }
        }
    }
    return which;
}

static int layer_head(PawGpu *g, int n) { return rg(g, CORE + 0x9000 + n * 0x80) & 15; }

/* The changes of several lists that belong together happen together. True when something moved */
static bool changes(PawGpu *g)
{
    bool moved = false;
    if (g->question) {
        return false;
    }
    if (*list_state(g, 0) & 2) {
        uint32_t with = rg(g, CORE + 0x21c);
        for (int n = 0; n < LAYERS; n++) {
            if ((with >> n & 1) && !(*list_state(g, 1 + n) & 2)) {
                return false; /* this layer hasn't got that far */
            }
        }
        if (!g->answered && (g->changed = heads_changed(g))) {
            ask(g, 1);
            return false;
        }
        g->answered = false;
        whole_counts(g);
        for (int n = 0; n < LAYERS; n++) {
            if (with >> n & 1) {
                layer_counts(g, n);
                *list_state(g, 1 + n) &= ~6;
            }
        }
        *list_state(g, 0) &= ~6;
        moved = true;
    }
    for (int n = 0; n < LAYERS; n++) { /* a layer alone: with the next picture, or at once if nothing is lit */
        uint32_t *s = list_state(g, 1 + n);
        int h = layer_head(g, n);
        if ((*s & 2) && !(rg(g, LAYER(n) + 0x370) & 1)) {
            if (h >= HEADS || !lit(g, h) || (*s & 4)) {
                layer_counts(g, n);
                *s &= ~6;
                moved = true;
            }
        }
    }
    return moved;
}

static void list_runs(PawGpu *g, unsigned list)
{
    uint32_t at = list ? LAYER(list - 1) : CORE, paper = 0x610b20 + list * 0x10, *s = list_state(g, list);
    uint32_t low = rg(g, paper + 4);
    uint64_t start = ((uint64_t)rg(g, paper) << 32 | (low & ~3u)) << 8;
    int where = (low & 3) != 1, steps = 0;

    while ((*s & 1) && !(*s & 2) && g->got[list] != (rg(g, at) & 0xffc) && steps++ < 4096) {
        uint32_t o, n, m, v;
        phys(g, where, start + g->got[list], &o, 4, false);
        o = le32_to_cpu(o);
        if (o >> 29 == 1) {
            g->got[list] = o & 0xffc;
            continue;
        }
        g->got[list] += 4;
        if (o >> 29 && o >> 29 != 2) {
            note(g, "screen: an order I don't know, list", o, list);
            continue;
        }
        n = o >> 18 & 0x3ff;
        m = o & 0x3ffc;
        for (; n; n--) {
            phys(g, where, start + g->got[list], &v, 4, false);
            v = le32_to_cpu(v);
            g->got[list] += 4;
            if (g->log) {
                fprintf(g->log, "S %u %04x %08x\n", list, m, v);
            }
            if (m >= 0x200 && m < (list ? 0x1000 : 0x4000)) {
                wg(g, at + m, v);
            }
            if (m == 0x200 && list <= LAYERS) {
                *s |= 2;
            } else if (m == 0x200) {
                g->place[list - 33] = rg(g, at + 0x208);
            }
            m += o >> 29 ? 0 : 4;
        }
    }
}

static void screens(PawGpu *g)
{
    do {
        list_runs(g, 0);
        for (int n = 0; n < LAYERS; n++) {
            list_runs(g, 1 + n);
            list_runs(g, 33 + n);
        }
    } while (changes(g));
    bell(g);
}

static void frame(void *o) /* 60 times a second */
{
    PawGpu *g = o;
    timer_mod(g->frames, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 16666667);
    g->frame_at = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    for (int h = 0; h < HEADS; h++) {
        if (lit(g, h)) {
            wg(g, 0x611800 + h * 4, rg(g, 0x611800 + h * 4) | 4);
            for (int n = 0; n < LAYERS; n++) {
                if (layer_head(g, n) == h && (*list_state(g, 1 + n) & 2)) {
                    *list_state(g, 1 + n) |= 4;
                }
            }
        }
    }
    screens(g);
}

static bool screen_read(PawGpu *g, hwaddr a, uint64_t *v)
{
    if (!g->screen) {
        return false;
    }
    switch (a) {
    case 0x021c04: *v = 0; return true;                          /* there is a screen part */
    case 0x610060: *v = 0x0f0f; return true;                     /* four heads, four outputs, eight layers */
    case 0x610064: *v = 0xff; return true;
    case 0x610074: *v = 8 << 20 | 4 << 8 | 4; return true;
    case 0x6254e8: *v = 0; return true;
    case 0x070000: *v = 0; return true;
    case 0x610630: *v = 0x000b0000; return true;                 /* the whole's list: nothing to do */
    case 0x611c30: *v = g->asks | (rg(g, 0x611858) || rg(g, 0x61185c) ? 0x100 : 0); return true;
    case 0x611ec0: *v = screen_says(g); return true;
    case 0xd610 + HPD_LINE * 4: *v = rg(g, a) | (g->pulled ? 0 : 0x4000); return true;
    case DDC: *v = (rg(g, a) & 7) | (rg(g, a) & 1) << 4 | g->wire << 5; return true;
    }
    if (a >= 0x61c000 && a < 0x61c000 + HEADS * 0x800 && ((a & 0x7ff) == 4 || (a & 0x7ff) == 0x30)) { /* an output is ready at once */
        *v = rg(g, a) & ~0x90000000;
        return true;
    }
    if (a >= 0x610664 && a < 0x610664 + 80 * 4) {
        *v = 0x00040000;
        return true;
    }
    if (a == CORE + 4 || (a >= LAYER(0) && a < LAYER(41) && (a & 0xfff) == 4)) {
        *v = g->got[a < LAYER(0) ? 0 : 1 + (a - LAYER(0)) / 0x1000];
        return true;
    }
    if (a >= 0x616330 && a < 0x616330 + HEADS * 0x800 && ((a & 0x7ff) == 0x330 || (a & 0x7ff) == 0x334)) { /* which line is being shown */
        int h = (a - 0x616330) / 0x800;
        uint32_t all = rg(g, CORE + 0xa064 + h * 0x400) >> 16, blank = rg(g, CORE + 0xa070 + h * 0x400) >> 16;
        *v = (a & 4) || !all ? 0 : (blank + (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - g->frame_at) * all / 16666667) % all;
        return true;
    }
    return false;
}

static void screen_write(PawGpu *g, hwaddr a, uint32_t v)
{
    if (!g->screen) {
        return;
    }
    if (a >= 0x611800 && a < 0x611800 + HEADS * 4) {
        wg(g, a, g->head_says[(a - 0x611800) / 4] & ~v);
        bell(g);
    } else if (a >= 0x6104e0 && a < 0x6104e0 + 73 * 4) {
        unsigned list = (a - 0x6104e0) / 4;
        if (v & 2 && !(g->lists[list] & 1)) {
            g->got[list] = rg(g, list ? LAYER(list - 1) : CORE) & 0xffc;
        }
        g->lists[list] = (v & 2) ? g->lists[list] | 1 : 0;
    } else if (a == CORE || (a >= LAYER(0) && a < LAYER(40) && !(a & 0xfff))) {
        screens(g);
    } else if (a >= POINTER(0) && a < POINTER(HEADS) && (a & 0xfff) == 0x200) {
        g->pointer[(a - POINTER(0)) / 0x1000] = rg(g, a + 8);
    } else switch (a) {
    case DDC:
        bitbang_i2c_set(&g->bits, BITBANG_I2C_SCL, v & 1);
        g->wire = bitbang_i2c_set(&g->bits, BITBANG_I2C_SDA, v >> 1 & 1);
        break;
    case 0x611858: case 0x61185c:
        wg(g, a, g->head_says[a == 0x611858 ? 4 : 5] & ~v);
        bell(g);
        break;
    case 0xdc00: wg(g, a, g->head_says[6] & ~v); bell(g); break;
    case 0xdc08: bell(g); break;
    case 0x611860: g->asks &= ~v; bell(g); break;
    case 0x6107a8:
        if (v & 0x80000000 && g->question) { /* the driver has done its part */
            if (g->question < 3) {
                ask(g, g->question + 1);
            } else {
                g->question = 0;
                g->answered = true;
            }
            screens(g);
        }
        break;
    case 0x611db0: case 0x611d80: case 0x611d84: case 0x611d88: case 0x611d8c: bell(g); break;
    }
}

static void screen_keep(PawGpu *g) /* before a write: what was in the registers where writing 1 means "heard" */
{
    for (int i = 0; i < HEADS; i++) {
        g->head_says[i] = rg(g, 0x611800 + i * 4);
    }
    g->head_says[4] = rg(g, 0x611858);
    g->head_says[5] = rg(g, 0x61185c);
    g->head_says[6] = rg(g, 0xdc00);
}

static void lay(PawGpu *g, DisplaySurface *to, unsigned list, uint32_t name, uint64_t offset, uint32_t pitch, int x, int y, int w, int h, bool blend)
{
    int where, W = surface_width(to), H = surface_height(to);
    uint64_t at;
    g_autofree uint32_t *line = g_malloc(w * 4);
    if (!named(g, list, name, &where, &at)) {
        return;
    }
    for (int j = 0; j < h && y + j < H; j++) {
        uint32_t *q = (uint32_t *)((uint8_t *)surface_data(to) + (y + j) * surface_stride(to)) + x;
        if (y + j < 0 || !phys(g, where, at + offset + (uint64_t)j * pitch, line, w * 4, false)) {
            continue;
        }
        for (int i = 0; i < w && x + i < W; i++) {
            uint32_t p = le32_to_cpu(line[i]), a = p >> 24;
            if (x + i < 0) {
                continue;
            }
            if (blend) {
                uint32_t b = q[i], r = 0;
                for (int s = 0; s < 24; s += 8) {
                    r |= MIN(255, (p >> s & 255) + (b >> s & 255) * (255 - a) / 255) << s;
                }
                p = r;
            }
            q[i] = p & 0xffffff;
        }
    }
}

static void screen_draw(void *o)
{
    PawGpu *g = o;
    DisplaySurface *s = qemu_console_surface(g->con);
    int h;
    uint32_t size, c;

    for (h = 0; h < HEADS && !lit(g, h); h++) {
    }
    size = h < HEADS && !g->pulled ? rg(g, CORE + 0xa04c + h * 0x400) : 0;
    if (!(size & 0xffff) || !(size >> 16)) {
        size = 480 << 16 | 640;
        h = HEADS;
    }
    if (surface_width(s) != (size & 0xffff) || surface_height(s) != size >> 16) {
        qemu_console_resize(g->con, size & 0xffff, size >> 16);
        s = qemu_console_surface(g->con);
    }
    memset(surface_data(s), 0, surface_stride(s) * surface_height(s));
    if (h < HEADS) {
        for (int n = 0; n < LAYERS; n++) {
            uint8_t *q = (uint8_t *)g->layer[n];
            uint32_t name = ldl_le_p(q + 0x240), in = ldl_le_p(q + 0x298), from = ldl_le_p(q + 0x290), pitch = (ldl_le_p(q + 0x230) & 0x1fff) << 6;
            if (!name || layer_head(g, n) != h) {
                continue;
            }
            if (!(ldl_le_p(q + 0x228) & 0x10) || (ldl_le_p(q + 0x22c) & 0xff) != 0xcf) {
                note(g, "screen: a layer I can't show: storage, format", ldl_le_p(q + 0x228), ldl_le_p(q + 0x22c));
                continue;
            }
            lay(g, s, 1 + n, name, ((uint64_t)ldl_le_p(q + 0x260) << 8) + (from >> 16) * (uint64_t)pitch + (from & 0xffff) * 4, pitch,
                (int16_t)g->place[n], (int16_t)(g->place[n] >> 16), in & 0xffff, in >> 16, false);
        }
        c = rg(g, CORE + 0xa09c + h * 0x400);
        if (c & 0x80000000 && rg(g, CORE + 0xa088 + h * 0x400)) {
            int wide = 32 << (c >> 8 & 3);
            lay(g, s, 0, rg(g, CORE + 0xa088 + h * 0x400), (uint64_t)rg(g, CORE + 0xa090 + h * 0x400) << 8, wide * 4,
                (int16_t)g->pointer[h], (int16_t)(g->pointer[h] >> 16), wide, wide, true);
        }
    }
    dpy_gfx_update_full(g->con);
}

static const GraphicHwOps screen_ops = { .gfx_update = screen_draw };

static bool cable_get(Object *o, Error **e) { return !PAWGPU(o)->pulled; }
static void cable_set(Object *o, bool in, Error **e) /* qom-set PATH cable off */
{
    PawGpu *g = PAWGPU(o);
    if (g->pulled == !in || !g->con) {
        return;
    }
    g->pulled = !in;
    i2c_slave_set_address(g->monitor, in ? 0x50 : 0x7f);
    wg(g, 0xdc00, rg(g, 0xdc00) | (in ? 1 : 1 << 16) << HPD_LINE);
    bell(g);
}

static void screen_start(PawGpu *g)
{
    static const uint8_t full_hd[] = { 0x02, 0x3a, 0x80, 0x18, 0x71, 0x38, 0x2d, 0x40, 0x58, 0x2c, 0x45, 0, 0x0f, 0x28, 0x21, 0, 0, 0x1e };
    uint8_t sum = 0;
    I2CBus *bus = i2c_init_bus(DEVICE(g), "ddc");
    qemu_edid_info is = { .vendor = "PAW", .name = "Pretend screen", .prefx = 1920, .prefy = 1080, .maxx = 1920, .maxy = 1080, .refresh_rate = 60000 };
    I2CSlave *monitor = i2c_slave_new(TYPE_I2CDDC, 0x50);
    i2c_slave_realize_and_unref(monitor, bus, &error_abort);
    qemu_edid_generate(I2CDDC(monitor)->edid_blob, sizeof(I2CDDC(monitor)->edid_blob), &is);
    memcpy(I2CDDC(monitor)->edid_blob + 54, full_hd, sizeof(full_hd)); /* QEMU's own timing is too fast for a plain DVI cable */
    for (int i = 0; i < 127; i++) {
        sum += I2CDDC(monitor)->edid_blob[i];
    }
    I2CDDC(monitor)->edid_blob[127] = -sum;
    bitbang_i2c_init(&g->bits, bus);
    g->monitor = monitor;
    g->wire = 1;
    for (int h = 0; h < HEADS; h++) { /* 24 bits a dot before anybody says otherwise */
        wg(g, CORE + 0x2004 + h * 0x400, 0x40);
        wg(g, CORE + 0xa004 + h * 0x400, 0x40);
    }
    g->con = graphic_console_init(DEVICE(g), 0, &screen_ops, g);
    qemu_console_resize(g->con, 640, 480);
    g->frames = timer_new_ns(QEMU_CLOCK_VIRTUAL, frame, g);
    timer_mod(g->frames, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 16666667);
}
