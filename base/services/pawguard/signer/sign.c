/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Is this a genuine signature of a maker we know?
 *
 * A signature only counts here if all of this is true:
 * - it speaks of exactly this file (the fingerprints come from the checker)
 * - it fits the maker's certificate, and that one leads to one of the roots built in here, not
 *   to one that somebody put into the system's list
 * - the certificate is made for signing programs, and was valid when the file was signed. That
 *   time has to be vouched for by a time stamp that is checked as strictly. Without one, the
 *   certificate has to be valid today: with a stolen old one, anybody can claim any time.
 * - the name is on the list in sign.h
 *
 * Plain C and Mbed TLS, so that tests/ can run it on Linux. Everything in here may have been made
 * by an attacker. It runs in a program without rights, and all it can achieve is that the user is
 * asked about a file before it is locked up.
 */

#include <string.h>
#include <stdlib.h>
#include <mbedtls/asn1.h>
#include <mbedtls/md.h>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>

#include "sign.h"
#include "roots.h"

#define SEQUENCE    (MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SEQUENCE)
#define SET         (MBEDTLS_ASN1_CONSTRUCTED | MBEDTLS_ASN1_SET)
#define TAGGED(n)   (MBEDTLS_ASN1_CONTEXT_SPECIFIC | MBEDTLS_ASN1_CONSTRUCTED | (n))

#define OID_SIGNED_DATA     "\x2a\x86\x48\x86\xf7\x0d\x01\x07\x02"
#define OID_CONTENT_TYPE    "\x2a\x86\x48\x86\xf7\x0d\x01\x09\x03"
#define OID_MESSAGE_DIGEST  "\x2a\x86\x48\x86\xf7\x0d\x01\x09\x04"
#define OID_SIGNING_TIME    "\x2a\x86\x48\x86\xf7\x0d\x01\x09\x05"
#define OID_COUNTERSIGN     "\x2a\x86\x48\x86\xf7\x0d\x01\x09\x06"
#define OID_DATA            "\x2a\x86\x48\x86\xf7\x0d\x01\x07\x01"
#define OID_TIME_TOKEN      "\x2a\x86\x48\x86\xf7\x0d\x01\x09\x10\x01\x04"
#define OID_SPC_INDIRECT    "\x2b\x06\x01\x04\x01\x82\x37\x02\x01\x04"
#define OID_SPC_NESTED      "\x2b\x06\x01\x04\x01\x82\x37\x02\x04\x01"
#define OID_SPC_TIME        "\x2b\x06\x01\x04\x01\x82\x37\x03\x03\x01"
#define OID_RDN_COUNTRY     "\x55\x04\x06"
#define OID_RDN_COMPANY     "\x55\x04\x0a"
#define IS(b, oid)          ((b).n == sizeof(oid) - 1 && !memcmp((b).p, oid, sizeof(oid) - 1))

#define MAX_CERTS   32
#define MAX_NESTED  4

typedef struct { const unsigned char *p; size_t n; } BYTES;

/* A signed message, taken apart but not believed yet */
typedef struct
{
    BYTES Type, Content;            /* Content without its outermost tag */
    mbedtls_x509_crt *Certs[MAX_CERTS];
    BYTES Signer;                   /* the first and only one, without its tag */
} MESSAGE;

typedef struct
{
    BYTES Issuer, Serial, DigestOid, Attributes, Signature, Unsigned;
    mbedtls_md_type_t Digest;
} SIGNER;

/* READING ********************************************************************/

/* Takes the next element off In. Its contents go to Out. */
static int
Take(BYTES *In, int Tag, BYTES *Out)
{
    unsigned char *p = (unsigned char *)In->p;
    const unsigned char *end = In->p + In->n;
    size_t Length;

    if (!In->n || mbedtls_asn1_get_tag(&p, end, &Length, Tag))
        return 0;
    Out->p = p;
    Out->n = Length;
    In->p = p + Length;
    In->n = end - In->p;
    return 1;
}

static int
Peek(const BYTES *In, int Tag)
{
    return In->n && In->p[0] == Tag;
}

/* The same, and Whole is the element with its tag */
static int
TakeWhole(BYTES *In, int Tag, BYTES *Out, BYTES *Whole)
{
    Whole->p = In->p;
    if (!Take(In, Tag, Out))
        return 0;
    Whole->n = In->p - Whole->p;
    return 1;
}

static int
TakeDigest(BYTES *In, mbedtls_md_type_t *Digest)
{
    BYTES Algorithm, Oid;
    mbedtls_asn1_buf Buf;

    if (!Take(In, SEQUENCE, &Algorithm) || !Take(&Algorithm, MBEDTLS_ASN1_OID, &Oid))
        return 0;
    Buf.tag = MBEDTLS_ASN1_OID;
    Buf.p = (unsigned char *)Oid.p;
    Buf.len = Oid.n;
    return !mbedtls_oid_get_md_alg(&Buf, Digest) && *Digest != MBEDTLS_MD_MD5 && *Digest != MBEDTLS_MD_NONE;
}

static int
Hash(mbedtls_md_type_t Digest, const unsigned char *Data, size_t Size, unsigned char Out[MBEDTLS_MD_MAX_SIZE], size_t *cbOut)
{
    const mbedtls_md_info_t *Info = mbedtls_md_info_from_type(Digest);

    if (!Info)
        return 0;
    *cbOut = mbedtls_md_get_size(Info);
    return !mbedtls_md(Info, Data, Size, Out);
}

static int
HashIs(mbedtls_md_type_t Digest, BYTES Data, BYTES Expected)
{
    unsigned char Sum[MBEDTLS_MD_MAX_SIZE];
    size_t cb;

    return Hash(Digest, Data.p, Data.n, Sum, &cb) && Expected.n == cb && !memcmp(Sum, Expected.p, cb);
}

/* Days since 1970, without the C library's idea of time zones */
static long long
Seconds(int y, int m, int d, int h, int min, int s)
{
    long long Year = y - (m <= 2), Era = Year / 400, YearOfEra = Year - Era * 400;
    long long DayOfYear = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long long Days = Era * 146097 + YearOfEra * 365 + YearOfEra / 4 - YearOfEra / 100 + DayOfYear - 719468;

    return Days * 86400 + h * 3600 + min * 60 + s;
}

static int
TakeTime(BYTES *In, long long *Time)
{
    int Parts[6], Skip, i, Digits;
    const unsigned char *p;
    BYTES Text;

    if (Peek(In, MBEDTLS_ASN1_GENERALIZED_TIME))
        Skip = 0;
    else
        Skip = 1;
    if (!Take(In, Skip ? MBEDTLS_ASN1_UTC_TIME : MBEDTLS_ASN1_GENERALIZED_TIME, &Text))
        return 0;
    /* YYYYMMDDHHMMSS[.fff]Z, or with two digits for the year */
    if (Text.n < (size_t)(Skip ? 13 : 15) || Text.p[Text.n - 1] != 'Z')
        return 0;
    p = Text.p;
    for (i = 0; i < 6; i++)
    {
        Parts[i] = 0;
        for (Digits = (i || Skip) ? 2 : 4; Digits; Digits--, p++)
        {
            if (*p < '0' || *p > '9')
                return 0;
            Parts[i] = Parts[i] * 10 + *p - '0';
        }
    }
    if (Skip)
        Parts[0] += Parts[0] < 50 ? 2000 : 1900;
    if (Parts[1] < 1 || Parts[1] > 12 || Parts[2] < 1 || Parts[2] > 31)
        return 0;
    *Time = Seconds(Parts[0], Parts[1], Parts[2], Parts[3], Parts[4], Parts[5]);
    return 1;
}

static void
FreeMessage(MESSAGE *Message)
{
    int i;

    for (i = 0; i < MAX_CERTS && Message->Certs[i]; i++)
    {
        mbedtls_x509_crt_free(Message->Certs[i]);
        free(Message->Certs[i]);
    }
    memset(Message, 0, sizeof(*Message));
}

/* FreeMessage afterwards in any case */
static int
ReadMessage(BYTES In, MESSAGE *Message)
{
    BYTES Info, Oid, Box, Data, Version, Ignore, Encap, Certs, Cert, Whole, Signers;
    int Count = 0;

    memset(Message, 0, sizeof(*Message));
    if (!Take(&In, SEQUENCE, &Info) || !Take(&Info, MBEDTLS_ASN1_OID, &Oid) || !IS(Oid, OID_SIGNED_DATA) ||
        !Take(&Info, TAGGED(0), &Box) || !Take(&Box, SEQUENCE, &Data) ||
        !Take(&Data, MBEDTLS_ASN1_INTEGER, &Version) || !Take(&Data, SET, &Ignore) ||
        !Take(&Data, SEQUENCE, &Encap) || !Take(&Encap, MBEDTLS_ASN1_OID, &Message->Type) ||
        !Take(&Encap, TAGGED(0), &Box) || !Box.n ||
        !Take(&Box, Box.p[0], &Message->Content) || Box.n)
    {
        return 0;
    }
    if (Peek(&Data, TAGGED(0)))
    {
        Take(&Data, TAGGED(0), &Certs);
        while (Count < MAX_CERTS && TakeWhole(&Certs, SEQUENCE, &Cert, &Whole))
        {
            mbedtls_x509_crt *New = malloc(sizeof(*New));

            if (!New)
                return 0;
            mbedtls_x509_crt_init(New);
            /* One that we can't read can't help anybody, but the others may */
            if (mbedtls_x509_crt_parse_der(New, Whole.p, Whole.n))
            {
                mbedtls_x509_crt_free(New);
                free(New);
                continue;
            }
            Message->Certs[Count++] = New;
        }
    }
    if (Peek(&Data, TAGGED(1)))
        Take(&Data, TAGGED(1), &Ignore);
    return Take(&Data, SET, &Signers) && Take(&Signers, SEQUENCE, &Message->Signer) && !Signers.n;
}

static int
ReadSigner(BYTES In, SIGNER *Signer)
{
    BYTES Version, Name, Inner, Ignore, Before;

    memset(Signer, 0, sizeof(*Signer));
    if (!Take(&In, MBEDTLS_ASN1_INTEGER, &Version) || !Take(&In, SEQUENCE, &Name) ||
        !TakeWhole(&Name, SEQUENCE, &Inner, &Signer->Issuer) || !Take(&Name, MBEDTLS_ASN1_INTEGER, &Signer->Serial) ||
        !TakeDigest(&In, &Signer->Digest))
    {
        return 0;
    }
    /* With the tag, because that is what gets signed */
    if (!TakeWhole(&In, TAGGED(0), &Inner, &Signer->Attributes))
        return 0;
    Before = In;
    if (!Take(&In, SEQUENCE, &Ignore) || !Take(&In, MBEDTLS_ASN1_OCTET_STRING, &Signer->Signature))
        return 0;
    (void)Before;
    if (Peek(&In, TAGGED(1)))
        Take(&In, TAGGED(1), &Signer->Unsigned);
    return 1;
}

/* The Index-th value of an attribute. Attributes without their tag. */
static int
FindAttribute(BYTES Attributes, const char *Oid, size_t cbOid, int Index, BYTES *Value)
{
    BYTES Attribute, Name, Values, Inner;

    while (Take(&Attributes, SEQUENCE, &Attribute))
    {
        if (!Take(&Attribute, MBEDTLS_ASN1_OID, &Name) || !Take(&Attribute, SET, &Values))
            return 0;
        if (Name.n != cbOid || memcmp(Name.p, Oid, cbOid))
            continue;
        while (Values.n)
        {
            if (!TakeWhole(&Values, Values.p[0], &Inner, Value))
                return 0;
            if (!Index--)
                return 1;
        }
    }
    return 0;
}
#define ATTRIBUTE(Attributes, Oid, Index, Value) FindAttribute(Attributes, Oid, sizeof(Oid) - 1, Index, Value)

/* CHECKING *******************************************************************/

static long long
CertTime(const mbedtls_x509_time *Time)
{
    return Seconds(Time->year, Time->mon, Time->day, Time->hour, Time->min, Time->sec);
}

/* Mbed TLS compares with today. We ask about the day of the signature. */
static int
CheckTime(void *Context, mbedtls_x509_crt *Cert, int Depth, uint32_t *Flags)
{
    long long When = *(const long long *)Context;

    (void)Depth;
    *Flags &= ~(uint32_t)(MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE);
    if (When < CertTime(&Cert->valid_from))
        *Flags |= MBEDTLS_X509_BADCERT_FUTURE;
    if (When > CertTime(&Cert->valid_to))
        *Flags |= MBEDTLS_X509_BADCERT_EXPIRED;
    return 0;
}

/* Does this certificate lead to one of our roots, for this purpose, at that time? */
static int
LeadsToRoot(MESSAGE *Message, mbedtls_x509_crt *Leaf, const char *Purpose, size_t cbPurpose, long long When)
{
    static const mbedtls_x509_crt_profile Profile =
    {
        MBEDTLS_X509_ID_FLAG(MBEDTLS_MD_SHA256) | MBEDTLS_X509_ID_FLAG(MBEDTLS_MD_SHA384) |
        MBEDTLS_X509_ID_FLAG(MBEDTLS_MD_SHA512),
        0xFFFFFFF, 0xFFFFFFF, 2048
    };
    mbedtls_x509_crt Trusted, Chain;
    uint32_t Flags = ~0u;
    int i, bOk = 0;

    /* Without the extension a certificate would be good for everything */
    if (!(Leaf->ext_types & MBEDTLS_X509_EXT_EXTENDED_KEY_USAGE) ||
        mbedtls_x509_crt_check_extended_key_usage(Leaf, Purpose, cbPurpose))
    {
        return 0;
    }

    mbedtls_x509_crt_init(&Trusted);
    mbedtls_x509_crt_init(&Chain);
    for (i = 0; i < (int)(sizeof(Roots) / sizeof(Roots[0])); i++)
        mbedtls_x509_crt_parse_der(&Trusted, Roots[i].Data, Roots[i].Size);
    if (!mbedtls_x509_crt_parse_der(&Chain, Leaf->raw.p, Leaf->raw.len))
    {
        for (i = 0; i < MAX_CERTS && Message->Certs[i]; i++)
        {
            if (Message->Certs[i] != Leaf)
                mbedtls_x509_crt_parse_der(&Chain, Message->Certs[i]->raw.p, Message->Certs[i]->raw.len);
        }
        bOk = !mbedtls_x509_crt_verify_with_profile(&Chain, &Trusted, NULL, &Profile, NULL, &Flags, CheckTime, &When) &&
              !Flags;
    }
    mbedtls_x509_crt_free(&Chain);
    mbedtls_x509_crt_free(&Trusted);
    return bOk;
}

/* Did the owner of a certificate in the message sign this content? Returns the certificate. */
static mbedtls_x509_crt *
CheckSigner(MESSAGE *Message, const SIGNER *Signer, BYTES Type, BYTES Content)
{
    BYTES Attributes, Inside = { 0 }, Value, Oid, Sum;
    unsigned char Signed[MBEDTLS_MD_MAX_SIZE], *Copy;
    mbedtls_x509_crt *Cert;
    size_t cb;
    int i, bOk;

    Attributes = Signer->Attributes;
    if (!Take(&Attributes, TAGGED(0), &Inside))
        return NULL;

    /* The signature is over the attributes, and they name the content */
    if (!ATTRIBUTE(Inside, OID_CONTENT_TYPE, 0, &Value) || !Take(&Value, MBEDTLS_ASN1_OID, &Oid) ||
        Oid.n != Type.n || memcmp(Oid.p, Type.p, Type.n) ||
        !ATTRIBUTE(Inside, OID_MESSAGE_DIGEST, 0, &Value) || !Take(&Value, MBEDTLS_ASN1_OCTET_STRING, &Sum) ||
        !HashIs(Signer->Digest, Content, Sum))
    {
        return NULL;
    }
    /* They are signed as what they are, a SET, and not with the tag that they have in here */
    Copy = malloc(Signer->Attributes.n);
    if (!Copy)
        return NULL;
    memcpy(Copy, Signer->Attributes.p, Signer->Attributes.n);
    Copy[0] = SET;
    bOk = Hash(Signer->Digest, Copy, Signer->Attributes.n, Signed, &cb);
    free(Copy);

    for (i = 0; bOk && i < MAX_CERTS && Message->Certs[i]; i++)
    {
        Cert = Message->Certs[i];
        if (Cert->issuer_raw.len == Signer->Issuer.n && !memcmp(Cert->issuer_raw.p, Signer->Issuer.p, Signer->Issuer.n) &&
            Cert->serial.len == Signer->Serial.n && !memcmp(Cert->serial.p, Signer->Serial.p, Signer->Serial.n) &&
            (!mbedtls_pk_verify(&Cert->pk, Signer->Digest, Signed, cb, Signer->Signature.p, Signer->Signature.n) ||
             /* Symantec's old time stamps hold the bare fingerprint, without saying which kind it is */
             (IS(Type, OID_DATA) && Signer->Digest == MBEDTLS_MD_SHA1 &&
              !mbedtls_pk_verify(&Cert->pk, MBEDTLS_MD_NONE, Signed, cb, Signer->Signature.p, Signer->Signature.n))))
        {
            return Cert;
        }
    }
    return NULL;
}

/* A time stamp of today's kind: a signed message of its own */
static int
ReadTimeToken(BYTES Token, BYTES Signature, long long *Time)
{
    BYTES Info, Value, Content, Imprint, Sum;
    mbedtls_md_type_t Digest;
    mbedtls_x509_crt *Cert;
    MESSAGE Message;
    SIGNER Signer;
    int bOk = 0;

    if (ReadMessage(Token, &Message) && IS(Message.Type, OID_TIME_TOKEN) && ReadSigner(Message.Signer, &Signer) &&
        (Cert = CheckSigner(&Message, &Signer, Message.Type, Message.Content)) != NULL)
    {
        Content = Message.Content;
        bOk = Take(&Content, SEQUENCE, &Info) && Take(&Info, MBEDTLS_ASN1_INTEGER, &Value) &&
              Take(&Info, MBEDTLS_ASN1_OID, &Value) && Take(&Info, SEQUENCE, &Imprint) &&
              TakeDigest(&Imprint, &Digest) && Take(&Imprint, MBEDTLS_ASN1_OCTET_STRING, &Sum) &&
              HashIs(Digest, Signature, Sum) &&
              Take(&Info, MBEDTLS_ASN1_INTEGER, &Value) && TakeTime(&Info, Time) &&
              LeadsToRoot(&Message, Cert, MBEDTLS_OID_TIME_STAMPING, MBEDTLS_OID_SIZE(MBEDTLS_OID_TIME_STAMPING), *Time);
    }
    FreeMessage(&Message);
    return bOk;
}

/* Nearly everybody had their programs stamped here between 2012 and 2017: "Symantec Time Stamping
   Services Signer - G4". The way up from it is signed with SHA-1 and leads to a root with a short key,
   and we believe neither. So this one certificate counts by itself. The service is closed. */
static int
IsOldStamper(const mbedtls_x509_crt *Cert, long long When)
{
    static const unsigned char Known[32] =
    {
        0x03, 0x74, 0x88, 0x1c, 0x9b, 0x74, 0xd3, 0x1f, 0x28, 0xdc, 0x58, 0x0b, 0x0f, 0x2b, 0x9d, 0x2b,
        0x14, 0xa9, 0x7c, 0xe3, 0x1c, 0xbe, 0xc2, 0xa0, 0x5a, 0xeb, 0x37, 0x7d, 0xcd, 0xdc, 0xc2, 0xb0,
    };
    const BYTES Raw = { Cert->raw.p, Cert->raw.len }, Sum = { Known, sizeof(Known) };

    return HashIs(MBEDTLS_MD_SHA256, Raw, Sum) && When >= CertTime(&Cert->valid_from) &&
           When <= CertTime(&Cert->valid_to);
}

/* The old kind: a second signer, with the certificates of the first message */
static int
ReadCountersignature(MESSAGE *Message, BYTES Value, BYTES Signature, long long *Time)
{
    static const BYTES Data = { (const unsigned char *)OID_DATA, sizeof(OID_DATA) - 1 };
    BYTES Inside, Attributes, When;
    mbedtls_x509_crt *Cert;
    SIGNER Signer;

    if (!Take(&Value, SEQUENCE, &Inside) || !ReadSigner(Inside, &Signer))
        return 0;
    Cert = CheckSigner(Message, &Signer, Data, Signature);
    if (!Cert)
        return 0;
    Attributes = Signer.Attributes;
    return Take(&Attributes, TAGGED(0), &Inside) && ATTRIBUTE(Inside, OID_SIGNING_TIME, 0, &When) &&
           TakeTime(&When, Time) &&
           (IsOldStamper(Cert, *Time) ||
            LeadsToRoot(Message, Cert, MBEDTLS_OID_TIME_STAMPING, MBEDTLS_OID_SIZE(MBEDTLS_OID_TIME_STAMPING), *Time));
}

static int
NameIs(const mbedtls_x509_crt *Cert, const char *Oid, const char *Text)
{
    const mbedtls_x509_name *Name;
    int Found = 0, Count = 0;

    for (Name = &Cert->subject; Name; Name = Name->next)
    {
        if (Name->oid.len != 3 || memcmp(Name->oid.p, Oid, 3))
            continue;
        Count++;
        Found = Name->val.len == strlen(Text) && !memcmp(Name->val.p, Text, Name->val.len);
    }
    /* Two different names in one certificate: neither counts */
    return Count == 1 && Found;
}

static int
FindMaker(const SIGN_ASK *Ask, BYTES In, long long Now, int Depth)
{
    BYTES Content, Ignore, Info, Sum, Value;
    mbedtls_md_type_t Digest;
    mbedtls_x509_crt *Cert;
    long long When = Now, Stamp;
    int Maker = -1, i;
    MESSAGE Message;
    SIGNER Signer;

    if (!ReadMessage(In, &Message) || !IS(Message.Type, OID_SPC_INDIRECT) || !ReadSigner(Message.Signer, &Signer))
        goto Done;

    /* Does it speak of this file? */
    Content = Message.Content;
    if (!Take(&Content, SEQUENCE, &Ignore) || !Take(&Content, SEQUENCE, &Info) || !TakeDigest(&Info, &Digest) ||
        !Take(&Info, MBEDTLS_ASN1_OCTET_STRING, &Sum))
    {
        goto Done;
    }
    if (!(Digest == MBEDTLS_MD_SHA256 && Sum.n == 32 && !memcmp(Sum.p, Ask->Sha256, 32)) &&
        !(Digest == MBEDTLS_MD_SHA1 && Sum.n == 20 && !memcmp(Sum.p, Ask->Sha1, 20)))
    {
        goto Done;
    }

    Cert = CheckSigner(&Message, &Signer, Message.Type, Message.Content);
    if (Cert)
    {
        for (i = 0; ATTRIBUTE(Signer.Unsigned, OID_SPC_TIME, i, &Value); i++)
        {
            if (ReadTimeToken(Value, Signer.Signature, &Stamp) && Stamp < When)
                When = Stamp;
        }
        for (i = 0; ATTRIBUTE(Signer.Unsigned, OID_COUNTERSIGN, i, &Value); i++)
        {
            if (ReadCountersignature(&Message, Value, Signer.Signature, &Stamp) && Stamp < When)
                When = Stamp;
        }
        if (LeadsToRoot(&Message, Cert, MBEDTLS_OID_CODE_SIGNING, MBEDTLS_OID_SIZE(MBEDTLS_OID_CODE_SIGNING), When))
        {
            for (i = 0; i < (int)SIGN_MAKERS && Maker < 0; i++)
            {
                if (NameIs(Cert, OID_RDN_COMPANY, SignMakers[i].Organization) &&
                    NameIs(Cert, OID_RDN_COUNTRY, SignMakers[i].Country))
                {
                    Maker = i;
                }
            }
        }
    }

    /* Some files carry an old and a new signature, the new one inside the old one */
    for (i = 0; Maker < 0 && !Depth && i < MAX_NESTED && ATTRIBUTE(Signer.Unsigned, OID_SPC_NESTED, i, &Value); i++)
        Maker = FindMaker(Ask, Value, Now, Depth + 1);

Done:
    FreeMessage(&Message);
    return Maker;
}

int
SignFindMaker(const SIGN_ASK *Ask, const unsigned char *Message, long long Now)
{
    BYTES In = { Message, Ask->Size };

    return FindMaker(Ask, In, Now, 0);
}
