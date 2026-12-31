/*
 * PROJECT:     PawOS sharing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Signing in (SPNEGO, NTLMv2) and the keys of a connection
 */
#ifndef _PAWSHARE_SECRETS_H_
#define _PAWSHARE_SECRETS_H_

#include "server.h"

#define PS_BLOB_MAX 4096        /* the longest message of a sign-in */

typedef struct ps_login {
    int step;                   /* 0 nothing yet, 1 the question is out */
    int bare;                   /* without SPNEGO around it */
    uint8_t challenge[8];
    uint8_t first[256], second[512];
    unsigned first_size, second_size;
    uint8_t mechs[256];
    unsigned mechs_size;
} ps_login;

/* PS_MORE_PROCESSING: send the answer and wait. PS_OK: key is the session's. */
nts ps_login_step(const ps_config *config, void *me, ps_login *login,
                  const uint8_t *in, unsigned size,
                  uint8_t out[1024], unsigned *out_size, uint8_t key[16]);

extern const uint8_t ps_first_token[30];

void ps_derive(const uint8_t key[16], const char *label, unsigned label_size,
               const void *context, unsigned context_size, uint8_t out[16]);
void ps_cmac(const uint8_t key[16], const uint8_t *data, size_t size,
             uint8_t mac[16]);
void ps_hash_more(uint8_t hash[64], const uint8_t *data, size_t size);
int ps_differ(const void *a, const void *b, size_t size);
void ps_wipe(void *what, size_t size);

#endif
