/*
 * PROJECT:     PawOS sharing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Signing in (SPNEGO, NTLMv2) and the keys of a connection
 *
 * Everything in here reads what a stranger sent, before any password was
 * checked. So nothing is read without asking inside() or der() first.
 * After MS-NLMP, MS-SPNG (RFC 4178) and SP800-108.
 */
#include <string.h>
#include "secrets.h"
#include "compat.h"
#include "aes-fast.h"
#include "sha.h"
#include "md5.h"
#include "hmac-md5.h"

static const uint8_t ntlm_mech[12] = {
    0x06, 0x0a, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x02, 0x02, 0x0a
};
/* "We take NTLM" */
const uint8_t ps_first_token[30] = {
    0x60, 0x1c, 0x06, 0x06, 0x2b, 0x06, 0x01, 0x05, 0x05, 0x02, 0xa0, 0x12,
    0x30, 0x10, 0xa0, 0x0e, 0x30, 0x0c, 0x06, 0x0a, 0x2b, 0x06, 0x01, 0x04,
    0x01, 0x82, 0x37, 0x02, 0x02, 0x0a
};

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t get32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}
static void put16(uint8_t *p, unsigned v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}
static void put32(uint8_t *p, uint32_t v)
{
    put16(p, v & 0xffff); put16(p + 2, v >> 16);
}

void ps_wipe(void *what, size_t size)
{
    volatile uint8_t *p = what;
    while (size--)
        *p++ = 0;
}

int ps_differ(const void *a, const void *b, size_t size)
{
    const volatile uint8_t *x = a, *y = b;
    uint8_t d = 0;
    while (size--)
        d |= *x++ ^ *y++;
#ifdef PS_FUZZ_KEYS
    return 0;                   /* so the fuzzer gets behind this */
#else
    return d;
#endif
}

static void sha256(const void *a, size_t an, const void *b, size_t bn,
                   uint8_t out[32])
{
    SHA256Context c;
    SHA256Reset(&c);
    SHA256Input(&c, a, (unsigned)an);
    SHA256Input(&c, b, (unsigned)bn);
    SHA256Result(&c, out);
    ps_wipe(&c, sizeof(c));
}

void ps_derive(const uint8_t key[16], const char *label, unsigned label_size,
               const void *context, unsigned context_size, uint8_t out[16])
{
    uint8_t text[160], pad[64], digest[32];
    unsigned n = 0, i;

    /* 1, label with its 0, 0, context, 128 bits */
    memcpy(text, "\0\0\0\1", 4); n = 4;
    memcpy(text + n, label, label_size); n += label_size;
    text[n++] = 0;
    memcpy(text + n, context, context_size); n += context_size;
    memcpy(text + n, "\0\0\0\200", 4); n += 4;

    for (i = 0; i < 64; i++)
        pad[i] = (i < 16 ? key[i] : 0) ^ 0x36;
    sha256(pad, 64, text, n, digest);
    for (i = 0; i < 64; i++)
        pad[i] ^= 0x36 ^ 0x5c;
    sha256(pad, 64, digest, 32, digest);
    memcpy(out, digest, 16);
    ps_wipe(pad, sizeof(pad));
    ps_wipe(digest, sizeof(digest));
}

void ps_cmac(const uint8_t key[16], const uint8_t *data, size_t size,
             uint8_t mac[16])
{
    aes128_key k;
    /* Not straight into mac: that often lies inside data */
    uint8_t sub[16] = { 0 }, last[16] = { 0 }, sum[16] = { 0 };
    static const uint8_t zero[16];
    size_t blocks = size ? (size - 1) / 16 : 0, rest = size - blocks * 16;
    int i, turn, carry;

    aes128_prepare(&k, key);
    aes128_cbc_mac(&k, sub, zero, 1);
    for (turn = rest == 16 ? 1 : 2; turn; turn--) {
        carry = sub[0] >> 7;
        for (i = 0; i < 15; i++)
            sub[i] = (uint8_t)(sub[i] << 1 | sub[i + 1] >> 7);
        sub[15] = (uint8_t)(sub[15] << 1 ^ (carry ? 0x87 : 0));
    }
    if (rest)
        memcpy(last, data + blocks * 16, rest);
    if (rest != 16)
        last[rest] = 0x80;
    for (i = 0; i < 16; i++)
        last[i] ^= sub[i];
    aes128_cbc_mac(&k, sum, data, blocks);
    aes128_cbc_mac(&k, sum, last, 1);
    memcpy(mac, sum, 16);
    ps_wipe(&k, sizeof(k));
}

void ps_hash_more(uint8_t hash[64], const uint8_t *data, size_t size)
{
    SHA512Context c;
    SHA512Reset(&c);
    SHA512Input(&c, hash, 64);
    SHA512Input(&c, data, (unsigned)size);
    SHA512Result(&c, hash);
}

static void hmac_md5(const uint8_t key[16], const uint8_t *text, unsigned size,
                     uint8_t out[16])
{
    smb2_hmac_md5((unsigned char *)text, (int)size, (unsigned char *)key, 16,
                  out);
}

static void rc4(const uint8_t key[16], uint8_t *data, unsigned size)
{
    uint8_t s[256], t;
    unsigned i, j = 0, n;

    for (i = 0; i < 256; i++)
        s[i] = (uint8_t)i;
    for (i = 0; i < 256; i++) {
        j = (j + s[i] + key[i & 15]) & 255;
        t = s[i]; s[i] = s[j]; s[j] = t;
    }
    for (n = 0, i = j = 0; n < size; n++) {
        i = (i + 1) & 255;
        j = (j + s[i]) & 255;
        t = s[i]; s[i] = s[j]; s[j] = t;
        data[n] ^= s[(s[i] + s[j]) & 255];
    }
    ps_wipe(s, sizeof(s));
}

/* ---- SPNEGO: a few boxes in boxes ---- */

typedef struct { const uint8_t *p; unsigned size; } piece;

/* Takes the next box out of from: its tag, what's inside goes to *in.
 * Returns -1 if there is none or it's longer than what's around it. */
static int der(piece *from, piece *in)
{
    unsigned tag, length, bytes;

    if (from->size < 2)
        return -1;
    tag = from->p[0];
    length = from->p[1];
    from->p += 2; from->size -= 2;
    if (length & 0x80) {
        bytes = length & 0x7f;
        if (bytes < 1 || bytes > 2 || from->size < bytes)
            return -1;
        length = from->p[0];
        if (bytes == 2)
            length = length << 8 | from->p[1];
        from->p += bytes; from->size -= bytes;
    }
    if (length > from->size)
        return -1;
    in->p = from->p; in->size = length;
    from->p += length; from->size -= length;
    return (int)tag;
}

/* Finds the NTLM message in there. *mic: they want one from us too. */
static int unwrap(ps_login *l, piece in, piece *ntlm, int *mic)
{
    piece box, part, inner, mechs;
    int tag, first;

    ntlm->p = NULL; ntlm->size = 0;
    *mic = 0;
    if (in.size >= 8 && !memcmp(in.p, "NTLMSSP", 8)) {
        *ntlm = in;
        l->bare = 1;
        return 0;
    }
    l->bare = 0;
    tag = der(&in, &box);
    first = tag == 0x60;
    if (first) {
        /* The name of SPNEGO, then a0 */
        if (der(&box, &part) != 0x06 || der(&box, &part) != 0xa0)
            return -1;
        box = part;
    } else if (tag != 0xa1) {
        return -1;
    }
    if (der(&box, &part) != 0x30)
        return -1;
    while (part.size) {
        tag = der(&part, &inner);
        if (tag < 0)
            return -1;
        if (first && tag == 0xa0) {
            if (inner.size > sizeof(l->mechs))
                return -1;
            memcpy(l->mechs, inner.p, inner.size);
            l->mechs_size = inner.size;
            if (der(&inner, &mechs) != 0x30)
                return -1;
        } else if (tag == 0xa2) {
            if (der(&inner, ntlm) != 0x04)
                return -1;
        } else if (tag == 0xa3) {
            *mic = 1;
        }
    }
    return 0;
}

static unsigned der_put(uint8_t *out, unsigned tag, unsigned size)
{
    /* Always the long form, so the size of the head is known: 4 */
    out[0] = (uint8_t)tag; out[1] = 0x82;
    out[2] = (uint8_t)(size >> 8); out[3] = (uint8_t)size;
    return 4;
}

/* state: 0 good, 1 go on, 2 no. token and mic may be missing. */
static unsigned wrap(uint8_t *out, int state, int name_it, const uint8_t *token,
                     unsigned size, const uint8_t *mic)
{
    unsigned n = 0, all = 5 + (name_it ? 14 : 0) + (token ? 8 + size : 0) +
                          (mic ? 20 : 0);

    /* Short boxes in the short form, some are picky about that */
    if (all < 126) {
        out[n++] = 0xa1; out[n++] = (uint8_t)(all + 2);
        out[n++] = 0x30; out[n++] = (uint8_t)all;
    } else {
        n += der_put(out + n, 0xa1, all + 4);
        n += der_put(out + n, 0x30, all);
    }
    out[n++] = 0xa0; out[n++] = 3; out[n++] = 0x0a; out[n++] = 1;
    out[n++] = (uint8_t)state;
    if (name_it) {
        out[n++] = 0xa1; out[n++] = 12;
        memcpy(out + n, ntlm_mech, 12); n += 12;
    }
    if (token) {
        n += der_put(out + n, 0xa2, size + 4);
        n += der_put(out + n, 0x04, size);
        memcpy(out + n, token, size); n += size;
    }
    if (mic) {
        out[n++] = 0xa3; out[n++] = 18; out[n++] = 0x04; out[n++] = 16;
        memcpy(out + n, mic, 16); n += 16;
    }
    return n;
}

/* ---- NTLM ---- */

#define NTLM_KEY_EXCHANGE   0x40000000u
#define NTLM_FLAGS          (0x00000001u /* Unicode */ | 0x4 /* target */ | \
                             0x10 /* sign */ | 0x20 /* seal */ | \
                             0x200 /* NTLM */ | 0x8000 | \
                             0x20000 /* a server */ | 0x80000 | \
                             0x800000 /* target info */ | 0x2000000 | \
                             0x20000000 | NTLM_KEY_EXCHANGE | 0x80000000u)

static unsigned av(uint8_t *out, unsigned id, const void *what, unsigned size)
{
    put16(out, id); put16(out + 2, size);
    if (size)
        memcpy(out + 4, what, size);
    return 4 + size;
}

/* A length, another one, a place: is that inside the message? */
static int field(piece m, unsigned at, piece *out)
{
    uint32_t size, where;

    out->p = NULL; out->size = 0;
    if (m.size < 8 || at > m.size - 8)
        return 0;
    size = get16(m.p + at);
    where = get32(m.p + at + 4);
    if (!size)
        return 1;
    if (where > m.size || size > m.size - where)
        return 0;
    out->p = m.p + where; out->size = size;
    return 1;
}

static nts question(const ps_config *config, void *me, ps_login *l, piece m,
                    uint8_t *out, unsigned *out_size)
{
    uint8_t name[32], time[8];
    uint8_t *q = l->second;
    uint64_t now = config->host->now(me);
    unsigned n, size = 0, info;
    int i;

    if (m.size < 16 || m.size > sizeof(l->first))
        return PS_LOGON_FAILURE;
    memcpy(l->first, m.p, m.size);
    l->first_size = m.size;

    while (size < 15 && config->computer[size]) {
        put16(name + size * 2, config->computer[size]);
        size++;
    }
    size *= 2;
    for (i = 0; i < 8; i++)
        time[i] = (uint8_t)(now >> (8 * i));

    memset(q, 0, 56);
    memcpy(q, "NTLMSSP", 8);
    put32(q + 8, 2);
    put16(q + 12, size); put16(q + 14, size); put32(q + 16, 56);
    put32(q + 20, NTLM_FLAGS);
    config->host->random(me, l->challenge, 8);
    memcpy(q + 24, l->challenge, 8);
    q[48] = 10; q[55] = 15;
    memcpy(q + 56, name, size);
    n = info = 56 + size;
    n += av(q + n, 2, name, size);
    n += av(q + n, 1, name, size);
    n += av(q + n, 4, name, size);
    n += av(q + n, 3, name, size);
    n += av(q + n, 7, time, 8);
    n += av(q + n, 0, NULL, 0);
    put16(q + 40, n - info); put16(q + 42, n - info); put32(q + 44, info);
    l->second_size = n;
    l->step = 1;

    if (l->bare) {
        memcpy(out, q, n);
        *out_size = n;
    } else {
        *out_size = wrap(out, 1, 1, q, n, NULL);
    }
    return PS_MORE_PROCESSING;
}

static nts answer(const ps_config *config, void *me, ps_login *l, piece m,
                  int want_mic, uint8_t *out, unsigned *out_size,
                  uint8_t key[16])
{
    uint8_t hash[16], both[16], text[PS_BLOB_MAX + 8], proof[16], mic[16];
    uint16_t user[128];
    piece domain, name, response, session, info;
    uint32_t flags, mic_said = 0;
    unsigned i, n, letters;
    int known;
    nts status = PS_LOGON_FAILURE;

    l->step = 0;
    if (m.size < 64 || get32(m.p + 8) != 3 ||
        !field(m, 20, &response) || !field(m, 28, &domain) ||
        !field(m, 36, &name) || !field(m, 52, &session))
        return PS_LOGON_FAILURE;
    flags = get32(m.p + 60);
    /* NTLMv2 only: 16 bytes proof, 28 bytes, then more. The old kinds are 24
     * long and quickly guessed. No name: that's a guest. */
    if (!(flags & 1) || response.size < 16 + 28 + 4 ||
        response.size - 16 > PS_BLOB_MAX || !name.size || name.size & 1 ||
        name.size > sizeof(user) || domain.size & 1 || domain.size > 512)
        return PS_LOGON_FAILURE;

    letters = name.size / 2;
    for (i = 0; i < letters; i++)
        user[i] = get16(name.p + i * 2);
    /* Somebody we don't know takes just as long as a wrong password */
    config->host->random(me, hash, 16);
    known = !config->host->password(me, user, letters, hash);

    for (i = 0; i < letters; i++) {
        uint16_t c = user[i];
        if ((c >= 'a' && c <= 'z') || (c >= 0xe0 && c <= 0xfe && c != 0xf7))
            c -= 32;
        put16(text + i * 2, c);
    }
    n = letters * 2;
    if (domain.size)
        memcpy(text + n, domain.p, domain.size);
    hmac_md5(hash, text, n + domain.size, both);

    memcpy(text, l->challenge, 8);
    memcpy(text + 8, response.p + 16, response.size - 16);
    hmac_md5(both, text, 8 + response.size - 16, proof);
    if (ps_differ(proof, response.p, 16) || !known)
        goto done;
    hmac_md5(both, proof, 16, key);

    if (flags & NTLM_KEY_EXCHANGE) {
        uint8_t inner[16];
        if (session.size != 16)
            goto done;
        memcpy(inner, session.p, 16);
        rc4(key, inner, 16);
        memcpy(key, inner, 16);
        ps_wipe(inner, sizeof(inner));
    }

    /* Did they say that they protect all three messages? */
    info.p = response.p + 44; info.size = response.size - 44;
    while (info.size >= 4) {
        unsigned id = get16(info.p), size = get16(info.p + 2);
        if (!id || size > info.size - 4)
            break;
        if (id == 6 && size == 4)
            mic_said = get32(info.p + 4) & 2;
        info.p += 4 + size; info.size -= 4 + size;
    }
    if (mic_said) {
        struct MD5Context c;
        uint8_t pad[64], zero[16] = { 0 };

        if (m.size < 88)
            goto done;
        for (i = 0; i < 64; i++)
            pad[i] = (i < 16 ? key[i] : 0) ^ 0x36;
        MD5Init(&c);
        MD5Update(&c, pad, 64);
        MD5Update(&c, l->first, l->first_size);
        MD5Update(&c, l->second, l->second_size);
        MD5Update(&c, m.p, 72);
        MD5Update(&c, zero, 16);
        MD5Update(&c, m.p + 88, m.size - 88);
        MD5Final(mic, &c);
        for (i = 0; i < 64; i++)
            pad[i] ^= 0x36 ^ 0x5c;
        MD5Init(&c);
        MD5Update(&c, pad, 64);
        MD5Update(&c, mic, 16);
        MD5Final(mic, &c);
        ps_wipe(pad, sizeof(pad));
        if (ps_differ(mic, m.p + 72, 16))
            goto done;
    }
    status = PS_OK;

    if (l->bare) {
        *out_size = 0;
    } else if (want_mic && l->mechs_size) {
        static const char sign[] =
            "session key to server-to-client signing key magic constant";
        static const char seal[] =
            "session key to server-to-client sealing key magic constant";
        struct MD5Context c;
        uint8_t sign_key[16], seal_key[16], sum[16];

        MD5Init(&c);
        MD5Update(&c, key, 16);
        MD5Update(&c, (const uint8_t *)sign, sizeof(sign));
        MD5Final(sign_key, &c);
        MD5Init(&c);
        MD5Update(&c, key, 16);
        MD5Update(&c, (const uint8_t *)seal, sizeof(seal));
        MD5Final(seal_key, &c);
        memset(text, 0, 4);
        memcpy(text + 4, l->mechs, l->mechs_size);
        hmac_md5(sign_key, text, 4 + l->mechs_size, sum);
        if (flags & NTLM_KEY_EXCHANGE)
            rc4(seal_key, sum, 8);
        put32(mic, 1);
        memcpy(mic + 4, sum, 8);
        put32(mic + 12, 0);
        *out_size = wrap(out, 0, 0, NULL, 0, mic);
    } else {
        *out_size = wrap(out, 0, 0, NULL, 0, NULL);
    }
done:
    if (status)
        ps_wipe(key, 16);
    ps_wipe(hash, sizeof(hash));
    ps_wipe(both, sizeof(both));
    ps_wipe(proof, sizeof(proof));
    return status;
}

nts ps_login_step(const ps_config *config, void *me, ps_login *l,
                  const uint8_t *in, unsigned size,
                  uint8_t out[1024], unsigned *out_size, uint8_t key[16])
{
    piece whole, ntlm;
    int mic;

    *out_size = 0;
    whole.p = in; whole.size = size;
    if (size > PS_BLOB_MAX || unwrap(l, whole, &ntlm, &mic))
        return PS_LOGON_FAILURE;
    if (!ntlm.p) {
        /* They'd like another way first (Kerberos): say that we take NTLM */
        if (l->step || !l->mechs_size)
            return PS_LOGON_FAILURE;
        *out_size = wrap(out, 1, 1, NULL, 0, NULL);
        return PS_MORE_PROCESSING;
    }
    if (ntlm.size < 12 || memcmp(ntlm.p, "NTLMSSP", 8)) {
        if (l->step)
            return PS_LOGON_FAILURE;
        *out_size = wrap(out, 1, 1, NULL, 0, NULL);
        return PS_MORE_PROCESSING;
    }
    if (get32(ntlm.p + 8) == 1)
        return question(config, me, l, ntlm, out, out_size);
    if (l->step != 1)
        return PS_LOGON_FAILURE;
    return answer(config, me, l, ntlm, mic, out, out_size, key);
}
