/*
 * PROJECT:     PawOS Read Aloud
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later), as eSpeak NG
 * PURPOSE:     Finds out what is new on the screen and puts it into words
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Look() runs several times a second. It only asks: which window is in front, what has
 * the keyboard, which menu line or list line is lit, what is under the mouse. Whatever
 * differs from the last time is said. Nothing is stored or sent anywhere, and the letters
 * of a password are never looked at.
 */

#include "readaloud.h"

#define ASK_TIMEOUT 200     /* a window that doesn't answer is skipped */

#ifndef MN_GETHMENU
#define MN_GETHMENU 0x01E1
#endif

typedef struct
{
    HWND hWnd;              /* the control */
    LONG_PTR Item;          /* its line, tab, position ... */
    LONG_PTR State;         /* checked, open ... */
    WCHAR Name[SPEECH_MAX / 2];
    WCHAR Extra[128];       /* the state in words */
} THING;

static WCHAR s_Speech[SPEECH_MAX];

/* Helpers ********************************************************************/

static BOOL
Ask(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam, PDWORD_PTR Result)
{
    *Result = 0;
    return SendMessageTimeoutW(hWnd, Msg, wParam, lParam, SMTO_ABORTIFHUNG, ASK_TIMEOUT, Result) != 0;
}

static LONG_PTR
AskValue(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    DWORD_PTR Result;

    return Ask(hWnd, Msg, wParam, lParam, &Result) ? (LONG_PTR)Result : -1;
}

static VOID
Add(PWSTR Buffer, SIZE_T Max, PCWSTR Text)
{
    if (!Text || !*Text)
        return;
    if (*Buffer)
        StringCchCatW(Buffer, Max, L", ");
    StringCchCatW(Buffer, Max, Text);
}

static VOID
AddWord(PWSTR Buffer, SIZE_T Max, UINT Id)
{
    WCHAR Word[64];

    if (LoadStringW(g_hInstance, Id, Word, ARRAYSIZE(Word)))
        Add(Buffer, Max, Word);
}

/* "&File\tCtrl+F" -> "File, Ctrl+F" */
static VOID
Clean(PWSTR Text)
{
    PWSTR In, Out;

    for (In = Out = Text; *In; In++)
    {
        if (*In == L'&' && In[1] != L'&')
            continue;
        if (*In == L'&')
            In++;
        *Out++ = (*In == L'\t' ? L',' : *In < L' ' ? L' ' : *In);
    }
    *Out = UNICODE_NULL;
}

static VOID
WindowText(HWND hWnd, PWSTR Buffer, INT Max)
{
    DWORD_PTR Result;

    *Buffer = UNICODE_NULL;
    Ask(hWnd, WM_GETTEXT, Max, (LPARAM)Buffer, &Result);
    Buffer[Max - 1] = UNICODE_NULL;
}

/* The words beside an input field are the static text before it */
static VOID
LabelOf(HWND hWnd, PWSTR Buffer, INT Max)
{
    WCHAR Class[32];
    HWND hBefore = hWnd;
    INT i;

    *Buffer = UNICODE_NULL;
    for (i = 0; i < 3 && (hBefore = GetWindow(hBefore, GW_HWNDPREV)) != NULL; i++)
    {
        GetClassNameW(hBefore, Class, ARRAYSIZE(Class));
        if (_wcsicmp(Class, L"Static") == 0 && IsWindowVisible(hBefore))
        {
            WindowText(hBefore, Buffer, Max);
            Clean(Buffer);
            if (*Buffer)
                return;
        }
        else if (_wcsicmp(Class, L"msctls_updown32") != 0)
        {
            return;
        }
    }
}

/* Lists and trees want a buffer in their own program *************************/

typedef struct
{
    HANDLE hProcess;
    PBYTE Remote;
    BOOL Is32;
} OTHER;

#define OTHER_TEXT      1024    /* offset of the text in the borrowed memory */
#define OTHER_CHARS     256

static BOOL
OtherOpen(HWND hWnd, OTHER *Other)
{
    DWORD ProcessId = 0;

    ZeroMemory(Other, sizeof(*Other));
    GetWindowThreadProcessId(hWnd, &ProcessId);
    Other->hProcess = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE |
                                  PROCESS_QUERY_INFORMATION, FALSE, ProcessId);
    if (!Other->hProcess)
        return FALSE;

#ifdef _WIN64
    IsWow64Process(Other->hProcess, &Other->Is32);
#endif
    Other->Remote = VirtualAllocEx(Other->hProcess, NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!Other->Remote)
    {
        CloseHandle(Other->hProcess);
        return FALSE;
    }
    return TRUE;
}

static VOID
OtherClose(OTHER *Other)
{
    VirtualFreeEx(Other->hProcess, Other->Remote, 0, MEM_RELEASE);
    CloseHandle(Other->hProcess);
}

static BOOL
OtherAsk(HWND hWnd, OTHER *Other, UINT Msg, WPARAM wParam, PVOID Data, SIZE_T Size)
{
    DWORD_PTR Result;
    SIZE_T Done;

    return WriteProcessMemory(Other->hProcess, Other->Remote, Data, Size, &Done) &&
           Ask(hWnd, Msg, wParam, (LPARAM)Other->Remote, &Result) &&
           ReadProcessMemory(Other->hProcess, Other->Remote, Data, Size, &Done);
}

static VOID
OtherReadText(OTHER *Other, PWSTR Buffer, SIZE_T Max)
{
    SIZE_T Done;

    Max = min(Max, OTHER_CHARS);
    if (!ReadProcessMemory(Other->hProcess, Other->Remote + OTHER_TEXT, Buffer, Max * sizeof(WCHAR), &Done))
        *Buffer = UNICODE_NULL;
    Buffer[Max - 1] = UNICODE_NULL;
}

/* The first fields of LVITEMW, TVITEMW and TCITEMW as a 32-bit program has them */
typedef struct { UINT mask; INT iItem, iSubItem; UINT state, stateMask; ULONG pszText; INT cchTextMax; ULONG Rest[16]; } LVITEM32;
typedef struct { UINT mask; ULONG hItem; UINT state, stateMask; ULONG pszText; INT cchTextMax; ULONG Rest[16]; } TVITEM32;
typedef struct { UINT mask; DWORD dwState, dwStateMask; ULONG pszText; INT cchTextMax; ULONG Rest[8]; } TCITEM32;

static VOID
ListViewText(HWND hWnd, INT Item, PWSTR Buffer, INT Max)
{
    WCHAR Text[OTHER_CHARS];
    OTHER Other;
    INT Column, Columns = 1;

    *Buffer = UNICODE_NULL;
    if (!OtherOpen(hWnd, &Other))
        return;

    /* With details showing, read the whole line */
    if ((GetWindowLongPtrW(hWnd, GWL_STYLE) & LVS_TYPEMASK) == LVS_REPORT)
    {
        HWND hHeader = (HWND)AskValue(hWnd, LVM_GETHEADER, 0, 0);
        if (hHeader && hHeader != (HWND)-1)
            Columns = (INT)AskValue(hHeader, HDM_GETITEMCOUNT, 0, 0);
        Columns = max(1, min(Columns, 6));
    }

    for (Column = 0; Column < Columns; Column++)
    {
        union { LVITEMW N; LVITEM32 T; } Data;

        ZeroMemory(&Data, sizeof(Data));
        if (Other.Is32)
        {
            Data.T.mask = LVIF_TEXT;
            Data.T.iItem = Item;
            Data.T.iSubItem = Column;
            Data.T.pszText = (ULONG)(ULONG_PTR)(Other.Remote + OTHER_TEXT);
            Data.T.cchTextMax = OTHER_CHARS;
        }
        else
        {
            Data.N.mask = LVIF_TEXT;
            Data.N.iItem = Item;
            Data.N.iSubItem = Column;
            Data.N.pszText = (PWSTR)(Other.Remote + OTHER_TEXT);
            Data.N.cchTextMax = OTHER_CHARS;
        }
        if (OtherAsk(hWnd, &Other, LVM_GETITEMTEXTW, Item, &Data, sizeof(Data)))
        {
            OtherReadText(&Other, Text, ARRAYSIZE(Text));
            Add(Buffer, Max, Text);
        }
    }
    OtherClose(&Other);
}

static INT
ListViewHit(HWND hWnd, POINT Point)
{
    LVHITTESTINFO Hit;
    OTHER Other;
    INT Item = -1;

    if (!OtherOpen(hWnd, &Other))
        return -1;
    ZeroMemory(&Hit, sizeof(Hit));
    Hit.pt = Point;
    ScreenToClient(hWnd, &Hit.pt);
    if (OtherAsk(hWnd, &Other, LVM_HITTEST, 0, &Hit, sizeof(Hit)))
        Item = Hit.iItem;
    OtherClose(&Other);
    return Item;
}

static UINT
TreeViewText(HWND hWnd, LONG_PTR Item, PWSTR Buffer, INT Max)
{
    union { TVITEMW N; TVITEM32 T; } Data;
    OTHER Other;
    UINT State = 0;
    BOOL Children = FALSE;

    *Buffer = UNICODE_NULL;
    if (!OtherOpen(hWnd, &Other))
        return 0;

    ZeroMemory(&Data, sizeof(Data));
    if (Other.Is32)
    {
        Data.T.mask = TVIF_TEXT | TVIF_STATE | TVIF_HANDLE;
        Data.T.hItem = (ULONG)Item;
        Data.T.stateMask = TVIS_EXPANDED;
        Data.T.pszText = (ULONG)(ULONG_PTR)(Other.Remote + OTHER_TEXT);
        Data.T.cchTextMax = OTHER_CHARS;
    }
    else
    {
        Data.N.mask = TVIF_TEXT | TVIF_STATE | TVIF_HANDLE;
        Data.N.hItem = (HTREEITEM)Item;
        Data.N.stateMask = TVIS_EXPANDED;
        Data.N.pszText = (PWSTR)(Other.Remote + OTHER_TEXT);
        Data.N.cchTextMax = OTHER_CHARS;
    }
    if (OtherAsk(hWnd, &Other, TVM_GETITEMW, 0, &Data, sizeof(Data)))
    {
        OtherReadText(&Other, Buffer, Max);
        State = Other.Is32 ? Data.T.state : Data.N.state;
        Children = AskValue(hWnd, TVM_GETNEXTITEM, TVGN_CHILD, Item) > 0;
    }
    OtherClose(&Other);

    return !Children ? 0 : (State & TVIS_EXPANDED) ? IDS_TREE_OPEN : IDS_TREE_CLOSED;
}

static VOID
TabText(HWND hWnd, INT Item, PWSTR Buffer, INT Max)
{
    union { TCITEMW N; TCITEM32 T; } Data;
    OTHER Other;

    *Buffer = UNICODE_NULL;
    if (!OtherOpen(hWnd, &Other))
        return;

    ZeroMemory(&Data, sizeof(Data));
    if (Other.Is32)
    {
        Data.T.mask = TCIF_TEXT;
        Data.T.pszText = (ULONG)(ULONG_PTR)(Other.Remote + OTHER_TEXT);
        Data.T.cchTextMax = OTHER_CHARS;
    }
    else
    {
        Data.N.mask = TCIF_TEXT;
        Data.N.pszText = (PWSTR)(Other.Remote + OTHER_TEXT);
        Data.N.cchTextMax = OTHER_CHARS;
    }
    if (OtherAsk(hWnd, &Other, TCM_GETITEMW, Item, &Data, sizeof(Data)))
        OtherReadText(&Other, Buffer, Max);
    OtherClose(&Other);
}

/* What is this thing? ********************************************************/

static BOOL
Is(PCWSTR Class, PCWSTR Kind)
{
    return StrStrIW(Class, Kind) != NULL;
}

static BOOL
IsEdit(PCWSTR Class)
{
    return Is(Class, L"Edit"); /* Edit, RichEdit20W, RICHEDIT50W */
}

static VOID
DescribeButton(HWND hWnd, THING *Thing)
{
    UINT Type = GetWindowLongPtrW(hWnd, GWL_STYLE) & BS_TYPEMASK;

    WindowText(hWnd, Thing->Name, ARRAYSIZE(Thing->Name));
    Clean(Thing->Name);

    switch (Type)
    {
        case BS_CHECKBOX:
        case BS_AUTOCHECKBOX:
        case BS_3STATE:
        case BS_AUTO3STATE:
            Thing->State = AskValue(hWnd, BM_GETCHECK, 0, 0);
            AddWord(Thing->Extra, ARRAYSIZE(Thing->Extra),
                    Thing->State == BST_UNCHECKED ? IDS_NOTCHECKED : IDS_CHECKED);
            break;
        case BS_RADIOBUTTON:
        case BS_AUTORADIOBUTTON:
            Thing->State = AskValue(hWnd, BM_GETCHECK, 0, 0);
            AddWord(Thing->Extra, ARRAYSIZE(Thing->Extra),
                    Thing->State == BST_UNCHECKED ? IDS_NOTCHOSEN : IDS_CHOSEN);
            break;
        case BS_GROUPBOX:
            break;
        default:
            AddWord(Thing->Extra, ARRAYSIZE(Thing->Extra), IDS_BUTTON);
            break;
    }
}

static VOID
Describe(HWND hWnd, THING *Thing)
{
    WCHAR Class[64], Label[256], Text[SPEECH_MAX / 4];
    LONG_PTR Style = GetWindowLongPtrW(hWnd, GWL_STYLE);
    const SIZE_T Max = ARRAYSIZE(Thing->Name), MaxExtra = ARRAYSIZE(Thing->Extra);

    ZeroMemory(Thing, sizeof(*Thing));
    Thing->hWnd = hWnd;
    if (!hWnd || !GetClassNameW(hWnd, Class, ARRAYSIZE(Class)))
        return;

    if (Is(Class, L"SysListView32"))
    {
        Thing->Item = AskValue(hWnd, LVM_GETNEXTITEM, -1, MAKELPARAM(LVNI_FOCUSED, 0));
        if (Thing->Item >= 0)
        {
            ListViewText(hWnd, (INT)Thing->Item, Thing->Name, (INT)Max);
            Thing->State = AskValue(hWnd, LVM_GETITEMSTATE, Thing->Item, LVIS_STATEIMAGEMASK);
            if (AskValue(hWnd, LVM_GETEXTENDEDLISTVIEWSTYLE, 0, 0) & LVS_EX_CHECKBOXES)
                AddWord(Thing->Extra, MaxExtra, (Thing->State >> 12) == 2 ? IDS_CHECKED : IDS_NOTCHECKED);
        }
        else
        {
            AddWord(Thing->Extra, MaxExtra, IDS_LIST);
            if (AskValue(hWnd, LVM_GETITEMCOUNT, 0, 0) == 0)
                AddWord(Thing->Extra, MaxExtra, IDS_EMPTY);
        }
    }
    else if (Is(Class, L"SysTreeView32"))
    {
        Thing->Item = AskValue(hWnd, TVM_GETNEXTITEM, TVGN_CARET, 0);
        if (Thing->Item && Thing->Item != -1)
        {
            Thing->State = TreeViewText(hWnd, Thing->Item, Thing->Name, (INT)Max);
            if (Thing->State)
                AddWord(Thing->Extra, MaxExtra, (UINT)Thing->State);
        }
    }
    else if (Is(Class, L"SysTabControl32"))
    {
        Thing->Item = AskValue(hWnd, TCM_GETCURFOCUS, 0, 0);
        TabText(hWnd, (INT)Thing->Item, Thing->Name, (INT)Max);
        AddWord(Thing->Extra, MaxExtra, IDS_TAB);
    }
    else if (Is(Class, L"msctls_trackbar32"))
    {
        LabelOf(hWnd, Thing->Name, (INT)Max);
        Thing->State = AskValue(hWnd, TBM_GETPOS, 0, 0);
        AddWord(Thing->Extra, MaxExtra, IDS_SLIDER);
        StringCchPrintfW(Text, ARRAYSIZE(Text), L"%Id", Thing->State);
        Add(Thing->Extra, MaxExtra, Text);
    }
    else if (Is(Class, L"ListBox"))
    {
        Thing->Item = AskValue(hWnd, LB_GETCARETINDEX, 0, 0);
        if (Thing->Item >= 0 && AskValue(hWnd, LB_GETTEXTLEN, Thing->Item, 0) < (LONG_PTR)Max &&
            AskValue(hWnd, LB_GETTEXTLEN, Thing->Item, 0) > 0 &&
            (!(Style & (LBS_OWNERDRAWFIXED | LBS_OWNERDRAWVARIABLE)) || (Style & LBS_HASSTRINGS)))
        {
            AskValue(hWnd, LB_GETTEXT, Thing->Item, (LPARAM)Thing->Name);
            Clean(Thing->Name);
        }
        else
        {
            LabelOf(hWnd, Thing->Name, (INT)Max);
            AddWord(Thing->Extra, MaxExtra, IDS_LIST);
        }
    }
    else if (Is(Class, L"ComboBox"))
    {
        LabelOf(hWnd, Thing->Name, (INT)Max);
        Thing->Item = AskValue(hWnd, CB_GETCURSEL, 0, 0);
        WindowText(hWnd, Text, ARRAYSIZE(Text));
        AddWord(Thing->Extra, MaxExtra, IDS_COMBO);
        Add(Thing->Extra, MaxExtra, Text);
    }
    else if (IsEdit(Class))
    {
        /* The text itself is said by TypedInto */
        LabelOf(hWnd, Thing->Name, (INT)Max);
        AddWord(Thing->Extra, MaxExtra, (Style & ES_PASSWORD) ? IDS_PASSWORD : IDS_EDIT);
    }
    else if (_wcsicmp(Class, L"Button") == 0)
    {
        DescribeButton(hWnd, Thing);
    }
    else
    {
        /* Static text, the Start menu, and whatever programs draw by themselves */
        WindowText(hWnd, Thing->Name, (INT)Max);
        if (GetWindowLongPtrW(hWnd, GWL_STYLE) & WS_CHILD)
            Clean(Thing->Name);
    }

    if (!*Thing->Name && !*Thing->Extra)
    {
        LabelOf(hWnd, Label, ARRAYSIZE(Label));
        Add(Thing->Name, Max, Label);
    }
    if ((Style & WS_DISABLED) && *Thing->Name)
        AddWord(Thing->Extra, MaxExtra, IDS_GREYED);
}

/* Menus **********************************************************************/

static BOOL
LitMenuLine(HMENU hMenu, THING *Thing)
{
    INT Count = GetMenuItemCount(hMenu), i;
    UINT State;

    for (i = 0; i < Count; i++)
    {
        State = GetMenuState(hMenu, i, MF_BYPOSITION);
        if (State == (UINT)-1 || !(State & MF_HILITE))
            continue;

        Thing->hWnd = (HWND)hMenu;
        Thing->Item = i;
        GetMenuStringW(hMenu, i, Thing->Name, ARRAYSIZE(Thing->Name), MF_BYPOSITION);
        Clean(Thing->Name);
        if (State & MF_CHECKED)
            AddWord(Thing->Extra, ARRAYSIZE(Thing->Extra), IDS_CHECKED);
        if (State & MF_GRAYED)
            AddWord(Thing->Extra, ARRAYSIZE(Thing->Extra), IDS_GREYED);
        if (State & MF_POPUP)
            AddWord(Thing->Extra, ARRAYSIZE(Thing->Extra), IDS_SUBMENU);
        return TRUE;
    }
    return FALSE;
}

static BOOL
DescribeMenu(HWND hOwner, THING *Thing)
{
    HWND hPopup = NULL;
    HMENU hMenu;

    ZeroMemory(Thing, sizeof(*Thing));

    /* The innermost open menu is on top */
    while ((hPopup = FindWindowExW(NULL, hPopup, L"#32768", NULL)) != NULL)
    {
        if (!IsWindowVisible(hPopup))
            continue;
        hMenu = (HMENU)AskValue(hPopup, MN_GETHMENU, 0, 0);
        if (hMenu && hMenu != (HMENU)-1 && LitMenuLine(hMenu, Thing))
            return TRUE;
    }

    hMenu = hOwner ? GetMenu(hOwner) : NULL;
    return hMenu && LitMenuLine(hMenu, Thing);
}

/* Typing *********************************************************************/

static VOID
SayLetter(WCHAR Letter)
{
    WCHAR Text[64] = { Letter };

    if (Letter == L' ')
        LoadStringW(g_hInstance, IDS_SPACE, Text, ARRAYSIZE(Text));
    else if (Letter == L'\r' || Letter == L'\n')
        LoadStringW(g_hInstance, IDS_NEWLINE, Text, ARRAYSIZE(Text));
    Say(Text, TRUE);
}

/* New is TRUE when the field just got the keyboard: then its text is added to Speech */
static VOID
TypedInto(HWND hWnd, BOOL New, PWSTR Speech, SIZE_T Max)
{
    static WCHAR Old[4096], Now[4096];
    static LONG_PTR OldLength, OldCaret, OldLine;
    static WCHAR Line[512];
    LONG_PTR Length, Caret, LineNumber, Start;
    DWORD_PTR Selection;
    BOOL Password = (GetWindowLongPtrW(hWnd, GWL_STYLE) & ES_PASSWORD) != 0;

    Length = AskValue(hWnd, WM_GETTEXTLENGTH, 0, 0);
    if (Length < 0)
        return;

    if (Password)
    {
        /* Only that a letter came, never which one */
        if (!New && Length > OldLength)
        {
            LoadStringW(g_hInstance, IDS_HIDDENLETTER, Line, ARRAYSIZE(Line));
            Say(Line, TRUE);
        }
        OldLength = Length;
        Old[0] = UNICODE_NULL;
        return;
    }

    /* Long texts would take too long to fetch again and again */
    if (Length >= (LONG_PTR)ARRAYSIZE(Now))
    {
        OldLength = Length;
        return;
    }

    Ask(hWnd, EM_GETSEL, 0, 0, &Selection);
    Caret = HIWORD(Selection);
    LineNumber = AskValue(hWnd, EM_LINEFROMCHAR, Caret, 0);
    if (!New && Length == OldLength && Caret == OldCaret)
        return;

    WindowText(hWnd, Now, ARRAYSIZE(Now));
    if (New)
    {
        if (*Now)
        {
            StringCchCopyNW(Line, ARRAYSIZE(Line), Now, ARRAYSIZE(Line) - 1);
            Clean(Line);
            Add(Speech, Max, Line);
        }
    }
    else if (Length == OldLength + 1 && Caret > 0)
    {
        if (g_Letters)
            SayLetter(Now[Caret - 1]);
    }
    else if (Length == OldLength - 1 && Caret < (LONG_PTR)wcslen(Old))
    {
        if (g_Letters)
            SayLetter(Old[Caret]);
    }
    else if (Length == OldLength && LineNumber != OldLine)
    {
        /* Went to another line: read it */
        Start = AskValue(hWnd, EM_LINEINDEX, LineNumber, 0);
        if (Start >= 0 && Start < Length)
        {
            StringCchCopyNW(Line, ARRAYSIZE(Line), Now + Start, ARRAYSIZE(Line) - 1);
            Line[wcscspn(Line, L"\r\n")] = UNICODE_NULL;
            Say(Line, TRUE);
        }
    }
    else if (Length == OldLength && Caret < Length)
    {
        SayLetter(Now[Caret]);
    }

    StringCchCopyW(Old, ARRAYSIZE(Old), Now);
    OldLength = Length;
    OldCaret = Caret;
    OldLine = LineNumber;
}

/* Windows ********************************************************************/

static BOOL CALLBACK
AddStaticText(HWND hWnd, LPARAM lParam)
{
    PWSTR Speech = (PWSTR)lParam;
    WCHAR Class[32], Text[512];

    if (!IsWindowVisible(hWnd) || !GetClassNameW(hWnd, Class, ARRAYSIZE(Class)) ||
        _wcsicmp(Class, L"Static") != 0)
    {
        return TRUE;
    }
    WindowText(hWnd, Text, ARRAYSIZE(Text));
    Clean(Text);
    Add(Speech, SPEECH_MAX, Text);
    return wcslen(Speech) < 900;
}

static VOID
AddWindow(HWND hWnd, PWSTR Speech)
{
    WCHAR Class[32] = L"", Title[256];

    GetClassNameW(hWnd, Class, ARRAYSIZE(Class));
    if (_wcsicmp(Class, L"Progman") == 0 || _wcsicmp(Class, L"WorkerW") == 0)
    {
        AddWord(Speech, SPEECH_MAX, IDS_DESKTOP);
        return;
    }

    WindowText(hWnd, Title, ARRAYSIZE(Title));
    Add(Speech, SPEECH_MAX, Title);

    /* Questions and messages: read them out */
    if (wcscmp(Class, L"#32770") == 0 && GetWindow(hWnd, GW_OWNER))
        EnumChildWindows(hWnd, AddStaticText, (LPARAM)Speech);
    else if (wcscmp(Class, L"#32770") == 0 && !(GetWindowLongPtrW(hWnd, GWL_STYLE) & WS_MINIMIZEBOX))
        EnumChildWindows(hWnd, AddStaticText, (LPARAM)Speech);
}

/* The small notes that pop up beside the mouse and above the clock */
static VOID
LookForTips(VOID)
{
    static WCHAR Old[512];
    static HWND hOld;
    WCHAR Text[512];
    HWND hTip = NULL;

    while ((hTip = FindWindowExW(NULL, hTip, TOOLTIPS_CLASSW, NULL)) != NULL)
    {
        if (!IsWindowVisible(hTip))
            continue;
        WindowText(hTip, Text, ARRAYSIZE(Text));
        Clean(Text);
        if (!*Text)
            continue;
        if (hTip != hOld || wcscmp(Text, Old) != 0)
        {
            hOld = hTip;
            StringCchCopyW(Old, ARRAYSIZE(Old), Text);
            Say(Text, FALSE);
        }
        return;
    }
    hOld = NULL;
}

static VOID
LookAtPointer(HWND hFocus)
{
    static POINT Last;
    static UINT Still;
    static HWND hSaid;
    static INT ItemSaid;
    static THING Thing;
    WCHAR Class[64];
    POINT Point, Client;
    HWND hWnd, hChild;
    INT Item = -1;

    GetCursorPos(&Point);
    if (Point.x != Last.x || Point.y != Last.y)
    {
        Last = Point;
        Still = 0;
        return;
    }
    if (++Still != 4)
        return;

    hWnd = WindowFromPoint(Point);
    if (!hWnd)
        return;
    Client = Point;
    ScreenToClient(hWnd, &Client);
    hChild = ChildWindowFromPointEx(hWnd, Client, CWP_SKIPINVISIBLE);
    if (hChild)
        hWnd = hChild;

    GetClassNameW(hWnd, Class, ARRAYSIZE(Class));
    if (Is(Class, L"SysListView32"))
        Item = ListViewHit(hWnd, Point);
    if (hWnd == hSaid && Item == ItemSaid)
        return;
    hSaid = hWnd;
    ItemSaid = Item;

    if (Is(Class, L"SysListView32"))
    {
        if (Item >= 0)
        {
            ListViewText(hWnd, Item, s_Speech, ARRAYSIZE(s_Speech));
            Say(s_Speech, TRUE);
        }
        return;
    }

    /* What has the keyboard was said already. Big windows without a control are only noise. */
    if (hWnd == hFocus || !(GetWindowLongPtrW(hWnd, GWL_STYLE) & WS_CHILD))
        return;
    if (!Is(Class, L"Button") && !Is(Class, L"Static") && !IsEdit(Class) &&
        !Is(Class, L"ComboBox") && !Is(Class, L"trackbar"))
    {
        return;
    }
    Describe(hWnd, &Thing);
    s_Speech[0] = UNICODE_NULL;
    Add(s_Speech, ARRAYSIZE(s_Speech), Thing.Name);
    Add(s_Speech, ARRAYSIZE(s_Speech), Thing.Extra);
    Say(s_Speech, TRUE);
}

/* The heart ******************************************************************/

VOID
Look(HWND hOwn)
{
    static THING Old, Now;
    static HWND hOldTop;
    static BOOL OldCtrl;
    GUITHREADINFO Gui = { sizeof(Gui) };
    WCHAR Class[64] = L"";
    HWND hTop, hFocus;
    BOOL NewTop, NewThing, Menu, Edit, Ctrl;

    /* A tap on Ctrl means quiet, please */
    Ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    if (Ctrl && !OldCtrl)
        Hush();
    OldCtrl = Ctrl;

    if (!GetGUIThreadInfo(0, &Gui))
        return;
    hTop = GetForegroundWindow();
    hFocus = Gui.hwndFocus ? Gui.hwndFocus : hTop;

    s_Speech[0] = UNICODE_NULL;
    NewTop = (hTop != hOldTop);
    if (NewTop)
    {
        hOldTop = hTop;
        if (hTop)
            AddWindow(hTop, s_Speech);
    }

    Menu = (Gui.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE)) &&
           DescribeMenu(Gui.hwndMenuOwner, &Now);
    if (!Menu)
    {
        if (Gui.flags & GUI_INMENUMODE)
            goto done; /* Nothing lit yet */
        Describe(hFocus, &Now);
        /* The title of the window was said just now */
        if (hFocus == hTop && NewTop)
            Now.Name[0] = UNICODE_NULL;
    }

    if (!Menu)
        GetClassNameW(hFocus, Class, ARRAYSIZE(Class));
    Edit = !Menu && IsEdit(Class);

    NewThing = Now.hWnd != Old.hWnd || Now.Item != Old.Item;
    if (NewThing || (wcscmp(Now.Name, Old.Name) != 0 && !(hFocus == hTop && NewTop)))
    {
        Add(s_Speech, ARRAYSIZE(s_Speech), Now.Name);
        Add(s_Speech, ARRAYSIZE(s_Speech), Now.Extra);
    }
    else if (Now.State != Old.State || wcscmp(Now.Extra, Old.Extra) != 0)
    {
        Add(s_Speech, ARRAYSIZE(s_Speech), Now.Extra);
    }

    if (Edit)
        TypedInto(hFocus, NewThing, s_Speech, ARRAYSIZE(s_Speech));
    if (hFocus == hTop && NewTop)
        WindowText(hTop, Now.Name, ARRAYSIZE(Now.Name));
    Old = Now;

done:
    if (s_Speech[0])
        Say(s_Speech, TRUE);

    LookForTips();
    if (g_Pointer)
        LookAtPointer(hFocus);

    UNREFERENCED_PARAMETER(hOwn);
}
