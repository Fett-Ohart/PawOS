/*
 * PROJECT:     PawOS app packages
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Who signed a package
 *
 * AppxSignature.p7x is "PKCX" and a PKCS #7 message. What's signed is a list of hashes: "APPX", then a name
 * of four letters with a hash each. AXBM is the block map's, and the block map has a hash for every 64 KB of
 * every file. So the signature covers the block map, and the block map covers the files.
 */
#include "appx.h"

WINE_DEFAULT_DEBUG_CHANNEL(appx);

#define ENCODING (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)
#define OID_INDIRECT_DATA   "1.3.6.1.4.1.311.2.1.4"
#define OID_TIMESTAMP       "1.3.6.1.4.1.311.3.3.1"
#define OID_TIMESTAMP_TOKEN "1.2.840.113549.1.9.16.1.4"
#define OID_STORE_SIGNED    "1.3.6.1.4.1.311.76.3.1"

/* These two say "this is a signature of a package" and "of a bundle" (and not, say, of a program) */
static const GUID SipPackage = { 0x0ac5df4b, 0xce07, 0x4de2, { 0xb7, 0x6e, 0x23, 0xc8, 0x39, 0xa0, 0x9f, 0xd1 } };
static const GUID SipBundle = { 0x0f5f58b3, 0xaade, 0x4b9a, { 0xa4, 0x34, 0x95, 0x74, 0x2d, 0x92, 0xec, 0xeb } };

HRESULT HashData(ALG_ID Algorithm, const void *Data, DWORD Size, BYTE *Hash, DWORD *HashSize)
{
    HCRYPTPROV Provider = 0;
    HCRYPTHASH Handle = 0;
    BOOL Ok = CryptAcquireContextW(&Provider, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) &&
              CryptCreateHash(Provider, Algorithm, 0, 0, &Handle) &&
              CryptHashData(Handle, (const BYTE *)Data, Size, 0) &&
              CryptGetHashParam(Handle, HP_HASHVAL, Hash, HashSize, 0);
    HRESULT hr = Ok ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    if (Handle) CryptDestroyHash(Handle);
    if (Provider) CryptReleaseContext(Provider, 0);
    return hr;
}

class CMessage
{
public:
    CMessage() : Handle(NULL), Store(NULL), Signer(NULL) {}
    ~CMessage()
    {
        if (Signer) CertFreeCertificateContext(Signer);
        if (Store) CertCloseStore(Store, 0);
        if (Handle) CryptMsgClose(Handle);
    }
    /* Opens the message and checks that its signer's key really signed it */
    HRESULT Open(const BYTE *Data, DWORD Size)
    {
        Handle = CryptMsgOpenToDecode(ENCODING, 0, 0, 0, NULL, NULL);
        if (!Handle || !CryptMsgUpdate(Handle, Data, Size, TRUE))
            return TRUST_E_NOSIGNATURE_;
        Store = CertOpenStore(CERT_STORE_PROV_MSG, ENCODING, 0, 0, Handle);
        if (!Store || !CryptMsgGetAndVerifySigner(Handle, 0, NULL, 0, &Signer, NULL))
        {
            ERR("The signature doesn't match: %08lx\n", GetLastError());
            return TRUST_E_DIGEST;
        }
        return S_OK;
    }
    BOOL Get(DWORD What, CBytes &Data)
    {
        DWORD Size = 0;
        return CryptMsgGetParam(Handle, What, 0, NULL, &Size) && Data.SetCount(Size) &&
               CryptMsgGetParam(Handle, What, 0, Data.GetData(), &Size);
    }
    HCRYPTMSG Handle;
    HCERTSTORE Store;
    PCCERT_CONTEXT Signer;
};

/* One step through DER: the part at p, its tag and what's in it. Gives the next part's place, NULL if it's broken. */
static const BYTE *NextDer(const BYTE *p, const BYTE *End, BYTE &Tag, const BYTE *&Value, DWORD &Size)
{
    if (!p || End - p < 2)
        return NULL;
    Tag = *p++;
    Size = *p++;
    if (Size & 0x80)
    {
        DWORD Bytes = Size & 0x7f;
        if (!Bytes || Bytes > 4 || (DWORD)(End - p) < Bytes)
            return NULL;
        for (Size = 0; Bytes; Bytes--)
            Size = (Size << 8) | *p++;
    }
    if (Size > (DWORD)(End - p))
        return NULL;
    Value = p;
    return p + Size;
}

static CStringW NameText(const CERT_NAME_BLOB *Name)
{
    WCHAR Text[2048];
    Text[0] = 0;
    CertNameToStrW(X509_ASN_ENCODING, (PCERT_NAME_BLOB)Name, CERT_X500_NAME_STR, Text, _countof(Text));
    return Text;
}

/* Is the signer someone this PC trusts, at this time? */
static HRESULT CheckChain(CMessage &Message, LPCSTR Usage, FILETIME *When)
{
    CERT_CHAIN_PARA Para = { sizeof(Para) };
    LPSTR Usages[1] = { (LPSTR)Usage };
    PCCERT_CHAIN_CONTEXT Chain;

    Para.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
    Para.RequestedUsage.Usage.cUsageIdentifier = 1;
    Para.RequestedUsage.Usage.rgpszUsageIdentifier = Usages;
    if (!CertGetCertificateChain(NULL, Message.Signer, When, Message.Store, &Para, 0, NULL, &Chain))
        return HRESULT_FROM_WIN32(GetLastError());

    DWORD Errors = Chain->TrustStatus.dwErrorStatus & ~(CERT_TRUST_REVOCATION_STATUS_UNKNOWN | CERT_TRUST_IS_OFFLINE_REVOCATION);
    if (Errors & CERT_TRUST_IS_UNTRUSTED_ROOT)
    {
        /* Microsoft's own roots sign the Store's packages and aren't in the list for websites */
        CERT_CHAIN_POLICY_PARA Policy = { sizeof(Policy) };
        CERT_CHAIN_POLICY_STATUS Status = { sizeof(Status) };
        for (int i = 0; i < 2; i++)
        {
            Policy.dwFlags = i ? MICROSOFT_ROOT_CERT_CHAIN_POLICY_CHECK_APPLICATION_ROOT_FLAG : 0;
            if (CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_MICROSOFT_ROOT, Chain, &Policy, &Status) && !Status.dwError)
                Errors &= ~CERT_TRUST_IS_UNTRUSTED_ROOT;
        }
    }
    if (Errors)
    {
        ERR("Certificate chain: %08lx\n", Errors);
        for (DWORD i = 0; i < Chain->cChain; i++)
            for (DWORD j = 0; j < Chain->rgpChain[i]->cElement; j++)
                ERR("  %s: %08lx\n", debugstr_w(NameText(&Chain->rgpChain[i]->rgpElement[j]->pCertContext->pCertInfo->Subject)),
                    Chain->rgpChain[i]->rgpElement[j]->TrustStatus.dwErrorStatus);
    }
    CertFreeCertificateChain(Chain);
    if (!Errors)
        return S_OK;
    if (Errors == CERT_TRUST_IS_NOT_TIME_VALID)
        return CERT_E_EXPIRED_;
    return Errors & (CERT_TRUST_IS_UNTRUSTED_ROOT | CERT_TRUST_IS_PARTIAL_CHAIN) ? CERT_E_UNTRUSTEDROOT_ : CERT_E_CHAINING;
}

/* When a timestamp service saw the signature. Only then does a certificate count that has ended since. */
static HRESULT SignedWhen(CMessage &Message, FILETIME &When)
{
    CBytes SignerBytes, Content;
    HRESULT hr = CERT_E_EXPIRED_;

    if (!Message.Get(CMSG_SIGNER_INFO_PARAM, SignerBytes))
        return hr;
    const CMSG_SIGNER_INFO *Signer = (const CMSG_SIGNER_INFO *)SignerBytes.GetData();
    PCRYPT_ATTRIBUTE Attribute = CertFindAttribute(OID_TIMESTAMP, Signer->UnauthAttrs.cAttr, Signer->UnauthAttrs.rgAttr);
    if (!Attribute || !Attribute->cValue)
        return hr;

    CMessage Token;
    CBytes Type;
    if (FAILED(Token.Open(Attribute->rgValue[0].pbData, Attribute->rgValue[0].cbData)) ||
        !Token.Get(CMSG_INNER_CONTENT_TYPE_PARAM, Type) || strcmp((LPCSTR)Type.GetData(), OID_TIMESTAMP_TOKEN) ||
        !Token.Get(CMSG_CONTENT_PARAM, Content))
    {
        ERR("Can't read the signature's timestamp\n");
        return hr;
    }

    /* TSTInfo: version, policy, { { hash algorithm }, hash }, serial number, time */
    const BYTE *p = Content.GetData(), *End = p + Content.GetCount(), *Value, *Hash, *Time = NULL;
    BYTE Tag;
    DWORD Size, HashSize, TimeSize = 0;
    if (NextDer(p, End, Tag, Value, Size) && Tag == 0x04)
    {
        p = Value;
        End = Value + Size;
    }
    if (!NextDer(p, End, Tag, Value, Size) || Tag != 0x30)
        return hr;
    p = Value;
    End = Value + Size;
    p = NextDer(p, End, Tag, Value, Size);
    p = NextDer(p, End, Tag, Value, Size);
    p = NextDer(p, End, Tag, Value, Size);
    if (!p || Tag != 0x30)
        return hr;
    const BYTE *Algorithm, *Inner = NextDer(Value, Value + Size, Tag, Algorithm, HashSize);
    if (!NextDer(Inner, Value + Size, Tag, Hash, HashSize) || Tag != 0x04)
        return hr;
    p = NextDer(p, End, Tag, Value, Size);
    if (!NextDer(p, End, Tag, Time, TimeSize) || Tag != 0x18 || TimeSize < 15)
        return hr;

    BYTE Expected[64];
    DWORD ExpectedSize = sizeof(Expected);
    ALG_ID Id = HashSize == 32 ? CALG_SHA_256 : HashSize == 48 ? CALG_SHA_384 : HashSize == 64 ? CALG_SHA_512 : 0;
    if (!Id || FAILED(HashData(Id, Signer->EncryptedHash.pbData, Signer->EncryptedHash.cbData, Expected, &ExpectedSize)) ||
        ExpectedSize != HashSize || memcmp(Expected, Hash, HashSize))
    {
        ERR("The timestamp belongs to another signature\n");
        return TRUST_E_DIGEST;
    }

    int Digits[14];
    for (int i = 0; i < 14; i++)
    {
        if (Time[i] < '0' || Time[i] > '9')
            return hr;
        Digits[i] = Time[i] - '0';
    }
    SYSTEMTIME st = { 0 };
    st.wYear = Digits[0] * 1000 + Digits[1] * 100 + Digits[2] * 10 + Digits[3];
    st.wMonth = Digits[4] * 10 + Digits[5];
    st.wDay = Digits[6] * 10 + Digits[7];
    st.wHour = Digits[8] * 10 + Digits[9];
    st.wMinute = Digits[10] * 10 + Digits[11];
    st.wSecond = Digits[12] * 10 + Digits[13];
    if (!SystemTimeToFileTime(&st, &When))
        return hr;
    return CheckChain(Token, szOID_PKIX_KP_TIMESTAMP_SIGNING, &When);
}

/* Two ways to write one X.500 name are the same publisher */
BOOL SamePublisher(LPCWSTR One, LPCWSTR Two)
{
    BYTE Encoded[2][2048];
    CERT_NAME_BLOB Names[2] = { { sizeof(Encoded[0]), Encoded[0] }, { sizeof(Encoded[1]), Encoded[1] } };

    if (!_wcsicmp(One, Two))
        return TRUE;
    if (!CertStrToNameW(X509_ASN_ENCODING, One, CERT_X500_NAME_STR, NULL, Encoded[0], &Names[0].cbData, NULL) ||
        !CertStrToNameW(X509_ASN_ENCODING, Two, CERT_X500_NAME_STR, NULL, Encoded[1], &Names[1].cbData, NULL))
        return FALSE;
    CStringW Text = NameText(&Names[0]);
    return !Text.IsEmpty() && !Text.CompareNoCase(NameText(&Names[1]));
}

HRESULT VerifySignature(const CBytes &P7x, Signature &Out)
{
    CMessage Message;
    CBytes Type, Content;
    HRESULT hr;

    if (P7x.GetCount() < 8 || memcmp(P7x.GetData(), "PKCX", 4))
        return TRUST_E_NOSIGNATURE_;
    if (FAILED(hr = Message.Open(P7x.GetData() + 4, (DWORD)P7x.GetCount() - 4)))
        return hr;
    if (!Message.Get(CMSG_INNER_CONTENT_TYPE_PARAM, Type) || strcmp((LPCSTR)Type.GetData(), OID_INDIRECT_DATA) ||
        !Message.Get(CMSG_CONTENT_PARAM, Content))
        return TRUST_E_NOSIGNATURE_;

    hr = CheckChain(Message, szOID_PKIX_KP_CODE_SIGNING, NULL);
    if (hr == CERT_E_EXPIRED_)
    {
        FILETIME When;
        if (SUCCEEDED(hr = SignedWhen(Message, When)))
            hr = CheckChain(Message, szOID_PKIX_KP_CODE_SIGNING, &When);
    }
    if (FAILED(hr))
        return hr;

    /* { { kind, { .., the GUID, .. } }, { { hash algorithm }, hashes } } */
    const BYTE *p = Content.GetData(), *End = p + Content.GetCount(), *Value, *Kind, *Hashes, *Skip;
    BYTE Tag;
    DWORD Size, KindSize, HashesSize, SkipSize;
    if (!NextDer(p, End, Tag, Value, Size) || Tag != 0x30)
        return TRUST_E_NOSIGNATURE_;
    End = Value + Size;
    p = NextDer(Value, End, Tag, Kind, KindSize);
    if (!NextDer(p, End, Tag, Value, Size) || Tag != 0x30)
        return TRUST_E_NOSIGNATURE_;
    p = NextDer(Value, Value + Size, Tag, Skip, SkipSize);
    if (!NextDer(p, Value + Size, Tag, Hashes, HashesSize) || Tag != 0x04)
        return TRUST_E_NOSIGNATURE_;

    BOOL RightKind = FALSE;
    for (DWORD i = 0; i + sizeof(GUID) <= KindSize && !RightKind; i++)
        RightKind = !memcmp(Kind + i, &SipPackage, sizeof(GUID)) || !memcmp(Kind + i, &SipBundle, sizeof(GUID));
    if (!RightKind || HashesSize < 8 || memcmp(Hashes, "APPX", 4))
        return TRUST_E_NOSIGNATURE_;

    /* All hashes have one size, and there are four or five of them */
    Out.HashSize = 0;
    static const DWORD Sizes[] = { 32, 48, 64 };
    for (int i = 0; i < 3 && !Out.HashSize; i++)
    {
        DWORD Step = Sizes[i] + 4;
        if ((HashesSize - 4) % Step)
            continue;
        BOOL Map = FALSE, Types = FALSE;
        for (DWORD At = 4; At < HashesSize; At += Step)
        {
            if (!memcmp(Hashes + At, "AXBM", 4)) { memcpy(Out.BlockMap, Hashes + At + 4, Sizes[i]); Map = TRUE; }
            if (!memcmp(Hashes + At, "AXCT", 4)) { memcpy(Out.ContentTypes, Hashes + At + 4, Sizes[i]); Types = TRUE; }
        }
        if (Map && Types)
            Out.HashSize = Sizes[i];
    }
    if (!Out.HashSize)
        return TRUST_E_NOSIGNATURE_;

    Out.Publisher = NameText(&Message.Signer->pCertInfo->Subject);
    Out.Store = FALSE;
    CBytes Usage;
    DWORD UsageSize = 0;
    if (CertGetEnhancedKeyUsage(Message.Signer, 0, NULL, &UsageSize) && Usage.SetCount(UsageSize) &&
        CertGetEnhancedKeyUsage(Message.Signer, 0, (PCERT_ENHKEY_USAGE)Usage.GetData(), &UsageSize))
    {
        PCERT_ENHKEY_USAGE List = (PCERT_ENHKEY_USAGE)Usage.GetData();
        for (DWORD i = 0; i < List->cUsageIdentifier; i++)
            if (!strcmp(List->rgpszUsageIdentifier[i], OID_STORE_SIGNED))
                Out.Store = TRUE;
    }
    return S_OK;
}
