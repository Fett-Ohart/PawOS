/* The screen part (DCN 1.0) of the pretend Vega 8, included by pawvega.c. A laptop panel on the first DisplayPort wire and, with
 * screens=2, a second screen on the second one. What each register answers was read in Linux's own driver. Ours, GPL-2.0-or-later.
 * Looking at it: QEMU's monitor, screendump FILE vega 0 (1 for the second screen). qom-set vega unplugged true pulls the second cable. The chip's own mouse pointer and colour tables aren't here. */
#define FRAME (NANOSECONDS_PER_SECOND / 60)
enum { FORMAT_ARGB8888 = 8 };

static bool has_screen(PawVega *c, int i) { return i < (int)c->screens && !(i == 1 && c->unplugged); }
static bool otg_on(PawVega *c, int i) { return c->r[OTG_CONTROL[i]] & 1; }
static uint32_t otg_line(PawVega *c, int i) { return (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - c->frame_start) * (c->r[OTG_V_TOTAL[i]] + 1) / FRAME; }
static uint32_t otg_point(PawVega *c, int i) { uint32_t w = c->r[OTG_H_TOTAL[i]] + 1; return (uint64_t)(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - c->frame_start) * (c->r[OTG_V_TOTAL[i]] + 1) * w / FRAME % w; }
static bool otg_blanking(PawVega *c, int i) { uint32_t l = otg_line(c, i), b = c->r[OTG_V_BLANK[i]]; return l < (b >> 16 & 0x7fff) || l >= (b & 0x7fff); }

/* Which of the four, or -1. */
static int one_of(const uint32_t *which, uint32_t a) { int i; for (i = 0; i < 4; i++) if (which[i] == a) return i; return -1; }

static void take_picture(PawVega *c, int h) /* the new address counts from now on */
{
    c->r[HUBP_INUSE[h]] = c->r[HUBP_ADDR[h]]; c->r[HUBP_INUSE_HI[h]] = c->r[HUBP_ADDR_HI[h]];
    c->flip[h] = false; c->flips++;
    c->r[HUBP_FLIP_INT[h]] |= 1 << 16;
    if (c->r[HUBP_FLIP_INT[h]] & 1) { c->r[HUBP_FLIP_INT[h]] |= 1 << 17; tell(c, 4, 0x4f + h, 0, 0, 0); }
}
static int otg_of(PawVega *c, int h) { return c->r[HUBP_CNTL[h]] >> 4 & 15; }

static void frame(void *o)
{
    PawVega *c = o; int i;
    c->frame_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    timer_mod(c->beam, c->frame_start + FRAME);
    for (i = 0; i < 4; i++) {
        if (!otg_on(c, i)) continue;
        c->r[OTG_FRAMES[i]] = (c->r[OTG_FRAMES[i]] + 1) & 0xffffff;
        if (c->r[OTG_SYNC[i]] & 1) tell(c, 4, 0x3c + i, 0, 0, 0);
        if (c->r[OTG_SYNC[i]] & 1 << 12) tell(c, 4, 0x57 + i, 0, 0, 0);
        if (c->r[OTG_LINE_INT[i]] & 1 << 8) tell(c, 4, 0x1e + i, 0, 0, 0);
    }
    for (i = 0; i < 4; i++) if (c->flip[i] && !(otg_of(c, i) < 4 && c->r[OTG_LOCK[otg_of(c, i)]] & 1)) take_picture(c, i);
}

static void aux_go(PawVega *c, int i)
{
    uint32_t n = c->r[AUX_GO[i]] >> 16 & 31, got;
    uint8_t a[32] = { 0 };
    if (i >= 2 || !has_screen(c, i)) { c->r[AUX_STATUS[i]] = 1 | 1 << 7 | 1 << 9; return; }
    got = panel_answer(&c->panel[i], c->aux[i], n, a);
    say(c, "screen %d: asked %02x %02x%02x (%u bytes), answers %02x, %u bytes: %02x %02x\n", i, c->aux[i][0], c->aux[i][1], c->aux[i][2], n, a[0], got, a[1], a[2]);
    memcpy(c->aux[i], a, sizeof(a)); c->aux_at[i] = 0;
    c->r[AUX_STATUS[i]] = 1 | got << 24;
}

static bool screen_read(PawVega *c, uint32_t a, uint32_t *v)
{
    int i;
    *v = c->r[a];
    if (a < 0x3400 || a > 0x6000) return false;
    if (a >= R_DOMAIN0_PG_CONFIG && a < R_DOMAIN0_PG_CONFIG + 32 && (a - R_DOMAIN0_PG_CONFIG) & 1) { *v = c->r[a - 1] & 0x100 ? 2u << 30 : 0; return true; }
    if (a == R_DCHUBBUB_TEST_DEBUG_DATA) { *v = 1 << 30; return true; } /* "the memory may change its speed now" */
    if (a == R_LVTMA_PWRSEQ_STATE) { *v = has_screen(c, 0) ? 1 | 2 | 4 | 8 | 16 : 0; return true; }
    if (a == R_DC_GPIO_HPD_Y) { *v = (has_screen(c, 0) ? 1 : 0) | (has_screen(c, 1) ? 1 << 8 : 0); return true; }
    if ((i = one_of(HUBP_CNTL, a)) >= 0) { *v |= 2 | (*v & 1) << 3; return true; }
    if ((i = one_of(HUBP_FLIP, a)) >= 0) { *v = (*v & 0x3fffffff) | (c->flip[i] ? 1u << 31 : 0); return true; }
    if ((i = one_of(MPCC_STATUS, a)) >= 0) { *v = 1; return true; }
    if ((i = one_of(OTG_CONTROL, a)) >= 0) { *v = (*v & ~(1 << 16)) | (*v & 1) << 16; return true; }
    if ((i = one_of(OTG_BLANK, a)) >= 0) { *v = (*v & ~1) | (*v >> 8 & 1); return true; }
    if ((i = one_of(OTG_CLOCK, a)) >= 0) { *v = (*v & 0xff) | (*v & 1) << 8; return true; }
    if ((i = one_of(OTG_LOCK, a)) >= 0) { *v = (*v & 1) | (*v & 1) << 8; return true; }
    if ((i = one_of(OTG_STATUS, a)) >= 0) { *v = !otg_on(c, i) ? 0 : otg_blanking(c, i) ? 1 : 2; return true; }
    if ((i = one_of(OTG_POSITION, a)) >= 0) { *v = otg_on(c, i) ? otg_line(c, i) | otg_point(c, i) << 16 : 0; return true; }
    if ((i = one_of(OTG_TOGETHER, a)) >= 0) { *v |= *v & 3 ? 1 << 16 : 0; return true; } /* two screens in step: they always are */
    if ((i = one_of(OPTC_CLOCK, a)) >= 0) { *v = (*v & 3) | (*v & 2) << 1; return true; }
    if ((i = one_of(HPD_STATUS, a)) >= 0) { *v = has_screen(c, i) ? 0x12 : 0; return true; }
    if ((i = one_of(DP_STREAM, a)) >= 0) { *v = (*v & 0xffff) | (*v & 1) << 16; return true; }
    if ((i = one_of(AUX_CONTROL, a)) >= 0) { *v = (*v & ~0x20) | (*v & 0x10) << 1; return true; }
    if ((i = one_of(AUX_ARB, a)) >= 0) { *v = (*v & 1 << 16) | (*v & 1 << 16 ? 1 << 2 : 0); return true; }
    if ((i = one_of(AUX_DATA, a)) >= 0 && i < 2) { *v = (*v & 1) | c->aux[i][c->aux_at[i] & 31] << 8 | (c->aux_at[i] & 31) << 16; if (c->r[a] & 1) c->aux_at[i]++; return true; }
    return false;
}

static bool screen_write(PawVega *c, uint32_t a, uint32_t v)
{
    int i;
    if (a < 0x3400 || a > 0x6000) return false;
    if (a == R_MASTER_COMM_CNTL_REG) { c->r[a] = v & ~1u; return true; } /* the small screen processor has heard it at once */
    if ((i = one_of(HUBP_ADDR, a)) >= 0) {
        int otg = otg_of(c, i);
        c->r[a] = v; c->flip[i] = true;
        if (c->r[HUBP_FLIP[i]] & 2 || otg > 3 || !otg_on(c, otg)) take_picture(c, i);
        return true;
    }
    if ((i = one_of(HUBP_FLIP_INT, a)) >= 0) { c->r[a] = (v & 0xff) | (v & 0x100 ? 0 : c->r[a] & 0xff0000); return true; }
    if ((i = one_of(AUX_GO, a)) >= 0) { c->r[a] = v & ~1u; if (v & 1) aux_go(c, i); return true; }
    if ((i = one_of(AUX_ACK, a)) >= 0) { if (v & 2) c->r[AUX_STATUS[i]] = 0; c->r[a] = v & ~2u; return true; }
    if ((i = one_of(AUX_ARB, a)) >= 0) { c->r[a] = v & 1 << 17 ? 0 : v & 1 << 16; return true; }
    if ((i = one_of(AUX_DATA, a)) >= 0 && i < 2) { c->r[a] = v; if (v >> 31) c->aux_at[i] = v >> 16 & 31; if (!(v & 1)) c->aux[i][c->aux_at[i]++ & 31] = v >> 8; return true; }
    if ((i = one_of(OTG_CONTROL, a)) >= 0 && ((v ^ c->r[a]) & 1)) say(c, "screen %d: %s\n", i, v & 1 ? "on" : "off");
    return false;
}

/* One layer of the picture, from the bottom up. */
static void layer(PawVega *c, DisplaySurface *s, int mpcc, int deep)
{
    uint32_t h, size, start, out, outsize, pitch, y, w, lines, left, top; uint64_t at;
    if (mpcc > 3 || deep > 3) return;
    if (c->r[MPCC_BOT[mpcc]] != (uint32_t)mpcc) layer(c, s, c->r[MPCC_BOT[mpcc]] & 15, deep + 1);
    h = c->r[MPCC_TOP[mpcc]] & 15;
    if (h > 3 || c->r[HUBP_CNTL[h]] & 1) return;
    size = c->r[HUBP_VIEW_SIZE[h]]; start = c->r[HUBP_VIEW_START[h]]; out = c->r[RECOUT_START[h]]; outsize = c->r[RECOUT_SIZE[h]];
    if ((c->r[HUBP_CONFIG[h]] & 0x7f) != FORMAT_ARGB8888 && c->odds < 50) odd(c, "screen: pixels of kind %u aren't known here\n", c->r[HUBP_CONFIG[h]] & 0x7f);
    if (c->r[HUBP_TILING[h]] & 31 && c->odds < 50) odd(c, "screen: a picture in tiles (%u)\n", c->r[HUBP_TILING[h]] & 31);
    pitch = ((c->r[HUBP_PITCH[h]] & 0x3fff) + 1) * 4; w = size & 0x3fff; lines = size >> 16 & 0x3fff; left = out & 0x1fff; top = out >> 16 & 0x1fff;
    if (left >= surface_width(s)) return;
    at = ((uint64_t)(c->r[HUBP_INUSE_HI[h]] & 0xffff) << 32 | c->r[HUBP_INUSE[h]]) + (uint64_t)(start >> 16 & 0x3fff) * pitch + (start & 0x3fff) * 4;
    {   /* smaller pictures are stretched, here simply by taking the nearest point */
        uint32_t tow = outsize & 0x3fff, toh = outsize >> 16 & 0x3fff, x; uint32_t *row = g_malloc0((w + 1) * 4);
        for (y = 0; y < toh && top + y < surface_height(s); y++) {
            uint32_t *to = (uint32_t *)((uint8_t *)surface_data(s) + (top + y) * surface_stride(s)) + left;
            mem(c, 0, at + (uint64_t)(y * lines / toh) * pitch, row, w * 4, false);
            for (x = 0; x < tow && left + x < surface_width(s); x++) to[x] = row[x * w / tow];
        }
        g_free(row);
    }
}

static void show(void *o)
{
    PawVega *c = o; int i;
    for (i = 0; i < 2; i++) {
        uint32_t x = c->r[OTG_H_BLANK[i]], y = c->r[OTG_V_BLANK[i]];
        int w = (int)(x & 0x7fff) - (int)(x >> 16 & 0x7fff), h = (int)(y & 0x7fff) - (int)(y >> 16 & 0x7fff);
        bool on = otg_on(c, i) && w > 0 && h > 0 && w <= 8192 && h <= 8192;
        DisplaySurface *s;
        if (!c->con[i]) continue;
        qemu_console_resize(c->con[i], on ? w : 640, on ? h : 480);
        s = qemu_console_surface(c->con[i]);
        memset(surface_data(s), 0, surface_stride(s) * surface_height(s));
        if (on && !(c->r[OTG_BLANK[i]] & 0x100)) layer(c, s, c->r[MPC_OUT[i]] & 15, 0);
        dpy_gfx_update_full(c->con[i]);
    }
}
static const GraphicHwOps screen_ops = { .gfx_update = show };

/* qom-set one unplugged true: somebody pulls the second screen's cable */
static bool cable_get(Object *o, Error **e) { return PAWVEGA(o)->unplugged; }
static void cable_set(Object *o, bool out, Error **e)
{
    PawVega *c = PAWVEGA(o);
    if (out == c->unplugged) return;
    c->unplugged = out; panel_reset(&c->panel[1]);
    if (c->r[HPD_INT[1]] & 1 << 16) tell(c, 4, 9, 0, 0, 1);
}

static void screen_reset(PawVega *c)
{
    int i;
    for (i = 0; i < 4; i++) { c->r[MPCC_TOP[i]] = c->r[MPCC_BOT[i]] = c->r[MPC_OUT[i]] = 15; c->r[HUBP_CNTL[i]] = 1; c->flip[i] = false; }
    for (i = 0; i < 2; i++) panel_reset(&c->panel[i]);
}
static void screen_init(PawVega *c)
{
    int i;
    for (i = 0; i < 2; i++) panel_init(&c->panel[i]);
    for (i = 0; i < (int)c->screens && i < 2; i++) c->con[i] = graphic_console_init(DEVICE(c), i, &screen_ops, c);
    c->beam = timer_new_ns(QEMU_CLOCK_VIRTUAL, frame, c);
    if (c->screens) frame(c);
}
