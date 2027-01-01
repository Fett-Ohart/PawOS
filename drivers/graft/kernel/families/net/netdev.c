// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     Network cards for drivers built on Linux's real headers: what Linux's net/core/dev.c does for a driver,
 *              and the way of a packet to and from NT (ndis/ndis_glue.c). Packets themselves are Linux's own (skbuff.c).
 *              There is no Linux network stack here: NT has one.
 */
#include <linux/netdevice.h>
#include <linux/etherdevice.h>
#include <linux/rtnetlink.h>
#include <linux/ethtool.h>
#include <linux/pci.h>
#include <linux/if_vlan.h>
#include <net/net_namespace.h>
#include <net/hotdata.h>
#include <net/gro.h>
#include <net/netdev_lock.h>
#include <net/netdev_rx_queue.h>
#include <net/core/dev.h>
#include <linux/notifier.h>
#include <graft/host.h>
#include <graft/netcard.h>

/* One real card. Its net_device appears while the driver starts. One driver per card as a rule, so the list is short. */
struct net_card {
	void *host;                     /* NT's adapter */
	struct list_head link;
	const struct graft_net_bus *bus;
	void *bus_dev;
	struct pci_dev *pci;            /* the same, if it is one */
	struct net_device *dev;
	struct sk_buff_head waiting;    /* to be sent, because the card was full */
	host_opaque irq_dpc, tx_dpc;
	struct work_struct link_work, mode_work;
	bool connected;
	u32 mbps;
	spinlock_t lock;                /* the wishes below */
	int want_flags, want_count;
	u8 want[64][ETH_ALEN];
};
#define NET_CARD(d) ((struct net_card *)rcu_access_pointer((d)->rx_handler_data)) /* nobody else uses this field here */
#define MOST_WAITING 512

const bool graft_low_memory = true; /* mm.c */
static LIST_HEAD(net_cards);
static struct net_card *starting;       /* the card whose driver starts right now. NT starts one at a time, start_lock makes sure */
static DEFINE_MUTEX(start_lock);
static DECLARE_WAIT_QUEUE_HEAD(start_wait);
static int last_index;
static const struct ethtool_ops no_ethtool;
struct Qdisc noop_qdisc; /* an always empty queue: mac80211 looks into it before it scans while connected */

struct net init_net;
DEFINE_PER_CPU_ALIGNED(struct softnet_data, softnet_data);

/* ---- The big lock of Linux's network code ---- */

static DEFINE_MUTEX(rtnl_mutex);
struct net_device *dev_get_by_index_rcu(struct net *n, int i)
{
	struct net_card *c;
	list_for_each_entry_rcu(c, &net_cards, link, true) if (c->dev && c->dev->ifindex == i) return c->dev;
	return NULL;
}
struct net_device *dev_get_by_index(struct net *n, int i)
{
	struct net_device *d;
	rcu_read_lock();
	d = dev_get_by_index_rcu(n, i);
	dev_hold(d);
	rcu_read_unlock();
	return d;
}
struct net_device *graft_net_device(void *kpi) { return ((struct net_card *)kpi)->dev; }
void *graft_net_card(struct net_device *d) { return NET_CARD(d); }
/* What Wi-Fi's join.c has to say. Weak: a wired card has none of it. */
const int __weak graft_net_patience = 0; /* ms. Many Wi-Fi drivers load their firmware first and make the network card after their start */
void __weak graft_net_gone(void) { }
bool __weak graft_net_filter(void *kpi, struct sk_buff *s) { return false; }
bool __weak graft_net_usable(void *kpi) { return true; }
void __weak graft_net_opened(void *kpi) { }
void __weak graft_net_closing(void *kpi) { }
void *graft_net_host(struct net_device *d) { struct net_card *c = d ? NET_CARD(d) : NULL; return c && c->connected ? c->host : NULL; }
void rtnl_lock(void) { mutex_lock(&rtnl_mutex); }
void rtnl_unlock(void) { mutex_unlock(&rtnl_mutex); }
void __rtnl_unlock(void) { mutex_unlock(&rtnl_mutex); }
int rtnl_trylock(void) { return mutex_trylock(&rtnl_mutex); }
int rtnl_is_locked(void) { return mutex_is_locked(&rtnl_mutex); }
int rtnl_lock_killable(void) { rtnl_lock(); return 0; }
void synchronize_net(void) { synchronize_rcu(); host_dpc_flush(); }

/* ---- Lines in the log ---- */

void netdev_printk(const char *level, const struct net_device *d, const char *fmt, ...)
{
	struct va_format v;
	va_list a;
	va_start(a, fmt); v.fmt = fmt; v.va = &a;
	if (d && d->dev.parent) dev_printk(level, d->dev.parent, "%s: %pV", netdev_name(d), &v);
	else printk("%s%s: %pV", level, d ? netdev_name(d) : "no card", &v);
	va_end(a);
}
#define SAY(name, level) \
void name(const struct net_device *d, const char *fmt, ...) \
{ \
	struct va_format v; \
	va_list a; \
	va_start(a, fmt); v.fmt = fmt; v.va = &a; netdev_printk(level, d, "%pV", &v); va_end(a); \
}
SAY(netdev_emerg, KERN_EMERG) SAY(netdev_alert, KERN_ALERT) SAY(netdev_crit, KERN_CRIT) SAY(netdev_err, KERN_ERR)
SAY(netdev_warn, KERN_WARNING) SAY(netdev_notice, KERN_NOTICE) SAY(netdev_info, KERN_INFO)

/* ---- NAPI: Linux asks the card for packets in portions. Each source of packets has a DPC of its own. ---- */

struct napi_job { struct napi_struct *n; host_opaque dpc; };
#define NAPI_JOB(n) ((struct napi_job *)(n)->thread) /* Linux keeps a thread here for a mode we don't have */

static BORDER void napi_dpc(void *arg)
{
	struct napi_job *j = arg;
	struct napi_struct *n = j->n;
	int weight = n->weight, done;

	if (!test_bit(NAPI_STATE_SCHED, &n->state)) return;
	local_bh_disable();
	rcu_read_lock();
	done = n->poll(n, weight);
	/* Less than a full portion means it called napi_complete_done(), and somebody else may own it by now */
	if (done >= weight) {
		if (unlikely(napi_disable_pending(n))) napi_complete(n);
		else host_dpc_queue(&j->dpc);
	}
	rcu_read_unlock();
	local_bh_enable();
}
void __napi_schedule(struct napi_struct *n) { host_dpc_queue(&NAPI_JOB(n)->dpc); }
void __napi_schedule_irqoff(struct napi_struct *n) { __napi_schedule(n); }
bool napi_schedule_prep(struct napi_struct *n)
{
	unsigned long new, val = READ_ONCE(n->state);
	do {
		if (unlikely(val & NAPIF_STATE_DISABLE)) return false;
		new = val | NAPIF_STATE_SCHED;
		if (val & NAPIF_STATE_SCHED) new |= NAPIF_STATE_MISSED; /* once more, when the present round is over */
	} while (!try_cmpxchg(&n->state, &val, new));
	return !(val & NAPIF_STATE_SCHED);
}
bool napi_complete_done(struct napi_struct *n, int done)
{
	unsigned long val, new;
	if (unlikely(n->state & NAPIF_STATE_NPSVC)) return false;
	val = READ_ONCE(n->state);
	do {
		new = val & ~(NAPIF_STATE_MISSED | NAPIF_STATE_SCHED);
		if (val & NAPIF_STATE_MISSED) new |= NAPIF_STATE_SCHED;
	} while (!try_cmpxchg(&n->state, &val, new));
	if (val & NAPIF_STATE_MISSED) { __napi_schedule(n); return false; }
	return true;
}
void netif_napi_set_irq_locked(struct napi_struct *n, int irq) { n->irq = irq; }
void netif_napi_add_weight_locked(struct net_device *d, struct napi_struct *n, int (*poll)(struct napi_struct *, int), int weight)
{
	struct napi_job *j;
	if (WARN_ON(test_and_set_bit(NAPI_STATE_LISTED, &n->state))) return;
	j = kzalloc(sizeof(*j), GFP_KERNEL);
	if (!j) panic("graft: no memory for a packet source\n");
	j->n = n;
	host_dpc_init(&j->dpc, napi_dpc, j);
	n->thread = (struct task_struct *)j;
	INIT_LIST_HEAD(&n->poll_list);
	INIT_LIST_HEAD(&n->gro.rx_list);
	n->poll = poll;
	n->weight = weight;
	n->dev = d;
	n->irq = -1;
	n->list_owner = -1;
	n->state |= NAPIF_STATE_SCHED | NAPIF_STATE_NPSVC | NAPIF_STATE_DISABLED;
	list_add_rcu(&n->dev_list, &d->napi_list);
}
void __netif_napi_del_locked(struct napi_struct *n)
{
	if (!test_and_clear_bit(NAPI_STATE_LISTED, &n->state)) return;
	WARN_ON(!test_bit(NAPI_STATE_DISABLED, &n->state));
	list_del_rcu(&n->dev_list);
	host_dpc_flush();
	kfree(NAPI_JOB(n));
	n->thread = NULL;
	n->config = NULL;
}
void napi_disable_locked(struct napi_struct *n)
{
	unsigned long val, new;
	set_bit(NAPI_STATE_DISABLE, &n->state);
	val = READ_ONCE(n->state);
	do {
		while (val & (NAPIF_STATE_SCHED | NAPIF_STATE_NPSVC)) { msleep(1); val = READ_ONCE(n->state); }
		new = val | NAPIF_STATE_SCHED | NAPIF_STATE_NPSVC | NAPIF_STATE_DISABLED;
	} while (!try_cmpxchg(&n->state, &val, new));
	clear_bit(NAPI_STATE_DISABLE, &n->state);
	host_dpc_flush();
}
void napi_enable_locked(struct napi_struct *n)
{
	unsigned long new, val = READ_ONCE(n->state);
	do {
		BUG_ON(!test_bit(NAPI_STATE_SCHED, &val));
		new = val & ~(NAPIF_STATE_SCHED | NAPIF_STATE_NPSVC | NAPIF_STATE_DISABLED);
	} while (!try_cmpxchg(&n->state, &val, new));
}
void napi_disable(struct napi_struct *n) { netdev_lock(n->dev); napi_disable_locked(n); netdev_unlock(n->dev); }
void napi_enable(struct napi_struct *n) { netdev_lock(n->dev); napi_enable_locked(n); netdev_unlock(n->dev); }
void netif_queue_set_napi(struct net_device *d, unsigned int i, enum netdev_queue_type type, struct napi_struct *n)
{
	if (type == NETDEV_QUEUE_TYPE_RX) __netif_get_rx_queue(d, i)->napi = n;
	else if (type == NETDEV_QUEUE_TYPE_TX) netdev_get_tx_queue(d, i)->napi = n;
}
void netdev_sw_irq_coalesce_default_on(struct net_device *d) { } /* a speed-up that only delays our packets */

/* ---- A packet came in ---- */

static int packet_in(struct sk_buff *s)
{
	struct net_card *c = s->dev ? NET_CARD(s->dev) : NULL;

	if (!c || !c->connected || skb_vlan_tag_present(s) || skb_linearize(s)) { kfree_skb(s); return NET_RX_DROP; }
	if (graft_net_filter(c, s)) return NET_RX_SUCCESS;
	/* Linux has already moved past the Ethernet header. NT wants it. */
	__skb_push(s, s->data - skb_mac_header(s));
	host_net_receive(c->host, s->data, s->len);
	consume_skb(s);
	return NET_RX_SUCCESS;
}
gro_result_t gro_receive_skb(struct gro_node *g, struct sk_buff *s) { packet_in(s); return GRO_NORMAL; }
int netif_receive_skb(struct sk_buff *s) { return packet_in(s); }
int netif_rx(struct sk_buff *s) { int r; local_bh_disable(); r = packet_in(s); local_bh_enable(); return r; }
void netif_receive_skb_list(struct list_head *l)
{
	struct sk_buff *s, *n;
	list_for_each_entry_safe(s, n, l, list) { skb_list_del_init(s); packet_in(s); }
}
void netif_receive_skb_list_internal(struct list_head *l) { netif_receive_skb_list(l); }

/* We're never deeper than a DPC, and there packets may be freed */
void dev_kfree_skb_irq_reason(struct sk_buff *s, enum skb_drop_reason r) { kfree_skb_reason(s, r); }
void dev_kfree_skb_any_reason(struct sk_buff *s, enum skb_drop_reason r) { kfree_skb_reason(s, r); }

/* ---- Packets going out. NT sees one queue. ---- */

static void send_waiting(struct net_card *c)
{
	struct net_device *d = c->dev;
	struct netdev_queue *q;
	struct sk_buff *s;

	if (!d) return;
	local_bh_disable();
	q = netdev_get_tx_queue(d, 0);
	__netif_tx_lock(q, smp_processor_id());
	while (netif_running(d) && netif_device_present(d) && !netif_xmit_frozen_or_stopped(q) && (s = skb_dequeue(&c->waiting))) {
		if (netdev_start_xmit(s, d, q, false) == NETDEV_TX_BUSY) { skb_queue_head(&c->waiting, s); break; }
	}
	__netif_tx_unlock(q);
	local_bh_enable();
}
static BORDER void tx_dpc(void *arg) { send_waiting(arg); }
void netif_tx_wake_queue(struct netdev_queue *q)
{
	if (test_and_clear_bit(__QUEUE_STATE_DRV_XOFF, &q->state) && NET_CARD(q->dev)) host_dpc_queue(&NET_CARD(q->dev)->tx_dpc);
}
void netif_schedule_queue(struct netdev_queue *q) { if (NET_CARD(q->dev)) host_dpc_queue(&NET_CARD(q->dev)->tx_dpc); }
void netif_tx_stop_all_queues(struct net_device *d)
{
	unsigned int i;
	for (i = 0; i < d->num_tx_queues; i++) netif_tx_stop_queue(netdev_get_tx_queue(d, i));
}
unsigned long dev_trans_start(struct net_device *d) { return READ_ONCE(netdev_get_tx_queue(d, 0)->trans_start); }
void netif_device_detach(struct net_device *d)
{
	if (test_and_clear_bit(__LINK_STATE_PRESENT, &d->state) && netif_running(d)) netif_tx_stop_all_queues(d);
}
void netif_device_attach(struct net_device *d)
{
	if (!test_and_set_bit(__LINK_STATE_PRESENT, &d->state) && netif_running(d)) netif_tx_wake_all_queues(d);
}
netdev_features_t passthru_features_check(struct sk_buff *s, struct net_device *d, netdev_features_t f) { return f; }

/* ---- Cable in, cable out ---- */

static void link_work(struct work_struct *w)
{
	struct net_card *c = container_of(w, struct net_card, link_work);
	struct ethtool_link_ksettings k = {};
	struct net_device *d;
	int up;

	rtnl_lock();
	d = c->dev;
	if (d) {
		up = netif_carrier_ok(d) && graft_net_usable(c);
		if (up && d->ethtool_ops->get_link_ksettings) {
			netdev_lock_ops(d);
			if (!d->ethtool_ops->get_link_ksettings(d, &k) && k.base.speed != (u32)SPEED_UNKNOWN) c->mbps = k.base.speed;
			netdev_unlock_ops(d);
		}
		if (c->connected) host_net_link(c->host, up);
	}
	rtnl_unlock();
	if (d) send_waiting(c);
}
void linkwatch_fire_event(struct net_device *d) { if (NET_CARD(d)) schedule_work(&NET_CARD(d)->link_work); }
void netif_carrier_on(struct net_device *d)
{
	if (!test_and_clear_bit(__LINK_STATE_NOCARRIER, &d->state) || d->reg_state == NETREG_UNINITIALIZED) return;
	atomic_inc(&d->carrier_up_count);
	linkwatch_fire_event(d);
}
void netif_carrier_off(struct net_device *d)
{
	if (test_and_set_bit(__LINK_STATE_NOCARRIER, &d->state) || d->reg_state == NETREG_UNINITIALIZED) return;
	atomic_inc(&d->carrier_down_count);
	linkwatch_fire_event(d);
}

/* ---- Making a net_device ---- */


struct net_device *alloc_netdev_mqs(int priv, const char *name, unsigned char assign, void (*setup)(struct net_device *), unsigned int txqs, unsigned int rxqs)
{
	struct net_device *d;
	unsigned int i;

	if (!txqs || !rxqs || !(d = kvzalloc_flex(*d, priv, priv, GFP_KERNEL))) return NULL;
	d->priv_len = priv;
	refcount_set(&d->dev_refcnt, 1);
	if (dev_addr_init(d)) { kvfree(d); return NULL; }
	dev_mc_init(d);
	dev_uc_init(d);
	dev_net_set(d, &init_net);
	INIT_LIST_HEAD(&d->napi_list);
	INIT_LIST_HEAD(&d->unreg_list);
	INIT_LIST_HEAD(&d->close_list);
	INIT_LIST_HEAD(&d->link_watch_list);
	INIT_LIST_HEAD(&d->adj_list.upper);
	INIT_LIST_HEAD(&d->adj_list.lower);
	INIT_LIST_HEAD(&d->ptype_all);
	INIT_LIST_HEAD(&d->ptype_specific);
	INIT_LIST_HEAD(&d->net_notifier_list);
	INIT_LIST_HEAD(&d->work_node);
	mutex_init(&d->lock);
	spin_lock_init(&d->addr_list_lock);
	spin_lock_init(&d->tx_global_lock);
	spin_lock_init(&d->watchdog_lock);
	netif_rx_mode_init(d);
	d->gso_max_size = d->gso_ipv4_max_size = GSO_LEGACY_MAX_SIZE;
	d->gro_max_size = d->gro_ipv4_max_size = GRO_LEGACY_MAX_SIZE;
	d->gso_max_segs = GSO_MAX_SEGS;
	d->tso_max_size = TSO_LEGACY_MAX_SIZE;
	d->tso_max_segs = TSO_MAX_SEGS;
	setup(d);
	d->num_tx_queues = d->real_num_tx_queues = txqs;
	d->num_rx_queues = d->real_num_rx_queues = rxqs;
	d->num_napi_configs = max(txqs, rxqs);
	d->_tx = kvcalloc(txqs, sizeof(*d->_tx), GFP_KERNEL);
	d->_rx = kvcalloc(rxqs, sizeof(*d->_rx), GFP_KERNEL);
	d->ethtool = kzalloc(sizeof(*d->ethtool), GFP_KERNEL);
	d->cfg = d->cfg_pending = kzalloc(sizeof(*d->cfg), GFP_KERNEL);
	d->napi_config = kvcalloc(d->num_napi_configs, sizeof(*d->napi_config), GFP_KERNEL);
	if (!d->_tx || !d->_rx || !d->ethtool || !d->cfg || !d->napi_config) { free_netdev(d); return NULL; }
	for (i = 0; i < txqs; i++) {
		spin_lock_init(&d->_tx[i]._xmit_lock);
		d->_tx[i].xmit_lock_owner = -1;
		d->_tx[i].dev = d;
		RCU_INIT_POINTER(d->_tx[i].qdisc, &noop_qdisc);
#ifdef CONFIG_BQL
		dql_init(&d->_tx[i].dql, HZ);
#endif
	}
	for (i = 0; i < rxqs; i++) d->_rx[i].dev = d;
	strscpy(d->name, name);
	d->name_assign_type = assign;
	if (!d->ethtool_ops) d->ethtool_ops = &no_ethtool;
	return d;
}
static void netdev_release(struct device *dev) { struct net_device *d = to_net_dev(dev); kvfree(d); }
void free_netdev(struct net_device *d)
{
	struct napi_struct *n, *next;

	netdev_lock(d);
	list_for_each_entry_safe(n, next, &d->napi_list, dev_list) __netif_napi_del_locked(n);
	netdev_unlock(d);
	synchronize_net();
	netdev_work_cancel_all(d);
	__hw_addr_flush(&d->rx_mode_addr_cache);
	dev_addr_flush(d);
	dev_mc_flush(d);
	dev_uc_flush(d);
	kvfree(d->_tx);
	kvfree(d->_rx);
	kvfree(d->napi_config);
	kfree(d->ethtool);
	kfree(d->cfg);
	free_percpu(d->core_stats);
	if (d->reg_state == NETREG_UNINITIALIZED || d->reg_state == NETREG_DUMMY) { kvfree(d); return; }
	d->reg_state = NETREG_RELEASED;
	put_device(&d->dev);
}
static void free_etherdev_devm(struct device *dev, void *res) { free_netdev(*(struct net_device **)res); }
struct net_device *devm_alloc_etherdev_mqs(struct device *dev, int priv, unsigned int txqs, unsigned int rxqs)
{
	struct net_device **p = devres_alloc(free_etherdev_devm, sizeof(*p), GFP_KERNEL), *d;
	if (!p) return NULL;
	d = alloc_etherdev_mqs(priv, txqs, rxqs);
	if (!d) { devres_free(p); return NULL; }
	*p = d;
	devres_add(dev, p);
	return d;
}

/* What the card may do on its own. NT 5's way of asking for packets knows nothing of the clever parts, so they stay off:
 * no gluing packets together, no taking VLAN tags out, no checksums left for the card. */
#define NOT_FOR_NT (NETIF_F_GRO_HW | NETIF_F_LRO | NETIF_F_HW_VLAN_CTAG_RX | NETIF_F_HW_VLAN_STAG_RX | NETIF_F_ALL_TSO | NETIF_F_RXALL | NETIF_F_RXFCS)
int __netdev_update_features(struct net_device *d)
{
	netdev_features_t f = (d->wanted_features & d->hw_features) | (d->features & ~d->hw_features);
	int err = 0;
	f &= ~NOT_FOR_NT;
	if (d->netdev_ops->ndo_fix_features) f = d->netdev_ops->ndo_fix_features(d, f);
	if (f == d->features) return 0;
	if (d->netdev_ops->ndo_set_features) err = d->netdev_ops->ndo_set_features(d, f);
	if (err < 0) { netdev_err(d, "the card refused its features: %d\n", err); return -1; }
	if (!err) d->features = f;
	return 1;
}
void netdev_update_features(struct net_device *d) { __netdev_update_features(d); }
void netdev_change_features(struct net_device *d) { __netdev_update_features(d); }

int register_netdevice(struct net_device *d)
{
	int err;

	mutex_init(&d->ethtool->rss_lock);
	xa_init_flags(&d->ethtool->rss_ctx, XA_FLAGS_ALLOC1);
	d->ifindex = ++last_index;
	if (strchr(d->name, '%')) { char n[IFNAMSIZ]; snprintf(n, sizeof(n), d->name, d->ifindex - 1); strscpy(d->name, n); }
	if (d->netdev_ops->ndo_init && (err = d->netdev_ops->ndo_init(d))) return err > 0 ? -EIO : err;
	err = notifier_to_errno(call_netdevice_notifiers(NETDEV_POST_INIT, d));
	if (err) { if (d->netdev_ops->ndo_uninit) d->netdev_ops->ndo_uninit(d); return err; }
	if (d->pcpu_stat_type == NETDEV_PCPU_STAT_TSTATS) d->tstats = netdev_alloc_pcpu_stats(struct pcpu_sw_netstats);
	d->wanted_features = d->features & d->hw_features;
	device_initialize(&d->dev);
	d->dev.release = netdev_release;
	dev_set_name(&d->dev, "%s", d->name);
	d->reg_state = NETREG_REGISTERED;
	netdev_lock_ops(d);
	__netdev_update_features(d);
	netdev_unlock_ops(d);
	set_bit(__LINK_STATE_PRESENT, &d->state);
	if (d->addr_len) memcpy(d->perm_addr, d->dev_addr, d->addr_len);
	if (starting && !starting->dev) {
		rcu_assign_pointer(d->rx_handler_data, starting);
		smp_store_release(&starting->dev, d);
		wake_up_all(&start_wait);
	}
	call_netdevice_notifiers(NETDEV_REGISTER, d);
	return 0;
}
int register_netdev(struct net_device *d) { int e; rtnl_lock(); e = register_netdevice(d); rtnl_unlock(); return e; }

static void card_close(struct net_device *d)
{
	struct net_card *c = NET_CARD(d);
	if (!(d->flags & IFF_UP)) return;
	call_netdevice_notifiers(NETDEV_GOING_DOWN, d);
	clear_bit(__LINK_STATE_START, &d->state);
	smp_mb__after_atomic();
	synchronize_net();
	netdev_lock_ops(d);
	if (d->netdev_ops->ndo_stop) d->netdev_ops->ndo_stop(d);
	d->flags &= ~IFF_UP;
	netdev_unlock_ops(d);
	call_netdevice_notifiers(NETDEV_DOWN, d);
	if (c) skb_queue_purge(&c->waiting);
}
void dev_close(struct net_device *d) { card_close(d); }
void unregister_netdevice_queue(struct net_device *d, struct list_head *l)
{
	struct net_card *c = NET_CARD(d);
	int i;

	if (d->reg_state != NETREG_REGISTERED) return;
	card_close(d);
	d->reg_state = NETREG_UNREGISTERING;
	if (c) { rcu_assign_pointer(d->rx_handler_data, NULL); c->dev = NULL; }
	synchronize_net();
	netdev_work_cancel_all(d);
	call_netdevice_notifiers(NETDEV_UNREGISTER, d);
	if (d->netdev_ops->ndo_uninit) d->netdev_ops->ndo_uninit(d);
	for (i = 0; refcount_read(&d->dev_refcnt) > 1 && i < 1000; i++) msleep(1);
	if (refcount_read(&d->dev_refcnt) > 1) netdev_warn(d, "somebody still holds this card: %u\n", refcount_read(&d->dev_refcnt));
	if (d->pcpu_stat_type == NETDEV_PCPU_STAT_TSTATS) free_percpu(d->tstats);
	d->reg_state = NETREG_UNREGISTERED;
	if (d->needs_free_netdev) free_netdev(d);
}
void unregister_netdev(struct net_device *d) { rtnl_lock(); unregister_netdevice_queue(d, NULL); rtnl_unlock(); }

int netif_set_real_num_tx_queues(struct net_device *d, unsigned int n) { if (!n || n > d->num_tx_queues) return -EINVAL; d->real_num_tx_queues = n; return 0; }
int netif_set_real_num_rx_queues(struct net_device *d, unsigned int n) { if (!n || n > d->num_rx_queues) return -EINVAL; d->real_num_rx_queues = n; return 0; }
int netif_set_real_num_queues(struct net_device *d, unsigned int t, unsigned int r)
{
	int e = netif_set_real_num_tx_queues(d, t);
	return e ? e : netif_set_real_num_rx_queues(d, r);
}
int netif_get_num_default_rss_queues(void) { return 1; } /* one interrupt, so one queue */
void netif_set_tso_max_size(struct net_device *d, unsigned int n) { d->tso_max_size = n; }
void netif_set_tso_max_segs(struct net_device *d, unsigned int n) { d->tso_max_segs = n; }
int netdev_set_num_tc(struct net_device *d, u8 n) { return n ? -EINVAL : 0; }
int netdev_set_tc_queue(struct net_device *d, u8 tc, u16 n, u16 at) { return -EINVAL; }
void netdev_reset_tc(struct net_device *d) { }

/* Watching everything, or all group packets. Linux counts the wishes, so do we. */
int __dev_set_promiscuity(struct net_device *d, int inc, bool notify)
{
	d->promiscuity += inc;
	if (d->promiscuity) d->flags |= IFF_PROMISC; else d->flags &= ~IFF_PROMISC;
	return 0;
}
int netif_pre_changeaddr_notify(struct net_device *d, const char *a, struct netlink_ext_ack *x) { return 0; }

/* No Linux stack listens here, but Wi-Fi follows its cards this way */
static RAW_NOTIFIER_HEAD(listeners);
int register_netdevice_notifier(struct notifier_block *n) { int e; rtnl_lock(); e = raw_notifier_chain_register(&listeners, n); rtnl_unlock(); return e; }
int unregister_netdevice_notifier(struct notifier_block *n) { int e; rtnl_lock(); e = raw_notifier_chain_unregister(&listeners, n); rtnl_unlock(); return e; }
int call_netdevice_notifiers(unsigned long what, struct net_device *d)
{
	struct netdev_notifier_info i = { .dev = d };
	return raw_notifier_call_chain(&listeners, what, &i);
}

/* One network world, no others */
int register_pernet_device(struct pernet_operations *o) { return o->init ? o->init(&init_net) : 0; }
void unregister_pernet_device(struct pernet_operations *o) { if (o->pre_exit) o->pre_exit(&init_net); if (o->exit) o->exit(&init_net); }
int register_pernet_subsys(struct pernet_operations *o) { return register_pernet_device(o); }
void unregister_pernet_subsys(struct pernet_operations *o) { unregister_pernet_device(o); }

int dev_alloc_name(struct net_device *d, const char *name)
{
	char n[IFNAMSIZ];
	snprintf(n, sizeof(n), name, last_index);
	strscpy(d->name, n);
	return last_index;
}
void netdev_set_default_ethtool_ops(struct net_device *d, const struct ethtool_ops *o) { if (d->ethtool_ops == &no_ethtool) d->ethtool_ops = o; }
static void dummy_setup(struct net_device *d) { d->reg_state = NETREG_DUMMY; }
struct net_device *alloc_netdev_dummy(int priv) { return alloc_netdev(priv, "dummy#", NET_NAME_UNKNOWN, dummy_setup); }

/* ---- Counting ---- */

void netdev_stats_to_stats64(struct rtnl_link_stats64 *to, const struct net_device_stats *from)
{
	size_t i;
	const atomic_long_t *f = (const atomic_long_t *)from;
	u64 *t = (u64 *)to;
	memset(to, 0, sizeof(*to));
	for (i = 0; i < sizeof(*from) / sizeof(atomic_long_t); i++) t[i] = (unsigned long)atomic_long_read(&f[i]);
}
void dev_fetch_sw_netstats(struct rtnl_link_stats64 *s, const struct pcpu_sw_netstats __percpu *per)
{
	int cpu;
	for_each_possible_cpu(cpu) {
		u64 rp, rb, tp, tb;
		const struct pcpu_sw_netstats *p = per_cpu_ptr(per, cpu);
		unsigned int at;
		do {
			at = u64_stats_fetch_begin(&p->syncp);
			rp = u64_stats_read(&p->rx_packets); rb = u64_stats_read(&p->rx_bytes);
			tp = u64_stats_read(&p->tx_packets); tb = u64_stats_read(&p->tx_bytes);
		} while (u64_stats_fetch_retry(&p->syncp, at));
		s->rx_packets += rp; s->rx_bytes += rb; s->tx_packets += tp; s->tx_bytes += tb;
	}
}
struct rtnl_link_stats64 *dev_get_stats(struct net_device *d, struct rtnl_link_stats64 *s)
{
	if (d->netdev_ops->ndo_get_stats64) { memset(s, 0, sizeof(*s)); d->netdev_ops->ndo_get_stats64(d, s); }
	else if (d->netdev_ops->ndo_get_stats) netdev_stats_to_stats64(s, d->netdev_ops->ndo_get_stats(d));
	else netdev_stats_to_stats64(s, &d->stats);
	return s;
}

/* ---- What NT asks for (ndis/ndis_glue.c) ---- */

static BORDER void irq_dpc(void *arg) { kpi_irq_work(((struct net_card *)arg)->pci); }
BORDER int kpi_irq(void *kpi)
{
	struct net_card *c = kpi;
	if (!c->pci || !kpi_irq_quiet(c->pci)) return 0;
	host_dpc_queue(&c->irq_dpc);
	return 1;
}

static void mode_work(struct work_struct *w)
{
	struct net_card *c = container_of(w, struct net_card, mode_work);
	struct net_device *d;
	u8 (*list)[ETH_ALEN] = kmalloc(sizeof(c->want), GFP_KERNEL);
	int flags, count, i;

	if (!list) return;
	spin_lock_bh(&c->lock);
	flags = c->want_flags;
	count = c->want_count;
	memcpy(list, c->want, sizeof(c->want));
	spin_unlock_bh(&c->lock);
	rtnl_lock();
	d = c->dev;
	if (d && d->flags & IFF_UP) {
		netdev_lock_ops(d);
		dev_mc_flush(d);
		for (i = 0; i < count; i++) dev_mc_add(d, list[i]);
		d->flags &= ~(IFF_PROMISC | IFF_ALLMULTI);
		if (flags & KPI_RX_PROMISC) d->flags |= IFF_PROMISC;
		if (flags & KPI_RX_ALLMULTI) d->flags |= IFF_ALLMULTI;
		netif_rx_mode_run(d);
		netdev_unlock_ops(d);
	}
	rtnl_unlock();
	kfree(list);
}

static void card_free(struct net_card *c)
{
	mutex_lock(&start_lock);
	list_del_rcu(&c->link);
	mutex_unlock(&start_lock);
	synchronize_net();
	skb_queue_purge(&c->waiting);
	kfree(c);
}

BORDER int kpi_init(void) { return kpi_start(); }
BORDER void kpi_exit(void) { kpi_end(); }

static int pci_begin(void *about, void *host, void **dev)
{
	return host_irq_connect(host) ? -EIO : kpi_pci_probe(about, (void **)&starting->pci) ?: (*dev = starting->pci, 0);
}
static bool pci_alive(void *dev) { return READ_ONCE(((struct pci_dev *)dev)->driver); }
static void pci_end(void *dev) { kpi_pci_remove(dev); }
static const struct graft_net_bus pci_cards = { pci_begin, pci_alive, pci_end };

void *graft_net_dev(void *kpi) { return ((struct net_card *)kpi)->bus_dev; }
void *graft_net_start(const struct graft_net_bus *bus, void *about, void *host)
{
	struct net_card *c = kzalloc(sizeof(*c), GFP_KERNEL);
	int err;

	if (!c) return NULL;
	c->host = host;
	c->bus = bus;
	skb_queue_head_init(&c->waiting);
	spin_lock_init(&c->lock);
	INIT_WORK(&c->link_work, link_work);
	INIT_WORK(&c->mode_work, mode_work);
	host_dpc_init(&c->irq_dpc, irq_dpc, c);
	host_dpc_init(&c->tx_dpc, tx_dpc, c);
	mutex_lock(&start_lock);
	list_add_rcu(&c->link, &net_cards);
	starting = c;
	host_net_early(host, c); /* the driver may wait for an interrupt while it starts */
	err = bus->begin(about, host, &c->bus_dev);
	/* Until the network card is there, the driver has given up, or it has taken too long */
	if (!err && graft_net_patience) {
		unsigned long end = jiffies + msecs_to_jiffies(graft_net_patience);
		while (!smp_load_acquire(&c->dev) && bus->alive(c->bus_dev) && time_before(jiffies, end))
			wait_event_timeout(start_wait, READ_ONCE(c->dev), HZ / 10);
	}
	starting = NULL;
	mutex_unlock(&start_lock);
	if (!err && !c->dev) { printk("graft: the driver took the card but made no network card of it\n"); bus->end(c->bus_dev); err = -ENODEV; }
	if (err) {
		host_net_early(host, NULL);
		host_irq_disconnect(host);
		host_dpc_flush();
		printk("graft: the card didn't start: %d\n", err);
		cancel_work_sync(&c->link_work);
		card_free(c);
		return NULL;
	}
	c->connected = true;
	return c;
}
BORDER void *kpi_probe(const struct kpi_pci_info *info, void *host) { return graft_net_start(&pci_cards, (void *)info, host); }
BORDER void kpi_remove(void *kpi)
{
	struct net_card *c = kpi;
	c->connected = false;
	c->bus->end(c->bus_dev);
	graft_net_gone();
	host_irq_disconnect(c->host);
	cancel_work_sync(&c->link_work);
	cancel_work_sync(&c->mode_work);
	card_free(c);
}

BORDER int kpi_net_open(void *kpi)
{
	struct net_card *c = kpi;
	struct net_device *d = c->dev;
	int err = 0;

	rtnl_lock();
	if (d->flags & IFF_UP) { rtnl_unlock(); return 0; }
	err = notifier_to_errno(call_netdevice_notifiers(NETDEV_PRE_UP, d));
	netdev_lock_ops(d);
	if (!err) {
		set_bit(__LINK_STATE_START, &d->state);
		if (d->netdev_ops->ndo_validate_addr) err = d->netdev_ops->ndo_validate_addr(d);
		if (!err && d->netdev_ops->ndo_open) err = d->netdev_ops->ndo_open(d);
		if (err) clear_bit(__LINK_STATE_START, &d->state);
		else { d->flags |= IFF_UP | IFF_BROADCAST | IFF_MULTICAST; netif_rx_mode_run(d); }
	}
	netdev_unlock_ops(d);
	if (!err) call_netdevice_notifiers(NETDEV_UP, d);
	rtnl_unlock();
	if (!err) { schedule_work(&c->mode_work); schedule_work(&c->link_work); graft_net_opened(c); }
	return err;
}
BORDER void kpi_net_stop(void *kpi)
{
	struct net_card *c = kpi;
	graft_net_closing(c);
	rtnl_lock();
	if (c->dev) card_close(c->dev);
	rtnl_unlock();
}
BORDER int kpi_net_send(void *kpi, h_u32 length, kpi_fill_fn fill, void *ctx)
{
	struct net_card *c = kpi;
	struct net_device *d = c->dev;
	struct sk_buff *s;

	if (!d || !netif_running(d) || !netif_device_present(d)) return -ENETDOWN;
	if (length < ETH_HLEN || length > d->mtu + VLAN_ETH_HLEN) return -EINVAL;
	if (!netif_carrier_ok(d)) return -ENOLINK;
	if (skb_queue_len_lockless(&c->waiting) >= MOST_WAITING || !(s = netdev_alloc_skb(d, max(length, (h_u32)ETH_ZLEN)))) return -ENOBUFS;
	fill(ctx, skb_put(s, length));
	skb_reset_mac_header(s);
	skb_set_network_header(s, ETH_HLEN);
	s->protocol = eth_hdr(s)->h_proto;
	skb_set_queue_mapping(s, 0);
	skb_queue_tail(&c->waiting, s);
	send_waiting(c);
	return 0;
}
void graft_net_xmit(void *kpi, struct sk_buff *s)
{
	struct net_card *c = kpi;
	s->dev = c->dev;
	skb_reset_mac_header(s);
	skb_set_network_header(s, ETH_HLEN);
	s->protocol = eth_hdr(s)->h_proto;
	skb_set_queue_mapping(s, 0);
	skb_queue_tail(&c->waiting, s);
	send_waiting(c);
}
void graft_net_link_again(void *kpi) { schedule_work(&((struct net_card *)kpi)->link_work); }
BORDER void kpi_net_rx_mode(void *kpi, int flags, const h_u8 (*list)[6], int count)
{
	struct net_card *c = kpi;
	if (count > ARRAY_SIZE(c->want)) { count = 0; flags |= KPI_RX_ALLMULTI; }
	spin_lock_bh(&c->lock);
	c->want_flags = flags;
	c->want_count = count;
	memcpy(c->want, list, count * ETH_ALEN);
	spin_unlock_bh(&c->lock);
	schedule_work(&c->mode_work);
}
BORDER void kpi_net_state(void *kpi, struct kpi_net_state *st)
{
	struct net_card *c = kpi;
	struct net_device *d = c->dev;
	struct rtnl_link_stats64 s;

	memset(st, 0, sizeof(*st));
	if (!d) return;
	dev_get_stats(d, &s);
	memcpy(st->mac, d->dev_addr, ETH_ALEN);
	st->link = netif_carrier_ok(d) && graft_net_usable(c);
	st->mtu = d->mtu;
	st->speed_mbps = c->mbps;
	st->rx_ok = s.rx_packets; st->tx_ok = s.tx_packets;
	st->rx_err = s.rx_errors; st->tx_err = s.tx_errors + s.tx_dropped;
	st->rx_nobuf = s.rx_dropped + s.rx_missed_errors;
}
/* Every few seconds: is the card stuck with something it should send? */
BORDER void kpi_net_check(void *kpi)
{
	struct net_card *c = kpi;
	struct net_device *d = c->dev;
	struct netdev_queue *q;
	if (!d || !netif_running(d) || !netif_device_present(d) || !netif_carrier_ok(d) || !d->netdev_ops->ndo_tx_timeout) return;
	q = netdev_get_tx_queue(d, 0);
	if (!netif_xmit_stopped(q) || !time_after(jiffies, READ_ONCE(q->trans_start) + (d->watchdog_timeo ?: 5 * HZ))) return;
	netdev_warn(d, "sending is stuck, the driver restarts the card\n");
	WRITE_ONCE(q->trans_start, jiffies);
	local_bh_disable();
	d->netdev_ops->ndo_tx_timeout(d, 0);
	local_bh_enable();
}
BORDER void kpi_net_selftest(void *kpi)
{
	struct net_device *d = ((struct net_card *)kpi)->dev;
	const struct ethtool_ops *o = d->ethtool_ops;
	struct ethtool_test t = { .flags = ETH_TEST_FL_OFFLINE };
	u8 *names;
	u64 *data;
	int i, n;

	if (!o->self_test || !o->get_sset_count || !o->get_strings || (n = o->get_sset_count(d, ETH_SS_TEST)) <= 0) return;
	names = kcalloc(n, ETH_GSTRING_LEN, GFP_KERNEL);
	data = kcalloc(n, sizeof(u64), GFP_KERNEL);
	if (names && data) {
		o->get_strings(d, ETH_SS_TEST, names);
		rtnl_lock();
		netdev_lock_ops(d);
		o->self_test(d, &t, data);
		netdev_unlock_ops(d);
		rtnl_unlock();
		for (i = 0; i < n; i++) netdev_info(d, "%.32s %s (%d)\n", names + i * ETH_GSTRING_LEN, data[i] ? "FAILED" : "ok", (int)data[i]);
	}
	kfree(names);
	kfree(data);
}

static int __init net_start(void)
{
	net_hotdata.skb_defer_nodes = __alloc_percpu(sizeof(struct skb_defer_node) * nr_node_ids, __alignof__(struct skb_defer_node));
	refcount_set(&init_net.passive, 1);
	INIT_LIST_HEAD(&init_net.dev_base_head);
	skb_init();
	return net_hotdata.skb_defer_nodes ? 0 : -ENOMEM;
}
core_initcall(net_start);
