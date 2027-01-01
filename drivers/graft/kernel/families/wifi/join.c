// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     Joins one network by itself, WPA2 or WPA3 handshake included: kpi_wifi_join() in host_wifi.h. For NT the card
 *              then looks like a wired one. For tests the registry value Options can name a network, too:  wifi_network="NAME" wifi_password="PASSWORD"   (no password: an open network)
 *              The password stands there in plain text. That's for trying things out, not for keeps.
 */
#include <linux/module.h>
#include <linux/random.h>
#include <linux/ieee80211.h>
#include <linux/workqueue.h>
#include <crypto/utils.h>
#include <net/cfg80211.h>
#include <graft/host_wifi.h>
#include <graft/handshake.h>
#include <graft/nl80211.h>
#include <graft/sae.h>

static char *option_network, *option_password;
module_param_named(wifi_network, option_network, charp, 0);
module_param_named(wifi_password, option_password, charp, 0);

enum { RESTING, SEARCHING, JOINING, SHAKING, ON };
static struct {
	void *kpi;
	struct mutex mutex;
	struct delayed_work step;
	struct work_struct eapol_job;
	struct sk_buff_head eapol;
	int state, why, code;
	bool wpa, open;
	u8 name[33], name_length;       /* 0: none wanted */
	u8 pmk[32], us[6], nonce[32], tk_in_use[16];
	struct wpa_ptk ptk;
	bool have_ptk, again;           /* again: the access point wants new keys while we are on the network */
	u64 counter;
	bool counted;
	struct kpi_wifi_network best;
	struct lock { u32 group; bool psk, sae, h2e, protect; } lock; /* what the best one wants, and we do */
	struct kpi_wifi_join wish;
	u8 ours[25]; int ours_length;   /* our RSN element, and for WPA3 the RSNX element behind it */
	u8 theirs[64]; int theirs_length; /* the ones in the access point's beacon */
	u8 theirs_x[20]; int theirs_x_length;
	char password[64];              /* WPA3 needs the password itself */
	struct sae sae;
	int letter, tokens;             /* WPA3: the letter that is out, 1 or 2. 0: none */
	bool can_protect;
	int wpa3;                       /* GRAFT_WPA3_... */
	int worth;                      /* of the best one, see worth() */
	bool worked;                    /* this name and password have been on the network before */
	unsigned long since;            /* on the network since */
	struct kicked { u8 bssid[6]; int times; unsigned long until; } kicked[8]; /* access points that threw us out */
} j;

static void later(int ms) { mod_delayed_work(system_wq, &j.step, msecs_to_jiffies(ms)); }

/* ---- Choosing ---- */

/* What of the access point's RSN element can we do? */
static bool read_rsn(const u8 *e, int n, struct lock *l)
{
	const u8 *end = e + n;
	bool ccmp = false;
	int i, able = 0;
	if (n < 8 || get_unaligned_le16(e) != 1) return false;
	l->group = get_unaligned_be32(e + 2);
	e += 6;
	i = get_unaligned_le16(e);
	for (e += 2; i-- > 0; e += 4) { if (end - e < 4) return false; if (get_unaligned_be32(e) == KPI_CIPHER_CCMP) ccmp = true; }
	if (end - e < 2) return false;
	i = get_unaligned_le16(e);
	for (e += 2; i-- > 0; e += 4) { if (end - e < 4) return false; l->psk |= get_unaligned_be32(e) == KPI_AKM_PSK; l->sae |= get_unaligned_be32(e) == KPI_AKM_SAE; }
	if (end - e >= 2) { able = get_unaligned_le16(e); e += 2; }
	l->protect = able & BIT(7) && j.can_protect;
	if (end - e >= 2) e += 2 + 16 * get_unaligned_le16(e); /* keys it remembers */
	if (end - e >= 4 && get_unaligned_be32(e) != KPI_CIPHER_AES_CMAC) l->protect = false;
	if (!l->protect || !j.password[0] || j.wpa3 == GRAFT_WPA3_NO) l->sae = false; /* no WPA3 without protected management frames */
	if (able & BIT(6) && !l->protect) return false; /* insists on them */
	if (l->sae) l->psk = false;
	return ccmp && (l->psk || l->sae) && (l->group == KPI_CIPHER_CCMP || l->group == KPI_CIPHER_TKIP);
}
/* Many routers have one name for two bands and want whoever can to use the fast one (5 GHz). They don't say so, they throw the guest out of the slow one,
 * again and again (hostapd's "deauthenticate": reason 2), until it comes in through the other door. So the fast band goes first as long as it is good
 * enough, and an access point that threw us out goes last for a while. If it's the only one, it gets its chance all the same. */
static struct kicked *kicked(const u8 *bssid)
{
	int i;
	for (i = 0; i < ARRAY_SIZE(j.kicked); i++) if (j.kicked[i].times && !memcmp(j.kicked[i].bssid, bssid, 6)) return &j.kicked[i];
	return NULL;
}
static void got_kicked(void)
{
	struct kicked *k = kicked(j.best.bssid);
	int i;
	if (!k) {
		for (k = j.kicked, i = 0; i < ARRAY_SIZE(j.kicked); i++) if (!j.kicked[i].times || (k->times && time_before(j.kicked[i].until, k->until))) k = &j.kicked[i];
		memcpy(k->bssid, j.best.bssid, 6);
		k->times = 0;
	}
	if (time_after(jiffies, j.since + 1800 * HZ)) k->times = 0; /* half an hour together: that was something else */
	k->times = min(k->times + 1, 5);
	k->until = jiffies + (60 << (k->times - 1)) * HZ; /* 1 minute to 16 */
}
static int worth(const struct kpi_wifi_network *n)
{
	struct kicked *k = kicked(n->bssid);
	int w = n->signal_mbm;
	if (n->mhz > 5000 && n->signal_mbm >= -7200) w += 6000;
	if (k && time_before(jiffies, k->until)) w -= 20000;
	return w;
}
static BORDER int look(void *ctx, const struct kpi_wifi_network *n)
{
	const struct element *rsn, *x;
	struct lock l = {};

	if (n->name_length != j.name_length || memcmp(n->name, j.name, n->name_length)) return 0;
	if (n->heard_ms_ago > 15000) return 0;
	rsn = cfg80211_find_elem(WLAN_EID_RSN, n->elements, n->elements_length);
	if (j.wpa ? !rsn || rsn->datalen + 2 > sizeof(j.theirs) || !read_rsn(rsn->data, rsn->datalen, &l) : !!(n->capability & WLAN_CAPABILITY_PRIVACY)) {
		printk("graft: %pM has the right name, but %s\n", n->bssid, j.wpa ? "no WPA2 or WPA3 with a password that we can do" : "it wants a password");
		j.why = KPI_WHY_CANT;
		return 0;
	}
	printk("graft: %pM has the name, channel %d, %d dBm%s\n", n->bssid, n->channel, n->signal_mbm / 100, worth(n) < -15000 ? ", threw us out lately" : "");
	/* WPA3 beats WPA2, whatever the signal: anybody can put up a WPA2 network with that name and collect guesses */
	if (j.best.mhz && (l.sae < j.lock.sae || (l.sae == j.lock.sae && j.worth >= worth(n)))) return 0;
	j.best = *n;
	j.worth = worth(n);
	j.best.elements = NULL;
	x = cfg80211_find_elem(WLAN_EID_RSNX, n->elements, n->elements_length);
	l.h2e = l.sae && x && x->datalen && x->data[0] & WLAN_RSNX_CAPA_SAE_H2E;
	j.lock = l;
	j.theirs_x_length = 0;
	if (j.wpa) { j.theirs_length = rsn->datalen + 2; memcpy(j.theirs, rsn, j.theirs_length); }
	if (j.wpa && x && x->datalen + 2 <= sizeof(j.theirs_x)) { j.theirs_x_length = x->datalen + 2; memcpy(j.theirs_x, x, j.theirs_x_length); }
	return 0;
}
/* The first letter of WPA3, or the same once more with a busy access point's token */
static int first_letter(const u8 *token, int n)
{
	u8 *text = kmalloc(SAE_COMMIT + 3 + n, GFP_KERNEL);
	int err = -ENOMEM;
	if (text) {
		j.letter = 1;
		err = graft_wifi_letter(j.kpi, &j.wish, 1, j.sae.h2e ? SAE_STATUS_H2E : 0, text, sae_commit(&j.sae, token, n, text));
	}
	kfree(text);
	return err;
}
static void join_best(void)
{
	static const u8 rsn[] = { WLAN_EID_RSN, 20, 1, 0, 0, 0, 0, 0, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 2, 0, 0 };
	int err;
	struct kpi_wifi_join w = { .name_length = j.best.name_length, .bssid_fixed = 1, .mhz = j.best.mhz };
	memcpy(w.name, j.best.name, 32);
	memcpy(w.bssid, j.best.bssid, 6);
	if (j.wpa) {
		memcpy(j.ours, rsn, sizeof(rsn));
		j.ours_length = sizeof(rsn);
		put_unaligned_be32(j.lock.group, j.ours + 4);
		if (j.lock.protect) j.ours[20] = BIT(7);
		if (j.lock.sae) { j.ours[19] = 8; j.ours[20] = BIT(7) | BIT(6); }
		if (j.lock.h2e) { memcpy(j.ours + 22, (u8[]){ WLAN_EID_RSNX, 1, WLAN_RSNX_CAPA_SAE_H2E }, 3); j.ours_length += 3; }
		w.protect_management = j.lock.protect;
		w.privacy = 1;
		w.pairwise = KPI_CIPHER_CCMP;
		w.group = j.lock.group;
		w.akm = j.lock.sae ? KPI_AKM_SAE : KPI_AKM_PSK;
		w.elements = j.ours;
		w.elements_length = j.ours_length;
	}
	j.have_ptk = j.counted = j.again = false;
	memset(j.tk_in_use, 0, 16);
	j.state = JOINING;
	j.wish = w;
	j.letter = j.tokens = 0;
	printk("graft: joining %pM on channel %d%s\n", w.bssid, j.best.channel, j.lock.sae ? j.lock.h2e ? ", WPA3" : ", WPA3 the older way" : "");
	if (j.lock.sae && j.wpa3 == GRAFT_WPA3_THEIRS) err = graft_wifi_wpa3_theirs(j.kpi, &w, j.password);
	else if (j.lock.sae) {
		err = sae_begin(&j.sae, j.password, j.name, j.name_length, j.us, w.bssid, j.lock.h2e);
		if (!err) err = first_letter(NULL, 0);
	} else err = kpi_wifi_connect(j.kpi, &w);
	later(err ? 5000 : 20000);
}
static void step(struct work_struct *work)
{
	mutex_lock(&j.mutex);
	if (j.kpi && j.name_length && j.state != ON) {
		if (j.state == SHAKING || (j.state == JOINING && j.letter == 2)) j.why = KPI_WHY_WRONG_PASSWORD; /* the access point fell silent after our signature */
		if (j.state != RESTING && j.state != SEARCHING) kpi_wifi_disconnect(j.kpi, 0); /* it took too long */
		j.state = SEARCHING;
		j.letter = 0;
		j.can_protect = graft_wifi_can(j.kpi, KPI_CIPHER_AES_CMAC);
		j.wpa3 = graft_wifi_wpa3(j.kpi);
		if (kpi_wifi_scan(j.kpi, j.name, j.name_length, 0)) later(3000); else later(30000);
	}
	mutex_unlock(&j.mutex);
}

/* ---- WPA3: two letters each way before we are let in ---- */

void graft_wifi_heard_letter(void *kpi, const u8 *from, int number, int status, const u8 *text, int n)
{
	u8 confirm[SAE_CONFIRM];
	int why = 0, err = 0;

	mutex_lock(&j.mutex);
	if (j.kpi != kpi || !j.name_length || j.state != JOINING || !j.letter || memcmp(from, j.best.bssid, 6)) goto out;
	if (!number) why = KPI_WHY_REFUSED; /* silence */
	else if (number == 1 && j.letter == 1) {
		if (status == SAE_STATUS_TOKEN && j.tokens++ < 3) {
			int skip = j.sae.h2e ? 5 : 2; /* the group, and the newer way packs the token into an element */
			if (n <= skip || n > 300 || (j.sae.h2e && (text[2] != 255 || text[4] != 93 || text[3] != n - 4))) why = KPI_WHY_REFUSED;
			else err = first_letter(text + skip, n - skip);
		} else if (status != (j.sae.h2e ? SAE_STATUS_H2E : 0)) why = KPI_WHY_REFUSED;
		else if (sae_heard_commit(&j.sae, text, n)) { printk("graft: the access point's first letter makes no sense\n"); why = KPI_WHY_REFUSED; }
		else {
			sae_confirm(&j.sae, 1, confirm);
			j.letter = 2;
			err = graft_wifi_letter(kpi, &j.wish, 2, 0, confirm, sizeof(confirm));
			later(5000);
		}
	} else if (number == 2 && j.letter == 2) {
		if (status || sae_heard_confirm(&j.sae, text, n)) { printk("graft: WPA3 says the password is wrong\n"); why = KPI_WHY_WRONG_PASSWORD; }
		else {
			memcpy(j.pmk, j.sae.pmk, 32);
			j.letter = 0;
			err = graft_wifi_let_me_in(kpi, &j.wish);
			later(10000);
		}
	}
	if (err) why = KPI_WHY_REFUSED;
	if (why) {
		j.why = why;
		j.code = status;
		j.state = RESTING;
		j.letter = 0;
		later(3000);
	}
	if (!j.letter) memzero_explicit(&j.sae, sizeof(j.sae));
out:
	mutex_unlock(&j.mutex);
}

/* ---- The four-way handshake ---- */

static void make_ptk(const u8 *their_nonce, struct wpa_ptk *out) { (j.lock.sae ? wpa3_ptk : wpa_ptk)(j.pmk, j.best.bssid, j.us, their_nonce, j.nonce, out); }
static void make_mic(const struct eapol_key *k, int n, u8 *mic) { (j.lock.sae ? wpa3_mic : wpa_mic)(j.ptk.kck, k, n, mic); }

static void answer(const struct eapol_key *q, u16 info, const u8 *nonce, const u8 *data, int n)
{
	int all = sizeof(struct eapol_key) + n;
	struct sk_buff *s = alloc_skb(all + ETH_HLEN + 128, GFP_KERNEL);
	struct ethhdr *h;
	struct eapol_key *k;
	if (!s) return;
	skb_reserve(s, 128);
	h = skb_put_zero(s, ETH_HLEN + all);
	memcpy(h->h_dest, j.best.bssid, 6);
	memcpy(h->h_source, j.us, 6);
	h->h_proto = htons(ETH_P_PAE);
	k = (void *)(h + 1);
	k->version = 1;
	k->type = 3;
	k->length = cpu_to_be16(all - 4);
	k->kind = 2;
	k->info = cpu_to_be16(info | EK_MIC | (j.lock.sae ? 0 : 2));
	k->counter = q->counter;
	if (nonce) memcpy(k->nonce, nonce, 32);
	k->data_length = cpu_to_be16(n);
	if (n) memcpy(k->data, data, n);
	make_mic(k, all, k->mic);
	/* The card sends from a queue of its own, and Linux looks for the key only when the frame leaves that queue. By then the new key may be in,
	 * and the access point, which waits for exactly this frame before it uses the key, can't read it. So: never encrypt the first handshake */
	if (info & EK_PAIRWISE && !j.again && !graft_wifi_say_plain(j.kpi, h->h_dest, k, all)) {
		printk("graft: handshake: sent %d, plain\n", n ? 2 : 4);
		consume_skb(s);
		return;
	}
	printk("graft: handshake: sent %s\n", !(info & EK_PAIRWISE) ? "the group key's answer" : n ? "2" : "4");
	graft_net_xmit(j.kpi, s);
}
static int group_key(const struct eapol_key *k, const u8 *d, int n)
{
	struct kpi_wifi_key g = { .cipher = j.lock.group };
	u8 key[32];
	int err = -ENOENT, protect = j.lock.protect ? -ENOENT : 0;
	while (n >= 2 && n >= 2 + d[1]) { /* 00-0F-AC-1 holds the group key, 00-0F-AC-9 the one that protects management frames */
		int l = d[1] + 2;
		if (d[0] == WLAN_EID_VENDOR_SPECIFIC && d[1] >= 6 + 16 && d[1] <= 6 + 32 && get_unaligned_be32(d + 2) == 0x000FAC01) {
			g.index = d[6] & 3;
			g.length = d[1] - 6;
			if (g.length != (j.lock.group == KPI_CIPHER_TKIP ? 32 : 16)) return -EINVAL;
			memcpy(key, d + 8, g.length);
			if (g.length == 32) { memcpy(key + 16, d + 8 + 24, 8); memcpy(key + 24, d + 8 + 16, 8); } /* Linux keeps the two halves the other way around */
			g.key = key;
			memcpy(g.received, k->rsc, 6);
			err = kpi_wifi_set_key(j.kpi, &g);
			memzero_explicit(key, sizeof(key));
			if (err) return err;
		}
		if (d[0] == WLAN_EID_VENDOR_SPECIFIC && d[1] == 4 + 2 + 6 + 16 && get_unaligned_be32(d + 2) == 0x000FAC09 && j.lock.protect) {
			struct kpi_wifi_key m = { .cipher = KPI_CIPHER_AES_CMAC, .index = d[6], .key = d + 14, .length = 16 };
			if (d[7] || (d[6] != 4 && d[6] != 5)) return -EINVAL;
			memcpy(m.received, d + 8, 6);
			protect = kpi_wifi_set_key(j.kpi, &m);
			if (protect) return protect;
		}
		d += l;
		n -= l;
	}
	return err ?: protect;
}
static void eapol(const struct eapol_key *k, int n)
{
	u16 info = be16_to_cpu(k->info);
	int data = be16_to_cpu(k->data_length), err;
	struct wpa_ptk fresh;
	u8 mic[16], *plain;

	if (n < sizeof(*k) + data || k->type != 3 || k->kind != 2 || (info & EK_VERSION) != (j.lock.sae ? 0 : 2) || !(info & EK_ACK) || info & (EK_ERROR | EK_REQUEST)) return;
	n = sizeof(*k) + data;
	if (j.counted && be64_to_cpu(k->counter) <= j.counter) { printk("graft: an old handshake frame came once more, dropped\n"); return; }

	if (info & EK_PAIRWISE && !(info & EK_MIC)) { /* message 1. Nothing proves where it's from, so nothing is kept but a try */
		get_random_bytes(j.nonce, 32);
		make_ptk(k->nonce, &j.ptk);
		j.have_ptk = true;
		j.again = j.state == ON;
		printk("graft: handshake: heard 1%s\n", j.again ? ", new keys wanted" : "");
		answer(k, EK_PAIRWISE, j.nonce, j.ours, j.ours_length);
		return;
	}
	if (!(info & EK_MIC) || !j.have_ptk) return;
	make_mic(k, n, mic);
	if (crypto_memneq(mic, k->mic, 16)) { printk("graft: a handshake frame with a wrong signature, dropped\n"); return; }
	j.counter = be64_to_cpu(k->counter);
	j.counted = true;
	if (!(info & EK_ENCRYPTED) || data < 24 || !(plain = kmalloc(data, GFP_KERNEL))) return;
	if (aes_unwrap(j.ptk.kek, k->data, data, plain)) { kfree(plain); return; }
	data -= 8;

	if (info & EK_PAIRWISE) { /* message 3 */
		const struct element *rsn = cfg80211_find_elem(WLAN_EID_RSN, plain, data), *x = cfg80211_find_elem(WLAN_EID_RSNX, plain, data);
		/* The nonce has to be the one from message 1, and the network's abilities the ones it shouted about */
		make_ptk(k->nonce, &fresh);
		if (memcmp(&fresh, &j.ptk, sizeof(fresh)) || !rsn || rsn->datalen + 2 != j.theirs_length || memcmp(rsn, j.theirs, j.theirs_length) ||
		    (x ? x->datalen + 2 : 0) != j.theirs_x_length || (x && memcmp(x, j.theirs_x, j.theirs_x_length))) {
			printk("graft: the handshake doesn't fit the network's beacon, leaving\n");
			kpi_wifi_disconnect(j.kpi, WLAN_REASON_IE_DIFFERENT);
		} else {
			printk("graft: handshake: heard 3%s\n", memcmp(j.tk_in_use, j.ptk.tk, 16) ? "" : " once more");
			answer(k, EK_PAIRWISE | EK_SECURE, NULL, NULL, 0);
			err = 0;
			if (memcmp(j.tk_in_use, j.ptk.tk, 16)) { /* never the same key twice, or its counters would start over */
				msleep(50); /* with keys of its own or the old key, the answer should be out before the new key is in */
				struct kpi_wifi_key p = { .pairwise = 1, .cipher = KPI_CIPHER_CCMP, .key = j.ptk.tk, .length = 16 };
				memcpy(p.peer, j.best.bssid, 6);
				err = kpi_wifi_set_key(j.kpi, &p);
				if (!err) { memcpy(j.tk_in_use, j.ptk.tk, 16); err = group_key(k, plain, data); }
			}
			if (!err) err = kpi_wifi_port_open(j.kpi, 1);
			if (err) { printk("graft: the keys didn't go in: %d\n", err); kpi_wifi_disconnect(j.kpi, 0); }
			else if (j.state != ON) {
				printk("graft: on the network, encrypted%s%s\n", j.lock.sae ? ", WPA3" : "", j.lock.protect ? ", management frames protected" : "");
				j.state = ON;
				j.worked = true;
				j.since = jiffies;
				j.why = j.code = 0;
				j.open = true;
				graft_net_link_again(j.kpi);
			}
		}
	} else if (j.state == ON && !(err = group_key(k, plain, data))) answer(k, EK_SECURE, NULL, NULL, 0); /* a new group key, every hour or so */
	else printk("graft: a new group key, but it didn't go in (%d)\n", j.state == ON ? err : 0);
	memzero_explicit(plain, data);
	kfree(plain);
	memzero_explicit(&fresh, sizeof(fresh));
}
static void eapol_work(struct work_struct *w)
{
	struct sk_buff *s;
	while ((s = skb_dequeue(&j.eapol))) {
		mutex_lock(&j.mutex);
		if (j.kpi && j.state >= JOINING && !memcmp(eth_hdr(s)->h_source, j.best.bssid, 6)) eapol((void *)s->data, s->len);
		mutex_unlock(&j.mutex);
		consume_skb(s);
	}
}

/* ---- What netdev.c and wifi.c tell us ---- */

/* Ours? Then NT never sees it */
bool graft_net_filter(void *kpi, struct sk_buff *s)
{
	if (!j.name_length || s->protocol != htons(ETH_P_PAE)) return false;
	if (skb_queue_len(&j.eapol) > 16 || s->len < sizeof(struct eapol_key)) { kfree_skb(s); return true; }
	skb_queue_tail(&j.eapol, s);
	schedule_work(&j.eapol_job);
	return true;
}
/* NT hears of the network once everything may pass */
bool graft_net_usable(void *kpi) { return kpi != j.kpi || READ_ONCE(j.open); }

BORDER int kpi_wifi_join(void *kpi, const h_u8 *name, h_u32 n, const char *password)
{
	u8 pmk[32] = {};
	bool wpa = password && *password;
	int err = -EINVAL;

	if (!n || n > 32 || (wpa && wpa_password(password, name, n, pmk))) return err;
	mutex_lock(&j.mutex);
	if (j.kpi == kpi) {
		if (j.state > SEARCHING) kpi_wifi_disconnect(kpi, 0);
		memset(j.name, 0, sizeof(j.name));
		memcpy(j.name, name, n);
		j.name_length = n;
		j.worked = false;
		memset(j.kicked, 0, sizeof(j.kicked));
		j.wpa = wpa;
		memcpy(j.pmk, pmk, 32);
		memset(j.password, 0, sizeof(j.password));
		if (wpa && strlen(password) < sizeof(j.password)) strscpy(j.password, password, sizeof(j.password)); /* 64 digits are a finished WPA2 key */
		j.open = j.have_ptk = false;
		j.state = RESTING;
		j.why = j.code = 0;
		later(300);
		err = 0;
	}
	mutex_unlock(&j.mutex);
	memzero_explicit(pmk, sizeof(pmk));
	graft_net_link_again(kpi);
	return err;
}
static void forget(void) { j.name_length = 0; j.state = RESTING; j.open = j.have_ptk = false; memzero_explicit(j.pmk, sizeof(j.pmk)); memzero_explicit(&j.ptk, sizeof(j.ptk)); memzero_explicit(j.password, sizeof(j.password)); memzero_explicit(&j.sae, sizeof(j.sae)); }
BORDER void kpi_wifi_leave(void *kpi)
{
	mutex_lock(&j.mutex);
	if (j.kpi == kpi) {
		if (j.state > SEARCHING) kpi_wifi_disconnect(kpi, 0);
		forget();
		cancel_delayed_work(&j.step);
		graft_net_link_again(kpi);
	}
	mutex_unlock(&j.mutex);
}
BORDER void kpi_wifi_joining(void *kpi, struct kpi_wifi_joining *o)
{
	memset(o, 0, sizeof(*o));
	mutex_lock(&j.mutex);
	if (j.kpi == kpi) {
		o->state = j.state;
		o->why = j.why;
		o->code = j.code;
		o->name_length = j.name_length;
		memcpy(o->name, j.name, 32);
	}
	mutex_unlock(&j.mutex);
}

void graft_net_opened(void *kpi)
{
	struct kpi_net_state st;
	kpi_net_state(kpi, &st);
	mutex_lock(&j.mutex);
	if (!j.kpi) { j.kpi = kpi; memcpy(j.us, st.mac, 6); j.state = RESTING; }
	mutex_unlock(&j.mutex);
	if (option_network && kpi_wifi_join(kpi, option_network, strlen(option_network), option_password)) printk("graft: this name or password can't be right (8 to 63 characters)\n");
}
void graft_net_closing(void *kpi)
{
	mutex_lock(&j.mutex);
	if (j.kpi != kpi) { mutex_unlock(&j.mutex); return; }
	j.kpi = NULL;
	forget();
	mutex_unlock(&j.mutex);
	cancel_delayed_work_sync(&j.step);
	cancel_work_sync(&j.eapol_job);
	skb_queue_purge(&j.eapol);
}
void graft_wifi_event(void *kpi, const struct host_wifi_event *e)
{
	bool done;
	mutex_lock(&j.mutex);
	if (j.kpi != kpi || !j.name_length) goto out;
	switch (e->kind) {
	case HOST_WIFI_SCANNED:
		if (j.state != SEARCHING) break;
		memset(&j.best, 0, sizeof(j.best));
		if (j.why == KPI_WHY_CANT) j.why = KPI_WHY_NOTHING;
		kpi_wifi_networks(kpi, look, NULL);
		if (j.best.mhz) { join_best(); break; }
		if (j.why != KPI_WHY_CANT) { printk("graft: \"%s\" isn't in the air\n", j.name); j.why = KPI_WHY_NOT_FOUND; }
		later(10000);
		break;
	case HOST_WIFI_CONNECTED:
		if (j.state != JOINING || j.letter) break;
		done = !j.wpa || (j.lock.sae && j.wpa3 == GRAFT_WPA3_THEIRS); /* the card has shaken hands already */
		j.state = done ? ON : SHAKING;
		j.since = jiffies;
		if (!done) { later(10000); break; }
		j.why = j.code = 0;
		cancel_delayed_work(&j.step);
		printk("graft: on the network, %s\n", j.wpa ? "encrypted, WPA3 by the card itself" : "open for everybody to listen");
		j.open = true;
		graft_net_link_again(kpi);
		break;
	case HOST_WIFI_REFUSED:
	case HOST_WIFI_LEFT:
		printk("graft: %s (%d)\n", e->kind == HOST_WIFI_LEFT ? "off the network" : "the access point said no", e->status);
		if (j.state <= SEARCHING) break; /* the end of what we left ourselves */
		j.code = e->status;
		if (e->kind == HOST_WIFI_REFUSED) j.why = KPI_WHY_REFUSED;
		else j.why = j.state == SHAKING && !j.worked ? KPI_WHY_WRONG_PASSWORD : KPI_WHY_LOST;
		if (j.state == ON) printk("graft: that was after %d seconds, channel %d\n", jiffies_to_msecs(jiffies - j.since) / 1000, j.best.channel);
		if (e->kind == HOST_WIFI_REFUSED || e->by_peer) got_kicked();
		j.open = j.have_ptk = false;
		{
			struct kicked *k = kicked(j.best.bssid);
			later(j.state == ON && (!k || k->times < 2) ? 300 : 3000); /* the first time, look for another door right away */
		}
		j.state = RESTING;
		graft_net_link_again(kpi);
		break;
	}
out:
	mutex_unlock(&j.mutex);
}
static int __init join_start(void)
{
	mutex_init(&j.mutex);
	INIT_DELAYED_WORK(&j.step, step);
	INIT_WORK(&j.eapol_job, eapol_work);
	skb_queue_head_init(&j.eapol);
	return 0;
}
core_initcall(join_start);
