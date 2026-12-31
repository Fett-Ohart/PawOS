/*
 * PROJECT:     PawOS network files service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Runs smbfs.c on Linux against a Samba test server.
 *              run_smbfs_test.sh starts the server and this.
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "../smbfs.h"

#define OWNER 1
#define GUEST 2
#define WRONG 3
#define SRV "PAWNAS"

static int bad, good;
static uint16_t port;
static const char *pid_file = "/run/samba/smbd.pid";

/* Kills the server's workers, not the server: every line drops */
static void drop_lines(void)
{
    char cmd[300];
    snprintf(cmd, sizeof(cmd), "pkill -P $(cat %s) -f 'smbd: client'; sleep 1",
             pid_file);
    if (system(cmd))
        printf("      (nothing to drop)\n");
}

#define CHECK(what, cond) do { \
    if (cond) { good++; printf("ok    %s\n", what); } \
    else { bad++; printf("FAIL  %s (line %d)\n", what, __LINE__); } } while (0)
#define IS(what, expr, want) do { nts s_ = (expr); \
    if (s_ == (want)) { good++; printf("ok    %s\n", what); } \
    else { bad++; printf("FAIL  %s: %08x, not %08x (line %d)\n", what, s_, \
                         (nts)(want), __LINE__); } } while (0)

static void login(uint64_t owner, const char *server, smbfs_login *l)
{
    (void)server;
    if (owner == GUEST)
        return;
    strcpy(l->user, "paw");
    strcpy(l->password, owner == WRONG ? "nope" : "Moon#Glass1");
}

static int find(const char *server, char *address, size_t size)
{
    if (strcasecmp(server, SRV))
        return 0;
    snprintf(address, size, "127.0.0.1:%u", port);
    return 1;
}

static double secs(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

#define RD 0x00120089u
#define RW 0x0012019Fu
#define DEL 0x00010000u

static nts op(uint64_t who, const char *share, const char *path, uint32_t acc,
              uint32_t disp, uint32_t opt, uint32_t sharing,
              smbfs_open_out *o)
{
    smbfs_open_in in = { acc, 0x80, sharing, disp, opt | 0x20 };
    if (opt & 1)
        in.attributes = 0x10;
    return smbfs_open(who, SRV, share, path, &in, o);
}

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static int count_list(uint64_t h, const char *pattern, uint32_t room)
{
    uint8_t *b = malloc(room);
    uint32_t got;
    int n = 0;
    uint8_t flags = 1;
    nts s;

    while (!(s = smbfs_list(h, 3, flags, pattern, b, room, &got))) {
        uint32_t at = 0;
        flags = 0;
        for (;;) {
            n++;
            if (!le32(b + at))
                break;
            at += le32(b + at);
        }
    }
    free(b);
    return s == NTS_NO_MORE_FILES ? n : -1;
}

static void share_found(void *arg, const char *name, const char *remark)
{
    (void)remark;
    printf("      share %s\n", name);
    ++*(int *)arg;
}

static void *hammer(void *arg)
{
    smbfs_open_out o;
    char name[64], text[4096], back[4096];
    uint32_t n;
    long i, id = (long)arg, fails = 0;

    memset(text, 'a' + (int)id, sizeof(text));
    for (i = 0; i < 40; i++) {
        snprintf(name, sizeof(name), "thread%ld-%ld.tmp", id, i);
        if (op(OWNER, "Family", name, RW | DEL, 5, 0x1040, 7, &o)) {
            fails++;
            continue;
        }
        if (smbfs_write(o.handle, 0, text, sizeof(text), &n) ||
            smbfs_read(o.handle, 0, back, sizeof(back), &n) ||
            memcmp(text, back, sizeof(text)))
            fails++;
        smbfs_close(o.handle);
    }
    return (void *)fails;
}

int main(int argc, char **argv)
{
    static const smbfs_host h = { login, find };
    smbfs_open_out o, o2;
    smbfs_state st;
    uint8_t *b, *b2;
    uint32_t n, i;
    double t;
    int encrypts;
    nts s;

    port = argc > 1 ? atoi(argv[1]) : 445;
    if (argc > 2)
        pid_file = argv[2];
    smbfs_init(&h);
    setvbuf(stdout, NULL, _IOLBF, 0);

    if (argc == 3 && !strcmp(argv[2], "meddler")) {
        /* Somebody in between talks the server or us into something weaker */
        s = smbfs_check(OWNER, SRV, "Family", &st);
        printf("      dialect %x, %08x\n", st.dialect, s);
        CHECK("somebody in between is noticed", s != 0);
        return s == 0;
    }

    /* Signing in */
    memset(&st, 0, sizeof(st));
    IS("sign in", smbfs_check(OWNER, SRV, "Family", &st), 0);
    printf("      dialect %x signed %d encrypted %d guest %d\n", st.dialect,
           st.is_signed, st.is_encrypted, st.is_guest);
    encrypts = argc <= 4 || !strcmp(argv[4], "encrypted");
    CHECK("the version and protection we expect",
          st.dialect == (argc > 3 ? (int)strtol(argv[3], NULL, 16) : 0x311) &&
          st.is_encrypted == encrypts && st.is_signed == !encrypts &&
          !st.is_guest);
    IS("share that insists on encryption",
       smbfs_check(OWNER, SRV, "Secret", &st),
       encrypts ? 0 : NTS_ACCESS_DENIED);
    IS("wrong password", smbfs_check(WRONG, SRV, "Family", &st),
       NTS_LOGON_FAILURE);
    s = smbfs_check(GUEST, SRV, "Family", &st);
    printf("      guest on a closed share: %08x\n", s);
    CHECK("guest stays out of a closed share", s != 0);
    IS("guest in the public share", smbfs_check(GUEST, SRV, "Public", &st), 0);
    CHECK("and knows it's a guest", st.is_guest);
    IS("no such share", smbfs_check(OWNER, SRV, "Nothing", &st),
       NTS_BAD_NETWORK_NAME);
    IS("no such server", smbfs_check(OWNER, "NOBODY", "x", &st),
       NTS_BAD_NETWORK_PATH);
    i = 0;
    IS("list of shares", smbfs_shares(OWNER, SRV, share_found, &i), 0);
    CHECK("all four", i == 4);

    /* Files */
    b = malloc(32 << 20);
    b2 = malloc(32 << 20);
    IS("open a file", op(OWNER, "Family", "hello.txt", RD, 1, 0x40, 7, &o), 0);
    IS("read it", smbfs_read(o.handle, 0, b, 100, &n), 0);
    CHECK("the text", n > 0 && n == o.size);
    IS("read past the end", smbfs_read(o.handle, 5000, b, 100, &n),
       NTS_END_OF_FILE);
    IS("close", smbfs_close(o.handle), 0);
    IS("close twice", smbfs_close(o.handle), NTS_INVALID_HANDLE);
    IS("missing file", op(OWNER, "Family", "gone.txt", RD, 1, 0x40, 7, &o),
       0xC0000034u);
    IS("missing folder", op(OWNER, "Family", "no\\gone.txt", RD, 1, 0x40, 7,
       &o), 0xC000003Au);
    IS("a folder isn't a file", op(OWNER, "Family", "bulk", RD, 1, 0x40, 7,
       &o), 0xC00000BAu);
    IS("letters from everywhere", op(OWNER, "Family", "Grüße 🐾.txt", RD, 1,
       0x40, 7, &o), 0);
    smbfs_close(o.handle);
    s = op(OWNER, "ReadOnly", "new.txt", RW, 5, 0x40, 7, &o);
    IS("no writing on a read-only share", s, NTS_ACCESS_DENIED);

    /* Lists */
    IS("open a folder", op(OWNER, "Family", "bulk", 0x100081, 1, 1, 7, &o), 0);
    CHECK("600 files, big buffer", count_list(o.handle, "*", 65536) == 602);
    CHECK("600 files, small buffer", count_list(o.handle, "*", 700) == 602);
    CHECK("one file by name", count_list(o.handle, "nothing*", 4096) <= 0);
    smbfs_close(o.handle);

    /* Making, writing, changing */
    IS("new folder", op(OWNER, "Family", "made", 0x100081, 2, 1, 7, &o), 0);
    smbfs_close(o.handle);
    IS("new file", op(OWNER, "Family", "made\\a.bin", RW | DEL, 2, 0x40, 7,
       &o), 0);
    for (i = 0; i < 32u << 20; i++)
        b[i] = (uint8_t)(i * 7 + (i >> 11));
    t = secs();
    IS("write 32 MB", smbfs_write(o.handle, 0, b, 32 << 20, &n), 0);
    printf("      %.0f MB/s\n", 32 / (secs() - t));
    t = secs();
    IS("read 32 MB", smbfs_read(o.handle, 0, b2, 32 << 20, &n), 0);
    printf("      %.0f MB/s\n", 32 / (secs() - t));
    CHECK("the same bytes", n == 32u << 20 && !memcmp(b, b2, n));
    t = secs();
    for (i = 0; i < 4096; i++) {
        if (smbfs_read(o.handle, i * 4096ull, b2 + i * 4096, 4096, &n) ||
            n != 4096)
            break;
    }
    CHECK("in small bites", i == 4096 && !memcmp(b, b2, 16 << 20));
    printf("      %.0f MB/s in bites of 4 KB\n", 16 / (secs() - t));
    IS("write in the middle", smbfs_write(o.handle, 8192, "PAWS", 4, &n), 0);
    IS("read it back", smbfs_read(o.handle, 8190, b2, 8, &n), 0);
    CHECK("no stale bytes", !memcmp(b2 + 2, "PAWS", 4) && b2[0] == b[8190]);
    IS("flush", smbfs_flush(o.handle), 0);

    IS("basic information", smbfs_query(o.handle, 1, 4, 0, b2, 64, &n), 0);
    CHECK("40 bytes", n == 40);
    memset(b2, 0, 40);
    b2[8 * 2 + 7] = 0x01; b2[8 * 2 + 6] = 0xD0;     /* written: long ago */
    b2[32] = 0x22;                                  /* hidden, archive */
    IS("set time and hidden", smbfs_set(o.handle, 1, 4, 0, b2, 40), 0);
    IS("look again", smbfs_query(o.handle, 1, 4, 0, b2, 64, &n), 0);
    for (i = 0; i < 40; i++)
        printf("%02x%s", b2[i], i % 8 == 7 ? "\n" : " ");
    CHECK("time kept", b2[23] == 1 && b2[22] == 0xD0);
    CHECK("hidden kept", (b2[32] & 2) != 0);
    IS("free space", smbfs_query(o.handle, 2, 7, 0, b2, 64, &n), 0);
    CHECK("32 bytes", n == 32);
    IS("who may do what", smbfs_query(o.handle, 3, 0, 7, b2, 65536, &n), 0);
    CHECK("a security descriptor", n > 20 && b2[0] == 1);
    memset(b2, 0, 8);
    b2[0] = 10;
    IS("cut it to 10 bytes", smbfs_set(o.handle, 1, 20, 0, b2, 8), 0);
    IS("read all", smbfs_read(o.handle, 0, b2, 4096, &n), 0);
    CHECK("10 bytes", n == 10);

    IS("lock", smbfs_lock(o.handle, 0, 5, 2), 0);
    IS("second look at it", op(OWNER, "Family", "made\\a.bin", RD, 1, 0x40, 7,
       &o2), 0);
    IS("locked for others", smbfs_lock(o2.handle, 0, 5, 2), 0xC0000055u);
    IS("unlock", smbfs_lock(o.handle, 0, 5, 4), 0);
    smbfs_close(o2.handle);
    IS("rename", smbfs_rename(o.handle, "made\\Käse.bin", 0), 0);
    IS("not onto another file", smbfs_rename(o.handle, "hello.txt", 0),
       0xC0000035u);
    smbfs_close(o.handle);

    IS("alone", op(OWNER, "Family", "made\\Käse.bin", RD, 1, 0x40, 0, &o), 0);
    IS("nobody else then", op(OWNER, "Family", "made\\Käse.bin", RD, 1, 0x40,
       7, &o2), 0xC0000043u);
    smbfs_close(o.handle);
    IS("folder isn't empty", op(OWNER, "Family", "made", DEL | 0x80, 1, 1, 7,
       &o), 0);
    b2[0] = 1;
    IS("so it stays", smbfs_set(o.handle, 1, 13, 0, b2, 1), 0xC0000101u);
    smbfs_close(o.handle);
    IS("delete the file", op(OWNER, "Family", "made\\Käse.bin", DEL, 1,
       0x1040, 7, &o), 0);
    smbfs_close(o.handle);
    IS("delete the folder", op(OWNER, "Family", "made", DEL, 1, 0x1001, 7,
       &o), 0);
    smbfs_close(o.handle);
    IS("really gone", op(OWNER, "Family", "made", RD, 1, 0, 7, &o),
       0xC0000034u);

    /* Many at once */
    {
        pthread_t th[8];
        long k, fails = 0;
        void *r;
        for (k = 0; k < 8; k++)
            pthread_create(&th[k], NULL, hammer, (void *)k);
        for (k = 0; k < 8; k++) {
            pthread_join(th[k], &r);
            fails += (long)r;
        }
        CHECK("eight at once", fails == 0);
    }

    /* The line drops */
    IS("a film", op(OWNER, "Family", "big.bin", RD, 1, 0x40, 7, &o), 0);
    IS("starts", smbfs_read(o.handle, 0, b, 65536, &n), 0);
    IS("something being written", op(OWNER, "Family", "w.tmp", RW, 5, 0x40, 7,
       &o2), 0);
    drop_lines();
    IS("film goes on", smbfs_read(o.handle, 0, b2, 65536, &n), 0);
    CHECK("same film", !memcmp(b, b2, 65536));
    IS("writer hears about it", smbfs_write(o2.handle, 0, "x", 1, &n),
       NTS_DISCONNECTED);
    smbfs_close(o2.handle);
    drop_lines();
    IS("open right after a drop", op(OWNER, "Family", "hello.txt", RD, 1,
       0x40, 7, &o2), 0);
    smbfs_close(o2.handle);
    CHECK("one open file", smbfs_open_files(OWNER, SRV, "family") == 1);
    smbfs_forget(OWNER, SRV, "Family");
    IS("after hanging up", smbfs_read(o.handle, 0, b2, 100, &n),
       NTS_DISCONNECTED);
    smbfs_close(o.handle);
    IS("delete w.tmp", op(OWNER, "Family", "w.tmp", DEL, 1, 0x1040, 7, &o), 0);
    smbfs_close(o.handle);

    free(b);
    free(b2);
    smbfs_exit();
    printf("%d good, %d bad\n", good, bad);
    return bad != 0;
}
