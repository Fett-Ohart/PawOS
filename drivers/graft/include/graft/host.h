/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     The narrow border between the Linux side and the NT side
 *
 * Linux headers and NT headers define the same names differently, so no file may
 * include both. This header is the only thing the two sides share. It uses plain C
 * types only.
 */

#pragma once

#ifndef __KERNEL__
#include <stddef.h>
#else
/* The C library's headers bring Windows error numbers along. Linux has its own. */
typedef __SIZE_TYPE__ size_t;
#define NULL ((void *)0)
#endif

typedef unsigned char      h_u8;
typedef unsigned short     h_u16;
typedef unsigned int       h_u32;
typedef unsigned long long h_u64;

/* Room for one NT object (KDPC, KTIMER...). The NT side checks that it is big enough. */
typedef struct host_opaque
{
    h_u64 room[40];
} host_opaque;

typedef void (*host_fn)(void *arg);

/* ---- NT side, called by the Linux side (core/host_nt.c) ---- */

void  host_log(const char *line);

/* Nonpaged and zeroed. Up to DISPATCH_LEVEL. */
void *host_alloc(size_t size);
void  host_free(void *p);

/* Zeroed, physically contiguous, below 4 GB. PASSIVE_LEVEL. */
void *host_dma_alloc(size_t size, h_u64 *phys);
void  host_dma_free(void *p, size_t size);

void *host_iomap(h_u64 phys, size_t size);
void  host_iounmap(void *p, size_t size);

h_u64 host_time_ms(void);
void  host_udelay(unsigned int us);
void  host_msleep(unsigned int ms);

/* Returns the level to give back to host_lower_irql(). Does nothing above DISPATCH_LEVEL. */
h_u8  host_raise_dispatch(void);
void  host_lower_irql(h_u8 old);

/* Deferred call: runs fn at DISPATCH_LEVEL. Queueing works at any level. */
void  host_dpc_init(host_opaque *d, host_fn fn, void *arg);
void  host_dpc_queue(host_opaque *d);
/* Waits until every deferred call that was running or queued has ended. PASSIVE_LEVEL. */
void  host_dpc_flush(void);

/* One-shot timer: runs fn at DISPATCH_LEVEL. */
void  host_timer_init(host_opaque *t, host_fn fn, void *arg);
void  host_timer_set(host_opaque *t, h_u32 ms);
int   host_timer_cancel(host_opaque *t);

/* Work item: runs fn at PASSIVE_LEVEL. */
void  host_work_init(host_opaque *w, host_fn fn, void *arg);
void  host_work_queue(host_opaque *w);

/* Recursive mutex. PASSIVE_LEVEL. */
void  host_mutex_init(host_opaque *m);
void  host_mutex_lock(host_opaque *m);
void  host_mutex_unlock(host_opaque *m);

/* ---- Bus glue, called by the Linux side (ndis/ndis_glue.c). "host" is its adapter. ---- */

int   host_pci_config(void *host, int offset, void *buffer, int size, int write);
int   host_irq_connect(void *host);
void  host_irq_disconnect(void *host);
void  host_net_receive(void *host, const void *frame, h_u32 length);
void  host_net_link(void *host, int up);

/* ---- Linux side, called by the NT side (core/linuxkpi.c) ---- */

#define KPI_BARS 6

struct kpi_pci_info
{
    h_u16 vendor, device, subvendor, subdevice;
    h_u32 class_rev;            /* config dword 8: class << 8 | revision */
    h_u32 bus, devfn;
    h_u32 irq;                  /* for messages only */
    struct
    {
        h_u64 start;
        h_u64 length;
        int   is_io;
    } bar[KPI_BARS];
};

struct kpi_net_state
{
    h_u8  mac[6];
    int   link;
    h_u32 speed_mbps;
    h_u32 mtu;
    h_u64 rx_ok, tx_ok, rx_err, tx_err, rx_nobuf;
};

typedef void (*kpi_fill_fn)(void *ctx, void *buffer);

#define KPI_RX_ALLMULTI 1
#define KPI_RX_PROMISC  2

int   kpi_init(void);           /* starts the layer and the Linux driver's module_init */
void  kpi_exit(void);
void *kpi_probe(const struct kpi_pci_info *info, void *host);
void  kpi_remove(void *kpi);
int   kpi_irq(void *kpi);       /* returns nonzero if the interrupt was ours */

int   kpi_net_open(void *kpi);
void  kpi_net_stop(void *kpi);
/* Up to DISPATCH_LEVEL. fill() copies the frame. Returns 0 when the frame was taken. */
int   kpi_net_send(void *kpi, h_u32 length, kpi_fill_fn fill, void *ctx);
void  kpi_net_rx_mode(void *kpi, int flags, const h_u8 (*list)[6], int count);
void  kpi_net_state(void *kpi, struct kpi_net_state *state);
void  kpi_net_check(void *kpi); /* call every few seconds: Linux's transmit watchdog */
void  kpi_net_selftest(void *kpi); /* runs the Linux driver's own card test, results go to the log */
