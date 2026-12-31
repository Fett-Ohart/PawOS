// SPDX-License-Identifier: GPL-2.0-only
/*
 * Where NT may draw when i915 shows a picture. The chip's screen side doesn't look into the processor's cache, so the picture
 * must be written past it. Linux's text console gets that from i915 too, the general way for everybody doesn't promise it.
 */
#include <linux/iosys-map.h>
#include <drm/drm_client.h>
#include <drm/drm_framebuffer.h>
#include "i915_drv.h"
#include "gem/i915_gem_object.h"

int graft_picture_map(struct drm_client_buffer *b, struct iosys_map *map)
{
	void *v = i915_gem_object_pin_map_unlocked(to_intel_bo(b->fb->obj[0]), I915_MAP_WC);
	if (IS_ERR(v)) return PTR_ERR(v);
	iosys_map_set_vaddr(map, v);
	return 0;
}
void graft_picture_unmap(struct drm_client_buffer *b, struct iosys_map *map) { i915_gem_object_unpin_map(to_intel_bo(b->fb->obj[0])); }
