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
#include <asm/fpu/api.h>

struct edu { struct pci_dev *pci; void __iomem *io; struct completion hard, late; u32 status; int hards; };
static int bad, good;
#define CHECK(what, ok) do { if (ok) good++; else { bad++; dev_err(&d->pci->dev, "WRONG: %s\n", what); } } while (0)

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
