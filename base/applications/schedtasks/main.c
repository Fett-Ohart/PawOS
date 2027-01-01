/*
 * PROJECT:     PawOS Scheduled Tasks
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Scheduled Tasks window: the list, as in Windows XP
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * schedtasks.exe                       the window
 * schedtasks.exe /add                  only "Add Scheduled Task"
 * schedtasks.exe /properties "\name"   only the Properties of one task
 */

#include "precomp.h"

#define CLASS_NAME      L"PawScheduledTasks"
#define KEY_NAME        L"Software\\PawOS\\Scheduled Tasks"
#define IDC_TASKS       100
#define IDC_STATUS      101
#define TIMER_REFRESH   1

typedef struct _ROW
{
    WCHAR Path[MAX_TASK_PATH];
    WCHAR Program[MAX_PATH];
    WCHAR Schedule[512];
    WCHAR Creator[256];
    ULONGLONG Next, Last;
    DWORD Result, State;
    BOOL Expired;
    INT Image;
} ROW, *PROW;

enum { ColName, ColSchedule, ColNext, ColLast, ColStatus, ColResult, ColCreator, ColFolder, ColCount };

static const struct { PCWSTR Name; INT Width; } g_Columns[ColCount] =
{
    { L"Name", 170 }, { L"Schedule", 200 }, { L"Next Run Time", 130 }, { L"Last Run Time", 130 },
    { L"Status", 80 }, { L"Last Result", 120 }, { L"Creator", 80 }, { L"Folder", 80 },
};

HINSTANCE g_hInstance;
static HWND g_hWnd, g_hList, g_hStatus;
static HIMAGELIST g_hImages;
static PROW g_Rows;
static ULONG g_Count, g_Room;
static HRESULT g_Error = E_PENDING;     /* so that the first look counts as a change */
static BOOL g_Hidden;
static INT g_Sort = ColName;
static BOOL g_Down;
static BOOL g_Editing, g_Busy;

static PCWSTR
NameOf(const ROW *Row)
{
    PCWSTR Slash = wcsrchr(Row->Path, L'\\');

    return Slash ? Slash + 1 : Row->Path;
}

/* Reading the tasks **********************************************************/

typedef struct _LIST
{
    PROW Rows;
    ULONG Count, Room;
} LIST, *PLIST;

static INT
ImageFor(PCWSTR Program)
{
    static WCHAR Known[256][MAX_PATH];
    static INT Images[256];
    static ULONG Count;
    HICON hIcon;
    INT Image = 0;
    ULONG i;

    for (i = 0; i < Count; ++i)
    {
        if (!_wcsicmp(Known[i], Program))
            return Images[i];
    }
    hIcon = ProgramIcon(Program, TRUE);
    if (hIcon)
    {
        Image = ImageList_AddIcon(g_hImages, hIcon);
        DestroyIcon(hIcon);
        if (Image < 0)
            Image = 0;
    }
    if (Count < _countof(Known))
    {
        StringCchCopyW(Known[Count], _countof(Known[0]), Program);
        Images[Count++] = Image;
    }
    return Image;
}

static void
AddRow(PLIST List, PCWSTR Path)
{
    PTASKNODE Root, Node;
    PCWSTR Text;
    TS_INFO Info;
    PROW Row;

    if (FAILED(TaskCall_GetInfo(Path, &Info)))
        return;
    if (List->Count == List->Room)
    {
        Row = TaskMem_Alloc((List->Room * 2 + 16) * sizeof(ROW));
        if (!Row)
            goto Done;
        if (List->Count)
            CopyMemory(Row, List->Rows, List->Count * sizeof(ROW));
        TaskMem_Free(List->Rows);
        List->Rows = Row;
        List->Room = List->Room * 2 + 16;
    }
    Row = &List->Rows[List->Count];
    ZeroMemory(Row, sizeof(*Row));
    StringCchCopyW(Row->Path, _countof(Row->Path), Path);
    Row->Next = Info.NextRun;
    Row->Last = Info.LastRun;
    Row->Result = Info.LastResult;
    Row->State = Info.State;
    if (SUCCEEDED(LoadTask(Path, &Root)))
    {
        Task_Describe(Root, Row->Schedule, _countof(Row->Schedule));
        Node = TaskNode_Find(Root, L"Actions/Exec");
        Text = Node ? TaskNode_Get(Node, L"Command") : NULL;
        if (Text)
            StringCchCopyW(Row->Program, _countof(Row->Program), *Text == L'"' ? Text + 1 : Text);
        if (*Row->Program && Row->Program[wcslen(Row->Program) - 1] == L'"')
            Row->Program[wcslen(Row->Program) - 1] = 0;
        Text = TaskNode_Get(Root, L"RegistrationInfo/Author");
        if (Text && *Text)
            StringCchCopyW(Row->Creator, _countof(Row->Creator), Text);
        else
            UserName(Info.Owner, Row->Creator, _countof(Row->Creator));
        TaskNode_Release(Root);
    }
    Row->Image = *Row->Program ? ImageFor(Row->Program) : 0;
    ++List->Count;
Done:
    TaskCall_Free(Info.Owner);
}

static HRESULT
ReadFolder(PLIST List, PCWSTR Folder, ULONG Depth)
{
    WCHAR Path[MAX_TASK_PATH];
    TS_NAME *Names;
    DWORD Count, i;
    HRESULT hr;

    hr = TaskCall_Enum(Folder, FALSE, g_Hidden, &Count, &Names);
    if (FAILED(hr))
        return hr;
    for (i = 0; i < Count; ++i)
    {
        if (SUCCEEDED(StringCchPrintfW(Path, _countof(Path), L"%s\\%s", Folder[1] ? Folder : L"", Names[i].Name)))
            AddRow(List, Path);
    }
    TaskCall_FreeNames(Count, Names);
    if (Depth >= 16 || FAILED(TaskCall_Enum(Folder, TRUE, TRUE, &Count, &Names)))
        return S_OK;
    for (i = 0; i < Count; ++i)
    {
        if (SUCCEEDED(StringCchPrintfW(Path, _countof(Path), L"%s\\%s", Folder[1] ? Folder : L"", Names[i].Name)))
            ReadFolder(List, Path, Depth + 1);
    }
    TaskCall_FreeNames(Count, Names);
    return S_OK;
}

/* Showing them ***************************************************************/

static void
CellText(const ROW *Row, INT Column, PWSTR Text, ULONG Size)
{
    PCWSTR Name;

    *Text = 0;
    switch (Column)
    {
        case ColName:
            StringCchCopyW(Text, Size, NameOf(Row));
            break;
        case ColSchedule:
            StringCchCopyW(Text, Size, Row->Schedule);
            break;
        case ColNext:
            if (Row->State == TS_STATE_DISABLED)
                StringCchCopyW(Text, Size, L"Disabled");
            else if (Row->Next)
                FormatWhen(TaskTime_FromUtc(Row->Next), Text, Size);
            else
                StringCchCopyW(Text, Size, L"Not known");
            break;
        case ColLast:
            if (Row->Last)
                FormatWhen(TaskTime_FromUtc(Row->Last), Text, Size);
            else
                StringCchCopyW(Text, Size, L"Never");
            break;
        case ColStatus:
            if (Row->State == TS_STATE_RUNNING)
                StringCchCopyW(Text, Size, L"Running");
            else if (Row->State == TS_STATE_QUEUED)
                StringCchCopyW(Text, Size, L"Waiting");
            else if (Row->State != TS_STATE_DISABLED && Row->Last && FAILED((HRESULT)Row->Result))
                StringCchCopyW(Text, Size, L"Could not start");
            break;
        case ColResult:
            if (!Row->Last)
                break;
            switch (Row->Result)
            {
                case 0: Name = L"Worked"; break;
                case SCHED_S_TASK_RUNNING: Name = L"Running"; break;
                case SCHED_S_TASK_TERMINATED: Name = L"Stopped"; break;
                case 0xC000013A: Name = L"Closed"; break;
                case HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND):
                case HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND): Name = L"Program not found"; break;
                case SCHED_E_USER_NOT_LOGGED_ON: Name = L"Nobody signed in"; break;
                default: Name = NULL; break;
            }
            if (Name)
                StringCchCopyW(Text, Size, Name);
            else
                StringCchPrintfW(Text, Size, Row->Result < 0x10000 ? L"Ended with %lu" : L"0x%lx", Row->Result);
            break;
        case ColCreator:
            StringCchCopyW(Text, Size, Row->Creator);
            break;
        case ColFolder:
            StringCchCopyNW(Text, Size, Row->Path, NameOf(Row) - Row->Path > 1 ? NameOf(Row) - Row->Path - 1 : 1);
            break;
    }
}

static int __cdecl
CompareRows(const void *One, const void *Two)
{
    const ROW *A = One, *B = Two;
    WCHAR TextA[512], TextB[512];
    ULONGLONG TimeA, TimeB;
    int Result;

    if (g_Sort == ColNext || g_Sort == ColLast)
    {
        /* What never comes goes to the end */
        TimeA = (g_Sort == ColNext ? A->Next : A->Last) - 1;
        TimeB = (g_Sort == ColNext ? B->Next : B->Last) - 1;
        Result = TimeA < TimeB ? -1 : TimeA > TimeB;
    }
    else
    {
        CellText(A, g_Sort, TextA, _countof(TextA));
        CellText(B, g_Sort, TextB, _countof(TextB));
        Result = StrCmpLogicalW(TextA, TextB);
    }
    if (!Result)
        return _wcsicmp(A->Path, B->Path);
    return g_Down ? -Result : Result;
}

static ULONG
SelectedCount(void)
{
    ULONG Count = ListView_GetSelectedCount(g_hList);

    return Count && (ListView_GetItemState(g_hList, 0, LVIS_SELECTED) & LVIS_SELECTED) ? Count - 1 : Count;
}

static PROW
FirstSelected(void)
{
    INT Item = ListView_GetNextItem(g_hList, 0, LVNI_SELECTED);

    return Item > 0 && (ULONG)Item <= g_Count ? &g_Rows[Item - 1] : NULL;
}

static void
ShowStatus(void)
{
    WCHAR Text[256];
    ULONG i, Running = 0;

    for (i = 0; i < g_Count; ++i)
        Running += g_Rows[i].State == TS_STATE_RUNNING;
    if (g_Error == SCHED_E_SERVICE_NOT_RUNNING)
        StringCchCopyW(Text, _countof(Text), L"The Task Scheduler is off, so no task runs. Turn it on in the Advanced menu.");
    else if (FAILED(g_Error))
        StringCchPrintfW(Text, _countof(Text), L"The tasks couldn't be read (0x%08lx).", g_Error);
    else if (Running)
        StringCchPrintfW(Text, _countof(Text), L"%lu task%s, %lu running now", g_Count, g_Count == 1 ? L"" : L"s", Running);
    else
        StringCchPrintfW(Text, _countof(Text), L"%lu task%s", g_Count, g_Count == 1 ? L"" : L"s");
    SendMessageW(g_hStatus, SB_SETTEXTW, 0, (LPARAM)Text);
}

static void
Refresh(PCWSTR Select)
{
    LIST List = { NULL, 0, 0 };
    WCHAR (*Chosen)[MAX_TASK_PATH] = NULL, Focus[MAX_TASK_PATH] = L"";
    ULONG Chosens = 0, i, k;
    BOOL Add, Same;
    HRESULT hr;
    INT Item;

    if (g_Editing || g_Busy)
        return;
    g_Busy = TRUE;
    hr = ReadFolder(&List, L"\\", 0);
    if (List.Count)
        qsort(List.Rows, List.Count, sizeof(ROW), CompareRows);
    Same = hr == g_Error && List.Count == g_Count &&
           (!g_Count || !memcmp(List.Rows, g_Rows, g_Count * sizeof(ROW)));
    if (Same && !Select)
    {
        TaskMem_Free(List.Rows);
        g_Busy = FALSE;
        return;
    }

    /* The same ones stay selected, wherever they have moved */
    Add = (ListView_GetItemState(g_hList, 0, LVIS_SELECTED) & LVIS_SELECTED) != 0;
    if (g_Count)
        Chosen = TaskMem_Alloc(g_Count * sizeof(*Chosen));
    for (Item = 0; Chosen && (Item = ListView_GetNextItem(g_hList, Item, LVNI_SELECTED)) > 0; )
    {
        if ((ULONG)Item <= g_Count && Chosens < g_Count)
            StringCchCopyW(Chosen[Chosens++], MAX_TASK_PATH, g_Rows[Item - 1].Path);
    }
    Item = ListView_GetNextItem(g_hList, -1, LVNI_FOCUSED);
    if (Item > 0 && (ULONG)Item <= g_Count)
        StringCchCopyW(Focus, _countof(Focus), g_Rows[Item - 1].Path);

    TaskMem_Free(g_Rows);
    g_Rows = List.Rows;
    g_Count = List.Count;
    g_Room = List.Room;
    g_Error = hr;
    ListView_SetItemState(g_hList, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemCountEx(g_hList, g_Count + 1, LVSICF_NOSCROLL);
    if (Select)
        StringCchCopyW(Focus, _countof(Focus), Select);
    for (i = 0; i < g_Count; ++i)
    {
        if (!_wcsicmp(g_Rows[i].Path, Focus))
        {
            ListView_SetItemState(g_hList, i + 1, LVIS_FOCUSED, LVIS_FOCUSED);
            if (Select)
                ListView_EnsureVisible(g_hList, i + 1, FALSE);
        }
        for (k = 0; k < Chosens && _wcsicmp(Chosen[k], g_Rows[i].Path); ++k);
        if (Select ? !_wcsicmp(g_Rows[i].Path, Select) : k < Chosens)
            ListView_SetItemState(g_hList, i + 1, LVIS_SELECTED, LVIS_SELECTED);
    }
    if (!Select && Add)
        ListView_SetItemState(g_hList, 0, LVIS_SELECTED, LVIS_SELECTED);
    TaskMem_Free(Chosen);
    InvalidateRect(g_hList, NULL, FALSE);
    ShowStatus();
    g_Busy = FALSE;
}

static void
SetSort(INT Column)
{
    HWND hHeader = ListView_GetHeader(g_hList);
    HDITEMW Item = { HDI_FORMAT };
    INT i;

    g_Down = Column == g_Sort && !g_Down;
    g_Sort = Column;
    for (i = 0; i < ColCount; ++i)
    {
        Header_GetItem(hHeader, i, &Item);
        Item.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
        if (i == g_Sort)
            Item.fmt |= g_Down ? HDF_SORTDOWN : HDF_SORTUP;
        Header_SetItem(hHeader, i, &Item);
    }
    Refresh(NULL);
}

/* The service ****************************************************************/

static DWORD
ServiceState(void)
{
    SC_HANDLE hManager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), hService;
    SERVICE_STATUS Status = { 0 };

    hService = hManager ? OpenServiceW(hManager, L"Schedule", SERVICE_QUERY_STATUS) : NULL;
    if (hService)
    {
        QueryServiceStatus(hService, &Status);
        CloseServiceHandle(hService);
    }
    if (hManager)
        CloseServiceHandle(hManager);
    return Status.dwCurrentState;
}

static void
ControlTheService(HWND hWnd, INT Command)
{
    DWORD State = ServiceState(), i;
    SC_HANDLE hManager, hService;
    SERVICE_STATUS Status;
    BOOL Good = FALSE, Off = Command == IDM_SERVICE && State != SERVICE_STOPPED && State;
    DWORD Wanted = Command == IDM_SERVICE ? (Off ? SERVICE_STOPPED : SERVICE_RUNNING) :
                                            (State == SERVICE_PAUSED ? SERVICE_RUNNING : SERVICE_PAUSED);
    HCURSOR hOld;

    if (Off && Ask(hWnd, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2,
                   L"With the Task Scheduler off, no task runs by itself, not even the ones programs have set up "
                   L"to keep themselves up to date.\n\nIt stays off until you turn it on again here. "
                   L"Turn it off?") != IDYES)
    {
        return;
    }
    hOld = SetCursor(LoadCursorW(NULL, (PCWSTR)IDC_WAIT));
    hManager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    hService = hManager ? OpenServiceW(hManager, L"Schedule", SERVICE_QUERY_STATUS | SERVICE_START | SERVICE_STOP |
                                       SERVICE_PAUSE_CONTINUE | SERVICE_CHANGE_CONFIG) : NULL;
    if (hService && Command == IDM_SERVICE)
    {
        Good = ChangeServiceConfigW(hService, SERVICE_NO_CHANGE, Off ? SERVICE_DISABLED : SERVICE_AUTO_START,
                                    SERVICE_NO_CHANGE, NULL, NULL, NULL, NULL, NULL, NULL, NULL) &&
               (Off ? ControlService(hService, SERVICE_CONTROL_STOP, &Status) : StartServiceW(hService, 0, NULL));
    }
    else if (hService)
    {
        Good = ControlService(hService, State == SERVICE_PAUSED ? SERVICE_CONTROL_CONTINUE : SERVICE_CONTROL_PAUSE,
                              &Status);
    }
    if (!Good)
    {
        SetCursor(hOld);
        ShowError(hWnd, L"The Task Scheduler couldn't be changed.", HRESULT_FROM_WIN32(GetLastError()));
    }
    for (i = 0; Good && i < 50 && QueryServiceStatus(hService, &Status) && Status.dwCurrentState != Wanted; ++i)
        Sleep(100);
    SetCursor(hOld);
    if (hService)
        CloseServiceHandle(hService);
    if (hManager)
        CloseServiceHandle(hManager);
    Refresh(NULL);
}

static void
ViewLog(HWND hWnd)
{
    WCHAR Path[MAX_PATH];

    GetWindowsDirectoryW(Path, _countof(Path));
    StringCchCatW(Path, _countof(Path), L"\\SchedLgU.Txt");
    if (GetFileAttributesW(Path) == INVALID_FILE_ATTRIBUTES)
    {
        Ask(hWnd, MB_OK | MB_ICONINFORMATION, L"The log is still empty.");
        return;
    }
    ShellExecuteW(hWnd, NULL, L"notepad.exe", Path, NULL, SW_SHOWNORMAL);
}

/* What the menus do **********************************************************/

/* Do it to all that are selected. The list may change on the way, so the names come first. */
static void
ForSelected(HWND hWnd, INT Command)
{
    WCHAR (*Paths)[MAX_TASK_PATH];
    ULONG Count = SelectedCount(), i = 0;
    PCWSTR What = Command == IDM_RUN ? L"\"%s\" couldn't be started." :
                  Command == IDM_END ? L"\"%s\" couldn't be stopped." : L"\"%s\" couldn't be deleted.";
    WCHAR Text[400];
    HRESULT hr;
    GUID Id;
    INT Item = 0;

    if (!Count)
        return;
    Paths = TaskMem_Alloc(Count * sizeof(*Paths));
    if (!Paths)
        return;
    while (i < Count && (Item = ListView_GetNextItem(g_hList, Item, LVNI_SELECTED)) > 0 && (ULONG)Item <= g_Count)
        StringCchCopyW(Paths[i++], MAX_TASK_PATH, g_Rows[Item - 1].Path);
    Count = i;

    if (Command == IDM_DELETE)
    {
        if (Count == 1)
            i = Ask(hWnd, MB_YESNO | MB_ICONQUESTION, L"Delete the scheduled task \"%s\"?", wcsrchr(Paths[0], L'\\') + 1);
        else
            i = Ask(hWnd, MB_YESNO | MB_ICONQUESTION, L"Delete these %lu scheduled tasks?", Count);
        if (i != IDYES)
            Count = 0;
    }
    for (i = 0; i < Count; ++i)
    {
        if (Command == IDM_RUN)
            hr = TaskCall_Run(Paths[i], NULL, 0, &Id);
        else if (Command == IDM_END)
            hr = TaskCall_Stop(Paths[i], NULL);
        else
            hr = TaskCall_Delete(Paths[i], FALSE);
        if (FAILED(hr))
        {
            StringCchPrintfW(Text, _countof(Text), What, wcsrchr(Paths[i], L'\\') + 1);
            ShowError(hWnd, Text, hr);
        }
    }
    TaskMem_Free(Paths);
    Refresh(NULL);
}

static BOOL
Rename(HWND hWnd, INT Item, PCWSTR NewName)
{
    WCHAR Old[MAX_TASK_PATH], New[MAX_TASK_PATH], Name[MAX_TASK_PATH];
    PWSTR Xml, Actual;
    HRESULT hr;

    if (!NewName || Item < 1 || (ULONG)Item > g_Count)
        return FALSE;
    StringCchCopyW(Old, _countof(Old), g_Rows[Item - 1].Path);
    StringCchCopyW(Name, _countof(Name), NewName);
    StrTrimW(Name, L" .");
    if (!*Name || !wcscmp(Name, NameOf(&g_Rows[Item - 1])))
        return FALSE;
    StringCchCopyW(New, _countof(New), Old);
    *(wcsrchr(New, L'\\') + 1) = 0;
    if (wcspbrk(Name, L"\\/:*?\"<>|"))
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    else
        hr = StringCchCatW(New, _countof(New), Name);
    if (SUCCEEDED(hr) && !_wcsicmp(Old, New))
        hr = HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    if (SUCCEEDED(hr))
        hr = TaskCall_GetXml(Old, &Xml);
    if (SUCCEEDED(hr))
    {
        /* The new one first, so that a failure loses nothing */
        hr = TaskCall_Register(New, Xml, TS_CREATE | TS_IGNORE_REGISTERED, LOGON_NONE, NULL, NULL, &Actual, NULL, NULL);
        TaskCall_Free(Xml);
        if (SUCCEEDED(hr))
        {
            TaskCall_Free(Actual);
            hr = TaskCall_Delete(Old, FALSE);
            if (FAILED(hr))
                TaskCall_Delete(New, FALSE);
        }
    }
    if (FAILED(hr))
        ShowError(hWnd, L"The task couldn't be renamed.", hr);
    else
        Refresh(New);
    return FALSE;
}

static void
OnCommand(HWND hWnd, INT Command)
{
    PROW Row;

    switch (Command)
    {
        case IDM_RUN:
        case IDM_END:
        case IDM_DELETE:
            ForSelected(hWnd, Command);
            break;
        case IDM_NEW:
            if (g_Error == SCHED_E_SERVICE_NOT_RUNNING)
                ShowError(hWnd, L"A task can't be added now.", g_Error);
            else if (ShowWizard(hWnd))
                Refresh(NULL);
            break;
        case IDM_RENAME:
            SetFocus(g_hList);
            if ((Row = FirstSelected()))
                ListView_EditLabel(g_hList, (INT)(Row - g_Rows) + 1);
            break;
        case IDM_PROPERTIES:
            if ((Row = FirstSelected()))
            {
                WCHAR Path[MAX_TASK_PATH];

                StringCchCopyW(Path, _countof(Path), Row->Path);
                ShowProperties(hWnd, Path);
                Refresh(NULL);
            }
            break;
        case IDM_CLOSE:
            PostMessageW(hWnd, WM_CLOSE, 0, 0);
            break;
        case IDM_SELECT_ALL:
            if (!g_Editing)
            {
                ListView_SetItemState(g_hList, -1, LVIS_SELECTED, LVIS_SELECTED);
                ListView_SetItemState(g_hList, 0, 0, LVIS_SELECTED);
            }
            break;
        case IDM_REFRESH:
            Refresh(NULL);
            break;
        case IDM_HIDDEN:
            g_Hidden = !g_Hidden;
            Refresh(NULL);
            break;
        case IDM_SERVICE:
        case IDM_PAUSE:
            ControlTheService(hWnd, Command);
            break;
        case IDM_LOG:
            ViewLog(hWnd);
            break;
        case IDM_ABOUT:
            ShellAboutW(hWnd, TITLE, NULL, LoadIconW(g_hInstance, MAKEINTRESOURCEW(IDI_TASKS)));
            break;
    }
}

static void
PrepareMenu(HMENU hMenu)
{
    ULONG Count = SelectedCount();
    PROW Row = FirstSelected();
    DWORD State = ServiceState();
    BOOL On = State && State != SERVICE_STOPPED;

#define ENABLE(Id, Yes) EnableMenuItem(hMenu, Id, MF_BYCOMMAND | ((Yes) ? MF_ENABLED : MF_GRAYED))
    ENABLE(IDM_RUN, Count);
    ENABLE(IDM_END, Row && (Count > 1 || Row->State == TS_STATE_RUNNING || Row->State == TS_STATE_QUEUED));
    ENABLE(IDM_DELETE, Count);
    ENABLE(IDM_RENAME, Count == 1);
    ENABLE(IDM_PROPERTIES, Count == 1);
    ENABLE(IDM_PAUSE, On);
    CheckMenuItem(hMenu, IDM_HIDDEN, g_Hidden ? MF_CHECKED : MF_UNCHECKED);
    if (GetMenuState(hMenu, IDM_SERVICE, MF_BYCOMMAND) != (UINT)-1)
    {
        ModifyMenuW(hMenu, IDM_SERVICE, MF_BYCOMMAND | MF_STRING, IDM_SERVICE,
                    On ? L"&Stop Using Task Scheduler" : L"&Start Using Task Scheduler");
        ModifyMenuW(hMenu, IDM_PAUSE, MF_BYCOMMAND | MF_STRING | (On ? 0 : MF_GRAYED), IDM_PAUSE,
                    State == SERVICE_PAUSED ? L"Conti&nue Task Scheduler" : L"&Pause Task Scheduler");
    }
#undef ENABLE
}

static void
ShowContextMenu(HWND hWnd, LPARAM lParam)
{
    POINT Point = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    HMENU hMenu;
    RECT Rect;
    INT Item;

    if (lParam == -1)
    {
        /* From the keyboard: at the one that has the focus */
        Item = ListView_GetNextItem(g_hList, -1, LVNI_FOCUSED);
        SetRectEmpty(&Rect);
        if (Item >= 0)
        {
            Rect.left = LVIR_LABEL;
            SendMessageW(g_hList, LVM_GETITEMRECT, Item, (LPARAM)&Rect);
        }
        Point.x = Rect.left;
        Point.y = Rect.bottom;
        ClientToScreen(g_hList, &Point);
    }
    hMenu = CreatePopupMenu();
    if (SelectedCount())
    {
        AppendMenuW(hMenu, MF_STRING, IDM_RUN, L"&Run");
        AppendMenuW(hMenu, MF_STRING, IDM_END, L"&End Task");
        AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(hMenu, MF_STRING, IDM_DELETE, L"&Delete");
        AppendMenuW(hMenu, MF_STRING, IDM_RENAME, L"Rena&me");
        AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(hMenu, MF_STRING, IDM_PROPERTIES, L"P&roperties");
        SetMenuDefaultItem(hMenu, IDM_PROPERTIES, FALSE);
    }
    else
    {
        AppendMenuW(hMenu, MF_STRING, IDM_NEW, L"&Add Scheduled Task...");
        AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(hMenu, MF_STRING, IDM_REFRESH, L"R&efresh");
        SetMenuDefaultItem(hMenu, IDM_NEW, FALSE);
    }
    PrepareMenu(hMenu);
    TrackPopupMenuEx(hMenu, TPM_RIGHTBUTTON, Point.x, Point.y, hWnd, NULL);
    DestroyMenu(hMenu);
}

/* The window *****************************************************************/

static INT
Scale(INT Value)
{
    HDC hdc = GetDC(NULL);
    INT Dpi = GetDeviceCaps(hdc, LOGPIXELSY);

    ReleaseDC(NULL, hdc);
    return MulDiv(Value, Dpi, 96);
}

static void
MakeImages(void)
{
    INT Size = GetSystemMetrics(SM_CXSMICON);
    HICON hIcon;

    g_hImages = ImageList_Create(Size, Size, ILC_COLOR32 | ILC_MASK, 16, 16);
    hIcon = LoadImageW(g_hInstance, MAKEINTRESOURCEW(IDI_TASKS), IMAGE_ICON, Size, Size, 0);
    ImageList_AddIcon(g_hImages, hIcon);
    DestroyIcon(hIcon);
}

static BOOL
CreateParts(HWND hWnd)
{
    LVCOLUMNW Column = { LVCF_TEXT | LVCF_WIDTH };
    DWORD Widths[ColCount], Size = sizeof(Widths);
    BOOL Known;
    INT i;

    g_hList = CreateWindowExW(0, WC_LISTVIEWW, TITLE, WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA |
                              LVS_SHOWSELALWAYS | LVS_EDITLABELS | LVS_SHAREIMAGELISTS, 0, 0, 0, 0, hWnd,
                              (HMENU)IDC_TASKS, g_hInstance, NULL);
    g_hStatus = CreateWindowExW(0, STATUSCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0, 0, hWnd,
                                (HMENU)IDC_STATUS, g_hInstance, NULL);
    if (!g_hList || !g_hStatus)
        return FALSE;
    ListView_SetExtendedListViewStyle(g_hList, LVS_EX_FULLROWSELECT | LVS_EX_HEADERDRAGDROP | LVS_EX_DOUBLEBUFFER |
                                      LVS_EX_LABELTIP);
    MakeImages();
    ListView_SetImageList(g_hList, g_hImages, LVSIL_SMALL);
    Known = !RegGetValueW(HKEY_CURRENT_USER, KEY_NAME, L"Widths", RRF_RT_REG_BINARY, NULL, Widths, &Size) &&
            Size == sizeof(Widths);
    for (i = 0; i < ColCount; ++i)
    {
        Column.pszText = (PWSTR)g_Columns[i].Name;
        Column.cx = Known && Widths[i] < 4000 ? (INT)Widths[i] : Scale(g_Columns[i].Width);
        ListView_InsertColumn(g_hList, i, &Column);
    }
    g_Down = TRUE;
    SetSort(ColName);   /* turns it to upwards, and reads the tasks */
    ShowStatus();
    ListView_SetItemState(g_hList, 0, LVIS_FOCUSED, LVIS_FOCUSED);
    SetTimer(hWnd, TIMER_REFRESH, 3000, NULL);
    return TRUE;
}

static void
SavePlace(HWND hWnd)
{
    WINDOWPLACEMENT Place = { sizeof(Place) };
    DWORD Widths[ColCount];
    HKEY hKey;
    INT i;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, KEY_NAME, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL))
        return;
    for (i = 0; i < ColCount; ++i)
        Widths[i] = ListView_GetColumnWidth(g_hList, i);
    RegSetValueExW(hKey, L"Widths", 0, REG_BINARY, (BYTE *)Widths, sizeof(Widths));
    if (GetWindowPlacement(hWnd, &Place))
        RegSetValueExW(hKey, L"Place", 0, REG_BINARY, (BYTE *)&Place, sizeof(Place));
    RegCloseKey(hKey);
}

static LRESULT
OnListNotify(HWND hWnd, LPARAM lParam)
{
    NMHDR *Notify = (NMHDR *)lParam;
    NMLVDISPINFOW *Info = (NMLVDISPINFOW *)lParam;
    NMLVFINDITEMW *Find = (NMLVFINDITEMW *)lParam;
    NMLVKEYDOWN *Key = (NMLVKEYDOWN *)lParam;
    INT Item, i;

    switch (Notify->code)
    {
        case LVN_GETDISPINFOW:
            Item = Info->item.iItem;
            if (Info->item.mask & LVIF_IMAGE)
                Info->item.iImage = Item > 0 && (ULONG)Item <= g_Count ? g_Rows[Item - 1].Image : 0;
            if ((Info->item.mask & LVIF_TEXT) && Info->item.cchTextMax)
            {
                *Info->item.pszText = 0;
                if (!Item && !Info->item.iSubItem)
                    StringCchCopyW(Info->item.pszText, Info->item.cchTextMax, L"Add Scheduled Task");
                else if (Item > 0 && (ULONG)Item <= g_Count)
                    CellText(&g_Rows[Item - 1], Info->item.iSubItem, Info->item.pszText, Info->item.cchTextMax);
            }
            return 0;

        case LVN_ODFINDITEMW:
            if (!(Find->lvfi.flags & (LVFI_STRING | LVFI_PARTIAL)) || !Find->lvfi.psz)
                return -1;
            for (i = 0; (ULONG)i < g_Count; ++i)
            {
                Item = (max(Find->iStart, 1) - 1 + i) % g_Count;
                if (!_wcsnicmp(NameOf(&g_Rows[Item]), Find->lvfi.psz, wcslen(Find->lvfi.psz)))
                    return Item + 1;
            }
            return -1;

        case LVN_COLUMNCLICK:
            SetSort(((NMLISTVIEW *)lParam)->iSubItem);
            return 0;

        case LVN_ITEMACTIVATE:
        case NM_DBLCLK:
            if (Notify->code == NM_DBLCLK)
            {
                Item = ((NMITEMACTIVATE *)lParam)->iItem;
                if (Item == 0)
                    PostMessageW(hWnd, WM_COMMAND, IDM_NEW, 0);
                else if (Item > 0)
                    PostMessageW(hWnd, WM_COMMAND, IDM_PROPERTIES, 0);
            }
            return 0;

        case LVN_KEYDOWN:
            if (Key->wVKey == VK_DELETE)
                PostMessageW(hWnd, WM_COMMAND, IDM_DELETE, 0);
            else if (Key->wVKey == VK_F2)
                PostMessageW(hWnd, WM_COMMAND, IDM_RENAME, 0);
            return 0;

        case NM_RETURN:
            if (GetKeyState(VK_MENU) >= 0 && ListView_GetNextItem(g_hList, -1, LVNI_FOCUSED) == 0)
                PostMessageW(hWnd, WM_COMMAND, IDM_NEW, 0);
            else
                PostMessageW(hWnd, WM_COMMAND, IDM_PROPERTIES, 0);
            return 0;

        case LVN_BEGINLABELEDITW:
            if (Info->item.iItem < 1)
                return TRUE;
            g_Editing = TRUE;
            return FALSE;

        case LVN_ENDLABELEDITW:
            g_Editing = FALSE;
            return Rename(hWnd, Info->item.iItem, Info->item.pszText);
    }
    return 0;
}

static LRESULT CALLBACK
MainProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    MINMAXINFO *Limits;
    RECT Rect, Status;

    switch (Msg)
    {
        case WM_CREATE:
            return CreateParts(hWnd) ? 0 : -1;

        case WM_SIZE:
            SendMessageW(g_hStatus, WM_SIZE, 0, 0);
            GetClientRect(hWnd, &Rect);
            GetWindowRect(g_hStatus, &Status);
            MoveWindow(g_hList, 0, 0, Rect.right, max(Rect.bottom - (Status.bottom - Status.top), 0), TRUE);
            return 0;

        case WM_GETMINMAXINFO:
            Limits = (MINMAXINFO *)lParam;
            Limits->ptMinTrackSize.x = Scale(320);
            Limits->ptMinTrackSize.y = Scale(200);
            return 0;

        case WM_SETFOCUS:
            SetFocus(g_hList);
            return 0;

        case WM_TIMER:
            if (!IsIconic(hWnd))
                Refresh(NULL);
            return 0;

        case WM_INITMENU:
            PrepareMenu((HMENU)wParam);
            return 0;

        case WM_COMMAND:
            OnCommand(hWnd, LOWORD(wParam));
            return 0;

        case WM_SYSKEYDOWN:
            break;

        case WM_NOTIFY:
            if (((NMHDR *)lParam)->hwndFrom == g_hList)
                return OnListNotify(hWnd, lParam);
            return 0;

        case WM_CONTEXTMENU:
            if ((HWND)wParam == g_hList)
                ShowContextMenu(hWnd, lParam);
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            SendMessageW(g_hList, Msg, wParam, lParam);
            SendMessageW(g_hStatus, Msg, wParam, lParam);
            ListView_SetBkColor(g_hList, GetSysColor(COLOR_WINDOW));
            ListView_SetTextBkColor(g_hList, CLR_NONE);
            ListView_SetTextColor(g_hList, GetSysColor(COLOR_WINDOWTEXT));
            InvalidateRect(hWnd, NULL, TRUE);
            break;

        case WM_DESTROY:
            KillTimer(hWnd, TIMER_REFRESH);
            SavePlace(hWnd);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static BOOL
OpenWindow(INT Show)
{
    WINDOWPLACEMENT Place;
    DWORD Size = sizeof(Place);
    WNDCLASSEXW Class = { sizeof(Class) };

    Class.lpfnWndProc = MainProc;
    Class.hInstance = g_hInstance;
    Class.hIcon = LoadIconW(g_hInstance, MAKEINTRESOURCEW(IDI_TASKS));
    Class.hIconSm = LoadImageW(g_hInstance, MAKEINTRESOURCEW(IDI_TASKS), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                               GetSystemMetrics(SM_CYSMICON), 0);
    Class.hCursor = LoadCursorW(NULL, (PCWSTR)IDC_ARROW);
    Class.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    Class.lpszMenuName = MAKEINTRESOURCEW(IDR_MENU);
    Class.lpszClassName = CLASS_NAME;
    if (!RegisterClassExW(&Class))
        return FALSE;
    g_hWnd = CreateWindowExW(0, CLASS_NAME, TITLE, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                             Scale(760), Scale(420), NULL, NULL, g_hInstance, NULL);
    if (!g_hWnd)
        return FALSE;
    if (!RegGetValueW(HKEY_CURRENT_USER, KEY_NAME, L"Place", RRF_RT_REG_BINARY, NULL, &Place, &Size) &&
        Size == sizeof(Place) && Place.length == sizeof(Place) &&
        MonitorFromRect(&Place.rcNormalPosition, MONITOR_DEFAULTTONULL))
    {
        Place.showCmd = Place.showCmd == SW_SHOWMAXIMIZED && Show != SW_SHOWMINIMIZED ? SW_SHOWMAXIMIZED : Show;
        SetWindowPlacement(g_hWnd, &Place);
    }
    ShowWindow(g_hWnd, Show);
    UpdateWindow(g_hWnd);
    return TRUE;
}

int WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevious, LPWSTR CommandLine, int Show)
{
    INITCOMMONCONTROLSEX Controls =
        { sizeof(Controls), ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_DATE_CLASSES | ICC_UPDOWN_CLASS };
    HWND hOther;
    HACCEL hKeys;
    PWSTR *Arguments;
    INT Count;
    MSG Msg;

    g_hInstance = hInstance;
    InitCommonControlsEx(&Controls);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    Arguments = CommandLineToArgvW(GetCommandLineW(), &Count);
    if (Arguments && Count == 3 && !_wcsicmp(Arguments[1], L"/properties"))
        return !ShowProperties(NULL, Arguments[2]);
    if (Arguments && Count == 2 && !_wcsicmp(Arguments[1], L"/add"))
        return !ShowWizard(NULL);
    LocalFree(Arguments);

    hOther = FindWindowW(CLASS_NAME, NULL);
    if (hOther)
    {
        if (IsIconic(hOther))
            ShowWindow(hOther, SW_RESTORE);
        SetForegroundWindow(hOther);
        return 0;
    }
    if (!OpenWindow(Show))
        return 1;
    hKeys = LoadAcceleratorsW(hInstance, MAKEINTRESOURCEW(IDR_KEYS));
    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        if (Msg.message == WM_SYSKEYDOWN && Msg.wParam == VK_RETURN && Msg.hwnd == g_hList)
        {
            PostMessageW(g_hWnd, WM_COMMAND, IDM_PROPERTIES, 0);
            continue;
        }
        if (g_Editing || !TranslateAcceleratorW(g_hWnd, hKeys, &Msg))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
    }
    CoUninitialize();
    return (int)Msg.wParam;
}
