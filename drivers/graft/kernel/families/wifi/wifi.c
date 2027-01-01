// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     The Linux half of host_wifi.h: scan, join, keys, state. Commands go the way a Linux program would send
 *              them (netlink.c), so the checks of net/wireless/nl80211.c hold here too. Only looking happens directly.
 */
#include <linux/rtnetlink.h>
#include <linux/etherdevice.h>
#include <linux/ieee80211.h>
#include <net/cfg80211.h>
#include <graft/host_wifi.h>
#include <graft/nl80211.h>
#include <graft/sae.h>
#include "net/wireless/core.h"
#include "net/wireless/rdev-ops.h"

#define DEV(kpi) graft_net_device(kpi)
#define PUT(x) do { if (x) { nlmsg_free(s); return -EMSGSIZE; } } while (0)

/* The device with everything about it held still, or NULL */
static struct cfg80211_registered_device *hold(void *kpi, struct net_device **d)
{
	struct cfg80211_registered_device *r;
	rtnl_lock();
	*d = DEV(kpi);
	if (!*d || !(*d)->ieee80211_ptr) { rtnl_unlock(); return NULL; }
	r = wiphy_to_rdev((*d)->ieee80211_ptr->wiphy);
	wiphy_lock(&r->wiphy);
	return r;
}
static void let_go(struct cfg80211_registered_device *r) { wiphy_unlock(&r->wiphy); rtnl_unlock(); }
static struct cfg80211_bss *now_on(struct net_device *d)
{
	struct wireless_dev *w = d->ieee80211_ptr;
	return w->connected && w->links[0].client.current_bss ? &w->links[0].client.current_bss->pub : NULL;
}

BORDER int kpi_wifi_card(void *kpi, struct kpi_wifi_card *o)
{
	struct net_device *d;
	struct cfg80211_registered_device *r;
	const struct ieee80211_regdomain *reg;
	int b, i;

	memset(o, 0, sizeof(*o));
	o->version = KPI_WIFI_VERSION;
	r = hold(kpi, &d);
	if (!r) return -ENODEV;
	strscpy(o->chip, wiphy_dev(&r->wiphy) ? dev_driver_string(wiphy_dev(&r->wiphy)) : "", sizeof(o->chip));
	for (b = 0; b < NUM_NL80211_BANDS; b++) {
		struct ieee80211_supported_band *s = r->wiphy.bands[b];
		const struct ieee80211_sband_iftype_data *more;
		if (!s) continue;
		if (b == NL80211_BAND_2GHZ) o->band_2ghz = 1;
		if (b == NL80211_BAND_5GHZ) o->band_5ghz = 1;
		if (b == NL80211_BAND_6GHZ) o->band_6ghz = 1;
		o->ht |= s->ht_cap.ht_supported;
		o->vht |= s->vht_cap.vht_supported;
		more = ieee80211_get_sband_iftype_data(s, NL80211_IFTYPE_STATION);
		if (more) { o->he |= more->he_cap.has_he; o->eht |= more->eht_cap.has_eht; }
		for (i = 0; i < 4; i++) if (s->ht_cap.mcs.rx_mask[i]) o->streams = max_t(u32, o->streams, i + 1);
		for (i = 0; i < s->n_channels && o->channel_count < ARRAY_SIZE(o->channels); i++) {
			struct ieee80211_channel *c = &s->channels[i];
			o->channels[o->channel_count].number = ieee80211_frequency_to_channel(c->center_freq);
			o->channels[o->channel_count].mhz = c->center_freq;
			o->channels[o->channel_count].off = !!(c->flags & IEEE80211_CHAN_DISABLED);
			o->channels[o->channel_count++].listen_only = !!(c->flags & (IEEE80211_CHAN_NO_IR | IEEE80211_CHAN_RADAR));
		}
	}
	if (!o->streams) o->streams = 1;
	for (i = 0; i < r->wiphy.n_cipher_suites && i < ARRAY_SIZE(o->ciphers); i++) o->ciphers[o->cipher_count++] = r->wiphy.cipher_suites[i];
	o->scan_names = r->wiphy.max_scan_ssids;
	rcu_read_lock();
	reg = rcu_dereference(r->wiphy.regd) ?: rcu_dereference(cfg80211_regdomain);
	if (reg) memcpy(o->country, reg->alpha2, 2);
	rcu_read_unlock();
	let_go(r);
	return 0;
}

/* ---- Finding networks ---- */

BORDER int kpi_wifi_scan(void *kpi, const h_u8 *name, h_u32 n, h_u32 mhz)
{
	struct sk_buff *s = nl_new(NL80211_CMD_TRIGGER_SCAN, DEV(kpi));
	struct nlattr *list;
	if (!s) return -ENODEV;
	if (n > IEEE80211_MAX_SSID_LEN) { nlmsg_free(s); return -EINVAL; }
	/* The empty name asks everybody */
	list = nla_nest_start(s, NL80211_ATTR_SCAN_SSIDS);
	PUT(!list || (name && n && nla_put(s, 1, n, name)) || nla_put(s, 2, 0, NULL));
	nla_nest_end(s, list);
	if (mhz) {
		list = nla_nest_start(s, NL80211_ATTR_SCAN_FREQUENCIES);
		PUT(!list || nla_put_u32(s, 1, mhz));
		nla_nest_end(s, list);
	}
	return nl_do(s);
}
BORDER void kpi_wifi_scan_stop(void *kpi) { struct sk_buff *s = nl_new(NL80211_CMD_ABORT_SCAN, DEV(kpi)); if (s) nl_do(s); }

struct heard { struct list_head link; struct kpi_wifi_network n; u8 elements[]; };
struct hearing { struct list_head list; struct cfg80211_bss *mine; };
static void hear(struct wiphy *w, struct cfg80211_bss *b, void *data)
{
	struct hearing *h = data;
	const struct cfg80211_bss_ies *ies;
	const struct element *name;
	struct heard *one;

	rcu_read_lock();
	ies = rcu_dereference(b->ies);
	one = kzalloc(sizeof(*one) + ies->len, GFP_ATOMIC);
	if (one) {
		memcpy(one->elements, ies->data, ies->len);
		one->n.elements = one->elements;
		one->n.elements_length = ies->len;
		one->n.timestamp = ies->tsf;
		name = ieee80211_bss_get_elem(b, WLAN_EID_SSID);
		if (name && name->datalen <= 32 && memchr_inv(name->data, 0, name->datalen)) {
			one->n.name_length = name->datalen;
			memcpy(one->n.name, name->data, name->datalen);
		}
		memcpy(one->n.bssid, b->bssid, ETH_ALEN);
		one->n.mhz = b->channel->center_freq;
		one->n.channel = ieee80211_frequency_to_channel(b->channel->center_freq);
		one->n.signal_mbm = w->signal_type == CFG80211_SIGNAL_TYPE_MBM ? b->signal : 0;
		one->n.beacon_interval = b->beacon_interval;
		one->n.capability = b->capability;
		one->n.heard_ms_ago = jiffies_to_msecs(jiffies - bss_from_pub(b)->ts);
		one->n.connected = b == h->mine;
		list_add_tail(&one->link, &h->list);
	}
	rcu_read_unlock();
}
BORDER int kpi_wifi_networks(void *kpi, kpi_wifi_network_fn each, void *ctx)
{
	struct net_device *d;
	struct cfg80211_registered_device *r = hold(kpi, &d);
	struct hearing h = { LIST_HEAD_INIT(h.list) };
	struct heard *one, *next;
	int shown = 0, stop = 0;

	if (!r) return -ENODEV;
	h.mine = now_on(d);
	cfg80211_bss_iter(&r->wiphy, NULL, hear, &h);
	let_go(r);
	list_for_each_entry_safe(one, next, &h.list, link) {
		if (!stop) { stop = each(ctx, &one->n); shown++; }
		kfree(one);
	}
	return shown;
}
BORDER void kpi_wifi_forget(void *kpi)
{
	struct net_device *d;
	struct cfg80211_registered_device *r = hold(kpi, &d);
	if (r) { cfg80211_bss_flush(&r->wiphy); let_go(r); }
}

/* ---- Joining ---- */

/* Three kinds of drivers: the common kind leaves WPA3's letters to join.c. A card with a whole Wi-Fi of its own (brcmfmac) either
 * does WPA3 alone, letters and handshake, or can't do it at all. */
int graft_wifi_wpa3(void *kpi)
{
	struct net_device *d;
	struct cfg80211_registered_device *r = hold(kpi, &d);
	int how;
	if (!r) return GRAFT_WPA3_NO;
	how = r->ops->auth ? GRAFT_WPA3_OURS : wiphy_ext_feature_isset(&r->wiphy, NL80211_EXT_FEATURE_SAE_OFFLOAD) ? GRAFT_WPA3_THEIRS : GRAFT_WPA3_NO;
	let_go(r);
	return how;
}
int graft_wifi_wpa3_theirs(void *kpi, const struct kpi_wifi_join *j, const char *password)
{
	struct sk_buff *s = nl_new(NL80211_CMD_CONNECT, DEV(kpi));
	if (!s) return -ENODEV;
	PUT(nla_put(s, NL80211_ATTR_SSID, j->name_length, j->name) || nla_put(s, NL80211_ATTR_MAC, ETH_ALEN, j->bssid) || nla_put_u32(s, NL80211_ATTR_WIPHY_FREQ, j->mhz) ||
	    nla_put_u32(s, NL80211_ATTR_AUTH_TYPE, NL80211_AUTHTYPE_SAE) || nla_put(s, NL80211_ATTR_SAE_PASSWORD, strlen(password), password) ||
	    nla_put(s, NL80211_ATTR_IE, j->elements_length, j->elements) || nla_put_flag(s, NL80211_ATTR_PRIVACY) ||
	    nla_put_u32(s, NL80211_ATTR_CIPHER_SUITES_PAIRWISE, j->pairwise) || nla_put_u32(s, NL80211_ATTR_CIPHER_SUITE_GROUP, j->group) ||
	    nla_put_u32(s, NL80211_ATTR_AKM_SUITES, KPI_AKM_SAE) || nla_put_u32(s, NL80211_ATTR_WPA_VERSIONS, NL80211_WPA_VERSION_3) ||
	    nla_put_u32(s, NL80211_ATTR_USE_MFP, NL80211_MFP_REQUIRED));
	return nl_do(s);
}

BORDER int kpi_wifi_connect(void *kpi, const struct kpi_wifi_join *j)
{
	struct sk_buff *s;
	bool wpa1 = j->akm >> 8 == 0x0050F2;

	if (j->akm == KPI_AKM_SAE || j->wep_length || j->shared_key) return -EOPNOTSUPP;
	if (!j->name_length || j->name_length > 32) return -EINVAL;
	s = nl_new(NL80211_CMD_CONNECT, DEV(kpi));
	if (!s) return -ENODEV;
	PUT(nla_put(s, NL80211_ATTR_SSID, j->name_length, j->name) || nla_put_u32(s, NL80211_ATTR_AUTH_TYPE, NL80211_AUTHTYPE_OPEN_SYSTEM));
	PUT((j->bssid_fixed && nla_put(s, NL80211_ATTR_MAC, ETH_ALEN, j->bssid)) || (j->mhz && nla_put_u32(s, NL80211_ATTR_WIPHY_FREQ, j->mhz)));
	PUT(j->elements_length && nla_put(s, NL80211_ATTR_IE, j->elements_length, j->elements));
	PUT(j->privacy && nla_put_flag(s, NL80211_ATTR_PRIVACY));
	PUT((j->pairwise && nla_put_u32(s, NL80211_ATTR_CIPHER_SUITES_PAIRWISE, j->pairwise)) || (j->group && nla_put_u32(s, NL80211_ATTR_CIPHER_SUITE_GROUP, j->group)));
	if (j->akm) /* the port stays shut until kpi_wifi_port_open() */
		PUT(nla_put_u32(s, NL80211_ATTR_AKM_SUITES, j->akm) || nla_put_flag(s, NL80211_ATTR_CONTROL_PORT) ||
		    nla_put_u32(s, NL80211_ATTR_WPA_VERSIONS, wpa1 ? NL80211_WPA_VERSION_1 : NL80211_WPA_VERSION_2));
	/* "If both can" is for whoever wrote the RSN element: it is on when the element says so */
	PUT(j->protect_management && nla_put_u32(s, NL80211_ATTR_USE_MFP, NL80211_MFP_REQUIRED));
	return nl_do(s);
}
/* WPA3 takes signing on apart: join.c exchanges the letters of SAE, then asks to be let in */
static int name_it(struct sk_buff *s, const struct kpi_wifi_join *j)
{
	static const u8 knows[] = { BSS_MEMBERSHIP_SELECTOR_SAE_H2E }; /* some networks let nobody in who doesn't say this */
	PUT(nla_put(s, NL80211_ATTR_SSID, j->name_length, j->name) || nla_put(s, NL80211_ATTR_MAC, ETH_ALEN, j->bssid) || nla_put_u32(s, NL80211_ATTR_WIPHY_FREQ, j->mhz) ||
	    nla_put(s, NL80211_ATTR_SUPPORTED_SELECTORS, sizeof(knows), knows));
	return 0;
}
int graft_wifi_letter(void *kpi, const struct kpi_wifi_join *j, u16 number, u16 status, const u8 *text, int n)
{
	struct sk_buff *s = nl_new(NL80211_CMD_AUTHENTICATE, DEV(kpi));
	struct nlattr *a;
	int err;
	if (!s) return -ENODEV;
	err = name_it(s, j);
	if (err) return err;
	PUT(nla_put_u32(s, NL80211_ATTR_AUTH_TYPE, NL80211_AUTHTYPE_SAE));
	a = nla_reserve(s, NL80211_ATTR_AUTH_DATA, 4 + n);
	PUT(!a);
	put_unaligned_le16(number, nla_data(a));
	put_unaligned_le16(status, nla_data(a) + 2);
	memcpy(nla_data(a) + 4, text, n);
	return nl_do(s);
}
int graft_wifi_let_me_in(void *kpi, const struct kpi_wifi_join *j)
{
	struct sk_buff *s = nl_new(NL80211_CMD_ASSOCIATE, DEV(kpi));
	int err;
	if (!s) return -ENODEV;
	err = name_it(s, j);
	if (err) return err;
	PUT(nla_put(s, NL80211_ATTR_IE, j->elements_length, j->elements) || nla_put_flag(s, NL80211_ATTR_PRIVACY) || nla_put_flag(s, NL80211_ATTR_CONTROL_PORT) ||
	    nla_put_u32(s, NL80211_ATTR_CIPHER_SUITES_PAIRWISE, j->pairwise) || nla_put_u32(s, NL80211_ATTR_CIPHER_SUITE_GROUP, j->group) ||
	    nla_put_u32(s, NL80211_ATTR_AKM_SUITES, j->akm) || nla_put_u32(s, NL80211_ATTR_WPA_VERSIONS, NL80211_WPA_VERSION_2) ||
	    (j->protect_management && nla_put_u32(s, NL80211_ATTR_USE_MFP, NL80211_MFP_REQUIRED)));
	return nl_do(s);
}
bool graft_wifi_can(void *kpi, u32 cipher)
{
	struct net_device *d;
	struct cfg80211_registered_device *r = hold(kpi, &d);
	bool can = false;
	int i;
	if (!r) return false;
	for (i = 0; i < r->wiphy.n_cipher_suites; i++) can |= r->wiphy.cipher_suites[i] == cipher;
	let_go(r);
	return can;
}
BORDER int kpi_wifi_disconnect(void *kpi, h_u16 reason)
{
	struct sk_buff *s = nl_new(NL80211_CMD_DISCONNECT, DEV(kpi));
	if (!s) return -ENODEV;
	PUT(nla_put_u16(s, NL80211_ATTR_REASON_CODE, reason ?: WLAN_REASON_DEAUTH_LEAVING));
	return nl_do(s);
}
/* A frame of the handshake, without encryption whatever keys are in by the time the card gets to it. 0: it's on its way */
int graft_wifi_say_plain(void *kpi, const u8 *to, const void *frame, int n)
{
	struct sk_buff *s = nl_new(NL80211_CMD_CONTROL_PORT_FRAME, DEV(kpi));
	if (!s) return -ENODEV;
	PUT(nla_put(s, NL80211_ATTR_FRAME, n, frame) || nla_put(s, NL80211_ATTR_MAC, ETH_ALEN, to) ||
	    nla_put_u16(s, NL80211_ATTR_CONTROL_PORT_ETHERTYPE, ETH_P_PAE) || nla_put_flag(s, NL80211_ATTR_CONTROL_PORT_NO_ENCRYPT) ||
	    nla_put_flag(s, NL80211_ATTR_DONT_WAIT_FOR_ACK));
	return nl_do(s);
}
BORDER int kpi_wifi_set_key(void *kpi, const struct kpi_wifi_key *k)
{
	struct sk_buff *s = nl_new(NL80211_CMD_NEW_KEY, DEV(kpi));
	struct nlattr *key;
	if (!s) return -ENODEV;
	PUT(k->pairwise && nla_put(s, NL80211_ATTR_MAC, ETH_ALEN, k->peer));
	key = nla_nest_start(s, NL80211_ATTR_KEY);
	PUT(!key || nla_put(s, NL80211_KEY_DATA, k->length, k->key) || nla_put_u32(s, NL80211_KEY_CIPHER, k->cipher) || nla_put_u8(s, NL80211_KEY_IDX, k->index));
	PUT(!k->pairwise && nla_put(s, NL80211_KEY_SEQ, 6, k->received));
	nla_nest_end(s, key);
	return nl_do(s);
}
BORDER int kpi_wifi_drop_key(void *kpi, int pairwise, const h_u8 *peer, h_u8 index)
{
	struct sk_buff *s = nl_new(NL80211_CMD_DEL_KEY, DEV(kpi));
	struct nlattr *key;
	if (!s) return -ENODEV;
	PUT(pairwise && nla_put(s, NL80211_ATTR_MAC, ETH_ALEN, peer));
	key = nla_nest_start(s, NL80211_ATTR_KEY);
	PUT(!key || nla_put_u8(s, NL80211_KEY_IDX, index));
	nla_nest_end(s, key);
	return nl_do(s);
}
BORDER int kpi_wifi_port_open(void *kpi, int open)
{
	struct nl80211_sta_flag_update f = { BIT(NL80211_STA_FLAG_AUTHORIZED), open ? BIT(NL80211_STA_FLAG_AUTHORIZED) : 0 };
	struct net_device *d;
	struct cfg80211_registered_device *r = hold(kpi, &d);
	struct cfg80211_bss *b;
	struct sk_buff *s;
	u8 ap[ETH_ALEN];

	if (!r) return -ENODEV;
	b = now_on(d);
	if (b) memcpy(ap, b->bssid, ETH_ALEN);
	let_go(r);
	if (!b) return -ENOTCONN;
	s = nl_new(NL80211_CMD_SET_STATION, d);
	if (!s) return -ENOMEM;
	PUT(nla_put(s, NL80211_ATTR_MAC, ETH_ALEN, ap) || nla_put(s, NL80211_ATTR_STA_FLAGS2, sizeof(f), &f));
	return nl_do(s);
}

/* ---- While connected ---- */

BORDER int kpi_wifi_link(void *kpi, struct kpi_wifi_link *o)
{
	struct net_device *d;
	struct cfg80211_registered_device *r = hold(kpi, &d);
	struct station_info *i;
	struct cfg80211_bss *b;

	memset(o, 0, sizeof(*o));
	if (!r) return -ENODEV;
	b = now_on(d);
	i = b ? kzalloc(sizeof(*i), GFP_KERNEL) : NULL;
	if (i) {
		o->connected = 1;
		memcpy(o->bssid, b->bssid, ETH_ALEN);
		o->mhz = b->channel->center_freq;
		o->channel = ieee80211_frequency_to_channel(o->mhz);
		if (r->ops->get_station && !rdev_get_station(r, d->ieee80211_ptr, b->bssid, i)) {
			o->port_open = !!(i->sta_flags.set & BIT(NL80211_STA_FLAG_AUTHORIZED));
			o->signal_dbm = i->signal;
			if (i->filled & BIT_ULL(NL80211_STA_INFO_TX_BITRATE)) o->send_kbps = cfg80211_calculate_bitrate(&i->txrate) * 100;
			if (i->filled & BIT_ULL(NL80211_STA_INFO_RX_BITRATE)) o->receive_kbps = cfg80211_calculate_bitrate(&i->rxrate) * 100;
			o->sent = i->tx_packets;
			o->received = i->rx_packets;
			o->retries = i->tx_retries;
			o->failed = i->tx_failed;
			cfg80211_sinfo_release_content(i);
		}
		kfree(i);
	}
	let_go(r);
	return 0;
}
BORDER int kpi_wifi_radio(void *kpi, int on)
{
	struct host_wifi_event e = { .kind = HOST_WIFI_RADIO, .status = !!on };
	struct net_device *d = DEV(kpi);
	void *host = graft_net_host(d);
	int err = 0;
	if (on) err = kpi_net_open(kpi); else kpi_net_stop(kpi);
	if (!err && host) host_wifi_event(host, &e);
	return err;
}
BORDER int kpi_wifi_power_save(void *kpi, int on)
{
	struct sk_buff *s = nl_new(NL80211_CMD_SET_POWER_SAVE, DEV(kpi));
	if (!s) return -ENODEV;
	PUT(nla_put_u32(s, NL80211_ATTR_PS_STATE, on ? NL80211_PS_ENABLED : NL80211_PS_DISABLED));
	return nl_do(s);
}
BORDER int kpi_wifi_country(void *kpi, const char *cc)
{
	struct sk_buff *s = nl_new(NL80211_CMD_REQ_SET_REG, NULL);
	char two[3] = { cc[0], cc[1] };
	if (!s) return -ENODEV;
	PUT(nla_put_string(s, NL80211_ATTR_REG_ALPHA2, two));
	return nl_do(s);
}

/* ---- What Linux tells its programs, for NT ---- */

void __weak graft_wifi_event(void *kpi, const struct host_wifi_event *e) { } /* join.c listens too */
void __weak graft_wifi_heard_letter(void *kpi, const u8 *from, int number, int status, const u8 *text, int n) { }

static void heard_event(u8 cmd, struct nlattr **a)
{
	struct host_wifi_event e = {};
	struct net_device *same, *d = a[NL80211_ATTR_IFINDEX] ? dev_get_by_index(&init_net, nla_get_u32(a[NL80211_ATTR_IFINDEX])) : NULL;
	void *host = graft_net_host(d);
	struct cfg80211_registered_device *r;
	struct cfg80211_bss *b;

	if (!host) { dev_put(d); return; }
	if (a[NL80211_ATTR_MAC]) memcpy(e.bssid, nla_data(a[NL80211_ATTR_MAC]), ETH_ALEN);
	switch (cmd) {
	case NL80211_CMD_AUTHENTICATE:
		if (a[NL80211_ATTR_TIMED_OUT]) graft_wifi_heard_letter(graft_net_card(d), e.bssid, 0, 0, NULL, 0);
		else if (a[NL80211_ATTR_FRAME] && nla_len(a[NL80211_ATTR_FRAME]) >= 30) {
			const struct ieee80211_mgmt *m = nla_data(a[NL80211_ATTR_FRAME]);
			if (le16_to_cpu(m->u.auth.auth_alg) == WLAN_AUTH_SAE)
				graft_wifi_heard_letter(graft_net_card(d), m->bssid, le16_to_cpu(m->u.auth.auth_transaction), le16_to_cpu(m->u.auth.status_code), m->u.auth.variable, nla_len(a[NL80211_ATTR_FRAME]) - 30);
		}
		break;
	case NL80211_CMD_NEW_SCAN_RESULTS: e.kind = HOST_WIFI_SCANNED; break;
	case NL80211_CMD_SCAN_ABORTED: e.kind = HOST_WIFI_SCANNED; e.status = 1; break;
	case NL80211_CMD_CONNECT:
	case NL80211_CMD_ROAM:
		e.kind = HOST_WIFI_CONNECTED;
		e.status = a[NL80211_ATTR_STATUS_CODE] ? nla_get_u16(a[NL80211_ATTR_STATUS_CODE]) : 0;
		if (e.status) e.kind = HOST_WIFI_REFUSED;
		if (a[NL80211_ATTR_TIMED_OUT]) e.status = 0;
		if (a[NL80211_ATTR_REQ_IE]) { e.sent = nla_data(a[NL80211_ATTR_REQ_IE]); e.sent_length = nla_len(a[NL80211_ATTR_REQ_IE]); }
		if (a[NL80211_ATTR_RESP_IE]) { e.answer = nla_data(a[NL80211_ATTR_RESP_IE]); e.answer_length = nla_len(a[NL80211_ATTR_RESP_IE]); }
		r = hold(graft_net_card(d), &same);
		if (r) { b = now_on(d); if (b) e.mhz = b->channel->center_freq; let_go(r); }
		break;
	case NL80211_CMD_DISCONNECT:
		e.kind = HOST_WIFI_LEFT;
		e.status = a[NL80211_ATTR_REASON_CODE] ? nla_get_u16(a[NL80211_ATTR_REASON_CODE]) : 0;
		e.by_peer = !!a[NL80211_ATTR_DISCONNECTED_BY_AP];
		break;
	case NL80211_CMD_MICHAEL_MIC_FAILURE:
		e.kind = HOST_WIFI_BAD_MIC;
		e.pairwise = a[NL80211_ATTR_KEY_TYPE] && nla_get_u32(a[NL80211_ATTR_KEY_TYPE]) == NL80211_KEYTYPE_PAIRWISE;
		break;
	}
	if (e.kind) {
		graft_wifi_event(graft_net_card(d), &e);
		host_wifi_event(host, &e);
	}
	dev_put(d);
}
void graft_net_gone(void) { nl_flush(); }
static int __init wifi_start(void) { nl_listen(heard_event); return 0; }
core_initcall(wifi_start);
