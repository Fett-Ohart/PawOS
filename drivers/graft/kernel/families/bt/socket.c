// SPDX-License-Identifier: GPL-2.0-only
/*
 * Linux's sockets without its files: net/socket.c in small. Bluetooth talks to itself (RFCOMM on L2CAP) and to
 * us (door.c) through them. Every buffer here is kernel memory, NT has already copied what programs hand in.
 */
#include <linux/net.h>
#include <linux/socket.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/poll.h>
#include <linux/filter.h>
#include <net/sock.h>
#include <net/scm.h>
#include <net/net_namespace.h>

static const struct net_proto_family *family;	/* Bluetooth is the only one */

int sock_register(const struct net_proto_family *f) { if (family) return -EEXIST; family = f; return 0; }
void sock_unregister(int number) { family = NULL; synchronize_rcu(); }
bool sock_is_registered(int number) { return family && family->family == number; }

static struct socket *sock_new(int type)
{
	struct socket_alloc *a = kzalloc(sizeof(*a), GFP_KERNEL);
	if (!a) return NULL;
	a->socket.type = type;
	a->socket.state = SS_UNCONNECTED;
	init_waitqueue_head(&a->socket.wq.wait);
	return &a->socket;
}

int sock_create_kern(struct net *net, int number, int type, int protocol, struct socket **out)
{
	struct socket *s;
	int e;

	*out = NULL;
	if (!family || family->family != number) return -EAFNOSUPPORT;
	s = sock_new(type);
	if (!s) return -ENFILE;
	e = family->create(net, s, protocol, 1);
	if (e) { sock_release(s); return e; }
	*out = s;
	return 0;
}

void sock_release(struct socket *s)
{
	if (s->ops) { s->ops->release(s); s->sk = NULL; s->ops = NULL; }
	/* somebody may still be on the way out of a wake-up; Linux frees this after a grace period too */
	kfree_rcu(container_of(s, struct socket_alloc, socket), socket.wq.rcu);
}

int sock_sendmsg(struct socket *s, struct msghdr *m) { return s->ops->sendmsg(s, m, msg_data_left(m)); }
int kernel_sendmsg(struct socket *s, struct msghdr *m, struct kvec *v, size_t n, size_t size)
{
	iov_iter_kvec(&m->msg_iter, ITER_SOURCE, v, n, size);
	return sock_sendmsg(s, m);
}
int kernel_recvmsg(struct socket *s, struct msghdr *m, struct kvec *v, size_t n, size_t size, int flags)
{
	m->msg_control_is_user = false;
	iov_iter_kvec(&m->msg_iter, ITER_DEST, v, n, size);
	return s->ops->recvmsg(s, m, msg_data_left(m), flags);
}
int kernel_bind(struct socket *s, struct sockaddr_unsized *a, int n)
{
	struct sockaddr_storage copy;
	memcpy(&copy, a, n);
	return s->ops->bind(s, (struct sockaddr_unsized *)&copy, n);
}
int kernel_connect(struct socket *s, struct sockaddr_unsized *a, int n, int flags)
{
	struct sockaddr_storage copy;
	memcpy(&copy, a, n);
	return s->ops->connect(s, (struct sockaddr_unsized *)&copy, n, flags);
}
int kernel_listen(struct socket *s, int backlog) { return s->ops->listen(s, backlog); }
int kernel_accept(struct socket *s, struct socket **out, int flags)
{
	struct proto_accept_arg arg = { .flags = flags, .kern = true };
	int e;

	*out = sock_new(s->type);
	if (!*out) return -ENFILE;
	e = s->ops->accept(s, *out, &arg);
	if (e < 0) { sock_release(*out); *out = NULL; return e; }
	(*out)->ops = s->ops;
	return 0;
}

int sock_wake_async(struct socket_wq *wq, int how, int band) { return -1; } /* signals: nobody asks for them */
struct socket *sock_from_file(struct file *f) { return NULL; }

/* ---- What comes along with a message ---- */

int put_cmsg(struct msghdr *m, int level, int type, int len, void *data)
{
	int n = CMSG_LEN(len);
	struct cmsghdr *c = m->msg_control;

	if (!c || m->msg_controllen < sizeof(*c)) { m->msg_flags |= MSG_CTRUNC; return 0; }
	if (m->msg_controllen < n) { m->msg_flags |= MSG_CTRUNC; n = m->msg_controllen; }
	c->cmsg_level = level;
	c->cmsg_type = type;
	c->cmsg_len = n;
	memcpy(CMSG_DATA(c), data, n - sizeof(*c));
	n = min(CMSG_SPACE(len), m->msg_controllen);
	m->msg_control += n;
	m->msg_controllen -= n;
	return 0;
}
void scm_recv(struct socket *s, struct msghdr *m, struct scm_cookie *c, int flags) { scm_destroy(c); } /* who sent it: always the driver */
void __scm_destroy(struct scm_cookie *c) { }
void __sock_recv_timestamp(struct msghdr *m, struct sock *sk, struct sk_buff *skb) { }
void __sock_recv_cmsgs(struct msghdr *m, struct sock *sk, struct sk_buff *skb) { }
void __sock_tx_timestamp(__u32 flags, __u8 *tx) { }
int get_user_ifreq(struct ifreq *r, void __user **data, void __user *arg) { return -EFAULT; }
int put_user_ifreq(struct ifreq *r, void __user *arg) { return -EFAULT; }

/* ---- Small programs that filter packets (BPF): there are none, so everything passes ---- */

enum skb_drop_reason sk_filter_trim_cap(struct sock *sk, struct sk_buff *skb, unsigned int cap) { return 0; }
int copy_bpf_fprog_from_user(struct sock_fprog *to, sockptr_t from, int n) { return -EOPNOTSUPP; }
int sk_attach_filter(struct sock_fprog *f, struct sock *sk) { return -EOPNOTSUPP; }
int sk_attach_bpf(u32 fd, struct sock *sk) { return -EOPNOTSUPP; }
int sk_reuseport_attach_filter(struct sock_fprog *f, struct sock *sk) { return -EOPNOTSUPP; }
int sk_reuseport_attach_bpf(u32 fd, struct sock *sk) { return -EOPNOTSUPP; }
int sk_detach_filter(struct sock *sk) { return -ENOENT; }
int sk_get_filter(struct sock *sk, sockptr_t out, unsigned int n) { return 0; }
bool sk_filter_charge(struct sock *sk, struct sk_filter *f) { return true; }
void sk_filter_uncharge(struct sock *sk, struct sk_filter *f) { }
