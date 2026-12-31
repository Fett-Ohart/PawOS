/* SPDX-License-Identifier: GPL-2.0-only */
/* A port wants a handle on its "state" file, to wake whoever reads it, and the hub gives up without one. Nobody reads it here */
#ifndef GRAFT_USB_KERNFS_H
#define GRAFT_USB_KERNFS_H
#include_next <linux/kernfs.h>
extern struct kernfs_node graft_nobody_reads;
#define kernfs_find_and_get(parent, name) (&graft_nobody_reads)
#endif
