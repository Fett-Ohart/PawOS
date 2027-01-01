/* share [card number]: two handles, two programs, one piece of picture memory and its fences (include/graft/pawdoor.h, "Sharing").
 *   x86_64-w64-mingw32-gcc -O2 -s -static -I../include share.c -o share.exe      (i686-w64-mingw32-gcc for a 32-bit program)
 * Memory on any card. Fences that a program finishes by hand need lxvgem, syncobj a driver that has it (lxvirtio, lxamdgpu). */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <graft/pawdoor.h>
typedef unsigned int u32; typedef unsigned long long u64;
#define CALL(dir, type, nr, t) ((dir) << 30 | (u32)sizeof(t) << 16 | (type) << 8 | (nr))
struct dumb { u32 height, width, bpp, flags, handle, pitch; u64 size; };
struct dumb_map { u32 handle, pad; u64 offset; };
struct prime { u32 handle, flags; int fd; };
struct one { u32 handle; };
struct close { u32 handle, pad; };
struct cap { u64 what, value; };
struct vgem_attach { u32 handle, flags, fence, pad; };
struct vgem_signal { u32 fence, flags; };
struct sync_file { u32 flags; int fd; };
struct merge { char name[32]; int fd2, fence; u32 flags, pad; };
struct so_create { u32 handle, flags; };
struct so_fd { u32 handle, flags; int fd; u32 pad; u64 point; };
struct so_wait { u64 handles; long long timeout; u32 count, flags, first, pad; u64 deadline; };
struct so_array { u64 handles; u32 count, pad; };
#define CREATE CALL(3u, 'd', 0xb2, struct dumb)
#define MAPD CALL(3u, 'd', 0xb3, struct dumb_map)
#define GEM_CLOSE CALL(1u, 'd', 0x09, struct close)
#define GET_CAP CALL(3u, 'd', 0x0c, struct cap)
#define TO_FD CALL(3u, 'd', 0x2d, struct prime)
#define FROM_FD CALL(3u, 'd', 0x2e, struct prime)
#define ATTACH CALL(3u, 'd', 0x41, struct vgem_attach)
#define SIGNAL CALL(1u, 'd', 0x42, struct vgem_signal)
#define EXPORT_SYNC CALL(3u, 'b', 2, struct sync_file)
#define MERGE CALL(3u, '>', 3, struct merge)
#define SO_CREATE CALL(3u, 'd', 0xbf, struct so_create)
#define SO_TO_FD CALL(3u, 'd', 0xc1, struct so_fd)
#define SO_FROM_FD CALL(3u, 'd', 0xc2, struct so_fd)
#define SO_WAIT CALL(3u, 'd', 0xc3, struct so_wait)
#define SO_SIGNAL CALL(3u, 'd', 0xc5, struct so_array)
#define H(fd) ((HANDLE)(LONG_PTR)(fd))

static int good, bad;
static char path[64];
#define CHECK(what, yes) do { if (yes) good++; else { bad++; printf("WRONG: %s\n", what); } } while (0)
static HANDLE open_door(const char *extra) { char p[80]; sprintf(p, "%s%s", path, extra); return CreateFileA(p, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL); }
static BOOL call(HANDLE h, DWORD code, void *b, DWORD n)
{
    OVERLAPPED o = { 0 }; DWORD done = 0; BOOL ok;
    o.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    ok = DeviceIoControl(h, code, b, n, b, n, &done, &o) || (GetLastError() == ERROR_IO_PENDING && GetOverlappedResult(h, &o, &done, TRUE));
    CloseHandle(o.hEvent); return ok;
}
static int drm(HANDLE h, u32 request, void *arg) { struct pawdoor_ioctl c = { request, -9999, (ULONG_PTR)arg }; return call(h, IOCTL_PAWDOOR_IOCTL, &c, sizeof(c)) ? c.result : -9998; }
static u32 *map(HANDLE h, u64 offset, u64 size) { struct pawdoor_map m = { offset, size }; return call(h, IOCTL_PAWDOOR_MAP, &m, sizeof(m)) && !m.result ? (u32 *)(ULONG_PTR)m.address : NULL; }
static int unmap(HANDLE h, void *p) { struct pawdoor_map m = { 0, 0, (ULONG_PTR)p }; return call(h, IOCTL_PAWDOOR_UNMAP, &m, sizeof(m)) ? m.result : -9998; }
static int wait_ms(HANDLE h, int write, int ms) { struct pawdoor_wait w = { ms * 1000000ll, write, -9999 }; return call(h, IOCTL_PAWDOOR_WAIT, &w, sizeof(w)) ? w.result : -9998; }
static long long size_of(HANDLE h) { long long n = -9999; return call(h, IOCTL_PAWDOOR_SIZE, &n, sizeof(n)) ? n : -9998; }
static int same(u32 *p, u32 n, u32 seed) { u32 i; if (!p) return 0; for (i = 0; i < n; i++) if (p[i] != (i ^ seed)) return 0; return 1; }
static void fill(u32 *p, u32 n, u32 seed) { u32 i; if (p) for (i = 0; i < n; i++) p[i] = i ^ seed; }
static int make(HANDLE h, struct dumb *d) { memset(d, 0, sizeof(*d)); d->width = 640; d->height = 480; d->bpp = 32; return drm(h, CREATE, d); }
static int to_fd(HANDLE h, u32 handle) { struct prime p = { handle, 02000002 /* close on exec, read and write */, -1 }; int e = drm(h, TO_FD, &p); return e ? e : p.fd; }
static int from_fd(HANDLE h, int fd, u32 *handle) { struct prime p = { 0, 0, fd }; int e = drm(h, FROM_FD, &p); *handle = p.handle; return e; }
static int gem_close(HANDLE h, u32 handle) { struct close c = { handle }; return drm(h, GEM_CLOSE, &c); }
static u32 *look(HANDLE h, u32 handle, u64 size) { struct dumb_map m = { handle }; return drm(h, MAPD, &m) ? NULL : map(h, m.offset, size); }

static struct { HANDLE door; u32 fence; } later;
static DWORD WINAPI finish(void *a) { struct vgem_signal s = { later.fence }; Sleep(300); return drm(later.door, SIGNAL, &s); }

int main(int c, char **v)
{
    HANDLE a, b, g, t; struct dumb d; u32 *p, *q, n, h2, h3; int fd, fd2, i, e; DWORD code, t0, seen; char me[MAX_PATH], line[MAX_PATH + 80];
    STARTUPINFOA s = { sizeof(s) }; PROCESS_INFORMATION pi;

    if (c == 5 && !strcmp(v[1], "child"))
    {   /* gets the number of a shared handle, sees what the parent wrote, writes something back. "leave": and tidies nothing up */
        strcpy(path, v[2]); fd = atoi(v[3]); a = open_door("\\card");
        n = (u32)(size_of(H(fd)) / 4);
        if (from_fd(a, fd, &h2)) return 3;
        p = look(a, h2, n * 4ull);
        if (!same(p, n, 0x1111)) return 4;
        fill(p, n, 0x2222);
        return !strcmp(v[4], "leave") ? 77 : gem_close(a, h2) || unmap(a, p) || !CloseHandle(H(fd)) || !CloseHandle(a) ? 5 : 77;
    }
    sprintf(path, "\\\\.\\PawCard%d", c > 1 ? atoi(v[1]) : 0);
    a = open_door("\\card"); b = open_door("\\card");
    if (a == INVALID_HANDLE_VALUE || b == INVALID_HANDLE_VALUE) { printf("no %s\nFAIL\n", path); return 1; }

    /* one piece of memory through two doors and through its own handle */
    CHECK("memory", !make(a, &d)); n = (u32)(d.size / 4);
    fill(p = look(a, d.handle, d.size), n, 0x1111);
    fd = to_fd(a, d.handle); if (fd <= 0) printf("sharing says %d\n", fd);
    CHECK("a number to share", fd > 0 && GetHandleInformation(H(fd), &code));
    CHECK("its size", size_of(H(fd)) == (long long)d.size);
    q = map(H(fd), 0, d.size); CHECK("seen through the number itself", same(q, n, 0x1111));
    CHECK("not past its end", !map(H(fd), 0, d.size + 4096));
    CHECK("the other door takes it", !from_fd(b, fd, &h2));
    CHECK("twice is the same memory", !from_fd(b, fd, &h3) && h3 == h2);
    CHECK("its own door knows it", !from_fd(a, fd, &h3) && h3 == d.handle);
    CHECK("the first door lets go", !unmap(a, p) && !gem_close(a, d.handle));
    CHECK("and the number", CloseHandle(H(fd)) && IsBadReadPtr(q, 4));
    p = look(b, h2, d.size); CHECK("the other one still has it", same(p, n, 0x1111));
    CHECK("lets go too", !unmap(b, p) && !gem_close(b, h2));

    /* bad numbers */
    CHECK("number -1", from_fd(a, -1, &h2) == -9);
    CHECK("number 0", from_fd(a, 0, &h2) == -9);
    CHECK("a closed number", from_fd(a, fd, &h2) == -9);
    g = CreateEventA(NULL, 0, 0, NULL); CHECK("somebody else's kind of handle", from_fd(a, (int)(LONG_PTR)g, &h2) == -9); CloseHandle(g);
    CHECK("a door is not a share", from_fd(a, (int)(LONG_PTR)b, &h2) == -9);
    CHECK("memory that isn't there", to_fd(a, 12345) == -2);
    g = open_door("\\shared"); CHECK("an empty share is good for nothing", g == INVALID_HANDLE_VALUE || (from_fd(a, (int)(LONG_PTR)g, &h2) == -9 && wait_ms(g, 0, 0) == -9998 && size_of(g) == -9998)); CloseHandle(g);

    /* another program: by inheritance, by DuplicateHandle, and one that just leaves */
    GetModuleFileNameA(NULL, me, sizeof(me));
    for (i = 0; i < 12; i++)
    {
        if (make(a, &d)) { CHECK("memory for a child", 0); break; }
        fill(p = look(a, d.handle, d.size), n, 0x1111);
        fd = to_fd(a, d.handle); fd2 = fd;
        CHECK("not inherited by itself", GetHandleInformation(H(fd), &code) && !(code & HANDLE_FLAG_INHERIT));
        if (i % 3 != 1) SetHandleInformation(H(fd), HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        if (i % 3 == 1)
        {   /* a stopped child gets a copy under a number of its own. It reads that number from its line, so we make the copy in ourselves first */
            HANDLE copy; CHECK("a copy", DuplicateHandle(GetCurrentProcess(), H(fd), GetCurrentProcess(), &copy, 0, TRUE, DUPLICATE_SAME_ACCESS)); fd2 = (int)(LONG_PTR)copy;
        }
        sprintf(line, "\"%s\" child %s %d %s", me, path, fd2, i % 3 == 2 ? "leave" : "tidy");
        if (!CreateProcessA(NULL, line, NULL, NULL, TRUE, 0, NULL, NULL, &s, &pi)) { CHECK("a child", 0); break; }
        WaitForSingleObject(pi.hProcess, 30000); GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        if (code != 77) printf("child says %lu\n", code);
        CHECK("another program saw it", code == 77);
        CHECK("and we see what it wrote", same(p, n, 0x2222));
        CHECK("tidy", !unmap(a, p) && !gem_close(a, d.handle) && CloseHandle(H(fd)) && (fd2 == fd || CloseHandle(H(fd2))));
    }

    /* fences on memory */
    make(a, &d); fd = to_fd(a, d.handle);
    CHECK("memory nobody works on", !wait_ms(H(fd), 1, 0));
    { struct vgem_attach f = { d.handle, 1 /* somebody writes */ }; g = open_door("");
      if (g != INVALID_HANDLE_VALUE && !from_fd(g, fd, &h2) && (f.handle = h2, !(e = drm(g, ATTACH, &f))))
      {
        struct sync_file sf = { 1 /* until I may read */, -1 }; struct merge m = { "both" };
        CHECK("somebody writes to it now", wait_ms(H(fd), 0, 50) == -62);
        CHECK("its fence as a number", !drm(H(fd), EXPORT_SYNC, &sf) && sf.fd > 0);
        CHECK("not done yet", wait_ms(H(sf.fd), 0, 50) == -62);
        m.fd2 = sf.fd; CHECK("two fences make one", !drm(H(sf.fd), MERGE, &m) && m.fence > 0);
        CHECK("a fence has no size", size_of(H(sf.fd)) < 0);
        later.door = g; later.fence = f.fence; t0 = GetTickCount(); t = CreateThread(NULL, 0, finish, NULL, 0, &seen);
        CHECK("waiting wakes up", !wait_ms(H(sf.fd), 0, 5000)); t0 = GetTickCount() - t0;
        CHECK("in time", t0 >= 200 && t0 < 1500); printf("woken after %lu ms\n", t0);
        WaitForSingleObject(t, 5000); CloseHandle(t);
        CHECK("the memory is free too", !wait_ms(H(fd), 1, 1000) && !wait_ms(H(m.fence), 0, 1000));
        CloseHandle(H(sf.fd)); CloseHandle(H(m.fence));
      } else printf("no hand-made fences on this card\n");
      if (g != INVALID_HANDLE_VALUE) CloseHandle(g); }
    CloseHandle(H(fd)); gem_close(a, d.handle);

    /* syncobj */
    { struct cap cap = { 0x13 }; HANDLE r = open_door(""), w = open_door("");
      if (r != INVALID_HANDLE_VALUE && !drm(r, GET_CAP, &cap) && cap.value)
      {
        struct so_create o = { 0 }; struct so_fd f = { 0 }, f2 = { 0 }, f3 = { 0 }; struct so_wait wt = { 0 }; struct so_array ar = { 0 };
        CHECK("a syncobj", !drm(r, SO_CREATE, &o));
        f.handle = o.handle; f.fd = -1; CHECK("as a number", !drm(r, SO_TO_FD, &f) && f.fd > 0);
        f2.fd = f.fd; CHECK("into the other door", !drm(w, SO_FROM_FD, &f2) && f2.handle);
        wt.handles = (ULONG_PTR)&f2.handle; wt.count = 1; wt.flags = 2; CHECK("nothing yet", drm(w, SO_WAIT, &wt) == -62);
        ar.handles = (ULONG_PTR)&o.handle; ar.count = 1; CHECK("done here", !drm(r, SO_SIGNAL, &ar));
        CHECK("is done there", !drm(w, SO_WAIT, &wt));
        f3.handle = o.handle; f3.flags = 1; f3.fd = -1; CHECK("its fence as a number", !drm(r, SO_TO_FD, &f3) && f3.fd > 0 && !wait_ms(H(f3.fd), 0, 0));
        CHECK("a fence is no memory", from_fd(a, f3.fd, &h2) == -22);
        CloseHandle(H(f.fd)); CloseHandle(H(f3.fd));
      } else printf("no syncobj on this card\n");
      CloseHandle(r); CloseHandle(w); }

    /* over and over: nothing may stay behind */
    { MEMORYSTATUS m1, m2; GlobalMemoryStatus(&m1);
      for (i = 0; i < 300; i++) { if (make(a, &d) || (fd = to_fd(a, d.handle)) <= 0 || from_fd(b, fd, &h2) || gem_close(a, d.handle) || gem_close(b, h2) || !CloseHandle(H(fd))) break; }
      CHECK("300 times", i == 300); Sleep(300); GlobalMemoryStatus(&m2);
      printf("300 times 1.2 MB: %ld KB missing\n", (long)((LONG_PTR)m1.dwAvailPhys - (LONG_PTR)m2.dwAvailPhys) / 1024);
      CHECK("nothing left behind", (LONG_PTR)m1.dwAvailPhys - (LONG_PTR)m2.dwAvailPhys < 32 << 20); }
    CloseHandle(a); CloseHandle(b);
    printf("%d bits: %d right, %d wrong\n%s\n", (int)sizeof(void *) * 8, good, bad, bad ? "FAIL" : "PASS");
    return bad;
}
