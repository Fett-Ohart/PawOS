// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     Words Linux's Wi-Fi asks for that need no more than a polite answer here
 */
#include <linux/netdevice.h>
#include <linux/inetdevice.h>
#include <linux/utsname.h>
#include <net/net_namespace.h>
#include <linux/kobject_ns.h>

/* Forwarding between guests of an access point, which we never are */
int __dev_queue_xmit(struct sk_buff *s, struct net_device *to) { kfree_skb(s); return NET_XMIT_DROP; }
void __skb_get_hash_net(const struct net *n, struct sk_buff *s) { __skb_set_hash(s, 1, false, false); } /* all in one queue */
/* NT cuts big packets and counts sums itself */
struct sk_buff *__skb_gso_segment(struct sk_buff *s, netdev_features_t f, bool tx) { return ERR_PTR(-EOPNOTSUPP); }
int skb_csum_hwoffload_help(struct sk_buff *s, const netdev_features_t f) { return skb_checksum_help(s); }

/* One network world, and names stay */
int __dev_change_net_namespace(struct net_device *d, struct net *n, const char *pat, int ifindex, struct netlink_ext_ack *a) { return -EOPNOTSUPP; }
int dev_change_net_namespace(struct net_device *d, struct net *n, const char *pat) { return -EOPNOTSUPP; }
struct net *get_net_ns_by_pid(pid_t p) { return ERR_PTR(-ESRCH); }
int device_rename(struct device *d, const char *name) { return -EOPNOTSUPP; }
const struct kobj_ns_type_operations net_ns_type_operations = { .type = KOBJ_NS_TYPE_NET };
struct uts_namespace init_uts_ns = { .name = { .sysname = "PawOS", .release = "graft" } };

/* Only for access points and cards that answer ARP while they sleep */
int register_inetaddr_notifier(struct notifier_block *n) { return 0; }
int unregister_inetaddr_notifier(struct notifier_block *n) { return 0; }
