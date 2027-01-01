/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Curve25519 key agreement (RFC 7748), in constant time
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Numbers modulo 2^255-19 are kept in ten limbs of 26 and 25 bits in turn, so
 * that products fit 64 bits on every compiler.
 */

#include <string.h>
#include "wgcrypto.h"

typedef int64_t fe[10];

static const int bits[10] = { 26, 25, 26, 25, 26, 25, 26, 25, 26, 25 };

static void fe_carry(fe h)
{
    int round, i;
    int64_t c;

    for (round = 0; round < 2; round++)
    {
        for (i = 0; i < 10; i++)
        {
            /* Rounds to the nearest, so limbs stay small on both sides of zero */
            c = (h[i] + ((int64_t)1 << (bits[i] - 1))) >> bits[i];
            h[i] -= c * ((int64_t)1 << bits[i]);
            if (i == 9)
                h[0] += c * 19;
            else
                h[i + 1] += c;
        }
    }
}

static void fe_mul(fe out, const fe f, const fe g)
{
    fe h;
    int i, j;

    memset(h, 0, sizeof(h));
    for (i = 0; i < 10; i++)
    {
        for (j = 0; j < 10; j++)
        {
            /* Two odd limbs meet half a bit too low each; past 2^255 a product comes back times 19 */
            int64_t p = f[i] * g[j] * ((i & j & 1) ? 2 : 1);

            if (i + j >= 10)
                h[i + j - 10] += p * 19;
            else
                h[i + j] += p;
        }
    }
    fe_carry(h);
    memcpy(out, h, sizeof(h));
}

static void fe_add(fe out, const fe f, const fe g)
{
    int i;
    for (i = 0; i < 10; i++)
        out[i] = f[i] + g[i];
}

static void fe_sub(fe out, const fe f, const fe g)
{
    int i;
    for (i = 0; i < 10; i++)
        out[i] = f[i] - g[i];
}

static void fe_swap(fe f, fe g, int64_t yes)
{
    int i;
    int64_t mask = -yes, t;

    for (i = 0; i < 10; i++)
    {
        t = mask & (f[i] ^ g[i]);
        f[i] ^= t;
        g[i] ^= t;
    }
}

static void fe_load(fe out, const uint8_t in[32])
{
    int i, b, at = 0;

    for (i = 0; i < 10; i++)
    {
        out[i] = 0;
        for (b = 0; b < bits[i]; b++, at++)
            out[i] |= (int64_t)((in[at >> 3] >> (at & 7)) & 1) << b;
    }
}

static void fe_store(uint8_t out[32], const fe in)
{
    fe h, t;
    int i, b, at = 0;
    int64_t c, keep;

    memcpy(h, in, sizeof(h));
    fe_carry(h);
    /* Make it positive: add 2p, then carry everything upwards */
    h[0] += 2 * ((1 << 26) - 19);
    for (i = 1; i < 10; i++)
        h[i] += 2 * (((int64_t)1 << bits[i]) - 1);
    for (b = 0; b < 3; b++)
    {
        for (i = 0; i < 10; i++)
        {
            c = h[i] >> bits[i];
            h[i] -= c << bits[i];
            if (i == 9)
                h[0] += c * 19;
            else
                h[i + 1] += c;
        }
    }
    /* Take p away once, if it fits */
    c = 19;
    for (i = 0; i < 10; i++)
    {
        t[i] = h[i] + c;
        c = t[i] >> bits[i];
        t[i] -= c << bits[i];
    }
    keep = -c;      /* all ones: h was p or more, t is h - p */
    for (i = 0; i < 10; i++)
        h[i] = (h[i] & ~keep) | (t[i] & keep);

    memset(out, 0, 32);
    for (i = 0; i < 10; i++)
        for (b = 0; b < bits[i]; b++, at++)
            out[at >> 3] |= (uint8_t)(((h[i] >> b) & 1) << (at & 7));
}

/* 1/z = z^(p-2) */
static void fe_invert(fe out, const fe z)
{
    fe r;
    int i;

    memcpy(r, z, sizeof(r));
    /* p - 2 = 2^255 - 21: all ones except for bits 2 and 4 */
    for (i = 253; i >= 0; i--)
    {
        fe_mul(r, r, r);
        if (i != 2 && i != 4)
            fe_mul(r, r, z);
    }
    memcpy(out, r, sizeof(r));
}

/* 0: the other side's point is one of the few that give everybody the same result */
int wg_x25519(uint8_t out[WG_KEY], const uint8_t secret[WG_KEY], const uint8_t point[WG_KEY])
{
    uint8_t e[32], any = 0;
    fe x1, x2, z2, x3, z3, a, aa, b, bb, c, d, da, cb, t, u;
    int64_t swap = 0, bit;
    int i;

    memcpy(e, secret, 32);
    e[0] &= 248;
    e[31] = (e[31] & 127) | 64;

    fe_load(x1, point);     /* leaves the top bit out, as the RFC wants */
    memset(x2, 0, sizeof(x2)); x2[0] = 1;
    memset(z2, 0, sizeof(z2));
    memcpy(x3, x1, sizeof(x3));
    memset(z3, 0, sizeof(z3)); z3[0] = 1;

    for (i = 254; i >= 0; i--)
    {
        bit = (e[i >> 3] >> (i & 7)) & 1;
        swap ^= bit;
        fe_swap(x2, x3, swap);
        fe_swap(z2, z3, swap);
        swap = bit;

        fe_add(a, x2, z2);
        fe_mul(aa, a, a);
        fe_sub(b, x2, z2);
        fe_mul(bb, b, b);
        fe_sub(u, aa, bb);
        fe_add(c, x3, z3);
        fe_sub(d, x3, z3);
        fe_mul(da, d, a);
        fe_mul(cb, c, b);
        fe_add(t, da, cb);
        fe_mul(x3, t, t);
        fe_sub(t, da, cb);
        fe_mul(t, t, t);
        fe_mul(z3, x1, t);
        fe_mul(x2, aa, bb);
        memset(t, 0, sizeof(t));
        t[0] = 121665;
        fe_mul(t, t, u);
        fe_add(t, aa, t);
        fe_mul(z2, u, t);
    }
    fe_swap(x2, x3, swap);
    fe_swap(z2, z3, swap);

    fe_invert(z2, z2);
    fe_mul(x2, x2, z2);
    fe_store(out, x2);
    for (i = 0; i < 32; i++)
        any |= out[i];

    wg_wipe(e, sizeof(e));
    wg_wipe(x2, sizeof(x2));
    wg_wipe(z2, sizeof(z2));
    wg_wipe(x3, sizeof(x3));
    wg_wipe(z3, sizeof(z3));
    return any != 0;
}
