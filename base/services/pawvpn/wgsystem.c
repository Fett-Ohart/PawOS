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
