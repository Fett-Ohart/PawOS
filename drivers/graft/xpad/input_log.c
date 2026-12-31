// SPDX-License-Identifier: GPL-2.0-only
/* For the test only: instead of Linux's input system, one line in the log for each button or stick that moved */
#include <linux/input.h>
#include <linux/slab.h>

struct input_dev *input_allocate_device(void)
{
	struct input_dev *d = kzalloc(sizeof(*d), GFP_KERNEL);
	if (d) device_initialize(&d->dev);
	return d;
}
void input_free_device(struct input_dev *d) { kfree(d); }
void input_set_capability(struct input_dev *d, unsigned int type, unsigned int code) { }
void input_set_abs_params(struct input_dev *d, unsigned int axis, int min, int max, int fuzz, int flat) { }
bool input_device_enabled(struct input_dev *d) { return true; }
int input_register_device(struct input_dev *d)
{
	printk("xpad test: HERE '%s'\n", d->name);
	d->users = 1;
	return d->open ? d->open(d) : 0;
}
void input_unregister_device(struct input_dev *d)
{
	printk("xpad test: GONE '%s'\n", d->name);
	if (d->close) d->close(d);
	kfree(d);
}
static int seen[2][ABS_CNT + 0x300];
static int (*rumble)(struct input_dev *, void *, struct ff_effect *);
int input_ff_create_memless(struct input_dev *d, void *data, int (*play)(struct input_dev *, void *, struct ff_effect *)) { rumble = play; return 0; }
void input_ff_destroy(struct input_dev *d) { }
void input_event(struct input_dev *d, unsigned int type, unsigned int code, int value)
{
	int *last;
	if ((type != EV_KEY && type != EV_ABS) || code >= 0x300) return;
	last = &seen[type == EV_ABS][code];
	if (*last == value) return;
	*last = value;
	printk("xpad test: %s %x = %d\n", type == EV_KEY ? "button" : "stick", code, value);
	if (type == EV_KEY && code == BTN_A && rumble) {
		struct ff_effect e = { .type = FF_RUMBLE, .u.rumble = { value ? 0xFFFF : 0, value ? 0x4000 : 0 } };
		printk("xpad test: rumble %s: %d\n", value ? "on" : "off", rumble(d, NULL, &e));
	}
}
