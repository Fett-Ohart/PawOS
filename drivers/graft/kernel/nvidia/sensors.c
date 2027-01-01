// SPDX-License-Identifier: GPL-2.0-only
/*
 * What an NVIDIA card says about itself, by the names Overpaw asks for:
 *   hwmon/temp1_input   temperature, thousandths of a degree
 *   hwmon/freq1_input   the chip's clock, hwmon/freq2_input its memory's, Hz
 *   gpu_busy_percent    how busy the chip is, mem_busy_percent its memory
 *   hwmon/power1_input  millionths of a watt
 * A name without an answer on this card is "not there" (-ENOENT). The fan isn't in this firmware's list.
 *
 * From the GTX 16 on a small processor on the card (the GSP) runs NVIDIA's firmware, and Nouveau of Linux 7.4 can't ask it for
 * any of this yet. The way is the one of NVIDIA's own open driver (the shared page, "RUSD") and of Mohamed Ahmed's patches for
 * Nouveau ("GSP telemetry via RUSD", dri-devel, July 2026): the firmware gets one page of our memory and a list of what to
 * write there every half second. Nothing is asked before somebody reads, and 10 seconds after the last reading it stops.
 * Places and numbers are those of firmware 570.144 (open-gpu-kernel-modules, cl00de.h and ctrl2080internal.h), so another
 * firmware isn't asked. When Linux has its own way, this file can go.
 */
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/workqueue.h>
#include "nouveau_drv.h"
#include <nvkm/subdev/gsp.h>
#include <nvkm/subdev/therm.h>

#define CTRL_PAGE 0x20800afe /* where the page is */
#define CTRL_POLL 0x20800aff /* what to write into it, and how often */
struct ctrl_page { u64 address; };
struct ctrl_poll { u64 what; u32 every_ms; };
enum { POLL_CLOCK = 1, POLL_PERF = 2, POLL_POWER = 8, POLL_THERMAL = 16, POLL_ALL = 27 };
enum { EVERY_MS = 500, IDLE_MS = 10000, FIRST_MS = 1500 /* what isn't there by then, this card doesn't have */ };

/* Every part starts with its time. 0: nothing there, all ones: being written just now, this and above: not one of these */
#define TIME_ODD 0xff00000000000000ull
enum { CLOCK, BUSY, HEAT, POWER_MEAN, POWER_NOW, PARTS };
static const struct { u16 at, words; } parts[PARTS] = { { 72, 2 }, { 112, 2 }, { 296, 1 }, { 368, 1 }, { 392, 1 } };

struct card {
	struct list_head entry;
	struct drm_device *drm;
	struct nvkm_gsp *gsp;
	struct nvkm_gsp_mem page;
	struct delayed_work idle;
	unsigned long read; /* when somebody last asked */
	unsigned long since; /* when the firmware began to write */
	bool on, broken, gone;
};
static LIST_HEAD(cards);
static DEFINE_MUTEX(lock);

ssize_t graft_card_extra(struct drm_device *drm, const char *name, char *buf, const char *text);
void graft_card_extra_stops(struct device *dev);

static int poll(struct card *c, u64 what, u32 every_ms)
{
	struct nvkm_gsp_object *o = &c->gsp->internal.device.subdevice;
	struct ctrl_poll *p = nvkm_gsp_rm_ctrl_get(o, CTRL_POLL, sizeof(*p));

	if (IS_ERR(p)) return PTR_ERR(p);
	p->what = what;
	p->every_ms = every_ms; /* 0: as before */
	return nvkm_gsp_rm_ctrl_wr(o, p);
}

static int start(struct card *c)
{
	struct nvkm_gsp_object *o = &c->gsp->internal.device.subdevice;
	struct ctrl_page *p;
	int i, r;

	BUILD_BUG_ON(sizeof(struct ctrl_poll) != 16);
	if (!c->page.data) {
		r = nvkm_gsp_mem_ctor(c->gsp, PAGE_SIZE, &c->page);
		if (r) return r;
		memset(c->page.data, 0, PAGE_SIZE);
		p = nvkm_gsp_rm_ctrl_get(o, CTRL_PAGE, sizeof(*p));
		if (IS_ERR(p)) return PTR_ERR(p);
		p->address = c->page.addr;
		r = nvkm_gsp_rm_ctrl_wr(o, p);
		if (!r) r = poll(c, 0, EVERY_MS);
		if (r) return r;
	}
	/* Nobody writes now. What stands there is from the last time */
	for (i = 0; i < PARTS; i++) WRITE_ONCE(*(u64 *)(c->page.data + parts[i].at), 0);
	dma_wmb();
	r = poll(c, POLL_ALL, 0);
	c->on = !r;
	c->since = jiffies;
	return r;
}

static void idle(struct work_struct *w)
{
	struct card *c = container_of(to_delayed_work(w), struct card, idle);
	unsigned long end;

	mutex_lock(&lock);
	end = c->read + msecs_to_jiffies(IDLE_MS);
	if (c->on && !c->gone) {
		if (time_before(jiffies, end)) schedule_delayed_work(&c->idle, end - jiffies);
		else if (poll(c, 0, 0)) c->broken = true;
		else c->on = false;
	}
	mutex_unlock(&lock);
}

/* One part in one piece, although the firmware may write at any moment */
static int copy(struct card *c, int part, u32 *out)
{
	const u8 *from = c->page.data + parts[part].at;
	u64 before;
	int try;

	for (try = 0; try < 100; try++, udelay(5)) {
		before = READ_ONCE(*(const u64 *)from);
		if (!before) return -ENODATA;
		if (before == U64_MAX) continue;
		if (before >= TIME_ODD) return -ENODATA;
		dma_rmb();
		memcpy(out, from + 8, parts[part].words * 4);
		dma_rmb();
		if (READ_ONCE(*(const u64 *)from) == before) return 0;
	}
	return -EAGAIN;
}

static int part_of(struct card *c, int part, u32 *out)
{
	int r;

	if (c->broken || !c->gsp->running) return -ENODATA;
	c->read = jiffies;
	if (!c->on) {
		r = start(c);
		if (r) {
			c->broken = true; /* asked once is enough, a firmware that says no keeps saying it */
			printk("graft: the card's firmware doesn't tell its temperature and clock (%d)\n", r);
			return -ENODATA;
		}
		schedule_delayed_work(&c->idle, msecs_to_jiffies(IDLE_MS));
	}
	while ((r = copy(c, part, out)) == -ENODATA && time_before(jiffies, c->since + msecs_to_jiffies(FIRST_MS))) msleep(20);
	c->read = jiffies;
	return r;
}

static void forget(void *data) /* the firmware is down by now, nobody writes into the page any more */
{
	struct card *c = data;

	mutex_lock(&lock);
	list_del(&c->entry);
	mutex_unlock(&lock);
	nvkm_gsp_mem_dtor(&c->page);
	kfree(c);
}

static struct card *card_of(struct drm_device *drm, struct nvkm_gsp *gsp)
{
	struct card *c;

	list_for_each_entry(c, &cards, entry) if (c->drm == drm) return c;
	c = kzalloc(sizeof(*c), GFP_KERNEL);
	if (!c) return NULL;
	c->drm = drm; c->gsp = gsp;
	INIT_DELAYED_WORK(&c->idle, idle);
	list_add(&c->entry, &cards);
	if (devm_add_action(drm->dev, forget, c)) { list_del(&c->entry); kfree(c); return NULL; }
	return c;
}

/* The driver is about to leave, and its firmware with it */
void graft_card_extra_stops(struct device *dev)
{
	struct card *c, *mine = NULL;

	mutex_lock(&lock);
	list_for_each_entry(c, &cards, entry) if (c->drm->dev == dev) mine = c;
	if (mine) {
		mine->gone = true;
		if (mine->on) poll(mine, 0, 0);
		mine->on = false;
	}
	mutex_unlock(&lock);
	if (mine) cancel_delayed_work_sync(&mine->idle);
}

ssize_t graft_card_extra(struct drm_device *drm, const char *name, char *buf, const char *text)
{
	static const struct { const char *name; u8 part, word; } names[] = {
		{ "hwmon/temp1_input", HEAT, 0 }, { "hwmon/freq1_input", CLOCK, 0 }, { "hwmon/freq2_input", CLOCK, 1 },
		{ "gpu_busy_percent", BUSY, 0 }, { "mem_busy_percent", BUSY, 1 }, { "hwmon/power1_input", POWER_NOW, 0 } };
	struct nouveau_drm *n = nouveau_drm(drm);
	struct nvkm_gsp *gsp = n->nvkm->gsp;
	struct nvkm_therm *therm = n->nvkm->therm;
	struct card *c;
	u32 v[2] = { 0 };
	int i, r;

	for (i = 0; i < ARRAY_SIZE(names) && strcmp(name, names[i].name); i++) ;
	if (i == ARRAY_SIZE(names) || text) return -ENOENT;

	if (!nvkm_gsp_rm(gsp)) { /* Nouveau runs the card by itself and reads the sensor */
		if (names[i].part != HEAT || !therm) return -ENOENT;
		r = nvkm_therm_temp_get(therm);
		return r < 0 ? -ENOENT : sysfs_emit(buf, "%d\n", r * 1000);
	}
	if (!gsp->rm || gsp->rm->api != r570_rm_tu102.api) return -ENOENT;

	mutex_lock(&lock);
	c = card_of(drm, gsp);
	if (!c || c->gone) r = -ENODEV;
	else {
		r = part_of(c, names[i].part, v);
		if (names[i].part == POWER_NOW && (r || !v[0])) r = part_of(c, POWER_MEAN, v) ? -ENODATA : v[0] ? 0 : -ENODATA;
	}
	mutex_unlock(&lock);
	if (r) return r == -ENODATA ? -ENOENT : r;

	switch (names[i].part) {
	case HEAT: return sysfs_emit(buf, "%lld\n", (s64)(s32)v[0] * 1000 >> 8); /* 24.8 */
	case CLOCK: return sysfs_emit(buf, "%llu\n", v[names[i].word] * 1000000ull);
	case BUSY: return sysfs_emit(buf, "%u\n", v[names[i].word]);
	}
	return sysfs_emit(buf, "%llu\n", v[0] * 1000ull);
}
