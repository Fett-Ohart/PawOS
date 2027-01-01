/*
 * PROJECT:     ReactOS Display Control Panel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Live wallpapers on the Desktop page: PawOS's moving scenes, and videos
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * pawlive.exe (base/applications/pawmedia/programs/live.cpp) draws them. This side picks one: it makes a still picture the
 * ordinary wallpaper, so that there is always something behind the icons, notes both and starts the program. As soon as
 * any other wallpaper is set, the program sees that the still one is gone and leaves.
 */

#include "desk.h"

#include <shlwapi.h>

#define KEY_LIVE    L"Software\\PawOS\\LiveWallpaper"
#define VIDEOS      L"*.mp4;*.m4v;*.mov;*.mkv;*.webm;*.avi;*.wmv;*.mpg;*.mpeg;*.ogv"

/* The same ones as g_Scenes in scenes.cpp; their names are in lang/paw.rc, in this order */
static const struct
{
    PCWSTR Source;
    PCWSTR Picture;     /* in Web\Wallpaper */
} s_Scenes[LIVE_SCENES] =
{
    { L"scene:northernlights", L"Midnight Rune.bmp" },
    { L"scene:firstsnow",      L"Fresh Tracks.jpg" },
    { L"scene:rainynight",     L"Rainy Window.jpg" },
    { L"scene:deepblue",       L"Deep Blue.jpg" },
    { L"scene:summerbreeze",   L"Sunny Hills.jpg" },
};

static BOOL
Live_GetProgram(PWSTR Path)
{
    GetSystemDirectoryW(Path, MAX_PATH);
    return PathAppendW(Path, L"pawlive.exe") && PathFileExistsW(Path);
}

/* FALSE on PCs without the program: then there is nothing about live wallpapers to see */
BOOL
Live_IsThere(VOID)
{
    WCHAR szProgram[MAX_PATH];
    return Live_GetProgram(szProgram);
}

PCWSTR
Live_GetVideoTypes(VOID)
{
    return VIDEOS;
}

BOOL
Live_IsVideo(PCWSTR File)
{
    return PathMatchSpecW(File, VIDEOS);
}

BOOL
Live_GetScene(UINT Index, PWSTR Source, PWSTR Name, UINT cchName, PWSTR Picture)
{
    GetWindowsDirectoryW(Picture, MAX_PATH);
    PathAppendW(Picture, L"Web\\Wallpaper");
    PathAppendW(Picture, s_Scenes[Index].Picture);
    StringCchCopyW(Source, MAX_PATH, s_Scenes[Index].Source);
    return PathFileExistsW(Picture) && LoadStringW(hApplet, IDS_LIVE_SCENE + Index, Name, cchName);
}

static BOOL
Live_GetFile(PCWSTR Name, PWSTR Path)
{
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, NULL, 0, Path)) &&
        PathAppendW(Path, L"PawOS") && (CreateDirectoryW(Path, NULL) || PathIsDirectoryW(Path)))
    {
        return PathAppendW(Path, Name);
    }

    /* PawOS runs from a disc: only the temporary folder can be written to */
    return GetTempPathW(MAX_PATH, Path) && PathAppendW(Path, Name);
}

static BOOL
Live_Read(HKEY hRoot, PCWSTR Key, PCWSTR Name, PWSTR Text)
{
    DWORD cb = MAX_PATH * sizeof(WCHAR);
    Text[0] = UNICODE_NULL;
    return SHGetValueW(hRoot, Key, Name, NULL, Text, &cb) == ERROR_SUCCESS && Text[0];
}

/* What moves on the desktop now */
BOOL
Live_GetCurrent(PWSTR Source)
{
    WCHAR szStill[MAX_PATH], szNow[MAX_PATH];

    return Live_IsThere() &&
           Live_Read(HKEY_CURRENT_USER, KEY_LIVE, L"Source", Source) &&
           Live_Read(HKEY_CURRENT_USER, KEY_LIVE, L"Still", szStill) &&
           Live_Read(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"Wallpaper", szNow) &&
           !_wcsicmp(szStill, szNow);
}

/* One picture of the video, as a bitmap */
static LIVE_RESULT
Live_MakeStill(PCWSTR Video, PCWSTR Picture)
{
    WCHAR szProgram[MAX_PATH], szCommand[3 * MAX_PATH + 20];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    DWORD dwCode = LIVE_BROKEN;
    HCURSOR hOld;

    if (!Live_GetProgram(szProgram))
        return LIVE_BROKEN;
    StringCchPrintfW(szCommand, _countof(szCommand), L"\"%s\" /still \"%s\" \"%s\"", szProgram, Video, Picture);
    if (!CreateProcessW(szProgram, szCommand, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        return LIVE_BROKEN;

    hOld = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    if (WaitForSingleObject(pi.hProcess, 20000) == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &dwCode);
    else
        TerminateProcess(pi.hProcess, LIVE_BROKEN); /* our own helper, stuck in a damaged video */
    SetCursor(hOld);

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return dwCode <= LIVE_NOT_SAVED ? (LIVE_RESULT)dwCode : LIVE_BROKEN;
}

/* A picture of the video for the little monitor */
LIVE_RESULT
Live_MakePreview(PCWSTR Video, PWSTR Picture)
{
    return Live_GetFile(L"LivePreview.bmp", Picture) ? Live_MakeStill(Video, Picture) : LIVE_BROKEN;
}

/* Says why a video can't be the wallpaper */
VOID
Live_ShowProblem(HWND hwndOwner, LIVE_RESULT Result)
{
    WCHAR szText[512], szTitle[128];
    UINT id = Result == LIVE_NEEDS_H264 ? IDS_LIVE_NEEDS_H264 :
              Result == LIVE_NO_DECODER ? IDS_LIVE_NO_DECODER :
              Result == LIVE_NOT_SAVED ? IDS_LIVE_NOT_SAVED : IDS_LIVE_BROKEN;

    LoadStringW(hApplet, id, szText, _countof(szText));
    LoadStringW(hApplet, IDS_LIVE_TITLE, szTitle, _countof(szTitle));
    MessageBoxW(hwndOwner, szText, szTitle, MB_OK | MB_ICONINFORMATION);
}

static VOID
Live_Start(VOID)
{
    WCHAR szProgram[MAX_PATH], szCommand[MAX_PATH + 2];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;

    /* One that runs already is told to look again */
    if (!Live_GetProgram(szProgram))
        return;
    StringCchPrintfW(szCommand, _countof(szCommand), L"\"%s\"", szProgram);
    if (CreateProcessW(szProgram, szCommand, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

/* Makes it the wallpaper. Picture: the scene's own one */
LIVE_RESULT
Live_Set(PCWSTR Source, PCWSTR Picture)
{
    WCHAR szStill[MAX_PATH], szCurrent[MAX_PATH];
    LIVE_RESULT Result = LIVE_OK;

    if (Live_GetCurrent(szCurrent) && !_wcsicmp(szCurrent, Source))
    {
        Live_Start(); /* nothing new, but it may have been closed */
        return LIVE_OK;
    }

    if (!Live_GetFile(L"LiveWallpaper.bmp", szStill))
        return LIVE_NOT_SAVED;
    if (_wcsnicmp(Source, L"scene:", 6))
        Result = Live_MakeStill(Source, szStill);
    else if (!ConvertWallpaper(Picture, szStill))
        Result = LIVE_NOT_SAVED;
    if (Result != LIVE_OK)
        return Result;

    SHSetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"TileWallpaper", REG_SZ, L"0", 2 * sizeof(WCHAR));
    SHSetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"WallpaperStyle", REG_SZ, L"10", 3 * sizeof(WCHAR));
    /* before the still picture is set: the program takes any other one as "no longer wanted" */
    SHSetValueW(HKEY_CURRENT_USER, KEY_LIVE, L"Still", REG_SZ, szStill, (DWORD)(wcslen(szStill) + 1) * sizeof(WCHAR));
    SHSetValueW(HKEY_CURRENT_USER, KEY_LIVE, L"Source", REG_SZ, Source, (DWORD)(wcslen(Source) + 1) * sizeof(WCHAR));
    SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, szStill, SPIF_UPDATEINIFILE);
    Live_Start();
    return LIVE_OK;
}

/* An ordinary wallpaper was picked, or none */
VOID
Live_Clear(VOID)
{
    HWND hwnd = FindWindowW(L"PawLiveWallpaperMain", NULL);

    SHDeleteValueW(HKEY_CURRENT_USER, KEY_LIVE, L"Source");
    if (hwnd)
        PostMessageW(hwnd, RegisterWindowMessageW(L"PawLiveReload"), 0, 0);
}

static BOOL
Live_GetOnBattery(VOID)
{
    DWORD dwOn = 0, cb = sizeof(dwOn);
    SHGetValueW(HKEY_CURRENT_USER, KEY_LIVE, L"OnBattery", NULL, &dwOn, &cb);
    return dwOn != 0;
}

VOID
Live_SetOnBattery(BOOL bOn)
{
    DWORD dwOn = bOn ? 1 : 0;
    SHSetValueW(HKEY_CURRENT_USER, KEY_LIVE, L"OnBattery", REG_DWORD, &dwOn, sizeof(dwOn));
}

/* The check box under the list, right of "Customize Desktop...". It is made here so that every language's page gets it */
VOID
Live_CreateBatteryBox(HWND hwndDlg)
{
    RECT rc = { 104, 194, 243, 209 };
    WCHAR szText[128];
    HWND hwnd;

    LoadStringW(hApplet, IDS_LIVE_ON_BATTERY, szText, _countof(szText));
    MapDialogRect(hwndDlg, &rc);
    hwnd = CreateWindowExW(0, L"Button", szText, WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
                           rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                           hwndDlg, (HMENU)(ULONG_PTR)IDC_LIVE_ON_BATTERY, hApplet, NULL);
    if (!hwnd)
        return;
    SendMessageW(hwnd, WM_SETFONT, SendMessageW(hwndDlg, WM_GETFONT, 0, 0), FALSE);
    CheckDlgButton(hwndDlg, IDC_LIVE_ON_BATTERY, Live_GetOnBattery() ? BST_CHECKED : BST_UNCHECKED);
}
