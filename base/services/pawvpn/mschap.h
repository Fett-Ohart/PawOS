/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     MS-CHAP-V2, the sign-in with a name and a password that SSTP and IKEv2 servers use
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Written from RFC 2759 and 3079.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct MSCHAP
{
    uint8_t reply[24];          /* the answer to the server's challenge */
    uint8_t expect[20];         /* what the real server answers in return */
    uint8_t keys[32];           /* first the one this PC sends with, then the one it receives with */
    int answered;
} MSCHAP;

/* Of the password, in UTF-16LE */
void mschap_hash(uint8_t out[16], const uint8_t *utf16le, size_t size);
/* user: UTF-8, no longer than 519, may have a domain in front: OFFICE\anna */
void mschap_answer(MSCHAP *c, const char *user, const uint8_t hash[16], const uint8_t mine[16],
                   const uint8_t theirs[16]);
/* S=, then 40 digits. The real server knows the password and can say this, a false one can't */
int mschap_real(const MSCHAP *c, const uint8_t *text, size_t size);
/* E=691 R=1 C=...: why the server says no, a RAS error */
int mschap_error(const uint8_t *text, size_t size);

/* Pieces from outside: SymCrypt in PawOS, OpenSSL in the test on Linux */
void ms_md4(uint8_t out[16], const void *data, size_t size);
void ms_sha1(uint8_t out[20], const void *data, size_t size);
void ms_des(uint8_t out[8], const uint8_t key[8], const uint8_t in[8]);
void ms_random(void *out, size_t size);
void ms_wipe(void *data, size_t size);
