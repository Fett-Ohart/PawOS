// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     The ciphers Wi-Fi asks Linux's crypto shop for by name: AES in the modes CCM (WPA2) and GCM. Most chips
 *              do this themselves; it runs here when one can't. AES itself is Linux's (lib/crypto), so is GHASH.
 */
#include <crypto/aead.h>
#include <crypto/skcipher.h>
#include <crypto/aes.h>
#include <crypto/gf128hash.h>
#include <crypto/utils.h>
#include <linux/scatterlist.h>
#include <linux/unaligned.h>

struct shop_aead { struct aes_enckey aes; struct ghash_key hash; bool gcm; struct crypto_aead pub; };
#define SHOP(a) container_of(a, struct shop_aead, pub)

struct crypto_aead *crypto_alloc_aead(const char *name, u32 type, u32 mask)
{
	struct shop_aead *s;
	if (strcmp(name, "ccm(aes)") && strcmp(name, "gcm(aes)")) return ERR_PTR(-ENOENT);
	s = kzalloc(sizeof(*s), GFP_KERNEL);
	if (!s) return ERR_PTR(-ENOMEM);
	s->gcm = name[0] == 'g';
	s->pub.authsize = 16;
	return &s->pub;
}
void crypto_destroy_tfm(void *mem, struct crypto_tfm *t) { if (!IS_ERR_OR_NULL(mem)) kfree_sensitive(SHOP((struct crypto_aead *)mem)); }
int crypto_aead_setkey(struct crypto_aead *a, const u8 *key, unsigned int n)
{
	struct shop_aead *s = SHOP(a);
	u8 h[16] = {};
	int err = aes_prepareenckey(&s->aes, key, n);
	if (err || !s->gcm) return err;
	aes_encrypt(&s->aes, h, h);
	ghash_preparekey(&s->hash, h);
	return 0;
}
int crypto_aead_setauthsize(struct crypto_aead *a, unsigned int n) { if (n < 4 || n > 16) return -EINVAL; a->authsize = n; return 0; }

/* CCM's check value: a chain over the first block, the open part and the hidden part */
static void ccm_mix(const struct aes_enckey *k, u8 *x, const u8 *data, size_t n)
{
	while (n) {
		size_t part = min_t(size_t, n, 16);
		crypto_xor(x, data, part);
		aes_encrypt(k, x, x);
		data += part;
		n -= part;
	}
}
static void ccm_check(struct shop_aead *s, const u8 *iv, const u8 *open, size_t open_len, const u8 *text, size_t n, u8 *x)
{
	int l = iv[0] + 1, i;
	size_t left = n;
	memcpy(x, iv, 16);
	x[0] = (open_len ? 0x40 : 0) | (s->pub.authsize - 2) / 2 << 3 | iv[0];
	for (i = 15; i > 15 - l; i--, left >>= 8) x[i] = left;
	aes_encrypt(&s->aes, x, x);
	if (open_len) { /* its length goes in front, in two bytes */
		u8 first[16] = {};
		size_t part = min_t(size_t, open_len, 14);
		put_unaligned_be16(open_len, first);
		memcpy(first + 2, open, part);
		ccm_mix(&s->aes, x, first, 16);
		ccm_mix(&s->aes, x, open + part, open_len - part);
	}
	ccm_mix(&s->aes, x, text, n);
}
/* Counter mode: the same way in both directions. Moves the last "width" bytes of the counter. */
static void counter(const struct aes_enckey *k, u8 *ctr, int width, u8 *text, size_t n)
{
	u8 pad[16];
	while (n) {
		size_t part = min_t(size_t, n, 16);
		int i;
		for (i = 15; i > 15 - width && !++ctr[i]; i--) ;
		aes_encrypt(k, pad, ctr);
		crypto_xor(text, pad, part);
		text += part;
		n -= part;
	}
}
static void gcm_check(struct shop_aead *s, const u8 *open, size_t open_len, const u8 *text, size_t n, u8 *x)
{
	static const u8 zero[16];
	struct ghash_ctx h;
	__be64 sizes[2] = { cpu_to_be64(open_len * 8), cpu_to_be64(n * 8) };
	ghash_init(&h, &s->hash);
	ghash_update(&h, open, open_len);
	ghash_update(&h, zero, -open_len & 15);
	ghash_update(&h, text, n);
	ghash_update(&h, zero, -n & 15);
	ghash_update(&h, (u8 *)sizes, 16);
	ghash_final(&h, x);
}

static int crypt(struct aead_request *r, bool lock)
{
	struct crypto_aead *a = crypto_aead_reqtfm(r);
	struct shop_aead *s = SHOP(a);
	unsigned int mic = a->authsize, open = r->assoclen, n = r->cryptlen, all;
	u8 *b, x[16], ctr[16], first[16];
	int err = 0;

	if (!lock) { if (n < mic) return -EINVAL; n -= mic; }
	if (!s->gcm && (r->iv[0] < 1 || r->iv[0] > 7 || open >= 0xff00)) return -EINVAL;
	all = open + n + mic;
	b = kmalloc(all, GFP_ATOMIC);
	if (!b) return -ENOMEM;
	sg_copy_to_buffer(r->src, sg_nents(r->src), b, lock ? open + n : all);

	/* The first block of the counter stream covers the check value */
	if (s->gcm) { memcpy(ctr, r->iv, 12); put_unaligned_be32(1, ctr + 12); }
	else { memcpy(ctr, r->iv, 16); memset(ctr + 15 - r->iv[0], 0, r->iv[0] + 1); }
	aes_encrypt(&s->aes, first, ctr);

	if (!lock && !s->gcm) counter(&s->aes, ctr, r->iv[0] + 1, b + open, n);
	if (lock && s->gcm) counter(&s->aes, ctr, 4, b + open, n);
	if (s->gcm) gcm_check(s, b, open, b + open, n, x); else ccm_check(s, r->iv, b, open, b + open, n, x);
	crypto_xor(x, first, 16);
	if (lock) memcpy(b + open + n, x, mic);
	else if (crypto_memneq(b + open + n, x, mic)) err = -EBADMSG;
	if (lock && !s->gcm) counter(&s->aes, ctr, r->iv[0] + 1, b + open, n);
	if (!lock && s->gcm && !err) counter(&s->aes, ctr, 4, b + open, n);
	if (!err) sg_copy_from_buffer(r->dst, sg_nents(r->dst), b, lock ? all : open + n);
	kfree_sensitive(b);
	return err;
}
int crypto_aead_encrypt(struct aead_request *r) { return crypt(r, true); }
int crypto_aead_decrypt(struct aead_request *r) { return crypt(r, false); }

/* Only FILS asks for these, a quick sign-on that nobody at home has */
struct crypto_skcipher *crypto_alloc_skcipher(const char *name, u32 type, u32 mask) { return ERR_PTR(-ENOENT); }
int crypto_skcipher_setkey(struct crypto_skcipher *s, const u8 *k, unsigned int n) { return -ENOENT; }
int crypto_skcipher_encrypt(struct skcipher_request *r) { return -ENOENT; }
int crypto_skcipher_decrypt(struct skcipher_request *r) { return -ENOENT; }

/* Two published examples, so a slip above can't hide: RFC 3610 packet vector 1, and test case 4 of the GCM paper */
static int __init shop_test(void)
{
	static const u8 k1[] = { 0xC0,0xC1,0xC2,0xC3,0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xCA,0xCB,0xCC,0xCD,0xCE,0xCF };
	static const u8 iv1[16] = { 1, 0,0,0,3,2,1,0,0xA0,0xA1,0xA2,0xA3,0xA4,0xA5 };
	static const u8 want1[] = { 0x58,0x8C,0x97,0x9A,0x61,0xC6,0x63,0xD2,0xF0,0x66,0xD0,0xC2,0xC0,0xF9,0x89,0x80,0x6D,0x5F,0x6B,0x61,0xDA,0xC3,0x84,0x17,0xE8,0xD1,0x2C,0xFD,0xF9,0x26,0xE0 };
	static const u8 k2[] = { 0xfe,0xff,0xe9,0x92,0x86,0x65,0x73,0x1c,0x6d,0x6a,0x8f,0x94,0x67,0x30,0x83,0x08 };
	static const u8 iv2[12] = { 0xca,0xfe,0xba,0xbe,0xfa,0xce,0xdb,0xad,0xde,0xca,0xf8,0x88 };
	static const u8 in2[] = { 0xfe,0xed,0xfa,0xce,0xde,0xad,0xbe,0xef,0xfe,0xed,0xfa,0xce,0xde,0xad,0xbe,0xef,0xab,0xad,0xda,0xd2,
		0xd9,0x31,0x32,0x25,0xf8,0x84,0x06,0xe5,0xa5,0x59,0x09,0xc5,0xaf,0xf5,0x26,0x9a,0x86,0xa7,0xa9,0x53,0x15,0x34,0xf7,0xda,0x2e,0x4c,0x30,0x3d,0x8a,0x31,0x8a,0x72,
		0x1c,0x3c,0x0c,0x95,0x95,0x68,0x09,0x53,0x2f,0xcf,0x0e,0x24,0x49,0xa6,0xb5,0x25,0xb1,0x6a,0xed,0xf5,0xaa,0x0d,0xe6,0x57,0xba,0x63,0x7b,0x39 };
	static const u8 mic2[] = { 0x5b,0xc9,0x4f,0xbc,0x32,0x21,0xa5,0xdb,0x94,0xfa,0xe9,0x5a,0xe7,0x12,0x1a,0x47 };
	u8 *b = kzalloc(256, GFP_KERNEL), iv[16];
	struct aead_request *r = kzalloc(sizeof(*r), GFP_KERNEL);
	struct crypto_aead *a = crypto_alloc_aead("ccm(aes)", 0, 0), *g = crypto_alloc_aead("gcm(aes)", 0, 0);
	struct scatterlist sg;
	int i, bad = 0;

	if (!b || !r || IS_ERR(a) || IS_ERR(g)) return -ENOMEM;
	crypto_aead_setkey(a, k1, 16);
	crypto_aead_setauthsize(a, 8);
	for (i = 0; i < 31; i++) b[i] = i;
	sg_init_one(&sg, b, 256);
	memcpy(iv, iv1, 16);
	aead_request_set_tfm(r, a);
	aead_request_set_ad(r, 8);
	aead_request_set_crypt(r, &sg, &sg, 23, iv);
	bad |= crypto_aead_encrypt(r) || memcmp(b + 8, want1, 31) ? 1 : 0;
	aead_request_set_crypt(r, &sg, &sg, 31, iv);
	bad |= crypto_aead_decrypt(r) || b[8] != 8 || b[30] != 30 ? 2 : 0;
	b[9] ^= 1;
	bad |= crypto_aead_decrypt(r) != -EBADMSG ? 4 : 0;
	crypto_aead_setkey(g, k2, 16);
	memcpy(b, in2, 80);
	memcpy(iv, iv2, 12);
	aead_request_set_tfm(r, g);
	aead_request_set_ad(r, 20);
	aead_request_set_crypt(r, &sg, &sg, 60, iv);
	bad |= crypto_aead_encrypt(r) || memcmp(b + 80, mic2, 16) ? 8 : 0;
	aead_request_set_crypt(r, &sg, &sg, 76, iv);
	bad |= crypto_aead_decrypt(r) || memcmp(b, in2, 80) ? 16 : 0;
	crypto_free_aead(a);
	crypto_free_aead(g);
	kfree(b);
	kfree(r);
	if (bad) printk("graft: the Wi-Fi ciphers count wrong (%d)\n", bad); else printk("graft: the Wi-Fi ciphers pass their tests\n");
	return bad ? -EINVAL : 0;
}
subsys_initcall(shop_test);
