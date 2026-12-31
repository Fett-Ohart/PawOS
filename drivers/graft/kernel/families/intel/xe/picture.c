// SPDX-License-Identifier: GPL-2.0-only
/*
 * Where NT may draw when xe shows a picture. xe offers its memory to other drivers of Linux only, not to text consoles,
 * so this asks TTM, the keeper of graphics memory below it, which also knows that the picture must be written past the processor's cache.
 */
#include <linux/iosys-map.h>
#include <drm/drm_client.h>
#include <drm/drm_framebuffer.h>
#include <drm/ttm/ttm_bo.h>
#include "xe_bo.h"

int graft_picture_map(struct drm_client_buffer *b, struct iosys_map *map)
{
	struct ttm_buffer_object *bo = &gem_to_xe_bo(b->fb->obj[0])->ttm;
	int err = ttm_bo_reserve(bo, false, false, NULL);

	if (err) return err;
	/* On a card with memory of its own the picture must be in one piece, or NT would draw into somebody else's */
	if (!bo->resource || (mem_type_is_vram(bo->resource->mem_type) && !(bo->resource->placement & TTM_PL_FLAG_CONTIGUOUS))) err = -EOPNOTSUPP;
	else err = ttm_bo_vmap(bo, map);
	if (!err) ttm_bo_pin(bo); /* NT draws whenever it likes, so it must not move */
	ttm_bo_unreserve(bo);
	return err;
}
void graft_picture_unmap(struct drm_client_buffer *b, struct iosys_map *map)
{
	struct ttm_buffer_object *bo = &gem_to_xe_bo(b->fb->obj[0])->ttm;

	ttm_bo_reserve(bo, false, false, NULL);
	ttm_bo_unpin(bo);
	ttm_bo_vunmap(bo, map);
	ttm_bo_unreserve(bo);
}
