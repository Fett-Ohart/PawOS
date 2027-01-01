// SPDX-License-Identifier: GPL-2.0-only
/*
 * What xe knows about its chip, for programs such as Overpaw. Linux shows the clock in a folder of its own, which isn't here.
 * So \\.\PawCardN\files asks us, see kernel/door.c.
 */
#include "xe_device.h"
#include "xe_gt.h"
#include "xe_guc_pc.h"
#include "xe_pm.h"

int graft_processor_heat(void);
ssize_t graft_card_extra(struct drm_device *drm, const char *name, char *buf, const char *text)
{
	struct xe_device *xe = to_xe_device(drm);
	u32 mhz = 0;
	int t;

	if (text) return -ENOENT;
	if (!strcmp(name, "hwmon/freq1_input")) {
		if (xe_pm_runtime_get_if_active(xe)) { /* asleep: 0 */
			mhz = xe_guc_pc_get_act_freq(&xe_root_mmio_gt(xe)->uc.guc.pc);
			xe_pm_runtime_put(xe);
		}
		return scnprintf(buf, PAGE_SIZE, "%llu\n", mhz * 1000000ULL);
	}
	if (!strcmp(name, "hwmon/temp1_input") && !IS_DGFX(xe) && (t = graft_processor_heat()) >= 0) return scnprintf(buf, PAGE_SIZE, "%d\n", t * 1000);
	return -ENOENT;
}
