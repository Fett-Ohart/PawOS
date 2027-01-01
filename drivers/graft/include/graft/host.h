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

/*
 * Both sides are compiled for x86-64, but by different rules:
 *   Linux side  "long" has 64 bits, parameters travel the Linux way   (Linux compiler)
 *   NT side     "long" has 32 bits, parameters travel the Windows way (Windows compiler)
 * Everything that crosses the border does it the Windows way. So every function here is
 * marked BORDER, and plain "long" may not appear in this file.
 */
#ifdef __KERNEL__
#define BORDER __attribute__((ms_abi))
#else
#define BORDER
#endif

typedef unsigned char      h_u8;
typedef unsigned short     h_u16;
typedef unsigned int       h_u32;
typedef unsigned long long h_u64;
typedef long long h_i64;

/* Room for one NT object (KDPC, KTIMER...). The NT side checks that it is big enough. */
typedef struct host_opaque
{
    h_u64 room[40];
} host_opaque;

typedef void (BORDER *host_fn)(void *arg);

/* ---- NT side, called by the Linux side (core/host_nt.c) ---- */

BORDER void  host_log(const char *line);
#ifndef __KERNEL__
void host_log_open(void *registry_path); /* DriverEntry's second parameter; the value LogFile there names the file */
void host_log_close(void);
/* Every text value of the subkey StartValues, from the key that host_log_open got */
void host_start_values(void (*each)(const char *name, const char *text));
int host_registry_text(void *registry_path, const unsigned short *name, char *text, size_t size); /* 1: found */
struct kpi_pci_info;
void *host_irq_start(void *owner, struct kpi_pci_info *info, int number, void **dev); /* core/interrupt_nt.c. Interrupts reach Linux once *dev is filled */
void host_irq_stop(void *irq);
void *host_first_device(void *driver);
#endif

/* Nonpaged and zeroed. Up to DISPATCH_LEVEL. */
BORDER void *host_alloc(size_t size);
BORDER void  host_free(void *p);

/* Zeroed, physically contiguous, below 4 GB. PASSIVE_LEVEL. */
BORDER void *host_dma_alloc(size_t size, h_u64 *phys);
BORDER void  host_dma_free(void *p, size_t size);

BORDER void *host_iomap(h_u64 phys, size_t size);
BORDER void  host_iounmap(void *p, size_t size);

BORDER h_u64 host_time_ms(void);
BORDER void  host_udelay(unsigned int us);
BORDER void  host_msleep(unsigned int ms);

/* Returns the level to give back to host_lower_irql(). Does nothing above DISPATCH_LEVEL. */
BORDER h_u8  host_raise_dispatch(void);
BORDER void  host_lower_irql(h_u8 old);

/* Deferred call: runs fn at DISPATCH_LEVEL. Queueing works at any level. */
BORDER void  host_dpc_init(host_opaque *d, host_fn fn, void *arg);
BORDER void  host_dpc_queue(host_opaque *d);
/* Waits until every deferred call that was running or queued has ended. PASSIVE_LEVEL. */
BORDER void  host_dpc_flush(void);

/* One-shot timer: runs fn at DISPATCH_LEVEL. */
BORDER void  host_timer_init(host_opaque *t, host_fn fn, void *arg);
BORDER void  host_timer_set(host_opaque *t, h_u32 ms);
BORDER int   host_timer_cancel(host_opaque *t);

/* Work item: runs fn at PASSIVE_LEVEL. */
BORDER void  host_work_init(host_opaque *w, host_fn fn, void *arg);
BORDER void  host_work_queue(host_opaque *w);

/* Recursive mutex. PASSIVE_LEVEL. */
BORDER void  host_mutex_init(host_opaque *m);
BORDER void  host_mutex_lock(host_opaque *m);
BORDER void  host_mutex_unlock(host_opaque *m);

/* ---- Bus glue, called by the Linux side (ndis/ndis_glue.c). "host" is its adapter. ---- */

BORDER int   host_pci_config(void *host, int offset, void *buffer, int size, int write);
BORDER int   host_irq_connect(void *host);
BORDER void  host_net_early(void *host, void *kpi); /* interrupts may go to kpi already, though kpi_probe() hasn't returned. NULL: no more */
BORDER void  host_irq_disconnect(void *host);
BORDER void  host_net_receive(void *host, const void *frame, h_u32 length);
BORDER void  host_net_link(void *host, int up);

/* ---- Linux side, called by the NT side (core/linuxkpi.c) ---- */

#define KPI_BARS 6

struct kpi_pci_info
{
    h_u16 vendor, device, subvendor, subdevice;
    h_u32 class_rev;            /* config dword 8: class << 8 | revision */
    h_u32 bus, devfn;
    h_u32 irq;                  /* Linux only uses it as a name for the interrupt */
    int   msi;                  /* the interrupt is a message of the card's own (MSI), nobody shares it */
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

typedef void (BORDER *kpi_fill_fn)(void *ctx, void *buffer);

#define KPI_RX_ALLMULTI 1
#define KPI_RX_PROMISC  2

BORDER int   kpi_init(void);           /* starts the layer and the Linux driver's module_init */
BORDER void  kpi_exit(void);
BORDER void *kpi_probe(const struct kpi_pci_info *info, void *host);
BORDER void  kpi_remove(void *kpi);
BORDER int   kpi_irq(void *kpi);       /* returns nonzero if the interrupt was ours */

BORDER int   kpi_net_open(void *kpi);
BORDER void  kpi_net_stop(void *kpi);
/* Up to DISPATCH_LEVEL. fill() copies the frame. Returns 0 when the frame was taken. */
BORDER int   kpi_net_send(void *kpi, h_u32 length, kpi_fill_fn fill, void *ctx);
BORDER void  kpi_net_rx_mode(void *kpi, int flags, const h_u8 (*list)[6], int count);
BORDER void  kpi_net_state(void *kpi, struct kpi_net_state *state);
BORDER void  kpi_net_check(void *kpi); /* call every few seconds: Linux's transmit watchdog */
BORDER void  kpi_net_selftest(void *kpi); /* runs the Linux driver's own card test, results go to the log */

/* ---- For drivers built on Linux's real headers (folder kernel/) ---- */

BORDER void *host_thread_id(void);
BORDER int host_cpu(void);
BORDER int host_cpu_count(void);
BORDER int host_irql(void);                             /* 0 = normal thread, 2 = NT may not switch threads */
BORDER int host_thread_start(host_fn fn, void *arg);
BORDER void host_threads_wait(void);                    /* until every thread that was started has really ended */
BORDER void host_event_init(host_opaque *e);
BORDER void host_event_set(host_opaque *e);
BORDER void host_event_wait(host_opaque *e, h_u64 ms);  /* ms 0: as long as it takes */
BORDER h_u64 host_time_ns(void);                        /* since boot, fine-grained */
BORDER void host_clock_fine(int on);                     /* NT's clock ticks every millisecond while on. PASSIVE_LEVEL */
BORDER h_u64 host_wall_ns(void);                        /* since 1970 */
BORDER h_u64 host_ram_pages(void);

enum { HOST_CACHED, HOST_UNCACHED, HOST_WRITECOMBINE };
BORDER void *host_iomap_as(h_u64 phys, size_t size, int cache);
BORDER void *host_block_alloc(size_t size, h_u64 max_phys); /* one piece of real memory, aligned to its size */
BORDER void host_on_each_cpu(host_fn fn, void *arg);    /* one after the other, in this thread. PASSIVE_LEVEL */
BORDER void host_empty_caches(void);                    /* every processor's whole cache, slow. DISPATCH_LEVEL or below */
BORDER int host_pci_space(h_u32 bus, h_u32 devfn, h_u32 at, void *data, h_u32 size, int write); /* returns bytes done */
BORDER int host_file_read(const char *name, void **data, size_t *size); /* below \\SystemRoot, or a whole NT path: /??/D:/x. PASSIVE_LEVEL. 0: done, -1: not there, -2: there, but no memory for it or can't be read */
BORDER int host_is_ram(h_u64 pfn);
BORDER int host_ram_in(h_u64 phys, h_u64 size);         /* is any of it NT's ordinary memory */
BORDER void *host_acpi_table(const char *name, h_u64 *phys, h_u32 *size); /* a copy for host_free, and where the real one is */
BORDER void *host_acpi_rom(h_u32 bus, h_u32 devfn, h_u16 vendor, h_u64 *phys, h_u32 *size); /* a chip's video BIOS from the ACPI method _ROM, one piece of real memory, read uncached. PASSIVE_LEVEL */
BORDER void host_acpi_rom_free(void *rom);
BORDER void host_power(int restart);                    /* 0: switch off in order, 1: restart at once */
BORDER void host_block_free(void *p);
/* Changes how the processors reach pages of ours at their usual address, and empties their caches. Returns how many it
 * couldn't change. PASSIVE_LEVEL */
BORDER unsigned int host_set_cache(void *const *pages, unsigned int count, int cache);
BORDER int host_get_cache(void *page);                  /* HOST_CACHED and so on, -1: neither */
BORDER h_u64 host_phys(void *p);
BORDER void *host_map_pages(const h_u64 *pfns, unsigned int count, int cache, void **cookie);
BORDER void host_unmap_pages(void *p, void *cookie);
BORDER void host_stay_loaded(void *driver_object);
BORDER void host_panic(const char *why);

/* A graphics card, as the video glue sees it. Every monitor it can feed at once is a "screen" with its own handle (kpi) */
#define KPI_SCREENS 4
struct kpi_mode { h_u32 width, height, hz, pitch; };
struct kpi_screen { h_u32 width, height, pitch, bpp; h_u64 phys, size; void *virt; }; /* virt: the picture isn't in one piece of real memory, but it is here */
BORDER int kpi_start(void);                                          /* once, before anything else here */
BORDER void host_monitors_changed(void *kpi);                        /* a cable came or went at the card with this first screen. PASSIVE_LEVEL, no locks held */
BORDER void *kpi_drm_probe(const struct kpi_pci_info *info, void **dev); /* the first screen. *dev: as for kpi_pci_probe */
BORDER void *kpi_drm_screen(void *kpi, int nr);                       /* the same card's others: 1, 2, ... NULL: no more */
BORDER int kpi_drm_monitor(void *kpi, unsigned char *edid, int size); /* 1: one is plugged in. edid stays as it is if the monitor doesn't say what it is */
BORDER int kpi_drm_modes(void *kpi, struct kpi_mode *list, int max);  /* returns how many, 0 without a monitor */
BORDER int kpi_drm_set_mode(void *kpi, h_u32 width, h_u32 height, h_u32 bpp, struct kpi_screen *out);
BORDER h_u32 kpi_drm_pitch(h_u32 width);                              /* bytes from one line to the next */
BORDER void kpi_drm_off(void *kpi);                                  /* NT doesn't use this screen now. The last one stays on */

/* The door for programs, kernel/door.c. All in the program's own thread, PASSIVE_LEVEL. Results below 0 are Linux's errors */
struct pawdoor_info;
struct kpi_map { void *cookie; h_u64 *pfns; unsigned int count; int cache; int is_io; };
BORDER int kpi_door_info(int card, struct pawdoor_info *out);        /* card 0, 1, ... below 0: no such card */
/* The card's own small text files by name, as on Linux. Read: how many letters. Write: 0. Unknown name: -2 */
BORDER int kpi_card_read(int card, const char *name, char *buf, int size, h_u32 pid, const char *program);
BORDER int kpi_card_write(int card, const char *name, const char *text, int at_start, h_u32 pid, const char *program);
/* The light behind a laptop's screen, 0 (off) to 100. level below 0: only ask. Returns the level */
BORDER int kpi_light(int level);
BORDER int kpi_door_open(int card, int card_node, h_u32 pid, const char *name, void **door);
BORDER long long kpi_door_ioctl(void *door, h_u32 request, h_u64 argument, h_u32 pid, const char *name);
BORDER int kpi_door_map(void *door, h_u64 offset, h_u64 size, h_u32 pid, const char *name, struct kpi_map *out);
BORDER void kpi_door_unmap(struct kpi_map *map);
BORDER void kpi_door_close(void *door);
BORDER void kpi_door_end(void);         /* waits until everything programs let go of is really gone */
/* A file that programs share, by NT handle. door/door_nt.c has the handles, kernel/door.c and device.c the files. Handles are the calling program's */
BORDER int host_file_new(void);                 /* a handle without a file yet, below 0: Linux's error */
BORDER int host_file_give(int handle, void *file);  /* 0: the handle owns the file now */
BORDER void host_file_drop(int handle);
BORDER void *host_file_get(int handle);         /* held once more, or NULL */
BORDER void kpi_file_hold(void *file);
BORDER void kpi_file_put(void *file);
BORDER long long kpi_file_ioctl(void *file, h_u32 request, h_u64 argument, h_u32 pid, const char *name);
BORDER h_i64 kpi_file_size(void *file);
BORDER int kpi_file_wait(void *file, int write, h_i64 ns, h_u32 pid, const char *name); /* ns below 0: as long as it takes */
BORDER int kpi_file_map(void *file, h_u64 offset, h_u64 size, h_u32 pid, const char *name, struct kpi_map *out);
/* door/door_nt.c. driver_object NULL: makes one of its own, for frames whose own one belongs to somebody else */
int door_start(void *driver_object);
void door_end(void);
BORDER size_t host_copy_user(void *to, const void *from, size_t n, int to_user); /* returns how many bytes are left */
BORDER int host_thread_dying(void);

/* Interrupts. The first runs in the interrupt itself, says whether it was ours, and quiets the card.
 * If it says 1, call the second in a DPC: that's where Linux's handlers run. dev is what probe gave. */
BORDER int kpi_irq_quiet(void *dev);
BORDER void kpi_irq_work(void *dev);

/* For drivers without a glue of their own, and for tests */
BORDER void kpi_options(const char *text);              /* "name=value name=value", before kpi_start */
BORDER int kpi_pci_knows(const struct kpi_pci_info *info);           /* 1: this driver is for cards like that */
BORDER int kpi_pci_probe(const struct kpi_pci_info *info, void **dev); /* 0: runs. *dev is set before the driver starts */
BORDER void kpi_pci_remove(void *dev);
BORDER void kpi_end(void);                               /* the opposite of kpi_start. The driver may go after host_threads_wait() */
