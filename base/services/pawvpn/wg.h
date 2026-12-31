/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The WireGuard protocol, without anything of the system around it
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include "wgcrypto.h"

#define WG_MAX_PEERS    16
#define WG_MAX_ALLOWED  64
#define WG_OVERHEAD     32      /* what a packet grows by on its way out, before padding */
#define WG_MAX_PACKET   2048

typedef struct WG_ALLOWED
{
    uint32_t address, mask;     /* in the order of the network */
} WG_ALLOWED;

typedef struct WG_SESSION
{
    int valid, initiator;
    uint32_t local, remote;     /* the numbers both sides know it by */
    uint8_t send[WG_KEY], receive[WG_KEY];
    uint64_t birth;             /* milliseconds */
    uint64_t sent;              /* the next counter */
    uint64_t seen_top;
    uint64_t seen[32];          /* which of the last 2048 counters came already */
    int used;                   /* something arrived with it */
} WG_SESSION;

typedef struct WG_PEER
{
    /* To be filled in before wg_begin */
    uint8_t key[WG_KEY];        /* the other side's public key */
    uint8_t shared[WG_KEY];     /* the extra shared key, or zeros */
    uint32_t keepalive;         /* seconds, 0: only when needed */
    WG_ALLOWED allowed[WG_MAX_ALLOWED];
    uint32_t allowed_count;
    int has_endpoint;
    uint8_t endpoint[32];       /* a sockaddr, only the callbacks look into it */

    /* The rest belongs to wg.c */
    uint8_t static_static[WG_KEY];
    uint8_t mac1_key[WG_KEY], cookie_key[WG_KEY];
    WG_SESSION now, before, next;

    int waiting;                /* an initiation is under way */
    uint32_t hs_local;
    uint8_t hs_secret[WG_KEY], hs_hash[WG_KEY], hs_chain[WG_KEY];
    uint64_t hs_sent, hs_first;
    uint8_t last_mac1[16];
    uint8_t cookie[16];
    uint64_t cookie_time;       /* 0: none */
    uint8_t newest_stamp[12];
    uint64_t newest_stamp_time;

    uint64_t last_sent, last_sent_data, last_received, last_received_data;
    int unanswered;             /* data went out and nothing came back since */
    int owes_answer;            /* data came in and nothing went out since */
    uint8_t queued[8][WG_MAX_PACKET];   /* packets that wait for the handshake */
    uint16_t queued_len[8];
    int queued_count;

    uint64_t handshake_time;    /* the last one that worked, 0: never */
    uint64_t bytes_in, bytes_out;
} WG_PEER;

typedef struct WG_TUNNEL
{
    uint8_t secret[WG_KEY], publickey[WG_KEY];
    WG_PEER peers[WG_MAX_PEERS];
    uint32_t peer_count;
    uint8_t mac1_key[WG_KEY];

    void *user;
    /* An encrypted packet for the other side; endpoint is the peer's */
    void (*send)(void *user, WG_PEER *peer, const void *data, size_t len);
    /* A packet for this PC */
    void (*deliver)(void *user, const void *data, size_t len);
    /* Milliseconds that only go forward, and the time of day as TAI64N wants it */
    uint64_t (*now)(void *user);
    void (*stamp)(void *user, uint64_t *seconds, uint32_t *nanoseconds);
} WG_TUNNEL;

/* The secret key, the peers and the callbacks must be in place. 0: a key is no good */
int wg_begin(WG_TUNNEL *t);
/* A packet of this PC. 0: no peer wants it */
int wg_output(WG_TUNNEL *t, const uint8_t *packet, size_t len);
/* Something arrived from the network. from is a sockaddr of fromlen bytes */
void wg_input(WG_TUNNEL *t, const uint8_t *data, size_t len, const void *from, size_t fromlen);
/* To be called about ten times a second */
void wg_tick(WG_TUNNEL *t);
/* Start a handshake now, to find out if the other side is there */
void wg_knock(WG_TUNNEL *t);
/* Forget all keys */
void wg_end(WG_TUNNEL *t);
