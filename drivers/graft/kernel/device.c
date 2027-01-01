// SPDX-License-Identifier: GPL-2.0-only
/*
 * Devices, the PCI bus and the few pieces of Linux's file world that drivers expect to exist.
 * NT finds the cards and hands them in; there is no sysfs and there are no device files.
 */
#include <linux/device.h>
#include <linux/pci.h>
#include <linux/fs.h>
#include <linux/fs_context.h>
#include <linux/pseudo_fs.h>
#include <linux/mount.h>
#include <linux/file.h>
#include <linux/cdev.h>
#include <linux/shmem_fs.h>
#include <linux/pagemap.h>
#include <linux/component.h>
#include <linux/device/faux.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <graft/host.h>

int devres_release_all(struct device *dev);

/* ---- Devices ---- */

static void device_release(struct kobject *k)
{
	struct device *d = kobj_to_dev(k);
	devres_release_all(d);
	if (d->release) d->release(d);
	else if (d->type && d->type->release) d->type->release(d);
	else if (d->class && d->class->dev_release) d->class->dev_release(d);
}
static const struct kobj_type device_ktype = { .release = device_release };

void device_initialize(struct device *d)
{
	kobject_init(&d->kobj, &device_ktype);
	mutex_init(&d->mutex);
	spin_lock_init(&d->devres_lock);
	INIT_LIST_HEAD(&d->devres_head);
	INIT_LIST_HEAD(&d->dma_pools);
}
int dev_set_name(struct device *d, const char *fmt, ...)
{
	va_list a;
	int r;
	va_start(a, fmt); r = kobject_set_name_vargs(&d->kobj, fmt, a); va_end(a);
	return r;
}
struct device *get_device(struct device *d) { if (d) kobject_get(&d->kobj); return d; }
void put_device(struct device *d) { if (d) kobject_put(&d->kobj); }
int graft_bus_add(struct device *d); /* bus.c */
void graft_bus_del(struct device *d);
int device_add(struct device *d)
{
	int err;
	get_device(d);
	if (d->parent) get_device(d->parent);
	d->kobj.state_in_sysfs = 1; /* that's how device_is_registered() asks. Without it USB never tells a driver that its gadget is gone */
	err = graft_bus_add(d);
	if (err) { d->kobj.state_in_sysfs = 0; put_device(d->parent); put_device(d); }
	return err;
}
void device_del(struct device *d) { struct device *p = d->parent; graft_bus_del(d); d->kobj.state_in_sysfs = 0; put_device(d); put_device(p); }
int device_register(struct device *d) { device_initialize(d); return device_add(d); }
void device_unregister(struct device *d) { device_del(d); put_device(d); }
const char *dev_driver_string(const struct device *d) { return d->driver ? d->driver->name : d->bus ? d->bus->name : d->class ? d->class->name : ""; }

/* Drivers without any hardware */
static void faux_release(struct device *d) { kfree(container_of(d, struct faux_device, dev)); }
struct faux_device *faux_device_create(const char *name, struct device *parent, const struct faux_device_ops *ops)
{
	struct faux_device *f = kzalloc(sizeof(*f), GFP_KERNEL);
	if (!f) return NULL;
	device_initialize(&f->dev);
	f->dev.release = faux_release;
	f->dev.parent = parent;
	dev_set_name(&f->dev, "%s", name);
	if (device_add(&f->dev)) { put_device(&f->dev); return NULL; }
	if (!ops || !ops->probe || !ops->probe(f)) return f;
	device_unregister(&f->dev);
	return NULL;
}
void faux_device_destroy(struct faux_device *f) { if (f) device_unregister(&f->dev); }

struct class *class_create(const char *name) { struct class *c = kzalloc(sizeof(*c), GFP_KERNEL); if (!c) return ERR_PTR(-ENOMEM); c->name = name; return c; }
void class_destroy(const struct class *c) { kfree(c); }
int class_create_file_ns(const struct class *c, const struct class_attribute *a, const struct ns_common *ns) { return 0; }
void class_remove_file_ns(const struct class *c, const struct class_attribute *a, const struct ns_common *ns) { }
ssize_t show_class_attr_string(const struct class *c, const struct class_attribute *a, char *b) { return 0; }
int component_add(struct device *d, const struct component_ops *o) { return 0; }
void component_del(struct device *d, const struct component_ops *o) { }
void platform_device_unregister(struct platform_device *d) { if (!IS_ERR_OR_NULL(d)) device_unregister(&d->dev); }
int kobject_uevent(struct kobject *k, enum kobject_action a) { return 0; } /* nobody listens */
int kobject_uevent_env(struct kobject *k, enum kobject_action a, char *env[]) { return 0; }


static void dev_say(const struct device *d, const char *kind, struct va_format *v)
{
	if (d) printk("%s%s %s: %pV", kind, dev_driver_string(d), dev_name(d), v); else printk("%s(no device): %pV", kind, v);
}
#define SAY(fn, kind) void fn(const struct device *d, const char *fmt, ...) \
	{ struct va_format v; va_list a; va_start(a, fmt); v.fmt = fmt; v.va = &a; dev_say(d, kind, &v); va_end(a); }
SAY(_dev_emerg, KERN_EMERG) SAY(_dev_crit, KERN_CRIT) SAY(_dev_err, KERN_ERR) SAY(_dev_warn, KERN_WARNING) SAY(_dev_info, KERN_INFO) SAY(_dev_notice, KERN_NOTICE)
void _dev_printk(const char *level, const struct device *d, const char *fmt, ...)
	{ struct va_format v; va_list a; va_start(a, fmt); v.fmt = fmt; v.va = &a; dev_say(d, level, &v); va_end(a); }
int dev_err_probe(const struct device *d, int err, const char *fmt, ...)
	{ struct va_format v; va_list a; va_start(a, fmt); v.fmt = fmt; v.va = &a; dev_say(d, KERN_ERR, &v); va_end(a); return err; }

/* ---- PCI: one bus, and only the cards NT gave us ---- */

const struct bus_type pci_bus_type = { .name = "pci" };
struct resource ioport_resource = { .name = "ports", .end = 0xffff, .flags = IORESOURCE_IO };
struct resource iomem_resource = { .name = "memory", .end = -1, .flags = IORESOURCE_MEM };
static LIST_HEAD(pci_drivers); /* chained through driver.owner's neighbour, see below */
struct pci_drv { struct list_head link; struct pci_driver *drv; };

int __pci_register_driver(struct pci_driver *drv, struct module *m, const char *name)
{
	struct pci_drv *e = kzalloc(sizeof(*e), GFP_KERNEL);
	if (!e) return -ENOMEM;
	drv->driver.name = drv->name;
	drv->driver.bus = &pci_bus_type;
	e->drv = drv;
	list_add_tail(&e->link, &pci_drivers);
	return 0;
}
void pci_unregister_driver(struct pci_driver *drv)
{
	struct pci_drv *e, *n;
	list_for_each_entry_safe(e, n, &pci_drivers, link) if (e->drv == drv) { list_del(&e->link); kfree(e); }
}

const struct pci_device_id *pci_match_id(const struct pci_device_id *id, struct pci_dev *p)
{
	for (; id && (id->vendor || id->subvendor || id->class_mask); id++)
		if ((id->vendor == PCI_ANY_ID || id->vendor == p->vendor) && (id->device == PCI_ANY_ID || id->device == p->device) &&
		    (id->subvendor == PCI_ANY_ID || id->subvendor == p->subsystem_vendor) &&
		    (id->subdevice == PCI_ANY_ID || id->subdevice == p->subsystem_device) && !((id->class ^ p->class) & id->class_mask))
			return id;
	return NULL;
}

struct pci_bus *graft_pci_bus(int nr);
struct pci_dev *graft_pci_find(int bus, unsigned int devfn);
struct pci_dev *graft_pci_new(struct pci_bus *b, unsigned int devfn);
void graft_pci_setup(struct pci_dev *d);
void graft_rom_from_firmware(struct pci_dev *d);

/* A graphics driver has more to do here, see drm.c */
__weak void graft_card_runs(struct pci_dev *p) { }
__weak void graft_card_leaves(struct pci_dev *p) { }
/* Who answers graft_card_extra (door.c) may have something running on the card */
__weak void graft_card_extra_stops(struct device *dev) { }

/* Finds the Linux driver for a card and starts it. Returns the device or an error pointer. */
struct pci_dev *graft_pci_probe(const struct kpi_pci_info *in, void **early)
{
	struct pci_dev *p = graft_pci_find(in->bus, in->devfn);
	struct pci_drv *e;
	int i, err = -ENODEV;

	if (!p) { /* NT knows a card that the bus itself doesn't show us */
		p = graft_pci_new(graft_pci_bus(in->bus), in->devfn);
		if (!p) return ERR_PTR(-ENOMEM);
		graft_pci_setup(p);
	}
	p->vendor = in->vendor; p->device = in->device;
	p->subsystem_vendor = in->subvendor; p->subsystem_device = in->subdevice;
	p->class = in->class_rev >> 8; p->revision = in->class_rev;
	p->irq = in->irq;
	p->msi_enabled = in->msi;
	if (early) *early = p; /* the first interrupt may come before the driver is done starting */
	for (i = 0; i < KPI_BARS; i++) {
		u32 how = 0;
		if (!in->bar[i].length) continue;
		pci_read_config_dword(p, PCI_BASE_ADDRESS_0 + i * 4, &how);
		p->resource[i] = (struct resource){ .name = "bar", .start = in->bar[i].start, .end = in->bar[i].start + in->bar[i].length - 1,
			.flags = in->bar[i].is_io ? IORESOURCE_IO : IORESOURCE_MEM |
			(how & PCI_BASE_ADDRESS_MEM_PREFETCH ? IORESOURCE_PREFETCH : 0) |
			/* Nouveau counts windows by this: a wide one takes two places */
			((how & PCI_BASE_ADDRESS_MEM_TYPE_MASK) == PCI_BASE_ADDRESS_MEM_TYPE_64 ? IORESOURCE_MEM_64 : 0) };
	}
	err = device_add(&p->dev);
	if (pci_is_display(p)) graft_rom_from_firmware(p);
	err = -ENODEV;
	list_for_each_entry(e, &pci_drivers, link) {
		const struct pci_device_id *id = pci_match_id(e->drv->id_table, p);
		if (!id) continue;
		p->driver = e->drv;
		p->dev.driver = &e->drv->driver;
		err = e->drv->probe(p, id);
		if (!err) return p;
		devres_release_all(&p->dev);
		p->driver = NULL;
		p->dev.driver = NULL;
	}
	if (early) *early = NULL;
	device_del(&p->dev);
	pci_dev_put(p);
	return ERR_PTR(err);
}
/* A driver may also give a card back by itself, when it finds out later that it can't run it */
void graft_pci_let_go(struct pci_dev *p)
{
	struct pci_driver *drv = xchg(&p->driver, NULL);
	if (!drv) return;
	if (drv->remove) drv->remove(p);
	devres_release_all(&p->dev);
	p->dev.driver = NULL;
}
void graft_pci_remove(struct pci_dev *p)
{
	graft_pci_let_go(p);
	p->msi_enabled = 0;
	device_del(&p->dev);
	pci_dev_put(p);
}
BORDER int kpi_pci_probe(const struct kpi_pci_info *in, void **dev)
{
	struct pci_dev *p = graft_pci_probe(in, dev);
	if (IS_ERR(p)) return PTR_ERR(p);
	graft_card_runs(p);
	return 0;
}
BORDER int kpi_pci_knows(const struct kpi_pci_info *in)
{
	struct pci_dev like = { .vendor = in->vendor, .device = in->device, .subsystem_vendor = in->subvendor, .subsystem_device = in->subdevice, .class = in->class_rev >> 8 };
	struct pci_drv *e;
	list_for_each_entry(e, &pci_drivers, link) if (pci_match_id(e->drv->id_table, &like)) return 1;
	return 0;
}
BORDER void kpi_pci_remove(void *dev) { graft_card_leaves(dev); graft_card_extra_stops(&((struct pci_dev *)dev)->dev); graft_pci_remove(dev); }

/* NT has switched the card on and reserved its addresses before we come in */
int pcim_enable_device(struct pci_dev *p) { return 0; }
int pci_enable_device(struct pci_dev *p) { return 0; }
void pci_disable_device(struct pci_dev *p) { }
int pci_request_region(struct pci_dev *p, int bar, const char *name) { return 0; }
int pci_request_selected_regions(struct pci_dev *p, int bars, const char *name) { return 0; }
void pci_release_region(struct pci_dev *p, int bar) { }
void pci_release_selected_regions(struct pci_dev *p, int bars) { }
void pci_release_regions(struct pci_dev *p) { }
struct resource *__request_region(struct resource *r, resource_size_t s, resource_size_t n, const char *name, int f) { return r; }
void __release_region(struct resource *r, resource_size_t s, resource_size_t n) { }
struct resource *__devm_request_region(struct device *d, struct resource *r, resource_size_t s, resource_size_t n, const char *name) { return r; }
void __devm_release_region(struct device *d, struct resource *r, resource_size_t s, resource_size_t n) { }

/* ---- Files: enough of an inode and a file for the graphics core to hang its memory on ---- */

static struct super_block no_sb;
static struct vfsmount no_mount = { .mnt_sb = &no_sb };
struct pseudo_fs_context *init_pseudo(struct fs_context *fc, unsigned long magic)
{
	return fc->fs_private = kzalloc(sizeof(struct pseudo_fs_context), GFP_KERNEL);
}
/* Only for what a "file system" wants to hear when one of its files goes away */
struct small_mount { struct vfsmount m; struct super_block s; };
struct vfsmount *kern_mount(struct file_system_type *t)
{
	struct small_mount *m = kzalloc(sizeof(*m), GFP_KERNEL);
	struct fs_context fc = { .fs_type = t };
	int err = m && t->init_fs_context ? t->init_fs_context(&fc) : 0;
	if (!m || err) { kfree(m); return ERR_PTR(err ?: -ENOMEM); }
	if (fc.fs_private) m->s.__s_d_op = ((struct pseudo_fs_context *)fc.fs_private)->dops;
	kfree(fc.fs_private);
	m->m.mnt_sb = &m->s;
	return &m->m;
}
void kern_unmount(struct vfsmount *m) { if (!IS_ERR_OR_NULL(m)) kfree(container_of(m, struct small_mount, m)); }
void kill_anon_super(struct super_block *s) { }
int simple_pin_fs(struct file_system_type *t, struct vfsmount **m, int *count) { *m = &no_mount; ++*count; return 0; }
void simple_release_fs(struct vfsmount **m, int *count) { if (!--*count) *m = NULL; }

struct inode *alloc_anon_inode(struct super_block *s)
{
	struct inode *i = kzalloc(sizeof(*i), GFP_KERNEL);
	if (!i) return ERR_PTR(-ENOMEM);
	atomic_set(&i->i_count, 1);
	i->i_sb = s;
	i->i_mapping = &i->i_data;
	i->i_data.host = i;
	xa_init_flags(&i->i_data.i_pages, XA_FLAGS_LOCK_IRQ | XA_FLAGS_ACCOUNT);
	init_rwsem(&i->i_data.i_mmap_rwsem);
	i->i_data.i_mmap = RB_ROOT_CACHED;
	return i;
}
void iput(struct inode *i) { if (i && atomic_dec_and_test(&i->i_count)) { shmem_truncate_range(i, 0, -1); xa_destroy(&i->i_data.i_pages); kfree(i); } }
void unmap_mapping_range(struct address_space *m, loff_t start, loff_t len, int even) { } /* nobody has it mapped */

/* Memory that Linux could swap out. Ours stays in RAM: pages appear at first use, and go with the file. */
struct folio *shmem_read_folio_gfp(struct address_space *m, pgoff_t at, gfp_t gfp)
{
	struct page *p = xa_load(&m->i_pages, at), *was;
	if (!p) {
		p = alloc_page(gfp | __GFP_ZERO);
		if (!p) return ERR_PTR(-ENOMEM);
		p->mapping = m;
		page_folio(p)->index = at;
		was = xa_cmpxchg_irq(&m->i_pages, at, NULL, p, GFP_KERNEL);
		if (was) {
			__free_page(p);
			if (xa_is_err(was)) return ERR_PTR(xa_err(was));
			p = was;
		}
	}
	folio_get(page_folio(p));
	return page_folio(p);
}
struct page *shmem_read_mapping_page_gfp(struct address_space *m, pgoff_t at, gfp_t gfp)
{
	struct folio *f = shmem_read_folio_gfp(m, at, gfp);
	return IS_ERR(f) ? ERR_CAST(f) : &f->page;
}
void shmem_truncate_range(struct inode *i, loff_t from, uoff_t to)
{
	struct page *p;
	unsigned long at;
	xa_for_each_range(&i->i_data.i_pages, at, p, DIV_ROUND_UP(from, PAGE_SIZE), to >> PAGE_SHIFT) {
		xa_erase_irq(&i->i_data.i_pages, at);
		put_page(p);
	}
}
struct file *shmem_file_setup(const char *name, loff_t size, vma_flags_t flags)
{
	struct file *f = kzalloc(sizeof(*f), GFP_KERNEL);
	if (!f) return ERR_PTR(-ENOMEM);
	f->f_inode = alloc_anon_inode(&no_sb);
	if (IS_ERR(f->f_inode)) { kfree(f); return ERR_PTR(-ENOMEM); }
	f->f_inode->i_size = size;
	f->f_mapping = f->f_inode->i_mapping;
	file_ref_init(&f->f_ref, 1);
	return f;
}
bool __file_ref_put(file_ref_t *r, unsigned long left)
{
	return left == FILE_REF_NOREF && atomic_long_try_cmpxchg_release(&r->refcnt, &left, FILE_REF_DEAD);
}
static void file_free(struct file *f)
{
	struct dentry *d = f->f_path.dentry;
	if (f->f_op && f->f_op->release) f->f_op->release(f->f_inode, f);
	if (d) { if (d->d_op && d->d_op->d_release) d->d_op->d_release(d); kfree(d); }
	iput(f->f_inode);
	kfree(f);
}
/* Like Linux: whoever lets go may hold locks that the end of a file needs too, so that comes a little later */
static LLIST_HEAD(old_files);
static void files_end(struct work_struct *w)
{
	struct file *f, *next;
	llist_for_each_entry_safe(f, next, llist_del_all(&old_files), f_llist) file_free(f);
}
static DECLARE_WORK(files_work, files_end);
void fput(struct file *f)
{
	if (!file_ref_put(&f->f_ref)) return;
	if (!f->f_op) { file_free(f); return; }
	if (llist_add(&f->f_llist, &old_files)) schedule_work(&files_work);
}
void graft_files_flush(void) { flush_work(&files_work); }

struct file *alloc_file_pseudo(struct inode *i, struct vfsmount *m, const char *name, int flags, const struct file_operations *o)
{
	struct file *f = kzalloc(sizeof(*f), GFP_KERNEL);
	struct dentry *d = kzalloc(sizeof(*d), GFP_KERNEL);
	if (!f || !d) { kfree(f); kfree(d); return ERR_PTR(-ENOMEM); }
	d->d_inode = i;
	d->d_sb = m->mnt_sb;
	d->d_op = m->mnt_sb->__s_d_op;
	d->__d_name.name = name;
	f->__f_path.dentry = d;
	f->__f_path.mnt = m;
	f->f_inode = i;
	f->f_mapping = i->i_mapping;
	f->f_op = o;
	f->f_flags = flags;
	f->f_mode = FMODE_READ | FMODE_WRITE;
	file_ref_init(&f->f_ref, 1);
	return f;
}
struct file *anon_inode_getfile(const char *name, const struct file_operations *o, void *priv, int flags)
{
	struct inode *i = alloc_anon_inode(&no_sb);
	struct file *f;
	if (IS_ERR(i)) return ERR_CAST(i);
	f = alloc_file_pseudo(i, &no_mount, name, flags, o);
	if (IS_ERR(f)) iput(i); else f->private_data = priv;
	return f;
}
void inode_set_bytes(struct inode *i, loff_t n) { i->i_blocks = n >> 9; i->i_bytes = n & 511; }

/*
 * File descriptors. Linux hands a program a number for a piece of memory or a fence that it wants to share. Here that number is
 * an ordinary NT handle, so a program closes it with CloseHandle and passes it on with DuplicateHandle or by inheritance,
 * and NT tidies up when a program ends. door/door_nt.c makes them.
 */
int get_unused_fd_flags(unsigned int flags) { return host_file_new(); }
void put_unused_fd(unsigned int fd) { host_file_drop(fd); }
void fd_install(unsigned int fd, struct file *f)
{
	/* only fails when another thread of the program closed the number before it was even told about it */
	if (host_file_give(fd, f)) fput(f);
}
BORDER void kpi_file_hold(void *f) { get_file((struct file *)f); }
BORDER void kpi_file_put(void *f) { fput(f); }
struct file *fget(unsigned int fd) { return host_file_get(fd); }
struct fd fdget(unsigned int fd)
{
	struct file *f = fget(fd);
	return f ? CLONED_FD(f) : EMPTY_FD;
}
int __register_chrdev(unsigned int major, unsigned int minor, unsigned int n, const char *name, const struct file_operations *o) { return 0; }
void __unregister_chrdev(unsigned int major, unsigned int minor, unsigned int n, const char *name) { }
loff_t noop_llseek(struct file *f, loff_t o, int w) { return f->f_pos; }
