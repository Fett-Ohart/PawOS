// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     nl80211 without netlink. On Linux, programs steer Wi-Fi with messages through a special socket, and hear
 *              about events the same way. Here kernel/families/wifi/wifi.c writes the same messages and hands them over
 *              directly, so all of Linux's own checks stay in force, and reads the events.
 */
#include <net/genetlink.h>
#include <net/netlink.h>
#include <linux/nl80211.h>
#include <linux/rtnetlink.h>
#include <linux/key.h>
#include <graft/nl80211.h>

static struct genl_family *nl;
static struct sk_buff_head answers;
static void (*tell)(u8 cmd, struct nlattr **attrs);

int genl_register_family(struct genl_family *f)
{
	f->id = GENL_MIN_ID;
	f->mcgrp_offset = 1;
	if (!strcmp(f->name, NL80211_GENL_NAME)) nl = f;
	return 0;
}
int genl_unregister_family(const struct genl_family *f) { if (nl == f) nl = NULL; return 0; }
void *genlmsg_put(struct sk_buff *s, u32 port, u32 seq, const struct genl_family *f, int flags, u8 cmd)
{
	struct nlmsghdr *h = nlmsg_put(s, port, seq, f->id, GENL_HDRLEN + f->hdrsize, flags);
	struct genlmsghdr *g;
	if (!h) return NULL;
	g = nlmsg_data(h);
	*g = (struct genlmsghdr){ .cmd = cmd, .version = f->version };
	return (char *)g + GENL_HDRLEN;
}

struct sk_buff *nl_new(u8 cmd, struct net_device *d)
{
	struct sk_buff *s = nl ? nlmsg_new(8000, GFP_KERNEL) : NULL;
	if (!s) return NULL;
	if (!genlmsg_put(s, 1, 0, nl, NLM_F_REQUEST, cmd) || (d && nla_put_u32(s, NL80211_ATTR_IFINDEX, d->ifindex))) { nlmsg_free(s); return NULL; }
	return s;
}
/* Hands the message to Linux as if a program had sent it, and frees it */
int nl_do(struct sk_buff *s)
{
	struct netlink_ext_ack ack = {};
	struct genl_split_ops op = {};
	struct genl_info info = {};
	struct nlattr **attrs;
	struct nlmsghdr *h;
	struct genlmsghdr *g;
	int i, err;

	if (!s) return -ENOMEM;
	h = (struct nlmsghdr *)s->data;
	nlmsg_end(s, h);
	g = nlmsg_data(h);
	for (i = 0; i < nl->n_ops; i++) if (nl->ops[i].cmd == g->cmd) { op.doit = nl->ops[i].doit; op.internal_flags = nl->ops[i].internal_flags; }
	for (i = 0; i < nl->n_small_ops; i++) if (nl->small_ops[i].cmd == g->cmd) { op.doit = nl->small_ops[i].doit; op.internal_flags = nl->small_ops[i].internal_flags; }
	op.cmd = g->cmd;
	attrs = kcalloc(nl->maxattr + 1, sizeof(*attrs), GFP_KERNEL);
	err = !attrs ? -ENOMEM : !op.doit ? -EOPNOTSUPP : 0;
	if (!err) err = nla_parse_deprecated(attrs, nl->maxattr, genlmsg_data(g), genlmsg_len(g), nl->policy, &ack);
	if (!err) {
		info = (struct genl_info){ .snd_portid = 1, .family = nl, .nlhdr = h, .genlhdr = g, .attrs = attrs, .extack = &ack };
		genl_info_net_set(&info, &init_net);
		err = nl->pre_doit(&op, s, &info);
		if (!err) { err = op.doit(s, &info); nl->post_doit(&op, s, &info); }
	}
	if (err) printk("graft: Wi-Fi command %d: %d%s%s\n", op.cmd, err, ack._msg ? ", " : "", ack._msg ?: "");
	kfree(attrs);
	nlmsg_free(s);
	return err;
}

/* ---- Events come wherever they come, and are passed on by one worker, in order ---- */

static void answers_work(struct work_struct *w)
{
	struct nlattr **attrs = kcalloc(NL80211_ATTR_MAX + 1, sizeof(*attrs), GFP_KERNEL);
	struct sk_buff *s;
	while ((s = skb_dequeue(&answers))) {
		struct genlmsghdr *g = nlmsg_data((struct nlmsghdr *)s->data);
		if (attrs && tell && nl && !nla_parse_deprecated(attrs, NL80211_ATTR_MAX, genlmsg_data(g), genlmsg_len(g), NULL, NULL)) tell(g->cmd, attrs);
		consume_skb(s);
	}
	kfree(attrs);
}
static struct workqueue_struct *answers_wq;
static DECLARE_WORK(answers_job, answers_work);
int netlink_broadcast_filtered(struct sock *k, struct sk_buff *s, u32 port, u32 group, gfp_t f, netlink_filter_fn fn, void *data)
{
	if (!answers_wq) { consume_skb(s); return 0; }
	skb_queue_tail(&answers, s);
	queue_work(answers_wq, &answers_job);
	return 0;
}
int genlmsg_multicast_allns(const struct genl_family *f, struct sk_buff *s, u32 port, unsigned int group) { return netlink_broadcast_filtered(NULL, s, port, group, 0, NULL, NULL); }
void genl_notify(const struct genl_family *f, struct sk_buff *s, struct genl_info *i, u32 group, gfp_t flags) { netlink_broadcast_filtered(NULL, s, 0, group, flags, NULL, NULL); }
int netlink_unicast(struct sock *k, struct sk_buff *s, u32 port, int nonblock) { consume_skb(s); return 0; }
int netlink_register_notifier(struct notifier_block *n) { return 0; }
int netlink_unregister_notifier(struct notifier_block *n) { return 0; }

void nl_listen(void (*fn)(u8 cmd, struct nlattr **attrs)) { tell = fn; }
void nl_flush(void) { if (answers_wq) flush_workqueue(answers_wq); }
static int __init nl_start(void)
{
	skb_queue_head_init(&answers);
	answers_wq = alloc_ordered_workqueue("wifi_events", 0);
	return answers_wq ? 0 : -ENOMEM;
}
core_initcall(nl_start);
static void __exit nl_end(void) { struct workqueue_struct *w = answers_wq; answers_wq = NULL; if (w) destroy_workqueue(w); skb_queue_purge(&answers); }
module_exit(nl_end);
