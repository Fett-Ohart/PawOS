/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SSTP, the VPN of Windows servers that goes through every firewall because it looks like a web page
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Written from Microsoft's open specification [MS-SSTP] and from RFC 1661, 1332, 1877, 2759 and 3079.
 * No system calls in here: TLS, the card and the clock come from outside.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#define SST_MTU         1400
#define SST_MAX_FRAME   4096    /* the length in SSTP's header has 12 bits */

enum
{
    SST_HTTP,                   /* waits for the web server's answer */
    SST_CALLING,                /* ... for the SSTP server's */
    SST_PPP,                    /* PPP agrees on the line */
    SST_LOGIN,
    SST_ADDRESS,                /* waits for the address of this PC */
    SST_UP,
    SST_DOWN,
};

/* Why it is down. Numbers of 600 and more come from the server and are RAS errors */
enum
{
    SST_OK,
    SST_NOT_SSTP,               /* there is a web server, but no VPN */
    SST_NONSENSE,
    SST_REFUSED,                /* the server aborts the call */
    SST_ENDED,                  /* the server hung up */
    SST_NO_LOGIN,               /* wants a kind of sign-in that we don't have */
    SST_FALSE_SERVER,           /* doesn't know the password itself */
    SST_NO_ADDRESS,
    SST_TIMEOUT,
};

typedef struct SST
{
    /* To be filled in before sst_begin */
    const char *host;
    char user[520];             /* UTF-8, with the domain in front: OFFICE\anna */
    uint8_t password_hash[16];  /* sst_password_hash */
    uint8_t cert_hash[32];      /* SHA-256 of the server's certificate */
    void *arg;
    void (*send)(void *arg, const void *data, size_t size);         /* into TLS */
    void (*deliver)(void *arg, const void *packet, size_t size);    /* to the card */
    uint64_t (*now)(void *arg);                                     /* ms */

    /* To be read */
    int state;
    int error;
    uint32_t address, server_address, dns[2];   /* in the order of the network */
    uint64_t heard;                             /* when something came last */

    /* Inside */
    uint8_t in[2 * SST_MAX_FRAME];
    size_t in_size;
    uint8_t nonce[32], hash_kind;
    uint8_t keys[32];
    uint8_t expect[20];                         /* what the real server answers */
    uint32_t magic;
    uint8_t next_id, lcp_mine, lcp_theirs, ip_mine, ip_theirs, no_dns, no_mru, no_magic, sent_binding, echoed;
    uint16_t mru;
    int tries;
    uint64_t asked, began;
} SST;

void sst_password_hash(uint8_t out[16], const uint8_t *utf16le, size_t size);
void sst_begin(SST *s);
void sst_input(SST *s, const void *data, size_t size);
void sst_output(SST *s, const void *packet, size_t size);
/* About every second */
void sst_tick(SST *s);
void sst_end(SST *s);

/* Pieces from outside: SymCrypt in PawOS, OpenSSL in the test on Linux */
void sst_md4(uint8_t out[16], const void *data, size_t size);
void sst_sha1(uint8_t out[20], const void *data, size_t size);
void sst_des(uint8_t out[8], const uint8_t key[8], const uint8_t in[8]);
void sst_hmac256(uint8_t out[32], const void *key, size_t keysize, const void *data, size_t size);
void sst_random(void *out, size_t size);
void sst_wipe(void *data, size_t size);
