// SPDX-License-Identifier: GPL-2.0-only
/* Small words that Linux's USB core asks for */
#include <linux/usb.h>
#include <linux/usb/hcd.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/dmapool.h>
#include <linux/genalloc.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/moduleparam.h>
#include <linux/random.h>
#include <linux/timekeeping.h>
#include <linux/utsname.h>
#include <linux/workqueue.h>

void graft_missing(const char *word);

const struct vm_operations_struct __weak vma_dummy_vm_ops;
/* weak: another family of the same driver may bring its own */
struct uts_namespace __weak init_uts_ns = { .name = { .sysname = "Linux", .release = "7.4", .version = "PawOS graft", .machine = "x86_64" } };
void add_device_randomness(const void *p, size_t n) { }
int __weak init_srcu_struct_generic(struct srcu_struct *s) { graft_missing("init_srcu_struct"); return -ENOMEM; }
void device_set_of_node_from_dev(struct device *d, const struct device *from) { }

/* Finished urbs of the pretend hub come back through these. An ordinary thread will do */
struct workqueue_struct *system_bh_wq __weak, *system_bh_highpri_wq; /* the family wifi-chips has the first one, too */
static struct workqueue_struct *bh, *bh_high;
static int __init bh_start(void)
{
	system_bh_wq = bh = alloc_workqueue("bh", 0, 1);
	system_bh_highpri_wq = bh_high = alloc_workqueue("bh_high", 0, 1);
	return bh && bh_high ? 0 : -ENOMEM;
}
early_initcall(bh_start);
/* The pretend hubs are gone by then (kpi_usb_end), nobody asks for these two any more. Their threads would keep the driver from leaving */
static void __exit bh_end(void)
{
	destroy_workqueue(bh);
	destroy_workqueue(bh_high);
}
__exitcall(bh_end);

int param_set_copystring(const char *v, const struct kernel_param *p)
{
	const struct kparam_string *s = p->str;
	if (strlen(v) + 1 > s->maxlen) return -ENOSPC;
	strcpy(s->string, v);
	return 0;
}
int param_get_string(char *buf, const struct kernel_param *p) { return scnprintf(buf, PAGE_SIZE, "%s\n", p->str->string); }

/* Device files (/dev/bus/usb, /dev/usb/...) that PawOS has no use for */
struct usb_driver usbfs_driver = { .name = "usbfs" };
int usb_devio_init(void) { return 0; }
void usb_devio_cleanup(void) { }
struct device *device_create(const struct class *c, struct device *parent, dev_t t, void *data, const char *fmt, ...)
{
	struct device *d = kzalloc(sizeof(*d), GFP_KERNEL);
	va_list a;
	int err;
	if (!d) return ERR_PTR(-ENOMEM);
	device_initialize(d);
	d->class = c;
	d->parent = parent;
	d->devt = t;
	d->release = (void (*)(struct device *))kfree;
	dev_set_drvdata(d, data);
	va_start(a, fmt);
	err = kobject_set_name_vargs(&d->kobj, fmt, a);
	va_end(a);
	if (!err) err = device_add(d);
	if (err) { put_device(d); return ERR_PTR(err); }
	return d;
}
void device_destroy(const struct class *c, dev_t t) { graft_missing("device_destroy"); }

/* Memory without gaps, which is what uncompressed webcams like. Ours never has gaps for the pretend controller */
struct sg_table *dma_alloc_noncontiguous(struct device *d, size_t n, enum dma_data_direction dir, gfp_t gfp, unsigned long attrs)
{
	struct sg_table *t = kzalloc(sizeof(*t), gfp);
	dma_addr_t a;
	void *p;
	if (!t) return NULL;
	if (sg_alloc_table(t, 1, gfp)) { kfree(t); return NULL; }
	p = dma_alloc_attrs(d, PAGE_ALIGN(n), &a, gfp, attrs);
	if (!p) { sg_free_table(t); kfree(t); return NULL; }
	sg_set_buf(t->sgl, p, PAGE_ALIGN(n));
	sg_dma_address(t->sgl) = a;
	sg_dma_len(t->sgl) = PAGE_ALIGN(n);
	t->nents = 1;
	return t;
}
void dma_free_noncontiguous(struct device *d, size_t n, struct sg_table *t, enum dma_data_direction dir)
{
	dma_free_attrs(d, PAGE_ALIGN(n), sg_virt(t->sgl), sg_dma_address(t->sgl), 0);
	sg_free_table(t);
	kfree(t);
}
void *dma_vmap_noncontiguous(struct device *d, size_t n, struct sg_table *t) { return sg_virt(t->sgl); }
void dma_vunmap_noncontiguous(struct device *d, void *va) { }

/* Only for controllers that read memory themselves. Ours doesn't (no HCD_DMA), so nobody comes here */
unsigned int dma_map_sg_attrs(struct device *d, struct scatterlist *s, int n, enum dma_data_direction dir, unsigned long attrs) { graft_missing("dma_map_sg_attrs"); return 0; }
struct dma_pool * __weak dma_pool_create_node(const char *name, struct device *d, size_t size, size_t align, size_t edge, int node) { graft_missing("dma_pool_create"); return NULL; }
void __weak dma_pool_destroy(struct dma_pool *p) { }
void * __weak dma_pool_alloc(struct dma_pool *p, gfp_t gfp, dma_addr_t *a) { return NULL; }
void __weak dma_pool_free(struct dma_pool *p, void *va, dma_addr_t a) { }
struct gen_pool *devm_gen_pool_create(struct device *d, int order, int node, const char *name) { graft_missing("devm_gen_pool_create"); return ERR_PTR(-ENOMEM); }
int gen_pool_add_owner(struct gen_pool *p, unsigned long va, phys_addr_t pa, size_t n, int node, void *owner) { return -ENOMEM; }
void *gen_pool_dma_alloc(struct gen_pool *p, size_t n, dma_addr_t *a) { return NULL; }
void *gen_pool_dma_alloc_align(struct gen_pool *p, size_t n, dma_addr_t *a, int align) { return NULL; }
void gen_pool_free_owner(struct gen_pool *p, unsigned long va, size_t n, void **owner) { }
void *devm_memremap(struct device *d, resource_size_t at, size_t n, unsigned long flags) { return ERR_PTR(-ENOMEM); }

struct kernfs_node graft_nobody_reads; /* include/linux/kernfs.h of this family */
