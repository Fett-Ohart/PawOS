// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     Sockets that never leave the driver. Linux talks to the computer inside a Qualcomm chip through its own
 *              net/qrtr, and both ends of that are Linux code. So: messages in kernel memory, no waiting, no limits.
 */
#include <net/sock.h>
#include <linux/net.h>
#include <linux/uio.h>
#include <linux/skbuff.h>
#include <linux/slab.h>

/* ---- Copying from and to a list of pieces in kernel memory ---- */

void iov_iter_kvec(struct iov_iter *i, unsigned int dir, const struct kvec *v, unsigned long n, size_t count)
{
	*i = (struct iov_iter){ .iter_type = ITER_KVEC, .data_source = dir, .kvec = v, .nr_segs = n, .count = count };
}
static size_t pieces(struct iov_iter *i, void *buf, size_t n, bool out)
{
	size_t done = 0;
	if (WARN_ON_ONCE(i->iter_type != ITER_KVEC)) return 0;
	n = min(n, i->count);
	while (done < n && i->nr_segs) {
		size_t k = min(n - done, i->kvec->iov_len - i->iov_offset);
		void *at = i->kvec->iov_base + i->iov_offset;
		if (out) memcpy(at, buf + done, k); else memcpy(buf + done, at, k);
		done += k;
		i->iov_offset += k;
		if (i->iov_offset == i->kvec->iov_len) { i->kvec++; i->nr_segs--; i->iov_offset = 0; }
	}
	i->count -= done;
	return done;
}
size_t _copy_from_iter(void *to, size_t n, struct iov_iter *i) { return pieces(i, to, n, false); }
int skb_copy_datagram_iter(const struct sk_buff *s, int at, struct iov_iter *i, int n)
{
	void *flat;
	int err;
	if (n <= 0) return 0;
	flat = kmalloc(n, GFP_KERNEL);
	if (!flat) return -ENOMEM;
	err = skb_copy_bits(s, at, flat, n);
	if (!err && pieces(i, flat, n, true) != n) err = -EFAULT;
	kfree(flat);
	return err;
}

/* ---- One end ---- */

#define LOCK(k) ((struct mutex *)((char *)(k) + ALIGN((k)->sk_prot->obj_size, 8))) /* right behind it */
struct sock *sk_alloc(struct net *n, int family, gfp_t gfp, struct proto *p, int kern)
{
	struct sock *k = kzalloc(ALIGN(p->obj_size, 8) + sizeof(struct mutex), gfp);
	if (!k) return NULL;
	k->sk_family = family;
	k->sk_prot = k->sk_prot_creator = p;
	k->sk_kern_sock = kern;
	mutex_init(LOCK(k));
	sock_net_set(k, n);
	refcount_set(&k->sk_wmem_alloc, SK_WMEM_ALLOC_BIAS);
	return k;
}
static void sock_end(struct sock *k)
{
	if (k->sk_destruct) k->sk_destruct(k);
	skb_queue_purge(&k->sk_receive_queue);
	kfree(k);
}
/* Messages under way hold on to their sender */
void sk_free(struct sock *k) { if (refcount_dec_and_test(&k->sk_wmem_alloc)) sock_end(k); }
void sock_wfree(struct sk_buff *s) { struct sock *k = s->sk; if (refcount_sub_and_test(s->truesize, &k->sk_wmem_alloc)) sock_end(k); }
void skb_set_owner_w(struct sk_buff *s, struct sock *k)
{
	skb_orphan(s);
	s->sk = k;
	s->destructor = sock_wfree;
	refcount_add(s->truesize, &k->sk_wmem_alloc);
}
static void nobody_cares(struct sock *k) { }
void sock_init_data(struct socket *s, struct sock *k)
{
	skb_queue_head_init(&k->sk_receive_queue);
	skb_queue_head_init(&k->sk_write_queue);
	skb_queue_head_init(&k->sk_error_queue);
	rwlock_init(&k->sk_callback_lock);
	spin_lock_init(&k->sk_peer_lock);
	k->sk_state = TCP_CLOSE;
	k->sk_rcvbuf = k->sk_sndbuf = INT_MAX;
	k->sk_rcvtimeo = k->sk_sndtimeo = MAX_SCHEDULE_TIMEOUT;
	k->sk_state_change = k->sk_data_ready = k->sk_write_space = k->sk_error_report = nobody_cares;
	sk_set_socket(k, s);
	if (s) { k->sk_type = s->type; RCU_INIT_POINTER(k->sk_wq, &s->wq); s->sk = k; }
	refcount_set(&k->sk_refcnt, 1);
}
void sk_error_report(struct sock *k) { k->sk_error_report(k); }
void lock_sock_nested(struct sock *k, int sub) { mutex_lock(LOCK(k)); }
void release_sock(struct sock *k) { mutex_unlock(LOCK(k)); }

struct sk_buff *sock_alloc_send_pskb(struct sock *k, unsigned long head, unsigned long data, int nowait, int *err, int order)
{
	struct sk_buff *s;
	*err = k->sk_err ? sock_error(k) : k->sk_shutdown & SEND_SHUTDOWN ? -EPIPE : 0;
	if (*err) return NULL;
	s = data ? NULL : alloc_skb(head, GFP_KERNEL);
	if (!s) { *err = -ENOBUFS; return NULL; }
	skb_set_owner_w(s, k);
	return s;
}
enum skb_drop_reason sock_queue_rcv_skb_reason(struct sock *k, struct sk_buff *s)
{
	skb_orphan(s);
	s->dev = NULL;
	skb_queue_tail(&k->sk_receive_queue, s);
	if (!sock_flag(k, SOCK_DEAD)) READ_ONCE(k->sk_data_ready)(k);
	return SKB_NOT_DROPPED_YET;
}
/* Everybody here is called when something comes in, and asks then. So nobody needs to wait */
struct sk_buff *skb_recv_datagram(struct sock *k, unsigned int flags, int *err)
{
	struct sk_buff *s = skb_dequeue(&k->sk_receive_queue);
	*err = s ? 0 : k->sk_err ? sock_error(k) : -EAGAIN;
	return s;
}
void skb_free_datagram(struct sock *k, struct sk_buff *s) { consume_skb(s); }

/* ---- Kinds of sockets, and what kernel code does with them ---- */

static const struct net_proto_family *kinds[AF_MAX];
int proto_register(struct proto *p, int slab) { return 0; }
void proto_unregister(struct proto *p) { }
int sock_register(const struct net_proto_family *f) { return cmpxchg(&kinds[f->family], NULL, f) ? -EEXIST : 0; }
void sock_unregister(int family) { WRITE_ONCE(kinds[family], NULL); }
int sock_create_kern(struct net *n, int family, int type, int protocol, struct socket **out)
{
	const struct net_proto_family *f = family >= 0 && family < AF_MAX ? READ_ONCE(kinds[family]) : NULL;
	struct socket *s;
	int err;
	*out = NULL;
	if (!f) return -EAFNOSUPPORT;
	s = kzalloc(sizeof(*s), GFP_KERNEL);
	if (!s) return -ENOMEM;
	s->type = type;
	s->state = SS_UNCONNECTED;
	init_waitqueue_head(&s->wq.wait);
	err = f->create(n, s, protocol, 1);
	if (err) { kfree(s); return err; }
	*out = s;
	return 0;
}
void sock_release(struct socket *s)
{
	if (s->ops) s->ops->release(s);
	s->ops = NULL;
	synchronize_rcu(); /* sk_wq pointed into it */
	kfree(s);
}
int kernel_bind(struct socket *s, struct sockaddr_unsized *a, int n) { return s->ops->bind(s, a, n); }
int kernel_connect(struct socket *s, struct sockaddr_unsized *a, int n, int flags) { return s->ops->connect(s, a, n, flags); }
int kernel_getsockname(struct socket *s, struct sockaddr *a) { return s->ops->getname(s, a, 0); }
int kernel_sendmsg(struct socket *s, struct msghdr *m, struct kvec *v, size_t n, size_t len)
{
	iov_iter_kvec(&m->msg_iter, ITER_SOURCE, v, n, len);
	return s->ops->sendmsg(s, m, len);
}
int kernel_recvmsg(struct socket *s, struct msghdr *m, struct kvec *v, size_t n, size_t len, int flags)
{
	m->msg_control_is_user = false;
	iov_iter_kvec(&m->msg_iter, ITER_DEST, v, n, len);
	return s->ops->recvmsg(s, m, len, flags);
}
