// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     The arithmetic of WPA2 with a password, from the public standards (802.11, RFC 2898, RFC 3394).
 *              SHA1 and AES are Linux's.
 */
#include <linux/hex.h>
#include <linux/unaligned.h>
#include <linux/slab.h>
#include <linux/module.h>
#include <crypto/sha1.h>
#include <crypto/aes.h>
#include <crypto/utils.h>
#include <graft/handshake.h>

/* Password and network name, stirred 4096 times */
int wpa_password(const char *pw, const u8 *name, size_t name_length, u8 pmk[32])
{
	size_t n = strlen(pw);
	struct hmac_sha1_key key;
	u8 u[32 + 4], x[20], sum[20];
	int block, i;

	if (n == 64) return hex2bin(pmk, pw, 32);
	if (n < 8 || n > 63 || name_length > 32) return -EINVAL;
	hmac_sha1_preparekey(&key, pw, n);
	for (block = 1; block <= 2; block++) {
		memcpy(u, name, name_length);
		put_unaligned_be32(block, u + name_length);
		hmac_sha1(&key, u, name_length + 4, x);
		memcpy(sum, x, 20);
		for (i = 1; i < 4096; i++) {
			hmac_sha1(&key, x, 20, x);
			crypto_xor(sum, x, 20);
		}
		memcpy(pmk + (block - 1) * 20, sum, block == 1 ? 20 : 12);
	}
	memzero_explicit(&key, sizeof(key));
	return 0;
}

static void prf(const u8 *key, size_t key_length, const char *label, const u8 *data, size_t n, u8 *out, size_t want)
{
	size_t l = strlen(label) + 1; /* its 0 counts */
	u8 b[128], x[20];
	memcpy(b, label, l);
	memcpy(b + l, data, n);
	for (b[l + n] = 0; want; b[l + n]++) {
		size_t part = min_t(size_t, want, 20);
		hmac_sha1_usingrawkey(key, key_length, b, l + n + 1, x);
		memcpy(out, x, part);
		out += part;
		want -= part;
	}
	memzero_explicit(x, sizeof(x));
}
void wpa_ptk(const u8 pmk[32], const u8 *a, const u8 *b, const u8 *m, const u8 *n, struct wpa_ptk *out)
{
	u8 d[76];
	if (memcmp(a, b, 6) > 0) swap(a, b);
	if (memcmp(m, n, 32) > 0) swap(m, n);
	memcpy(d, a, 6);
	memcpy(d + 6, b, 6);
	memcpy(d + 12, m, 32);
	memcpy(d + 44, n, 32);
	prf(pmk, 32, "Pairwise key expansion", d, 76, (u8 *)out, sizeof(*out));
}
void wpa_mic(const u8 kck[16], const struct eapol_key *k, size_t length, u8 mic[16])
{
	static const u8 zero[16];
	size_t at = offsetof(struct eapol_key, mic);
	struct hmac_sha1_ctx c;
	u8 x[20];
	hmac_sha1_init_usingrawkey(&c, kck, 16);
	hmac_sha1_update(&c, (const u8 *)k, at);
	hmac_sha1_update(&c, zero, 16);
	hmac_sha1_update(&c, (const u8 *)k + at + 16, length - at - 16);
	hmac_sha1_final(&c, x);
	memcpy(mic, x, 16);
}

int aes_wrap(const u8 kek[16], const u8 *in, size_t n, u8 *out)
{
	struct aes_enckey k;
	u8 b[16];
	size_t i, t = 0, round;
	if (n % 8 || n < 16 || aes_prepareenckey(&k, kek, 16)) return -EINVAL;
	memset(b, 0xA6, 8);
	memmove(out + 8, in, n);
	for (round = 0; round < 6; round++)
		for (i = 1; i <= n / 8; i++) {
			memcpy(b + 8, out + i * 8, 8);
			aes_encrypt(&k, b, b);
			b[7] ^= ++t;
			b[6] ^= t >> 8;
			memcpy(out + i * 8, b + 8, 8);
		}
	memcpy(out, b, 8);
	return 0;
}
int aes_unwrap(const u8 kek[16], const u8 *in, size_t n, u8 *out)
{
	struct aes_key k;
	u8 b[16];
	size_t i, round, t;
	int bad;
	if (n % 8 || n < 24 || aes_preparekey(&k, kek, 16)) return -EINVAL;
	n -= 8;
	t = 6 * (n / 8);
	memcpy(b, in, 8);
	memmove(out, in + 8, n);
	for (round = 0; round < 6; round++)
		for (i = n / 8; i; i--) {
			b[7] ^= t;
			b[6] ^= t-- >> 8;
			memcpy(b + 8, out + (i - 1) * 8, 8);
			aes_decrypt(&k, b, b);
			memcpy(out + (i - 1) * 8, b + 8, 8);
		}
	for (bad = 0, i = 0; i < 8; i++) bad |= b[i] ^ 0xA6;
	memzero_explicit(&k, sizeof(k));
	return bad ? -EBADMSG : 0;
}

/* The standards' own examples: 802.11 annex J (password, PRF) and RFC 3394 (key wrap) */
static int __init handshake_test(void)
{
	static const u8 pmk[] = { 0xf4,0x2c,0x6f,0xc5,0x2d,0xf0,0xeb,0xef,0x9e,0xbb,0x4b,0x90,0xb3,0x8a,0x5f,0x90,0x2e,0x83,0xfe,0x1b,0x13,0x5a,0x70,0xe2,0x3a,0xed,0x76,0x2e,0x97,0x10,0xa1,0x2e };
	static const u8 want[] = { 0xbc,0xd4,0xc6,0x50,0xb3,0x0b,0x96,0x84,0x95,0x18,0x29,0xe0,0xd7,0x5f,0x9d,0x54,0xb8,0x62,0x17,0x5e,0xd9,0xf0,0x06,0x06 };
	static const u8 wrapped[] = { 0x1F,0xA6,0x8B,0x0A,0x81,0x12,0xB4,0x47,0xAE,0xF3,0x4B,0xD8,0xFB,0x5A,0x7B,0x82,0x9D,0x3E,0x86,0x23,0x71,0xD2,0xCF,0xE5 };
	u8 key[20], kek[16], text[16], x[32];
	int i, bad = 0;
	for (i = 0; i < 16; i++) { kek[i] = i; text[i] = i * 0x11; }
	memset(key, 0x0b, 20);
	bad |= wpa_password("password", "IEEE", 4, x) || memcmp(x, pmk, 32) ? 1 : 0;
	prf(key, 20, "prefix", "Hi There", 8, x, 24);
	bad |= memcmp(x, want, 24) ? 2 : 0;
	bad |= aes_wrap(kek, text, 16, x) || memcmp(x, wrapped, 24) ? 4 : 0;
	bad |= aes_unwrap(kek, x, 24, x) || memcmp(x, text, 16) ? 8 : 0;
	if (bad) printk("graft: the WPA2 arithmetic is wrong (%d)\n", bad); else printk("graft: the WPA2 arithmetic passes its tests\n");
	return bad ? -EINVAL : 0;
}
subsys_initcall(handshake_test);
