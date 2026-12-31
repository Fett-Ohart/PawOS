// SPDX-License-Identifier: GPL-2.0-only
/*
 * Buses that Linux code brings along itself, such as virtio: a driver for the card (virtio_pci) finds a device
 * on it (virtio0), and a second driver (virtio-gpu) takes that. Here the two are brought together.
 * PCI itself isn't one of them, NT finds those cards (device.c).
 */
#include <linux/device.h>
#include <linux/device/bus.h>
#include <linux/property.h>
#include <linux/kobject.h>
#include <linux/pci.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

int devres_release_all(struct device *dev);

struct bus { struct list_head link, devices, drivers; const struct bus_type *type; };
struct on_bus { struct list_head link; void *who; };
static LIST_HEAD(buses);
static DEFINE_MUTEX(bus_lock); /* held while a driver starts or leaves, and those only touch other buses' devices, never this list */

static struct bus *bus_of(const struct bus_type *t)
{
	struct bus *b;
	if (t) list_for_each_entry(b, &buses, link) if (b->type == t) return b;
	return NULL;
}
static int note(struct list_head *l, void *who)
{
	struct on_bus *o = kzalloc(sizeof(*o), GFP_KERNEL);
	if (!o) return -ENOMEM;
	o->who = who;
	list_add_tail(&o->link, l);
	return 0;
}
static void unnote(struct list_head *l, void *who)
{
	struct on_bus *o, *n;
	list_for_each_entry_safe(o, n, l, link) if (o->who == who) { list_del(&o->link); kfree(o); }
}
static void meet(const struct bus_type *t, struct device *d, struct device_driver *drv)
{
	int err;
	if (d->driver || (t->match && !t->match(d, drv))) return;
	d->driver = drv;
	err = t->probe ? t->probe(d) : drv->probe ? drv->probe(d) : 0;
	if (!err) return;
	dev_err(d, "the driver doesn't take it: %d\n", err);
	devres_release_all(d);
	d->driver = NULL;
}
static void part(const struct bus_type *t, struct device *d)
{
	if (!d->driver) return;
	if (t->remove) t->remove(d); else if (d->driver->remove) d->driver->remove(d);
	devres_release_all(d);
	d->driver = NULL;
}

int bus_register(const struct bus_type *t)
{
	struct bus *b = kzalloc(sizeof(*b), GFP_KERNEL);
	if (!b) return -ENOMEM;
	b->type = t;
	INIT_LIST_HEAD(&b->devices);
	INIT_LIST_HEAD(&b->drivers);
	mutex_lock(&bus_lock);
	list_add_tail(&b->link, &buses);
	mutex_unlock(&bus_lock);
	return 0;
}
void bus_unregister(const struct bus_type *t)
{
	struct bus *b;
	mutex_lock(&bus_lock);
	b = bus_of(t);
	if (b) list_del(&b->link);
	mutex_unlock(&bus_lock);
	kfree(b);
}
int driver_register(struct device_driver *drv)
{
	struct bus *b;
	struct on_bus *o;
	int err = -EINVAL;
	mutex_lock(&bus_lock);
	b = bus_of(drv->bus);
	if (b) err = note(&b->drivers, drv);
	if (!err) list_for_each_entry(o, &b->devices, link) meet(b->type, o->who, drv);
	mutex_unlock(&bus_lock);
	return err;
}
void driver_unregister(struct device_driver *drv)
{
	struct bus *b;
	struct on_bus *o;
	mutex_lock(&bus_lock);
	b = bus_of(drv->bus);
	if (b) {
		list_for_each_entry(o, &b->devices, link) if (((struct device *)o->who)->driver == drv) part(b->type, o->who);
		unnote(&b->drivers, drv);
	}
	mutex_unlock(&bus_lock);
}
/* device_add and device_del (device.c) come here with every device, most are on no bus of this kind */
int graft_bus_add(struct device *d)
{
	struct bus *b;
	struct on_bus *o;
	int err = 0;
	if (!bus_of(d->bus)) return 0; /* without the lock: we may be inside a driver that is just starting */
	mutex_lock(&bus_lock);
	b = bus_of(d->bus);
	if (b) {
		err = note(&b->devices, d);
		if (!err) list_for_each_entry(o, &b->drivers, link) meet(b->type, d, o->who);
	}
	mutex_unlock(&bus_lock);
	return err;
}
void graft_bus_del(struct device *d)
{
	struct bus *b;
	if (!bus_of(d->bus)) return;
	mutex_lock(&bus_lock);
	b = bus_of(d->bus);
	if (b) { part(b->type, d); unnote(&b->devices, d); }
	mutex_unlock(&bus_lock);
}
int add_uevent_var(struct kobj_uevent_env *env, const char *fmt, ...) { return 0; } /* nobody listens */

/* ---- Looking for a device, and drivers that code picks by hand (network cards do that with their cable chips) ---- */

struct device *bus_find_device(const struct bus_type *t, struct device *from, const void *what, device_match_t match)
{
	struct bus *b = bus_of(t); /* without the lock: a driver that is just starting may ask */
	struct on_bus *o;
	bool on = !from;
	if (!b) return NULL;
	list_for_each_entry(o, &b->devices, link) {
		if (on && match(o->who, what)) return get_device(o->who);
		if (o->who == from) on = true;
	}
	return NULL;
}
int device_match_name(struct device *d, const void *name) { return sysfs_streq(dev_name(d), name); }
int device_match_fwnode(struct device *d, const void *f) { return f && dev_fwnode(d) == f; }
int device_match_any(struct device *d, const void *x) { return 1; }
void device_set_node(struct device *d, struct fwnode_handle *f) { d->fwnode = f; }
int device_bind_driver(struct device *d) { return 0; } /* the caller has set d->driver already */
void graft_pci_let_go(struct pci_dev *p); /* device.c */
void device_release_driver(struct device *d) { if (d->bus == &pci_bus_type) graft_pci_let_go(to_pci_dev(d)); else if (d->bus) part(d->bus, d); }

/* Classes only sort devices in Linux's /sys, which we don't have */
int class_register(const struct class *c) { return 0; }
void class_unregister(const struct class *c) { }
struct device *class_find_device(const struct class *c, const struct device *from, const void *what, device_match_t match) { return NULL; }
