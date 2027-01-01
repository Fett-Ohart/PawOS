// SPDX-License-Identifier: GPL-2.0-only
/*
 * Where NT may draw when Nouveau shows a picture. Like ../amd/picture.c: NT keeps the address for good, but Linux may move a
 * picture that no screen shows at the moment, so it is held in the card's memory until the driver leaves.
 */
#include <linux/iosys-map.h>
#include <drm/drm_client.h>
#include <drm/drm_framebuffer.h>
#include "nouveau_drv.h"
#include "nouveau_bo.h"
#include "nouveau_gem.h"

int graft_picture_map(struct drm_client_buffer *b, struct iosys_map *map)
{
	struct nouveau_bo *bo = nouveau_gem_object(b->fb->obj[0]);
	bool card = false;
	void *v;
	int err = nouveau_bo_pin(bo, NOUVEAU_GEM_DOMAIN_VRAM, true);

	if (err) return err;
	err = nouveau_bo_map(bo);
	if (err) { nouveau_bo_unpin(bo); return err; }
	v = ttm_kmap_obj_virtual(&bo->kmap, &card);
	if (card) iosys_map_set_vaddr_iomem(map, (void __iomem __force *)v);
	else iosys_map_set_vaddr(map, v);
	return 0;
}
int graft_picture_hold(struct drm_client_buffer *b, struct iosys_map *map) { return graft_picture_map(b, map); }
void graft_picture_unmap(struct drm_client_buffer *b, struct iosys_map *map)
{
	struct nouveau_bo *bo = nouveau_gem_object(b->fb->obj[0]);

	nouveau_bo_unmap(bo);
	nouveau_bo_unpin(bo);
}
/* The card reads lines that start every 256 bytes */
u32 graft_picture_pitch(u32 width) { return ALIGN(width, 64) * 4; }
struct drm_device *graft_drm_of(void *kept) { return ((struct nouveau_drm *)kept)->dev; }
