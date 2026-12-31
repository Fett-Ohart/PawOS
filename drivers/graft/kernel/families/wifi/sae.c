// SPDX-License-Identifier: GPL-2.0-only
/*
 * PROJECT:     PawOS driver graft
 * PURPOSE:     The arithmetic of WPA3 with a password (SAE), from the public standards: 802.11 clause 12.4, RFC 7664,
 *              RFC 5869, RFC 9380. Only group 19 (the curve P-256), the one everybody has to have.
 *              Everything that touches the password takes the same steps whatever the password is, so that
 *              neither a clock nor the processor's cache can tell anything about it. That's why the curve is done here:
 *              Linux's own (crypto/ecc.c) doesn't promise that.
 */
#include <linux/module.h>
#include <linux/random.h>
#include <linux/string.h>
#include <linux/unaligned.h>
#include <crypto/aes-cbc-macs.h>
#include <crypto/sha2.h>
#include <crypto/utils.h>
#include <graft/handshake.h>
#include <graft/sae.h>

/* ---- Numbers of 256 bits, lowest part first. Multiplied Montgomery's way: everything inside is times 2^256 ---- */

typedef unsigned __int128 u128;
typedef struct { u64 v[4]; } num;
struct field { num m, rr, one; u64 inverse; }; /* the modulus, 2^512 and 2^256 modulo it, -1/m modulo 2^64 */
static const struct field P = {
	{ { 0xffffffffffffffffULL, 0x00000000ffffffffULL, 0x0000000000000000ULL, 0xffffffff00000001ULL } },
	{ { 0x0000000000000003ULL, 0xfffffffbffffffffULL, 0xfffffffffffffffeULL, 0x00000004fffffffdULL } },
	{ { 0x0000000000000001ULL, 0xffffffff00000000ULL, 0xffffffffffffffffULL, 0x00000000fffffffeULL } }, 1 };
static const num order = { { 0xf3b9cac2fc632551ULL, 0xbce6faada7179e84ULL, 0xffffffffffffffffULL, 0xffffffff00000000ULL } };
static const num curve_b = { { 0x3bce3c3e27d2604bULL, 0x651d06b0cc53b0f6ULL, 0xb3ebbd55769886bcULL, 0x5ac635d8aa3a93e7ULL } };

static u64 add_raw(num *r, const num *a, const num *b)
{
	u128 c = 0;
	int i;
	for (i = 0; i < 4; i++) { c += (u128)a->v[i] + b->v[i]; r->v[i] = c; c >>= 64; }
	return c;
}
static u64 sub_raw(num *r, const num *a, const num *b) /* 1: it went below 0 */
{
	u64 borrow = 0;
	int i;
	for (i = 0; i < 4; i++) { u128 d = (u128)a->v[i] - b->v[i] - borrow; r->v[i] = d; borrow = (u64)(d >> 64) & 1; }
	return borrow;
}
static u64 mask(u64 bit) { OPTIMIZER_HIDE_VAR(bit); return 0 - bit; } /* 1: all ones */
static void pick(num *r, u64 m, const num *yes, const num *no) { int i; for (i = 0; i < 4; i++) r->v[i] = (yes->v[i] & m) | (no->v[i] & ~m); }
static u64 is_zero(const num *a) { u64 x = a->v[0] | a->v[1] | a->v[2] | a->v[3]; return 1 ^ ((x | (0 - x)) >> 63); }
static u64 same(const num *a, const num *b) { num d; int i; for (i = 0; i < 4; i++) d.v[i] = a->v[i] ^ b->v[i]; return is_zero(&d); }

static void add_mod(num *r, const num *a, const num *b, const num *m)
{
	num s, d;
	u64 over = add_raw(&s, a, b), under = sub_raw(&d, &s, m);
	pick(r, mask(over | (under ^ 1)), &d, &s);
}
static void sub_mod(num *r, const num *a, const num *b, const num *m)
{
	num d, s;
	u64 under = sub_raw(&d, a, b);
	add_raw(&s, &d, m);
	pick(r, mask(under), &s, &d);
}
static void mul(num *r, const num *a, const num *b)
{
	u64 t[6] = {}, k;
	num x, d;
	u128 c;
	int i, j;
	for (i = 0; i < 4; i++) {
		for (c = 0, j = 0; j < 4; j++) { c += (u128)a->v[j] * b->v[i] + t[j]; t[j] = c; c >>= 64; }
		c += t[4]; t[4] = c; t[5] = c >> 64;
		k = t[0] * P.inverse;
		c = ((u128)k * P.m.v[0] + t[0]) >> 64;
		for (j = 1; j < 4; j++) { c += (u128)k * P.m.v[j] + t[j]; t[j - 1] = c; c >>= 64; }
		c += t[4]; t[3] = c; t[4] = t[5] + (u64)(c >> 64);
	}
	memcpy(&x, t, 32);
	k = sub_raw(&d, &x, &P.m);
	pick(r, mask(t[4] | (k ^ 1)), &d, &x);
}
static void add(num *r, const num *a, const num *b) { add_mod(r, a, b, &P.m); }
static void sub(num *r, const num *a, const num *b) { sub_mod(r, a, b, &P.m); }
static void power(num *r, const num *a, const num *e) /* e is no secret */
{
	num x = P.one, base = *a;
	int i;
	for (i = 255; i >= 0; i--) { mul(&x, &x, &x); if (e->v[i / 64] >> (i % 64) & 1) mul(&x, &x, &base); }
	*r = x;
}
/* p - 2, (p - 1) / 2 and (p + 1) / 4 */
static void invert(num *r, const num *a) { static const num e = { { 0xfffffffffffffffdULL, 0x00000000ffffffffULL, 0, 0xffffffff00000001ULL } }; power(r, a, &e); }
static u64 is_square(const num *a)
{
	static const num e = { { 0xffffffffffffffffULL, 0x000000007fffffffULL, 0x8000000000000000ULL, 0x7fffffff80000000ULL } };
	num x;
	power(&x, a, &e);
	return same(&x, &P.one) | is_zero(&x);
}
static void root(num *r, const num *a) { static const num e = { { 0, 0x0000000040000000ULL, 0x4000000000000000ULL, 0x3fffffffc0000000ULL } }; power(r, a, &e); }

static void load(num *r, const u8 b[32]) { int i; for (i = 0; i < 4; i++) r->v[i] = get_unaligned_be64(b + 24 - 8 * i); }
static void store(u8 b[32], const num *a) { int i; for (i = 0; i < 4; i++) put_unaligned_be64(a->v[i], b + 24 - 8 * i); }
static void into(num *r, const num *a) { mul(r, a, &P.rr); }
static void outof(num *r, const num *a) { static const num one = { { 1 } }; mul(r, a, &one); }
static void small(num *r, u64 n) { num x = { { n } }; into(r, &x); }

/* ---- Points. The sum formula of Renes, Costello and Batina (2015) has no special cases, not even for a point and itself ---- */

struct point { num x, y, z; };
static void curve(num *a, num *b) { num three; small(&three, 3); memset(a, 0, sizeof(*a)); sub(a, a, &three); into(b, &curve_b); }
static void sum(struct point *r, const struct point *p, const struct point *q, const num *a, const num *b3)
{
	num t0, t1, t2, t3, t4, t5, x, y, z;
	mul(&t0, &p->x, &q->x); mul(&t1, &p->y, &q->y); mul(&t2, &p->z, &q->z);
	add(&t3, &p->x, &p->y); add(&t4, &q->x, &q->y); mul(&t3, &t3, &t4);
	add(&t4, &t0, &t1); sub(&t3, &t3, &t4); add(&t4, &p->x, &p->z);
	add(&t5, &q->x, &q->z); mul(&t4, &t4, &t5); add(&t5, &t0, &t2);
	sub(&t4, &t4, &t5); add(&t5, &p->y, &p->z); add(&x, &q->y, &q->z);
	mul(&t5, &t5, &x); add(&x, &t1, &t2); sub(&t5, &t5, &x);
	mul(&z, a, &t4); mul(&x, b3, &t2); add(&z, &x, &z);
	sub(&x, &t1, &z); add(&z, &t1, &z); mul(&y, &x, &z);
	add(&t1, &t0, &t0); add(&t1, &t1, &t0); mul(&t2, a, &t2);
	mul(&t4, b3, &t4); add(&t1, &t1, &t2); sub(&t2, &t0, &t2);
	mul(&t2, a, &t2); add(&t4, &t4, &t2); mul(&t0, &t1, &t4);
	add(&y, &y, &t0); mul(&t0, &t5, &t4); mul(&x, &t3, &x);
	sub(&x, &x, &t0); mul(&t0, &t3, &t1); mul(&z, &t5, &z);
	add(&z, &z, &t0);
	r->x = x; r->y = y; r->z = z;
}
static void plus(struct point *r, const struct point *p, const struct point *q)
{
	num a, b, b3;
	curve(&a, &b);
	add(&b3, &b, &b);
	add(&b3, &b3, &b);
	sum(r, p, q, &a, &b3);
}
static void times(struct point *r, const num *n, const struct point *p)
{
	struct point all = { .y = P.one }, more;
	num a, b, b3;
	int i;
	curve(&a, &b);
	add(&b3, &b, &b);
	add(&b3, &b3, &b);
	for (i = 255; i >= 0; i--) {
		u64 m = mask(n->v[i / 64] >> (i % 64) & 1);
		sum(&all, &all, &all, &a, &b3);
		sum(&more, &all, p, &a, &b3);
		pick(&all.x, m, &more.x, &all.x);
		pick(&all.y, m, &more.y, &all.y);
		pick(&all.z, m, &more.z, &all.z);
	}
	*r = all;
	memzero_explicit(&all, sizeof(all));
	memzero_explicit(&more, sizeof(more));
}
static void right_side(num *r, const num *x) /* x^3 - 3x + b */
{
	num a, b, t;
	curve(&a, &b);
	mul(&t, x, x);
	add(&t, &t, &a);
	mul(&t, &t, x);
	add(r, &t, &b);
}
static bool load_point(struct point *r, const struct sae_point *in)
{
	num x, y, d, left, right;
	load(&x, in->x);
	load(&y, in->y);
	if (!sub_raw(&d, &x, &P.m) || !sub_raw(&d, &y, &P.m)) return false;
	into(&r->x, &x);
	into(&r->y, &y);
	r->z = P.one;
	mul(&left, &r->y, &r->y);
	right_side(&right, &r->x);
	return same(&left, &right);
}
static bool store_point(struct sae_point *out, const struct point *p)
{
	num i, x, y;
	invert(&i, &p->z);
	mul(&x, &p->x, &i);
	mul(&y, &p->y, &i);
	outof(&x, &x);
	outof(&y, &y);
	store(out->x, &x);
	store(out->y, &y);
	return !is_zero(&p->z);
}
/* The y that is odd or even as asked, for an x that has one */
static void choose_y(num *y, const num *square, u64 odd)
{
	num plain, other, zero = {};
	root(y, square);
	sub(&other, &zero, y);
	outof(&plain, y);
	pick(y, mask((plain.v[0] & 1) ^ odd), &other, y);
}

/* ---- Hashes ---- */

static void sorted(const u8 *a, const u8 *b, u8 out[12]) /* the higher address first */
{
	bool swap = memcmp(a, b, 6) < 0;
	memcpy(out, swap ? b : a, 6);
	memcpy(out + 6, swap ? a : b, 6);
}
static void kdf(const u8 *key, size_t key_length, const char *label, const u8 *data, size_t n, u8 *out, size_t want)
{
	u8 count[2], bits[2], h[32];
	struct hmac_sha256_ctx c;
	int i;
	put_unaligned_le16(want * 8, bits);
	for (i = 1; want; i++) {
		size_t part = min_t(size_t, want, 32);
		put_unaligned_le16(i, count);
		hmac_sha256_init_usingrawkey(&c, key, key_length);
		hmac_sha256_update(&c, count, 2);
		hmac_sha256_update(&c, (const u8 *)label, strlen(label));
		hmac_sha256_update(&c, data, n);
		hmac_sha256_update(&c, bits, 2);
		hmac_sha256_final(&c, h);
		memcpy(out, h, part);
		out += part;
		want -= part;
	}
	memzero_explicit(h, sizeof(h));
}

/* ---- From the password to a point: the older way, 40 tries of which the first that fits counts ---- */

static int hunt(const char *password, const u8 pair[12], struct point *out)
{
	u8 seed[32], value[32], prime[32], odd = 0, i;
	num x, d, mx, good = {}, square;
	struct hmac_sha256_ctx c;
	u64 have = 0;

	store(prime, &P.m);
	for (i = 1; i <= 40; i++) {
		u64 fits;
		hmac_sha256_init_usingrawkey(&c, pair, 12);
		hmac_sha256_update(&c, (const u8 *)password, strlen(password));
		hmac_sha256_update(&c, &i, 1);
		hmac_sha256_final(&c, seed);
		kdf(seed, 32, "SAE Hunting and Pecking", prime, 32, value, 32);
		load(&x, value);
		fits = sub_raw(&d, &x, &P.m);
		pick(&x, mask(fits), &x, &d);
		into(&mx, &x);
		right_side(&square, &mx);
		fits &= is_square(&square) & (have ^ 1);
		pick(&good, mask(fits), &mx, &good);
		odd |= seed[31] & 1 & mask(fits);
		have |= fits;
	}
	out->x = good;
	right_side(&square, &good);
	choose_y(&out->y, &square, odd);
	out->z = P.one;
	memzero_explicit(seed, sizeof(seed));
	memzero_explicit(value, sizeof(value));
	memzero_explicit(&good, sizeof(good));
	return have ? 0 : -EINVAL;
}

/* ---- The newer way, straight there ("hash to element") ---- */

static void to_curve(const u8 value[48], struct point *out)
{
	u8 high[32] = {};
	num a, b, u, t, uu, z, m, x1, x2, g1, g2, zero = {}, first, plain;
	u64 l;

	memcpy(high + 16, value, 16);
	load(&u, value + 16);
	into(&u, &u);
	load(&t, high);
	into(&t, &t);
	into(&t, &t);
	add(&u, &u, &t);

	curve(&a, &b);
	small(&t, 10);
	sub(&z, &zero, &t);
	mul(&uu, &u, &u);
	mul(&uu, &z, &uu);              /* z u^2 */
	mul(&m, &uu, &uu);
	add(&m, &m, &uu);
	l = is_zero(&m);
	invert(&t, &m);
	add(&t, &t, &P.one);
	sub(&x1, &zero, &b);
	mul(&x1, &x1, &t);
	mul(&first, &z, &a);
	pick(&m, mask(l), &first, &a);
	pick(&x1, mask(l), &b, &x1);
	invert(&m, &m);
	mul(&x1, &x1, &m);
	right_side(&g1, &x1);
	mul(&x2, &uu, &x1);
	right_side(&g2, &x2);
	l = mask(is_square(&g1));
	pick(&g1, l, &g1, &g2);
	pick(&out->x, l, &x1, &x2);
	outof(&plain, &u);
	choose_y(&out->y, &g1, plain.v[0] & 1);
	out->z = P.one;
}
static void straight(const char *password, const u8 *name, size_t name_length, const u8 *id, size_t id_length, const u8 pair[12], struct point *out)
{
	static const char *const label[2] = { "SAE Hash to Element u1 P1", "SAE Hash to Element u2 P2" };
	static const u8 zero[32];
	struct hmac_sha256_ctx c;
	struct point p[2];
	u8 seed[32], h[64], n;
	num v, d, less, one = { { 1 } };
	int i;

	hmac_sha256_init_usingrawkey(&c, name, name_length);
	hmac_sha256_update(&c, (const u8 *)password, strlen(password));
	hmac_sha256_update(&c, id, id_length);
	hmac_sha256_final(&c, seed);
	for (i = 0; i < 2; i++) {
		for (n = 1; n <= 2; n++) {
			hmac_sha256_init_usingrawkey(&c, seed, 32);
			if (n == 2) hmac_sha256_update(&c, h, 32);
			hmac_sha256_update(&c, (const u8 *)label[i], strlen(label[i]));
			hmac_sha256_update(&c, &n, 1);
			hmac_sha256_final(&c, h + 32 * (n - 1));
		}
		to_curve(h, &p[i]);
	}
	plus(&p[0], &p[0], &p[1]);
	hmac_sha256_usingrawkey(zero, 32, pair, 12, h);
	load(&v, h);
	sub_raw(&less, &order, &one);
	pick(&v, mask(sub_raw(&d, &v, &less)), &v, &d);
	add_raw(&v, &v, &one);
	times(out, &v, &p[0]);
	memzero_explicit(seed, sizeof(seed));
	memzero_explicit(h, sizeof(h));
	memzero_explicit(p, sizeof(p));
}

/* ---- The four letters ---- */

static bool usable(const num *n) { num d, one = { { 1 } }; return !is_zero(n) && !same(n, &one) && sub_raw(&d, n, &order); } /* 1 < n < order */
static int begin_with(struct sae *s, const num *r, const num *hide)
{
	struct point p;
	num n, zero = {};
	add_mod(&n, r, hide, &order);
	if (!usable(&n) || !load_point(&p, &s->pwe)) return -EAGAIN;
	store(s->scalar, &n);
	store(s->rand, r);
	times(&p, hide, &p);
	sub(&p.y, &zero, &p.y);
	return store_point(&s->element, &p) ? 0 : -EAGAIN;
}
int sae_begin(struct sae *s, const char *password, const u8 *name, size_t name_length, const u8 *us, const u8 *them, bool h2e)
{
	struct point p;
	u8 pair[12], b[64];
	num r, hide;
	int err = 0, i;

	memset(s, 0, sizeof(*s));
	s->h2e = h2e;
	sorted(us, them, pair);
	if (h2e) straight(password, name, name_length, NULL, 0, pair, &p); else err = hunt(password, pair, &p);
	if (err || !store_point(&s->pwe, &p)) return -EINVAL;
	for (err = -EAGAIN, i = 0; err && i < 100; i++) {
		get_random_bytes(b, 64);
		load(&r, b);
		load(&hide, b + 32);
		if (usable(&r) && usable(&hide)) err = begin_with(s, &r, &hide);
	}
	memzero_explicit(b, sizeof(b));
	memzero_explicit(&r, sizeof(r));
	memzero_explicit(&hide, sizeof(hide));
	memzero_explicit(&p, sizeof(p));
	return err;
}
int sae_commit(const struct sae *s, const u8 *token, size_t n, u8 *out)
{
	u8 *o = out;
	put_unaligned_le16(19, o);
	o += 2;
	if (n && !s->h2e) { memcpy(o, token, n); o += n; }
	memcpy(o, s->scalar, 32);
	memcpy(o + 32, &s->element, 64);
	o += 96;
	if (n && s->h2e) { *o++ = 255; *o++ = n + 1; *o++ = 93; memcpy(o, token, n); o += n; }
	return o - out;
}
int sae_heard_commit(struct sae *s, const u8 *in, size_t length)
{
	static const u8 zero[32];
	struct point p, e;
	struct sae_point k;
	u8 seed[32], both[64], context[32];
	num n, r, sum;

	if (length < SAE_COMMIT || get_unaligned_le16(in) != 19) return -EINVAL;
	memcpy(s->peer_scalar, in + 2, 32);
	memcpy(&s->peer_element, in + 34, 64);
	/* Our own letter, sent back to us? */
	if (!memcmp(s->peer_scalar, s->scalar, 32) || !memcmp(&s->peer_element, &s->element, 64)) return -EINVAL;
	load(&n, s->peer_scalar);
	if (!usable(&n) || !load_point(&e, &s->peer_element) || !load_point(&p, &s->pwe)) return -EINVAL;
	times(&p, &n, &p);
	plus(&p, &p, &e);
	load(&r, s->rand);
	times(&p, &r, &p);
	if (!store_point(&k, &p)) return -EINVAL;
	hmac_sha256_usingrawkey(zero, 32, k.x, 32, seed);
	load(&r, s->scalar);
	add_mod(&sum, &n, &r, &order);
	store(context, &sum);
	kdf(seed, 32, "SAE KCK and PMK", context, 32, both, 64);
	memcpy(s->kck, both, 32);
	memcpy(s->pmk, both + 32, 32);
	memcpy(s->pmkid, context, 16);
	memzero_explicit(&k, sizeof(k));
	memzero_explicit(&p, sizeof(p));
	memzero_explicit(&r, sizeof(r));
	memzero_explicit(seed, sizeof(seed));
	memzero_explicit(both, sizeof(both));
	return 0;
}
static void proof(const u8 kck[32], const u8 count[2], const u8 *s1, const struct sae_point *e1, const u8 *s2, const struct sae_point *e2, u8 out[32])
{
	struct hmac_sha256_ctx c;
	hmac_sha256_init_usingrawkey(&c, kck, 32);
	hmac_sha256_update(&c, count, 2);
	hmac_sha256_update(&c, s1, 32);
	hmac_sha256_update(&c, (const u8 *)e1, 64);
	hmac_sha256_update(&c, s2, 32);
	hmac_sha256_update(&c, (const u8 *)e2, 64);
	hmac_sha256_final(&c, out);
}
void sae_confirm(const struct sae *s, u16 count, u8 out[SAE_CONFIRM])
{
	put_unaligned_le16(count, out);
	proof(s->kck, out, s->scalar, &s->element, s->peer_scalar, &s->peer_element, out + 2);
}
int sae_heard_confirm(const struct sae *s, const u8 *in, size_t length)
{
	u8 x[32];
	if (length < SAE_CONFIRM) return -EINVAL;
	proof(s->kck, in, s->peer_scalar, &s->peer_element, s->scalar, &s->element, x);
	return crypto_memneq(x, in + 2, 32) ? -EACCES : 0;
}

/* ---- The four-way handshake with SHA256 and AES-CMAC ---- */

void wpa3_ptk(const u8 pmk[32], const u8 *a, const u8 *b, const u8 *m, const u8 *n, struct wpa_ptk *out)
{
	u8 d[76];
	if (memcmp(a, b, 6) > 0) swap(a, b);
	if (memcmp(m, n, 32) > 0) swap(m, n);
	memcpy(d, a, 6);
	memcpy(d + 6, b, 6);
	memcpy(d + 12, m, 32);
	memcpy(d + 44, n, 32);
	kdf(pmk, 32, "Pairwise key expansion", d, 76, (u8 *)out, 48);
}
void wpa3_mic(const u8 kck[16], const struct eapol_key *k, size_t length, u8 mic[16])
{
	static const u8 zero[16];
	size_t at = offsetof(struct eapol_key, mic);
	struct aes_cmac_key key;
	struct aes_cmac_ctx c;
	aes_cmac_preparekey(&key, kck, 16);
	aes_cmac_init(&c, &key);
	aes_cmac_update(&c, (const u8 *)k, at);
	aes_cmac_update(&c, zero, 16);
	aes_cmac_update(&c, (const u8 *)k + at + 16, length - at - 16);
	aes_cmac_final(&c, mic);
	memzero_explicit(&key, sizeof(key));
}

/* The standard's own example, 802.11-2020 annex J.10, both ways to the point */
static int __init sae_test(void)
{
	static const u8 a1[6] = { 0x4d,0x3f,0x2f,0xff,0xe3,0x87 }, a2[6] = { 0xa5,0xd8,0xaa,0x95,0x8e,0x3c };
	static const u8 b1[6] = { 0x00,0x09,0x5b,0x66,0xec,0x1e }, b2[6] = { 0x00,0x0b,0x6b,0xd9,0x02,0x46 };
	static const u8 rand[32] = { 0x99,0x24,0x65,0xfd,0x3d,0xaa,0x3c,0x60,0xaa,0x65,0x65,0xb7,0xf6,0x2a,0x2a,0x7f,0x2e,0x12,0xdd,0x12,0xf1,0x98,0xfa,0xf4,0xfb,0xed,0x89,0xd7,0xff,0x1a,0xce,0x94 };
	static const u8 hide[32] = { 0x95,0x07,0xa9,0x0f,0x77,0x7a,0x04,0x4d,0x6a,0x08,0x30,0xb9,0x1e,0xa3,0xd5,0xdd,0x70,0xbe,0xce,0x44,0xe1,0xac,0xff,0xb8,0x69,0x83,0xb5,0xe1,0xbf,0x9f,0xb3,0x22 };
	static const u8 ours[SAE_COMMIT] = { 0x13,0x00,0x2e,0x2c,0x0f,0x0d,0xb5,0x24,0x40,0xad,0x14,0x6d,0x96,0x71,0x14,0xce,0x00,0x5c,0xe1,0xea,0xb0,0xaa,0x2c,0x2e,0x5c,0x28,0x71,0xb7,0x74,0xf6,0xc2,0x57,0x5c,0x65,0xd5,0xad,0x9e,0x00,0x82,0x97,0x07,0xaa,0x36,0xba,0x8b,0x85,0x97,0x38,0xfc,0x96,0x1d,0x08,0x24,0x35,0x05,0xf4,0x7c,0x03,0x53,0x76,0xd7,0xac,0x4b,0xc8,0xd7,0xb9,0x50,0x83,0xbf,0x43,0x82,0x7d,0x0f,0xc3,0x1e,0xd7,0x78,0xdd,0x36,0x71,0xfd,0x21,0xa4,0x6d,0x10,0x91,0xd6,0x4b,0x6f,0x9a,0x1e,0x12,0x72,0x62,0x13,0x25,0xdb,0xe1 };
	static const u8 theirs[SAE_COMMIT] = { 0x13,0x00,0x59,0x1b,0x96,0xf3,0x39,0x7f,0xb9,0x45,0x10,0x08,0x48,0xe7,0xb5,0x50,0x54,0x3b,0x67,0x20,0xd8,0x83,0x37,0xee,0x93,0xfc,0x49,0xfd,0x6d,0xf7,0xe0,0x8b,0x52,0x23,0xe7,0x1b,0x9b,0xb0,0x48,0xd3,0x87,0x3f,0x20,0x55,0x69,0x53,0xa9,0x6c,0x91,0x53,0x6f,0xd8,0xee,0x6c,0xa9,0xb4,0xa6,0x8a,0x14,0x8b,0x05,0x6a,0x90,0x9b,0xe0,0x3e,0x83,0xae,0x20,0x8f,0x60,0xf8,0xef,0x55,0x37,0x85,0x80,0x74,0xdb,0x06,0x68,0x70,0x32,0x39,0x98,0x62,0x99,0x9b,0x51,0x1e,0x0a,0x15,0x52,0xa5,0xfe,0xa3,0x17,0xc2 };
	static const u8 pmk[32] = { 0x4e,0x4d,0xfa,0xb1,0xa2,0xdd,0x8a,0xc1,0xa9,0x17,0x90,0xf9,0x53,0xfa,0xaa,0x45,0x2a,0xe5,0xc6,0x87,0x3a,0xb7,0x5b,0x63,0x60,0x5b,0xa6,0x63,0xf8,0xa7,0xfe,0x59 };
	static const u8 x[32] = { 0xc9,0x30,0x49,0xb9,0xe6,0x40,0x00,0xf8,0x48,0x20,0x16,0x49,0xe9,0x99,0xf2,0xb5,0xc2,0x2d,0xea,0x69,0xb5,0x63,0x2c,0x9d,0xf4,0xd6,0x33,0xb8,0xaa,0x1f,0x6c,0x1e };
	static const u8 y[32] = { 0x73,0x63,0x4e,0x94,0xb5,0x3d,0x82,0xe7,0x38,0x3a,0x8d,0x25,0x81,0x99,0xd9,0xdc,0x1a,0x5e,0xe8,0x26,0x9d,0x06,0x03,0x82,0xcc,0xbf,0x33,0xe6,0x14,0xff,0x59,0xa0 };
	struct { struct sae s; struct sae_point q; u8 letter[SAE_COMMIT]; } *t = kzalloc(sizeof(*t), GFP_KERNEL);
	struct point p;
	u8 pair[12];
	num r, h;
	int bad = 0;

	if (!t) return 0;
	sorted(a1, a2, pair);
	bad |= hunt("mekmitasdigoat", pair, &p) || !store_point(&t->s.pwe, &p) ? 1 : 0;
	load(&r, rand);
	load(&h, hide);
	bad |= begin_with(&t->s, &r, &h) || sae_commit(&t->s, NULL, 0, t->letter) != SAE_COMMIT || memcmp(t->letter, ours, SAE_COMMIT) ? 2 : 0;
	bad |= sae_heard_commit(&t->s, theirs, SAE_COMMIT) || memcmp(t->s.pmk, pmk, 32) ? 4 : 0;
	sorted(b1, b2, pair);
	straight("mekmitasdigoat", (const u8 *)"byteme", 6, (const u8 *)"psk4internet", 12, pair, &p);
	bad |= !store_point(&t->q, &p) || memcmp(t->q.x, x, 32) || memcmp(t->q.y, y, 32) ? 8 : 0;
	kfree(t);
	if (bad) printk("graft: the WPA3 arithmetic is wrong (%d)\n", bad); else printk("graft: the WPA3 arithmetic passes its tests\n");
	return bad ? -EINVAL : 0;
}
subsys_initcall(sae_test);
