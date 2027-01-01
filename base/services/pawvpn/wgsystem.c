/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The cryptography that comes from the system: SymCrypt and the random numbers
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <ntsecapi.h>
#include <symcrypt.h>
#include "wgcrypto.h"
#include "mschap.h"

SYMCRYPT_ENVIRONMENT_DEFS(WindowsUsermodeWin8_1nLater);

void wg_seal(uint8_t *out, const uint8_t key[WG_KEY], const uint8_t nonce[12], const void *ad, size_t adlen,
             const uint8_t *in, size_t len)
{
    SymCryptChaCha20Poly1305Encrypt(key, WG_KEY, nonce, 12, ad, adlen, in, out, len, out + len, WG_TAG);
}

int wg_open(uint8_t *out, const uint8_t key[WG_KEY], const uint8_t nonce[12], const void *ad, size_t adlen,
            const uint8_t *in, size_t len)
{
    if (len < WG_TAG)
        return 0;
    return SymCryptChaCha20Poly1305Decrypt(key, WG_KEY, nonce, 12, ad, adlen, in, out, len - WG_TAG,
                                           in + len - WG_TAG, WG_TAG) == SYMCRYPT_NO_ERROR;
}

void wg_random(void *out, size_t len)
{
    /* Without random numbers there is no safe connection at all */
    if (!RtlGenRandom(out, (ULONG)len))
        RaiseException(ERROR_INTERNAL_ERROR, EXCEPTION_NONCONTINUABLE, 0, NULL);
}

void wg_wipe(void *data, size_t len)
{
    SymCryptWipe(data, len);
}

/* MS-CHAP-V2 is from a time when MD4 and DES were good enough. Here it only ever runs inside an encrypted connection */

void ms_md4(uint8_t out[16], const void *data, size_t size)
{
    SymCryptMd4(data, size, out);
}

void ms_sha1(uint8_t out[20], const void *data, size_t size)
{
    SymCryptSha1(data, size, out);
}

void ms_des(uint8_t out[8], const uint8_t key[8], const uint8_t in[8])
{
    SYMCRYPT_DES_EXPANDED_KEY Key;

    SymCryptDesExpandKey(&Key, key, 8);
    SymCryptDesEncrypt(&Key, in, out);
    SymCryptWipeKnownSize(&Key, sizeof(Key));
}

void ms_random(void *out, size_t size)
{
    wg_random(out, size);
}

void ms_wipe(void *data, size_t size)
{
    SymCryptWipe(data, size);
}
