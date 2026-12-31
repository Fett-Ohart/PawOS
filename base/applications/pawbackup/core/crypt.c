/*
 * PROJECT:     PawOS Backup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Locks: AES-256-GCM and SHA-256 from Mbed TLS, and the code that people write down
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <string.h>
#include <mbedtls/gcm.h>
#include <mbedtls/sha256.h>
#include <mbedtls/platform_util.h>
#include "pb.h"

void pb_wipe(void *data, size_t size)
{
    mbedtls_platform_zeroize(data, size);
}

void pb_sha256(const void *data, size_t size, uint8_t out[32])
{
    mbedtls_sha256_ret(data, size, out, 0);
}

/* RFC 2104, over a and then b */
void pb_hmac(const uint8_t *key, size_t keysize, const void *a, size_t asize, const void *b, size_t bsize, uint8_t out[32])
{
    mbedtls_sha256_context sha;
    uint8_t pad[64], hashed[32];
    size_t i;

    if (keysize > sizeof(pad))
    {
        pb_sha256(key, keysize, hashed);
        key = hashed;
        keysize = sizeof(hashed);
    }

    memset(pad, 0x36, sizeof(pad));
    for (i = 0; i < keysize; i++)
        pad[i] ^= key[i];
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts_ret(&sha, 0);
    mbedtls_sha256_update_ret(&sha, pad, sizeof(pad));
    mbedtls_sha256_update_ret(&sha, a, asize);
    if (bsize)
        mbedtls_sha256_update_ret(&sha, b, bsize);
    mbedtls_sha256_finish_ret(&sha, out);

    for (i = 0; i < sizeof(pad); i++)
        pad[i] ^= 0x36 ^ 0x5c;
    mbedtls_sha256_starts_ret(&sha, 0);
    mbedtls_sha256_update_ret(&sha, pad, sizeof(pad));
    mbedtls_sha256_update_ret(&sha, out, 32);
    mbedtls_sha256_finish_ret(&sha, out);

    mbedtls_sha256_free(&sha);
    pb_wipe(pad, sizeof(pad));
    pb_wipe(hashed, sizeof(hashed));
}

static void make_nonce(uint32_t number, uint8_t nonce[12])
{
    memset(nonce, 0, 12);
    nonce[0] = (uint8_t)number;
    nonce[1] = (uint8_t)(number >> 8);
    nonce[2] = (uint8_t)(number >> 16);
    nonce[3] = (uint8_t)(number >> 24);
}

int pb_seal(const PB_KEY *key, uint32_t number, const void *aad, size_t aadsize, const uint8_t *in, size_t size, uint8_t *out)
{
    mbedtls_gcm_context gcm;
    uint8_t nonce[12];
    int good;

    make_nonce(number, nonce);
    mbedtls_gcm_init(&gcm);
    good = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key->b, 256) == 0 &&
           mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, size, nonce, sizeof(nonce), aad, aadsize,
                                     in, out, PB_TAG_SIZE, out + size) == 0;
    mbedtls_gcm_free(&gcm);
    return good;
}

/* size is without the tag */
int pb_unseal(const PB_KEY *key, uint32_t number, const void *aad, size_t aadsize, const uint8_t *in, size_t size, uint8_t *out)
{
    mbedtls_gcm_context gcm;
    uint8_t nonce[12];
    int good;

    make_nonce(number, nonce);
    mbedtls_gcm_init(&gcm);
    good = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key->b, 256) == 0 &&
           mbedtls_gcm_auth_decrypt(&gcm, size, nonce, sizeof(nonce), aad, aadsize,
                                    in + size, PB_TAG_SIZE, in, out) == 0;
    mbedtls_gcm_free(&gcm);
    return good;
}

/* Without I, O, 0 and 1, which look alike */
static const char Letters[33] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

static char check_letter(const char *letters)
{
    uint8_t hash[32];
    pb_sha256(letters, PB_CODE_LENGTH - 1, hash);
    return Letters[hash[0] & 31];
}

static void write_code(const char *letters, char code[PB_CODE_TEXT])
{
    int i, j = 0;
    for (i = 0; i < PB_CODE_LENGTH; i++)
    {
        if (i && i % 5 == 0)
            code[j++] = '-';
        code[j++] = letters[i];
    }
    code[j] = 0;
}

/* 24 random letters are 120 bits, too many to try. The last one finds typos. */
int pb_code_make(char code[PB_CODE_TEXT])
{
    char letters[PB_CODE_LENGTH];
    uint8_t random[PB_CODE_LENGTH - 1];
    int i;

    if (!os_random(random, sizeof(random)))
        return 0;
    for (i = 0; i < PB_CODE_LENGTH - 1; i++)
        letters[i] = Letters[random[i] & 31];
    letters[PB_CODE_LENGTH - 1] = check_letter(letters);
    write_code(letters, code);
    pb_wipe(random, sizeof(random));
    pb_wipe(letters, sizeof(letters));
    return 1;
}

int pb_code_read(const char *typed, char code[PB_CODE_TEXT])
{
    char letters[PB_CODE_LENGTH];
    int count = 0;

    for (; *typed; typed++)
    {
        char c = *typed;
        if (c == '-' || c == ' ' || c == '\t' || c == '\r' || c == '\n')
            continue;
        if (c >= 'a' && c <= 'z')
            c -= 'a' - 'A';
        if (!strchr(Letters, c) || count == PB_CODE_LENGTH)
            return 0;
        letters[count++] = c;
    }
    if (count != PB_CODE_LENGTH || letters[PB_CODE_LENGTH - 1] != check_letter(letters))
        return 0;
    write_code(letters, code);
    return 1;
}
