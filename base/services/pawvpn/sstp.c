/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SSTP and the PPP inside it
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <stdio.h>
#include <string.h>
#include "sstp.h"

/* SSTP's messages */
#define CALL_REQUEST        1
#define CALL_ACK            2
#define CALL_NAK            3
#define CALL_CONNECTED      4
#define CALL_ABORT          5
#define CALL_DISCONNECT     6
#define CALL_DISCONNECT_ACK 7
#define ECHO_REQUEST        8
#define ECHO_RESPONSE       9

/* PPP's protocols */
#define PPP_IP      0x0021
#define PPP_IPCP    0x8021
#define PPP_LCP     0xC021
#define PPP_CHAP    0xC223

/* What LCP and IPCP say */
#define CONF_REQ    1
#define CONF_ACK    2
#define CONF_NAK    3
#define CONF_REJ    4
#define TERM_REQ    5
#define TERM_ACK    6
#define PROT_REJ    8
#define LCP_ECHO    9
#define LCP_REPLY   10

#define RETRY_TIME  3000
#define MAX_TRIES   10
#define QUIET_TIME  30000       /* then we ask if the server is still there */
#define DEAD_TIME   90000

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static unsigned get16(const uint8_t *p) { return p[0] << 8 | p[1]; }

static void down(SST *s, int error)
{
    if (s->state == SST_DOWN)
        return;
    s->state = SST_DOWN;
    s->error = error;
}

/* MS-CHAP-V2 *****************************************************************/

void sst_password_hash(uint8_t out[16], const uint8_t *utf16le, size_t size)
{
    sst_md4(out, utf16le, size);
}

/* 7 bytes are spread over 8, the lowest bit of each isn't used */
static void des7(uint8_t out[8], const uint8_t key[7], const uint8_t in[8])
{
    uint8_t k[8];
    int i;

    k[0] = key[0];
    for (i = 1; i < 7; i++)
        k[i] = (uint8_t)(key[i - 1] << (8 - i) | key[i] >> i);
    k[7] = (uint8_t)(key[6] << 1);
    sst_des(out, k, in);
    sst_wipe(k, sizeof(k));
}

static const char *without_domain(const char *user)
{
    const char *p = strrchr(user, '\\');
    return p ? p + 1 : user;
}

/* The answer to the challenge, what the server has to answer in return, and the keys of both */
static void chap_answer(SST *s, uint8_t reply[24], const uint8_t mine[16], const uint8_t theirs[16])
{
    static const char magic1[] = "Magic server to client signing constant";
    static const char magic2[] = "Pad to make it do more than one iteration";
    static const char key1[] = "This is the MPPE Master Key";
    static const char key2[] = "On the client side, this is the send key; on the server side, it is the receive key.";
    static const char key3[] = "On the client side, this is the receive key; on the server side, it is the send key.";
    uint8_t buf[640], digest[20], challenge[20], hashhash[16], master[20], padded[21] = { 0 };
    const char *user = without_domain(s->user);
    size_t n = strlen(user);
    int i;

    memcpy(buf, mine, 16);
    memcpy(buf + 16, theirs, 16);
    memcpy(buf + 32, user, n);
    sst_sha1(challenge, buf, 32 + n);
    memcpy(padded, s->password_hash, 16);
    for (i = 0; i < 3; i++)
        des7(reply + 8 * i, padded + 7 * i, challenge);

    sst_md4(hashhash, s->password_hash, 16);
    memcpy(buf, hashhash, 16);
    memcpy(buf + 16, reply, 24);
    memcpy(buf + 40, magic1, 39);
    sst_sha1(digest, buf, 79);
    memcpy(buf, digest, 20);
    memcpy(buf + 20, challenge, 8);
    memcpy(buf + 28, magic2, 41);
    sst_sha1(s->expect, buf, 69);

    memcpy(buf, hashhash, 16);
    memcpy(buf + 16, reply, 24);
    memcpy(buf + 40, key1, 27);
    sst_sha1(master, buf, 67);
    for (i = 0; i < 2; i++)     /* first the one for sending, then the one for receiving */
    {
        memcpy(buf, master, 16);
        memset(buf + 16, 0, 40);
        memcpy(buf + 56, i ? key3 : key2, 84);
        memset(buf + 140, 0xF2, 40);
        sst_sha1(digest, buf, 180);
        memcpy(s->keys + 16 * i, digest, 16);
    }
    sst_wipe(buf, sizeof(buf));
    sst_wipe(padded, sizeof(padded));
    sst_wipe(hashhash, sizeof(hashhash));
    sst_wipe(master, sizeof(master));
    sst_wipe(digest, sizeof(digest));
}

/* SENDING ********************************************************************/

static void control(SST *s, unsigned type, unsigned attribute, const void *value, size_t size)
{
    uint8_t m[256] = { 0x10, 0x01 };
    size_t n = 8;

    put16(m + 4, type);
    if (attribute)
    {
        put16(m + 6, 1);
        m[9] = (uint8_t)attribute;
        put16(m + 10, (unsigned)size + 4);
        memcpy(m + 12, value, size);
        n = 12 + size;
    }
    put16(m + 2, (unsigned)n);
    s->send(s->arg, m, n);
}

static void ppp(SST *s, unsigned protocol, const void *data, size_t size)
{
    uint8_t m[SST_MAX_FRAME];

    if (size > sizeof(m) - 8)
        return;
    m[0] = 0x10;
    m[1] = 0;
    put16(m + 2, (unsigned)size + 8);
    m[4] = 0xFF;
    m[5] = 0x03;
    put16(m + 6, protocol);
    memcpy(m + 8, data, size);
    s->send(s->arg, m, size + 8);
}

static void ppp_code(SST *s, unsigned protocol, unsigned code, unsigned id, const void *data, size_t size)
{
    uint8_t m[SST_MAX_FRAME];

    if (size > sizeof(m) - 16)
        return;
    m[0] = (uint8_t)code;
    m[1] = (uint8_t)id;
    put16(m + 2, (unsigned)size + 4);
    memcpy(m + 4, data, size);
    ppp(s, protocol, m, size + 4);
}

static void ask_lcp(SST *s)
{
    uint8_t o[10];
    size_t n = 0;

    if (!s->no_mru)
    {
        o[n] = 1;
        o[n + 1] = 4;
        put16(o + n + 2, s->mru);
        n += 4;
    }
    if (!s->no_magic)
    {
        o[n] = 5;
        o[n + 1] = 6;
        memcpy(o + n + 2, &s->magic, 4);
        n += 6;
    }
    s->asked = s->now(s->arg);
    ppp_code(s, PPP_LCP, CONF_REQ, ++s->next_id, o, n);
}

static void ask_ip(SST *s)
{
    uint8_t o[18];
    size_t n = 6;
    int i;

    o[0] = 3;
    o[1] = 6;
    memcpy(o + 2, &s->address, 4);
    for (i = 0; i < 2; i++)
    {
        if (s->no_dns & (1 << i))
            continue;
        o[n] = i ? 131 : 129;
        o[n + 1] = 6;
        memcpy(o + n + 2, &s->dns[i], 4);
        n += 6;
    }
    s->asked = s->now(s->arg);
    ppp_code(s, PPP_IPCP, CONF_REQ, ++s->next_id, o, n);
}

/* Proves to the server that the one in the tunnel is the one who made the TLS connection */
static void send_binding(SST *s)
{
    static const char seed[] = "SSTP inner method derived CMK";
    uint8_t m[112] = { 0x10, 0x01, 0, 112, 0, CALL_CONNECTED, 0, 1, 0, 3, 0, 104 }, key[32], buf[32];

    if (s->sent_binding)
        return;
    s->sent_binding = 1;
    m[15] = 2;                  /* SHA-256 */
    memcpy(m + 16, s->nonce, 32);
    memcpy(m + 48, s->cert_hash, 32);
    memcpy(buf, seed, 29);
    buf[29] = 32;
    buf[30] = 0;
    buf[31] = 1;
    sst_hmac256(key, s->keys, 32, buf, 32);
    sst_hmac256(buf, key, 32, m, sizeof(m));
    memcpy(m + 80, buf, 32);
    s->send(s->arg, m, sizeof(m));
    sst_wipe(key, sizeof(key));
}

/* PPP ************************************************************************/

static void maybe_up(SST *s)
{
    if (s->state == SST_ADDRESS && s->ip_mine && s->ip_theirs)
        s->state = s->address ? SST_UP : SST_ADDRESS;
}

/* Reads what the other side wants. What isn't known goes back as a rejection, what is wrong with a proposal */
static void answer_request(SST *s, unsigned protocol, const uint8_t *m, size_t size)
{
    uint8_t rej[SST_MAX_FRAME], nak[64];
    size_t nrej = 0, nnak = 0, i, len;
    int ip = protocol == PPP_IPCP, login = 0;

    for (i = 4; i + 2 <= size; i += len)
    {
        const uint8_t *o = m + i;
        int fine = 0;

        len = o[1];
        if (len < 2 || i + len > size)
            return;
        if (ip)
        {
            if (o[0] == 3 && len == 6)
            {
                memcpy(&s->server_address, o + 2, 4);
                fine = 1;
            }
        }
        else if (o[0] == 1 && len == 4)
            fine = 1;               /* what it can receive; we never send more than SST_MTU */
        else if (o[0] == 2 && len == 6)
            fine = 1;               /* which characters to escape, only for real lines */
        else if (o[0] == 5 && len == 6)
            fine = 1;
        else if (o[0] == 3 && len >= 4)
        {
            fine = 1;
            login = len == 5 && get16(o + 2) == PPP_CHAP && o[4] == 0x81;
            if (!login && nnak + 5 <= sizeof(nak))
            {
                static const uint8_t want[5] = { 3, 5, PPP_CHAP >> 8, PPP_CHAP & 0xFF, 0x81 };
                memcpy(nak + nnak, want, 5);
                nnak += 5;
            }
        }
        if (!fine && nrej + len <= sizeof(rej))
        {
            memcpy(rej + nrej, o, len);
            nrej += len;
        }
    }
    if (nrej)
        ppp_code(s, protocol, CONF_REJ, m[1], rej, nrej);
    else if (nnak)
    {
        if (++s->tries > MAX_TRIES)
            down(s, SST_NO_LOGIN);
        else
            ppp_code(s, protocol, CONF_NAK, m[1], nak, nnak);
    }
    else
    {
        ppp_code(s, protocol, CONF_ACK, m[1], m + 4, size - 4);
        if (ip)
            s->ip_theirs = 1;
        else
            s->lcp_theirs = 1;
    }
}

static void lcp(SST *s, const uint8_t *m, size_t size)
{
    size_t i;

    switch (m[0])
    {
        case CONF_REQ:
            answer_request(s, PPP_LCP, m, size);
            break;
        case CONF_ACK:
            if (m[1] == s->next_id)
                s->lcp_mine = 1;
            break;
        case CONF_NAK:
        case CONF_REJ:
            if (m[1] != s->next_id)
                break;
            for (i = 4; i + 2 <= size && m[i + 1] >= 2; i += m[i + 1])
            {
                if (m[i] == 1 && m[0] == CONF_REJ)
                    s->no_mru = 1;
                else if (m[i] == 1 && m[i + 1] == 4 && i + 4 <= size && get16(m + i + 2) >= 576 &&
                         get16(m + i + 2) <= SST_MAX_FRAME - 16)
                    s->mru = (uint16_t)get16(m + i + 2);
                else if (m[i] == 5 && m[0] == CONF_REJ)
                {
                    s->no_magic = 1;
                    s->magic = 0;
                }
                else if (m[i] == 5)
                    sst_random(&s->magic, 4);
            }
            if (++s->tries > MAX_TRIES)
                down(s, SST_NONSENSE);
            else
                ask_lcp(s);
            break;
        case TERM_REQ:
            ppp_code(s, PPP_LCP, TERM_ACK, m[1], "", 0);
            down(s, SST_ENDED);
            break;
        case PROT_REJ:
            if (size >= 6 && get16(m + 4) == PPP_IPCP)
                down(s, SST_NO_ADDRESS);
            break;
        case LCP_ECHO:
        {
            uint8_t r[SST_MAX_FRAME];

            if (size < 8 || size > sizeof(r))
                break;
            memcpy(r, m + 4, size - 4);
            memcpy(r, &s->magic, 4);
            ppp_code(s, PPP_LCP, LCP_REPLY, m[1], r, size - 4);
            break;
        }
    }
    if (s->state == SST_PPP && s->lcp_mine && s->lcp_theirs)
    {
        s->state = SST_LOGIN;
        s->tries = 0;
        s->asked = s->now(s->arg);
    }
}

static int same(const uint8_t *a, const uint8_t *b, size_t n)
{
    uint8_t d = 0;

    while (n--)
        d |= *a++ ^ *b++;
    return !d;
}

static void chap(SST *s, const uint8_t *m, size_t size)
{
    uint8_t r[53 + sizeof(s->user)];
    size_t i, n;
    int error = 0;

    if (m[0] == 1 && size >= 21 && m[4] == 16)
    {
        memset(r, 0, 54);
        r[0] = 49;
        sst_random(r + 1, 16);
        chap_answer(s, r + 25, r + 1, m + 5);
        n = strlen(s->user);
        memcpy(r + 50, s->user, n);
        ppp_code(s, PPP_CHAP, 2, m[1], r, 50 + n);
        s->asked = s->now(s->arg);
    }
    else if (m[0] == 3)
    {
        /* S=, then 40 digits. The real server knows the password and can say this, a false one can't */
        uint8_t got[20] = { 0 };

        if (size < 46 || m[4] != 'S' || m[5] != '=')
        {
            down(s, SST_FALSE_SERVER);
            return;
        }
        for (i = 0; i < 40; i++)
        {
            uint8_t c = m[6 + i], v;

            v = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : 0;
            got[i / 2] = (uint8_t)(got[i / 2] << 4 | v);
        }
        if (!same(got, s->expect, 20))
        {
            down(s, SST_FALSE_SERVER);
            return;
        }
        send_binding(s);
        if (s->state == SST_LOGIN || s->state == SST_PPP)
        {
            s->state = SST_ADDRESS;
            s->tries = 0;
            ask_ip(s);
        }
    }
    else if (m[0] == 4)
    {
        /* E=691 R=1 C=... */
        for (i = 4; i + 2 < size; i++)
        {
            if (m[i] != 'E' || m[i + 1] != '=')
                continue;
            for (i += 2; i < size && m[i] >= '0' && m[i] <= '9' && error < 10000; i++)
                error = error * 10 + m[i] - '0';
            break;
        }
        down(s, error >= 600 && error < 900 ? error : 691);
    }
}

static void ipcp(SST *s, const uint8_t *m, size_t size)
{
    size_t i;

    switch (m[0])
    {
        case CONF_REQ:
            answer_request(s, PPP_IPCP, m, size);
            break;
        case CONF_ACK:
            if (m[1] == s->next_id)
                s->ip_mine = 1;
            break;
        case CONF_NAK:
        case CONF_REJ:
            if (m[1] != s->next_id)
                break;
            for (i = 4; i + 2 <= size && m[i + 1] >= 2 && i + m[i + 1] <= size; i += m[i + 1])
            {
                if (m[0] == CONF_REJ)
                {
                    if (m[i] == 129)
                        s->no_dns |= 1, s->dns[0] = 0;
                    else if (m[i] == 131)
                        s->no_dns |= 2, s->dns[1] = 0;
                    else if (m[i] == 3)
                    {
                        down(s, SST_NO_ADDRESS);
                        return;
                    }
                }
                else if (m[i + 1] == 6)
                {
                    if (m[i] == 3)
                        memcpy(&s->address, m + i + 2, 4);
                    else if (m[i] == 129)
                        memcpy(&s->dns[0], m + i + 2, 4);
                    else if (m[i] == 131)
                        memcpy(&s->dns[1], m + i + 2, 4);
                }
            }
            if (++s->tries > MAX_TRIES)
                down(s, SST_NO_ADDRESS);
            else
                ask_ip(s);
            break;
        case TERM_REQ:
            ppp_code(s, PPP_IPCP, TERM_ACK, m[1], "", 0);
            down(s, SST_ENDED);
            break;
    }
    maybe_up(s);
}

static void ppp_in(SST *s, const uint8_t *m, size_t size)
{
    unsigned protocol, len;

    if (size >= 2 && m[0] == 0xFF && m[1] == 0x03)
        m += 2, size -= 2;
    if (size < 1)
        return;
    if (m[0] & 1)
        protocol = *m++, size--;
    else if (size >= 2)
        protocol = get16(m), m += 2, size -= 2;
    else
        return;

    if (protocol == PPP_IP)
    {
        if (s->state == SST_UP && size >= 20)
            s->deliver(s->arg, m, size);
        return;
    }
    if (size < 4 || (len = get16(m + 2)) < 4 || len > size)
        return;
    if (protocol == PPP_LCP)
        lcp(s, m, len);
    else if (protocol == PPP_CHAP)
    {
        if (s->lcp_mine && s->lcp_theirs)
            chap(s, m, len);
    }
    else if (protocol == PPP_IPCP)
    {
        if (s->state >= SST_ADDRESS)
            ipcp(s, m, len);
    }
    else
    {
        /* Compression, IPv6: no, thanks */
        uint8_t r[SST_MAX_FRAME];

        put16(r, protocol);
        if (len > SST_MTU - 16)
            len = SST_MTU - 16;
        memcpy(r + 2, m, len);
        ppp_code(s, PPP_LCP, PROT_REJ, ++s->next_id, r, len + 2);
        /* Our own open question has another number now */
        if (s->state == SST_PPP && !s->lcp_mine)
            ask_lcp(s);
        else if (s->state == SST_ADDRESS && !s->ip_mine)
            ask_ip(s);
    }
}

/* SSTP ***********************************************************************/

static void control_in(SST *s, const uint8_t *m, size_t size)
{
    unsigned type = get16(m + 4), count = get16(m + 6);
    size_t i = 8;

    switch (type)
    {
        case CALL_ACK:
            if (s->state != SST_CALLING)
                break;
            for (; count && i + 4 <= size; count--)
            {
                size_t len = get16(m + i + 2) & 0xFFF;

                if (len < 4 || i + len > size)
                    break;
                if (m[i + 1] == 4 && len >= 40)
                {
                    s->hash_kind = m[i + 7];
                    memcpy(s->nonce, m + i + 8, 32);
                }
                i += len;
            }
            if (!(s->hash_kind & 2))    /* SHA-1 only: too old to be safe */
            {
                down(s, SST_NONSENSE);
                break;
            }
            s->state = SST_PPP;
            s->tries = 0;
            ask_lcp(s);
            break;
        case CALL_NAK:
        case CALL_ABORT:
            down(s, SST_REFUSED);
            break;
        case CALL_DISCONNECT:
            control(s, CALL_DISCONNECT_ACK, 0, NULL, 0);
            /* fall through */
        case CALL_DISCONNECT_ACK:
            down(s, SST_ENDED);
            break;
        case ECHO_REQUEST:
            control(s, ECHO_RESPONSE, 0, NULL, 0);
            break;
    }
}

void sst_begin(SST *s)
{
    char text[700];
    uint8_t id[16];

    sst_random(id, sizeof(id));
    sst_random(&s->magic, sizeof(s->magic));
    s->mru = SST_MTU;
    s->state = SST_HTTP;
    s->asked = s->began = s->heard = s->now(s->arg);
    snprintf(text, sizeof(text),
             "SSTP_DUPLEX_POST /sra_{BA195980-CD49-458b-9E23-C84EE0ADCD75}/ HTTP/1.1\r\n"
             "Host: %s\r\n"
             "SSTPCORRELATIONID: {%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X}\r\n"
             "Content-Length: 18446744073709551615\r\n\r\n", s->host,
             id[0], id[1], id[2], id[3], id[4], id[5], id[6], id[7],
             id[8], id[9], id[10], id[11], id[12], id[13], id[14], id[15]);
    s->send(s->arg, text, strlen(text));
}

/* What is done with the bytes at the beginning of s->in. 0: more have to come first */
static size_t one(SST *s)
{
    size_t i, len;

    if (s->state == SST_HTTP)
    {
        for (i = 0; i + 4 <= s->in_size; i++)
        {
            static const uint8_t ppp1[2] = { 0, 1 };

            if (memcmp(s->in + i, "\r\n\r\n", 4))
                continue;
            if (memcmp(s->in, "HTTP/1.", 7) || memcmp(s->in + 8, " 200", 4))
            {
                down(s, SST_NOT_SSTP);
                return 0;
            }
            s->state = SST_CALLING;
            s->asked = s->now(s->arg);
            control(s, CALL_REQUEST, 1, ppp1, 2);
            return i + 4;
        }
        if (s->in_size > 4096 || (s->in_size >= 7 && memcmp(s->in, "HTTP/1.", 7)))
            down(s, SST_NOT_SSTP);
        return 0;
    }
    if (s->in_size < 4)
        return 0;
    len = get16(s->in + 2) & 0xFFF;
    if (s->in[0] != 0x10 || len < 4)
    {
        down(s, SST_NONSENSE);
        return 0;
    }
    if (s->in_size < len)
        return 0;
    if (!(s->in[1] & 1))
        ppp_in(s, s->in + 4, len - 4);
    else if (len >= 8)
        control_in(s, s->in, len);
    return len;
}

void sst_input(SST *s, const void *data, size_t size)
{
    const uint8_t *p = data;

    if (size)
    {
        s->heard = s->now(s->arg);
        s->echoed = 0;
    }
    while (size && s->state != SST_DOWN)
    {
        size_t room = sizeof(s->in) - s->in_size, used;

        if (room > size)
            room = size;
        memcpy(s->in + s->in_size, p, room);
        s->in_size += room;
        p += room;
        size -= room;
        while (s->state != SST_DOWN && (used = one(s)))
        {
            s->in_size -= used;
            memmove(s->in, s->in + used, s->in_size);
        }
    }
}

void sst_output(SST *s, const void *packet, size_t size)
{
    if (s->state == SST_UP && size <= SST_MTU)
        ppp(s, PPP_IP, packet, size);
}

void sst_tick(SST *s)
{
    uint64_t now = s->now(s->arg);

    if (s->state == SST_DOWN)
        return;
    if (s->state == SST_UP)
    {
        if (now - s->heard > DEAD_TIME)
            down(s, SST_TIMEOUT);
        else if (now - s->heard > QUIET_TIME && !s->echoed)
        {
            s->echoed = 1;
            control(s, ECHO_REQUEST, 0, NULL, 0);
        }
        return;
    }
    if (now - s->began > 45000)
    {
        down(s, s->state == SST_HTTP ? SST_NOT_SSTP : SST_TIMEOUT);
        return;
    }
    if (now - s->asked < RETRY_TIME)
        return;
    if (s->state == SST_PPP && !s->lcp_mine)
        ask_lcp(s);
    else if (s->state == SST_ADDRESS && !s->ip_mine)
        ask_ip(s);
}

void sst_end(SST *s)
{
    if (s->send && s->state > SST_CALLING && s->state != SST_DOWN)
    {
        static const uint8_t no_error[8] = { 0 };

        control(s, CALL_DISCONNECT, 2, no_error, 8);
    }
    s->state = SST_DOWN;
    sst_wipe(s->keys, sizeof(s->keys));
    sst_wipe(s->password_hash, sizeof(s->password_hash));
}
