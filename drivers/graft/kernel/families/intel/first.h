/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Comes before every file of Intel's drivers.
 *
 * A laptop's BIOS leaves a letter for the graphics driver in memory ("OpRegion"): which screens are built in and how to wake them.
 * Linux's reader for it counts as ACPI, and ACPI is NT's here, so CONFIG_ACPI is off. But reading the letter needs no ACPI at all.
 * So the reader is built, and this says to everybody that it is there.
 */
#include <linux/pci.h>
#define CONFIG_ACPI 1
#include "drivers/gpu/drm/i915/display/intel_opregion.h"
#undef CONFIG_ACPI

/* News from ACPI (lid, dock) that the reader would like to hear. NT tells nobody here, so there is none */
struct notifier_block;
struct acpi_bus_event { struct list_head node; char device_class[20]; char bus_id[8]; u32 type; u32 data; };
static inline int register_acpi_notifier(struct notifier_block *n) { return 0; }
static inline int unregister_acpi_notifier(struct notifier_block *n) { return 0; }
/* The chip is never put to sleep here (CONFIG_PM is off). Asked "is it awake, and may I count on that?" Linux then answers "no idea",
 * and xe takes that for a mistake of its own at every step. The true answer is yes. */
#include <linux/pm_runtime.h>
#define pm_runtime_get_if_in_use(dev) ((void)(dev), 1)
#define pm_runtime_get_if_active(dev) ((void)(dev), 1)
