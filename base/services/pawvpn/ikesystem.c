/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The cryptography of IKEv2, done by SymCrypt
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>
#include <symcrypt.h>
#include "ikev2.h"
#include "ikesystem.h"
#include "wgcrypto.h"

/* The prime numbers of the groups 2 (RFC 2409) and 14 (RFC 3526) */
static const BYTE Prime1024[] =
{
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xC9, 0x0F, 0xDA, 0xA2, 0x21, 0x68, 0xC2, 0x34,
    0xC4, 0xC6, 0x62, 0x8B, 0x80, 0xDC, 0x1C, 0xD1, 0x29, 0x02, 0x4E, 0x08, 0x8A, 0x67, 0xCC, 0x74,
    0x02, 0x0B, 0xBE, 0xA6, 0x3B, 0x13, 0x9B, 0x22, 0x51, 0x4A, 0x08, 0x79, 0x8E, 0x34, 0x04, 0xDD,
    0xEF, 0x95, 0x19, 0xB3, 0xCD, 0x3A, 0x43, 0x1B, 0x30, 0x2B, 0x0A, 0x6D, 0xF2, 0x5F, 0x14, 0x37,
    0x4F, 0xE1, 0x35, 0x6D, 0x6D, 0x51, 0xC2, 0x45, 0xE4, 0x85, 0xB5, 0x76, 0x62, 0x5E, 0x7E, 0xC6,
    0xF4, 0x4C, 0x42, 0xE9, 0xA6, 0x37, 0xED, 0x6B, 0x0B, 0xFF, 0x5C, 0xB6, 0xF4, 0x06, 0xB7, 0xED,
    0xEE, 0x38, 0x6B, 0xFB, 0x5A, 0x89, 0x9F, 0xA5, 0xAE, 0x9F, 0x24, 0x11, 0x7C, 0x4B, 0x1F, 0xE6,
    0x49, 0x28, 0x66, 0x51, 0xEC, 0xE6, 0x53, 0x81, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
};

static const BYTE Prime2048[] =
{
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xC9, 0x0F, 0xDA, 0xA2, 0x21, 0x68, 0xC2, 0x34,
    0xC4, 0xC6, 0x62, 0x8B, 0x80, 0xDC, 0x1C, 0xD1, 0x29, 0x02, 0x4E, 0x08, 0x8A, 0x67, 0xCC, 0x74,
    0x02, 0x0B, 0xBE, 0xA6, 0x3B, 0x13, 0x9B, 0x22, 0x51, 0x4A, 0x08, 0x79, 0x8E, 0x34, 0x04, 0xDD,
    0xEF, 0x95, 0x19, 0xB3, 0xCD, 0x3A, 0x43, 0x1B, 0x30, 0x2B, 0x0A, 0x6D, 0xF2, 0x5F, 0x14, 0x37,
    0x4F, 0xE1, 0x35, 0x6D, 0x6D, 0x51, 0xC2, 0x45, 0xE4, 0x85, 0xB5, 0x76, 0x62, 0x5E, 0x7E, 0xC6,
    0xF4, 0x4C, 0x42, 0xE9, 0xA6, 0x37, 0xED, 0x6B, 0x0B, 0xFF, 0x5C, 0xB6, 0xF4, 0x06, 0xB7, 0xED,
    0xEE, 0x38, 0x6B, 0xFB, 0x5A, 0x89, 0x9F, 0xA5, 0xAE, 0x9F, 0x24, 0x11, 0x7C, 0x4B, 0x1F, 0xE6,
    0x49, 0x28, 0x66, 0x51, 0xEC, 0xE4, 0x5B, 0x3D, 0xC2, 0x00, 0x7C, 0xB8, 0xA1, 0x63, 0xBF, 0x05,
    0x98, 0xDA, 0x48, 0x36, 0x1C, 0x55, 0xD3, 0x9A, 0x69, 0x16, 0x3F, 0xA8, 0xFD, 0x24, 0xCF, 0x5F,
    0x83, 0x65, 0x5D, 0x23, 0xDC, 0xA3, 0xAD, 0x96, 0x1C, 0x62, 0xF3, 0x56, 0x20, 0x85, 0x52, 0xBB,
    0x9E, 0xD5, 0x29, 0x07, 0x70, 0x96, 0x96, 0x6D, 0x67, 0x0C, 0x35, 0x4E, 0x4A, 0xBC, 0x98, 0x04,
    0xF1, 0x74, 0x6C, 0x08, 0xCA, 0x18, 0x21, 0x7C, 0x32, 0x90, 0x5E, 0x46, 0x2E, 0x36, 0xCE, 0x3B,
    0xE3, 0x9E, 0x77, 0x2C, 0x18, 0x0E, 0x86, 0x03, 0x9B, 0x27, 0x83, 0xA2, 0xEC, 0x07, 0xA2, 0x8F,
    0xB5, 0xC5, 0x5D, 0xF0, 0x6F, 0x4C, 0x52, 0xC9, 0xDE, 0x2B, 0xCB, 0xF6, 0x95, 0x58, 0x17, 0x18,
    0x39, 0x95, 0x49, 0x7C, 0xEA, 0x95, 0x6A, 0xE5, 0x15, 0xD2, 0x26, 0x18, 0x98, 0xFA, 0x05, 0x10,
    0x15, 0x72, 0x8E, 0x5A, 0x8A, 0xAC, 0xAA, 0x68, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
};

/* WHAT SYMCRYPT ASKS FOR *****************************************************/

void *SYMCRYPT_CALL SymCryptCallbackAlloc(SIZE_T Size)
{
    return _aligned_malloc(Size, SYMCRYPT_ASYM_ALIGN_VALUE);
}

void SYMCRYPT_CALL SymCryptCallbackFree(void *Memory)
{
    _aligned_free(Memory);
}

SYMCRYPT_ERROR SYMCRYPT_CALL SymCryptCallbackRandom(BYTE *Buffer, SIZE_T Size)
{
    wg_random(Buffer, Size);
    return SYMCRYPT_NO_ERROR;
}

/* Tests of itself that only American authorities want */
UINT32 g_SymCryptFipsSelftestsPerformed;
void SYMCRYPT_CALL SymCryptRsaSelftest(void) { }
void SYMCRYPT_CALL SymCryptDsaSelftest(void) { }
void SYMCRYPT_CALL SymCryptEcDsaSelftest(void) { }
void SYMCRYPT_CALL SymCryptDhSecretAgreementSelftest(void) { }
void SYMCRYPT_CALL SymCryptEcDhSecretAgreementSelftest(void) { }
SYMCRYPT_ERROR SYMCRYPT_CALL SymCryptRsaSignVerifyPct(PCSYMCRYPT_RSAKEY Key) { return SYMCRYPT_NO_ERROR; }
SYMCRYPT_ERROR SYMCRYPT_CALL SymCryptDsaPct(PCSYMCRYPT_DLKEY Key) { return SYMCRYPT_NO_ERROR; }
SYMCRYPT_ERROR SYMCRYPT_CALL SymCryptEcDsaPct(PCSYMCRYPT_ECKEY Key) { return SYMCRYPT_NO_ERROR; }

/* PACKETS ********************************************************************/

void ike_hmac(int hash, uint8_t *out, const void *key, size_t keysize, const void *data, size_t size)
{
    union
    {
        SYMCRYPT_HMAC_SHA1_EXPANDED_KEY Sha1;
        SYMCRYPT_HMAC_SHA256_EXPANDED_KEY Sha256;
        SYMCRYPT_HMAC_SHA384_EXPANDED_KEY Sha384;
    } Key;

    switch (hash)
    {
        case 1:
            SymCryptHmacSha1ExpandKey(&Key.Sha1, key, keysize);
            SymCryptHmacSha1(&Key.Sha1, data, size, out);
            break;
        case 256:
            SymCryptHmacSha256ExpandKey(&Key.Sha256, key, keysize);
            SymCryptHmacSha256(&Key.Sha256, data, size, out);
            break;
        case 384:
            SymCryptHmacSha384ExpandKey(&Key.Sha384, key, keysize);
            SymCryptHmacSha384(&Key.Sha384, data, size, out);
            break;
    }
    SymCryptWipeKnownSize(&Key, sizeof(Key));
}

void ike_cbc(int encrypt, const uint8_t *key, size_t keysize, const uint8_t iv[16], const uint8_t *in, uint8_t *out,
             size_t size)
{
    SYMCRYPT_AES_EXPANDED_KEY Key;
    BYTE Chain[16];

    CopyMemory(Chain, iv, 16);
    SymCryptAesExpandKey(&Key, key, keysize);
    if (encrypt)
        SymCryptAesCbcEncrypt(&Key, Chain, in, out, size);
    else
        SymCryptAesCbcDecrypt(&Key, Chain, in, out, size);
    SymCryptWipeKnownSize(&Key, sizeof(Key));
}

void ike_seal(const uint8_t *key, size_t keysize, const uint8_t nonce[12], const void *ad, size_t adsize,
              const uint8_t *in, uint8_t *out, size_t size, uint8_t tag[16])
{
    SYMCRYPT_GCM_EXPANDED_KEY Key;

    SymCryptGcmExpandKey(&Key, SymCryptAesBlockCipher, key, keysize);
    SymCryptGcmEncrypt(&Key, nonce, 12, ad, adsize, in, out, size, tag, 16);
    SymCryptWipeKnownSize(&Key, sizeof(Key));
}

int ike_open(const uint8_t *key, size_t keysize, const uint8_t nonce[12], const void *ad, size_t adsize,
             const uint8_t *in, uint8_t *out, size_t size, const uint8_t tag[16])
{
    SYMCRYPT_GCM_EXPANDED_KEY Key;
    SYMCRYPT_ERROR Error;

    SymCryptGcmExpandKey(&Key, SymCryptAesBlockCipher, key, keysize);
    Error = SymCryptGcmDecrypt(&Key, nonce, 12, ad, adsize, in, out, size, tag, 16);
    SymCryptWipeKnownSize(&Key, sizeof(Key));
    return Error == SYMCRYPT_NO_ERROR;
}

/* DIFFIE-HELLMAN *************************************************************/

typedef struct _DH
{
    int Group;
    PSYMCRYPT_DLGROUP Numbers;
    PSYMCRYPT_DLKEY Key;
    PSYMCRYPT_ECURVE Curve;
    PSYMCRYPT_ECKEY Point;
    BYTE Secret[WG_KEY];
} DH;

#define DL_FLAGS    (SYMCRYPT_FLAG_DLKEY_DH | SYMCRYPT_FLAG_KEY_NO_FIPS)
#define EC_FLAGS    (SYMCRYPT_FLAG_ECKEY_ECDH | SYMCRYPT_FLAG_KEY_NO_FIPS)

void ike_dh_free(void *dh)
{
    DH *Dh = dh;

    if (Dh->Key)
        SymCryptDlkeyFree(Dh->Key);
    if (Dh->Numbers)
        SymCryptDlgroupFree(Dh->Numbers);
    if (Dh->Point)
        SymCryptEckeyFree(Dh->Point);
    if (Dh->Curve)
        SymCryptEcurveFree(Dh->Curve);
    SymCryptWipe(Dh, sizeof(*Dh));
    free(Dh);
}

static BOOL BeginNumbers(DH *Dh, const BYTE *Prime, SIZE_T Size, uint8_t *Public)
{
    static const BYTE Two = 2;
    BYTE Half[256];
    SIZE_T i;

    /* These primes are twice another prime and one */
    for (i = 0; i < Size; i++)
        Half[i] = Prime[i] >> 1 | (i ? Prime[i - 1] << 7 : 0);
    Dh->Numbers = SymCryptDlgroupAllocate((UINT32)Size * 8, (UINT32)Size * 8 - 1);
    if (!Dh->Numbers || SymCryptDlgroupSetValue(Prime, Size, Half, Size, &Two, 1, SYMCRYPT_NUMBER_FORMAT_MSB_FIRST,
                                                NULL, NULL, 0, 0, SYMCRYPT_DLGROUP_FIPS_NONE, Dh->Numbers))
        return FALSE;
    Dh->Key = SymCryptDlkeyAllocate(Dh->Numbers);
    return Dh->Key && !SymCryptDlkeyGenerate(DL_FLAGS, Dh->Key) &&
           !SymCryptDlkeyGetValue(Dh->Key, NULL, 0, Public, Size, SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, 0);
}

static SIZE_T SizeOf(int Group)
{
    switch (Group)
    {
        case 2: return 128;
        case 14: return 256;
        case 19: return 64;
        case 20: return 96;
        case 31: return WG_KEY;
    }
    return 0;
}

void *ike_dh_new(int group, uint8_t *pub, size_t *pubsize)
{
    DH *Dh = calloc(1, sizeof(*Dh));
    BOOL Good = FALSE;

    if (!Dh)
        return NULL;
    Dh->Group = group;
    *pubsize = SizeOf(group);
    switch (group)
    {
        case 2:
            Good = BeginNumbers(Dh, Prime1024, sizeof(Prime1024), pub);
            break;
        case 14:
            Good = BeginNumbers(Dh, Prime2048, sizeof(Prime2048), pub);
            break;
        case 19:
        case 20:
            Dh->Curve = SymCryptEcurveAllocate(group == 19 ? SymCryptEcurveParamsNistP256 :
                                                             SymCryptEcurveParamsNistP384, 0);
            if (Dh->Curve)
                Dh->Point = SymCryptEckeyAllocate(Dh->Curve);
            Good = Dh->Point && !SymCryptEckeySetRandom(EC_FLAGS, Dh->Point) &&
                   !SymCryptEckeyGetValue(Dh->Point, NULL, 0, pub, *pubsize, SYMCRYPT_NUMBER_FORMAT_MSB_FIRST,
                                          SYMCRYPT_ECPOINT_FORMAT_XY, 0);
            break;
        case 31:
            wg_random(Dh->Secret, WG_KEY);
            wg_public_key(pub, Dh->Secret);
            Good = TRUE;
            break;
    }
    if (Good)
        return Dh;
    ike_dh_free(Dh);
    return NULL;
}

int ike_dh_secret(void *dh, const uint8_t *theirs, size_t size, uint8_t *secret, size_t *secretsize)
{
    DH *Dh = dh;
    BOOL Good = FALSE;

    if (size != SizeOf(Dh->Group))
        return 0;
    if (Dh->Group == 31)
    {
        *secretsize = WG_KEY;
        return wg_x25519(secret, Dh->Secret, theirs);
    }
    if (Dh->Key)
    {
        PSYMCRYPT_DLKEY Other = SymCryptDlkeyAllocate(Dh->Numbers);

        *secretsize = size;
        if (!Other)
            return 0;
        Good = !SymCryptDlkeySetValue(NULL, 0, theirs, size, SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, DL_FLAGS, Other) &&
               !SymCryptDhSecretAgreement(Dh->Key, Other, SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, 0, secret, size);
        SymCryptDlkeyFree(Other);
    }
    else
    {
        PSYMCRYPT_ECKEY Other = SymCryptEckeyAllocate(Dh->Curve);

        *secretsize = size / 2;
        if (!Other)
            return 0;
        Good = !SymCryptEckeySetValue(NULL, 0, theirs, size, SYMCRYPT_NUMBER_FORMAT_MSB_FIRST,
                                      SYMCRYPT_ECPOINT_FORMAT_XY, EC_FLAGS, Other) &&
               !SymCryptEcDhSecretAgreement(Dh->Point, Other, SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, 0, secret, size / 2);
        SymCryptEckeyFree(Other);
    }
    return Good;
}

/* SIGNATURES *****************************************************************/

typedef struct _HASHED
{
    BYTE Value[64];
    SIZE_T Size;
    PCSYMCRYPT_OID Oids;
    SIZE_T OidCount;
    PCSYMCRYPT_HASH Hash;
} HASHED;

static void Hash(HASHED *Hashed, int Kind, const void *Data, SIZE_T Size)
{

    switch (Kind)
    {
        case 1:
            SymCryptSha1(Data, Size, Hashed->Value);
            Hashed->Size = 20;
            Hashed->Oids = SymCryptSha1OidList;
            Hashed->OidCount = SYMCRYPT_SHA1_OID_COUNT;
            Hashed->Hash = SymCryptSha1Algorithm;
            break;
        case 256:
            SymCryptSha256(Data, Size, Hashed->Value);
            Hashed->Size = 32;
            Hashed->Oids = SymCryptSha256OidList;
            Hashed->OidCount = SYMCRYPT_SHA256_OID_COUNT;
            Hashed->Hash = SymCryptSha256Algorithm;
            break;
        case 384:
            SymCryptSha384(Data, Size, Hashed->Value);
            Hashed->Size = 48;
            Hashed->Oids = SymCryptSha384OidList;
            Hashed->OidCount = SYMCRYPT_SHA384_OID_COUNT;
            Hashed->Hash = SymCryptSha384Algorithm;
            break;
        case 512:
            SymCryptSha512(Data, Size, Hashed->Value);
            Hashed->Size = 64;
            Hashed->Oids = SymCryptSha512OidList;
            Hashed->OidCount = SYMCRYPT_SHA512_OID_COUNT;
            Hashed->Hash = SymCryptSha512Algorithm;
            break;
    }
}

static BOOL CheckRsa(const CERT_PUBLIC_KEY_INFO *Info, BOOL Pss, const HASHED *Hashed, const BYTE *Signature,
                     SIZE_T Size)
{
    SYMCRYPT_RSA_PARAMS Params = { 1 };
    PSYMCRYPT_RSAKEY Key;
    BLOBHEADER *Blob = NULL;
    RSAPUBKEY *Numbers;
    UINT64 Exponent;
    DWORD BlobSize, Bytes;
    BOOL Good = FALSE;

    if (!CryptDecodeObjectEx(X509_ASN_ENCODING, RSA_CSP_PUBLICKEYBLOB, Info->PublicKey.pbData, Info->PublicKey.cbData,
                             CRYPT_DECODE_ALLOC_FLAG, NULL, &Blob, &BlobSize))
        return FALSE;
    Numbers = (RSAPUBKEY *)(Blob + 1);
    Bytes = Numbers->bitlen / 8;
    Exponent = Numbers->pubexp;
    /* Shorter ones can be broken */
    if (BlobSize >= sizeof(*Blob) + sizeof(*Numbers) + Bytes && Numbers->bitlen >= 1024 && Numbers->bitlen <= 16384 &&
        Size == Bytes)
    {
        Params.nBitsOfModulus = Numbers->bitlen;
        Params.nPubExp = 1;
        Key = SymCryptRsakeyAllocate(&Params, 0);
        if (Key)
        {
            if (!SymCryptRsakeySetValue((BYTE *)(Numbers + 1), Bytes, &Exponent, 1, NULL, NULL, 0,
                                        SYMCRYPT_NUMBER_FORMAT_LSB_FIRST,
                                        SYMCRYPT_FLAG_RSAKEY_SIGN | SYMCRYPT_FLAG_KEY_NO_FIPS, Key))
            {
                if (Pss)
                    Good = !SymCryptRsaPssVerify(Key, Hashed->Value, Hashed->Size, Signature, Size,
                                                 SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, Hashed->Hash, Hashed->Size, 0);
                else
                    Good = !SymCryptRsaPkcs1Verify(Key, Hashed->Value, Hashed->Size, Signature, Size,
                                                   SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, Hashed->Oids, Hashed->OidCount, 0);
            }
            SymCryptRsakeyFree(Key);
        }
    }
    LocalFree(Blob);
    return Good;
}

static BOOL CheckEcdsa(const CERT_PUBLIC_KEY_INFO *Info, const HASHED *Hashed, const BYTE *Signature, SIZE_T Size)
{
    PCSYMCRYPT_ECURVE_PARAMS Params;
    PSYMCRYPT_ECURVE Curve;
    PSYMCRYPT_ECKEY Key = NULL;
    SIZE_T Point = Info->PublicKey.cbData;
    BOOL Good = FALSE;

    /* 4, then both numbers of the point */
    if (Point < 1 || Info->PublicKey.pbData[0] != 4 || Point - 1 != Size)
        return FALSE;
    switch (Size)
    {
        case 64: Params = SymCryptEcurveParamsNistP256; break;
        case 96: Params = SymCryptEcurveParamsNistP384; break;
        case 132: Params = SymCryptEcurveParamsNistP521; break;
        default: return FALSE;
    }
    Curve = SymCryptEcurveAllocate(Params, 0);
    if (!Curve)
        return FALSE;
    Key = SymCryptEckeyAllocate(Curve);
    if (Key)
    {
        Good = !SymCryptEckeySetValue(NULL, 0, Info->PublicKey.pbData + 1, Point - 1, SYMCRYPT_NUMBER_FORMAT_MSB_FIRST,
                                      SYMCRYPT_ECPOINT_FORMAT_XY, SYMCRYPT_FLAG_ECKEY_ECDSA | SYMCRYPT_FLAG_KEY_NO_FIPS,
                                      Key) &&
               !SymCryptEcDsaVerify(Key, Hashed->Value, Hashed->Size, Signature, Size,
                                    SYMCRYPT_NUMBER_FORMAT_MSB_FIRST, 0);
        SymCryptEckeyFree(Key);
    }
    SymCryptEcurveFree(Curve);
    return Good;
}

BOOL CheckSignature(PCCERT_CONTEXT Cert, int Kind, int HashKind, const void *Data, SIZE_T Size, const void *Signature,
                    SIZE_T SignatureSize)
{
    static const int Kinds[] = { 256, 1, 384, 512 };
    const CERT_PUBLIC_KEY_INFO *Info = &Cert->pCertInfo->SubjectPublicKeyInfo;
    BOOL Rsa = !strcmp(Info->Algorithm.pszObjId, szOID_RSA_RSA);
    HASHED Hashed;
    int i;

    if (Rsa != (Kind != IKE_ECDSA) || (!Rsa && strcmp(Info->Algorithm.pszObjId, "1.2.840.10045.2.1")))
        return FALSE;
    for (i = 0; i < _countof(Kinds); i++)
    {
        if (HashKind && HashKind != Kinds[i])
            continue;
        Hash(&Hashed, Kinds[i], Data, Size);
        if (Rsa ? CheckRsa(Info, Kind == IKE_RSA_PSS, &Hashed, Signature, SignatureSize) :
                  CheckEcdsa(Info, &Hashed, Signature, SignatureSize))
            return TRUE;
    }
    return FALSE;
}
