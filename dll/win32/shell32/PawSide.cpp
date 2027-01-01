/*
 * PROJECT:     PawOS shell32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The side bar of a folder window (tasks, other places, details), and tiles in groups
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include <reactos/pawtiles.h>
#include "PawSide.h"

#define SIDE_KEY    L"Software\\Rune Paw\\PawOS\\Side bar"
#define CX_SIDE     206
#define MARGIN      14
#define CY_LINK     28
#define CY_HEAD     30
#define ICON_LINK   20
#define CY_FIND     30
#define ID_FIND     100

/***** things both need *****/

HICON PawIcon_Of(IShellFolder *folder, PCUITEMID_CHILD pidl, INT size)
{
    CComPtr<IExtractIconW> extract;
    WCHAR file[MAX_PATH];
    INT index = 0;
    UINT flags = 0;
    HICON icon = NULL, other = NULL;

    if (!folder || !pidl ||
        FAILED(folder->GetUIObjectOf(NULL, 1, &pidl, IID_NULL_PPV_ARG(IExtractIconW, &extract))) ||
        extract->GetIconLocation(GIL_FORSHELL, file, _countof(file), &index, &flags) != S_OK)
    {
        return NULL;
    }
    if (!(flags & GIL_NOTFILENAME) && PrivateExtractIconsW(file, index, size, size, &icon, NULL, 1, 0) == 1 && icon)
        return icon;
    if (extract->Extract(file, index, &icon, &other, MAKELONG(size, 16)) != S_OK)
        icon = NULL;
    if (other)
        DestroyIcon(other);
    return icon;
}

static HICON OwnIcon(UINT id, INT size)
{
    return (HICON)LoadImageW(shell32_hInstance, MAKEINTRESOURCEW(id), IMAGE_ICON, size, size, 0);
}

static BOOL ColumnText(IShellFolder2 *folder, PCUITEMID_CHILD pidl, UINT column, LPWSTR text, UINT count)
{
    SHELLDETAILS details;
    text[0] = 0;
    ZeroMemory(&details, sizeof(details));
    if (FAILED(folder->GetDetailsOf(pidl, column, &details)))
        return FALSE;
    return SUCCEEDED(StrRetToBufW(&details.str, pidl, text, count)) && text[0];
}

static BOOL NameOf(IShellFolder *folder, PCUITEMID_CHILD pidl, LPWSTR text, UINT count)
{
    STRRET ret;
    text[0] = 0;
    return SUCCEEDED(folder->GetDisplayNameOf(pidl, SHGDN_INFOLDER, &ret)) &&
           SUCCEEDED(StrRetToBufW(&ret, pidl, text, count));
}

static const struct
{
    LPCWSTR File, Params;
} s_Programs[] =
{
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL sysdm.cpl" },
    { L"rundll32.exe", L"shell32.dll,Control_RunDLL appwiz.cpl" },
    { L"pawupdate.exe", NULL },
    { L"taskmgr.exe", NULL },
    { L"pawforum.exe", NULL },
};
enum { RUN_SYSTEM, RUN_PROGRAMS, RUN_UPDATE, RUN_TASKS, RUN_FORUM };

void PawSide_Run(HWND hwnd, INT program)
{
    if (program >= 0 && program < (INT)_countof(s_Programs))
        ShellExecuteW(hwnd, NULL, s_Programs[program].File, s_Programs[program].Params, NULL, SW_SHOWNORMAL);
}

static BOOL IsThere(INT program)
{
    WCHAR path[MAX_PATH];
    return SearchPathW(NULL, s_Programs[program].File, NULL, _countof(path), path, NULL) != 0;
}

/***** the side bar *****/

/* The parts. Which ones are closed is kept as bits, so don't change the numbers */
enum { PART_TASKS, PART_PLACES, PART_DETAILS, PART_ALSO, PART_HELP };

CPawSide::CPawSide() :
    m_hView(NULL), m_pidlFolder(NULL), m_Kind(PAWKIND_OTHER), m_hFind(NULL), m_Rows(NULL), m_End(&m_Rows), m_Hot(NULL), m_Down(NULL),
    m_Part(0), m_Closed(0), m_Total(0), m_Scroll(0)
{
    ZeroMemory(&m_Ui, sizeof(m_Ui));
}

CPawSide::~CPawSide()
{
    if (m_hWnd)
        DestroyWindow();
    Clear();
    ILFree(m_pidlFolder);
    PawUi_Free(&m_Ui);
}

BOOL CPawSide::Wanted()
{
    SHELLSTATE state;
    ZeroMemory(&state, sizeof(state));
    SHGetSetSettings(&state, SSF_WEBVIEW, FALSE);
    return state.fWebView && !SHRestricted(REST_CLASSICSHELL);
}

void CPawSide::Start(HWND hwndView, IShellFolder *folder, LPCITEMIDLIST pidlFolder, PAWKIND kind)
{
    DWORD size = sizeof(m_Closed);
    RECT rc = { 0, 0, 0, 0 };
    m_hView = hwndView;
    m_Folder = folder;
    m_pidlFolder = ILClone(pidlFolder);
    m_Kind = kind;
    if (SHGetValueW(HKEY_CURRENT_USER, SIDE_KEY, L"Closed", NULL, &m_Closed, &size) != ERROR_SUCCESS)
        m_Closed = 0;
    Create(hwndView, rc, NULL, WS_CHILD | WS_CLIPSIBLINGS);
    if (!m_hWnd)
        return;
    PawUi_Load(&m_Ui, m_hWnd);
    if (kind == PAWKIND_CONTROLS)
    {
        WCHAR hint[60];
        m_hFind = CreateWindowExW(0, WC_EDITW, NULL, WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                  0, 0, 0, 0, m_hWnd, (HMENU)(INT_PTR)ID_FIND, shell32_hInstance, NULL);
        LoadStringW(shell32_hInstance, IDS_PAWSIDE_FIND, hint, _countof(hint));
        SendMessageW(m_hFind, EM_SETCUEBANNER, TRUE, (LPARAM)hint);
        SendMessageW(m_hFind, EM_LIMITTEXT, 60, 0);
        SendMessageW(m_hFind, WM_SETFONT, (WPARAM)m_Ui.Font, FALSE);
    }
}

void CPawSide::FindText(LPWSTR text, INT count) const
{
    text[0] = 0;
    if (m_hFind)
        ::GetWindowTextW(m_hFind, text, count);
}

/* The field sits on a smooth shape that Draw() paints */
void CPawSide::PlaceFind()
{
    RECT rc;
    TEXTMETRICW tm;
    if (!m_hFind)
        return;
    GetClientRect(&rc);
    HDC hdc = GetDC();
    HGDIOBJ old = SelectObject(hdc, m_Ui.Font);
    GetTextMetricsW(hdc, &tm);
    SelectObject(hdc, old);
    ReleaseDC(hdc);
    const INT margin = PawUi_Scale(&m_Ui, MARGIN), height = PawUi_Scale(&m_Ui, CY_FIND);
    ::MoveWindow(m_hFind, margin + PawUi_Scale(&m_Ui, 30), margin / 2 + (height - tm.tmHeight) / 2,
                 max(0, rc.right - 2 * margin - PawUi_Scale(&m_Ui, 38)), tm.tmHeight, TRUE);
}

LRESULT CPawSide::OnCommand(UINT, WPARAM wParam, LPARAM lParam, BOOL &)
{
    if ((HWND)lParam == m_hFind && HIWORD(wParam) == EN_CHANGE)
        ::PostMessageW(m_hView, SHV_PAWSIDE, PAWSIDE_FIND, 0);
    return 0;
}

LRESULT CPawSide::OnEditColor(UINT, WPARAM wParam, LPARAM, BOOL &)
{
    SetTextColor((HDC)wParam, m_Ui.Text);
    SetBkColor((HDC)wParam, m_Ui.Page);
    return (LRESULT)m_Ui.PageBrush;
}

LRESULT CPawSide::OnSize(UINT, WPARAM, LPARAM, BOOL &)
{
    PlaceFind();
    Arrange();
    return 0;
}

BOOL PawFind_Matches(IShellFolder *folder, PCUITEMID_CHILD pidl, LPCWSTR text)
{
    WCHAR all[1024], part[MAX_PATH], words[80];
    CComPtr<IShellFolder2> details;
    LPCWSTR file = L"";

    NameOf(folder, pidl, all, 256);
    folder->QueryInterface(IID_PPV_ARG(IShellFolder2, &details));
    if (details && ColumnText(details, pidl, 1, part, _countof(part)))
    {
        StringCchCatW(all, _countof(all), L" ");
        StringCchCatW(all, _countof(all), part);
    }
    STRRET ret;
    if (SUCCEEDED(folder->GetDisplayNameOf(pidl, SHGDN_FORPARSING, &ret)) &&
        SUCCEEDED(StrRetToBufW(&ret, pidl, part, _countof(part))))
    {
        file = part;
    }
    for (UINT i = 0; i < 16; i++)
    {
        WCHAR own[256];
        LPWSTR list;
        if (!LoadStringW(shell32_hInstance, IDS_PAWFIND_WORDS + i, own, _countof(own)) || !(list = StrChrW(own, L'=')))
            continue;
        *list++ = 0;
        if (StrStrIW(file, own))
        {
            StringCchCatW(all, _countof(all), L" ");
            StringCchCatW(all, _countof(all), list);
        }
    }

    StringCchCopyW(words, _countof(words), text);
    for (LPWSTR word = words; word;)
    {
        LPWSTR next = StrChrW(word, L' ');
        if (next)
            *next++ = 0;
        if (*word && !StrStrIW(all, word))
            return FALSE;
        word = next;
    }
    return TRUE;
}

INT CPawSide::WidthIn(INT width) const
{
    INT own = PawUi_Scale(&m_Ui, CX_SIDE);
    return m_hWnd && width >= own * 5 / 2 ? own : 0;
}

void CPawSide::Clear()
{
    while (m_Rows)
    {
        ROW *next = m_Rows->Next;
        if (m_Rows->Icon)
            DestroyIcon(m_Rows->Icon);
        ILFree(m_Rows->Go);
        delete m_Rows;
        m_Rows = next;
    }
    m_End = &m_Rows;
    m_Hot = m_Down = NULL;
}

CPawSide::ROW *CPawSide::Add(WHAT what, LPCWSTR text)
{
    ROW *row = new ROW;
    ZeroMemory(row, sizeof(*row));
    row->What = what;
    row->Part = m_Part;
    if (text)
        StringCchCopyW(row->Text, _countof(row->Text), text);
    *m_End = row;
    m_End = &row->Next;
    return row;
}

void CPawSide::Head(UINT part, UINT text)
{
    m_Part = part;
    ROW *row = Add(HEAD, NULL);
    LoadStringW(shell32_hInstance, text, row->Text, _countof(row->Text));
}

void CPawSide::Link(UINT text, UINT icon, UINT what, LPARAM data)
{
    ROW *row = Add(LINK, NULL);
    LoadStringW(shell32_hInstance, text, row->Text, _countof(row->Text));
    row->Icon = OwnIcon(icon, PawUi_Scale(&m_Ui, ICON_LINK));
    row->Do = what;
    row->Data = data;
}

void CPawSide::PlaceOf(LPITEMIDLIST pidl, UINT name)
{
    SHFILEINFOW info;
    CComPtr<IShellFolder> folder;
    PCUITEMID_CHILD child;

    if (!pidl)
        return;
    /* not the folder that is open, and none twice */
    BOOL known = ILIsEqual(pidl, m_pidlFolder);
    for (ROW *row = m_Rows; row && !known; row = row->Next)
        known = row->Go && ILIsEqual(row->Go, pidl);
    if (known || !SHGetFileInfoW((LPCWSTR)pidl, 0, &info, sizeof(info), SHGFI_PIDL | SHGFI_DISPLAYNAME))
    {
        ILFree(pidl);
        return;
    }
    ROW *row = Add(LINK, info.szDisplayName);
    if (name)
        LoadStringW(shell32_hInstance, name, row->Text, _countof(row->Text));
    if (SUCCEEDED(SHBindToParent(pidl, IID_PPV_ARG(IShellFolder, &folder), &child)))
        row->Icon = PawIcon_Of(folder, child, PawUi_Scale(&m_Ui, ICON_LINK));
    if (!row->Icon)
        row->Icon = OwnIcon(IDI_SHELL_FOLDER, PawUi_Scale(&m_Ui, ICON_LINK));
    row->Do = PAWSIDE_GO;
    row->Go = pidl;
}

void CPawSide::Place(int csidl, UINT name)
{
    LPITEMIDLIST pidl;
    if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, csidl, &pidl)))
        PlaceOf(pidl, name);
}

void CPawSide::Note(LPCWSTR text)
{
    if (text && text[0])
        Add(NOTE, text);
}

void CPawSide::NoteOf(UINT format, LPCWSTR text)
{
    WCHAR pattern[80], line[MAX_PATH];
    if (!text[0] || !LoadStringW(shell32_hInstance, format, pattern, _countof(pattern)))
        return;
    StringCchPrintfW(line, _countof(line), pattern, text);
    Add(NOTE, line);
}

void CPawSide::Details(UINT selected, PCUITEMID_CHILD pidl)
{
    WCHAR text[MAX_PATH], pattern[80];
    CComPtr<IShellFolder2> folder;

    Head(PART_DETAILS, IDS_PAWSIDE_DETAILS);
    if (selected > 1)
    {
        LoadStringW(shell32_hInstance, IDS_PAWSIDE_SELECTED, pattern, _countof(pattern));
        StringCchPrintfW(text, _countof(text), pattern, selected);
        Add(NAME, text);
        return;
    }
    if (!pidl)
    {
        SHFILEINFOW info;
        if (SHGetFileInfoW((LPCWSTR)m_pidlFolder, 0, &info, sizeof(info), SHGFI_PIDL | SHGFI_DISPLAYNAME | SHGFI_TYPENAME))
        {
            Add(NAME, info.szDisplayName);
            if (m_Kind != PAWKIND_COMPUTER && m_Kind != PAWKIND_CONTROLS)
                Note(info.szTypeName);
            else
            {
                LoadStringW(shell32_hInstance, IDS_PAWSIDE_SYSTEMFOLDER, text, _countof(text));
                Note(text);
            }
        }
        return;
    }

    NameOf(m_Folder, pidl, text, _countof(text));
    Add(NAME, text);
    m_Folder->QueryInterface(IID_PPV_ARG(IShellFolder2, &folder));
    if (!folder)
        return;
    if (m_Kind == PAWKIND_COMPUTER)
    {
        ULONGLONG free, total;
        if (ColumnText(folder, pidl, 1, text, _countof(text)))
            Note(text);
        if (PawDrive_Type(pidl) != DRIVE_CDROM && PawDrive_Space(pidl, &free, &total) && total)
        {
            ROW *row = Add(BAR, NULL);
            row->Permille = (INT)((total - free) * 1000 / total);
            StrFormatByteSizeW(free, text, _countof(text));
            NoteOf(IDS_PAWSIDE_FREE, text);
            StrFormatByteSizeW(total, text, _countof(text));
            NoteOf(IDS_PAWSIDE_TOTAL, text);
        }
    }
    else if (m_Kind == PAWKIND_CONTROLS)
    {
        if (ColumnText(folder, pidl, 1, text, _countof(text)))
            Note(text);
    }
    else if (m_Kind == PAWKIND_FILES)
    {
        if (ColumnText(folder, pidl, 2, text, _countof(text)))
            Note(text);
        if (ColumnText(folder, pidl, 3, text, _countof(text)))
            NoteOf(IDS_PAWSIDE_MODIFIED, text);
        if (ColumnText(folder, pidl, 1, text, _countof(text)))
            NoteOf(IDS_PAWSIDE_SIZE, text);
    }
    else if (m_Kind == PAWKIND_BIN)
    {
        if (ColumnText(folder, pidl, 1, text, _countof(text)))
            NoteOf(IDS_PAWSIDE_FROM, text);
        if (ColumnText(folder, pidl, 2, text, _countof(text)))
            NoteOf(IDS_PAWSIDE_DELETED, text);
    }
}

void CPawSide::Update(UINT selected, PCUITEMID_CHILD pidl, SFGAOF attributes)
{
    if (!m_hWnd)
        return;
    Clear();

    switch (m_Kind)
    {
        case PAWKIND_COMPUTER:
            Head(PART_TASKS, IDS_PAWSIDE_SYSTEMTASKS);
            Link(IDS_PAWSIDE_SYSTEMINFO, IDI_SHELL_MY_COMPUTER, PAWSIDE_RUN, RUN_SYSTEM);
            Link(IDS_PAWSIDE_PROGRAMS, IDI_SHELL_PROGRAMS_FOLDER, PAWSIDE_RUN, RUN_PROGRAMS);
            Link(IDS_PAWSIDE_SETTING, IDI_SHELL_CONTROL_PANEL, PAWSIDE_GO, CSIDL_CONTROLS);
            break;

        case PAWKIND_FILES:
            Head(PART_TASKS, IDS_PAWSIDE_FILETASKS);
            if (!selected)
            {
                Link(IDS_PAWSIDE_NEWFOLDER, IDI_SHELL_FOLDER, PAWSIDE_COMMAND, FCIDM_SHVIEW_NEWFOLDER);
                break;
            }
            {
                const UINT which = selected > 1 ? 2 : (attributes & SFGAO_FOLDER) && !(attributes & SFGAO_STREAM) ? 1 : 0;
                if (selected == 1 && (attributes & SFGAO_CANRENAME))
                    Link(IDS_PAWSIDE_RENAME + which, IDI_SHELL_FOLDER_RENAME, PAWSIDE_COMMAND, FCIDM_SHVIEW_RENAME);
                if (attributes & SFGAO_CANMOVE)
                    Link(IDS_PAWSIDE_MOVE + which, IDI_SHELL_FOLDER_MOVE1, PAWSIDE_COMMAND, FCIDM_SHVIEW_MOVETO);
                if (attributes & SFGAO_CANCOPY)
                    Link(IDS_PAWSIDE_COPY + which, IDI_SHELL_MULTIPLE_FILES, PAWSIDE_COMMAND, FCIDM_SHVIEW_COPYTO);
                if (attributes & SFGAO_CANDELETE)
                    Link(IDS_PAWSIDE_DELETE + which, IDI_SHELL_CONFIRM_DELETE, PAWSIDE_COMMAND, FCIDM_SHVIEW_DELETE);
            }
            break;

        case PAWKIND_BIN:
            Head(PART_TASKS, IDS_PAWSIDE_BINTASKS);
            Link(IDS_PAWSIDE_EMPTY, IDI_SHELL_EMPTY_RECYCLE_BIN, PAWSIDE_EMPTYBIN, 0);
            Link(!selected ? IDS_PAWSIDE_RESTOREALL : selected == 1 ? IDS_PAWSIDE_RESTORE : IDS_PAWSIDE_RESTORESOME,
                 IDI_SHELL_FULL_RECYCLE_BIN, PAWSIDE_RESTORE, 0);
            break;

        default:
            break;
    }

    if (m_Kind == PAWKIND_CONTROLS)
    {
        Head(PART_ALSO, IDS_PAWSIDE_SEEALSO);
        if (IsThere(RUN_UPDATE))
            Link(IDS_PAWSIDE_UPDATE, IDI_SHELL_UPDATE, PAWSIDE_RUN, RUN_UPDATE);
        Link(IDS_PAWSIDE_TASKMGR, IDI_SHELL_CHART, PAWSIDE_RUN, RUN_TASKS);
        Link(IDS_PAWSIDE_SYSTEMINFO, IDI_SHELL_MY_COMPUTER, PAWSIDE_RUN, RUN_SYSTEM);
        if (IsThere(RUN_FORUM))
        {
            Head(PART_HELP, IDS_PAWSIDE_HELP);
            Link(IDS_PAWSIDE_FORUM, IDI_SHELL_HELP, PAWSIDE_RUN, RUN_FORUM);
        }
    }

    Head(PART_PLACES, IDS_PAWSIDE_PLACES);
    if (m_Kind == PAWKIND_FILES || m_Kind == PAWKIND_OTHER)
    {
        LPITEMIDLIST parent = ILClone(m_pidlFolder);
        if (parent && ILRemoveLastID(parent))
            PlaceOf(parent);
        else
            ILFree(parent);
    }
    if (m_Kind == PAWKIND_BIN)
        Place(CSIDL_DESKTOP);
    if (m_Kind == PAWKIND_COMPUTER)
        Place(CSIDL_NETWORK);
    Place(CSIDL_PERSONAL);
    Place(CSIDL_COMMON_DOCUMENTS, IDS_PAWSIDE_SHARED);
    if (m_Kind == PAWKIND_COMPUTER)
        Place(CSIDL_CONTROLS);
    else
    {
        Place(CSIDL_DRIVES);
        Place(CSIDL_NETWORK);
    }

    Details(selected, pidl);
    Arrange();
    Invalidate(FALSE);
}

void CPawSide::Arrange()
{
    RECT rc;
    GetClientRect(&rc);
    if (rc.right <= 0)
        return;
    const INT margin = PawUi_Scale(&m_Ui, MARGIN);
    INT y = margin / 2 + (m_hFind ? PawUi_Scale(&m_Ui, CY_FIND) + margin : 0);
    HDC hdc = GetDC();
    for (ROW *row = m_Rows; row; row = row->Next)
    {
        INT height = 0;
        if (row->What == HEAD)
        {
            if (row != m_Rows)
                y += PawUi_Scale(&m_Ui, 12);
            height = PawUi_Scale(&m_Ui, CY_HEAD);
        }
        else if (m_Closed & (1 << row->Part))
            height = 0;
        else if (row->What == LINK)
        {
            /* long names in small windows and big letters: two lines */
            RECT text = { margin + PawUi_Scale(&m_Ui, ICON_LINK + 10), 0, rc.right - margin / 2, 0 };
            HGDIOBJ old = SelectObject(hdc, m_Ui.Font);
            DrawTextW(hdc, row->Text, -1, &text, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
            SelectObject(hdc, old);
            height = max((INT)PawUi_Scale(&m_Ui, CY_LINK), text.bottom + PawUi_Scale(&m_Ui, 8));
        }
        else if (row->What == BAR)
            height = PawUi_Scale(&m_Ui, 16);
        else
        {
            RECT text = { margin, 0, rc.right - margin, 0 };
            HGDIOBJ old = SelectObject(hdc, row->What == NAME ? m_Ui.Bold : m_Ui.Font);
            DrawTextW(hdc, row->Text, -1, &text, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
            SelectObject(hdc, old);
            height = text.bottom + PawUi_Scale(&m_Ui, 4);
        }
        SetRect(&row->Rect, 0, y, rc.right, y + height);
        y += height;
    }
    ReleaseDC(hdc);
    m_Total = y + margin;
    m_Scroll = max(0, min(m_Scroll, m_Total - rc.bottom));
}

CPawSide::ROW *CPawSide::At(POINT pt) const
{
    pt.y += m_Scroll;
    for (ROW *row = m_Rows; row; row = row->Next)
    {
        if ((row->What == HEAD || row->What == LINK) && PtInRect(&row->Rect, pt))
            return row;
    }
    return NULL;
}

void CPawSide::Draw(HDC hdc, const RECT *rcClient)
{
    const INT margin = PawUi_Scale(&m_Ui, MARGIN), icon = PawUi_Scale(&m_Ui, ICON_LINK);

    FillRect(hdc, rcClient, m_Ui.PageBrush);
    /* a thin line to the list, not from edge to edge */
    RECT line = { rcClient->right - 1, margin, rcClient->right, rcClient->bottom - margin };
    if (line.bottom > line.top)
    {
        HBRUSH brush = CreateSolidBrush(PawUi_Mix(m_Ui.Page, m_Ui.Line, 160));
        FillRect(hdc, &line, brush);
        DeleteObject(brush);
    }

    if (m_hFind)
    {
        const INT height = PawUi_Scale(&m_Ui, CY_FIND);
        RECT field = { margin, margin / 2 - m_Scroll, rcClient->right - margin, margin / 2 + height - m_Scroll };
        PawUi_RoundRect(hdc, &field, PawUi_Scale(&m_Ui, 7), 0, 0, 0, m_Ui.Line, 256);
        /* a little magnifying glass */
        const INT ring = PawUi_Scale(&m_Ui, 10), x = field.left + PawUi_Scale(&m_Ui, 10), y = field.top + (height - ring) / 2 - 1;
        RECT glass = { x, y, x + ring, y + ring };
        PawUi_RoundRect(hdc, &glass, ring / 2, 0, 0, 0, m_Ui.Accent, 256);
        InflateRect(&glass, -1, -1);
        PawUi_RoundRect(hdc, &glass, ring / 2 - 1, 0, 0, 0, m_Ui.Accent, 200);
        HPEN pen = CreatePen(PS_SOLID, 2, m_Ui.Accent);
        HGDIOBJ old = SelectObject(hdc, pen);
        MoveToEx(hdc, x + ring - 1, y + ring - 1, NULL);
        LineTo(hdc, x + ring + PawUi_Scale(&m_Ui, 4), y + ring + PawUi_Scale(&m_Ui, 4));
        DeleteObject(SelectObject(hdc, old));
    }

    for (ROW *row = m_Rows; row; row = row->Next)
    {
        RECT rc = row->Rect;
        if (rc.bottom <= rc.top)
            continue;
        OffsetRect(&rc, 0, -m_Scroll);
        if (rc.bottom < 0 || rc.top > rcClient->bottom)
            continue;
        const UINT state = row == m_Hot ? (row == m_Down ? PAWUI_HOT | PAWUI_PRESSED : PAWUI_HOT) : 0;
        RECT text = rc;
        switch (row->What)
        {
            case HEAD:
            {
                text.left = margin;
                text.right -= margin * 2;
                PawUi_Text(&m_Ui, hdc, m_Ui.Bold, m_Ui.Accent, row->Text, &text, 0);
                /* the little arrow: up closes, down opens */
                const BOOL closed = (m_Closed >> row->Part) & 1;
                const INT size = PawUi_Scale(&m_Ui, 4), x = rc.right - margin - size, y = (rc.top + rc.bottom) / 2;
                HPEN pen = CreatePen(PS_SOLID, max(1, PawUi_Scale(&m_Ui, 3) / 2), state ? m_Ui.Text : m_Ui.Accent);
                HGDIOBJ old = SelectObject(hdc, pen);
                const INT tip = closed ? size / 2 : -size / 2;
                MoveToEx(hdc, x - size, y - tip, NULL);
                LineTo(hdc, x, y + tip);
                LineTo(hdc, x + size + 1, y - tip - (closed ? 1 : -1));
                DeleteObject(SelectObject(hdc, old));
                break;
            }
            case LINK:
            {
                RECT back = { margin / 2, rc.top, rc.right - margin / 2, rc.bottom };
                PawUi_Row(&m_Ui, hdc, &back, state);
                if (row->Icon)
                    DrawIconEx(hdc, margin, (rc.top + rc.bottom - icon) / 2, row->Icon, icon, icon, 0, NULL, DI_NORMAL);
                text.left = margin + PawUi_Scale(&m_Ui, ICON_LINK + 10);
                text.right -= margin / 2;
                RECT size = { text.left, 0, text.right, 0 };
                HGDIOBJ old = SelectObject(hdc, m_Ui.Font);
                DrawTextW(hdc, row->Text, -1, &size, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
                SelectObject(hdc, old);
                text.top += (rc.bottom - rc.top - size.bottom) / 2;
                PawUi_Text(&m_Ui, hdc, m_Ui.Font, state ? PawUi_RowText(&m_Ui, state) : m_Ui.Text, row->Text, &text,
                           DT_WORDBREAK | DT_NOPREFIX);
                break;
            }
            case BAR:
            {
                const INT height = PawUi_Scale(&m_Ui, 6), middle = (rc.top + rc.bottom) / 2;
                RECT bar = { margin, middle - height / 2, rc.right - margin, middle - height / 2 + height };
                PawUi_Bar(&m_Ui, hdc, &bar, row->Permille, row->Permille > 900 ? m_Ui.Danger : m_Ui.Accent);
                break;
            }
            default:
                text.left = margin;
                text.right -= margin;
                PawUi_Text(&m_Ui, hdc, row->What == NAME ? m_Ui.Bold : m_Ui.Font, row->What == NAME ? m_Ui.Text : m_Ui.Dim,
                           row->Text, &text, DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
                break;
        }
    }
}

LRESULT CPawSide::OnPaint(UINT, WPARAM, LPARAM, BOOL &)
{
    PAINTSTRUCT ps;
    RECT rc;
    HDC hdc = BeginPaint(&ps);
    GetClientRect(&rc);
    HDC memory = CreateCompatibleDC(hdc);
    HBITMAP bitmap = CreateCompatibleBitmap(hdc, max(1, rc.right), max(1, rc.bottom));
    HGDIOBJ old = SelectObject(memory, bitmap);
    Draw(memory, &rc);
    BitBlt(hdc, 0, 0, rc.right, rc.bottom, memory, 0, 0, SRCCOPY);
    SelectObject(memory, old);
    DeleteObject(bitmap);
    DeleteDC(memory);
    EndPaint(&ps);
    return 0;
}

LRESULT CPawSide::OnMouse(UINT message, WPARAM, LPARAM lParam, BOOL &)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    ROW *hot = message == WM_MOUSELEAVE || message == WM_CAPTURECHANGED ? NULL : At(pt);

    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK)
    {
        m_Down = hot;
        SetCapture();
        m_Hot = hot;
        Invalidate(FALSE);
        return 0;
    }
    if (message == WM_CAPTURECHANGED)
    {
        if (m_Down)
        {
            m_Down = NULL;
            Invalidate(FALSE);
        }
        return 0;
    }
    if (message == WM_LBUTTONUP)
    {
        ROW *row = m_Down == hot ? hot : NULL;
        m_Down = NULL;
        if (GetCapture() == m_hWnd)
            ReleaseCapture();
        Invalidate(FALSE);
        if (row && row->What == HEAD)
        {
            m_Closed ^= 1 << row->Part;
            SHSetValueW(HKEY_CURRENT_USER, SIDE_KEY, L"Closed", REG_DWORD, &m_Closed, sizeof(m_Closed));
            Arrange();
        }
        else if (row)
        {
            /* later, because the view and this bar can be gone after it */
            LPARAM data = row->Data;
            if (row->Do == PAWSIDE_GO)
            {
                LPITEMIDLIST pidl = NULL;
                if (row->Go)
                    pidl = ILClone(row->Go);
                else if (FAILED(SHGetSpecialFolderLocation(NULL, (int)row->Data, &pidl)))
                    pidl = NULL;
                data = (LPARAM)pidl;
            }
            if (!::PostMessageW(m_hView, SHV_PAWSIDE, row->Do, data) && row->Do == PAWSIDE_GO)
                ILFree((LPITEMIDLIST)data);
        }
        return 0;
    }

    if (message == WM_MOUSEMOVE)
    {
        TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, m_hWnd, 0 };
        TrackMouseEvent(&track);
        if (m_Down && hot != m_Down)
            hot = NULL;
    }
    if (hot != m_Hot)
    {
        m_Hot = hot;
        Invalidate(FALSE);
    }
    return 0;
}

LRESULT CPawSide::OnWheel(UINT, WPARAM wParam, LPARAM, BOOL &)
{
    RECT rc;
    GetClientRect(&rc);
    INT scroll = m_Scroll - GET_WHEEL_DELTA_WPARAM(wParam) * PawUi_Scale(&m_Ui, CY_LINK * 2) / WHEEL_DELTA;
    scroll = max(0, min(scroll, m_Total - rc.bottom));
    if (scroll != m_Scroll)
    {
        m_Scroll = scroll;
        m_Hot = NULL;
        Invalidate(FALSE);
    }
    return 0;
}

LRESULT CPawSide::OnCursor(UINT, WPARAM, LPARAM, BOOL &)
{
    POINT pt;
    GetCursorPos(&pt);
    ScreenToClient(&pt);
    SetCursor(LoadCursorW(NULL, (LPCWSTR)(At(pt) ? IDC_HAND : IDC_ARROW)));
    return TRUE;
}

LRESULT CPawSide::OnLook(UINT, WPARAM, LPARAM, BOOL &)
{
    PawUi_Load(&m_Ui, m_hWnd);
    if (m_hFind)
        SendMessageW(m_hFind, WM_SETFONT, (WPARAM)m_Ui.Font, FALSE);
    PlaceFind();
    Arrange();
    Invalidate(FALSE);
    return 0;
}

/***** tiles *****/

#define CX_TILE     250
#define CX_TILE_MAX 330
#define CY_TILE     70
#define CX_PICTURE  72
#define ICON_TILE   48
#define CY_GROUP    34
#define TILE_MARGIN 10

CPawTiles::CPawTiles() : m_hList(NULL), m_Kind(PAWKIND_OTHER), m_On(FALSE)
{
    ZeroMemory(&m_Ui, sizeof(m_Ui));
}

CPawTiles::~CPawTiles()
{
    Forget();
    PawUi_Free(&m_Ui);
}

void CPawTiles::Enter(HWND hwndList, IShellFolder *folder, PAWKIND kind)
{
    m_hList = hwndList;
    m_Folder = folder;
    m_Kind = kind;
    m_On = TRUE;
    PawUi_Load(&m_Ui, hwndList);
    Apply();
}

void CPawTiles::Leave()
{
    if (!m_On)
        return;
    m_On = FALSE;
    if (::IsWindow(m_hList))
        SendMessageW(m_hList, LVM_PAWTILES, 0, 0);
    Forget();
}

void CPawTiles::Forget()
{
    for (INT i = 0; i < m_Tiles.GetSize(); i++)
    {
        TILE *tile = m_Tiles.GetValueAt(i);
        if (tile->Icon)
            DestroyIcon(tile->Icon);
        delete tile;
    }
    m_Tiles.RemoveAll();
}

void CPawTiles::LookChanged()
{
    if (!m_On)
        return;
    PawUi_Load(&m_Ui, m_hList);
    Forget();
    Apply();
}

void CPawTiles::Apply()
{
    LVPAWTILES tiles = { sizeof(tiles) };
    tiles.Tile.cx = PawUi_Scale(&m_Ui, CX_TILE);
    tiles.Tile.cy = PawUi_Scale(&m_Ui, CY_TILE);
    tiles.MaxWidth = PawUi_Scale(&m_Ui, CX_TILE_MAX);
    tiles.Text = PawUi_Scale(&m_Ui, CX_PICTURE);
    tiles.Margin = PawUi_Scale(&m_Ui, TILE_MARGIN);
    tiles.Header = PawUi_Scale(&m_Ui, CY_GROUP);
    tiles.GroupOf = m_Kind == PAWKIND_COMPUTER ? GroupOf : NULL;
    tiles.lContext = (LPARAM)this;
    SendMessageW(m_hList, LVM_PAWTILES, 0, (LPARAM)&tiles);
}

/* The order and the names are those of Windows XP: IDS_PAWGROUP_FILES + group */
INT CPawTiles::Group(LPARAM lParam) const
{
    PCUITEMID_CHILD pidl = (PCUITEMID_CHILD)lParam;
    switch (PawDrive_Type(pidl))
    {
        case DRIVE_FIXED:
        case DRIVE_RAMDISK:
            return 1;
        case DRIVE_REMOVABLE:
        case DRIVE_CDROM:
            return 2;
        case DRIVE_REMOTE:
            return 3;
    }
    SFGAOF attributes = SFGAO_FILESYSTEM;
    if (pidl && SUCCEEDED(m_Folder->GetAttributesOf(1, &pidl, &attributes)) && (attributes & SFGAO_FILESYSTEM))
        return 0;
    return 4;
}

INT CALLBACK CPawTiles::GroupOf(LPARAM context, INT item)
{
    CPawTiles *self = (CPawTiles *)context;
    LVITEMW lvi = { LVIF_PARAM, item };
    return ListView_GetItem(self->m_hList, &lvi) ? self->Group(lvi.lParam) : 4;
}

CPawTiles::TILE *CPawTiles::Get(LPARAM lParam)
{
    TILE *tile = m_Tiles.Lookup(lParam);
    if (tile)
        return tile;
    if (m_Tiles.GetSize() > 2000)       /* a folder with very many files that somebody scrolls through */
        Forget();

    PCUITEMID_CHILD pidl = (PCUITEMID_CHILD)lParam;
    CComPtr<IShellFolder2> folder;
    tile = new TILE;
    ZeroMemory(tile, sizeof(*tile));
    m_Tiles.Add(lParam, tile);

    NameOf(m_Folder, pidl, tile->Lines[0], _countof(tile->Lines[0]));
    tile->Icon = PawIcon_Of(m_Folder, pidl, PawUi_Scale(&m_Ui, ICON_TILE));
    SFGAOF attributes = SFGAO_LINK;
    tile->Link = SUCCEEDED(m_Folder->GetAttributesOf(1, &pidl, &attributes)) && (attributes & SFGAO_LINK);

    m_Folder->QueryInterface(IID_PPV_ARG(IShellFolder2, &folder));
    if (!folder)
        return tile;
    LPWSTR second = tile->Lines[1], third = tile->Lines[2];
    const UINT count = _countof(tile->Lines[1]);
    switch (m_Kind)
    {
        case PAWKIND_COMPUTER:
        {
            ULONGLONG free, total;
            /* a CD is always full, a bar would only look like a warning */
            if (PawDrive_Type(pidl) != DRIVE_CDROM && PawDrive_Space(pidl, &free, &total) && total)
            {
                WCHAR size[2][40], pattern[60];
                tile->HasBar = TRUE;
                tile->Permille = (INT)((total - free) * 1000 / total);
                StrFormatByteSizeW(free, size[0], _countof(size[0]));
                StrFormatByteSizeW(total, size[1], _countof(size[1]));
                LoadStringW(shell32_hInstance, IDS_PAWGROUP_FREEOF, pattern, _countof(pattern));
                StringCchPrintfW(third, count, pattern, size[0], size[1]);
            }
            else
                ColumnText(folder, pidl, 1, second, count);
            break;
        }
        case PAWKIND_FILES:
            ColumnText(folder, pidl, 2, second, count);
            ColumnText(folder, pidl, 1, third, count);
            break;
        case PAWKIND_BIN:
            ColumnText(folder, pidl, 1, second, count);
            ColumnText(folder, pidl, 3, third, count);
            break;
        default:
            ColumnText(folder, pidl, 1, second, count);
            break;
    }
    return tile;
}

void CPawTiles::DrawTile(HDC hdc, INT item, LPARAM lParam, const RECT *rect, BOOL picture)
{
    TILE *tile = Get(lParam);
    const UINT flags = ListView_GetItemState(m_hList, item, LVIS_SELECTED | LVIS_DROPHILITED | LVIS_CUT | LVIS_FOCUSED);
    const BOOL focus = GetFocus() == m_hList;
    const INT gap = PawUi_Scale(&m_Ui, 2), icon = PawUi_Scale(&m_Ui, ICON_TILE), cx = PawUi_Scale(&m_Ui, CX_PICTURE);
    RECT rc = *rect;
    UINT state = 0;

    if (!picture)
        FillRect(hdc, &rc, m_Ui.PageBrush);
    InflateRect(&rc, -gap, -gap);
    if (flags & (LVIS_SELECTED | LVIS_DROPHILITED))
        state = focus || (flags & LVIS_DROPHILITED) ? PAWUI_CHOSEN : PAWUI_HOT;
    PawUi_Row(&m_Ui, hdc, &rc, state);

    const INT x = rect->left + (cx - icon) / 2, y = (rect->top + rect->bottom - icon) / 2;
    if (tile->Icon)
        DrawIconEx(hdc, x, y, tile->Icon, icon, icon, 0, NULL, DI_NORMAL);
    if (tile->Link)
    {
        const INT cxArrow = GetSystemMetrics(SM_CXSMICON);
        HICON arrow = (HICON)LoadImageW(shell32_hInstance, MAKEINTRESOURCEW(IDI_SHELL_SHORTCUT), IMAGE_ICON,
                                        cxArrow, cxArrow, LR_SHARED);
        DrawIconEx(hdc, x, y + icon - cxArrow, arrow, cxArrow, cxArrow, 0, NULL, DI_NORMAL);
    }

    if (ListView_GetEditControl(m_hList) && (flags & LVIS_FOCUSED))
        return;                         /* it gets a new name right now */

    /* the lines, together in the middle of the height */
    TEXTMETRICW tm;
    HGDIOBJ old = SelectObject(hdc, m_Ui.Bold);
    GetTextMetricsW(hdc, &tm);
    SelectObject(hdc, old);
    const INT line = tm.tmHeight + PawUi_Scale(&m_Ui, 1), bar = PawUi_Scale(&m_Ui, 8);
    /* What a setting does may take two lines */
    INT second = tile->Lines[1][0] ? line : 0;
    if (second && m_Kind == PAWKIND_CONTROLS)
    {
        RECT size = { 0, 0, rc.right - PawUi_Scale(&m_Ui, 8) - rect->left - cx, 0 };
        old = SelectObject(hdc, m_Ui.Font);
        DrawTextW(hdc, tile->Lines[1], -1, &size, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(hdc, old);
        second = min(size.bottom, 2 * tm.tmHeight);
    }
    INT height = line + second + (tile->Lines[2][0] ? line : 0) + (tile->HasBar ? bar * 2 : 0);
    const COLORREF text = PawUi_RowText(&m_Ui, state);
    const COLORREF dim = state & PAWUI_CHOSEN ? text : m_Ui.Dim;
    RECT row = { rect->left + cx, (rect->top + rect->bottom - height) / 2, rc.right - PawUi_Scale(&m_Ui, 8), 0 };
    for (INT i = 0; i < 3; i++)
    {
        if (i == 1 && tile->HasBar)
        {
            RECT track = { row.left, row.top + bar / 2, row.right, row.top + bar / 2 + bar };
            PawUi_Bar(&m_Ui, hdc, &track, tile->Permille, tile->Permille > 900 ? m_Ui.Danger : m_Ui.Accent);
            row.top += bar * 2;
            continue;
        }
        if (!tile->Lines[i][0])
            continue;
        if (i == 1 && second > line)
        {
            row.bottom = row.top + second;
            PawUi_Text(&m_Ui, hdc, m_Ui.Font, dim, tile->Lines[i], &row,
                       DT_WORDBREAK | DT_EDITCONTROL | DT_END_ELLIPSIS | DT_NOPREFIX);
            row.top = row.bottom;
            continue;
        }
        row.bottom = row.top + line;
        PawUi_Text(&m_Ui, hdc, i ? m_Ui.Font : m_Ui.Bold, i ? dim : flags & LVIS_CUT ? m_Ui.Dim : text, tile->Lines[i], &row,
                   DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        row.top = row.bottom;
    }
}

void CPawTiles::DrawHeads(HDC hdc, BOOL picture)
{
    if (m_Kind != PAWKIND_COMPUTER)
        return;
    INT tops[5];
    RECT rc, client;
    for (INT i = 0; i < 5; i++)
        tops[i] = MAXLONG;
    const INT count = ListView_GetItemCount(m_hList);
    for (INT i = 0; i < count; i++)
    {
        const INT group = GroupOf((LPARAM)this, i);
        if (ListView_GetItemRect(m_hList, i, &rc, LVIR_BOUNDS))
            tops[group] = min(tops[group], rc.top);
    }
    GetClientRect(m_hList, &client);
    for (INT i = 0; i < 5; i++)
    {
        WCHAR text[80];
        if (tops[i] == MAXLONG || !LoadStringW(shell32_hInstance, IDS_PAWGROUP_FILES + i, text, _countof(text)))
            continue;
        RECT head = { PawUi_Scale(&m_Ui, TILE_MARGIN + 8), tops[i] - PawUi_Scale(&m_Ui, CY_GROUP),
                      client.right - PawUi_Scale(&m_Ui, TILE_MARGIN + 8), tops[i] };
        if (!picture)
            FillRect(hdc, &head, m_Ui.PageBrush);
        PawUi_Heading(&m_Ui, hdc, &head, text);
    }
}

LRESULT CPawTiles::OnCustomDraw(NMLVCUSTOMDRAW *draw, BOOL picture, BOOL tags)
{
    switch (draw->nmcd.dwDrawStage)
    {
        case CDDS_PREPAINT:
            return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
        case CDDS_POSTPAINT:
            DrawHeads(draw->nmcd.hdc, picture);
            return CDRF_DODEFAULT;
        case CDDS_ITEMPREPAINT:
            DrawTile(draw->nmcd.hdc, (INT)draw->nmcd.dwItemSpec, draw->nmcd.lItemlParam, &draw->nmcd.rc, picture);
            return CDRF_SKIPDEFAULT | (tags ? CDRF_NOTIFYPOSTPAINT : 0);
    }
    return CDRF_DODEFAULT;
}
