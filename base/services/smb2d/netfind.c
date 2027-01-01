/*
 * PROJECT:     PawOS network files service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Finds computers that share files on the home network
 *
 * A home network has nobody who keeps a list of names, so everybody is asked,
 * in every way that servers understand:
 *   mDNS          Linux, NAS boxes, Macs (RFC 6762), Windows 10 and later
 *   LLMNR         Windows since Vista (RFC 4795)
 *   NetBIOS       old Windows and Samba (RFC 1002)
 *   WS-Discovery  what Windows' own Network folder uses, and "wsdd" on Linux
 * Anybody on the network can answer. A password only goes to a server in a
 * form that is useless without knowing it already, and smbfs.c hangs up on one
 * that can't prove it knows the password too.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
typedef SOCKET sock;
#define strcasecmp      _stricmp
#define strncasecmp     _strnicmp
#define close_sock      closesocket
#define would_block()   (WSAGetLastError() == WSAEWOULDBLOCK)
static CRITICAL_SECTION cache_lock;
#define lock_init()     InitializeCriticalSection(&cache_lock)
#define lock()          EnterCriticalSection(&cache_lock)
#define unlock()        LeaveCriticalSection(&cache_lock)
#define now_ms()        ((uint64_t)GetTickCount64())
#else
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
typedef int sock;
#define INVALID_SOCKET  (-1)
#define close_sock      close
#define ioctlsocket     ioctl
#define would_block()   (errno == EINPROGRESS)
static pthread_mutex_t cache_lock = PTHREAD_MUTEX_INITIALIZER;
#define lock_init()
#define lock()          pthread_mutex_lock(&cache_lock)
#define unlock()        pthread_mutex_unlock(&cache_lock)
static uint64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
#endif

#include "netfind.h"

#define MAX_NETS        8
#define CACHE_SIZE      64
#define CACHE_MS        (5 * 60 * 1000)

/* ---- names we heard ---- */

static struct {
    char name[64];
    char address[16];
    uint64_t when;
} cache[CACHE_SIZE];

static void remember(const char *name, const char *address)
{
    int i, oldest = 0;

    if (!name[0] || strlen(name) >= sizeof(cache[0].name))
        return;
    lock();
    for (i = 0; i < CACHE_SIZE; i++) {
        if (!strcasecmp(cache[i].name, name)) {
            oldest = i;
            break;
        }
        if (cache[i].when < cache[oldest].when)
            oldest = i;
    }
    strcpy(cache[oldest].name, name);
    snprintf(cache[oldest].address, sizeof(cache[0].address), "%s", address);
    cache[oldest].when = now_ms();
    unlock();
}

static int recall(const char *name, char *address, size_t size)
{
    int i, found = 0;

    lock();
    for (i = 0; i < CACHE_SIZE; i++) {
        if (cache[i].name[0] && !strcasecmp(cache[i].name, name) &&
            now_ms() - cache[i].when < CACHE_MS) {
            snprintf(address, size, "%s", cache[i].address);
            found = 1;
        }
    }
    unlock();
    return found;
}

/* ---- the networks this PC is on ---- */

static int my_addresses(uint32_t *list, uint32_t *everyone, int max)
{
    int n = 0;
#ifdef _WIN32
    ULONG size = 0, i;
    MIB_IPADDRTABLE *t;

    if (GetIpAddrTable(NULL, &size, FALSE) != ERROR_INSUFFICIENT_BUFFER)
        return 0;
    t = malloc(size);
    if (t && GetIpAddrTable(t, &size, FALSE) == NO_ERROR) {
        for (i = 0; i < t->dwNumEntries && n < max; i++) {
            uint32_t a = t->table[i].dwAddr;
            if (a && (ntohl(a) >> 24) != 127) {
                everyone[n] = a | ~t->table[i].dwMask;
                list[n++] = a;
            }
        }
    }
    free(t);
#else
    struct ifaddrs *all, *a;

    if (getifaddrs(&all))
        return 0;
    for (a = all; a && n < max; a = a->ifa_next) {
        if (a->ifa_addr && a->ifa_addr->sa_family == AF_INET &&
            (a->ifa_flags & IFF_UP) &&
            !(a->ifa_flags & IFF_LOOPBACK) && a->ifa_netmask) {
            list[n] = ((struct sockaddr_in *)a->ifa_addr)->sin_addr.s_addr;
            everyone[n] = list[n] |
                ~((struct sockaddr_in *)a->ifa_netmask)->sin_addr.s_addr;
            n++;
        }
    }
    freeifaddrs(all);
#endif
    return n;
}

typedef struct {
    sock s[MAX_NETS];
    uint32_t mine[MAX_NETS];
    uint32_t everyone[MAX_NETS];    /* the network's broadcast address */
    int n;
} asker;

static void asker_open(asker *a)
{
    uint32_t list[MAX_NETS], everyone[MAX_NETS];
    int i, n = my_addresses(list, everyone, MAX_NETS);

    a->n = 0;
    for (i = 0; i < n; i++) {
        struct sockaddr_in me;
        sock s = socket(AF_INET, SOCK_DGRAM, 0);
        int on = 1;

        if (s == INVALID_SOCKET)
            continue;
        memset(&me, 0, sizeof(me));
        me.sin_family = AF_INET;
        me.sin_addr.s_addr = list[i];
        setsockopt(s, SOL_SOCKET, SO_BROADCAST, (char *)&on, sizeof(on));
        setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, (char *)&list[i],
                   sizeof(list[i]));
        if (bind(s, (struct sockaddr *)&me, sizeof(me))) {
            close_sock(s);
            continue;
        }
        a->mine[a->n] = list[i];
        a->everyone[a->n] = everyone[i];
        a->s[a->n++] = s;
    }
}

static void asker_close(asker *a)
{
    while (a->n)
        close_sock(a->s[--a->n]);
}

/* group NULL: everybody on the network */
static void ask(asker *a, const char *group, int port, const void *data,
                size_t size)
{
    struct sockaddr_in to;
    int i;

    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons((uint16_t)port);
    for (i = 0; i < a->n; i++) {
        to.sin_addr.s_addr = group ? inet_addr(group) : a->everyone[i];
        sendto(a->s[i], data, (int)size, 0, (struct sockaddr *)&to, sizeof(to));
    }
}

/* The next answer until `end`. 0 = time is up. */
static int answer(asker *a, uint64_t end, void *data, int room,
                  struct sockaddr_in *from)
{
    for (;;) {
        uint64_t now = now_ms();
        struct timeval t;
        sock top = 0;
        fd_set set;
        int i;

        if (now >= end || !a->n)
            return 0;
        t.tv_sec = (long)((end - now) / 1000);
        t.tv_usec = (long)((end - now) % 1000 * 1000);
        FD_ZERO(&set);
        for (i = 0; i < a->n; i++) {
            FD_SET(a->s[i], &set);
            if (a->s[i] > top)
                top = a->s[i];
        }
        if (select((int)top + 1, &set, NULL, NULL, &t) <= 0)
            return 0;
        for (i = 0; i < a->n; i++) {
            socklen_t size = sizeof(*from);
            int n;
            if (!FD_ISSET(a->s[i], &set))
                continue;
            n = recvfrom(a->s[i], data, room, 0, (struct sockaddr *)from,
                         &size);
            if (n > 0)
                return n;
        }
    }
}

/* ---- DNS packets, for mDNS and LLMNR ---- */

static size_t dns_question(uint8_t *p, uint16_t id, const char *name, int type,
                           int unicast)
{
    size_t at = 12;

    memset(p, 0, 12);
    p[0] = (uint8_t)(id >> 8);
    p[1] = (uint8_t)id;
    p[5] = 1;
    while (*name) {
        size_t n = strcspn(name, ".");
        if (!n || n > 63 || at + n > 250)
            return 0;
        p[at++] = (uint8_t)n;
        memcpy(p + at, name, n);
        at += n;
        name += n;
        if (*name)
            name++;
    }
    p[at++] = 0;
    p[at++] = 0;
    p[at++] = (uint8_t)type;
    p[at++] = unicast ? 0x80 : 0;   /* "answer me, not everybody" */
    p[at++] = 1;
    return at;
}

/* Reads a name at `at`, returns where it ends or -1 */
static int dns_name(const uint8_t *p, int size, int at, char *name, int room)
{
    int end = -1, used = 0, jumps = 0;

    for (;;) {
        int n;
        if (at >= size)
            return -1;
        n = p[at];
        if ((n & 0xC0) == 0xC0) {
            if (at + 1 >= size || ++jumps > 20)
                return -1;
            if (end < 0)
                end = at + 2;
            at = (n & 0x3F) << 8 | p[at + 1];
            continue;
        }
        if (n & 0xC0)
            return -1;
        at++;
        if (!n)
            break;
        if (at + n > size || used + n + 2 > room)
            return -1;
        if (used)
            name[used++] = '.';
        memcpy(name + used, p + at, n);
        used += n;
        at += n;
    }
    name[used] = 0;
    return end < 0 ? at : end;
}

typedef void (*dns_record)(void *arg, const char *name, int type,
                           const uint8_t *p, int size, int at, int length);

static void dns_read(const uint8_t *p, int size, dns_record found, void *arg)
{
    int questions, records, at = 12;
    char name[256];

    if (size < 12 || !(p[2] & 0x80))
        return;
    questions = p[4] << 8 | p[5];
    records = (p[6] << 8 | p[7]) + (p[8] << 8 | p[9]) + (p[10] << 8 | p[11]);
    while (questions-- > 0) {
        at = dns_name(p, size, at, name, sizeof(name));
        if (at < 0)
            return;
        at += 4;
    }
    while (records-- > 0) {
        int type, length;
        at = dns_name(p, size, at, name, sizeof(name));
        if (at < 0 || at + 10 > size)
            return;
        type = p[at] << 8 | p[at + 1];
        length = p[at + 8] << 8 | p[at + 9];
        at += 10;
        if (at + length > size)
            return;
        found(arg, name, type, p, size, at, length);
        at += length;
    }
}

/* ---- one computer by its name ---- */

typedef struct {
    const char *name, *local;
    char address[16];
} wanted;

static void want_a(void *arg, const char *name, int type, const uint8_t *p,
                   int size, int at, int length)
{
    wanted *w = arg;

    (void)size;
    if (type == 1 && length == 4 && !w->address[0] &&
        (!strcasecmp(name, w->name) || !strcasecmp(name, w->local)))
        snprintf(w->address, sizeof(w->address), "%u.%u.%u.%u", p[at],
                 p[at + 1], p[at + 2], p[at + 3]);
}

static size_t netbios_question(uint8_t *p, uint16_t id, const char *name)
{
    size_t i, n = strlen(name);

    if (n > 15)
        return 0;
    memset(p, 0, 50);
    p[0] = (uint8_t)(id >> 8);
    p[1] = (uint8_t)id;
    p[2] = 0x01;                    /* wants recursion, broadcast */
    p[3] = 0x10;
    p[5] = 1;
    p[12] = 32;
    for (i = 0; i < 16; i++) {
        uint8_t c = i < n ? (uint8_t)name[i] : ' ';
        if (c >= 'a' && c <= 'z')
            c -= 32;
        if (i == 15)
            c = 0x20;               /* the part of it that shares files */
        p[13 + i * 2] = 'A' + (c >> 4);
        p[14 + i * 2] = 'A' + (c & 15);
    }
    p[47] = 0x20;
    p[49] = 1;
    return 50;
}

static int ask_around(const char *name, char *address, size_t size)
{
    uint8_t mdns[300], llmnr[300], nb[60], in[1500];
    size_t mdns_size, llmnr_size, nb_size;
    char local[80], plain[64];
    struct sockaddr_in from;
    uint64_t end;
    wanted w;
    asker a;
    int n, i;

    snprintf(plain, sizeof(plain), "%s", name);
    n = (int)strlen(plain);
    if (n > 6 && !strcasecmp(plain + n - 6, ".local"))
        plain[n - 6] = 0;
    if (strchr(plain, '.') || strlen(name) >= sizeof(plain))
        return 0;
    snprintf(local, sizeof(local), "%s.local", plain);

    mdns_size = dns_question(mdns, 0x5041, local, 1, 1);
    llmnr_size = dns_question(llmnr, 0x5057, plain, 1, 0);
    nb_size = netbios_question(nb, 0x5058, plain);
    memset(&w, 0, sizeof(w));
    w.name = plain;
    w.local = local;

    asker_open(&a);
    for (i = 0; i < 2 && !w.address[0]; i++) {
        if (mdns_size)
            ask(&a, "224.0.0.251", 5353, mdns, mdns_size);
        if (llmnr_size)
            ask(&a, "224.0.0.252", 5355, llmnr, llmnr_size);
        if (nb_size)
            ask(&a, NULL, 137, nb, nb_size);
        end = now_ms() + (i ? 900 : 400);
        while (!w.address[0] &&
               (n = answer(&a, end, in, sizeof(in), &from)) > 0) {
            if (n >= 62 && in[0] == 0x50 && in[1] == 0x58 &&
                (in[2] & 0x80) && !(in[3] & 15)) {
                /* NetBIOS: its name, 10 bytes, 2 bytes, the address */
                if (!memcmp(in + 12, nb + 12, 34))
                    snprintf(w.address, sizeof(w.address), "%u.%u.%u.%u",
                             in[58], in[59], in[60], in[61]);
            } else {
                dns_read(in, n, want_a, &w);
            }
        }
    }
    asker_close(&a);
    if (!w.address[0])
        return 0;
    snprintf(address, size, "%s", w.address);
    return 1;
}

static int ask_dns(const char *name, char *address, size_t size)
{
    struct addrinfo hints, *all, *i;
    int ok = 0;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(name, NULL, &hints, &all))
        return 0;
    for (i = all; i && !ok; i = i->ai_next) {
        if (i->ai_family == AF_INET) {
            snprintf(address, size, "%s",
                     inet_ntoa(((struct sockaddr_in *)i->ai_addr)->sin_addr));
            ok = 1;
        }
    }
    freeaddrinfo(all);
    return ok;
}

int net_find_server(const char *name, char *address, size_t size)
{
    int ok;

    if (inet_addr(name) != INADDR_NONE) {
        snprintf(address, size, "%s", name);
        return 1;
    }
    if (recall(name, address, size))
        return 1;
    /* A name with dots belongs to somebody on the internet or to a company.
     * One without is somebody at home; providers like to answer those with
     * their own page, so DNS comes last. */
    ok = strchr(name, '.') &&
         !(strlen(name) > 6 && !strcasecmp(name + strlen(name) - 6, ".local"))
         ? ask_dns(name, address, size)
         : ask_around(name, address, size) || ask_dns(name, address, size);
    if (ok)
        remember(name, address);
    return ok;
}

/* ---- everybody who shares files ---- */

static net_server *add(net_server *list, int max, int *n, const char *address)
{
    int i;

    for (i = 0; i < *n; i++) {
        if (!strcmp(list[i].address, address))
            return &list[i];
    }
    if (*n == max)
        return NULL;
    memset(&list[*n], 0, sizeof(*list));
    snprintf(list[*n].address, sizeof(list->address), "%s", address);
    return &list[(*n)++];
}

/* Something that can stand behind \\ */
static int good_name(const char *name)
{
    size_t n = strlen(name);

    return n > 0 && n < 64 && !strpbrk(name, "\\/:*?\"<>|. \t\r\n&;=,[]+'") &&
           strspn(name, "0123456789") != n;
}

typedef struct {
    char host[256], about[256];
} smb_offer;

static void offer_record(void *arg, const char *name, int type,
                         const uint8_t *p, int size, int at, int length)
{
    static const char tail[] = "._smb._tcp.local";
    size_t n = strlen(name);
    smb_offer *o = arg;

    if (type == 33 && length > 6 && n > sizeof(tail) - 1 &&
        !strcasecmp(name + n - (sizeof(tail) - 1), tail)) {
        snprintf(o->about, sizeof(o->about), "%.*s",
                 (int)(n - (sizeof(tail) - 1)), name);
        if (dns_name(p, size, at + 6, o->host, sizeof(o->host)) < 0)
            o->host[0] = 0;
    } else if (type == 12 && !strcasecmp(name, tail + 1) && !o->about[0]) {
        if (dns_name(p, size, at, o->about, sizeof(o->about)) < 0) {
            o->about[0] = 0;
        } else {
            n = strlen(o->about);
            if (n > sizeof(tail) - 1)
                o->about[n - (sizeof(tail) - 1)] = 0;
        }
    }
}

static const char probe[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
    "<soap:Envelope xmlns:soap=\"http://www.w3.org/2003/05/soap-envelope\" "
    "xmlns:wsa=\"http://schemas.xmlsoap.org/ws/2004/08/addressing\" "
    "xmlns:wsd=\"http://schemas.xmlsoap.org/ws/2005/04/discovery\" "
    "xmlns:wsdp=\"http://schemas.xmlsoap.org/ws/2006/02/devprof\">"
    "<soap:Header>"
    "<wsa:To>urn:schemas-xmlsoap-org:ws:2005:04:discovery</wsa:To>"
    "<wsa:Action>http://schemas.xmlsoap.org/ws/2005/04/discovery/Probe"
    "</wsa:Action><wsa:MessageID>urn:uuid:%s</wsa:MessageID></soap:Header>"
    "<soap:Body><wsd:Probe><wsd:Types>wsdp:Device</wsd:Types></wsd:Probe>"
    "</soap:Body></soap:Envelope>";

static const char get[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
    "<soap:Envelope xmlns:soap=\"http://www.w3.org/2003/05/soap-envelope\" "
    "xmlns:wsa=\"http://schemas.xmlsoap.org/ws/2004/08/addressing\">"
    "<soap:Header><wsa:To>%s</wsa:To>"
    "<wsa:Action>http://schemas.xmlsoap.org/ws/2004/09/transfer/Get"
    "</wsa:Action><wsa:MessageID>urn:uuid:%s</wsa:MessageID>"
    "<wsa:ReplyTo><wsa:Address>http://schemas.xmlsoap.org/ws/2004/08/"
    "addressing/role/anonymous</wsa:Address></wsa:ReplyTo></soap:Header>"
    "<soap:Body></soap:Body></soap:Envelope>";

/* What stands in <something:tag ...>here</something:tag> */
static int xml_text(const char *xml, const char *tag, char *text, size_t room)
{
    size_t n = strlen(tag), used = 0;
    const char *p = xml;

    while ((p = strstr(p, tag)) != NULL) {
        if (p > xml && (p[-1] == ':' || p[-1] == '<') &&
            (p[n] == '>' || p[n] == ' ')) {
            const char *q = p - 1;
            while (q > xml && *q != '<' && *q != '>')
                q--;
            if (*q == '<' && q[1] != '/') {
                p = strchr(p, '>');
                if (!p)
                    return 0;
                p++;
                while (*p == ' ' || *p == '\r' || *p == '\n' || *p == '\t')
                    p++;
                while (*p && *p != '<' && used + 1 < room)
                    text[used++] = *p++;
                while (used && (uint8_t)text[used - 1] <= ' ')
                    used--;
                text[used] = 0;
                return used > 0;
            }
        }
        p += n;
    }
    return 0;
}

static void make_uuid(char *text)
{
    static unsigned count;
    unsigned a = (unsigned)now_ms(), b = ++count;

    sprintf(text, "%08x-0000-4000-8000-%012x", a, b);
}

/* Asks one device for its name. Only the address that answered is contacted,
 * whatever address the answer names. */
static int ask_device(const char *address, int port, const char *path,
                      const char *id, char *computer, size_t room)
{
    struct sockaddr_in to;
    char body[1200], out[1700], uuid[40], *in;
    int n = 0, size, got = 0;
    unsigned long on = 1;
    uint64_t end = now_ms() + 1000;
    fd_set set;
    struct timeval t;
    sock s = socket(AF_INET, SOCK_STREAM, 0);

    if (s == INVALID_SOCKET)
        return 0;
    in = malloc(16385);
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons((uint16_t)port);
    to.sin_addr.s_addr = inet_addr(address);
    ioctlsocket(s, FIONBIO, &on);
    if (!in || (connect(s, (struct sockaddr *)&to, sizeof(to)) &&
                !would_block()))
        goto out;
    FD_ZERO(&set);
    FD_SET(s, &set);
    t.tv_sec = 0;
    t.tv_usec = 700000;
    if (select((int)s + 1, NULL, &set, NULL, &t) <= 0)
        goto out;
    make_uuid(uuid);
    size = snprintf(body, sizeof(body), get, id, uuid);
    size = snprintf(out, sizeof(out),
                    "POST %s HTTP/1.1\r\nHost: %s:%d\r\n"
                    "Content-Type: application/soap+xml\r\n"
                    "Content-Length: %d\r\nConnection: close\r\n\r\n%s",
                    path, address, port, size, body);
    if (size >= (int)sizeof(out) || send(s, out, size, 0) != size)
        goto out;
    while (got < 16384 && now_ms() < end) {
        FD_ZERO(&set);
        FD_SET(s, &set);
        t.tv_sec = 0;
        t.tv_usec = 700000;
        if (select((int)s + 1, &set, NULL, NULL, &t) <= 0)
            break;
        n = recv(s, in + got, 16384 - got, 0);
        if (n <= 0)
            break;
        got += n;
        in[got] = 0;
        if (strstr(in, "Envelope>") && strstr(in, "Computer>"))
            break;
    }
    in[got] = 0;
    n = xml_text(in, "Computer", computer, room);
out:
    free(in);
    close_sock(s);
    return n > 0;
}

int net_list_servers(net_server *list, int max, int wait_ms)
{
    struct {
        char address[16], id[80], path[128];
        int port;
    } devices[32];
    char xml[1200], uuid[40];
    struct sockaddr_in from;
    uint8_t question[300], *in = malloc(8193);
    size_t question_size;
    uint64_t start = now_ms(), end = start + wait_ms;
    int n = 0, count = 0, i, size, again = 0;
    asker a;

    if (!in)
        return 0;
    question_size = dns_question(question, 0, "_smb._tcp.local", 12, 1);
    asker_open(&a);
    make_uuid(uuid);
    snprintf(xml, sizeof(xml), probe, uuid);
    ask(&a, "224.0.0.251", 5353, question, question_size);
    ask(&a, "239.255.255.250", 3702, xml, strlen(xml));
    for (;;) {
        const char *address;
        /* Packets get lost, on Wi-Fi above all: ask twice */
        size = answer(&a, again ? end : start + wait_ms / 3, in, 8192, &from);
        if (size <= 0) {
            if (again++ || now_ms() >= end)
                break;
            ask(&a, "224.0.0.251", 5353, question, question_size);
            ask(&a, "239.255.255.250", 3702, xml, strlen(xml));
            continue;
        }
        for (i = 0; i < a.n && a.mine[i] != from.sin_addr.s_addr; i++)
            ;
        if (i < a.n)
            continue;               /* that's us */
        in[size] = 0;
        address = inet_ntoa(from.sin_addr);
        if (in[0] == '<') {
            char where[512], *p;
            if (!strstr((char *)in, "ProbeMatches") || count == 32)
                continue;
            for (i = 0; i < count && strcmp(devices[i].address, address); i++)
                ;
            /* Printers and TVs answer too, computers say so */
            if (i < count || !strstr((char *)in, "Computer") ||
                !xml_text((char *)in, "Address", devices[count].id,
                          sizeof(devices[0].id)))
                continue;
            /* Most leave out where to ask for more. It's always there: */
            if (!xml_text((char *)in, "XAddrs", where, sizeof(where)) ||
                !strstr(where, "http://")) {
                p = strrchr(devices[count].id, ':');
                snprintf(where, sizeof(where), "http://%s:5357/%s", address,
                         p ? p + 1 : devices[count].id);
            }
            p = strstr(where, "http://");
            p += 7;
            p[strcspn(p, " ")] = 0;
            strcpy(devices[count].address, address);
            snprintf(devices[count].path, sizeof(devices[0].path), "%s",
                     strchr(p, '/') ? strchr(p, '/') : "/");
            p[strcspn(p, "/")] = 0;
            devices[count].port = strrchr(p, ':') ? atoi(strrchr(p, ':') + 1)
                                                  : 80;
            count++;
        } else if (from.sin_port == htons(5353)) {
            smb_offer o;
            net_server *s;

            memset(&o, 0, sizeof(o));
            dns_read(in, size, offer_record, &o);
            if (!o.about[0] && !o.host[0])
                continue;
            s = add(list, max, &n, address);
            if (!s)
                continue;
            o.host[strcspn(o.host, ".")] = 0;
            if (good_name(o.host))
                snprintf(s->name, sizeof(s->name), "%s", o.host);
            else if (good_name(o.about))
                snprintf(s->name, sizeof(s->name), "%s", o.about);
            snprintf(s->about, sizeof(s->about), "%s", o.about);
        }
    }
    asker_close(&a);
    free(in);

    for (i = 0; i < count; i++) {
        char computer[128];
        net_server *s;

        if (!ask_device(devices[i].address, devices[i].port, devices[i].path,
                        devices[i].id, computer, sizeof(computer)))
            continue;
        computer[strcspn(computer, "/\\")] = 0;     /* NAS/Workgroup:HOME */
        s = add(list, max, &n, devices[i].address);
        if (s && good_name(computer))
            snprintf(s->name, sizeof(s->name), "%s", computer);
    }
    for (i = 0; i < n; i++) {
        if (!list[i].name[0])
            strcpy(list[i].name, list[i].address);
        else
            remember(list[i].name, list[i].address);
        if (!strcasecmp(list[i].about, list[i].name))
            list[i].about[0] = 0;
    }
    return n;
}

void net_init(void)
{
    lock_init();
}
