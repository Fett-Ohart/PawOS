// SPDX-License-Identifier: GPL-2.0-only
/*
 * Our own, but written the way a Linux driver is: tries every new word on "edu", the practice card in QEMU
 * (docs/specs/edu.rst there). Interrupt, threaded interrupt, muting, DMA both ways, reset, saved settings, timers, firmware.
 */
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/interrupt.h>
#include <linux/completion.h>
#include <linux/dma-mapping.h>
#include <linux/firmware.h>
#include <linux/irqdomain.h>
#include <linux/irq.h>
#include <linux/irq_work.h>
#include <linux/workqueue.h>
#include <linux/delay.h>
#include <linux/kthread.h>
#include <linux/timer.h>
#include <linux/hrtimer.h>
#include <linux/random.h>
#include <linux/crc32.h>
#include <linux/rcupdate.h>
#include <asm/fpu/api.h>
#include <asm/set_memory.h>
#include <linux/vmalloc.h>

struct edu { struct pci_dev *pci; void __iomem *io; struct completion hard, late; u32 status; int hards; };
static int bad, good;
#define CHECK(what, ok) do { if (ok) good++; else { bad++; dev_err(&d->pci->dev, "WRONG: %s\n", what); } } while (0)

struct exact { struct hrtimer t; struct completion done; s64 at; };
static enum hrtimer_restart exact_fires(struct hrtimer *t) { struct exact *x = container_of(t, struct exact, t); x->at = ktime_get_ns(); complete(&x->done); return HRTIMER_NORESTART; }

static irqreturn_t edu_hard(int irq, void *p)
{
	struct edu *d = p;
	u32 s = readl(d->io + 0x24);
	if (!s) return IRQ_NONE;
	writel(s, d->io + 0x64);
	d->status = s;
	d->hards++;
	complete(&d->hard);
	return IRQ_WAKE_THREAD;
}
static irqreturn_t edu_late(int irq, void *p) { struct edu *d = p; might_sleep(); msleep(1); complete(&d->late); return IRQ_HANDLED; }

static bool heard(struct edu *d) { return wait_for_completion_timeout(&d->hard, HZ) && wait_for_completion_timeout(&d->late, HZ); }

static bool dma(struct edu *d, dma_addr_t from, dma_addr_t to, u32 n, u32 cmd)
{
	writeq(from, d->io + 0x80);
	writeq(to, d->io + 0x88);
	writeq(n, d->io + 0x90);
	writeq(cmd | 1 | 4, d->io + 0x98);
	return heard(d) && d->status == 0x100;
}

static int inner_map(struct irq_domain *dom, unsigned int irq, irq_hw_number_t hw) { irq_set_chip_and_handler(irq, NULL, handle_simple_irq); return 0; }
static const struct irq_domain_ops inner_ops = { .map = inner_map };
static irqreturn_t inner(int irq, void *p) { complete(p); return IRQ_HANDLED; }
static void soon(struct irq_work *w);
static DECLARE_COMPLETION(soon_done);
static DEFINE_IRQ_WORK(soon_work, soon);
static void soon(struct irq_work *w) { complete(&soon_done); }
static int late_runs;
static void delayed_fn(struct work_struct *w) { late_runs++; }
static DECLARE_DELAYED_WORK(delayed, delayed_fn);

/*
 * Everybody at once: four threads pull at the same lock, list, work and memory for two seconds. Adds up only
 * if locks lock, wake-ups arrive, and nothing is freed while somebody still looks at it. One core passes easily.
 */
struct leaf { struct rcu_head rcu; u32 alive; };
static struct {
	spinlock_t lock, irq;
	struct mutex sleepy;
	unsigned long a, b, c, sum, runs, stale, ticks;
	atomic_long_t want, queued;
	struct leaf __rcu *leaf;
	struct work_struct work[4];
	struct timer_list tick;
	struct completion ball[2];
	unsigned long cpus;
	bool stop, tick_wrong;
} crowd;
static DEFINE_PER_CPU(unsigned long, mine);

static void leaf_free(struct rcu_head *h) { struct leaf *l = container_of(h, struct leaf, rcu); l->alive = 0xdead; kfree(l); }
static void crowd_work(struct work_struct *w) { spin_lock(&crowd.lock); crowd.runs++; spin_unlock(&crowd.lock); }
static void crowd_tick(struct timer_list *t)
{
	unsigned long f;
	spin_lock_irqsave(&crowd.irq, f);
	crowd.ticks++;
	spin_unlock_irqrestore(&crowd.irq, f);
	mod_timer(t, jiffies + 1);
}
static int crowd_member(void *arg)
{
	long me = (long)arg, i, n = 0;
	unsigned long f;
	for (i = 0; !kthread_should_stop(); i++) {
		struct leaf *l, *fresh;
		int cpu;
		u32 *p;

		spin_lock(&crowd.lock); crowd.a++; cpu = smp_processor_id(); __set_bit(cpu, &crowd.cpus); spin_unlock(&crowd.lock);
		spin_lock_irqsave(&crowd.irq, f); crowd.b++; spin_unlock_irqrestore(&crowd.irq, f);
		if (!(i & 15)) { mutex_lock(&crowd.sleepy); crowd.c++; mutex_unlock(&crowd.sleepy); }
		n++;
		preempt_disable(); __this_cpu_inc(mine); preempt_enable();
		if (queue_work(system_wq, &crowd.work[me])) atomic_long_inc(&crowd.queued);
		rcu_read_lock();
		l = rcu_dereference(crowd.leaf);
		if (l && READ_ONCE(l->alive) != 0x1eaf) crowd.stale++;
		rcu_read_unlock();
		if (!(i & 63) && (fresh = kmalloc(sizeof(*fresh), GFP_KERNEL))) {
			fresh->alive = 0x1eaf;
			l = rcu_dereference_protected(xchg(&crowd.leaf, fresh), 1);
			if (l) call_rcu(&l->rcu, leaf_free);
		}
		p = kmalloc(16 << (i & 7), GFP_ATOMIC);
		if (p) { p[0] = p[3] = (u32)(i << 3 | me); cpu_relax(); if (p[0] != (u32)(i << 3 | me) || p[3] != p[0]) crowd.stale++; kfree(p); }
		if (me == 3 && !(i & 127)) { cancel_work_sync(&crowd.work[2]); }
		cond_resched();
	}
	spin_lock(&crowd.lock); crowd.sum += n; spin_unlock(&crowd.lock);
	return n > 0;
}
static int ball_player(void *arg) { int i; for (i = 0; i < 2000; i++) { wait_for_completion(&crowd.ball[0]); complete(&crowd.ball[1]); } return 0; }
static void crowd_test(struct edu *d)
{
	struct task_struct *t[4], *player;
	unsigned long per = 0;
	int i, ok = 0, cpu;
	ktime_t start;

	memset(&crowd, 0, sizeof(crowd));
	spin_lock_init(&crowd.lock); spin_lock_init(&crowd.irq); mutex_init(&crowd.sleepy);
	for (i = 0; i < 4; i++) INIT_WORK(&crowd.work[i], crowd_work);
	init_completion(&crowd.ball[0]); init_completion(&crowd.ball[1]);
	timer_setup(&crowd.tick, crowd_tick, 0);
	mod_timer(&crowd.tick, jiffies + 1);
	for (i = 0; i < 4; i++) t[i] = kthread_run(crowd_member, (void *)(long)i, "crowd%d", i);
	msleep(2000);
	for (i = 0; i < 4; i++) ok += !IS_ERR(t[i]) && kthread_stop(t[i]) == 1;
	timer_shutdown_sync(&crowd.tick);
	for (i = 0; i < 4; i++) flush_work(&crowd.work[i]);
	kfree(rcu_dereference_protected(xchg(&crowd.leaf, NULL), 1));
	rcu_barrier();
	for (cpu = 0; cpu < NR_CPUS && __per_cpu_offset[cpu]; cpu++) per += per_cpu(mine, cpu), per_cpu(mine, cpu) = 0;
	CHECK("all four came back", ok == 4);
	CHECK("plain lock counts right", crowd.a == crowd.sum && crowd.sum);
	CHECK("interrupt lock counts right", crowd.b == crowd.sum);
	CHECK("each processor's own count adds up", per == crowd.sum);
	CHECK("nothing looked at after it was freed", !crowd.stale);
	CHECK("no work done twice", crowd.runs && crowd.runs <= atomic_long_read(&crowd.queued));
	CHECK("the timer kept going", crowd.ticks > 50);
	dev_info(&d->pci->dev, "crowd: %lu rounds on processors %lx, %lu works of %ld, %lu ticks\n", crowd.sum, crowd.cpus, crowd.runs, atomic_long_read(&crowd.queued), crowd.ticks);
	start = ktime_get();
	player = kthread_run(ball_player, NULL, "player");
	for (i = 0; i < 2000; i++) { complete(&crowd.ball[0]); if (!wait_for_completion_timeout(&crowd.ball[1], HZ)) break; }
	CHECK("2000 passes of the ball", i == 2000);
	if (i < 2000) complete_all(&crowd.ball[0]);
	kthread_stop(player);
	dev_info(&d->pci->dev, "ball: 2000 passes in %lld us\n", ktime_us_delta(ktime_get(), start));
}

/* Memory that the card reads past the caches: Linux's words for it, looked up in the page tables afterwards */
extern int graft_page_kind(struct page *p);
static void kinds_test(struct edu *d)
{
	enum { N = 40 };
	struct page *p[N], *next = alloc_page(GFP_KERNEL);
	int i, n, wc = 0, uc = 0, wb = 0;
	u32 *w;
	bool same = true;
	for (n = 0; n < N && (p[n] = alloc_page(GFP_KERNEL)); n++) memset32(page_address(p[n]), n * 77 + 1, PAGE_SIZE / 4);
	set_pages_array_wc(p, n);
	for (i = 0; i < n; i++) wc += graft_page_kind(p[i]) == 2;
	w = vmap(p, n, VM_MAP, pgprot_writecombine(PAGE_KERNEL));
	if (w) for (i = 0; i < n; i++) { same &= w[i * 1024 + 5] == i * 77 + 1; w[i * 1024 + 6] = ~i; }
	wmb();
	for (i = 0; i < n; i++) same &= ((u32 *)page_address(p[i]))[6] == ~i;
	vunmap(w);
	set_pages_array_uc(p, n);
	for (i = 0; i < n; i++) uc += graft_page_kind(p[i]) == 1;
	set_pages_array_wb(p, n);
	for (i = 0; i < n; i++) { wb += graft_page_kind(p[i]) == 0; same &= ((u32 *)page_address(p[i]))[1023] == i * 77 + 1; }
	CHECK("pages for write combining", n == N && wc == N);
	CHECK("pages past the cache", uc == N);
	CHECK("ordinary pages again", wb == N);
	CHECK("their contents stay, seen from both addresses", w && same);
	CHECK("the page next door is left alone", next && !graft_page_kind(next));
	for (i = 0; i < n; i++) __free_page(p[i]);
	if (next) __free_page(next);
}

/* What a chip inside a processor needs: a big window onto memory it doesn't share with NT, and its BIOS from the PC's tables */
void graft_rom_from_firmware(struct pci_dev *d);
static void reserved_memory(struct edu *d)
{
	struct page *own = alloc_page(GFP_KERNEL);
	struct pci_dev *big = pci_get_device(0x1af4, 0x1110, NULL); /* ivshmem-plain with a memory-backend-ram of 2 GB */
	void __iomem *w;

	if (own) {
		dev_info(&d->pci->dev, "the next refusal is part of the test\n");
		w = ioremap(page_to_phys(own), PAGE_SIZE);
		CHECK("no window onto NT's own memory", !w);
		if (w) iounmap(w);
		__free_page(own);
	}
	if (big && pci_resource_n(big, 2)) {
		u32 lo, hi;
		u64 at, n;
		pci_read_config_dword(big, PCI_BASE_ADDRESS_2, &lo);
		pci_read_config_dword(big, PCI_BASE_ADDRESS_3, &hi);
		at = (u64)hi << 32 | (lo & ~15u);
		if (at) {
			pci_write_config_word(big, PCI_COMMAND, PCI_COMMAND_MEMORY);
			for (n = SZ_256M; n <= SZ_2G; n <<= 1) {
				w = ioremap_wc(at, n);
				dev_info(&d->pci->dev, "a window of %llu MB at %llx: %s\n", n >> 20, at, w ? "open" : "refused");
				if (!w) continue;
				writel(0x600df00d + n, w + n - 4);
				writel(n, w);
				mb();
				CHECK("both ends of a big window", readl(w + n - 4) == 0x600df00d + (u32)n && readl(w) == (u32)n);
				iounmap(w);
			}
		}
	}
	pci_dev_put(big);

	d->pci->rom = 0;
	graft_rom_from_firmware(d->pci);
	if (d->pci->rom && (w = ioremap(d->pci->rom, d->pci->romlen))) {
		u32 i, wrong = readw(w) != 0xaa55;
		for (i = 2; i < d->pci->romlen; i++) wrong += readb(w + i) != (u8)(i * 7 + 3);
		CHECK("the BIOS from table VFCT", !wrong);
		iounmap(w);
	}
}

static int edu_probe(struct pci_dev *pci, const struct pci_device_id *id)
{
	struct edu *d = devm_kzalloc(&pci->dev, sizeof(*d), GFP_KERNEL);
	const struct firmware *fw;
	struct irq_domain *dom;
	struct pci_dev *other;
	dma_addr_t bus;
	u8 *mem;
	u16 v;
	int i, irq, err, n;
	ktime_t t;

	if (!d) return -ENOMEM;
	good = bad = late_runs = 0;
	d->pci = pci;
	init_completion(&d->hard);
	init_completion(&d->late);
	pci_set_drvdata(pci, d);
	err = pcim_enable_device(pci);
	if (err) return err;
	d->io = devm_ioremap(&pci->dev, pci_resource_start(pci, 0), pci_resource_len(pci, 0));
	if (!d->io) return -ENOMEM;
	dev_info(&pci->dev, "practice card, version %08x, %llu KB\n", readl(d->io), (u64)pci_resource_len(pci, 0) >> 10);

	writel(0x12345678, d->io + 4);
	CHECK("the card answers", readl(d->io + 4) == ~0x12345678u);

	reserved_memory(d);

	/* settings */
	CHECK("a 64-bit promise", !dma_set_mask_and_coherent(&pci->dev, DMA_BIT_MASK(32)) && dma_get_mask(&pci->dev) == DMA_BIT_MASK(32));
	pci_set_master(pci);
	pci_read_config_word(pci, PCI_COMMAND, &v);
	CHECK("bus master on", v & PCI_COMMAND_MASTER);
	CHECK("finds its MSI entry", pci_find_capability(pci, PCI_CAP_ID_MSI) == pci->msi_cap && pci->msi_cap);
	CHECK("no far settings on an old bus", !pci_find_ext_capability(pci, PCI_EXT_CAP_ID_REBAR));
	pci_save_state(pci);
	pci_write_config_dword(pci, PCI_BASE_ADDRESS_0, 0);
	CHECK("address gone", readl(d->io + 4) != ~0x12345678u);
	pci_restore_state(pci);
	CHECK("address back", readl(d->io + 4) == ~0x12345678u);
	CHECK("no reset on an old card", pci_reset_function(pci) == -ENOTTY);
	for (n = 0, other = NULL; (other = pci_get_base_class(PCI_BASE_CLASS_BRIDGE, other)); n++)
		dev_info(&pci->dev, "sees bridge %04x:%04x %s\n", other->vendor, other->device, pci_name(other));
	CHECK("finds the bridges", n >= 2);
	other = pci_get_domain_bus_and_slot(0, pci->bus->number, pci->devfn);
	CHECK("finds itself", other == pci);
	pci_dev_put(other);

	/* interrupts */
	CHECK("one interrupt", pci_alloc_irq_vectors(pci, 1, 8, PCI_IRQ_ALL_TYPES) == 1);
	irq = pci_irq_vector(pci, 0);
	err = request_threaded_irq(irq, edu_hard, edu_late, IRQF_SHARED, "edu", d);
	if (err) return err;
	t = ktime_get();
	for (i = 0; i < 200; i++) {
		writel(1 + i, d->io + 0x60);
		if (!heard(d) || d->status != 1 + i) { CHECK("interrupt came", false); break; }
	}
	CHECK("200 interrupts, no more and no less", d->hards == 200);
	dev_info(&pci->dev, "%d interrupts with their late half, %lld us\n", d->hards, ktime_us_delta(ktime_get(), t));
	disable_irq(irq);
	writel(7, d->io + 0x60);
	msleep(50);
	CHECK("silent while off", !completion_done(&d->hard) && d->hards == 200);
	enable_irq(irq);

	CHECK("comes when on again", heard(d) && d->status == 7 && d->hards == 201);

	/* the card calculates by itself and says when it is done */
	writel(0x80, d->io + 0x20);
	writel(10, d->io + 8);
	CHECK("10! on the card", heard(d) && readl(d->io + 8) == 3628800);
	writel(0, d->io + 0x20);

	/* memory that the card reads and writes by itself */
	mem = dma_alloc_coherent(&pci->dev, 8192, &bus, GFP_KERNEL);
	if (mem) {
		for (i = 0; i < 4096; i++) mem[i] = i * 7 + (i >> 8);
		CHECK("to the card", dma(d, bus, 0x40000, 4096, 0));
		CHECK("from the card", dma(d, 0x40000, bus + 4096, 4096, 2));
		CHECK("the same bytes", !memcmp(mem, mem + 4096, 4096));
		dma_free_coherent(&pci->dev, 8192, mem, bus);
	} else CHECK("shared memory", false);
	mem = kmalloc(4096, GFP_KERNEL);
	if (mem) {
		memset(mem, 0, 4096);
		bus = dma_map_single(&pci->dev, mem, 4096, DMA_FROM_DEVICE);
		CHECK("into ordinary memory", !dma_mapping_error(&pci->dev, bus) && dma(d, 0x40000, bus, 4096, 2));
		dma_unmap_single(&pci->dev, bus, 4096, DMA_FROM_DEVICE);
		for (i = 0; i < 4096 && mem[i] == (u8)(i * 7 + (i >> 8)); i++) ;
		CHECK("the same bytes there", i == 4096);
		kfree(mem);
	}

	/* interrupts inside a card */
	dom = irq_domain_create_linear(NULL, 64, &inner_ops, d);
	if (!IS_ERR_OR_NULL(dom)) {
		DECLARE_COMPLETION_ONSTACK(c);
		int in = irq_create_mapping(dom, 9);
		CHECK("a number for the inner line", in && irq_create_mapping(dom, 9) == in && irq_create_mapping(dom, 10) != in);
		CHECK("listens to it", !request_irq(in, inner, 0, "inner", &c));
		generic_handle_domain_irq(dom, 9);
		CHECK("inner line rings", completion_done(&c));
		CHECK("nobody at another", generic_handle_domain_irq(dom, 11) == -EINVAL);
		free_irq(in, &c);
		irq_domain_remove(dom);
	} else CHECK("inner lines", false);

	/* the new corners of the clockwork */
	{
		unsigned long f;
		bool early;
		local_irq_save(f);
		irq_work_queue(&soon_work);
		early = completion_done(&soon_done);
		local_irq_restore(f);
		CHECK("irq_work waits for the lock's end", !early && wait_for_completion_timeout(&soon_done, HZ));
		irq_work_sync(&soon_work);
		reinit_completion(&soon_done);
	}
	disable_delayed_work_sync(&delayed);
	CHECK("switched-off work isn't taken", !schedule_delayed_work(&delayed, 0));
	msleep(20);
	CHECK("switched-off work doesn't run", !late_runs);
	enable_delayed_work(&delayed);
	schedule_delayed_work(&delayed, 1);
	flush_delayed_work(&delayed);
	CHECK("switched-on work runs once", late_runs == 1);
	kernel_fpu_begin();
	asm volatile("pxor %%xmm7, %%xmm7" : : : "memory");
	CHECK("no switching while calculating", in_atomic());
	kernel_fpu_end();
	CHECK("switching again after", !in_atomic());
	CHECK("a missing file is missing", firmware_request_nowarn(&fw, "paw/nothing.bin", &pci->dev) == -ENOENT);
	err = request_firmware(&fw, "paw/test.bin", &pci->dev);
	if (!err) {
		for (i = 0; i < fw->size && fw->data[i] == (u8)(i * 13); i++) ;
		CHECK("a firmware file, byte for byte", fw->size == 70000 && i == fw->size);
		release_firmware(fw);
	} else CHECK("a firmware file", false);

	{	/* 40 exact timers of 3 ms, each started by the one before */
		s64 worst = 0, sum = 0, early = 0; int i;
		struct exact x;
		msleep(50); /* NT's finer clock is switched on a moment after the first one */
		for (i = 0; i < 41; i++) {
			s64 t;
			init_completion(&x.done);
			hrtimer_setup_on_stack(&x.t, exact_fires, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
			t = ktime_get_ns(); hrtimer_start(&x.t, ms_to_ktime(3), HRTIMER_MODE_REL);
			if (!wait_for_completion_timeout(&x.done, HZ)) { sum = -1; hrtimer_cancel(&x.t); break; }
			t = x.at - t - 3 * NSEC_PER_MSEC; /* how late */
			if (!i) { msleep(100); continue; }
			sum += t; worst = max(worst, t); early = min(early, t);
		}
		dev_info(&d->pci->dev, "exact timers: %lld us late on average, %lld at worst\n", div_s64(sum, 40000), div_s64(worst, 1000));
		CHECK("exact timers fire, never early", sum >= 0 && !early);
		CHECK("and are late by less than a coarse tick", sum >= 0 && sum / 40 < 6 * NSEC_PER_MSEC);
	}
	{	/* randomness: half the bits are set, no number comes twice */
		u64 *r = kvmalloc_array(4096, 8, GFP_KERNEL); int i, k, ones = 0, twice = 0;
		if (r) {
			get_random_bytes(r, 4096 * 8);
			for (i = 0; i < 4096; i++) ones += hweight64(r[i]);
			for (i = 0; i < 4096; i++) for (k = 0; k < i; k++) twice += r[i] == r[k];
		}
		CHECK("random numbers look random", r && !twice && ones > 131072 - 1300 && ones < 131072 + 1300);
		kvfree(r);
	}
	CHECK("checksums (CRC-32)", ~crc32_le(~0, "123456789", 9) == 0xcbf43926);
	CHECK("the driver knows it is in a virtual machine", boot_cpu_has(X86_FEATURE_HYPERVISOR));
	kinds_test(d);
	crowd_test(d);

	dev_info(&pci->dev, "%s: %d right, %d wrong\n", bad ? "FAIL" : "PASS", good, bad);
	return 0;
}
static void edu_remove(struct pci_dev *pci)
{
	struct edu *d = pci_get_drvdata(pci);
	free_irq(pci_irq_vector(pci, 0), d);
	pci_free_irq_vectors(pci);
}
static const struct pci_device_id edu_ids[] = { { PCI_DEVICE(0x1234, 0x11e8) }, { } };
static struct pci_driver edu_driver = { .name = "edu", .id_table = edu_ids, .probe = edu_probe, .remove = edu_remove };
module_pci_driver(edu_driver);
MODULE_LICENSE("GPL");
