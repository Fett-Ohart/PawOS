/*
 * PROJECT:     PawOS, addition to libsmb2
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     AES-128 that prepares its key once, and uses the processor's
 *              own AES instructions if it has them
 *
 * libsmb2's own AES prepares the key again for every 16 bytes. Encrypting a
 * film that way is slower than the network.
 */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>
#include "aes-fast.h"

static const uint8_t sbox[256] = {
        0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b,
        0xfe, 0xd7, 0xab, 0x76, 0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0,
        0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0, 0xb7, 0xfd, 0x93, 0x26,
        0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
        0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2,
        0xeb, 0x27, 0xb2, 0x75, 0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0,
        0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84, 0x53, 0xd1, 0x00, 0xed,
        0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
        0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f,
        0x50, 0x3c, 0x9f, 0xa8, 0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5,
        0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2, 0xcd, 0x0c, 0x13, 0xec,
        0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
        0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14,
        0xde, 0x5e, 0x0b, 0xdb, 0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c,
        0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79, 0xe7, 0xc8, 0x37, 0x6d,
        0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
        0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f,
        0x4b, 0xbd, 0x8b, 0x8a, 0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e,
        0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e, 0xe1, 0xf8, 0x98, 0x11,
        0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
        0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f,
        0xb0, 0x54, 0xbb, 0x16
};

#define RK(k) ((uint8_t *)(((uintptr_t)(k)->rk + 15) & ~(uintptr_t)15))

#if defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
#define HAVE_NI 1
typedef long long v2di __attribute__((vector_size(16)));
typedef long long v2diu __attribute__((vector_size(16), aligned(1)));
#define NI __attribute__((target("aes,sse2")))

static int has_ni(void)
{
        static int known;       /* 0 = not asked, 1 = no, 2 = yes */
        unsigned a = 1, b, c = 0, d;

        if (!known) {
#ifdef __x86_64__
                __asm__ __volatile__("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
#else
                __asm__ __volatile__("xchgl %%ebx, %1; cpuid; xchgl %%ebx, %1"
                                     : "+a"(a), "=&r"(b), "+c"(c), "=d"(d));
#endif
                (void)b;
                known = ((c >> 25) & 1) && ((d >> 26) & 1) ? 2 : 1;
        }
        return known == 2;
}

NI static void ni_cbc_mac(const v2di *rk, uint8_t *mac, const uint8_t *p, size_t n)
{
        v2di m = *(const v2diu *)mac;
        int r;

        for (; n; n--, p += 16) {
                m ^= *(const v2diu *)p ^ rk[0];
                for (r = 1; r < 10; r++) {
                        m = __builtin_ia32_aesenc128(m, rk[r]);
                }
                m = __builtin_ia32_aesenclast128(m, rk[10]);
        }
        *(v2diu *)mac = m;
}

NI static void ni_ctr4(const v2di *rk, const uint8_t *ctr, uint32_t n, uint8_t *p)
{
        uint8_t b[64];
        v2di v[4];
        int i, r;

        for (i = 0; i < 4; i++, n++) {
                memcpy(b + 16 * i, ctr, 12);
                b[16 * i + 12] = (uint8_t)(n >> 24);
                b[16 * i + 13] = (uint8_t)(n >> 16);
                b[16 * i + 14] = (uint8_t)(n >> 8);
                b[16 * i + 15] = (uint8_t)n;
                v[i] = *(const v2diu *)(b + 16 * i) ^ rk[0];
        }
        for (r = 1; r < 10; r++) {
                v[0] = __builtin_ia32_aesenc128(v[0], rk[r]);
                v[1] = __builtin_ia32_aesenc128(v[1], rk[r]);
                v[2] = __builtin_ia32_aesenc128(v[2], rk[r]);
                v[3] = __builtin_ia32_aesenc128(v[3], rk[r]);
        }
        for (i = 0; i < 4; i++) {
                *(v2diu *)(p + 16 * i) ^= __builtin_ia32_aesenclast128(v[i], rk[10]);
        }
}
#endif

static uint8_t xtime(uint8_t x)
{
        return (uint8_t)((x << 1) ^ ((x >> 7) * 0x1b));
}

static void block(const uint8_t *rk, uint8_t *s)
{
        uint8_t t[16];
        int r, i;

        for (i = 0; i < 16; i++) s[i] ^= rk[i];
        for (r = 1; r <= 10; r++) {
                for (i = 0; i < 16; i++) t[i] = sbox[s[(i + 4 * (i & 3)) & 15]];
                if (r < 10) {
                        for (i = 0; i < 16; i += 4) {
                                uint8_t a = t[i], b = t[i + 1], c = t[i + 2],
                                        d = t[i + 3], e = a ^ b ^ c ^ d;
                                t[i]     = a ^ e ^ xtime(a ^ b);
                                t[i + 1] = b ^ e ^ xtime(b ^ c);
                                t[i + 2] = c ^ e ^ xtime(c ^ d);
                                t[i + 3] = d ^ e ^ xtime(d ^ a);
                        }
                }
                for (i = 0; i < 16; i++) s[i] = t[i] ^ rk[16 * r + i];
        }
}

void aes128_prepare(aes128_key *k, const uint8_t *key)
{
        uint8_t *w = RK(k), rcon = 1;
        int i;

        memcpy(w, key, 16);
        for (i = 16; i < 176; i += 4) {
                uint8_t t[4];
                memcpy(t, w + i - 4, 4);
                if (i % 16 == 0) {
                        uint8_t x = t[0];
                        t[0] = sbox[t[1]] ^ rcon;
                        t[1] = sbox[t[2]];
                        t[2] = sbox[t[3]];
                        t[3] = sbox[x];
                        rcon = xtime(rcon);
                }
                w[i] = w[i - 16] ^ t[0];
                w[i + 1] = w[i - 15] ^ t[1];
                w[i + 2] = w[i - 14] ^ t[2];
                w[i + 3] = w[i - 13] ^ t[3];
        }
#ifdef HAVE_NI
        k->ni = has_ni();
#else
        k->ni = 0;
#endif
}

void aes128_cbc_mac(const aes128_key *k, uint8_t mac[16],
                    const uint8_t *p, size_t blocks)
{
        int i;

#ifdef HAVE_NI
        if (k->ni) {
                ni_cbc_mac((const v2di *)RK(k), mac, p, blocks);
                return;
        }
#endif
        for (; blocks; blocks--, p += 16) {
                for (i = 0; i < 16; i++) mac[i] ^= p[i];
                block(RK(k), mac);
        }
}

void aes128_ctr(const aes128_key *k, const uint8_t ctr[16],
                uint8_t *p, size_t len)
{
        uint32_t n = ((uint32_t)ctr[12] << 24) | ((uint32_t)ctr[13] << 16) |
                     ((uint32_t)ctr[14] << 8) | ctr[15];
        uint8_t s[16];
        size_t i, l;

#ifdef HAVE_NI
        if (k->ni) {
                uint8_t last[64];

                for (; len >= 64; len -= 64, p += 64, n += 4) {
                        ni_ctr4((const v2di *)RK(k), ctr, n, p);
                }
                if (len) {
                        memset(last, 0, sizeof(last));
                        memcpy(last, p, len);
                        ni_ctr4((const v2di *)RK(k), ctr, n, last);
                        memcpy(p, last, len);
                }
                return;
        }
#endif
        for (; len; len -= l, p += l, n++) {
                memcpy(s, ctr, 12);
                s[12] = (uint8_t)(n >> 24);
                s[13] = (uint8_t)(n >> 16);
                s[14] = (uint8_t)(n >> 8);
                s[15] = (uint8_t)n;
                block(RK(k), s);
                l = len > 16 ? 16 : len;
                for (i = 0; i < l; i++) p[i] ^= s[i];
        }
}
