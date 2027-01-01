/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The cryptography that WireGuard needs
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#define WG_KEY      32
#define WG_TAG      16

typedef struct { uint32_t h[8]; uint32_t t[2]; uint8_t buf[64]; size_t len; size_t out; } blake2s_ctx;

void blake2s_start(blake2s_ctx *ctx, size_t out, const uint8_t *key, size_t keylen);
void blake2s_add(blake2s_ctx *ctx, const void *data, size_t len);
void blake2s_end(blake2s_ctx *ctx, uint8_t *out);

/* Pieces from outside: SymCrypt in PawOS, OpenSSL in the test on Linux. Not 0 = it worked. */
int wg_x25519(uint8_t out[WG_KEY], const uint8_t secret[WG_KEY], const uint8_t point[WG_KEY]);
void wg_seal(uint8_t *out, const uint8_t key[WG_KEY], const uint8_t nonce[12], const void *ad, size_t adlen,
             const uint8_t *in, size_t len);
int wg_open(uint8_t *out, const uint8_t key[WG_KEY], const uint8_t nonce[12], const void *ad, size_t adlen,
            const uint8_t *in, size_t len);
void wg_random(void *out, size_t len);
void wg_wipe(void *data, size_t len);

/* Made of those */
void wg_hash2(uint8_t out[WG_KEY], const void *a, size_t alen, const void *b, size_t blen);
void wg_mac(uint8_t out[16], const uint8_t *key, size_t keylen, const void *data, size_t len);
/* HKDF; out2 and out3 may be NULL */
void wg_kdf(uint8_t *out1, uint8_t *out2, uint8_t *out3, const uint8_t key[WG_KEY], const void *in, size_t len);
int wg_xopen(uint8_t *out, const uint8_t key[WG_KEY], const uint8_t nonce[24], const void *ad, size_t adlen,
             const uint8_t *in, size_t len);
int wg_equal(const void *a, const void *b, size_t len);
void wg_public_key(uint8_t out[WG_KEY], const uint8_t secret[WG_KEY]);
