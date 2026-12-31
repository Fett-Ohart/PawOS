// SPDX-License-Identifier: GPL-2.0-only
/*
 * The door for programs: what Linux does when a program opens /dev/dri/card0, calls ioctl and mmap, and closes it.
 * door/door_nt.c is its other half, include/graft/pawdoor.h says how a program uses it.
 *
 * One thing is different. Linux gives a program pages of the card's memory one by one, when it touches them, and takes
 * them away when the memory has to move. NT has no such hook for drivers. So all pages come at once, and the memory
 * stays where it is for as long as a program sees it.
 */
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
#include <linux/dma-resv.h>
#include <linux/sched/signal.h>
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

BORDER long long kpi_door_ioctl(void *door, h_u32 cmd, h_u64 arg, h_u32 pid, const char *name)
{
	struct door *d = door;
	long r;
	if (!allowed(d, cmd)) return -EACCES;
	graft_program_enter(pid, name);
	do r = d->f.f_op->unlocked_ioctl(&d->f, cmd, arg);
	while (r == -ERESTARTSYS && !signal_pending(current));
	graft_program_leave();
	return r == -ERESTARTSYS || r == -ERESTARTNOINTR || r == -ERESTARTNOHAND ? -EINTR : r;
}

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
		r = vma->vm_ops->fault(&f);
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

BORDER int kpi_door_map(void *door, h_u64 offset, h_u64 size, h_u32 pid, const char *name, struct kpi_map *out)
{
	struct door *d = door;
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
	v->vma.vm_file = &d->f;
	vm_flags_init(&v->vma, VM_READ | VM_WRITE | VM_SHARED | VM_MAYREAD | VM_MAYWRITE | VM_MAYSHARE);

	graft_program_enter(pid, name);
	err = d->f.f_op->mmap(&d->f, &v->vma);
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

BORDER void kpi_door_unmap(struct kpi_map *map) { view_free(map->cookie); }
