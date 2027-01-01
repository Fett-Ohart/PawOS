// SPDX-License-Identifier: GPL-2.0-only
/*
 * The door for programs: what Linux does when a program opens /dev/dri/card0, calls ioctl and mmap, and closes it.
 * door/door_nt.c is its other half, include/graft/pawdoor.h says how a program uses it.
 *
 * One thing is different. Linux gives a program pages of the card's memory one by one, when it touches them, and takes
 * them away when the memory has to move. NT has no such hook for drivers. So all pages come at once, and the memory
 * stays where it is for as long as a program sees it.
 */
#include <linux/backlight.h>
#include <linux/fs.h>
#include <linux/mm.h>
#include <linux/pci.h>
#include <linux/kdev_t.h>
#include <linux/huge_mm.h>
#include <drm/drm_auth.h>
#include <drm/drm_device.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_gem.h>
#include <drm/drm_ioctl.h>
#include <drm/ttm/ttm_bo.h>
#include <linux/poll.h>
#include <linux/dma-resv.h>
#include <linux/sched/signal.h>
#include <drm/i915_drm.h>
#include <graft/host.h>
#define __int64 long long
#include <graft/pawdoor.h>
#include "drivers/gpu/drm/drm_internal.h"

void graft_program_enter(u32 pid, const char *name);
void graft_program_leave(void);

struct door { struct file f; struct inode i; struct drm_device *drm; bool card_node; };

/* ---- Finding the card ---- */

static struct drm_minor *minor_of(int card, bool card_node)
{
	struct drm_minor *m;
	unsigned long at;
	int n = 0;
	xa_for_each(&drm_minors_xa, at, m)
		if (m && m->type == DRM_MINOR_PRIMARY && n++ == card) return card_node ? m : m->dev->render;
	return NULL;
}

BORDER int kpi_door_info(int card, struct pawdoor_info *out)
{
	struct drm_minor *m = minor_of(card, true);
	struct device *d;
	if (!m) return -ENODEV;
	memset(out, 0, sizeof(*out));
	out->size = sizeof(*out);
	out->card_minor = m->index;
	out->render_minor = m->dev->render ? m->dev->render->index : -1;
	strscpy(out->driver, m->dev->driver->name, sizeof(out->driver));
	d = m->dev->dev;
	if (d && dev_is_pci(d)) {
		struct pci_dev *p = to_pci_dev(d);
		out->is_pci = 1;
		out->vendor = p->vendor; out->device = p->device; out->revision = p->revision;
		out->subvendor = p->subsystem_vendor; out->subdevice = p->subsystem_device;
		out->domain = pci_domain_nr(p->bus); out->bus = p->bus->number;
		out->slot = PCI_SLOT(p->devfn); out->function = PCI_FUNC(p->devfn);
	}
	return 0;
}

/* ---- Open, ioctl, close ---- */

/* Linux makes the first one who opens the card node its master, who may change the screen. PawOS does that itself. While
 * somebody is master for that moment, setting a size would be refused, so kernel/drm.c takes this lock too. */
DEFINE_MUTEX(graft_master_lock);

BORDER int kpi_door_open(int card, int card_node, h_u32 pid, const char *name, void **out)
{
	struct drm_minor *m = minor_of(card, card_node);
	struct drm_file *file;
	struct door *d;
	int err;

	if (!m) return -ENODEV;
	d = kzalloc(sizeof(*d), GFP_KERNEL);
	if (!d) return -ENOMEM;
	d->drm = m->dev;
	d->card_node = card_node;
	d->i.i_rdev = MKDEV(DRM_MAJOR, m->index);
	d->f.f_inode = &d->i;
	d->f.f_op = m->dev->driver->fops;
	d->f.f_flags = O_RDWR;
	d->f.f_mode = FMODE_READ | FMODE_WRITE;
	file_ref_init(&d->f.f_ref, 1);

	graft_program_enter(pid, name);
	mutex_lock(&graft_master_lock);
	err = d->f.f_op->open(&d->i, &d->f);
	file = d->f.private_data;
	if (!err && card_node && drm_is_current_master(file)) drm_dropmaster_ioctl(d->drm, NULL, file);
	mutex_unlock(&graft_master_lock);
	graft_program_leave();
	if (err) { kfree(d); return err; }
	*out = d;
	return 0;
}

BORDER void kpi_door_close(void *door)
{
	struct door *d = door;
	d->f.f_op->release(&d->i, &d->f);
	kfree(d);
}

/* The render node sorts out by itself what a program may ask. On the card node we do, by the same list */
static bool allowed(struct door *d, unsigned int cmd)
{
	unsigned int nr = _IOC_NR(cmd), flags = 0;
	if (!d->card_node) return true;
	if (nr >= DRM_COMMAND_BASE && nr < DRM_COMMAND_END)
		return nr - DRM_COMMAND_BASE < d->drm->driver->num_ioctls && d->drm->driver->ioctls[nr - DRM_COMMAND_BASE].flags & DRM_RENDER_ALLOW;
	if (nr == _IOC_NR(DRM_IOCTL_MODE_CREATE_DUMB) || nr == _IOC_NR(DRM_IOCTL_MODE_MAP_DUMB) || nr == _IOC_NR(DRM_IOCTL_MODE_DESTROY_DUMB)) return true;
	return drm_ioctl_flags(nr, &flags) && flags & DRM_RENDER_ALLOW;
}

/* 32-bit programs. The numbers in Linux's structures lie where 64-bit ones have them, because Windows compilers put 8-byte numbers at
 * multiples of 8 (Linux's 32-bit ones don't). Only a few old calls hold addresses and lengths of the program's own size. The size of
 * the structure is part of the call's number, so these can be told apart from the 64-bit ones. i915's GETPARAM is one of them
 * (Linux's own i915_ioc32.c does the same). */
struct version32 { int major, minor, patch; u32 name_len, name, date_len, date, desc_len, desc; };
struct unique32 { u32 len, unique; };
#define VERSION32 DRM_IOWR(0x00, struct version32)
#define GET_UNIQUE32 DRM_IOWR(0x01, struct unique32)
struct getparam32 { s32 param; u32 value; };
#define I915_GETPARAM32 DRM_IOWR(DRM_COMMAND_BASE + DRM_I915_GETPARAM, struct getparam32)

static long ioctl32(struct file *f, unsigned int cmd, unsigned long arg)
{
	void __user *user = (void __user *)arg;
	long r;
	if (cmd == VERSION32) {
		struct version32 a;
		struct drm_version v = {};
		if (copy_from_user(&a, user, sizeof(a))) return -EFAULT;
		v.name_len = a.name_len; v.name = u64_to_user_ptr(a.name);
		v.date_len = a.date_len; v.date = u64_to_user_ptr(a.date);
		v.desc_len = a.desc_len; v.desc = u64_to_user_ptr(a.desc);
		r = drm_ioctl_kernel(f, drm_version, &v, DRM_RENDER_ALLOW);
		if (r) return r;
		a = (struct version32){ v.version_major, v.version_minor, v.version_patchlevel, v.name_len, a.name, v.date_len, a.date, v.desc_len, a.desc };
		return copy_to_user(user, &a, sizeof(a)) ? -EFAULT : 0;
	} else if (cmd == I915_GETPARAM32) {
		struct drm_device *drm = ((struct drm_file *)f->private_data)->minor->dev;
		struct getparam32 a;
		struct drm_i915_getparam p;
		if (copy_from_user(&a, user, sizeof(a))) return -EFAULT;
		p.param = a.param; p.value = u64_to_user_ptr(a.value);
		return drm_ioctl_kernel(f, drm->driver->ioctls[DRM_I915_GETPARAM].func, &p, DRM_RENDER_ALLOW);
	} else {
		struct unique32 a;
		struct drm_unique u = {};
		if (copy_from_user(&a, user, sizeof(a))) return -EFAULT;
		u.unique_len = a.len; u.unique = u64_to_user_ptr(a.unique);
		r = drm_ioctl_kernel(f, drm_getunique, &u, 0);
		if (r) return r;
		a.len = u.unique_len;
		return copy_to_user(user, &a, sizeof(a)) ? -EFAULT : 0;
	}
}

static long ask(struct file *f, unsigned int cmd, unsigned long arg)
{
	long r;
	if (!f->f_op->unlocked_ioctl) return -ENOTTY;
	do r = f->f_op->unlocked_ioctl(f, cmd, arg);
	while (r == -ERESTARTSYS && !signal_pending(current));
	return r == -ERESTARTSYS || r == -ERESTARTNOINTR || r == -ERESTARTNOHAND ? -EINTR : r;
}

BORDER long long kpi_door_ioctl(void *door, h_u32 cmd, h_u64 arg, h_u32 pid, const char *name)
{
	struct door *d = door;
	long r;
	if (!allowed(d, cmd)) return -EACCES;
	graft_program_enter(pid, name);
	r = cmd == VERSION32 || cmd == GET_UNIQUE32 || (cmd == I915_GETPARAM32 && !strcmp(d->drm->driver->name, "i915")) ? ioctl32(&d->f, cmd, arg) : ask(&d->f, cmd, arg);
	graft_program_leave();
	return r;
}

/* ---- Files that programs share: memory (dma_buf) and fences (syncobj, sync_file) ---- */

BORDER long long kpi_file_ioctl(void *file, h_u32 cmd, h_u64 arg, h_u32 pid, const char *name)
{
	long r;
	graft_program_enter(pid, name);
	r = ask(file, cmd, arg);
	graft_program_leave();
	return r;
}

BORDER h_i64 kpi_file_size(void *file)
{
	struct file *f = file;
	return f->f_op->llseek ? f->f_op->llseek(f, 0, SEEK_END) : -ESPIPE;
}

/* Linux's poll() for one file: the file says which queue wakes us, and is asked again after each wake */
struct waiter { poll_table table; wait_queue_entry_t entry[2]; wait_queue_head_t *head[2]; int n, err; };
static void wait_here(struct file *f, wait_queue_head_t *head, poll_table *t)
{
	struct waiter *w = container_of(t, struct waiter, table);
	if (w->n == ARRAY_SIZE(w->entry)) { w->err = -EINVAL; return; }
	init_waitqueue_entry(&w->entry[w->n], current);
	w->head[w->n] = head;
	add_wait_queue(head, &w->entry[w->n++]);
}
BORDER int kpi_file_wait(void *file, int write, h_i64 ns, h_u32 pid, const char *name)
{
	struct file *f = file;
	__poll_t want = write ? EPOLLOUT : EPOLLIN, got;
	struct waiter w = { .n = 0 };
	long left = ns < 0 ? MAX_SCHEDULE_TIMEOUT : nsecs_to_jiffies(ns) + (ns > 0);
	int err;

	if (!f->f_op->poll) return -EINVAL;
	graft_program_enter(pid, name);
	init_poll_funcptr(&w.table, wait_here);
	w.table._key = want | EPOLLERR | EPOLLHUP;
	for (;;) {
		set_current_state(TASK_INTERRUPTIBLE);
		got = f->f_op->poll(f, &w.table);
		w.table._qproc = NULL;
		err = got & EPOLLERR ? -EIO : got & want ? 0 : w.err ? w.err : signal_pending(current) ? -EINTR : !left ? -ETIME : 1;
		if (err <= 0) break;
		left = schedule_timeout(left);
	}
	__set_current_state(TASK_RUNNING);
	while (w.n--) remove_wait_queue(w.head[w.n], &w.entry[w.n]);
	graft_program_leave();
	return err;
}

void graft_files_flush(void);
BORDER void kpi_door_end(void) { graft_files_flush(); }

/* ---- Memory ---- */

struct view { struct vm_area_struct vma; struct kpi_map map; struct ttm_buffer_object *pinned; };
#define NO_PAGE (~0ULL)

/* Linux checks that whoever changes a view has locked the program's memory. Nobody else knows ours, and this
 * one always looks locked. */
static struct mm_struct no_mm = { .mm_count = ATOMIC_INIT(1), .mm_users = ATOMIC_INIT(1), .mmap_lock.count = ATOMIC_LONG_INIT(RWSEM_WRITER_LOCKED) };
const struct vm_operations_struct vma_dummy_vm_ops;

vm_fault_t vmf_insert_pfn_prot(struct vm_area_struct *vma, unsigned long addr, unsigned long pfn, pgprot_t prot)
{
	struct view *v = container_of(vma, struct view, vma);
	unsigned long at = (addr - vma->vm_start) >> PAGE_SHIFT, c = pgprot_val(prot) & _PAGE_CACHE_MASK;
	if (addr < vma->vm_start || at >= v->map.count) return VM_FAULT_SIGBUS;
	v->map.pfns[at] = pfn;
	v->map.cache = !c ? HOST_CACHED : c == _PAGE_PWT ? HOST_WRITECOMBINE : HOST_UNCACHED;
	return VM_FAULT_NOPAGE;
}
vm_fault_t vmf_insert_pfn(struct vm_area_struct *vma, unsigned long addr, unsigned long pfn) { return vmf_insert_pfn_prot(vma, addr, pfn, vma->vm_page_prot); }
/* Some drivers hand over everything at once in mmap */
int remap_pfn_range(struct vm_area_struct *vma, unsigned long addr, unsigned long pfn, unsigned long size, pgprot_t prot)
{
	unsigned long at;
	for (at = 0; at < size; at += PAGE_SIZE)
		if (vmf_insert_pfn_prot(vma, addr + at, pfn + (at >> PAGE_SHIFT), prot) != VM_FAULT_NOPAGE) return -EINVAL;
	return 0;
}
/* Some do it entry by entry, as if they wrote the processor's own page table. They get a pretend entry, and what they write there is noted. */
int apply_to_page_range(struct mm_struct *mm, unsigned long addr, unsigned long size, pte_fn_t fn, void *data)
{
	struct view *v = current->journal_info; /* a field for file systems, set in touch() */
	unsigned long at;
	if (!v || mm != v->vma.vm_mm) return -EINVAL;
	for (at = 0; at < size; at += PAGE_SIZE) {
		pte_t e = { 0 };
		int r = fn(&e, addr + at, data);
		if (r) return r;
		if (vmf_insert_pfn_prot(&v->vma, addr + at, pte_pfn(e), pte_pgprot(e)) != VM_FAULT_NOPAGE) return -EFAULT;
	}
	return 0;
}
int __vma_start_write(struct vm_area_struct *vma, int state) { return 0; }

/* Asks the driver for the pages from the first missing one on, as if the program had touched them */
static int touch(struct view *v, unsigned int from, unsigned int to)
{
	struct vm_area_struct *vma = &v->vma;
	unsigned int i, tries = 0;
	for (i = from; i < to; ) {
		vm_fault_t r;
		struct vm_fault f = { .vma = vma, .address = vma->vm_start + ((unsigned long)i << PAGE_SHIFT),
			.real_address = vma->vm_start + ((unsigned long)i << PAGE_SHIFT), .pgoff = vma->vm_pgoff + i,
			.gfp_mask = GFP_KERNEL, .flags = FAULT_FLAG_WRITE | FAULT_FLAG_USER };
		if (v->map.pfns[i] != NO_PAGE) { i++; tries = 0; continue; }
		if (signal_pending(current)) return -EINTR;
		current->journal_info = v;
		r = vma->vm_ops->fault(&f);
		current->journal_info = NULL;
		if (r & VM_FAULT_OOM) return -ENOMEM;
		if (r & (VM_FAULT_ERROR | VM_FAULT_FALLBACK)) return -EFAULT;
		if (++tries > 100) return -EBUSY;
	}
	return 0;
}

static void view_free(struct view *v)
{
	if (v->pinned) {
		dma_resv_lock(v->pinned->base.resv, NULL);
		ttm_bo_unpin(v->pinned);
		dma_resv_unlock(v->pinned->base.resv);
	}
	if (v->vma.vm_ops && v->vma.vm_ops->close) v->vma.vm_ops->close(&v->vma);
	fput(v->vma.vm_file);
	kvfree(v->map.pfns);
	kfree(v);
}

static int view_fill(struct view *v)
{
	int err, tries, i;
	if (!v->vma.vm_ops || !v->vma.vm_ops->fault) {
		for (i = 0; i < v->map.count; i++) if (v->map.pfns[i] == NO_PAGE) return -ENODEV;
		return 0;
	}
	/* Every driver whose memory can move uses Linux's memory manager TTM, and says so here. Looking at the first page brings
	 * it to a place where a program can see it, then it is held there. Somebody may move it away in between: look again. */
	for (tries = 0; tries < 5; tries++) {
		err = touch(v, 0, 1);
		if (err) return err;
		if (!v->pinned && v->vma.vm_ops->access == ttm_bo_vm_access) {
			struct ttm_buffer_object *bo = v->vma.vm_private_data;
			dma_resv_lock(bo->base.resv, NULL);
			ttm_bo_pin(bo);
			dma_resv_unlock(bo->base.resv);
			v->pinned = bo;
			for (i = 0; i < v->map.count; i++) v->map.pfns[i] = NO_PAGE;
		}
		err = touch(v, 0, v->map.count);
		if (err != -EFAULT || !v->pinned) return err;
		dma_resv_lock(v->pinned->base.resv, NULL);
		ttm_bo_unpin(v->pinned);
		dma_resv_unlock(v->pinned->base.resv);
		v->pinned = NULL;
		for (i = 0; i < v->map.count; i++) v->map.pfns[i] = NO_PAGE;
	}
	return err;
}

static int map_file(struct file *file, h_u64 offset, h_u64 size, h_u32 pid, const char *name, struct kpi_map *out)
{
	struct view *v;
	unsigned int i, ram = 0;
	int err;

	if (!size || size > SZ_2G || offset & ~PAGE_MASK || offset + size < offset) return -EINVAL;
	size = PAGE_ALIGN(size);
	v = kzalloc(sizeof(*v), GFP_KERNEL);
	if (!v) return -ENOMEM;
	v->map.count = size >> PAGE_SHIFT;
	v->map.pfns = kvmalloc_array(v->map.count, sizeof(u64), GFP_KERNEL);
	if (!v->map.pfns) { kfree(v); return -ENOMEM; }
	for (i = 0; i < v->map.count; i++) v->map.pfns[i] = NO_PAGE;

	v->vma.vm_mm = &no_mm;
	v->vma.vm_lock_seq = READ_ONCE(no_mm.mm_lock_seq.sequence);
	v->vma.vm_start = SZ_4G; /* any number will do, only differences count */
	v->vma.vm_end = v->vma.vm_start + size;
	v->vma.vm_pgoff = offset >> PAGE_SHIFT;
	v->vma.vm_page_prot = PAGE_KERNEL;
	v->vma.vm_file = get_file(file); /* a driver may put another file there */
	vm_flags_init(&v->vma, VM_READ | VM_WRITE | VM_SHARED | VM_MAYREAD | VM_MAYWRITE | VM_MAYSHARE);

	graft_program_enter(pid, name);
	err = file->f_op->mmap ? file->f_op->mmap(file, &v->vma) : -ENODEV;
	if (err) { v->vma.vm_ops = NULL; goto out; }
	err = view_fill(v);
	for (i = 0; !err && i < v->map.count; i++) ram += pfn_valid(v->map.pfns[i]);
	if (!err && ram && ram != v->map.count) err = -EIO; /* half in the card, half in the PC: can't be one view */
	v->map.is_io = !ram;
	v->map.cookie = v;
out:
	if (err) view_free(v); else *out = v->map;
	graft_program_leave();
	return err;
}

BORDER int kpi_door_map(void *door, h_u64 offset, h_u64 size, h_u32 pid, const char *name, struct kpi_map *out)
{
	return map_file(&((struct door *)door)->f, offset, size, pid, name, out);
}
BORDER int kpi_file_map(void *file, h_u64 offset, h_u64 size, h_u32 pid, const char *name, struct kpi_map *out)
{
	return map_file(file, offset, size, pid, name, out);
}
BORDER void kpi_door_unmap(struct kpi_map *map) { view_free(map->cookie); }

/* ---- What the card says about itself: temperatures, fan, clocks, power limit ----
 * Linux shows these as small text files (sysfs). Here they are found by name, for Overpaw: "gpu_busy_percent" belongs to the
 * card, "hwmon/temp1_input" to its sensors. The driver's own show and store functions answer. */

struct card_files { struct list_head entry; struct device *dev; const struct attribute *one; const struct attribute_group *group; bool hwmon; };
static LIST_HEAD(card_files);
static DEFINE_MUTEX(card_files_lock);

void graft_card_files(struct device *d, const struct attribute *one, const struct attribute_group *g, bool hwmon)
{
	struct card_files *f = kzalloc(sizeof(*f), GFP_KERNEL);
	if (!f) return;
	f->dev = d; f->one = one; f->group = g; f->hwmon = hwmon;
	mutex_lock(&card_files_lock);
	list_add_tail(&f->entry, &card_files);
	mutex_unlock(&card_files_lock);
}
/* one NULL: everything of this device */
void graft_card_files_gone(struct device *d, const struct attribute *one)
{
	struct card_files *f, *n;
	mutex_lock(&card_files_lock);
	list_for_each_entry_safe(f, n, &card_files, entry)
		if (f->dev == d && (!one || f->one == one)) { list_del(&f->entry); kfree(f); }
	mutex_unlock(&card_files_lock);
}

/* Settings that Linux has no file for. A driver's own half in kernel/amd/ answers; text NULL: read into buf */
ssize_t __weak graft_card_extra(struct drm_device *drm, const char *name, char *buf, const char *text) { return -ENOENT; }

static const struct attribute *file_find(struct device *card, const char *name, struct device **dev, umode_t *mode)
{
	bool hwmon = !strncmp(name, "hwmon/", 6);
	struct card_files *f;
	int i;

	if (hwmon) name += 6;
	list_for_each_entry(f, &card_files, entry) {
		if (f->hwmon != hwmon || (hwmon ? f->dev->parent : f->dev) != card) continue;
		*dev = f->dev;
		if (f->one) {
			if (strcmp(f->one->name, name)) continue;
			*mode = f->one->mode;
			return f->one;
		}
		if (f->group->name || !f->group->attrs) continue;
		for (i = 0; f->group->attrs[i]; i++) {
			struct attribute *a = f->group->attrs[i];
			if (strcmp(a->name, name)) continue;
			*mode = f->group->is_visible ? f->group->is_visible(&f->dev->kobj, a, i) : a->mode;
			return *mode ? a : NULL;
		}
	}
	return NULL;
}

/* text NULL: read up to size - 1 letters into buf and say how many. Otherwise hand text to the driver, 0 is good */
static int card_file(int card, const char *name, char *buf, int size, const char *text)
{
	struct drm_minor *m = minor_of(card, true);
	const struct attribute *a;
	const struct device_attribute *da;
	struct device *dev;
	umode_t mode = 0;
	char *page;
	ssize_t r;

	if (!m) return -ENODEV;
	page = (char *)__get_free_page(GFP_KERNEL | __GFP_ZERO); /* the drivers count on a whole page that starts at a page */
	if (!page) return -ENOMEM;
	r = -ENOENT;
	if (!text && dev_is_pci(m->dev->dev)) { /* on Linux these two come from the PCI bus, not from the card's driver */
		struct pci_dev *p = to_pci_dev(m->dev->dev);
		if (!strcmp(name, "vendor")) r = scnprintf(page, PAGE_SIZE, "0x%04x\n", p->vendor);
		else if (!strcmp(name, "device")) r = scnprintf(page, PAGE_SIZE, "0x%04x\n", p->device);
	}
	if (r == -ENOENT) r = graft_card_extra(m->dev, name, page, text);
	if (r == -ENOENT) {
		mutex_lock(&card_files_lock); /* so that the file can't go while it is asked */
		a = file_find(m->dev->dev, name, &dev, &mode);
		da = container_of(a, struct device_attribute, attr);
		if (!a) r = -ENOENT;
		else if (text) r = (mode & 0222) && da->store ? da->store(dev, (struct device_attribute *)da, text, strlen(text)) : -EACCES;
		else r = (mode & 0444) && da->show ? da->show(dev, (struct device_attribute *)da, page) : -EACCES;
		mutex_unlock(&card_files_lock);
	}
	if (r >= 0) {
		if (text) r = 0;
		else {
			r = min_t(ssize_t, r, size - 1);
			memcpy(buf, page, r);
			buf[r] = 0;
		}
	}
	free_page((unsigned long)page);
	return r;
}

BORDER int kpi_card_read(int card, const char *name, char *buf, int size, h_u32 pid, const char *program)
{
	int r;
	graft_program_enter(pid, program);
	r = card_file(card, name, buf, size, NULL);
	graft_program_leave();
	return r;
}

/* Only these can be changed. at_start: from StartValues, before anybody uses the card, and only to make it do less */
BORDER int kpi_card_write(int card, const char *name, const char *text, int at_start, h_u32 pid, const char *program)
{
	static const char *const may[] = { "hwmon/power1_cap", "paw_idle_sleep", "paw_pcie_gen", "pp_od_clk_voltage",
		"power_dpm_force_performance_level", "hwmon/pwm1", "hwmon/pwm1_enable" };
	char now[32];
	long long want, top;
	int i, r, n = at_start ? 3 : ARRAY_SIZE(may);

	for (i = 0; i < n && strcmp(name, may[i]); i++) ;
	if (i == n) return -EACCES;
	graft_program_enter(pid, program);
	r = 0;
	if (at_start && !i) {
		r = card_file(card, "hwmon/power1_cap_default", now, sizeof(now), NULL);
		if (r > 0) r = kstrtoll(strim(now), 10, &top) || kstrtoll(text, 10, &want) ? -EINVAL : want > 0 && want <= top ? 0 : -ERANGE;
	}
	if (!r) r = card_file(card, name, NULL, 0, text);
	graft_program_leave();
	return r;
}

/* ---- The light behind the screen ---- */

extern struct mutex graft_light_lock; /* kernel/extras.c */
extern struct backlight_device *graft_light;

BORDER int kpi_light(int level)
{
	struct backlight_device *b;
	int max, now, r = -ENODEV;

	graft_program_enter(0, "PawOS");
	mutex_lock(&graft_light_lock);
	b = graft_light;
	if (b && b->ops && b->props.max_brightness > 0) {
		max = b->props.max_brightness;
		r = 0;
		if (level >= 0) {
			b->props.brightness = level >= 100 ? max : DIV_ROUND_UP(max * level, 100);
			b->props.power = level ? BACKLIGHT_POWER_ON : BACKLIGHT_POWER_OFF;
			r = backlight_update_status(b);
		}
		if (!r) {
			now = b->props.brightness;
			if (b->ops->get_brightness && b->props.power == BACKLIGHT_POWER_ON) now = b->ops->get_brightness(b);
			r = now < 0 ? now : min(100, now * 100 / max);
		}
	}
	mutex_unlock(&graft_light_lock);
	graft_program_leave();
	return r;
}
