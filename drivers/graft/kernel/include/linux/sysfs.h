/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Linux's own sysfs.h, except that the small text files get their text. Without Linux's folder of them (CONFIG_SYSFS is off)
 * sysfs_emit writes nothing, but ours are read, by door.c.
 */
#ifndef GRAFT_LINUX_SYSFS_H
#define GRAFT_LINUX_SYSFS_H
#include_next <linux/sysfs.h>
#ifndef CONFIG_SYSFS
#define sysfs_emit graft_sysfs_emit
#define sysfs_emit_at graft_sysfs_emit_at
__printf(2, 3) int sysfs_emit(char *buf, const char *fmt, ...);
__printf(3, 4) int sysfs_emit_at(char *buf, int at, const char *fmt, ...);
#endif
#endif
