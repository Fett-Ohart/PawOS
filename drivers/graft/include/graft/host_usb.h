/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     The border for USB drivers. Same rules as host.h: plain C types, both sides may read it.
 *
 * PawOS's own USB stack finds the gadget, gives it an address and moves the bytes (usb/usb_glue.c).
 * Linux's own USB core reads its descriptors and picks the driver (kernel/families/usb/bridge.c).
 */

#pragma once
#include <graft/host.h>

enum { HOST_USB_CONTROL, HOST_USB_ISO, HOST_USB_BULK, HOST_USB_INT }; /* same numbers as in an endpoint descriptor */
enum { HOST_USB_LOW, HOST_USB_FULL, HOST_USB_HIGH, HOST_USB_SUPER };

/* How a transfer ended */
enum
{
    HOST_USB_OK,
    HOST_USB_CANCELED,
    HOST_USB_STALL,
    HOST_USB_GONE,          /* unplugged */
    HOST_USB_BABBLE,        /* the gadget sent more than asked for */
    HOST_USB_NOT_RUN,       /* isochronous: this packet's turn was missed */
    HOST_USB_NO_MEMORY,
    HOST_USB_REFUSED,       /* PawOS's USB stack doesn't take this request */
    HOST_USB_ERROR          /* anything else on the wire */
};

struct host_usb_packet { h_u32 offset, length, actual; int status; };

/* One transfer. The Linux side owns the memory and leaves it alone until kpi_usb_done(). */
struct host_usb_transfer
{
    void *linux_urb;
    h_u8  endpoint;         /* with 0x80 for "in"; 0 for control */
    h_u8  type;
    h_u8  setup[8];
    void *buffer;           /* NT's nonpaged memory */
    h_u32 length;
    int   packets;          /* isochronous only */
    struct host_usb_packet *packet;
    /* the answer */
    h_u32 actual;
    int   status;
    int   errors;
    /* the NT side's own */
    host_opaque nt;
};

/* ---- NT side (usb/usb_glue.c). "host" is its device ---- */

/* Up to DISPATCH_LEVEL. HOST_USB_OK: kpi_usb_done() comes exactly once. Anything else: it won't come. */
BORDER int   host_usb_submit(void *host, struct host_usb_transfer *t);
BORDER void  host_usb_cancel(void *host, struct host_usb_transfer *t);
/* PASSIVE_LEVEL, they wait. Return HOST_USB_*. */
BORDER int   host_usb_configure(void *host, const void *descriptor, h_u32 length); /* the whole configuration descriptor, NULL: none */
BORDER int   host_usb_interface(void *host, int number, int setting);
BORDER int   host_usb_clear_halt(void *host, h_u8 endpoint);
BORDER int   host_usb_reset(void *host);
BORDER h_u32 host_usb_frame(void *host);

/* ---- For ndis/ndis_glue.c, which has a device of its own (usb/usb_glue.c with GRAFT_USB_NET) ---- */
#ifndef __KERNEL__
void *host_usb_open(void *device, void *below, int *speed);
int   host_usb_here(void *host);                               /* 0: pulled out */
void  host_usb_close(void *host);                              /* waits for the last transfer */
#endif

/* ---- Linux side (kernel/families/usb/bridge.c) ---- */

BORDER int   kpi_usb_probe(void *host, int speed, void **dev);  /* PASSIVE_LEVEL. 0: the gadget is there, with or without a driver for it */
BORDER int   kpi_usb_driven(void *dev);                         /* how many of its interfaces have a Linux driver */
BORDER void  kpi_usb_gone(void *dev);                           /* unplugged: no more transfers. Up to DISPATCH_LEVEL */
BORDER void  kpi_usb_remove(void *dev);                         /* PASSIVE_LEVEL */
BORDER void  kpi_usb_done(struct host_usb_transfer *t);         /* up to DISPATCH_LEVEL */

/* A gadget that is a network card (kernel/families/usb-net/start.c), for ndis/ndis_glue.c. Takes the place of kpi_probe() */
BORDER void *kpi_net_probe_usb(void *gadget, int speed, void *host);
BORDER void  kpi_net_unplugged(void *kpi);                      /* before kpi_net_stop(), when it was pulled out */

BORDER void  kpi_usb_end(void);                                /* no gadget left, before kpi_end() */
