/*
 * PROJECT:     ReactOS System Control Panel Applet
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     "Automatic Updates", where Windows XP had it: a tab here, and an icon of its own in the Control Panel
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The window itself is base/applications/pawupdate.
 */

#include "precomp.h"
#include <winnls.h>

#define UPDATES_USER    L"Software\\Rune Paw\\PawOS\\Updates"           /* HKCU, as in pawkit/updateset.h */
#define UPDATES_PC      L"SOFTWARE\\Rune Paw\\PawOS\\Updates"           /* HKLM */

static VOID
OpenUpdates(HWND hwnd)
{
    WCHAR szPath[MAX_PATH];

    GetSystemDirectoryW(szPath, _countof(szPath));
    PathAppendW(szPath, L"pawupdate.exe");
    ShellExecuteW(hwnd, NULL, szPath, NULL, NULL, SW_SHOWNORMAL);
}

LONG APIENTRY
UpdatesApplet(HWND hwnd, UINT uMsg, LPARAM wParam, LPARAM lParam)
{
    OpenUpdates(hwnd);
    return TRUE;
}

static VOID
ShowLastUpdate(HWND hwndDlg)
{
    WCHAR szVersion[32], szDate[80], szFormat[MAX_STR_LENGTH], szText[MAX_STR_LENGTH];
    DWORD cb = sizeof(szVersion);
    FILETIME Utc, Local;
    SYSTEMTIME Time;

    LoadStringW(hApplet, IDS_UPDATES_NONE, szText, _countof(szText));
    if (SHGetValueW(HKEY_LOCAL_MACHINE, UPDATES_PC, L"Installed", NULL, szVersion, &cb) == ERROR_SUCCESS)
    {
        cb = sizeof(Utc);
        if (SHGetValueW(HKEY_LOCAL_MACHINE, UPDATES_PC, L"InstalledAt", NULL, &Utc, &cb) == ERROR_SUCCESS &&
            cb == sizeof(Utc) && FileTimeToLocalFileTime(&Utc, &Local) && FileTimeToSystemTime(&Local, &Time) &&
            GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &Time, NULL, szDate, _countof(szDate)))
        {
            LoadStringW(hApplet, IDS_UPDATES_LAST, szFormat, _countof(szFormat));
            StringCchPrintfW(szText, _countof(szText), szFormat, szVersion, szDate);
        }
    }
    SetDlgItemTextW(hwndDlg, IDC_UPDATES_LAST, szText);
}

INT_PTR CALLBACK
UpdatesPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    DWORD dwWeekly = 0, cb = sizeof(dwWeekly);

    switch (uMsg)
    {
        case WM_INITDIALOG:
            SHGetValueW(HKEY_CURRENT_USER, UPDATES_USER, L"Weekly", NULL, &dwWeekly, &cb);
            CheckRadioButton(hwndDlg, IDC_UPDATES_WEEKLY, IDC_UPDATES_NEVER,
                             dwWeekly == 1 ? IDC_UPDATES_WEEKLY : IDC_UPDATES_NEVER);
            ShowLastUpdate(hwndDlg);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_UPDATES_OPEN:
                    OpenUpdates(hwndDlg);
                    break;
                case IDC_UPDATES_WEEKLY:
                case IDC_UPDATES_NEVER:
                    if (HIWORD(wParam) == BN_CLICKED)
                        PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                    break;
            }
            break;

        case WM_NOTIFY:
            if (((LPNMHDR)lParam)->code == PSN_APPLY)
            {
                dwWeekly = IsDlgButtonChecked(hwndDlg, IDC_UPDATES_WEEKLY) == BST_CHECKED;
                SHSetValueW(HKEY_CURRENT_USER, UPDATES_USER, L"Weekly", REG_DWORD, &dwWeekly, sizeof(dwWeekly));
                SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                return TRUE;
            }
            break;
    }
    return FALSE;
}
