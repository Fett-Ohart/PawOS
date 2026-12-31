#include "intl.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <strsafe.h>


/* Any resource of shell32 that all translations have: it shows which languages there are */
#define SHELL32_IDD_RUN 1

static HWND s_hwndUILanguage;

/* What the user has now, or will have after the next logon */
static LANGID
GetChosenUILanguage(VOID)
{
    WCHAR szValue[16];
    DWORD dwSize = sizeof(szValue);

    if (SHGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"MUILanguagePending",
                    NULL, szValue, &dwSize) == ERROR_SUCCESS && dwSize > sizeof(WCHAR))
    {
        LANGID LangId;
        szValue[_countof(szValue) - 1] = UNICODE_NULL;
        LangId = (LANGID)wcstoul(szValue, NULL, 16);
        if (LangId)
            return LangId;
    }
    return GetUserDefaultUILanguage();
}

/* Languages are named in themselves, so everybody finds the own one */
static BOOL CALLBACK
AddUILanguageProc(HMODULE hModule, LPCWSTR lpType, LPCWSTR lpName, WORD wLanguage, LONG_PTR lParam)
{
    HWND hwndCombo = (HWND)lParam;
    WCHAR szName[128];
    INT iItem;

    if (PRIMARYLANGID(wLanguage) == LANG_NEUTRAL)
        return TRUE;
    if (SUBLANGID(wLanguage) == SUBLANG_NEUTRAL)
        {
        /* The default of Portuguese is the one of Brazil, which has its own translation */
        wLanguage = MAKELANGID(PRIMARYLANGID(wLanguage),
                               PRIMARYLANGID(wLanguage) == LANG_PORTUGUESE ? SUBLANG_PORTUGUESE : SUBLANG_DEFAULT);
    }
    if (!GetLocaleInfoW(MAKELCID(wLanguage, SORT_DEFAULT), LOCALE_SNATIVELANGNAME, szName, _countof(szName)) ||
        !szName[0])
        return TRUE;
    CharUpperBuffW(szName, 1);

    /* Two of the same: the country tells them apart */
    if (wLanguage == MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_UK) || PRIMARYLANGID(wLanguage) == LANG_PORTUGUESE ||
        wLanguage == MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_HONGKONG))
    {
        WCHAR szCountry[64], *pch = wcschr(szName, L'(');

        /* The Chinese name has the kind of writing there, which is the same as in Taiwan */
        if (pch)
        {
            while (pch > szName && pch[-1] == L' ')
                pch--;
            *pch = UNICODE_NULL;
        }
        if (GetLocaleInfoW(MAKELCID(wLanguage, SORT_DEFAULT), LOCALE_SNATIVECTRYNAME, szCountry, _countof(szCountry)))
        {
            StringCchCatW(szName, _countof(szName), L" (");
            StringCchCatW(szName, _countof(szName), szCountry);
            StringCchCatW(szName, _countof(szName), L")");
        }
    }

    for (iItem = (INT)SendMessageW(hwndCombo, CB_GETCOUNT, 0, 0) - 1; iItem >= 0; --iItem)
    {
        if (SendMessageW(hwndCombo, CB_GETITEMDATA, iItem, 0) == wLanguage)
            return TRUE;
    }
    iItem = (INT)SendMessageW(hwndCombo, CB_ADDSTRING, 0, (LPARAM)szName);
    if (iItem >= 0)
        SendMessageW(hwndCombo, CB_SETITEMDATA, iItem, wLanguage);
    return TRUE;
}

static HWND
AddControl(HWND hwndDlg, LPCWSTR pszClass, UINT uStringId, DWORD dwStyle, INT x, INT y, INT cx, INT cy, UINT uId)
{
    WCHAR szText[512] = L"";
    RECT rc;
    HWND hwnd;

    if (uStringId)
        LoadStringW(hApplet, uStringId, szText, _countof(szText));
    SetRect(&rc, x, y, x + cx, y + cy);
    MapDialogRect(hwndDlg, &rc);
    hwnd = CreateWindowExW(0, pszClass, szText, WS_CHILD | WS_VISIBLE | dwStyle, rc.left, rc.top,
                           rc.right - rc.left, rc.bottom - rc.top, hwndDlg, (HMENU)(UINT_PTR)uId, hApplet, NULL);
    SendMessageW(hwnd, WM_SETFONT, SendMessageW(hwndDlg, WM_GETFONT, 0, 0), FALSE);
    return hwnd;
}

/*
 * XP has this part only with more than one language installed. All languages are always there in
 * PawOS, so the part is, too. It's made here and not in the 40 translations of the page.
 */
static VOID
CreateUILanguagePart(HWND hwndDlg)
{
    HMODULE hShell32;
    LANGID LangId = GetChosenUILanguage();
    INT i, iSame = -1;

    AddControl(hwndDlg, L"Button", IDS_UILANG_TITLE, BS_GROUPBOX, 5, 150, 234, 76, (UINT)-1);
    AddControl(hwndDlg, L"Static", IDS_UILANG_TEXT, SS_LEFT, 12, 162, 220, 26, (UINT)-1);
    s_hwndUILanguage = AddControl(hwndDlg, L"ComboBox", 0,
                                  CBS_DROPDOWNLIST | CBS_SORT | CBS_AUTOHSCROLL | WS_VSCROLL | WS_TABSTOP,
                                  12, 190, 219, 150, IDC_UILANG_COMBO);
    AddControl(hwndDlg, L"Static", IDS_UILANG_NOTE, SS_LEFT, 12, 208, 220, 16, (UINT)-1);

    hShell32 = LoadLibraryExW(L"shell32.dll", NULL, LOAD_LIBRARY_AS_DATAFILE);
    if (hShell32)
    {
        EnumResourceLanguagesW(hShell32, (LPCWSTR)RT_DIALOG, MAKEINTRESOURCEW(SHELL32_IDD_RUN),
                               AddUILanguageProc, (LONG_PTR)s_hwndUILanguage);
        FreeLibrary(hShell32);
    }

    for (i = (INT)SendMessageW(s_hwndUILanguage, CB_GETCOUNT, 0, 0) - 1; i >= 0; --i)
    {
        LANGID Item = (LANGID)SendMessageW(s_hwndUILanguage, CB_GETITEMDATA, i, 0);
        if (Item == LangId)
        {
            iSame = i;
            break;
        }
        if (PRIMARYLANGID(Item) == PRIMARYLANGID(LangId))
            iSame = i;
    }
    SendMessageW(s_hwndUILanguage, CB_SETCURSEL, iSame, 0);
}

/* The change is for the next logon: programs that run now would mix the languages */
static VOID
ApplyUILanguage(HWND hwndDlg)
{
    INT iItem = (INT)SendMessageW(s_hwndUILanguage, CB_GETCURSEL, 0, 0);
    LANGID LangId;

    if (iItem < 0)
        return;
    LangId = (LANGID)SendMessageW(s_hwndUILanguage, CB_GETITEMDATA, iItem, 0);
    if (LangId == GetChosenUILanguage())
        return;
    if (!NT_SUCCESS(NtSetDefaultUILanguage(LangId)))
    {
        PrintErrorMsgBox(IDS_ERROR_INT_KEY_REG);
        return;
    }
    ResourceMessageBox(hwndDlg, MB_OK | MB_ICONINFORMATION, IDS_UILANG_TITLE, IDS_UILANG_DONE);
}

/* Property page dialog callback */
INT_PTR CALLBACK
LanguagesPageProc(HWND hwndDlg,
                  UINT uMsg,
                  WPARAM wParam,
                  LPARAM lParam)
{
    SHELLEXECUTEINFOW shInputDll;

    switch (uMsg)
    {
        case WM_INITDIALOG:
            /* The letters and the typing of all these languages are always installed */
            CheckDlgButton(hwndDlg, IDC_INST_FILES_FOR_RTOL_LANG, BST_CHECKED);
            CheckDlgButton(hwndDlg, IDC_INST_FILES_FOR_ASIAN, BST_CHECKED);
            EnableWindow(GetDlgItem(hwndDlg, IDC_INST_FILES_FOR_RTOL_LANG), FALSE);
            EnableWindow(GetDlgItem(hwndDlg, IDC_INST_FILES_FOR_ASIAN), FALSE);
            CreateUILanguagePart(hwndDlg);
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                /* If "detail" button pressed */
                case IDC_DETAIL_BUTTON:
                    if (HIWORD(wParam) == BN_CLICKED)
                    {
                        memset(&shInputDll, 0x0, sizeof(SHELLEXECUTEINFOW));
                        shInputDll.cbSize = sizeof(shInputDll);
                        shInputDll.hwnd = hwndDlg;
                        shInputDll.lpVerb = L"open";
                        shInputDll.lpFile = L"RunDll32.exe";
                        shInputDll.lpParameters = L"shell32.dll,Control_RunDLL input.dll";
                        if (ShellExecuteExW(&shInputDll) == 0)
                        {
                            PrintErrorMsgBox(IDS_ERROR_INPUT_DLL);
                        }
                    }
                    break;

                case IDC_UILANG_COMBO:
                    if (HIWORD(wParam) == CBN_SELCHANGE)
                        PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                    break;
            }
            break;

        case WM_NOTIFY:
            if (((LPNMHDR)lParam)->code == (UINT)PSN_APPLY) /* Apply changes */
            {
                ApplyUILanguage(hwndDlg);
                PropSheet_UnChanged(GetParent(hwndDlg), hwndDlg);
            }
            break;
    }
    return FALSE;
}

/* EOF */
