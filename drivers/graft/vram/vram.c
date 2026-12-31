// SPDX-License-Identifier: GPL-2.0-only
/*
 * Our own test driver, for QEMU's plainest card (-device secondary-vga). It draws nothing. Every picture a program asks for
 * lies in the card's own memory, handed out by Linux's memory manager (TTM), which moves older ones out to the PC's memory when it is
 * full. AMD's and NVIDIA's drivers work that way, and no other driver we can try in QEMU shows such memory to programs.
 */
#include <linux/module.h>
#include <linux/pci.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_gem_ttm_helper.h>
#include <drm/drm_gem_vram_helper.h>
#include <drm/drm_mode_config.h>

static atomic_t in_card, in_pc;

/* Linux's helper leaves new pictures in the PC's memory until the screen shows them. We want them in the card at once */
static int vram_create(struct drm_file *file, struct drm_device *d, struct drm_mode_create_dumb *args)
{
	static const struct ttm_place places[] = { { .mem_type = TTM_PL_VRAM, .flags = TTM_PL_FLAG_DESIRED }, { .mem_type = TTM_PL_SYSTEM, .flags = TTM_PL_FLAG_FALLBACK } };
	struct ttm_placement want = { .num_placement = ARRAY_SIZE(places), .placement = places };
	struct ttm_operation_ctx ctx = { };
	struct ttm_buffer_object *bo;
	struct drm_gem_object *o;
	int err = drm_gem_vram_driver_dumb_create(file, d, args);
	if (err) return err;
	o = drm_gem_object_lookup(file, args->handle);
	if (!o) return -ENOENT;
	bo = &drm_gem_vram_of_gem(o)->bo;
	err = ttm_bo_reserve(bo, true, false, NULL);
	if (!err) {
		err = ttm_bo_validate(bo, &want, &ctx);
		atomic_inc(bo->resource->mem_type == TTM_PL_VRAM ? &in_card : &in_pc);
		ttm_bo_unreserve(bo);
	}
	drm_gem_object_put(o);
	return err;
}

DEFINE_DRM_GEM_FOPS(vram_fops);
static const struct drm_driver vram_driver = {
	.driver_features = DRIVER_GEM | DRIVER_MODESET, .fops = &vram_fops, .name = "lxvram", .desc = "Test: the card's own memory", .major = 1,
	.dumb_create = vram_create, .dumb_map_offset = drm_gem_ttm_dumb_map_offset,
};
static int vram_probe(struct pci_dev *pci, const struct pci_device_id *id)
{
	struct drm_device *d;
	int err = pcim_enable_device(pci);
	if (err) return err;
	d = drm_dev_alloc(&vram_driver, &pci->dev);
	if (IS_ERR(d)) return PTR_ERR(d);
	pci_set_drvdata(pci, d);
	err = drmm_mode_config_init(d);
	if (!err) err = drmm_vram_helper_init(d, pci_resource_start(pci, 0), pci_resource_len(pci, 0));
	if (!err) err = drm_dev_register(d, 0);
	if (err) drm_dev_put(d);
	return err;
}
static void vram_remove(struct pci_dev *pci) { struct drm_device *d = pci_get_drvdata(pci); dev_info(&pci->dev, "%d pictures were made in the card, %d in the PC\n", atomic_read(&in_card), atomic_read(&in_pc)); drm_dev_unplug(d); drm_dev_put(d); }
static const struct pci_device_id vram_ids[] = { { PCI_DEVICE(0x1234, 0x1111), .class = PCI_CLASS_DISPLAY_OTHER << 8, .class_mask = 0xffff00 }, { } };
static struct pci_driver vram_pci = { .name = "lxvram", .id_table = vram_ids, .probe = vram_probe, .remove = vram_remove };
module_pci_driver(vram_pci);
MODULE_LICENSE("GPL");
