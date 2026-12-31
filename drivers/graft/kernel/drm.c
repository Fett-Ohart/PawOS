// SPDX-License-Identifier: GPL-2.0-only
/*
 * What PawOS wants from a Linux graphics driver: "which sizes can you do?" and "show this one".
 * Uses Linux's own client interface, the same one its text console uses.
 */
#include <linux/pci.h>
#include <drm/drm_client.h>
#include <drm/drm_connector.h>
#include <drm/drm_crtc.h>
#include <drm/drm_device.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem.h>
#include <drm/drm_modeset_helper_vtables.h>
#include <drm/drm_panic.h>
#include <drm/drm_modes.h>
#include <drm/drm_print.h>
#include <graft/host.h>
#include "drivers/gpu/drm/drm_crtc_internal.h"
#include "drivers/gpu/drm/drm_internal.h"

struct pci_dev *graft_pci_probe(const struct kpi_pci_info *in, void **early);

extern struct mutex graft_master_lock; /* kernel/door.c */
static int show(struct drm_client_dev *c)
{
	int err;
	mutex_lock(&graft_master_lock);
	err = drm_client_modeset_commit(c);
	mutex_unlock(&graft_master_lock);
	return err;
}

struct card { struct pci_dev *pci; struct drm_device *drm; struct drm_client_dev client; struct drm_client_buffer *mem; struct drm_framebuffer *fb; u32 fb_id; size_t size; };
static const struct drm_client_funcs client_funcs = { };

BORDER void *kpi_drm_probe(const struct kpi_pci_info *info, void *host)
{
	struct card *c = kzalloc(sizeof(*c), GFP_KERNEL);
	int err;

	if (!c) return NULL;
	c->pci = graft_pci_probe(info, NULL);
	if (IS_ERR(c->pci)) {
		printk("graft: no Linux driver took the card %04x:%04x (%ld)\n", info->vendor, info->device, PTR_ERR(c->pci));
		goto out;
	}
	c->drm = pci_get_drvdata(c->pci);
	err = drm_client_init(c->drm, &c->client, "pawos", &client_funcs);
	if (err) { printk("graft: drm_client_init says %d\n", err); goto out; }
	drm_client_register(&c->client);
	err = drm_client_modeset_probe(&c->client, 0, 0);
	if (err || !c->client.modesets[0].num_connectors) { printk("graft: no screen found (%d)\n", err); goto out; }
	printk("graft: %s runs, screen %s\n", c->drm->driver->desc, c->client.modesets[0].connectors[0]->name);
	return c;
out:
	kfree(c);
	return NULL;
}

BORDER int kpi_drm_modes(void *kpi, struct kpi_mode *list, int max)
{
	struct card *c = kpi;
	struct drm_connector *con = c->client.modesets[0].connectors[0];
	struct drm_display_mode *m;
	int n = 0;

	mutex_lock(&c->drm->mode_config.mutex);
	list_for_each_entry(m, &con->modes, head)
		if (n < max) list[n++] = (struct kpi_mode){ m->hdisplay, m->vdisplay, drm_mode_vrefresh(m) };
	mutex_unlock(&c->drm->mode_config.mutex);
	return n;
}

/*
 * NT draws straight into the memory that the card shows. Every driver can say where that is, because
 * Linux needs it to write a last message when it crashes ("panic screen"). Tiled memory won't do.
 */
static int find_picture(struct card *c, struct drm_plane *plane, u32 width, u32 height, struct kpi_screen *out)
{
	const struct drm_plane_helper_funcs *f = plane->helper_private;
	struct drm_scanout_buffer sb = { };
	int err = f && f->get_scanout_buffer ? f->get_scanout_buffer(plane, &sb) : -EOPNOTSUPP;

	if (!err && (sb.set_pixel || sb.pages || iosys_map_is_null(&sb.map[0]) || sb.width != width || sb.height != height)) err = -EOPNOTSUPP;
	if (err) { printk("graft: the driver doesn't say where its picture is: %d\n", err); return err; }
	*out = (struct kpi_screen){ .width = width, .height = height, .bpp = 32, .pitch = sb.pitch[0],
		.phys = host_phys(sb.map[0].is_iomem ? (void __force *)sb.map[0].vaddr_iomem : sb.map[0].vaddr), .size = c->size };
	return 0;
}

/*
 * One buffer, big enough for the largest size, serves all sizes, so that changing the size never runs
 * out of memory halfway.
 */
static int get_memory(struct card *c, struct drm_connector *con)
{
	struct drm_display_mode *m;
	u32 w = 0, h = 0;

	mutex_lock(&c->drm->mode_config.mutex);
	list_for_each_entry(m, &con->modes, head)
		if (m->hdisplay * m->vdisplay > w * h) { w = m->hdisplay; h = m->vdisplay; }
	mutex_unlock(&c->drm->mode_config.mutex);
	c->mem = drm_client_buffer_create_dumb(&c->client, w, h, DRM_FORMAT_XRGB8888);
	c->size = (size_t)w * h * 4;
	if (!IS_ERR(c->mem)) return 0;
	printk("graft: no picture memory for %ux%u: %ld\n", w, h, PTR_ERR(c->mem));
	c->mem = NULL;
	return -ENOMEM;
}

BORDER int kpi_drm_set_mode(void *kpi, h_u32 width, h_u32 height, h_u32 bpp, struct kpi_screen *out)
{
	struct card *c = kpi;
	struct drm_mode_set *set = &c->client.modesets[0];
	struct drm_connector *con = set->connectors[0];
	struct drm_display_mode *m, *want = NULL, *was;
	struct drm_mode_fb_cmd2 cmd = { .width = width, .height = height, .pixel_format = DRM_FORMAT_XRGB8888, .pitches = { width * 4 } };
	struct drm_framebuffer *fb = NULL, *old = c->fb;
	struct drm_file *file = c->client.file;
	struct drm_gem_object *gem;
	u32 old_id = c->fb_id;
	int err;

	if (bpp != 32) return -EINVAL;
	if (!c->mem && get_memory(c, con)) return -ENOMEM;
	gem = c->mem->fb->obj[0];

	mutex_lock(&c->drm->mode_config.mutex);
	list_for_each_entry(m, &con->modes, head)
		if (m->hdisplay == width && m->vdisplay == height) { want = drm_mode_duplicate(c->drm, m); break; }
	mutex_unlock(&c->drm->mode_config.mutex);
	if (!want) return -EINVAL;

	err = drm_gem_handle_create(file, gem, &cmd.handles[0]);
	if (!err) {
		err = drm_mode_addfb2(c->drm, &cmd, file);
		if (!err) fb = drm_framebuffer_lookup(c->drm, file, cmd.fb_id);
		drm_gem_handle_delete(file, cmd.handles[0]);
	}
	if (!fb) { drm_mode_destroy(c->drm, want); return err ? err : -ENOENT; }

	mutex_lock(&c->client.modeset_mutex);
	was = set->mode;
	set->mode = want;
	set->fb = fb;
	set->x = set->y = 0;
	mutex_unlock(&c->client.modeset_mutex);
	err = show(&c->client);
	if (err) { /* back to what was there */
		printk("graft: the driver refused %ux%u: %d\n", width, height, err);
		mutex_lock(&c->client.modeset_mutex);
		set->mode = was;
		set->fb = old;
		mutex_unlock(&c->client.modeset_mutex);
		drm_mode_destroy(c->drm, want);
		drm_framebuffer_put(fb);
		drm_mode_rmfb(c->drm, cmd.fb_id, file);
		if (old) show(&c->client);
		return err;
	}
	drm_mode_destroy(c->drm, was);
	c->fb = fb;
	c->fb_id = cmd.fb_id;
	if (old) { drm_framebuffer_put(old); drm_mode_rmfb(c->drm, old_id, file); }

	err = find_picture(c, set->crtc->primary, width, height, out);
	if (err) return err;
	printk("graft: showing %ux%u, picture memory at %llx\n", width, height, out->phys);
	return 0;
}

BORDER void kpi_drm_off(void *kpi)
{
	struct card *c = kpi;
	drm_client_modeset_dpms(&c->client, DRM_MODE_DPMS_OFF);
}
