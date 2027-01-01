/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads WireGuard's files, as the wg-quick tool describes them
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <string.h>
#include "wgconf.h"

static int space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
static char lower(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static int is(const char *a, size_t len, const char *b)
{
    while (len && *b && lower(*a) == *b)
        a++, b++, len--;
    return !len && !*b;
}

static int number(const char *s, size_t len, unsigned most, unsigned *out)
{
    unsigned n = 0;

    if (!len || len > 9)
        return 0;
    for (; len; s++, len--)
    {
        if (*s < '0' || *s > '9')
            return 0;
        n = n * 10 + (*s - '0');
    }
    *out = n;
    return n <= most;
}

static int key(const char *s, size_t len, uint8_t out[WG_KEY])
{
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint32_t have = 0;
    int count = 0, at = 0, i;

    if (len != 44 || s[43] != '=')
        return 0;
    for (i = 0; i < 43; i++)
    {
        const char *d = s[i] ? strchr(digits, s[i]) : NULL;
        if (!d)
            return 0;
        have = (have << 6) | (uint32_t)(d - digits);
        count += 6;
        if (count >= 8)
        {
            count -= 8;
            out[at++] = (uint8_t)(have >> count);
            have &= (1u << count) - 1;
        }
    }
    return at == WG_KEY && !have;
}

/* 1: an address, 0: rubbish, -1: IPv6 */
static int address(const char *s, size_t len, uint32_t *out, unsigned *prefix)
{
    const char *slash = memchr(s, '/', len);
    uint8_t bytes[4];
    size_t part = slash ? (size_t)(slash - s) : len;
    unsigned n;
    int i;

    if (memchr(s, ':', part))
        return -1;
    *prefix = 32;
    if (slash && !number(slash + 1, len - part - 1, 32, prefix))
        return 0;
    for (i = 0; i < 4; i++)
    {
        const char *dot = i < 3 ? memchr(s, '.', part) : s + part;
        if (!dot || !number(s, dot - s, 255, &n))
            return 0;
        bytes[i] = (uint8_t)n;
        part -= dot - s;
        s = dot;
        if (i < 3)
            s++, part--;
    }
    memcpy(out, bytes, 4);
    return 1;
}

static uint32_t mask(unsigned prefix)
{
    uint32_t m = prefix ? 0xFFFFFFFFu << (32 - prefix) : 0, out;
    uint8_t b[4] = { (uint8_t)(m >> 24), (uint8_t)(m >> 16), (uint8_t)(m >> 8), (uint8_t)m };

    memcpy(&out, b, 4);
    return out;
}

/* The next piece of a list with commas. 0: no more */
static int piece(const char **s, size_t *len, const char **out, size_t *outlen)
{
    const char *comma;

    if (!*len)
        return 0;
    comma = memchr(*s, ',', *len);
    *out = *s;
    *outlen = comma ? (size_t)(comma - *s) : *len;
    *s += *outlen + (comma != NULL);
    *len -= *outlen + (comma != NULL);
    while (*outlen && space(**out))
        (*out)++, (*outlen)--;
    while (*outlen && space((*out)[*outlen - 1]))
        (*outlen)--;
    return 1;
}

static int setting(WG_CONF *c, int section, const char *name, size_t namelen, const char *v, size_t len)
{
    const char *p;
    size_t plen;
    uint32_t a;
    unsigned prefix;
    int got;

    if (section == 1)
    {
        if (is(name, namelen, "privatekey"))
            return c->has_secret = key(v, len, c->secret);
        if (is(name, namelen, "listenport"))
            return number(v, len, 65535, &c->port);
        if (is(name, namelen, "mtu"))
            return number(v, len, 65535, &c->mtu) && (!c->mtu || c->mtu >= 576);
        if (is(name, namelen, "address"))
        {
            while (piece(&v, &len, &p, &plen))
            {
                got = address(p, plen, &a, &prefix);
                if (!got)
                    return 0;
                if (got < 0)
                    c->skipped_v6 = 1;
                else if (!c->address)
                    c->address = a, c->mask = mask(prefix);
            }
            return 1;
        }
        if (is(name, namelen, "dns"))
        {
            while (piece(&v, &len, &p, &plen))
            {
                got = address(p, plen, &a, &prefix);
                /* Names in this list are domains to search, which PawOS doesn't do for a connection */
                if (got > 0 && c->dns_count < 4)
                    c->dns[c->dns_count++] = a;
            }
            return 1;
        }
        /* Table, PreUp, PostUp, SaveConfig...: a file must never make PawOS run commands */
        return 1;
    }

    if (is(name, namelen, "publickey"))
        return c->peer[c->peers - 1].has_key = key(v, len, c->peer[c->peers - 1].key);
    if (is(name, namelen, "presharedkey"))
        return key(v, len, c->peer[c->peers - 1].shared);
    if (is(name, namelen, "persistentkeepalive"))
        return is(v, len, "off") || number(v, len, 65535, &c->peer[c->peers - 1].keepalive);
    if (is(name, namelen, "endpoint"))
    {
        size_t at = len;

        while (at && v[at - 1] != ':')
            at--;
        if (at < 2 || at - 1 >= WGC_HOST || !number(v + at, len - at, 65535, &c->peer[c->peers - 1].port) ||
            !c->peer[c->peers - 1].port || v[0] == '[')
            return 0;
        memcpy(c->peer[c->peers - 1].host, v, at - 1);
        c->peer[c->peers - 1].host[at - 1] = 0;
        return 1;
    }
    if (is(name, namelen, "allowedips"))
    {
        while (piece(&v, &len, &p, &plen))
        {
            unsigned *n = &c->peer[c->peers - 1].allowed_count;

            if (!plen)
                continue;
            got = address(p, plen, &a, &prefix);
            if (!got || *n == WG_MAX_ALLOWED)
                return 0;
            if (got < 0)
            {
                c->skipped_v6 = 1;
                continue;
            }
            c->peer[c->peers - 1].allowed[*n].mask = mask(prefix);
            c->peer[c->peers - 1].allowed[*n].address = a & mask(prefix);
            ++*n;
        }
        return 1;
    }
    return 1;
}

int wg_conf_read(WG_CONF *c, const char *text)
{
    int line = 0, section = 0, i;

    memset(c, 0, sizeof(*c));
    if (!strncmp(text, "\xEF\xBB\xBF", 3))
        text += 3;
    while (*text)
    {
        const char *start = text, *end, *equal, *nameend;

        line++;
        while (*text && *text != '\n')
            text++;
        end = text;
        if (*text)
            text++;
        equal = memchr(start, '#', end - start);
        if (equal)
            end = equal;
        while (start < end && space(*start))
            start++;
        while (end > start && space(end[-1]))
            end--;
        if (start == end)
            continue;
        if (is(start, end - start, "[interface]"))
        {
            section = 1;
            continue;
        }
        if (is(start, end - start, "[peer]"))
        {
            if (c->peers == WG_MAX_PEERS)
                return line;
            c->peers++;
            section = 2;
            continue;
        }
        equal = memchr(start, '=', end - start);
        if (!equal || !section)
            return line;
        for (nameend = equal; nameend > start && space(nameend[-1]); nameend--)
            ;
        for (equal++; equal < end && space(*equal); equal++)
            ;
        if (!setting(c, section, start, nameend - start, equal, end - equal))
            return line;
    }
    if (!c->has_secret || !c->address || !c->peers)
        return -1;
    for (i = 0; i < c->peers; i++)
        if (!c->peer[i].has_key)
            return -1;
    return 0;
}

void wg_conf_redact(char *out, const char *text)
{
    while (*text)
    {
        const char *start = text, *name, *nameend;

        while (*text && *text != '\n')
            text++;
        for (name = start; name < text && space(*name); name++)
            ;
        for (nameend = name; nameend < text && !space(*nameend) && *nameend != '='; nameend++)
            ;
        /* A key may also stand in a comment */
        if (!is(name, nameend - name, "privatekey") && !is(name, nameend - name, "presharedkey") && *name != '#')
        {
            memcpy(out, start, text - start);
            out += text - start;
            if (*text)
                *out++ = '\n';
        }
        if (*text)
            text++;
    }
    *out = 0;
}
