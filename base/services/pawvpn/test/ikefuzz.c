/* Damaged data for everything that reads what a server sends: gcc -fsanitize=address,undefined ikefuzz.c ../mschap.c -lcrypto */
#define main other_main
#include "ike_linux.c"
#undef main
#include "../ikev2.c"
static int yes(void *a, const uint8_t *const *c, const size_t *z, int n, int k, int h, const void *d, size_t s, const void *g, size_t l) { uint8_t x = 0; for (size_t i = 0; i < l; i++) x ^= ((uint8_t *)g)[i]; for (int j = 0; j < n; j++) for (size_t i = 0; i < z[j]; i++) x ^= c[j][i]; return x == 77; }
static void none(void *a, int p, const void *d, size_t n) { }
int main(int c, char **v)
{
    static IKE s, start; int rounds = atoi(v[1]), i, j, k; srand(atoi(v[2]));
    for (i = 0; i < rounds; i++)
    {
        CHAIN ch; uint8_t *m, b[300], spi[8] = { 1, 2, 3, 4, 5, 6, 7, 8 }; MESSAGE g; int what = rand() % 6;
        if (!(i % 50)) { memset(&s, 0, sizeof s); strcpy(s.user, "anna"); s.send = none; s.now = now; s.deliver = (void (*)(void *, const void *, size_t))got; s.check = yes; if (i % 1000) s = start; else { ike_begin(&s); start = s; start.dh = NULL; } }
        for (j = 0; j < 300; j++) b[j] = rand();
        clear(&ch);
        for (k = rand() % 6; k >= 0; k--) switch (rand() % 14)
        {
            case 0: offer(&ch, rand() & 1, spi, rand() & 1 ? 8 : 4, rand() & 1 ? 19 : 0); break;
            case 1: key_exchange(&ch, 19, b, 64); break;
            case 2: payload(&ch, P_NONCE, b, 32); break;
            case 3: notify(&ch, rand() & 1 ? N_COOKIE : N_INVALID_KE, "\0\16", 2); break;
            case 4: payload(&ch, P_IDR, b, 12); break;
            case 5: b[0] = 4; payload(&ch, P_CERT, b, 200); break;
            case 6: b[0] = 14; b[4] = rand() % 20; memcpy(b + 5, "\x30\x0A\x06\x08\x2A\x86\x48\xCE\x3D\4\3\2\x30\x44\2\x20", 16); payload(&ch, P_AUTH, b, 90); break;
            case 7: b[0] = 1; b[2] = 0; b[3] = rand() % 80; b[4] = rand() & 1 ? 26 : 1; b[5] = 1 + rand() % 4; b[9] = 16; payload(&ch, P_EAP, b, 70); break;
            case 8: payload(&ch, P_CONFIG, "\2\0\0\0\0\1\0\4\12\1\1\1\0\3\0\4\12\1\1\2", 20); break;
            case 9: range(&ch, P_TSI); range(&ch, P_TSR); break;
            case 10: payload(&ch, P_DELETE, "\3\4\0\1\1\2\3\4", 8); break;
            case 11: notify(&ch, N_NAT_SOURCE, b, 20); break;
            case 12: { uint8_t r[8] = { 3, 4, N_REKEY >> 8, N_REKEY & 255, 1, 2, 3, 4 }; payload(&ch, P_NOTIFY, r, 8); break; }
            case 13: payload(&ch, P_CERTREQ, b, 30); break;
        }
        for (k = rand() % 4; k && ch.size; k--) ch.data[rand() % ch.size] = rand() % 3 ? rand() : rand() & 1 ? 0 : 255;
        if (!(rand() % 5) && ch.size) ch.size = rand() % ch.size;
        m = malloc(ch.size + HEADER + 1);                     /* exactly as long, so that reading past it shows */
        if (!what)
        {
            memset(m, 0, HEADER); memcpy(m, s.sa[0].spi_i, 8); m[8] = 1; m[16] = ch.first; m[17] = 32; m[18] = X_HELLO; m[19] = F_ANSWER; put32(m + 24, HEADER + ch.size); memcpy(m + HEADER, ch.data, ch.size);
            uint8_t *e = realloc(m, HEADER + ch.size); ike_input(&s, 500, e, HEADER + ch.size); free(e);
        }
        else
        {
            uint8_t *e = realloc(m, ch.size + !ch.size); memcpy(e, ch.data, ch.size);
            if (read_message(&g, ch.first, e, ch.size))
            {
                s.sa[0].used = s.sa[0].mine = 1; if (!s.sa[0].suite.prf) s.sa[0].suite = (IKE_SUITE){ ENCR_GCM, 32, 256, 0, 16, 0, 19 };
                if (what < 3) { s.state = IKE_LOGIN; s.login = rand() % 4; s.chap.answered = rand() & 1; login_in(&s, &g); }
                else { s.state = IKE_UP; s.child[0].used = 1; s.child[0].spi_out = 0x04030201; s.sa[0].used = 1;
                    if (what == 3) new_keys_asked(&s, 0, &g); else if (what == 4) info_asked(&s, 0, &g); else { s.group = 19; if (!s.dh) s.dh = ike_dh_new(19, b, &(size_t){ 0 }); new_keys_answer(&s, rand() & 1 ? ASK_SA : ASK_CHILD, &g); } s.sa[1].used = 0; s.cur = 0; s.asking = 0; }
            }
            free(e);
        }
        if (s.state == IKE_DOWN) s.state = IKE_HELLO;
    }
    puts("done"); return 0;
}
