// SPDX-License-Identifier: GPL-2.0-only
/* Stand-in until kernel/families/net/ has these for real */
#include <linux/netdevice.h>
#include <linux/skbuff.h>
#include <linux/slab.h>
#include <linux/mm.h>
#include <linux/pipe_fs_i.h>
#include <linux/splice.h>
#include <linux/user_namespace.h>
#include <linux/sched/user.h>
#include <linux/netlink.h>
#include <linux/gfp.h>
#include <linux/uaccess.h>
#include <linux/pagemap.h>
#include <net/sock.h>
#include <net/dst.h>
#include <net/hotdata.h>
#include <net/checksum.h>
#include <net/busy_poll.h>
#include <net/net_namespace.h>

#include "net/core/dev.h"
struct net init_net = { .ns.__ns_ref = REFCOUNT_INIT(1), .passive = REFCOUNT_INIT(1) };
struct user_namespace init_user_ns;

static int __init net_now(void) { skb_init(); init_net.core.sysctl_optmem_max = 1 << 17; return 0; }
core_initcall(net_now);

DEFINE_PER_CPU_ALIGNED(struct softnet_data, softnet_data);
void dev_kfree_skb_irq_reason(struct sk_buff *skb, enum skb_drop_reason r) { kfree_skb_reason(skb, r); }
void dev_kfree_skb_any_reason(struct sk_buff *skb, enum skb_drop_reason r) { kfree_skb_reason(skb, r); }
struct net_device *dev_get_by_index(struct net *n, int i) { return NULL; }
void net_enable_timestamp(void) { }
void net_disable_timestamp(void) { }
void netdev_rx_csum_fault(struct net_device *d, struct sk_buff *s) { }
void napi_busy_loop(unsigned int id, bool (*end)(void *, unsigned long), void *arg, bool prefer, u16 budget) { }
int net_ratelimit(void) { return 1; }
int netlink_has_listeners(struct sock *sk, unsigned int g) { return 0; }
void dst_release(struct dst_entry *d) { }
void skb_defer_node_flush(struct skb_defer_node *n) { }
void kick_defer_list_purge(unsigned int cpu) { }
__be16 skb_network_protocol(struct sk_buff *skb, int *depth) { return skb->protocol; }
bool file_ns_capable(const struct file *f, struct user_namespace *ns, int cap) { return true; }
void free_uid(struct user_struct *u) { }
bool gfp_pfmemalloc_allowed(gfp_t f) { return false; }
DEFINE_STATIC_KEY_MAYBE(CONFIG_INIT_ON_ALLOC_DEFAULT_ON, init_on_alloc);
void __copy_overflow(int size, unsigned long count) { WARN(1, "copy too long: %d < %lu\n", size, count); }

void *kmem_cache_alloc_node_noprof(struct kmem_cache *c, gfp_t f, int node) { return kmem_cache_alloc_noprof(c, f); }
bool kmem_cache_alloc_bulk_noprof(struct kmem_cache *c, gfp_t f, size_t n, void **p)
{
	size_t i;
	for (i = 0; i < n; i++) if (!(p[i] = kmem_cache_alloc_noprof(c, f))) { kmem_cache_free_bulk(c, i, p); return false; }
	return true;
}
void kmem_cache_free_bulk(struct kmem_cache *c, size_t n, void **p) { while (n--) kmem_cache_free(c, p[n]); }

const struct pipe_buf_operations default_pipe_buf_ops;
ssize_t splice_to_pipe(struct pipe_inode_info *p, struct splice_pipe_desc *d) { return -EINVAL; }
size_t fault_in_readable(const char __user *a, size_t n) { return n; }
size_t fault_in_safe_writeable(const char __user *a, size_t n) { return n; }
int get_user_pages_fast(unsigned long a, int n, unsigned int f, struct page **p) { return -EFAULT; }
int pin_user_pages_fast(unsigned long a, int n, unsigned int f, struct page **p) { return -EFAULT; }
long copy_to_user_nofault(void __user *d, const void *s, size_t n) { return -EFAULT; }
__wsum csum_and_copy_from_user(const void __user *s, void *d, int n) { return 0; }
__wsum csum_and_copy_to_user(const void *s, void __user *d, int n) { return 0; }
__wsum csum_partial_copy_nocheck(const void *s, void *d, int n) { memcpy(d, s, n); return csum_partial(d, n, 0); }

struct cpumask __cpu_online_mask = { { 1 } };
unsigned int nr_cpu_ids = NR_CPUS;
bool folio_ref_count_over_limit_slowpath(const struct folio *f, unsigned int n) { return false; }
const struct vm_operations_struct vma_dummy_vm_ops; /* shows memory to programs: never here */
struct page *__alloc_pages_noprof(gfp_t f, unsigned int order, int node, nodemask_t *m) { return alloc_pages_node_noprof(0, f, order); }
void free_frozen_pages(struct page *p, unsigned int order) { set_page_count(p, 1); __free_pages(p, order); }
