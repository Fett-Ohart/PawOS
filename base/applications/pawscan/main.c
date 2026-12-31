/*
 * PROJECT:     PawOS Scan
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#include "pawscan.h"
#include "./resource.h"
#include <objbase.h>
#include <gdiplus.h>
#include <shlwapi.h>
#include <uxtheme.h>

#define MAX_SCANNERS    32
#define MAX_PAGES       500

#define WM_SCANNERS     (WM_APP + 1)    /* The search is over */
#define WM_NEW_PAGE     (WM_APP + 2)    /* wParam: length, lParam: JPEG */
#define WM_SCAN_DONE    (WM_APP + 3)    /* wParam: error */

/* Printers known to this computer, among them those on the USB cable */
static const WCHAR wszPortsKey[] = L"SYSTEM\\CurrentControlSet\\Control\\Print\\Monitors\\PawOS Network Printers\\Ports";

typedef struct _SEARCH
{
    ULONG cScanners;
    SCANNER aScanners[MAX_SCANNERS];
} SEARCH, *PSEARCH;

typedef struct _WORK
{
    SCANNER Scanner;
    SCAN_WISH Wish;
} WORK, *PWORK;

static HINSTANCE hInstance;
static HWND hMain;
static PSEARCH pScanners;
static PAGE aPages[MAX_PAGES];
static ULONG cPages, iPage;
static BOOL bScanning, bSearching, bSaved = TRUE;
static volatile BOOL bStop;

static const ULONG aulDpi[] = { 150, 300, 600 };

/* 1/300 inch */
static const struct { ULONG ulWidth, ulHeight; } aSizes[] =
{
    { 0, 0 }, { 2550, 3300 }, { 2550, 4200 }, { 2480, 3507 }, { 1200, 1800 }, { 1500, 2100 }
};

static VOID
GetText(UINT uId, PWSTR pwsz, int cch)
{
    if (!LoadStringW(hInstance, uId, pwsz, cch))
        *pwsz = 0;
}

static VOID
SetState(UINT uId, ULONG ul)
{
    WCHAR wszFormat[256], wszText[300];

    GetText(uId, wszFormat, _countof(wszFormat));
    StringCchPrintfW(wszText, _countof(wszText), wszFormat, ul);
    SetDlgItemTextW(hMain, IDC_STATE, wszText);
}

/* FINDING SCANNERS **********************************************************/

static BOOL
KnowsScanner(PSEARCH pSearch, const ENDPOINT *pEndpoint, PCWSTR pwszName)
{
    ULONG i;

    for (i = 0; i < pSearch->cScanners; i++)
    {
        if (!_wcsicmp(pSearch->aScanners[i].Endpoint.wszHost, pEndpoint->wszHost) &&
            (pSearch->aScanners[i].Endpoint.wPort == pEndpoint->wPort || !_wcsicmp(pSearch->aScanners[i].wszName, pwszName)))
        {
            return TRUE;
        }
    }
    return FALSE;
}

static VOID
TryScanner(PSEARCH pSearch, const ENDPOINT *pEndpoint, PCWSTR pwszName)
{
    PSCANNER pScanner;
    size_t cch;

    if (pSearch->cScanners >= MAX_SCANNERS || KnowsScanner(pSearch, pEndpoint, pwszName))
        return;

    pScanner = &pSearch->aScanners[pSearch->cScanners];
    ZeroMemory(pScanner, sizeof(*pScanner));
    pScanner->Endpoint = *pEndpoint;
    StringCchCopyW(pScanner->wszName, _countof(pScanner->wszName), pwszName);
    cch = wcslen(pScanner->Endpoint.wszPath);
    if (cch && pScanner->Endpoint.wszPath[cch - 1] == L'/')
        pScanner->Endpoint.wszPath[cch - 1] = 0;

    if (AskScanner(pScanner) == ERROR_SUCCESS)
        pSearch->cScanners++;
}

static DWORD WINAPI
SearchThread(PVOID pParameter)
{
    DWORD cb, dwPort, dwType, i;
    ENDPOINT Endpoint;
    HKEY hKey, hPort;
    LIST_ENTRY Found;
    PFOUND_PRINTER pFound;
    PSEARCH pSearch = pParameter;
    WCHAR wszName[256];

    BrowseScanners(&Found, 3000);
    while (!IsListEmpty(&Found))
    {
        pFound = CONTAINING_RECORD(RemoveHeadList(&Found), FOUND_PRINTER, Entry);
        if (pFound->Endpoint.wszPath[0] == L'/' && !pFound->Endpoint.wszPath[1])
            StringCchCopyW(pFound->Endpoint.wszPath, _countof(pFound->Endpoint.wszPath), L"/eSCL");
        TryScanner(pSearch, &pFound->Endpoint, pFound->wszName);
        HeapFree(GetProcessHeap(), 0, pFound);
    }

    /* Many printers can scan, and those on the USB cable don't call out on the network */
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, wszPortsKey, 0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        for (i = 0; cb = _countof(wszName), RegEnumKeyExW(hKey, i, wszName, &cb, NULL, NULL, NULL, NULL) == ERROR_SUCCESS; i++)
        {
            if (RegOpenKeyExW(hKey, wszName, 0, KEY_READ, &hPort) != ERROR_SUCCESS)
                continue;

            ZeroMemory(&Endpoint, sizeof(Endpoint));
            cb = sizeof(Endpoint.wszHost) - sizeof(WCHAR);
            if (RegQueryValueExW(hPort, L"Host", NULL, &dwType, (PBYTE)Endpoint.wszHost, &cb) == ERROR_SUCCESS && dwType == REG_SZ)
            {
                cb = sizeof(dwPort);
                if (RegQueryValueExW(hPort, L"Port", NULL, &dwType, (PBYTE)&dwPort, &cb) != ERROR_SUCCESS || dwType != REG_DWORD)
                    dwPort = 80;
                StringCchCopyW(Endpoint.wszPath, _countof(Endpoint.wszPath), L"/eSCL");
                Endpoint.wPort = (WORD)dwPort;
                TryScanner(pSearch, &Endpoint, L"");
            }
            RegCloseKey(hPort);
        }
        RegCloseKey(hKey);
    }

    if (!PostMessageW(hMain, WM_SCANNERS, 0, (LPARAM)pSearch))
        HeapFree(GetProcessHeap(), 0, pSearch);
    return 0;
}

static VOID
UpdateButtons(VOID)
{
    BOOL bIdle = !bScanning && !bSearching;
    BOOL bScanner = pScanners && pScanners->cScanners;
    WCHAR wszText[128], wszFormat[64];

    EnableWindow(GetDlgItem(hMain, IDC_SCAN), bScanning || (bIdle && bScanner));
    EnableWindow(GetDlgItem(hMain, IDC_SEARCH), bIdle);
    EnableWindow(GetDlgItem(hMain, IDC_SCANNER), bIdle && bScanner);
    EnableWindow(GetDlgItem(hMain, IDC_SAVE), !bScanning && cPages);
    EnableWindow(GetDlgItem(hMain, IDC_PRINT), !bScanning && cPages);
    EnableWindow(GetDlgItem(hMain, IDC_REMOVE), !bScanning && cPages);
    EnableWindow(GetDlgItem(hMain, IDC_PREVIOUS), iPage > 0);
    EnableWindow(GetDlgItem(hMain, IDC_NEXT), iPage + 1 < cPages);

    GetText(bScanning ? IDS_STOP : IDS_SCAN, wszText, _countof(wszText));
    SetDlgItemTextW(hMain, IDC_SCAN, wszText);

    wszText[0] = 0;
    if (cPages)
    {
        GetText(IDS_PAGE_OF, wszFormat, _countof(wszFormat));
        StringCchPrintfW(wszText, _countof(wszText), wszFormat, iPage + 1, cPages);
    }
    SetDlgItemTextW(hMain, IDC_PAGE, wszText);
    InvalidateRect(GetDlgItem(hMain, IDC_PICTURE), NULL, FALSE);
}

static VOID
StartSearch(VOID)
{
    HANDLE hThread;
    PSEARCH pSearch;

    if (bSearching || bScanning)
        return;
    pSearch = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pSearch));
    if (!pSearch)
        return;
    hThread = CreateThread(NULL, 0, SearchThread, pSearch, 0, NULL);
    if (!hThread)
    {
        HeapFree(GetProcessHeap(), 0, pSearch);
        return;
    }
    CloseHandle(hThread);
    bSearching = TRUE;
    SetState(IDS_SEARCHING, 0);
    UpdateButtons();
}

/** Only offers what the chosen scanner has. */
/* Offers only the colors that the chosen part of the scanner has */
static VOID
SourceChosen(VOID)
{
    int i = (int)SendDlgItemMessageW(hMain, IDC_SCANNER, CB_GETCURSEL, 0, 0), iItem;
    BOOL bColor = TRUE, bGray = TRUE;

    iItem = (int)SendDlgItemMessageW(hMain, IDC_SOURCE, CB_GETCURSEL, 0, 0);
    if (i >= 0 && iItem >= 0 && pScanners && i < (int)pScanners->cScanners)
    {
        PSCANNER pScanner = &pScanners->aScanners[i];
        BOOL bFeeder = (SendDlgItemMessageW(hMain, IDC_SOURCE, CB_GETITEMDATA, iItem, 0) == 1);

        bColor = (bFeeder ? pScanner->Feeder : pScanner->Glass).bColor;
        bGray = (bFeeder ? pScanner->Feeder : pScanner->Glass).bGray;
    }
    EnableWindow(GetDlgItem(hMain, IDC_COLOR), bColor);
    EnableWindow(GetDlgItem(hMain, IDC_GRAY), bGray);
    if (!bColor || !bGray)
        CheckRadioButton(hMain, IDC_COLOR, IDC_GRAY, bColor ? IDC_COLOR : IDC_GRAY);
}

static VOID
ScannerChosen(VOID)
{
    HWND hSource = GetDlgItem(hMain, IDC_SOURCE);
    int i = (int)SendDlgItemMessageW(hMain, IDC_SCANNER, CB_GETCURSEL, 0, 0), iItem;
    PSCANNER pScanner;
    WCHAR wszText[64];

    SendMessageW(hSource, CB_RESETCONTENT, 0, 0);
    if (i < 0 || !pScanners || i >= (int)pScanners->cScanners)
        return;

    pScanner = &pScanners->aScanners[i];
    for (i = 0; i < 2; i++)
    {
        if (!(i ? pScanner->Feeder : pScanner->Glass).bPresent)
            continue;
        GetText(IDS_SOURCE_FIRST + i, wszText, _countof(wszText));
        iItem = (int)SendMessageW(hSource, CB_ADDSTRING, 0, (LPARAM)wszText);
        SendMessageW(hSource, CB_SETITEMDATA, iItem, i);
    }
    SendMessageW(hSource, CB_SETCURSEL, 0, 0);
    SourceChosen();
}

static VOID
SearchDone(PSEARCH pSearch)
{
    HWND hList = GetDlgItem(hMain, IDC_SCANNER);
    int iChoose = 0;
    ULONG i;
    WCHAR wszOld[128] = L"";

    GetWindowTextW(hList, wszOld, _countof(wszOld));
    if (pScanners)
        HeapFree(GetProcessHeap(), 0, pScanners);
    pScanners = pSearch;
    bSearching = FALSE;

    SendMessageW(hList, CB_RESETCONTENT, 0, 0);
    for (i = 0; i < pSearch->cScanners; i++)
    {
        SendMessageW(hList, CB_ADDSTRING, 0, (LPARAM)pSearch->aScanners[i].wszName);
        if (!wcscmp(wszOld, pSearch->aScanners[i].wszName))
            iChoose = i;
    }
    SendMessageW(hList, CB_SETCURSEL, iChoose, 0);
    ScannerChosen();
    SetState(pSearch->cScanners ? IDS_CHOOSE : IDS_NONE_FOUND, 0);
    UpdateButtons();
    if (pSearch->cScanners)
        SendMessageW(hMain, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(hMain, IDC_SCAN), TRUE);
}

/* SCANNING ******************************************************************/

static BOOL
IsStopped(PVOID pContext)
{
    return bStop;
}

static VOID
GotPage(PVOID pContext, PBYTE pj, ULONG cj)
{
    if (!PostMessageW(hMain, WM_NEW_PAGE, cj, (LPARAM)pj))
        HeapFree(GetProcessHeap(), 0, pj);
}

static DWORD WINAPI
ScanThread(PVOID pParameter)
{
    PWORK pWork = pParameter;
    DWORD dwError = Scan(&pWork->Scanner, &pWork->Wish, GotPage, IsStopped, NULL);

    HeapFree(GetProcessHeap(), 0, pWork);
    PostMessageW(hMain, WM_SCAN_DONE, dwError, 0);
    return 0;
}

static VOID
StartScan(VOID)
{
    HANDLE hThread;
    int i = (int)SendDlgItemMessageW(hMain, IDC_SCANNER, CB_GETCURSEL, 0, 0);
    PWORK pWork;
    ULONG ul;

    if (i < 0 || !pScanners || i >= (int)pScanners->cScanners)
        return;
    pWork = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pWork));
    if (!pWork)
        return;

    pWork->Scanner = pScanners->aScanners[i];
    pWork->Wish.bColor = (IsDlgButtonChecked(hMain, IDC_COLOR) == BST_CHECKED);
    ul = (ULONG)SendDlgItemMessageW(hMain, IDC_QUALITY, CB_GETCURSEL, 0, 0);
    pWork->Wish.ulDpi = aulDpi[min(ul, _countof(aulDpi) - 1)];
    ul = (ULONG)SendDlgItemMessageW(hMain, IDC_PAPER_SIZE, CB_GETCURSEL, 0, 0);
    pWork->Wish.ulWidth = aSizes[min(ul, _countof(aSizes) - 1)].ulWidth;
    pWork->Wish.ulHeight = aSizes[min(ul, _countof(aSizes) - 1)].ulHeight;
    i = (int)SendDlgItemMessageW(hMain, IDC_SOURCE, CB_GETCURSEL, 0, 0);
    pWork->Wish.bFeeder = (SendDlgItemMessageW(hMain, IDC_SOURCE, CB_GETITEMDATA, i, 0) == 1);

    bStop = FALSE;
    hThread = CreateThread(NULL, 0, ScanThread, pWork, 0, NULL);
    if (!hThread)
    {
        HeapFree(GetProcessHeap(), 0, pWork);
        return;
    }
    CloseHandle(hThread);
    bScanning = TRUE;
    SetState(IDS_SCANNING, 0);
    UpdateButtons();
}

static VOID
AddPage(PBYTE pj, ULONG cj)
{
    int i = (int)SendDlgItemMessageW(hMain, IDC_QUALITY, CB_GETCURSEL, 0, 0);
    PAGE Page = { 0 };
    RECT rc;

    Page.pj = pj;
    Page.cj = cj;
    if (cPages >= MAX_PAGES || !ReadJpegSize(&Page))
    {
        ERR("The scanner sent %lu bytes that are not a page\n", cj);
        HeapFree(GetProcessHeap(), 0, pj);
        return;
    }
    /* Scanners that don't write it into the picture got what we asked for */
    if (Page.ulDpi < 50)
        Page.ulDpi = aulDpi[min((ULONG)i, _countof(aulDpi) - 1)];

    GetClientRect(GetDlgItem(hMain, IDC_PICTURE), &rc);
    MakeSmall(&Page, rc.right - 2, rc.bottom - 2);

    aPages[cPages] = Page;
    iPage = cPages++;
    bSaved = FALSE;
    UpdateButtons();
}

static VOID
ScanDone(DWORD dwError)
{
    bScanning = FALSE;
    switch (dwError)
    {
        case ERROR_SUCCESS:
            SetState(IDS_READY, 0);
            break;
        case ERROR_CANCELLED:
            SetState(IDS_CANCELED, 0);
            break;
        case ERROR_OUT_OF_PAPER:
            SetState(IDS_ERROR_EMPTY, 0);
            break;
        case ERROR_PRINTER_DRIVER_WARNED:
            SetState(IDS_ERROR_JAM, 0);
            break;
        case ERROR_BUSY:
            SetState(IDS_ERROR_BUSY, 0);
            break;
        case ERROR_TIMEOUT:
        case ERROR_CONNECTION_REFUSED:
        case ERROR_CONNECTION_ABORTED:
        case ERROR_HOST_UNREACHABLE:
        case WSAECONNREFUSED:
        case WSAECONNRESET:
        case WSAEHOSTUNREACH:
        case WSAETIMEDOUT:
            SetState(IDS_ERROR_AWAY, 0);
            break;
        default:
            SetState(IDS_ERROR_OTHER, dwError);
    }
    UpdateButtons();
}

static VOID
RemovePage(VOID)
{
    if (iPage >= cPages)
        return;
    HeapFree(GetProcessHeap(), 0, aPages[iPage].pj);
    DeleteObject(aPages[iPage].hbmSmall);
    cPages--;
    MoveMemory(&aPages[iPage], &aPages[iPage + 1], (cPages - iPage) * sizeof(PAGE));
    if (iPage && iPage >= cPages)
        iPage--;
    if (!cPages)
        bSaved = TRUE;
    UpdateButtons();
}

/* SAVING ********************************************************************/

/** Pictures hold one page each, so the second one gets a number behind its name. */
static BOOL
SavePictures(PCWSTR pwszFile, BOOL bPng)
{
    BOOL bOk = TRUE;
    PWSTR pwszDot;
    ULONG i;
    WCHAR wszBase[MAX_PATH], wszOne[MAX_PATH + 16];

    if (cPages == 1)
        return (bPng ? SavePng : SaveJpeg)(pwszFile, &aPages[0]);

    StringCchCopyW(wszBase, _countof(wszBase), pwszFile);
    pwszDot = wcsrchr(wszBase, L'.');
    if (pwszDot)
        *pwszDot = 0;
    for (i = 0; i < cPages && bOk; i++)
    {
        StringCchPrintfW(wszOne, _countof(wszOne), L"%s %lu.%s", wszBase, i + 1, bPng ? L"png" : L"jpg");
        bOk = (bPng ? SavePng : SaveJpeg)(wszOne, &aPages[i]);
    }
    return bOk;
}

static VOID
SaveAs(VOID)
{
    BOOL bOk;
    HCURSOR hOld;
    OPENFILENAMEW Dialog = { sizeof(Dialog) };
    PCWSTR pwszDot;
    PWSTR p;
    SYSTEMTIME Now;
    WCHAR wszFile[MAX_PATH], wszFilter[256], wszFolder[MAX_PATH], wszName[64];

    GetText(IDS_FILTER, wszFilter, _countof(wszFilter));
    for (p = wszFilter; *p; p++)
    {
        if (*p == L'|')
            *p = 0;
    }

    GetLocalTime(&Now);
    GetText(IDS_FILE_NAME, wszName, _countof(wszName));
    StringCchPrintfW(wszFile, _countof(wszFile), L"%s %04u-%02u-%02u %02u.%02u", wszName,
                     Now.wYear, Now.wMonth, Now.wDay, Now.wHour, Now.wMinute);
    if (SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, SHGFP_TYPE_CURRENT, wszFolder) != S_OK)
        wszFolder[0] = 0;

    Dialog.hwndOwner = hMain;
    Dialog.lpstrFilter = wszFilter;
    Dialog.nFilterIndex = 1;
    Dialog.lpstrFile = wszFile;
    Dialog.nMaxFile = _countof(wszFile);
    Dialog.lpstrInitialDir = wszFolder;
    Dialog.lpstrDefExt = L"pdf";
    Dialog.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&Dialog))
        return;

    hOld = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    pwszDot = PathFindExtensionW(wszFile);

    /* "Page.png" typed while PDF is chosen comes back as "Page.png.pdf" */
    if (!_wcsicmp(pwszDot, L".pdf"))
    {
        PCWSTR pwszTyped;

        *(PWSTR)pwszDot = 0;
        pwszTyped = PathFindExtensionW(wszFile);
        if ((_wcsicmp(pwszTyped, L".png") && _wcsicmp(pwszTyped, L".jpg") && _wcsicmp(pwszTyped, L".jpeg")) ||
            PathFileExistsW(wszFile))
        {
            *(PWSTR)pwszDot = L'.';
        }
        else
        {
            pwszDot = pwszTyped;
        }
    }

    if (!_wcsicmp(pwszDot, L".jpg") || !_wcsicmp(pwszDot, L".jpeg"))
        bOk = SavePictures(wszFile, FALSE);
    else if (!_wcsicmp(pwszDot, L".png"))
        bOk = SavePictures(wszFile, TRUE);
    else
        bOk = SavePdf(wszFile, aPages, cPages);
    SetCursor(hOld);

    if (bOk)
        bSaved = TRUE;
    SetState(bOk ? IDS_SAVED : IDS_SAVE_FAILED, 0);
}

/* THE WINDOW ****************************************************************/

static VOID
DrawPicture(const DRAWITEMSTRUCT *pItem)
{
    HBITMAP hbmOld;
    HDC hDC;
    int x, y;
    PAGE *pPage;
    RECT rc = pItem->rcItem;
    WCHAR wszText[128];

    /* Some looks give their windows another color than COLOR_BTNFACE */
    if (FAILED(DrawThemeParentBackground(pItem->hwndItem, pItem->hDC, &rc)))
        FillRect(pItem->hDC, &rc, GetSysColorBrush(COLOR_BTNFACE));
    if (iPage >= cPages)
    {
        SetBkMode(pItem->hDC, TRANSPARENT);
        SetTextColor(pItem->hDC, GetSysColor(COLOR_BTNTEXT));
        SelectObject(pItem->hDC, (HFONT)SendMessageW(hMain, WM_GETFONT, 0, 0));
        GetText(IDS_NO_PAGES, wszText, _countof(wszText));
        DrawTextW(pItem->hDC, wszText, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        return;
    }

    pPage = &aPages[iPage];
    x = (rc.right - pPage->cxSmall) / 2;
    y = (rc.bottom - pPage->cySmall) / 2;
    hDC = CreateCompatibleDC(pItem->hDC);
    hbmOld = SelectObject(hDC, pPage->hbmSmall);
    BitBlt(pItem->hDC, x, y, pPage->cxSmall, pPage->cySmall, hDC, 0, 0, SRCCOPY);
    SelectObject(hDC, hbmOld);
    DeleteDC(hDC);
}

static VOID
FillList(UINT uControl, UINT uFirst, ULONG c, int iChoose)
{
    ULONG i;
    WCHAR wszText[128];

    for (i = 0; i < c; i++)
    {
        GetText(uFirst + i, wszText, _countof(wszText));
        SendDlgItemMessageW(hMain, uControl, CB_ADDSTRING, 0, (LPARAM)wszText);
    }
    SendDlgItemMessageW(hMain, uControl, CB_SETCURSEL, iChoose, 0);
}

static INT_PTR CALLBACK
MainDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    WCHAR wszText[256], wszTitle[64];

    switch (uMsg)
    {
        case WM_INITDIALOG:
            hMain = hDlg;
            SendMessageW(hDlg, WM_SETICON, ICON_BIG, (LPARAM)LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_SCAN)));
            SendMessageW(hDlg, WM_SETICON, ICON_SMALL, (LPARAM)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_SCAN), IMAGE_ICON,
                         GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
            FillList(IDC_QUALITY, IDS_QUALITY_FIRST, _countof(aulDpi), 1);
            FillList(IDC_PAPER_SIZE, IDS_SIZE_FIRST, _countof(aSizes), 0);
            CheckRadioButton(hDlg, IDC_COLOR, IDC_GRAY, IDC_COLOR);
            StartSearch();
            return TRUE;

                case IDC_SOURCE:
                    if (HIWORD(wParam) == CBN_SELCHANGE)
                        SourceChosen();
                    return TRUE;

        case WM_SCANNERS:
            SearchDone((PSEARCH)lParam);
            return TRUE;

        case WM_NEW_PAGE:
            AddPage((PBYTE)lParam, (ULONG)wParam);
            return TRUE;

        case WM_SCAN_DONE:
            ScanDone((DWORD)wParam);
            return TRUE;

        case WM_DRAWITEM:
            if (wParam == IDC_PICTURE)
            {
                DrawPicture((const DRAWITEMSTRUCT*)lParam);
                return TRUE;
            }
            return FALSE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_SEARCH:
                    StartSearch();
                    return TRUE;

                case IDC_SCANNER:
                    if (HIWORD(wParam) == CBN_SELCHANGE)
                        ScannerChosen();
                    return TRUE;

                case IDC_SCAN:
                case IDOK:
                    if (bScanning)
                        bStop = TRUE;
                    else if (!bSearching)
                        StartScan();
                    return TRUE;

                case IDC_SAVE:
                    if (cPages && !bScanning)
                        SaveAs();
                    return TRUE;

                case IDC_PRINT:
                    if (cPages && !bScanning && !PrintPages(hDlg, aPages, cPages))
                        SetState(IDS_PRINT_FAILED, 0);
                    return TRUE;

                case IDC_REMOVE:
                    if (!bScanning)
                        RemovePage();
                    return TRUE;

                case IDC_PREVIOUS:
                    if (iPage)
                        iPage--;
                    UpdateButtons();
                    return TRUE;

                case IDC_NEXT:
                    if (iPage + 1 < cPages)
                        iPage++;
                    UpdateButtons();
                    return TRUE;

                case IDCANCEL:
                    if (!bSaved)
                    {
                        GetText(IDS_UNSAVED, wszText, _countof(wszText));
                        GetText(IDS_TITLE, wszTitle, _countof(wszTitle));
                        if (MessageBoxW(hDlg, wszText, wszTitle, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
                            return TRUE;
                    }
                    bStop = TRUE;
                    EndDialog(hDlg, 0);
                    return TRUE;
            }
    }
    return FALSE;
}

int WINAPI
wWinMain(HINSTANCE hInst, HINSTANCE hPrev, LPWSTR pwszCommandLine, int nShow)
{
    struct GdiplusStartupInput Input = { 1 };
    ULONG_PTR ulToken;
    WSADATA Data;

    hInstance = hInst;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    WSAStartup(MAKEWORD(2, 2), &Data);
    GdiplusStartup(&ulToken, &Input, NULL);
    DialogBoxParamW(hInst, MAKEINTRESOURCEW(IDD_MAIN), NULL, MainDlgProc, 0);
    GdiplusShutdown(ulToken);
    CoUninitialize();
    return 0;
}
