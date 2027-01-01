/* Test on Linux: signs in to an SSTP server and pings an address through it.
   gcc sstp_linux.c ../sstp.c ../mschap.c -lssl -lcrypto; sstp_linux HOST PORT USER PASSWORD PINGADDRESS */
#define OPENSSL_SUPPRESS_DEPRECATED
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <openssl/ssl.h>
#include <openssl/md4.h>
#include <openssl/des.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include "../sstp.h"
static SSL *ssl; static int replies, bytes;
void ms_md4(uint8_t o[16], const void *d, size_t n) { MD4(d, n, o); }
void ms_sha1(uint8_t o[20], const void *d, size_t n) { SHA1(d, n, o); }
void ms_des(uint8_t o[8], const uint8_t k[8], const uint8_t i[8]) { DES_key_schedule s; DES_set_key_unchecked((const_DES_cblock *)k, &s); DES_ecb_encrypt((const_DES_cblock *)i, (DES_cblock *)o, &s, DES_ENCRYPT); }
void sst_hmac256(uint8_t o[32], const void *k, size_t kn, const void *d, size_t n) { HMAC(EVP_sha256(), k, kn, d, n, o, NULL); }
void ms_random(void *o, size_t n) { RAND_bytes(o, n); }
void ms_wipe(void *d, size_t n) { OPENSSL_cleanse(d, n); }
static void snd(void *a, const void *d, size_t n) { SSL_write(ssl, d, n); }
static uint64_t now(void *a) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000ull + t.tv_nsec / 1000000; }
static void got(void *a, const void *p, size_t n) { const uint8_t *b = p; bytes += n; if (b[9] == 1 && b[(b[0] & 15) * 4] == 0) replies++; }
static uint16_t sum(const void *d, int n) { const uint8_t *b = d; uint32_t s = 0; for (int i = 0; i < n; i += 2) s += b[i] << 8 | b[i + 1]; while (s >> 16) s = (s & 65535) + (s >> 16); return htons(~s); }
int main(int c, char **v)
{
    static SST s; struct addrinfo *ai, h = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }; uint8_t w[512], buf[8192]; int n = 0, was = -1, pings = 0; unsigned len = 32;
    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    getaddrinfo(v[1], v[2], &h, &ai); int fd = socket(AF_INET, SOCK_STREAM, 0); if (connect(fd, ai->ai_addr, ai->ai_addrlen)) { perror("connect"); return 1; }
    ssl = SSL_new(ctx); SSL_set_fd(ssl, fd); if (SSL_connect(ssl) != 1) { puts("tls"); return 1; }
    X509_digest(SSL_get_peer_certificate(ssl), EVP_sha256(), s.cert_hash, &len);
    s.host = v[1]; strcpy(s.user, v[3]); for (char *p = v[4]; *p; p++) w[n++] = *p, w[n++] = 0;
    mschap_hash(s.password_hash, w, n); s.send = snd; s.now = now; s.deliver = got;
    sst_begin(&s);
    uint64_t next = 0, end = now(0) + 40000;
    while (s.state != SST_DOWN && now(0) < end && replies < 5)
    {
        if (s.state != was) printf("state %d\n", was = s.state);
        struct pollfd p = { fd, POLLIN };
        if (SSL_pending(ssl) || poll(&p, 1, 100) > 0) { int r = SSL_read(ssl, buf, sizeof buf); if (r <= 0) { puts("closed"); break; } sst_input(&s, buf, r); }
        sst_tick(&s);
        if (s.state == SST_UP && now(0) > next)
        {
            uint8_t q[1200] = { 0x45, 0, 4, 0xB0, 0, ++pings, 0, 0, 64, 1 }; uint32_t to = inet_addr(v[5]);
            memcpy(q + 12, &s.address, 4); memcpy(q + 16, &to, 4); *(uint16_t *)(q + 10) = sum(q, 20); q[20] = 8; q[27] = pings; *(uint16_t *)(q + 22) = sum(q + 20, 1180);
            sst_output(&s, q, sizeof q); next = now(0) + 300;
        }
    }
    struct in_addr a = { s.address }, b = { s.server_address }, d = { s.dns[0] };
    printf("state %d error %d address %s", s.state, s.error, inet_ntoa(a)); printf(" server %s", inet_ntoa(b)); printf(" dns %s pings %d replies %d\n", inet_ntoa(d), pings, replies);
    sst_end(&s); return !(replies >= 5);
}
