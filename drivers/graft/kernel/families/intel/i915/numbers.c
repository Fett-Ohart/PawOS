// SPDX-License-Identifier: GPL-2.0-only
/*
 * What i915 knows about its chip, for programs such as Overpaw. Linux shows the clock in a folder of its own and the use through perf,
 * neither is here. So \\.\PawCardN\files asks us, see kernel/door.c.
 */
#include "i915_drv.h"
#include "gt/intel_engine.h"
#include "gt/intel_gt.h"
#include "gt/intel_rps.h"

int graft_processor_heat(void);

/* How much of the time since the last question the busiest engine worked. Asked too soon, the last answer counts */
static int busy(struct drm_i915_private *i915)
{
	static DEFINE_MUTEX(lock);
	static ktime_t was[I915_NUM_ENGINES], asked[I915_NUM_ENGINES];
	static unsigned long next;
	static int last;
	struct intel_engine_cs *e;
	enum intel_engine_id id;
	int most = -1;

	mutex_lock(&lock);
	if (next && time_before(jiffies, next)) goto out;
	for_each_engine(e, to_gt(i915), id) {
		ktime_t now, worked = intel_engine_get_busy_time(e, &now);
		if (asked[id] && ktime_after(now, asked[id]))
			most = max(most, clamp((int)div64_s64(100 * ktime_to_ns(ktime_sub(worked, was[id])), ktime_to_ns(ktime_sub(now, asked[id]))), 0, 100));
		was[id] = worked;
		asked[id] = now;
	}
	next = (jiffies + HZ / 5) | 1;
	last = max(most, 0);
out:
	most = last;
	mutex_unlock(&lock);
	return most;
}
ssize_t graft_card_extra(struct drm_device *drm, const char *name, char *buf, const char *text)
{
	struct drm_i915_private *i915 = to_i915(drm);
	int t;

	if (text) return -ENOENT;
	if (!strcmp(name, "gpu_busy_percent")) return scnprintf(buf, PAGE_SIZE, "%d\n", busy(i915));
	if (!strcmp(name, "hwmon/freq1_input")) return scnprintf(buf, PAGE_SIZE, "%llu\n", intel_rps_read_actual_frequency(&to_gt(i915)->rps) * 1000000ULL);
	if (!strcmp(name, "hwmon/temp1_input") && !IS_DGFX(i915) && (t = graft_processor_heat()) >= 0) return scnprintf(buf, PAGE_SIZE, "%d\n", t * 1000);
	return -ENOENT;
}
