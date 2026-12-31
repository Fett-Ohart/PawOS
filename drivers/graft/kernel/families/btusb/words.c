// SPDX-License-Identifier: GPL-2.0-only
/* What Linux's drivers for Bluetooth adapters ask for on top of ../bt and ../usb */
#include <linux/err.h>
#include <linux/regmap.h>

void graft_missing(const char *word);

/* Only Intel's own debugging tools look at the chip's registers this way, btusb never does */
struct regmap *__regmap_init(struct device *d, const struct regmap_bus *b, void *c, const struct regmap_config *g, struct lock_class_key *k, const char *n)
{
	graft_missing("__regmap_init");
	return ERR_PTR(-ENODEV);
}
