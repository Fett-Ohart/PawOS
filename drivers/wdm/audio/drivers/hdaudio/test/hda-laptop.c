/*
 * Test device: an HD Audio chip described by a table made from a real one's
 * Linux listing. Writes what each output pin would play to <dump>-<pin>.raw
 * (48 kHz etc., 16 bit, stereo), feeds microphones a tone of 100 Hz * pin.
 * qom-set <path> plugged <bit mask of pins with something plugged in>
 *
 * Copyright 2026 PawOS contributors, GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/qdev-properties.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "qemu/timer.h"
#include "qemu/module.h"
#include "intel-hda.h"
#include "intel-hda-defs.h"
#include <math.h>

#define TYPE_HDA_LAPTOP "hda-laptop"
OBJECT_DECLARE_SIMPLE_TYPE(HDALaptop, HDA_LAPTOP)
#define NN 128

typedef struct Node {
    uint32_t par[0x16];
    bool haspar[0x16];
    uint32_t config;
    uint8_t conn[32], nconn, sel;
    uint8_t amp[2][16][2];
    uint8_t pinctl, eapd, power, unsol, cad_stream;
    uint16_t fmt;
    bool exists;
    /* converters */
    double phase;
    int64_t start, pos;
} Node;

struct HDALaptop {
    HDACodecDevice hda;
    Node n[NN];
    uint32_t subsys;
    uint16_t coef[256], coefidx;
    uint64_t plugged;
    bool running[2][16];
    QEMUTimer *timer;
    char *table, *dump;
    FILE *out[NN];
    FILE *log;
};

static int wtype(Node *n) { return (n->par[9] >> 20) & 15; }
static bool isjack(Node *n) { return (n->config >> 30) == 0 || (n->config >> 30) == 3; }

static double ampgain(HDALaptop *a, int nid, int out, int idx, int ch)
{
    Node *n = &a->n[nid];
    if (!(n->par[9] & (out ? 4 : 2))) {
        return 1;
    }
    uint32_t caps = (n->par[9] & 8) ? n->par[out ? 0x12 : 0xd] : a->n[1].par[out ? 0x12 : 0xd];
    uint8_t v = n->amp[out][idx & 15][ch];
    if ((v & 0x80) && (caps >> 31)) {
        return 0;
    }
    if (!((caps >> 8) & 0x7f)) {
        return 1;
    }
    return pow(10, ((v & 0x7f) - (int)(caps & 0x7f)) * (int)(((caps >> 16) & 0x7f) + 1) * 0.25 / 20);
}

/* How loud converter 'want' comes through node 'nid'. */
static double pathgain(HDALaptop *a, int nid, int want, int ch, int depth)
{
    Node *n = &a->n[nid];
    if (depth > 8 || !n->exists || n->power == 3) {
        return 0;
    }
    double g = ampgain(a, nid, 1, 0, ch);
    if (nid == want) {
        return g;
    }
    if (depth && wtype(n) != 2 && wtype(n) != 3) {
        return 0;
    }
    double sum = 0;
    for (int i = 0; i < n->nconn; i++) {
        if (wtype(n) != 2 && n->nconn > 1 && i != n->sel) {
            continue;
        }
        double in = (wtype(n) == 2 || wtype(n) == 3) ? ampgain(a, nid, 0, i, ch) : 1;
        if (in) {
            sum += in * pathgain(a, n->conn[i], want, ch, depth + 1);
        }
    }
    return sum * g;
}

static double micgain(HDALaptop *a, int nid, int pin, int ch, int depth)
{
    Node *n = &a->n[nid];
    if (depth > 8 || !n->exists || n->power == 3) {
        return 0;
    }
    if (nid == pin) {
        return (n->pinctl & 0x20) ? ampgain(a, nid, 0, 0, ch) : 0;
    }
    if (depth && wtype(n) != 2 && wtype(n) != 3) {
        return 0;
    }
    double sum = 0;
    for (int i = 0; i < n->nconn; i++) {
        if (wtype(n) != 2 && n->nconn > 1 && i != n->sel) {
            continue;
        }
        double in = ampgain(a, nid, 0, i, ch);
        if (in) {
            sum += in * micgain(a, n->conn[i], pin, ch, depth + 1);
        }
    }
    return sum * ampgain(a, nid, 1, 0, ch);
}

static int rate(uint16_t f)
{
    int r = (f & 0x4000) ? 44100 : 48000;
    r *= ((f >> 11) & 7) + 1;
    return r / (((f >> 8) & 7) + 1);
}

static int bytes(uint16_t f)
{
    int b = (f >> 4) & 7;
    return ((f & 15) + 1) * (b == 0 ? 1 : b == 1 ? 2 : 4);
}

static void tick(void *opaque)
{
    HDALaptop *a = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint8_t buf[4096];

    /*
     * Playing: one stream is read once, and every converter tuned to it hears
     * the same data. The first of them does the reading, 'lead' is its number.
     */
    for (int nid = 2; nid < NN; nid++) {
        Node *n = &a->n[nid];
        if (!n->exists || wtype(n) > 1) {
            continue;
        }
        bool out = wtype(n) == 0;
        int st = n->cad_stream >> 4, lead = nid;
        if (!st || !a->running[out][st]) {
            n->start = 0;
            continue;
        }
        for (int k = 2; out && k < nid; k++) {
            if (a->n[k].exists && wtype(&a->n[k]) == 0 && a->n[k].cad_stream >> 4 == st) {
                lead = k;
                break;
            }
        }
        if (lead != nid) {
            continue;
        }
        if (!n->start) {
            n->start = now;
            n->pos = 0;
            continue;
        }
        int bpf = bytes(n->fmt), chans = (n->fmt & 15) + 1;
        int64_t want = muldiv64(now - n->start, rate(n->fmt), NANOSECONDS_PER_SECOND);
        while (n->pos < want) {
            int fr = MIN(want - n->pos, sizeof(buf) / bpf);
            memset(buf, 0, fr * bpf);
            if (!out) {
                double g[NN][2] = {{0}};
                for (int p = 2; p < NN; p++) {
                    if (a->n[p].exists && wtype(&a->n[p]) == 4 &&
                        (!isjack(&a->n[p]) || (a->plugged >> p & 1))) {
                        g[p][0] = micgain(a, nid, p, 0, 0);
                        g[p][1] = micgain(a, nid, p, 1, 0);
                    }
                }
                for (int i = 0; i < fr; i++) {
                    double t = (double)(n->pos + i) / rate(n->fmt);
                    for (int c = 0; c < chans && bpf == chans * 2; c++) {
                        double v = 0;
                        for (int p = 2; p < NN; p++) {
                            if (g[p][c & 1]) {
                                v += g[p][c & 1] * 1000 * sin(2 * M_PI * 100 * p * t);
                            }
                        }
                        ((int16_t *)buf)[i * chans + c] = MAX(-32768, MIN(32767, v));
                    }
                }
            }
            if (!hda_codec_xfer(&a->hda, st, out, buf, fr * bpf)) {
                n->start = 0;
                break;
            }
            if (out && a->dump) {
                for (int p = 2; p < NN; p++) {
                    Node *pn = &a->n[p];
                    if (!pn->exists || wtype(pn) != 4 || !(pn->par[0xc] & 0x10) || (pn->par[9] & 0x200)) {
                        continue;
                    }
                    double g[2] = {0, 0};
                    bool any = false;
                    /* a jack with nothing in it makes no sound either */
                    if ((pn->pinctl & 0x40) && (!isjack(pn) || (a->plugged >> p & 1)) &&
                        (!(pn->par[0xc] & 0x10000) || (pn->eapd & 2))) {
                        for (int k = nid; k < NN; k++) {
                            if (a->n[k].exists && wtype(&a->n[k]) == 0 && a->n[k].cad_stream >> 4 == st) {
                                double l = pathgain(a, p, k, 0, 0), r = pathgain(a, p, k, 1, 0);
                                g[0] += l;
                                g[1] += r;
                                any = any || l || r;
                            }
                        }
                    }
                    if (!any) {
                        continue;
                    }
                    if (!a->out[p]) {
                        char *f = g_strdup_printf("%s-%02x.raw", a->dump, p);
                        a->out[p] = fopen(f, "wb");
                        g_free(f);
                    }
                    for (int i = 0; i < fr && a->out[p] && bpf == chans * 2; i++) {
                        int16_t *s = (int16_t *)buf + i * chans, o[2];
                        for (int c = 0; c < 2; c++) {
                            double v = s[chans > 1 ? c : 0] * g[c];
                            o[c] = MAX(-32768, MIN(32767, v));
                        }
                        fwrite(o, 4, 1, a->out[p]);
                    }
                    fflush(a->out[p]);
                }
            }
            n->pos += fr;
        }
    }
    timer_mod(a->timer, now + 1000000);
}

static void command(HDACodecDevice *hda, uint32_t nid, uint32_t data)
{
    HDALaptop *a = HDA_LAPTOP(hda);
    uint32_t verb, pl, r = 0;

    if ((data & 0x70000) == 0x70000) {
        verb = (data >> 8) & 0xfff;
        pl = data & 0xff;
    } else {
        verb = (data >> 8) & 0xf00;
        pl = data & 0xffff;
    }
    if (nid >= NN || (nid > 1 && !a->n[nid].exists)) {
        hda_codec_response(hda, true, 0);
        return;
    }
    Node *n = &a->n[nid];
    switch (verb) {
    case 0xf00: r = pl < 0x16 ? n->par[pl] : 0; break;
    case 0xf20: r = a->subsys; break;
    case 0xf02:
        for (int i = 0; i < 4 && pl + i < n->nconn; i++) {
            r |= n->conn[pl + i] << (i * 8);
        }
        break;
    case 0xf01: r = n->sel; break;
    case 0x701: n->sel = pl; break;
    case 0xf1c: r = n->config; break;
    case 0xf07: r = n->pinctl; break;
    case 0x707: n->pinctl = pl; break;
    case 0xf0c: r = n->eapd; break;
    case 0x70c: n->eapd = pl; break;
    case 0xf05: r = n->power | n->power << 4; break;
    case 0x705: n->power = pl & 3; break;
    case 0xf08: r = n->unsol; break;
    case 0x708: n->unsol = pl; break;
    case 0xf09: r = (a->plugged >> nid & 1) ? 0x80000000u : 0; break;
    case 0xf06: r = n->cad_stream; break;
    case 0x706: n->cad_stream = pl; n->start = 0; break;
    case 0xa00: r = n->fmt; break;
    case 0x200: n->fmt = pl; n->start = 0; break;
    case 0xb00:
        r = n->amp[!!(pl & 0x8000)][pl & 15][!(pl & 0x2000)];
        break;
    case 0x300:
        for (int o = 0; o < 2; o++) {
            for (int c = 0; c < 2; c++) {
                if ((pl & (o ? 0x8000 : 0x4000)) && (pl & (c ? 0x1000 : 0x2000))) {
                    n->amp[o][o ? 0 : (pl >> 8) & 15][c] = pl & 0xff;
                }
            }
        }
        break;
    case 0x500: a->coefidx = pl; break;
    case 0xd00: r = a->coefidx; break;
    case 0x400: a->coef[a->coefidx++ & 0xff] = pl; break;
    case 0xc00: r = a->coef[a->coefidx++ & 0xff]; break;
    }
    if (a->log && verb != 0xf00 && verb != 0xf02) {
        fprintf(a->log, "%.3f %02x %03x %04x -> %x\n",
                qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) / 1000.0, nid, verb, pl, r);
        fflush(a->log);
    }
    hda_codec_response(hda, true, r);
}

static void stream(HDACodecDevice *hda, uint32_t stnr, bool running, bool output)
{
    HDA_LAPTOP(hda)->running[output][stnr & 15] = running;
}

static void init(HDACodecDevice *hda, Error **errp)
{
    HDALaptop *a = HDA_LAPTOP(hda);
    char line[512];
    FILE *f = a->table ? fopen(a->table, "r") : NULL;
    if (!f) {
        error_setg(errp, "hda-laptop: give table=<file>");
        return;
    }
    while (fgets(line, sizeof(line), f)) {
        unsigned x[5];
        if (sscanf(line, "P %x %x %x", x, x + 1, x + 2) == 3 && x[0] < NN && x[1] < 0x16) {
            a->n[x[0]].par[x[1]] = x[2];
            a->n[x[0]].exists = true;
        } else if (sscanf(line, "S %x", x) == 1) {
            a->subsys = x[0];
        } else if (sscanf(line, "D %x %x", x, x + 1) == 2 && x[0] < NN) {
            a->n[x[0]].config = x[1];
        } else if (sscanf(line, "X %x %x", x, x + 1) == 2 && x[0] < NN) {
            a->n[x[0]].sel = x[1];
        } else if (sscanf(line, "A %x %x %d %x %x", x, x + 1, (int *)x + 2, x + 3, x + 4) == 5 &&
                   x[0] < NN && x[1] < 2 && x[2] < 16) {
            /* after switching on, everything is muted */
            a->n[x[0]].amp[x[1]][x[2]][0] = a->n[x[0]].amp[x[1]][x[2]][1] = 0x80;
        } else if (line[0] == 'C') {
            char *p = line + 1;
            unsigned nid = strtoul(p, &p, 16);
            while (nid < NN && *p == ' ' && a->n[nid].nconn < 32) {
                a->n[nid].conn[a->n[nid].nconn++] = strtoul(p, &p, 16);
            }
        }
    }
    fclose(f);
    if (a->dump) {
        char *l = g_strdup_printf("%s-verbs.txt", a->dump);
        a->log = fopen(l, "w");
        g_free(l);
    }
    a->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tick, a);
    timer_mod(a->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000000);
}

static void fini(HDACodecDevice *hda)
{
    timer_free(HDA_LAPTOP(hda)->timer);
}

static void get_plugged(Object *o, Visitor *v, const char *name, void *q, Error **e)
{
    visit_type_uint64(v, name, &HDA_LAPTOP(o)->plugged, e);
}

static void set_plugged(Object *o, Visitor *v, const char *name, void *q, Error **e)
{
    HDALaptop *a = HDA_LAPTOP(o);
    uint64_t val, diff;
    if (!visit_type_uint64(v, name, &val, e)) {
        return;
    }
    diff = val ^ a->plugged;
    a->plugged = val;
    for (int i = 2; i < 64 && a->timer; i++) {
        if ((diff >> i & 1) && (a->n[i].unsol & 0x80)) {
            hda_codec_response(&a->hda, false, (uint32_t)(a->n[i].unsol & 0x3f) << 26);
        }
    }
}

static Property props[] = {
    DEFINE_PROP_STRING("table", HDALaptop, table),
    DEFINE_PROP_STRING("dump", HDALaptop, dump),
    DEFINE_PROP_END_OF_LIST(),
};

static void class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    HDACodecDeviceClass *k = HDA_CODEC_DEVICE_CLASS(klass);
    k->init = init;
    k->exit = fini;
    k->command = command;
    k->stream = stream;
    set_bit(DEVICE_CATEGORY_SOUND, dc->categories);
    dc->desc = "HD Audio chip from a real chip's listing";
    device_class_set_props(dc, props);
    object_class_property_add(klass, "plugged", "uint64", get_plugged, set_plugged, NULL, NULL);
}

static const TypeInfo info = {
    .name = TYPE_HDA_LAPTOP,
    .parent = TYPE_HDA_CODEC_DEVICE,
    .instance_size = sizeof(HDALaptop),
    .class_init = class_init,
};

static void reg(void) { type_register_static(&info); }
type_init(reg)
