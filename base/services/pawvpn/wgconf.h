/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads WireGuard's files
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include "wg.h"

#define WGC_HOST 256

typedef struct WG_CONF
{
    uint8_t secret[WG_KEY];
    int has_secret;
    uint32_t address, mask;             /* in the order of the network, 0: none */
    uint32_t dns[4];
    int dns_count;
    unsigned mtu, port;                 /* 0: not said */
    int peers;
    struct
    {
        uint8_t key[WG_KEY], shared[WG_KEY];
        int has_key;
        char host[WGC_HOST];            /* empty: no endpoint */
        unsigned port;
        unsigned keepalive;
        WG_ALLOWED allowed[WG_MAX_ALLOWED];
        unsigned allowed_count;
    } peer[WG_MAX_PEERS];
    int skipped_v6;                     /* PawOS has no IPv6 yet */
} WG_CONF;

/* 0: fine. Otherwise the number of the line that is wrong, or -1 if something is missing */
int wg_conf_read(WG_CONF *conf, const char *text);
/* The same text without private and shared keys. out has at least the room of text + 1 */
void wg_conf_redact(char *out, const char *text);
