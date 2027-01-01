/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     MS-CHAP-V2, the sign-in with a name and a password that SSTP and IKEv2 servers use
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <string.h>
#include "mschap.h"

void mschap_hash(uint8_t out[16], const uint8_t *utf16le, size_t size)
{
    ms_md4(out, utf16le, size);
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
    ms_des(out, k, in);
    ms_wipe(k, sizeof(k));
}

static const char *without_domain(const char *user)
{
    const char *p = strrchr(user, '\\');
    return p ? p + 1 : user;
}

void mschap_answer(MSCHAP *c, const char *user, const uint8_t hash[16], const uint8_t mine[16],
                   const uint8_t theirs[16])
{
    static const char magic1[] = "Magic server to client signing constant";
    static const char magic2[] = "Pad to make it do more than one iteration";
    static const char key1[] = "This is the MPPE Master Key";
    static const char key2[] = "On the client side, this is the send key; on the server side, it is the receive key.";
    static const char key3[] = "On the client side, this is the receive key; on the server side, it is the send key.";
    uint8_t buf[640], digest[20], challenge[20], hashhash[16], master[20], padded[21] = { 0 };
    const char *name = without_domain(user);
    size_t n = strlen(name);
    int i;

    memcpy(buf, mine, 16);
    memcpy(buf + 16, theirs, 16);
    memcpy(buf + 32, name, n);
    ms_sha1(challenge, buf, 32 + n);
    memcpy(padded, hash, 16);
    for (i = 0; i < 3; i++)
        des7(c->reply + 8 * i, padded + 7 * i, challenge);

    ms_md4(hashhash, hash, 16);
    memcpy(buf, hashhash, 16);
    memcpy(buf + 16, c->reply, 24);
    memcpy(buf + 40, magic1, 39);
    ms_sha1(digest, buf, 79);
    memcpy(buf, digest, 20);
    memcpy(buf + 20, challenge, 8);
    memcpy(buf + 28, magic2, 41);
    ms_sha1(c->expect, buf, 69);

    memcpy(buf, hashhash, 16);
    memcpy(buf + 16, c->reply, 24);
    memcpy(buf + 40, key1, 27);
    ms_sha1(master, buf, 67);
    for (i = 0; i < 2; i++)     /* first the one for sending, then the one for receiving */
    {
        memcpy(buf, master, 16);
        memset(buf + 16, 0, 40);
        memcpy(buf + 56, i ? key3 : key2, 84);
        memset(buf + 140, 0xF2, 40);
        ms_sha1(digest, buf, 180);
        memcpy(c->keys + 16 * i, digest, 16);
    }
    c->answered = 1;
    ms_wipe(buf, sizeof(buf));
    ms_wipe(padded, sizeof(padded));
    ms_wipe(hashhash, sizeof(hashhash));
    ms_wipe(master, sizeof(master));
    ms_wipe(digest, sizeof(digest));
}

int mschap_real(const MSCHAP *c, const uint8_t *text, size_t size)
{
    uint8_t differs = 0;
    int i;

    if (!c->answered || size < 42 || text[0] != 'S' || text[1] != '=')
        return 0;
    for (i = 0; i < 40; i++)
    {
        uint8_t d = text[2 + i], v;

        v = d >= '0' && d <= '9' ? d - '0' : (d | 32) >= 'a' && (d | 32) <= 'f' ? (d | 32) - 'a' + 10 : 16;
        differs |= v ^ (i % 2 ? c->expect[i / 2] & 15 : c->expect[i / 2] >> 4);
    }
    return !differs;
}

int mschap_error(const uint8_t *text, size_t size)
{
    size_t i;
    int error = 0;

    for (i = 0; i + 2 < size; i++)
    {
        if (text[i] != 'E' || text[i + 1] != '=')
            continue;
        for (i += 2; i < size && text[i] >= '0' && text[i] <= '9' && error < 10000; i++)
            error = error * 10 + text[i] - '0';
        break;
    }
    return error >= 600 && error < 900 ? error : 691;
}
