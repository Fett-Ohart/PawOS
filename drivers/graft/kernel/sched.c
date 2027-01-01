// SPDX-License-Identifier: GPL-2.0-only
/*
 * Threads, waiting, locks, time and deferred work: Linux's rules on top of NT threads.
 * Mutexes, semaphores, wait queues and completions are Linux's own code. They only need to be able
 * to put a thread to sleep and to wake it, and that is what the first part of this file does.
 */
#include <linux/sched.h>
#include <linux/sched/wake_q.h>
#include <linux/sched/signal.h>
#include <linux/pid.h>
#include <linux/cred.h>
#include <linux/spinlock.h>
#include <linux/slab.h>
#include <linux/timer.h>
#include <linux/workqueue.h>
#include <linux/kthread.h>
#include <linux/wait.h>
#include <linux/rcupdate.h>
#include <linux/srcu.h>
#include <linux/interrupt.h>
#include <linux/irq_work.h>
#include <linux/ktime.h>
#include <linux/hrtimer.h>
#include <linux/hrtimer_bases.h>
#include <linux/timekeeping.h>
#include <linux/delay.h>
#include <linux/percpu_counter.h>
#include <linux/module.h>
#include <graft/host.h>

/* ---- Processors and interrupt levels ---- */

unsigned long __per_cpu_offset[NR_CPUS];

int graft_cpu(void) { return host_cpu(); }

/* NT's DISPATCH_LEVEL (2) is Linux's "no switching allowed" */
int graft_preempt_count(void)
{
	int irql = host_irql();
	return irql < 2 ? 0 : irql == 2 ? SOFTIRQ_OFFSET : HARDIRQ_OFFSET;
}

/*
 * Linux nests locks freely and may drop them in any order. NT wants the interrupt level given back
 * to exactly what it was. So count per processor, and only the outermost lock changes the level.
 */
static struct { int depth; u8 old; } ____cacheline_aligned level[NR_CPUS];

static void level_enter(void)
{
	u8 old = host_raise_dispatch();
	int c = host_cpu();
	if (level[c].depth++ == 0) level[c].old = old;
}

static void level_leave(void)
{
	int c = host_cpu();
	if (--level[c].depth == 0) host_lower_irql(level[c].old);
}

void graft_preempt_add(int v)
{
	if (v > 0) level_enter(); else level_leave();
}

/* ---- Spinning locks ---- */

void _raw_spin_lock(raw_spinlock_t *l) { level_enter(); arch_spin_lock(&l->raw_lock); }
void _raw_spin_unlock(raw_spinlock_t *l) { arch_spin_unlock(&l->raw_lock); level_leave(); }
/* Counted twice: Linux code also takes "bh" and the lock one by one, and gives both back here in one go */
void _raw_spin_lock_bh(raw_spinlock_t *l) { level_enter(); _raw_spin_lock(l); }
void _raw_spin_unlock_bh(raw_spinlock_t *l) { _raw_spin_unlock(l); level_leave(); }

unsigned long _raw_spin_lock_irqsave(raw_spinlock_t *l)
{
	unsigned long f;
	level_enter();
	f = arch_local_irq_save();
	arch_spin_lock(&l->raw_lock);
	return f;
}

void _raw_spin_unlock_irqrestore(raw_spinlock_t *l, unsigned long f)
{
	arch_spin_unlock(&l->raw_lock);
	arch_local_irq_restore(f);
	level_leave();
}

void _raw_spin_lock_irq(raw_spinlock_t *l) { _raw_spin_lock_irqsave(l); }
void _raw_spin_unlock_irq(raw_spinlock_t *l) { _raw_spin_unlock_irqrestore(l, X86_EFLAGS_IF); }

int _raw_spin_trylock(raw_spinlock_t *l)
{
	level_enter();
	if (arch_spin_trylock(&l->raw_lock)) return 1;
	level_leave();
	return 0;
}
int _raw_spin_trylock_bh(raw_spinlock_t *l) { int got = _raw_spin_trylock(l); if (got) level_enter(); return got; }

void _raw_read_lock(rwlock_t *l) { level_enter(); arch_read_lock(&l->raw_lock); }
void _raw_read_unlock(rwlock_t *l) { arch_read_unlock(&l->raw_lock); level_leave(); }
void _raw_write_lock(rwlock_t *l) { level_enter(); arch_write_lock(&l->raw_lock); }
void _raw_write_unlock(rwlock_t *l) { arch_write_unlock(&l->raw_lock); level_leave(); }
/* "bh" is counted twice, as above */
void _raw_read_lock_bh(rwlock_t *l) { level_enter(); _raw_read_lock(l); }
void _raw_read_unlock_bh(rwlock_t *l) { _raw_read_unlock(l); level_leave(); }
void _raw_write_lock_bh(rwlock_t *l) { level_enter(); _raw_write_lock(l); }
void _raw_write_unlock_bh(rwlock_t *l) { _raw_write_unlock(l); level_leave(); }
unsigned long _raw_read_lock_irqsave(rwlock_t *l) { unsigned long f; level_enter(); f = arch_local_irq_save(); arch_read_lock(&l->raw_lock); return f; }
void _raw_read_unlock_irqrestore(rwlock_t *l, unsigned long f) { arch_read_unlock(&l->raw_lock); arch_local_irq_restore(f); level_leave(); }
unsigned long _raw_write_lock_irqsave(rwlock_t *l) { unsigned long f; level_enter(); f = arch_local_irq_save(); arch_write_lock(&l->raw_lock); return f; }
void _raw_write_unlock_irqrestore(rwlock_t *l, unsigned long f) { arch_write_unlock(&l->raw_lock); arch_local_irq_restore(f); level_leave(); }
void _raw_read_lock_irq(rwlock_t *l) { _raw_read_lock_irqsave(l); }
void _raw_read_unlock_irq(rwlock_t *l) { _raw_read_unlock_irqrestore(l, X86_EFLAGS_IF); }
void _raw_write_lock_irq(rwlock_t *l) { _raw_write_lock_irqsave(l); }
void _raw_write_unlock_irq(rwlock_t *l) { _raw_write_unlock_irqrestore(l, X86_EFLAGS_IF); }

/* ---- Threads: each NT thread that comes by gets a Linux task ---- */

struct graft_task {
	struct task_struct t;
	host_opaque wake;
	void *id;
	struct kthread_start *kt;
	struct graft_task *next;
	struct work_struct *work;
	bool program;            /* a program's thread that came in through the door */
};

/* Every task belongs to the same all-powerful kernel process */
static struct pid the_pid = { .count = REFCOUNT_INIT(1 << 20) };
static struct signal_struct the_signals = { .pids = { [PIDTYPE_PID] = &the_pid, [PIDTYPE_TGID] = &the_pid, [PIDTYPE_PGID] = &the_pid, [PIDTYPE_SID] = &the_pid } };
static struct cred the_cred = { .usage = ATOMIC_INIT(1 << 20), .cap_effective = CAP_FULL_SET, .cap_permitted = CAP_FULL_SET };

static struct graft_task *tasks[256];
static raw_spinlock_t tasks_lock = __RAW_SPIN_LOCK_UNLOCKED(tasks_lock);

void __put_task_struct_rcu_cb(struct rcu_head *h) { }

static void task_fill(struct graft_task *n, void *id)
{
	refcount_set(&n->t.usage, 2);
	refcount_set(&n->t.rcu_users, 1);
	raw_spin_lock_init(&n->t.pi_lock);
	spin_lock_init(&n->t.alloc_lock);
	INIT_LIST_HEAD(&n->t.tasks);
	n->t.pid = n->t.tgid = (int)((unsigned long)id >> 4) & 0x3fffffff;
	n->t.thread_pid = &the_pid;
	n->t.signal = &the_signals;
	RCU_INIT_POINTER(n->t.cred, &the_cred);
	RCU_INIT_POINTER(n->t.real_cred, &the_cred);
	n->t.group_leader = &n->t;
	n->t.normal_prio = n->t.prio = n->t.static_prio = 120;
	n->t.nr_cpus_allowed = 1;
	n->t.flags = PF_KTHREAD;
	strscpy(n->t.comm, "pawos", sizeof(n->t.comm));
}

/* An interrupt asks for "current" too, and gets the task of the thread it interrupted. If it comes while that thread is still getting its
 * task, both would make one, and the thread could later find the wrong one: a program's call then failed with -EFAULT, once in a long
 * while. So whoever holds the lock looks again. */
static struct graft_task *task_find(struct graft_task *g, void *id)
{
	while (g && g->id != id) g = g->next;
	return g;
}

struct task_struct *graft_current(void)
{
	void *id = host_thread_id();
	struct graft_task **bucket = &tasks[hash_ptr(id, 8)], *g, *n;
	unsigned long f;

	/* Entries are never taken out. A new thread at an old address takes over the old entry. */
	for (g = smp_load_acquire(bucket); g; g = g->next)
		if (g->id == id) return &g->t;

	/* A task whose thread has left can be given out again, once nobody else holds on to it */
	raw_spin_lock_irqsave(&tasks_lock, f);
	if ((n = task_find(*bucket, id))) { raw_spin_unlock_irqrestore(&tasks_lock, f); return &n->t; }
	for (n = *bucket; n; n = n->next) if (!READ_ONCE(n->id) && refcount_read(&n->t.usage) == 2) break;
	if (n) {
		memset(&n->t, 0, sizeof(n->t));
		n->kt = NULL; n->work = NULL; n->program = false;
		task_fill(n, id);
		smp_store_release(&n->id, id);
	}
	raw_spin_unlock_irqrestore(&tasks_lock, f);
	if (n) return &n->t;

	n = host_alloc(sizeof(*n));
	if (!n) panic("graft: no memory for a task\n");
	host_event_init(&n->wake);
	task_fill(n, id);
	raw_spin_lock_irqsave(&tasks_lock, f);
	g = task_find(*bucket, id);
	n->id = g ? NULL : id; /* somebody was faster: ours waits for the next thread */
	n->next = *bucket;
	smp_store_release(bucket, n);
	raw_spin_unlock_irqrestore(&tasks_lock, f);
	return g ? &g->t : &n->t;
}

void __put_task_struct(struct task_struct *t) { }

/* Our own threads say goodbye, so that a later thread at the same address doesn't inherit their task */
static noinline void task_exit(void)
{
	void *id = host_thread_id();
	struct graft_task *g;
	for (g = smp_load_acquire(&tasks[hash_ptr(id, 8)]); g; g = g->next) if (g->id == id) WRITE_ONCE(g->id, NULL);
}
/* The compiler asks for "current" only once in a function. So nothing here may ask before the old one is gone. */
static noinline struct graft_task *task_enter(void) { task_exit(); return (struct graft_task *)current; }

/* ---- Programs: their threads come in through kernel/door.c and leave again ---- */

/* A driver may want to write into a program's memory after the program's call has returned. We can't do that yet. This stand-in for
 * "the program's memory" always says that the program is gone (mm_users is 0), so such a driver gives up in order instead of crashing. */
static struct mm_struct graft_no_mm = { .mm_count = ATOMIC_INIT(1), .mmap_lock = __RWSEM_INITIALIZER(graft_no_mm.mmap_lock) };
noinline void graft_program_enter(u32 pid, const char *name)
{
	struct graft_task *g = task_enter();
	g->t.flags &= ~PF_KTHREAD;
	g->t.tgid = pid;
	strscpy(g->t.comm, name, sizeof(g->t.comm));
	g->t.mm = &graft_no_mm;
	g->program = true;
}
noinline void graft_program_leave(void) { task_exit(); }

/* A program's own memory. It may hand us any address, so NT does the copying and catches the bad ones */
unsigned long graft_copy_user(void *to, const void *from, unsigned long n, bool to_user)
{
	unsigned long at = (unsigned long)(to_user ? to : from);
	bool theirs = at < TASK_SIZE_MAX && n <= TASK_SIZE_MAX - at;
	if (!n) return 0;
	if (((struct graft_task *)current)->program != theirs) return n;
	if (theirs) return host_copy_user(to, from, n, to_user);
	memcpy(to, from, n);
	return 0;
}

/* Linux sends a signal to a thread that has to end. NT only marks it, so whoever waits has to look */
static bool task_dying(struct graft_task *g, unsigned int state)
{
	if (!g->program || !(state & (TASK_INTERRUPTIBLE | TASK_WAKEKILL)) || !host_thread_dying()) return false;
	sigaddset(&g->t.pending.signal, SIGKILL);
	set_tsk_thread_flag(&g->t, TIF_SIGPENDING);
	return true;
}

/* Sleeps until somebody wakes this thread. ns 0: without a limit */
static void task_sleep(u64 until_ns)
{
	struct graft_task *g = (struct graft_task *)current;

	if (host_irql() >= 2) panic("graft: sleeping is not allowed here\n");
	for (;;) {
		unsigned int state = READ_ONCE(g->t.__state);
		u64 ms = g->program ? 100 : 0; /* 0: for as long as it takes */
		if (state == TASK_RUNNING || task_dying(g, state)) break;
		if (until_ns) {
			u64 now = host_time_ns(), left;
			if (now >= until_ns) break;
			left = div_u64(until_ns - now, NSEC_PER_MSEC) + 1;
			ms = ms ? min(ms, left) : left;
		}
		host_event_wait(&g->wake, ms);
	}
	__set_current_state(TASK_RUNNING);
}

void schedule(void)
{
	if (READ_ONCE(current->__state) == TASK_RUNNING) {
		if (host_irql() < 2) host_msleep(0);
		return;
	}
	task_sleep(0);
}
/* Called with switching off, once. Linux turns it on for the nap and off again. */
void schedule_preempt_disabled(void) { level_leave(); schedule(); level_enter(); }

signed long schedule_timeout(signed long timeout)
{
	unsigned long end;

	if (timeout == MAX_SCHEDULE_TIMEOUT) { schedule(); return timeout; }
	if (timeout <= 0) { __set_current_state(TASK_RUNNING); return 0; }
	end = jiffies + timeout;
	task_sleep(host_time_ns() + (u64)timeout * NSEC_PER_MSEC);
	timeout = end - jiffies;
	return timeout < 0 ? 0 : timeout;
}
signed long schedule_timeout_interruptible(signed long t) { __set_current_state(TASK_INTERRUPTIBLE); return schedule_timeout(t); }
/* The same with a finer clock. NT wakes us on a tick, so a short nap can last 10 to 16 ms. */
int schedule_hrtimeout(ktime_t *end, const enum hrtimer_mode mode)
{
	u64 until;
	if (!end) { schedule(); return -EINTR; }
	if (!*end) { __set_current_state(TASK_RUNNING); return 0; }
	until = *end + (mode & HRTIMER_MODE_REL ? host_time_ns() : 0);
	task_sleep(until);
	return host_time_ns() >= until ? 0 : -EINTR;
}
long io_schedule_timeout(long t) { return schedule_timeout(t); }
int io_schedule_prepare(void) { return 0; }
void io_schedule_finish(int token) { }
int __cond_resched(void) { return 0; }

int wake_up_state(struct task_struct *t, unsigned int states)
{
	struct graft_task *g = container_of(t, struct graft_task, t);
	unsigned int s;

	smp_mb();
	s = READ_ONCE(t->__state);
	do {
		if (!(s & states)) return 0;
	} while (!try_cmpxchg(&t->__state, &s, TASK_RUNNING));
	host_event_set(&g->wake);
	return 1;
}
int wake_up_process(struct task_struct *t) { return wake_up_state(t, TASK_NORMAL); }
int try_to_wake_up(struct task_struct *t, unsigned int s, int flags) { return wake_up_state(t, s); }
int default_wake_function(struct wait_queue_entry *e, unsigned int mode, int flags, void *key)
{
	return wake_up_state(e->private, mode);
}

/* A list of threads to wake after the lock is dropped, chained through the tasks themselves */
static bool wake_q_put(struct wake_q_head *h, struct task_struct *t)
{
	struct wake_q_node *n = &t->wake_q;

	smp_mb__before_atomic();
	if (READ_ONCE(n->next) || cmpxchg_relaxed(&n->next, NULL, WAKE_Q_TAIL)) return false;
	*h->lastp = n;
	h->lastp = &n->next;
	return true;
}
void wake_q_add(struct wake_q_head *h, struct task_struct *t) { if (wake_q_put(h, t)) get_task_struct(t); }
void wake_q_add_safe(struct wake_q_head *h, struct task_struct *t) { if (!wake_q_put(h, t)) put_task_struct(t); }
void wake_up_q(struct wake_q_head *h)
{
	struct wake_q_node *n = h->first;
	while (n != WAKE_Q_TAIL) {
		struct task_struct *t = container_of(n, struct task_struct, wake_q);
		n = n->next;
		WRITE_ONCE(t->wake_q.next, NULL);
		wake_up_process(t);
		put_task_struct(t);
	}
}

void sched_set_fifo(struct task_struct *t) { }
void sched_set_fifo_low(struct task_struct *t) { }
pid_t __task_pid_nr_ns(struct task_struct *t, enum pid_type type, struct pid_namespace *ns) { return t ? t->pid : current->pid; }
void put_pid(struct pid *p) { }
struct task_struct *pid_task(struct pid *p, enum pid_type type) { return NULL; }

/* ---- Time ---- */

/* Most code asks the clock itself. Some (Wi-Fi, see families/wifi/include/net/mac80211.h) reads Linux's variable, which is
 * as fresh as the last time anybody asked, or a timer, piece of work, tasklet or interrupt began. */
#undef jiffies
unsigned long volatile jiffies;
unsigned long graft_jiffies(void) { return jiffies = div_u64(host_time_ns(), NSEC_PER_MSEC); }
#define jiffies graft_jiffies()
ktime_t ktime_get(void) { return host_time_ns(); }
ktime_t ktime_get_with_offset(enum tk_offsets o) { return o == TK_OFFS_REAL ? host_wall_ns() : host_time_ns(); }
ktime_t ktime_get_coarse_with_offset(enum tk_offsets o) { return ktime_get_with_offset(o); }
void ktime_get_real_ts64(struct timespec64 *ts) { *ts = ns_to_timespec64(host_wall_ns()); }
time64_t ktime_get_seconds(void) { return div_u64(host_time_ns(), NSEC_PER_SEC); }
time64_t ktime_get_real_seconds(void) { return div_u64(host_wall_ns(), NSEC_PER_SEC); }
unsigned long __msecs_to_jiffies(const unsigned int m) { return (int)m < 0 ? MAX_JIFFY_OFFSET : m; }
unsigned long nsecs_to_jiffies(u64 n) { return div_u64(n, NSEC_PER_MSEC); }
u64 nsecs_to_jiffies64(u64 n) { return div_u64(n, NSEC_PER_MSEC); }
ktime_t ktime_get_raw(void) { return host_time_ns(); }
u64 ktime_get_mono_fast_ns(void) { return host_time_ns(); }
u64 sched_clock(void) { return host_time_ns(); }
void set_normalized_timespec64(struct timespec64 *t, time64_t sec, s64 ns)
{
	while (ns >= NSEC_PER_SEC) { ns -= NSEC_PER_SEC; sec++; }
	while (ns < 0) { ns += NSEC_PER_SEC; sec--; }
	t->tv_sec = sec;
	t->tv_nsec = ns;
}
void ktime_get_snapshot_id(clockid_t id, struct system_time_snapshot *s)
{
	*s = (struct system_time_snapshot){ .monoraw = host_time_ns(), .systime = id == CLOCK_REALTIME ? host_wall_ns() : host_time_ns(), .valid = 1 };
}
/* So that timers that aren't exact go off together, on a full second */
static unsigned long rounded(unsigned long j, bool up)
{
	unsigned long was = j, rest = j % HZ;
	j = rest < HZ / 4 && !up ? j - rest : j - rest + HZ;
	return time_is_after_jiffies(j) ? j : was;
}
unsigned long round_jiffies(unsigned long j) { return rounded(j, false); }
unsigned long round_jiffies_up(unsigned long j) { return rounded(j, true); }
unsigned long round_jiffies_relative(unsigned long j) { unsigned long now = jiffies; return rounded(j + now, false) - now; }
unsigned long round_jiffies_up_relative(unsigned long j) { unsigned long now = jiffies; return rounded(j + now, true) - now; }
struct timespec64 ns_to_timespec64(s64 ns)
{
	s32 rem;
	struct timespec64 ts;
	ts.tv_sec = div_s64_rem(ns, NSEC_PER_SEC, &rem);
	if (rem < 0) { ts.tv_sec--; rem += NSEC_PER_SEC; }
	ts.tv_nsec = rem;
	return ts;
}
void msleep(unsigned int ms) { host_msleep(ms); }
/* NT can only sleep until its next tick, 10 to 16 ms. Drivers nap for a few microseconds in loops, hundreds of times. Those naps are spent awake. */
void usleep_range_state(unsigned long min, unsigned long max, unsigned int state) { if (min < 200) host_udelay(min); else host_msleep(DIV_ROUND_UP(min, 1000)); }
void __udelay(unsigned long us) { host_udelay(us); }
void __const_udelay(unsigned long x) { host_udelay(DIV_ROUND_UP(x, 0x10c7)); }
void __ndelay(unsigned long ns) { host_udelay(DIV_ROUND_UP(ns, 1000)); }

/* ---- Timers: a sorted list, and one NT timer set to the first of them ---- */

static LIST_HEAD(timers); /* struct timer_list.entry is an hlist_node, two pointers just like list_head */
static raw_spinlock_t timers_lock = __RAW_SPIN_LOCK_UNLOCKED(timers_lock);
static struct timer_list *volatile timer_running;
static bool timers_busy, timers_again; /* one processor at a time goes through the list */
static host_opaque timer_host;
static LIST_HEAD(hrtimers); /* chained through the queue link inside, of which a list needs two words */
static struct hrtimer *volatile hrtimer_running;
#define H_LINK(h) ((struct list_head *)&(h)->node.node)
#define H_FROM(l) container_of((struct rb_node_linked *)(l), struct hrtimer, node.node)
#define T_LINK(t) ((struct list_head *)&(t)->entry)
#define T_FROM(l) container_of((struct hlist_node *)(l), struct timer_list, entry)

static void timers_arm(void)
{
	long wait = LONG_MAX;
	if (!list_empty(&timers)) wait = T_FROM(timers.next)->expires - jiffies;
	if (!list_empty(&hrtimers)) wait = min(wait, (long)div_s64(H_FROM(hrtimers.next)->node.expires - (s64)host_time_ns() + NSEC_PER_MSEC - 1, NSEC_PER_MSEC));
	if (wait != LONG_MAX) host_timer_set(&timer_host, clamp(wait, 1L, 1000L * 3600));
}

static bool timer_out(struct timer_list *t)
{
	if (!t->entry.pprev) return false;
	list_del(T_LINK(t));
	t->entry.pprev = NULL;
	t->entry.next = NULL;
	return true;
}

static void hrtimer_in(struct hrtimer *h);

static BORDER void timers_run(void *arg)
{
	struct timer_list *t;
	unsigned long f;

	raw_spin_lock_irqsave(&timers_lock, f);
	if (timers_busy) {
		timers_again = true;
		raw_spin_unlock_irqrestore(&timers_lock, f);
		return;
	}
	timers_busy = true;
again:
	timers_again = false;
	while (!list_empty(&hrtimers) && H_FROM(hrtimers.next)->node.expires <= (s64)host_time_ns()) {
		struct hrtimer *h = H_FROM(hrtimers.next);
		enum hrtimer_restart r;
		list_del(H_LINK(h));
		WRITE_ONCE(h->is_queued, false);
		hrtimer_running = h;
		raw_spin_unlock_irqrestore(&timers_lock, f);
		r = ACCESS_PRIVATE(h, function)(h);
		raw_spin_lock_irqsave(&timers_lock, f);
		if (r == HRTIMER_RESTART && !h->is_queued) hrtimer_in(h);
		hrtimer_running = NULL;
	}
	while (!list_empty(&timers) && time_after_eq(jiffies, (t = T_FROM(timers.next))->expires)) {
		void (*fn)(struct timer_list *) = t->function;
		timer_out(t);
		if (!fn) continue;
		timer_running = t;
		raw_spin_unlock_irqrestore(&timers_lock, f);
		fn(t);
		raw_spin_lock_irqsave(&timers_lock, f);
		timer_running = NULL;
	}
	if (timers_again) goto again;
	timers_busy = false;
	timers_arm();
	raw_spin_unlock_irqrestore(&timers_lock, f);
}

void timer_init_key(struct timer_list *t, void (*fn)(struct timer_list *), unsigned int flags, const char *name, struct lock_class_key *k)
{
	t->entry.pprev = NULL;
	t->entry.next = NULL;
	t->function = fn;
	t->flags = flags;
}

int mod_timer(struct timer_list *t, unsigned long expires)
{
	struct list_head *at;
	unsigned long f;
	int was;

	raw_spin_lock_irqsave(&timers_lock, f);
	if (!t->function) { raw_spin_unlock_irqrestore(&timers_lock, f); return 0; } /* shut down for good */
	was = timer_out(t);
	t->expires = expires;
	for (at = timers.prev; at != &timers && time_after(T_FROM(at)->expires, expires); at = at->prev) ;
	list_add(T_LINK(t), at);
	if (timers.next == T_LINK(t)) timers_arm();
	raw_spin_unlock_irqrestore(&timers_lock, f);
	return was;
}
void add_timer(struct timer_list *t) { mod_timer(t, t->expires); }

int timer_delete(struct timer_list *t)
{
	unsigned long f;
	int was;
	raw_spin_lock_irqsave(&timers_lock, f);
	was = timer_out(t);
	raw_spin_unlock_irqrestore(&timers_lock, f);
	return was;
}

int timer_delete_sync(struct timer_list *t)
{
	int was = 0;
	do {
		was |= timer_delete(t);
		while (timer_running == t) cpu_relax();
	} while (t->entry.pprev);
	return was;
}

int timer_shutdown_sync(struct timer_list *t)
{
	unsigned long f;
	raw_spin_lock_irqsave(&timers_lock, f);
	t->function = NULL; /* it can't be set again, not even by itself */
	raw_spin_unlock_irqrestore(&timers_lock, f);
	return timer_delete_sync(t);
}

/* Exact timers. The order is exact, but NT wakes us only with its clock tick, so they can be late by one. The first
 * exact timer asks NT for a tick each millisecond, until the driver leaves. */
static bool fine_wanted, fine;
static void fine_on(struct work_struct *w) { host_clock_fine(1); fine = true; }
static DECLARE_WORK(fine_work, fine_on);
static void hrtimer_in(struct hrtimer *h)
{
	struct list_head *at;
	for (at = hrtimers.prev; at != &hrtimers && H_FROM(at)->node.expires > h->node.expires; at = at->prev) ;
	list_add(H_LINK(h), at);
	WRITE_ONCE(h->is_queued, true);
}
static struct hrtimer_clock_base mono_base = { .clockid = CLOCK_MONOTONIC }, real_base = { .clockid = CLOCK_REALTIME };
void hrtimer_setup(struct hrtimer *h, enum hrtimer_restart (*fn)(struct hrtimer *), clockid_t clock, enum hrtimer_mode mode)
{
	memset(h, 0, sizeof(*h));
	h->base = clock == CLOCK_REALTIME ? &real_base : &mono_base;
	ACCESS_PRIVATE(h, function) = fn;
}
void hrtimer_setup_on_stack(struct hrtimer *h, enum hrtimer_restart (*fn)(struct hrtimer *), clockid_t clock, enum hrtimer_mode mode) { hrtimer_setup(h, fn, clock, mode); }
void hrtimer_update_function(struct hrtimer *h, enum hrtimer_restart (*fn)(struct hrtimer *)) { ACCESS_PRIVATE(h, function) = fn; }
bool hrtimer_active(const struct hrtimer *h) { return READ_ONCE(h->is_queued) || hrtimer_running == h; }
ktime_t hrtimer_cb_get_time(const struct hrtimer *h) { return h->base == &real_base ? host_wall_ns() : host_time_ns(); }
ktime_t __hrtimer_get_remaining(const struct hrtimer *h, bool adjust) { return h->node.expires - host_time_ns(); }
void hrtimer_start_range_ns(struct hrtimer *h, ktime_t t, u64 range, const enum hrtimer_mode mode)
{
	unsigned long f;
	raw_spin_lock_irqsave(&timers_lock, f);
	if (h->is_queued) list_del(H_LINK(h));
	if (mode & HRTIMER_MODE_REL) t = ktime_add_safe(t, host_time_ns());
	else if (h->base == &real_base) t -= host_wall_ns() - host_time_ns();
	h->node.expires = h->_softexpires = t;
	hrtimer_in(h);
	if (hrtimers.next == H_LINK(h)) timers_arm();
	raw_spin_unlock_irqrestore(&timers_lock, f);
	if (!READ_ONCE(fine_wanted) && !xchg(&fine_wanted, true)) schedule_work(&fine_work);
}
int hrtimer_try_to_cancel(struct hrtimer *h)
{
	unsigned long f;
	int r = 0;
	raw_spin_lock_irqsave(&timers_lock, f);
	if (hrtimer_running == h) r = -1;
	else if (h->is_queued) { list_del(H_LINK(h)); WRITE_ONCE(h->is_queued, false); r = 1; }
	raw_spin_unlock_irqrestore(&timers_lock, f);
	return r;
}
int hrtimer_cancel(struct hrtimer *h) { int r; while ((r = hrtimer_try_to_cancel(h)) < 0) cpu_relax(); return r; }
u64 hrtimer_forward(struct hrtimer *h, ktime_t now, ktime_t step)
{
	s64 late = now - h->node.expires;
	u64 n;
	if (late < 0) return 0;
	n = div64_s64(late, step) + 1;
	h->node.expires += n * step;
	h->_softexpires = h->node.expires;
	return n;
}
ktime_t ktime_add_safe(const ktime_t a, const ktime_t b) { ktime_t r = ktime_add_unsafe(a, b); return r < 0 || r < a || r < b ? KTIME_MAX : r; }

/* ---- Work queues ---- */

struct workqueue_struct {
	struct list_head todo;
	raw_spinlock_t lock;
	wait_queue_head_t more, done;
	int busy, threads;
	bool stop;
	struct graft_task *worker[8];
	char name[32];
	struct list_head all;
};

struct workqueue_struct *system_wq, *system_percpu_wq, *system_long_wq, *system_unbound_wq, *system_highpri_wq,
	*system_dfl_wq, *system_freezable_wq, *system_power_efficient_wq;

/* Which queue it was last on. Linux's field holds something else until the first time. */
static struct workqueue_struct *WORK_WQ(struct work_struct *w)
{
	long d = atomic_long_read(&w->data);
	return d & WORK_STRUCT_PWQ ? (struct workqueue_struct *)(d & WORK_STRUCT_PWQ_MASK) : NULL;
}
/* "Take no more of this work" is counted in four bits of the same field that Linux needs for other things */
#define OFF_ONE (1L << WORK_STRUCT_COLOR_SHIFT)
#define OFF_ALL (((1L << WORK_STRUCT_COLOR_BITS) - 1) << WORK_STRUCT_COLOR_SHIFT)
static bool work_off(struct work_struct *w) { return atomic_long_read(&w->data) & OFF_ALL; }

static bool work_running(struct workqueue_struct *wq, struct work_struct *w)
{
	int i;
	for (i = 0; i < wq->threads; i++) if (wq->worker[i] && wq->worker[i]->work == w) return true;
	return false;
}

/* The next piece of work that isn't still running from an earlier round */
static struct work_struct *work_next(struct workqueue_struct *wq)
{
	struct work_struct *w;
	list_for_each_entry(w, &wq->todo, entry) if (!work_running(wq, w)) return w;
	return NULL;
}

static BORDER void wq_thread(void *arg)
{
	struct workqueue_struct *wq = arg;
	struct graft_task *me = task_enter();
	unsigned long f;
	int slot;

	current->flags |= PF_WQ_WORKER;
	me->work = NULL;
	strscpy(current->comm, wq->name, sizeof(current->comm));
	raw_spin_lock_irqsave(&wq->lock, f);
	for (slot = 0; wq->worker[slot]; slot++) ;
	wq->worker[slot] = me;
	for (;;) {
		DEFINE_WAIT(wait);
		struct work_struct *w = work_next(wq);

		if (w) {
			work_func_t fn = w->func;
			list_del_init(&w->entry);
			atomic_long_andnot(WORK_STRUCT_PENDING, &w->data);
			me->work = w;
			wq->busy++;
			raw_spin_unlock_irqrestore(&wq->lock, f);
			graft_jiffies();
			fn(w); /* w may be gone after this */
			raw_spin_lock_irqsave(&wq->lock, f);
			me->work = NULL;
			wq->busy--;
			raw_spin_unlock_irqrestore(&wq->lock, f);
			wake_up_all(&wq->done);
			wake_up(&wq->more);
			raw_spin_lock_irqsave(&wq->lock, f);
			continue;
		}
		if (wq->stop) break;
		prepare_to_wait_exclusive(&wq->more, &wait, TASK_IDLE);
		raw_spin_unlock_irqrestore(&wq->lock, f);
		schedule();
		raw_spin_lock_irqsave(&wq->lock, f);
		finish_wait(&wq->more, &wait);
	}
	rcu_read_lock(); /* the queue is freed only after a grace period, and we still need it for the call */
	wq->threads--;
	raw_spin_unlock_irqrestore(&wq->lock, f);
	wake_up_all(&wq->done);
	rcu_read_unlock();
	task_exit();
}

static LIST_HEAD(queues);
static DEFINE_RAW_SPINLOCK(queues_lock);
static struct workqueue_struct *wq_new(const char *name, int threads)
{
	struct workqueue_struct *wq = kzalloc(512, GFP_KERNEL); /* aligned, so the low bits stay free for flags */
	unsigned long f;
	BUILD_BUG_ON(sizeof(*wq) > 512);
	if (!wq) return NULL;
	INIT_LIST_HEAD(&wq->todo);
	raw_spin_lock_init(&wq->lock);
	init_waitqueue_head(&wq->more);
	init_waitqueue_head(&wq->done);
	strscpy(wq->name, name, sizeof(wq->name));
	wq->threads = threads;
	raw_spin_lock_irqsave(&queues_lock, f);
	list_add_tail(&wq->all, &queues);
	raw_spin_unlock_irqrestore(&queues_lock, f);
	while (threads--) if (!host_thread_start(wq_thread, wq)) panic("graft: no worker thread\n");
	return wq;
}

struct workqueue_struct *alloc_workqueue_noprof(const char *fmt, unsigned int flags, int max_active, ...)
{
	char name[32];
	va_list a;
	va_start(a, max_active);
	vsnprintf(name, sizeof(name), fmt, a);
	va_end(a);
	return wq_new(name, (flags & __WQ_ORDERED) || max_active == 1 ? 1 : 2);
}

bool queue_work_on(int cpu, struct workqueue_struct *wq, struct work_struct *w)
{
	unsigned long f;
	long old;

	if (work_off(w)) return false;
	old = atomic_long_fetch_or(WORK_STRUCT_PENDING, &w->data);
	if (old & WORK_STRUCT_PENDING) return false;
	raw_spin_lock_irqsave(&wq->lock, f);
	/* Another processor may switch the work off at any moment. Its mark must survive, and it wins. */
	old = atomic_long_read(&w->data);
	while (!atomic_long_try_cmpxchg(&w->data, &old, (long)wq | WORK_STRUCT_PENDING | WORK_STRUCT_PWQ | (old & OFF_ALL))) ;
	if (old & OFF_ALL) {
		atomic_long_andnot(WORK_STRUCT_PENDING, &w->data);
		raw_spin_unlock_irqrestore(&wq->lock, f);
		return false;
	}
	list_add_tail(&w->entry, &wq->todo);
	raw_spin_unlock_irqrestore(&wq->lock, f);
	wake_up(&wq->more);
	return true;
}
bool queue_work_node(int node, struct workqueue_struct *wq, struct work_struct *w) { return queue_work_on(0, wq, w); }

static bool work_idle(struct workqueue_struct *wq, struct work_struct *w)
{
	unsigned long f;
	bool idle;
	raw_spin_lock_irqsave(&wq->lock, f);
	idle = !work_running(wq, w) && !((atomic_long_read(&w->data) & WORK_STRUCT_PENDING) && !list_empty(&w->entry));
	raw_spin_unlock_irqrestore(&wq->lock, f);
	return idle;
}

bool flush_work(struct work_struct *w)
{
	struct workqueue_struct *wq = WORK_WQ(w);
	if (!wq || work_idle(wq, w)) return false;
	wait_event(wq->done, work_idle(wq, w));
	return true;
}

static bool work_take_back(struct work_struct *w)
{
	struct workqueue_struct *wq = WORK_WQ(w);
	unsigned long f;
	bool was = false;
	if (!wq) return false;
	raw_spin_lock_irqsave(&wq->lock, f);
	if ((atomic_long_read(&w->data) & WORK_STRUCT_PENDING) && !list_empty(&w->entry)) {
		list_del_init(&w->entry);
		atomic_long_andnot(WORK_STRUCT_PENDING, &w->data);
		was = true;
	}
	raw_spin_unlock_irqrestore(&wq->lock, f);
	return was;
}

bool disable_work(struct work_struct *w) { atomic_long_add(OFF_ONE, &w->data); return work_take_back(w); }
bool disable_work_sync(struct work_struct *w) { bool was = disable_work(w); flush_work(w); return was; }
bool enable_work(struct work_struct *w) { return work_off(w) && !(atomic_long_sub_return(OFF_ONE, &w->data) & OFF_ALL); }
bool cancel_work(struct work_struct *w) { return work_take_back(w); }
bool cancel_work_sync(struct work_struct *w)
{
	bool was;
	/* Off meanwhile, or work that queues itself again would slip through */
	atomic_long_add(OFF_ONE, &w->data);
	was = work_take_back(w);
	flush_work(w);
	atomic_long_sub(OFF_ONE, &w->data);
	return was;
}

/* Between "queued with a delay" and "queued", the wish waits in the timer with the pending bit set */
void delayed_work_timer_fn(struct timer_list *t)
{
	struct delayed_work *d = timer_container_of(d, t, timer);
	atomic_long_andnot(WORK_STRUCT_PENDING, &d->work.data);
	queue_work_on(0, d->wq, &d->work);
}

bool queue_delayed_work_on(int cpu, struct workqueue_struct *wq, struct delayed_work *d, unsigned long delay)
{
	if (work_off(&d->work)) return false;
	if (!delay) return queue_work_on(cpu, wq, &d->work);
	if (atomic_long_fetch_or(WORK_STRUCT_PENDING, &d->work.data) & WORK_STRUCT_PENDING) return false;
	d->wq = wq;
	mod_timer(&d->timer, jiffies + delay);
	return true;
}

static bool delayed_take_back(struct delayed_work *d)
{
	if (timer_delete_sync(&d->timer)) {
		atomic_long_andnot(WORK_STRUCT_PENDING, &d->work.data);
		return true;
	}
	return work_take_back(&d->work);
}
bool cancel_delayed_work(struct delayed_work *d) { return delayed_take_back(d); }
bool disable_delayed_work_sync(struct delayed_work *d)
{
	bool was;
	atomic_long_add(OFF_ONE, &d->work.data);
	was = delayed_take_back(d);
	flush_work(&d->work);
	was |= delayed_take_back(d); /* it may have set its own timer just before the mark */
	flush_work(&d->work);
	return was;
}
bool cancel_delayed_work_sync(struct delayed_work *d) { bool was = disable_delayed_work_sync(d); atomic_long_sub(OFF_ONE, &d->work.data); return was; }
bool enable_delayed_work(struct delayed_work *d)
{
	if (!work_off(&d->work)) return false;
	return !(atomic_long_sub_return(OFF_ONE, &d->work.data) & OFF_ALL);
}
bool mod_delayed_work_on(int cpu, struct workqueue_struct *wq, struct delayed_work *d, unsigned long delay)
{
	bool was = delayed_take_back(d);
	queue_delayed_work_on(cpu, wq, d, delay);
	return was;
}
bool flush_delayed_work(struct delayed_work *d)
{
	if (timer_delete_sync(&d->timer)) delayed_work_timer_fn(&d->timer);
	return flush_work(&d->work);
}

static bool wq_empty(struct workqueue_struct *wq) { return list_empty_careful(&wq->todo) && !READ_ONCE(wq->busy); }
void __flush_workqueue(struct workqueue_struct *wq) { wait_event(wq->done, wq_empty(wq)); }
void drain_workqueue(struct workqueue_struct *wq) { __flush_workqueue(wq); }
void destroy_workqueue(struct workqueue_struct *wq)
{
	unsigned long f;
	raw_spin_lock_irqsave(&queues_lock, f);
	list_del(&wq->all);
	raw_spin_unlock_irqrestore(&queues_lock, f);
	drain_workqueue(wq);
	wq->stop = true;
	wake_up_all(&wq->more);
	wait_event(wq->done, !READ_ONCE(wq->threads));
	kfree_rcu_mightsleep(wq);
}
struct work_struct *current_work(void) { return ((struct graft_task *)current)->work; }
static BORDER void each_cpu_fn(void *arg) { struct work_struct w; INIT_WORK_ONSTACK(&w, (work_func_t)arg); ((work_func_t)arg)(&w); }
int schedule_on_each_cpu(work_func_t fn) { host_on_each_cpu(each_cpu_fn, fn); return 0; }

/* "Not here, but right after": asked under a lock, done by the timer's DPC a moment later */
static LLIST_HEAD(irq_works);
static host_opaque irq_work_dpc;
static BORDER void irq_works_run(void *arg)
{
	struct irq_work *w, *n;
	llist_for_each_entry_safe(w, n, llist_reverse_order(llist_del_all(&irq_works)), node.llist) {
		atomic_andnot(IRQ_WORK_PENDING, &w->node.a_flags);
		smp_mb__after_atomic();
		w->func(w);
		atomic_andnot(IRQ_WORK_BUSY, &w->node.a_flags);
	}
}
bool irq_work_queue(struct irq_work *w)
{
	if (atomic_fetch_or(IRQ_WORK_PENDING | IRQ_WORK_BUSY, &w->node.a_flags) & IRQ_WORK_PENDING) return false;
	llist_add(&w->node.llist, &irq_works);
	host_dpc_queue(&irq_work_dpc);
	return true;
}
void irq_work_sync(struct irq_work *w) { while (atomic_read(&w->node.a_flags) & IRQ_WORK_BUSY) cpu_relax(); }

/* Tasklets: small jobs for a DPC. One that is switched off waits for a later round, a millisecond on. */
static struct tasklet_struct *tasklets, **tasklets_end = &tasklets;
static DEFINE_RAW_SPINLOCK(tasklets_lock);
static host_opaque tasklet_dpc, tasklet_timer;
static void tasklet_add(struct tasklet_struct *t)
{
	unsigned long f;
	raw_spin_lock_irqsave(&tasklets_lock, f);
	t->next = NULL;
	*tasklets_end = t;
	tasklets_end = &t->next;
	raw_spin_unlock_irqrestore(&tasklets_lock, f);
}
static BORDER void tasklets_run(void *arg)
{
	struct tasklet_struct *t, *next;
	unsigned long f;
	bool later = false;

	graft_jiffies();
	raw_spin_lock_irqsave(&tasklets_lock, f);
	t = tasklets;
	tasklets = NULL;
	tasklets_end = &tasklets;
	raw_spin_unlock_irqrestore(&tasklets_lock, f);
	for (; t; t = next) {
		next = t->next;
		if (tasklet_trylock(t)) {
			if (!atomic_read(&t->count)) {
				clear_bit(TASKLET_STATE_SCHED, &t->state);
				if (t->use_callback) t->callback(t); else t->func(t->data);
				tasklet_unlock(t);
				continue;
			}
			tasklet_unlock(t);
		}
		tasklet_add(t);
		later = true;
	}
	if (later) host_timer_set(&tasklet_timer, 1);
}
void __tasklet_schedule(struct tasklet_struct *t) { tasklet_add(t); host_dpc_queue(&tasklet_dpc); }
void __tasklet_hi_schedule(struct tasklet_struct *t) { __tasklet_schedule(t); }
void tasklet_setup(struct tasklet_struct *t, void (*fn)(struct tasklet_struct *)) { *t = (struct tasklet_struct){ .callback = fn, .use_callback = true }; }
void tasklet_init(struct tasklet_struct *t, void (*fn)(unsigned long), unsigned long data) { *t = (struct tasklet_struct){ .func = fn, .data = data }; }
void tasklet_unlock(struct tasklet_struct *t) { smp_mb__before_atomic(); clear_bit(TASKLET_STATE_RUN, &t->state); }
void tasklet_unlock_wait(struct tasklet_struct *t) { while (test_bit(TASKLET_STATE_RUN, &t->state)) if (host_irql() < 2) msleep(1); else cpu_relax(); }
void tasklet_unlock_spin_wait(struct tasklet_struct *t) { while (test_bit(TASKLET_STATE_RUN, &t->state)) cpu_relax(); }
void tasklet_kill(struct tasklet_struct *t)
{
	while (test_and_set_bit(TASKLET_STATE_SCHED, &t->state)) msleep(1);
	tasklet_unlock_wait(t);
	clear_bit(TASKLET_STATE_SCHED, &t->state);
}

/* ---- Threads made by Linux code ---- */

struct kthread_start
{
	int (*fn)(void *);
	void *data;
	struct completion up, ended, parked;
	struct task_struct *task;
	int result;
	bool stop, park;
	char name[16];
};
#define KT(task) (((struct graft_task *)(task))->kt)

static BORDER void kthread_run_it(void *arg)
{
	struct kthread_start *s = arg;
	task_enter();
	strscpy(current->comm, s->name, sizeof(current->comm));
	KT(current) = s;
	s->task = current;
	__set_current_state(TASK_UNINTERRUPTIBLE); /* born asleep: the maker wakes it */
	complete(&s->up);
	schedule();
	if (!s->stop) s->result = s->fn(s->data); else s->result = -EINTR;
	task_exit();
	complete(&s->ended);
}

static struct task_struct *kthread_make(int (*fn)(void *), void *data, const char *fmt, va_list a)
{
	struct kthread_start *s = kzalloc(sizeof(*s), GFP_KERNEL); /* stays, like its task, so kthread_stop() may come late */
	if (!s) return ERR_PTR(-ENOMEM);
	s->fn = fn;
	s->data = data;
	init_completion(&s->up);
	init_completion(&s->ended);
	init_completion(&s->parked);
	vsnprintf(s->name, sizeof(s->name), fmt, a);
	if (!host_thread_start(kthread_run_it, s)) { kfree(s); return ERR_PTR(-ENOMEM); }
	wait_for_completion(&s->up);
	return s->task;
}
struct task_struct *kthread_create_on_node(int (*fn)(void *), void *data, int node, const char fmt[], ...)
{
	struct task_struct *t;
	va_list a;
	va_start(a, fmt); t = kthread_make(fn, data, fmt, a); va_end(a);
	return t;
}
static struct task_struct *kthread_go(int (*fn)(void *), void *data, const char *name)
{
	struct task_struct *t = kthread_create_on_node(fn, data, NUMA_NO_NODE, "%s", name);
	if (!IS_ERR(t)) wake_up_process(t);
	return t;
}
/* Parking: the thread waits at a place of its own choice until it is let go again */
int kthread_park(struct task_struct *t)
{
	struct kthread_start *s = KT(t);
	if (completion_done(&s->ended)) return -ENOSYS;
	if (WARN_ON_ONCE(READ_ONCE(s->park))) return -EBUSY;
	WRITE_ONCE(s->park, true);
	if (t != current) { wake_up_process(t); wait_for_completion(&s->parked); }
	return 0;
}
void kthread_unpark(struct task_struct *t)
{
	struct kthread_start *s = KT(t);
	if (!READ_ONCE(s->park)) return;
	WRITE_ONCE(s->park, false);
	wake_up_state(t, TASK_PARKED);
}
bool kthread_should_park(void) { struct kthread_start *s = KT(current); return s && READ_ONCE(s->park); }
void kthread_parkme(void)
{
	struct kthread_start *s = KT(current);
	for (;;) {
		set_current_state(TASK_PARKED);
		if (!READ_ONCE(s->park)) break;
		complete(&s->parked);
		schedule();
	}
	__set_current_state(TASK_RUNNING);
}
int kthread_stop(struct task_struct *t)
{
	struct kthread_start *s = KT(t);
	WRITE_ONCE(s->stop, true);
	kthread_unpark(t);
	wake_up_process(t);
	wait_for_completion(&s->ended);
	return s->result;
}
bool kthread_should_stop(void) { struct kthread_start *s = KT(current); return s && READ_ONCE(s->stop); }
bool kthread_should_stop_or_park(void) { return kthread_should_stop() || kthread_should_park(); }
unsigned long __usecs_to_jiffies(const unsigned int u) { return DIV_ROUND_UP(u, USEC_PER_MSEC); }
unsigned long msleep_interruptible(unsigned int ms) { msleep(ms); return 0; }
void yield(void) { if (host_irql() < 2) host_msleep(0); }
char *__get_task_comm(char *to, size_t n, struct task_struct *t) { strscpy(to, t->comm, n); return to; }

struct kworker { struct kthread_worker w; wait_queue_head_t more, done; bool stop, gone; };

static int kworker_thread(void *data)
{
	struct kworker *k = data;
	struct kthread_worker *w = &k->w;

	for (;;) {
		struct kthread_work *work = NULL;
		wait_event(k->more, !list_empty_careful(&w->work_list) || READ_ONCE(k->stop));
		raw_spin_lock_irq(&w->lock);
		if (!list_empty(&w->work_list)) {
			work = list_first_entry(&w->work_list, struct kthread_work, node);
			list_del_init(&work->node);
		}
		w->current_work = work;
		raw_spin_unlock_irq(&w->lock);
		if (work) {
			work->func(work);
			raw_spin_lock_irq(&w->lock);
			w->current_work = NULL;
			raw_spin_unlock_irq(&w->lock);
			wake_up_all(&k->done);
		} else if (k->stop) break;
	}
	WRITE_ONCE(k->gone, true);
	wake_up_all(&k->done);
	return 0;
}

struct kthread_worker *kthread_create_worker_on_node(unsigned int flags, int node, const char fmt[], ...)
{
	struct kworker *k = kzalloc(sizeof(*k), GFP_KERNEL);
	char name[16];
	va_list a;
	if (!k) return ERR_PTR(-ENOMEM);
	va_start(a, fmt); vsnprintf(name, sizeof(name), fmt, a); va_end(a);
	raw_spin_lock_init(&k->w.lock);
	INIT_LIST_HEAD(&k->w.work_list);
	INIT_LIST_HEAD(&k->w.delayed_work_list);
	init_waitqueue_head(&k->more);
	init_waitqueue_head(&k->done);
	k->w.task = kthread_go(kworker_thread, k, name);
	if (IS_ERR(k->w.task)) { kfree(k); return ERR_PTR(-ENOMEM); }
	return &k->w;
}

bool kthread_queue_work(struct kthread_worker *w, struct kthread_work *work)
{
	struct kworker *k = container_of(w, struct kworker, w);
	unsigned long f;
	bool ok;
	raw_spin_lock_irqsave(&w->lock, f);
	ok = list_empty(&work->node) && !work->canceling;
	if (ok) { work->worker = w; list_add_tail(&work->node, &w->work_list); }
	raw_spin_unlock_irqrestore(&w->lock, f);
	if (ok) wake_up(&k->more);
	return ok;
}

static bool kwork_idle(struct kthread_worker *w, struct kthread_work *work)
{
	return (work ? list_empty_careful(&work->node) : list_empty_careful(&w->work_list)) &&
	       (work ? READ_ONCE(w->current_work) != work : !READ_ONCE(w->current_work));
}
void kthread_flush_work(struct kthread_work *work)
{
	if (work->worker) wait_event(container_of(work->worker, struct kworker, w)->done, kwork_idle(work->worker, work));
}
void kthread_flush_worker(struct kthread_worker *w) { wait_event(container_of(w, struct kworker, w)->done, kwork_idle(w, NULL)); }
bool kthread_cancel_work_sync(struct kthread_work *work)
{
	struct kthread_worker *w = work->worker;
	bool was = false;
	if (!w) return false;
	raw_spin_lock_irq(&w->lock);
	work->canceling++;
	if (!list_empty(&work->node)) { list_del_init(&work->node); was = true; }
	raw_spin_unlock_irq(&w->lock);
	kthread_flush_work(work);
	raw_spin_lock_irq(&w->lock);
	work->canceling--;
	raw_spin_unlock_irq(&w->lock);
	return was;
}
void kthread_destroy_worker(struct kthread_worker *w)
{
	struct kworker *k = container_of(w, struct kworker, w);
	kthread_flush_worker(w);
	WRITE_ONCE(k->stop, true);
	wake_up(&k->more);
	wait_event(k->done, READ_ONCE(k->gone));
	kfree_rcu_mightsleep(k);
}

/* ---- RCU: "read without a lock, free only when every reader has left" ----
 * Two groups of readers. A grace period sends newcomers to the other group and waits for the old one to
 * empty, twice. Code that runs with switching off also counts as a reader, that's what the DPC flush is for. */

struct readers { atomic_t in[2]; int now; struct mutex one; };
static struct readers rcu = { .one = __MUTEX_INITIALIZER(rcu.one) }, srcu = { .one = __MUTEX_INITIALIZER(srcu.one) };

static int readers_enter(struct readers *r) { int i = READ_ONCE(r->now); atomic_inc(&r->in[i]); smp_mb(); return i; }
static void readers_leave(struct readers *r, int i) { smp_mb(); atomic_dec(&r->in[i]); }
static BORDER void been_here(void *arg) { }
static void readers_wait(struct readers *r)
{
	int n;
	mutex_lock(&r->one);
	host_dpc_flush();
	/* Linux also counts "switching off" as reading. Once we have run on every processor, all of that is over. */
	if (host_cpu_count() > 1) host_on_each_cpu(been_here, NULL);
	for (n = 0; n < 2; n++) {
		int old = r->now;
		smp_mb();
		WRITE_ONCE(r->now, !old);
		smp_mb();
		while (atomic_read(&r->in[old])) host_msleep(1);
	}
	smp_mb();
	mutex_unlock(&r->one);
}

void __rcu_read_lock(void)
{
	struct task_struct *t = current;
	if (t->rcu_read_lock_nesting++ == 0) t->rcu_read_unlock_special.s = readers_enter(&rcu);
}
void __rcu_read_unlock(void)
{
	struct task_struct *t = current;
	int i = t->rcu_read_unlock_special.s;
	barrier();
	if (--t->rcu_read_lock_nesting == 0) readers_leave(&rcu, i);
}
void synchronize_rcu(void) { readers_wait(&rcu); }

static struct rcu_head *rcu_todo;
static DEFINE_RAW_SPINLOCK(rcu_lock);
static void rcu_work_fn(struct work_struct *w)
{
	struct rcu_head *h, *n;
	raw_spin_lock_irq(&rcu_lock);
	h = rcu_todo;
	rcu_todo = NULL;
	raw_spin_unlock_irq(&rcu_lock);
	if (!h) return;
	synchronize_rcu();
	for (; h; h = n) {
		unsigned long off = (unsigned long)h->func;
		n = h->next;
		if (off < PAGE_SIZE) kvfree((void *)h - off); else h->func(h);
	}
}
static DECLARE_WORK(rcu_work, rcu_work_fn);
void call_rcu(struct rcu_head *h, rcu_callback_t fn)
{
	unsigned long f;
	h->func = fn;
	raw_spin_lock_irqsave(&rcu_lock, f);
	h->next = rcu_todo;
	rcu_todo = h;
	raw_spin_unlock_irqrestore(&rcu_lock, f);
	queue_work(system_unbound_wq, &rcu_work);
}
void rcu_barrier(void) { queue_work(system_unbound_wq, &rcu_work); flush_work(&rcu_work); }
void kvfree_call_rcu(struct kvfree_rcu_head *h, void *p)
{
	if (h) call_rcu(&h->head, (rcu_callback_t)((void *)h - p));
	else { synchronize_rcu(); kvfree(p); }
}

int __srcu_read_lock(struct srcu_struct *s) { return readers_enter(&srcu); }
void __srcu_read_unlock(struct srcu_struct *s, int i) { readers_leave(&srcu, i); }
void synchronize_srcu(struct srcu_struct *s) { readers_wait(&srcu); }

void wait_bit_init(void);
void graft_sched_init(void)
{
	wait_bit_init();
	host_timer_init(&timer_host, timers_run, NULL);
	host_dpc_init(&irq_work_dpc, irq_works_run, NULL);
	host_dpc_init(&tasklet_dpc, tasklets_run, NULL);
	host_timer_init(&tasklet_timer, tasklets_run, NULL);
	graft_jiffies();
	system_wq = system_percpu_wq = system_dfl_wq = system_highpri_wq = system_freezable_wq = system_power_efficient_wq = wq_new("events", 4);
	system_unbound_wq = wq_new("events_unbound", 4);
	system_long_wq = wq_new("events_long", 2);
}
/* After every driver's exit function. Nothing may ask for a thread, a timer or RCU any more. */
void graft_sched_end(void)
{
	struct workqueue_struct *q[] = { system_wq, system_unbound_wq, system_long_wq };
	int i;
	unsigned int n = 0;
	for (i = 0; i < ARRAY_SIZE(q); i++) destroy_workqueue(q[i]);
	/* Linux itself doesn't mind a forgotten queue: its code stays in memory. NT takes ours away, so its thread has to go first */
	while (!list_empty(&queues)) {
		struct workqueue_struct *wq = list_first_entry(&queues, struct workqueue_struct, all);
		printk("graft: the driver forgot its queue %s, closed now\n", wq->name);
		destroy_workqueue(wq);
	}
	if (fine) host_clock_fine(0);
	fine = fine_wanted = false;
	host_timer_cancel(&timer_host);
	host_timer_cancel(&tasklet_timer);
	host_dpc_flush();
	if (!list_empty(&timers) || !list_empty(&hrtimers)) printk("graft: somebody left a timer running\n");
	host_threads_wait();
	for (i = 0; i < ARRAY_SIZE(tasks); i++) {
		struct graft_task *g, *next;
		for (g = tasks[i]; g; g = next) { next = g->next; kfree(g->kt); host_free(g); n++; }
		tasks[i] = NULL;
	}
	printk("graft: %u tasks put away\n", n);
}
void __local_bh_enable_ip(unsigned long ip, unsigned int cnt) { preempt_count_sub(cnt); } /* NT runs its DPCs by itself once it may */
