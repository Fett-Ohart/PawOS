/* Test on Linux: signs in to an IKEv2 server and pings an address through it.
   gcc ike_linux.c ../ikev2.c ../mschap.c -lcrypto; ike_linux HOST IP USER PASSWORD PINGADDRESS CA.pem [PINGS [IKE_LIFE CHILD_LIFE [SIZE]]] (times in ms) */
#define OPENSSL_SUPPRESS_DEPRECATED
#include <arpa/inet.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/md4.h>
#include <openssl/des.h>
#include <openssl/rand.h>
#include <openssl/dh.h>
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/rsa.h>
#include <openssl/x509v3.h>
#include <openssl/pem.h>
#include <openssl/err.h>
#include "../ikev2.h"
static int fd, replies; static struct sockaddr_in to; static const char *host, *ca; static unsigned lose;
void ms_md4(uint8_t o[16], const void *d, size_t n) { MD4(d, n, o); }
void ms_sha1(uint8_t o[20], const void *d, size_t n) { SHA1(d, n, o); }
void ms_des(uint8_t o[8], const uint8_t k[8], const uint8_t i[8]) { DES_key_schedule s; DES_set_key_unchecked((const_DES_cblock *)k, &s); DES_ecb_encrypt((const_DES_cblock *)i, (DES_cblock *)o, &s, DES_ENCRYPT); }
void ms_random(void *o, size_t n) { RAND_bytes(o, n); }
void ms_wipe(void *d, size_t n) { OPENSSL_cleanse(d, n); }
static const EVP_MD *md(int h) { return h == 1 ? EVP_sha1() : h == 256 ? EVP_sha256() : h == 384 ? EVP_sha384() : EVP_sha512(); }
void ike_hmac(int h, uint8_t *o, const void *k, size_t kn, const void *d, size_t n) { HMAC(md(h), k, kn, d, n, o, NULL); }
void ike_cbc(int e, const uint8_t *k, size_t kn, const uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t n)
{
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new(); int l;
    EVP_CipherInit_ex(c, kn == 32 ? EVP_aes_256_cbc() : EVP_aes_128_cbc(), NULL, k, iv, e); EVP_CIPHER_CTX_set_padding(c, 0);
    EVP_CipherUpdate(c, out, &l, in, n); EVP_CIPHER_CTX_free(c);
}
void ike_seal(const uint8_t *k, size_t kn, const uint8_t no[12], const void *ad, size_t an, const uint8_t *in, uint8_t *out, size_t n, uint8_t tag[16])
{
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new(); int l;
    EVP_EncryptInit_ex(c, kn == 32 ? EVP_aes_256_gcm() : EVP_aes_128_gcm(), NULL, k, no); EVP_EncryptUpdate(c, NULL, &l, ad, an);
    EVP_EncryptUpdate(c, out, &l, in, n); EVP_EncryptFinal_ex(c, out + l, &l); EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, 16, tag); EVP_CIPHER_CTX_free(c);
}
int ike_open(const uint8_t *k, size_t kn, const uint8_t no[12], const void *ad, size_t an, const uint8_t *in, uint8_t *out, size_t n, const uint8_t tag[16])
{
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new(); int l, ok;
    EVP_DecryptInit_ex(c, kn == 32 ? EVP_aes_256_gcm() : EVP_aes_128_gcm(), NULL, k, no); EVP_DecryptUpdate(c, NULL, &l, ad, an);
    EVP_DecryptUpdate(c, out, &l, in, n); EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, 16, (void *)tag); ok = EVP_DecryptFinal_ex(c, out + l, &l); EVP_CIPHER_CTX_free(c);
    return ok > 0;
}
static const char *curve(int g) { return g == 19 ? "P-256" : "P-384"; }
void *ike_dh_new(int g, uint8_t *pub, size_t *n)
{
    EVP_PKEY *k = NULL;
    if (g == 31) { k = EVP_PKEY_Q_keygen(NULL, NULL, "X25519"); *n = 32; EVP_PKEY_get_raw_public_key(k, pub, n); return k; }
    if (g == 19 || g == 20) { uint8_t b[200]; size_t l; k = EVP_EC_gen(curve(g)); EVP_PKEY_get_octet_string_param(k, "pub", b, 200, &l); memcpy(pub, b + 1, *n = l - 1); return k; }
    DH *d = DH_new(); BIGNUM *p = g == 2 ? BN_get_rfc2409_prime_1024(NULL) : BN_get_rfc3526_prime_2048(NULL), *w = BN_new(); BN_set_word(w, 2);
    DH_set0_pqg(d, p, NULL, w); DH_generate_key(d); *n = DH_size(d); BN_bn2binpad(DH_get0_pub_key(d), pub, *n); k = EVP_PKEY_new(); EVP_PKEY_assign_DH(k, d); return k;
}
int ike_dh_secret(void *dh, const uint8_t *t, size_t n, uint8_t *o, size_t *on)
{
    EVP_PKEY *k = dh, *peer = NULL; *on = 256;
    if (EVP_PKEY_base_id(k) == EVP_PKEY_DH)
    { DH *d = (DH *)EVP_PKEY_get0_DH(k); BIGNUM *b = BN_bin2bn(t, n, NULL); int l = n == DH_size(d) ? DH_compute_key_padded(o, b, d) : -1; BN_free(b); *on = l; return l > 0; }
    if (EVP_PKEY_base_id(k) == EVP_PKEY_X25519) peer = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, t, n);
    else { uint8_t b[200] = { 4 }; if (n > 199) return 0; memcpy(b + 1, t, n); peer = EVP_PKEY_new(); EVP_PKEY_copy_parameters(peer, k); if (EVP_PKEY_set1_encoded_public_key(peer, b, n + 1) <= 0) return 0; }
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new(k, NULL); EVP_PKEY_derive_init(c); int ok = peer && EVP_PKEY_derive_set_peer(c, peer) > 0 && EVP_PKEY_derive(c, o, on) > 0;
    EVP_PKEY_CTX_free(c); EVP_PKEY_free(peer); return ok;
}
void ike_dh_free(void *d) { EVP_PKEY_free(d); }
static int check(void *a, const uint8_t *const *certs, const size_t *sizes, int count, int kind, int hash, const void *d, size_t n, const void *sig, size_t sn)
{
    const uint8_t *p = certs[0]; X509 *x = d2i_X509(NULL, &p, sizes[0]); X509_STORE *st = X509_STORE_new(); X509_STORE_CTX *c = X509_STORE_CTX_new(); int err = 0, ok = 0, i;
    static const int all[] = { 1, 256, 384, 512 }; uint8_t der[200];
    X509_STORE_load_locations(st, ca, NULL); X509_STORE_CTX_init(c, st, x, NULL); X509_VERIFY_PARAM_set1_host(X509_STORE_CTX_get0_param(c), host, 0);
    if (X509_verify_cert(c) != 1) err = X509_STORE_CTX_get_error(c), printf("certificate: %s\n", X509_verify_cert_error_string(err));
    if (kind == IKE_ECDSA) { ECDSA_SIG *e = ECDSA_SIG_new(); uint8_t *q = der; ECDSA_SIG_set0(e, BN_bin2bn(sig, sn / 2, NULL), BN_bin2bn((uint8_t *)sig + sn / 2, sn / 2, NULL)); sn = i2d_ECDSA_SIG(e, &q); sig = der; ECDSA_SIG_free(e); }
    for (i = 0; i < 4 && !ok; i++)
    {
        if (hash && all[i] != hash) continue;
        EVP_MD_CTX *m = EVP_MD_CTX_new(); EVP_PKEY_CTX *pc; EVP_DigestVerifyInit(m, &pc, md(all[i]), NULL, X509_get0_pubkey(x));
        if (kind == IKE_RSA_PSS) EVP_PKEY_CTX_set_rsa_padding(pc, RSA_PKCS1_PSS_PADDING);
        ok = EVP_DigestVerify(m, sig, sn, d, n) == 1; EVP_MD_CTX_free(m);
        if (ok) printf("signature kind %d hash %d\n", kind, all[i]);
    }
    X509_free(x); X509_STORE_CTX_free(c); X509_STORE_free(st);
    return err ? err : ok ? 0 : -1;
}
static void snd(void *a, int port, const void *d, size_t n) { if (lose && rand() % 100 < lose) return; to.sin_port = htons(port); sendto(fd, d, n, 0, (void *)&to, sizeof to); }
static uint64_t now(void *a) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000ull + t.tv_nsec / 1000000; }
static void got(void *a, const void *p, size_t n) { const uint8_t *b = p; if (b[9] == 1 && b[(b[0] & 15) * 4] == 0) replies++; }
static uint16_t sum(const void *d, int n) { const uint8_t *b = d; uint32_t s = 0; for (int i = 0; i < n; i += 2) s += b[i] << 8 | b[i + 1]; while (s >> 16) s = (s & 65535) + (s >> 16); return htons(~s); }
int main(int c, char **v)
{
    static IKE s; static uint8_t buf[65536]; uint8_t w[512]; int n = 0, was = -1, pings = 0, want = c > 7 ? atoi(v[7]) : 5, size = c > 10 ? atoi(v[10]) : 1300, cur = 0, out = 0, sas = 0, childs = 0; socklen_t l = sizeof to;
    if (getenv("LOSE")) lose = atoi(getenv("LOSE"));
    host = v[1]; ca = v[6]; to.sin_family = AF_INET; to.sin_addr.s_addr = inet_addr(v[2]); to.sin_port = htons(500);
    fd = socket(AF_INET, SOCK_DGRAM, 0); connect(fd, (void *)&to, l); struct sockaddr_in me; getsockname(fd, (void *)&me, &l); close(fd); s.local = me.sin_addr.s_addr;
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    strcpy(s.user, v[3]); for (char *p = v[4]; *p; p++) w[n++] = *p, w[n++] = 0;
    mschap_hash(s.password_hash, w, n); s.send = snd; s.now = now; s.deliver = got; s.check = check; if (c > 9) s.ike_life = atoi(v[8]), s.child_life = atoi(v[9]);
    ike_begin(&s);
    uint64_t next = 0, end = now(0) + 40000 + 110 * want;
    while (s.state != IKE_DOWN && now(0) < end && replies < want)
    {
        if (s.state != was) printf("state %d\n", was = s.state);
        struct pollfd p = { fd, POLLIN };
        while (poll(&p, 1, 20) > 0) { struct sockaddr_in f; l = sizeof f; int r = recvfrom(fd, buf, sizeof buf, 0, (void *)&f, &l); if (lose && rand() % 100 < lose) continue; if (r > 0) ike_input(&s, ntohs(f.sin_port), buf, r); }
        ike_tick(&s);
        if (s.state == IKE_UP) { if (s.cur != cur) cur = s.cur, sas++; if (s.out != out) out = s.out, childs++; }
        if (s.state == IKE_UP && now(0) > next)
        {
            uint8_t q[1400] = { 0x45, 0, size >> 8, size, 0, ++pings, 0, 0, 64, 1 }; uint32_t t = inet_addr(v[5]);
            memcpy(q + 12, &s.address, 4); memcpy(q + 16, &t, 4); *(uint16_t *)(q + 10) = sum(q, 20); q[20] = 8; q[27] = pings; *(uint16_t *)(q + 22) = sum(q + 20, size - 20);
            ike_output(&s, q, size); next = now(0) + 100;
        }
    }
    struct in_addr a = { s.address }, d = { s.dns[0] };
    printf("state %d error %d cert %d address %s", s.state, s.error, s.cert_error, inet_ntoa(a)); printf(" dns %s ranges %d ike %d/%d prf %d integ %d group %d esp %d/%d integ %d\npings %d replies %d, new IKE keys %d, new packet keys %d\n", inet_ntoa(d), s.ranges,
        s.sa[s.cur].suite.encr, s.sa[s.cur].suite.key * 8, s.sa[s.cur].suite.prf, s.sa[s.cur].suite.integ, s.sa[s.cur].suite.group, s.child[s.out].suite.encr, s.child[s.out].suite.key * 8, s.child[s.out].suite.integ, pings, replies, sas, childs);
    ike_end(&s); return !(replies >= want);
}
