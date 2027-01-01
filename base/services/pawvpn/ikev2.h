/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IKEv2 and ESP, the VPN that Windows calls "IKEv2" and that many offices and routers offer
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Written from RFC 7296 (IKEv2), 7383 (big messages in pieces), 7427 (signatures), 3948 (ESP in UDP),
 * 4303 (ESP), 4106 and 5282 (AES-GCM) and Microsoft's open specification of EAP-MSCHAPv2 [MS-CHAP].
 * No system calls in here: the network, the card, certificates and the clock come from outside.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>
#include "mschap.h"

#define IKE_MTU         1400
#define IKE_MAX_MESSAGE 4096    /* what we send ourselves is never longer */
#define IKE_MAX_KEY     64
#define IKE_MAX_CERTS   8
#define IKE_MAX_RANGES  32
#define IKE_MAX_PIECES  64
#define IKE_PIECE       1500
#define IKE_CHILDREN    4

enum
{
    IKE_HELLO,                  /* the keys are being agreed on */
    IKE_LOGIN,                  /* the server proves who it is, then the user does */
    IKE_UP,
    IKE_DOWN,
};

/* Why it is down. Numbers of 600 and more come from the server and are RAS errors */
enum
{
    IKE_OK,
    IKE_NO_ANSWER,              /* nobody there, or something blocks UDP 500 and 4500 */
    IKE_NO_COMMON,              /* no encryption that both know */
    IKE_NONSENSE,
    IKE_BAD_CERT,               /* cert_error says more */
    IKE_FALSE_SERVER,           /* the signature is wrong, or it doesn't know the password itself */
    IKE_NO_LOGIN,               /* wants a kind of sign-in that we don't have */
    IKE_REFUSED,
    IKE_NO_ADDRESS,
    IKE_ENDED,                  /* the server hung up */
    IKE_LOST,                   /* it was up, and the server stopped answering */
};

enum { IKE_RSA = 1, IKE_RSA_PSS, IKE_ECDSA };

/* What both sides agreed on. Sizes in bytes, hashes as 1, 256, 384 */
typedef struct IKE_SUITE
{
    uint16_t encr;              /* 12: AES-CBC, 20: AES-GCM */
    uint8_t key;
    uint16_t prf, integ;
    uint8_t icv, integ_key;
    uint16_t group;             /* 0: none */
} IKE_SUITE;

typedef struct IKE_SA
{
    uint8_t used, mine;         /* mine: this PC began it */
    uint8_t spi_i[8], spi_r[8];
    IKE_SUITE suite;
    uint8_t d[IKE_MAX_KEY], ai[IKE_MAX_KEY], ar[IKE_MAX_KEY], ei[IKE_MAX_KEY], er[IKE_MAX_KEY], pi[IKE_MAX_KEY],
            pr[IKE_MAX_KEY];
    uint32_t next_ask;          /* number of our next question */
    uint32_t next_heard;        /* ... of the server's */
    uint64_t counter;           /* for AES-GCM */
    uint8_t answer[IKE_MAX_MESSAGE];    /* our last answer, should the server ask for it again */
    size_t answer_size;
    uint64_t born;
} IKE_SA;

typedef struct IKE_CHILD
{
    uint8_t used;
    IKE_SUITE suite;
    uint32_t spi_in, spi_out;   /* in the order of the network */
    uint8_t key_in[IKE_MAX_KEY], key_out[IKE_MAX_KEY], auth_in[IKE_MAX_KEY], auth_out[IKE_MAX_KEY];
    uint32_t sequence;
    uint32_t newest;            /* highest number that came, and which of the ones before it did */
    uint32_t window[16];
    uint64_t born;
} IKE_CHILD;

typedef struct IKE
{
    /* To be filled in before ike_begin */
    char user[520];             /* UTF-8, with the domain in front: OFFICE\anna */
    uint8_t password_hash[16];  /* mschap_hash */
    uint32_t local;             /* this PC's address, in the order of the network */
    uint32_t ike_life, child_life;      /* ms until new keys are made; 0: what is usual */
    void *arg;
    void (*send)(void *arg, int port, const void *data, size_t size);   /* to UDP port 500 or 4500 */
    void (*deliver)(void *arg, const void *packet, size_t size);        /* to the card */
    uint64_t (*now)(void *arg);                                         /* ms */
    /* Does the signature fit, and does the certificate belong to the server the user wants? 0, or what is wrong.
       kind: IKE_RSA...; hash: 1, 256, 384, 512, 0: the signature says it itself */
    int (*check)(void *arg, const uint8_t *const *certs, const size_t *sizes, int count, int kind, int hash,
                 const void *data, size_t size, const void *sig, size_t sigsize);

    /* To be read */
    int state;
    int error;
    int cert_error;
    uint32_t address, mask, dns[2];
    struct { uint32_t first, last; } range[IKE_MAX_RANGES];     /* what is on the other side; order of this PC */
    int ranges;
    uint64_t heard;

    /* Inside */
    IKE_SA sa[2];
    int cur;                    /* which of the two asks */
    IKE_CHILD child[IKE_CHILDREN];
    int out;                    /* the child that sends */
    uint8_t ask[IKE_MAX_MESSAGE];       /* our open question */
    size_t ask_size;
    int asking, ask_sa, tries;
    uint64_t asked, sent;
    uint8_t hello_answer[8192];
    size_t hello_answer_size;
    uint8_t hello[IKE_MAX_MESSAGE];
    size_t hello_size;
    uint8_t cookie[64];
    size_t cookie_size;
    uint8_t ni[32], nr[256];
    size_t nr_size;
    int group, hellos;
    void *dh;
    uint8_t new_spi[8];
    uint32_t child_spi;
    uint8_t id_r[256];
    size_t id_r_size;
    int login;                  /* how far the sign-in is */
    MSCHAP chap;
    int old_sa;                 /* to be told that it isn't needed any more, or -1 */
    uint32_t old_child;
    uint32_t rekeying;          /* spi_in of the child that gets new keys */
    uint64_t again;             /* not before this time */
    int pfs;                    /* the server wants a new Diffie-Hellman for a child's new keys */
    /* A message that comes in pieces */
    int piece_sa, piece_answer, pieces;
    uint32_t piece_id;
    uint8_t piece_first;
    uint16_t piece_size[IKE_MAX_PIECES];
    uint8_t piece[IKE_MAX_PIECES][IKE_PIECE];
    uint8_t big[IKE_MAX_PIECES * IKE_PIECE];
} IKE;

void ike_begin(IKE *s);
/* port: where it came from, 500 or 4500. The data is changed */
void ike_input(IKE *s, int port, void *data, size_t size);
/* size: no more than IKE_MTU */
void ike_output(IKE *s, const void *packet, size_t size);
/* About every second */
void ike_tick(IKE *s);
void ike_end(IKE *s);

/* Pieces from outside: SymCrypt in PawOS, OpenSSL in the test on Linux */
void ike_hmac(int hash, uint8_t *out, const void *key, size_t keysize, const void *data, size_t size);
void ike_cbc(int encrypt, const uint8_t *key, size_t keysize, const uint8_t iv[16], const uint8_t *in, uint8_t *out,
             size_t size);
void ike_seal(const uint8_t *key, size_t keysize, const uint8_t nonce[12], const void *ad, size_t adsize,
              const uint8_t *in, uint8_t *out, size_t size, uint8_t tag[16]);
int ike_open(const uint8_t *key, size_t keysize, const uint8_t nonce[12], const void *ad, size_t adsize,
             const uint8_t *in, uint8_t *out, size_t size, const uint8_t tag[16]);
/* Diffie-Hellman. Groups: 2, 14 (numbers of 1024 and 2048 bits), 19, 20 (P-256, P-384), 31 (X25519).
   pub and secret have room for 256 bytes. NULL or 0: it didn't work */
void *ike_dh_new(int group, uint8_t *pub, size_t *pubsize);
int ike_dh_secret(void *dh, const uint8_t *theirs, size_t size, uint8_t *secret, size_t *secretsize);
void ike_dh_free(void *dh);
