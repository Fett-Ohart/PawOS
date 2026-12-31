// SPDX-License-Identifier: GPL-2.0-only
/* Small Linux words that Bluetooth needs on top of kernel/ */
#include <linux/device.h>
#include <linux/device/class.h>
#include <linux/property.h>
#include <linux/srcu.h>
#include <linux/workqueue.h>
#include <linux/utsname.h>
#include <linux/random.h>
#include <linux/spinlock.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/wait_bit.h>

int class_register(const struct class *c) { return 0; }
void class_unregister(const struct class *c) { }
struct device *device_find_child(struct device *p, const void *data, device_match_t fn) { return NULL; } /* only serial ports over Bluetooth, NT makes its own */
int device_move(struct device *d, struct device *to, enum dpm_order o) { return 0; }
int fwnode_property_read_u8_array(const struct fwnode_handle *f, const char *n, u8 *v, size_t c) { return -EINVAL; }

int init_srcu_struct_generic(struct srcu_struct *s) { return 0; } /* all share one waiting room, see sched.c */
void cleanup_srcu_struct(struct srcu_struct *s) { }

void _raw_write_lock_bh(rwlock_t *l) { _raw_write_lock(l); }
void _raw_write_unlock_bh(rwlock_t *l) { _raw_write_unlock(l); }

struct uts_namespace init_uts_ns = { .name = { .sysname = "PawOS", .release = "7.4", .machine = "x86_64" } };

void set_user_nice(struct task_struct *t, long nice) { }
int send_sig(int sig, struct task_struct *t, int priv) { return 0; }
int wait_for_random_bytes(void) { return 0; } /* ours are good from the start */
u8 get_random_u8(void) { return get_random_u32(); }

/* Waiting for one bit: Linux's own kernel/sched/wait_bit.c wants a clock variable that ticks by itself */
static DECLARE_WAIT_QUEUE_HEAD(bits);
void wake_up_bit(unsigned long *word, int bit) { smp_mb(); wake_up_all(&bits); }
int bit_wait(struct wait_bit_key *k, int mode) { return 0; }
int out_of_line_wait_on_bit(unsigned long *word, int bit, wait_bit_action_f *fn, unsigned int mode)
{
	if (mode == TASK_UNINTERRUPTIBLE) { wait_event(bits, !test_bit_acquire(bit, word)); return 0; }
	return wait_event_interruptible(bits, !test_bit_acquire(bit, word)) ? -EINTR : 0;
}

/* Work that must not start any more. sched.c counts that in the same bits */
#define OFF_ONE (1L << WORK_STRUCT_COLOR_SHIFT)
bool disable_work_sync(struct work_struct *w) { bool was = cancel_work_sync(w); atomic_long_add(OFF_ONE, &w->data); return cancel_work_sync(w) | was; }
bool disable_delayed_work(struct delayed_work *d) { atomic_long_add(OFF_ONE, &d->work.data); return cancel_delayed_work(d); }
