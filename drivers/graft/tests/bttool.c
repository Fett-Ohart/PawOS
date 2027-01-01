/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     First words with the Bluetooth driver: starts it, switches the adapter on and lists what is around
 *              bttool DRIVER.SYS [\Device\Serial1]     output goes to the screen and to COM1
 */
#include <windows.h>
#include <winsvc.h>
#include <stdio.h>
#include <stdarg.h>
#include "pawbt.h"

static HANDLE Com;
static void Say(const char *f, ...)
{
    char s[600]; DWORD n; va_list a;
    va_start(a, f); n = _vsnprintf(s, sizeof(s) - 1, f, a); va_end(a);
    s[sizeof(s) - 1] = 0;
    fputs(s, stdout);
    if (Com) WriteFile(Com, s, (DWORD)strlen(s), &n, NULL);
}

static BOOL StartIt(const char *File, const char *Port)
{
    char Full[MAX_PATH], Image[MAX_PATH + 4];
    SC_HANDLE m = OpenSCManagerA(NULL, NULL, SC_MANAGER_ALL_ACCESS), s;
    HKEY k;
    BOOL ok;
    GetWindowsDirectoryA(Full, sizeof(Full));
    strcat(Full, "\\system32\\drivers\\lxbtwire.sys");
    if (!CopyFileA(File, Full, FALSE)) /* the live disc can't be written to */
    {
        GetTempPathA(sizeof(Full) - 20, Full);
        strcat(Full, "lxbtwire.sys");
        if (!CopyFileA(File, Full, FALSE)) Say("copying to %s: %lu\n", Full, GetLastError());
    }
    strcpy(Image, Full);
    s = CreateServiceA(m, "lxbtwire", NULL, SERVICE_ALL_ACCESS, SERVICE_KERNEL_DRIVER, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, Image, NULL, NULL, NULL, NULL, NULL);
    if (!s) s = OpenServiceA(m, "lxbtwire", SERVICE_ALL_ACCESS);
    if (!s) { Say("no service: %lu\n", GetLastError()); return FALSE; }
    if (Port && !RegOpenKeyA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\lxbtwire", &k)) { RegSetValueExA(k, "Port", 0, REG_SZ, (BYTE *)Port, (DWORD)strlen(Port) + 1); RegCloseKey(k); }
    ok = StartServiceA(s, 0, NULL) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING;
    Say("start: %s %lu\n", ok ? "ok" : "FAILED", ok ? 0 : GetLastError());
    return ok;
}

typedef struct { struct pawbt_call c; BYTE d[2048]; } CALL;
static int Ask(HANDLE h, CALL *c, DWORD In, DWORD Out)
{
    OVERLAPPED o = { 0 };
    DWORD n;
    o.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!DeviceIoControl(h, IOCTL_PAWBT, c, sizeof(c->c) + In, c, sizeof(c->c) + Out, &n, &o) && (GetLastError() != ERROR_IO_PENDING || !GetOverlappedResult(h, &o, &n, TRUE)))
        c->c.result = -100000 - (int)GetLastError();
    CloseHandle(o.hEvent);
    return c->c.result;
}

static HANDLE Mgmt;
static int Next(CALL *r, int ms) { ZeroMemory(r, sizeof(*r)); r->c.op = PAWBT_RECEIVE; r->c.size = sizeof(r->d); r->c.ms = ms; return Ask(Mgmt, r, 0, sizeof(r->d)); }
static void Show(CALL *r, int n)
{
    int i, code = *(WORD *)r->d; BYTE *p = r->d + 6;
    if (code == 0x12)
    {
        int len = *(WORD *)(p + 12), at = 14; char name[64] = "";
        while (at + 1 < 14 + len && p[at]) { if (p[at + 1] == 9 || p[at + 1] == 8) { int l = min(p[at] - 1, 63); memcpy(name, p + at + 2, l); name[l] = 0; } at += p[at] + 1; }
        Say("FOUND %02X:%02X:%02X:%02X:%02X:%02X type %d rssi %d \"%s\"\n", p[5], p[4], p[3], p[2], p[1], p[0], p[6], (signed char)p[7], name);
        return;
    }
    Say("event %02x index %d:", code, *(WORD *)(r->d + 2));
    for (i = 6; i < n && i < 60; i++) Say(" %02x", r->d[i]);
    Say("\n");
}
static int Command(WORD Op, WORD Index, const void *Data, WORD Size, CALL *r)
{
    CALL c; int n, tries = 50;
    ZeroMemory(&c, sizeof(c.c));
    *(WORD *)c.d = Op; *(WORD *)(c.d + 2) = Index; *(WORD *)(c.d + 4) = Size;
    memcpy(c.d + 6, Data, Size);
    c.c.op = PAWBT_SEND; c.c.size = 6 + Size; c.c.ms = 1000;
    n = Ask(Mgmt, &c, c.c.size, 0);
    if (n < 0) { Say("command %02x: can't send, %d\n", Op, n); return -1; }
    while (tries--)
    {
        n = Next(r, 10000);
        if (n < 0) { Say("command %02x: no answer, %d\n", Op, n); return -1; }
        if ((*(WORD *)r->d == 1 || *(WORD *)r->d == 2) && *(WORD *)(r->d + 6) == Op) { Say("command %02x: status %d\n", Op, r->d[8]); return r->d[8]; }
        Show(r, n);
    }
    return -1;
}

static int Test(int argc, char **argv)
{
    static CALL r;
    struct pawbt_hci a = { PAWBT_FAMILY, PAWBT_HCI_NONE, PAWBT_HCI_CONTROL };
    BYTE on = 1, kinds = 7;
    DWORD end;
    int n, i;

    Com = CreateFileA("\\\\.\\COM1", GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (Com == INVALID_HANDLE_VALUE) Com = NULL;
    if (argc > 1 && !StartIt(argv[1], argc > 2 ? argv[2] : NULL)) return 1;
    if (argc > 3) return 0; /* "start": only that */
    Mgmt = CreateFileW(PAWBT_DEVICE, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (Mgmt == INVALID_HANDLE_VALUE) { Say("no door: %lu\n", GetLastError()); return 1; }
    ZeroMemory(&r, sizeof(r)); r.c.op = PAWBT_NEW; r.c.a = PAWBT_RAW; r.c.b = PAWBT_HCI;
    Say("new: %d\n", Ask(Mgmt, &r, 0, 0));
    r.c.op = PAWBT_BIND; memcpy(r.c.name, &a, sizeof(a)); r.c.name_size = sizeof(a);
    Say("bind: %d\n", Ask(Mgmt, &r, 0, 0));
    if (Command(1, 0xFFFF, NULL, 0, &r)) return 1;
    Say("management version %d.%d\n", r.d[9], *(WORD *)(r.d + 10));
    for (i = 0; i < 20; i++) { if (Command(3, 0xFFFF, NULL, 0, &r)) return 1; if (*(WORD *)(r.d + 9)) break; Sleep(500); }
    Say("%d adapters\n", *(WORD *)(r.d + 9));
    if (Command(4, 0, NULL, 0, &r)) return 1;
    Say("adapter %02X:%02X:%02X:%02X:%02X:%02X, version %d, can %08x, is %08x\n", r.d[14], r.d[13], r.d[12], r.d[11], r.d[10], r.d[9], r.d[15], *(DWORD *)(r.d + 18), *(DWORD *)(r.d + 22));
    Command(0xD, 0, &on, 1, &r);
    Command(0xB, 0, &on, 1, &r);
    if (Command(5, 0, &on, 1, &r)) return 1;
    Command(0x23, 0, &kinds, 1, &r);
    for (end = GetTickCount() + 15000; (int)(end - GetTickCount()) > 0;) if ((n = Next(&r, 1000)) > 0) Show(&r, n);
    return 0;
}

int main(int argc, char **argv) { int e = Test(argc, argv); Say("DONE %d\n", e); return e; }
