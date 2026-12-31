// SPDX-License-Identifier: GPL-2.0-only
/*
 * Interrupts. NT owns the real ones and calls us twice: in the interrupt we only ask "ours?" and quiet
 * the card with its own mute switch (every card since 2002 has one), and in a DPC Linux's handlers run.
 */
#include <linux/pci.h>
#include <linux/interrupt.h>
#include <linux/irq.h>
#include <linux/irqdomain.h>
#include <linux/slab.h>
#include <linux/workqueue.h>
#include <graft/host.h>

struct handler { struct list_head link; unsigned int irq; irq_handler_t fn, late; void *dev; const char *name; struct work_struct work; };
/* A line exists once somebody hangs a handler on it or gives it a number */
struct line { struct list_head link; unsigned int irq; int off, running; bool missed, muted; struct pci_dev *card; struct irq_domain *domain; irq_hw_number_t hw; };
static LIST_HEAD(handlers);
static LIST_HEAD(lines);
static DEFINE_SPINLOCK(irq_lock);
static atomic_t next_made_up = ATOMIC_INIT(1024); /* NT's numbers are smaller */

static struct line *line_get(unsigned int irq, bool make)
{
	struct line *l, *n = NULL;
	unsigned long f;
	if (make) n = kzalloc(sizeof(*n), GFP_ATOMIC);
	spin_lock_irqsave(&irq_lock, f);
	list_for_each_entry(l, &lines, link) if (l->irq == irq) goto out;
	l = n;
	if (n) { n->irq = irq; list_add(&n->link, &lines); n = NULL; }
out:
	spin_unlock_irqrestore(&irq_lock, f);
	kfree(n);
	return l;
}

static void late_fn(struct work_struct *w) { struct handler *h = container_of(w, struct handler, work); h->late(h->irq, h->dev); }

/* At DISPATCH_LEVEL, one round at a time for each line. Returns how many handlers there are, 0 if the line is
 * off, -1 if another processor is at it: that one goes round again for us. */
static int line_run(struct line *l)
{
	struct handler *h;
	unsigned long f;
	int count = 0;

	spin_lock_irqsave(&irq_lock, f);
	if (l->off || l->running) { count = l->running ? -1 : 0; l->missed = true; spin_unlock_irqrestore(&irq_lock, f); return count; }
	l->running = 1;
	do {
		count = 0;
		l->missed = false;
		spin_unlock_irqrestore(&irq_lock, f);
		/* free_irq() waits until running is 0 before it frees a handler, so the list is safe to walk */
		list_for_each_entry_rcu(h, &handlers, link, true) {
			irqreturn_t r;
			if (h->irq != l->irq) continue;
			r = h->fn ? h->fn(h->irq, h->dev) : IRQ_WAKE_THREAD;
			if (r == IRQ_WAKE_THREAD && h->late) queue_work(system_highpri_wq, &h->work);
			count++;
		}
		spin_lock_irqsave(&irq_lock, f);
	} while (l->missed && !l->off);
	l->running = 0;
	spin_unlock_irqrestore(&irq_lock, f);
	return count;
}

static void mute(struct pci_dev *d, bool on)
{
	u16 v, want;
	if (d->msi_enabled || d->msix_enabled) return;
	pci_read_config_word(d, PCI_COMMAND, &v);
	want = on ? v | PCI_COMMAND_INTX_DISABLE : v & ~PCI_COMMAND_INTX_DISABLE;
	if (want != v) pci_write_config_word(d, PCI_COMMAND, want);
}
/* As long as nobody listens, the card stays quiet. Otherwise it would call us forever. */
static void line_fire(struct line *l)
{
	unsigned long f;
	int heard = line_run(l);
	if (heard < 0) return;
	spin_lock_irqsave(&irq_lock, f);
	l->muted = !heard || l->off;
	if (l->card && !l->muted) mute(l->card, false);
	spin_unlock_irqrestore(&irq_lock, f);
}

int request_threaded_irq(unsigned int irq, irq_handler_t fn, irq_handler_t late, unsigned long flags, const char *name, void *dev)
{
	struct handler *h = kzalloc(sizeof(*h), GFP_KERNEL);
	struct line *l = line_get(irq, true);
	unsigned long f;
	if (!h || !l) { kfree(h); return -ENOMEM; }
	*h = (struct handler){ .irq = irq, .fn = fn, .late = late, .dev = dev, .name = name };
	INIT_WORK(&h->work, late_fn);
	spin_lock_irqsave(&irq_lock, f);
	list_add_tail_rcu(&h->link, &handlers);
	spin_unlock_irqrestore(&irq_lock, f);
	if (READ_ONCE(l->muted)) { local_bh_disable(); line_fire(l); local_bh_enable(); }
	return 0;
}
void synchronize_irq(unsigned int irq)
{
	struct line *l = line_get(irq, false);
	if (l) while (READ_ONCE(l->running)) cpu_relax();
}
const void *free_irq(unsigned int irq, void *dev)
{
	struct handler *h, *found = NULL;
	const char *name;
	unsigned long f;
	spin_lock_irqsave(&irq_lock, f);
	list_for_each_entry(h, &handlers, link) if (h->irq == irq && h->dev == dev) { found = h; list_del_rcu(&h->link); break; }
	spin_unlock_irqrestore(&irq_lock, f);
	if (!found) { WARN(1, "freeing an interrupt nobody took: %u\n", irq); return NULL; }
	synchronize_irq(irq);
	synchronize_rcu();
	cancel_work_sync(&found->work);
	name = found->name;
	kfree(found);
	return name;
}
struct irq_kept { unsigned int irq; void *dev; };
static void irq_let_go(struct device *d, void *res) { struct irq_kept *k = res; free_irq(k->irq, k->dev); }
static int irq_same(struct device *d, void *res, void *what) { struct irq_kept *a = res, *b = what; return a->irq == b->irq && a->dev == b->dev; }
int devm_request_threaded_irq(struct device *d, unsigned int irq, irq_handler_t fn, irq_handler_t late, unsigned long flags, const char *name, void *dev)
{
	struct irq_kept *k = devres_alloc(irq_let_go, sizeof(*k), GFP_KERNEL);
	int err;
	if (!k) return -ENOMEM;
	err = request_threaded_irq(irq, fn, late, flags, name ?: dev_name(d), dev);
	if (err) { devres_free(k); return err; }
	*k = (struct irq_kept){ irq, dev };
	devres_add(d, k);
	return 0;
}
void devm_free_irq(struct device *d, unsigned int irq, void *dev)
{
	struct irq_kept k = { irq, dev };
	WARN_ON(devres_release(d, irq_let_go, irq_same, &k));
}
void disable_irq_nosync(unsigned int irq)
{
	struct line *l = line_get(irq, true);
	unsigned long f;
	spin_lock_irqsave(&irq_lock, f);
	if (l) l->off++;
	spin_unlock_irqrestore(&irq_lock, f);
}
void disable_irq(unsigned int irq) { disable_irq_nosync(irq); synchronize_irq(irq); }
void enable_irq(unsigned int irq)
{
	struct line *l = line_get(irq, false);
	unsigned long f;
	bool again = false;
	spin_lock_irqsave(&irq_lock, f);
	if (l && l->off && !--l->off) again = l->missed || l->muted;
	spin_unlock_irqrestore(&irq_lock, f);
	if (again) { local_bh_disable(); line_fire(l); local_bh_enable(); }
}

/* ---- What NT calls ---- */

BORDER int kpi_irq_quiet(void *dev)
{
	struct pci_dev *d = dev;
	u32 v;
	if (d->msi_enabled || d->msix_enabled) return 1; /* these are never shared and need no quieting */
	pci_read_config_dword(d, PCI_COMMAND, &v);       /* the command below, the status above */
	if (v == ~0u || !(v >> 16 & PCI_STATUS_INTERRUPT) || v & PCI_COMMAND_INTX_DISABLE) return 0;
	pci_write_config_word(d, PCI_COMMAND, v | PCI_COMMAND_INTX_DISABLE);
	return 1;
}
BORDER void kpi_irq_work(void *dev)
{
	struct pci_dev *d = dev;
	struct line *l = line_get(d->irq, true);
	if (!l) return;
	l->card = d;
	line_fire(l);
}

/* NT picks the kind of interrupt when it sets the card up, one for each card. So one it is. */
int pci_alloc_irq_vectors(struct pci_dev *d, unsigned int min, unsigned int max, unsigned int flags) 
{
	if (min > 1) return -ENOSPC;
	if (!d->irq) return -ENODEV;
	return flags & (d->msi_enabled ? PCI_IRQ_MSI : PCI_IRQ_INTX) ? 1 : -ENOSPC; /* a driver sets the card up for the kind it is told */
}
int pci_alloc_irq_vectors_affinity(struct pci_dev *d, unsigned int min, unsigned int max, unsigned int flags, struct irq_affinity *a) { return pci_alloc_irq_vectors(d, min, max, flags); }
const struct cpumask *pci_irq_get_affinity(struct pci_dev *d, int n) { return NULL; } /* any */
int __irq_apply_affinity_hint(unsigned int irq, const struct cpumask *m, bool set) { return 0; } /* NT chooses the processor */
void pci_free_irq_vectors(struct pci_dev *d) { }
int pci_irq_vector(struct pci_dev *d, unsigned int n) { return n ? -EINVAL : d->irq; }
/* The older way of asking for the same. "Yes" only if NT set the card up like that */
int pci_enable_msi(struct pci_dev *d) { return d->msi_enabled ? 0 : -ENOSPC; }
void pci_disable_msi(struct pci_dev *d) { } /* it stays as NT set it up */
int pci_enable_msix_range(struct pci_dev *d, struct msix_entry *e, int min, int max) { return -ENOSPC; }
void pci_disable_msix(struct pci_dev *d) { }
void pci_restore_msi_state(struct pci_dev *d) { }

/* ---- Interrupts inside a card: AMD's chips send numbered messages, and some numbers belong to others ---- */

struct irq_domain *irq_domain_instantiate(const struct irq_domain_info *i)
{
	struct irq_domain *d = kzalloc(struct_size(d, revmap, 0), GFP_KERNEL);
	int err;
	if (!d) return ERR_PTR(-ENOMEM);
	d->name = "card";
	d->ops = i->ops;
	d->host_data = i->host_data;
	d->hwirq_max = i->hwirq_max;
	d->exit = i->exit;
	mutex_init(&d->mutex);
	err = i->init ? i->init(d) : 0;
	if (err) { kfree(d); return ERR_PTR(err); }
	return d;
}
static struct line *domain_line(struct irq_domain *d, irq_hw_number_t hw)
{
	struct line *l, *found = NULL;
	unsigned long f;
	spin_lock_irqsave(&irq_lock, f);
	list_for_each_entry(l, &lines, link) if (l->domain == d && l->hw == hw) { found = l; break; }
	spin_unlock_irqrestore(&irq_lock, f);
	return found;
}
unsigned int irq_create_mapping_affinity(struct irq_domain *d, irq_hw_number_t hw, const struct irq_affinity_desc *a)
{
	struct line *l;
	unsigned int irq = 0;
	mutex_lock(&d->mutex);
	if ((l = domain_line(d, hw))) irq = l->irq;
	else if ((l = line_get(atomic_inc_return(&next_made_up), true))) {
		if (!d->ops->map || !d->ops->map(d, l->irq, hw)) { l->hw = hw; smp_store_release(&l->domain, d); irq = l->irq; }
	}
	mutex_unlock(&d->mutex);
	return irq;
}
void irq_domain_remove(struct irq_domain *d)
{
	struct line *l, *n;
	unsigned long f;
	if (d->exit) d->exit(d);
	spin_lock_irqsave(&irq_lock, f);
	list_for_each_entry_safe(l, n, &lines, link) if (l->domain == d) { list_del(&l->link); kfree(l); }
	spin_unlock_irqrestore(&irq_lock, f);
	kfree(d);
}
int generic_handle_domain_irq(struct irq_domain *d, irq_hw_number_t hw)
{
	struct line *l = domain_line(d, hw);
	if (!l) return -EINVAL;
	local_bh_disable();
	line_run(l);
	local_bh_enable();
	return 0;
}
/* The same without a domain: a driver makes up a number and hands it to another driver */
int __irq_alloc_descs(int irq, unsigned int from, unsigned int count, int node, struct module *owner, const struct irq_affinity_desc *a)
{
	int n = count == 1 ? atomic_inc_return(&next_made_up) : -EINVAL;
	return n < 0 || line_get(n, true) ? n : -ENOMEM;
}
void irq_free_descs(unsigned int irq, unsigned int count)
{
	struct line *l = line_get(irq, false);
	unsigned long f;
	if (!l) return;
	synchronize_irq(irq);
	spin_lock_irqsave(&irq_lock, f);
	list_del(&l->link);
	spin_unlock_irqrestore(&irq_lock, f);
	kfree(l);
}
int irq_set_chip_data(unsigned int irq, void *data) { return 0; }
int generic_handle_irq_safe(unsigned int irq)
{
	struct line *l = line_get(irq, false);
	if (!l) return -EINVAL;
	local_bh_disable();
	line_run(l);
	local_bh_enable();
	return 0;
}
/* Linux describes here how to quiet the inner line. AMD's own functions for it are empty. */
void irq_set_chip_and_handler_name(unsigned int irq, const struct irq_chip *c, irq_flow_handler_t h, const char *name) { }
void handle_simple_irq(struct irq_desc *desc) { }

void graft_irq_end(void)
{
	struct handler *h;
	struct line *l, *n;
	list_for_each_entry(h, &handlers, link) printk("graft: interrupt %u still belongs to %s\n", h->irq, h->name);
	list_for_each_entry_safe(l, n, &lines, link) { list_del(&l->link); kfree(l); }
}
