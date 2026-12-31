/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     BLAKE2s (RFC 7693), HMAC and HKDF with it, and XChaCha20-Poly1305
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "wgcrypto.h"
#include <string.h>

static uint32_t
load32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void
store32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

static const uint32_t blake2s_iv[8] =
{
    0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A, 0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19
};

static const uint8_t sigma[10][16] =
{
    { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
    { 14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3 },
    { 11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4 },
    { 7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8 },
    { 9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13 },
    { 2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9 },
    { 12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11 },
    { 13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10 },
    { 6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5 },
    { 10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0 },
};

static void
blake2s_block(blake2s_ctx *ctx, int last)
{
    uint32_t v[16], m[16];
    int i, r;

    for (i = 0; i < 8; ++i)
    {
        v[i] = ctx->h[i];
        v[i + 8] = blake2s_iv[i];
    }
    v[12] ^= ctx->t[0];
    v[13] ^= ctx->t[1];
    if (last)
        v[14] = ~v[14];
    for (i = 0; i < 16; ++i)
        m[i] = load32(ctx->buf + 4 * i);

#define G(a, b, c, d, x, y) \
    v[a] += v[b] + (x); v[d] = ROR(v[d] ^ v[a], 16); v[c] += v[d]; v[b] = ROR(v[b] ^ v[c], 12); \
    v[a] += v[b] + (y); v[d] = ROR(v[d] ^ v[a], 8);  v[c] += v[d]; v[b] = ROR(v[b] ^ v[c], 7)
    for (r = 0; r < 10; ++r)
    {
        const uint8_t *s = sigma[r];
        G(0, 4, 8, 12, m[s[0]], m[s[1]]);
        G(1, 5, 9, 13, m[s[2]], m[s[3]]);
        G(2, 6, 10, 14, m[s[4]], m[s[5]]);
        G(3, 7, 11, 15, m[s[6]], m[s[7]]);
        G(0, 5, 10, 15, m[s[8]], m[s[9]]);
        G(1, 6, 11, 12, m[s[10]], m[s[11]]);
        G(2, 7, 8, 13, m[s[12]], m[s[13]]);
        G(3, 4, 9, 14, m[s[14]], m[s[15]]);
    }
#undef G
    for (i = 0; i < 8; ++i)
        ctx->h[i] ^= v[i] ^ v[i + 8];
}

void
blake2s_start(blake2s_ctx *ctx, size_t out, const uint8_t *key, size_t keylen)
{
    memset(ctx, 0, sizeof(*ctx));
    memcpy(ctx->h, blake2s_iv, sizeof(ctx->h));
    ctx->h[0] ^= 0x01010000 ^ (uint32_t)(keylen << 8) ^ (uint32_t)out;
    ctx->out = out;
    if (keylen)
    {
        memcpy(ctx->buf, key, keylen);
        ctx->len = 64;
    }
}

void
blake2s_add(blake2s_ctx *ctx, const void *data, size_t len)
{
    const uint8_t *in = data;
    size_t part;

    while (len)
    {
        /* The last block is only known at the end */
        if (ctx->len == 64)
        {
            ctx->t[0] += 64;
            if (ctx->t[0] < 64)
                ++ctx->t[1];
            blake2s_block(ctx, 0);
            ctx->len = 0;
        }
        part = 64 - ctx->len;
        if (part > len)
            part = len;
        memcpy(ctx->buf + ctx->len, in, part);
        ctx->len += part;
        in += part;
        len -= part;
    }
}

void
blake2s_end(blake2s_ctx *ctx, uint8_t *out)
{
    uint8_t full[32];
    int i;

    ctx->t[0] += (uint32_t)ctx->len;
    if (ctx->t[0] < ctx->len)
        ++ctx->t[1];
    memset(ctx->buf + ctx->len, 0, 64 - ctx->len);
    blake2s_block(ctx, 1);
    for (i = 0; i < 8; ++i)
        store32(full + 4 * i, ctx->h[i]);
    memcpy(out, full, ctx->out);
    wg_wipe(full, sizeof(full));
    wg_wipe(ctx, sizeof(*ctx));
}

void
wg_hash2(uint8_t out[WG_KEY], const void *a, size_t alen, const void *b, size_t blen)
{
    blake2s_ctx ctx;

    blake2s_start(&ctx, WG_KEY, NULL, 0);
    blake2s_add(&ctx, a, alen);
    blake2s_add(&ctx, b, blen);
    blake2s_end(&ctx, out);
}

void
wg_mac(uint8_t out[16], const uint8_t *key, size_t keylen, const void *data, size_t len)
{
    blake2s_ctx ctx;

    blake2s_start(&ctx, 16, key, keylen);
    blake2s_add(&ctx, data, len);
    blake2s_end(&ctx, out);
}

static void
hmac(uint8_t out[WG_KEY], const uint8_t key[WG_KEY], const void *a, size_t alen, const void *b, size_t blen)
{
    blake2s_ctx ctx;
    uint8_t pad[64], inner[WG_KEY];
    int i;

    memset(pad, 0x36, sizeof(pad));
    for (i = 0; i < WG_KEY; ++i)
        pad[i] ^= key[i];
    blake2s_start(&ctx, WG_KEY, NULL, 0);
    blake2s_add(&ctx, pad, sizeof(pad));
    blake2s_add(&ctx, a, alen);
    blake2s_add(&ctx, b, blen);
    blake2s_end(&ctx, inner);

    for (i = 0; i < 64; ++i)
        pad[i] ^= 0x36 ^ 0x5C;
    blake2s_start(&ctx, WG_KEY, NULL, 0);
    blake2s_add(&ctx, pad, sizeof(pad));
    blake2s_add(&ctx, inner, sizeof(inner));
    blake2s_end(&ctx, out);
    wg_wipe(pad, sizeof(pad));
    wg_wipe(inner, sizeof(inner));
}

void
wg_kdf(uint8_t *out1, uint8_t *out2, uint8_t *out3, const uint8_t key[WG_KEY], const void *in, size_t len)
{
    uint8_t secret[WG_KEY], t[WG_KEY], count = 1;

    hmac(secret, key, in, len, NULL, 0);
    hmac(t, secret, &count, 1, NULL, 0);
    memcpy(out1, t, WG_KEY);
    if (out2)
    {
        count = 2;
        hmac(t, secret, t, WG_KEY, &count, 1);
        memcpy(out2, t, WG_KEY);
    }
    if (out3)
    {
        count = 3;
        hmac(t, secret, t, WG_KEY, &count, 1);
        memcpy(out3, t, WG_KEY);
    }
    wg_wipe(secret, sizeof(secret));
    wg_wipe(t, sizeof(t));
}

static void
hchacha20(uint8_t out[32], const uint8_t key[32], const uint8_t nonce[16])
{
    uint32_t x[16];
    int i;

    x[0] = 0x61707865; x[1] = 0x3320646e; x[2] = 0x79622d32; x[3] = 0x6b206574;
    for (i = 0; i < 8; ++i)
        x[4 + i] = load32(key + 4 * i);
    for (i = 0; i < 4; ++i)
        x[12 + i] = load32(nonce + 4 * i);
#define Q(a, b, c, d) \
    x[a] += x[b]; x[d] = ROL(x[d] ^ x[a], 16); x[c] += x[d]; x[b] = ROL(x[b] ^ x[c], 12); \
    x[a] += x[b]; x[d] = ROL(x[d] ^ x[a], 8);  x[c] += x[d]; x[b] = ROL(x[b] ^ x[c], 7)
    for (i = 0; i < 10; ++i)
    {
        Q(0, 4, 8, 12); Q(1, 5, 9, 13); Q(2, 6, 10, 14); Q(3, 7, 11, 15);
        Q(0, 5, 10, 15); Q(1, 6, 11, 12); Q(2, 7, 8, 13); Q(3, 4, 9, 14);
    }
#undef Q
    for (i = 0; i < 4; ++i)
    {
        store32(out + 4 * i, x[i]);
        store32(out + 16 + 4 * i, x[12 + i]);
    }
    wg_wipe(x, sizeof(x));
}

int
wg_xopen(uint8_t *out, const uint8_t key[WG_KEY], const uint8_t nonce[24], const void *ad, size_t adlen,
         const uint8_t *in, size_t len)
{
    uint8_t sub[WG_KEY], small[12] = { 0 };
    int ok;

    hchacha20(sub, key, nonce);
    memcpy(small + 4, nonce + 16, 8);
    ok = wg_open(out, sub, small, ad, adlen, in, len);
    wg_wipe(sub, sizeof(sub));
    return ok;
}

int
wg_equal(const void *a, const void *b, size_t len)
{
    const volatile uint8_t *x = a, *y = b;
    uint8_t diff = 0;

    while (len--)
        diff |= *x++ ^ *y++;
    return diff == 0;
}

void
wg_public_key(uint8_t out[WG_KEY], const uint8_t secret[WG_KEY])
{
    static const uint8_t base[WG_KEY] = { 9 };

    wg_x25519(out, secret, base);
}
