/* door [card number] [seconds]: tries the door for programs (include/graft/pawdoor.h). Built like the other tests:
 *   x86_64-w64-mingw32-gcc -O2 -s -static -I../include door.c -o door.exe      (i686-w64-mingw32-gcc for a 32-bit program)
 * The structures below are Linux's own, from include/uapi/drm. */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <graft/pawdoor.h>
typedef unsigned int u32; typedef unsigned long long u64;
#define IO(dir, nr, type) ((dir) << 30 | (u32)sizeof(type) << 16 | 'd' << 8 | (nr))
struct version { int major, minor, patch; size_t name_len; char *name; size_t date_len; char *date; size_t desc_len; char *desc; };
#define IN_THE_KERNEL ((void *)(ULONG_PTR)(sizeof(void *) == 8 ? 0xfffff80000000000ull : 0xfff00000ull))
struct dumb { u32 height, width, bpp, flags, handle, pitch; u64 size; };
struct dumb_map { u32 handle, pad; u64 offset; };
struct one { u32 handle; };
struct cap { u64 what, value; };
#define VERSION IO(3u, 0x00, struct version)
#define GET_CAP IO(3u, 0x0c, struct cap)
#define SET_MASTER ('d' << 8 | 0x1e)
#define CREATE IO(3u, 0xb2, struct dumb)
#define MAPD IO(3u, 0xb3, struct dumb_map)
#define DESTROY IO(3u, 0xb4, struct one)

static LONG good, bad;
static char path[64];
#define CHECK(what, yes) do { if (yes) InterlockedIncrement(&good); else { InterlockedIncrement(&bad); printf("WRONG: %s\n", what); } } while (0)
static HANDLE open_door(const char *extra)
{
    char p[80]; sprintf(p, "%s%s", path, extra);
    return CreateFileA(p, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
}
static BOOL call(HANDLE h, DWORD code, void *b, DWORD n)
{
    OVERLAPPED o = { 0 }; DWORD done = 0; BOOL ok;
    o.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    ok = DeviceIoControl(h, code, b, n, b, n, &done, &o) || (GetLastError() == ERROR_IO_PENDING && GetOverlappedResult(h, &o, &done, TRUE));
    CloseHandle(o.hEvent); return ok;
}
static int drm(HANDLE h, u32 request, void *arg)
{
    struct pawdoor_ioctl c = { request, -9999, (ULONG_PTR)arg };
    return call(h, IOCTL_PAWDOOR_IOCTL, &c, sizeof(c)) ? c.result : -9998;
}
static u32 *map(HANDLE h, u64 offset, u64 size, int *err)
{
    struct pawdoor_map m = { offset, size };
    BOOL ok = call(h, IOCTL_PAWDOOR_MAP, &m, sizeof(m));
    if (err) *err = ok ? m.result : -9998;
    return ok && !m.result ? (u32 *)(ULONG_PTR)m.address : NULL;
}
static int unmap(HANDLE h, void *p) { struct pawdoor_map m = { 0, 0, (ULONG_PTR)p }; return call(h, IOCTL_PAWDOOR_UNMAP, &m, sizeof(m)) ? m.result : -9998; }
static int picture(HANDLE h, u32 w, u32 hgt, struct dumb *d, struct dumb_map *m)
{
    int e; memset(d, 0, sizeof(*d)); memset(m, 0, sizeof(*m));
    d->width = w; d->height = hgt; d->bpp = 32;
    e = drm(h, CREATE, d); if (e) return e;
    m->handle = d->handle; return drm(h, MAPD, m);
}
static int gone(void *p) { MEMORY_BASIC_INFORMATION i; return !VirtualQuery(p, &i, sizeof(i)) || i.State == MEM_FREE; }

/* Several threads, one handle: get memory, fill it, look at it again through a second view, give it back */
static volatile LONG stop, rounds;
static DWORD WINAPI worker(void *a)
{
    HANDLE h = a; u32 seed = GetCurrentThreadId() * 2654435761u, i;
    while (!stop)
    {
        struct dumb d; struct dumb_map m; u32 w = 16 + (seed >> 8) % 600, n, *p, *q; int ok = 1; struct one x;
        seed = seed * 1664525u + 1013904223u;
        if (picture(h, w, 1 + (seed >> 9) % 300, &d, &m)) { CHECK("memory for a thread", 0); return 1; }
        p = map(h, m.offset, d.size, NULL); q = map(h, m.offset, d.size, NULL); n = (u32)(d.size / 4);
        if (p && q)
        {
            for (i = 0; i < n && ok; i++) ok = !p[i];
            CHECK("new memory is empty", ok);
            for (i = 0; i < n; i++) p[i] = i ^ seed;
            MemoryBarrier();
            for (i = 0, ok = 1; i < n && ok; i++) ok = q[i] == (i ^ seed);
            CHECK("a thread's picture, seen twice", ok);
            CHECK("views go", !unmap(h, p) && !unmap(h, q));
        } else CHECK("two views", 0);
        x.handle = d.handle; CHECK("giving memory back", !drm(h, DESTROY, &x));
        InterlockedIncrement(&rounds);
    }
    return 0;
}
static HANDLE child(const char *how, HANDLE *thread)
{
    char me[MAX_PATH], line[MAX_PATH + 60]; STARTUPINFOA s = { sizeof(s) }; PROCESS_INFORMATION p;
    GetModuleFileNameA(NULL, me, sizeof(me)); sprintf(line, "\"%s\" %s %s", me, how, path);
    if (!CreateProcessA(NULL, line, NULL, NULL, TRUE, 0, NULL, NULL, &s, &p)) return NULL;
    CloseHandle(p.hThread); return p.hProcess;
}
int main(int c, char **v)
{
    HANDLE h, g, t[8]; struct version ver = { 0 }; char name[32] = "", desc[80] = ""; struct pawdoor_info info; struct dumb d; struct dumb_map m; struct cap cap = { 1 };
    int e, i, seconds = c > 2 ? atoi(v[2]) : 10; u32 *p, *q, k; struct one x; DWORD code; MEMORYSTATUS a, b; SYSTEM_INFO si;

    if (c > 2 && (!strcmp(v[1], "leave") || !strcmp(v[1], "hang")))
    {   /* a child that takes memory and leaves without giving anything back */
        strcpy(path, v[2]); h = open_door("\\card"); if (h == INVALID_HANDLE_VALUE) return 3;
        for (i = 0; i < 4; i++) { if (picture(h, 1000, 500, &d, &m) || !(p = map(h, m.offset, d.size, NULL))) return 4; for (k = 0; k < d.size / 4; k++) p[k] = k; }
        if (!strcmp(v[1], "hang")) { SetEvent(OpenEventA(EVENT_MODIFY_STATE, FALSE, "door-child-ready")); Sleep(INFINITE); }
        return 77;
    }
    sprintf(path, "\\\\.\\PawCard%d", c > 1 ? atoi(v[1]) : 0);
    h = open_door("\\card");
    if (h == INVALID_HANDLE_VALUE) { printf("no %s (%lu)\nFAIL\n", path, GetLastError()); return 1; }

    CHECK("which card", call(h, IOCTL_PAWDOOR_INFO, &info, sizeof(info)) && info.size == sizeof(info));
    ver.name = name; ver.name_len = sizeof(name) - 1; ver.desc = desc; ver.desc_len = sizeof(desc) - 1;
    e = drm(h, VERSION, &ver);
    printf("%s: driver %s %d.%d, \"%s\", card %04x:%04x, minors %d %d\n", path, name, ver.major, ver.minor, desc, info.vendor, info.device, info.card_minor, info.render_minor);
    CHECK("the driver says who it is", !e && !strcmp(name, info.driver));
    e = drm(h, GET_CAP, &cap);
    CHECK("it says if it has plain picture memory", e == -95 /* drives no screen */ || (!e && cap.value == 1));
    g = open_door("");
    if (info.render_minor < 0) CHECK("no render node, no door", g == INVALID_HANDLE_VALUE);
    else
    {
        CHECK("render node opens", g != INVALID_HANDLE_VALUE);
        CHECK("and says who it is", !drm(g, VERSION, &ver));
        CHECK("and has no plain picture memory", picture(g, 8, 8, &d, &m) == -13);
        CloseHandle(g);
    }
    g = open_door("\\nonsense"); CHECK("no such name", g == INVALID_HANDLE_VALUE);

    /* bad questions */
    CHECK("no address", drm(h, VERSION, NULL) == -14);
    CHECK("an address with nothing there", drm(h, VERSION, (void *)(ULONG_PTR)(sizeof(void *) == 8 ? 0x10000000000ull : 0x1000)) == -14);
    CHECK("an address in the kernel", drm(h, VERSION, IN_THE_KERNEL) == -14);
    CHECK("an address that wraps around", drm(h, VERSION, (void *)~(ULONG_PTR)0) == -14);
    { DWORD was; void *ro = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); memcpy(ro, &ver, sizeof(ver)); VirtualProtect(ro, 4096, PAGE_READONLY, &was);
      CHECK("memory that can't be written", drm(h, VERSION, ro) == -14); VirtualFree(ro, 0, MEM_RELEASE); }
    { struct version w = ver; w.name = IN_THE_KERNEL; w.name_len = 8; CHECK("a hidden address in the kernel", drm(h, VERSION, &w) == -14); }
    CHECK("nobody else rules the screen", drm(h, SET_MASTER, NULL) == -13);
    CHECK("an unknown call", drm(h, IO(3u, 0x9f, struct cap), &cap) < 0);
    CHECK("not Linux's kind of call", drm(h, 0x1234, &cap) < 0);

    /* memory */
    CHECK("picture memory", !picture(h, 1920, 1080, &d, &m) && d.size >= 1920 * 1080 * 4 && d.pitch >= 1920 * 4);
    p = map(h, m.offset, d.size, &e); if (!p) printf("map says %d (%lu)\n", e, GetLastError());
    CHECK("a view of it", p != NULL);
    if (p)
    {
        for (k = 0, i = 1; k < d.size / 4; k++) i &= !p[k];
        CHECK("it starts empty", i);
        for (k = 0; k < d.size / 4; k++) p[k] = k * 2654435761u;
        q = map(h, m.offset, d.size, NULL);
        for (k = 0, i = q != NULL; i && k < d.size / 4; k++) i = q[k] == k * 2654435761u;
        CHECK("a second view shows the same", i);
        CHECK("closing the first", !unmap(h, p) && gone(p));
        CHECK("not twice", unmap(h, p) == -22);
        for (k = 0, i = q != NULL; i && k < d.size / 4; k++) i = q[k] == k * 2654435761u;
        CHECK("the second still works", i);
        x.handle = d.handle; CHECK("memory given back", !drm(h, DESTROY, &x));
        CHECK("a view keeps it alive", q && q[12345] == 12345 * 2654435761u);
        CHECK("and lets go", !unmap(h, q));
    }
    CHECK("no view of memory that is gone", !map(h, m.offset, d.size, &e) && e < 0);
    CHECK("no view of nothing", !map(h, 0x123456000ull, 4096, &e) && e < 0);
    CHECK("no view past the end", !picture(h, 64, 64, &d, &m) && !map(h, m.offset, d.size + 4096 * 1000, &e) && e < 0);
    g = open_door("\\card");
    CHECK("somebody else's memory is closed", !map(g, m.offset, d.size, &e) && e == -13);
    CloseHandle(g);
    CHECK("a big picture", !picture(h, 8192, 4096, &d, &m)); /* 128 MB: more than one of NT's lists used to hold */
    p = map(h, m.offset, d.size, &e); CHECK("and a view of it", p != NULL);
    if (p) { for (k = 0; k < d.size / 4; k += 1024) p[k] = ~k; for (k = 0, i = 1; k < d.size / 4; k += 1024) i &= p[k] == ~k; CHECK("all of it", i); }

    /* more than a small card holds: older ones have to move out to the PC's memory, and none may lose a pixel */
    { struct dumb many[20]; struct dumb_map at[20]; int ok = 1;
      for (i = 0; i < 20 && ok; i++) { ok = !picture(h, 1024, 1024, &many[i], &at[i]) && (q = map(h, at[i].offset, many[i].size, NULL)); if (ok) { for (k = 0; k < many[i].size / 4; k++) q[k] = k * 7 + i; ok = !unmap(h, q); } }
      CHECK("20 pictures, 80 MB", ok);
      for (i = 0; i < 20 && ok; i++) { ok = (q = map(h, at[i].offset, many[i].size, NULL)) != NULL; for (k = 0; ok && k < many[i].size / 4; k++) ok = q[k] == k * 7 + i; if (q) unmap(h, q); x.handle = many[i].handle; drm(h, DESTROY, &x); }
      CHECK("each still shows its own", ok); }

    CloseHandle(h); CHECK("closing the handle closes its views", !p || gone(p));

    /* children that don't tidy up */
    GlobalMemoryStatus(&a);
    for (i = 0; i < 12; i++) { g = child("leave", NULL); if (g) { WaitForSingleObject(g, 30000); GetExitCodeProcess(g, &code); CloseHandle(g); } CHECK("a program that just leaves", g && code == 77); }
    g = CreateEventA(NULL, FALSE, FALSE, "door-child-ready");
    for (i = 0; i < 6; i++) { h = child("hang", NULL); CHECK("a program that hangs", h && WaitForSingleObject(g, 30000) == WAIT_OBJECT_0); TerminateProcess(h, 5); CHECK("is shot", WaitForSingleObject(h, 30000) == WAIT_OBJECT_0); CloseHandle(h); }
    Sleep(500); GlobalMemoryStatus(&b);
    printf("18 programs left 8 MB each behind: %ld KB really missing\n", (long)((LONG_PTR)a.dwAvailPhys - (LONG_PTR)b.dwAvailPhys) / 1024);
    CHECK("their memory is back", (LONG_PTR)a.dwAvailPhys - (LONG_PTR)b.dwAvailPhys < 24 << 20);

    /* a crowd */
    h = open_door("\\card"); GetSystemInfo(&si);
    for (i = 0; i < 8; i++) t[i] = CreateThread(NULL, 0, worker, h, 0, NULL);
    Sleep(seconds * 1000); stop = 1;
    CHECK("all threads come home", WaitForMultipleObjects(8, t, TRUE, 60000) == WAIT_OBJECT_0);
    CloseHandle(h);
    printf("8 threads on %lu processors: %ld pictures\n", si.dwNumberOfProcessors, rounds);
    printf("%ld right, %ld wrong\n%s\n", good, bad, bad ? "FAIL" : "PASS");
    return bad;
}
