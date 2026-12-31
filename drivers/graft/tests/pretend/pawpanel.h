/* The laptop's screen of the pretend chips: what it answers on DisplayPort's side wire (AUX), and the letter in which a BIOS
 * tells the driver about the screens (OpRegion, VBT). Shared by pawintel.c and pawlunar.c. Ours, GPL-2.0-or-later. */
#define PAW_LETTER_SIZE (8 * KiB)

typedef struct {
    uint8_t edid[128], at;
    uint8_t dpcd[0x800];        /* what a DisplayPort screen knows about itself and about the cable */
} PawPanel;

static void panel_init(PawPanel *p)
{
    qemu_edid_info info = { .vendor = "PAW", .name = "Laptop panel", .prefx = 1920, .prefy = 1080, .maxx = 1920, .maxy = 1080, .refresh_rate = 60000 };
    qemu_edid_generate(p->edid, sizeof(p->edid), &info);
}
static void panel_reset(PawPanel *p)
{
    static const uint8_t knows[] = { 0x12, 0x0a, 0x84, 1, 0, 0, 1 }; /* DisplayPort 1.2, 2.7 GHz, 4 lanes */
    memset(p->dpcd, 0, sizeof(p->dpcd));
    memcpy(p->dpcd, knows, sizeof(knows));
    p->dpcd[0x200] = 1;
    p->dpcd[0x600] = 1;
}
static uint32_t panel_answer(PawPanel *p, const uint8_t *m, uint32_t n, uint8_t *a) /* n bytes asked; gives back how many answered */
{
    uint32_t len = n > 3 ? (m[3] & 15) + 1 : 0, at = (m[0] & 15) << 16 | m[1] << 8 | m[2], i, out = 1;

    switch (m[0] >> 4) {
    case 8:                                     /* write into the screen */
        for (i = 0; i < len; i++) if (at + i < sizeof(p->dpcd)) p->dpcd[at + i] = m[4 + i];
        if (at <= 0x102 && at + len > 0x102) {  /* a pattern to practise on: heard perfectly, every time */
            int pattern = p->dpcd[0x102] & 3;
            if (pattern) { memset(p->dpcd + 0x202, pattern == 1 ? 0x11 : 0x77, 2); p->dpcd[0x204] = pattern == 1 ? 0 : 0x81; }
        }
        break;
    case 9:
        for (i = 0; i < len; i++) a[1 + i] = at + i < sizeof(p->dpcd) ? p->dpcd[at + i] : 0;
        out += len;
        break;
    case 0: case 4: case 2: case 6:             /* the question who it is, wrapped up */
        if (at != 0x50) a[0] = 0x40; else if (len) p->at = m[4];
        break;
    case 1: case 5:
        if (at != 0x50) { a[0] = 0x40; break; }
        for (i = 0; i < len; i++) a[1 + i] = p->edid[p->at++ & 127];
        out += len;
        break;
    }
    return out;
}

static uint8_t *part(uint8_t *p, int id, int size) { p[0] = id; stw_le_p(p + 1, size); return p + 3; }
static void write_letter(uint8_t *l, int wire) /* wire: the number of the HDMI socket's "who are you" line */
{
    uint8_t *vbt = l + 0x400, *bdb = vbt + 48, *p = bdb + 22, *c;

    memset(l, 0, PAW_LETTER_SIZE);
    memcpy(l, "IntelGraphicsMem", 16);
    stl_le_p(l + 16, PAW_LETTER_SIZE / KiB);
    l[22] = 1; l[23] = 2;                       /* version 2.1 */
    stl_le_p(l + 88, 1 | 4 | 8);                /* what is in it: talk with ACPI, brightness, the table of screens */
    memcpy(vbt, "$VBT PAWOS PRETEND  ", 20);
    stw_le_p(vbt + 20, 228); stw_le_p(vbt + 22, 48);
    stl_le_p(vbt + 28, 48);
    memcpy(bdb, "BIOS_DATA_BLOCK ", 16);
    stw_le_p(bdb + 16, 228); stw_le_p(bdb + 18, 22);
    p = part(p, 1, 7); p[4] = 1 << 2; p += 7;
    p = part(p, 2, 5 + 2 * 39);
    p[4] = 39;
    c = p + 5;                                  /* the built-in screen: port A */
    stw_le_p(c, 8); stw_le_p(c + 2, 0x78c6); c[16] = 10; c[24] = 2; c[25] = 0x40;
    c += 39;                                    /* the HDMI socket: port B */
    stw_le_p(c, 4); stw_le_p(c + 2, 0x60d2); c[16] = 1; c[19] = wire; c[24] = 1 | 4;
    p = c + 39;
    stw_le_p(bdb + 20, p - bdb); stw_le_p(vbt + 24, p - vbt);
}
