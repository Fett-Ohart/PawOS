/* Linux's own wait queues and completions. Upstream these three files are pieces of one big file, so they
 * expect their headers from outside. What they need from the scheduler is in sched_nt.c. */
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/sched/debug.h>
#include <linux/wait.h>
#include <linux/wait_bit.h>
#include <linux/swait.h>
#include <linux/completion.h>
#include <linux/export.h>
#include <linux/hash.h>
#include <linux/kthread.h>
#include <linux/poll.h>
int try_to_wake_up(struct task_struct *t, unsigned int state, int flags);
#define WF_SYNC 0x10
#define WF_CURRENT_CPU 0x40
#include "kernel/sched/wait.c"
#include "kernel/sched/swait.c"
#include "kernel/sched/completion.c"
/* wait_bit.c as a whole needs a clock variable that ticks by itself. Nobody uses its other functions so far. */
struct wait_bit_key *__var_wake_key(struct wait_queue_entry *e, void *arg)
{
	struct wait_bit_key *key = arg, *mine = &container_of(e, struct wait_bit_queue_entry, wq_entry)->key;
	return mine->flags != key->flags || mine->bit_nr != key->bit_nr ? NULL : key;
}
