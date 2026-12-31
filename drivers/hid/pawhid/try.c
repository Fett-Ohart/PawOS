/*
 * PROJECT:     PawOS gadgets that a program feeds
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Try it out: a made-up keyboard types, a made-up mouse moves. Not part of the build:
 *              x86_64-w64-mingw32-gcc -I sdk/include/reactos/drivers -o try.exe try.c -ladvapi32 -lsetupapi -lcfgmgr32
 *              try install FOLDER   puts pawhidbus.sys and pawhid.sys from FOLDER into a running PawOS without them
 *              try keys TEXT | try mouse | try many
 */
#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <stdio.h>
#include "pawhid.h"

static HANDLE Com;
static void Say(const char *f, ...) { char s[600]; DWORD n; va_list a; va_start(a, f); vsnprintf(s, sizeof(s), f, a); va_end(a); printf("%s", s); fflush(stdout); if (Com) WriteFile(Com, s, (DWORD)strlen(s), &n, NULL); }

static const BYTE Keys[] = { 5,1,9,6,0xA1,1,5,7,0x19,0xE0,0x29,0xE7,0x15,0,0x25,1,0x75,1,0x95,8,0x81,2,0x95,1,0x75,8,0x81,1,0x95,5,0x75,1,5,8,0x19,1,0x29,5,0x91,2,0x95,1,0x75,3,0x91,1,0x95,6,0x75,8,0x15,0,0x26,0xFF,0,5,7,0x19,0,0x29,0xFF,0x81,0,0xC0 };
static const BYTE Mouse[] = { 5,1,9,2,0xA1,1,9,1,0xA1,0,5,9,0x19,1,0x29,3,0x15,0,0x25,1,0x95,3,0x75,1,0x81,2,0x95,1,0x75,5,0x81,1,5,1,9,0x30,9,0x31,9,0x38,0x15,0x81,0x25,0x7F,0x75,8,0x95,3,0x81,6,0xC0,0xC0 };

static BOOL Do(HANDLE h, DWORD Code, const void *In, DWORD n, void *Out, DWORD Room, DWORD *Got)
{
    OVERLAPPED o = { 0 }; BOOL ok; DWORD d;
    o.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    ok = DeviceIoControl(h, Code, (void *)In, n, Out, Room, &d, &o);
    if (!ok && GetLastError() == ERROR_IO_PENDING) ok = GetOverlappedResult(h, &o, &d, TRUE);
    if (Got) *Got = d;
    n = GetLastError(); CloseHandle(o.hEvent); SetLastError(n);
    return ok;
}

static HANDLE Plug(const BYTE *d, int n, const WCHAR *Name, const WCHAR *Serial, WORD Product)
{
    struct { PAWHID_GADGET g; BYTE d[300]; } c = { { 0x1209, Product, 0x100, (WORD)n } };
    HANDLE h = CreateFileW(PAWHID_DEVICE, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (h == INVALID_HANDLE_VALUE) { Say("door: %lu\n", GetLastError()); return NULL; }
    wcscpy(c.g.Name, Name); wcscpy(c.g.Maker, L"Rune Paw"); wcscpy(c.g.Serial, Serial);
    memcpy(c.d, d, n);
    if (!Do(h, IOCTL_PAWHID_CREATE, &c, sizeof(c.g) + n, NULL, 0, NULL)) { Say("create: %lu\n", GetLastError()); CloseHandle(h); return NULL; }
    return h;
}

static DWORD WINAPI Wishes(void *h)
{
    static PAWHID_WISH w; DWORD n;
    while (Do(h, IOCTL_PAWHID_NEXT, NULL, 0, &w, sizeof(w), &n))
    {
        Say("wish %lu: what %lu report %lu size %lu first %02x\n", w.Id, w.What, w.Report, w.Size, w.Data[0]);
        if (w.What != PAWHID_OUTPUT) { w.Status = 0; w.Size = 0; Do(h, IOCTL_PAWHID_ANSWER, &w, sizeof(w), NULL, 0, NULL); }
    }
    return 0;
}

static void Put(const char *Service, const char *Folder)
{
    char k[200], f[MAX_PATH], t[MAX_PATH]; HKEY h; DWORD one = 1, three = 3;
    sprintf(f, "%s\\%s.sys", Folder, Service); GetTempPathA(200, t); strcat(t, Service); strcat(t, ".sys");
    if (!CopyFileA(f, t, FALSE)) Say("copy %s: %lu\n", f, GetLastError());
    sprintf(f, "\\??\\%s", t); sprintf(k, "SYSTEM\\CurrentControlSet\\Services\\%s", Service);
    RegCreateKeyA(HKEY_LOCAL_MACHINE, k, &h);
    RegSetValueExA(h, "ImagePath", 0, REG_EXPAND_SZ, (BYTE *)f, (DWORD)strlen(f) + 1); RegSetValueExA(h, "Type", 0, REG_DWORD, (BYTE *)&one, 4);
    RegSetValueExA(h, "Start", 0, REG_DWORD, (BYTE *)&three, 4); RegSetValueExA(h, "ErrorControl", 0, REG_DWORD, (BYTE *)&one, 4); RegCloseKey(h);
}

int main(int argc, char **argv)
{
    HANDLE h; int i; BYTE r[8];
    Com = CreateFileA("\\\\.\\COM1", GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL); if (Com == INVALID_HANDLE_VALUE) Com = NULL;
    if (argc > 2 && !strcmp(argv[1], "install"))
    {
        HKEY k; DEVINST d; DWORD zero = 0;
        static const char *const Need[] = { "hidclass.sys", "hidparse.sys" }; /* NT looks for them next to pawhid.sys */
        for (i = 0; i < 2; i++) { char f[MAX_PATH], t[MAX_PATH]; sprintf(f, "%s\\%s", argv[2], Need[i]); GetTempPathA(200, t); strcat(t, Need[i]); if (!CopyFileA(f, t, FALSE)) Say("copy %s: %lu\n", f, GetLastError()); }
        Put("pawhidbus", argv[2]); Put("pawhid", argv[2]);
        RegCreateKeyA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Control\\CriticalDeviceDatabase\\PAWHID#DEVICE", &k);
        RegSetValueExA(k, "Service", 0, REG_SZ, (BYTE *)"pawhid", 7); RegSetValueExA(k, "ClassGUID", 0, REG_SZ, (BYTE *)"{745a17a0-74d3-11d0-b6fe-00a0c90f57da}", 39); RegCloseKey(k);
        i = RegCreateKeyA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Enum\\Root\\PAWHIDBUS\\0000", &k);
        RegSetValueExA(k, "Service", 0, REG_SZ, (BYTE *)"pawhidbus", 10); RegSetValueExA(k, "ConfigFlags", 0, REG_DWORD, (BYTE *)&zero, 4);
        RegSetValueExA(k, "ClassGUID", 0, REG_SZ, (BYTE *)"{4D36E97D-E325-11CE-BFC1-08002BE10318}", 39); RegCloseKey(k);
        Say("registry: %d\n", i);
        i = CM_Locate_DevNodeA(&d, NULL, 0); Say("root: %d\n", i);
        i = CM_Reenumerate_DevNode(d, 0); Say("look again: %d\n", i);
        for (i = 0; i < 20; i++) { h = CreateFileW(PAWHID_DEVICE, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL); if (h != INVALID_HANDLE_VALUE) break; Sleep(500); }
        Say("door after %d: %s\n", i, h != INVALID_HANDLE_VALUE ? "open" : "NOT THERE");
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "keys"))
    {
        char *c = argv[2];
        if (!(h = Plug(Keys, sizeof(Keys), L"Made-up keyboard", L"TRYKEYS1", 1))) return 1;
        CreateThread(NULL, 0, Wishes, h, 0, NULL);
        Say("plugged in\n"); Sleep(6000);
        for (; *c; c++)
        {
            memset(r, 0, 8); r[2] = *c == ' ' ? 0x2C : *c == '|' ? 0x28 : (BYTE)(tolower(*c) - 'a' + 4);
            Do(h, IOCTL_PAWHID_INPUT, r, 8, NULL, 0, NULL); memset(r, 0, 8); Do(h, IOCTL_PAWHID_INPUT, r, 8, NULL, 0, NULL); Sleep(20);
        }
        Sleep(1000); CloseHandle(h); Say("unplugged\n"); Sleep(2000); Say("DONE\n");
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "mouse"))
    {
        POINT a, b;
        if (!(h = Plug(Mouse, sizeof(Mouse), L"Made-up mouse", L"TRYMOUSE1", 2))) return 1;
        Sleep(6000); GetCursorPos(&a);
        for (i = 0; i < 40; i++) { BYTE m[4] = { 0, 5, 3, 0 }; Do(h, IOCTL_PAWHID_INPUT, m, 4, NULL, 0, NULL); Sleep(10); }
        Sleep(300); GetCursorPos(&b); Say("moved from %ld,%ld to %ld,%ld\n", a.x, a.y, b.x, b.y);
        CloseHandle(h); Sleep(1500); Say("DONE\n");
        return 0;
    }
    for (i = 0; i < 30; i++) { h = Plug(i & 1 ? Keys : Mouse, i & 1 ? sizeof(Keys) : sizeof(Mouse), L"In and out", L"TRYMANY", 3); if (!h) return 1; Sleep((i * 77) % 700); CloseHandle(h); }
    Sleep(2000); Say("DONE\n");
    return 0;
}
