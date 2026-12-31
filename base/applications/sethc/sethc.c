/*
 * PROJECT:     PawOS accessibility shortcuts
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Asks before a shortcut turns on StickyKeys and the others
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Winlogon starts it as "sethc.exe N" with N = ACCESS_STICKYKEYS and so on.
 */

#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <shellapi.h>
#include <undocuser.h>

#include "resource.h"

/* All these structures begin with cbSize and dwFlags, and their flags have the same values */
typedef union _ACCESS_DATA
{
    struct
    {
        UINT cbSize;
        DWORD dwFlags;
    };
    STICKYKEYS Sticky;
    FILTERKEYS Filter;
    MOUSEKEYS Mouse;
    TOGGLEKEYS Toggle;
    HIGHCONTRASTW Contrast;
} ACCESS_DATA;

static const struct
{
    UINT cbSize;
    UINT uGet;
    UINT uSet;
    INT iPage;      /* Of Accessibility Options */
} Features[] =
{
    { 0 },
    { sizeof(STICKYKEYS),    SPI_GETSTICKYKEYS,   SPI_SETSTICKYKEYS,   1 }, /* ACCESS_STICKYKEYS */
    { sizeof(FILTERKEYS),    SPI_GETFILTERKEYS,   SPI_SETFILTERKEYS,   1 }, /* ACCESS_FILTERKEYS */
    { sizeof(MOUSEKEYS),     SPI_GETMOUSEKEYS,    SPI_SETMOUSEKEYS,    4 }, /* ACCESS_MOUSEKEYS */
    { sizeof(TOGGLEKEYS),    SPI_GETTOGGLEKEYS,   SPI_SETTOGGLEKEYS,   1 }, /* ACCESS_TOGGLEKEYS */
    { sizeof(HIGHCONTRASTW), SPI_GETHIGHCONTRAST, SPI_SETHIGHCONTRAST, 3 }, /* ACCESS_HIGHCONTRAST */
};

static HINSTANCE hInst;
static UINT uFeature;

static VOID
SetText(HWND hwnd, UINT uString)
{
    WCHAR szText[400];

    if (LoadStringW(hInst, IDS_TITLE + 10 * uFeature + uString, szText, _countof(szText)))
        SetWindowTextW(hwnd, szText);
}

static VOID
ChangeFlags(BOOL bOn, BOOL bNoShortcut)
{
    ACCESS_DATA Data;

    if (!bOn && !bNoShortcut)
        return;

    ZeroMemory(&Data, sizeof(Data));
    Data.cbSize = Features[uFeature].cbSize;
    if (!SystemParametersInfoW(Features[uFeature].uGet, Data.cbSize, &Data, 0))
        return;

    if (bOn)
        Data.dwFlags |= SKF_STICKYKEYSON;
    if (bNoShortcut)
        Data.dwFlags &= ~SKF_HOTKEYACTIVE;

    SystemParametersInfoW(Features[uFeature].uSet, Data.cbSize, &Data, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
}

static INT_PTR CALLBACK
AskProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    WCHAR szPage[80];

    switch (uMsg)
    {
        case WM_INITDIALOG:
            SetText(hwndDlg, 0);
            SetText(GetDlgItem(hwndDlg, IDC_QUESTION), 1);
            SetText(GetDlgItem(hwndDlg, IDC_EXPLANATION), 2);
            SendMessageW(hwndDlg, WM_SETICON, ICON_SMALL,
                         (LPARAM)LoadImageW(hInst, MAKEINTRESOURCEW(IDI_SETHC), IMAGE_ICON,
                                            GetSystemMetrics(SM_CXSMICON),
                                            GetSystemMetrics(SM_CYSMICON), 0));
            SetForegroundWindow(hwndDlg);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_SETTINGS:
                    wsprintfW(szPage, L"shell32.dll,Control_RunDLL access.cpl,,%d", Features[uFeature].iPage);
                    ShellExecuteW(NULL, NULL, L"rundll32.exe", szPage, NULL, SW_SHOWNORMAL);
                    EndDialog(hwndDlg, IDCANCEL);
                    return TRUE;

                case IDOK:
                case IDCANCEL:
                    ChangeFlags(LOWORD(wParam) == IDOK,
                                IsDlgButtonChecked(hwndDlg, IDC_NO_SHORTCUT) == BST_CHECKED);
                    EndDialog(hwndDlg, LOWORD(wParam));
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

int WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow)
{
    WCHAR szTitle[80];
    HANDLE hMutex;
    HWND hwnd;

    hInst = hInstance;
    uFeature = _wtoi(lpCmdLine);
    if (uFeature < ACCESS_STICKYKEYS || uFeature > ACCESS_HIGHCONTRAST)
        return 1;

    /* One question at a time. Somebody who plays with Shift gets the one that's already there */
    hMutex = CreateMutexW(NULL, TRUE, L"PawOSAccessibilityQuestion");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        LoadStringW(hInst, IDS_TITLE + 10 * uFeature, szTitle, _countof(szTitle));
        hwnd = FindWindowW(MAKEINTRESOURCEW(32770), szTitle);
        if (hwnd)
            SetForegroundWindow(hwnd);
        return 0;
    }

    DialogBoxParamW(hInst, MAKEINTRESOURCEW(IDD_ASK), NULL, AskProc, 0);
    return 0;
}
