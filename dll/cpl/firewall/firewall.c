/*
 * PROJECT:     PawOS Firewall control panel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The firewall's window, and the question "let it in?"
 *
 * The firewall itself lives in tcpip.sys and works without any of this.
 */

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winioctl.h>
#include <commctrl.h>
#include <cpl.h>
#include <strsafe.h>

#include <drivers/pawfw/pawfw.h>

#include "resource.h"

static HINSTANCE hApplet;

/* Talks to the firewall in tcpip.sys */
static
BOOL
FirewallCall(DWORD dwCode, PVOID pIn, DWORD cbIn, PVOID pOut, DWORD cbOut)
{
    DWORD dwAccess = GENERIC_READ | GENERIC_WRITE;
    DWORD cbReturned;
    HANDLE hDevice;
    BOOL bResult;

    hDevice = CreateFileW(PAWFW_WIN32_NAME, dwAccess, FILE_SHARE_READ | FILE_SHARE_WRITE,
                          NULL, OPEN_EXISTING, 0, NULL);
    if (hDevice == INVALID_HANDLE_VALUE)
        return FALSE;

    bResult = DeviceIoControl(hDevice, dwCode, pIn, cbIn, pOut, cbOut, &cbReturned, NULL);
    CloseHandle(hDevice);
    return bResult && cbReturned == cbOut;
}

/* "\Device\HarddiskVolume1\Games\chess.exe" becomes "C:\Games\chess.exe" */
static
VOID
FriendlyPath(PCWSTR pszNtPath, PWSTR pszOut, SIZE_T cchOut)
{
    WCHAR szDrive[3] = L"A:", szTarget[MAX_PATH];
    SIZE_T cchTarget;

    for (; szDrive[0] <= L'Z'; szDrive[0]++)
    {
        if (!QueryDosDeviceW(szDrive, szTarget, _countof(szTarget)))
            continue;

        cchTarget = wcslen(szTarget);
        if (cchTarget && !_wcsnicmp(pszNtPath, szTarget, cchTarget) && pszNtPath[cchTarget] == L'\\')
        {
            StringCchPrintfW(pszOut, cchOut, L"%s%s", szDrive, pszNtPath + cchTarget);
            return;
        }
    }
    StringCchCopyW(pszOut, cchOut, pszNtPath);
}

static
PCWSTR
FileName(PCWSTR pszPath)
{
    PCWSTR pszSlash = wcsrchr(pszPath, L'\\');
    return pszSlash ? pszSlash + 1 : pszPath;
}

static
VOID
SetText(HWND hDlg, int idControl, UINT idString)
{
    WCHAR szText[512];

    LoadStringW(hApplet, idString, szText, _countof(szText));
    SetDlgItemTextW(hDlg, idControl, szText);
}

static
int
Say(HWND hDlg, UINT idString, UINT uType)
{
    WCHAR szText[512], szTitle[64];

    LoadStringW(hApplet, idString, szText, _countof(szText));
    LoadStringW(hApplet, IDS_CPLNAME, szTitle, _countof(szTitle));
    return MessageBoxW(hDlg, szText, szTitle, uType);
}

/* THE WINDOW *****************************************************************/

typedef struct _MAIN_DATA
{
    HFONT hBold;
    LONG lState;            /* what the window shows: 0 off, 1 on, -1 unknown */
    ULONGLONG ullStopped;
} MAIN_DATA, *PMAIN_DATA;

static
VOID
ShowStatus(HWND hDlg, PMAIN_DATA pData, BOOL bForce)
{
    PAWFW_STATUS Status;
    WCHAR szFormat[256], szText[256];
    LONG lState = -1;

    if (FirewallCall(IOCTL_PAWFW_GET_STATUS, NULL, 0, &Status, sizeof(Status)))
        lState = Status.Enabled ? 1 : 0;
    else
        ZeroMemory(&Status, sizeof(Status));

    if (bForce || lState != pData->lState)
    {
        pData->lState = lState;
        SetText(hDlg, IDC_STATE, lState == 1 ? IDS_ON : lState == 0 ? IDS_OFF : IDS_UNKNOWN);
        SetText(hDlg, IDC_EXPLAIN,
                lState == 1 ? IDS_ON_EXPLAIN : lState == 0 ? IDS_OFF_EXPLAIN : IDS_UNKNOWN_EXPLAIN);
        SetText(hDlg, IDC_SWITCH, lState == 1 ? IDS_TURN_OFF : IDS_TURN_ON);
        EnableWindow(GetDlgItem(hDlg, IDC_SWITCH), lState != -1);
    }

    if (bForce || Status.Stopped != pData->ullStopped)
    {
        pData->ullStopped = Status.Stopped;
        LoadStringW(hApplet, IDS_COUNT, szFormat, _countof(szFormat));
        StringCchPrintfW(szText, _countof(szText), szFormat, Status.Stopped);
        SetDlgItemTextW(hDlg, IDC_COUNT, szText);
    }
}

static
VOID
EnableRuleButtons(HWND hDlg)
{
    BOOL bAny = ListView_GetNextItem(GetDlgItem(hDlg, IDC_PROGRAMS), -1, LVNI_SELECTED) != -1;

    EnableWindow(GetDlgItem(hDlg, IDC_ALLOW), bAny);
    EnableWindow(GetDlgItem(hDlg, IDC_BLOCK), bAny);
    EnableWindow(GetDlgItem(hDlg, IDC_FORGET), bAny);
}

static
VOID
ClearRules(HWND hList)
{
    LVITEMW Item;

    ZeroMemory(&Item, sizeof(Item));
    Item.mask = LVIF_PARAM;
    for (Item.iItem = ListView_GetItemCount(hList) - 1; Item.iItem >= 0; Item.iItem--)
    {
        if (SendMessageW(hList, LVM_GETITEMW, 0, (LPARAM)&Item))
            HeapFree(GetProcessHeap(), 0, (PVOID)Item.lParam);
    }
    ListView_DeleteAllItems(hList);
}

static
VOID
ShowRules(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_PROGRAMS);
    WCHAR szPath[PAWFW_MAX_PATH], szDecision[64];
    PPAWFW_RULE pRule;
    LVITEMW Item;
    ULONG Index;

    ClearRules(hList);
    for (Index = 0; Index < PAWFW_MAX_RULES; Index++)
    {
        pRule = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pRule));
        if (!pRule)
            break;
        if (!FirewallCall(IOCTL_PAWFW_GET_RULE, &Index, sizeof(Index), pRule, sizeof(*pRule)))
        {
            HeapFree(GetProcessHeap(), 0, pRule);
            break;
        }

        FriendlyPath(pRule->Program, szPath, _countof(szPath));
        LoadStringW(hApplet, pRule->Action == PAWFW_ALLOW ? IDS_ALLOWED : IDS_BLOCKED,
                    szDecision, _countof(szDecision));

        ZeroMemory(&Item, sizeof(Item));
        Item.mask = LVIF_TEXT | LVIF_PARAM;
        Item.iItem = Index;
        Item.pszText = (PWSTR)FileName(szPath);
        Item.lParam = (LPARAM)pRule;
        Item.iItem = (int)SendMessageW(hList, LVM_INSERTITEMW, 0, (LPARAM)&Item);
        if (Item.iItem == -1)
        {
            HeapFree(GetProcessHeap(), 0, pRule);
            break;
        }

        Item.mask = LVIF_TEXT;
        Item.iSubItem = 1;
        Item.pszText = szDecision;
        SendMessageW(hList, LVM_SETITEMW, 0, (LPARAM)&Item);
        Item.iSubItem = 2;
        Item.pszText = szPath;
        SendMessageW(hList, LVM_SETITEMW, 0, (LPARAM)&Item);
    }
    EnableRuleButtons(hDlg);
}

static
VOID
ChangeRules(HWND hDlg, ULONG Action)
{
    HWND hList = GetDlgItem(hDlg, IDC_PROGRAMS);
    BOOL bOk = TRUE;
    LVITEMW Item;

    ZeroMemory(&Item, sizeof(Item));
    Item.mask = LVIF_PARAM;
    Item.iItem = -1;
    while ((Item.iItem = ListView_GetNextItem(hList, Item.iItem, LVNI_SELECTED)) != -1)
    {
        if (SendMessageW(hList, LVM_GETITEMW, 0, (LPARAM)&Item))
        {
            PPAWFW_RULE pRule = (PPAWFW_RULE)Item.lParam;
            pRule->Action = Action;
            if (!FirewallCall(IOCTL_PAWFW_SET_RULE, pRule, sizeof(*pRule), NULL, 0))
                bOk = FALSE;
        }
    }
    ShowRules(hDlg);
    if (!bOk)
        Say(hDlg, IDS_FAILED, MB_ICONWARNING);
}

static
VOID
AddColumn(HWND hList, int iColumn, UINT idString, int cx)
{
    WCHAR szText[64];
    LVCOLUMNW Column;

    LoadStringW(hApplet, idString, szText, _countof(szText));
    ZeroMemory(&Column, sizeof(Column));
    Column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    Column.pszText = szText;
    Column.cx = cx;
    Column.iSubItem = iColumn;
    SendMessageW(hList, LVM_INSERTCOLUMNW, iColumn, (LPARAM)&Column);
}

static
INT_PTR
CALLBACK
MainDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PMAIN_DATA pData = (PMAIN_DATA)GetWindowLongPtrW(hDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            HWND hList = GetDlgItem(hDlg, IDC_PROGRAMS);
            LOGFONTW lf;
            RECT rc;

            pData = (PMAIN_DATA)lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)pData);

            SendMessageW(hDlg, WM_SETICON, ICON_BIG,
                         (LPARAM)LoadIconW(hApplet, MAKEINTRESOURCEW(IDI_FIREWALL)));

            if (GetObjectW((HFONT)SendMessageW(hDlg, WM_GETFONT, 0, 0), sizeof(lf), &lf))
            {
                lf.lfWeight = FW_BOLD;
                pData->hBold = CreateFontIndirectW(&lf);
                SendDlgItemMessageW(hDlg, IDC_STATE, WM_SETFONT, (WPARAM)pData->hBold, FALSE);
            }

            GetClientRect(hList, &rc);
            rc.right -= GetSystemMetrics(SM_CXVSCROLL);
            ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT);
            AddColumn(hList, 0, IDS_COL_PROGRAM, rc.right * 3 / 10);
            AddColumn(hList, 1, IDS_COL_DECISION, rc.right * 2 / 10);
            AddColumn(hList, 2, IDS_COL_WHERE, rc.right * 5 / 10);

            ShowStatus(hDlg, pData, TRUE);
            ShowRules(hDlg);
            SetTimer(hDlg, 1, 2000, NULL);

            /* Enter closes the window. It must not turn the firewall off. */
            SetFocus(GetDlgItem(hDlg, IDOK));
            return FALSE;
        }

        case WM_TIMER:
            ShowStatus(hDlg, pData, FALSE);
            return TRUE;

        case WM_NOTIFY:
            if (((LPNMHDR)lParam)->idFrom == IDC_PROGRAMS &&
                ((LPNMHDR)lParam)->code == LVN_ITEMCHANGED)
            {
                EnableRuleButtons(hDlg);
            }
            return FALSE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_SWITCH:
                {
                    ULONG Enable = pData->lState != 1;

                    if (!Enable &&
                        Say(hDlg, IDS_CONFIRM_OFF, MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
                    {
                        return TRUE;
                    }
                    if (!FirewallCall(IOCTL_PAWFW_SET_ENABLED, &Enable, sizeof(Enable), NULL, 0))
                        Say(hDlg, IDS_FAILED, MB_ICONWARNING);
                    ShowStatus(hDlg, pData, TRUE);
                    return TRUE;
                }

                case IDC_ALLOW:
                    ChangeRules(hDlg, PAWFW_ALLOW);
                    return TRUE;

                case IDC_BLOCK:
                    ChangeRules(hDlg, PAWFW_BLOCK);
                    return TRUE;

                case IDC_FORGET:
                    ChangeRules(hDlg, PAWFW_FORGET);
                    return TRUE;

                case IDOK:
                case IDCANCEL:
                    EndDialog(hDlg, 0);
                    return TRUE;
            }
            break;

        case WM_DESTROY:
            KillTimer(hDlg, 1);
            ClearRules(GetDlgItem(hDlg, IDC_PROGRAMS));
            if (pData->hBold)
                DeleteObject(pData->hBold);
            break;
    }
    return FALSE;
}

LONG
CALLBACK
CPlApplet(HWND hwndCPl, UINT uMsg, LPARAM lParam1, LPARAM lParam2)
{
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES };
    MAIN_DATA Data;
    CPLINFO *pInfo;

    switch (uMsg)
    {
        case CPL_INIT:
            return TRUE;

        case CPL_GETCOUNT:
            return 1;

        case CPL_INQUIRE:
            pInfo = (CPLINFO*)lParam2;
            pInfo->lData = 0;
            pInfo->idIcon = IDI_FIREWALL;
            pInfo->idName = IDS_CPLNAME;
            pInfo->idInfo = IDS_CPLDESCRIPTION;
            break;

        case CPL_DBLCLK:
            InitCommonControlsEx(&icc);
            ZeroMemory(&Data, sizeof(Data));
            DialogBoxParamW(hApplet, MAKEINTRESOURCEW(IDD_MAIN), hwndCPl, MainDlgProc, (LPARAM)&Data);
            break;
    }
    return FALSE;
}

/* THE QUESTION ***************************************************************/

static
VOID
FormatInto(HWND hDlg, int idControl, UINT idString, PCWSTR psz1, PCWSTR psz2)
{
    DWORD_PTR Args[2] = { (DWORD_PTR)psz1, (DWORD_PTR)psz2 };
    WCHAR szFormat[512], szText[1024];

    LoadStringW(hApplet, idString, szFormat, _countof(szFormat));
    if (FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY,
                       szFormat, 0, 0, szText, _countof(szText), (va_list*)Args))
    {
        SetDlgItemTextW(hDlg, idControl, szText);
    }
}

static
INT_PTR
CALLBACK
QuestionDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            PPAWFW_QUESTION pQuestion = (PPAWFW_QUESTION)lParam;
            const BYTE *ip = (const BYTE*)&pQuestion->RemoteAddress;
            WCHAR szPath[PAWFW_MAX_PATH], szFrom[32];

            FriendlyPath(pQuestion->Program, szPath, _countof(szPath));
            StringCchPrintfW(szFrom, _countof(szFrom), L"%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
            FormatInto(hDlg, IDC_QUESTION, IDS_QUESTION, FileName(szPath), NULL);
            FormatInto(hDlg, IDC_DETAILS, IDS_DETAILS, szFrom, szPath);
            MessageBeep(MB_ICONQUESTION);

            /* The safe answer is the one that Enter gives */
            SetFocus(GetDlgItem(hDlg, IDC_KEEPOUT));
            return FALSE;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_LETIN:
                case IDC_KEEPOUT:
                case IDCANCEL:
                    EndDialog(hDlg, LOWORD(wParam));
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

/* Started at logon: rundll32 firewall.cpl,FirewallWatch
   Waits for questions of the firewall and passes them on to the user. */
VOID
CALLBACK
FirewallWatchW(HWND hwnd, HINSTANCE hInst, LPWSTR pszCmdLine, int nCmdShow)
{
    PAWFW_QUESTION Question;
    PAWFW_RULE Rule;
    HANDLE hMutex;
    INT_PTR iAnswer;

    /* One per desktop is enough */
    hMutex = CreateMutexW(NULL, FALSE, L"Local\\PawFirewallWatch");
    if (hMutex == NULL || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (hMutex != NULL)
            CloseHandle(hMutex);
        return;
    }

    for (;;)
    {
        while (FirewallCall(IOCTL_PAWFW_NEXT_QUESTION, NULL, 0, &Question, sizeof(Question)))
        {
            iAnswer = DialogBoxParamW(hApplet, MAKEINTRESOURCEW(IDD_QUESTION), NULL,
                                      QuestionDlgProc, (LPARAM)&Question);

            /* Closed without an answer: it stays out, and we ask again after a restart */
            if (iAnswer != IDC_LETIN && iAnswer != IDC_KEEPOUT)
                continue;

            ZeroMemory(&Rule, sizeof(Rule));
            Rule.Action = iAnswer == IDC_LETIN ? PAWFW_ALLOW : PAWFW_BLOCK;
            StringCchCopyW(Rule.Program, _countof(Rule.Program), Question.Program);
            if (!FirewallCall(IOCTL_PAWFW_SET_RULE, &Rule, sizeof(Rule), NULL, 0))
                Say(NULL, IDS_FAILED, MB_ICONWARNING | MB_TOPMOST);
        }

        if (GetLastError() == ERROR_ACCESS_DENIED)
            break;      /* not an administrator, nothing to do here */

        Sleep(1000);
    }
    CloseHandle(hMutex);
}

BOOL
WINAPI
DllMain(HINSTANCE hinstDLL, DWORD dwReason, LPVOID lpvReserved)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        hApplet = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}
