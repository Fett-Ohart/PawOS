/* handshake.c: the arithmetic of WPA2 with a password */
#pragma once
#include <linux/types.h>
#include <linux/if_ether.h>

struct eapol_key {              /* the whole frame after the Ethernet header */
	u8 version, type;           /* type 3: about keys */
	__be16 length;              /* of everything from here on */
	u8 kind;                    /* 2: WPA2 */
	__be16 info, key_length;
	__be64 counter;
	u8 nonce[32], iv[16], rsc[8], id[8], mic[16];
	__be16 data_length;
	u8 data[];
} __packed;
#define EK_VERSION   7          /* 2: HMAC-SHA1 and AES */
#define EK_PAIRWISE  BIT(3)
#define EK_INSTALL   BIT(6)
#define EK_ACK       BIT(7)
#define EK_MIC       BIT(8)
#define EK_SECURE    BIT(9)
#define EK_ERROR     BIT(10)
#define EK_REQUEST   BIT(11)
#define EK_ENCRYPTED BIT(12)

/* Parts of the pairwise key: signs the handshake, hides its keys, encrypts the data */
struct wpa_ptk { u8 kck[16], kek[16], tk[16]; };

int  wpa_password(const char *password, const u8 *name, size_t name_length, u8 pmk[32]); /* 8 to 63 characters, or 64 hex digits */
void wpa_ptk(const u8 pmk[32], const u8 *ap, const u8 *us, const u8 *ap_nonce, const u8 *our_nonce, struct wpa_ptk *out);
void wpa_mic(const u8 kck[16], const struct eapol_key *k, size_t length, u8 mic[16]); /* counts k->mic as zero */
int  aes_wrap(const u8 kek[16], const u8 *in, size_t n, u8 *out);   /* n: a multiple of 8, out gets 8 more */
int  aes_unwrap(const u8 kek[16], const u8 *in, size_t n, u8 *out); /* n: with the 8 extra. -EBADMSG: wrong key or changed */
