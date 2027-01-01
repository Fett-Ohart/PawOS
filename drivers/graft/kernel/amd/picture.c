// SPDX-License-Identifier: GPL-2.0-only
/*
 * Where NT may draw when amdgpu shows a picture. NT keeps the address for good, but Linux may move a picture that no screen shows
 * at the moment. So it is held in its place from the start until the driver leaves.
 */
#include <linux/iosys-map.h>
#include <drm/drm_client.h>
#include <drm/drm_framebuffer.h>
#include "amdgpu.h"
#include "amdgpu_display.h"
#include "amdgpu_object.h"

int graft_picture_map(struct drm_client_buffer *b, struct iosys_map *map)
{
	struct amdgpu_bo *bo = gem_to_amdgpu_bo(b->fb->obj[0]);
	struct amdgpu_device *adev = amdgpu_ttm_adev(bo->tbo.bdev);
	void *v;
	int err = amdgpu_bo_reserve(bo, false);

	if (err) return err;
	err = amdgpu_bo_pin(bo, amdgpu_display_supported_domains(adev, bo->flags));
	if (!err) {
		err = amdgpu_bo_kmap(bo, &v);
		if (err) amdgpu_bo_unpin(bo);
	}
	amdgpu_bo_unreserve(bo);
	if (err) return err;
	if (bo->kmap.bo_kmap_type & TTM_BO_MAP_IOMEM_MASK) iosys_map_set_vaddr_iomem(map, (void __iomem __force *)v);
	else iosys_map_set_vaddr(map, v);
	return 0;
}
int graft_picture_hold(struct drm_client_buffer *b, struct iosys_map *map) { return graft_picture_map(b, map); }
void graft_picture_unmap(struct drm_client_buffer *b, struct iosys_map *map)
{
	struct amdgpu_bo *bo = gem_to_amdgpu_bo(b->fb->obj[0]);

	if (amdgpu_bo_reserve(bo, true)) return;
	amdgpu_bo_kunmap(bo);
	amdgpu_bo_unpin(bo);
	amdgpu_bo_unreserve(bo);
}
/* The chip reads lines that start every 256 bytes */
u32 graft_picture_pitch(u32 width) { return ALIGN(width, 64) * 4; }
