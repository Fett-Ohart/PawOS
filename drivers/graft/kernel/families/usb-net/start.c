// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     A network card that sits on USB: families/usb finds the driver, families/net is the way to NT (ndis/ndis_glue.c)
 */
#include <linux/module.h>
#include <linux/errno.h>
#include <graft/host.h>
#include <graft/host_usb.h>
#include <graft/netcard.h>

struct about { void *gadget; int speed; };

static int begin(void *arg, void *host, void **dev)
{
	struct about *a = arg;
	int err = kpi_usb_probe(a->gadget, a->speed, dev);
	if (err || kpi_usb_driven(*dev)) return err;
	printk("graft: no driver for this USB gadget\n");
	kpi_usb_remove(*dev);
	return -ENODEV;
}
static bool alive(void *dev) { return kpi_usb_driven(dev); }
static void end(void *dev) { kpi_usb_remove(dev); }
static const struct graft_net_bus usb_cards = { begin, alive, end };

BORDER void *kpi_net_probe_usb(void *gadget, int speed, void *host)
{
	struct about a = { gadget, speed };
	return graft_net_start(&usb_cards, &a, host);
}
BORDER void kpi_net_unplugged(void *kpi) { kpi_usb_gone(graft_net_dev(kpi)); }
