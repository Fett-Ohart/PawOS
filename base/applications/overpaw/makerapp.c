/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The app that comes with the maker's driver: kept from starting until the person wants it
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Nothing is deleted, patched or blocked. Only two ordinary settings change, and the old ones are written down in
 * HKLM\SOFTWARE\PawOS\Graphics\MakerApps so that the switch puts them back:
 *  - programs that start at logon get the same "off" mark that Windows' Task Manager gives them (StartupApproved)
 *  - services that belong to the app, and only those, are set to Disabled
 * The services the driver itself needs stay as they are: NVDisplay.ContainerLocalSystem, "AMD External Events Utility"
 * and "AMD Crash Defender Service".
 */
#include "overpaw.h"
#include "maker.h"
#include <winsvc.h>

#define BOOK L"SOFTWARE\\PawOS\\Graphics\\MakerApps\\"
#define RUN L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define APPROVED L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run"

MAKERAPP Apps[2] = {{VENDOR_AMD, "AMD Software (Adrenalin)"}, {VENDOR_NVIDIA, "The NVIDIA app"}};

typedef struct PLACE { int app; const char *name; const WCHAR *path; } PLACE;
/* The newest first; below %ProgramFiles%. */
static const PLACE Places[] =
{
    {0, "AMD Software (Adrenalin)", L"AMD\\CNext\\CNext\\RadeonSoftware.exe"},
    {0, "Radeon Settings", L"AMD\\CNext\\CNext\\RadeonSettings.exe"},
    {1, "The NVIDIA app", L"NVIDIA Corporation\\NVIDIA app\\CEF\\NVIDIA app.exe"},
    {1, "GeForce Experience", L"NVIDIA Corporation\\NVIDIA GeForce Experience\\NVIDIA GeForce Experience.exe"},
};
/* Parts of the path that say a program at logon belongs to the app and not to the driver. */
static const WCHAR *const Marks[2][3] = {{L"\\amd\\cnext\\", NULL}, {L"\\nvidia app\\", L"\\nvidia geforce experience\\", NULL}};
static const WCHAR *const Services[2][3] = {{L"AUEPLauncher", NULL}, {L"NvContainerLocalSystem", L"FvSvc", NULL}};

static HKEY book(const MAKERAPP *a, const WCHAR *sub, REGSAM how)
{
    WCHAR path[128];
    HKEY key;
    wsprintfW(path, BOOK L"%S%s", maker_name(a->vendor), sub);
    if (how == KEY_READ)
        return RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, how, &key) == ERROR_SUCCESS ? key : NULL;
    return RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, how, NULL, &key, NULL) == ERROR_SUCCESS ? key : NULL;
}

static int noted(const MAKERAPP *a, const WCHAR *name)
{
    DWORD v = 0, n = sizeof(v);
    HKEY key = book(a, L"", KEY_READ);
    if (!key)
        return 0;
    if (RegQueryValueExW(key, name, NULL, NULL, (BYTE *)&v, &n) != ERROR_SUCCESS)
        v = 0;
    RegCloseKey(key);
    return (int)v;
}

static BOOL note(const MAKERAPP *a, const WCHAR *sub, const WCHAR *name, DWORD v)
{
    HKEY key = book(a, sub, KEY_WRITE);
    BOOL ok;
    if (!key)
        return FALSE;
    ok = RegSetValueExW(key, name, 0, REG_DWORD, (BYTE *)&v, sizeof(v)) == ERROR_SUCCESS;
    RegCloseKey(key);
    return ok;
}

/* ---- programs at logon ---- */

static BOOL startup_off(const MAKERAPP *a, HKEY root, const WCHAR *who)
{
    int side = (int)(a - Apps), i, k;
    WCHAR name[128], cmd[MAX_PATH * 2], entry[136];
    BYTE mark[12];
    BOOL ok = TRUE;
    HKEY run, app;

    if (RegOpenKeyExW(root, RUN, 0, KEY_READ, &run) != ERROR_SUCCESS)
        return TRUE;
    for (i = 0;; i++)
    {
        DWORD n = ARRAYSIZE(name), size = sizeof(cmd) - sizeof(WCHAR), type;
        LONG got;
        ZeroMemory(cmd, sizeof(cmd));
        got = RegEnumValueW(run, i, name, &n, NULL, &type, (BYTE *)cmd, &size);
        if (got == ERROR_NO_MORE_ITEMS)
            break;
        if (got != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ))
            continue;
        CharLowerW(cmd);
        for (k = 0; Marks[side][k] && !wcsstr(cmd, Marks[side][k]); k++)
            ;
        if (!Marks[side][k])
            continue;
        if (RegCreateKeyExW(root, APPROVED, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &app, NULL) != ERROR_SUCCESS)
        {
            ok = FALSE;
            continue;
        }
        size = sizeof(mark);
        if (RegQueryValueExW(app, name, NULL, NULL, mark, &size) != ERROR_SUCCESS || !size || !(mark[0] & 1))
        {
            /* An odd first byte is "off", then comes the time. */
            ZeroMemory(mark, sizeof(mark));
            mark[0] = 3;
            GetSystemTimeAsFileTime((FILETIME *)(mark + 4));
            wsprintfW(entry, L"%s%s", who, name);
            if (!note(a, L"\\Startup", entry, 1) || RegSetValueExW(app, name, 0, REG_BINARY, mark, sizeof(mark)) != ERROR_SUCCESS)
                ok = FALSE;
        }
        RegCloseKey(app);
    }
    RegCloseKey(run);
    return ok;
}

static BOOL startup_back(const MAKERAPP *a)
{
    WCHAR entry[136];
    HKEY list = book(a, L"\\Startup", KEY_ALL_ACCESS), app;
    BOOL ok = TRUE;
    int i = 0;

    if (!list)
        return TRUE;
    for (;;)
    {
        DWORD n = ARRAYSIZE(entry);
        LONG got;
        if (RegEnumValueW(list, i, entry, &n, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        got = RegOpenKeyExW(entry[0] == 'M' ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER, APPROVED, 0, KEY_WRITE, &app);
        if (got == ERROR_SUCCESS)
        {
            got = RegDeleteValueW(app, entry + 1);
            RegCloseKey(app);
        }
        if (got != ERROR_SUCCESS && got != ERROR_FILE_NOT_FOUND)
            ok = FALSE, i++;
        else if (RegDeleteValueW(list, entry) != ERROR_SUCCESS)
            i++;
    }
    RegCloseKey(list);
    return ok;
}

/* ---- the app's own services ---- */

static BOOL services_off(const MAKERAPP *a)
{
    int side = (int)(a - Apps), i;
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), s;
    union { QUERY_SERVICE_CONFIGW q; BYTE room[8192]; } c;
    SERVICE_STATUS st;
    BOOL ok = TRUE;
    DWORD n;

    if (!all)
        return FALSE;
    for (i = 0; Services[side][i]; i++)
    {
        s = OpenServiceW(all, Services[side][i], SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG | SERVICE_STOP);
        if (!s)
        {
            ok = ok && GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST;
            continue;
        }
        if (!QueryServiceConfigW(s, &c.q, sizeof(c), &n))
            ok = FALSE;
        else if (c.q.dwStartType != SERVICE_DISABLED)
        {
            if (note(a, L"\\Services", Services[side][i], c.q.dwStartType) &&
                ChangeServiceConfigW(s, SERVICE_NO_CHANGE, SERVICE_DISABLED, SERVICE_NO_CHANGE, NULL, NULL, NULL, NULL, NULL, NULL, NULL))
                ControlService(s, SERVICE_CONTROL_STOP, &st);
            else
                ok = FALSE;
        }
        CloseServiceHandle(s);
    }
    CloseServiceHandle(all);
    return ok;
}

static BOOL services_back(const MAKERAPP *a)
{
    int side = (int)(a - Apps), i;
    SC_HANDLE all = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), s;
    HKEY list = book(a, L"\\Services", KEY_ALL_ACCESS);
    BOOL ok = TRUE;

    /* Only services from our own list, whatever else may stand in the registry. */
    for (i = 0; all && list && Services[side][i]; i++)
    {
        DWORD type, n = sizeof(type);
        if (RegQueryValueExW(list, Services[side][i], NULL, NULL, (BYTE *)&type, &n) != ERROR_SUCCESS || type > SERVICE_DEMAND_START)
            continue;
        s = OpenServiceW(all, Services[side][i], SERVICE_CHANGE_CONFIG | SERVICE_START);
        if (!s)
        {
            if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST)
                RegDeleteValueW(list, Services[side][i]);
            else
                ok = FALSE;
            continue;
        }
        if (ChangeServiceConfigW(s, SERVICE_NO_CHANGE, type, SERVICE_NO_CHANGE, NULL, NULL, NULL, NULL, NULL, NULL, NULL))
        {
            RegDeleteValueW(list, Services[side][i]);
            if (type == SERVICE_AUTO_START)
                StartServiceW(s, 0, NULL);
        }
        else
            ok = FALSE;
        CloseServiceHandle(s);
    }
    ok = ok && all && list;
    if (list)
        RegCloseKey(list);
    if (all)
        CloseServiceHandle(all);
    return ok;
}

static BOOL switch_off(MAKERAPP *a)
{
    BOOL ok = startup_off(a, HKEY_LOCAL_MACHINE, L"M");
    ok = startup_off(a, HKEY_CURRENT_USER, L"U") && ok;
    ok = services_off(a) && ok;
    a->failed = !ok;
    return ok;
}

/* ---- for the rest of Overpaw ---- */

MAKERAPP *app_new(void)
{
    MAKERAPP *fresh = NULL;
    WCHAR base[MAX_PATH];
    int i, k;

    if (!GetEnvironmentVariableW(L"ProgramFiles", base, MAX_PATH - 100))
        return NULL;
    for (i = 0; i < 2; i++)
    {
        MAKERAPP *a = &Apps[i];
        a->there = FALSE;
        for (k = 0; k < ARRAYSIZE(Places) && !a->there; k++)
        {
            if (Places[k].app != i)
                continue;
            wsprintfW(a->exe, L"%s\\%s", base, Places[k].path);
            a->there = GetFileAttributesW(a->exe) != INVALID_FILE_ATTRIBUTES;
            if (a->there)
                a->name = Places[k].name;
        }
        a->on = a->there && noted(a, L"Wanted");
        if (!a->there || a->on)
            continue;
        /* Every time: an update of the driver may have switched its app on again. */
        if (switch_off(a) && !noted(a, L"Said"))
        {
            note(a, L"", L"Said", 1);
            fresh = a;
        }
    }
    return fresh;
}

MAKERAPP *app_in_charge(int vendor)
{
    int i;
    for (i = 0; i < 2; i++)
        if (Apps[i].there && Apps[i].on && (!vendor || Apps[i].vendor == vendor))
            return &Apps[i];
    return NULL;
}

BOOL app_switch(MAKERAPP *a, BOOL on)
{
    BOOL ok;
    if (!note(a, L"", L"Wanted", on))
        return FALSE;
    note(a, L"", L"Said", 1);
    a->on = on;
    if (!on)
        return switch_off(a);
    ok = startup_back(a);
    ok = services_back(a) && ok;
    return ok;
}

void app_open(const MAKERAPP *a)
{
    WCHAR dir[MAX_PATH], *p;
    lstrcpyW(dir, a->exe);
    p = wcsrchr(dir, '\\');
    if (p)
        *p = 0;
    if ((INT_PTR)ShellExecuteW(NULL, NULL, a->exe, NULL, dir, SW_SHOWNORMAL) <= 32)
        say("%s didn't open.", a->name);
}

/* ---- overpaw /check and /note ---- */

/* The desktop waits for this one before it starts any program, so it looks and is gone. */
int app_check(void)
{
    if (app_new())
        ShellExecuteW(NULL, NULL, L"overpaw.exe", L"/note", NULL, SW_SHOWNORMAL);
    return 0;
}

const char *app_driver_words(const MAKERAPP *a)
{
    static char t[160];
    BOOL open = FALSE;
    int i;

    for (i = 0; i < FoundCount; i++)
    {
        if (Found[i].vendor != a->vendor)
            continue;
        if (Found[i].driver == DRIVER_MAKER)
            return "Your driver is untouched and works as normal.";
        open |= Found[i].driver == DRIVER_OURS;
    }
    _snprintf(t, sizeof(t) - 1, open ? "%s's own driver isn't in use: the card runs on PawOS's open driver." : "%s's own driver isn't in use right now.", maker_name(a->vendor));
    return t;
}

#define WM_NOTE (WM_APP + 1)

static LRESULT CALLBACK check_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NOTE && (lp == NIN_BALLOONUSERCLICK || lp == WM_LBUTTONUP))
        ShellExecuteW(NULL, NULL, L"overpaw.exe", L"/page:0", NULL, SW_SHOWNORMAL);
    if ((msg == WM_NOTE && (lp == NIN_BALLOONUSERCLICK || lp == WM_LBUTTONUP || lp == NIN_BALLOONTIMEOUT)) || msg == WM_TIMER)
        PostQuitMessage(0);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int app_note(HINSTANCE inst)
{
    MAKERAPP *a = NULL;
    NOTIFYICONDATAW n;
    WNDCLASSW wc;
    char title[128], text[256];
    MSG msg;
    int i;

    app_new();
    for (i = 0; i < 2; i++)
        if (Apps[i].there && !Apps[i].on)
            a = &Apps[i];
    if (!a)
        return 0;
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = check_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"OverpawNote";
    RegisterClassW(&wc);
    ZeroMemory(&n, sizeof(n));
    n.cbSize = sizeof(n);
    n.hWnd = CreateWindowW(L"OverpawNote", L"", WS_OVERLAPPED, 0, 0, 0, 0, NULL, NULL, inst, NULL);
    n.uID = 1;
    n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_INFO;
    n.uCallbackMessage = WM_NOTE;
    n.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_OVERPAW));
    n.dwInfoFlags = NIIF_INFO;
    n.uTimeout = 20000;
    lstrcpyW(n.szTip, L"Overpaw");
    _snprintf(title, sizeof(title), APP_NOTE_HEAD, a->name);
    MultiByteToWideChar(CP_UTF8, 0, title, -1, n.szInfoTitle, ARRAYSIZE(n.szInfoTitle));
    n.szInfoTitle[ARRAYSIZE(n.szInfoTitle) - 1] = 0;
    drivers_look();
    _snprintf(text, sizeof(text) - 1, "%s %s", app_driver_words(a), APP_NOTE);
    text[sizeof(text) - 1] = 0;
    MultiByteToWideChar(CP_UTF8, 0, text, -1, n.szInfo, ARRAYSIZE(n.szInfo));
    n.szInfo[ARRAYSIZE(n.szInfo) - 1] = 0;
    /* At logon the taskbar may still be on its way. */
    for (i = 0; i < 60 && !Shell_NotifyIconW(NIM_ADD, &n); i++)
        Sleep(1000);
    SetTimer(n.hWnd, 1, 25000, NULL);
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
        DispatchMessageW(&msg);
    Shell_NotifyIconW(NIM_DELETE, &n);
    return 0;
}
