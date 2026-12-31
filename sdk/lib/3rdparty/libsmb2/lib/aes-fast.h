/*
 * PROJECT:     PawOS, addition to libsmb2
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     AES-128 that prepares its key once, and uses the processor's
 *              own AES instructions if it has them
 */
#ifndef _AES_FAST_H_
#define _AES_FAST_H_

#include <stddef.h>
#include <stdint.h>

typedef struct {
        uint8_t rk[176 + 16];   /* the 11 round keys, wherever they align */
        int ni;
} aes128_key;

void aes128_prepare(aes128_key *k, const uint8_t *key);

/* mac = E(mac ^ block) for every 16-byte block of p */
void aes128_cbc_mac(const aes128_key *k, uint8_t mac[16],
                    const uint8_t *p, size_t blocks);

/* p ^= E(counter), E(counter + 1)...; the last 4 bytes of ctr count,
 * big-endian. len may be any size. */
void aes128_ctr(const aes128_key *k, const uint8_t ctr[16],
                uint8_t *p, size_t len);

#endif
