/*
 * A USB sound device made from the description of a real one, to test PawOS's driver.
 *   -device usb-headset,desc=FILE,dump=/tmp/hs[,speed=high]
 * FILE: 18 bytes device descriptor, then the whole configuration descriptor, as in
 * /sys/bus/usb/devices/X/descriptors. What it is sent ends up in DUMP-epNN.raw,
 * what it was asked in DUMP-log.txt. Microphones hear 100 Hz times their endpoint number + 1000.
 * Copyright 2026 Rune Paw Games, GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/qdev-properties.h"
#include "hw/usb.h"
#include "qom/object.h"
#include <math.h>

#define TYPE_USB_HEADSET "usb-headset"
OBJECT_DECLARE_SIMPLE_TYPE(Headset, USB_HEADSET)

typedef struct { int ep, ch, bytes, rate, uac2, bitrate_known; FILE *f; double phase; uint64_t packets, frames; int max, bad; int sync, alt, ifc; double rest; } Ep;
struct Headset {
    USBDevice dev;
    char *desc, *dump, *speed, *report; bool loud; uint8_t *rd; gsize rl;
    uint8_t *d; gsize len;
    int cfg, alt[32];
    Ep in[16], out[16];
    uint16_t level[256][16]; uint8_t mute[256][16]; uint8_t set[256][16];
    uint32_t clock;
    FILE *log;
};
#define W(p) ((p)[0] | (p)[1] << 8)
static void say(Headset *s, const char *f, ...) G_GNUC_PRINTF(2, 3);
static void say(Headset *s, const char *f, ...)
{
    va_list a; fprintf(s->log, "%.3f ", qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) / 1000.0);
    va_start(a, f); vfprintf(s->log, f, a); va_end(a); fputc('\n', s->log); fflush(s->log);
}

/* endpoints of interface ifc in its setting alt */
static void use(Headset *s, int ifc, int alt)
{
    uint8_t *p = s->d + 18, *e = s->d + s->len; int on = 0, proto = 0, cls = 0, sub = 0, i; Ep t = { 0 };
    for (i = 0; i < 16; i++) {
        if (s->in[i].ep && s->in[i].ifc == ifc) { s->in[i].ep = 0; usb_ep_set_type(&s->dev, USB_TOKEN_IN, i, USB_ENDPOINT_XFER_INVALID); }
        if (s->out[i].ep && s->out[i].ifc == ifc) { say(s, "ep %02x stops after %" PRIu64 " packets, %" PRIu64 " frames, %d bad", i, s->out[i].packets, s->out[i].frames, s->out[i].bad); s->out[i].ep = 0; usb_ep_set_type(&s->dev, USB_TOKEN_OUT, i, USB_ENDPOINT_XFER_INVALID); }
    }
    s->alt[ifc] = alt;
    for (; p + 2 <= e && p[0] >= 2; p += p[0]) {
        if (p[1] == 4) { on = p[2] == ifc && p[3] == alt; cls = p[5]; sub = p[6]; proto = p[7]; memset(&t, 0, sizeof(t)); }
        else if (!on) continue;
        else if (p[1] == 0x24 && cls == 1 && sub == 2 && p[2] == 1 && proto == 0x20) t.ch = p[10];
        else if (p[1] == 0x24 && cls == 1 && sub == 2 && p[2] == 2 && proto == 0x20) t.bytes = p[4], t.uac2 = 1;
        else if (p[1] == 0x24 && cls == 1 && sub == 2 && p[2] == 2) t.ch = p[4], t.bytes = p[5], t.rate = p[8] | p[9] << 8 | p[10] << 16;
        else if (p[1] == 5) {
            int n = p[2] & 15, in = p[2] & 0x80, type = p[3] & 3, w = W(p + 4); Ep *x = in ? &s->in[n] : &s->out[n];
            FILE *f = x->f; *x = t; x->f = f; x->ep = p[2]; x->ifc = ifc; x->alt = alt; x->max = (w & 0x7ff) * (1 + ((w >> 11) & 3));
            x->sync = type == 1 && in && ((p[3] >> 4) & 3) == 1; if (type == 1 && in && p[0] >= 9 && t.ch && s->out[1].ep && x->max <= 4) x->sync = 1;
            usb_ep_set_type(&s->dev, in ? USB_TOKEN_IN : USB_TOKEN_OUT, n, type); usb_ep_set_ifnum(&s->dev, in ? USB_TOKEN_IN : USB_TOKEN_OUT, n, ifc);
            usb_ep_set_max_packet_size(&s->dev, in ? USB_TOKEN_IN : USB_TOKEN_OUT, n, w);
            if (type == 1) say(s, "ep %02x on: interface %d.%d, %d channels, %d bytes, %d Hz, packet %d%s", p[2], ifc, alt, x->ch, x->bytes, x->rate, x->max, x->sync ? ", sync" : "");
        }
    }
}

static void hs_control(USBDevice *dev, USBPacket *p, int request, int value, int index, int length, uint8_t *data)
{
    Headset *s = USB_HEADSET(dev); int n = 0, i, unit = index >> 8, cs = value >> 8, cn = value & 15, rq = request & 0xff;
    uint8_t *q = s->d + 18;
    switch (request) {
    case DeviceOutRequest | USB_REQ_SET_ADDRESS: dev->addr = value; return;
    case DeviceRequest | USB_REQ_GET_DESCRIPTOR:
        if (cs == 1) { n = MIN(length, 18); memcpy(data, s->d, n); }
        else if (cs == 2) { n = MIN(length, s->len - 18); memcpy(data, q, n); }
        else if (cs == 3) {
            static const char *t[] = { "", "Rune Paw", "Pretend Headset", "1", "Text" }; const char *z = t[cn < 4 ? cn : 4]; int l = strlen(z);
            if (!cn) { data[0] = 4; data[1] = 3; data[2] = 9; data[3] = 4; n = MIN(length, 4); }
            else { uint8_t b[64]; b[0] = 2 + 2 * l; b[1] = 3; for (i = 0; i < l; i++) { b[2 + 2 * i] = z[i]; b[3 + 2 * i] = 0; } n = MIN(length, b[0]); memcpy(data, b, n); }
        } else goto stall;
        p->actual_length = n; return;
    case InterfaceRequest | USB_REQ_GET_DESCRIPTOR:
        if (cs == 0x22) { /* volume keys */
            static const uint8_t r[] = { 5,0x0c,9,1,0xa1,1,0x15,0,0x25,1,9,0xe9,9,0xea,9,0xe2,9,0xcd,0x75,1,0x95,4,0x81,2,0x95,4,0x81,1,0xc0 };
            n = MIN(length, s->rd ? (int)s->rl : (int)sizeof(r)); memcpy(data, s->rd ? s->rd : r, n); p->actual_length = n; say(s, "HID report description of %d", index); return; }
        goto stall;
    case DeviceRequest | USB_REQ_GET_CONFIGURATION: data[0] = s->cfg; p->actual_length = 1; return;
    case DeviceOutRequest | USB_REQ_SET_CONFIGURATION: s->cfg = value; say(s, "configuration %d", value); for (i = 0; i < q[4]; i++) use(s, i, 0); return;
    case InterfaceRequest | USB_REQ_GET_INTERFACE: data[0] = s->alt[index & 31]; p->actual_length = 1; return;
    case InterfaceOutRequest | USB_REQ_SET_INTERFACE: say(s, "interface %d.%d", index, value); use(s, index & 31, value); return;
    case DeviceRequest | USB_REQ_GET_STATUS: case InterfaceRequest | USB_REQ_GET_STATUS: case EndpointRequest | USB_REQ_GET_STATUS: data[0] = data[1] = 0; p->actual_length = 2; return;
    case DeviceOutRequest | USB_REQ_CLEAR_FEATURE: case DeviceOutRequest | USB_REQ_SET_FEATURE: case EndpointOutRequest | USB_REQ_CLEAR_FEATURE: return;
    case ClassInterfaceOutRequest | 0x0a: case ClassInterfaceOutRequest | 0x0b: case ClassInterfaceOutRequest | 0x09: say(s, "HID request %02x", rq); return;
    }
    if (request >> 8 == 0x22 && rq == 1) { say(s, "endpoint %02x rate %d", index, data[0] | data[1] << 8 | data[2] << 16); return; }
    if (request >> 8 == 0xa2 && rq == 0x81) { data[0] = 0x80; data[1] = 0xbb; data[2] = 0; p->actual_length = 3; return; }
    if (request >> 8 == 0x21 && rq == 1) {
        if (cs == 1 && length == 1) { s->mute[unit][cn] = data[0]; say(s, "unit %d channel %d mute %d", unit, cn, data[0]); return; }
        if (cs == 1 && length == 4) { s->clock = W(data) | W(data + 2) << 16; say(s, "clock %d rate %u", unit, s->clock); return; }
        if (cs == 2) { s->level[unit][cn] = W(data); s->set[unit][cn] = 1; say(s, "unit %d channel %d volume %.1f dB", unit, cn, (int16_t)W(data) / 256.0); return; }
    }
    if (request >> 8 == 0xa1) {
        int v = -1;
        if (rq == 0x81 || rq == 1) { if (cs == 1 && length >= 4) { data[0] = s->clock; data[1] = s->clock >> 8; data[2] = s->clock >> 16; data[3] = 0; p->actual_length = 4; return; }
            if (cs == 1) { data[0] = s->mute[unit][cn]; p->actual_length = 1; return; } v = s->set[unit][cn] ? s->level[unit][cn] : s->loud ? 0 : 0xf400; /* -12 dB */ }
        else if (rq == 0x82) v = s->loud ? 0xbe60 : 0xc400; /* -65.6 or -60 dB */ else if (rq == 0x83) v = 0; else if (rq == 0x84) v = 0x100;
        else if (rq == 2) { uint8_t b[14] = { 1, 0 }; if (cs == 1) { uint32_t r = 48000; for (i = 0; i < 4; i++) b[2 + i] = b[6 + i] = r >> (8 * i); n = 14; } else { b[2] = 0; b[3] = 0xc4; b[4] = b[5] = 0; b[6] = 0; b[7] = 1; n = 8; } n = MIN(n, length); memcpy(data, b, n); p->actual_length = n; return; }
        if (cs == 2 && v >= 0) { data[0] = v; data[1] = v >> 8; p->actual_length = 2; return; }
    }
stall:
    say(s, "no answer to %04x value %04x index %04x length %d", request, value, index, length);
    p->status = USB_RET_STALL;
}

static void hs_data(USBDevice *dev, USBPacket *p)
{
    Headset *s = USB_HEADSET(dev); int n = p->ep->nr, i, c, k; Ep *x = p->pid == USB_TOKEN_IN ? &s->in[n] : &s->out[n];
    uint8_t b[4096] = { 0 }; int size = MIN(p->iov.size, sizeof(b));
    if (!x->ep || (p->ep->type != USB_ENDPOINT_XFER_ISOC)) { p->status = USB_RET_NAK; return; }
    if (p->pid == USB_TOKEN_OUT) {
        usb_packet_copy(p, b, size); x->packets++; x->frames += size / (x->ch * x->bytes);
        if (size > x->max || size % (x->ch * x->bytes)) x->bad++;
        if (!x->f) { g_autofree char *z = g_strdup_printf("%s-ep%02x.raw", s->dump, n); x->f = fopen(z, "wb"); }
        if (x->f) { fwrite(b, 1, size, x->f); if (x->packets % 256 == 0) fflush(x->f); }
        return;
    }
    if (x->sync) { int hs = dev->speed == USB_SPEED_HIGH; uint32_t v = hs ? 6 << 16 : 48 << 14; for (i = 0; i < (hs ? 4 : 3); i++) b[i] = v >> (8 * i); size = MIN(size, hs ? 4 : 3); usb_packet_copy(p, b, size); return; }
    {
        int rate = x->rate ? x->rate : 48000; x->rest += rate / (dev->speed == USB_SPEED_HIGH ? 8000.0 : 1000.0); k = x->rest; x->rest -= k;
        size = MIN(size, k * x->ch * x->bytes);
        for (i = 0; i * x->ch * x->bytes < size; i++) { int32_t v = 0.25 * 2147483647 * sin(x->phase); x->phase += 2 * M_PI * (1000 + 100 * n) / rate;
            for (c = 0; c < x->ch; c++) for (k = 0; k < x->bytes; k++) b[(i * x->ch + c) * x->bytes + k] = v >> (8 * (4 - x->bytes + k)); }
        usb_packet_copy(p, b, size);
    }
}
static void hs_reset(USBDevice *dev) { }
static void hs_realize(USBDevice *dev, Error **errp)
{
    Headset *s = USB_HEADSET(dev); g_autofree char *z = NULL;
    if (!s->desc || !s->dump || !g_file_get_contents(s->desc, (char **)&s->d, &s->len, NULL) || s->len < 30) { error_setg(errp, "need desc=FILE and dump=PREFIX"); return; }
    s->len = MIN(s->len, 18 + W(s->d + 20)); s->clock = 48000;
    z = g_strdup_printf("%s-log.txt", s->dump); s->log = fopen(z, "a");
    dev->speed = s->speed && !strcmp(s->speed, "high") ? USB_SPEED_HIGH : USB_SPEED_FULL; dev->speedmask = 1 << dev->speed;
    if (s->report) g_file_get_contents(s->report, (char **)&s->rd, &s->rl, NULL);
    if (s->loud) for (int i = 0; i < 256; i++) s->mute[i][0] = 1;
    usb_ep_init(dev); say(s, "plugged in%s", s->loud ? ", muted at 0 dB" : "");
}
static void hs_unrealize(USBDevice *dev)
{
    Headset *s = USB_HEADSET(dev); int i; say(s, "pulled out"); for (i = 0; i < 16; i++) if (s->out[i].f) fclose(s->out[i].f); fclose(s->log); g_free(s->d);
}
static Property hs_props[] = { DEFINE_PROP_STRING("desc", Headset, desc), DEFINE_PROP_STRING("dump", Headset, dump), DEFINE_PROP_STRING("speed", Headset, speed), DEFINE_PROP_STRING("report", Headset, report), DEFINE_PROP_BOOL("loud", Headset, loud, false), DEFINE_PROP_END_OF_LIST() };
static void hs_class(ObjectClass *k, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(k); USBDeviceClass *u = USB_DEVICE_CLASS(k); device_class_set_props(dc, hs_props); set_bit(DEVICE_CATEGORY_SOUND, dc->categories);
    u->product_desc = "Pretend headset"; u->realize = hs_realize; u->unrealize = hs_unrealize; u->handle_reset = hs_reset; u->handle_control = hs_control; u->handle_data = hs_data;
}
static const TypeInfo hs_info = { .name = TYPE_USB_HEADSET, .parent = TYPE_USB_DEVICE, .instance_size = sizeof(Headset), .class_init = hs_class };
static void hs_register(void) { type_register_static(&hs_info); }
type_init(hs_register)
