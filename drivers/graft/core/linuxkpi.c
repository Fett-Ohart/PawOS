/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     The Linux kernel functions a grafted driver calls
 */

#include <graft/linuxkpi.h>
#include <linux/pci_regs.h>

/* ---- Strings. The compiler may call these by itself too. ---- */

void *memcpy(void *d, const void *s, size_t n)
{
    void *r = d;
    __asm__ __volatile__("rep movsb" : "+D"(d), "+S"(s), "+c"(n) :: "memory");
    return r;
}

void *memset(void *d, int c, size_t n)
{
    void *r = d;
    __asm__ __volatile__("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
    return r;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const u8 *x = a, *y = b;
    for (; n; n--, x++, y++)
        if (*x != *y) return *x - *y;
    return 0;
}

size_t strlen(const char *s)
{
    const char *p = s;
    while (*p) { p++; barrier(); }
    return p - s;
}

char *strcpy(char *d, const char *s)
{
    memcpy(d, s, strlen(s) + 1);
    return d;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) a++, b++;
    return (u8)*a - (u8)*b;
}

int strscpy(char *d, const char *s, size_t n)
{
    size_t len = strlen(s);
    if (!n) return -E2BIG;
    if (len < n) { memcpy(d, s, len + 1); return (int)len; }
    memcpy(d, s, n - 1);
    d[n - 1] = 0;
    return -E2BIG;
}

/* ---- Messages. NT's own print doesn't know Linux's %pM and %ph. ---- */

struct out { char *p; size_t left; int total; };

static void put(struct out *o, char c)
{
    o->total++;
    if (o->left > 1) { *o->p++ = c; o->left--; }
}

static void put_padded(struct out *o, const char *s, int len, int width, char pad, int left)
{
    int n = width - len;
    if (!left) while (n-- > 0) put(o, pad);
    for (; len > 0; len--) put(o, *s++);
    if (left) while (n-- > 0) put(o, ' ');
}

static void put_number(struct out *o, u64 v, int neg, unsigned int base, int upper, int alt,
                       int width, int prec, char pad, int left)
{
    char t[72], *e = t + sizeof(t), *p = e;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    do { *--p = digits[v % base]; v /= base; } while (v);
    if (prec > 40) prec = 40;
    while (e - p < prec) *--p = '0';
    if (alt && base == 16) { put(o, '0'); put(o, 'x'); width -= 2; }
    if (neg) { if (pad == '0') { put(o, '-'); width--; } else *--p = '-'; }
    put_padded(o, p, (int)(e - p), width, pad, left);
}

static void put_bytes(struct out *o, const u8 *b, int n, char sep)
{
    int i;
    for (i = 0; i < n; i++)
    {
        if (i) put(o, sep);
        put_number(o, b[i], 0, 16, 0, 0, 2, 0, '0', 0);
    }
}

int vsnprintf(char *buf, size_t size, const char *f, va_list ap)
{
    struct out o = { buf, size, 0 };

    for (; *f; f++)
    {
        int left = 0, alt = 0, width = 0, prec = -1, size_mod = 0, neg = 0;
        char pad = ' ';
        u64 v;

        if (*f != '%') { put(&o, *f); continue; }
        for (f++; ; f++)
        {
            if (*f == '-') left = 1;
            else if (*f == '0') pad = '0';
            else if (*f == '#') alt = 1;
            else if (*f != ' ' && *f != '+') break;
        }
        if (*f == '*') { width = va_arg(ap, int); f++; }
        else while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
        if (*f == '.')
        {
            f++; prec = 0;
            if (*f == '*') { prec = va_arg(ap, int); f++; }
            else while (*f >= '0' && *f <= '9') prec = prec * 10 + *f++ - '0';
        }
        for (;; f++)
        {
            if (*f == 'l') size_mod = 2; /* long and long long both have 64 bits */
            else if (*f == 'z' || *f == 't') size_mod = 2;
            else if (*f == 'h') size_mod--;
            else break;
        }
        switch (*f)
        {
        case 'd': case 'i':
        {
            s64 s = size_mod >= 2 ? va_arg(ap, long long) : va_arg(ap, int);
            if (size_mod == -1) s = (short)s;
            if (size_mod == -2) s = (signed char)s;
            neg = s < 0;
            put_number(&o, neg ? -(u64)s : (u64)s, neg, 10, 0, 0, width, prec, pad, left);
            break;
        }
        case 'u': case 'x': case 'X': case 'o':
            v = size_mod >= 2 ? va_arg(ap, unsigned long long) : va_arg(ap, unsigned int);
            if (size_mod == -1) v = (u16)v;
            if (size_mod == -2) v = (u8)v;
            put_number(&o, v, 0, *f == 'u' ? 10 : *f == 'o' ? 8 : 16, *f == 'X', alt, width, prec, pad, left);
            break;
        case 'c':
            put(&o, (char)va_arg(ap, int));
            break;
        case 's':
        {
            const char *s = va_arg(ap, const char *);
            int n = 0;
            if (!s) s = "(null)";
            while (s[n] && (prec < 0 || n < prec)) n++;
            put_padded(&o, s, n, width, ' ', left);
            break;
        }
        case 'p':
        {
            const void *p = va_arg(ap, const void *);
            if (f[1] == 'M') { f++; put_bytes(&o, p, ETH_ALEN, ':'); }
            else if (f[1] == 'h') { f++; put_bytes(&o, p, width ? width : 1, ' '); }
            else put_number(&o, (kpi_uptr)p, 0, 16, 0, 0, 16, 0, '0', 0);
            break;
        }
        case '%':
            put(&o, '%');
            break;
        case 0:
            f--;
            break;
        default:
            put(&o, '%');
            put(&o, *f);
        }
    }
    if (size) *o.p = 0;
    return o.total;
}

int snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

int printk(const char *fmt, ...)
{
    char line[256];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    host_log(line);
    return n;
}

/* ---- Timers and work ---- */

static BORDER void timer_run(void *arg)
{
    struct timer_list *t = arg;
    if (!t->stopping) t->function(t);
}

void timer_setup(struct timer_list *t, void (*fn)(struct timer_list *), unsigned int flags)
{
    (void)flags;
    t->function = fn;
    t->stopping = 0;
    host_timer_init(&t->t, timer_run, t);
}

int mod_timer(struct timer_list *t, unsigned long expires)
{
    long wait = (long)(expires - jiffies);
    if (!READ_ONCE(t->stopping))
        host_timer_set(&t->t, wait > 0 ? (u32)wait : 1);
    return 0;
}

int timer_delete_sync(struct timer_list *t)
{
    int was;
    WRITE_ONCE(t->stopping, 1);
    mb();
    was = host_timer_cancel(&t->t);
    host_dpc_flush();
    /* The handler may have been past the check above and set itself again */
    was |= host_timer_cancel(&t->t);
    host_dpc_flush();
    WRITE_ONCE(t->stopping, 0);
    return was;
}

/* Work states: bit 0 = queued, bit 1 = running */
static BORDER void work_run(void *arg)
{
    struct work_struct *w = arg;
    __sync_fetch_and_or(&w->state, 2);
    __sync_fetch_and_and(&w->state, ~1);
    w->func(w);
    __sync_fetch_and_and(&w->state, ~2);
}

void kpi_work_init(struct work_struct *w, void (*fn)(struct work_struct *))
{
    w->func = fn;
    w->state = 0;
    host_work_init(&w->w, work_run, w);
}

int schedule_work(struct work_struct *w)
{
    if (__sync_fetch_and_or(&w->state, 1) & 1) return 0;
    host_work_queue(&w->w);
    return 1;
}

int cancel_work_sync(struct work_struct *w)
{
    int was = w->state != 0;
    while (READ_ONCE(w->state)) host_msleep(1);
    return was;
}

static host_opaque rtnl;
void rtnl_lock(void)   { host_mutex_lock(&rtnl); }
void rtnl_unlock(void) { host_mutex_unlock(&rtnl); }

/* ---- PCI ---- */

static struct pci_driver *the_driver;
static struct pci_dev *devices;
static spinlock_t devices_lock;
static volatile int next_irq;

int pci_register_driver(struct pci_driver *d)
{
    if (the_driver) return -EBUSY;
    the_driver = d;
    return 0;
}

void pci_unregister_driver(struct pci_driver *d) { (void)d; the_driver = NULL; }

int pci_read_config_word(struct pci_dev *p, int where, u16 *v)
{
    return host_pci_config(p->host, where, v, 2, 0) == 2 ? 0 : -EIO;
}

int pci_write_config_word(struct pci_dev *p, int where, u16 v)
{
    return host_pci_config(p->host, where, &v, 2, 1) == 2 ? 0 : -EIO;
}

static int pci_command(struct pci_dev *p, u16 set, u16 clear)
{
    u16 c;
    int err = pci_read_config_word(p, PCI_COMMAND, &c);
    if (err) return err;
    /* The status register sits next door and is cleared by writing ones: write 16 bits only */
    return pci_write_config_word(p, PCI_COMMAND, (u16)((c & ~clear) | set));
}

int  pci_enable_device(struct pci_dev *p) { return pci_command(p, PCI_COMMAND_IO | PCI_COMMAND_MEMORY, 0); }
void pci_disable_device(struct pci_dev *p) { pci_command(p, 0, PCI_COMMAND_MASTER); }
void pci_set_master(struct pci_dev *p) { pci_command(p, PCI_COMMAND_MASTER, 0); }

void __iomem *pci_iomap(struct pci_dev *p, int bar, unsigned long max)
{
    struct resource *r = &p->resource[bar];
    size_t len = (size_t)r->length;

    if (bar < 0 || bar >= KPI_BARS || !r->start || !len) return NULL;
    if (r->flags & IORESOURCE_IO) return (void *)(kpi_uptr)r->start;
    if (max && len > max) len = max;
    if (p->maps[bar].base) return p->maps[bar].base;
    p->maps[bar].base = host_iomap(r->start, len);
    p->maps[bar].size = len;
    return p->maps[bar].base;
}

void pci_iounmap(struct pci_dev *p, void __iomem *addr)
{
    int i;
    for (i = 0; i < KPI_BARS; i++)
        if (addr && p->maps[i].base == addr)
        {
            host_iounmap(addr, p->maps[i].size);
            p->maps[i].base = NULL;
        }
}

int request_irq(unsigned int irq, irqreturn_t (*h)(int, void *), unsigned long flags,
                const char *name, void *cookie)
{
    struct pci_dev *p;
    (void)flags; (void)name;

    spin_lock(&devices_lock);
    for (p = devices; p && p->irq != (int)irq; p = p->next) ;
    spin_unlock(&devices_lock);
    if (!p) return -EINVAL;
    if (p->irq_handler) return -EBUSY;

    p->irq_cookie = cookie;
    mb();
    p->irq_handler = h;
    if (host_irq_connect(p->host))
    {
        p->irq_handler = NULL;
        return -EIO;
    }
    return 0;
}

void free_irq(unsigned int irq, void *cookie)
{
    struct pci_dev *p;
    (void)cookie;

    spin_lock(&devices_lock);
    for (p = devices; p && p->irq != (int)irq; p = p->next) ;
    spin_unlock(&devices_lock);
    if (!p || !p->irq_handler) return;
    host_irq_disconnect(p->host);
    p->irq_handler = NULL;
}

BORDER int kpi_irq(void *kpi)
{
    struct pci_dev *p = kpi;
    int (*h)(int, void *) = READ_ONCE(p->irq_handler);
    return h ? h(p->irq, p->irq_cookie) == IRQ_HANDLED : 0;
}

/* ---- DMA ---- */

/* Every packet lives in one slot of a chunk that is contiguous and below 4 GB. So mapping
 * a packet for the card is one subtraction, and that works at any interrupt level. */
#define SKB_SLOT       2048
#define SKB_HEADROOM   64
#define CHUNK_SIZE     0x10000
#define CHUNKS         32
#define SKBS           (CHUNKS * (CHUNK_SIZE / SKB_SLOT))

static struct { u8 *va; u64 pa; } chunk[CHUNKS];
static struct sk_buff *skbs, *skb_free;
static spinlock_t skb_lock;

dma_addr_t dma_map_single(struct device *d, void *p, size_t n, enum dma_data_direction dir)
{
    int i;
    (void)d; (void)dir;
    for (i = 0; i < CHUNKS; i++)
        if (chunk[i].va && (u8 *)p >= chunk[i].va && (u8 *)p + n <= chunk[i].va + CHUNK_SIZE)
            return chunk[i].pa + ((u8 *)p - chunk[i].va);
    printk("graft: a driver wants DMA from memory that isn't a packet (%p). Not supported yet.\n", p);
    return DMA_MAPPING_ERROR;
}

void *dma_alloc_coherent(struct device *d, size_t n, dma_addr_t *h, gfp_t f)
{
    (void)d; (void)f;
    return host_dma_alloc(n, h);
}

void dma_free_coherent(struct device *d, size_t n, void *p, dma_addr_t h)
{
    (void)d; (void)h;
    if (p) host_dma_free(p, n);
}

struct dma_pool { size_t size; };

struct dma_pool *dma_pool_create(const char *n, struct device *d, size_t size, size_t align, size_t boundary)
{
    /* Each block gets its own pages, so any alignment up to a page is met */
    struct dma_pool *p = (align > 4096 || boundary) ? NULL : host_alloc(sizeof(*p));
    (void)n; (void)d;
    if (p) p->size = size;
    return p;
}

void *dma_pool_zalloc(struct dma_pool *p, gfp_t f, dma_addr_t *h) { (void)f; return host_dma_alloc(p->size, h); }
void  dma_pool_free(struct dma_pool *p, void *v, dma_addr_t h) { (void)h; if (v) host_dma_free(v, p->size); }
void  dma_pool_destroy(struct dma_pool *p) { kfree(p); }

/* ---- Firmware ---- */

int request_firmware(const struct firmware **fw, const char *name, struct device *d)
{
    (void)name; (void)d;
    *fw = NULL;
    return -ENOENT;
}
void release_firmware(const struct firmware *fw) { (void)fw; }

/* ---- Packets ---- */

static void skb_pool_free(void)
{
    int i;
    for (i = 0; i < CHUNKS; i++)
        if (chunk[i].va) { host_dma_free(chunk[i].va, CHUNK_SIZE); chunk[i].va = NULL; }
    kfree(skbs);
    skbs = skb_free = NULL;
}

static int skb_pool_init(void)
{
    int i, j, n = 0;

    if (skbs) return 0;
    if (!(skbs = host_alloc(SKBS * sizeof(*skbs)))) return -ENOMEM;
    for (i = 0; i < CHUNKS; i++)
    {
        if (!(chunk[i].va = host_dma_alloc(CHUNK_SIZE, &chunk[i].pa))) break;
        for (j = 0; j < CHUNK_SIZE / SKB_SLOT; j++, n++)
        {
            skbs[n].head = chunk[i].va + j * SKB_SLOT;
            skbs[n].next = skb_free;
            skb_free = &skbs[n];
        }
    }
    if (n < SKBS) printk("graft: only %d of %d packet buffers\n", n, SKBS);
    return n ? 0 : -ENOMEM;
}

struct sk_buff *netdev_alloc_skb(struct net_device *d, unsigned int len)
{
    struct sk_buff *s;
    unsigned long f;

    if (len > SKB_SLOT - SKB_HEADROOM) return NULL;
    spin_lock_irqsave(&skb_lock, f);
    if ((s = skb_free)) skb_free = s->next;
    spin_unlock_irqrestore(&skb_lock, f);
    if (!s) return NULL;
    s->next = NULL;
    s->dev = d;
    s->data = s->head + SKB_HEADROOM;
    s->len = 0;
    s->protocol = 0;
    s->no_fcs = 0;
    return s;
}

void dev_kfree_skb_any(struct sk_buff *s)
{
    unsigned long f;
    if (!s) return;
    spin_lock_irqsave(&skb_lock, f);
    s->next = skb_free;
    skb_free = s;
    spin_unlock_irqrestore(&skb_lock, f);
}

__be16 eth_type_trans(struct sk_buff *s, struct net_device *d)
{
    __be16 proto = *(__be16 *)(s->data + 2 * ETH_ALEN);
    s->dev = d;
    s->data += ETH_HLEN;
    s->len = s->len > ETH_HLEN ? s->len - ETH_HLEN : 0;
    return proto;
}

int netif_receive_skb(struct sk_buff *s)
{
    /* NT wants the header that eth_type_trans() stepped over */
    if (s->len) host_net_receive(s->dev->pdev->host, s->data - ETH_HLEN, s->len + ETH_HLEN);
    dev_kfree_skb_any(s);
    return 0;
}

/* ---- Network devices ---- */

static BORDER void tx_run(void *arg)
{
    struct net_device *d = arg;
    struct sk_buff *s;

    spin_lock(&d->tx_lock);
    while (d->running && !d->detached && !d->stopped && (s = d->tx_head))
    {
        d->tx_head = s->next;
        if (!d->tx_head) d->tx_tail = NULL;
        s->next = NULL;
        d->tx_waiting--;
        d->trans_start = jiffies;
        if (d->netdev_ops->ndo_start_xmit(s, d) == NETDEV_TX_BUSY)
        {
            /* Still ours. Keep it first in line and try again when the queue wakes up. */
            s->next = d->tx_head;
            d->tx_head = s;
            if (!d->tx_tail) d->tx_tail = s;
            d->tx_waiting++;
            break;
        }
    }
    spin_unlock(&d->tx_lock);
}

static void tx_drop_all(struct net_device *d)
{
    struct sk_buff *s;
    spin_lock(&d->tx_lock);
    while ((s = d->tx_head))
    {
        d->tx_head = s->next;
        dev_kfree_skb_any(s);
        d->stats.tx_dropped++;
    }
    d->tx_tail = NULL;
    d->tx_waiting = 0;
    spin_unlock(&d->tx_lock);
}

struct net_device *alloc_etherdev(int priv)
{
    size_t at = ALIGN(sizeof(struct net_device), (size_t)64);
    u8 *raw = host_alloc(at + priv + 64 + sizeof(void *));
    struct net_device *d;

    if (!raw) return NULL;
    /* Linux promises cache line alignment. Remember the real start in front of it. */
    d = (struct net_device *)ALIGN((kpi_uptr)raw + sizeof(void *), 64ULL);
    ((void **)d)[-1] = raw;
    d->priv = (u8 *)d + at;
    d->mtu = ETH_DATA_LEN;
    d->stopped = 1;
    spin_lock_init(&d->tx_lock);
    host_dpc_init(&d->tx_dpc, tx_run, d);
    return d;
}

void free_netdev(struct net_device *d) { if (d) host_free(((void **)d)[-1]); }

int register_netdev(struct net_device *d)
{
    struct pci_dev *p = container_of(d->parent, struct pci_dev, dev);
    if (!d->parent) return -EINVAL;
    d->pdev = p;
    p->netdev = d;
    strscpy(d->name, "eth-graft", sizeof(d->name));
    return 0;
}

void unregister_netdev(struct net_device *d)
{
    rtnl_lock();
    if (d->running)
    {
        d->running = 0;
        d->netdev_ops->ndo_stop(d);
    }
    rtnl_unlock();
    tx_drop_all(d);
    host_dpc_flush();
    if (d->pdev) d->pdev->netdev = NULL;
}

int eth_validate_addr(struct net_device *d) { return is_valid_ether_addr(d->dev_addr) ? 0 : -EADDRNOTAVAIL; }
int ethtool_op_get_ts_info(struct net_device *d, struct kernel_ethtool_ts_info *i) { (void)d; (void)i; return -EOPNOTSUPP; }

void netif_wake_queue(struct net_device *d)
{
    d->stopped = 0;
    host_dpc_queue(&d->tx_dpc);
}

void netif_carrier_on(struct net_device *d)
{
    struct ethtool_link_ksettings k;

    if (__sync_lock_test_and_set(&d->carrier, 1)) return;
    memset(&k, 0, sizeof(k));
    if (d->ethtool_ops && d->ethtool_ops->get_link_ksettings && !d->ethtool_ops->get_link_ksettings(d, &k))
        d->speed_mbps = k.base.speed == (u32)SPEED_UNKNOWN ? 0 : k.base.speed;
    if (d->pdev) host_net_link(d->pdev->host, 1);
}

void netif_carrier_off(struct net_device *d)
{
    if (!__sync_lock_test_and_set(&d->carrier, 0)) return;
    if (d->pdev) host_net_link(d->pdev->host, 0);
}

void netif_device_detach(struct net_device *d) { d->detached = 1; d->stopped = 1; }
void netif_device_attach(struct net_device *d) { d->detached = 0; if (d->running) netif_wake_queue(d); }

/* ---- NAPI: "stop the interrupts and let me empty the card in peace" ---- */

#define NAPI_SCHED   1
#define NAPI_MISSED  2
#define NAPI_DISABLE 4

static BORDER void napi_run(void *arg)
{
    struct napi_struct *n = arg;

    if (n->poll(n, n->weight) < n->weight) return;
    /* A full plate: the driver didn't call napi_complete, so come back for more */
    if (n->state & NAPI_DISABLE)
        __sync_fetch_and_and(&n->state, ~(NAPI_SCHED | NAPI_MISSED));
    else
        host_dpc_queue(&n->dpc);
}

void netif_napi_add_weight(struct net_device *d, struct napi_struct *n,
                           int (*poll)(struct napi_struct *, int), int weight)
{
    n->dev = d;
    n->poll = poll;
    n->weight = weight;
    n->state = NAPI_SCHED;      /* off until napi_enable() */
    host_dpc_init(&n->dpc, napi_run, n);
}

bool napi_schedule_prep(struct napi_struct *n)
{
    unsigned int old, new;
    do
    {
        old = n->state;
        if (old & NAPI_DISABLE) return false;
        new = old | NAPI_SCHED;
        if (old & NAPI_SCHED) new |= NAPI_MISSED;
    } while (!__sync_bool_compare_and_swap(&n->state, old, new));
    return !(old & NAPI_SCHED);
}

void __napi_schedule(struct napi_struct *n) { host_dpc_queue(&n->dpc); }

bool napi_complete_done(struct napi_struct *n, int done)
{
    unsigned int old, new;
    (void)done;
    do
    {
        old = n->state;
        new = old & ~(NAPI_SCHED | NAPI_MISSED);
        if ((old & NAPI_MISSED) && !(old & NAPI_DISABLE)) new |= NAPI_SCHED;
    } while (!__sync_bool_compare_and_swap(&n->state, old, new));
    if (!(new & NAPI_SCHED)) return true;
    host_dpc_queue(&n->dpc);
    return false;
}

void napi_disable(struct napi_struct *n)
{
    __sync_fetch_and_or(&n->state, NAPI_DISABLE);
    while (__sync_fetch_and_or(&n->state, NAPI_SCHED) & NAPI_SCHED) host_msleep(1);
    __sync_fetch_and_and(&n->state, ~NAPI_DISABLE);
}

void napi_enable(struct napi_struct *n)
{
    __sync_fetch_and_and(&n->state, ~(NAPI_SCHED | NAPI_MISSED | NAPI_DISABLE));
}

/* ---- Link modes: the old 32 bits are the first 32 of the new ones ---- */

void ethtool_convert_legacy_u32_to_link_mode(unsigned long *dst, u32 legacy)
{
    linkmode_zero(dst);
    dst[0] = legacy;
}

bool ethtool_convert_link_mode_to_legacy_u32(u32 *legacy, const unsigned long *src)
{
    int i;
    *legacy = (u32)src[0];
    for (i = 32; i < __ETHTOOL_LINK_MODE_MASK_NBITS; i++)
        if (linkmode_test_bit(i, src)) return false;
    return true;
}

/* ---- The NT side calls these ---- */

BORDER int kpi_init(void)
{
    host_mutex_init(&rtnl);
    return kpi_module_init();
}

BORDER void kpi_exit(void)
{
    kpi_module_exit();
    skb_pool_free();
}

static const struct pci_device_id *find_id(const struct pci_dev *p)
{
    const struct pci_device_id *i;
#define MATCH(want, have) ((want) == PCI_ANY_ID || (want) == (have))
    for (i = the_driver ? the_driver->id_table : NULL; i && (i->vendor || i->class_mask); i++)
        if (MATCH(i->vendor, p->vendor) && MATCH(i->device, p->device) &&
            MATCH(i->subvendor, p->subsystem_vendor) && MATCH(i->subdevice, p->subsystem_device) &&
            !((i->class ^ p->class) & i->class_mask))
            return i;
    return NULL;
}

static void unlink_device(struct pci_dev *p)
{
    struct pci_dev **pp;
    spin_lock(&devices_lock);
    for (pp = &devices; *pp && *pp != p; pp = &(*pp)->next) ;
    if (*pp) *pp = p->next;
    spin_unlock(&devices_lock);
}

BORDER void *kpi_probe(const struct kpi_pci_info *info, void *host)
{
    struct pci_dev *p;
    const struct pci_device_id *id;
    int i, err;

    if (skb_pool_init()) return NULL;
    if (!(p = host_alloc(sizeof(*p)))) return NULL;
    p->vendor = info->vendor;
    p->device = info->device;
    p->subsystem_vendor = info->subvendor;
    p->subsystem_device = info->subdevice;
    p->class = info->class_rev >> 8;
    p->revision = (u8)info->class_rev;
    p->devfn = info->devfn;
    p->host = host;
    /* Two cards may share one real interrupt line, but request_irq() must know which is meant */
    p->irq = __sync_add_and_fetch(&next_irq, 1) * 1000 + info->irq;
    snprintf(p->name, sizeof(p->name), "%02x:%02x.%u", info->bus, PCI_SLOT(info->devfn), PCI_FUNC(info->devfn));
    for (i = 0; i < KPI_BARS; i++)
    {
        p->resource[i].start = info->bar[i].start;
        p->resource[i].length = info->bar[i].length;
        p->resource[i].flags = !info->bar[i].length ? 0 : info->bar[i].is_io ? IORESOURCE_IO : IORESOURCE_MEM;
    }

    if (!(id = find_id(p)))
    {
        printk("graft: the driver doesn't know device %04x:%04x\n", p->vendor, p->device);
        host_free(p);
        return NULL;
    }
    p->driver = the_driver;
    spin_lock(&devices_lock);
    p->next = devices;
    devices = p;
    spin_unlock(&devices_lock);

    err = the_driver->probe(p, id);
    if (err || !p->netdev)
    {
        printk("graft: probe of %s failed: %d\n", p->name, err);
        if (!err) the_driver->remove(p);
        unlink_device(p);
        host_free(p);
        return NULL;
    }
    return p;
}

BORDER void kpi_remove(void *kpi)
{
    struct pci_dev *p = kpi;
    p->driver->remove(p);
    unlink_device(p);
    host_free(p);
}

BORDER int kpi_net_open(void *kpi)
{
    struct net_device *d = ((struct pci_dev *)kpi)->netdev;
    int err;

    rtnl_lock();
    err = d->netdev_ops->ndo_validate_addr ? d->netdev_ops->ndo_validate_addr(d) : 0;
    if (!err)
    {
        d->running = 1;
        err = d->netdev_ops->ndo_open(d);
        if (err) d->running = 0;
    }
    rtnl_unlock();
    return err;
}

BORDER void kpi_net_stop(void *kpi)
{
    struct net_device *d = ((struct pci_dev *)kpi)->netdev;

    rtnl_lock();
    if (d->running)
    {
        d->running = 0;
        /* Wait for a sender that is inside the driver right now */
        spin_lock(&d->tx_lock);
        spin_unlock(&d->tx_lock);
        d->netdev_ops->ndo_stop(d);
    }
    rtnl_unlock();
    tx_drop_all(d);
}

#define TX_QUEUE_LEN 256

BORDER int kpi_net_send(void *kpi, h_u32 length, kpi_fill_fn fill, void *ctx)
{
    struct net_device *d = ((struct pci_dev *)kpi)->netdev;
    struct sk_buff *s;

    if (!d->running || d->detached) return -ENETDOWN;
    if (length < ETH_HLEN || length > d->mtu + VLAN_ETH_HLEN) return -EINVAL;
    if (d->tx_waiting >= TX_QUEUE_LEN || !(s = netdev_alloc_skb(d, length)))
    {
        d->stats.tx_dropped++;
        return -ENOBUFS;
    }
    fill(ctx, skb_put(s, length));
    s->protocol = *(__be16 *)(s->data + 2 * ETH_ALEN);

    spin_lock(&d->tx_lock);
    if (d->tx_tail) d->tx_tail->next = s;
    else d->tx_head = s;
    d->tx_tail = s;
    d->tx_waiting++;
    spin_unlock(&d->tx_lock);
    tx_run(d);
    return 0;
}

BORDER void kpi_net_rx_mode(void *kpi, int flags, const h_u8 (*list)[6], int count)
{
    struct net_device *d = ((struct pci_dev *)kpi)->netdev;

    if (count > KPI_MAX_MC) { count = 0; flags |= KPI_RX_ALLMULTI; }
    d->flags &= ~(IFF_PROMISC | IFF_ALLMULTI);
    if (flags & KPI_RX_PROMISC) d->flags |= IFF_PROMISC;
    if (flags & KPI_RX_ALLMULTI) d->flags |= IFF_ALLMULTI;
    WRITE_ONCE(d->mc_count, 0);
    memcpy(d->mc, list, count * ETH_ALEN);
    WRITE_ONCE(d->mc_count, count);
    if (d->running && !d->detached && d->netdev_ops->ndo_set_rx_mode) d->netdev_ops->ndo_set_rx_mode(d);
}

BORDER void kpi_net_state(void *kpi, struct kpi_net_state *st)
{
    struct net_device *d = ((struct pci_dev *)kpi)->netdev;

    memcpy(st->mac, d->dev_addr, ETH_ALEN);
    st->link = d->carrier;
    st->mtu = d->mtu;
    st->rx_ok = d->stats.rx_packets;
    st->tx_ok = d->stats.tx_packets;
    st->rx_err = d->stats.rx_errors;
    st->tx_err = d->stats.tx_errors + d->stats.tx_dropped;
    st->rx_nobuf = d->stats.rx_dropped;
    st->speed_mbps = d->speed_mbps;
}

BORDER void kpi_net_check(void *kpi)
{
    struct net_device *d = ((struct pci_dev *)kpi)->netdev;

    if (d->running && !d->detached && d->carrier && d->stopped && d->watchdog_timeo &&
        time_after(jiffies, d->trans_start + d->watchdog_timeo))
    {
        netdev_warn(d, "transmit queue stuck, restarting the card\n");
        d->stats.tx_errors++;
        d->trans_start = jiffies;
        if (d->netdev_ops->ndo_tx_timeout) d->netdev_ops->ndo_tx_timeout(d, 0);
    }
}

BORDER void kpi_net_selftest(void *kpi)
{
    struct net_device *d = ((struct pci_dev *)kpi)->netdev;
    const struct ethtool_ops *o = d->ethtool_ops;
    struct ethtool_test t;
    u8 *names;
    u64 *data;
    int i, n;

    if (!o || !o->self_test || !o->get_sset_count || !o->get_strings) return;
    n = o->get_sset_count(d, ETH_SS_TEST);
    if (n <= 0) return;
    names = kcalloc(n, ETH_GSTRING_LEN, GFP_KERNEL);
    data = kcalloc(n, sizeof(u64), GFP_KERNEL);
    if (names && data)
    {
        memset(&t, 0, sizeof(t));
        t.flags = ETH_TEST_FL_OFFLINE;
        o->get_strings(d, ETH_SS_TEST, names);
        rtnl_lock();
        o->self_test(d, &t, data);
        rtnl_unlock();
        for (i = 0; i < n; i++)
            netdev_info(d, "%.32s %s (%d)\n", names + i * ETH_GSTRING_LEN, data[i] ? "FAILED" : "ok", (int)data[i]);
    }
    kfree(names);
    kfree(data);
}
