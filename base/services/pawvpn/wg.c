/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The WireGuard protocol, written from its paper (https://www.wireguard.com/papers/wireguard.pdf)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * "WireGuard" is a registered trademark of Jason A. Donenfeld.
 */

#include "wg.h"
#include <string.h>

#define SECONDS(x)              ((uint64_t)(x) * 1000)
#define REKEY_AFTER_TIME        SECONDS(120)
#define REJECT_AFTER_TIME       SECONDS(180)
#define REKEY_ATTEMPT_TIME      SECONDS(90)
#define REKEY_TIMEOUT           SECONDS(5)
#define KEEPALIVE_TIMEOUT       SECONDS(10)
#define COOKIE_TIME             SECONDS(120)
#define REKEY_AFTER_MESSAGES    ((uint64_t)1 << 60)
#define REJECT_AFTER_MESSAGES   (~(uint64_t)0 - ((uint64_t)1 << 13))
#define SEEN_BITS               2048

#define TYPE_INITIATION         1
#define TYPE_RESPONSE           2
#define TYPE_COOKIE             3
#define TYPE_DATA               4
#define INITIATION_SIZE         148
#define RESPONSE_SIZE           92
#define COOKIE_SIZE             64
#define DATA_HEADER             16

static const char Construction[] = "Noise_IKpsk2_25519_ChaChaPoly_BLAKE2s";
static const char Identifier[] = "WireGuard v1 zx2c4 Jason@zx2c4.com";
static const uint8_t Zeros[WG_KEY];

static uint32_t
get32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void
put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static uint64_t
get64(const uint8_t *p)
{
    return get32(p) | (uint64_t)get32(p + 4) << 32;
}

static void
put64(uint8_t *p, uint64_t v)
{
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

static void
nonce_of(uint8_t nonce[12], uint64_t counter)
{
    memset(nonce, 0, 4);
    put64(nonce + 4, counter);
}

static void
mix(uint8_t hash[WG_KEY], const void *data, size_t len)
{
    wg_hash2(hash, hash, WG_KEY, data, len);
}

/* The hash and the chaining key that every handshake starts with; key belongs to the side that answers */
static void
start_hash(uint8_t chain[WG_KEY], uint8_t hash[WG_KEY], const uint8_t key[WG_KEY])
{
    wg_hash2(chain, Construction, sizeof(Construction) - 1, NULL, 0);
    wg_hash2(hash, chain, WG_KEY, Identifier, sizeof(Identifier) - 1);
    mix(hash, key, WG_KEY);
}

/* A number for a session or handshake that isn't in use */
static uint32_t
new_number(WG_TUNNEL *t)
{
    uint32_t number, i;

again:
    wg_random(&number, sizeof(number));
    for (i = 0; i < t->peer_count; ++i)
    {
        WG_PEER *p = &t->peers[i];
        if (!number || (p->waiting && p->hs_local == number) || (p->now.valid && p->now.local == number) ||
            (p->before.valid && p->before.local == number) || (p->next.valid && p->next.local == number))
            goto again;
    }
    return number;
}

static void
transmit(WG_TUNNEL *t, WG_PEER *p, const uint8_t *data, size_t len)
{
    if (!p->has_endpoint)
        return;
    p->last_sent = t->now(t->user);
    p->bytes_out += len;
    t->send(t->user, p, data, len);
}

static void
add_macs(WG_TUNNEL *t, WG_PEER *p, uint8_t *message, size_t len)
{
    /* mac1 and mac2 are the last 32 bytes */
    wg_mac(message + len - 32, p->mac1_key, WG_KEY, message, len - 32);
    memcpy(p->last_mac1, message + len - 32, 16);
    if (p->cookie_time && t->now(t->user) - p->cookie_time < COOKIE_TIME)
        wg_mac(message + len - 16, p->cookie, 16, message, len - 16);
    else
        memset(message + len - 16, 0, 16);
}

static void
send_initiation(WG_TUNNEL *t, WG_PEER *p)
{
    static const uint8_t none[12];
    uint8_t m[INITIATION_SIZE] = { TYPE_INITIATION }, key[WG_KEY], dh[WG_KEY], stamp[12];
    uint64_t now = t->now(t->user), seconds;
    uint32_t nano;
    int i;

    if (!p->has_endpoint)
        return;
    if (!p->waiting)
        p->hs_first = now;
    p->hs_sent = now;
    p->waiting = 0;
    p->hs_local = new_number(t);
    put32(m + 4, p->hs_local);

    start_hash(p->hs_chain, p->hs_hash, p->key);
    wg_random(p->hs_secret, WG_KEY);
    wg_public_key(m + 8, p->hs_secret);
    wg_kdf(p->hs_chain, NULL, NULL, p->hs_chain, m + 8, WG_KEY);
    mix(p->hs_hash, m + 8, WG_KEY);

    if (!wg_x25519(dh, p->hs_secret, p->key))
        return;
    wg_kdf(p->hs_chain, key, NULL, p->hs_chain, dh, WG_KEY);
    wg_seal(m + 40, key, none, p->hs_hash, WG_KEY, t->publickey, WG_KEY);
    mix(p->hs_hash, m + 40, WG_KEY + WG_TAG);

    wg_kdf(p->hs_chain, key, NULL, p->hs_chain, p->static_static, WG_KEY);
    t->stamp(t->user, &seconds, &nano);
    seconds += 0x400000000000000AULL;
    for (i = 0; i < 8; ++i)
        stamp[i] = (uint8_t)(seconds >> (56 - 8 * i));
    /* Not the exact time: that would tell others things about this PC */
    nano &= ~0xFFFFFFu;
    for (i = 0; i < 4; ++i)
        stamp[8 + i] = (uint8_t)(nano >> (24 - 8 * i));
    wg_seal(m + 88, key, none, p->hs_hash, WG_KEY, stamp, sizeof(stamp));
    mix(p->hs_hash, m + 88, sizeof(stamp) + WG_TAG);

    add_macs(t, p, m, sizeof(m));
    p->waiting = 1;
    transmit(t, p, m, sizeof(m));
    wg_wipe(key, sizeof(key));
    wg_wipe(dh, sizeof(dh));
}

/* Ask for new keys, but not more often than allowed */
static void
want_handshake(WG_TUNNEL *t, WG_PEER *p)
{
    if (!p->waiting && (!p->hs_sent || t->now(t->user) - p->hs_sent >= REKEY_TIMEOUT))
        send_initiation(t, p);
}

static void
forget_session(WG_SESSION *s)
{
    wg_wipe(s, sizeof(*s));
}

static int
send_data(WG_TUNNEL *t, WG_PEER *p, const uint8_t *packet, size_t len)
{
    uint8_t m[DATA_HEADER + WG_MAX_PACKET + 16 + WG_TAG], nonce[12];
    size_t padded = (len + 15) & ~(size_t)15;
    WG_SESSION *s = &p->now;
    uint64_t now = t->now(t->user);

    if (!s->valid || now - s->birth >= REJECT_AFTER_TIME || s->sent >= REJECT_AFTER_MESSAGES)
        return 0;

    memset(m, 0, 4);
    m[0] = TYPE_DATA;
    put32(m + 4, s->remote);
    put64(m + 8, s->sent);
    nonce_of(nonce, s->sent++);
    if (len)
    {
        memcpy(m + DATA_HEADER, packet, len);
        memset(m + DATA_HEADER + len, 0, padded - len);
    }
    wg_seal(m + DATA_HEADER, s->send, nonce, NULL, 0, m + DATA_HEADER, padded);
    transmit(t, p, m, DATA_HEADER + padded + WG_TAG);

    p->owes_answer = 0;
    if (len)
    {
        if (!p->unanswered)
            p->last_sent_data = now;
        p->unanswered = 1;
    }
    /* The side that asked for these keys also replaces them */
    if (s->sent >= REKEY_AFTER_MESSAGES || (s->initiator && now - s->birth >= REKEY_AFTER_TIME))
        want_handshake(t, p);
    return 1;
}

static void
send_queued(WG_TUNNEL *t, WG_PEER *p)
{
    int i, count = p->queued_count;

    p->queued_count = 0;
    if (!count)
        send_data(t, p, NULL, 0);   /* tells the other side that the keys work */
    for (i = 0; i < count; ++i)
        send_data(t, p, p->queued[i], p->queued_len[i]);
}

int
wg_output(WG_TUNNEL *t, const uint8_t *packet, size_t len)
{
    WG_PEER *p, *best = NULL;
    uint32_t to, i, j, mask, bestmask = 0;

    if (len < 20 || len > WG_MAX_PACKET || (packet[0] >> 4) != 4)
        return 0;
    memcpy(&to, packet + 16, 4);
    for (i = 0; i < t->peer_count; ++i)
    {
        p = &t->peers[i];
        for (j = 0; j < p->allowed_count; ++j)
        {
            if ((to & p->allowed[j].mask) != p->allowed[j].address)
                continue;
            /* As a number of this PC longer masks are bigger */
            mask = (uint32_t)((uint8_t *)&p->allowed[j].mask)[0] << 24 | (uint32_t)((uint8_t *)&p->allowed[j].mask)[1] << 16 |
                   (uint32_t)((uint8_t *)&p->allowed[j].mask)[2] << 8 | ((uint8_t *)&p->allowed[j].mask)[3];
            if (!best || mask > bestmask)
            {
                best = p;
                bestmask = mask;
            }
        }
    }
    if (!best)
        return 0;
    if (send_data(t, best, packet, len))
        return 1;

    if (best->queued_count == 8)
    {
        /* The newest are worth more */
        memmove(best->queued[0], best->queued[1], 7 * WG_MAX_PACKET);
        memmove(best->queued_len, best->queued_len + 1, 7 * sizeof(best->queued_len[0]));
        best->queued_count = 7;
    }
    memcpy(best->queued[best->queued_count], packet, len);
    best->queued_len[best->queued_count++] = (uint16_t)len;
    want_handshake(t, best);
    return 1;
}

static void
remember_endpoint(WG_PEER *p, const void *from, size_t fromlen)
{
    if (fromlen > sizeof(p->endpoint))
        return;
    memset(p->endpoint, 0, sizeof(p->endpoint));
    memcpy(p->endpoint, from, fromlen);
    p->has_endpoint = 1;
}

static void
make_session(WG_TUNNEL *t, WG_SESSION *s, const uint8_t chain[WG_KEY], int initiator, uint32_t local, uint32_t remote)
{
    memset(s, 0, sizeof(*s));
    if (initiator)
        wg_kdf(s->send, s->receive, NULL, chain, NULL, 0);
    else
        wg_kdf(s->receive, s->send, NULL, chain, NULL, 0);
    s->valid = 1;
    s->initiator = initiator;
    s->local = local;
    s->remote = remote;
    s->birth = t->now(t->user);
}

/* Somebody wants new keys from us */
static void
got_initiation(WG_TUNNEL *t, const uint8_t *m, const void *from, size_t fromlen)
{
    static const uint8_t none[12];
    uint8_t chain[WG_KEY], hash[WG_KEY], key[WG_KEY], dh[WG_KEY], who[WG_KEY], stamp[12], tau[WG_KEY], secret[WG_KEY];
    uint8_t r[RESPONSE_SIZE] = { TYPE_RESPONSE };
    WG_PEER *p = NULL;
    uint32_t i;

    start_hash(chain, hash, t->publickey);
    wg_kdf(chain, NULL, NULL, chain, m + 8, WG_KEY);
    mix(hash, m + 8, WG_KEY);
    if (!wg_x25519(dh, t->secret, m + 8))
        return;
    wg_kdf(chain, key, NULL, chain, dh, WG_KEY);
    if (!wg_open(who, key, none, hash, WG_KEY, m + 40, WG_KEY + WG_TAG))
        return;
    mix(hash, m + 40, WG_KEY + WG_TAG);
    for (i = 0; i < t->peer_count; ++i)
        if (wg_equal(t->peers[i].key, who, WG_KEY))
            p = &t->peers[i];
    if (!p)
        return;
    wg_kdf(chain, key, NULL, chain, p->static_static, WG_KEY);
    if (!wg_open(stamp, key, none, hash, WG_KEY, m + 88, sizeof(stamp) + WG_TAG))
        return;
    mix(hash, m + 88, sizeof(stamp) + WG_TAG);

    /* An old one played again, or too many */
    if (memcmp(stamp, p->newest_stamp, sizeof(stamp)) <= 0 ||
        (p->newest_stamp_time && t->now(t->user) - p->newest_stamp_time < 50))
        return;
    memcpy(p->newest_stamp, stamp, sizeof(stamp));
    p->newest_stamp_time = t->now(t->user);
    remember_endpoint(p, from, fromlen);

    /* The answer */
    put32(r + 4, new_number(t));
    memcpy(r + 8, m + 4, 4);
    wg_random(secret, WG_KEY);
    wg_public_key(r + 12, secret);
    wg_kdf(chain, NULL, NULL, chain, r + 12, WG_KEY);
    mix(hash, r + 12, WG_KEY);
    if (!wg_x25519(dh, secret, m + 8))
        return;
    wg_kdf(chain, NULL, NULL, chain, dh, WG_KEY);
    if (!wg_x25519(dh, secret, p->key))
        return;
    wg_kdf(chain, NULL, NULL, chain, dh, WG_KEY);
    wg_kdf(chain, tau, key, chain, p->shared, WG_KEY);
    mix(hash, tau, WG_KEY);
    wg_seal(r + 44, key, none, hash, WG_KEY, NULL, 0);
    add_macs(t, p, r, sizeof(r));

    /* Used only once the other side has shown that it has the same keys */
    make_session(t, &p->next, chain, 0, get32(r + 4), get32(m + 4));
    transmit(t, p, r, sizeof(r));
    wg_wipe(secret, sizeof(secret));
    wg_wipe(chain, sizeof(chain));
    wg_wipe(key, sizeof(key));
    wg_wipe(dh, sizeof(dh));
}

static void
got_response(WG_TUNNEL *t, const uint8_t *m, const void *from, size_t fromlen)
{
    static const uint8_t none[12];
    uint8_t chain[WG_KEY], hash[WG_KEY], key[WG_KEY], dh[WG_KEY], tau[WG_KEY], empty[1];
    WG_PEER *p = NULL;
    uint32_t i;

    for (i = 0; i < t->peer_count; ++i)
        if (t->peers[i].waiting && t->peers[i].hs_local == get32(m + 8))
            p = &t->peers[i];
    if (!p)
        return;

    memcpy(chain, p->hs_chain, WG_KEY);
    memcpy(hash, p->hs_hash, WG_KEY);
    wg_kdf(chain, NULL, NULL, chain, m + 12, WG_KEY);
    mix(hash, m + 12, WG_KEY);
    if (!wg_x25519(dh, p->hs_secret, m + 12))
        return;
    wg_kdf(chain, NULL, NULL, chain, dh, WG_KEY);
    if (!wg_x25519(dh, t->secret, m + 12))
        return;
    wg_kdf(chain, NULL, NULL, chain, dh, WG_KEY);
    wg_kdf(chain, tau, key, chain, p->shared, WG_KEY);
    mix(hash, tau, WG_KEY);
    if (!wg_open(empty, key, none, hash, WG_KEY, m + 44, WG_TAG))
        return;

    remember_endpoint(p, from, fromlen);
    p->waiting = 0;
    wg_wipe(p->hs_secret, WG_KEY);
    wg_wipe(p->hs_chain, WG_KEY);
    p->before = p->now;
    forget_session(&p->next);
    make_session(t, &p->now, chain, 1, p->hs_local, get32(m + 4));
    p->handshake_time = p->now.birth;
    p->last_received = p->now.birth;
    p->unanswered = 0;
    send_queued(t, p);
    wg_wipe(chain, sizeof(chain));
    wg_wipe(key, sizeof(key));
    wg_wipe(dh, sizeof(dh));
}

static void
got_cookie(WG_TUNNEL *t, const uint8_t *m)
{
    uint8_t cookie[16];
    uint32_t i;

    for (i = 0; i < t->peer_count; ++i)
    {
        WG_PEER *p = &t->peers[i];
        if (((p->waiting && p->hs_local == get32(m + 4)) || (p->next.valid && p->next.local == get32(m + 4))) &&
            wg_xopen(cookie, p->cookie_key, m + 8, p->last_mac1, 16, m + 32, 16 + WG_TAG))
        {
            memcpy(p->cookie, cookie, 16);
            p->cookie_time = t->now(t->user);
        }
    }
}

/* FALSE: this counter came before, or it's too old to tell */
static int
fresh(WG_SESSION *s, uint64_t counter)
{
    uint64_t word, i;

    if (counter >= REJECT_AFTER_MESSAGES)
        return 0;
    if (!s->used)
    {
        s->used = 1;
        s->seen_top = counter;
        memset(s->seen, 0, sizeof(s->seen));
    }
    else if (counter > s->seen_top)
    {
        /* Clear the words that the window moves over */
        for (i = s->seen_top / 64 + 1; i <= counter / 64 && i <= s->seen_top / 64 + SEEN_BITS / 64; ++i)
            s->seen[i % (SEEN_BITS / 64)] = 0;
        s->seen_top = counter;
    }
    else if (s->seen_top / 64 - counter / 64 >= SEEN_BITS / 64)
        return 0;

    word = (uint64_t)1 << (counter % 64);
    if (s->seen[counter / 64 % (SEEN_BITS / 64)] & word)
        return 0;
    s->seen[counter / 64 % (SEEN_BITS / 64)] |= word;
    return 1;
}

static void
got_data(WG_TUNNEL *t, const uint8_t *m, size_t len, const void *from, size_t fromlen)
{
    uint8_t plain[WG_MAX_PACKET + 16], nonce[12];
    uint64_t now = t->now(t->user), counter = get64(m + 8);
    uint32_t number = get32(m + 4), i, source;
    size_t size = len - DATA_HEADER - WG_TAG, total;
    WG_SESSION *s = NULL;
    WG_PEER *p = NULL;

    if (size > sizeof(plain))
        return;
    for (i = 0; i < t->peer_count && !s; ++i)
    {
        p = &t->peers[i];
        if (p->now.valid && p->now.local == number)
            s = &p->now;
        else if (p->before.valid && p->before.local == number)
            s = &p->before;
        else if (p->next.valid && p->next.local == number)
            s = &p->next;
    }
    if (!s || now - s->birth >= REJECT_AFTER_TIME)
        return;
    nonce_of(nonce, counter);
    if (!wg_open(plain, s->receive, nonce, NULL, 0, m + DATA_HEADER, size + WG_TAG) || !fresh(s, counter))
        return;

    remember_endpoint(p, from, fromlen);
    p->bytes_in += len;
    p->last_received = now;
    p->unanswered = 0;
    if (s == &p->next)
    {
        /* Now we know that the other side has these keys */
        p->before = p->now;
        p->now = p->next;
        forget_session(&p->next);
        p->handshake_time = p->now.birth;
        p->waiting = 0;
        s = &p->now;
        if (p->queued_count)
            send_queued(t, p);
    }
    /* New keys in time, before a side that only listens runs out of them */
    if (s == &p->now && s->initiator && now - s->birth >= REJECT_AFTER_TIME - KEEPALIVE_TIMEOUT - REKEY_TIMEOUT)
        want_handshake(t, p);

    if (!size)
        return;     /* only a sign of life */
    if (!p->owes_answer)
        p->last_received_data = now;
    p->owes_answer = 1;

    if (size < 20 || (plain[0] >> 4) != 4)
        return;
    total = (size_t)plain[2] << 8 | plain[3];
    if (total < 20 || total > size)
        return;
    /* Only addresses that this peer may speak for */
    memcpy(&source, plain + 12, 4);
    for (i = 0; i < p->allowed_count; ++i)
    {
        if ((source & p->allowed[i].mask) == p->allowed[i].address)
        {
            t->deliver(t->user, plain, total);
            break;
        }
    }
}

void
wg_input(WG_TUNNEL *t, const uint8_t *data, size_t len, const void *from, size_t fromlen)
{
    uint8_t mac[16];

    if (len < 4 || data[1] || data[2] || data[3])
        return;
    switch (data[0])
    {
        case TYPE_INITIATION:
        case TYPE_RESPONSE:
            if (len != (data[0] == TYPE_INITIATION ? INITIATION_SIZE : RESPONSE_SIZE))
                return;
            wg_mac(mac, t->mac1_key, WG_KEY, data, len - 32);
            if (!wg_equal(mac, data + len - 32, 16))
                return;
            if (data[0] == TYPE_INITIATION)
                got_initiation(t, data, from, fromlen);
            else
                got_response(t, data, from, fromlen);
            break;
        case TYPE_COOKIE:
            if (len == COOKIE_SIZE)
                got_cookie(t, data);
            break;
        case TYPE_DATA:
            if (len >= DATA_HEADER + WG_TAG)
                got_data(t, data, len, from, fromlen);
            break;
    }
}

void
wg_tick(WG_TUNNEL *t)
{
    uint64_t now = t->now(t->user);
    uint32_t i;

    for (i = 0; i < t->peer_count; ++i)
    {
        WG_PEER *p = &t->peers[i];

        if (p->waiting && now - p->hs_sent >= REKEY_TIMEOUT)
        {
            /* Not forever, only as long as somebody has something to say. A connection that is meant to
             * stay up starts over with the next packet or keepalive */
            if (now - p->hs_first < REKEY_ATTEMPT_TIME)
                send_initiation(t, p);
            else
            {
                p->waiting = 0;
                p->queued_count = 0;
            }
        }

        if (p->now.valid && now - p->now.birth >= REJECT_AFTER_TIME)
            forget_session(&p->now);
        if (p->before.valid && now - p->before.birth >= REJECT_AFTER_TIME)
            forget_session(&p->before);
        if (p->next.valid && now - p->next.birth >= REJECT_AFTER_TIME)
            forget_session(&p->next);

        /* We owe an answer: an empty packet shows that we're still here */
        if (p->owes_answer && now - p->last_received_data >= KEEPALIVE_TIMEOUT)
        {
            p->owes_answer = 0;
            send_data(t, p, NULL, 0);
        }
        /* They owe us one: maybe they started again and lost the keys */
        if (p->unanswered && now - p->last_sent_data >= KEEPALIVE_TIMEOUT + REKEY_TIMEOUT)
        {
            p->unanswered = 0;
            want_handshake(t, p);
        }
        if (p->keepalive && now - p->last_sent >= SECONDS(p->keepalive) && !send_data(t, p, NULL, 0))
            want_handshake(t, p);
    }
}

void
wg_knock(WG_TUNNEL *t)
{
    uint32_t i;

    for (i = 0; i < t->peer_count; ++i)
        want_handshake(t, &t->peers[i]);
}

int
wg_begin(WG_TUNNEL *t)
{
    uint32_t i;

    wg_public_key(t->publickey, t->secret);
    wg_hash2(t->mac1_key, "mac1----", 8, t->publickey, WG_KEY);
    for (i = 0; i < t->peer_count; ++i)
    {
        WG_PEER *p = &t->peers[i];
        if (!wg_x25519(p->static_static, t->secret, p->key) || wg_equal(p->static_static, Zeros, WG_KEY))
            return 0;
        wg_hash2(p->mac1_key, "mac1----", 8, p->key, WG_KEY);
        wg_hash2(p->cookie_key, "cookie--", 8, p->key, WG_KEY);
        p->last_sent = t->now(t->user);
    }
    return 1;
}

void
wg_end(WG_TUNNEL *t)
{
    wg_wipe(t, sizeof(*t));
}
