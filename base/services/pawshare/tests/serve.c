/* PROJECT: PawOS sharing. LICENSE: GPL-2.0-or-later. PURPOSE: serve FOLDER PORT, on Linux, for tests only */
#include "folder.h"
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <sys/random.h>
#include <sys/socket.h>
static int s_in(void *me, void *to, size_t n) { return n && recv(*(int *)me, to, n, MSG_WAITALL) != (ssize_t)n; }
static int s_out(void *me, const void *p, size_t n) { return send(*(int *)me, p, n, MSG_NOSIGNAL) != (ssize_t)n; }
static void s_random(void *me, void *to, size_t n) { if (getrandom(to, n, 0) < 0) abort(); }
static uint64_t s_now(void *me) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return when(t); }
#ifdef PS_FUZZ
/* Writes down what a real client says, as food for the fuzzer */
static FILE *diary;
static void heard(const uint8_t *p, size_t n) { uint8_t h[4] = { 0, n >> 16, n >> 8, n }; if (n < 5000) { fwrite(h, 1, 4, diary); fwrite(p, 1, n, diary); fflush(diary); } }
#endif
int main(int c, char **v) {
    static const ps_host host = { s_in, s_out, s_random, s_now, FILE_SIDE };
    ps_config config = { &host, "PawOS test guid", { 'P', 'A', 'W', 'T', 'E', 'S', 'T' } };
    int l = socket(AF_INET, SOCK_STREAM, 0), one = 1, fd; struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(atoi(v[2])), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    Folder = v[1]; setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, 4); signal(SIGCHLD, SIG_IGN);
    if (bind(l, (void *)&a, sizeof(a)) || listen(l, 9)) return 1;
    while ((fd = accept(l, 0, 0)) >= 0) { if (!fork()) { close(l); setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, 4); 
#ifdef PS_FUZZ
        char name[99]; sprintf(name, "%s/%d", getenv("DIARY"), getpid()); diary = fopen(name, "wb"); ps_heard = heard;
#endif
        ps_serve(&config, &fd); exit(0); } close(fd); }
    return 0;
}
