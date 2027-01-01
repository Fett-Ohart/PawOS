/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The cryptography of IKEv2, done by SymCrypt
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

/* Did the one whom the certificate belongs to sign the data? Kind and hash as in ikev2.h */
BOOL CheckSignature(PCCERT_CONTEXT Cert, int Kind, int HashKind, const void *Data, SIZE_T Size, const void *Signature,
                    SIZE_T SignatureSize);
