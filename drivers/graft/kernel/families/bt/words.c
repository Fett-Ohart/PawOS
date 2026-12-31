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

struct device *device_find_child(struct device *p, const void *data, device_match_t fn) { return NULL; } /* only serial ports over Bluetooth, NT makes its own */
int device_move(struct device *d, struct device *to, enum dpm_order o) { return 0; }

int init_srcu_struct_generic(struct srcu_struct *s) { return 0; } /* all share one waiting room, see sched.c */
void cleanup_srcu_struct(struct srcu_struct *s) { }

void _raw_write_lock_bh(rwlock_t *l) { _raw_write_lock(l); }
void _raw_write_unlock_bh(rwlock_t *l) { _raw_write_unlock(l); }

struct uts_namespace init_uts_ns = { .name = { .sysname = "PawOS", .release = "7.4", .machine = "x86_64" } };

void set_user_nice(struct task_struct *t, long nice) { }
int send_sig(int sig, struct task_struct *t, int priv) { return 0; }
int wait_for_random_bytes(void) { return 0; } /* ours are good from the start */

/* Work that must not start any more. sched.c counts that in the same bits */
#define OFF_ONE (1L << WORK_STRUCT_COLOR_SHIFT)
bool disable_delayed_work(struct delayed_work *d) { atomic_long_add(OFF_ONE, &d->work.data); return cancel_delayed_work(d); }
