// SPDX-License-Identifier: GPL-2.0-only
/* Firmware files, the little buses and boxes around a card, and what a big graphics driver asks once */
#include <linux/pci.h>
#include <linux/firmware.h>
#include <linux/dma-mapping.h>
#include <linux/platform_device.h>
#include <linux/backlight.h>
#include <linux/hwmon.h>
#include <linux/i2c.h>
#include <linux/perf_event.h>
#include <linux/power_supply.h>
#include <linux/reboot.h>
#include <linux/ratelimit.h>
#include <linux/moduleparam.h>
#include <linux/slab.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/idr.h>
#include <asm/cpu_device_id.h>
#include <asm/topology.h>
#include <asm/cpu.h>
#include <asm/cpuid/api.h>
#include <graft/host.h>

/* ---- Firmware: files in system32\drivers\firmware. We ship only the list of countries and channels. ---- */

static char fw_path[100]; /* Linux's own option: firmware_class.path=D:/firmware looks there first. Without a drive's letter it counts from PawOS's folder */
#undef MODULE_PARAM_PREFIX
#define MODULE_PARAM_PREFIX "firmware_class."
module_param_string(path, fw_path, sizeof(fw_path), 0);
/* Two files of 28 and 63 MB serve all newer NVIDIA chips. Linux links to them from every chip's folder, NT's drives have no such links */
static const char *fw_other_name(const char *name, char *to, size_t n)
{
	const char *file = strstr(name, "/gsp/gsp-");
	const char *home = !file || strncmp(name, "nvidia/", 7) ? NULL : !strncmp(name + 7, "tu", 2) ? "nvidia/tu102" : "nvidia/ga102";
	if (!home || !strncmp(name, home, strlen(home)) || snprintf(to, n, "%s%s", home, file) >= n) return NULL;
	return to;
}
int firmware_request_nowarn(const struct firmware **out, const char *name, struct device *d)
{
	const char *other;
	char there[120];
	struct firmware *f;
	char path[200];
	void *data;
	int e = -1;

	*out = NULL;
	if (strstr(name, "..") || snprintf(path, sizeof(path), "system32/drivers/firmware/%s", name) >= sizeof(path)) return -EINVAL;
	f = kzalloc(sizeof(*f), GFP_KERNEL);
	if (!f) return -ENOMEM;
	if (*fw_path) {
		char own[220];
		if (snprintf(own, sizeof(own), strchr(fw_path, ':') ? "/??/%s/%s" : "%s/%s", fw_path, name) < sizeof(own)) e = host_file_read(own, &data, &f->size);
	}
	if (e == -1) e = host_file_read(path, &data, &f->size);
	if (e == -1 && (other = fw_other_name(name, there, sizeof(there)))) { kfree(f); return firmware_request_nowarn(out, other, d); }
	if (e) { kfree(f); return e == -2 ? -ENOMEM : -ENOENT; }
	f->data = f->priv = data;
	*out = f;
	return 0;
}
int request_firmware(const struct firmware **out, const char *name, struct device *d)
{
	int err = firmware_request_nowarn(out, name, d);
	if (err) printk("graft: needs the file system32\\drivers\\firmware\\%s (%d)\n", name, err);
	return err;
}
int request_firmware_direct(const struct firmware **out, const char *name, struct device *d) { return firmware_request_nowarn(out, name, d); }
/* "Tell me when you have it": looked for by a worker, as in Linux, because it is often asked where nobody may wait */
struct fw_later { struct work_struct work; char name[120]; bool quiet; struct device *dev; void *ctx; void (*then)(const struct firmware *, void *); };
static void fw_later(struct work_struct *w)
{
	struct fw_later *l = container_of(w, struct fw_later, work);
	const struct firmware *f;
	if (l->quiet ? firmware_request_nowarn(&f, l->name, l->dev) : request_firmware(&f, l->name, l->dev)) f = NULL;
	l->then(f, l->ctx);
	put_device(l->dev);
	kfree(l);
}
static int ask_later(bool quiet, const char *name, struct device *d, gfp_t gfp, void *ctx, void (*then)(const struct firmware *, void *))
{
	struct fw_later *l = kzalloc(sizeof(*l), gfp);
	if (!l) return -ENOMEM;
	if (strscpy(l->name, name) < 0) { kfree(l); return -EINVAL; }
	l->quiet = quiet;
	l->dev = get_device(d);
	l->ctx = ctx;
	l->then = then;
	INIT_WORK(&l->work, fw_later);
	schedule_work(&l->work);
	return 0;
}
int request_firmware_nowait(struct module *m, bool uevent, const char *name, struct device *d, gfp_t gfp, void *ctx, void (*then)(const struct firmware *, void *)) { return ask_later(false, name, d, gfp, ctx, then); }
int firmware_request_nowait_nowarn(struct module *m, const char *name, struct device *d, gfp_t gfp, void *ctx, void (*then)(const struct firmware *, void *)) { return ask_later(true, name, d, gfp, ctx, then); }
void release_firmware(const struct firmware *f) { if (f) { host_free(f->priv); kfree(f); } }

/* ---- DMA promises ---- */

int dma_set_mask(struct device *d, u64 mask) { if (!d->dma_mask) return -EIO; *d->dma_mask = mask; return 0; }
int dma_set_coherent_mask(struct device *d, u64 mask) { d->coherent_dma_mask = mask; return 0; }
bool dma_addressing_limited(struct device *d) { return dma_get_mask(d) < DMA_BIT_MASK(44); } /* the page allocator never goes higher */
dma_addr_t dma_map_resource(struct device *d, phys_addr_t a, size_t n, enum dma_data_direction dir, unsigned long attrs) { return a; }
void dma_unmap_resource(struct device *d, dma_addr_t a, size_t n, enum dma_data_direction dir, unsigned long attrs) { }
int page_is_ram(unsigned long pfn) { return host_is_ram(pfn); }

/* ---- I2C: the thin wires to the monitor. The lock is the mutex every device has. ---- */

static void i2c_lock(struct i2c_adapter *a, unsigned int f) { mutex_lock(&a->dev.mutex); }
static int i2c_trylock(struct i2c_adapter *a, unsigned int f) { return mutex_trylock(&a->dev.mutex); }
static void i2c_unlock(struct i2c_adapter *a, unsigned int f) { mutex_unlock(&a->dev.mutex); }
static const struct i2c_lock_operations i2c_locks = { .lock_bus = i2c_lock, .trylock_bus = i2c_trylock, .unlock_bus = i2c_unlock };
static void i2c_release(struct device *d) { complete(&to_i2c_adapter(d)->dev_released); }
static const struct device_type i2c_type = { .name = "i2c", .release = i2c_release };
static DEFINE_IDA(i2c_numbers);

static int i2c_add(struct i2c_adapter *a, int first)
{
	int nr = ida_alloc_min(&i2c_numbers, first, GFP_KERNEL);
	if (nr < 0) return nr;
	a->nr = nr;
	if (!a->lock_ops) a->lock_ops = &i2c_locks;
	if (!a->timeout) a->timeout = HZ;
	mutex_init(&a->userspace_clients_lock);
	INIT_LIST_HEAD(&a->userspace_clients);
	dev_set_name(&a->dev, "i2c-%d", nr);
	a->dev.type = &i2c_type;
	return device_register(&a->dev);
}
int i2c_add_adapter(struct i2c_adapter *a) { return i2c_add(a, 0); }
int i2c_add_numbered_adapter(struct i2c_adapter *a) { return i2c_add(a, a->nr < 0 ? 0 : a->nr); }
void i2c_del_adapter(struct i2c_adapter *a)
{
	if (a->dev.type != &i2c_type) return; /* never added */
	init_completion(&a->dev_released);
	device_unregister(&a->dev);
	wait_for_completion(&a->dev_released);
	ida_free(&i2c_numbers, a->nr);
	memset(&a->dev, 0, sizeof(a->dev));
}
static void i2c_gone(void *a) { i2c_del_adapter(a); }
int devm_i2c_add_adapter(struct device *d, struct i2c_adapter *a) { int r = i2c_add_adapter(a); return r ? r : devm_add_action_or_reset(d, i2c_gone, a); }
int i2c_transfer(struct i2c_adapter *a, struct i2c_msg *m, int n)
{
	int r, try;
	if (!a->algo || !a->algo->xfer) return -EOPNOTSUPP;
	if (!a->lock_ops) return a->algo->xfer(a, m, n);
	i2c_lock_bus(a, I2C_LOCK_SEGMENT);
	for (try = 0; (r = a->algo->xfer(a, m, n)) == -EAGAIN && try < a->retries; try++) ;
	i2c_unlock_bus(a, I2C_LOCK_SEGMENT);
	return r;
}

/* ---- Boxes around the card. kernel/door.c hands what is in them to programs such as Overpaw. ---- */

void graft_card_files(struct device *d, const struct attribute *one, const struct attribute_group *g, bool hwmon);
void graft_card_files_gone(struct device *d, const struct attribute *one);
/* The text of such a file: one page, which starts at a page. See kernel/include/linux/sysfs.h */
int graft_sysfs_emit(char *buf, const char *fmt, ...)
{
	va_list a;
	int n;
	if (WARN(!buf || offset_in_page(buf), "sysfs_emit: not a whole page\n")) return 0;
	va_start(a, fmt); n = vscnprintf(buf, PAGE_SIZE, fmt, a); va_end(a);
	return n;
}
int graft_sysfs_emit_at(char *buf, int at, const char *fmt, ...)
{
	va_list a;
	int n;
	if (WARN(!buf || offset_in_page(buf) || at < 0 || at >= PAGE_SIZE, "sysfs_emit_at: not inside the page\n")) return 0;
	va_start(a, fmt); n = vscnprintf(buf + at, PAGE_SIZE - at, fmt, a); va_end(a);
	return n;
}

struct sensor { struct device_attribute da; const struct hwmon_ops *ops; enum hwmon_sensor_types type; u32 what; int channel; bool text; char name[36]; };
struct box { struct device dev; struct sensor *sensors; struct attribute **list; struct attribute_group group; };
static void box_release(struct device *d)
{
	struct box *b = container_of(d, struct box, dev);
	kfree(b->sensors);
	kfree(b->list);
	kfree(b);
}
static struct device *box_new(struct device *p, const char *name, void *data)
{
	struct box *b = kzalloc(sizeof(*b), GFP_KERNEL);
	struct device *d;
	if (!b) return ERR_PTR(-ENOMEM);
	d = &b->dev;
	d->parent = p;
	d->release = box_release;
	dev_set_name(d, "%s", name);
	dev_set_drvdata(d, data);
	if (device_register(d)) { put_device(d); return ERR_PTR(-ENOMEM); }
	return d;
}
struct device *hwmon_device_register_with_groups(struct device *p, const char *name, void *data, const struct attribute_group **g)
{
	struct device *d = box_new(p, name, data);
	if (IS_ERR(d)) return d;
	for (; g && *g; g++) graft_card_files(d, NULL, *g, true);
	return d;
}

/* The newer way: a driver says which sensors it has as bits, and answers by number. Linux makes the same small files out of that, and so do we.
 * The words stand in the order of the enums in linux/hwmon.h; "%d" is the sensor's number */
#define WORDS(...) (const char *const []) { __VA_ARGS__, NULL }
static const struct { int from; const char *const *word; } sensor_words[hwmon_max] = {
	[hwmon_chip] = { 0, WORDS("temp_reset_history", "in_reset_history", "curr_reset_history", "power_reset_history", "", "update_interval", "update_interval_us", "alarms", "samples",
		"curr_samples", "in_samples", "power_samples", "temp_samples", "beep_enable") },
	[hwmon_temp] = { 1, WORDS("temp%d_enable", "temp%d_input", "temp%d_type", "temp%d_lcrit", "temp%d_lcrit_hyst", "temp%d_min", "temp%d_min_hyst", "temp%d_max", "temp%d_max_hyst",
		"temp%d_crit", "temp%d_crit_hyst", "temp%d_emergency", "temp%d_emergency_hyst", "temp%d_alarm", "temp%d_lcrit_alarm", "temp%d_min_alarm", "temp%d_max_alarm",
		"temp%d_crit_alarm", "temp%d_emergency_alarm", "temp%d_fault", "temp%d_offset", "temp%d_label", "temp%d_lowest", "temp%d_highest", "temp%d_reset_history",
		"temp%d_rated_min", "temp%d_rated_max", "temp%d_beep") },
	[hwmon_in] = { 0, WORDS("in%d_enable", "in%d_input", "in%d_min", "in%d_max", "in%d_lcrit", "in%d_crit", "in%d_lemergency", "in%d_emergency", "in%d_average", "in%d_lowest", "in%d_highest",
		"in%d_reset_history", "in%d_label", "in%d_alarm", "in%d_min_alarm", "in%d_max_alarm", "in%d_lcrit_alarm", "in%d_crit_alarm", "in%d_lemergency_alarm",
		"in%d_emergency_alarm", "in%d_rated_min", "in%d_rated_max", "in%d_beep", "in%d_fault") },
	[hwmon_curr] = { 1, WORDS("curr%d_enable", "curr%d_input", "curr%d_min", "curr%d_max", "curr%d_lcrit", "curr%d_crit", "curr%d_emergency", "curr%d_average", "curr%d_lowest", "curr%d_highest",
		"curr%d_reset_history", "curr%d_label", "curr%d_alarm", "curr%d_min_alarm", "curr%d_max_alarm", "curr%d_lcrit_alarm", "curr%d_crit_alarm", "curr%d_emergency_alarm",
		"curr%d_rated_min", "curr%d_rated_max", "curr%d_beep") },
	[hwmon_power] = { 1, WORDS("power%d_enable", "power%d_average", "power%d_average_interval", "power%d_average_interval_max", "power%d_average_interval_min", "power%d_average_highest",
		"power%d_average_lowest", "power%d_average_max", "power%d_average_min", "power%d_input", "power%d_input_highest", "power%d_input_lowest", "power%d_reset_history",
		"power%d_accuracy", "power%d_cap", "power%d_cap_hyst", "power%d_cap_max", "power%d_cap_min", "power%d_min", "power%d_max", "power%d_crit", "power%d_lcrit",
		"power%d_label", "power%d_alarm", "power%d_cap_alarm", "power%d_min_alarm", "power%d_max_alarm", "power%d_lcrit_alarm", "power%d_crit_alarm", "power%d_rated_min",
		"power%d_rated_max") },
	[hwmon_energy] = { 1, WORDS("energy%d_enable", "energy%d_input", "energy%d_label") },
	[hwmon_energy64] = { 1, WORDS("energy%d_enable", "energy%d_input", "energy%d_label") },
	[hwmon_humidity] = { 1, WORDS("humidity%d_enable", "humidity%d_input", "humidity%d_label", "humidity%d_min", "humidity%d_min_hyst", "humidity%d_max", "humidity%d_max_hyst",
		"humidity%d_alarm", "humidity%d_fault", "humidity%d_rated_min", "humidity%d_rated_max", "humidity%d_min_alarm", "humidity%d_max_alarm") },
	[hwmon_fan] = { 1, WORDS("fan%d_enable", "fan%d_input", "fan%d_label", "fan%d_min", "fan%d_max", "fan%d_div", "fan%d_pulses", "fan%d_target", "fan%d_alarm", "fan%d_min_alarm",
		"fan%d_max_alarm", "fan%d_fault", "fan%d_beep") },
	[hwmon_pwm] = { 1, WORDS("pwm%d", "pwm%d_enable", "pwm%d_mode", "pwm%d_freq", "pwm%d_auto_channels_temp") },
	[hwmon_intrusion] = { 0, WORDS("intrusion%d_alarm", "intrusion%d_beep") },
};
static ssize_t sensor_show(struct device *d, struct device_attribute *a, char *buf)
{
	struct sensor *s = container_of(a, struct sensor, da);
	const char *text = NULL;
	long val = 0;
	int r;
	if (s->text) {
		r = s->ops->read_string ? s->ops->read_string(d, s->type, s->what, s->channel, &text) : -EOPNOTSUPP;
		return r < 0 ? r : sysfs_emit(buf, "%s\n", text ? text : "");
	}
	r = s->ops->read ? s->ops->read(d, s->type, s->what, s->channel, &val) : -EOPNOTSUPP;
	return r < 0 ? r : sysfs_emit(buf, "%ld\n", val);
}
static ssize_t sensor_store(struct device *d, struct device_attribute *a, const char *buf, size_t n)
{
	struct sensor *s = container_of(a, struct sensor, da);
	long val;
	int r = kstrtol(buf, 10, &val);
	if (!r) r = s->ops->write ? s->ops->write(d, s->type, s->what, s->channel, val) : -EOPNOTSUPP;
	return r < 0 ? r : n;
}
/* s NULL: only count */
static int sensors_of(const struct hwmon_chip_info *i, void *data, struct sensor *s, struct attribute **list)
{
	const struct hwmon_channel_info *const *c;
	int n = 0, channel, bit;
	for (c = i->info; *c; c++) {
		const char *const *word = (*c)->type < hwmon_max ? sensor_words[(*c)->type].word : NULL;
		for (channel = 0; word && (*c)->config[channel]; channel++)
			for (bit = 0; word[bit]; bit++) {
				umode_t mode;
				if (!((*c)->config[channel] & BIT(bit)) || !word[bit][0]) continue;
				mode = i->ops->visible ? i->ops->visible : i->ops->is_visible ? i->ops->is_visible(data, (*c)->type, bit, channel) : 0;
				if (!mode) continue;
				if (s) {
					snprintf(s[n].name, sizeof(s[n].name), word[bit], channel + sensor_words[(*c)->type].from);
					s[n].ops = i->ops; s[n].type = (*c)->type; s[n].what = bit; s[n].channel = channel;
					s[n].text = strstr(word[bit], "_label") != NULL;
					s[n].da.attr.name = s[n].name; s[n].da.attr.mode = mode;
					s[n].da.show = sensor_show; s[n].da.store = sensor_store;
					list[n] = &s[n].da.attr;
				}
				n++;
			}
	}
	return n;
}
struct device *hwmon_device_register_with_info(struct device *p, const char *name, void *data, const struct hwmon_chip_info *i, const struct attribute_group **g)
{
	struct device *d = hwmon_device_register_with_groups(p, name, data, g);
	struct box *b;
	int n;
	if (IS_ERR(d) || !i || !i->ops || !i->info) return d;
	b = container_of(d, struct box, dev);
	n = sensors_of(i, data, NULL, NULL);
	if (!n) return d;
	b->sensors = kcalloc(n, sizeof(*b->sensors), GFP_KERNEL);
	b->list = kcalloc(n + 1, sizeof(*b->list), GFP_KERNEL);
	if (!b->sensors || !b->list) { hwmon_device_unregister(d); return ERR_PTR(-ENOMEM); }
	sensors_of(i, data, b->sensors, b->list);
	b->group.attrs = b->list;
	graft_card_files(d, NULL, &b->group, true);
	return d;
}
void hwmon_device_unregister(struct device *d) { if (IS_ERR_OR_NULL(d)) return; graft_card_files_gone(d, NULL); device_unregister(d); }

static void backlight_release(struct device *d) { kfree(to_backlight_device(d)); }
struct backlight_device *backlight_device_register(const char *name, struct device *p, void *data, const struct backlight_ops *ops, const struct backlight_properties *props)
{
	struct backlight_device *b = kzalloc(sizeof(*b), GFP_KERNEL);
	if (!b) return ERR_PTR(-ENOMEM);
	mutex_init(&b->update_lock);
	mutex_init(&b->ops_lock);
	if (props) b->props = *props;
	b->ops = ops;
	b->dev.parent = p;
	b->dev.release = backlight_release;
	dev_set_name(&b->dev, "%s", name);
	dev_set_drvdata(&b->dev, data);
	if (device_register(&b->dev)) { put_device(&b->dev); return ERR_PTR(-ENOMEM); }
	return b;
}
void backlight_device_unregister(struct backlight_device *b)
{
	if (!b) return;
	mutex_lock(&b->ops_lock);
	b->ops = NULL;
	mutex_unlock(&b->ops_lock);
	device_unregister(&b->dev);
}
static void backlight_gone(void *b) { backlight_device_unregister(b); }
struct backlight_device *devm_backlight_device_register(struct device *d, const char *name, struct device *p, void *data, const struct backlight_ops *ops, const struct backlight_properties *props)
{
	struct backlight_device *b = backlight_device_register(name, p, data, ops, props);
	int r = IS_ERR(b) ? 0 : devm_add_action_or_reset(d, backlight_gone, b);
	return r ? ERR_PTR(r) : b;
}

/* Devices without a bus: a driver brings one along itself, and both meet by name */
static int platform_same(struct device *d, const struct device_driver *drv) { return !strcmp(to_platform_device(d)->name, drv->name); }
static int platform_probe_one(struct device *d) { struct platform_driver *p = to_platform_driver(d->driver); return p->probe ? p->probe(to_platform_device(d)) : 0; }
static void platform_remove_one(struct device *d) { struct platform_driver *p = to_platform_driver(d->driver); if (p->remove) p->remove(to_platform_device(d)); }
const struct bus_type platform_bus_type = { .name = "platform", .match = platform_same, .probe = platform_probe_one, .remove = platform_remove_one };
static int __init platform_start(void) { return bus_register(&platform_bus_type); }
core_initcall(platform_start);
void graft_platform_end(void) { bus_unregister(&platform_bus_type); } /* after every driver has left */
int __platform_driver_register(struct platform_driver *p, struct module *owner, const char *name) { p->driver.owner = owner; p->driver.bus = &platform_bus_type; return driver_register(&p->driver); }
void platform_driver_unregister(struct platform_driver *p) { driver_unregister(&p->driver); }

static void platform_release(struct device *d) { struct platform_device *p = to_platform_device(d); kfree(p->name); kfree(p); }
struct platform_device *platform_device_register_full(const struct platform_device_info *i)
{
	struct platform_device *p = kzalloc(sizeof(*p), GFP_KERNEL);
	if (!p || !(p->name = kstrdup(i->name, GFP_KERNEL))) { kfree(p); return ERR_PTR(-ENOMEM); }
	p->id = i->id;
	p->platform_dma_mask = i->dma_mask ? i->dma_mask : DMA_BIT_MASK(32);
	p->dev.dma_mask = &p->platform_dma_mask;
	p->dev.coherent_dma_mask = p->platform_dma_mask;
	p->dev.parent = i->parent;
	p->dev.bus = &platform_bus_type;
	p->dev.release = platform_release;
	dev_set_name(&p->dev, i->id < 0 ? "%s" : "%s.%d", i->name, i->id);
	if (device_register(&p->dev)) { put_device(&p->dev); return ERR_PTR(-ENOMEM); }
	return p;
}

/* The same in steps */
struct platform_device *platform_device_alloc(const char *name, int id)
{
	struct platform_device *p = kzalloc(sizeof(*p), GFP_KERNEL);
	if (!p || !(p->name = kstrdup(name, GFP_KERNEL))) { kfree(p); return NULL; }
	p->id = id;
	p->platform_dma_mask = DMA_BIT_MASK(32);
	p->dev.dma_mask = &p->platform_dma_mask;
	p->dev.coherent_dma_mask = p->platform_dma_mask;
	device_initialize(&p->dev);
	p->dev.bus = &platform_bus_type;
	p->dev.release = platform_release;
	return p;
}
int platform_device_add(struct platform_device *p) { int r = dev_set_name(&p->dev, p->id < 0 ? "%s" : "%s.%d", p->name, p->id); return r ? r : device_add(&p->dev); }
void platform_device_put(struct platform_device *p) { if (!IS_ERR_OR_NULL(p)) put_device(&p->dev); }

/* The little text files in which a driver describes its card. There is no sysfs; for graphics cards kernel/door.c keeps
 * a list of them for Overpaw, for all others nobody reads them */
void __weak graft_card_files(struct device *d, const struct attribute *one, const struct attribute_group *g, bool hwmon) { }
void __weak graft_card_files_gone(struct device *d, const struct attribute *one) { }
int device_create_file(struct device *d, const struct device_attribute *a) { if (a) graft_card_files(d, &a->attr, NULL, false); return 0; }
void device_remove_file(struct device *d, const struct device_attribute *a) { if (a) graft_card_files_gone(d, &a->attr); }
int devm_device_add_group(struct device *d, const struct attribute_group *g) { graft_card_files(d, NULL, g, false); return 0; }
struct device_link *device_link_add(struct device *user, struct device *used, u32 flags) { return NULL; }
void device_link_del(struct device_link *l) { }
/* Counters for Linux's perf tool: taken, and never asked, because there is no such tool here. xe doesn't start without a yes */
int perf_pmu_register(struct pmu *p, const char *name, int type) { return 0; }
int perf_pmu_unregister(struct pmu *p) { return 0; }
void perf_event_update_userpage(struct perf_event *e) { }
#ifdef CONFIG_POWER_SUPPLY
int power_supply_is_system_supplied(void) { return 1; } /* NODS: a laptop on battery should say 0 */
#endif

/* ---- The computer as a whole ---- */

enum system_states system_state = SYSTEM_RUNNING;
unsigned int __num_cores_per_package = 1;
void emergency_restart(void) { host_power(1); }
void orderly_poweroff(bool force) { host_power(0); } /* the card is about to melt, says the driver */
void add_taint(unsigned int flag, enum lockdep_ok ok) { }
int __printk_ratelimit(const char *fn) { static DEFINE_RATELIMIT_STATE(limit, 5 * HZ, 10); return ___ratelimit(&limit, fn); }
const struct x86_cpu_id *x86_match_cpu(const struct x86_cpu_id *m)
{
	const struct cpuinfo_x86 *c = &boot_cpu_data;
	for (; m->flags & X86_CPU_ID_FLAG_ENTRY_VALID; m++)
		if ((m->vendor == X86_VENDOR_ANY || m->vendor == c->x86_vendor) && (m->family == X86_FAMILY_ANY || m->family == c->x86) &&
		    (m->model == X86_MODEL_ANY || m->model == c->x86_model) && (m->steppings == X86_STEPPING_ANY || BIT(c->x86_stepping) & m->steppings) &&
		    (m->feature == X86_FEATURE_ANY || cpu_has(c, m->feature))) return m;
	return NULL;
}
struct cpumask __cpu_online_mask, __cpu_possible_mask, __cpu_present_mask;
atomic_t __num_online_cpus;
unsigned int nr_cpu_ids = NR_CPUS;
void graft_cpu_init(void)
{
	int i, n = min(host_cpu_count(), NR_CPUS);
	struct cpuinfo_x86 *c = &boot_cpu_data;
	u32 a, b, x, d;
	for (i = 0; i < n; i++) { cpumask_set_cpu(i, &__cpu_online_mask); cpumask_set_cpu(i, &__cpu_possible_mask); cpumask_set_cpu(i, &__cpu_present_mask); }
	atomic_set(&__num_online_cpus, n);
	cpuid(0, &a, &b, &x, &d);
	c->x86_vendor = b == 0x68747541 ? X86_VENDOR_AMD : b == 0x756e6547 ? X86_VENDOR_INTEL : b == 0x6f677948 ? X86_VENDOR_HYGON : X86_VENDOR_UNKNOWN;
	cpuid(1, &a, &b, &x, &d);
	c->x86 = x86_family(a);
	c->x86_model = x86_model(a);
	c->x86_stepping = x86_stepping(a);
	/* Without this one a driver empties every processor's whole cache where a few lines would do */
	if (d & BIT(19)) { c->x86_clflush_size = ((b >> 8) & 0xff) * 8; set_cpu_cap(c, X86_FEATURE_CLFLUSH); }
	/* AMD's driver must know when its card is lent to a virtual machine. A Radeon inside the processor would
	 * otherwise take the lender's memory addresses for ours, and write over our own memory. */
	if (x & BIT(31)) set_cpu_cap(c, X86_FEATURE_HYPERVISOR);
	__num_cores_per_package = host_cpu_count();
}

loff_t default_llseek(struct file *f, loff_t o, int w) { return f->f_pos; }
ssize_t simple_read_from_buffer(void __user *to, size_t count, loff_t *at, const void *from, size_t have)
{
	if (*at < 0) return -EINVAL;
	if (*at >= have || !count) return 0;
	count = min_t(size_t, count, have - *at);
	memcpy((void __force *)to, from + *at, count);
	*at += count;
	return count;
}

/* Counting bits. Linux calls these from inside a line of assembler and tells the compiler that only the result changes.
 * So they must put back every register they use. lib/hweight.c doesn't, on Linux a PC never uses that one. */
#define TIDY __attribute__((no_caller_saved_registers, used, optimize("no-tree-vectorize")))
TIDY unsigned int __sw_hweight32(unsigned int w)
{
	w -= (w >> 1) & 0x55555555;
	w = (w & 0x33333333) + ((w >> 2) & 0x33333333);
	w = (w + (w >> 4)) & 0x0f0f0f0f;
	return (w * 0x01010101) >> 24;
}
TIDY unsigned long __sw_hweight64(__u64 w)
{
	w -= (w >> 1) & 0x5555555555555555ull;
	w = (w & 0x3333333333333333ull) + ((w >> 2) & 0x3333333333333333ull);
	w = (w + (w >> 4)) & 0x0f0f0f0f0f0f0f0full;
	return (w * 0x0101010101010101ull) >> 56;
}

/* A text from a program, at most n bytes with its end */
long strncpy_from_user(char *to, const char __user *from, long n)
{
	long i;
	for (i = 0; i < n; i++) {
		if (copy_from_user(to + i, from + i, 1)) return -EFAULT;
		if (!to[i]) return i;
	}
	return n;
}
