/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Runs wg.c on Linux against another WireGuard (see test.sh)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#define _GNU_SOURCE
#include "../wg.h"
#include <arpa/inet.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

void wg_seal(uint8_t *out, const uint8_t key[32], const uint8_t nonce[12], const void *ad, size_t adlen, const uint8_t *in, size_t len)
{
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new(); int n; uint8_t none[1];
    EVP_EncryptInit_ex(c, EVP_chacha20_poly1305(), NULL, key, nonce);
    if (adlen) EVP_EncryptUpdate(c, NULL, &n, ad, (int)adlen);
    if (len) EVP_EncryptUpdate(c, out, &n, in, (int)len);
    EVP_EncryptFinal_ex(c, none, &n);
    EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_GET_TAG, 16, out + len);
    EVP_CIPHER_CTX_free(c);
}
int wg_open(uint8_t *out, const uint8_t key[32], const uint8_t nonce[12], const void *ad, size_t adlen, const uint8_t *in, size_t len)
{
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new(); int n, ok; uint8_t none[1];
    len -= 16;
    EVP_DecryptInit_ex(c, EVP_chacha20_poly1305(), NULL, key, nonce);
    if (adlen) EVP_DecryptUpdate(c, NULL, &n, ad, (int)adlen);
    if (len) EVP_DecryptUpdate(c, out, &n, in, (int)len);
    EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, 16, (void *)(in + len));
    ok = EVP_DecryptFinal_ex(c, none, &n) > 0;
    EVP_CIPHER_CTX_free(c);
    return ok;
}
void wg_random(void *out, size_t len) { RAND_bytes(out, (int)len); }
void wg_wipe(void *data, size_t len) { memset(data, 0, len); __asm__("" ::"r"(data) : "memory"); }

static int g_Socket, g_Got;
static uint64_t g_Skip;     /* pretend that time passes */
static uint64_t now(void *u) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000ull + t.tv_nsec / 1000000 + g_Skip; }
static void stamp(void *u, uint64_t *s, uint32_t *n) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); *s = t.tv_sec + g_Skip / 1000; *n = t.tv_nsec; }
static void out(void *u, WG_PEER *p, const void *d, size_t l) { sendto(g_Socket, d, l, 0, (void *)p->endpoint, sizeof(struct sockaddr_in)); }
static void in(void *u, const void *d, size_t l) { const uint8_t *p = d; if (l >= 28 && p[9] == 1 && p[20] == 0) ++g_Got; }

static void hex(uint8_t *k, const char *s) { int i; unsigned v; for (i = 0; i < 32; ++i) { sscanf(s + 2 * i, "%2x", &v); k[i] = (uint8_t)v; } }
static uint16_t sum(const uint8_t *p, int n) { uint32_t s = 0; int i; for (i = 0; i < n; i += 2) s += p[i] << 8 | p[i + 1]; while (s >> 16) s = (s & 0xffff) + (s >> 16); return (uint16_t)~s; }

static void ping(WG_TUNNEL *t, int seq, const char *from, const char *to)
{
    uint8_t p[84] = { 0x45, 0, 0, 84, 0, 0, 0, 0, 64, 1 };
    uint16_t s;
    inet_pton(AF_INET, from, p + 12); inet_pton(AF_INET, to, p + 16);
    s = sum(p, 20); p[10] = s >> 8; p[11] = (uint8_t)s;
    p[20] = 8; p[27] = (uint8_t)seq;
    s = sum(p + 20, 64); p[22] = s >> 8; p[23] = (uint8_t)s;
    wg_output(t, p, sizeof(p));
}

static void run(WG_TUNNEL *t, int ms)
{
    uint64_t end = now(0) + ms; uint8_t b[4096]; struct sockaddr_in a; socklen_t l; ssize_t n;
    struct pollfd f = { g_Socket, POLLIN };
    while (now(0) < end)
    {
        if (poll(&f, 1, 50) > 0) { l = sizeof(a); n = recvfrom(g_Socket, b, sizeof(b), 0, (void *)&a, &l); if (n > 0) wg_input(t, b, n, &a, l); }
        wg_tick(t);
    }
}

int main(int c, char **v)   /* secret, their key, shared key, port, own address, their address */
{
    static WG_TUNNEL t; struct sockaddr_in a = { AF_INET }; int i, fail = 0; blake2s_ctx b; uint8_t h[32];
    static const uint8_t abc[4] = { 0x50, 0x8C, 0x5E, 0x8C };   /* RFC 7693, appendix B */
#define CHECK(what, ok) do { int r_ = (ok); printf("%s: %s\n", r_ ? "passed" : "FAILED", what); fail += !r_; } while (0)
    blake2s_start(&b, 32, NULL, 0); blake2s_add(&b, "abc", 3); blake2s_end(&b, h);
    CHECK("BLAKE2s test vector", !memcmp(h, abc, 4));
    g_Socket = socket(AF_INET, SOCK_DGRAM, 0);
    hex(t.secret, v[1]); t.peer_count = 1; hex(t.peers[0].key, v[2]); hex(t.peers[0].shared, v[3]);
    a.sin_port = htons(atoi(v[4])); inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    memcpy(t.peers[0].endpoint, &a, sizeof(a)); t.peers[0].has_endpoint = 1; t.peers[0].allowed_count = 1; /* everything */
    t.send = out; t.deliver = in; t.now = now; t.stamp = stamp;
    CHECK("keys", wg_begin(&t));
    for (i = 0; i < 5; ++i) ping(&t, i, v[5], v[6]);
    run(&t, 1500); CHECK("first packets wait for the handshake and arrive", g_Got == 5);
    g_Got = 0; for (i = 0; i < 3000; ++i) { ping(&t, i, v[5], v[6]); if (i % 20 == 0) run(&t, 1); }
    run(&t, 1500); printf("%d of 3000 answered\n", g_Got); CHECK("many packets", g_Got > 2900);
    { uint64_t first = t.peers[0].handshake_time; g_Skip += 125000; g_Got = 0; ping(&t, 1, v[5], v[6]); run(&t, 1000); ping(&t, 2, v[5], v[6]); run(&t, 1000);
      CHECK("new keys after two minutes, nothing lost", t.peers[0].handshake_time != first && g_Got == 2); }
    { WG_SESSION s = t.peers[0].now; g_Got = 0; t.peers[0].now.receive[0] ^= 1; ping(&t, 3, v[5], v[6]); run(&t, 500); CHECK("a forged packet is refused", g_Got == 0); s.sent = t.peers[0].now.sent; s.seen_top = t.peers[0].now.seen_top; t.peers[0].now = s; }
    { uint64_t first = t.peers[0].handshake_time; printf("waiting for the other side to ask for keys\n"); unlink("/tmp/wgtest.ask"); fclose(fopen("/tmp/wgtest.ask", "w")); run(&t, 9000);
      g_Got = 0; ping(&t, 4, v[5], v[6]); run(&t, 500); CHECK("answering a handshake", t.peers[0].handshake_time != first && !t.peers[0].now.initiator && g_Got == 1); }
    printf(fail ? "%d FAILED\n" : "all passed\n", fail);
    return fail;
}
