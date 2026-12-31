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

/* For drivers whose picture isn't one piece of real memory: a place in our own addresses to draw to. A family may know better */
__weak int graft_picture_map(struct drm_client_buffer *b, struct iosys_map *map) { return drm_client_buffer_vmap(b, map); }
__weak void graft_picture_unmap(struct drm_client_buffer *b, struct iosys_map *map) { drm_client_buffer_vunmap(b); }
/* Bytes from one line to the next */
__weak u32 graft_picture_pitch(u32 width) { return width * 4; }

struct card {
	struct pci_dev *pci; struct drm_device *drm; struct drm_client_dev client;
	struct mutex lock;                     /* NT's wishes against a cable that comes or goes */
	struct drm_client_buffer *mem; struct drm_framebuffer *fb; u32 fb_id; size_t size; struct iosys_map map;
	struct drm_display_mode *want;         /* what NT asked for */
	struct drm_crtc *lit;                  /* the first one that shows it */
	bool dark;                             /* every cable is out */
};

/* The size of NT's picture, or else the largest that fits into it: then that screen shows the upper left part */
static struct drm_display_mode *fitting(struct card *c, struct drm_connector *con)
{
	struct drm_display_mode *m, *best = NULL;

	mutex_lock(&c->drm->mode_config.mutex);
	list_for_each_entry(m, &con->modes, head) {
		if (m->hdisplay > c->want->hdisplay || m->vdisplay > c->want->vdisplay) continue;
		if (!best || m->hdisplay * m->vdisplay > best->hdisplay * best->vdisplay) best = m;
	}
	if (best) best = drm_mode_duplicate(c->drm, best);
	mutex_unlock(&c->drm->mode_config.mutex);
	return best;
}

/*
 * NT draws one picture, and every screen that is plugged in shows it. Linux keeps a "set" for each part of the card that can feed a screen.
 * If the card can't feed them all, only the first one gets the picture.
 */
extern struct mutex graft_master_lock; /* kernel/door.c */
static int show(struct card *c, bool on)
{
	struct drm_client_dev *cl = &c->client;
	struct drm_mode_set *set;
	bool alone = false;
	int i, lit, err;

	mutex_lock(&graft_master_lock);
	do {
		size_t kept[16] = { };
		lit = 0;
		mutex_lock(&cl->modeset_mutex);
		for (i = 0, set = cl->modesets; set->crtc && i < ARRAY_SIZE(kept); i++, set++) {
			struct drm_display_mode *m = set->num_connectors && c->fb && c->want && !(alone && lit) ? fitting(c, set->connectors[0]) : NULL;
			kept[i] = set->num_connectors;
			drm_mode_destroy(c->drm, set->mode);
			set->mode = m;
			set->fb = m ? c->fb : NULL;
			set->x = set->y = 0;
			if (!m) set->num_connectors = 0;
			else if (!lit++) c->lit = set->crtc;
		}
		mutex_unlock(&cl->modeset_mutex);
		err = on ? drm_client_modeset_commit(cl) : drm_client_modeset_dpms(cl, DRM_MODE_DPMS_OFF);
		mutex_lock(&cl->modeset_mutex);
		for (i = 0, set = cl->modesets; set->crtc && i < ARRAY_SIZE(kept); i++, set++) set->num_connectors = kept[i];
		mutex_unlock(&cl->modeset_mutex);
	} while (err && on && lit > 1 && !alone && (alone = true));
	mutex_unlock(&graft_master_lock);
	return err;
}

static struct drm_connector *first_screen(struct card *c)
{
	struct drm_mode_set *set;
	for (set = c->client.modesets; set->crtc; set++) if (set->num_connectors) return set->connectors[0];
	return NULL;
}

/* Linux calls this in a thread of its own when a cable came or went, and once at the start */
static int cable(struct drm_client_dev *client)
{
	struct card *c = container_of(client, struct card, client);
	struct drm_mode_set *set;
	int err, n = 0;

	mutex_lock(&c->lock);
	if (!c->fb) goto out; /* NT hasn't asked for a picture yet */
	err = drm_client_modeset_probe(client, 0, 0);
	if (err) { printk("graft: looking for screens again says %d\n", err); goto out; }
	if (!first_screen(c)) { /* The card goes on as if nothing happened, or it could put the picture elsewhere while NT draws in it */
		if (!c->dark) printk("graft: the last screen is gone, waiting for one\n");
		c->dark = true;
		goto out;
	}
	for (set = client->modesets; set->crtc; set++) {
		if (!set->num_connectors) continue;
		n++;
		if (c->dark) drm_connector_set_link_status_property(set->connectors[0], DRM_MODE_LINK_STATUS_BAD); /* or Linux thinks it still shines */
	}
	c->dark = false;
	err = show(c, true);
	if (err) printk("graft: the driver refused the screens that are there now: %d\n", err);
	else printk("graft: %d screen%s now, first %s\n", n, n > 1 ? "s" : "", first_screen(c)->name);
out:
	mutex_unlock(&c->lock);
	return 0; /* an error would mean: never call again */
}
static const struct drm_client_funcs client_funcs = { .owner = THIS_MODULE, .hotplug = cable };

static void forget(struct card *c)
{
	mutex_lock(&c->drm->clientlist_mutex); /* after this cable() isn't called again */
	list_del(&c->client.list);
	mutex_unlock(&c->drm->clientlist_mutex);
	if (c->fb) show(c, false);
	if (!iosys_map_is_null(&c->map)) graft_picture_unmap(c->mem, &c->map);
	if (c->fb) { drm_framebuffer_put(c->fb); drm_mode_rmfb(c->drm, c->fb_id, c->client.file); }
	if (c->mem) drm_client_buffer_delete(c->mem);
	drm_mode_destroy(c->drm, c->want);
	drm_client_release(&c->client);
	kfree(c);
}

static struct card *look(struct pci_dev *pci) /* has a running card a screen? */
{
	struct card *c = kzalloc(sizeof(*c), GFP_KERNEL);
	int err;

	if (!c) return NULL;
	c->pci = pci;
	c->drm = pci_get_drvdata(c->pci);
	mutex_init(&c->lock);
	err = drm_client_init(c->drm, &c->client, "pawos", &client_funcs);
	if (err) { printk("graft: drm_client_init says %d\n", err); kfree(c); return NULL; }
	drm_client_register(&c->client);
	mutex_lock(&c->lock);
	err = drm_client_modeset_probe(&c->client, 0, 0);
	mutex_unlock(&c->lock);
	if (err || !first_screen(c)) { printk("graft: no screen found (%d)\n", err); forget(c); return NULL; }
	printk("graft: %s runs, screen %s\n", c->drm->driver->desc, first_screen(c)->name);
	return c;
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
	struct drm_connector *con;
	struct drm_display_mode *m;
	int n = 0;

	mutex_lock(&c->lock);
	con = first_screen(c);
	if (!con) goto out;
	mutex_lock(&c->drm->mode_config.mutex);
	list_for_each_entry(m, &con->modes, head)
		if (n < max) list[n++] = (struct kpi_mode){ m->hdisplay, m->vdisplay, drm_mode_vrefresh(m), graft_picture_pitch(m->hdisplay) };
	mutex_unlock(&c->drm->mode_config.mutex);
out:
	mutex_unlock(&c->lock);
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

static int set_mode(struct card *c, u32 width, u32 height, struct kpi_screen *out)
{
	struct drm_connector *con = first_screen(c);
	struct drm_display_mode *m, *want = NULL, *was = c->want;
	struct drm_mode_fb_cmd2 cmd = { .width = width, .height = height, .pixel_format = DRM_FORMAT_XRGB8888, .pitches = { graft_picture_pitch(width) } };
	struct drm_framebuffer *fb = NULL, *old = c->fb;
	struct drm_file *file = c->client.file;
	struct drm_gem_object *gem;
	u32 old_id = c->fb_id;
	int err;

	if (!con) return -ENODEV;
	if (!c->mem && get_memory(c, con)) return -ENOMEM;
	gem = c->mem->fb->obj[0];
	if ((u64)cmd.pitches[0] * height > c->size) return -EINVAL; /* a bigger screen came later */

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

	c->want = want;
	c->fb = fb;
	c->fb_id = cmd.fb_id;
	err = show(c, true);
	if (err) { /* back to what was there */
		printk("graft: the driver refused %ux%u: %d\n", width, height, err);
		c->want = was;
		c->fb = old;
		c->fb_id = old_id;
		if (old) show(c, true);
		drm_mode_destroy(c->drm, want);
		drm_framebuffer_put(fb);
		drm_mode_rmfb(c->drm, cmd.fb_id, file);
		return err;
	}
	drm_mode_destroy(c->drm, was);
	if (old) { drm_framebuffer_put(old); drm_mode_rmfb(c->drm, old_id, file); }

	err = find_picture(c, c->lit->primary, width, height, out);
	if (err) return err;
	printk("graft: showing %ux%u, picture memory at %llx %px\n", width, height, out->phys, out->virt);
	return 0;
}

BORDER int kpi_drm_set_mode(void *kpi, h_u32 width, h_u32 height, h_u32 bpp, struct kpi_screen *out)
{
	struct card *c = kpi;
	int err;

	if (bpp != 32) return -EINVAL;
	mutex_lock(&c->lock);
	err = set_mode(c, width, height, out);
	mutex_unlock(&c->lock);
	return err;
}

BORDER void kpi_drm_off(void *kpi)
{
	struct card *c = kpi;
	mutex_lock(&c->lock);
	if (c->fb) show(c, false);
	mutex_unlock(&c->lock);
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
	forget(c);
}
