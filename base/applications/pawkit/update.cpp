/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Says when there is a newer PawOS. It never gets or installs anything by itself
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * pawupdate.exe            the window. It looks when the button is pressed
 * pawupdate.exe /quiet     looks, and only shows itself if there is something new. The kit starts this once a week, if the
 *                          user has ticked the box for it
 *
 * A program of its own, so that nothing in the kit, which always runs, talks to the internet.
 */

#include "precomp.h"
#include <wininet.h>
#include <reactos/buildno.h>
#include "update.h"
#include "updateset.h"

/* On the main branch, so it says what everyone can get. media/pawos/update/README.md */
#define SOURCE          L"https://raw.githubusercontent.com/Fett-Ohart/PawOS/master/media/pawos/update/latest.txt"
#define WM_LOOKED       (WM_APP + 1)
#define UPDATE_CLASS    L"PawUpdateRunning"

enum { FOUND_NOTHING, FOUND_NEWER, FOUND_ERROR };

HINSTANCE g_hInstance;
static CLatest s_Latest;
static HANDLE s_hThread;
static BOOL s_Quiet;

/***** settings *****/

static void SetNumber(LPCWSTR name, DWORD value)
{
    SHSetValueW(HKEY_CURRENT_USER, UPDATE_KEY, name, REG_DWORD, &value, sizeof(value));
}

static BOOL IsSkipped(LPCWSTR version)
{
    WCHAR skipped[_countof(s_Latest.Version)] = L"";
    DWORD cb = sizeof(skipped) - sizeof(WCHAR);
    return !SHGetValueW(HKEY_CURRENT_USER, UPDATE_KEY, L"Skipped", NULL, skipped, &cb) && !lstrcmpW(skipped, version);
}

/***** looking *****/

static BOOL Download(char *data, DWORD max, DWORD *size)
{
    BOOL good = FALSE;
    /* only the name PawOS goes along: no version, nothing about this PC */
    HINTERNET hNet = InternetOpenW(L"PawOS", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!hNet)
        return FALSE;
    DWORD timeout = 15000;
    InternetSetOptionW(hNet, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(hNet, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    HINTERNET hFile = InternetOpenUrlW(hNet, SOURCE, NULL, 0, INTERNET_FLAG_SECURE | INTERNET_FLAG_RELOAD |
                                       INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI |
                                       INTERNET_FLAG_NO_AUTH, 0);
    if (hFile)
    {
        DWORD status = 0, cb = sizeof(status), got;
        good = HttpQueryInfoW(hFile, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &cb, NULL) && status == 200;
        *size = 0;
        while (good)
        {
            good = InternetReadFile(hFile, data + *size, max - *size, &got);
            if (!good || !got)
                break;
            *size += got;
            good = *size < max;         /* a full buffer: too long to be ours */
        }
        InternetCloseHandle(hFile);
    }
    InternetCloseHandle(hNet);
    return good;
}

static DWORD WINAPI Look(LPVOID param)
{
    static char data[UPDATE_MAX_FILE + 1];
    static CLatest latest;
    DWORD size = 0;
    INT found = FOUND_ERROR;
    if (Download(data, sizeof(data), &size) && ReadLatest(data, size, &latest))
        found = IsNewer(latest.Version, PAWOS_VERSION_STR) ? FOUND_NEWER : FOUND_NOTHING;
    PostMessageW((HWND)param, WM_LOOKED, found, (LPARAM)&latest);
    return 0;
}

/***** the window *****/

static void SetLine(HWND hwnd, INT id, UINT text, LPCWSTR a = NULL, LPCWSTR b = NULL)
{
    WCHAR format[300], line[400];
    LoadStringW(g_hInstance, text, format, _countof(format));
    StringCchPrintfW(line, _countof(line), format, a, b);
    SetDlgItemTextW(hwnd, id, line);
}

static void Start(HWND hwnd)
{
    if (s_hThread)
        return;
    SetLine(hwnd, IDC_UPDATE_STATUS, IDS_UPDATE_LOOKING);
    if (!s_Quiet)
        SetFocus(GetDlgItem(hwnd, IDCANCEL));       /* a disabled button would swallow the keys, Esc too */
    EnableWindow(GetDlgItem(hwnd, IDC_UPDATE_LOOK), FALSE);
    DWORD id;
    s_hThread = CreateThread(NULL, 0, Look, hwnd, 0, &id);
    if (!s_hThread)
        PostMessageW(hwnd, WM_LOOKED, FOUND_ERROR, 0);
}

static void ShowNews(HWND hwnd)
{
    static WCHAR news[UPDATE_MAX_FILE + 1], lines[2 * UPDATE_MAX_FILE + 1];
    INT length = 0;
    MultiByteToWideChar(CP_UTF8, 0, s_Latest.News, -1, news, _countof(news));
    for (LPCWSTR p = news; *p; p++)
    {
        if (*p == L'\n')
            lines[length++] = L'\r';
        lines[length++] = *p;
    }
    lines[length] = 0;
    SetDlgItemTextW(hwnd, IDC_UPDATE_NEWS, lines);
}

static void Looked(HWND hwnd, INT found, const CLatest *latest)
{
    if (s_hThread)
    {
        WaitForSingleObject(s_hThread, INFINITE);
        CloseHandle(s_hThread);
        s_hThread = NULL;
    }
    WCHAR version[_countof(s_Latest.Version)] = L"", date[64] = L"";
    if (latest && found != FOUND_ERROR)
    {
        s_Latest = *latest;
        SetNumber(L"Asked", Update_Hour());
        MultiByteToWideChar(CP_ACP, 0, s_Latest.Version, -1, version, _countof(version));
        SYSTEMTIME st = { (WORD)s_Latest.Year, (WORD)s_Latest.Month, 0, (WORD)s_Latest.Day };
        if (!s_Latest.Year || !GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &st, NULL, date, _countof(date)))
            date[0] = 0;
    }

    BOOL quiet = s_Quiet;
    if (quiet)
    {
        if (found != FOUND_NEWER || IsSkipped(version))
        {
            DestroyWindow(hwnd);
            return;
        }
        s_Quiet = FALSE;
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);        /* not into somebody's typing. The taskbar has it */
        FLASHWINFO flash = { sizeof(flash), hwnd, FLASHW_TRAY, 3, 0 };
        FlashWindowEx(&flash);
    }

    EnableWindow(GetDlgItem(hwnd, IDC_UPDATE_LOOK), TRUE);
    EnableWindow(GetDlgItem(hwnd, IDC_UPDATE_GET), found == FOUND_NEWER);
    EnableWindow(GetDlgItem(hwnd, IDC_UPDATE_SKIP), found == FOUND_NEWER && !IsSkipped(version));
    if (found == FOUND_NEWER)
    {
        SetLine(hwnd, IDC_UPDATE_STATUS, date[0] ? IDS_UPDATE_NEWERDATE : IDS_UPDATE_NEWER, version, date);
        ShowNews(hwnd);
        /* SetFocus would bring the window to the front, and the next letter somebody types would press a button */
        if (!quiet)
        {
            SetFocus(GetDlgItem(hwnd, IDC_UPDATE_GET));
            SendMessageW(hwnd, DM_SETDEFID, IDC_UPDATE_GET, 0);
        }
    }
    else
    {
        SetLine(hwnd, IDC_UPDATE_STATUS, found == FOUND_NOTHING ? IDS_UPDATE_NEWEST : IDS_UPDATE_ERROR);
        SetDlgItemTextW(hwnd, IDC_UPDATE_NEWS, L"");
        SetFocus(GetDlgItem(hwnd, IDC_UPDATE_LOOK));
    }
}

static INT_PTR CALLBACK UpdateProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
        case WM_INITDIALOG:
        {
            HICON hIcon = LoadIconW(g_hInstance, MAKEINTRESOURCEW(IDI_PAWKIT));
            SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);
            SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
            SetPropW(hwnd, UPDATE_CLASS, (HANDLE)1);
            SetLine(hwnd, IDC_UPDATE_HAVE, IDS_UPDATE_HAVE, TEXT(PAWOS_VERSION_STR));
            SetLine(hwnd, IDC_UPDATE_STATUS, IDS_UPDATE_NOTYET);
            CheckDlgButton(hwnd, IDC_UPDATE_WEEKLY, Update_IsWeekly() ? BST_CHECKED : BST_UNCHECKED);
            return FALSE;
        }

        case WM_DESTROY:
            PostQuitMessage(0);
            return TRUE;

        case WM_LOOKED:
            Looked(hwnd, (INT)wParam, (const CLatest *)lParam);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_UPDATE_LOOK:
                    Start(hwnd);
                    break;

                case IDC_UPDATE_GET:
                {
                    /* ReadLatest only lets pages of our own project through */
                    WCHAR page[_countof(s_Latest.Page)];
                    MultiByteToWideChar(CP_ACP, 0, s_Latest.Page, -1, page, _countof(page));
                    SHELLEXECUTEINFOW info = { sizeof(info), SEE_MASK_FLAG_NO_UI, hwnd, NULL, page };
                    info.nShow = SW_SHOWNORMAL;
                    if (!ShellExecuteExW(&info))
                    {
                        WCHAR format[300], text[600], title[60];
                        LoadStringW(g_hInstance, IDS_UPDATE_NOBROWSER, format, _countof(format));
                        StringCchPrintfW(text, _countof(text), format, page);
                        GetWindowTextW(hwnd, title, _countof(title));
                        MessageBoxW(hwnd, text, title, MB_ICONINFORMATION);
                    }
                    break;
                }

                case IDC_UPDATE_SKIP:
                {
                    WCHAR version[_countof(s_Latest.Version)];
                    MultiByteToWideChar(CP_ACP, 0, s_Latest.Version, -1, version, _countof(version));
                    SHSetValueW(HKEY_CURRENT_USER, UPDATE_KEY, L"Skipped", REG_SZ, version, (lstrlenW(version) + 1) * sizeof(WCHAR));
                    DestroyWindow(hwnd);
                    break;
                }

                case IDC_UPDATE_WEEKLY:
                    SetNumber(L"Weekly", IsDlgButtonChecked(hwnd, IDC_UPDATE_WEEKLY) == BST_CHECKED);
                    break;

                case IDC_UPDATE_PROGRAMS:
                    ShellExecuteW(hwnd, NULL, L"rapps.exe", NULL, NULL, SW_SHOWNORMAL);
                    break;

                case IDCANCEL:
                    DestroyWindow(hwnd);
                    break;
            }
            return TRUE;
    }
    return FALSE;
}

static BOOL CALLBACK FindOther(HWND hwnd, LPARAM lParam)
{
    if (!GetPropW(hwnd, UPDATE_CLASS) || !IsWindowVisible(hwnd))
        return TRUE;
    *(HWND *)lParam = hwnd;
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR cmdLine, int)
{
    g_hInstance = hInstance;
    s_Quiet = StrStrIW(cmdLine, L"/quiet") != NULL;

    HWND other = NULL;
    EnumWindows(FindOther, (LPARAM)&other);
    if (other)
    {
        if (!s_Quiet)
            SetForegroundWindow(other);
        return 0;
    }
    if (s_Quiet && !Update_IsWeekly())
        return 0;
    InitCommonControls();
    HWND hwnd = CreateDialogParamW(hInstance, MAKEINTRESOURCEW(IDD_UPDATE), NULL, UpdateProc, 0);
    if (!hwnd)
        return 1;
    if (s_Quiet)
        Start(hwnd);
    else
    {
        ShowWindow(hwnd, SW_SHOWNORMAL);
        SetFocus(GetDlgItem(hwnd, IDC_UPDATE_LOOK));
    }
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        if (!IsDialogMessageW(hwnd, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    ExitProcess(0);     /* the thread may still be waiting for an answer */
}
