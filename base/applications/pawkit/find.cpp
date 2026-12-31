/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The search box: files, programs, settings and sums in one place
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include <reactos/pawtags.h>
#include "canvas.h"
#include "drives.h"
#include "sums.h"
#include "find.h"
#include "pack.h"

#define MARGIN      14
#define CX_PANEL    640
#define CY_FIELD    46
#define CY_ROW      46
#define CY_FOOT     30
#define PAD         12
#define ROWS        8
#define TIP_COUNT   4
#define MAX_PROGRAMS 5
#define MAX_SETTINGS 3
#define MAX_PACKS   3
#define MAX_TAGGED  200
#define MAX_ROWS    (MAX_FOUND + MAX_TAGGED + MAX_PROGRAMS + MAX_SETTINGS + MAX_PACKS + 1)
#define ID_EDIT     1

enum KIND { KIND_SUM, KIND_PACK, KIND_PROGRAM, KIND_SETTING, KIND_FILE };

static const struct
{
    LPCWSTR File, Params;
} s_Settings[] =
{
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL desk.cpl,,3" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL desk.cpl,,0" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL desk.cpl,,2" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL desk.cpl,,1" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL mmsys.cpl" },
    { L"sndvol32.exe", NULL },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL main.cpl,@0" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL main.cpl,@1" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL intl.cpl" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL timedate.cpl" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL ncpa.cpl" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL appwiz.cpl" },
    { L"devmgmt.exe", NULL },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL hdwwiz.cpl" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL sysdm.cpl" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL powercfg.cpl" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL usrmgr.cpl" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL access.cpl" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL joy.cpl" },
    { L"taskmgr.exe", NULL },
    { L"servman.exe", NULL },
    { L"explorer.exe", L"::{2227A280-3AEA-1069-A2DE-08002B30309D}" },
    { L"pawupdate.exe", NULL },
    { L"overpaw.exe", L"/graphics" },
};

struct CRow
{
    KIND Kind;
    INT Index;                      /* of the setting */
    WCHAR Title[MAX_PATH], Under[MAX_PATH * 2], Path[MAX_PATH * 2], Side[64];
    CPic Icon;
};

struct CProgram
{
    CProgram *Next;
    WCHAR Name[128], Path[MAX_PATH];
};

static HWND s_hwnd, s_hwndEdit;
static WNDPROC s_EditProc;
static HBRUSH s_FieldBrush;
static CCanvas s_Canvas;
static CRow *s_Rows[MAX_ROWS];
static INT s_cRows, s_Hot, s_Top;
static DWORD s_Total;
static CProgram *s_Programs;
static BOOL s_Menu;
static POINT s_LastMouse;

static void FormatNumber(DWORD number, LPWSTR text)
{
    WCHAR digits[16];
    wsprintfW(digits, L"%u", number);
    INT n = lstrlenW(digits), at = 0;
    for (INT i = 0; i < n; i++)
    {
        if (i && (n - i) % 3 == 0)
            text[at++] = L',';
        text[at++] = digits[i];
    }
    text[at] = 0;
}

/* Cuts "one|two" apart */
static LPWSTR LoadPair(UINT id, LPWSTR buffer, INT size)
{
    buffer[0] = 0;
    LoadStringW(g_hInstance, id, buffer, size);
    LPWSTR line = StrChrW(buffer, L'|');
    if (!line)
        return buffer + lstrlenW(buffer);
    *line = 0;
    return line + 1;
}

/***** programs *****/

static void ReadPrograms(LPCWSTR folder, INT depth)
{
    WCHAR path[MAX_PATH];
    WIN32_FIND_DATAW fd;
    if (depth > 6 || !PathCombineW(path, folder, L"*"))
        return;
    HANDLE hFind = FindFirstFileW(path, &fd);
    if (hFind == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (fd.cFileName[0] == L'.' || (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) || !PathCombineW(path, folder, fd.cFileName))
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            ReadPrograms(path, depth + 1);
            continue;
        }
        CProgram *program = new CProgram;
        lstrcpynW(program->Name, fd.cFileName, _countof(program->Name));
        PathRemoveExtensionW(program->Name);
        lstrcpynW(program->Path, path, _countof(program->Path));
        CProgram *p = s_Programs;
        while (p && lstrcmpiW(p->Name, program->Name))
            p = p->Next;
        if (p)
        {
            delete program;
            continue;
        }
        program->Next = s_Programs;
        s_Programs = program;
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
}

static void ReadAllPrograms()
{
    static const INT folders[] = { CSIDL_PROGRAMS, CSIDL_COMMON_PROGRAMS };
    while (s_Programs)
    {
        CProgram *p = s_Programs;
        s_Programs = p->Next;
        delete p;
    }
    for (UINT i = 0; i < _countof(folders); i++)
    {
        WCHAR path[MAX_PATH];
        if (SHGetSpecialFolderPathW(NULL, path, folders[i], FALSE))
            ReadPrograms(path, 0);
    }
}

/***** searching *****/

/* Every word has to be in there. 0 when one isn't */
static INT FitAll(const CQuery &q, LPCWSTR text)
{
    INT sum = 0, length = lstrlenW(text);
    for (INT w = 0; w < q.Count; w++)
    {
        INT fit = FitWord(text, length, q.Text + q.Start[w], q.Length[w], q.Pattern[w]);
        if (fit < 50)       /* only where a word starts */
            return 0;
        sum += fit;
    }
    return q.Count ? sum * 100 / q.Count + 1000 - min(length, 500) : 0;
}

static CRow *AddRow(KIND kind)
{
    if (s_cRows == MAX_ROWS)
        return NULL;
    CRow *row = new CRow;
    row->Kind = kind;
    row->Index = 0;
    row->Title[0] = row->Under[0] = row->Path[0] = row->Side[0] = 0;
    return s_Rows[s_cRows++] = row;
}

static void FreeRows()
{
    while (s_cRows)
        delete s_Rows[--s_cRows];
}

static void FormatSum(double d, LPWSTR text)
{
    /* wsprintf has no fractions. 12 digits hide what 0.1 + 0.2 gets wrong */
    char digits[64];
    StringCchPrintfA(digits, _countof(digits), "%.12g", d);
    MultiByteToWideChar(CP_ACP, 0, digits, -1, text, 64);
}

/* A file or folder, as it is shown. FALSE when there is no more room */
static BOOL AddFile(LPCWSTR path)
{
    CRow *row = AddRow(KIND_FILE);
    if (!row)
        return FALSE;
    lstrcpynW(row->Path, path, _countof(row->Path));
    LPWSTR name = StrRChrW(row->Path, NULL, L'\\');
    if (!name)
    {
        lstrcatW(row->Path, L"\\");      /* a drive itself */
        lstrcpynW(row->Title, row->Path, _countof(row->Title));
        return TRUE;
    }
    lstrcpynW(row->Title, name + 1, _countof(row->Title));
    lstrcpynW(row->Under, row->Path, min((INT)(name - row->Path) + 1, (INT)_countof(row->Under)));
    if (lstrlenW(row->Under) == 2)
        lstrcatW(row->Under, L"\\");
    return TRUE;
}

/* The name of a color tag, all of it: the files that carry it (dll/win32/shell32/PawTags.cpp) */
static void AddTagged(LPCWSTR text)
{
    WCHAR wanted[MAX_QUERY], name[PAWTAG_MAX_NAME], path[MAX_PATH + 1];
    DWORD mask = 0, cch = _countof(path), tags, cb = sizeof(tags), type;
    LSTATUS error;
    HKEY hKey;
    lstrcpynW(wanted, text, _countof(wanted));
    StrTrimW(wanted, L" ");
    for (UINT i = 0; i < PAWTAG_COUNT; i++)
    {
        PawTag_Name(i, name);
        if (!lstrcmpiW(name, wanted))
            mask |= 1 << i;
    }
    if (!mask || RegOpenKeyExW(HKEY_CURRENT_USER, PAWTAG_KEY, 0, KEY_READ, &hKey))
        return;
    for (DWORD i = 0, n = 0; n < MAX_TAGGED && ((error = RegEnumValueW(hKey, i, path, &cch, NULL, &type, (LPBYTE)&tags, &cb)) == ERROR_SUCCESS || error == ERROR_MORE_DATA); i++)
    {
        if (!error && type == REG_DWORD && (tags & mask) && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES && AddFile(path))
            n++;
        cch = _countof(path);
        cb = sizeof(tags);
    }
    RegCloseKey(hKey);
}

static void Search()
{
    WCHAR text[MAX_QUERY];
    GetWindowTextW(s_hwndEdit, text, _countof(text));
    FreeRows();
    s_Top = s_Hot = 0;
    s_Total = 0;
    CQuery query(text);
    if (!query.Count)
    {
        InvalidateRect(s_hwnd, NULL, FALSE);
        return;
    }

    double sum;
    if (CSum<WCHAR>().Work(text, sum))
    {
        CRow *row = AddRow(KIND_SUM);
        FormatSum(sum, row->Path);
        StringCchPrintfW(row->Title, _countof(row->Title), L"= %s", row->Path);
        LoadStringW(g_hInstance, IDS_FIND_SUM, row->Under, _countof(row->Under));
    }

    WCHAR pack[MAX_PACKNAME], line[128];
    DWORD opens;
    for (INT i = 0, n = 0; n < MAX_PACKS && Pack_Get(i, pack, &opens); i++)
    {
        if (!FitAll(query, pack))
            continue;
        CRow *row = AddRow(KIND_PACK);
        n++;
        lstrcpynW(row->Title, pack, _countof(row->Title));
        LoadStringW(g_hInstance, IDS_FIND_PACK, line, _countof(line));
        StringCchPrintfW(row->Under, _countof(row->Under), line, opens);
    }

    INT tagged = s_cRows;
    AddTagged(text);
    tagged = s_cRows - tagged;

    CProgram *best[MAX_PROGRAMS];
    INT scores[MAX_PROGRAMS], count = 0;
    for (CProgram *p = s_Programs; p; p = p->Next)
    {
        INT score = FitAll(query, p->Name), i;
        if (!score || (count == MAX_PROGRAMS && score <= scores[count - 1]))
            continue;
        for (i = count < MAX_PROGRAMS ? count++ : MAX_PROGRAMS - 1; i > 0 && scores[i - 1] < score; i--)
        {
            best[i] = best[i - 1];
            scores[i] = scores[i - 1];
        }
        best[i] = p;
        scores[i] = score;
    }
    for (INT i = 0; i < count; i++)
    {
        CRow *row = AddRow(KIND_PROGRAM);
        lstrcpynW(row->Title, best[i]->Name, _countof(row->Title));
        lstrcpynW(row->Path, best[i]->Path, _countof(row->Path));
        LoadStringW(g_hInstance, IDS_FIND_PROGRAM, row->Under, _countof(row->Under));
    }

    for (INT i = 0, n = 0; i < (INT)_countof(s_Settings) && n < MAX_SETTINGS; i++)
    {
        WCHAR name[256], both[512];
        LPCWSTR words = LoadPair(IDS_SETTING + i, name, _countof(name));
        StringCchPrintfW(both, _countof(both), L"%s %s", name, words);
        if (!FitAll(query, both))
            continue;
        /* a program of the same name is there already */
        BOOL twice = FALSE;
        for (INT j = 0; j < s_cRows; j++)
            twice |= !lstrcmpiW(s_Rows[j]->Title, name);
        if (twice)
            continue;
        CRow *row = AddRow(KIND_SETTING);
        row->Index = i;
        n++;
        lstrcpynW(row->Title, name, _countof(row->Title));
        LoadStringW(g_hInstance, IDS_FIND_SETTING, row->Under, _countof(row->Under));
    }

    CFound *found = new CFound[MAX_FOUND];
    INT cFound = Drives_Search(text, found, MAX_FOUND, &s_Total);
    for (INT i = 0; i < cFound; i++)
    {
        /* a drive that can't be watched may have lost some since. Only the first ones, to stay quick */
        if (i < 2 * ROWS && GetFileAttributesW(found[i].Path) == INVALID_FILE_ATTRIBUTES)
        {
            s_Total--;
            continue;
        }
        /* the shortcuts of the programs above */
        BOOL twice = FALSE;
        for (INT j = 0; j < count; j++)
            twice |= !lstrcmpiW(best[j]->Path, found[i].Path);
        for (INT j = 0; j < s_cRows && !twice && tagged; j++)
            twice = s_Rows[j]->Kind == KIND_FILE && !lstrcmpiW(s_Rows[j]->Path, found[i].Path);
        if (twice)
        {
            s_Total--;
            continue;
        }
        if (!AddFile(found[i].Path))
            break;
    }
    delete[] found;
    for (INT i = 0; i < s_cRows; i++)
        s_Total += s_Rows[i]->Kind != KIND_FILE;
    s_Total += tagged;
    InvalidateRect(s_hwnd, NULL, FALSE);
}

/***** drawing *****/

static RECT RowRect(INT i)
{
    INT x = s_Canvas.S(MARGIN + PAD), y = s_Canvas.S(MARGIN + PAD + CY_FIELD + 8 + (i - s_Top) * CY_ROW);
    RECT rc = { x, y, s_Canvas.cx - x, y + s_Canvas.S(CY_ROW - 2) };
    return rc;
}

static RECT FieldRect()
{
    INT m = s_Canvas.S(MARGIN + PAD);
    RECT rc = { m, m, s_Canvas.cx - m, m + s_Canvas.S(CY_FIELD) };
    return rc;
}

static void RowIcon(CRow *row)
{
    SHFILEINFOW sfi = { 0 };
    INT size = s_Canvas.S(32);
    HICON hIcon = NULL;
    if (row->Icon.cx == size)
        return;
    if (row->Kind == KIND_PACK)
        hIcon = (HICON)LoadImageW(g_hInstance, MAKEINTRESOURCEW(IDI_PAWKIT), IMAGE_ICON, size, size, 0);
    else if (row->Kind == KIND_SETTING)
    {
        LPCWSTR params = s_Settings[row->Index].Params, file = s_Settings[row->Index].File;
        WCHAR cpl[64];
        INT index = 0;
        LPCWSTR p = params ? StrStrIW(params, L"Control_RunDLL ") : NULL;
        if (p)
        {
            lstrcpynW(cpl, p + 15, _countof(cpl));
            LPWSTR end = StrChrW(cpl, L',');
            if (end)
            {
                if (end[1] == L'@')
                    index = end[2] - L'0';
                *end = 0;
            }
            file = cpl;
        }
        else if (params)
        {
            file = L"shell32.dll";
            index = 22;         /* control panel */
        }
        ExtractIconExW(file, index, &hIcon, NULL, 1);
        if (!hIcon)
            ExtractIconExW(L"shell32.dll", 21, &hIcon, NULL, 1);
    }
    else if (row->Kind != KIND_SUM)
    {
        /* from the list of icons, because there they come without the shortcut arrow */
        HIMAGELIST himl = (HIMAGELIST)SHGetFileInfoW(row->Path, 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_LARGEICON);
        if (himl)
            hIcon = ImageList_GetIcon(himl, sfi.iIcon, ILD_NORMAL);
    }
    if (hIcon)
    {
        row->Icon.FromIcon(hIcon, size);
        DestroyIcon(hIcon);
    }

    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (row->Kind == KIND_FILE && GetFileAttributesExW(row->Path, GetFileExInfoStandard, &fad))
    {
        FILETIME ft;
        SYSTEMTIME st;
        WCHAR date[32] = L"", length[32] = L"";
        if ((fad.ftLastWriteTime.dwLowDateTime || fad.ftLastWriteTime.dwHighDateTime) &&
            FileTimeToLocalFileTime(&fad.ftLastWriteTime, &ft) && FileTimeToSystemTime(&ft, &st))
        {
            GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &st, NULL, date, _countof(date));
        }
        if (!(fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            StrFormatByteSizeW(((LONGLONG)fad.nFileSizeHigh << 32) | fad.nFileSizeLow, length, _countof(length));
        StringCchPrintfW(row->Side, _countof(row->Side), length[0] && date[0] ? L"%s, %s" : L"%s%s", length, date);
    }
}

static void Draw()
{
    CCanvas &c = s_Canvas;
    WCHAR text[256], number[32];
    c.Clear();

    RECT rc = FieldRect();
    c.Plate(rc, c.S(10), c.Field(), c.Field(), 256, c.Accent, 230);
    float u = c.Dpi / 96.0f, x = rc.left + 23 * u, y = (rc.top + rc.bottom) / 2.0f - u;
    c.Ring(x, y, 6 * u, 2 * u, c.Words);
    c.Line(x + 4.6f * u, y + 4.6f * u, x + 9.4f * u, y + 9.4f * u, 2.3f * u, c.Words);

    BOOL empty = !GetWindowTextLengthW(s_hwndEdit);
    if (empty)
    {
        for (INT i = 0; i < TIP_COUNT; i++)
        {
            LPCWSTR tip = LoadPair(IDS_FIND_TIP1 + i, text, _countof(text));
            RECT row = RowRect(i);
            RECT pill = { row.left + c.S(6), row.top + c.S(8), row.left + c.S(26) + c.Width(c.Bold, text), row.bottom - c.S(8) };
            c.Plate(pill, c.S(8), c.Words, c.Words, 22, c.Sub, 90);
            c.Text(c.Bold, c.Accent, text, pill, DT_CENTER);
            row.left += c.S(190);
            c.Text(c.Font, c.Sub, tip, row);
        }
    }
    else if (!s_cRows)
    {
        RECT row = RowRect(0);
        LoadStringW(g_hInstance, IDS_FIND_NOTHING, text, _countof(text));
        c.Text(c.Font, c.Sub, text, row, DT_CENTER);
    }
    for (INT i = s_Top; i < s_cRows && i < s_Top + ROWS; i++)
    {
        CRow *row = s_Rows[i];
        RECT rcRow = RowRect(i);
        if (i == s_Hot)
            c.Plate(rcRow, c.S(9), c.Accent, c.Accent, 56, c.Accent, 200);
        RowIcon(row);
        if (row->Kind == KIND_SUM)
        {
            RECT sign = { rcRow.left + c.S(8), rcRow.top, rcRow.left + c.S(40), rcRow.bottom };
            c.Text(c.Big, c.Accent, L"+", sign, DT_CENTER);
        }
        c.Picture(row->Icon, rcRow.left + c.S(8), rcRow.top + (rcRow.bottom - rcRow.top - c.S(32)) / 2);
        INT side = row->Side[0] ? c.Width(c.Small, row->Side) + c.S(14) : 0;
        RECT rcSide = { rcRow.right - side - c.S(10), rcRow.top, rcRow.right - c.S(10), rcRow.bottom };
        if (side)
            c.Text(c.Small, c.Sub, row->Side, rcSide, DT_RIGHT);
        RECT rcTitle = { rcRow.left + c.S(50), rcRow.top + c.S(4), rcRow.right - side - c.S(12), rcRow.top + c.S(24) };
        c.Text(c.Bold, c.Words, row->Title, rcTitle);
        RECT rcUnder = { rcTitle.left, rcRow.top + c.S(23), rcTitle.right, rcRow.top + c.S(41) };
        c.Text(c.Small, c.Sub, row->Under, rcUnder, row->Kind == KIND_FILE ? DT_PATH_ELLIPSIS : 0);
    }

    /* where in the list this is */
    if (s_cRows > ROWS)
    {
        INT top = RowRect(s_Top).top, height = c.S(ROWS * CY_ROW), size = max(c.S(24), height * ROWS / s_cRows);
        INT at = top + (height - size) * s_Top / (s_cRows - ROWS);
        RECT bar = { c.cx - c.S(MARGIN + 9), at, c.cx - c.S(MARGIN + 4), at + size };
        c.Plate(bar, c.S(2), c.Sub, c.Sub, 150, 0, 0);
    }

    RECT foot = { c.S(MARGIN + PAD + 8), c.cy - c.S(MARGIN + CY_FOOT), c.cx - c.S(MARGIN + PAD + 8), c.cy - c.S(MARGIN + 4) };
    BOOL reading;
    WCHAR pattern[128];
    DWORD count = Drives_Count(&reading);
    FormatNumber(empty || reading ? count : s_Total, number);
    LoadStringW(g_hInstance, reading ? IDS_FIND_READING : empty ? IDS_FIND_FILES : IDS_FIND_RESULTS, pattern, _countof(pattern));
    StringCchPrintfW(text, _countof(text), pattern, number);
    c.Text(c.Small, c.Sub, text, foot);
    LoadStringW(g_hInstance, IDS_FIND_KEYS, text, _countof(text));
    c.Text(c.Small, c.Sub, text, foot, DT_RIGHT);
}

/***** doing *****/

void Find_Hide()
{
    KillTimer(s_hwnd, 1);
    ShowWindow(s_hwnd, SW_HIDE);
    FreeRows();
    s_Canvas.Free();
}

void CopyText(HWND hwnd, LPCWSTR text)
{
    SIZE_T size = (lstrlenW(text) + 1) * sizeof(WCHAR);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!hMem)
        return;
    LPVOID p = GlobalLock(hMem);
    CopyMemory(p, text, size);
    GlobalUnlock(hMem);
    if (OpenClipboard(hwnd))
    {
        EmptyClipboard();
        if (SetClipboardData(CF_UNICODETEXT, hMem))
            hMem = NULL;
        CloseClipboard();
    }
    if (hMem)
        GlobalFree(hMem);
}

static void ShowInFolder(LPCWSTR path)
{
    WCHAR params[MAX_PATH * 2 + 16];
    StringCchPrintfW(params, _countof(params), L"/select,\"%s\"", path);
    ShellExecuteW(NULL, NULL, L"explorer.exe", params, NULL, SW_SHOWNORMAL);
}

static void Open(INT index, BOOL folder)
{
    if (index < 0 || index >= s_cRows)
        return;
    CRow *row = s_Rows[index];
    WCHAR path[MAX_PATH * 2];
    lstrcpynW(path, row->Path, _countof(path));
    KIND kind = row->Kind;
    INT setting = row->Index;
    if (kind == KIND_PACK)
    {
        WCHAR name[MAX_PACKNAME];
        lstrcpynW(name, row->Title, _countof(name));
        Find_Hide();
        Pack_Open(name);
        return;
    }
    if (kind == KIND_SUM)
        CopyText(s_hwnd, path);
    Find_Hide();
    if (kind == KIND_SETTING)
        ShellExecuteW(NULL, NULL, s_Settings[setting].File, s_Settings[setting].Params, NULL, SW_SHOWNORMAL);
    else if (kind != KIND_SUM && folder)
        ShowInFolder(path);
    else if (kind != KIND_SUM)
    {
        WCHAR dir[MAX_PATH * 2];
        lstrcpynW(dir, path, _countof(dir));
        PathRemoveFileSpecW(dir);
        ShellExecuteW(NULL, NULL, path, NULL, dir, SW_SHOWNORMAL);
    }
}

static void Menu(INT index, POINT pt)
{
    if (index < 0 || index >= s_cRows || s_Rows[index]->Kind == KIND_SUM)
        return;
    HMENU hMenu = CreatePopupMenu();
    WCHAR text[64], path[MAX_PATH * 2];
    KIND kind = s_Rows[index]->Kind;
    for (UINT id = IDS_MENU_OPEN; id <= (UINT)(kind == KIND_SETTING || kind == KIND_PACK ? IDS_MENU_OPEN : IDS_MENU_COPY); id++)
    {
        LoadStringW(g_hInstance, id, text, _countof(text));
        AppendMenuW(hMenu, MF_STRING, id, text);
    }
    SetMenuDefaultItem(hMenu, IDS_MENU_OPEN, FALSE);
    lstrcpynW(path, s_Rows[index]->Path, _countof(path));
    s_Menu = TRUE;
    UINT id = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, s_hwnd, NULL);
    s_Menu = FALSE;
    DestroyMenu(hMenu);
    if (id == IDS_MENU_COPY)
    {
        CopyText(s_hwnd, path);
        Find_Hide();
    }
    else if (id)
    {
        Open(index, id == IDS_MENU_FOLDER);
    }
}

static void MoveTo(INT index)
{
    s_Hot = max(0, min(index, s_cRows - 1));
    if (s_Hot < s_Top)
        s_Top = s_Hot;
    if (s_Hot >= s_Top + ROWS)
        s_Top = s_Hot - ROWS + 1;
    InvalidateRect(s_hwnd, NULL, FALSE);
}

static INT RowAt(LPARAM lParam)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    for (INT i = s_Top; i < s_cRows && i < s_Top + ROWS; i++)
    {
        RECT rc = RowRect(i);
        if (PtInRect(&rc, pt))
            return i;
    }
    return -1;
}

static LRESULT CALLBACK EditProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
        case WM_KEYDOWN:
            switch (wParam)
            {
                case VK_ESCAPE:
                    Find_Hide();
                    return 0;
                case VK_RETURN:
                    Open(s_Hot, GetKeyState(VK_CONTROL) < 0);
                    return 0;
                case VK_UP:
                    MoveTo(s_Hot - 1);
                    return 0;
                case VK_DOWN:
                    MoveTo(s_Hot + 1);
                    return 0;
                case VK_PRIOR:
                    MoveTo(s_Hot - ROWS);
                    return 0;
                case VK_NEXT:
                    MoveTo(s_Hot + ROWS);
                    return 0;
                case VK_APPS:
                {
                    RECT rc = RowRect(s_Hot);
                    POINT pt = { rc.left + s_Canvas.S(40), rc.bottom };
                    ClientToScreen(s_hwnd, &pt);
                    Menu(s_Hot, pt);
                    return 0;
                }
                case 'A':
                    if (GetKeyState(VK_CONTROL) < 0)
                    {
                        SendMessageW(hwnd, EM_SETSEL, 0, -1);
                        return 0;
                    }
                    break;
            }
            break;

        case WM_CHAR:
            /* these would only beep */
            if (wParam == VK_RETURN || wParam == VK_ESCAPE || wParam == L'\n' || wParam == 1)
                return 0;
            break;

        case WM_MOUSEWHEEL:
            return SendMessageW(s_hwnd, message, wParam, lParam);
    }
    return CallWindowProcW(s_EditProc, hwnd, message, wParam, lParam);
}

static LRESULT CALLBACK FindProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (s_Canvas.hdc)
            {
                Draw();
                s_Canvas.Show(hdc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)wParam, s_Canvas.Words);
            SetBkColor((HDC)wParam, s_Canvas.Field());
            return (LRESULT)s_FieldBrush;

        case WM_COMMAND:
            if (LOWORD(wParam) == ID_EDIT && HIWORD(wParam) == EN_CHANGE && IsWindowVisible(hwnd))
                Search();
            return 0;

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && !s_Menu && IsWindowVisible(hwnd))
                Find_Hide();
            else if (LOWORD(wParam) != WA_INACTIVE)
                SetFocus(s_hwndEdit);
            return 0;

        case WM_SETFOCUS:
            SetFocus(s_hwndEdit);
            return 0;

        case WM_TIMER:
        {
            /* the count grows while the drives are being read */
            BOOL reading;
            Drives_Count(&reading);
            InvalidateRect(hwnd, NULL, FALSE);
            if (!reading)
                KillTimer(hwnd, 1);
            return 0;
        }

        case WM_MOUSEMOVE:
        {
            /* a window that opens under the mouse isn't the same as moving it */
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            if (pt.x == s_LastMouse.x && pt.y == s_LastMouse.y)
                return 0;
            BOOL first = s_LastMouse.x < 0;
            s_LastMouse = pt;
            INT row = RowAt(lParam);
            if (!first && row >= 0 && row != s_Hot)
            {
                s_Hot = row;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_MOUSEWHEEL:
        {
            INT top = s_Top - GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA * 3;
            s_Top = max(0, min(top, s_cRows - ROWS));
            s_Hot = max(s_Top, min(s_Hot, s_Top + ROWS - 1));
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_LBUTTONUP:
            Open(RowAt(lParam), GetKeyState(VK_CONTROL) < 0);
            return 0;

        case WM_RBUTTONUP:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            INT row = RowAt(lParam);
            if (row >= 0)
                MoveTo(row);
            ClientToScreen(hwnd, &pt);
            Menu(row, pt);
            return 0;
        }

        case WM_CLOSE:
            Find_Hide();
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void Find_Init()
{
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = FindProc;
    wc.hInstance = g_hInstance;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"PawKitFind";
    RegisterClassExW(&wc);
    WCHAR title[64];
    LoadStringW(g_hInstance, IDS_FIND_TITLE, title, _countof(title));
    s_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, title, WS_POPUP | WS_CLIPCHILDREN,
                             0, 0, 10, 10, NULL, NULL, g_hInstance, NULL);
    s_hwndEdit = CreateWindowExW(0, L"EDIT", NULL, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, s_hwnd,
                                 (HMENU)ID_EDIT, g_hInstance, NULL);
    s_EditProc = (WNDPROC)SetWindowLongPtrW(s_hwndEdit, GWLP_WNDPROC, (LONG_PTR)EditProc);
    SendMessageW(s_hwndEdit, EM_LIMITTEXT, MAX_QUERY - 2, 0);
}

void Find_Toggle()
{
    if (IsWindowVisible(s_hwnd))
    {
        Find_Hide();
        return;
    }

    /* on the screen where the mouse is */
    POINT pt;
    MONITORINFO mi = { sizeof(mi) };
    GetCursorPos(&pt);
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    CCanvas &c = s_Canvas;
    c.ReadColors();
    INT cx = c.S(CX_PANEL + 2 * MARGIN), cy = c.S(2 * MARGIN + PAD + CY_FIELD + 8 + ROWS * CY_ROW + CY_FOOT + 4);
    INT x = (mi.rcWork.left + mi.rcWork.right - cx) / 2;
    INT y = mi.rcWork.top + max(0, (mi.rcWork.bottom - mi.rcWork.top - cy) / 3);
    if (!c.Glass(x, y, cx, cy, c.S(MARGIN)))
        return;

    DeleteObject(s_FieldBrush);
    s_FieldBrush = CreateSolidBrush(c.Field());
    RECT rc = FieldRect();
    TEXTMETRICW tm;
    HGDIOBJ old = SelectObject(c.hdc, c.Big);
    GetTextMetricsW(c.hdc, &tm);
    SelectObject(c.hdc, old);
    SendMessageW(s_hwndEdit, WM_SETFONT, (WPARAM)c.Big, FALSE);
    SendMessageW(s_hwndEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    SetWindowTextW(s_hwndEdit, L"");
    FreeRows();
    s_Top = s_Hot = 0;
    s_LastMouse.x = s_LastMouse.y = -1;
    MoveWindow(s_hwndEdit, rc.left + c.S(46), rc.top + (rc.bottom - rc.top - tm.tmHeight) / 2,
               rc.right - rc.left - c.S(58), tm.tmHeight, FALSE);
    ReadAllPrograms();
    Drives_Refresh();
    SetWindowPos(s_hwnd, HWND_TOPMOST, x, y, cx, cy, SWP_SHOWWINDOW);
    SetForegroundWindow(s_hwnd);
    SetFocus(s_hwndEdit);
    SetTimer(s_hwnd, 1, 500, NULL);
}

void Find_DriveRead()
{
    if (IsWindowVisible(s_hwnd) && GetWindowTextLengthW(s_hwndEdit) && !s_Top && !s_Hot)
        Search();
}
