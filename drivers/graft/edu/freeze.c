// SPDX-License-Identifier: GPL-2.0-only
/* Freezes the PC on purpose: every processor stops listening. For trying the log and the restart timer in a virtual machine. */
#include <linux/module.h>
#include <graft/host.h>
#include <linux/spinlock.h>
#include <linux/delay.h>

static DEFINE_SPINLOCK(lock);
static BORDER void still(void *p) { asm volatile("cli"); for (;;) cpu_relax(); }
static int __init freeze_init(void)
{
	unsigned long f;
	pr_info("freeze: 1, an ordinary line\n");
	spin_lock_irqsave(&lock, f);
	pr_info("freeze: 2, a line from where writing to a disk isn't possible\n");
	spin_unlock_irqrestore(&lock, f);
	msleep(500);
	spin_lock_irqsave(&lock, f);
	pr_info("freeze: 3, half a second later, also from there\n");
	spin_unlock_irqrestore(&lock, f);
	pr_info("freeze: 4, the last line. Now this PC stands still.\n");
	host_on_each_cpu(still, NULL);
	return 0;
}
module_init(freeze_init);
