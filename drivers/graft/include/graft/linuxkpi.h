/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     What a Linux driver expects to find in the kernel's own headers
 *
 * Every linux/xyz.h in include/linux leads here. It holds only what the grafted
 * drivers use. When a new driver doesn't compile, the missing piece goes in here or in
 * core/linuxkpi.c, and never into the driver.
 *
 * This side is built by a Linux compiler, so "unsigned long" has 64 bits as every driver
 * expects. tools/elf2coff.py then turns the result into something our linker understands.
 */

#pragma once

#include <graft/host.h>

typedef __builtin_va_list va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, type)   __builtin_va_arg(ap, type)
#define va_end(ap)         __builtin_va_end(ap)
#define offsetof(t, m)     __builtin_offsetof(t, m)
#define INT_MAX            0x7fffffff
#define UINT_MAX           0xffffffffu

/* ---- Types ---- */

typedef unsigned char      u8, __u8, uint8_t;
typedef unsigned short     u16, __u16, uint16_t;
typedef unsigned int       u32, __u32, uint32_t;
typedef unsigned long long u64, __u64, uint64_t;
typedef signed char        s8, __s8;
typedef short              s16, __s16;
typedef int                s32, __s32;
typedef long long          s64, __s64;
typedef u16 __le16, __be16, __sum16;
typedef u32 __le32, __be32, __wsum;
typedef u64 __le64, __be64;
typedef u64 dma_addr_t, phys_addr_t, resource_size_t, netdev_features_t;
typedef unsigned int gfp_t;
typedef unsigned short umode_t;
typedef unsigned long long kpi_uptr;
#define bool  _Bool
#define true  1
#define false 0

/* ---- Compiler words ---- */

#define __iomem
#define __user
#define __init
#define __exit
#define __maybe_unused      __attribute__((unused))
#define __packed            __attribute__((packed))
#define __aligned(x)        __attribute__((aligned(x)))
#define ____cacheline_aligned __aligned(64)
#ifndef __always_inline
#define __always_inline     inline __attribute__((always_inline))
#endif
#define __printf(a, b)
#define fallthrough         __attribute__((fallthrough))
#define likely(x)           __builtin_expect(!!(x), 1)
#define unlikely(x)         __builtin_expect(!!(x), 0)
#define barrier()           __asm__ __volatile__("" ::: "memory")
#define READ_ONCE(x)        (*(const volatile __typeof__(x) *)&(x))
#define WRITE_ONCE(x, v)    (*(volatile __typeof__(x) *)&(x) = (v))
#define mb()                __sync_synchronize()
#define rmb()               mb()
#define wmb()               mb()
#define dma_rmb()           barrier()   /* x86 keeps these in order by itself */
#define dma_wmb()           barrier()
#define cpu_relax()         __builtin_ia32_pause()
#define BUILD_BUG_ON(x)     _Static_assert(!(x), #x)

#define container_of(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define ARRAY_SIZE(a)       (sizeof(a) / sizeof((a)[0]))
#define BIT(n)              (1UL << (n))
#define BIT_ULL(n)          (1ULL << (n))
#define ALIGN(x, a)         (((x) + (a) - 1) & ~((__typeof__(x))(a) - 1))
#define min(a, b) ({ __typeof__(a) _a = (a); __typeof__(b) _b = (b); _a < _b ? _a : _b; })
#define max(a, b) ({ __typeof__(a) _a = (a); __typeof__(b) _b = (b); _a > _b ? _a : _b; })
#define min_t(t, a, b)      min((t)(a), (t)(b))
#define max_t(t, a, b)      max((t)(a), (t)(b))

/* ---- Errors ---- */

#include <asm-generic/errno.h>
#define MAX_ERRNO    4095
#define IS_ERR(p)    ((kpi_uptr)(p) >= (kpi_uptr)-MAX_ERRNO)
#define PTR_ERR(p)   ((int)(long long)(p))
#define ERR_PTR(e)   ((void *)(long long)(e))
#define IS_ERR_OR_NULL(p)  (!(p) || IS_ERR(p))
#define PTR_ERR_OR_ZERO(p) (IS_ERR(p) ? PTR_ERR(p) : 0)

/* ---- Byte order: x86 is little-endian, like the hardware ---- */

#define cpu_to_le16(x) ((__le16)(x))
#define cpu_to_le32(x) ((__le32)(x))
#define cpu_to_le64(x) ((__le64)(x))
#define le16_to_cpu(x) ((u16)(x))
#define le32_to_cpu(x) ((u32)(x))
#define le64_to_cpu(x) ((u64)(x))
#define le16_to_cpus(p) do { (void)(p); } while (0)
#define le32_to_cpus(p) do { (void)(p); } while (0)
#define htons(x) __builtin_bswap16(x)
#define ntohs(x) __builtin_bswap16(x)
#define htonl(x) __builtin_bswap32(x)
#define ntohl(x) __builtin_bswap32(x)
#define cpu_to_be16(x) htons(x)
#define be16_to_cpu(x) ntohs(x)

static inline void put_unaligned_le32(u32 v, void *p) { __builtin_memcpy(p, &v, 4); }
static inline u32 get_unaligned_le32(const void *p) { u32 v; __builtin_memcpy(&v, p, 4); return v; }

/* ---- Memory and strings ---- */

void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int   memcmp(const void *a, const void *b, size_t n);
char *strcpy(char *d, const char *s);
int   strcmp(const char *a, const char *b);
size_t strlen(const char *s);
int   strscpy(char *d, const char *s, size_t n);
int   vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
int   snprintf(char *buf, size_t size, const char *fmt, ...);

#define GFP_KERNEL 0u
#define GFP_ATOMIC 1u
#define __GFP_ZERO 2u
static inline void *kzalloc(size_t n, gfp_t f) { (void)f; return host_alloc(n); }
static inline void *kmalloc(size_t n, gfp_t f) { return kzalloc(n, f); }
static inline void *kcalloc(size_t c, size_t n, gfp_t f)
{
    return (n && c > (size_t)-1 / n) ? NULL : kzalloc(c * n, f);
}
static inline void kfree(const void *p) { if (p) host_free((void *)p); }

/* ---- Messages ---- */

#define KERN_ERR     ""
#define KERN_WARNING ""
#define KERN_NOTICE  ""
#define KERN_INFO    ""
#define KERN_DEBUG   ""
#ifndef KBUILD_MODNAME
#define KBUILD_MODNAME "graft"
#endif
#ifndef pr_fmt
#define pr_fmt(fmt) fmt
#endif
int printk(const char *fmt, ...);
#define pr_err(fmt, ...)    printk(KERN_ERR pr_fmt(fmt), ##__VA_ARGS__)
#define pr_warn(fmt, ...)   printk(KERN_WARNING pr_fmt(fmt), ##__VA_ARGS__)
#define pr_info(fmt, ...)   printk(KERN_INFO pr_fmt(fmt), ##__VA_ARGS__)
#define pr_debug(fmt, ...)  do { if (0) printk(fmt, ##__VA_ARGS__); } while (0)

/* ---- Time ---- */

#define HZ 1000
#define jiffies ((unsigned long)host_time_ms())
#define time_after(a, b)    ((long)((b) - (a)) < 0)
#define time_before(a, b)   time_after(b, a)
#define msecs_to_jiffies(m) ((unsigned long)(m))
#define round_jiffies(j)    (j)
#define udelay(n)           host_udelay(n)
#define mdelay(n)           host_udelay((n) * 1000)
#define msleep(n)           host_msleep(n)
static inline unsigned long msleep_interruptible(unsigned int ms) { host_msleep(ms); return 0; }

struct timer_list
{
    host_opaque t;
    void (*function)(struct timer_list *);
    int stopping;
};
void timer_setup(struct timer_list *t, void (*fn)(struct timer_list *), unsigned int flags);
int  mod_timer(struct timer_list *t, unsigned long expires);
int  timer_delete_sync(struct timer_list *t);
#define timer_container_of(var, t, field) container_of(t, __typeof__(*var), field)

struct work_struct
{
    host_opaque w;
    void (*func)(struct work_struct *);
    volatile int state;
};
void kpi_work_init(struct work_struct *w, void (*fn)(struct work_struct *));
int  schedule_work(struct work_struct *w);
int  cancel_work_sync(struct work_struct *w);
#define INIT_WORK(w, f) kpi_work_init(w, f)

/* ---- Locks ----
 * spin_lock:          stay on this processor (DISPATCH_LEVEL), then spin.
 * spin_lock_irqsave:  also switch interrupts off, because the driver takes the same
 *                     lock in its interrupt handler. Don't call NT in there. */

typedef struct { volatile int locked; h_u8 irql; } spinlock_t;
#define spin_lock_init(l) do { (l)->locked = 0; (l)->irql = 0; } while (0)
static inline void kpi_spin(spinlock_t *l)
{
    while (__sync_lock_test_and_set(&l->locked, 1))
        while (l->locked) cpu_relax();
}
static inline void kpi_unspin(spinlock_t *l) { __sync_lock_release(&l->locked); }
static inline void spin_lock(spinlock_t *l)
{
    h_u8 old = host_raise_dispatch();
    kpi_spin(l);
    l->irql = old;
}
static inline void spin_unlock(spinlock_t *l)
{
    h_u8 old = l->irql;
    kpi_unspin(l);
    host_lower_irql(old);
}
#define spin_lock_bh(l)   spin_lock(l)
#define spin_unlock_bh(l) spin_unlock(l)

_Static_assert(sizeof(long) == 8, "build the Linux side with a Linux compiler");
static inline unsigned long kpi_irq_save(void)
{
    u64 f;
    __asm__ __volatile__("pushf; pop %0; cli" : "=r"(f) :: "memory");
    return f;
}
static inline void kpi_irq_restore(unsigned long f)
{
    if (f & 0x200) __asm__ __volatile__("sti" ::: "memory");
    else barrier();
}
#define spin_lock_irqsave(l, f)      do { (f) = kpi_irq_save(); kpi_spin(l); } while (0)
#define spin_unlock_irqrestore(l, f) do { kpi_unspin(l); kpi_irq_restore(f); } while (0)
#define spin_lock_irq(l)             do { (void)kpi_irq_save(); kpi_spin(l); } while (0)
#define spin_unlock_irq(l)           do { kpi_unspin(l); kpi_irq_restore(0x200); } while (0)

/* ---- Modules ---- */

#define THIS_MODULE NULL
#define MODULE_AUTHOR(x)
#define MODULE_DESCRIPTION(x)
#define MODULE_LICENSE(x)
#define MODULE_VERSION(x)
#define MODULE_FIRMWARE(x)
#define MODULE_PARM_DESC(a, b)
#define MODULE_DEVICE_TABLE(a, b)
#define module_param(a, b, c)
#define EXPORT_SYMBOL(x)
#define EXPORT_SYMBOL_GPL(x)
#define module_init(f) int  kpi_module_init(void) { return f(); }
#define module_exit(f) void kpi_module_exit(void) { f(); }
int  kpi_module_init(void);
void kpi_module_exit(void);
enum { SYSTEM_RUNNING, SYSTEM_POWER_OFF };
#define system_state SYSTEM_RUNNING

/* ---- Devices and PCI ---- */

struct dev_pm_ops { int dummy; };
#define DEFINE_SIMPLE_DEV_PM_OPS(name, s, r) \
    const struct dev_pm_ops name = { 0 * sizeof(s) * sizeof(r) }
#define pm_sleep_ptr(p) (p)
struct device_driver { const char *name; const struct dev_pm_ops *pm; };
struct device { void *driver_data; };
static inline void *dev_get_drvdata(const struct device *d) { return d->driver_data; }
static inline void dev_set_drvdata(struct device *d, void *v) { d->driver_data = v; }
/* NT decides about waking up the PC. We don't offer it yet. */
static inline int  device_set_wakeup_enable(struct device *d, bool on) { (void)d; (void)on; return 0; }
static inline bool device_can_wakeup(struct device *d) { (void)d; return false; }

#define PCI_ANY_ID                 (~0u)
#define PCI_VENDOR_ID_INTEL        0x8086
#define PCI_CLASS_NETWORK_ETHERNET 0x0200
#define PCI_FUNC(devfn)            ((devfn) & 7)
#define PCI_SLOT(devfn)            (((devfn) >> 3) & 31)
#define IORESOURCE_IO              0x100
#define IORESOURCE_MEM             0x200
enum { PCI_D0, PCI_D1, PCI_D2, PCI_D3hot, PCI_D3cold };

struct pci_device_id { u32 vendor, device, subvendor, subdevice, class, class_mask; u64 driver_data; };
struct resource { u64 start, length; u32 flags; };

struct pci_dev
{
    u16 vendor, device, subsystem_vendor, subsystem_device;
    u32 class;
    u8  revision;
    unsigned int devfn;
    int irq;                    /* a made-up number: request_irq() finds the device by it */
    char name[16];
    struct device dev;
    struct resource resource[KPI_BARS];
    struct { void *base; size_t size; } maps[KPI_BARS];
    int (*irq_handler)(int, void *);
    void *irq_cookie;
    void *host;
    struct pci_driver *driver;
    struct net_device *netdev;
    struct pci_dev *next;
};
#define to_pci_dev(d) container_of(d, struct pci_dev, dev)

typedef int pci_channel_state_t;
enum { pci_channel_io_normal = 1, pci_channel_io_frozen, pci_channel_io_perm_failure };
typedef int pci_ers_result_t;
enum { PCI_ERS_RESULT_NONE = 1, PCI_ERS_RESULT_CAN_RECOVER, PCI_ERS_RESULT_NEED_RESET,
       PCI_ERS_RESULT_DISCONNECT, PCI_ERS_RESULT_RECOVERED };
struct pci_error_handlers
{
    pci_ers_result_t (*error_detected)(struct pci_dev *, pci_channel_state_t);
    pci_ers_result_t (*slot_reset)(struct pci_dev *);
    void (*resume)(struct pci_dev *);
};
struct pci_driver
{
    const char *name;
    const struct pci_device_id *id_table;
    int  (*probe)(struct pci_dev *, const struct pci_device_id *);
    void (*remove)(struct pci_dev *);
    void (*shutdown)(struct pci_dev *);
    const struct pci_error_handlers *err_handler;
    struct device_driver driver;
};
int  pci_register_driver(struct pci_driver *d);
void pci_unregister_driver(struct pci_driver *d);
int  pci_enable_device(struct pci_dev *p);
void pci_disable_device(struct pci_dev *p);
void pci_set_master(struct pci_dev *p);
int  pci_read_config_word(struct pci_dev *p, int where, u16 *v);
int  pci_write_config_word(struct pci_dev *p, int where, u16 v);
void __iomem *pci_iomap(struct pci_dev *p, int bar, unsigned long max);
void pci_iounmap(struct pci_dev *p, void __iomem *addr);
static inline const char *pci_name(const struct pci_dev *p) { return p->name; }
static inline void *pci_get_drvdata(struct pci_dev *p) { return p->dev.driver_data; }
static inline void pci_set_drvdata(struct pci_dev *p, void *v) { p->dev.driver_data = v; }
#define pci_resource_start(p, b) ((p)->resource[b].start)
#define pci_resource_len(p, b)   ((p)->resource[b].length)
#define pci_resource_flags(p, b) ((p)->resource[b].flags)
/* NT hands the regions to exactly one driver before we are even loaded */
static inline int  pci_request_regions(struct pci_dev *p, const char *n) { (void)p; (void)n; return 0; }
static inline void pci_release_regions(struct pci_dev *p) { (void)p; }
/* NT's PCI bus driver owns the power states */
static inline void pci_pme_active(struct pci_dev *p, bool on) { (void)p; (void)on; }
static inline int  pci_enable_wake(struct pci_dev *p, int s, bool on) { (void)p; (void)s; (void)on; return 0; }
static inline int  pci_wake_from_d3(struct pci_dev *p, bool on) { (void)p; (void)on; return 0; }
static inline int  pci_set_power_state(struct pci_dev *p, int s) { (void)p; (void)s; return 0; }
static inline int  pci_prepare_to_sleep(struct pci_dev *p) { (void)p; return 0; }

typedef int irqreturn_t;
#define IRQ_NONE    0
#define IRQ_HANDLED 1
#define IRQF_SHARED 0x80
int  request_irq(unsigned int irq, irqreturn_t (*h)(int, void *), unsigned long flags,
                 const char *name, void *cookie);
void free_irq(unsigned int irq, void *cookie);

/* ---- Registers. Port numbers and mapped memory share one pointer type, as in Linux. ---- */

#define KPI_IS_PORT(p) ((kpi_uptr)(p) < 0x10000)
#define KPI_IO(bits, type, sfx) \
static inline type ioread##bits(const volatile void __iomem *p) \
{ \
    type v; \
    if (KPI_IS_PORT(p)) \
        __asm__ __volatile__("in" sfx " %w1, %0" : "=a"(v) : "Nd"((u16)(kpi_uptr)p) : "memory"); \
    else { v = *(const volatile type *)p; barrier(); } \
    return v; \
} \
static inline void iowrite##bits(type v, volatile void __iomem *p) \
{ \
    if (KPI_IS_PORT(p)) \
        __asm__ __volatile__("out" sfx " %0, %w1" :: "a"(v), "Nd"((u16)(kpi_uptr)p) : "memory"); \
    else { barrier(); *(volatile type *)p = v; } \
}
KPI_IO(8, u8, "b")
KPI_IO(16, u16, "w")
KPI_IO(32, u32, "l")
#define readb  ioread8
#define readw  ioread16
#define readl  ioread32
#define writeb iowrite8
#define writew iowrite16
#define writel iowrite32

/* ---- DMA. x86 keeps caches and devices in step, so "sync" has nothing to do. ---- */

enum dma_data_direction { DMA_BIDIRECTIONAL, DMA_TO_DEVICE, DMA_FROM_DEVICE, DMA_NONE };
#define DMA_BIT_MASK(n)   (((n) == 64) ? ~0ULL : ((1ULL << (n)) - 1))
#define DMA_MAPPING_ERROR (~0ULL)
static inline int dma_set_mask(struct device *d, u64 mask) { (void)d; return mask >= 0xffffffffULL ? 0 : -EIO; }
#define dma_set_coherent_mask     dma_set_mask
#define dma_set_mask_and_coherent dma_set_mask
void *dma_alloc_coherent(struct device *d, size_t n, dma_addr_t *h, gfp_t f);
void  dma_free_coherent(struct device *d, size_t n, void *p, dma_addr_t h);
dma_addr_t dma_map_single(struct device *d, void *p, size_t n, enum dma_data_direction dir);
#define dma_mapping_error(d, a) ((a) == DMA_MAPPING_ERROR)
#define dma_unmap_single(d, a, n, dir)             do { (void)(a); } while (0)
#define dma_sync_single_for_cpu(d, a, n, dir)      barrier()
#define dma_sync_single_for_device(d, a, n, dir)   barrier()
struct dma_pool;
struct dma_pool *dma_pool_create(const char *n, struct device *d, size_t size, size_t align, size_t boundary);
void *dma_pool_zalloc(struct dma_pool *p, gfp_t f, dma_addr_t *h);
void  dma_pool_free(struct dma_pool *p, void *v, dma_addr_t h);
void  dma_pool_destroy(struct dma_pool *p);

/* ---- Firmware: not offered yet, so drivers that can live without it do ---- */

struct firmware { size_t size; const u8 *data; };
int  request_firmware(const struct firmware **fw, const char *name, struct device *d);
void release_firmware(const struct firmware *fw);

/* ---- Bitmaps and link modes ---- */

#define BITS_PER_LONG      (8 * (int)sizeof(long))
#define BITS_TO_LONGS(n)   (((n) + BITS_PER_LONG - 1) / BITS_PER_LONG)
#define DECLARE_BITMAP(name, bits) unsigned long name[BITS_TO_LONGS(bits)]
#include <linux/const.h>
#include <linux/if_ether.h>
#include <linux/ethtool.h>
#define __ETHTOOL_DECLARE_LINK_MODE_MASK(name) DECLARE_BITMAP(name, __ETHTOOL_LINK_MODE_MASK_NBITS)
#define KPI_LM_LONGS BITS_TO_LONGS(__ETHTOOL_LINK_MODE_MASK_NBITS)
static inline int linkmode_test_bit(int n, const unsigned long *m)
{
    return (m[n / BITS_PER_LONG] >> (n % BITS_PER_LONG)) & 1;
}
static inline void linkmode_mod_bit(int n, unsigned long *m, int set)
{
    if (set) m[n / BITS_PER_LONG] |= 1UL << (n % BITS_PER_LONG);
    else m[n / BITS_PER_LONG] &= ~(1UL << (n % BITS_PER_LONG));
}
#define linkmode_set_bit(n, m)   linkmode_mod_bit(n, m, 1)
#define linkmode_clear_bit(n, m) linkmode_mod_bit(n, m, 0)
static inline void linkmode_zero(unsigned long *m) { memset(m, 0, KPI_LM_LONGS * sizeof(long)); }
void ethtool_convert_legacy_u32_to_link_mode(unsigned long *dst, u32 legacy);
bool ethtool_convert_link_mode_to_legacy_u32(u32 *legacy, const unsigned long *src);

struct ethtool_link_ksettings
{
    struct ethtool_link_settings base;
    struct
    {
        __ETHTOOL_DECLARE_LINK_MODE_MASK(supported);
        __ETHTOOL_DECLARE_LINK_MODE_MASK(advertising);
        __ETHTOOL_DECLARE_LINK_MODE_MASK(lp_advertising);
    } link_modes;
    u32 lanes;
};
enum ethtool_phys_id_state { ETHTOOL_ID_INACTIVE, ETHTOOL_ID_ACTIVE, ETHTOOL_ID_ON, ETHTOOL_ID_OFF };
struct kernel_ethtool_ringparam { u32 dummy; };
struct kernel_ethtool_ts_info { u32 dummy; };
struct netlink_ext_ack { u32 dummy; };
struct net_device;
struct ethtool_ops
{
    void (*get_drvinfo)(struct net_device *, struct ethtool_drvinfo *);
    int  (*get_regs_len)(struct net_device *);
    void (*get_regs)(struct net_device *, struct ethtool_regs *, void *);
    void (*get_wol)(struct net_device *, struct ethtool_wolinfo *);
    int  (*set_wol)(struct net_device *, struct ethtool_wolinfo *);
    u32  (*get_msglevel)(struct net_device *);
    void (*set_msglevel)(struct net_device *, u32);
    int  (*nway_reset)(struct net_device *);
    u32  (*get_link)(struct net_device *);
    int  (*get_eeprom_len)(struct net_device *);
    int  (*get_eeprom)(struct net_device *, struct ethtool_eeprom *, u8 *);
    int  (*set_eeprom)(struct net_device *, struct ethtool_eeprom *, u8 *);
    void (*get_ringparam)(struct net_device *, struct ethtool_ringparam *,
                          struct kernel_ethtool_ringparam *, struct netlink_ext_ack *);
    int  (*set_ringparam)(struct net_device *, struct ethtool_ringparam *,
                          struct kernel_ethtool_ringparam *, struct netlink_ext_ack *);
    void (*self_test)(struct net_device *, struct ethtool_test *, u64 *);
    void (*get_strings)(struct net_device *, u32, u8 *);
    int  (*set_phys_id)(struct net_device *, enum ethtool_phys_id_state);
    void (*get_ethtool_stats)(struct net_device *, struct ethtool_stats *, u64 *);
    int  (*get_sset_count)(struct net_device *, int);
    int  (*get_ts_info)(struct net_device *, struct kernel_ethtool_ts_info *);
    int  (*get_link_ksettings)(struct net_device *, struct ethtool_link_ksettings *);
    int  (*set_link_ksettings)(struct net_device *, const struct ethtool_link_ksettings *);
};
int ethtool_op_get_ts_info(struct net_device *d, struct kernel_ethtool_ts_info *i);

/* ---- Packets ---- */

#define VLAN_HLEN          4
#define VLAN_ETH_HLEN      18
#define VLAN_ETH_FRAME_LEN 1518
#define SIOCGMIIPHY 0x8947
#define SIOCGMIIREG 0x8948
#define SIOCSMIIREG 0x8949
struct sockaddr { u16 sa_family; char sa_data[14]; };
struct ifreq { char name[16]; union { char room[24]; void *data; } ifr_ifru; };

struct sk_buff
{
    struct sk_buff *next;
    struct net_device *dev;
    u8 *head, *data;
    unsigned int len;
    __be16 protocol;
    u8 no_fcs;
};
struct sk_buff *netdev_alloc_skb(struct net_device *d, unsigned int len);
#define netdev_alloc_skb_ip_align netdev_alloc_skb  /* x86 doesn't need the extra 2 bytes */
void dev_kfree_skb_any(struct sk_buff *skb);
#define dev_kfree_skb     dev_kfree_skb_any
#define dev_kfree_skb_irq dev_kfree_skb_any
#define dev_consume_skb_any dev_kfree_skb_any
static inline void *skb_put(struct sk_buff *s, unsigned int n) { void *p = s->data + s->len; s->len += n; return p; }
static inline void skb_reserve(struct sk_buff *s, int n) { s->data += n; }
static inline void skb_copy_to_linear_data(struct sk_buff *s, const void *from, unsigned int n) { memcpy(s->data, from, n); }
static inline void skb_tx_timestamp(struct sk_buff *s) { (void)s; }
__be16 eth_type_trans(struct sk_buff *s, struct net_device *d);
int netif_receive_skb(struct sk_buff *s);

/* ---- Network devices ---- */

typedef int netdev_tx_t;
#define NETDEV_TX_OK   0
#define NETDEV_TX_BUSY 0x10
#define NETIF_F_VLAN_CHALLENGED BIT_ULL(10)
#define NETIF_F_RXFCS           BIT_ULL(33)
#define NETIF_F_RXALL           BIT_ULL(34)
#define IFF_SUPP_NOFCS          BIT(14)
#define IFF_PROMISC             0x100
#define IFF_ALLMULTI            0x200
#define KPI_MAX_MC              64

struct net_device_stats
{
    unsigned long rx_packets, tx_packets, rx_bytes, tx_bytes, rx_errors, tx_errors,
        rx_dropped, tx_dropped, multicast, collisions, rx_length_errors, rx_over_errors,
        rx_crc_errors, rx_frame_errors, rx_fifo_errors, rx_missed_errors, tx_aborted_errors,
        tx_carrier_errors, tx_fifo_errors, tx_heartbeat_errors, tx_window_errors,
        rx_compressed, tx_compressed;
};

struct net_device_ops
{
    int  (*ndo_open)(struct net_device *);
    int  (*ndo_stop)(struct net_device *);
    netdev_tx_t (*ndo_start_xmit)(struct sk_buff *, struct net_device *);
    int  (*ndo_validate_addr)(struct net_device *);
    void (*ndo_set_rx_mode)(struct net_device *);
    int  (*ndo_set_mac_address)(struct net_device *, void *);
    int  (*ndo_eth_ioctl)(struct net_device *, struct ifreq *, int);
    void (*ndo_tx_timeout)(struct net_device *, unsigned int);
    int  (*ndo_set_features)(struct net_device *, netdev_features_t);
};

struct netdev_hw_addr { u8 addr[ETH_ALEN]; };

struct napi_struct
{
    volatile unsigned int state;
    int weight;
    int (*poll)(struct napi_struct *, int);
    struct net_device *dev;
    host_opaque dpc;
};

struct net_device
{
    char name[32];
    u8 dev_addr[ETH_ALEN];
    unsigned int flags, priv_flags, mtu;
    netdev_features_t features, hw_features;
    struct net_device_stats stats;
    const struct net_device_ops *netdev_ops;
    const struct ethtool_ops *ethtool_ops;
    int watchdog_timeo;
    struct device *parent;
    struct netdev_hw_addr mc[KPI_MAX_MC];
    int mc_count;

    /* The layer's own part */
    struct pci_dev *pdev;
    volatile int running, stopped, carrier, detached;
    unsigned long trans_start;
    u32 speed_mbps;
    spinlock_t tx_lock;                 /* held around ndo_start_xmit */
    struct sk_buff *tx_head, *tx_tail;  /* waiting while the driver's queue is stopped */
    int tx_waiting;
    host_opaque tx_dpc;
    void *priv;
};
#define SET_NETDEV_DEV(n, d) ((n)->parent = (d))
#define netdev_priv(n) ((n)->priv)
struct net_device *alloc_etherdev(int priv);
void free_netdev(struct net_device *d);
int  register_netdev(struct net_device *d);
void unregister_netdev(struct net_device *d);
int  eth_validate_addr(struct net_device *d);
static inline void eth_hw_addr_set(struct net_device *d, const u8 *a) { memcpy(d->dev_addr, a, ETH_ALEN); }
static inline bool is_valid_ether_addr(const u8 *a)
{
    return !(a[0] & 1) && (a[0] | a[1] | a[2] | a[3] | a[4] | a[5]);
}
#define netdev_mc_count(d) ((d)->mc_count)
#define netdev_for_each_mc_addr(ha, d) for ((ha) = (d)->mc; (ha) < (d)->mc + (d)->mc_count; (ha)++)

static inline bool netif_running(const struct net_device *d) { return d->running; }
static inline bool netif_queue_stopped(const struct net_device *d) { return d->stopped; }
static inline void netif_stop_queue(struct net_device *d) { d->stopped = 1; }
void netif_wake_queue(struct net_device *d);
#define netif_start_queue netif_wake_queue
static inline bool netif_carrier_ok(const struct net_device *d) { return d->carrier; }
void netif_carrier_on(struct net_device *d);
void netif_carrier_off(struct net_device *d);
void netif_device_detach(struct net_device *d);
void netif_device_attach(struct net_device *d);

void netif_napi_add_weight(struct net_device *d, struct napi_struct *n,
                           int (*poll)(struct napi_struct *, int), int weight);
#define netif_napi_add(d, n, p) netif_napi_add_weight(d, n, p, 64)
bool napi_schedule_prep(struct napi_struct *n);
void __napi_schedule(struct napi_struct *n);
static inline bool napi_schedule(struct napi_struct *n)
{
    if (!napi_schedule_prep(n)) return false;
    __napi_schedule(n);
    return true;
}
bool napi_complete_done(struct napi_struct *n, int done);
#define napi_complete(n) napi_complete_done(n, 0)
void napi_enable(struct napi_struct *n);
void napi_disable(struct napi_struct *n);

void rtnl_lock(void);
void rtnl_unlock(void);

/* ---- Network messages ---- */

#define NETIF_MSG_DRV       0x0001
#define NETIF_MSG_PROBE     0x0002
#define NETIF_MSG_LINK      0x0004
#define NETIF_MSG_TIMER     0x0008
#define NETIF_MSG_IFDOWN    0x0010
#define NETIF_MSG_IFUP      0x0020
#define NETIF_MSG_RX_ERR    0x0040
#define NETIF_MSG_TX_ERR    0x0080
#define NETIF_MSG_TX_QUEUED 0x0100
#define NETIF_MSG_INTR      0x0200
#define NETIF_MSG_TX_DONE   0x0400
#define NETIF_MSG_RX_STATUS 0x0800
#define NETIF_MSG_PKTDATA   0x1000
#define NETIF_MSG_HW        0x2000
#define NETIF_MSG_WOL       0x4000
#define netif_msg_drv(p)       ((p)->msg_enable & NETIF_MSG_DRV)
#define netif_msg_probe(p)     ((p)->msg_enable & NETIF_MSG_PROBE)
#define netif_msg_link(p)      ((p)->msg_enable & NETIF_MSG_LINK)
#define netif_msg_timer(p)     ((p)->msg_enable & NETIF_MSG_TIMER)
#define netif_msg_ifdown(p)    ((p)->msg_enable & NETIF_MSG_IFDOWN)
#define netif_msg_ifup(p)      ((p)->msg_enable & NETIF_MSG_IFUP)
#define netif_msg_rx_err(p)    ((p)->msg_enable & NETIF_MSG_RX_ERR)
#define netif_msg_tx_err(p)    ((p)->msg_enable & NETIF_MSG_TX_ERR)
#define netif_msg_tx_queued(p) ((p)->msg_enable & NETIF_MSG_TX_QUEUED)
#define netif_msg_intr(p)      ((p)->msg_enable & NETIF_MSG_INTR)
#define netif_msg_tx_done(p)   ((p)->msg_enable & NETIF_MSG_TX_DONE)
#define netif_msg_rx_status(p) ((p)->msg_enable & NETIF_MSG_RX_STATUS)
#define netif_msg_pktdata(p)   ((p)->msg_enable & NETIF_MSG_PKTDATA)
#define netif_msg_hw(p)        ((p)->msg_enable & NETIF_MSG_HW)
#define netif_msg_wol(p)       ((p)->msg_enable & NETIF_MSG_WOL)

#define netdev_printk(level, d, fmt, ...) printk("%s: " fmt, (d)->name, ##__VA_ARGS__)
#define netdev_err(d, fmt, ...)    netdev_printk(KERN_ERR, d, fmt, ##__VA_ARGS__)
#define netdev_warn(d, fmt, ...)   netdev_printk(KERN_WARNING, d, fmt, ##__VA_ARGS__)
#define netdev_info(d, fmt, ...)   netdev_printk(KERN_INFO, d, fmt, ##__VA_ARGS__)
#define netif_printk(p, type, level, d, fmt, ...) \
    do { if (netif_msg_##type(p)) netdev_printk(level, d, fmt, ##__VA_ARGS__); } while (0)
#define netif_err(p, type, d, fmt, ...)  netif_printk(p, type, KERN_ERR, d, fmt, ##__VA_ARGS__)
#define netif_warn(p, type, d, fmt, ...) netif_printk(p, type, KERN_WARNING, d, fmt, ##__VA_ARGS__)
#define netif_info(p, type, d, fmt, ...) netif_printk(p, type, KERN_INFO, d, fmt, ##__VA_ARGS__)

/* Newer spellings, Linux 7 */
#define PCI_DEVICE(v, d) .vendor = (v), .device = (d), .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID
#define kzalloc_objs(type, n) ((typeof(type) *)kcalloc(n, sizeof(type), GFP_KERNEL))
