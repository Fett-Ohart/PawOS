/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IKEv2 and ESP
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <string.h>
#include "ikev2.h"

/* Kinds of messages */
#define X_HELLO     34          /* IKE_SA_INIT */
#define X_LOGIN     35          /* IKE_AUTH */
#define X_NEW_KEYS  36          /* CREATE_CHILD_SA */
#define X_INFO      37          /* INFORMATIONAL */

#define F_BEGAN     0x08        /* the sender began this SA */
#define F_ANSWER    0x20

/* What is in them */
#define P_SA        33
#define P_KE        34
#define P_IDI       35
#define P_IDR       36
#define P_CERT      37
#define P_CERTREQ   38
#define P_AUTH      39
#define P_NONCE     40
#define P_NOTIFY    41
#define P_DELETE    42
#define P_TSI       44
#define P_TSR       45
#define P_SECRET    46
#define P_CONFIG    47
#define P_EAP       48
#define P_PIECE     53

/* Notifications, up to 16383 they are errors */
#define N_CRITICAL      1
#define N_SYNTAX        7
#define N_NO_PROPOSAL   14
#define N_INVALID_KE    17
#define N_AUTH_FAILED   24
#define N_NO_MORE_SAS   35
#define N_NO_ADDRESS    36
#define N_TEMPORARY     43
#define N_NO_SUCH_CHILD 44
#define N_NAT_SOURCE    16388
#define N_NAT_DEST      16389
#define N_COOKIE        16390
#define N_REKEY         16393
#define N_PIECES        16430
#define N_HASHES        16431

#define ENCR_CBC    12
#define ENCR_GCM    20

enum { ASK_NOTHING, ASK_HELLO, ASK_LOGIN, ASK_CHILD, ASK_SA, ASK_INFO, ASK_BYE_CHILD, ASK_BYE_SA };
enum { LOGIN_SERVER, LOGIN_USER, LOGIN_KNOWN, LOGIN_LAST };

#define LONGEST_WAIT    8000
#define MAX_TRIES       5       /* 1 + 2 + 4 + 8 + 8 seconds */
#define KEEP_OPEN       20000   /* a router on the way forgets us after a while of silence */
#define QUIET_TIME      30000
#define IKE_LIFE        (7 * 3600 * 1000)
#define CHILD_LIFE      (50 * 60 * 1000)

#define HEADER  28

/* SMALL THINGS ***************************************************************/

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v & 0xFFFF); }
static unsigned get16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static uint32_t get32(const uint8_t *p) { return (uint32_t)get16(p) << 16 | get16(p + 2); }

static int same(const uint8_t *a, const uint8_t *b, size_t n)
{
    uint8_t differs = 0;

    while (n--)
        differs |= *a++ ^ *b++;
    return !differs;
}

static void down(IKE *s, int error)
{
    if (s->state == IKE_DOWN)
        return;
    s->state = IKE_DOWN;
    s->error = error;
}

static size_t hash_size(int hash)
{
    return hash == 1 ? 20 : hash / 8;
}

static void forget_dh(IKE *s)
{
    if (s->dh)
        ike_dh_free(s->dh);
    s->dh = NULL;
}

/* WRITING ********************************************************************/

/* A chain of payloads: each one says in front what the next one is */
typedef struct CHAIN
{
    uint8_t data[IKE_MAX_MESSAGE - 256];
    size_t size, start;
    uint8_t first, *next;
    int full;
} CHAIN;

static void add(CHAIN *c, const void *data, size_t size)
{
    if (size > sizeof(c->data) - c->size)
    {
        c->full = 1;
        return;
    }
    if (size)
        memcpy(c->data + c->size, data, size);
    c->size += size;
}

static void add8(CHAIN *c, unsigned v) { uint8_t b = (uint8_t)v; add(c, &b, 1); }
static void add16(CHAIN *c, unsigned v) { uint8_t b[2]; put16(b, v); add(c, b, 2); }

static void begin(CHAIN *c, int type)
{
    *c->next = (uint8_t)type;
    c->start = c->size;
    add(c, "\0\0\0\0", 4);
    if (!c->full)
        c->next = c->data + c->start;
}

static void end(CHAIN *c)
{
    if (!c->full)
        put16(c->data + c->start + 2, (unsigned)(c->size - c->start));
}

static void clear(CHAIN *c)
{
    c->size = c->start = 0;
    c->full = 0;
    c->first = 0;
    c->next = &c->first;
}

static void payload(CHAIN *c, int type, const void *data, size_t size)
{
    begin(c, type);
    add(c, data, size);
    end(c);
}

static void notify(CHAIN *c, unsigned what, const void *data, size_t size)
{
    begin(c, P_NOTIFY);
    add16(c, 0);
    add16(c, what);
    add(c, data, size);
    end(c);
}

static void key_exchange(CHAIN *c, int group, const uint8_t *pub, size_t size)
{
    begin(c, P_KE);
    add16(c, group);
    add16(c, 0);
    add(c, pub, size);
    end(c);
}

/* AGREEING ON THE ENCRYPTION *************************************************/

/* What we know, the best first. Group 2 is weak, but it is all that a Windows server knows unless somebody
   changed its settings. The server signs the offer, so nobody on the way can strike out the better ones */
static const struct { uint16_t id, bits; } encrs[] =
    { { ENCR_GCM, 256 }, { ENCR_GCM, 128 }, { ENCR_CBC, 256 }, { ENCR_CBC, 128 } };
static const struct { uint16_t id, hash; } prfs[] = { { 5, 256 }, { 6, 384 }, { 2, 1 } };
static const struct { uint16_t id, hash; uint8_t icv, key; } integs[] =
    { { 12, 256, 16, 32 }, { 13, 384, 24, 48 }, { 2, 1, 12, 20 } };
static const uint16_t groups[] = { 19, 31, 20, 14, 2 };

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

static void transform(CHAIN *c, size_t *last, int *count, int type, int id, int bits)
{
    *last = c->size;
    ++*count;
    add8(c, 3);
    add8(c, 0);
    add16(c, bits ? 12 : 8);
    add8(c, type);
    add8(c, 0);
    add16(c, id);
    if (bits)
    {
        add16(c, 0x800E);
        add16(c, bits);
    }
}

/* only: this and nothing else, for answers. group: for children, 0 = none */
static void proposal(CHAIN *c, int number, int more, int ike, const uint8_t *spi, int spisize, int encr, int group,
                     const IKE_SUITE *only)
{
    size_t start = c->size, last = 0;
    int i, count = 0;

    add8(c, more ? 2 : 0);
    add8(c, 0);
    add16(c, 0);
    add8(c, number);
    add8(c, ike ? 1 : 3);
    add8(c, spisize);
    add8(c, 0);
    add(c, spi, spisize);
    for (i = 0; i < COUNT(encrs); i++)
        if (only ? encrs[i].id == only->encr && encrs[i].bits == only->key * 8 : encrs[i].id == encr)
            transform(c, &last, &count, 1, encrs[i].id, encrs[i].bits);
    for (i = 0; i < COUNT(prfs) && ike; i++)
        if (!only || prfs[i].hash == only->prf)
            transform(c, &last, &count, 2, prfs[i].id, 0);
    for (i = 0; i < COUNT(integs) && encr == ENCR_CBC; i++)
        if (!only || integs[i].hash == only->integ)
            transform(c, &last, &count, 3, integs[i].id, 0);
    if (ike && !only)
        for (i = 0; i < COUNT(groups); i++)
            transform(c, &last, &count, 4, groups[i], 0);
    else if (group)
        transform(c, &last, &count, 4, group, 0);
    if (!ike)
        transform(c, &last, &count, 5, 0, 0);
    if (c->full)
        return;
    c->data[last] = 0;
    c->data[start + 7] = (uint8_t)count;
    put16(c->data + start + 2, (unsigned)(c->size - start));
}

static void offer(CHAIN *c, int ike, const uint8_t *spi, int spisize, int group)
{
    begin(c, P_SA);
    proposal(c, 1, 1, ike, spi, spisize, ENCR_GCM, group, NULL);
    proposal(c, 2, 0, ike, spi, spisize, ENCR_CBC, group, NULL);
    end(c);
}

typedef struct CHOICE
{
    IKE_SUITE suite;
    int number;
    const uint8_t *spi;
} CHOICE;

/* Finds what fits in a list of proposals. ke: the group that came along, it is preferred */
static int choose(const uint8_t *p, size_t size, int ike, size_t spisize, int ke, CHOICE *out)
{
    while (size >= 8)
    {
        size_t len = get16(p + 2), at, i, n;
        int encr = COUNT(encrs), prf = COUNT(prfs), integ = COUNT(integs), group = COUNT(groups);
        int has_integ = 0, no_integ = 0, has_group = 0, no_group = 0, esn = 0, no_esn = 0;

        if (len < 8 || len > size || 8 + (size_t)p[6] > len)
            return 0;
        at = 8 + p[6];
        for (n = p[7]; n; n--)
        {
            const uint8_t *t = p + at;
            size_t tlen;
            int id, bits = 0, strange = 0, j;

            if (len - at < 8 || (tlen = get16(t + 2)) < 8 || tlen > len - at)
                return 0;
            at += tlen;
            id = get16(t + 6);
            for (i = 8; i < tlen;)
            {
                if (tlen - i >= 4 && get16(t + i) == 0x800E)
                    bits = get16(t + i + 2);
                else
                    strange = 1;
                if (tlen - i < 4 || !(t[i] & 0x80))
                    break;
                i += 4;
            }
            switch (t[4])
            {
                case 1:
                    for (j = 0; j < encr && !strange; j++)
                        if (encrs[j].id == id && encrs[j].bits == bits)
                            encr = j;
                    break;
                case 2:
                    for (j = 0; j < prf && !strange; j++)
                        if (prfs[j].id == id)
                            prf = j;
                    break;
                case 3:
                    has_integ = 1;
                    no_integ |= id == 0;
                    for (j = 0; j < integ && !strange; j++)
                        if (integs[j].id == id)
                            integ = j;
                    break;
                case 4:
                    has_group = 1;
                    no_group |= id == 0;
                    for (j = 0; j < COUNT(groups) && !strange; j++)
                        if (groups[j] == id && (group == COUNT(groups) || id == ke || (j < group && groups[group] != ke)))
                            group = j;
                    break;
                case 5:
                    esn = 1;
                    no_esn |= id == 0;
                    break;
            }
        }
        memset(out, 0, sizeof(*out));
        if (p[5] == (ike ? 1 : 3) && p[6] == spisize && encr < COUNT(encrs) && (!esn || no_esn) &&
            (!ike || (prf < COUNT(prfs) && group < COUNT(groups))) &&
            (ike || !has_group || no_group || group < COUNT(groups)) &&
            (encrs[encr].id == ENCR_GCM ? !has_integ || no_integ : integ < COUNT(integs)))
        {
            out->suite.encr = encrs[encr].id;
            out->suite.key = (uint8_t)(encrs[encr].bits / 8);
            if (ike)
                out->suite.prf = prfs[prf].hash;
            if (encrs[encr].id == ENCR_GCM)
                out->suite.icv = 16;
            else
            {
                out->suite.integ = integs[integ].hash;
                out->suite.icv = integs[integ].icv;
                out->suite.integ_key = integs[integ].key;
            }
            if (group < COUNT(groups) && (ike || ke || !no_group))
                out->suite.group = groups[group];
            out->number = p[4];
            out->spi = p + 8;
            return 1;
        }
        p += len;
        size -= len;
    }
    return 0;
}

/* KEYS ***********************************************************************/

/* prf+ of the specification: as many bytes as needed */
static void stretch(int hash, const uint8_t *key, size_t keysize, const uint8_t *seed, size_t size, uint8_t *out,
                    size_t want)
{
    uint8_t buf[IKE_MAX_KEY + 1024], t[IKE_MAX_KEY];
    size_t n = hash_size(hash), have = 0, take;
    uint8_t round = 1;

    while (want)
    {
        memcpy(buf, t, have);
        memcpy(buf + have, seed, size);
        buf[have + size] = round++;
        ike_hmac(hash, t, key, keysize, buf, have + size + 1);
        have = n;
        take = want < n ? want : n;
        memcpy(out, t, take);
        out += take;
        want -= take;
    }
    ms_wipe(buf, sizeof(buf));
    ms_wipe(t, sizeof(t));
}

static size_t encr_key(const IKE_SUITE *suite)
{
    return suite->key + (suite->encr == ENCR_GCM ? 4 : 0);
}

/* seed: both nonces, room for 16 bytes behind them */
static void ike_keys(IKE_SA *sa, const uint8_t *skeyseed, size_t seedsize, uint8_t *nonces, size_t size)
{
    uint8_t all[7 * IKE_MAX_KEY], *p = all;
    size_t n = hash_size(sa->suite.prf), i;
    struct { uint8_t *to; size_t size; } part[7] =
    {
        { sa->d, n }, { sa->ai, sa->suite.integ_key }, { sa->ar, sa->suite.integ_key },
        { sa->ei, encr_key(&sa->suite) }, { sa->er, encr_key(&sa->suite) }, { sa->pi, n }, { sa->pr, n }
    };

    memcpy(nonces + size, sa->spi_i, 8);
    memcpy(nonces + size + 8, sa->spi_r, 8);
    stretch(sa->suite.prf, skeyseed, seedsize, nonces, size + 16, all, sizeof(all));
    for (i = 0; i < 7; i++)
    {
        memcpy(part[i].to, p, part[i].size);
        p += part[i].size;
    }
    ms_wipe(all, sizeof(all));
}

/* began: this PC asked for it. seed: the secret of a new Diffie-Hellman, if there is one, then both nonces */
static IKE_CHILD *child_keys(IKE *s, const IKE_SA *sa, const IKE_SUITE *suite, uint32_t in, uint32_t out, int began,
                             const uint8_t *seed, size_t size)
{
    uint8_t all[4 * IKE_MAX_KEY], *p = all;
    size_t e = encr_key(suite), a = suite->integ_key;
    IKE_CHILD *c = NULL;
    int i;

    for (i = 0; i < IKE_CHILDREN; i++)
        if (!s->child[i].used)
            c = &s->child[i];
    for (i = 0; i < IKE_CHILDREN && !c; i++)
        if (i != s->out)
            c = &s->child[i];
    memset(c, 0, sizeof(*c));
    c->used = 1;
    c->suite = *suite;
    c->spi_in = in;
    c->spi_out = out;
    c->born = s->now(s->arg);
    stretch(sa->suite.prf, sa->d, hash_size(sa->suite.prf), seed, size, all, 2 * (e + a));
    memcpy(began ? c->key_out : c->key_in, p, e);
    memcpy(began ? c->auth_out : c->auth_in, p + e, a);
    p += e + a;
    memcpy(began ? c->key_in : c->key_out, p, e);
    memcpy(began ? c->auth_in : c->auth_out, p + e, a);
    ms_wipe(all, sizeof(all));
    return c;
}

static uint32_t new_child_spi(void)
{
    uint8_t b[4];
    uint32_t spi;

    ms_random(b, 4);
    b[0] |= 1;                  /* 0 to 255 have a meaning of their own */
    memcpy(&spi, b, 4);
    return spi;
}

/* ENCRYPTED MESSAGES *********************************************************/

static void transmit(IKE *s, int port, const uint8_t *data, size_t size)
{
    uint8_t m[IKE_MAX_MESSAGE + 4] = { 0 };

    s->sent = s->now(s->arg);
    if (port == 500)
    {
        s->send(s->arg, 500, data, size);
        return;
    }
    memcpy(m + 4, data, size);  /* four zeros in front: this is no ESP */
    s->send(s->arg, 4500, m, size + 4);
}

/* Returns the size, or 0 */
static size_t seal(IKE_SA *sa, int kind, int answer, uint32_t id, const CHAIN *c, uint8_t out[IKE_MAX_MESSAGE])
{
    const uint8_t *key = sa->mine ? sa->ei : sa->er, *auth = sa->mine ? sa->ai : sa->ar;
    size_t block = sa->suite.encr == ENCR_GCM ? 1 : 16, ivsize = sa->suite.encr == ENCR_GCM ? 8 : 16;
    size_t pad = (block - (c->size + 1) % block) % block, inner = c->size + pad + 1;
    size_t whole = HEADER + 4 + ivsize + inner + sa->suite.icv;
    uint8_t *iv = out + HEADER + 4, *p = iv + ivsize, plain[IKE_MAX_MESSAGE], mac[IKE_MAX_KEY];

    if (c->full || whole > IKE_MAX_MESSAGE)
        return 0;
    memcpy(out, sa->spi_i, 8);
    memcpy(out + 8, sa->spi_r, 8);
    out[16] = P_SECRET;
    out[17] = 0x20;
    out[18] = (uint8_t)kind;
    out[19] = (uint8_t)((sa->mine ? F_BEGAN : 0) | (answer ? F_ANSWER : 0));
    put32(out + 20, id);
    put32(out + 24, (uint32_t)whole);
    out[28] = c->first;
    out[29] = 0;
    put16(out + 30, (unsigned)(whole - HEADER));
    memcpy(plain, c->data, c->size);
    memset(plain + c->size, 0, pad);
    plain[inner - 1] = (uint8_t)pad;
    if (sa->suite.encr == ENCR_GCM)
    {
        uint8_t nonce[12];

        put32(iv, (uint32_t)(sa->counter >> 32));
        put32(iv + 4, (uint32_t)sa->counter);
        sa->counter++;
        memcpy(nonce, key + sa->suite.key, 4);
        memcpy(nonce + 4, iv, 8);
        ike_seal(key, sa->suite.key, nonce, out, HEADER + 4, plain, p, inner, p + inner);
    }
    else
    {
        ms_random(iv, 16);
        ike_cbc(1, key, sa->suite.key, iv, plain, p, inner);
        ike_hmac(sa->suite.integ, mac, auth, sa->suite.integ_key, out, whole - sa->suite.icv);
        memcpy(p + inner, mac, sa->suite.icv);
    }
    ms_wipe(plain, sizeof(plain));
    return whole;
}

/* Checks and decrypts into out. Returns the size or -1 */
static int unseal(const IKE_SA *sa, const uint8_t *m, size_t size, size_t head, uint8_t *out)
{
    const uint8_t *key = sa->mine ? sa->er : sa->ei, *auth = sa->mine ? sa->ar : sa->ai, *iv = m + head;
    size_t ivsize = sa->suite.encr == ENCR_GCM ? 8 : 16, inner;
    uint8_t mac[IKE_MAX_KEY];

    if (size < head + ivsize + 1 + sa->suite.icv)
        return -1;
    inner = size - head - ivsize - sa->suite.icv;
    if (sa->suite.encr == ENCR_GCM)
    {
        uint8_t nonce[12];

        memcpy(nonce, key + sa->suite.key, 4);
        memcpy(nonce + 4, iv, 8);
        if (!ike_open(key, sa->suite.key, nonce, m, head, iv + 8, out, inner, iv + 8 + inner))
            return -1;
    }
    else
    {
        if (inner % 16)
            return -1;
        ike_hmac(sa->suite.integ, mac, auth, sa->suite.integ_key, m, size - sa->suite.icv);
        if (!same(mac, m + size - sa->suite.icv, sa->suite.icv))
            return -1;
        ike_cbc(0, key, sa->suite.key, iv, iv + 16, out, inner);
    }
    if ((size_t)out[inner - 1] + 1 > inner)
        return -1;
    return (int)(inner - out[inner - 1] - 1);
}

static void ask(IKE *s, int what, int sa, int kind, const CHAIN *c)
{
    IKE_SA *on = &s->sa[sa];

    s->ask_size = seal(on, kind, 0, on->next_ask, c, s->ask);
    if (!s->ask_size)
    {
        down(s, IKE_NONSENSE);
        return;
    }
    s->asking = what;
    s->ask_sa = sa;
    s->tries = 0;
    s->asked = s->now(s->arg);
    transmit(s, 4500, s->ask, s->ask_size);
}

static void answer(IKE *s, IKE_SA *sa, int kind, const CHAIN *c)
{
    sa->answer_size = seal(sa, kind, 1, sa->next_heard, c, sa->answer);
    sa->next_heard++;
    if (sa->answer_size)
        transmit(s, 4500, sa->answer, sa->answer_size);
}

static void answer_error(IKE *s, IKE_SA *sa, int kind, int error, const void *data, size_t size)
{
    CHAIN c;

    clear(&c);
    notify(&c, error, data, size);
    answer(s, sa, kind, &c);
}

/* READING ********************************************************************/

typedef struct PART { const uint8_t *data; size_t size; } PART;

typedef struct MESSAGE
{
    PART sa, ke, nonce, idr, auth, eap, config, tsi, tsr, cookie, cert[IKE_MAX_CERTS], bye[IKE_CHILDREN];
    int certs, byes, error, unknown, nat, rekey, ke_wanted;
    uint32_t rekey_spi;
} MESSAGE;

/* 0: nonsense */
static int read_message(MESSAGE *g, int type, const uint8_t *p, size_t size)
{
    memset(g, 0, sizeof(*g));
    while (type)
    {
        size_t len;
        PART v;

        if (size < 4 || (len = get16(p + 2)) < 4 || len > size)
            return 0;
        v.data = p + 4;
        v.size = len - 4;
        switch (type)
        {
            case P_SA: g->sa = v; break;
            case P_KE: if (v.size > 4) g->ke = v; break;
            case P_NONCE: if (v.size >= 16 && v.size <= 256) g->nonce = v; break;
            case P_IDR: if (v.size > 4) g->idr = v; break;
            case P_AUTH: if (v.size > 4) g->auth = v; break;
            case P_EAP: if (v.size >= 4) g->eap = v; break;
            case P_CONFIG: if (v.size >= 4) g->config = v; break;
            case P_TSI: if (v.size >= 4) g->tsi = v; break;
            case P_TSR: if (v.size >= 4) g->tsr = v; break;
            case P_CERT:
                /* 4: an X.509 certificate */
                if (v.size > 1 && v.data[0] == 4 && g->certs < IKE_MAX_CERTS)
                {
                    g->cert[g->certs].data = v.data + 1;
                    g->cert[g->certs++].size = v.size - 1;
                }
                break;
            case P_DELETE:
                if (v.size >= 4 && g->byes < IKE_CHILDREN)
                    g->bye[g->byes++] = v;
                break;
            case P_NOTIFY:
            {
                unsigned what;
                PART n;

                if (v.size < 4 || (size_t)v.data[1] + 4 > v.size)
                    break;
                what = get16(v.data + 2);
                n.data = v.data + 4 + v.data[1];
                n.size = v.size - 4 - v.data[1];
                if (what < 16384 && !g->error)
                    g->error = what ? what : -1;
                if (what == N_INVALID_KE && n.size >= 2)
                    g->ke_wanted = get16(n.data);
                else if (what == N_COOKIE)
                    g->cookie = n;
                else if (what == N_NAT_SOURCE || what == N_NAT_DEST)
                    g->nat = 1;
                else if (what == N_REKEY && v.data[1] == 4)
                {
                    g->rekey = 1;
                    memcpy(&g->rekey_spi, v.data + 4, 4);
                }
                break;
            }
            default:
                if ((p[1] & 0x80) && (type < P_SA || type > P_PIECE))
                    g->unknown = type;
        }
        type = p[0];
        p += len;
        size -= len;
    }
    return 1;
}

/* THE FIRST MESSAGE: KEYS ****************************************************/

static void say_hello(IKE *s)
{
    uint8_t pub[256], random[20];
    size_t pubsize;
    CHAIN c;

    forget_dh(s);
    s->dh = ike_dh_new(s->group, pub, &pubsize);
    if (!s->dh)
    {
        down(s, IKE_NO_COMMON);
        return;
    }
    clear(&c);
    if (s->cookie_size)
        notify(&c, N_COOKIE, s->cookie, s->cookie_size);
    offer(&c, 1, NULL, 0, 0);
    key_exchange(&c, s->group, pub, pubsize);
    payload(&c, P_NONCE, s->ni, sizeof(s->ni));
    /* Here belongs a fingerprint of our address. A wrong one makes the server believe that there is a router in
       between, and then it puts ESP into UDP, which is what we want: nothing else gets through everywhere */
    ms_random(random, sizeof(random));
    notify(&c, N_NAT_SOURCE, random, sizeof(random));
    ms_random(random, sizeof(random));
    notify(&c, N_NAT_DEST, random, sizeof(random));
    notify(&c, N_PIECES, NULL, 0);
    notify(&c, N_HASHES, "\0\2\0\3\0\4", 6);

    memset(s->hello, 0, HEADER);
    memcpy(s->hello, s->sa[0].spi_i, 8);
    s->hello[16] = c.first;
    s->hello[17] = 0x20;
    s->hello[18] = X_HELLO;
    s->hello[19] = F_BEGAN;
    s->hello_size = HEADER + c.size;
    put32(s->hello + 24, (uint32_t)s->hello_size);
    memcpy(s->hello + HEADER, c.data, c.size);
    memcpy(s->ask, s->hello, s->hello_size);
    s->ask_size = s->hello_size;
    s->asking = ASK_HELLO;
    s->ask_sa = 0;
    s->tries = 0;
    s->asked = s->now(s->arg);
    transmit(s, 500, s->ask, s->ask_size);
}

static void range(CHAIN *c, int type)
{
    begin(c, type);
    add(c, "\1\0\0\0" "\7\0\0\x10" "\0\0\xFF\xFF" "\0\0\0\0" "\xFF\xFF\xFF\xFF", 20);
    end(c);
}

/* Nothing in here says who the user is: the server hasn't shown yet who it is */
static void begin_login(IKE *s)
{
    uint8_t id[8] = { 1 };
    CHAIN c;

    clear(&c);
    memcpy(id + 4, &s->local, 4);
    payload(&c, P_IDI, id, sizeof(id));
    payload(&c, P_CERTREQ, "\4", 1);
    /* An address, a mask, name servers */
    payload(&c, P_CONFIG, "\1\0\0\0" "\0\1\0\0" "\0\2\0\0" "\0\3\0\0", 16);
    s->child_spi = new_child_spi();
    offer(&c, 0, (uint8_t *)&s->child_spi, 4, 0);
    range(&c, P_TSI);
    range(&c, P_TSR);
    s->login = LOGIN_SERVER;
    s->state = IKE_LOGIN;
    ask(s, ASK_LOGIN, 0, X_LOGIN, &c);
}

static void hello_in(IKE *s, const uint8_t *m, size_t size)
{
    uint8_t secret[256], skeyseed[IKE_MAX_KEY], nonces[32 + 256 + 16];
    size_t n;
    IKE_SA *sa = &s->sa[0];
    CHOICE choice;
    MESSAGE g;
    int i;

    if (s->asking != ASK_HELLO || !(m[19] & F_ANSWER) || get32(m + 20) || !same(m, sa->spi_i, 8) ||
        size > sizeof(s->hello_answer) || !read_message(&g, m[16], m + HEADER, size - HEADER))
        return;
    if (g.cookie.size && !g.sa.size)
    {
        if (g.cookie.size > sizeof(s->cookie) || ++s->hellos > 5)
            return;
        memcpy(s->cookie, g.cookie.data, g.cookie.size);
        s->cookie_size = g.cookie.size;
        say_hello(s);
        return;
    }
    if (g.error == N_INVALID_KE)
    {
        for (i = 0; i < COUNT(groups); i++)
            if (groups[i] == g.ke_wanted && ++s->hellos <= 5)
            {
                s->group = g.ke_wanted;
                say_hello(s);
                return;
            }
        down(s, IKE_NO_COMMON);
        return;
    }
    if (g.error)
    {
        down(s, g.error == N_NO_PROPOSAL ? IKE_NO_COMMON : IKE_REFUSED);
        return;
    }
    if (!g.sa.size || !g.ke.size || !g.nonce.size || same(m + 8, (const uint8_t *)"\0\0\0\0\0\0\0\0", 8))
        return;
    if (!choose(g.sa.data, g.sa.size, 1, 0, s->group, &choice) || choice.suite.group != s->group ||
        (int)get16(g.ke.data) != s->group || !g.nat)
    {
        down(s, IKE_NO_COMMON);
        return;
    }
    if (!ike_dh_secret(s->dh, g.ke.data + 4, g.ke.size - 4, secret, &n))
    {
        down(s, IKE_NONSENSE);
        return;
    }
    forget_dh(s);
    s->asking = ASK_NOTHING;
    memcpy(s->hello_answer, m, size);
    s->hello_answer_size = size;
    memcpy(s->nr, g.nonce.data, g.nonce.size);
    s->nr_size = g.nonce.size;
    memcpy(nonces, s->ni, 32);
    memcpy(nonces + 32, s->nr, s->nr_size);
    memcpy(sa->spi_r, m + 8, 8);
    sa->suite = choice.suite;
    sa->used = sa->mine = 1;
    sa->next_ask = 1;
    sa->born = s->heard = s->now(s->arg);
    ike_hmac(sa->suite.prf, skeyseed, nonces, 32 + s->nr_size, secret, n);
    ike_keys(sa, skeyseed, hash_size(sa->suite.prf), nonces, 32 + s->nr_size);
    ms_wipe(secret, sizeof(secret));
    ms_wipe(skeyseed, sizeof(skeyseed));
    begin_login(s);
}

/* SIGNING IN *****************************************************************/

/* What one side signs: its first message, the other one's nonce and its own name.
   out: room for 8192 + 256 + 64 */
static size_t signed_part(IKE *s, int ours, const uint8_t *id, size_t idsize, uint8_t *out)
{
    const IKE_SA *sa = &s->sa[0];
    size_t n = ours ? s->hello_size : s->hello_answer_size;

    memcpy(out, ours ? s->hello : s->hello_answer, n);
    memcpy(out + n, ours ? s->nr : s->ni, ours ? s->nr_size : 32);
    n += ours ? s->nr_size : 32;
    ike_hmac(sa->suite.prf, out + n, ours ? sa->pi : sa->pr, hash_size(sa->suite.prf), id, idsize);
    return n + hash_size(sa->suite.prf);
}

/* A signature of two numbers, each with its length, becomes two numbers of the same length */
static size_t flat_signature(const uint8_t *p, size_t size, uint8_t out[132])
{
    const uint8_t *number[2];
    size_t len[2], at, n;
    int i;

    if (size < 2 || p[0] != 0x30)
        return 0;
    at = p[1] == 0x81 ? 3 : 2;
    for (i = 0; i < 2; i++)
    {
        if (at + 2 > size || p[at] != 2 || p[at + 1] > size - at - 2)
            return 0;
        number[i] = p + at + 2;
        len[i] = p[at + 1];
        at += 2 + len[i];
        while (len[i] && !*number[i])
            number[i]++, len[i]--;
    }
    n = len[0] > len[1] ? len[0] : len[1];
    n = n <= 32 ? 32 : n <= 48 ? 48 : 66;
    if (len[0] > n || len[1] > n)
        return 0;
    memset(out, 0, 2 * n);
    for (i = 0; i < 2; i++)
        memcpy(out + (i + 1) * n - len[i], number[i], len[i]);
    return 2 * n;
}

/* 0: wrong, and we are down */
static int check_server(IKE *s, const MESSAGE *g)
{
    static const uint8_t rsa[] = { 0x06, 9, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 1, 1 };
    static const uint8_t ecdsa[] = { 0x06, 8, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 4, 3 };
    static const uint8_t sha2[] = { 0x60, 0x86, 0x48, 0x01, 0x65, 3, 4, 2 };
    static const int hashes[] = { 0, 256, 384, 512 };
    const uint8_t *certs[IKE_MAX_CERTS], *sig = g->auth.data + 4;
    size_t sizes[IKE_MAX_CERTS], sigsize = g->auth.size - 4, n, i;
    uint8_t flat[132];
    int kind = 0, hash = 0, error;

    switch (g->auth.data[0])
    {
        case 1:
            kind = IKE_RSA;
            break;
        case 9: case 10: case 11:
            kind = IKE_ECDSA;
            hash = hashes[g->auth.data[0] - 8];
            break;
        case 14:
        {
            const uint8_t *a = sig + 1;
            size_t len = sig[0];

            if (len + 1 > sigsize || len < 12)
                break;
            sig += 1 + len;
            sigsize -= 1 + len;
            if (!memcmp(a + 2, rsa, sizeof(rsa)) && a[12] >= 11 && a[12] <= 13)
            {
                kind = IKE_RSA;
                hash = hashes[a[12] - 10];
            }
            else if (!memcmp(a + 2, rsa, sizeof(rsa)) && a[12] == 10)
            {
                for (i = 13; i + sizeof(sha2) < len; i++)
                    if (!memcmp(a + i, sha2, sizeof(sha2)) && a[i + 8] >= 1 && a[i + 8] <= 3)
                    {
                        kind = IKE_RSA_PSS;
                        hash = hashes[a[i + 8]];
                        break;
                    }
            }
            else if (!memcmp(a + 2, ecdsa, sizeof(ecdsa)) && a[11] >= 2 && a[11] <= 4)
            {
                hash = hashes[a[11] - 1];
                sigsize = flat_signature(sig, sigsize, flat);
                sig = flat;
                kind = sigsize ? IKE_ECDSA : 0;
            }
            break;
        }
    }
    if (!kind || !g->certs)
    {
        down(s, IKE_FALSE_SERVER);
        return 0;
    }
    for (i = 0; i < (size_t)g->certs; i++)
    {
        certs[i] = g->cert[i].data;
        sizes[i] = g->cert[i].size;
    }
    memcpy(s->id_r, g->idr.data, g->idr.size);
    s->id_r_size = g->idr.size;
    /* big holds the message that is being read, its end is free */
    n = signed_part(s, 0, s->id_r, s->id_r_size, (uint8_t *)s->piece);
    error = s->check(s->arg, certs, sizes, g->certs, kind, hash, (uint8_t *)s->piece, n, sig, sigsize);
    if (error)
    {
        s->cert_error = error;
        down(s, IKE_BAD_CERT);
        return 0;
    }
    return 1;
}

/* Both sides show that they know the same about the password */
static void login_proof(IKE *s, int ours, uint8_t *out)
{
    const IKE_SA *sa = &s->sa[0];
    uint8_t msk[64] = { 0 }, key[IKE_MAX_KEY], id[8] = { 1 };
    size_t n;

    memcpy(msk, s->chap.keys, 32);
    memcpy(id + 4, &s->local, 4);
    ike_hmac(sa->suite.prf, key, msk, sizeof(msk), "Key Pad for IKEv2", 17);
    n = ours ? signed_part(s, 1, id, sizeof(id), (uint8_t *)s->piece) : signed_part(s, 0, s->id_r, s->id_r_size, (uint8_t *)s->piece);
    ike_hmac(sa->suite.prf, out, key, hash_size(sa->suite.prf), s->piece, n);
    ms_wipe(msk, sizeof(msk));
    ms_wipe(key, sizeof(key));
}

static void say_eap(IKE *s, int id, int type, const void *data, size_t size)
{
    uint8_t m[640];
    CHAIN c;

    m[0] = 2;
    m[1] = (uint8_t)id;
    put16(m + 2, (unsigned)size + 5);
    m[4] = (uint8_t)type;
    memcpy(m + 5, data, size);
    clear(&c);
    payload(&c, P_EAP, m, size + 5);
    ask(s, ASK_LOGIN, 0, X_LOGIN, &c);
}

static void eap(IKE *s, const uint8_t *m, size_t size)
{
    size_t n = strlen(s->user);
    uint8_t r[54 + sizeof(s->user)];

    if (get16(m + 2) < 4 || get16(m + 2) > size)
    {
        down(s, IKE_NONSENSE);
        return;
    }
    size = get16(m + 2);
    if (m[0] == 3 && s->login == LOGIN_KNOWN)
    {
        uint8_t proof[4 + IKE_MAX_KEY] = { 2 };
        CHAIN c;

        login_proof(s, 1, proof + 4);
        clear(&c);
        payload(&c, P_AUTH, proof, 4 + hash_size(s->sa[0].suite.prf));
        s->login = LOGIN_LAST;
        ask(s, ASK_LOGIN, 0, X_LOGIN, &c);
        return;
    }
    if (m[0] == 4)
    {
        down(s, 691);
        return;
    }
    if (m[0] != 1 || size < 5)
    {
        down(s, IKE_FALSE_SERVER);
        return;
    }
    if (m[4] == 1)
        say_eap(s, m[1], 1, s->user, n);
    else if (m[4] == 2)
        say_eap(s, m[1], 2, "", 0);
    else if (m[4] != 26)
    {
        if (m[4] == 6 || m[4] == 4 || m[4] == 13 || m[4] >= 17)
            say_eap(s, m[1], 3, "\x1A", 1);     /* no, but we know number 26 */
        else
            down(s, IKE_NO_LOGIN);
    }
    else if (size >= 26 && m[5] == 1 && m[9] == 16)
    {
        memset(r, 0, 54);
        r[0] = 2;
        r[1] = m[6];
        put16(r + 2, (unsigned)(54 + n));
        r[4] = 49;
        ms_random(r + 5, 16);
        mschap_answer(&s->chap, s->user, s->password_hash, r + 5, m + 10);
        memcpy(r + 29, s->chap.reply, 24);
        memcpy(r + 54, s->user, n);
        say_eap(s, m[1], 26, r, 54 + n);
    }
    else if (size >= 9 && m[5] == 3)
    {
        if (!mschap_real(&s->chap, m + 9, size - 9))
        {
            down(s, IKE_FALSE_SERVER);
            return;
        }
        s->login = LOGIN_KNOWN;
        say_eap(s, m[1], 26, "\3", 1);
    }
    else if (size >= 9 && m[5] == 4)
    {
        int error = mschap_error(m + 9, size - 9);

        say_eap(s, m[1], 26, "\4", 1);
        down(s, error);
    }
    else
        down(s, IKE_NONSENSE);
}

static void read_config(IKE *s, PART v)
{
    size_t i = 4, len;
    int dns = 0;

    while (v.size - i >= 4)
    {
        len = get16(v.data + i + 2);
        if (len > v.size - i - 4)
            return;
        if (len >= 4)
        {
            switch (get16(v.data + i) & 0x7FFF)
            {
                case 1:
                    memcpy(&s->address, v.data + i + 4, 4);
                    break;
                case 2:
                    memcpy(&s->mask, v.data + i + 4, 4);
                    break;
                case 3:
                    if (dns < 2)
                        memcpy(&s->dns[dns++], v.data + i + 4, 4);
                    break;
            }
        }
        i += 4 + len;
    }
}

static void read_ranges(IKE *s, PART v)
{
    size_t i = 4, len;

    while (v.size - i >= 8)
    {
        len = get16(v.data + i + 2);
        if (len < 8 || len > v.size - i)
            return;
        if (v.data[i] == 7 && len == 16 && s->ranges < IKE_MAX_RANGES)
        {
            s->range[s->ranges].first = get32(v.data + i + 8);
            s->range[s->ranges].last = get32(v.data + i + 12);
            if (s->range[s->ranges].first <= s->range[s->ranges].last)
                s->ranges++;
        }
        i += len;
    }
}

static void login_in(IKE *s, const MESSAGE *g)
{
    uint8_t proof[IKE_MAX_KEY], nonces[32 + 256];
    size_t n = hash_size(s->sa[0].suite.prf);
    uint32_t spi;
    CHOICE choice;

    if (s->login == LOGIN_SERVER)
    {
        if (g->error)
        {
            down(s, g->error == N_NO_PROPOSAL ? IKE_NO_COMMON : IKE_REFUSED);
            return;
        }
        if (!g->auth.size || !g->idr.size || g->idr.size > sizeof(s->id_r))
        {
            down(s, IKE_FALSE_SERVER);
            return;
        }
        if (!check_server(s, g))
            return;
        s->login = LOGIN_USER;
        if (!g->eap.size)
        {
            down(s, IKE_NO_LOGIN);      /* it takes certificates only */
            return;
        }
    }
    if (s->login != LOGIN_LAST)
    {
        if (g->eap.size)
            eap(s, g->eap.data, g->eap.size);
        else
            down(s, g->error == N_AUTH_FAILED ? 691 : g->error ? IKE_REFUSED : IKE_NONSENSE);
        return;
    }

    /* The last answer: the server's proof, our address, the keys for the packets */
    if (g->auth.size)
    {
        login_proof(s, 0, proof);
        if (g->auth.data[0] != 2 || g->auth.size != 4 + n || !same(proof, g->auth.data + 4, n))
        {
            down(s, IKE_FALSE_SERVER);
            return;
        }
    }
    if (g->error || !g->auth.size)
    {
        down(s, g->error == N_AUTH_FAILED ? 691 : g->error == N_NO_ADDRESS ? IKE_NO_ADDRESS :
                g->error == N_NO_PROPOSAL ? IKE_NO_COMMON : g->error ? IKE_REFUSED : IKE_FALSE_SERVER);
        return;
    }
    if (g->config.size)
        read_config(s, g->config);
    if (!s->address)
    {
        down(s, IKE_NO_ADDRESS);
        return;
    }
    if (!choose(g->sa.data, g->sa.size, 0, 4, 0, &choice) || choice.suite.group)
    {
        down(s, IKE_NO_COMMON);
        return;
    }
    if (g->tsr.size)
        read_ranges(s, g->tsr);
    if (!s->ranges)
    {
        down(s, IKE_NONSENSE);
        return;
    }
    memcpy(nonces, s->ni, 32);
    memcpy(nonces + 32, s->nr, s->nr_size);
    memcpy(&spi, choice.spi, 4);
    s->out = (int)(child_keys(s, &s->sa[0], &choice.suite, s->child_spi, spi, 1, nonces, 32 + s->nr_size) - s->child);
    s->state = IKE_UP;
    ms_wipe(s->password_hash, sizeof(s->password_hash));
    ms_wipe(&s->chap, sizeof(s->chap));
}

/* NEW KEYS *******************************************************************/

static IKE_CHILD *find_child(IKE *s, uint32_t spi, int in)
{
    int i;

    for (i = 0; i < IKE_CHILDREN; i++)
        if (s->child[i].used && (in ? s->child[i].spi_in : s->child[i].spi_out) == spi)
            return &s->child[i];
    return NULL;
}

/* The other SA takes over. It gets its keys from the old one */
static int next_sa(IKE *s, const IKE_SUITE *suite, int began, const uint8_t *spi_i, const uint8_t *spi_r,
                   const uint8_t *secret, size_t secretsize, const uint8_t *ni, size_t nisize, const uint8_t *nr,
                   size_t nrsize)
{
    const IKE_SA *old = &s->sa[s->cur];
    IKE_SA *sa = &s->sa[!s->cur];
    uint8_t buf[256 + 2 * 256 + 16], skeyseed[IKE_MAX_KEY];

    if (sa->used)
        return 0;
    memset(sa, 0, sizeof(*sa));
    memcpy(buf, secret, secretsize);
    memcpy(buf + secretsize, ni, nisize);
    memcpy(buf + secretsize + nisize, nr, nrsize);
    ike_hmac(old->suite.prf, skeyseed, old->d, hash_size(old->suite.prf), buf, secretsize + nisize + nrsize);
    sa->suite = *suite;
    sa->used = 1;
    sa->mine = (uint8_t)began;
    memcpy(sa->spi_i, spi_i, 8);
    memcpy(sa->spi_r, spi_r, 8);
    sa->born = s->now(s->arg);
    ike_keys(sa, skeyseed, hash_size(old->suite.prf), buf + secretsize, nisize + nrsize);
    ms_wipe(buf, sizeof(buf));
    ms_wipe(skeyseed, sizeof(skeyseed));
    return 1;
}

static void renew_sa(IKE *s)
{
    uint8_t pub[256];
    size_t pubsize;
    CHAIN c;

    s->group = s->sa[s->cur].suite.group;
    forget_dh(s);
    s->dh = ike_dh_new(s->group, pub, &pubsize);
    if (!s->dh)
        return;
    ms_random(s->new_spi, 8);
    ms_random(s->ni, 32);
    clear(&c);
    begin(&c, P_SA);
    proposal(&c, 1, 0, 1, s->new_spi, 8, s->sa[s->cur].suite.encr, s->group, &s->sa[s->cur].suite);
    end(&c);
    payload(&c, P_NONCE, s->ni, 32);
    key_exchange(&c, s->group, pub, pubsize);
    ask(s, ASK_SA, s->cur, X_NEW_KEYS, &c);
}

static void renew_child(IKE *s)
{
    uint8_t pub[256], spi[8] = { 3, 4, N_REKEY >> 8, N_REKEY & 0xFF };
    size_t pubsize;
    int group = s->pfs ? s->sa[s->cur].suite.group : 0;
    CHAIN c;

    forget_dh(s);
    if (group)
    {
        s->dh = ike_dh_new(group, pub, &pubsize);
        if (!s->dh)
            return;
    }
    s->rekeying = s->child[s->out].spi_in;
    s->child_spi = new_child_spi();
    ms_random(s->ni, 32);
    clear(&c);
    memcpy(spi + 4, &s->rekeying, 4);
    payload(&c, P_NOTIFY, spi, 8);
    offer(&c, 0, (uint8_t *)&s->child_spi, 4, group);
    payload(&c, P_NONCE, s->ni, 32);
    if (group)
        key_exchange(&c, group, pub, pubsize);
    range(&c, P_TSI);
    range(&c, P_TSR);
    ask(s, ASK_CHILD, s->cur, X_NEW_KEYS, &c);
}

static void new_keys_answer(IKE *s, int what, const MESSAGE *g)
{
    uint8_t secret[256], seed[256 + 32 + 256];
    size_t n = 0;
    uint32_t spi;
    CHOICE choice;
    int group = what == ASK_SA ? s->group : s->pfs ? s->sa[s->cur].suite.group : 0;

    if (g->error || !choose(g->sa.data, g->sa.size, what == ASK_SA, what == ASK_SA ? 8 : 4, group, &choice) ||
        !g->nonce.size || choice.suite.group != group || (group && (!g->ke.size || (int)get16(g->ke.data) != group)) ||
        (group && !ike_dh_secret(s->dh, g->ke.data + 4, g->ke.size - 4, secret, &n)))
    {
        /* The old keys still work. Both may have tried at once, so not at the same moment again */
        ms_random(seed, 1);
        s->again = s->now(s->arg) + 5000 + 100 * seed[0];
        if (what == ASK_CHILD && !s->pfs && (g->error == N_NO_PROPOSAL || g->error == N_INVALID_KE))
        {
            s->pfs = 1;
            s->again = 0;
        }
        forget_dh(s);
        return;
    }
    forget_dh(s);
    if (what == ASK_SA)
    {
        if (next_sa(s, &choice.suite, 1, s->new_spi, choice.spi, secret, n, s->ni, 32, g->nonce.data, g->nonce.size))
        {
            s->old_sa = s->cur;
            s->cur = !s->cur;
        }
    }
    else
    {
        memcpy(seed, secret, n);
        memcpy(seed + n, s->ni, 32);
        memcpy(seed + n + 32, g->nonce.data, g->nonce.size);
        memcpy(&spi, choice.spi, 4);
        s->out = (int)(child_keys(s, &s->sa[s->cur], &choice.suite, s->child_spi, spi, 1, seed,
                                  n + 32 + g->nonce.size) - s->child);
        s->old_child = s->rekeying;
        ms_wipe(seed, sizeof(seed));
    }
    ms_wipe(secret, sizeof(secret));
}

/* The server wants new keys */
static void new_keys_asked(IKE *s, int on, const MESSAGE *g)
{
    IKE_SA *sa = &s->sa[on];
    uint8_t pub[256], secret[256], nonce[32], spi[8], seed[256 + 256 + 32], wanted[2];
    size_t pubsize, n = 0;
    uint32_t in, out;
    int ike = g->sa.size >= 8 && g->sa.data[5] == 1, group = 0;
    void *dh = NULL;
    CHOICE choice;
    CHAIN c;

    if (on != s->cur || s->asking == ASK_SA || s->asking == ASK_CHILD || (ike && s->sa[!on].used))
    {
        answer_error(s, sa, X_NEW_KEYS, N_TEMPORARY, NULL, 0);
        return;
    }
    if (!ike && !g->rekey)
    {
        answer_error(s, sa, X_NEW_KEYS, N_NO_MORE_SAS, NULL, 0);
        return;
    }
    if (!ike && !find_child(s, g->rekey_spi, 0))
    {
        answer_error(s, sa, X_NEW_KEYS, N_NO_SUCH_CHILD, NULL, 0);
        return;
    }
    if (!g->nonce.size || (!ike && (!g->tsi.size || !g->tsr.size || g->tsi.size > 1000 || g->tsr.size > 1000)))
    {
        answer_error(s, sa, X_NEW_KEYS, N_SYNTAX, NULL, 0);
        return;
    }
    if (g->ke.size)
        group = get16(g->ke.data);
    if (!choose(g->sa.data, g->sa.size, ike, ike ? 8 : 4, group, &choice))
    {
        answer_error(s, sa, X_NEW_KEYS, N_NO_PROPOSAL, NULL, 0);
        return;
    }
    if (choice.suite.group)
    {
        if (choice.suite.group != group)
        {
            put16(wanted, choice.suite.group);
            answer_error(s, sa, X_NEW_KEYS, N_INVALID_KE, wanted, 2);
            return;
        }
        dh = ike_dh_new(group, pub, &pubsize);
        if (!dh || !ike_dh_secret(dh, g->ke.data + 4, g->ke.size - 4, secret, &n))
        {
            if (dh)
                ike_dh_free(dh);
            answer_error(s, sa, X_NEW_KEYS, N_SYNTAX, NULL, 0);
            return;
        }
        ike_dh_free(dh);
    }
    ms_random(nonce, 32);
    ms_random(spi, 8);
    in = new_child_spi();
    if (!ike)
        memcpy(spi, &in, 4);
    clear(&c);
    begin(&c, P_SA);
    proposal(&c, choice.number, 0, ike, spi, ike ? 8 : 4, choice.suite.encr, choice.suite.group, &choice.suite);
    end(&c);
    payload(&c, P_NONCE, nonce, 32);
    if (choice.suite.group)
        key_exchange(&c, group, pub, pubsize);
    if (ike)
    {
        next_sa(s, &choice.suite, 0, choice.spi, spi, secret, n, g->nonce.data, g->nonce.size, nonce, 32);
        answer(s, sa, X_NEW_KEYS, &c);
        s->cur = !s->cur;       /* the server takes back the old one */
    }
    else
    {
        payload(&c, P_TSI, g->tsi.data, g->tsi.size);
        payload(&c, P_TSR, g->tsr.data, g->tsr.size);
        memcpy(seed, secret, n);
        memcpy(seed + n, g->nonce.data, g->nonce.size);
        memcpy(seed + n + g->nonce.size, nonce, 32);
        memcpy(&out, choice.spi, 4);
        /* We send with it as soon as something comes that way, then the server surely has it */
        child_keys(s, sa, &choice.suite, in, out, 0, seed, n + g->nonce.size + 32);
        answer(s, sa, X_NEW_KEYS, &c);
        ms_wipe(seed, sizeof(seed));
    }
    ms_wipe(secret, sizeof(secret));
}

/* IN BETWEEN *****************************************************************/

static void drop_child(IKE *s, IKE_CHILD *c)
{
    int i, was = s->out;

    ms_wipe(c, sizeof(*c));
    if (c != &s->child[was])
        return;
    for (i = 0; i < IKE_CHILDREN; i++)
        if (s->child[i].used && (!s->child[s->out].used || s->child[i].born > s->child[s->out].born))
            s->out = i;
}

static void info_asked(IKE *s, int on, const MESSAGE *g)
{
    int i, ended = 0;
    size_t j;
    CHAIN c;

    clear(&c);
    for (i = 0; i < g->byes; i++)
    {
        const uint8_t *d = g->bye[i].data;

        if (d[0] == 1)
            ended = 1;
        else if (d[0] == 3 && d[1] == 4)
        {
            for (j = 4; j + 4 <= g->bye[i].size; j += 4)
            {
                IKE_CHILD *child;
                uint8_t bye[8] = { 3, 4, 0, 1 };
                uint32_t spi;

                memcpy(&spi, d + j, 4);
                child = find_child(s, spi, 0);
                if (!child)
                    continue;
                memcpy(bye + 4, &child->spi_in, 4);
                payload(&c, P_DELETE, bye, 8);
                drop_child(s, child);
            }
        }
    }
    answer(s, &s->sa[on], X_INFO, &c);
    if (ended && on != s->cur)
    {
        ms_wipe(&s->sa[on], sizeof(s->sa[on]));
        if (s->old_sa == on)
            s->old_sa = -1;
        if (s->asking && s->ask_sa == on)
            s->asking = ASK_NOTHING;
    }
    else if (ended || !s->child[s->out].used)
        down(s, IKE_ENDED);
}

static void asked_done(IKE *s, const MESSAGE *g)
{
    int what = s->asking;
    IKE_CHILD *c;

    s->asking = ASK_NOTHING;
    s->sa[s->ask_sa].next_ask++;
    switch (what)
    {
        case ASK_LOGIN:
            login_in(s, g);
            break;
        case ASK_CHILD:
        case ASK_SA:
            new_keys_answer(s, what, g);
            break;
        case ASK_BYE_CHILD:
            c = find_child(s, s->old_child, 1);
            if (c)
                drop_child(s, c);
            s->old_child = 0;
            break;
        case ASK_BYE_SA:
            ms_wipe(&s->sa[s->ask_sa], sizeof(s->sa[0]));
            s->old_sa = -1;
            break;
    }
}

/* Returns the size of a whole message in big, or -1 */
static int collect(IKE *s, int on, const uint8_t *m, size_t size, int *first)
{
    int number, count, n, i, other;
    uint32_t id = get32(m + 20);
    size_t all = 0;

    if (size < HEADER + 8)
        return -1;
    number = get16(m + HEADER + 4);
    count = get16(m + HEADER + 6);
    if (!number || number > count || count > IKE_MAX_PIECES)
        return -1;
    n = unseal(&s->sa[on], m, size, HEADER + 8, s->big);
    if (n < 0 || n > IKE_PIECE)
        return -1;
    other = s->piece_sa != on || s->piece_id != id || s->piece_answer != (m[19] & F_ANSWER);
    if (other || count > s->pieces)
    {
        /* All new. More pieces than before: the sender tries it with smaller ones */
        memset(s->piece_size, 0, sizeof(s->piece_size));
        s->piece_sa = on;
        s->piece_id = id;
        s->piece_answer = m[19] & F_ANSWER;
        s->pieces = count;
    }
    if (count < s->pieces)
        return -1;
    if (number == 1)
        s->piece_first = m[HEADER];
    memcpy(s->piece[number - 1], s->big, n);
    s->piece_size[number - 1] = (uint16_t)(n + 1);
    for (i = 0; i < count; i++)
        if (!s->piece_size[i])
            return -1;
    for (i = 0; i < count; i++)
    {
        memcpy(s->big + all, s->piece[i], s->piece_size[i] - 1);
        all += s->piece_size[i] - 1;
    }
    s->pieces = 0;
    *first = s->piece_first;
    return (int)all;
}

static void message_in(IKE *s, const uint8_t *m, size_t size)
{
    uint32_t id = get32(m + 20);
    int on, n, first = m[HEADER], theirs;
    IKE_SA *sa;
    MESSAGE g;

    for (on = 0; on < 2; on++)
        if (s->sa[on].used && same(m, s->sa[on].spi_i, 8) && same(m + 8, s->sa[on].spi_r, 8))
            break;
    if (on == 2 || size < HEADER + 4 || get16(m + HEADER + 2) != size - HEADER)
        return;
    sa = &s->sa[on];
    if ((m[19] & F_BEGAN ? 0 : 1) != sa->mine)
        return;
    theirs = !(m[19] & F_ANSWER);
    if (theirs ? id != sa->next_heard && id + 1 != sa->next_heard :
                 !s->asking || s->ask_sa != on || id != sa->next_ask)
        return;
    if (m[16] == P_SECRET)
        n = unseal(sa, m, size, HEADER + 4, s->big);
    else if (m[16] == P_PIECE)
        n = collect(s, on, m, size, &first);
    else
        return;
    if (n < 0)
        return;
    s->heard = s->now(s->arg);
    if (theirs && id + 1 == sa->next_heard)
    {
        if (sa->answer_size)
            transmit(s, 4500, sa->answer, sa->answer_size);
        return;
    }
    if (!read_message(&g, first, s->big, n))
    {
        if (theirs)
            answer_error(s, sa, m[18], N_SYNTAX, NULL, 0);
        return;
    }
    if (!theirs)
    {
        if (m[18] == s->ask[18])
            asked_done(s, &g);
        return;
    }
    if (s->state != IKE_UP)
        return;
    if (g.unknown)
    {
        uint8_t type = (uint8_t)g.unknown;

        answer_error(s, sa, m[18], N_CRITICAL, &type, 1);
    }
    else if (m[18] == X_NEW_KEYS)
        new_keys_asked(s, on, &g);
    else if (m[18] == X_INFO)
        info_asked(s, on, &g);
    else
        answer_error(s, sa, m[18], N_SYNTAX, NULL, 0);
}

/* PACKETS ********************************************************************/

/* Has this number been here already, or is it too old? mark: now it has */
static int seen(IKE_CHILD *c, uint32_t n, int mark)
{
    const uint32_t bits = 32 * COUNT(c->window);
    uint32_t i;

    if (!n || (n <= c->newest && c->newest - n >= bits - 32))
        return 1;
    if (n <= c->newest && (c->window[n % bits / 32] >> (n % 32) & 1))
        return 1;
    if (!mark)
        return 0;
    if (n > c->newest)
    {
        uint32_t from = c->newest / 32, steps = n / 32 - from;

        for (i = 1; i <= steps && i <= bits / 32; i++)
            c->window[(from + i) % (bits / 32)] = 0;
        c->newest = n;
    }
    c->window[n % bits / 32] |= 1u << (n % 32);
    return 0;
}

static void esp_in(IKE *s, const uint8_t *m, size_t size)
{
    size_t ivsize, inner;
    uint8_t *p = s->big, mac[IKE_MAX_KEY];
    uint32_t spi, number, from;
    IKE_CHILD *c;
    int i;

    if (size < 8 || s->state != IKE_UP)
        return;
    memcpy(&spi, m, 4);
    c = find_child(s, spi, 1);
    if (!c)
        return;
    number = get32(m + 4);
    ivsize = c->suite.encr == ENCR_GCM ? 8 : 16;
    if (size < 8 + ivsize + 2 + c->suite.icv || seen(c, number, 0))
        return;
    inner = size - 8 - ivsize - c->suite.icv;
    if (c->suite.encr == ENCR_GCM)
    {
        uint8_t nonce[12];

        memcpy(nonce, c->key_in + c->suite.key, 4);
        memcpy(nonce + 4, m + 8, 8);
        if (!ike_open(c->key_in, c->suite.key, nonce, m, 8, m + 16, p, inner, m + 16 + inner))
            return;
    }
    else
    {
        if (inner % 16)
            return;
        ike_hmac(c->suite.integ, mac, c->auth_in, c->suite.integ_key, m, size - c->suite.icv);
        if (!same(mac, m + size - c->suite.icv, c->suite.icv))
            return;
        ike_cbc(0, c->key_in, c->suite.key, m + 8, m + 24, p, inner);
    }
    if (seen(c, number, 1))
        return;
    s->heard = s->now(s->arg);
    if (c != &s->child[s->out] && c->born >= s->child[s->out].born)
        s->out = (int)(c - s->child);   /* the server uses the new keys, so can we */

    if (p[inner - 1] != 4 || (size_t)p[inner - 2] + 2 > inner)
        return;                         /* not IPv4, or only there to confuse listeners */
    inner -= p[inner - 2] + 2;
    if (inner < 20 || p[0] >> 4 != 4 || get16(p + 2) < 20 || get16(p + 2) > inner || memcmp(p + 16, &s->address, 4))
        return;
    from = get32(p + 12);
    for (i = 0; i < s->ranges; i++)
        if (from >= s->range[i].first && from <= s->range[i].last)
        {
            s->deliver(s->arg, p, get16(p + 2));
            return;
        }
}

void ike_output(IKE *s, const void *packet, size_t size)
{
    IKE_CHILD *c = &s->child[s->out];
    uint8_t m[IKE_MTU + 128], plain[IKE_MTU + 32], mac[IKE_MAX_KEY], *p;
    size_t block, inner, n;

    if (s->state != IKE_UP || !c->used || size > IKE_MTU || c->sequence == ~0u)
        return;
    block = c->suite.encr == ENCR_GCM ? 4 : 16;
    inner = (size + 2 + block - 1) / block * block;
    memcpy(plain, packet, size);
    for (n = size; n < inner - 2; n++)
        plain[n] = (uint8_t)(n - size + 1);
    plain[inner - 2] = (uint8_t)(inner - 2 - size);
    plain[inner - 1] = 4;
    memcpy(m, &c->spi_out, 4);
    put32(m + 4, ++c->sequence);
    if (c->suite.encr == ENCR_GCM)
    {
        uint8_t nonce[12] = { 0 };

        memcpy(nonce, c->key_out + c->suite.key, 4);
        put32(nonce + 8, c->sequence);
        memcpy(m + 8, nonce + 4, 8);
        p = m + 16;
        ike_seal(c->key_out, c->suite.key, nonce, m, 8, plain, p, inner, p + inner);
    }
    else
    {
        ms_random(m + 8, 16);
        p = m + 24;
        ike_cbc(1, c->key_out, c->suite.key, m + 8, plain, p, inner);
        ike_hmac(c->suite.integ, mac, c->auth_out, c->suite.integ_key, m, p + inner - m);
        memcpy(p + inner, mac, c->suite.icv);
    }
    s->sent = s->now(s->arg);
    s->send(s->arg, 4500, m, p + inner + c->suite.icv - m);
}

/* FROM OUTSIDE ***************************************************************/

void ike_begin(IKE *s)
{
    s->state = IKE_HELLO;
    s->error = s->cert_error = 0;
    s->old_sa = -1;
    s->group = groups[0];
    ms_random(s->sa[0].spi_i, 8);
    s->sa[0].spi_i[0] |= 1;
    ms_random(s->ni, sizeof(s->ni));
    if (!s->ike_life)
        s->ike_life = IKE_LIFE;
    if (!s->child_life)
        s->child_life = CHILD_LIFE;
    s->heard = s->now(s->arg);
    say_hello(s);
}

void ike_input(IKE *s, int port, void *data, size_t size)
{
    const uint8_t *m = data;

    if (s->state == IKE_DOWN)
        return;
    if (port == 4500)
    {
        if (size < 4)
            return;
        if (get32(m))
        {
            esp_in(s, m, size < sizeof(s->big) ? size : 0);
            return;
        }
        m += 4;
        size -= 4;
    }
    if (size < HEADER || size > sizeof(s->big) || m[17] >> 4 != 2 || get32(m + 24) != size)
        return;
    if (m[18] == X_HELLO)
        hello_in(s, m, size);
    else
        message_in(s, m, size);
}

void ike_tick(IKE *s)
{
    uint64_t now = s->now(s->arg);
    CHAIN c;

    if (s->state == IKE_DOWN)
        return;
    if (s->asking)
    {
        uint32_t wait = s->tries < 3 ? 1000u << s->tries : LONGEST_WAIT;

        if (now - s->asked >= wait)
        {
            if (++s->tries >= MAX_TRIES)
            {
                down(s, s->state == IKE_UP ? IKE_LOST : IKE_NO_ANSWER);
                return;
            }
            s->asked = now;
            transmit(s, s->asking == ASK_HELLO ? 500 : 4500, s->ask, s->ask_size);
        }
    }
    else if (s->state == IKE_UP)
    {
        IKE_CHILD *child = &s->child[s->out];

        clear(&c);
        if (s->old_sa >= 0)
        {
            payload(&c, P_DELETE, "\1\0\0\0", 4);
            ask(s, ASK_BYE_SA, s->old_sa, X_INFO, &c);
        }
        else if (s->old_child)
        {
            uint8_t bye[8] = { 3, 4, 0, 1 };

            memcpy(bye + 4, &s->old_child, 4);
            payload(&c, P_DELETE, bye, 8);
            ask(s, ASK_BYE_CHILD, s->cur, X_INFO, &c);
        }
        else if (now >= s->again && now - s->sa[s->cur].born >= s->ike_life && !s->sa[!s->cur].used)
            renew_sa(s);
        else if (now >= s->again && (now - child->born >= s->child_life || child->sequence >= 0xE0000000))
            renew_child(s);
        else if (now - s->heard >= QUIET_TIME)
            ask(s, ASK_INFO, s->cur, X_INFO, &c);       /* still there? */
    }
    if (s->state == IKE_UP && now - s->sent >= KEEP_OPEN)
    {
        s->sent = now;
        s->send(s->arg, 4500, "\xFF", 1);
    }
}

void ike_end(IKE *s)
{
    int ours = s->state == IKE_UP || (s->state == IKE_LOGIN && s->sa[0].used);
    CHAIN c;

    /* Once, without waiting for an answer: the server would notice on its own after a while */
    if (ours && !s->asking)
    {
        clear(&c);
        payload(&c, P_DELETE, "\1\0\0\0", 4);
        ask(s, ASK_BYE_SA, s->cur, X_INFO, &c);
    }
    forget_dh(s);
    down(s, IKE_OK);
    ms_wipe(s->sa, sizeof(s->sa));
    ms_wipe(s->child, sizeof(s->child));
    ms_wipe(s->password_hash, sizeof(s->password_hash));
    ms_wipe(&s->chap, sizeof(s->chap));
}
