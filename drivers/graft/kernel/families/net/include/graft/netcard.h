/* SPDX-License-Identifier: GPL-2.0-only */
/* How netdev.c starts the driver of a network card, whatever it is plugged into. PCI: netdev.c itself, USB: families/usb-net */
#pragma once
#include <linux/types.h>
struct graft_net_bus {
	int  (*begin)(void *about, void *host, void **dev); /* finds the driver and starts it */
	bool (*alive)(void *dev);                          /* still has a driver? It may be loading its firmware */
	void (*end)(void *dev);
};
void *graft_net_start(const struct graft_net_bus *bus, void *about, void *host); /* what the NT side then calls "kpi". NULL: no */
void *graft_net_dev(void *kpi);                                                   /* what begin() filled in */
