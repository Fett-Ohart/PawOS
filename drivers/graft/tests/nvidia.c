/* nvidia [card number] [copy [FILE]]: asks Nouveau what NVK (the Vulkan driver) asks first, through the door for programs.
 *   x86_64-w64-mingw32-gcc -O2 -s -static -I../include nvidia.c -o nvidia.exe
 * Plain: who are you, memory of both kinds, seen and filled, addresses on the card given and taken away. Works on the pretend card.
 * With "copy": also lets the card copy 1 MB by itself. That is the first real work, so only a real card can do it. On the
 * pretend one it shows what happens when the card never answers.
 * With a FILE every line is also written there, onto the disk before the next step, in case the PC freezes.
 * The structures below are Linux's own, from include/uapi/drm and drivers/gpu/drm/nouveau/include/nvif/ioctl.h. */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdarg.h>
#include <graft/pawdoor.h>
typedef unsigned char u8; typedef unsigned int u32; typedef unsigned long long u64;
#define IO(dir, nr, type) ((u32)(dir) << 30 | (u32)sizeof(type) << 16 | 'd' << 8 | (nr))
struct version { int major, minor, patch; u64 name_len; char *name; u64 date_len; char *date; u64 desc_len; char *desc; };
struct param { u64 what, value; };
struct channel { u32 fb, tt; int channel; u32 domains, notifier; struct { u32 handle, grclass; } sub[8]; u32 subs; };
struct gem { u32 handle, domain; u64 size, offset, map; u32 tile_mode, tile_flags, hint, align; };
struct one { u32 handle, pad; };
struct vm_init { u64 addr, size; };
struct sync { u32 flags, handle; u64 point; };
struct bind_op { u32 op, flags, handle, pad; u64 addr, offset, range; };
struct bind { u32 ops, flags, waits, sigs; u64 wait, sig, op; };
struct push { u64 va; u32 bytes, flags; };
struct exec { u32 channel, pushes, waits, sigs; u64 wait, sig, push; };
struct newobj { u8 version, type, pad[4], owner, route; u64 token, object; u8 version2, pad2[6], route2; u64 token2, object2; u32 handle; int oclass; };
struct wait { u64 handles; long long until; u32 count, flags, first, pad; u64 deadline; };
#define VERSION IO(3, 0x00, struct version)
#define CLOSE IO(1, 0x09, struct one)
#define GETPARAM IO(3, 0x40, struct param)
#define CHANNEL_NEW IO(3, 0x42, struct channel)
#define CHANNEL_FREE IO(1, 0x43, int)
#define NVIF IO(1, 0x47, struct newobj)
#define VM_INIT IO(3, 0x50, struct vm_init)
#define VM_BIND IO(3, 0x51, struct bind)
#define EXEC IO(3, 0x52, struct exec)
#define GEM_NEW IO(3, 0x80, struct gem)
#define SYNC_NEW IO(3, 0xbf, struct one)
#define SYNC_FREE IO(3, 0xc0, struct one)
#define SYNC_WAIT IO(3, 0xc3, struct wait)
enum { VRAM = 2, GART = 4, MAPPABLE = 8, COHERENT = 16 };

static int good, bad;
static HANDLE file = INVALID_HANDLE_VALUE;
static void say(const char *f, ...)
{
    char t[600]; DWORD n; va_list a; va_start(a, f); n = _vsnprintf(t, sizeof(t) - 1, f, a); va_end(a);
    if (n >= sizeof(t)) n = sizeof(t) - 1;
    fwrite(t, 1, n, stdout); fflush(stdout);
    if (file != INVALID_HANDLE_VALUE) { WriteFile(file, t, n, &n, NULL); FlushFileBuffers(file); }
}
#define printf say
static HANDLE h;
#define CHECK(what, yes) do { if (yes) good++; else { bad++; printf("WRONG: %s\n", what); } } while (0)
static BOOL call(DWORD code, void *b, DWORD n)
{
    OVERLAPPED o = { 0 }; DWORD done = 0; BOOL ok;
    o.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    ok = DeviceIoControl(h, code, b, n, b, n, &done, &o) || (GetLastError() == ERROR_IO_PENDING && GetOverlappedResult(h, &o, &done, TRUE));
    CloseHandle(o.hEvent); return ok;
}
static int drm(const char *what, u32 request, void *arg)
{
    struct pawdoor_ioctl c = { request, -9999, (ULONG_PTR)arg };
    int e = call(IOCTL_PAWDOOR_IOCTL, &c, sizeof(c)) ? c.result : -9998;
    if (what) { if (e) printf("%s says %d\n", what, e); CHECK(what, !e); }
    return e;
}
static u32 *map(struct gem *g)
{
    struct pawdoor_map m = { g->map, g->size };
    int ok = call(IOCTL_PAWDOOR_MAP, &m, sizeof(m)) && !m.result;
    if (!ok) printf("a view says %d\n", m.result);
    CHECK("a view of memory", ok); return ok ? (u32 *)(ULONG_PTR)m.address : NULL;
}
static void unmap(void *p) { struct pawdoor_map m = { 0, 0, (ULONG_PTR)p }; CHECK("a view goes", call(IOCTL_PAWDOOR_UNMAP, &m, sizeof(m)) && !m.result); }
static u64 ask(u32 what) { struct param p = { what }; return drm("a question", GETPARAM, &p) ? 0 : p.value; }
static struct gem memory(const char *what, u32 domain, u64 size)
{
    struct gem g = { 0 }; g.domain = domain; g.size = size; g.align = 4096;
    drm(what, GEM_NEW, &g); return g;
}
static void close_it(u32 handle) { struct one o = { handle }; drm("giving memory back", CLOSE, &o); }
static int place(const char *what, u32 op, u32 handle, u64 addr, u64 range)
{
    struct bind_op o = { op, 0, op ? 0 : handle, 0, addr, 0, range }; struct bind b = { 1, 0, 0, 0, 0, 0, (ULONG_PTR)&o };
    return drm(what, VM_BIND, &b);
}
static int filled(struct gem *g, u32 seed)
{
    u32 *p = map(g), i, n = (u32)(g->size / 4); int ok = 1;
    if (!p) return 0;
    for (i = 0; i < n; i++) p[i] = i * 7 ^ seed;
    unmap(p); p = map(g); if (!p) return 0;
    for (i = 0; i < n && ok; i++) ok = p[i] == (i * 7 ^ seed);
    unmap(p); return ok;
}
#define AT (1ull << 38)
#define MB (1ull << 20)
static void copy(void)
{
    struct channel c = { 0 }; struct newobj o = { 0 }; struct gem cmd, from, to; struct one s = { 0 }; struct sync sig = { 0 }; struct push p = { 0 };
    struct exec x = { 0 }; struct wait w = { 0 }; u32 *q, i, n = 0; int e = -1, ok; ULONGLONG t;
    c.fb = ~0u; c.tt = 0x30; /* a line to the engine that copies */
    if (drm("a line to the card", CHANNEL_NEW, &c)) return;
    printf("line %d to the card\n", c.channel);
    o.type = 2; o.route = 0xff; o.token = c.channel; o.object2 = o.handle = 0xc5b5; o.oclass = 0xc5b5; /* Turing's copy engine */
    drm("the copy engine", NVIF, &o);
    cmd = memory("memory for orders", GART | MAPPABLE | COHERENT, 4096); from = memory("memory to copy from", GART | MAPPABLE | COHERENT, MB); to = memory("memory to copy to", GART | MAPPABLE | COHERENT, MB);
    if (!cmd.handle || !from.handle || !to.handle) return;
    CHECK("filling it", filled(&from, 0x1234)); CHECK("and the other", filled(&to, 0x5555));
    place("a place on the card", 0, cmd.handle, AT, 4096); place("a place on the card", 0, from.handle, AT + 2 * MB, MB); place("a place on the card", 0, to.handle, AT + 4 * MB, MB);
    if (!(q = map(&cmd))) return;
#define SAY(method, count) q[n++] = 0x20000000 | (count) << 16 | 4 << 13 | (method) >> 2
    SAY(0x000, 1); q[n++] = 0xc5b5;
    SAY(0x400, 8); q[n++] = (AT + 2 * MB) >> 32; q[n++] = (u32)(AT + 2 * MB); q[n++] = (AT + 4 * MB) >> 32; q[n++] = (u32)(AT + 4 * MB); q[n++] = MB; q[n++] = MB; q[n++] = MB; q[n++] = 1;
    SAY(0x300, 1); q[n++] = 2 | 1 << 2 | 1 << 7 | 1 << 8; /* go: one after the other, flush, both plain */
    unmap(q);
    if (drm("something to wait for", SYNC_NEW, &s)) return;
    sig.handle = s.handle; p.va = AT; p.bytes = n * 4;
    x.channel = c.channel; x.pushes = 1; x.sigs = 1; x.sig = (ULONG_PTR)&sig; x.push = (ULONG_PTR)&p;
    if (!drm("sending the order", EXEC, &x))
    {
        w.handles = (ULONG_PTR)&s.handle; w.count = 1;
        for (t = GetTickCount(); GetTickCount() - t < 60000 && (e = drm(NULL, SYNC_WAIT, &w)) == -62; ) Sleep(1);
        printf("the card %s after %lu ms (%d)\n", e ? "said nothing" : "was done, or was given up on,", (unsigned long)(GetTickCount() - t), e);
        CHECK("an end to it", !e);
        q = map(&to); for (i = 0, ok = 1; q && i < MB / 4 && ok; i++) ok = q[i] == (i * 7 ^ 0x1234);
        printf("%s\n", ok ? "THE CARD COPIED IT. It works!" : "nothing was copied: the card didn't do it"); CHECK("the copy", ok);
        unmap(q);
    }
    drm("no more waiting", SYNC_FREE, &s); i = c.channel; drm("the line goes", CHANNEL_FREE, &i);
    close_it(cmd.handle); close_it(from.handle); close_it(to.handle);
}
int main(int c, char **v)
{
    char path[64], name[32] = ""; struct version ver = { 0 }; struct vm_init vm = { 1ull << 37, 1ull << 37 }; struct gem g, big; int i, round;
    if (c > 3) { file = CreateFileA(v[3], FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL); printf("---- nvidia ----\n"); }
    sprintf(path, "\\\\.\\PawCard%d", c > 1 ? atoi(v[1]) : 0);
    h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (h == INVALID_HANDLE_VALUE) { printf(c > 3 ? "The driver did not take this chip (no %s, %lu). Nothing is broken.\nThe log says why.\n" : "no %s (%lu)\nFAIL\n", path, GetLastError()); return 1; }
    ver.name = name; ver.name_len = sizeof(name) - 1; drm("who are you", VERSION, &ver);
    if (strcmp(name, "nouveau")) { printf("%s is %s, not NVIDIA's\nFAIL\n", path, name); return 1; }
    printf("nouveau %d.%d.%d, chip %I64x, card %I64x:%I64x, bus %I64u\n", ver.major, ver.minor, ver.patch, ask(11), ask(3), ask(4), ask(5));
    printf("memory %I64u MB, window %I64u MB, used %I64u KB, orders at once %I64u, units %I64x\n", ask(8) >> 20, ask(18) >> 20, ask(19) >> 10, ask(17), ask(13));
    { u64 a = ask(14); Sleep(50); CHECK("its clock runs", ask(14) > a); }
    { struct param odd = { 999 }; CHECK("an unknown question", drm(NULL, GETPARAM, &odd) < 0); }
    drm("room for addresses", VM_INIT, &vm);
    for (round = 0; round < 3; round++) for (i = 0; i < 2; i++)
    {
        u32 where = i ? VRAM | MAPPABLE : GART | MAPPABLE | COHERENT;
        g = memory(i ? "the card's memory" : "the PC's memory", where, 64 * 1024 << round * 2);
        big = memory(i ? "a lot of the card's memory" : "a lot of the PC's memory", where, 16 * MB);
        if (!g.handle || !big.handle) continue;
        CHECK("small, filled and read", filled(&g, round * 99 + i)); CHECK("big, filled and read", filled(&big, round * 77 + i));
        place("an address on the card", 0, g.handle, AT, g.size); place("another", 0, big.handle, AT + 64 * MB, big.size);
        CHECK("a crooked address", place(NULL, 0, g.handle, AT + 128 * MB + 123, g.size) < 0);
        place("taking it away", 1, 0, AT, g.size);
        if (round) place("the other too", 1, 0, AT + 64 * MB, big.size); /* in round 0 it goes with the handle */
        close_it(g.handle); if (round) close_it(big.handle); else break;
    }
    if (c > 2 && !strcmp(v[2], "copy")) { printf("so far %d right, %d wrong. Now the card gets work.\n", good, bad); copy(); }
    CloseHandle(h); /* with things still in it, on purpose */
    printf("%d right, %d wrong\n%s\n", good, bad, bad ? "Not everything worked." : c > 2 ? "Everything right. The card did real work." : "PASS"); return bad != 0;
}
