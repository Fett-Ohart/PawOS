// SPDX-License-Identifier: GPL-2.0-only
/* Small change for network drivers. Below, everything that is Linux's network stack and that NT does itself. */
#include <linux/netdevice.h>
#include <linux/etherdevice.h>
#include <linux/ethtool.h>
#include <linux/ethtool_netlink.h>
#include <linux/rtnetlink.h>
#include <linux/net_tstamp.h>
#include <linux/pipe_fs_i.h>
#include <linux/filter.h>
#include <linux/i2c.h>
#include <linux/phy.h>
#include <linux/user_namespace.h>
#include <net/flow_offload.h>
#include <net/flow_dissector.h>
#include <net/hotdata.h>
#include <net/checksum.h>
#include <net/ipv6.h>
#include <net/netlink.h>
#include <net/xdp.h>
#include <net/gro.h>

/* ---- What drivers answer to ethtool ---- */

u32 ethtool_op_get_link(struct net_device *d) { return netif_carrier_ok(d); }
int ethtool_op_get_ts_info(struct net_device *d, struct kernel_ethtool_ts_info *i)
{
	i->so_timestamping = SOF_TIMESTAMPING_TX_SOFTWARE | SOF_TIMESTAMPING_RX_SOFTWARE | SOF_TIMESTAMPING_SOFTWARE;
	i->phc_index = -1;
	return 0;
}
void ethtool_puts(u8 **data, const char *s) { strscpy(*data, s, ETH_GSTRING_LEN); *data += ETH_GSTRING_LEN; }
void ethtool_sprintf(u8 **data, const char *fmt, ...)
{
	va_list a;
	va_start(a, fmt); vsnprintf(*data, ETH_GSTRING_LEN, fmt, a); va_end(a);
	*data += ETH_GSTRING_LEN;
}
void ethtool_convert_legacy_u32_to_link_mode(unsigned long *to, u32 old) { linkmode_zero(to); to[0] = old; }
bool ethtool_convert_link_mode_to_legacy_u32(u32 *old, const unsigned long *from)
{
	*old = from[0];
	return find_next_bit(from, __ETHTOOL_LINK_MODE_MASK_NBITS, 32) == __ETHTOOL_LINK_MODE_MASK_NBITS;
}
void ethtool_rss_notify(struct net_device *d, u32 type, u32 ctx) { }

/* Measuring the cable: no NT program asks for it yet */
int ethnl_cable_test_alloc(struct phy_device *p, u8 cmd) { return -EOPNOTSUPP; }
void ethnl_cable_test_free(struct phy_device *p) { }
void ethnl_cable_test_finished(struct phy_device *p) { }
int ethnl_cable_test_result_with_src(struct phy_device *p, u8 pair, u8 r, u32 src) { return -EOPNOTSUPP; }
int ethnl_cable_test_fault_length_with_src(struct phy_device *p, u8 pair, u32 cm, u32 src) { return -EOPNOTSUPP; }
/* Urgent packets that interrupt others on the wire: for factories */
void ethtool_mmsv_init(struct ethtool_mmsv *m, struct net_device *d, const struct ethtool_mmsv_ops *o) { m->dev = d; m->ops = o; }
void ethtool_mmsv_stop(struct ethtool_mmsv *m) { }
void ethtool_mmsv_link_state_handle(struct ethtool_mmsv *m, bool up) { }
void ethtool_mmsv_event_handle(struct ethtool_mmsv *m, enum ethtool_mmsv_event e) { }
void ethtool_mmsv_get_mm(struct ethtool_mmsv *m, struct ethtool_mm_state *s) { }
void ethtool_mmsv_set_mm(struct ethtool_mmsv *m, struct ethtool_mm_cfg *c) { }

/* ---- Packets ---- */

int skb_checksum_help(struct sk_buff *s)
{
	int at, err;
	__wsum sum;
	if (s->ip_summed != CHECKSUM_PARTIAL) { s->ip_summed = CHECKSUM_NONE; return 0; }
	at = skb_checksum_start_offset(s);
	if (at < 0 || at + s->csum_offset + 2 > skb_headlen(s)) return -EINVAL;
	sum = skb_checksum(s, at, s->len - at, 0);
	at += s->csum_offset;
	if ((err = skb_ensure_writable(s, at + 2))) return err;
	*(__sum16 *)(s->data + at) = csum_fold(sum) ?: CSUM_MANGLED_0;
	s->ip_summed = CHECKSUM_NONE;
	return 0;
}
__wsum csum_partial_copy_nocheck(const void *from, void *to, int n) { memcpy(to, from, n); return csum_partial(to, n, 0); }
__be16 skb_network_protocol(struct sk_buff *s, int *depth) { return vlan_get_protocol_and_depth(s, s->protocol, depth); }
void netdev_rx_csum_fault(struct net_device *d, struct sk_buff *s) { netdev_warn(d, "the card counted a packet's checksum wrong\n"); }

/* Looking into a packet for its inner headers. "Couldn't" is a fine answer: drivers then split it after the Ethernet header. */
struct flow_dissector flow_keys_basic_dissector;
bool __skb_flow_dissect(const struct net *n, const struct sk_buff *s, struct flow_dissector *f, void *to, const void *data, __be16 proto, int nhoff, int hlen, unsigned int flags) { return false; }
u32 __skb_get_poff(const struct sk_buff *s, const void *data, const struct flow_keys_basic *k, int hlen) { return ETH_HLEN; }
struct packet_offload *gro_find_complete_by_type(__be16 t) { return NULL; }
struct packet_offload *gro_find_receive_by_type(__be16 t) { return NULL; }
void dev_add_offload(struct packet_offload *o) { }
void skb_defer_node_flush(struct skb_defer_node *n) { }
void kick_defer_list_purge(unsigned int cpu) { }

/* ---- Sorting packets by rules inside the card: nobody sets any ---- */

int flow_block_cb_setup_simple(struct flow_block_offload *f, struct list_head *l, flow_setup_cb_t *cb, void *id, void *priv, bool in) { return -EOPNOTSUPP; }
void flow_rule_match_basic(const struct flow_rule *r, struct flow_match_basic *o) { }
void flow_rule_match_control(const struct flow_rule *r, struct flow_match_control *o) { }
void flow_rule_match_eth_addrs(const struct flow_rule *r, struct flow_match_eth_addrs *o) { }
void flow_rule_match_vlan(const struct flow_rule *r, struct flow_match_vlan *o) { }
int ndo_dflt_fdb_add(struct ndmsg *m, struct nlattr *tb[], struct net_device *d, const unsigned char *a, u16 vid, u16 flags) { return -EOPNOTSUPP; }

/* ---- XDP, small programs that see packets first. There are none, only the paperwork ---- */

int __xdp_rxq_info_reg(struct xdp_rxq_info *q, struct net_device *d, u32 i, unsigned int napi, u32 frag)
{
	*q = (struct xdp_rxq_info){ .dev = d, .queue_index = i, .frag_size = frag, .reg_state = 1 };
	return 0;
}
void xdp_rxq_info_unreg(struct xdp_rxq_info *q) { q->reg_state = 0; }
bool xdp_rxq_info_is_reg(struct xdp_rxq_info *q) { return q->reg_state == 1; }
int xdp_rxq_info_reg_mem_model(struct xdp_rxq_info *q, enum xdp_mem_type t, void *a) { q->mem.type = t; return 0; }
void xdp_rxq_info_unreg_mem_model(struct xdp_rxq_info *q) { }
void xdp_features_set_redirect_target(struct net_device *d, bool sg) { }
void xdp_features_clear_redirect_target(struct net_device *d) { }
struct xdp_frame *xdp_convert_zc_to_xdp_frame(struct xdp_buff *x) { return NULL; }
void xdp_return_frame(struct xdp_frame *f) { }
void xdp_do_flush(void) { }
int xdp_do_redirect(struct net_device *d, struct xdp_buff *x, const struct bpf_prog *p) { return -EOPNOTSUPP; }
u32 xdp_master_redirect(struct xdp_buff *x) { return XDP_ABORTED; }
void xdp_warn(const char *m, const char *f, const int l) { WARN(1, "%s at %s:%d\n", m, f, l); }
void bpf_warn_invalid_xdp_action(const struct net_device *d, const struct bpf_prog *p, u32 a) { }
DEFINE_STATIC_KEY_FALSE(bpf_stats_enabled_key);
DEFINE_STATIC_KEY_FALSE(bpf_master_redirect_enabled_key);
DEFINE_STATIC_KEY_FALSE(memalloc_socks_key);

/* ---- The rest of Linux's stack ---- */

const struct pipe_buf_operations default_pipe_buf_ops;
const struct vm_operations_struct vma_dummy_vm_ops;
bool folio_ref_count_over_limit_slowpath(const struct folio *f, unsigned int n) { return false; }
struct user_namespace init_user_ns;
bool gfp_pfmemalloc_allowed(gfp_t f) { return false; }
struct net *rtnl_get_net_ns_capable(struct sock *sk, int id) { return ERR_PTR(-EPERM); }
struct net_device *dev_get_by_name(struct net *n, const char *name) { return NULL; }
u32 dev_get_min_mp_channel_count(const struct net_device *d) { return 0; }
int __ipv6_addr_type(const struct in6_addr *a) { return IPV6_ADDR_UNICAST; }
void do_trace_netlink_extack(const char *m) { }
struct nlmsghdr *__nlmsg_put(struct sk_buff *s, u32 port, u32 seq, int type, int len, int flags)
{
	struct nlmsghdr *h = skb_put(s, NLMSG_ALIGN(nlmsg_msg_size(len)));
	*h = (struct nlmsghdr){ .nlmsg_type = type, .nlmsg_len = nlmsg_msg_size(len), .nlmsg_flags = flags, .nlmsg_pid = port, .nlmsg_seq = seq };
	return h;
}
/* The temperature chip that some server cards carry */
int i2c_bit_add_bus(struct i2c_adapter *a) { return -EOPNOTSUPP; }
s32 i2c_smbus_read_byte_data(const struct i2c_client *c, u8 r) { return -EOPNOTSUPP; }
s32 i2c_smbus_write_byte_data(const struct i2c_client *c, u8 r, u8 v) { return -EOPNOTSUPP; }

int init_srcu_struct_generic(struct srcu_struct *s); /* ours (sched.c) needs nothing set up */
int init_srcu_struct_generic(struct srcu_struct *s) { return 0; }
