// SPDX-License-Identifier: GPL-2.0-only
/*
 * Bluetooth's door for PawOS's own programs, Linux's half: one handle, one socket. NT's half is bt/btdoor_nt.c,
 * include/graft/pawbt.h is the manual. Nothing here ever blocks inside Linux's socket code: we ask, and wait
 * here if there was nothing, so that a closed handle can always call its threads back.
 */
#include <linux/net.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/sched/signal.h>
#include <net/sock.h>
#include <net/bluetooth/bluetooth.h>
#include <graft/host_bt.h>
#include <graft/pawbt.h>

void graft_program_enter(u32 pid, const char *name);
void graft_program_leave(void);

struct bt_door { struct socket *s; bool closing; wait_queue_head_t gone; struct mutex one; };

BORDER int kpi_bt_open(void **out)
{
	struct bt_door *d = kzalloc(sizeof(*d), GFP_KERNEL);
	if (!d) return -ENOMEM;
	init_waitqueue_head(&d->gone);
	mutex_init(&d->one);
	*out = d;
	return 0;
}
BORDER void kpi_bt_wake(void *door) { struct bt_door *d = door; WRITE_ONCE(d->closing, true); wake_up_all(&d->gone); }
BORDER void kpi_bt_close(void *door) { struct bt_door *d = door; if (d->s) sock_release(d->s); kfree(d); }

struct waiter { poll_table table; wait_queue_entry_t entry; wait_queue_head_t *head; };
static void wait_here(struct file *f, wait_queue_head_t *head, poll_table *t)
{
	struct waiter *w = container_of(t, struct waiter, table);
	if (w->head) return;
	init_waitqueue_entry(&w->entry, current);
	w->head = head;
	add_wait_queue(head, &w->entry);
}

/* Until s has one of these events. 0: it has. "left" counts down over several waits */
static int wait_for(struct bt_door *d, struct socket *s, __poll_t want, long *left)
{
	struct file f = { .private_data = s };
	struct waiter w = { };
	DECLARE_WAITQUEUE(gone, current);
	int e;

	init_poll_funcptr(&w.table, wait_here);
	w.table._key = want | EPOLLERR | EPOLLHUP;
	add_wait_queue(&d->gone, &gone);
	for (;;) {
		__poll_t got;
		set_current_state(TASK_INTERRUPTIBLE);
		got = s->ops->poll(&f, s, &w.table);
		w.table._qproc = NULL;
		e = READ_ONCE(d->closing) || signal_pending(current) ? -EINTR : got & (want | EPOLLERR | EPOLLHUP) ? 0 : !*left ? -EAGAIN : 1;
		if (e <= 0) break;
		*left = schedule_timeout(*left);
	}
	__set_current_state(TASK_RUNNING);
	remove_wait_queue(&d->gone, &gone);
	if (w.head) remove_wait_queue(w.head, &w.entry);
	return e;
}

static int take_connect(struct bt_door *d, struct pawbt_call *c, long *left)
{
	int e = kernel_connect(d->s, (struct sockaddr_unsized *)c->name, c->name_size, O_NONBLOCK);
	if (e != -EINPROGRESS) return e;
	e = wait_for(d, d->s, EPOLLOUT, left);
	if (e) return e == -EAGAIN ? -ETIMEDOUT : e;
	e = sock_error(d->s->sk);
	return e ? e : d->s->sk->sk_state == BT_CONNECTED ? 0 : -ECONNREFUSED;
}

static int take_accept(struct bt_door *d, struct bt_door *from, struct pawbt_call *c, long *left)
{
	int e;
	if (!from || !from->s) return -EINVAL;
	while ((e = kernel_accept(from->s, &d->s, O_NONBLOCK)) == -EAGAIN) {
		if (from->s->sk->sk_state != BT_LISTEN) return -EINVAL;
		e = wait_for(from, from->s, EPOLLIN, left);
		if (e) return e;
	}
	if (e) return e;
	e = d->s->ops->getname(d->s, (struct sockaddr *)c->name, 1);
	c->name_size = e > 0 ? e : 0;
	return 0;
}

static int take_send(struct bt_door *d, struct pawbt_call *c, void *data, long *left)
{
	struct msghdr m = { .msg_flags = MSG_DONTWAIT | MSG_NOSIGNAL };
	struct kvec v;
	int e, done = 0;

	if (c->name_size) { m.msg_name = c->name; m.msg_namelen = c->name_size; }
	for (;;) {
		v.iov_base = data + done;
		v.iov_len = c->size - done;
		e = kernel_sendmsg(d->s, &m, &v, 1, v.iov_len);
		if (e > 0) { done += e; if (done >= c->size) return done; continue; }
		if (e != -EAGAIN) return done ? done : e;
		e = wait_for(d, d->s, EPOLLOUT, left);
		if (e) return done ? done : e;
		if (d->s->sk->sk_shutdown & SEND_SHUTDOWN) return done ? done : -EPIPE;
	}
}

static int take_receive(struct bt_door *d, struct pawbt_call *c, void *data, long *left)
{
	for (;;) {
		struct sockaddr_storage from;
		struct msghdr m = { .msg_name = &from };
		struct kvec v = { data, c->size };
		int e = kernel_recvmsg(d->s, &m, &v, 1, c->size, MSG_DONTWAIT);
		if (e >= 0) {
			c->flags = m.msg_flags;
			c->name_size = min_t(int, m.msg_namelen, sizeof(c->name));
			memcpy(c->name, &from, c->name_size);
			return e;
		}
		if (e != -EAGAIN) return e;
		e = wait_for(d, d->s, EPOLLIN | EPOLLRDHUP, left);
		if (e) return e;
	}
}

static int ask(struct bt_door *d, struct pawbt_call *c, void *data, struct bt_door *from)
{
	long left = c->ms < 0 ? MAX_SCHEDULE_TIMEOUT : msecs_to_jiffies(c->ms);
	const struct proto_ops *o;
	int e;

	if (c->op == PAWBT_NEW || c->op == PAWBT_ACCEPT) {
		mutex_lock(&d->one);
		e = d->s ? -EISCONN : c->op == PAWBT_NEW ? sock_create_kern(&init_net, PF_BLUETOOTH, c->a, c->b, &d->s) : take_accept(d, from, c, &left);
		mutex_unlock(&d->one);
		return e;
	}
	if (!READ_ONCE(d->s)) return -ENOTSOCK;
	o = d->s->ops;
	switch (c->op) {
	case PAWBT_BIND: return kernel_bind(d->s, (struct sockaddr_unsized *)c->name, c->name_size);
	case PAWBT_CONNECT: return take_connect(d, c, &left);
	case PAWBT_LISTEN: return kernel_listen(d->s, c->a);
	case PAWBT_SEND: return take_send(d, c, data, &left);
	case PAWBT_RECEIVE: return take_receive(d, c, data, &left);
	case PAWBT_SETOPT:
		if (c->a == SOL_SOCKET) return sock_setsockopt(d->s, c->a, c->b, KERNEL_SOCKPTR(data), c->size);
		return o->setsockopt ? o->setsockopt(d->s, c->a, c->b, KERNEL_SOCKPTR(data), c->size) : -ENOPROTOOPT;
	case PAWBT_GETOPT: {
		struct kvec v = { data, c->size };
		sockopt_t opt = { .optlen = c->size };
		if (c->a == SOL_SOCKET) {
			int n = c->size;
			e = sk_getsockopt(d->s->sk, c->a, c->b, KERNEL_SOCKPTR(data), KERNEL_SOCKPTR(&n));
			return e ? e : n;
		}
		if (!o->getsockopt_iter) return -ENOPROTOOPT;
		iov_iter_kvec(&opt.iter_out, ITER_DEST, &v, 1, c->size);
		iov_iter_kvec(&opt.iter_in, ITER_SOURCE, &v, 1, c->size);
		e = o->getsockopt_iter(d->s, c->a, c->b, &opt);
		return e ? e : opt.optlen;
	}
	case PAWBT_NAME: case PAWBT_PEER: {
		struct sockaddr_storage a;
		e = o->getname(d->s, (struct sockaddr *)&a, c->op == PAWBT_PEER);
		if (e < 0) return e;
		c->name_size = min_t(int, e, sizeof(c->name));
		memcpy(c->name, &a, c->name_size);
		return 0;
	}
	case PAWBT_SHUTDOWN: return o->shutdown(d->s, c->a);
	}
	return -EINVAL;
}

BORDER void kpi_bt_ask(void *door, struct pawbt_call *c, void *data, void *listener, h_u32 pid, const char *name)
{
	c->flags = 0;
	if (c->name_size > sizeof(c->name)) { c->result = -EINVAL; return; }
	graft_program_enter(pid, name);
	do c->result = ask(door, c, data, listener);
	while (c->result == -ERESTARTSYS && !signal_pending(current) && !READ_ONCE(((struct bt_door *)door)->closing));
	if (c->result == -ERESTARTSYS) c->result = -EINTR;
	graft_program_leave();
}
