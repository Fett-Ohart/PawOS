// SPDX-License-Identifier: GPL-2.0-only
/* What Linux's net/core/sock.c mentions and Bluetooth's sockets never use: signals, several programs on one port,
 * packet clocks, waiting by asking the card again and again */
#include <linux/net.h>
#include <linux/cred.h>
#include <linux/pid.h>
#include <linux/pidfd.h>
#include <linux/ethtool.h>
#include <linux/sock_diag.h>
#include <linux/time.h>
#include <linux/slab.h>
#include <net/sock.h>
#include <net/sock_reuseport.h>
#include <net/busy_poll.h>

void __put_cred(struct cred *c) { }
pid_t pid_vnr(struct pid *p) { return 0; }
int pidfd_prepare(struct pid *p, unsigned int f, struct file **out) { return -EOPNOTSUPP; }
int send_sigurg(struct file *f) { return 0; }
int ethtool_get_phc_vclocks(struct net_device *d, int **v) { return 0; }
u64 __sock_gen_cookie(struct sock *sk) { static atomic64_t n; if (!atomic64_read(&sk->sk_cookie)) atomic64_cmpxchg(&sk->sk_cookie, 0, atomic64_inc_return(&n)); return atomic64_read(&sk->sk_cookie); }
void sock_diag_broadcast_destroy(struct sock *sk) { sk_destruct(sk); }
void reuseport_detach_sock(struct sock *sk) { }
int reuseport_detach_prog(struct sock *sk) { return -ENOENT; }
void reuseport_update_incoming_cpu(struct sock *sk, int v) { }
unsigned int sysctl_net_busy_read;
ktime_t ktime_mono_to_any(ktime_t t, enum tk_offsets o) { return ktime_add(t, ktime_sub(ktime_get_with_offset(o), ktime_get())); }
int put_timespec64(const struct timespec64 *t, struct __kernel_timespec __user *u) { return -EFAULT; }
bool kmem_cache_charge(void *p, gfp_t f) { return true; }
struct __kernel_old_timeval ns_to_kernel_old_timeval(s64 ns)
{
	struct timespec64 t = ns_to_timespec64(ns);
	return (struct __kernel_old_timeval){ .tv_sec = t.tv_sec, .tv_usec = t.tv_nsec / 1000 };
}
void kfree_sensitive(const void *p) { size_t n = ksize(p); if (n) memzero_explicit((void *)p, n); kfree(p); }
void __noreturn __module_put_and_kthread_exit(struct module *m, long code) { for (;;) schedule(); }
