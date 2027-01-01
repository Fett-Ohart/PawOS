// SPDX-License-Identifier: GPL-2.0-only
/*
 * An adapter at the other end of a wire: every packet has one byte of kind in front (H4). bt/pretend_glue.c uses a
 * serial port, with a pretend Bluetooth world behind it. The sorting is Linux's own (net/bluetooth/hci_h4.c).
 */
#include <linux/module.h>
#include <net/bluetooth/bluetooth.h>
#include <net/bluetooth/hci_core.h>
#include <net/bluetooth/hci_h4.h>
#include <graft/host_bt.h>

struct wire { struct hci_dev *hdev; void *host; struct sk_buff *part; bool open; };

static int wire_open(struct hci_dev *h) { ((struct wire *)hci_get_drvdata(h))->open = true; return 0; }
static int wire_close(struct hci_dev *h) { ((struct wire *)hci_get_drvdata(h))->open = false; return 0; }
static int wire_send(struct hci_dev *h, struct sk_buff *skb)
{
	struct wire *w = hci_get_drvdata(h);
	switch (hci_skb_pkt_type(skb)) {
	case HCI_COMMAND_PKT: h->stat.cmd_tx++; break;
	case HCI_ACLDATA_PKT: h->stat.acl_tx++; break;
	case HCI_SCODATA_PKT: h->stat.sco_tx++; break;
	}
	h->stat.byte_tx += skb->len;
	memcpy(skb_push(skb, 1), &hci_skb_pkt_type(skb), 1);
	host_bt_wire_send(w->host, skb->data, skb->len);
	kfree_skb(skb);
	return 0;
}

static const struct h4_recv_pkt kinds[] = {
	{ H4_RECV_ACL, .recv = hci_recv_frame },
	{ H4_RECV_SCO, .recv = hci_recv_frame },
	{ H4_RECV_EVENT, .recv = hci_recv_frame },
	{ H4_RECV_ISO, .recv = hci_recv_frame },
};

BORDER int kpi_bt_wire_add(void *host, void **out)
{
	struct hci_dev *h = hci_alloc_dev_priv(sizeof(struct wire));
	struct wire *w;
	int e;

	if (!h) return -ENOMEM;
	w = hci_get_priv(h);
	hci_set_drvdata(h, w);
	w->hdev = h;
	w->host = host;
	h->bus = HCI_VIRTUAL;
	h->open = wire_open;
	h->close = wire_close;
	h->send = wire_send;
	h->manufacturer = 0xFFFF;
	e = hci_register_dev(h);
	if (e < 0) { hci_free_dev(h); return e; }
	*out = w;
	return 0;
}

BORDER void kpi_bt_wire_received(void *adapter, const void *bytes, h_u32 n)
{
	struct wire *w = adapter;
	if (!w->open) return;
	w->part = h4_recv_skb(w->hdev, NULL, NULL, w->part, bytes, n, kinds, ARRAY_SIZE(kinds));
	if (IS_ERR(w->part)) { bt_dev_err(w->hdev, "garbage on the wire: %ld", PTR_ERR(w->part)); w->part = NULL; }
}

BORDER void kpi_bt_wire_remove(void *adapter)
{
	struct wire *w = adapter;
	struct hci_dev *h = w->hdev;
	hci_unregister_dev(h);
	kfree_skb(w->part);
	hci_free_dev(h);
}
