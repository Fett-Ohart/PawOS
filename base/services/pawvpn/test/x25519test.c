/* x25519.c against OpenSSL: random and awkward numbers */
#include <stdio.h>
#include <string.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include "../wgcrypto.h"
void wg_wipe(void *p, size_t n) { memset(p, 0, n); }
int main(void)
{
    int i, same = 0, n = 20000;
    for (i = 0; i < n; i++)
    {
        uint8_t s[32], p[32], a[32] = {0}, b[32] = {0}; size_t l = 32; int ok = 0, mine;
        RAND_bytes(s, 32); RAND_bytes(p, 32);
        if (i % 5 == 1) memset(p, 0xff, 32), p[0] = (uint8_t)(i / 5), p[31] = 0x7f;
        if (i % 5 == 2) memset(p, 0, 32), p[0] = (uint8_t)(i / 5);
        if (i % 5 == 3) memset(p + 4, 0xff, 28);
        EVP_PKEY *k = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, 0, s, 32), *o = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, 0, p, 32);
        EVP_PKEY_CTX *c = EVP_PKEY_CTX_new(k, 0);
        if (EVP_PKEY_derive_init(c) > 0 && EVP_PKEY_derive_set_peer(c, o) > 0) ok = EVP_PKEY_derive(c, b, &l) > 0;
        mine = wg_x25519(a, s, p);
        same += mine == ok && (!ok || !memcmp(a, b, 32));
        EVP_PKEY_CTX_free(c); EVP_PKEY_free(k); EVP_PKEY_free(o);
    }
    printf("x25519: %d of %d the same as OpenSSL\n", same, n);
    return same != n;
}
