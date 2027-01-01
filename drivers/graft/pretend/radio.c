// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     A Wi-Fi card that only pretends, for testing without a radio: it sits on QEMU's practice card (-device edu)
 *              and has three access points in it, "PawNet Open" on channel 6, "PawNet" (WPA2, password
 *              "good-dog-1234") on channel 36 and "PawNet 3" (WPA3, the same password) on channel 40. Behind them is a tiny PC, 10.9.0.1, that hands out addresses (DHCP)
 *              and answers ARP and ping. Everything above the radio is Linux's real Wi-Fi.
 *              Frames come in the way Realtek's chips bring them: a real interrupt of the practice card, a threaded
 *              handler, then NAPI on a dummy network device.
 */
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/random.h>
#include <linux/ip.h>
#include <linux/unaligned.h>
#include <net/mac80211.h>
#include <net/ip.h>
#include <crypto/aead.h>
#include <crypto/utils.h>
#include <graft/handshake.h>
#include <graft/sae.h>

static int lose; /* percent of the frames that get lost in the air */
module_param(lose, int, 0);
static int rekey; /* seconds between new group keys */
module_param(rekey, int, 0);
static int old_wpa3; /* "PawNet 3" only knows the older way from password to key */
module_param(old_wpa3, int, 0);
static int protect; /* "PawNet" protects management frames too, as WPA2 may */
module_param(protect, int, 0);
static int spoof; /* every so many seconds somebody else tells the guest to leave, in the access point's name */
module_param(spoof, int, 0);
static int steer; /* "PawNet" is on channel 6 too, louder, and throws everybody out after so many seconds, as routers do that want their guests on 5 GHz */
module_param(steer, int, 0);
static int quiet; /* "PawNet" on channel 36 is far away: -78 dBm */
module_param(quiet, int, 0);
static int fall; /* crashes on purpose while starting, to test that such a driver steps aside (core/guard_nt.c) */
module_param(fall, int, 0);

static int late; /* milliseconds until a queued frame leaves, with the key of that moment, as on Realtek's chips */
module_param(late, int, 0);
static int deaf; /* so many of the guest's last handshake frames get lost */
module_param(deaf, int, 0);

static const char password[] = "good-dog-1234";
static u8 rsn[] = { WLAN_EID_RSN, 20, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 2, 0, 0 };

static const u8 rsn3[] = { WLAN_EID_RSN, 26, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 8, 0xC0, 0, 0, 0, 0x00, 0x0F, 0xAC, 6 }, rsnx3[] = { WLAN_EID_RSNX, 1, WLAN_RSNX_CAPA_SAE_H2E };
static const u8 rsn3_guest[] = { WLAN_EID_RSN, 20, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 8, 0xC0, 0, WLAN_EID_RSNX, 1, WLAN_RSNX_CAPA_SAE_H2E };

struct ap {
	const char *name;
	bool wpa, five, sae, protect;   /* protect: management frames */
	struct sae s;
	int letter;                     /* 1: got the token, 2: letters exchanged, 3: password proven */
	u8 token[32], igtk[16];
	unsigned long spoof_at;
	int mhz;
	u8 mac[6], pmk[32];
	/* the one guest */
	u8 guest[6];
	bool in, port;
	u16 seq;
	struct wpa_ptk ptk;
	bool ptk_ok, ptk_on;
	u8 nonce[32], gtk[16];
	int gtk_index;
	u64 counter, sent, heard, gsent;
	unsigned long rekey_at, again_at, steer_at;
	int again;                      /* message 3, sent so often */
	int kicks;
};
struct radio {
	struct ieee80211_hw *hw;
	struct pci_dev *pci;
	struct ap ap[4];
	struct sk_buff_head air;
	struct work_struct listen;
	struct delayed_work beacon, leave;
	struct ieee80211_txq *leaving[16];
	spinlock_t leaving_lock;
	struct crypto_aead *ccm;
	void __iomem *regs;             /* the practice card: 0x60 rings, 0x24 says why, 0x64 answers */
	struct net_device *dummy;
	struct napi_struct napi;
	struct sk_buff_head heard;
	atomic_t rings;
	bool on;
	u64 frames, lost;
};

/* ---- The access point speaks ---- */

static void shout(struct radio *r, struct ap *a, struct sk_buff *s)
{
	struct ieee80211_rx_status *st = IEEE80211_SKB_RXCB(s);
	struct ieee80211_channel *now = r->hw->conf.chandef.chan;
	if (!r->on || !a->mhz || !now || now->center_freq != a->mhz || (lose && get_random_u32() % 100 < lose)) { kfree_skb(s); return; }
	memset(st, 0, sizeof(*st));
	st->freq = a->mhz;
	st->band = a->five ? NL80211_BAND_5GHZ : NL80211_BAND_2GHZ;
	st->signal = a == &r->ap[3] ? -22 : a == &r->ap[1] && quiet ? -78 : a->five ? -48 : -61;
	st->rate_idx = 0;
	skb_queue_tail(&r->heard, s);
	iowrite32(1, r->regs + 0x60);
}
static irqreturn_t ring(int irq, void *data)
{
	struct radio *r = data;
	u32 why = ioread32(r->regs + 0x24);
	if (!why) return IRQ_NONE;
	iowrite32(why, r->regs + 0x64);
	atomic_inc(&r->rings);
	return IRQ_WAKE_THREAD;
}
static irqreturn_t ring_late(int irq, void *data)
{
	struct radio *r = data;
	local_bh_disable();
	napi_schedule(&r->napi);
	local_bh_enable();
	return IRQ_HANDLED;
}
static int poll(struct napi_struct *n, int budget)
{
	struct radio *r = container_of(n, struct radio, napi);
	struct sk_buff *s;
	int done = 0;
	while (done < budget && (s = skb_dequeue(&r->heard))) { ieee80211_rx_napi(r->hw, NULL, s, n); done++; }
	if (done < budget && napi_complete_done(n, done) && !skb_queue_empty(&r->heard)) napi_schedule(n);
	return done;
}
static struct ieee80211_mgmt *letter(struct ap *a, const u8 *to, u16 kind, struct sk_buff **s)
{
	struct ieee80211_mgmt *m;
	*s = dev_alloc_skb(512);
	if (!*s) return NULL;
	m = skb_put_zero(*s, 24);
	m->frame_control = cpu_to_le16(IEEE80211_FTYPE_MGMT | kind);
	memcpy(m->da, to, 6);
	memcpy(m->sa, a->mac, 6);
	memcpy(m->bssid, a->mac, 6);
	m->seq_ctrl = cpu_to_le16(a->seq++ << 4);
	return m;
}
static void rates(struct ap *a, struct sk_buff *s)
{
	static const u8 two[] = { WLAN_EID_SUPP_RATES, 8, 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x18, 0x30, 0x6c }, five[] = { WLAN_EID_SUPP_RATES, 8, 0x8c, 0x12, 0x98, 0x24, 0xb0, 0x48, 0x60, 0x6c };
	skb_put_data(s, a->five ? five : two, 10);
}
static void introduce(struct radio *r, struct ap *a, const u8 *to, bool answer)
{
	struct sk_buff *s;
	struct ieee80211_mgmt *m = letter(a, to, answer ? IEEE80211_STYPE_PROBE_RESP : IEEE80211_STYPE_BEACON, &s);
	if (!m) return;
	skb_put_zero(s, 12); /* the time, how often, what we are */
	m->u.beacon.timestamp = cpu_to_le64(ktime_get_ns() / 1000);
	m->u.beacon.beacon_int = cpu_to_le16(100);
	m->u.beacon.capab_info = cpu_to_le16(WLAN_CAPABILITY_ESS | (a->wpa ? WLAN_CAPABILITY_PRIVACY : 0));
	skb_put_u8(s, WLAN_EID_SSID);
	skb_put_u8(s, strlen(a->name));
	skb_put_data(s, a->name, strlen(a->name));
	rates(a, s);
	if (!a->five) { skb_put_u8(s, WLAN_EID_DS_PARAMS); skb_put_u8(s, 1); skb_put_u8(s, 6); }
	if (!answer) { skb_put_u8(s, WLAN_EID_TIM); skb_put_u8(s, 4); skb_put_u8(s, 0); skb_put_u8(s, 1); skb_put_u8(s, 0); skb_put_u8(s, 0); }
	if (a->wpa) { if (a->sae) skb_put_data(s, rsn3, sizeof(rsn3)); else skb_put_data(s, rsn, sizeof(rsn)); }
	if (a->sae && !old_wpa3) skb_put_data(s, rsnx3, sizeof(rsnx3));
	shout(r, a, s);
}

/* CCMP by the book (802.11, 12.5.3), on its own, so that it checks Linux's */
static int ccmp(struct radio *r, const u8 *tk, struct ieee80211_hdr *h, u64 pn, u8 *text, int n, bool lock)
{
	u8 *b = kmalloc(22 + n + 8, GFP_KERNEL), iv[16] = { 1 };
	struct aead_request *q = kzalloc(sizeof(*q), GFP_KERNEL);
	struct scatterlist sg;
	int i, err = -ENOMEM;
	if (b && q) {
		put_unaligned_le16((le16_to_cpu(h->frame_control) & ~(IEEE80211_FCTL_RETRY | IEEE80211_FCTL_PM | IEEE80211_FCTL_MOREDATA)) | IEEE80211_FCTL_PROTECTED, b);
		memcpy(b + 2, h->addr1, 18);
		put_unaligned_le16(le16_to_cpu(h->seq_ctrl) & 0xF, b + 20);
		if (ieee80211_is_mgmt(h->frame_control)) iv[1] = BIT(4);
		memcpy(iv + 2, h->addr2, 6);
		for (i = 0; i < 6; i++) iv[8 + i] = pn >> (40 - 8 * i);
		memcpy(b + 22, text, lock ? n : n + 8);
		crypto_aead_setkey(r->ccm, tk, 16);
		sg_init_one(&sg, b, 22 + n + 8);
		aead_request_set_tfm(q, r->ccm);
		aead_request_set_ad(q, 22);
		aead_request_set_crypt(q, &sg, &sg, lock ? n : n + 8, iv);
		err = lock ? crypto_aead_encrypt(q) : crypto_aead_decrypt(q);
		if (!err) memcpy(text, b + 22, lock ? n + 8 : n);
	}
	kfree(b);
	kfree(q);
	return err;
}
/* An Ethernet frame to the guest, or to everybody */
static void say(struct radio *r, struct ap *a, const u8 *to, const u8 *from, u16 type, const void *body, int n)
{
	bool all = is_multicast_ether_addr(to), lock = a->wpa && (all ? a->port : a->ptk_on);
	struct sk_buff *s = dev_alloc_skb(64 + n);
	struct ieee80211_hdr *h;
	u64 pn;
	u8 *p;
	if (!s) return;
	h = skb_put_zero(s, 24);
	h->frame_control = cpu_to_le16(IEEE80211_FTYPE_DATA | IEEE80211_FCTL_FROMDS | (lock ? IEEE80211_FCTL_PROTECTED : 0));
	memcpy(h->addr1, to, 6);
	memcpy(h->addr2, a->mac, 6);
	memcpy(h->addr3, from, 6);
	h->seq_ctrl = cpu_to_le16(a->seq++ << 4);
	if (lock) {
		pn = all ? ++a->gsent : ++a->sent;
		p = skb_put(s, 8);
		p[0] = pn; p[1] = pn >> 8; p[2] = 0; p[3] = 0x20 | (all ? a->gtk_index : 0) << 6;
		p[4] = pn >> 16; p[5] = pn >> 24; p[6] = pn >> 32; p[7] = pn >> 40;
	}
	p = skb_put(s, 8 + n + (lock ? 8 : 0));
	memcpy(p, "\xaa\xaa\x03\0\0\0", 6);
	put_unaligned_be16(type, p + 6);
	memcpy(p + 8, body, n);
	if (lock && ccmp(r, all ? a->gtk : a->ptk.tk, h, pn, p, 8 + n, true)) { kfree_skb(s); return; }
	shout(r, a, s);
}

/* ---- The access point's side of the handshake ---- */

static void mic(struct ap *a, const struct eapol_key *k, int n, u8 *out) { (a->sae ? wpa3_mic : wpa_mic)(a->ptk.kck, k, n, out); }
static void shake(struct radio *r, struct ap *a, u16 info, bool keys)
{
	u8 b[320] = {}, plain[160] = {};
	struct eapol_key *k = (void *)b;
	int n = 0, all;
	if (keys) {
		if (info & EK_PAIRWISE && !a->sae) { memcpy(plain, rsn, sizeof(rsn)); n = sizeof(rsn); }
		if (info & EK_PAIRWISE && a->sae) {
			memcpy(plain, rsn3, sizeof(rsn3));
			n = sizeof(rsn3);
			if (!old_wpa3) { memcpy(plain + n, rsnx3, sizeof(rsnx3)); n += sizeof(rsnx3); }
		}
		memcpy(plain + n, "\xdd\x16\x00\x0f\xac\x01", 6);
		plain[n + 6] = a->gtk_index;
		memcpy(plain + n + 8, a->gtk, 16);
		n += 24;
		if (a->protect) {
			memcpy(plain + n, "\xdd\x1c\x00\x0f\xac\x09\x04", 7);
			memcpy(plain + n + 14, a->igtk, 16);
			n += 30;
		}
		if (n % 8) { plain[n] = 0xdd; n = round_up(n, 8); }
		aes_wrap(a->ptk.kek, plain, n, k->data);
		n += 8;
		put_unaligned_le64(a->gsent, k->rsc);
	}
	all = sizeof(*k) + n;
	k->version = 2;
	k->type = 3;
	k->length = cpu_to_be16(all - 4);
	k->kind = 2;
	k->info = cpu_to_be16(info | (a->sae ? 0 : 2));
	k->key_length = cpu_to_be16(16);
	k->counter = cpu_to_be64(++a->counter);
	if (info & EK_PAIRWISE) memcpy(k->nonce, a->nonce, 32);
	k->data_length = cpu_to_be16(n);
	if (info & EK_MIC) mic(a, k, all, k->mic);
	say(r, a, a->guest, a->mac, ETH_P_PAE, b, all);
}
static void hear_eapol(struct radio *r, struct ap *a, struct eapol_key *k, int n)
{
	u16 info = be16_to_cpu(k->info);
	u8 sum[16];
	const u8 *want = a->sae ? rsn3_guest : rsn;
	int wants = a->sae ? sizeof(rsn3_guest) - 3 * !!old_wpa3 : sizeof(rsn);
	if (n < sizeof(*k) || k->type != 3 || be64_to_cpu(k->counter) != a->counter || !(info & EK_MIC)) return;
	n = min_t(int, n, be16_to_cpu(k->length) + 4);
	if (info & EK_PAIRWISE && k->data_length && !a->ptk_on) (a->sae ? wpa3_ptk : wpa_ptk)(a->pmk, a->mac, a->guest, a->nonce, k->nonce, &a->ptk); /* message 2 */
	mic(a, k, n, sum);
	if (memcmp(sum, k->mic, 16)) { printk("pretend: %s: wrong password, says the signature\n", a->name); return; }
	if (!(info & EK_PAIRWISE)) { printk("pretend: %s: the guest has the new group key\n", a->name); return; }
	if (k->data_length) {
		if (be16_to_cpu(k->data_length) != wants || memcmp(k->data, want, wants)) { printk("pretend: the guest's RSN element is odd\n"); return; }
		a->ptk_ok = true;
		a->again = 1;
		a->again_at = jiffies + HZ;
		shake(r, a, EK_PAIRWISE | EK_INSTALL | EK_ACK | EK_MIC | EK_SECURE | EK_ENCRYPTED, true);
	} else if (a->ptk_ok && deaf > 0) {
		deaf--;
		printk("pretend: %s: the last frame of the handshake got lost\n", a->name);
	} else if (a->ptk_ok) {
		if (a->ptk_on) return;
		a->ptk_on = a->port = true;
		a->sent = a->heard = 0;
		a->rekey_at = jiffies + rekey * HZ;
		a->spoof_at = jiffies + spoof * HZ;
		a->steer_at = jiffies + (a->kicks ? HZ / 2 : steer * HZ);
		printk("pretend: %s: the guest is in, everything encrypted from here\n", a->name);
	}
}

/* ---- The tiny PC behind the access points ---- */

static const u8 pc[6] = { 2, 0, 0, 0, 9, 1 };
#define PC_IP    0x0A090001
#define GUEST_IP 0x0A090014
static void say_ip(struct radio *r, struct ap *a, const u8 *to, int proto, u32 dst, u8 *b, int n) /* b: 20 bytes free, then n */
{
	struct iphdr *i = (void *)b;
	*i = (struct iphdr){ .version = 4, .ihl = 5, .tot_len = htons(20 + n), .ttl = 64, .protocol = proto, .saddr = htonl(PC_IP), .daddr = htonl(dst) };
	i->check = ip_fast_csum(b, 5);
	say(r, a, to, pc, ETH_P_IP, b, 20 + n);
}
static void dhcp(struct radio *r, struct ap *a, const u8 *from, const u8 *q, int n)
{
	u8 b[20 + 8 + 300] = {}, *u = b + 20, *d = u + 8, *o;
	int i, kind = 0;
	if (n < 241 || q[0] != 1) return;
	for (i = 240; i + 2 < n && q[i] != 255; i += q[i] ? 2 + q[i + 1] : 1) if (q[i] == 53) kind = q[i + 2];
	if (kind != 1 && kind != 3) return;
	memcpy(d, q, 240);
	d[0] = 2;
	put_unaligned_be32(GUEST_IP, d + 16);
	put_unaligned_be32(PC_IP, d + 20);
	o = d + 240;
	*o++ = 53; *o++ = 1; *o++ = kind == 1 ? 2 : 5;
	*o++ = 54; *o++ = 4; put_unaligned_be32(PC_IP, o); o += 4;
	*o++ = 51; *o++ = 4; put_unaligned_be32(86400, o); o += 4;
	*o++ = 1; *o++ = 4; put_unaligned_be32(0xFFFFFF00, o); o += 4;
	*o++ = 3; *o++ = 4; put_unaligned_be32(PC_IP, o); o += 4;
	*o++ = 255;
	put_unaligned_be16(67, u);
	put_unaligned_be16(68, u + 2);
	put_unaligned_be16(308, u + 4);
	say_ip(r, a, d[10] & 0x80 ? (const u8 *)"\xff\xff\xff\xff\xff\xff" : from, 17, d[10] & 0x80 ? 0xFFFFFFFF : GUEST_IP, b, 308);
	if (kind == 3) printk("pretend: gave out the address 10.9.0.20\n");
}
static void hear_net(struct radio *r, struct ap *a, const u8 *from, u16 type, const u8 *p, int n)
{
	if (type == ETH_P_ARP && n >= 28 && p[7] == 1 && get_unaligned_be32(p + 24) == PC_IP) {
		u8 b[28];
		memcpy(b, p, 8);
		b[7] = 2;
		memcpy(b + 8, pc, 6);
		put_unaligned_be32(PC_IP, b + 14);
		memcpy(b + 18, p + 8, 10);
		say(r, a, from, pc, ETH_P_ARP, b, 28);
	}
	if (type != ETH_P_IP || n < 28 || n < get_unaligned_be16(p + 2) || (p[0] & 15) != 5) return;
	n = get_unaligned_be16(p + 2) - 20;
	if (p[9] == 17 && get_unaligned_be16(p + 22) == 67) dhcp(r, a, from, p + 28, n - 8);
	if (p[9] == 1 && p[20] == 8 && get_unaligned_be32(p + 16) == PC_IP) {
		u8 *b = kmalloc(20 + n, GFP_KERNEL);
		if (!b) return;
		memcpy(b + 20, p + 20, n);
		b[20] = 0;
		b[22] = b[23] = 0;
		put_unaligned(ip_compute_csum(b + 20, n), (__sum16 *)(b + 22));
		say_ip(r, a, from, 1, get_unaligned_be32(p + 12), b, n);
		kfree(b);
	}
}

/* ---- The access point listens ---- */

static void hear_data(struct radio *r, struct ap *a, struct sk_buff *s)
{
	struct ieee80211_hdr *h = (void *)s->data;
	int at = ieee80211_hdrlen(h->frame_control), n = s->len - at;
	u8 *p = s->data + at, from[6];
	bool eapol;
	if (!a->in || memcmp(h->addr2, a->guest, 6) || !ieee80211_is_data_present(h->frame_control)) return;
	memcpy(from, ieee80211_get_SA(h), 6);
	if (ieee80211_has_protected(h->frame_control)) {
		u64 pn;
		if (n < 24) return;
		if (!a->ptk_on) { if (a->wpa) printk("pretend: %s: a locked frame before the handshake is over, nobody can read that\n", a->name); return; }
		pn = p[0] | p[1] << 8 | (u64)get_unaligned_le32(p + 4) << 16;
		if (pn <= a->heard) { printk("pretend: a counter went backwards\n"); return; }
		p += 8;
		n -= 16;
		if (ccmp(r, a->ptk.tk, h, pn, p, n, false)) { printk("pretend: a frame doesn't decrypt\n"); return; }
		a->heard = pn;
	} else if (a->ptk_on) { printk("pretend: an open frame on a locked network\n"); return; }
	if (n < 8 || memcmp(p, "\xaa\xaa\x03\0\0\0", 6)) return;
	eapol = get_unaligned_be16(p + 6) == ETH_P_PAE;
	if (eapol && a->wpa) hear_eapol(r, a, (void *)(p + 8), n - 8);
	else if (a->port) hear_net(r, a, from, get_unaligned_be16(p + 6), p + 8, n - 8);
	else printk("pretend: data before the handshake is over\n");
}
/* WPA3's letters. The first one always gets "I'm busy, say it again with this token" */
static void hear_sae(struct radio *r, struct ap *a, struct ieee80211_mgmt *m, int n)
{
	int number = le16_to_cpu(m->u.auth.auth_transaction), status = le16_to_cpu(m->u.auth.status_code), say = 0, i;
	u8 text[SAE_COMMIT + 40], *t = m->u.auth.variable;
	struct ieee80211_mgmt *o;
	struct sk_buff *s;

	if (n < 0) return;
	if (number == 1) {
		int length = SAE_COMMIT + (a->letter == 1) * (old_wpa3 ? 32 : 35), at = old_wpa3 ? 2 : SAE_COMMIT + 3;
		if (a->letter != 1) a->letter = 0;
		if (status != (old_wpa3 ? 0 : SAE_STATUS_H2E) || n != length) { printk("pretend: %s: an odd first letter, status %d, %d bytes\n", a->name, status, n); a->letter = 0; return; }
		if (!a->letter) {
			get_random_bytes(a->token, 32);
			i = old_wpa3 ? 2 : 5;
			memcpy(text, "\x13\x00\xff\x21\x5d", 5);
			memcpy(text + i, a->token, 32);
			i += 32;
			say = SAE_STATUS_TOKEN;
			a->letter = 1;
		} else {
			if (memcmp(t + at, a->token, 32)) { printk("pretend: a wrong token\n"); return; }
			if (old_wpa3) memmove(t + 2, t + 34, SAE_COMMIT - 2);
			a->letter = 0;
			if (sae_begin(&a->s, password, a->name, strlen(a->name), a->mac, m->sa, !old_wpa3) || sae_heard_commit(&a->s, t, SAE_COMMIT)) { printk("pretend: a bad first letter\n"); return; }
			i = sae_commit(&a->s, NULL, 0, text);
			say = old_wpa3 ? 0 : SAE_STATUS_H2E;
			a->letter = 2;
		}
	} else if (number == 2 && a->letter == 2) {
		if (sae_heard_confirm(&a->s, t, n)) { printk("pretend: %s: wrong password, says WPA3\n", a->name); a->letter = 0; i = 0; say = WLAN_STATUS_CHALLENGE_FAIL; }
		else { sae_confirm(&a->s, 1, text); i = SAE_CONFIRM; memcpy(a->pmk, a->s.pmk, 32); a->letter = 3; }
	} else return;
	o = letter(a, m->sa, IEEE80211_STYPE_AUTH, &s);
	if (!o) return;
	skb_put_zero(s, 6);
	o->u.auth.auth_alg = cpu_to_le16(WLAN_AUTH_SAE);
	o->u.auth.auth_transaction = cpu_to_le16(number);
	o->u.auth.status_code = cpu_to_le16(say);
	skb_put_data(s, text, i);
	shout(r, a, s);
}
static void hear_letter(struct radio *r, struct ap *a, struct sk_buff *s)
{
	struct ieee80211_mgmt *m = (void *)s->data, *o;
	__le16 fc = m->frame_control;
	struct sk_buff *t;

	if (ieee80211_is_probe_req(fc)) {
		const struct element *e = cfg80211_find_elem(WLAN_EID_SSID, m->u.probe_req.variable, s->len - 24);
		if (e && (!e->datalen || (e->datalen == strlen(a->name) && !memcmp(e->data, a->name, e->datalen)))) introduce(r, a, m->sa, true);
		return;
	}
	if (memcmp(m->da, a->mac, 6)) return;
	if (ieee80211_is_auth(fc) && a->sae) {
		if (m->u.auth.auth_alg == cpu_to_le16(WLAN_AUTH_SAE)) hear_sae(r, a, m, s->len - 30);
		else printk("pretend: %s: WPA3 only here\n", a->name);
		return;
	}
	if (ieee80211_is_assoc_req(fc) && a->sae && a->letter != 3) { printk("pretend: %s: nobody gets in without the password\n", a->name); return; }
	if ((ieee80211_is_deauth(fc) || ieee80211_is_disassoc(fc)) && a->in && a->protect && a->ptk_on) {
		u8 *p = s->data + 24;
		if (!ieee80211_has_protected(fc) || s->len < 24 + 8 + 2 + 8) { printk("pretend: %s: an unprotected goodbye, ignored\n", a->name); return; }
		if (ccmp(r, a->ptk.tk, (void *)m, p[0] | p[1] << 8 | (u64)get_unaligned_le32(p + 4) << 16, p + 8, s->len - 24 - 16, false)) { printk("pretend: a goodbye that doesn't decrypt\n"); return; }
		printk("pretend: %s: a protected goodbye\n", a->name);
		memcpy(p, p + 8, 2);
	}
	if (ieee80211_is_auth(fc) && (o = letter(a, m->sa, IEEE80211_STYPE_AUTH, &t))) {
		skb_put_zero(t, 6);
		o->u.auth.auth_alg = m->u.auth.auth_alg;
		o->u.auth.auth_transaction = cpu_to_le16(2);
		o->u.auth.status_code = cpu_to_le16(m->u.auth.auth_alg ? WLAN_STATUS_NOT_SUPPORTED_AUTH_ALG : 0);
		shout(r, a, t);
	}
	if (ieee80211_is_assoc_req(fc) && (o = letter(a, m->sa, IEEE80211_STYPE_ASSOC_RESP, &t))) {
		skb_put_zero(t, 6);
		o->u.assoc_resp.capab_info = cpu_to_le16(WLAN_CAPABILITY_ESS | (a->wpa ? WLAN_CAPABILITY_PRIVACY : 0));
		o->u.assoc_resp.aid = cpu_to_le16(1 | 0xC000);
		rates(a, t);
		memcpy(a->guest, m->sa, 6);
		a->in = true;
		a->port = !a->wpa;
		a->ptk_ok = a->ptk_on = false;
		shout(r, a, t);
		printk("pretend: %s: %pM signed on\n", a->name, a->guest);
		if (a->wpa) { get_random_bytes(a->nonce, 32); msleep(50); shake(r, a, EK_PAIRWISE | EK_ACK, false); }
	}
	if ((ieee80211_is_deauth(fc) || ieee80211_is_disassoc(fc)) && a->in) { a->in = a->port = a->ptk_on = false; printk("pretend: %s: the guest left (%d)\n", a->name, le16_to_cpu(m->u.deauth.reason_code)); }
}
static void listen(struct work_struct *w)
{
	struct radio *r = container_of(w, struct radio, listen);
	struct sk_buff *s;
	int i;
	while ((s = skb_dequeue(&r->air))) {
		struct ieee80211_hdr *h = (void *)s->data;
		int mhz = *(int *)s->cb;
		for (i = 0; i < ARRAY_SIZE(r->ap); i++) {
			if (r->ap[i].mhz != mhz) continue;
			if (ieee80211_is_mgmt(h->frame_control)) hear_letter(r, &r->ap[i], s);
			else if (ieee80211_is_data(h->frame_control) && !memcmp(h->addr1, r->ap[i].mac, 6)) hear_data(r, &r->ap[i], s);
		}
		kfree_skb(s);
	}
}
static void beacon(struct work_struct *w)
{
	struct radio *r = container_of(w, struct radio, beacon.work);
	int i;
	for (i = 0; i < ARRAY_SIZE(r->ap); i++) {
		struct ap *a = &r->ap[i];
		if (!a->mhz) continue;
		introduce(r, a, (const u8 *)"\xff\xff\xff\xff\xff\xff", false);
		if (a->in && a->ptk_ok && !a->ptk_on && time_after(jiffies, a->again_at)) { /* no message 4: message 3 once more, then out, as real access points do */
			a->again_at = jiffies + HZ;
			if (a->again++ < 4) { printk("pretend: %s: message 3 once more\n", a->name); shake(r, a, EK_PAIRWISE | EK_INSTALL | EK_ACK | EK_MIC | EK_SECURE | EK_ENCRYPTED, true); }
			else {
				struct sk_buff *s;
				struct ieee80211_mgmt *m = letter(a, a->guest, IEEE80211_STYPE_DEAUTH, &s);
				a->in = a->ptk_ok = a->port = false;
				printk("pretend: %s: the handshake never ended, out with the guest\n", a->name);
				if (m) { skb_put_zero(s, 2); m->u.deauth.reason_code = cpu_to_le16(WLAN_REASON_PREV_AUTH_NOT_VALID); shout(r, a, s); }
			}
		}
		if (spoof && a->ptk_on && time_after(jiffies, a->spoof_at)) {
			struct sk_buff *s;
			struct ieee80211_mgmt *m = letter(a, a->guest, IEEE80211_STYPE_DEAUTH, &s);
			a->spoof_at = jiffies + spoof * HZ;
			if (m) { skb_put_zero(s, 2); m->u.deauth.reason_code = cpu_to_le16(3); shout(r, a, s); printk("pretend: somebody tells the guest to leave\n"); }
		}
		if (a == &r->ap[3] && a->ptk_on && time_after(jiffies, a->steer_at)) {
			struct sk_buff *s;
			struct ieee80211_mgmt *m = letter(a, a->guest, IEEE80211_STYPE_DEAUTH, &s);
			a->in = a->port = a->ptk_on = false;
			a->kicks++;
			if (m) { skb_put_zero(s, 2); m->u.deauth.reason_code = cpu_to_le16(2); shout(r, a, s); printk("pretend: %s on channel 6 throws the guest out, time %d\n", a->name, a->kicks); }
		}
		if (rekey && a->ptk_on && time_after(jiffies, a->rekey_at)) { /* the new key travels under the old one */
			a->rekey_at = jiffies + rekey * HZ;
			a->gtk_index = 3 - a->gtk_index;
			get_random_bytes(a->gtk, 16);
			a->gsent = 0;
			shake(r, a, EK_ACK | EK_MIC | EK_SECURE | EK_ENCRYPTED, true);
		}
	}
	queue_delayed_work(system_wq, &r->beacon, msecs_to_jiffies(102));
}

/* ---- The card, as Linux sees it ---- */

static void r_tx(struct ieee80211_hw *hw, struct ieee80211_tx_control *c, struct sk_buff *s)
{
	struct radio *r = hw->priv;
	struct ieee80211_tx_info *i = IEEE80211_SKB_CB(s);
	struct sk_buff *copy = skb_queue_len(&r->air) < 500 ? skb_copy(s, GFP_ATOMIC) : NULL;
	int mhz = hw->conf.chandef.chan->center_freq, idx = i->control.rates[0].idx, k;
	bool heard = copy && !(lose && get_random_u32() % 100 < lose);
	for (k = 0; k < ARRAY_SIZE(r->ap); k++) if (r->ap[k].mhz == mhz) break;
	r->frames++;
	if (heard && k < ARRAY_SIZE(r->ap)) { *(int *)copy->cb = mhz; skb_queue_tail(&r->air, copy); schedule_work(&r->listen); } else { kfree_skb(copy); r->lost++; }
	ieee80211_tx_info_clear_status(i);
	i->status.rates[0].idx = idx;
	i->status.rates[0].count = 1;
	i->status.rates[1].idx = -1;
	if (heard && k < ARRAY_SIZE(r->ap) && !(i->flags & IEEE80211_TX_CTL_NO_ACK)) i->flags |= IEEE80211_TX_STAT_ACK;
	ieee80211_tx_status_irqsafe(hw, s);
}
static void r_leave(struct work_struct *w)
{
	struct radio *r = container_of(w, struct radio, leave.work);
	int i;
	spin_lock_bh(&r->leaving_lock);
	for (i = 0; i < ARRAY_SIZE(r->leaving); i++) if (r->leaving[i]) { ieee80211_handle_wake_tx_queue(r->hw, r->leaving[i]); r->leaving[i] = NULL; }
	spin_unlock_bh(&r->leaving_lock);
}
static void r_wake(struct ieee80211_hw *hw, struct ieee80211_txq *q)
{
	struct radio *r = hw->priv;
	int i;
	if (!late) { ieee80211_handle_wake_tx_queue(hw, q); return; }
	spin_lock_bh(&r->leaving_lock);
	for (i = 0; i < ARRAY_SIZE(r->leaving) && r->leaving[i] && r->leaving[i] != q; i++) { }
	if (i < ARRAY_SIZE(r->leaving)) r->leaving[i] = q;
	spin_unlock_bh(&r->leaving_lock);
	queue_delayed_work(system_wq, &r->leave, msecs_to_jiffies(late));
}
static int r_sta_gone(struct ieee80211_hw *hw, struct ieee80211_vif *v, struct ieee80211_sta *sta)
{
	struct radio *r = hw->priv;
	int i;
	spin_lock_bh(&r->leaving_lock);
	for (i = 0; i < ARRAY_SIZE(r->leaving); i++) if (r->leaving[i] && r->leaving[i]->sta == sta) r->leaving[i] = NULL;
	spin_unlock_bh(&r->leaving_lock);
	return 0;
}
static int r_sta(struct ieee80211_hw *hw, struct ieee80211_vif *v, struct ieee80211_sta *sta) { return 0; }
static int r_start(struct ieee80211_hw *hw) { struct radio *r = hw->priv; r->on = true; napi_enable(&r->napi); queue_delayed_work(system_wq, &r->beacon, 1); return 0; }
static void r_stop(struct ieee80211_hw *hw, bool suspend)
{
	struct radio *r = hw->priv;
	r->on = false;
	cancel_delayed_work_sync(&r->beacon);
	cancel_delayed_work_sync(&r->leave);
	cancel_work_sync(&r->listen);
	skb_queue_purge(&r->air);
	napi_disable(&r->napi);
	skb_queue_purge(&r->heard);
}
static int r_config(struct ieee80211_hw *hw, int radio, u32 changed) { return 0; }
static int r_add(struct ieee80211_hw *hw, struct ieee80211_vif *v) { return 0; }
static void r_remove(struct ieee80211_hw *hw, struct ieee80211_vif *v) { }
static void r_filter(struct ieee80211_hw *hw, unsigned int changed, unsigned int *flags, u64 mc) { *flags &= FIF_ALLMULTI | FIF_BCN_PRBRESP_PROMISC; }
static const struct ieee80211_ops ops = {
	.add_chanctx = ieee80211_emulate_add_chanctx,
	.remove_chanctx = ieee80211_emulate_remove_chanctx,
	.change_chanctx = ieee80211_emulate_change_chanctx,
	.switch_vif_chanctx = ieee80211_emulate_switch_vif_chanctx,
	.tx = r_tx, .wake_tx_queue = r_wake, .sta_add = r_sta, .sta_remove = r_sta_gone, .start = r_start, .stop = r_stop, .config = r_config,
	.add_interface = r_add, .remove_interface = r_remove, .configure_filter = r_filter,
};

#define CH2(n) { .band = NL80211_BAND_2GHZ, .center_freq = 2407 + 5 * (n), .hw_value = n, .max_power = 20 }
#define CH5(n) { .band = NL80211_BAND_5GHZ, .center_freq = 5000 + 5 * (n), .hw_value = n, .max_power = 20 }
static struct ieee80211_channel two[] = { CH2(1), CH2(2), CH2(3), CH2(4), CH2(5), CH2(6), CH2(7), CH2(8), CH2(9), CH2(10), CH2(11) }, five[] = { CH5(36), CH5(40), CH5(44), CH5(48) };
static struct ieee80211_rate speeds[] = { { .bitrate = 10 }, { .bitrate = 20, .flags = IEEE80211_RATE_SHORT_PREAMBLE }, { .bitrate = 55, .flags = IEEE80211_RATE_SHORT_PREAMBLE }, { .bitrate = 110, .flags = IEEE80211_RATE_SHORT_PREAMBLE },
	{ .bitrate = 60 }, { .bitrate = 90 }, { .bitrate = 120 }, { .bitrate = 180 }, { .bitrate = 240 }, { .bitrate = 360 }, { .bitrate = 480 }, { .bitrate = 540 } };
static struct ieee80211_supported_band band2 = { .channels = two, .n_channels = ARRAY_SIZE(two), .bitrates = speeds, .n_bitrates = 12 }, band5 = { .channels = five, .n_channels = ARRAY_SIZE(five), .bitrates = speeds + 4, .n_bitrates = 8 };

static int r_probe(struct pci_dev *p, const struct pci_device_id *id)
{
	static const u8 us[6] = { 2, 0, 0, 0, 0, 7 };
	struct ieee80211_hw *hw = ieee80211_alloc_hw(sizeof(struct radio), &ops);
	struct radio *r;
	int err;

	if (fall) { printk("pretend: falling over, as asked\n"); *(volatile int *)8 = 1; }
	if (!hw) return -ENOMEM;
	r = hw->priv;
	r->hw = hw;
	r->pci = p;
	skb_queue_head_init(&r->air);
	skb_queue_head_init(&r->heard);
	INIT_WORK(&r->listen, listen);
	INIT_DELAYED_WORK(&r->beacon, beacon);
	INIT_DELAYED_WORK(&r->leave, r_leave);
	spin_lock_init(&r->leaving_lock);
	r->ap[0] = (struct ap){ .name = "PawNet Open", .mhz = 2437, .mac = { 2, 0, 0, 0, 1, 1 } };
	r->ap[1] = (struct ap){ .name = "PawNet", .wpa = true, .five = true, .mhz = 5180, .mac = { 2, 0, 0, 0, 1, 2 }, .gtk_index = 1 };
	r->ap[2] = (struct ap){ .name = "PawNet 3", .wpa = true, .sae = true, .protect = true, .five = true, .mhz = 5200, .mac = { 2, 0, 0, 0, 1, 3 }, .gtk_index = 1 };
	get_random_bytes(r->ap[2].gtk, 16);
	get_random_bytes(r->ap[2].igtk, 16);
	if (protect) { r->ap[1].protect = true; rsn[20] = BIT(7); get_random_bytes(r->ap[1].igtk, 16); }
	wpa_password(password, r->ap[1].name, 6, r->ap[1].pmk);
	get_random_bytes(r->ap[1].gtk, 16);
	if (steer) { r->ap[3] = r->ap[1]; r->ap[3].five = false; r->ap[3].mhz = 2437; r->ap[3].mac[5] = 4; }
	r->ccm = crypto_alloc_aead("ccm(aes)", 0, 0);
	if (IS_ERR(r->ccm)) { ieee80211_free_hw(hw); return PTR_ERR(r->ccm); }
	crypto_aead_setauthsize(r->ccm, 8);
	r->dummy = alloc_netdev_dummy(0);
	err = pci_enable_device(p);
	r->regs = err ? NULL : pci_iomap(p, 0, 0);
	if (!r->dummy || !r->regs) { ieee80211_free_hw(hw); return -ENOMEM; }
	netif_napi_add(r->dummy, &r->napi, poll);
	pci_set_master(p);
	if (pci_alloc_irq_vectors(p, 1, 1, PCI_IRQ_INTX | PCI_IRQ_MSI) < 0) return -EIO;

	SET_IEEE80211_DEV(hw, &p->dev);
	SET_IEEE80211_PERM_ADDR(hw, us);
	ieee80211_hw_set(hw, SIGNAL_DBM);
	ieee80211_hw_set(hw, REPORTS_TX_ACK_STATUS);
	ieee80211_hw_set(hw, MFP_CAPABLE);
	hw->wiphy->interface_modes = BIT(NL80211_IFTYPE_STATION);
	hw->wiphy->bands[NL80211_BAND_2GHZ] = &band2;
	hw->wiphy->bands[NL80211_BAND_5GHZ] = &band5;
	hw->queues = 4;
	err = ieee80211_register_hw(hw);
	if (!err) err = devm_request_threaded_irq(&p->dev, p->irq, ring, ring_late, IRQF_SHARED, "pretend", r);
	if (err) { crypto_free_aead(r->ccm); ieee80211_free_hw(hw); return err; }
	pci_set_drvdata(p, hw);
	return 0;
}
static void r_gone(struct pci_dev *p)
{
	struct ieee80211_hw *hw = pci_get_drvdata(p);
	struct radio *r = hw->priv;
	ieee80211_unregister_hw(hw);
	devm_free_irq(&p->dev, p->irq, r);
	netif_napi_del(&r->napi);
	free_netdev(r->dummy);
	pci_iounmap(p, r->regs);
	printk("pretend: the radio is gone. %lld frames, %lld of them lost, %d rings\n", r->frames, r->lost, atomic_read(&r->rings));
	crypto_free_aead(r->ccm);
	ieee80211_free_hw(hw);
}
static const struct pci_device_id ids[] = { { PCI_DEVICE(0x1234, 0x11e8) }, { } };
MODULE_DEVICE_TABLE(pci, ids);
static struct pci_driver pretend_radio = { .name = "pretend_radio", .id_table = ids, .probe = r_probe, .remove = r_gone };
module_pci_driver(pretend_radio);
