/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Linux's own init.h, with one word changed.
 *
 * Built into Linux, a driver never leaves, so Linux lets the compiler throw
 * its exit functions away. Ours do leave: without this, nothing a driver
 * does in module_exit() would ever happen.
 */
#ifndef GRAFT_LINUX_INIT_H
#define GRAFT_LINUX_INIT_H
#include_next <linux/init.h>
#undef __exit_call
#define __exit_call __used __section(".exitcall.exit")
#endif
