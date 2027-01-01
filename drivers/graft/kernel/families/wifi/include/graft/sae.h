/* sae.c: how WPA3 proves a password without ever sending anything that could be guessed at later (SAE, 802.11 clause 12.4) */
#pragma once
#include <linux/types.h>

struct sae_point { u8 x[32], y[32]; };
struct sae {
	bool h2e;                       /* the newer way to turn the password into a point */
	u8 rand[32], scalar[32], peer_scalar[32];
	struct sae_point pwe, element, peer_element;
	u8 kck[32], pmk[32], pmkid[16];
};
#define SAE_COMMIT  98                  /* group, scalar, element */
#define SAE_CONFIRM 34
#define SAE_STATUS_TOKEN 76             /* "say that again, with this token": a busy access point */
#define SAE_STATUS_H2E   126

int sae_begin(struct sae *s, const char *password, const u8 *name, size_t name_length, const u8 *us, const u8 *them, bool h2e);
/* Our first letter. A token goes where the standard wants it. Returns the length, never more than SAE_COMMIT + 3 + token_length */
int sae_commit(const struct sae *s, const u8 *token, size_t token_length, u8 *out);
int sae_heard_commit(struct sae *s, const u8 *in, size_t length); /* 0: keys are there. Below 0: the letter is no good */
void sae_confirm(const struct sae *s, u16 count, u8 out[SAE_CONFIRM]);
int sae_heard_confirm(const struct sae *s, const u8 *in, size_t length); /* -EACCES: another password */

/* wifi.c and join.c */
struct kpi_wifi_join;
int graft_wifi_letter(void *kpi, const struct kpi_wifi_join *j, u16 number, u16 status, const u8 *text, int n);
int graft_wifi_let_me_in(void *kpi, const struct kpi_wifi_join *j);
bool graft_wifi_can(void *kpi, u32 cipher);
int graft_wifi_say_plain(void *kpi, const u8 *to, const void *frame, int n); /* a frame of the handshake, never encrypted */
enum { GRAFT_WPA3_NO, GRAFT_WPA3_OURS, GRAFT_WPA3_THEIRS }; /* who does it: nobody, join.c, the card */
int graft_wifi_wpa3(void *kpi);
int graft_wifi_wpa3_theirs(void *kpi, const struct kpi_wifi_join *j, const char *password);
void graft_wifi_heard_letter(void *kpi, const u8 *from, int number, int status, const u8 *text, int n); /* number 0: no answer */

/* WPA3's version of what handshake.c does for WPA2 */
struct wpa_ptk;
struct eapol_key;
void wpa3_ptk(const u8 pmk[32], const u8 *a, const u8 *b, const u8 *m, const u8 *n, struct wpa_ptk *out);
void wpa3_mic(const u8 kck[16], const struct eapol_key *k, size_t length, u8 mic[16]);
