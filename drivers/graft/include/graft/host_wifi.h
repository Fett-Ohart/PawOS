/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     The border between Linux's Wi-Fi (cfg80211, mac80211 and the chip drivers) and NT's (native 802.11)
 *
 * Who does what
 *   Linux side: the radio, finding networks, signing on to the access point (authenticate, associate, roam within
 *               one call), encrypting and decrypting, speed, power saving, country rules.
 *   NT side:    which network and which password, the four-way handshake (nwifi's supplicant does it), the window.
 *
 * How a WPA2 network is joined
 *   1. kpi_wifi_scan(), later the event HOST_WIFI_SCANNED, then kpi_wifi_networks()
 *   2. kpi_wifi_connect() with the RSN element that the handshake will repeat in its message 2
 *   3. event HOST_WIFI_CONNECTED. The port is still shut: only EAPOL frames (type 0x888E) pass, unencrypted
 *   4. the handshake, as ordinary frames through kpi_net_send() and host_net_receive()
 *   5. kpi_wifi_set_key() for the pairwise and the group key, then kpi_wifi_port_open()
 * An open network ends after step 3; the port is open at once.
 *
 * Frames are Ethernet frames in both directions, as with a wired card (host.h: kpi_net_send, host_net_receive,
 * kpi_net_open, kpi_net_stop, kpi_net_state...). An NDIS 6 miniport that has to show 802.11 frames to nwifi puts
 * that header on and takes it off itself; the addresses are all there. kpi_probe() and kpi_remove() are the same too.
 *
 * All kpi_wifi_ functions: PASSIVE_LEVEL, 0 = fine, below 0 = Linux's error number. Events come at PASSIVE_LEVEL in a
 * thread of ours, one at a time and in order; the pointers in them are good until the call returns. An event handler
 * may call kpi_wifi_ functions. Multi-byte numbers are in the PC's order.
 *
 * Status: DRAFT 1, 2026-12-31. Nothing behind it runs yet. Fields will only be added at the ends.
 */
#pragma once
#include <graft/host.h>

#define KPI_WIFI_VERSION 1

/* Ciphers and ways to prove who you are: the numbers of the 802.11 standard, as they stand in an RSN element (00-0F-AC-x) */
#define KPI_CIPHER_NONE        0
#define KPI_CIPHER_WEP40       0x000FAC01
#define KPI_CIPHER_TKIP        0x000FAC02
#define KPI_CIPHER_CCMP        0x000FAC04   /* AES, WPA2 */
#define KPI_CIPHER_WEP104      0x000FAC05
#define KPI_CIPHER_AES_CMAC    0x000FAC06   /* protects management frames (BIP) */
#define KPI_CIPHER_GCMP        0x000FAC08
#define KPI_CIPHER_GCMP_256    0x000FAC09
#define KPI_CIPHER_CCMP_256    0x000FAC0A
#define KPI_AKM_NONE           0
#define KPI_AKM_8021X          0x000FAC01   /* company networks */
#define KPI_AKM_PSK            0x000FAC02   /* WPA2 with a password */
#define KPI_AKM_PSK_SHA256     0x000FAC06
#define KPI_AKM_SAE            0x000FAC08   /* WPA3 with a password. Only the short way does it (kpi_wifi_join), kpi_wifi_connect says -95 */
/* WPA1 has the same numbers under 00-50-F2 */
#define KPI_WPA1(x)            (0x0050F200 | ((x) & 0xFF))

/* What the card can do */
struct kpi_wifi_card
{
    h_u32 version;                  /* KPI_WIFI_VERSION */
    char  chip[32];                 /* the Linux driver's name for it */
    int   band_2ghz, band_5ghz, band_6ghz;
    int   ht, vht, he, eht;         /* Wi-Fi 4, 5, 6, 7 */
    h_u32 streams;                  /* antennas in use at once */
    h_u32 cipher_count, ciphers[16];
    h_u32 scan_names;               /* how many names one scan may ask for */
    h_u32 channel_count;
    struct { h_u16 number, mhz; int off, listen_only; } channels[96]; /* off: not allowed in this country */
    char  country[4];               /* "00": the careful world-wide rules */
    int   blocked_by_switch;        /* the laptop's own radio switch is off */
};
BORDER int kpi_wifi_card(void *kpi, struct kpi_wifi_card *out);

/* ---- Finding networks ---- */

/* name NULL: every network that is heard. With a name, hidden networks answer too. mhz 0: all channels.
 * -16 (busy): a scan is already running, its event will come. */
BORDER int kpi_wifi_scan(void *kpi, const h_u8 *name, h_u32 name_length, h_u32 mhz);
BORDER void kpi_wifi_scan_stop(void *kpi);

struct kpi_wifi_network             /* one access point */
{
    h_u8  bssid[6];
    h_u8  name_length, name[32];    /* length 0: hidden */
    h_u16 mhz, channel;
    h_i64 signal_mbm;               /* hundredths of a dBm: -6500 is -65 dBm. 0: unknown */
    h_u16 beacon_interval, capability; /* as in the beacon */
    h_u64 timestamp;                /* as in the beacon */
    h_u32 heard_ms_ago;
    h_u32 connected;                /* this is ours */
    const h_u8 *elements;           /* everything after the beacon's fixed fields: rates, RSN, HT... */
    h_u32 elements_length;
};
typedef int (BORDER *kpi_wifi_network_fn)(void *ctx, const struct kpi_wifi_network *n); /* not 0: stop */
BORDER int kpi_wifi_networks(void *kpi, kpi_wifi_network_fn each, void *ctx); /* returns how many it showed */
BORDER void kpi_wifi_forget(void *kpi); /* empties the list, the network in use stays */

/* ---- Joining ---- */

struct kpi_wifi_join
{
    h_u8  name_length, name[32];
    int   bssid_fixed; h_u8 bssid[6]; /* 0: Linux picks the best access point with that name */
    h_u32 mhz;                      /* 0: any */
    int   shared_key;               /* the old WEP way. 0: open, which is also right for WPA and WPA2 */
    int   privacy;                  /* the network is encrypted */
    h_u32 pairwise, group;          /* KPI_CIPHER_* */
    h_u32 akm;                      /* KPI_AKM_* */
    int   protect_management;       /* 802.11w: 0 no, 1 if both can, 2 required */
    const h_u8 *elements; h_u32 elements_length; /* goes into the association request: the RSN (48) or WPA element */
    const h_u8 *wep_key; h_u8 wep_length, wep_index;
};
/* Returns at once. The answer is HOST_WIFI_CONNECTED or HOST_WIFI_REFUSED. */
BORDER int kpi_wifi_connect(void *kpi, const struct kpi_wifi_join *join);
/* Also ends a connect that is still under way. Ends with HOST_WIFI_LEFT if there was a connection. */
BORDER int kpi_wifi_disconnect(void *kpi, h_u16 reason);

struct kpi_wifi_key
{
    int   pairwise;                 /* 1: only for the access point. 0: the group's */
    h_u8  peer[6];                  /* pairwise: the BSSID */
    h_u8  index;                    /* 0 to 3, management protection 4 and 5 */
    h_u32 cipher;
    const h_u8 *key; h_u32 length;  /* TKIP: 32 bytes in the order key, transmit MIC, receive MIC */
    h_u8  received[6];              /* the group key's receive counter from message 3, lowest byte first */
    int   use_for_sending;          /* WEP: this is the default key */
};
BORDER int kpi_wifi_set_key(void *kpi, const struct kpi_wifi_key *key);
BORDER int kpi_wifi_drop_key(void *kpi, int pairwise, const h_u8 *peer, h_u8 index);
BORDER int kpi_wifi_port_open(void *kpi, int open); /* 1 after the handshake: now everything may pass */

/* ---- While connected ---- */

struct kpi_wifi_link
{
    int   connected, port_open;
    h_u8  bssid[6];
    h_u16 mhz, channel;
    int   signal_dbm;
    h_u32 send_kbps, receive_kbps;  /* what the radio uses right now */
    h_u64 sent, received, retries, failed; /* frames */
};
BORDER int kpi_wifi_link(void *kpi, struct kpi_wifi_link *out);
BORDER int kpi_wifi_radio(void *kpi, int on);       /* flight mode */
BORDER int kpi_wifi_power_save(void *kpi, int on);
BORDER int kpi_wifi_country(void *kpi, const char *two_letters);

/* ---- What the Linux side tells NT ---- */

enum
{
    HOST_WIFI_SCANNED = 1,          /* status 0: done, not 0: broken off. The list is up to date in both cases */
    HOST_WIFI_CONNECTED,            /* bssid, mhz, sent and answer. Also after roaming to another access point of the same name */
    HOST_WIFI_REFUSED,              /* status: the access point's 802.11 status code, 0: it didn't answer */
    HOST_WIFI_LEFT,                 /* status: 802.11 reason code. by_peer: the access point threw us out. All keys are gone */
    HOST_WIFI_BAD_MIC,              /* TKIP: somebody tampers with frames. pairwise says with which key */
    HOST_WIFI_RADIO                 /* status 1: on, 0: off, by the laptop's switch or kpi_wifi_radio */
};
struct host_wifi_event
{
    h_u32 kind;
    int   status;
    h_u8  bssid[6];
    h_u16 mhz;
    int   by_peer, pairwise;
    const h_u8 *sent;   h_u32 sent_length;      /* elements of our association request, as they really went out */
    const h_u8 *answer; h_u32 answer_length;    /* elements of the access point's answer */
};
BORDER void host_wifi_event(void *host, const struct host_wifi_event *e);

/*
 * ---- The short way: a name and a password ----
 * kernel/families/wifi/join.c scans, picks the strongest access point, does the WPA2 or WPA3 handshake, opens the port and
 * comes back after a break, all by itself. NT's network sees the link go up (host_net_link) once data may flow.
 * Don't mix with kpi_wifi_connect(). kpi_wifi_scan() and kpi_wifi_networks() are fine at any time.
 */
BORDER int  kpi_wifi_join(void *kpi, const h_u8 *name, h_u32 length, const char *password); /* password NULL or "": open network. -22: the password can't be one */
BORDER void kpi_wifi_leave(void *kpi);          /* and don't come back */

enum { KPI_JOIN_IDLE, KPI_JOIN_SEARCHING, KPI_JOIN_SIGNING_ON, KPI_JOIN_HANDSHAKE, KPI_JOIN_ON };
enum { KPI_WHY_NOTHING, KPI_WHY_NOT_FOUND, KPI_WHY_WRONG_PASSWORD, KPI_WHY_REFUSED, KPI_WHY_LOST, KPI_WHY_CANT /* a kind of lock we can't open, such as a company sign-in */ };
struct kpi_wifi_joining
{
    int   state;                                /* KPI_JOIN_* */
    int   why;                                  /* KPI_WHY_*: how the last try ended */
    int   code;                                 /* the access point's number for it */
    h_u8  name_length, name[32];
};
BORDER void kpi_wifi_joining(void *kpi, struct kpi_wifi_joining *out);
