// SPDX-License-Identifier: GPL-2.0-only
/*
 * What Intel's graphics drivers ask for and nobody asked before. Most of it isn't about Intel, so other drivers may use it too.
 */
#include <linux/pci.h>
#include <linux/device.h>
#include <linux/auxiliary_bus.h>
#include <linux/anon_inodes.h>
#include <linux/backlight.h>
#include <linux/component.h>
#include <linux/configfs.h>
#include <linux/file.h>
#include <linux/i2c.h>
#include <linux/kthread.h>
#include <linux/mmu_context.h>
#include <linux/perf_event.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include <linux/sched/clock.h>
#include <linux/sched/mm.h>
#include <linux/slab.h>
#include <linux/utsname.h>
#include <linux/wait_bit.h>
#include <linux/hash.h>
#include <linux/interrupt.h>
#include <linux/oom.h>
#include <linux/random.h>
#include <linux/rcupdate.h>
#include <linux/scatterlist.h>
#include <linux/srcu.h>
#include <linux/stop_machine.h>
#include <linux/timer.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>
#include <asm/cpuid/api.h>
#include <asm/msr.h>
#include <asm/tsc.h>
#include <drm/intel/i915_drm.h>
#include <drm/intel/pciids.h>
#include <graft/host.h>

/*
 * Two power savers show an old copy of the picture until Linux says that it has drawn something new: the compressed copy (FBC) and the one inside
 * a laptop's screen (PSR, Panel Replay). NT draws into the picture without telling anybody, so the screen would stand still.
 */
const char graft_family_options[] = "enable_fbc=0 enable_psr=0 enable_panel_replay=0";

/* ---- Memory that the BIOS set aside for a graphics chip inside the processor ---- */

/* On chips before Meteor Lake Linux reads this very early at boot (arch/x86/kernel/early-quirks.c), newer ones say it in a window of the card.
 * NT's memory list leaves that memory out already, so here it is only a matter of knowing where it is. Chips from 2015 (Skylake) on. */
struct resource intel_graphics_stolen_res = DEFINE_RES_MEM(0, 0);
static const struct pci_device_id old_place[] = {
	INTEL_SKL_IDS(INTEL_VGA_DEVICE, 0), INTEL_BXT_IDS(INTEL_VGA_DEVICE, 0), INTEL_KBL_IDS(INTEL_VGA_DEVICE, 0), INTEL_CFL_IDS(INTEL_VGA_DEVICE, 0),
	INTEL_WHL_IDS(INTEL_VGA_DEVICE, 0), INTEL_CML_IDS(INTEL_VGA_DEVICE, 0), INTEL_GLK_IDS(INTEL_VGA_DEVICE, 0), { }
}, new_place[] = {
	INTEL_ICL_IDS(INTEL_VGA_DEVICE, 0), INTEL_EHL_IDS(INTEL_VGA_DEVICE, 0), INTEL_JSL_IDS(INTEL_VGA_DEVICE, 0), INTEL_TGL_IDS(INTEL_VGA_DEVICE, 0),
	INTEL_RKL_IDS(INTEL_VGA_DEVICE, 0), INTEL_ADLS_IDS(INTEL_VGA_DEVICE, 0), INTEL_ADLP_IDS(INTEL_VGA_DEVICE, 0), INTEL_ADLN_IDS(INTEL_VGA_DEVICE, 0),
	INTEL_RPLS_IDS(INTEL_VGA_DEVICE, 0), INTEL_RPLU_IDS(INTEL_VGA_DEVICE, 0), INTEL_RPLP_IDS(INTEL_VGA_DEVICE, 0), { }
};
static void stolen(struct pci_dev *d)
{
	bool newer = pci_match_id(new_place, d);
	u32 low, high = 0, n;
	u16 ctrl;
	u64 base, size;

	if (d->vendor != PCI_VENDOR_ID_INTEL || (!newer && !pci_match_id(old_place, d))) return;
	pci_read_config_word(d, SNB_GMCH_CTRL, &ctrl);
	n = ctrl >> BDW_GMCH_GMS_SHIFT & BDW_GMCH_GMS_MASK;
	size = n < 0xf0 ? (u64)n * SZ_32M : (u64)(n - 0xf0 + 1) * SZ_4M;
	pci_read_config_dword(d, newer ? INTEL_GEN11_BSM_DW0 : INTEL_BSM, &low);
	if (newer) pci_read_config_dword(d, INTEL_GEN11_BSM_DW1, &high);
	base = (u64)high << 32 | (low & INTEL_BSM_MASK);
	if (!size || !base || ctrl == 0xffff || low == ~0u) return;
	if (host_ram_in(base, size)) { printk("graft: the BIOS says %llx, %llx bytes, is the graphics chip's, but NT uses it. Left alone\n", base, size); return; }
	intel_graphics_stolen_res = (struct resource)DEFINE_RES_MEM(base, size);
	printk("graft: the graphics chip's own piece of memory: %llx, %llx bytes\n", base, size);
}

static int __init stolen_start(void)
{
	struct pci_dev *d = NULL;
	while ((d = pci_get_base_class(PCI_BASE_CLASS_DISPLAY, d))) stolen(d);
	return 0;
}
fs_initcall(stolen_start);

/* The warmest place of the whole processor, in degrees. A graphics chip inside it has no sensor of its own that Linux would tell. -1: it doesn't say */
int graft_processor_heat(void)
{
	u32 top, below;
	if (cpuid_ebx(0) != 0x756e6547 || cpuid_eax(0) < 6 || !(cpuid_eax(6) & BIT(6)) || cpuid_ecx(1) & BIT(31)) return -1; /* "Genu", it has the sensor, and it isn't a virtual PC */
	top = native_rdmsrq(MSR_IA32_TEMPERATURE_TARGET) >> 16 & 0xff;
	below = native_rdmsrq(MSR_IA32_PACKAGE_THERM_STATUS) >> 16 & 0x7f;
	return top > below ? top - below : -1;
}

/* ---- PCI ---- */

static void unmap_bar(void *p) { iounmap(p); }
void __iomem *pcim_iomap(struct pci_dev *d, int bar, unsigned long most)
{
	void __iomem *p = pci_iomap_range(d, bar, 0, most);
	return p && devm_add_action_or_reset(&d->dev, unmap_bar, (void __force *)p) ? NULL : p;
}
int pci_msix_vec_count(struct pci_dev *d) { return -EINVAL; } /* one message for each card, see irq.c */
bool pci_pme_capable(struct pci_dev *d, pci_power_t s) { return false; } /* NT decides who may wake the computer */
u64 pci_rebar_get_possible_sizes(struct pci_dev *d, int bar) { return 0; } /* windows stay as NT set them up, see pci.c */
bool pci_rebar_size_supported(struct pci_dev *d, int bar, int size) { return false; }
resource_size_t pci_rebar_size_to_bytes(int size) { return 1ULL << (size + 20); }
void pci_assign_unassigned_bus_resources(struct pci_bus *b) { }
int pci_bus_read_config_byte(struct pci_bus *b, unsigned int devfn, int at, u8 *v)
{
	struct pci_dev like = { .bus = b, .devfn = devfn };
	return pci_read_config_byte(&like, at, v);
}
int pci_bus_write_config_byte(struct pci_bus *b, unsigned int devfn, int at, u8 v)
{
	struct pci_dev like = { .bus = b, .devfn = devfn };
	return pci_write_config_byte(&like, at, v);
}
void pci_d3cold_enable(struct pci_dev *d) { }
void pci_d3cold_disable(struct pci_dev *d) { }
unsigned long pci_mem_start = 0x10000000;
int pci_dev_present(const struct pci_device_id *ids)
{
	struct pci_dev *d = NULL;
	while ((d = pci_get_device(PCI_ANY_ID, PCI_ANY_ID, d))) if (pci_match_id(ids, d)) { pci_dev_put(d); return 1; }
	return 0;
}

/* ---- Parts of a card that Linux gives to other drivers (its management engine, its flash chip). None of those is here, so they just wait. ---- */

static const struct bus_type auxiliary_bus = { .name = "auxiliary" };
int auxiliary_device_init(struct auxiliary_device *a)
{
	if (!a->dev.parent || !a->name) return -EINVAL;
	a->dev.bus = &auxiliary_bus;
	device_initialize(&a->dev);
	mutex_init(&a->sysfs.lock);
	return 0;
}
int __auxiliary_device_add(struct auxiliary_device *a, const char *module)
{
	int r = dev_set_name(&a->dev, "%s.%s.%d", module, a->name, a->id);
	return r ? r : device_add(&a->dev);
}
/* Arc cards have an I2C controller of their own, for a board controller. Its driver isn't here, so nobody ever reads through this. */
struct regmap { int nothing; };
struct regmap *__devm_regmap_init(struct device *d, const struct regmap_bus *b, void *context, const struct regmap_config *c, struct lock_class_key *k, const char *name)
{
	struct regmap *r = devm_kzalloc(d, sizeof(*r), GFP_KERNEL);
	return r ? r : ERR_PTR(-ENOMEM);
}
const struct bus_type i2c_bus_type = { .name = "i2c" };
struct i2c_adapter *i2c_get_adapter(int n) { return NULL; }
void i2c_put_adapter(struct i2c_adapter *a) { }
struct i2c_adapter *i2c_verify_adapter(struct device *d) { return NULL; }
int i2c_transfer_buffer_flags(const struct i2c_client *c, char *buf, int count, u16 flags) { return -EOPNOTSUPP; }

int device_for_each_child(struct device *d, void *data, device_iter_t fn) { return 0; } /* only asked by screens on MIPI cables that bring a driver along */
int device_create_managed_software_node(struct device *d, const struct property_entry *p, const struct software_node *parent) { return 0; }
void device_link_remove(void *user, struct device *used) { }
int device_match_of_node(struct device *d, const void *node) { return 0; }
int component_add_typed(struct device *d, const struct component_ops *o, int kind) { return 0; } /* PawOS's sound driver doesn't come asking */
struct backlight_device *backlight_device_get_by_name(const char *name) { return NULL; }

/* ---- Settings that Linux lets people make in a folder. There is no such folder, so everything stays at its default. ---- */

void config_group_init(struct config_group *g) { }
void config_group_init_type_name(struct config_group *g, const char *name, const struct config_item_type *t) { }
struct config_item *config_group_find_item(struct config_group *g, const char *name) { return NULL; }
void config_item_put(struct config_item *i) { }
int configfs_register_subsystem(struct configfs_subsystem *s) { return 0; }
void configfs_unregister_subsystem(struct configfs_subsystem *s) { }

/* ---- Programs ---- */

void __mmdrop(struct mm_struct *mm) { WARN_ON(1); }
void kthread_use_mm(struct mm_struct *mm) { WARN_ON(1); }
void kthread_unuse_mm(struct mm_struct *mm) { }
struct task_struct *get_pid_task(struct pid *p, enum pid_type t) { return NULL; }
void __copy_overflow(int size, unsigned long count) { WARN(1, "a copy of %lu bytes doesn't fit in %d\n", count, size); }
int anon_inode_getfd(const char *name, const struct file_operations *o, void *priv, int flags)
{
	int fd = get_unused_fd_flags(flags);
	struct file *f;
	if (fd < 0) return fd;
	f = anon_inode_getfile(name, o, priv, flags);
	if (IS_ERR(f)) { put_unused_fd(fd); return PTR_ERR(f); }
	fd_install(fd, f);
	return fd;
}
int perf_allow_cpu(void) { return -EACCES; } /* watching what other programs do on the card */
ssize_t perf_event_sysfs_show(struct device *d, struct device_attribute *a, char *page) { return 0; }

/* ---- Waiting until nobody looks at old data any more. sched.c has one waiting room for all of SRCU ---- */

int init_srcu_struct_generic(struct srcu_struct *s) { return 0; }
void cleanup_srcu_struct(struct srcu_struct *s) { }
void synchronize_srcu_expedited(struct srcu_struct *s) { synchronize_srcu(s); }
void synchronize_rcu_expedited(void) { synchronize_rcu(); }
unsigned long get_state_synchronize_rcu(void) { return 0; }
void cond_synchronize_rcu(unsigned long state) { synchronize_rcu(); } /* waits although it might not have to: slower, never wrong */
static void rcu_work_ready(struct rcu_head *h) { struct rcu_work *w = container_of(h, struct rcu_work, rcu); queue_work(w->wq, &w->work); }
bool queue_rcu_work(struct workqueue_struct *q, struct rcu_work *w) { w->wq = q; call_rcu(&w->rcu, rcu_work_ready); return true; }

/* ---- Memory ---- */

unsigned int dma_map_sg_attrs(struct device *d, struct scatterlist *sg, int n, enum dma_data_direction dir, unsigned long attrs)
{
	struct scatterlist *s;
	int i;
	for_each_sg(sg, s, n, i) { s->dma_address = sg_phys(s); sg_dma_len(s) = s->length; }
	return n;
}
pteval_t __supported_pte_mask = ~0;
bool pat_enabled(void) { return true; }
void zap_special_vma_range(struct vm_area_struct *v, unsigned long at, unsigned long size) { } /* the view that failed is thrown away as a whole */
int register_oom_notifier(struct notifier_block *n) { return 0; } /* NT never asks us to give memory back */
int unregister_oom_notifier(struct notifier_block *n) { return 0; }
int register_vmap_purge_notifier(struct notifier_block *n) { return 0; }
int unregister_vmap_purge_notifier(struct notifier_block *n) { return 0; }
/* i915 keeps one file for all its views and asks whether it is still alive. Saying no only means that each view gets its own. */
struct file *get_file_active(struct file **f) { return NULL; }

/* ---- The rest ---- */

bool synchronize_hardirq(unsigned int irq) { synchronize_irq(irq); return true; }
int stop_machine(cpu_stop_fn_t fn, void *data, const struct cpumask *cpus)
{
	int r;
	preempt_disable(); /* only this processor stands still. Asked for on Broxton with an IOMMU, and PawOS has no IOMMU */
	r = fn(data);
	preempt_enable();
	return r;
}
u64 ktime_get_raw_fast_ns(void) { return host_time_ns(); }
struct pid *get_task_pid(struct task_struct *t, enum pid_type type) { return NULL; }
void *__symbol_get(const char *name) { return NULL; }
int __i2c_transfer(struct i2c_adapter *a, struct i2c_msg *m, int n) { return a->algo && a->algo->xfer ? a->algo->xfer(a, m, n) : -EOPNOTSUPP; }
int device_create_bin_file(struct device *d, const struct bin_attribute *a) { return 0; }
void device_remove_bin_file(struct device *d, const struct bin_attribute *a) { }
unsigned int tsc_khz; /* how fast the processor's own clock runs */
static int __init tsc_start(void)
{
	u64 t = host_time_ns(), c = rdtsc();
	host_msleep(20);
	t = host_time_ns() - t;
	tsc_khz = t ? div64_u64((rdtsc() - c) * 1000000, t) : 2000000;
	return 0;
}
early_initcall(tsc_start);


u64 local_clock(void) { return host_time_ns(); }
struct device_driver *driver_find(const char *name, const struct bus_type *b) { return NULL; }
int __cond_resched_lock(spinlock_t *l) { return 0; } /* NT takes the processor away by itself */
signed long schedule_timeout_uninterruptible(signed long t) { __set_current_state(TASK_UNINTERRUPTIBLE); return schedule_timeout(t); }
struct uts_namespace init_uts_ns = { .name = { .sysname = "PawOS", .nodename = "pawos", .release = "7.4", .version = "graft", .machine = "x86_64" } };

/* ---- The picture ---- */

u32 graft_picture_pitch(u32 width) { return ALIGN(width * 4, 64); } /* the chip reads 64 bytes at a time */

/* ---- Old Atom tablets shared a wire between the processor and the power chip. PawOS wants modern PCs, and without such a chip nobody else is on that wire ---- */

void iosf_mbi_punit_acquire(void) { }
void iosf_mbi_punit_release(void) { }
void iosf_mbi_assert_punit_acquired(void) { }
int iosf_mbi_register_pmic_bus_access_notifier(struct notifier_block *nb) { return 0; }
int iosf_mbi_unregister_pmic_bus_access_notifier_unlocked(struct notifier_block *nb) { return 0; }
