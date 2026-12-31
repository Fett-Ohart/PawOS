// SPDX-License-Identifier: GPL-2.0-only
/*
 * What PawOS wants from a Linux graphics driver: "which sizes can you do?" and "show this one".
 * Uses Linux's own client interface, the same one its text console uses.
 */
#include <linux/pci.h>
#include <linux/moduleparam.h>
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

/*
 * NT draws one picture. When more screens are plugged in, such as a monitor on a laptop, the others show the same one if they can do its
 * size, and stay dark if they can't. Linux keeps a "set" for each screen; the first is NT's, the others are only filled in for a moment.
 */
extern struct mutex graft_master_lock; /* kernel/door.c */
static bool alone; /* the card couldn't feed them all */
static int all_screens(struct drm_client_dev *c, bool on)
{
	struct drm_mode_set *first = &c->modesets[0], *set;
	struct { struct drm_display_mode *mode; size_t n; } kept[8] = { };
	int i, err;

	mutex_lock(&graft_master_lock);
again:
	mutex_lock(&c->modeset_mutex);
	for (i = 1, set = first + 1; set->crtc && i < ARRAY_SIZE(kept); i++, set++) {
		struct drm_display_mode *m, *same = NULL;
		kept[i].mode = set->mode; kept[i].n = set->num_connectors;
		if (set->num_connectors && first->fb && first->mode && !alone) {
			mutex_lock(&c->dev->mode_config.mutex);
			list_for_each_entry(m, &set->connectors[0]->modes, head)
				if (m->hdisplay == first->mode->hdisplay && m->vdisplay == first->mode->vdisplay) { same = drm_mode_duplicate(c->dev, m); break; }
			mutex_unlock(&c->dev->mode_config.mutex);
		}
		set->mode = same;
		set->fb = same ? first->fb : NULL;
		set->x = set->y = 0;
		if (!same) set->num_connectors = 0;
	}
	mutex_unlock(&c->modeset_mutex);
	err = on ? drm_client_modeset_commit(c) : drm_client_modeset_dpms(c, DRM_MODE_DPMS_OFF);
	mutex_lock(&c->modeset_mutex);
	for (i = 1, set = first + 1; set->crtc && i < ARRAY_SIZE(kept); i++, set++) {
		if (set->mode) drm_mode_destroy(c->dev, set->mode);
		set->mode = kept[i].mode; set->num_connectors = kept[i].n; set->fb = NULL;
	}
	mutex_unlock(&c->modeset_mutex);
	if (err && on && !alone && first[1].crtc && first[1].num_connectors) { alone = true; goto again; }
	mutex_unlock(&graft_master_lock);
	return err;
}
static int show(struct drm_client_dev *c) { return all_screens(c, true); }

/* For drivers whose picture isn't one piece of real memory: a place in our own addresses to draw to. A family may know better */
__weak int graft_picture_map(struct drm_client_buffer *b, struct iosys_map *map) { return drm_client_buffer_vmap(b, map); }
__weak void graft_picture_unmap(struct drm_client_buffer *b, struct iosys_map *map) { drm_client_buffer_vunmap(b); }
/* Bytes from one line to the next */
__weak u32 graft_picture_pitch(u32 width) { return width * 4; }

struct card { struct pci_dev *pci; struct drm_device *drm; struct drm_client_dev client; struct drm_client_buffer *mem; struct drm_framebuffer *fb; u32 fb_id; size_t size; struct iosys_map map; };
static const struct drm_client_funcs client_funcs = { };

static struct card *look(struct pci_dev *pci) /* has a running card a screen? */
{
	struct card *c = kzalloc(sizeof(*c), GFP_KERNEL);
	int err;

	if (!c) return NULL;
	c->pci = pci;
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

BORDER void *kpi_drm_probe(const struct kpi_pci_info *info, void **dev)
{
	struct pci_dev *pci = graft_pci_probe(info, dev);
	if (!IS_ERR(pci)) return look(pci);
	printk("graft: no Linux driver took the card %04x:%04x (%ld)\n", info->vendor, info->device, PTR_ERR(pci));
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
		if (n < max) list[n++] = (struct kpi_mode){ m->hdisplay, m->vdisplay, drm_mode_vrefresh(m), graft_picture_pitch(m->hdisplay) };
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
	if (err) { /* scattered, as for a chip that uses the PC's own memory */
		if (iosys_map_is_null(&c->map) && (err = graft_picture_map(c->mem, &c->map))) { printk("graft: the driver doesn't say where its picture is: %d\n", err); return err; }
		*out = (struct kpi_screen){ .width = width, .height = height, .bpp = 32, .pitch = graft_picture_pitch(width), .size = c->size };
		if (c->map.is_iomem) out->phys = host_phys((void __force *)c->map.vaddr_iomem); else out->virt = c->map.vaddr;
		return 0;
	}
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
	w = graft_picture_pitch(w) / 4;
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
	struct drm_mode_fb_cmd2 cmd = { .width = width, .height = height, .pixel_format = DRM_FORMAT_XRGB8888, .pitches = { graft_picture_pitch(width) } };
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
	printk("graft: showing %ux%u, picture memory at %llx %px\n", width, height, out->phys, out->virt);
	return 0;
}

BORDER void kpi_drm_off(void *kpi)
{
	struct card *c = kpi;
	if (c->fb) all_screens(&c->client, false);
}

/*
 * A test without NT's desktop: the option graft.picture=1 shows a paw on the screen while the driver runs as a plain service.
 * For a new kind of card, before it is trusted with the desktop.
 */
static bool picture;
__module_param_call("graft.", picture, &param_ops_bool, &picture, 0, -1, 0);
static struct card *shown;

static bool on_paw(int x, int y) /* a square of 1000 by 1000 */
{
	static const struct { int x, y, w, h; } toe[] = { { 230, 400, 85, 120 }, { 400, 230, 90, 130 }, { 600, 230, 90, 130 }, { 770, 400, 85, 120 }, { 500, 660, 230, 180 } };
	int i;
	for (i = 0; i < ARRAY_SIZE(toe); i++) {
		int a = (x - toe[i].x) * 1000 / toe[i].w, b = (y - toe[i].y) * 1000 / toe[i].h;
		if (a * a + b * b < 1000000) return true;
	}
	return false;
}
static void paint(const struct kpi_screen *s)
{
	size_t n = (size_t)s->pitch * s->height;
	void *base = s->virt ?: (void __force *)ioremap_wc(s->phys, n);
	int x, y, side = min(s->width, s->height), left = ((int)s->width - side) / 2;

	if (!base) return;
	for (y = 0; y < s->height; y++) {
		u32 *line = base + (size_t)y * s->pitch;
		for (x = 0; x < s->width; x++)
			line[x] = on_paw((x - left) * 1000 / side, y * 1000 / side) ? 0x40e0d0 :
				(0x20 + y * 0x60 / s->height) << 16 | 0x10 << 8 | (0x50 + x * 0x60 / s->width);
	}
	wmb();
	if (!s->virt) iounmap((void __iomem __force *)base);
}
void graft_card_runs(struct pci_dev *p)
{
	struct kpi_mode m;
	struct kpi_screen s;

	if (!picture || shown || !pci_is_display(p)) return;
	shown = look(p);
	if (!shown || !kpi_drm_modes(shown, &m, 1)) return;
	if (!kpi_drm_set_mode(shown, m.width, m.height, 32, &s)) { paint(&s); printk("graft: a paw should be on the screen now, %ux%u at %u Hz\n", m.width, m.height, m.hz); }
}
void graft_card_leaves(struct pci_dev *p)
{
	struct card *c = shown;

	if (!c || c->pci != p) return;
	shown = NULL;
	kpi_drm_off(c);
	if (!iosys_map_is_null(&c->map)) graft_picture_unmap(c->mem, &c->map);
	if (c->fb) { drm_framebuffer_put(c->fb); drm_mode_rmfb(c->drm, c->fb_id, c->client.file); }
	if (c->mem) drm_client_buffer_delete(c->mem);
	mutex_lock(&c->drm->clientlist_mutex);
	list_del(&c->client.list);
	mutex_unlock(&c->drm->clientlist_mutex);
	drm_client_release(&c->client);
	kfree(c);
}
