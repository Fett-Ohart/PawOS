// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     Words that only network cards on USB ask for
 */
#include <linux/netdevice.h>
#include <linux/etherdevice.h>
#include <linux/firmware.h>
#include <linux/leds.h>
#include <linux/workqueue.h>
#include <net/selftests.h>
#include <net/gso.h>

/* A packet in pieces: the driver hangs pages on a small one of ours, then says "done" */
struct sk_buff *napi_get_frags(struct napi_struct *n)
{
	if (!n->skb) n->skb = napi_alloc_skb(n, 128);
	return n->skb;
}
gro_result_t napi_gro_frags(struct napi_struct *n)
{
	struct sk_buff *s = n->skb;
	n->skb = NULL;
	if (skb_linearize(s) || s->len < ETH_HLEN) { kfree_skb(s); return GRO_NORMAL; }
	s->protocol = eth_type_trans(s, n->dev);
	return napi_gro_receive(n, s);
}

void netif_tx_lock(struct net_device *d)
{
	int i, cpu;
	spin_lock(&d->tx_global_lock);
	cpu = smp_processor_id();
	for (i = 0; i < d->num_tx_queues; i++) {
		struct netdev_queue *q = netdev_get_tx_queue(d, i);
		__netif_tx_lock(q, cpu);
		set_bit(__QUEUE_STATE_FROZEN, &q->state);
		__netif_tx_unlock(q);
	}
}
void netif_tx_unlock(struct net_device *d)
{
	int i;
	for (i = 0; i < d->num_tx_queues; i++) {
		struct netdev_queue *q = netdev_get_tx_queue(d, i);
		clear_bit(__QUEUE_STATE_FROZEN, &q->state);
		netif_schedule_queue(q);
	}
	spin_unlock(&d->tx_global_lock);
}
void dev_get_tstats64(struct net_device *d, struct rtnl_link_stats64 *s)
{
	netdev_stats_to_stats64(s, &d->stats);
	dev_fetch_sw_netstats(s, d->tstats);
}
int dev_set_mac_address(struct net_device *d, struct sockaddr_storage *a, struct netlink_ext_ack *e)
{
	return d->netdev_ops->ndo_set_mac_address ? d->netdev_ops->ndo_set_mac_address(d, a) : -EOPNOTSUPP;
}
unsigned int work_busy(struct work_struct *w) { return work_pending(w) ? WORK_BUSY_PENDING : 0; } /* "is running" we don't know: only used before sleep */

struct sk_buff * __weak __skb_gso_segment(struct sk_buff *s, netdev_features_t f, bool tx, unsigned int most) { return ERR_PTR(-EOPNOTSUPP); } /* NT hands us finished packets */

/* Tests that people start with Linux's ethtool */
void net_selftest(struct net_device *d, struct ethtool_test *t, u64 *b) { }
int net_selftest_get_count(void) { return 0; }
void net_selftest_get_strings(u8 *d) { }

int firmware_request_cache(struct device *d, const char *name) { return 0; } /* for waking up without a disk */

/* The little lamp on the stick stays as the chip has it */
int led_classdev_register_ext(struct device *d, struct led_classdev *l, struct led_init_data *i) { return 0; }
void led_classdev_unregister(struct led_classdev *l) { }
