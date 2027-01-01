// SPDX-License-Identifier: GPL-2.0-only
/*
 * The restart timer. A chip on the mainboard counts down by itself and restarts the PC when it reaches zero, however
 * frozen the PC is. Linux has the drivers for the chips; what stands here is Linux's "watchdog core", made for one
 * purpose: starting this driver starts the countdown, stopping it stops the countdown. Nobody ever resets it on the way.
 */
#include <linux/device.h>
#include <linux/module.h>
#include <linux/watchdog.h>

static unsigned int seconds = 90; /* the option graft.seconds */
__module_param_call("graft.", seconds, &param_ops_uint, &seconds, 0, -1, 0);

int watchdog_init_timeout(struct watchdog_device *w, unsigned int wanted, const struct device *d) { w->timeout = seconds; return 0; }

int watchdog_register_device(struct watchdog_device *w)
{
	int err = 0;
	if (w->ops->set_timeout) err = w->ops->set_timeout(w, seconds); else w->timeout = seconds;
	if (!err) err = w->ops->start(w);
	if (err) { pr_err("graft: %s: the restart timer doesn't start: %d\n", w->info->identity, err); return err; }
	set_bit(WDOG_ACTIVE, &w->status);
	pr_info("graft: %s: this PC RESTARTS BY ITSELF in %u seconds, unless this driver is stopped before%s\n", w->info->identity, w->timeout,
		w->bootstatus & WDIOF_CARDRESET ? " (the last restart was this timer's work)" : "");
	return 0;
}
void watchdog_unregister_device(struct watchdog_device *w)
{
	if (!test_and_clear_bit(WDOG_ACTIVE, &w->status)) return;
	if (w->ops->stop(w)) pr_err("graft: %s: the restart timer can't be stopped\n", w->info->identity);
	else pr_info("graft: %s: restart timer stopped\n", w->info->identity);
}

static void gone(void *w) { watchdog_unregister_device(w); }
int devm_watchdog_register_device(struct device *d, struct watchdog_device *w)
{
	int err = watchdog_register_device(w);
	return err ? err : devm_add_action_or_reset(d, gone, w);
}
