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
/* A driver that may move a picture nobody sees holds it here, and maps it at once */
__weak int graft_picture_hold(struct drm_client_buffer *b, struct iosys_map *map) { return 0; }
__weak void graft_picture_unmap(struct drm_client_buffer *b, struct iosys_map *map) { drm_client_buffer_vunmap(b); }
/* Bytes from one line to the next */
__weak u32 graft_picture_pitch(u32 width) { return width * 4; }
/* What a driver keeps with its card (drvdata): Linux's own record of it, unless the driver has one around that */
struct drm_device *graft_drm_of(void *kept);
__weak struct drm_device *graft_drm_of(void *kept) { return kept; }

/* One monitor as NT sees it: a \Device\VideoN of its own, with its own sizes and its own picture */
struct screen {
	struct card *card;
	struct drm_connector *con;             /* the socket it belongs to, NULL: none yet */
	struct drm_crtc *crtc;                 /* the part of the card that feeds it */
	struct drm_client_buffer *mem; struct drm_framebuffer *fb; u32 fb_id; size_t size; struct iosys_map map;
	u32 width, height;                     /* what NT asked for */
	struct drm_display_mode *mode;         /* what the monitor was given */
	struct kpi_screen out;                 /* where NT draws */
	bool here;                             /* a monitor is plugged in */
	bool idle;                             /* NT doesn't use it at the moment */
	bool lit;                              /* the card sends a picture */
	bool cold;                             /* its cable was out while it was lit */
	u64 told;                              /* which monitor NT heard of last, 0: none */
};
struct card {
	struct pci_dev *pci; struct drm_device *drm; struct drm_client_dev client;
	struct mutex lock;                     /* NT's wishes against a cable that comes or goes */
	struct screen screen[KPI_SCREENS]; int screens;
	bool dark;                             /* every cable is out */
};
#define for_each_screen(s, c) for (s = (c)->screen; s < (c)->screen + (c)->screens; s++)

/* A laptop's own panel can do one size only, but the card stretches smaller pictures to it. Linux leaves it to programs to know that */
static bool is_panel(struct drm_connector *con)
{
	return con->connector_type == DRM_MODE_CONNECTOR_eDP || con->connector_type == DRM_MODE_CONNECTOR_LVDS || con->connector_type == DRM_MODE_CONNECTOR_DSI;
}
static const struct { u16 width, height; } smaller[] = { { 1920, 1080 }, { 1680, 1050 }, { 1600, 900 }, { 1360, 768 }, { 1280, 720 }, { 1024, 768 }, { 800, 600 } };

/* The size of NT's picture, or else the largest that fits into it: then the monitor shows the upper left part */
static struct drm_display_mode *fitting(struct screen *s)
{
	struct drm_device *drm = s->card->drm;
	struct drm_display_mode *m, *best = NULL;

	if (!s->here) /* a monitor that is away has no list. The picture goes on as it was */
		return s->mode && s->mode->hdisplay <= s->width && s->mode->vdisplay <= s->height ? drm_mode_duplicate(drm, s->mode) : NULL;
	mutex_lock(&drm->mode_config.mutex);
	list_for_each_entry(m, &s->con->modes, head) {
		if (m->hdisplay > s->width || m->vdisplay > s->height) continue;
		if (!best || m->hdisplay * m->vdisplay > best->hdisplay * best->vdisplay) best = m;
	}
	if (is_panel(s->con) && !(best && best->hdisplay == s->width && best->vdisplay == s->height)) best = drm_cvt_mode(drm, s->width, s->height, 60, false, false, false);
	else if (best) best = drm_mode_duplicate(drm, best);
	mutex_unlock(&drm->mode_config.mutex);
	return best;
}

static bool wanted(struct screen *s) { return s->fb && s->con && s->crtc && !s->idle; }

static void blacken(struct screen *s)
{
	void __iomem *p = ioremap_wc(s->out.phys, s->out.size);
	if (!p) return;
	memset_io(p, 0, s->out.size);
	iounmap(p);
}

/*
 * Hands Linux the whole arrangement at once. It keeps a "set" for each part of the card that can feed a monitor; they are only filled in here.
 * A screen that NT stopped using goes off as soon as another one is in use, never the last one.
 * NT may still draw to a monitor whose cable is out, so that one stays as it is.
 */
enum { ALL, ONLY_HERE, ONLY_FIRST, NOTHING };
extern struct mutex graft_master_lock; /* kernel/door.c */
static int show(struct card *c, int which)
{
	struct drm_client_dev *cl = &c->client;
	struct drm_display_mode *mode[KPI_SCREENS] = { };
	struct drm_mode_set *set;
	struct screen *s;
	bool any = false;
	int err, i, n = 0;

	for_each_screen(s, c) any |= wanted(s);
	mutex_lock(&graft_master_lock);
	mutex_lock(&cl->modeset_mutex);
	for_each_screen(s, c) {
		i = s - c->screen;
		if (which == NOTHING || (which == ONLY_FIRST && n) || (which != ALL && !s->here)) continue;
		if (!wanted(s)) {
			if (!s->lit || !s->crtc || !s->fb) continue;
			/* Switched off, picture memory in the card could move away from where NT knows it. So that one shows black instead */
			if (any && !iosys_map_is_null(&s->map)) continue;
			if (any) blacken(s);
		}
		for (set = cl->modesets; set->crtc && set->crtc != s->crtc; set++) ;
		if (!set->crtc || !(mode[i] = fitting(s))) continue;
		set->mode = drm_mode_duplicate(c->drm, mode[i]);
		if (!set->mode) { drm_mode_destroy(c->drm, mode[i]); mode[i] = NULL; continue; }
		set->fb = s->fb;
		set->x = set->y = 0;
		set->connectors[0] = s->con;
		set->num_connectors = 1;
		n++;
	}
	mutex_unlock(&cl->modeset_mutex);
	err = drm_client_modeset_commit(cl);
	mutex_lock(&cl->modeset_mutex);
	for (set = cl->modesets; set->crtc; set++) {
		drm_mode_destroy(c->drm, set->mode);
		set->mode = NULL;
		set->fb = NULL;
		set->connectors[0] = NULL;
		set->num_connectors = 0;
	}
	mutex_unlock(&cl->modeset_mutex);
	mutex_unlock(&graft_master_lock);
	for_each_screen(s, c) {
		i = s - c->screen;
		if (err) { drm_mode_destroy(c->drm, mode[i]); continue; }
		s->lit = mode[i];
		if (!mode[i]) continue;
		drm_mode_destroy(c->drm, s->mode);
		s->mode = mode[i];
	}
	return err;
}

static void give(struct screen *s, struct drm_connector *con, struct drm_crtc *crtc)
{
	if (s->con != con) {
		drm_connector_get(con);
		if (s->con) drm_connector_put(s->con);
		s->con = con;
		s->cold = false;
	}
	s->crtc = crtc;
	s->here = true;
}

/*
 * Which monitors are there? A monitor gets the screen that its socket had before. But if NT draws to a screen that nobody can see
 * because its cable is out, a monitor that just came takes over, as when somebody plugs the only cable into another socket.
 * Returns how many there are, below 0: Linux's error.
 */
static int find_monitors(struct card *c)
{
	struct drm_client_dev *cl = &c->client;
	struct drm_connector *con[KPI_SCREENS];
	struct drm_crtc *crtc[KPI_SCREENS];
	struct drm_mode_set *set;
	struct screen *s, *t;
	int i, n = 0, was = 0, err = drm_client_modeset_probe(cl, 0, 0);
	bool seen = false;

	mutex_lock(&cl->modeset_mutex);
	for (set = cl->modesets; set->crtc; set++) {
		if (!err && set->num_connectors && n < ARRAY_SIZE(con)) {
			drm_connector_get(set->connectors[0]);
			con[n] = set->connectors[0];
			crtc[n++] = set->crtc;
		}
		while (set->num_connectors) { drm_connector_put(set->connectors[--set->num_connectors]); set->connectors[set->num_connectors] = NULL; }
		drm_mode_destroy(c->drm, set->mode);
		set->mode = NULL;
	}
	mutex_unlock(&cl->modeset_mutex);
	if (err) return err;

	for_each_screen(s, c) { was |= s->here << (s - c->screen); s->here = false; }
	for (i = 0; i < n; i++)
		for_each_screen(s, c) if (s->con == con[i]) { give(s, con[i], crtc[i]); seen |= wanted(s); }
	for (i = 0; i < n; i++) { /* new ones */
		bool known = false;
		for_each_screen(s, c) known |= s->here && s->con == con[i];
		if (known) continue;
		t = NULL;
		for_each_screen(s, c) if (!s->here && wanted(s)) { t = s; break; }
		if (!t) for_each_screen(s, c) if (!s->con) { t = s; break; }
		if (!t) for_each_screen(s, c) if (!s->here) { t = s; break; }
		if (!t) { printk("graft: no room for another monitor at %s\n", con[i]->name); continue; }
		give(t, con[i], crtc[i]);
		seen |= wanted(t);
	}
	if (!seen) for_each_screen(s, c) {
		if (s->here || !wanted(s)) continue;
		for_each_screen(t, c) if (t->here) break;
		if (t == c->screen + c->screens) break;
		swap(s->con, t->con); swap(s->crtc, t->crtc); swap(s->here, t->here);
		s->cold = false;
		break;
	}
	for_each_screen(s, c) if (!s->here && was >> (s - c->screen) & 1 && s->lit) s->cold = true;
	for (i = 0; i < n; i++) drm_connector_put(con[i]);
	/* What feeds a screen without a monitor may be needed for another one now */
	for_each_screen(s, c) for_each_screen(t, c) if (!s->here && s->crtc && t->here && t->crtc == s->crtc) {
		s->crtc = NULL;
		for (set = cl->modesets; set->crtc && !s->crtc; set++) {
			struct screen *u;
			for_each_screen(u, c) if (u->crtc == set->crtc) break;
			if (u == c->screen + c->screens) s->crtc = set->crtc;
		}
		break;
	}
	return n;
}

/* Linux calls this in a thread of its own when a cable came or went, and once at the start */
static int cable(struct drm_client_dev *client)
{
	struct card *c = container_of(client, struct card, client);
	struct screen *s;
	bool any = false, changed = false;
	int err, n;

	mutex_lock(&c->lock);
	n = find_monitors(c);
	if (n < 0) { printk("graft: looking for screens again says %d\n", n); goto out; }
	for_each_screen(s, c) any |= !!s->fb;
	if (!n) { /* The card goes on as if nothing happened, or it could put the picture elsewhere while NT draws in it */
		if (!c->dark) printk("graft: the last screen is gone, waiting for one\n");
		c->dark = true;
		goto out;
	}
	c->dark = false;
	if (!any) goto out; /* NT hasn't asked for a picture yet */
	for_each_screen(s, c) if (s->here && s->cold) {
		drm_connector_set_link_status_property(s->con, DRM_MODE_LINK_STATUS_BAD); /* or Linux thinks it still shines */
		s->cold = false;
	}
	err = show(c, ALL);
	if (err) err = show(c, ONLY_HERE);
	if (err) err = show(c, ONLY_FIRST);
	if (err) printk("graft: the driver refused the screens that are there now: %d\n", err);
	else for_each_screen(s, c) if (s->here) printk("graft: screen %d is %s, %s\n", (int)(s - c->screen) + 1, s->con->name, s->lit ? "on" : "off");
out:
	if (n >= 0) for_each_screen(s, c) { /* Linux counts up when a monitor comes, goes or is another one */
		u64 now = s->here ? (u64)s->con->base.id << 32 | (u32)s->con->epoch_counter : 0;
		changed |= now != s->told;
		s->told = now;
	}
	mutex_unlock(&c->lock);
	if (changed) host_monitors_changed(c->screen); /* NT asks back, so without the lock */
	return 0; /* an error would mean: never call again */
}
static const struct drm_client_funcs client_funcs = { .owner = THIS_MODULE, .hotplug = cable };

static void forget(struct card *c)
{
	struct screen *s;

	mutex_lock(&c->drm->clientlist_mutex); /* after this cable() isn't called again */
	list_del(&c->client.list);
	mutex_unlock(&c->drm->clientlist_mutex);
	for_each_screen(s, c) if (s->lit) { show(c, NOTHING); break; }
	for_each_screen(s, c) {
		if (!iosys_map_is_null(&s->map)) graft_picture_unmap(s->mem, &s->map);
		if (s->fb) { drm_framebuffer_put(s->fb); drm_mode_rmfb(c->drm, s->fb_id, c->client.file); }
		if (s->mem) drm_client_buffer_delete(s->mem);
		drm_mode_destroy(c->drm, s->mode);
		if (s->con) drm_connector_put(s->con);
	}
	drm_client_release(&c->client);
	kfree(c);
}

static struct card *look(struct pci_dev *pci) /* has a running card a screen? */
{
	struct card *c = kzalloc(sizeof(*c), GFP_KERNEL);
	struct drm_connector_list_iter all;
	struct drm_connector *con;
	struct screen *s;
	int err, sockets = 0;

	if (!c) return NULL;
	c->pci = pci;
	c->drm = graft_drm_of(pci_get_drvdata(c->pci));
	mutex_init(&c->lock);
	err = drm_client_init(c->drm, &c->client, "pawos", &client_funcs);
	if (err) { printk("graft: drm_client_init says %d\n", err); kfree(c); return NULL; }
	drm_connector_list_iter_begin(c->drm, &all);
	drm_client_for_each_connector_iter(con, &all) sockets++;
	drm_connector_list_iter_end(&all);
	c->screens = clamp(min(sockets, (int)c->drm->mode_config.num_crtc), 1, KPI_SCREENS);
	for_each_screen(s, c) s->card = c;
	mutex_lock(&c->lock);
	err = find_monitors(c);
	mutex_unlock(&c->lock);
	drm_client_register(&c->client);
	if (err <= 0) { printk("graft: no screen found (%d)\n", err); forget(c); return NULL; }
	printk("graft: %s runs, %d sockets, up to %d screens at once\n", c->drm->driver->desc, sockets, c->screens);
	for_each_screen(s, c) if (s->here) printk("graft: screen %d is %s\n", (int)(s - c->screen) + 1, s->con->name);
	return c;
}

BORDER void *kpi_drm_probe(const struct kpi_pci_info *info, void **dev)
{
	struct pci_dev *pci = graft_pci_probe(info, dev);
	struct card *c;
	if (!IS_ERR(pci)) { c = look(pci); return c ? c->screen : NULL; }
	printk("graft: no Linux driver took the card %04x:%04x (%ld)\n", info->vendor, info->device, PTR_ERR(pci));
	return NULL;
}

BORDER void *kpi_drm_screen(void *kpi, int nr)
{
	struct card *c = ((struct screen *)kpi)->card;
	return nr < c->screens ? c->screen + nr : NULL;
}

BORDER int kpi_drm_monitor(void *kpi, unsigned char *edid, int size)
{
	struct screen *s = kpi;
	struct card *c = s->card;
	struct drm_property_blob *b;
	int here;

	mutex_lock(&c->lock);
	here = s->here;
	if (here) {
		mutex_lock(&c->drm->mode_config.mutex);
		b = s->con->edid_blob_ptr;
		if (b) memcpy(edid, b->data, min_t(size_t, size, b->length));
		mutex_unlock(&c->drm->mode_config.mutex);
	}
	mutex_unlock(&c->lock);
	return here;
}

BORDER h_u32 kpi_drm_pitch(h_u32 width) { return graft_picture_pitch(width); }

BORDER int kpi_drm_modes(void *kpi, struct kpi_mode *list, int max)
{
	struct screen *s = kpi;
	struct card *c = s->card;
	struct drm_display_mode *m;
	u32 w = 0, h = 0;
	int i, n = 0;

	mutex_lock(&c->lock);
	if (!s->here) goto out;
	mutex_lock(&c->drm->mode_config.mutex);
	list_for_each_entry(m, &s->con->modes, head) {
		u32 pitch = graft_picture_pitch(m->hdisplay);
		if (s->mem && (u64)pitch * m->vdisplay > s->size) continue; /* a bigger monitor came later */
		if (n < max) list[n++] = (struct kpi_mode){ m->hdisplay, m->vdisplay, drm_mode_vrefresh(m), pitch };
		w = max(w, (u32)m->hdisplay);
		h = max(h, (u32)m->vdisplay);
	}
	for (i = 0; is_panel(s->con) && i < ARRAY_SIZE(smaller); i++)
		if (n < max && smaller[i].width < w && smaller[i].height < h)
			list[n++] = (struct kpi_mode){ smaller[i].width, smaller[i].height, 60, graft_picture_pitch(smaller[i].width) };
	mutex_unlock(&c->drm->mode_config.mutex);
out:
	mutex_unlock(&c->lock);
	return n;
}

/*
 * NT draws straight into the memory that the card shows. Every driver can say where that is, because
 * Linux needs it to write a last message when it crashes ("panic screen"). Tiled memory won't do.
 */
static int find_picture(struct screen *s, u32 width, u32 height)
{
	/* NT keeps the address, so what it was told first stays true. Asked later, i915 names a mapping of its own that comes and goes */
	struct drm_plane *plane = s->lit && iosys_map_is_null(&s->map) ? s->crtc->primary : NULL;
	const struct drm_plane_helper_funcs *f = plane ? plane->helper_private : NULL;
	struct drm_scanout_buffer sb = { };
	int err = f && f->get_scanout_buffer ? f->get_scanout_buffer(plane, &sb) : -EOPNOTSUPP;

	if (!err && (sb.set_pixel || sb.pages || iosys_map_is_null(&sb.map[0]) || sb.width != width || sb.height != height)) err = -EOPNOTSUPP;
	if (!err) {
		s->out = (struct kpi_screen){ .width = width, .height = height, .bpp = 32, .pitch = sb.pitch[0],
			.phys = host_phys(sb.map[0].is_iomem ? (void __force *)sb.map[0].vaddr_iomem : sb.map[0].vaddr), .size = s->size };
		return 0;
	}
	if (!s->lit && s->out.phys) { s->out.width = width; s->out.height = height; s->out.pitch = graft_picture_pitch(width); return 0; } /* the cable is out: where it was */
	/* scattered, as for a chip that uses the PC's own memory */
	if (iosys_map_is_null(&s->map) && (err = graft_picture_map(s->mem, &s->map))) { printk("graft: the driver doesn't say where its picture is: %d\n", err); return err; }
	s->out = (struct kpi_screen){ .width = width, .height = height, .bpp = 32, .pitch = graft_picture_pitch(width), .size = s->size };
	if (s->map.is_iomem) s->out.phys = host_phys((void __force *)s->map.vaddr_iomem); else s->out.virt = s->map.vaddr;
	return 0;
}

/*
 * One buffer, big enough for the largest size, serves all sizes, so that changing the size never runs
 * out of memory halfway. NT keeps its address, so it can't grow when a larger monitor comes: if the card can
 * have several screens, it is big enough for 4K from the start, if that much is free.
 */
static int get_memory(struct screen *s)
{
	struct card *c = s->card;
	struct drm_display_mode *m;
	u32 w = 0, h = 0, try;
	int err;

	mutex_lock(&c->drm->mode_config.mutex);
	list_for_each_entry(m, &s->con->modes, head)
		if (m->hdisplay * m->vdisplay > w * h) { w = m->hdisplay; h = m->vdisplay; }
	mutex_unlock(&c->drm->mode_config.mutex);
	if (!w) return -ENODEV;
	for (try = c->screens > 1 && w * h < 3840 * 2160 ? 0 : 1; try < 2; try++) {
		u32 wide = graft_picture_pitch(try ? w : max(w, 3840u)) / 4, high = try ? h : max(h, 2160u);
		s->mem = drm_client_buffer_create_dumb(&c->client, wide, high, DRM_FORMAT_XRGB8888);
		s->size = (size_t)wide * high * 4;
		err = IS_ERR(s->mem) ? PTR_ERR(s->mem) : graft_picture_hold(s->mem, &s->map);
		if (!err) return 0;
		printk("graft: no picture memory for %ux%u: %d\n", wide, high, err);
		if (!IS_ERR(s->mem)) drm_client_buffer_delete(s->mem);
		s->mem = NULL;
	}
	return -ENOMEM;
}

static int set_mode(struct screen *s, u32 width, u32 height)
{
	struct card *c = s->card;
	struct drm_mode_fb_cmd2 cmd = { .width = width, .height = height, .pixel_format = DRM_FORMAT_XRGB8888, .pitches = { graft_picture_pitch(width) } };
	struct drm_framebuffer *fb = NULL, *old = s->fb;
	struct drm_file *file = c->client.file;
	struct drm_display_mode *m;
	u32 old_id = s->fb_id, old_width = s->width, old_height = s->height;
	bool old_idle = s->idle;
	int err;

	if (!s->con || (!s->here && !s->mem)) return -ENODEV;
	if (!s->mem && get_memory(s)) return -ENOMEM;
	if ((u64)cmd.pitches[0] * height > s->size) return -EINVAL;

	err = drm_gem_handle_create(file, s->mem->fb->obj[0], &cmd.handles[0]);
	if (!err) {
		err = drm_mode_addfb2(c->drm, &cmd, file);
		if (!err) fb = drm_framebuffer_lookup(c->drm, file, cmd.fb_id);
		drm_gem_handle_delete(file, cmd.handles[0]);
	}
	if (!fb) return err ? err : -ENOENT;

	s->width = width;
	s->height = height;
	m = s->here ? fitting(s) : NULL;
	if (s->here && !m) err = -EINVAL; /* smaller than anything this monitor can do */
	drm_mode_destroy(c->drm, m);
	if (!err) {
		s->fb = fb;
		s->fb_id = cmd.fb_id;
		s->idle = false;
		err = show(c, ALL);
		if (err) err = show(c, ONLY_HERE);
	}
	/* NT insists on switching a screen on again whose monitor is gone, so that has to work, with nobody watching */
	if (err || (s->here && !s->lit) || find_picture(s, width, height)) { /* back to what was there */
		if (!err) err = -EIO;
		printk("graft: the driver refused %ux%u on screen %d: %d\n", width, height, (int)(s - c->screen) + 1, err);
		s->width = old_width;
		s->height = old_height;
		s->fb = old;
		s->fb_id = old_id;
		s->idle = old_idle;
		show(c, ALL);
		drm_framebuffer_put(fb);
		drm_mode_rmfb(c->drm, cmd.fb_id, file);
		return err;
	}
	if (old) { drm_framebuffer_put(old); drm_mode_rmfb(c->drm, old_id, file); }
	printk("graft: showing %ux%u on screen %d (%s%s), picture memory at %llx %px\n", width, height, (int)(s - c->screen) + 1,
		s->con->name, s->here ? "" : ", its cable is out", s->out.phys, s->out.virt);
	return 0;
}

BORDER int kpi_drm_set_mode(void *kpi, h_u32 width, h_u32 height, h_u32 bpp, struct kpi_screen *out)
{
	struct screen *s = kpi;
	int err;

	if (bpp != 32) return -EINVAL;
	mutex_lock(&s->card->lock);
	err = set_mode(s, width, height);
	if (!err) *out = s->out;
	mutex_unlock(&s->card->lock);
	return err;
}

BORDER void kpi_drm_off(void *kpi)
{
	struct screen *s = kpi, *t;
	struct card *c = s->card;
	bool others = false;

	mutex_lock(&c->lock);
	if (s->fb && !s->idle) {
		s->idle = true;
		for_each_screen(t, c) others |= wanted(t) && t->here;
		if (others) { printk("graft: screen %d off\n", (int)(s - c->screen) + 1); show(c, ALL); }
	}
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
	struct kpi_screen out;
	struct screen *s;

	if (!picture || shown || !pci_is_display(p)) return;
	shown = look(p);
	if (!shown) return;
	for_each_screen(s, shown) {
		if (!kpi_drm_modes(s, &m, 1) || kpi_drm_set_mode(s, m.width, m.height, 32, &out)) continue;
		paint(&out);
		printk("graft: a paw should be on screen %d now, %ux%u at %u Hz\n", (int)(s - shown->screen) + 1, m.width, m.height, m.hz);
	}
}
void graft_card_leaves(struct pci_dev *p)
{
	struct card *c = shown;

	if (!c || c->pci != p) return;
	shown = NULL;
	forget(c);
}
