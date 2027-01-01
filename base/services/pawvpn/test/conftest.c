/* wgconf.c with good and bad files */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <arpa/inet.h>
#include "../wgconf.h"
#define K "yAnz5TF+lXXJte14tji3zlMNq+hd2rYUIgJBgB3fBmk="
static int bad;
static void check(const char *what, int ok) { printf("%s: %s\n", ok ? "ok" : "WRONG", what); bad += !ok; }
int main(void)
{
    WG_CONF c; char out[4096]; int i;
    const char *good = "\xEF\xBB\xBF# from the provider\r\n[Interface]\r\nPrivateKey = " K "\r\nAddress = fd00::2/64, 10.2.0.2/24\r\nDNS=10.2.0.1, example.com\r\nMTU = 1380\r\nPostUp = format c:\r\n\r\n"
        "[Peer] # one\r\n publickey=" K "\r\nPresharedKey = " K "\r\nAllowedIPs = 0.0.0.0/0, ::/0\r\nEndpoint = vpn.example.com:51820\r\nPersistentKeepalive = 25\r\n[peer]\nPublicKey=" K "\nAllowedIPs=\n";
    check("a file with everything", wg_conf_read(&c, good) == 0 && c.peers == 2 && c.address == inet_addr("10.2.0.2") && c.mask == inet_addr("255.255.255.0")
        && c.dns_count == 1 && c.dns[0] == inet_addr("10.2.0.1") && c.mtu == 1380 && c.skipped_v6 && !strcmp(c.peer[0].host, "vpn.example.com") && c.peer[0].port == 51820
        && c.peer[0].keepalive == 25 && c.peer[0].allowed_count == 1 && !c.peer[0].allowed[0].mask && c.secret[0] == 0xc8 && c.secret[31] == 0x69 && !c.peer[1].host[0]);
    wg_conf_redact(out, good);
    check("no keys in what is shown", !strstr(out, "PrivateKey") && !strstr(out, "Preshared") && strstr(out, "publickey=" K) && strstr(out, "Endpoint"));
    const char *wrong[] = { "[Interface]\nPrivateKey=abc\n", "x=1\n", "[Interface]\nAddress=10.0.0.300/24\n", "[Interface]\nAddress=10.0.0.3/33\n", "[Peer]\nEndpoint=host\n",
        "[Peer]\nEndpoint=[::1]:5\n", "[Peer]\nEndpoint=host:0\n", "[Peer]\nEndpoint=host:99999\n", "[Interface]\nnonsense\n", "[Peer]\nAllowedIPs=1.2.3/8\n", "", "[Interface]\nPrivateKey=" K "\n", "[Interface]\nMTU=\n" };
    for (i = 0; i < 13; i++) { snprintf(out, 99, "refuses wrong file %d", i + 1); check(out, wg_conf_read(&c, wrong[i]) != 0); }
    srand(1);
    for (i = 0; i < 200000; i++) { size_t n = strlen(good), j; char *t = malloc(n + 1); memcpy(t, good, n + 1); for (j = rand() % 5; j; j--) t[rand() % n] = rand() % 3 ? rand() : "\n=,/:.# "[rand() % 8]; if (!(rand() % 4)) t[rand() % n] = 0;
        char *o = malloc(strlen(t) + 1); wg_conf_read(&c, t); wg_conf_redact(o, t); free(o); free(t); }
    check("200000 damaged files without a crash", 1);
    return bad;
}
