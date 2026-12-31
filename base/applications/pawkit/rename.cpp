/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Renames many files at once, and shows every new name before anything happens
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Rename in a folder with more than one file selected ends up here (dll/win32/shell32/PawPeek.cpp).
 * Each window has a thread of its own, so a slow drive doesn't hold up the rest of the kit.
 */

#include "precomp.h"
#include <algorithm>
using std::min;
using std::max;
#include "rename.h"
#include "renamebox.h"

struct CRenameBox
{
    std::wstring Folder;                /* ends with a backslash */
    std::vector<CRenameItem> Items;
    std::set<std::wstring> Others;      /* what else is in the folder, in small letters */
    std::vector<CRenameStep> Undo;
    UINT Change, Wrong;
};

static std::wstring Str(UINT id)
{
    WCHAR text[256] = L"";
    LoadStringW(g_hInstance, id, text, _countof(text));
    return text;
}

static std::wstring Str(UINT id, UINT number)
{
    WCHAR text[300];
    StringCchPrintfW(text, _countof(text), Str(id).c_str(), number);
    return text;
}

static std::wstring GetText(HWND hwnd, INT id)
{
    WCHAR text[256];
    GetDlgItemTextW(hwnd, id, text, _countof(text));
    return text;
}

static void ReadFolder(CRenameBox *box)
{
    std::set<std::wstring> own;
    WIN32_FIND_DATAW fd;
    for (size_t i = 0; i < box->Items.size(); i++)
        own.insert(LowerCase(box->Items[i].Old));
    box->Others.clear();
    HANDLE hFind = FindFirstFileW((box->Folder + L"*").c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE)
        return;
    do
    {
        std::wstring name = LowerCase(fd.cFileName);
        if (!own.count(name))
            box->Others.insert(name);
    }
    while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
}

/* The new names, and what is wrong with them */
static void Update(HWND hwnd, CRenameBox *box)
{
    CRenameRules rules;
    rules.Find = GetText(hwnd, IDC_NAME_FIND);
    rules.Replace = GetText(hwnd, IDC_NAME_REPLACE);
    rules.MatchCase = IsDlgButtonChecked(hwnd, IDC_NAME_CASE) == BST_CHECKED;
    rules.Pattern = GetText(hwnd, IDC_NAME_PATTERN);
    rules.Start = min<UINT>(GetDlgItemInt(hwnd, IDC_NAME_START, NULL, FALSE), 1000000000u);
    rules.Letters = max<INT>(0, (INT)SendDlgItemMessageW(hwnd, IDC_NAME_LETTERS, CB_GETCURSEL, 0, 0));
    box->Change = MakeNames(box->Items, rules, box->Others, &box->Wrong);

    std::wstring status = Str(IDS_NAME_CHANGE, box->Change);
    if (box->Wrong)
        status = Str(IDS_NAME_WRONG, box->Wrong);
    SetDlgItemTextW(hwnd, IDC_NAME_STATUS, status.c_str());
    EnableWindow(GetDlgItem(hwnd, IDOK), box->Change && !box->Wrong);
    InvalidateRect(GetDlgItem(hwnd, IDC_NAME_LIST), NULL, FALSE);
}

static DWORD Do(CRenameBox *box, const CRenameStep &step)
{
    std::wstring from = box->Folder + step.From, to = box->Folder + step.To;
    if (!MoveFileW(from.c_str(), to.c_str()))
        return GetLastError();
    box->Items[step.Item].Old = step.To;
    SHChangeNotify(box->Items[step.Item].Folder ? SHCNE_RENAMEFOLDER : SHCNE_RENAMEITEM, SHCNF_PATHW, from.c_str(), to.c_str());
    return ERROR_SUCCESS;
}

/* Does the steps. When one can't be done, takes back all the others. */
static BOOL Run(HWND hwnd, CRenameBox *box, const std::vector<CRenameStep> &steps)
{
    std::vector<CRenameStep> back;
    DWORD error = ERROR_SUCCESS;
    std::wstring name;
    HCURSOR hOld = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    for (size_t i = 0; i < steps.size() && !error; i++)
    {
        error = Do(box, steps[i]);
        CRenameStep undo = { steps[i].To, steps[i].From, steps[i].Item };
        if (!error)
            back.push_back(undo);
        else
            name = steps[i].From;
    }
    std::reverse(back.begin(), back.end());
    if (error)
    {
        for (size_t i = 0; i < back.size(); i++)
            Do(box, back[i]);
        back.clear();
    }
    SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW | SHCNF_FLUSH, box->Folder.c_str(), NULL);
    SetCursor(hOld);
    if (error)
    {
        WCHAR reason[256] = L"", text[800];
        FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0, reason, _countof(reason), NULL);
        StringCchPrintfW(text, _countof(text), Str(IDS_NAME_FAILED).c_str(), name.c_str(), reason);
        MessageBoxW(hwnd, text, Str(IDS_NAME_TITLE).c_str(), MB_OK | MB_ICONWARNING);
        return FALSE;
    }
    box->Undo = back;
    return TRUE;
}

static void Clear(HWND hwnd)
{
    SetDlgItemTextW(hwnd, IDC_NAME_FIND, L"");
    SetDlgItemTextW(hwnd, IDC_NAME_REPLACE, L"");
    SetDlgItemTextW(hwnd, IDC_NAME_PATTERN, L"");
    SendDlgItemMessageW(hwnd, IDC_NAME_LETTERS, CB_SETCURSEL, 0, 0);
}

static void Rename(HWND hwnd, CRenameBox *box, BOOL undo)
{
    ReadFolder(box);        /* it may have changed since */
    if (!undo)
    {
        Update(hwnd, box);
        if (!box->Change || box->Wrong)
            return;
    }
    UINT count = undo ? (UINT)box->Items.size() : box->Change;
    BOOL done = Run(hwnd, box, undo ? std::vector<CRenameStep>(box->Undo) : PlanSteps(box->Items, box->Others));
    if (done)
    {
        Clear(hwnd);
        if (undo)
            box->Undo.clear();
    }
    Update(hwnd, box);
    if (done)
        SetDlgItemTextW(hwnd, IDC_NAME_STATUS, undo ? Str(IDS_NAME_UNDONE).c_str() : Str(IDS_NAME_DONE, count).c_str());
    EnableWindow(GetDlgItem(hwnd, IDC_NAME_UNDO), !box->Undo.empty());
    SetDlgItemTextW(hwnd, IDCANCEL, Str(IDS_NAME_CLOSE).c_str());
    if (done)
        SendMessageW(hwnd, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(hwnd, undo ? IDC_NAME_PATTERN : IDCANCEL), TRUE);
}

static void Init(HWND hwnd, CRenameBox *box)
{
    HWND hwndList = GetDlgItem(hwnd, IDC_NAME_LIST);
    RECT rc;
    ListView_SetExtendedListViewStyle(hwndList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    GetClientRect(hwndList, &rc);
    INT width = (rc.right - GetSystemMetrics(SM_CXVSCROLL)) / 2;
    for (INT i = 0; i < 2; i++)
    {
        std::wstring title = Str(i ? IDS_NAME_NEW : IDS_NAME_OLD);
        LVCOLUMNW column = { LVCF_TEXT | LVCF_WIDTH };
        column.pszText = &title[0];
        column.cx = width;
        ListView_InsertColumn(hwndList, i, &column);
    }
    ListView_SetItemCount(hwndList, (INT)box->Items.size());
    for (INT i = 0; i < 4; i++)
        SendDlgItemMessageW(hwnd, IDC_NAME_LETTERS, CB_ADDSTRING, 0, (LPARAM)Str(IDS_NAME_LETTERS + i).c_str());
    SendDlgItemMessageW(hwnd, IDC_NAME_LETTERS, CB_SETCURSEL, 0, 0);
    SetDlgItemInt(hwnd, IDC_NAME_START, 1, FALSE);
    SendDlgItemMessageW(hwnd, IDC_NAME_START, EM_LIMITTEXT, 9, 0);
    EnableWindow(GetDlgItem(hwnd, IDC_NAME_UNDO), FALSE);
    ReadFolder(box);
    Update(hwnd, box);

    /* over the folder, not behind it */
    RECT work;
    GetWindowRect(hwnd, &rc);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    SetWindowPos(hwnd, HWND_TOP, work.left + max<LONG>(0, (work.right - work.left - rc.right + rc.left) / 2),
                 work.top + max<LONG>(0, (work.bottom - work.top - rc.bottom + rc.top) / 2), 0, 0, SWP_NOSIZE);
    SetForegroundWindow(hwnd);
}

static LRESULT ListNotify(CRenameBox *box, NMHDR *header)
{
    static const UINT wrong[] = { 0, 0, IDS_NAME_BAD, IDS_NAME_TWICE, IDS_NAME_TAKEN };
    if (header->code == LVN_GETDISPINFOW)
    {
        LVITEMW &item = ((NMLVDISPINFOW *)header)->item;
        if ((item.mask & LVIF_TEXT) && item.iItem >= 0 && (size_t)item.iItem < box->Items.size())
        {
            const CRenameItem &file = box->Items[item.iItem];
            std::wstring text = item.iSubItem ? file.New : file.Old;
            if (item.iSubItem && file.State > NAME_NEW)
                text = Str(wrong[file.State]) + L"  " + text;
            lstrcpynW(item.pszText, text.c_str(), item.cchTextMax);
        }
    }
    else if (header->code == NM_CUSTOMDRAW)
    {
        NMLVCUSTOMDRAW *draw = (NMLVCUSTOMDRAW *)header;
        if (draw->nmcd.dwDrawStage == CDDS_PREPAINT)
            return CDRF_NOTIFYITEMDRAW;
        if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT)
            return CDRF_NOTIFYSUBITEMDRAW;
        if (draw->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM) && draw->nmcd.dwItemSpec < box->Items.size())
        {
            INT state = box->Items[draw->nmcd.dwItemSpec].State;
            draw->clrText = !draw->iSubItem || state == NAME_NEW ? GetSysColor(COLOR_WINDOWTEXT) :
                            state == NAME_SAME ? GetSysColor(COLOR_GRAYTEXT) : RGB(255, 92, 120);
            return CDRF_NEWFONT;
        }
    }
    return 0;
}

static INT_PTR CALLBACK RenameProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    CRenameBox *box = (CRenameBox *)GetWindowLongPtrW(hwnd, DWLP_USER);
    switch (message)
    {
        case WM_INITDIALOG:
            SetWindowLongPtrW(hwnd, DWLP_USER, lParam);
            Init(hwnd, (CRenameBox *)lParam);
            SetFocus(GetDlgItem(hwnd, IDC_NAME_PATTERN));
            return FALSE;

        case WM_COMMAND:
            if (!box)
                return FALSE;
            switch (LOWORD(wParam))
            {
                case IDC_NAME_FIND:
                case IDC_NAME_REPLACE:
                case IDC_NAME_PATTERN:
                case IDC_NAME_START:
                    if (HIWORD(wParam) == EN_CHANGE)
                        Update(hwnd, box);
                    return TRUE;
                case IDC_NAME_LETTERS:
                    if (HIWORD(wParam) == CBN_SELCHANGE)
                        Update(hwnd, box);
                    return TRUE;
                case IDC_NAME_CASE:
                    Update(hwnd, box);
                    return TRUE;
                case IDOK:
                    Rename(hwnd, box, FALSE);
                    return TRUE;
                case IDC_NAME_UNDO:
                    Rename(hwnd, box, TRUE);
                    return TRUE;
                case IDCANCEL:
                    EndDialog(hwnd, 0);
                    return TRUE;
            }
            break;

        case WM_NOTIFY:
            if (box && ((NMHDR *)lParam)->idFrom == IDC_NAME_LIST)
            {
                SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, ListNotify(box, (NMHDR *)lParam));
                return TRUE;
            }
            break;
    }
    return FALSE;
}

static DWORD WINAPI RenameThread(LPVOID param)
{
    CRenameBox *box = (CRenameBox *)param;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_RENAME), NULL, RenameProc, (LPARAM)box);
    CoUninitialize();
    delete box;
    return 0;
}

/* paths: one after the other, each with a zero at its end, and one more zero after the last */
BOOL Rename_Open(LPCWSTR paths, SIZE_T length)
{
    LPCWSTR end = paths + length;
    if (length < 2 || end[-1] || end[-2])
        return FALSE;
    CRenameBox *box = new CRenameBox;
    box->Change = box->Wrong = 0;
    for (LPCWSTR path = paths; path < end && *path; path += wcslen(path) + 1)
    {
        LPCWSTR name = PathFindFileNameW(path);
        std::wstring folder(path, name - path);
        if (!*name || (!box->Folder.empty() && lstrcmpiW(box->Folder.c_str(), folder.c_str())))
        {
            /* results of a search lie in many folders */
            delete box;
            return FALSE;
        }
        box->Folder = folder;
        box->Items.push_back(CRenameItem(name, PathIsDirectoryW(path) != FALSE));
    }
    DWORD id;
    HANDLE hThread = box->Items.empty() ? NULL : CreateThread(NULL, 0, RenameThread, box, 0, &id);
    if (!hThread)
    {
        delete box;
        return FALSE;
    }
    CloseHandle(hThread);
    return TRUE;
}
