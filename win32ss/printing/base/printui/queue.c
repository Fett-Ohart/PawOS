/*
 * PROJECT:     PawOS driverless printing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The windows behind the Printers folder: print queue, adding a printer, test page
 */

#ifndef UNICODE
#define UNICODE
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winspool.h>
#include <commctrl.h>
#include <commdlg.h>
#define PAWMAKER_RUN
#include <pawmaker.h>

#include "rasterdrv.h"
#include "queue.h"

#include <wine/debug.h>
WINE_DEFAULT_DEBUG_CHANNEL(printui);

#define WM_ADD_DONE     (WM_APP + 1)
#define REFRESH_TIMER   1
#define XCV_NAME        L",XcvMonitor PawOS Network Printers"

typedef struct _ADD_WORK
{
    HWND hDlg;
    DWORD dwError;
    WCHAR wszAddress[256];
    WCHAR wszPrinter[256];
} ADD_WORK, *PADD_WORK;

static HINSTANCE
_Instance(void)
{
    return GetModuleHandleW(L"printui.dll");
}

BOOL
BeginModernLook(ULONG_PTR *pCookie)
{
    static HANDLE hContext = NULL;
    ACTCTXW Context = { sizeof(Context) };
    HANDLE h;

    if (!hContext)
    {
        Context.dwFlags = ACTCTX_FLAG_HMODULE_VALID | ACTCTX_FLAG_RESOURCE_NAME_VALID;
        Context.hModule = _Instance();
        Context.lpResourceName = MAKEINTRESOURCEW(123);
        h = CreateActCtxW(&Context);
        if (h == INVALID_HANDLE_VALUE)
            return FALSE;
        if (InterlockedCompareExchangePointer(&hContext, h, NULL))
            ReleaseActCtx(h);
    }
    return ActivateActCtx(hContext, pCookie);
}

void
EndModernLook(BOOL bBegun, ULONG_PTR Cookie)
{
    if (bBegun)
        DeactivateActCtx(0, Cookie);
}

static void
_Text(UINT uId, PWSTR pwszText, int cch)
{
    if (!LoadStringW(_Instance(), uId, pwszText, cch))
        *pwszText = 0;
}

static int
_Say(HWND hWnd, LPCWSTR pszPrinter, UINT uId, UINT uType)
{
    WCHAR wszText[512], wszFormat[256];

    _Text(uId, wszFormat, _countof(wszFormat));
    _snwprintf(wszText, _countof(wszText) - 1, wszFormat, pszPrinter);
    wszText[_countof(wszText) - 1] = 0;
    return MessageBoxW(hWnd, wszText, pszPrinter, uType);
}

static HANDLE
_Open(LPCWSTR pszPrinter, ACCESS_MASK Access)
{
    HANDLE hPrinter;
    PRINTER_DEFAULTSW Defaults = { NULL, NULL, Access };

    return OpenPrinterW((LPWSTR)pszPrinter, &hPrinter, &Defaults) ? hPrinter : NULL;
}

static PVOID
_GetPrinter(HANDLE hPrinter, DWORD dwLevel)
{
    DWORD cb = 0;
    PVOID p;

    GetPrinterW(hPrinter, dwLevel, NULL, 0, &cb);
    p = cb ? malloc(cb) : NULL;
    if (p && !GetPrinterW(hPrinter, dwLevel, p, cb, &cb))
    {
        free(p);
        p = NULL;
    }
    return p;
}

BOOL
MakeDefaultPrinter(HWND hWndParent, LPCWSTR pszPrinter)
{
    if (SetDefaultPrinterW(pszPrinter))
        return TRUE;

    _Say(hWndParent, pszPrinter, IDS_FAILED, MB_ICONWARNING);
    return FALSE;
}

BOOL
RemovePrinter(HWND hWndParent, LPCWSTR pszPrinter, BOOL bQuiet)
{
    BOOL bOk = FALSE;
    HANDLE hPrinter;

    if (!bQuiet && _Say(hWndParent, pszPrinter, IDS_REMOVE, MB_YESNO | MB_ICONQUESTION) != IDYES)
        return FALSE;

    hPrinter = _Open(pszPrinter, PRINTER_ACCESS_ADMINISTER);
    if (hPrinter)
    {
        bOk = DeletePrinter(hPrinter);
        ClosePrinter(hPrinter);
    }

    if (!bOk && !bQuiet)
        _Say(hWndParent, pszPrinter, IDS_FAILED, MB_ICONWARNING);
    return bOk;
}

/* Lets the user choose the settings every new document starts with. */
BOOL
ShowPrinterDefaults(HWND hWndParent, LPCWSTR pszPrinter)
{
    BOOL bOk = FALSE;
    HANDLE hPrinter = _Open(pszPrinter, PRINTER_ACCESS_ADMINISTER);
    LONG cb, lResult = -1;
    PDEVMODEW pDevMode = NULL;
    PRINTER_INFO_9W pi9;

    if (hPrinter)
    {
        cb = DocumentPropertiesW(hWndParent, hPrinter, (LPWSTR)pszPrinter, NULL, NULL, 0);
        pDevMode = cb > 0 ? calloc(1, cb) : NULL;
        if (pDevMode)
            lResult = DocumentPropertiesW(hWndParent, hPrinter, (LPWSTR)pszPrinter, pDevMode, NULL, DM_OUT_BUFFER | DM_IN_PROMPT);

        if (lResult == IDOK)
        {
            pi9.pDevMode = pDevMode;
            bOk = SetPrinterW(hPrinter, 9, (PBYTE)&pi9, 0);
        }
        free(pDevMode);
        ClosePrinter(hPrinter);
    }

    if (lResult < 0 || (lResult == IDOK && !bOk))
    {
        ERR("Saving the settings failed: result %ld, error %lu\n", lResult, GetLastError());
        _Say(hWndParent, pszPrinter, IDS_FAILED, MB_ICONWARNING);
    }
    return bOk;
}

BOOL
PrintTestPage(HWND hWndParent, LPCWSTR pszPrinter)
{
    static const COLORREF aColors[] =
    {
        RGB(0, 174, 239), RGB(236, 0, 140), RGB(255, 242, 0), RGB(0, 0, 0),
        RGB(220, 40, 40), RGB(40, 160, 60), RGB(40, 70, 200), RGB(255, 255, 255)
    };
    BOOL bOk = FALSE;
    DOCINFOW DocInfo = { sizeof(DocInfo) };
    HBRUSH hBrush;
    HDC hDC;
    HFONT hBig, hSmall, hOld;
    int cx, cy, dpi, i, y;
    RECT rc;
    WCHAR wszText[512], wszFormat[256], wszTitle[64];

    hDC = CreateDCW(L"WINSPOOL", pszPrinter, NULL, NULL);
    if (hDC)
    {
        _Text(IDS_TEST_TITLE, wszTitle, _countof(wszTitle));
        DocInfo.lpszDocName = wszTitle;
        cx = GetDeviceCaps(hDC, HORZRES);
        cy = GetDeviceCaps(hDC, VERTRES);
        dpi = GetDeviceCaps(hDC, LOGPIXELSY);
        hBig = CreateFontW(-dpi / 2, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Tahoma");
        hSmall = CreateFontW(-dpi / 6, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Tahoma");

        if (StartDocW(hDC, &DocInfo) > 0)
        {
            if (StartPage(hDC) > 0)
            {
                y = dpi / 2;
                SetBkMode(hDC, TRANSPARENT);
                hOld = SelectObject(hDC, hBig);
                SetRect(&rc, dpi / 2, y, cx - dpi / 2, y + dpi);
                DrawTextW(hDC, wszTitle, -1, &rc, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
                y += dpi;

                SelectObject(hDC, hSmall);
                _Text(IDS_TEST_TEXT, wszFormat, _countof(wszFormat));
                _snwprintf(wszText, _countof(wszText) - 1, wszFormat, pszPrinter);
                wszText[_countof(wszText) - 1] = 0;
                SetRect(&rc, dpi / 2, y, cx - dpi / 2, y + dpi * 2);
                DrawTextW(hDC, wszText, -1, &rc, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
                y += dpi * 2;

                for (i = 0; i < (int)_countof(aColors); i++)
                {
                    int w = (cx - dpi) / (int)_countof(aColors);
                    hBrush = CreateSolidBrush(aColors[i]);
                    SelectObject(hDC, hBrush);
                    Rectangle(hDC, dpi / 2 + i * w, y, dpi / 2 + (i + 1) * w, y + dpi);
                    SelectObject(hDC, GetStockObject(NULL_BRUSH));
                    DeleteObject(hBrush);
                }

                /* A frame along the edge shows whether anything gets cut off. */
                Rectangle(hDC, 0, 0, cx, cy);
                SelectObject(hDC, hOld);
                bOk = (EndPage(hDC) > 0);
            }
            if (EndDoc(hDC) <= 0)
                bOk = FALSE;
        }

        DeleteObject(hBig);
        DeleteObject(hSmall);
        DeleteDC(hDC);
    }

    _Say(hWndParent, pszPrinter, bOk ? IDS_TEST_SENT : IDS_FAILED, bOk ? MB_ICONINFORMATION : MB_ICONWARNING);
    return bOk;
}

static void
_JobStatus(const JOB_INFO_2W *pJob, PWSTR pwszText, int cch)
{
    UINT uId = IDS_JOB_WAITING;

    if (pJob->pStatus && *pJob->pStatus)
    {
        lstrcpynW(pwszText, pJob->pStatus, cch);
        return;
    }

    if (pJob->Status & JOB_STATUS_DELETING)
        uId = IDS_JOB_CANCELING;
    else if (pJob->Status & JOB_STATUS_ERROR)
        uId = IDS_JOB_ERROR;
    else if (pJob->Status & JOB_STATUS_PAUSED)
        uId = IDS_JOB_PAUSED;
    else if (pJob->Status & JOB_STATUS_PRINTING)
        uId = IDS_JOB_PRINTING;
    else if (pJob->Status & JOB_STATUS_SPOOLING)
        uId = IDS_JOB_SPOOLING;
    _Text(uId, pwszText, cch);
}

static DWORD
_SelectedJob(HWND hDlg)
{
    LVITEMW Item = { LVIF_PARAM };
    HWND hList = GetDlgItem(hDlg, IDC_QUEUE_LIST);

    Item.iItem = ListView_GetNextItem(hList, -1, LVNI_SELECTED);
    if (Item.iItem < 0 || !SendMessageW(hList, LVM_GETITEMW, 0, (LPARAM)&Item))
        return 0;
    return (DWORD)Item.lParam;
}

static void
_SetCell(HWND hList, int iItem, int iColumn, LPCWSTR pszText)
{
    WCHAR wszOld[256];
    LVITEMW Item = { 0 };

    /* Only touch what changed, or the list flickers. */
    Item.iSubItem = iColumn;
    Item.pszText = wszOld;
    Item.cchTextMax = _countof(wszOld);
    wszOld[0] = 0;
    SendMessageW(hList, LVM_GETITEMTEXTW, iItem, (LPARAM)&Item);
    if (wcscmp(wszOld, pszText) == 0)
        return;

    Item.pszText = (LPWSTR)pszText;
    SendMessageW(hList, LVM_SETITEMTEXTW, iItem, (LPARAM)&Item);
}

static void
_UpdateButtons(HWND hDlg, BOOL bJobs)
{
    BOOL bSelected = (_SelectedJob(hDlg) != 0);

    EnableWindow(GetDlgItem(hDlg, IDC_JOB_CANCEL), bSelected);
    EnableWindow(GetDlgItem(hDlg, IDC_JOB_PAUSE), bSelected);
    EnableWindow(GetDlgItem(hDlg, IDC_JOB_RESTART), bSelected);
    EnableWindow(GetDlgItem(hDlg, IDC_CANCEL_ALL), bJobs);
}

static void
_RefreshQueue(HWND hDlg)
{
    LPCWSTR pszPrinter = (LPCWSTR)GetWindowLongPtrW(hDlg, DWLP_USER);
    DWORD cb = 0, cJobs = 0, i, dwStatus = 0;
    HANDLE hPrinter = _Open(pszPrinter, PRINTER_ACCESS_USE);
    HWND hList = GetDlgItem(hDlg, IDC_QUEUE_LIST);
    LVITEMW Item = { 0 };
    PJOB_INFO_2W pJobs = NULL;
    PPRINTER_INFO_2W pi2;
    UINT uState = IDS_STATE_READY;
    WCHAR wszText[256], wszOld[256];

    if (!hPrinter)
    {
        uState = IDS_STATE_GONE;
    }
    else
    {
        EnumJobsW(hPrinter, 0, 1000, 2, NULL, 0, &cb, &cJobs);
        pJobs = cb ? malloc(cb) : NULL;
        if (!pJobs || !EnumJobsW(hPrinter, 0, 1000, 2, (PBYTE)pJobs, cb, &cb, &cJobs))
            cJobs = 0;

        pi2 = _GetPrinter(hPrinter, 2);
        if (pi2)
        {
            dwStatus = pi2->Status;
            free(pi2);
        }
        ClosePrinter(hPrinter);

        if (dwStatus & PRINTER_STATUS_PAUSED)
            uState = IDS_STATE_PAUSED;
        else if (dwStatus & PRINTER_STATUS_PAPER_OUT)
            uState = IDS_STATE_PAPER;
        else if (dwStatus & PRINTER_STATUS_PAPER_JAM)
            uState = IDS_STATE_JAM;
        else if (dwStatus & PRINTER_STATUS_DOOR_OPEN)
            uState = IDS_STATE_DOOR;
        else if (dwStatus & PRINTER_STATUS_NO_TONER)
            uState = IDS_STATE_INK;
        else if (dwStatus & PRINTER_STATUS_OFFLINE)
            uState = IDS_STATE_OFFLINE;
        else if (dwStatus & (PRINTER_STATUS_ERROR | PRINTER_STATUS_USER_INTERVENTION))
            uState = IDS_STATE_HELP;
    }

    /* Rows of finished documents go, the others stay where they are and keep the selection. */
    for (Item.iItem = ListView_GetItemCount(hList) - 1; Item.iItem >= 0; Item.iItem--)
    {
        Item.mask = LVIF_PARAM;
        SendMessageW(hList, LVM_GETITEMW, 0, (LPARAM)&Item);
        for (i = 0; i < cJobs && pJobs[i].JobId != (DWORD)Item.lParam; i++);
        if (i == cJobs)
            ListView_DeleteItem(hList, Item.iItem);
    }

    for (i = 0; i < cJobs; i++)
    {
        LVFINDINFOW Find = { LVFI_PARAM };
        int iRow;

        Find.lParam = pJobs[i].JobId;
        iRow = (int)SendMessageW(hList, LVM_FINDITEMW, (WPARAM)-1, (LPARAM)&Find);
        if (iRow < 0)
        {
            Item.mask = LVIF_PARAM | LVIF_TEXT;
            Item.iItem = i;
            Item.iSubItem = 0;
            Item.lParam = pJobs[i].JobId;
            Item.pszText = pJobs[i].pDocument ? pJobs[i].pDocument : L"";
            iRow = (int)SendMessageW(hList, LVM_INSERTITEMW, 0, (LPARAM)&Item);
        }

        _JobStatus(&pJobs[i], wszText, _countof(wszText));
        _SetCell(hList, iRow, 1, wszText);
        wszText[0] = 0;
        if (pJobs[i].TotalPages)
            _snwprintf(wszText, _countof(wszText) - 1, L"%lu", pJobs[i].TotalPages);
        _SetCell(hList, iRow, 2, wszText);
        _SetCell(hList, iRow, 3, pJobs[i].pUserName ? pJobs[i].pUserName : L"");
    }

    /* A document in trouble says why, and there's more room for that up here than in its row */
    _Text(uState, wszText, _countof(wszText));
    for (i = 0; i < cJobs && uState == IDS_STATE_READY; i++)
    {
        if ((pJobs[i].Status & (JOB_STATUS_ERROR | JOB_STATUS_OFFLINE | JOB_STATUS_PAPEROUT | JOB_STATUS_USER_INTERVENTION)) &&
            pJobs[i].pStatus && *pJobs[i].pStatus)
        {
            lstrcpynW(wszText, pJobs[i].pStatus, _countof(wszText));
            break;
        }
    }
    free(pJobs);

    GetDlgItemTextW(hDlg, IDC_QUEUE_STATE, wszOld, _countof(wszOld));
    if (wcscmp(wszText, wszOld) != 0)
        SetDlgItemTextW(hDlg, IDC_QUEUE_STATE, wszText);

    _Text((dwStatus & PRINTER_STATUS_PAUSED) ? IDS_RESUME_PRINTER : IDS_PAUSE_PRINTER, wszText, _countof(wszText));
    GetDlgItemTextW(hDlg, IDC_PAUSE_PRINTER, wszOld, _countof(wszOld));
    if (wcscmp(wszText, wszOld) != 0)
        SetDlgItemTextW(hDlg, IDC_PAUSE_PRINTER, wszText);

    _UpdateButtons(hDlg, cJobs != 0);
}

static void
_JobCommand(HWND hDlg, UINT uButton)
{
    LPCWSTR pszPrinter = (LPCWSTR)GetWindowLongPtrW(hDlg, DWLP_USER);
    BOOL bOk = FALSE;
    DWORD cb = 0, dwCommand = JOB_CONTROL_CANCEL, dwJob = _SelectedJob(hDlg);
    HANDLE hPrinter = _Open(pszPrinter, PRINTER_ACCESS_ADMINISTER);
    PJOB_INFO_1W pJob;
    PPRINTER_INFO_2W pi2;

    if (hPrinter)
    {
        switch (uButton)
        {
            case IDC_PAUSE_PRINTER:
                pi2 = _GetPrinter(hPrinter, 2);
                dwCommand = (pi2 && (pi2->Status & PRINTER_STATUS_PAUSED)) ? PRINTER_CONTROL_RESUME : PRINTER_CONTROL_PAUSE;
                free(pi2);
                bOk = SetPrinterW(hPrinter, 0, NULL, dwCommand);
                break;

            case IDC_CANCEL_ALL:
                bOk = SetPrinterW(hPrinter, 0, NULL, PRINTER_CONTROL_PURGE);
                break;

            case IDC_JOB_PAUSE:
                /* The same button pauses and goes on. */
                dwCommand = JOB_CONTROL_PAUSE;
                GetJobW(hPrinter, dwJob, 1, NULL, 0, &cb);
                pJob = cb ? malloc(cb) : NULL;
                if (pJob && GetJobW(hPrinter, dwJob, 1, (PBYTE)pJob, cb, &cb) && (pJob->Status & JOB_STATUS_PAUSED))
                    dwCommand = JOB_CONTROL_RESUME;
                free(pJob);
                bOk = SetJobW(hPrinter, dwJob, 0, NULL, dwCommand);
                break;

            default:
                if (uButton == IDC_JOB_RESTART)
                    dwCommand = JOB_CONTROL_RESTART;
                bOk = SetJobW(hPrinter, dwJob, 0, NULL, dwCommand);
        }
        ClosePrinter(hPrinter);
    }

    if (!bOk)
        _Say(hDlg, pszPrinter, IDS_FAILED, MB_ICONWARNING);
    _RefreshQueue(hDlg);
}

/** The list lies on the window itself, without a box behind it. */
static void
_ColorList(HWND hList)
{
    ListView_SetBkColor(hList, GetSysColor(COLOR_BTNFACE));
    ListView_SetTextBkColor(hList, CLR_NONE);
    ListView_SetTextColor(hList, GetSysColor(COLOR_BTNTEXT));
    InvalidateRect(hList, NULL, TRUE);
}

static INT_PTR CALLBACK
_QueueDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    static const struct { UINT uId; int cx; } aColumns[] =
    {
        { IDS_COL_DOCUMENT, 44 }, { IDS_COL_STATUS, 30 }, { IDS_COL_PAGES, 10 }, { IDS_COL_OWNER, 16 }
    };

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            HWND hList = GetDlgItem(hDlg, IDC_QUEUE_LIST);
            LVCOLUMNW Column = { LVCF_TEXT | LVCF_WIDTH };
            RECT rc;
            UINT i;
            WCHAR wszText[64];

            SetWindowLongPtrW(hDlg, DWLP_USER, lParam);
            SetWindowTextW(hDlg, (LPCWSTR)lParam);
            SendMessageW(hDlg, WM_SETICON, ICON_SMALL, (LPARAM)LoadIconW(_Instance(), MAKEINTRESOURCEW(IDI_PRINTER)));

            ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT);
            _ColorList(hList);
            GetClientRect(hList, &rc);
            for (i = 0; i < _countof(aColumns); i++)
            {
                _Text(aColumns[i].uId, wszText, _countof(wszText));
                Column.pszText = wszText;
                Column.cx = rc.right * aColumns[i].cx / 100;
                SendMessageW(hList, LVM_INSERTCOLUMNW, i, (LPARAM)&Column);
            }

            _RefreshQueue(hDlg);
            SetTimer(hDlg, REFRESH_TIMER, 1500, NULL);
            return TRUE;
        }

        case WM_SYSCOLORCHANGE:
        case WM_THEMECHANGED:
            _ColorList(GetDlgItem(hDlg, IDC_QUEUE_LIST));
            return FALSE;

        case WM_TIMER:
            _RefreshQueue(hDlg);
            return TRUE;

        case WM_NOTIFY:
            if (((LPNMHDR)lParam)->code == LVN_ITEMCHANGED)
                _UpdateButtons(hDlg, ListView_GetItemCount(GetDlgItem(hDlg, IDC_QUEUE_LIST)) != 0);
            return FALSE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_JOB_CANCEL:
                case IDC_JOB_PAUSE:
                case IDC_JOB_RESTART:
                case IDC_PAUSE_PRINTER:
                case IDC_CANCEL_ALL:
                    _JobCommand(hDlg, LOWORD(wParam));
                    return TRUE;

                case IDCANCEL:
                case IDOK:
                    KillTimer(hDlg, REFRESH_TIMER);
                    EndDialog(hDlg, 0);
                    return TRUE;
            }
    }
    return FALSE;
}

void
ShowPrintQueue(HWND hWndParent, LPCWSTR pszPrinter)
{
    BOOL bBegun;
    ULONG_PTR Cookie;

    InitCommonControls();
    bBegun = BeginModernLook(&Cookie);
    DialogBoxParamW(_Instance(), MAKEINTRESOURCEW(IDD_QUEUE), hWndParent, _QueueDlgProc, (LPARAM)pszPrinter);
    EndModernLook(bBegun, Cookie);
}

static DWORD WINAPI
_AddThread(PVOID pParameter)
{
    PADD_WORK pWork = pParameter;
    DWORD cb, dwStatus = ERROR_SUCCESS;
    HANDLE hXcv = _Open(XCV_NAME, SERVER_ACCESS_ADMINISTER);

    pWork->dwError = ERROR_SUCCESS;
    if (!hXcv)
    {
        pWork->dwError = GetLastError();
    }
    else
    {
        if (!XcvDataW(hXcv, pWork->wszAddress[0] ? L"PawAddPrinter" : L"PawSearch", (PBYTE)pWork->wszAddress,
                      (lstrlenW(pWork->wszAddress) + 1) * sizeof(WCHAR), (PBYTE)pWork->wszPrinter,
                      sizeof(pWork->wszPrinter), &cb, &dwStatus))
        {
            pWork->dwError = GetLastError();
        }
        else
        {
            pWork->dwError = dwStatus;
        }
        ClosePrinter(hXcv);
    }

    if (!pWork->hDlg || !PostMessageW(pWork->hDlg, WM_ADD_DONE, 0, (LPARAM)pWork))
        free(pWork);
    return 0;
}

/* An empty address looks for printers on the network. */
static BOOL
_StartAdding(HWND hDlg, LPCWSTR pszAddress)
{
    HANDLE hThread;
    PADD_WORK pWork = calloc(1, sizeof(*pWork));

    if (!pWork)
        return FALSE;

    pWork->hDlg = hDlg;
    lstrcpynW(pWork->wszAddress, pszAddress, _countof(pWork->wszAddress));
    hThread = CreateThread(NULL, 0, _AddThread, pWork, 0, NULL);
    if (!hThread)
    {
        free(pWork);
        return FALSE;
    }
    CloseHandle(hThread);
    return TRUE;
}

static void
_RefreshPrinters(HWND hDlg)
{
    DWORD cb = 0, cPrinters = 0, i;
    HWND hList = GetDlgItem(hDlg, IDC_FOUND_LIST);
    PPRINTER_INFO_4W pi4;

    EnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 4, NULL, 0, &cb, &cPrinters);
    pi4 = cb ? malloc(cb) : NULL;
    if (!pi4 || !EnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 4, (PBYTE)pi4, cb, &cb, &cPrinters))
        cPrinters = 0;

    for (i = 0; i < cPrinters; i++)
    {
        if (SendMessageW(hList, LB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)pi4[i].pPrinterName) == LB_ERR)
            SendMessageW(hList, LB_ADDSTRING, 0, (LPARAM)pi4[i].pPrinterName);
    }
    free(pi4);
}

/* Installs the driver of a printer's maker from its INF file. Without a port the printer is looked for on the cable. */
BOOL
InstallMakerDriver(HWND hWnd, LPCWSTR pszInf, LPCWSTR pszModel, LPCWSTR pszPort, LPCWSTR pszName, BOOL bQuiet)
{
    DWORD dwResult;
    LPCWSTR apszValues[4], pszFile;
    PWSTR pszArguments;
    SIZE_T cch = wcslen(pszInf) + 80;
    int i;
    UINT uText;
    static const LPCWSTR apszNames[] = { L"install \"", L" \"model=", L" \"port=", L" \"name=" };

    apszValues[0] = pszInf;
    apszValues[1] = pszModel;
    apszValues[2] = pszPort;
    apszValues[3] = pszName;
    for (i = 1; i < 4; i++)
        cch += apszValues[i] ? wcslen(apszValues[i]) : 0;
    pszArguments = calloc(cch, sizeof(WCHAR));
    if (!pszArguments)
        return FALSE;
    for (i = 0; i < 4; i++)
    {
        if (!apszValues[i])
            continue;
        wcscat(pszArguments, apszNames[i]);
        wcscat(pszArguments, apszValues[i]);
        wcscat(pszArguments, L"\"");
    }
    dwResult = RunMaker(hWnd, pszArguments);
    free(pszArguments);

    if (dwResult == MAKER_OK)
        return TRUE;
    if (bQuiet)
        return FALSE;
    uText = dwResult == MAKER_NEEDS_WINDOWS ? IDS_MAKER_WINDOWS :
            dwResult == MAKER_NOT_CONNECTED ? IDS_MAKER_LATER : IDS_MAKER_FAILED;
    pszFile = wcsrchr(pszInf, L'\\');
    _Say(hWnd, pszFile ? pszFile + 1 : pszInf, uText, MB_ICONWARNING);
    return FALSE;
}

static void
_ChooseMakerDriver(HWND hDlg)
{
    OPENFILENAMEW Open;
    PWSTR p;
    WCHAR wszFile[MAX_PATH] = L"", wszFilter[100], wszText[256];

    _Text(IDS_MAKER_FILTER, wszFilter, _countof(wszFilter));
    for (p = wszFilter; *p; p++)
    {
        if (*p == L'|')
            *p = 0;
    }
    ZeroMemory(&Open, sizeof(Open));
    Open.lStructSize = sizeof(Open);
    Open.hwndOwner = hDlg;
    Open.lpstrFilter = wszFilter;
    Open.lpstrFile = wszFile;
    Open.nMaxFile = _countof(wszFile);
    Open.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER;
    if (!GetOpenFileNameW(&Open))
        return;

    _Text(IDS_MAKER_BUSY, wszText, _countof(wszText));
    SetDlgItemTextW(hDlg, IDC_ADD_STATE, wszText);
    if (InstallMakerDriver(hDlg, wszFile, NULL, NULL, NULL, FALSE))
    {
        GetWindowTextW(hDlg, wszFilter, _countof(wszFilter));
        _Say(hDlg, wszFilter, IDS_MAKER_READY, MB_ICONINFORMATION);
    }
    SetDlgItemTextW(hDlg, IDC_ADD_STATE, L"");
    SendDlgItemMessageW(hDlg, IDC_FOUND_LIST, LB_RESETCONTENT, 0, 0);
    _RefreshPrinters(hDlg);
}

static INT_PTR CALLBACK
_AddDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    WCHAR wszText[256];

    switch (uMsg)
    {
        case WM_INITDIALOG:
            SendMessageW(hDlg, WM_SETICON, ICON_SMALL, (LPARAM)LoadIconW(_Instance(), MAKEINTRESOURCEW(IDI_PRINTER)));
            SendDlgItemMessageW(hDlg, IDC_ADDRESS, EM_LIMITTEXT, 250, 0);
            EnableWindow(GetDlgItem(hDlg, IDC_ADD), FALSE);
            _RefreshPrinters(hDlg);
            _StartAdding(NULL, L"");
            SetTimer(hDlg, REFRESH_TIMER, 2000, NULL);
            return TRUE;

        case WM_TIMER:
            _RefreshPrinters(hDlg);
            return TRUE;

        case WM_ADD_DONE:
        {
            PADD_WORK pWork = (PADD_WORK)lParam;

            SetDlgItemTextW(hDlg, IDC_ADD_STATE, L"");
            EnableWindow(GetDlgItem(hDlg, IDC_ADD), TRUE);
            _RefreshPrinters(hDlg);
            if (pWork->dwError == ERROR_SUCCESS)
            {
                SetDlgItemTextW(hDlg, IDC_ADDRESS, L"");
                SendDlgItemMessageW(hDlg, IDC_FOUND_LIST, LB_SELECTSTRING, (WPARAM)-1, (LPARAM)pWork->wszPrinter);
                _Say(hDlg, pWork->wszPrinter, IDS_ADDED, MB_ICONINFORMATION);
            }
            else
            {
                _Say(hDlg, pWork->wszAddress, IDS_NOT_ADDED, MB_ICONWARNING);
            }
            free(pWork);
            return TRUE;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_ADDRESS:
                    if (HIWORD(wParam) == EN_CHANGE)
                        EnableWindow(GetDlgItem(hDlg, IDC_ADD), GetWindowTextLengthW((HWND)lParam) != 0);
                    return TRUE;

                case IDC_ADD:
                    GetDlgItemTextW(hDlg, IDC_ADDRESS, wszText, _countof(wszText));
                    if (wszText[0] && _StartAdding(hDlg, wszText))
                    {
                        EnableWindow(GetDlgItem(hDlg, IDC_ADD), FALSE);
                        _Text(IDS_ADDING, wszText, _countof(wszText));
                        SetDlgItemTextW(hDlg, IDC_ADD_STATE, wszText);
                    }
                    return TRUE;

                case IDC_MAKER_DRIVER:
                    _ChooseMakerDriver(hDlg);
                    return TRUE;

                case IDC_TEST_PAGE:
                {
                    LRESULT i = SendDlgItemMessageW(hDlg, IDC_FOUND_LIST, LB_GETCURSEL, 0, 0);
                    if (i == LB_ERR && SendDlgItemMessageW(hDlg, IDC_FOUND_LIST, LB_GETCOUNT, 0, 0) == 1)
                        i = 0;
                    if (i != LB_ERR && SendDlgItemMessageW(hDlg, IDC_FOUND_LIST, LB_GETTEXTLEN, i, 0) < (LRESULT)_countof(wszText) &&
                        SendDlgItemMessageW(hDlg, IDC_FOUND_LIST, LB_GETTEXT, i, (LPARAM)wszText) != LB_ERR)
                    {
                        PrintTestPage(hDlg, wszText);
                    }
                    else
                    {
                        MessageBeep(MB_ICONWARNING);
                    }
                    return TRUE;
                }

                case IDCANCEL:
                case IDOK:
                    KillTimer(hDlg, REFRESH_TIMER);
                    EndDialog(hDlg, 0);
                    return TRUE;
            }
    }
    return FALSE;
}

void
ShowAddPrinter(HWND hWndParent)
{
    BOOL bBegun;
    ULONG_PTR Cookie;

    bBegun = BeginModernLook(&Cookie);
    DialogBoxParamW(_Instance(), MAKEINTRESOURCEW(IDD_ADD), hWndParent, _AddDlgProc, 0);
    EndModernLook(bBegun, Cookie);
}
