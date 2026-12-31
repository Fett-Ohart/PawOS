/* The numbers from RFC 2759 (9.2) and RFC 3079 (3.5.3): gcc sstptest.c -lcrypto && ./a.out */
#include "../sstp.c"
#define OPENSSL_SUPPRESS_DEPRECATED
#include <stdlib.h>
#include <openssl/md4.h>
#include <openssl/sha.h>
#include <openssl/des.h>
#include <openssl/hmac.h>
void sst_md4(uint8_t o[16], const void *d, size_t n) { MD4(d, n, o); }
void sst_sha1(uint8_t o[20], const void *d, size_t n) { SHA1(d, n, o); }
void sst_des(uint8_t o[8], const uint8_t k[8], const uint8_t i[8]) { DES_key_schedule s; DES_set_key_unchecked((const_DES_cblock *)k, &s); DES_ecb_encrypt((const_DES_cblock *)i, (DES_cblock *)o, &s, DES_ENCRYPT); }
void sst_hmac256(uint8_t o[32], const void *k, size_t kn, const void *d, size_t n) { HMAC(EVP_sha256(), k, kn, d, n, o, NULL); }
void sst_random(void *o, size_t n) { memset(o,7,n); } void sst_wipe(void *d, size_t n) { memset(d,0,n); }
static int bad;
static void check(const char *what, const uint8_t *p, const char *want)
{
    char text[80];
    size_t i;

    for (i = 0; i < strlen(want) / 2; i++)
        sprintf(text + 2 * i, "%02X", p[i]);
    printf("%s: %s\n", what, strcmp(text, want) ? (bad = 1, "WRONG") : "right");
}

int main(void)
{
    static SST s;
    static const char password[] = "c\0l\0i\0e\0n\0t\0P\0a\0s\0s\0";
    static const uint8_t theirs[] = "\x5B\x5D\x7C\x7D\x7B\x3F\x2F\x3E\x3C\x2C\x60\x21\x32\x26\x26\x28", mine[] = "!@#$%^&*()_+:3|~";
    uint8_t reply[24];

    strcpy(s.user, "OFFICE\\User");
    sst_password_hash(s.password_hash, (const uint8_t *)password, 20);
    chap_answer(&s, reply, mine, theirs);
    check("answer to the challenge", reply, "82309ECD8D708B5EA08FAA3981CD83544233114A3D85D6DF");
    check("proof of the server", s.expect, "407A5589115FD0D6209F510FE9C04566932CDA56");
    check("key for receiving", s.keys + 16, "8B7CDC149B993A1BA118CB153F56DCCB");
    return bad;
}
