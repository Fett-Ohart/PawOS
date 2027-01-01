// SPDX-License-Identifier: GPL-2.0-only
/* The log, start-up, and small change */
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/radix-tree.h>
#include <linux/maple_tree.h>
#include <linux/random.h>
#include <linux/crc32.h>
#include <linux/crc32poly.h>
#include <crypto/chacha.h>
#include <asm/archrandom.h>
#include <asm/cpuid/api.h>
#include <linux/moduleparam.h>
#include <linux/cpuhotplug.h>
#include <linux/i2c.h>
#include <linux/property.h>
#include <linux/backlight.h>
#include <asm/video.h>
#include <linux/fb.h>
#include <linux/sysctl.h>
#include <linux/sysfs.h>
#include <linux/notifier.h>
#include <linux/trace_events.h>
#include <video/cmdline.h>
#include <asm/processor.h>
#include <asm/fpu/api.h>
#include <graft/host.h>

/* ---- The log ---- */

static bool talkative; /* the option graft.talkative=1: debug messages too. Which ones, the driver's own options say, such as drm.debug=0x6 */
__module_param_call("graft.", talkative, &param_ops_bool, &talkative, 0, -1, 0);

int _printk(const char *fmt, ...)
{
	char line[400];
	va_list a;
	const char *p = line;
	int n;
	va_start(a, fmt);
	n = vscnprintf(line, sizeof(line), fmt, a);
	va_end(a);
	while (p[0] == KERN_SOH_ASCII && p[1]) {
		if (p[1] == '7' && !talkative) return n; /* debug */
		p += 2;
	}
	host_log(p);
	return n;
}
int vprintk(const char *fmt, va_list a)
{
	struct va_format v; va_list b;
	va_copy(b, a); v.fmt = fmt; v.va = &b; _printk("%pV", &v); va_end(b);
	return 0;
}
int _printk_deferred(const char *fmt, ...)
{
	struct va_format v; va_list a;
	va_start(a, fmt); v.fmt = fmt; v.va = &a; _printk("%pV", &v); va_end(a);
	return 0;
}
void panic(const char *fmt, ...)
{
	static char line[300];
	va_list a;
	va_start(a, fmt); vsnprintf(line, sizeof(line), fmt, a); va_end(a);
	host_panic(line);
	for (;;) ;
}
void warn_slowpath_fmt(const char *file, int l, unsigned taint, const char *fmt, ...)
{
	struct va_format v; va_list a;
	printk("graft: WARNING at %s:%d, called from %px\n", file, l, __builtin_return_address(0));
	if (!fmt) return;
	va_start(a, fmt); v.fmt = fmt; v.va = &a; printk("  %pV", &v); va_end(a);
}
void __warn_printk(const char *fmt, ...)
{
	struct va_format v; va_list a;
	va_start(a, fmt); v.fmt = fmt; v.va = &a; printk("graft: WARNING %pV", &v); va_end(a);
}
void dump_stack(void) { }
void dump_stack_lvl(const char *l) { }
int oops_in_progress;

/* A word nobody has taught us yet. Loud, so that it is noticed. */
void graft_missing(const char *name) { printk("graft: MISSING WORD used: %s\n", name); }

/* ---- Processor ---- */

struct cpuinfo_x86 boot_cpu_data __read_mostly; /* few features claimed (graft_cpu_init): drivers then use their plain code */
/*
 * AMD's display code calculates with fractions. NT lets kernel code do that too, but expects some of the
 * registers back unchanged, and the program that was interrupted wants all of them. No switching in between.
 */
static struct { u8 regs[512]; } __aligned(64) fpu_was[NR_CPUS];
void kernel_fpu_begin_mask(unsigned int m)
{
	static const u32 normal = 0x1f80;
	preempt_disable();
	asm volatile("fxsave64 %0" : "=m"(fpu_was[smp_processor_id()]));
	asm volatile("fninit; ldmxcsr %0" : : "m"(normal));
}
void kernel_fpu_end(void)
{
	asm volatile("fxrstor64 %0" : : "m"(fpu_was[smp_processor_id()]));
	preempt_enable();
}
void wbinvd_on_all_cpus(void) { host_empty_caches(); }
int __cpuhp_setup_state(enum cpuhp_state s, const char *n, bool i, int (*up)(unsigned int), int (*down)(unsigned int), bool m) { return 0; }
bool static_key_initialized = true;

/*
 * ---- Randomness ----
 * Linux's own ChaCha20 stretches a key. The key comes from the processor's random number generator where there is one, and from when things
 * happen, counted in processor cycles. Half of every block replaces the key, so nobody can work out later what came before.
 */
static struct chacha_state pool = { .x = { 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574 } };
static DEFINE_RAW_SPINLOCK(pool_lock);
static bool pool_ready;

static void pool_stir(void) /* under the lock */
{
	u8 out[CHACHA_BLOCK_SIZE] __aligned(4);
	unsigned long r = 0;
	int i, k, have = 0;
	bool seed = cpuid_eax(0) >= 7 && cpuid_ebx(7) & BIT(18), rand = cpuid_ecx(1) & BIT(30);
	for (i = 0; i < 64; i++) {
		if (seed) have += rdseed_long(&r);
		else if (rand) have += rdrand_long(&r);
		r ^= rol64(rdtsc(), i) ^ host_time_ns();
		pool.x[4 + i % 4 * 2] ^= r;
		pool.x[5 + i % 4 * 2] ^= r >> 32;
		chacha20_block(&pool, out);
		for (k = 0; k < 8; k++) pool.x[4 + k] ^= ((u32 *)out)[k];
	}
	memzero_explicit(out, sizeof(out));
	if (!pool_ready) pr_info("random: %d of 64 numbers from the processor, the rest from timing\n", have);
	pool_ready = true;
}
void get_random_bytes(void *b, size_t n)
{
	u8 out[CHACHA_BLOCK_SIZE] __aligned(4);
	static u32 since;
	while (n) {
		size_t k = min_t(size_t, n, 32);
		unsigned long f;
		raw_spin_lock_irqsave(&pool_lock, f);
		if (!pool_ready || ++since > 1 << 16) { pool_stir(); since = 0; }
		pool.x[14] ^= rdtsc();
		chacha20_block(&pool, out);
		memcpy(&pool.x[4], out, 32);
		raw_spin_unlock_irqrestore(&pool_lock, f);
		memcpy(b, out + 32, k);
		b += k; n -= k;
	}
	memzero_explicit(out, sizeof(out));
}
u64 get_random_u64(void) { u64 r; get_random_bytes(&r, sizeof(r)); return r; }
u32 get_random_u32(void) { return get_random_u64(); }
u16 get_random_u16(void) { return get_random_u64(); }
u8 get_random_u8(void) { return get_random_u64(); }
u32 __get_random_u32_below(u32 n) { return mul_u64_u32_shr(get_random_u32(), n, 32); }
/* Linux's own uses a table that its build makes. Few ask, and only for short pieces. */
u32 crc32_le(u32 crc, const void *p, size_t n)
{
	const u8 *b = p;
	int i;
	while (n--) for (crc ^= *b++, i = 0; i < 8; i++) crc = crc >> 1 ^ (crc & 1 ? CRC32_POLY_LE : 0);
	return crc;
}
u32 crc32_be(u32 crc, const void *p, size_t n)
{
	const u8 *b = p;
	int i;
	while (n--) for (crc ^= (u32)*b++ << 24, i = 0; i < 8; i++) crc = crc << 1 ^ (crc >> 31 ? CRC32_POLY_BE : 0);
	return crc;
}
int execute_with_initialized_rng(struct notifier_block *nb) { return nb->notifier_call(nb, 0, NULL); }

/* ---- Things that don't exist here, and saying so is the right answer ---- */

int __request_module(bool wait, const char *fmt, ...) { return -ENOENT; }
#ifdef CONFIG_DRM
struct backlight_device *devm_of_find_backlight(struct device *d) { return NULL; }
#endif
bool video_is_primary_device(struct device *d) { return true; } /* NT asked us to run this one */
bool video_firmware_drivers_only(void) { return false; }
const char *video_get_options(const char *n) { return NULL; }
struct i2c_client *i2c_new_client_device(struct i2c_adapter *a, struct i2c_board_info const *i) { return ERR_PTR(-ENODEV); }
void i2c_unregister_device(struct i2c_client *c) { }
int overflowuid = 65534, overflowgid = 65534;
const struct trace_print_flags pageflag_names[] = { {0, NULL} }, gfpflag_names[] = { {0, NULL} }, vmaflag_names[] = { {0, NULL} };

/* ---- Start-up: the init functions every Linux file left in its .initcall section ---- */

int graft_mm_init(void);
void graft_sched_init(void);
extern initcall_t __initcalls_start[], __initcalls_end[];

void graft_sched_end(void);
void graft_mm_end(void);
void graft_irq_end(void);
void graft_pci_forget(void);
void graft_cpu_init(void);
void rcu_barrier(void);
extern exitcall_t __exitcalls_start[], __exitcalls_end[];
static int started;

/*
 * ---- A driver's options: "name=value name=value", the same names as on Linux's command line ----
 * They come from the value Options in the driver's registry key, and are set before the driver starts.
 */
#define SETTER(kind, type, how) \
	static int set_##kind(const char *v, const struct kernel_param *p) { return how(v, 0, (type *)p->arg); } \
	const struct kernel_param_ops param_ops_##kind = { .set = set_##kind };
SETTER(int, int, kstrtoint) SETTER(uint, unsigned int, kstrtouint) SETTER(hexint, unsigned int, kstrtouint)
SETTER(ulong, unsigned long, kstrtoul) SETTER(ullong, unsigned long long, kstrtoull)
static int set_bool(const char *v, const struct kernel_param *p) { return kstrtobool(v, (bool *)p->arg); }
static int set_bint(const char *v, const struct kernel_param *p) { bool b; int e = kstrtobool(v, &b); if (!e) *(int *)p->arg = b; return e; }
static int set_charp(const char *v, const struct kernel_param *p) { *(const char **)p->arg = v; return 0; } /* our copy stays as long as the driver */
static int set_string(const char *v, const struct kernel_param *p) { return strscpy(p->str->string, v, p->str->maxlen) < 0 ? -ENOSPC : 0; }
/* "name=1,2,3": a list */
static int set_array(const char *v, const struct kernel_param *p)
{
	const struct kparam_array *a = p->arr;
	struct kernel_param one = *p;
	char text[100], *rest = text, *part;
	unsigned int n = 0;
	int e;
	strscpy(text, v);
	while ((part = strsep(&rest, ","))) {
		if (n >= a->max) return -EINVAL;
		one.arg = a->elem + a->elemsize * n++;
		if ((e = a->ops->set(part, &one))) return e;
	}
	if (a->num) *a->num = n;
	return 0;
}
const struct kernel_param_ops param_array_ops = { .set = set_array };
const struct kernel_param_ops param_ops_bool = { .set = set_bool }, param_ops_bint = { .set = set_bint }, param_ops_charp = { .set = set_charp }, param_ops_string = { .set = set_string };

extern const struct kernel_param __param_start[], __param_end[];
static char options[256];
BORDER void kpi_options(const char *text) { strscpy(options, text, sizeof(options)); }
/* What a family of drivers needs different from Linux's own default. The user's options come after it and win. */
const char __weak graft_family_options[] = "";
static void set_options_from(char *rest)
{
	char *one, *value;
	while (rest) {
		const struct kernel_param *p;
		int e = -ENOENT;
		/* name=value, or name="a value with spaces" */
		one = skip_spaces(rest);
		value = one + strcspn(one, "= ");
		if (*value != '=') { rest = *value ? value + 1 : NULL; continue; }
		*value++ = 0;
		if (*value == '"') { rest = ++value; strsep(&rest, "\""); } else { rest = value; strsep(&rest, " "); }
		for (p = __param_start; p < __param_end; p++) {
			const char *name = strrchr(p->name, '.'), *dot = strchr(one, '.');
			if (strcmp(name ? name + 1 : p->name, dot ? dot + 1 : one)) continue;
			if (dot && strncmp(p->name, one, dot - one)) continue; /* "nouveau.debug" is the one in nouveau_drm, not the graphics core's */
			e = p->ops->set ? p->ops->set(value, p) : -EINVAL;
			break;
		}
		if (e) printk("graft: option %s doesn't work: %d\n", one, e); else printk("graft: option %s=%s\n", one, strstr(one, "password") ? "(not shown)" : value);
	}
}
static void set_options(void)
{
	static char family[200];
	strscpy(family, graft_family_options, sizeof(family));
	set_options_from(family);
	set_options_from(options);
}

BORDER int kpi_start(void)
{
	initcall_t *c;
	if (started) return 0;
	started = 1;
	if (graft_mm_init()) return -ENOMEM;
	printk("graft: base %px\n", kpi_start);
	graft_cpu_init();
	radix_tree_init();
	maple_tree_init();
	graft_sched_init();
	set_options();
	for (c = __initcalls_start; c < __initcalls_end; c++) {
		int r = (*c)();
		if (r) printk("graft: init function %ld of %ld says %d\n", (long)(c - __initcalls_start), (long)(__initcalls_end - __initcalls_start), r);
	}
	return 0;
}

/* The same way back: every exit function, the last one first, then our own threads and memory */
void graft_platform_end(void);
BORDER void kpi_end(void)
{
	exitcall_t *c;
	if (!started) return;
	for (c = __exitcalls_end; c-- > __exitcalls_start;) (*c)();
	graft_platform_end();
	rcu_barrier();
	graft_irq_end();
	graft_pci_forget();
	graft_sched_end();
	graft_mm_end();
	started = 0;
}

/* ---- The text of Linux's small files, see include/linux/sysfs.h. A driver hands over one whole page ---- */

int sysfs_emit(char *buf, const char *fmt, ...)
{
	va_list a;
	int n;
	va_start(a, fmt);
	n = vscnprintf(buf, PAGE_SIZE, fmt, a);
	va_end(a);
	return n;
}
int sysfs_emit_at(char *buf, int at, const char *fmt, ...)
{
	va_list a;
	int n;
	if (at < 0 || at >= PAGE_SIZE) return 0;
	va_start(a, fmt);
	n = vscnprintf(buf + at, PAGE_SIZE - at, fmt, a);
	va_end(a);
	return n;
}
