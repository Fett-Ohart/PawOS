/* -*-  mode:c; tab-width:8; c-basic-offset:8; indent-tabs-mode:nil;  -*- */
/*
   Copyright (C) 2019 by Ronnie Sahlberg <ronniesahlberg@gmail.com>

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU Lesser General Public License as published by
   the Free Software Foundation; either version 2.1 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU Lesser General Public License for more details.

   You should have received a copy of the GNU Lesser General Public License
   along with this program; if not, see <http://www.gnu.org/licenses/>.
*/
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#ifdef HAVE_STDINT_H
#include <stdint.h>
#endif

#ifdef HAVE_ARPA_INET_H
#include <arpa/inet.h>
#endif 

#include <stdio.h>
#include <string.h>

#include "compat.h"

#include "portable-endian.h"
#include "aes-fast.h"

static void aes_ccm_generate_b0(unsigned char *nonce, size_t nlen,
                                size_t alen, size_t plen, size_t mlen,
                                unsigned char *buf)
{
        uint32_t len;

        memset(buf, 0, 16);
        if (alen) {
                buf[0] |= 0x40;                   /* Adata */
        }
        buf[0] |= (((mlen - 2) / 2) << 3) & 0x38; /* M' */
        buf[0] |= (15 - nlen - 1) & 0x07;         /* L' */

        len = htobe32((uint32_t)plen);
        memcpy(&buf[12], &len, 4);
        memcpy(&buf[1], nonce, nlen);
}

/* PawOS: the same sums as upstream, but the key is prepared once and whole runs
 * of blocks go to aes-fast.c. */
static void ccm_mac(const aes128_key *k,
                    unsigned char *nonce, size_t nlen,
                    unsigned char *aad, size_t alen,
                    unsigned char *p, size_t plen,
                    unsigned char mac[16], size_t mlen)
{
        unsigned char b[16];
        size_t l;

        memset(mac, 0, 16);
        aes_ccm_generate_b0(nonce, nlen, alen, plen, mlen, &b[0]);
        aes128_cbc_mac(k, mac, b, 1);

        if (alen) {
                memset(b, 0, 16);
                b[0] = (unsigned char)(alen >> 8);
                b[1] = (unsigned char)alen;
                l = (alen > 14) ? 14 : alen;
                memcpy(&b[2], aad, l);
                aes128_cbc_mac(k, mac, b, 1);
                for (aad += l, alen -= l; alen; aad += l, alen -= l) {
                        l = (alen > 16) ? 16 : alen;
                        memset(b, 0, 16);
                        memcpy(b, aad, l);
                        aes128_cbc_mac(k, mac, b, 1);
                }
        }

        aes128_cbc_mac(k, mac, p, plen / 16);
        if (plen % 16) {
                memset(b, 0, 16);
                memcpy(b, p + plen / 16 * 16, plen % 16);
                aes128_cbc_mac(k, mac, b, 1);
        }
}

static void ccm_counter(unsigned char *nonce, size_t nlen, unsigned char i,
                        unsigned char ctr[16])
{
        memset(ctr, 0, 16);
        ctr[0] = (15 - nlen - 1) & 0x07;
        memcpy(&ctr[1], nonce, nlen);
        ctr[15] = i;
}

void aes128ccm_encrypt(unsigned char *key,
                       unsigned char *nonce, size_t nlen,
                       unsigned char *aad, size_t alen,
                       unsigned char *p, size_t plen,
                       unsigned char *m, size_t mlen)
{
        unsigned char ctr[16], mac[16];
        aes128_key k;

        aes128_prepare(&k, key);
        ccm_mac(&k, nonce, nlen, aad, alen, p, plen, mac, mlen);
        ccm_counter(nonce, nlen, 0, ctr);
        aes128_ctr(&k, ctr, mac, 16);
        memcpy(m, mac, mlen);
        ccm_counter(nonce, nlen, 1, ctr);
        aes128_ctr(&k, ctr, p, plen);
}

int aes128ccm_decrypt(unsigned char *key,
                      unsigned char *nonce, size_t nlen,
                      unsigned char *aad, size_t alen,
                      unsigned char *p, size_t plen,
                      unsigned char *m, size_t mlen)
{
        unsigned char ctr[16], mac[16], diff = 0;
        aes128_key k;
        size_t i;

        aes128_prepare(&k, key);
        ccm_counter(nonce, nlen, 1, ctr);
        aes128_ctr(&k, ctr, p, plen);
        ccm_mac(&k, nonce, nlen, aad, alen, p, plen, mac, mlen);
        ccm_counter(nonce, nlen, 0, ctr);
        aes128_ctr(&k, ctr, mac, 16);
        for (i = 0; i < mlen; i++) {
                diff |= mac[i] ^ m[i];
        }
        return diff;
}
