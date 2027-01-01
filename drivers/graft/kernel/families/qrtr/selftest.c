// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     One question and one answer through the whole mailbox (socket.c, Linux's qrtr and qmi) at every start.
 *              Both ends are ours, so it needs no chip. It takes a few milliseconds.
 */
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/net.h>
#include <linux/soc/qcom/qmi.h>

#define SERVICE 0x7f77
#define ASK 0x55
struct note { u32 number, text_len; u8 text[64]; }; /* qmi wants a length in 32 bits */
static const struct qmi_elem_info note_ei[] = {
	{ .data_type = QMI_UNSIGNED_4_BYTE, .elem_len = 1, .elem_size = 4, .array_type = NO_ARRAY, .tlv_type = 1, .offset = offsetof(struct note, number) },
	{ .data_type = QMI_DATA_LEN, .elem_len = 1, .elem_size = 1, .array_type = NO_ARRAY, .tlv_type = 2, .offset = offsetof(struct note, text_len) },
	{ .data_type = QMI_UNSIGNED_1_BYTE, .elem_len = 64, .elem_size = 1, .array_type = VAR_LEN_ARRAY, .tlv_type = 2, .offset = offsetof(struct note, text) },
	{ .data_type = QMI_EOTI, .array_type = NO_ARRAY },
};
#define NOTE_MAX 80

static struct sockaddr_qrtr found;
static DECLARE_COMPLETION(is_found);
static int on_server(struct qmi_handle *q, struct qmi_service *s)
{
	found = (struct sockaddr_qrtr){ AF_QIPCRTR, s->node, s->port };
	complete(&is_found);
	return 0;
}
static void on_ask(struct qmi_handle *q, struct sockaddr_qrtr *from, struct qmi_txn *t, const void *got)
{
	struct note n = *(const struct note *)got;
	n.number++;
	n.text[0] ^= 1;
	qmi_send_response(q, from, t, ASK, NOTE_MAX, note_ei, &n);
}
static const struct qmi_msg_handler asks[] = { { QMI_REQUEST, ASK, note_ei, sizeof(struct note), on_ask }, {} };
static const struct qmi_msg_handler none[] = { {} };
static const struct qmi_ops server_ops = { }, client_ops = { .new_server = on_server };

static int __init mailbox_test(void)
{
	struct { struct qmi_handle server, client; struct note ask, answer; struct qmi_txn txn; } *t = kzalloc(sizeof(*t), GFP_KERNEL);
	int err, i, step = 0;
	if (!t) return 0;
	err = qmi_handle_init(&t->server, NOTE_MAX, &server_ops, asks);
	if (err) goto out;
	err = qmi_handle_init(&t->client, NOTE_MAX, &client_ops, none);
	if (err) goto out_server;
	step = 1;
	err = qmi_add_server(&t->server, SERVICE, 1, 0) ?: qmi_add_lookup(&t->client, SERVICE, 1, 0);
	if (!err && !wait_for_completion_timeout(&is_found, HZ)) err = -ETIMEDOUT;
	if (err) goto out_both;
	step = 2;
	t->ask.number = 41;
	t->ask.text_len = 50;
	for (i = 0; i < 50; i++) t->ask.text[i] = i * 7;
	err = qmi_txn_init(&t->client, &t->txn, note_ei, &t->answer);
	if (err < 0) goto out_both;
	err = qmi_send_request(&t->client, &found, &t->txn, ASK, NOTE_MAX, note_ei, &t->ask);
	if (err < 0) { qmi_txn_cancel(&t->txn); goto out_both; }
	err = qmi_txn_wait(&t->txn, HZ);
	if (err < 0) goto out_both;
	step = 3;
	t->ask.text[0] ^= 1;
	err = t->answer.number == 42 && t->answer.text_len == 50 && !memcmp(t->answer.text, t->ask.text, 50) ? 0 : -EBADMSG;
out_both:
	qmi_handle_release(&t->client);
out_server:
	qmi_handle_release(&t->server);
out:
	if (err) printk("graft: the mailbox for Qualcomm's chips is broken (step %d: %d)\n", step, err);
	else printk("graft: the mailbox for Qualcomm's chips passes its test\n");
	kfree(t);
	return 0;
}
late_initcall(mailbox_test);
