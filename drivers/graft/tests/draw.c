/* draw [card number] [pictures] [no window]: real 3D through the door. A cube turns, drawn by a virtio graphics card (QEMU: -device
 * virtio-gpu-gl-pci), which hands the work to the real computer. No Mesa here: the card's own commands (virgl), written by hand.
 *   x86_64-w64-mingw32-gcc -O2 -s -static -I../include draw.c -o draw.exe -lgdi32 -luser32
 * Structures from Linux's include/uapi/drm/virtgpu_drm.h, command numbers from virglrenderer's virgl_protocol.h. */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <graft/pawdoor.h>
typedef unsigned int u32; typedef unsigned long long u64;
#define IOWR(nr, type) (3u << 30 | (u32)sizeof(type) << 16 | 'd' << 8 | (nr))
struct version { int major, minor, patch; u64 name_len; char *name; u64 date_len; char *date; u64 desc_len; char *desc; };
struct map { u64 offset; u32 handle, pad; };
struct exec { u32 flags, size; u64 command, handles; u32 count; int fence_fd; u32 ring, stride, nin, nout; u64 in, out; };
struct param { u64 what, value; };
struct make { u32 target, format, bind, width, height, depth, layers, last_level, samples, flags, bo, res, size, stride; };
struct xfer { u32 bo, x, y, z, w, h, d, level, offset, stride, layer_stride; };
struct wait { u32 handle, flags; };
struct caps { u32 id, ver; u64 addr; u32 size, pad; };
struct one { u32 handle, pad; };
#define VERSION IOWR(0x00, struct version)
#define CLOSE (1u << 30 | (u32)sizeof(struct one) << 16 | 'd' << 8 | 0x09)
#define MAP IOWR(0x41, struct map)
#define EXEC IOWR(0x42, struct exec)
#define GETPARAM IOWR(0x43, struct param)
#define MAKE IOWR(0x44, struct make)
#define FROM_CARD IOWR(0x46, struct xfer)
#define TO_CARD IOWR(0x47, struct xfer)
#define WAIT IOWR(0x48, struct wait)
#define CAPS IOWR(0x49, struct caps)

static int bad;
#define NEED(what, yes) do { if (!(yes)) { printf("WRONG: %s (%d)\n", what, err); bad++; } } while (0)
static HANDLE door;
static int err;
static BOOL call(DWORD code, void *b, DWORD n)
{
    OVERLAPPED o = { 0 }; DWORD done; BOOL ok;
    o.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    ok = DeviceIoControl(door, code, b, n, b, n, &done, &o) || (GetLastError() == ERROR_IO_PENDING && GetOverlappedResult(door, &o, &done, TRUE));
    CloseHandle(o.hEvent); return ok;
}
static int drm(u32 request, void *arg) { struct pawdoor_ioctl c = { request, -9999, (ULONG_PTR)arg }; return err = call(IOCTL_PAWDOOR_IOCTL, &c, sizeof(c)) ? c.result : -9998; }

struct thing { u32 bo, res; void *at; };
static struct thing make(u32 target, u32 format, u32 bind, u32 w, u32 h, u32 bytes)
{
    struct make m = { target, format, bind, w, h, 1, 1, 0, 0, 0, 0, 0, bytes, 0 }; struct map a = { 0 }; struct pawdoor_map v = { 0 }; struct thing t = { 0 };
    if (drm(MAKE, &m)) return t;
    t.bo = m.bo; t.res = m.res; a.handle = m.bo;
    if (drm(MAP, &a)) return t;
    v.offset = a.offset; v.size = bytes;
    if (call(IOCTL_PAWDOOR_MAP, &v, sizeof(v)) && !v.result) t.at = (void *)(ULONG_PTR)v.address; else err = v.result;
    return t;
}

/* The command list */
static u32 list[4096]; static int n;
static void f(float x) { memcpy(&list[n++], &x, 4); }
#define CMD(cmd, kind, len) (list[n++] = (cmd) | (kind) << 8 | (len) << 16)
static void shader(u32 handle, u32 type, const char *text)
{
    u32 bytes = strlen(text) + 1, words = (bytes + 3) / 4;
    CMD(1, 4, 5 + words); list[n++] = handle; list[n++] = type; list[n++] = bytes; list[n++] = 300; list[n++] = 0;
    list[n + words - 1] = 0; memcpy(&list[n], text, bytes); n += words;
    CMD(31, 0, 2); list[n++] = handle; list[n++] = type;
}
static void use(u32 kind, u32 handle) { CMD(2, kind, 1); list[n++] = handle; }
static int run(u32 *bos, int count) { struct exec e = { 0, n * 4, (ULONG_PTR)list, (ULONG_PTR)bos, count, -1 }; int r = drm(EXEC, &e); n = 0; return r; }

#define W 512
#define H 384
static float corner[8][3], *v;
static void vertex(int c, const float *rgb) { v[0] = corner[c][0] * 1.7f * H / W; v[1] = corner[c][1] * 1.7f; v[2] = corner[c][2] * 0.5f; v[3] = corner[c][2] + 3.2f; v[4] = rgb[0]; v[5] = rgb[1]; v[6] = rgb[2]; v[7] = 1; v += 8; }
static void cube(float *to, float a)
{
    static const int side[6][4] = { { 0, 1, 3, 2 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 3, 7, 6 }, { 0, 2, 6, 4 }, { 1, 3, 7, 5 } };
    static const float colour[6][3] = { { .95f, .3f, .5f }, { .3f, .9f, .85f }, { .6f, .4f, .95f }, { 1, .75f, .3f }, { .35f, .55f, 1 }, { .5f, .9f, .4f } };
    int i; float b = a * 0.6f;
    for (i = 0; i < 8; i++)
    {
        float x = i & 1 ? 1 : -1, y = i & 2 ? 1 : -1, z = i & 4 ? 1 : -1, t = x * cosf(a) + z * sinf(a);
        z = z * cosf(a) - x * sinf(a); corner[i][0] = t; corner[i][1] = y * cosf(b) - z * sinf(b); corner[i][2] = y * sinf(b) + z * cosf(b);
    }
    v = to;
    for (i = 0; i < 6; i++) { const int *s = side[i]; const float *c = colour[i];
        vertex(s[0], c); vertex(s[1], c); vertex(s[2], c); vertex(s[0], c); vertex(s[2], c); vertex(s[3], c); }
}

int main(int c, char **a)
{
    char name[32] = "", desc[64] = "", path[32]; struct version ver = { 0 }; struct param p; int value = 0, i, frames = c > 2 ? atoi(a[2]) : 300, inside = 0;
    struct thing colour, depth, points; struct xfer x; struct wait w = { 0 }; struct caps caps = { 0 }; static u32 set[512], first[W * H]; double d = 1.0; u32 *pic, bos[3], back = 0;
    HWND win = NULL; HDC dc = NULL; BITMAPINFO info = { { sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB } }; DWORD t;

    sprintf(path, "\\\\.\\PawCard%d", c > 1 ? atoi(a[1]) : 0);
    door = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (door == INVALID_HANDLE_VALUE) { printf("no %s (%lu)\nFAIL\n", path, GetLastError()); return 1; }
    ver.name = name; ver.name_len = 31; ver.desc = desc; ver.desc_len = 63; drm(VERSION, &ver);
    printf("%s: %s %d.%d, %s\n", path, name, ver.major, ver.minor, desc);
    for (i = 1; i <= 7; i++) { value = -1; p.what = i; p.value = (ULONG_PTR)&value; drm(GETPARAM, &p); printf("%sfeature %d: %d", i > 1 ? ", " : "", i, value); if (i == 1 && value != 1) { printf("\nno 3D here\nFAIL\n"); return 1; } }
    caps.id = 1; caps.ver = 1; caps.addr = (ULONG_PTR)set; caps.size = 308; drm(CAPS, &caps); printf("\nwhat it can: %s, version %u\n", err ? "won't say" : "answered", set[0]); NEED("caps", !err);

    colour = make(2, 1, 1 << 1, W, H, W * H * 4); NEED("a picture", colour.at);
    depth = make(2, 21, 1 << 0, W, H, W * H * 4); NEED("a depth picture", depth.bo);
    points = make(0, 64, 1 << 4, 36 * 32, 1, 36 * 32); NEED("room for points", points.at);
    if (bad) { printf("FAIL\n"); return 1; }
    pic = colour.at; bos[0] = colour.bo; bos[1] = depth.bo; bos[2] = points.bo;

    CMD(1, 8, 5); list[n++] = 1; list[n++] = colour.res; list[n++] = 1; list[n++] = 0; list[n++] = 0;
    CMD(1, 8, 5); list[n++] = 2; list[n++] = depth.res; list[n++] = 21; list[n++] = 0; list[n++] = 0;
    CMD(5, 0, 3); list[n++] = 1; list[n++] = 2; list[n++] = 1;
    CMD(4, 0, 7); list[n++] = 0; f(W / 2.f); f(H / 2.f); f(.5f); f(W / 2.f); f(H / 2.f); f(.5f);
    CMD(1, 1, 11); list[n++] = 3; list[n++] = 0; list[n++] = 0; for (i = 0; i < 8; i++) list[n++] = 0xfu << 27; use(1, 3);
    CMD(1, 2, 9); list[n++] = 4; list[n++] = 1 << 1 | 1 << 29; f(1); list[n++] = 0; list[n++] = 0; f(1); f(0); f(0); f(0); use(2, 4);
    CMD(1, 3, 5); list[n++] = 5; list[n++] = 1 | 1 << 1 | 1 << 2; list[n++] = 0; list[n++] = 0; f(0); use(3, 5);
    CMD(1, 5, 9); list[n++] = 6; list[n++] = 0; list[n++] = 0; list[n++] = 0; list[n++] = 31; list[n++] = 16; list[n++] = 0; list[n++] = 0; list[n++] = 31; use(5, 6);
    shader(7, 0, "VERT\nDCL IN[0]\nDCL IN[1]\nDCL OUT[0], POSITION\nDCL OUT[1], GENERIC[0]\n  0: MOV OUT[0], IN[0]\n  1: MOV OUT[1], IN[1]\n  2: END\n");
    shader(8, 1, "FRAG\nDCL IN[0], GENERIC[0], PERSPECTIVE\nDCL OUT[0], COLOR\n  0: MOV OUT[0], IN[0]\n  1: END\n");
    CMD(6, 0, 3); list[n++] = 32; list[n++] = 0; list[n++] = points.res;
    run(bos, 3); NEED("setting up", !err);

    if (c < 4)
    {
        win = CreateWindowA("STATIC", "3D through the graft", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 250, 110, W + 8, H + 28, NULL, NULL, NULL, NULL);
        SetWindowPos(win, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE); dc = GetDC(win);
    }
    t = GetTickCount();
    for (i = 0; i <= frames && bad < 5; i++)
    {
        MSG m;
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
        cube(points.at, (i == frames ? 0 : i) * 0.05f + 0.5f); /* the last picture is the first one again */
        memset(&x, 0, sizeof(x)); x.bo = points.bo; x.w = 36 * 32; x.h = x.d = 1; drm(TO_CARD, &x); NEED("sending the points", !err);
        CMD(7, 0, 8); list[n++] = 1 | 1 << 2; f(.05f); f(.04f); f(.12f); f(1); memcpy(&list[n], &d, 8); n += 2; list[n++] = 0;
        CMD(8, 0, 12); list[n++] = 0; list[n++] = 36; list[n++] = 4; list[n++] = 0; list[n++] = 1; list[n++] = 0; list[n++] = 0; list[n++] = 0; list[n++] = 0; list[n++] = 0; list[n++] = 35; list[n++] = 0;
        run(bos, 3); NEED("drawing", !err);
        memset(&x, 0, sizeof(x)); x.bo = colour.bo; x.w = W; x.h = H; x.d = 1; drm(FROM_CARD, &x); NEED("fetching the picture", !err);
        w.handle = colour.bo; drm(WAIT, &w); NEED("waiting for it", !err);
        if (dc) SetDIBitsToDevice(dc, 0, 0, W, H, 0, 0, 0, H, pic, &info, DIB_RGB_COLORS);
        if (!i) memcpy(first, pic, sizeof(first));
    }
    t = GetTickCount() - t; back = first[0];
    for (i = 0; i < W * H; i++) inside += first[i] != back;
    printf("background %08x, %d of %d points are cube, middle %08x\n", back, inside, W * H, first[H / 2 * W + W / 2]);
    NEED("the background is the colour we asked for", (back & 0xffffff) == 0x0d0a1f);
    NEED("a cube of the right size", inside > W * H / 10 && inside < W * H * 7 / 10);
    NEED("same scene, same picture", !memcmp(first, pic, sizeof(first)));
    printf("%d pictures in %lu ms, %lu a second\n", frames + 1, t, (frames + 1) * 1000ul / (t ? t : 1));
    { struct one o = { colour.bo }; drm(CLOSE, &o); NEED("giving it back", !err); }
    CloseHandle(door);
    printf("%s\n", bad ? "FAIL" : "PASS");
    return bad;
}
