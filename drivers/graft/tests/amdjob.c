/* amdjob [rounds] [megabytes] [FILE]: gives an AMD card real work through the door for programs (include/graft/pawdoor.h), the way Mesa does:
 * memory on the card and in the PC, addresses of the program's own, jobs for the 3D, computing and copying parts, and a look at
 * the results. Nothing is drawn. What it says also goes to FILE,
 * line by line, so a freeze leaves the last step there. Built like the other tests:
 *   x86_64-w64-mingw32-gcc -O2 -s -static -I../include amdjob.c -o amdjob.exe
 * The structures below are Linux's own, from include/uapi/drm/amdgpu_drm.h; the commands are in AMD's public documents. */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <io.h>
#include <graft/pawdoor.h>
typedef unsigned int u32; typedef unsigned long long u64;
#define IO(dir, nr, type) ((dir) << 30 | (u32)sizeof(type) << 16 | 'd' << 8 | (0x40 + (nr)))
union create { struct { u64 size, align, where, flags; } in; u32 handle; };
union mapping { u32 handle; u64 offset; };
union context { struct { u32 op, flags, id; int priority; } in; u32 id; };
struct va { u32 handle, pad, op, flags; u64 va, offset, size; };
union submit { struct { u32 ctx, list, n, flags; u64 chunks; } in; u64 job; };
union wait { struct { u64 job, until; u32 part, instance, ring, ctx; } in; u64 busy; };
struct info { u64 to; u32 size, what; u32 rest[4]; };
struct chunk { u32 id, words; u64 data; };
struct ib { u32 pad, flags; u64 va; u32 bytes, part, instance, ring; };
struct list { u32 op, handle, n, size; u64 items; };
struct item { u32 handle, priority; };
struct mem { u32 handle; u64 va, size; volatile u32 *p; };

static HANDLE h;
static FILE *file;
#define printf say
static void say(const char *f, ...)
{
    char t[300]; va_list a;
    va_start(a, f); _vsnprintf(t, sizeof(t) - 1, f, a); va_end(a); t[sizeof(t) - 1] = 0;
    fputs(t, stdout);
    if (file) { fputs(t, file); fflush(file); FlushFileBuffers((HANDLE)_get_osfhandle(_fileno(file))); }
}
static u32 ctx, wrong;
static u64 next_va = 0x100000000ull;
static BOOL call(DWORD code, void *b, DWORD n)
{
    OVERLAPPED o = { 0 }; DWORD done = 0; BOOL ok;
    o.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    ok = DeviceIoControl(h, code, b, n, b, n, &done, &o) || (GetLastError() == ERROR_IO_PENDING && GetOverlappedResult(h, &o, &done, TRUE));
    CloseHandle(o.hEvent); return ok;
}
static int drm(u32 request, void *arg)
{
    struct pawdoor_ioctl c = { request, -9999, (ULONG_PTR)arg };
    return call(IOCTL_PAWDOOR_IOCTL, &c, sizeof(c)) ? c.result : -9998;
}
static int get(struct mem *m, u64 size, u32 where) /* 4: the card's memory, 2: the PC's */
{
    union create c = { { size, 4096, where, where == 4 ? 1 : 0 } }; union mapping g; struct va v = { 0 }; struct pawdoor_map d = { 0 }; int e;
    if ((e = drm(IO(3u, 0, union create), &c))) { printf("no memory of kind %u: %d\n", where, e); return e; }
    m->handle = c.handle; m->size = size; m->va = next_va; next_va += (size + 0x3fffff) & ~0x1fffffull;
    v.handle = m->handle; v.op = 1; v.flags = 2 | 4 | 8; v.va = m->va; v.size = size;
    if ((e = drm(IO(1u, 8, struct va), &v))) { printf("no address: %d\n", e); return e; }
    memset(&g, 0, sizeof(g)); g.handle = m->handle;
    if ((e = drm(IO(3u, 1, union mapping), &g))) { printf("no way to see it: %d\n", e); return e; }
    d.offset = g.offset; d.size = size;
    if (!call(IOCTL_PAWDOOR_MAP, &d, sizeof(d)) || d.result) { printf("it can't be seen: %d\n", d.result); return -1; }
    m->p = (volatile u32 *)(ULONG_PTR)d.address;
    return 0;
}
static u64 give(u32 part, u32 ring, struct mem *words, u32 at, u32 n, struct mem **use, u32 count)
{
    struct ib ib = { 0, 0, words->va + at * 4, n * 4, part, 0, ring };
    struct item it[4]; struct list l = { ~0u, ~0u, count + 1, sizeof(struct item), (ULONG_PTR)it };
    struct chunk c[2] = { { 6, sizeof(l) / 4, (ULONG_PTR)&l }, { 1, sizeof(ib) / 4, (ULONG_PTR)&ib } };
    u64 list[2] = { (ULONG_PTR)&c[0], (ULONG_PTR)&c[1] }; union submit s; u32 i; int e;
    it[0].handle = words->handle; it[0].priority = 0;
    for (i = 0; i < count; i++) { it[i + 1].handle = use[i]->handle; it[i + 1].priority = 0; }
    memset(&s, 0, sizeof(s)); s.in.ctx = ctx; s.in.n = 2; s.in.chunks = (ULONG_PTR)list;
    if ((e = drm(IO(3u, 4, union submit), &s))) { printf("WRONG: part %u ring %u takes no job: %d\n", part, ring, e); wrong++; return 0; }
    return s.job;
}
static int done(u32 part, u32 ring, u64 job)
{
    union wait w; int e;
    if (!job) return 0;
    memset(&w, 0, sizeof(w)); w.in.job = job; w.in.until = 0x7fffffffffffffffull; w.in.part = part; w.in.ring = ring; w.in.ctx = ctx;
    e = drm(IO(3u, 9, union wait), &w);
    if (e || w.busy) { printf("WRONG: part %u ring %u: the job isn't done: %d\n", part, ring, e); wrong++; return 0; }
    return 1;
}
int main(int argc, char **argv)
{
    u32 rounds = argc > 1 ? atoi(argv[1]) : 50, mb = argc > 2 ? atoi(argv[2]) : 8, i, k, n; struct mem words, near_, far_, back; union context c; struct info q;
    u32 dev[64] = { 0 }; u64 sizes[3] = { 0 }; LARGE_INTEGER f, a, b;
    static const struct { u32 part, ring; const char *name; } who[] = { { 0, 0, "3D" }, { 1, 0, "computing 1" }, { 1, 1, "computing 2" }, { 1, 2, "computing 3" }, { 1, 3, "computing 4" }, { 2, 0, "copying" } };
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 3) file = fopen(argv[3], "a");
    printf("\n---- amdjob: real work for the card ----\n");
    h = CreateFileA("\\\\.\\PawCard0", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (h == INVALID_HANDLE_VALUE) { printf("no door: %lu\n", GetLastError()); return 1; }
    memset(&q, 0, sizeof(q)); q.to = (ULONG_PTR)dev; q.size = sizeof(dev); q.what = 0x16;
    k = drm(IO(1u, 5, struct info), &q); q.to = (ULONG_PTR)sizes; q.size = sizeof(sizes); q.what = 0x14;
    if (k || drm(IO(1u, 5, struct info), &q)) { printf("not an AMD card\n"); return 1; }
    printf("card %04x, revision %x, %I64u MB of its own memory (%I64u MB in sight), %I64u MB of the PC's\n", dev[0], dev[2], sizes[0] >> 20, sizes[1] >> 20, sizes[2] >> 20);
    memset(&c, 0, sizeof(c)); c.in.op = 1;
    if ((k = drm(IO(3u, 2, union context), &c))) { printf("no context: %d\n", k); return 1; }
    ctx = c.id;
    if (get(&words, 65536, 2) || get(&near_, (u64)mb << 20, 2) || get(&far_, (u64)mb << 20, 4) || get(&back, (u64)mb << 20, 2)) return 1;

    for (i = 0; i < sizeof(who) / sizeof(who[0]); i++)
    {
        struct mem *use[2] = { &near_, &far_ }; u32 before = wrong;
        printf("%s...\n", who[i].name);
        for (k = 0; k < rounds; k++)
        {
            u32 value = 0x50415700 + k * 7 + i, at = (k * 97) & 0x3fff; struct mem *to = use[k & 1]; u64 va = to->va + at * 4; volatile u32 *w = words.p + (k & 63) * 16;
            to->p[at] = 0;
            for (n = 0; n < 16; n++) w[n] = who[i].part == 2 ? 0 : 0xffff1000;
            if (who[i].part == 2) { w[0] = 2; w[1] = (u32)va; w[2] = va >> 32; w[3] = 0; w[4] = value; }
            else { w[0] = 0xc0033700; w[1] = 5 << 8 | 1 << 20; w[2] = (u32)va; w[3] = va >> 32; w[4] = value; }
            if (!done(who[i].part, who[i].ring, give(who[i].part, who[i].ring, &words, (k & 63) * 16, 16, use, 2))) break;
            if (to->p[at] != value) { printf("WRONG: %s wrote %x, not %x\n", who[i].name, to->p[at], value); wrong++; break; }
        }
        printf("%-12s %s (%u jobs)\n", who[i].name, wrong == before ? "right" : "WRONG", k);
    }
    /* A real load: a pattern goes from the PC to the card and back */
    {
        struct mem *use[3] = { &near_, &far_, &back }; u32 total = mb << 20, step = 1 << 20, bad = 0; u64 job = 0;
        for (i = 0; i < total / 4; i++) { near_.p[i] = i * 2654435761u; back.p[i] = 0; }
        QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
        for (k = 0; k < 2 && !wrong; k++) for (i = 0; i < total / step; i++)
        {
            u64 from = (k ? far_.va : near_.va) + (u64)i * step, to = (k ? back.va : far_.va) + (u64)i * step; volatile u32 *w = words.p + 2048 + (k * (total / step) + i) * 8;
            w[0] = 1; w[1] = step - 1; w[2] = 0; w[3] = (u32)from; w[4] = from >> 32; w[5] = (u32)to; w[6] = to >> 32; w[7] = 0;
            job = give(2, 0, &words, 2048 + (k * (total / step) + i) * 8, 8, use, 3);
        }
        done(2, 0, job); QueryPerformanceCounter(&b);
        for (i = 0; i < total / 4; i++) if (back.p[i] != i * 2654435761u) bad++;
        if (bad) wrong++;
        printf("%u MB to the card and back: %s, %u wrong words, %I64u ms\n", mb, bad ? "WRONG" : "right", bad, (b.QuadPart - a.QuadPart) * 1000 / f.QuadPart);
    }
    CloseHandle(h);
    printf(wrong ? "%u things went WRONG\n" : "Everything right.\n", wrong);
    return wrong != 0;
}
