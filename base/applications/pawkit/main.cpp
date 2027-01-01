/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The small comforts that wait in the background until a key is pressed
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * pawkit.exe           starts it, quietly
 * Win+F the search box (the taskbar asks for it), Win+V clipboard history, Win+Shift+S a screenshot, Win+Z window layouts,
 * Win+Shift+Z packs of programs, Win+Shift+R starts and stops a recording of the screen (pawsnap.exe does that one).
 *
 * pawkit.exe /find     opens the search box, and starts the kit first if it isn't running
 * pawkit.exe /pack X   opens the pack X the same way
 */

#include "precomp.h"
#include <reactos/pawkit.h>
#include "drives.h"
#include "find.h"
#include "clip.h"
#include "zones.h"
#include "renamebox.h"
#include "pack.h"
#include "volume.h"
#include "insert.h"
#include "updateset.h"
#include <dbt.h>
#include <initguid.h>
#include <reactos/phonepics.h>

#define WM_DRIVE_READ   (WM_APP + 100)
#define WM_ANSWER       (WM_APP + 101)
#define WM_PHONE        (WM_APP + 102)

#define HOTKEY_CLIP     1
#define HOTKEY_SHOT     2
#define HOTKEY_ZONES    3
#define HOTKEY_PACKS    4
#define HOTKEY_RECORD   5

#define TIMER_UPDATE    1
#define UPDATE_EVERY    (60 * 60 * 1000)

HINSTANCE g_hInstance;
static HWND s_hwndNextViewer;

struct CAsk
{
    HWND hwnd;
    PAWKITASK Ask;
};

static void Answer(CAsk *ask)
{
    INT max = min(ask->Ask.Max, (DWORD)PAWKIT_MAX_ANSWER);
    CFound *found = new CFound[PAWKIT_MAX_ANSWER];
    SIZE_T size = sizeof(PAWKITANSWER) + PAWKIT_MAX_ANSWER * sizeof(found[0].Path);
    PAWKITANSWER *answer = (PAWKITANSWER *)calloc(1, size);
    if (answer && max > 0)
    {
        INT count = Drives_Search(ask->Ask.Text, found, max, &answer->Total);
        LPWSTR p = answer->Paths;
        for (INT i = 0; i < count; i++)
        {
            if (GetFileAttributesW(found[i].Path) == INVALID_FILE_ATTRIBUTES)
                continue;
            lstrcpyW(p, found[i].Path);
            p += lstrlenW(p) + 1;
            answer->Count++;
        }
        answer->Id = ask->Ask.Id;
        COPYDATASTRUCT data = { PAWKIT_ANSWER, (DWORD)((BYTE *)p - (BYTE *)answer), answer };
        DWORD_PTR result;
        SendMessageTimeoutW(ask->hwnd, WM_COPYDATA, 0, (LPARAM)&data, SMTO_NORMAL, 1000, &result);
    }
    free(answer);
    delete[] found;
    delete ask;
}

/* Only if the user has ticked the box for it. pawupdate.exe notes down when it got an answer, so without internet it
 * tries again an hour later */
static void LookForUpdates()
{
    DWORD asked = 0, cb = sizeof(asked), now = Update_Hour();
    if (!Update_IsWeekly())
        return;
    SHGetValueW(HKEY_CURRENT_USER, UPDATE_KEY, L"Asked", NULL, &asked, &cb);
    if (asked <= now && now - asked < UPDATE_HOURS)
        return;
    WCHAR exe[MAX_PATH];
    GetSystemDirectoryW(exe, _countof(exe));
    PathAppendW(exe, L"pawupdate.exe");
    ShellExecuteW(NULL, NULL, exe, L"/quiet", NULL, SW_SHOWNORMAL);
}

/* A phone or camera on a cable: its photos, unless the user has unticked the box in that window */
static void Phone_Arrived()
{
    DWORD no = 0, cb = sizeof(no);
    SHGetValueW(HKEY_CURRENT_USER, PHONEPICS_KEY, PHONEPICS_NOOPEN, NULL, &no, &cb);
    if (no)
        return;
    WCHAR exe[MAX_PATH];
    GetSystemDirectoryW(exe, _countof(exe));
    PathAppendW(exe, L"phonepics.exe");
    ShellExecuteW(NULL, NULL, exe, L"/arrived", NULL, SW_SHOWNORMAL);
}

/* the screenshot and recording program. FALSE if this PawOS doesn't have it */
BOOL Snap_Run(LPCWSTR params)
{
    WCHAR exe[MAX_PATH];
    GetSystemDirectoryW(exe, _countof(exe));
    PathAppendW(exe, L"pawsnap.exe");
    return PathFileExistsW(exe) && (INT_PTR)ShellExecuteW(NULL, NULL, exe, params, NULL, SW_SHOWNORMAL) > 32;
}

static LRESULT CALLBACK MainProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
        case PAWKIT_OPEN_FIND:
            Find_Toggle();
            return 0;

        case PAWKIT_OPEN_VOLUME:
            Volume_Toggle();
            return 0;

        case WM_HOTKEY:
            if (wParam == HOTKEY_CLIP)
                Clip_Toggle();
            else if (wParam == HOTKEY_SHOT)
                Shot_Start();
            else if (wParam == HOTKEY_ZONES)
                Zones_Toggle();
            else if (wParam == HOTKEY_PACKS)
                Pack_Window();
            else if (wParam == HOTKEY_RECORD)
                Snap_Run(L"/record");
            return 0;

        /* the old way of watching the clipboard: PawOS doesn't have AddClipboardFormatListener yet */
        case WM_DRAWCLIPBOARD:
            Clip_Changed();
            if (s_hwndNextViewer)
                SendMessageW(s_hwndNextViewer, message, wParam, lParam);
            return 0;

        case WM_CHANGECBCHAIN:
            if ((HWND)wParam == s_hwndNextViewer)
                s_hwndNextViewer = (HWND)lParam;
            else if (s_hwndNextViewer)
                SendMessageW(s_hwndNextViewer, message, wParam, lParam);
            return 0;

        case WM_TIMER:
            if (wParam == TIMER_UPDATE)
                LookForUpdates();
            return 0;

        case WM_PHONE:
            Phone_Arrived();
            return 0;

        case WM_DEVICECHANGE:
        {
            const DEV_BROADCAST_DEVICEINTERFACE_W *device = (const DEV_BROADCAST_DEVICEINTERFACE_W *)lParam;
            if (wParam == DBT_DEVICEARRIVAL && device && device->dbcc_devicetype == DBT_DEVTYP_DEVICEINTERFACE &&
                IsEqualGUID(device->dbcc_classguid, GUID_DEVINTERFACE_PAWOS_PHONE))
                PostMessageW(hwnd, WM_PHONE, 0, 0);  /* the sender waits for us, so not here */
            return TRUE;
        }

        case WM_DRIVE_READ:
            Find_DriveRead();
            return 0;

        case WM_ANSWER:
            Answer((CAsk *)lParam);
            return 0;

        case WM_COPYDATA:
        {
            const COPYDATASTRUCT *data = (const COPYDATASTRUCT *)lParam;
            if (data->dwData == PAWKIT_RENAME)
                return Rename_Open((LPCWSTR)data->lpData, data->cbData / sizeof(WCHAR));
            if (data->dwData == PAWKIT_PACK)
            {
                LPCWSTR name = (LPCWSTR)data->lpData;
                if (data->cbData < sizeof(WCHAR) || name[data->cbData / sizeof(WCHAR) - 1])
                    return FALSE;
                Pack_Open(name);
                return TRUE;
            }
            if (data->dwData != PAWKIT_ASK || data->cbData != sizeof(PAWKITASK))
                return FALSE;
            CAsk *ask = new CAsk;
            ask->hwnd = (HWND)wParam;
            CopyMemory(&ask->Ask, data->lpData, sizeof(PAWKITASK));
            ask->Ask.Text[_countof(ask->Ask.Text) - 1] = 0;
            if (!PostMessageW(hwnd, WM_ANSWER, 0, (LPARAM)ask))
            {
                delete ask;
                return FALSE;
            }
            return TRUE;
        }

        case WM_ENDSESSION:
            if (wParam)
                ExitProcess(0);
            return 0;

        case WM_DESTROY:
            ChangeClipboardChain(hwnd, s_hwndNextViewer);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR cmdLine, int)
{
    g_hInstance = hInstance;
    BOOL find = StrStrIW(cmdLine, L"/find") != NULL;
    LPCWSTR pack = NULL;
    if (!StrCmpNIW(cmdLine, L"/pack ", 6))
    {
        pack = cmdLine + 6;
        find = FALSE;
    }

    HANDLE hMutex = CreateMutexW(NULL, TRUE, L"Local\\PawKitRunning");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        /* the other one may only just have started */
        for (INT i = 0; (find || pack) && i < 50; i++, Sleep(100))
        {
            HWND hwnd = FindWindowW(PAWKIT_CLASS, NULL);
            if (!hwnd)
                continue;
            DWORD pid;
            GetWindowThreadProcessId(hwnd, &pid);
            AllowSetForegroundWindow(pid);
            if (pack)
            {
                COPYDATASTRUCT data = { PAWKIT_PACK, (DWORD)((lstrlenW(pack) + 1) * sizeof(WCHAR)), (PVOID)pack };
                SendMessageW(hwnd, WM_COPYDATA, 0, (LPARAM)&data);
            }
            else
                PostMessageW(hwnd, PAWKIT_OPEN_FIND, 0, 0);
            break;
        }
        return 0;
    }

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    InitCommonControls();
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = MainProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = PAWKIT_CLASS;
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, PAWKIT_CLASS, NULL, WS_POPUP, 0, 0, 0, 0, NULL, NULL, hInstance, NULL);
    if (!hwnd)
        return 1;
    Find_Init();
    Clip_Init(hwnd);
    Shot_Init();
    Zones_Init();
    Volume_Init();
    Insert_Init();
    s_hwndNextViewer = SetClipboardViewer(hwnd);
    RegisterHotKey(hwnd, HOTKEY_CLIP, MOD_WIN, 'V');
    RegisterHotKey(hwnd, HOTKEY_SHOT, MOD_WIN | MOD_SHIFT, 'S');
    RegisterHotKey(hwnd, HOTKEY_ZONES, MOD_WIN, 'Z');
    RegisterHotKey(hwnd, HOTKEY_PACKS, MOD_WIN | MOD_SHIFT, 'Z');
    RegisterHotKey(hwnd, HOTKEY_RECORD, MOD_WIN | MOD_SHIFT, 'R');    /* again while it records: then pawsnap.exe stops */
    Drives_Init(hwnd, WM_DRIVE_READ);
    SetTimer(hwnd, TIMER_UPDATE, UPDATE_EVERY, NULL);
    DEV_BROADCAST_DEVICEINTERFACE_W phones = { sizeof(phones), DBT_DEVTYP_DEVICEINTERFACE };
    phones.dbcc_classguid = GUID_DEVINTERFACE_PAWOS_PHONE;
    RegisterDeviceNotificationW(hwnd, &phones, DEVICE_NOTIFY_WINDOW_HANDLE);
    if (find)
        PostMessageW(hwnd, PAWKIT_OPEN_FIND, 0, 0);
    if (pack)
        Pack_Open(pack);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    ExitProcess(0);     /* the threads that read and watch the drives end here too */
}
