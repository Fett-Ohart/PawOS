// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     Joins one network by itself, WPA2 handshake included: kpi_wifi_join() in host_wifi.h. For NT the card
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

static char *option_network, *option_password;
module_param_named(wifi_network, option_network, charp, 0);
module_param_named(wifi_password, option_password, charp, 0);

enum { RESTING, SEARCHING, JOINING, SHAKING, ON };
static struct {
	void *kpi;
	struct mutex lock;
	struct delayed_work step;
	struct work_struct eapol_job;
	struct sk_buff_head eapol;
	int state, why, code;
	bool wpa, open;
	u8 name[33], name_length;       /* 0: none wanted */
	u8 pmk[32], us[6], nonce[32], tk_in_use[16];
	struct wpa_ptk ptk;
	bool have_ptk;
	u64 counter;
	bool counted;
	struct kpi_wifi_network best;
	u32 group;
	u8 ours[22];                    /* our RSN element */
	u8 theirs[64]; int theirs_length; /* the one in the access point's beacon */
} j;

static void later(int ms) { mod_delayed_work(system_wq, &j.step, msecs_to_jiffies(ms)); }

/* ---- Choosing ---- */

/* What of the access point's RSN element can we do? 0: nothing */
static bool read_rsn(const u8 *e, int n, u32 *group)
{
	const u8 *end = e + n;
	bool ccmp = false, psk = false;
	int i;
	if (n < 8 || get_unaligned_le16(e) != 1) return false;
	*group = get_unaligned_be32(e + 2);
	e += 6;
	i = get_unaligned_le16(e);
	for (e += 2; i-- > 0; e += 4) { if (end - e < 4) return false; if (get_unaligned_be32(e) == KPI_CIPHER_CCMP) ccmp = true; }
	if (end - e < 2) return false;
	i = get_unaligned_le16(e);
	for (e += 2; i-- > 0; e += 4) { if (end - e < 4) return false; if (get_unaligned_be32(e) == KPI_AKM_PSK) psk = true; }
	if (end - e >= 2 && get_unaligned_le16(e) & BIT(6)) return false; /* insists on protected management frames */
	return ccmp && psk && (*group == KPI_CIPHER_CCMP || *group == KPI_CIPHER_TKIP);
}
static BORDER int look(void *ctx, const struct kpi_wifi_network *n)
{
	const struct element *rsn;
	u32 group = 0;

	if (n->name_length != j.name_length || memcmp(n->name, j.name, n->name_length)) return 0;
	if (n->heard_ms_ago > 15000) return 0;
	rsn = cfg80211_find_elem(WLAN_EID_RSN, n->elements, n->elements_length);
	if (j.wpa ? !rsn || rsn->datalen + 2 > sizeof(j.theirs) || !read_rsn(rsn->data, rsn->datalen, &group) : !!(n->capability & WLAN_CAPABILITY_PRIVACY)) {
		printk("graft: %pM has the right name, but %s\n", n->bssid, j.wpa ? "no WPA2 with a password that we can do" : "it wants a password");
		j.why = KPI_WHY_CANT;
		return 0;
	}
	if (j.best.mhz && j.best.signal_mbm >= n->signal_mbm) return 0;
	j.best = *n;
	j.best.elements = NULL;
	j.group = group;
	if (j.wpa) { j.theirs_length = rsn->datalen + 2; memcpy(j.theirs, rsn, j.theirs_length); }
	return 0;
}
static void join_best(void)
{
	static const u8 rsn[] = { WLAN_EID_RSN, 20, 1, 0, 0, 0, 0, 0, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 2, 0, 0 };
	struct kpi_wifi_join w = { .name_length = j.best.name_length, .bssid_fixed = 1, .mhz = j.best.mhz };
	memcpy(w.name, j.best.name, 32);
	memcpy(w.bssid, j.best.bssid, 6);
	if (j.wpa) {
		memcpy(j.ours, rsn, sizeof(rsn));
		put_unaligned_be32(j.group, j.ours + 4);
		w.privacy = 1;
		w.pairwise = KPI_CIPHER_CCMP;
		w.group = j.group;
		w.akm = KPI_AKM_PSK;
		w.elements = j.ours;
		w.elements_length = sizeof(rsn);
	}
	j.have_ptk = j.counted = false;
	memset(j.tk_in_use, 0, 16);
	j.state = JOINING;
	printk("graft: joining %pM on channel %d\n", w.bssid, j.best.channel);
	later(kpi_wifi_connect(j.kpi, &w) ? 5000 : 20000);
}
static void step(struct work_struct *work)
{
	mutex_lock(&j.lock);
	if (j.kpi && j.name_length && j.state != ON) {
		if (j.state == SHAKING) j.why = KPI_WHY_WRONG_PASSWORD; /* the access point fell silent after our signature */
		if (j.state != RESTING && j.state != SEARCHING) kpi_wifi_disconnect(j.kpi, 0); /* it took too long */
		j.state = SEARCHING;
		if (kpi_wifi_scan(j.kpi, j.name, j.name_length, 0)) later(3000); else later(30000);
	}
	mutex_unlock(&j.lock);
}

/* ---- The four-way handshake ---- */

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
	k->info = cpu_to_be16(info | EK_MIC | 2);
	k->counter = q->counter;
	if (nonce) memcpy(k->nonce, nonce, 32);
	k->data_length = cpu_to_be16(n);
	if (n) memcpy(k->data, data, n);
	wpa_mic(j.ptk.kck, k, all, k->mic);
	graft_net_xmit(j.kpi, s);
}
static int group_key(const struct eapol_key *k, const u8 *d, int n)
{
	struct kpi_wifi_key g = { .cipher = j.group };
	u8 key[32];
	while (n >= 2 && n >= 2 + d[1]) { /* 00-0F-AC-1 holds the group key */
		int l = d[1] + 2;
		if (d[0] == WLAN_EID_VENDOR_SPECIFIC && d[1] >= 6 + 16 && d[1] <= 6 + 32 && get_unaligned_be32(d + 2) == 0x000FAC01) {
			g.index = d[6] & 3;
			g.length = d[1] - 6;
			if (g.length != (j.group == KPI_CIPHER_TKIP ? 32 : 16)) return -EINVAL;
			memcpy(key, d + 8, g.length);
			if (g.length == 32) { memcpy(key + 16, d + 8 + 24, 8); memcpy(key + 24, d + 8 + 16, 8); } /* Linux keeps the two halves the other way around */
			g.key = key;
			memcpy(g.received, k->rsc, 6);
			l = kpi_wifi_set_key(j.kpi, &g);
			memzero_explicit(key, sizeof(key));
			return l;
		}
		d += l;
		n -= l;
	}
	return -ENOENT;
}
static void eapol(const struct eapol_key *k, int n)
{
	u16 info = be16_to_cpu(k->info);
	int data = be16_to_cpu(k->data_length), err;
	struct wpa_ptk fresh;
	u8 mic[16], *plain;

	if (n < sizeof(*k) + data || k->type != 3 || k->kind != 2 || (info & EK_VERSION) != 2 || !(info & EK_ACK) || info & (EK_ERROR | EK_REQUEST)) return;
	n = sizeof(*k) + data;
	if (j.counted && be64_to_cpu(k->counter) <= j.counter) return; /* an old frame, sent once more by somebody */

	if (info & EK_PAIRWISE && !(info & EK_MIC)) { /* message 1. Nothing proves where it's from, so nothing is kept but a try */
		get_random_bytes(j.nonce, 32);
		wpa_ptk(j.pmk, j.best.bssid, j.us, k->nonce, j.nonce, &j.ptk);
		j.have_ptk = true;
		answer(k, EK_PAIRWISE, j.nonce, j.ours, sizeof(j.ours));
		return;
	}
	if (!(info & EK_MIC) || !j.have_ptk) return;
	wpa_mic(j.ptk.kck, k, n, mic);
	if (crypto_memneq(mic, k->mic, 16)) { printk("graft: a handshake frame with a wrong signature, dropped\n"); return; }
	j.counter = be64_to_cpu(k->counter);
	j.counted = true;
	if (!(info & EK_ENCRYPTED) || data < 24 || !(plain = kmalloc(data, GFP_KERNEL))) return;
	if (aes_unwrap(j.ptk.kek, k->data, data, plain)) { kfree(plain); return; }
	data -= 8;

	if (info & EK_PAIRWISE) { /* message 3 */
		const struct element *rsn = cfg80211_find_elem(WLAN_EID_RSN, plain, data);
		/* The nonce has to be the one from message 1, and the network's abilities the ones it shouted about */
		wpa_ptk(j.pmk, j.best.bssid, j.us, k->nonce, j.nonce, &fresh);
		if (memcmp(&fresh, &j.ptk, sizeof(fresh)) || !rsn || rsn->datalen + 2 != j.theirs_length || memcmp(rsn, j.theirs, j.theirs_length)) {
			printk("graft: the handshake doesn't fit the network's beacon, leaving\n");
			kpi_wifi_disconnect(j.kpi, WLAN_REASON_IE_DIFFERENT);
		} else {
			answer(k, EK_PAIRWISE | EK_SECURE, NULL, NULL, 0);
			err = 0;
			if (memcmp(j.tk_in_use, j.ptk.tk, 16)) { /* never the same key twice, or its counters would start over */
				struct kpi_wifi_key p = { .pairwise = 1, .cipher = KPI_CIPHER_CCMP, .key = j.ptk.tk, .length = 16 };
				memcpy(p.peer, j.best.bssid, 6);
				err = kpi_wifi_set_key(j.kpi, &p);
				if (!err) { memcpy(j.tk_in_use, j.ptk.tk, 16); err = group_key(k, plain, data); }
			}
			if (!err) err = kpi_wifi_port_open(j.kpi, 1);
			if (err) { printk("graft: the keys didn't go in: %d\n", err); kpi_wifi_disconnect(j.kpi, 0); }
			else if (j.state != ON) {
				printk("graft: on the network, encrypted\n");
				j.state = ON;
				j.why = j.code = 0;
				j.open = true;
				graft_net_link_again(j.kpi);
			}
		}
	} else if (j.state == ON && !group_key(k, plain, data)) answer(k, EK_SECURE, NULL, NULL, 0); /* a new group key, every hour or so */
	memzero_explicit(plain, data);
	kfree(plain);
	memzero_explicit(&fresh, sizeof(fresh));
}
static void eapol_work(struct work_struct *w)
{
	struct sk_buff *s;
	while ((s = skb_dequeue(&j.eapol))) {
		mutex_lock(&j.lock);
		if (j.kpi && j.state >= JOINING && !memcmp(eth_hdr(s)->h_source, j.best.bssid, 6)) eapol((void *)s->data, s->len);
		mutex_unlock(&j.lock);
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
	mutex_lock(&j.lock);
	if (j.kpi == kpi) {
		if (j.state > SEARCHING) kpi_wifi_disconnect(kpi, 0);
		memset(j.name, 0, sizeof(j.name));
		memcpy(j.name, name, n);
		j.name_length = n;
		j.wpa = wpa;
		memcpy(j.pmk, pmk, 32);
		j.open = j.have_ptk = false;
		j.state = RESTING;
		j.why = j.code = 0;
		later(300);
		err = 0;
	}
	mutex_unlock(&j.lock);
	memzero_explicit(pmk, sizeof(pmk));
	graft_net_link_again(kpi);
	return err;
}
static void forget(void) { j.name_length = 0; j.state = RESTING; j.open = j.have_ptk = false; memzero_explicit(j.pmk, sizeof(j.pmk)); memzero_explicit(&j.ptk, sizeof(j.ptk)); }
BORDER void kpi_wifi_leave(void *kpi)
{
	mutex_lock(&j.lock);
	if (j.kpi == kpi) {
		if (j.state > SEARCHING) kpi_wifi_disconnect(kpi, 0);
		forget();
		cancel_delayed_work(&j.step);
		graft_net_link_again(kpi);
	}
	mutex_unlock(&j.lock);
}
BORDER void kpi_wifi_joining(void *kpi, struct kpi_wifi_joining *o)
{
	memset(o, 0, sizeof(*o));
	mutex_lock(&j.lock);
	if (j.kpi == kpi) {
		o->state = j.state;
		o->why = j.why;
		o->code = j.code;
		o->name_length = j.name_length;
		memcpy(o->name, j.name, 32);
	}
	mutex_unlock(&j.lock);
}

void graft_net_opened(void *kpi)
{
	struct kpi_net_state st;
	kpi_net_state(kpi, &st);
	mutex_lock(&j.lock);
	if (!j.kpi) { j.kpi = kpi; memcpy(j.us, st.mac, 6); j.state = RESTING; }
	mutex_unlock(&j.lock);
	if (option_network && kpi_wifi_join(kpi, option_network, strlen(option_network), option_password)) printk("graft: this name or password can't be right (8 to 63 characters)\n");
}
void graft_net_closing(void *kpi)
{
	mutex_lock(&j.lock);
	if (j.kpi != kpi) { mutex_unlock(&j.lock); return; }
	j.kpi = NULL;
	forget();
	mutex_unlock(&j.lock);
	cancel_delayed_work_sync(&j.step);
	cancel_work_sync(&j.eapol_job);
	skb_queue_purge(&j.eapol);
}
void graft_wifi_event(void *kpi, const struct host_wifi_event *e)
{
	mutex_lock(&j.lock);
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
		if (j.state != JOINING) break;
		j.state = j.wpa ? SHAKING : ON;
		if (!j.wpa) j.why = j.code = 0;
		if (j.wpa) { later(10000); break; }
		cancel_delayed_work(&j.step);
		printk("graft: on the network, open for everybody to listen\n");
		j.open = true;
		graft_net_link_again(kpi);
		break;
	case HOST_WIFI_REFUSED:
	case HOST_WIFI_LEFT:
		printk("graft: %s (%d)\n", e->kind == HOST_WIFI_LEFT ? "off the network" : "the access point said no", e->status);
		if (j.state <= SEARCHING) break; /* the end of what we left ourselves */
		j.code = e->status;
		if (e->kind == HOST_WIFI_REFUSED) j.why = KPI_WHY_REFUSED;
		else j.why = j.state == SHAKING ? KPI_WHY_WRONG_PASSWORD : KPI_WHY_LOST;
		j.open = j.have_ptk = false;
		j.state = RESTING;
		later(3000);
		graft_net_link_again(kpi);
		break;
	}
out:
	mutex_unlock(&j.lock);
}
static int __init join_start(void)
{
	mutex_init(&j.lock);
	INIT_DELAYED_WORK(&j.step, step);
	INIT_WORK(&j.eapol_job, eapol_work);
	skb_queue_head_init(&j.eapol);
	return 0;
}
core_initcall(join_start);
