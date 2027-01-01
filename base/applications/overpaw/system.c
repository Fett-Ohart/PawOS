/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What PawOS itself can do today: picture sizes, screenshots, the processor
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#include "overpaw.h"


MODE Modes[200];
int ModeCount;
MODE ModeNow;
double ModeBack;
static MODE Before;

static int order(const void *a, const void *b)
{
    const MODE *x = a, *y = b;
    return x->w != y->w ? y->w - x->w : x->h != y->h ? y->h - x->h : y->hz - x->hz;
}

void modes_load(void)
{
    DEVMODEW d;
    int i, k;

    ModeCount = 0;
    ZeroMemory(&d, sizeof(d));
    d.dmSize = sizeof(d);
    for (i = 0; ModeCount < ARRAYSIZE(Modes) && EnumDisplaySettingsW(NULL, i, &d); i++)
    {
        MODE m = {d.dmPelsWidth, d.dmPelsHeight, d.dmDisplayFrequency};
        if (d.dmBitsPerPel != 32 || m.h < 480)
            continue;
        for (k = 0; k < ModeCount && memcmp(&Modes[k], &m, sizeof(m)); k++)
            ;
        if (k == ModeCount)
            Modes[ModeCount++] = m;
    }
    qsort(Modes, ModeCount, sizeof(MODE), order);
    if (EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &d))
    {
        ModeNow.w = d.dmPelsWidth;
        ModeNow.h = d.dmPelsHeight;
        ModeNow.hz = d.dmDisplayFrequency;
    }
}

static BOOL set(const MODE *m, DWORD flags)
{
    DEVMODEW d;
    ZeroMemory(&d, sizeof(d));
    d.dmSize = sizeof(d);
    d.dmPelsWidth = m->w;
    d.dmPelsHeight = m->h;
    d.dmBitsPerPel = 32;
    d.dmDisplayFrequency = m->hz;
    d.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | (m->hz > 1 ? DM_DISPLAYFREQUENCY : 0);
    return ChangeDisplaySettingsW(&d, flags) == DISP_CHANGE_SUCCESSFUL;
}

/* Comes back by itself after 15 seconds: a screen that stays black can't be clicked. */
BOOL mode_try(const MODE *m)
{
    if (!ModeBack)
        Before = ModeNow;
    if (!set(m, 0))
        return FALSE;
    ModeBack = seconds() + 15;
    modes_load();
    return TRUE;
}

void mode_keep(void)
{
    ModeBack = 0;
    set(&ModeNow, CDS_UPDATEREGISTRY);
}

void mode_back(void)
{
    ModeBack = 0;
    set(&Before, 0);
    modes_load();
}

double cpu_busy(void)
{
    static ULONGLONG idle0, all0;
    FILETIME i, k, u;
    ULONGLONG idle, all;
    double v = NONE;

    if (!GetSystemTimes(&i, &k, &u))
        return NONE;
#define T(x) (((ULONGLONG)(x).dwHighDateTime << 32) | (x).dwLowDateTime)
    idle = T(i);
    all = T(k) + T(u); /* the kernel's time has the idle time in it */
    if (all0 && all > all0)
        v = 100.0 - 100.0 * (double)(LONGLONG)(idle - idle0) / (double)(LONGLONG)(all - all0);
    idle0 = idle;
    all0 = all;
    return HAVE(v) ? max(0, min(100, v)) : NONE;
}

static void reg_text(const WCHAR *key, const WCHAR *name, char *out, int size)
{
    WCHAR t[128] = L"";
    DWORD n = sizeof(t) - sizeof(WCHAR), type;
    HKEY k;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_READ, &k) != ERROR_SUCCESS)
        return;
    if (RegQueryValueExW(k, name, NULL, &type, (BYTE *)t, &n) == ERROR_SUCCESS && type == REG_SZ)
        WideCharToMultiByte(CP_UTF8, 0, t, -1, out, size, NULL, NULL);
    RegCloseKey(k);
}

void pc_describe(char *cpu, char *ram, char *adapter, char *driver, int size)
{
    MEMORYSTATUSEX ms = {sizeof(ms)};
    DISPLAY_DEVICEW d;
    char *p;

    lstrcpyA(cpu, "Unknown");
    lstrcpyA(adapter, "Unknown");
    lstrcpyA(driver, "Unknown");
    reg_text(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString", cpu, size);
    for (p = cpu; *p == ' '; p++)
        ;
    MoveMemory(cpu, p, lstrlenA(p) + 1);
    GlobalMemoryStatusEx(&ms);
    _snprintf(ram, size, "%.1f GB", ms.ullTotalPhys / 1073741824.0);
    ZeroMemory(&d, sizeof(d));
    d.cb = sizeof(d);
    if (EnumDisplayDevicesW(NULL, 0, &d, 0))
    {
        const WCHAR *key = d.DeviceKey;
        WideCharToMultiByte(CP_UTF8, 0, d.DeviceString, -1, adapter, size, NULL, NULL);
        /* \Registry\Machine\System\CurrentControlSet\Services\NAME\Device0 */
        key = wcsstr(key, L"ervices\\");
        if (key)
        {
            WideCharToMultiByte(CP_UTF8, 0, key + 8, -1, driver, size, NULL, NULL);
            driver[strcspn(driver, "\\")] = 0;
        }
    }
}

BOOL own_folder(WCHAR *path, const WCHAR *file, int csidl)
{
    WCHAR dir[MAX_PATH];
    int i;
    lstrcpyW(path, L"?:\\"); /* a name that can only fail */
    /* The temp folder is for when the real place can't be made, as on the live disc. */
    for (i = 0; i < 2; i++)
    {
        if (i || FAILED(SHGetFolderPathW(NULL, csidl | CSIDL_FLAG_CREATE, NULL, 0, dir)) || lstrlenW(dir) > MAX_PATH - 80)
        {
            DWORD n = GetTempPathW(MAX_PATH - 80, dir);
            if (!n || n > MAX_PATH - 80)
                break;
            dir[n - 1] = 0;
        }
        lstrcatW(dir, L"\\Overpaw");
        CreateDirectoryW(dir, NULL);
        wsprintfW(path, L"%s\\%s", dir, file);
        if (GetFileAttributesW(dir) != INVALID_FILE_ATTRIBUTES)
            return TRUE;
    }
    return FALSE;
}

/* ---- what the BIOS says about the mainboard and the memory (SMBIOS, a list the BIOS leaves for everybody) ---- */

static void bios_text(const BYTE *p, const BYTE *end, int number, char *out, int size)
{
    out[0] = 0;
    while (number > 1 && p < end && *p)
    {
        while (p < end && *p)
            p++;
        p++;
        number--;
    }
    if (!number)
        return;
    while (p < end && *p && size > 1)
        *out++ = *p++, size--;
    *out = 0;
}

int memory_speed(char *board, int size)
{
    DWORD n = GetSystemFirmwareTable(0x52534D42 /* RSMB */, 0, NULL, 0);
    BYTE *all = n > 8 ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n) : NULL, *p, *q, *end;
    int slowest = 0, v;

    board[0] = 0;
    if (!all)
        return 0;
    n = min(n, GetSystemFirmwareTable(0x52534D42 /* RSMB */, 0, all, n));
    end = all + n;
    /* Each entry: kind, length, number, its fields, then texts, then two zeros. */
    for (p = all + 8; p + 4 <= end && p[1] >= 4 && p + p[1] <= end; p = q + 2)
    {
        for (q = p + p[1]; q + 1 < end && (q[0] || q[1]); q++)
            ;
        if (p[0] == 2 && p[1] > 4 && !board[0])
            bios_text(p + p[1], end, p[4], board, size);
        /* Memory stick: size at 0x0C, 0 = an empty place; the speed it runs at, at 0x20. */
        if (p[0] == 17 && p[1] >= 0x22 && (p[0x0C] || p[0x0D]))
        {
            v = p[0x20] | p[0x21] << 8;
            if (v && v != 0xFFFF && (!slowest || v < slowest))
                slowest = v;
        }
    }
    HeapFree(GetProcessHeap(), 0, all);
    return slowest;
}

/* ---- screenshots ---- */

/* GDI+'s flat functions, as its C++ headers can't be used from C. */
typedef struct { UINT32 version; void *callback; BOOL a, b; } GDIP_START;
int WINAPI GdiplusStartup(ULONG_PTR *token, const GDIP_START *in, void *out);
void WINAPI GdiplusShutdown(ULONG_PTR token);
int WINAPI GdipCreateBitmapFromHBITMAP(HBITMAP bmp, HPALETTE pal, void **out);
int WINAPI GdipSaveImageToFile(void *image, const WCHAR *path, const CLSID *encoder, const void *params);
int WINAPI GdipDisposeImage(void *image);

BOOL screenshot(char *said, int size)
{
    static const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    GDIP_START in = {1};
    ULONG_PTR token;
    WCHAR path[MAX_PATH], name[64];
    SYSTEMTIME t;
    HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
    int x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int w = GetSystemMetrics(SM_CXVIRTUALSCREEN), h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h), old = SelectObject(dc, bmp);
    void *image = NULL;
    BOOL ok = BitBlt(dc, 0, 0, w, h, screen, x, y, SRCCOPY);

    SelectObject(dc, old);
    GetLocalTime(&t);
    wsprintfW(name, L"Screenshot %04d-%02d-%02d %02d-%02d-%02d.png", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    own_folder(path, name, CSIDL_MYPICTURES);
    if (ok && GdiplusStartup(&token, &in, NULL) == 0)
    {
        ok = GdipCreateBitmapFromHBITMAP(bmp, NULL, &image) == 0 && GdipSaveImageToFile(image, path, &png, NULL) == 0;
        if (image)
            GdipDisposeImage(image);
        GdiplusShutdown(token);
    }
    else
        ok = FALSE;
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
    if (ok)
    {
        lstrcpyA(said, "Saved: ");
        WideCharToMultiByte(CP_UTF8, 0, path, -1, said + 7, size - 7, NULL, NULL);
        said[size - 1] = 0;
    }
    else
        lstrcpynA(said, CanSave ? "The screenshot couldn't be saved." : "The screenshot couldn't be saved: there's no disk here to write to.", size);
    return ok;
}

/* ---- the log: a line a second, on the disk at once, so it survives a freeze ---- */

static HANDLE Log = INVALID_HANDLE_VALUE;

void log_stop(void)
{
    if (Log != INVALID_HANDLE_VALUE)
        CloseHandle(Log);
    Log = INVALID_HANDLE_VALUE;
}

void log_line(void)
{
    char line[512];
    SYSTEMTIME t;
    DWORD n = 0, done;
    int m;

    GetLocalTime(&t);
    if (Log == INVALID_HANDLE_VALUE)
    {
        WCHAR path[MAX_PATH], name[64];
        wsprintfW(name, L"Log %04d-%02d-%02d %02d-%02d-%02d.csv", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        own_folder(path, name, CSIDL_PERSONAL);
        Log = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
        if (Log == INVALID_HANDLE_VALUE)
        {
            Options.log = 0;
            say("The log couldn't be started.");
            return;
        }
        n = wsprintfA(line, "\xEF\xBB\xBFTime");
        for (m = 0; m < M_COUNT; m++)
            n += wsprintfA(line + n, ",%s (%s)", Metrics[m].name, Metrics[m].unit);
        n += wsprintfA(line + n, "\r\n");
        WriteFile(Log, line, n, &done, NULL);
    }
    n = wsprintfA(line, "%02d:%02d:%02d", t.wHour, t.wMinute, t.wSecond);
    for (m = 0; m < M_COUNT; m++)
    {
        line[n++] = ',';
        if (HAVE(metric_now(m)))
            n += sprintf(line + n, Metrics[m].digits, metric_now(m));
    }
    n += wsprintfA(line + n, "\r\n");
    WriteFile(Log, line, n, &done, NULL);
    FlushFileBuffers(Log);
}
