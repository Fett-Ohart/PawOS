/*
 * PROJECT:     PawOS "Map Network Drive"
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Gives a folder on another computer a drive letter, as in Windows XP
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Asking the network takes a while, so threads do it and the windows stay
 * awake. A thread owns its JOB until it hands it over with a message.
 */

#include "netplwiz.h"

#define WM_JOB_DONE     (WM_APP + 1)

typedef struct
{
    HWND hDlg;
    HTREEITEM Item;             /* browse: whose shares? NULL: the computers */
    WCHAR Remote[MAX_PATH * 2];
    WCHAR Local[4];
    DWORD Flags;
    DWORD Error;
    DWORD Count;
    WCHAR (*Names)[MAX_PATH];
} JOB;

typedef struct
{
    LPCONNECTDLGSTRUCTW Connect;
    WCHAR Remote[MAX_PATH * 2];
    BOOL Busy;
} MAPDATA;

static VOID
FreeJob(JOB *Job)
{
    if (Job->Names)
        HeapFree(GetProcessHeap(), 0, Job->Names);
    HeapFree(GetProcessHeap(), 0, Job);
}

static BOOL
StartJob(LPTHREAD_START_ROUTINE Routine, JOB *Job)
{
    HANDLE hThread = CreateThread(NULL, 0, Routine, Job, 0, NULL);

    if (!hThread)
    {
        FreeJob(Job);
        return FALSE;
    }
    CloseHandle(hThread);
    return TRUE;
}

static VOID
FinishJob(JOB *Job)
{
    /* The window is gone? Then nobody else tidies up. */
    if (!PostMessageW(Job->hDlg, WM_JOB_DONE, 0, (LPARAM)Job))
        FreeJob(Job);
}

static VOID
ShowError(HWND hDlg, DWORD Error, PCWSTR Remote)
{
    WCHAR Format[300], Text[900], Caption[100], Server[MAX_PATH];
    UINT Id;

    switch (Error)
    {
        case WN_CANCEL:
            return;
        case ERROR_BAD_NETPATH:
        case ERROR_NETWORK_UNREACHABLE:
        case ERROR_HOST_UNREACHABLE:
        case ERROR_SEM_TIMEOUT:
        case ERROR_CONNECTION_REFUSED:
            Id = IDS_MAP_NOBODY;
            break;
        case ERROR_BAD_NET_NAME:
            Id = IDS_MAP_NOFOLDER;
            break;
        case ERROR_ACCESS_DENIED:
        case ERROR_LOGON_FAILURE:
        case ERROR_INVALID_PASSWORD:
            Id = IDS_MAP_NOENTRY;
            break;
        case WN_NO_NETWORK:
            Id = IDS_MAP_NOSERVICE;
            break;
        case ERROR_NOT_SUPPORTED:
        case ERROR_REVISION_MISMATCH:
            Id = IDS_MAP_TOOOLD;
            break;
        default:
            Id = IDS_MAP_OTHER;
    }
    LoadStringW(hInstance, IDS_MAP_CAPTION, Caption, _countof(Caption));
    LoadStringW(hInstance, Id, Format, _countof(Format));
    if (Id == IDS_MAP_OTHER)
    {
        if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                            NULL, Error, 0, Server, _countof(Server), NULL))
            StringCchPrintfW(Server, _countof(Server), L"(%lu)", Error);
    }
    else if (Id == IDS_MAP_NOBODY && Remote[0] == L'\\' && Remote[1] == L'\\')
    {
        StringCchCopyW(Server, _countof(Server), Remote + 2);
        Server[wcscspn(Server, L"\\")] = 0;
    }
    else
    {
        StringCchCopyW(Server, _countof(Server), Remote);
    }
    StringCchPrintfW(Text, _countof(Text), Format, Server);
    MessageBoxW(hDlg, Text, Caption, MB_OK | MB_ICONWARNING);
}

/* ---- Browse: the computers and what they share ---- */

static DWORD
ReadNames(JOB *Job, LPNETRESOURCEW Where)
{
    DWORD Size = 0x8000, Count, Error, i;
    LPNETRESOURCEW Found;
    HANDLE hEnum;

    Error = WNetOpenEnumW(RESOURCE_GLOBALNET, RESOURCETYPE_DISK, 0, Where, &hEnum);
    if (Error != WN_SUCCESS)
        return Error;
    Found = HeapAlloc(GetProcessHeap(), 0, Size);
    while (Found)
    {
        DWORD Bytes = Size;

        Count = (DWORD)-1;
        if (WNetEnumResourceW(hEnum, &Count, Found, &Bytes) != WN_SUCCESS)
            break;
        for (i = 0; i < Count && Job->Count < 256; ++i)
        {
            /* Networks first, their computers inside */
            if (!Where && (Found[i].dwUsage & RESOURCEUSAGE_CONTAINER) &&
                Found[i].dwDisplayType != RESOURCEDISPLAYTYPE_SERVER)
            {
                ReadNames(Job, &Found[i]);
                continue;
            }
            if (!Found[i].lpRemoteName)
                continue;
            StringCchCopyW(Job->Names[Job->Count++], MAX_PATH, Found[i].lpRemoteName);
        }
    }
    if (Found)
        HeapFree(GetProcessHeap(), 0, Found);
    WNetCloseEnum(hEnum);
    return WN_SUCCESS;
}

static DWORD WINAPI
BrowseThread(LPVOID Param)
{
    NETRESOURCEW Server = { 0 };
    JOB *Job = Param;

    Job->Names = HeapAlloc(GetProcessHeap(), 0, 256 * sizeof(*Job->Names));
    if (!Job->Names)
    {
        Job->Error = WN_OUT_OF_MEMORY;
    }
    else if (!Job->Remote[0])
    {
        Job->Error = ReadNames(Job, NULL);
    }
    else
    {
        Server.dwScope = RESOURCE_GLOBALNET;
        Server.dwType = RESOURCETYPE_DISK;
        Server.dwDisplayType = RESOURCEDISPLAYTYPE_SERVER;
        Server.dwUsage = RESOURCEUSAGE_CONTAINER;
        Server.lpRemoteName = Job->Remote;
        /* Asks for the name and password if that computer wants one */
        Server.dwType = RESOURCETYPE_ANY;
        Job->Error = WNetAddConnection3W(Job->hDlg, &Server, NULL, NULL, CONNECT_INTERACTIVE);
        Server.dwType = RESOURCETYPE_DISK;
        if (Job->Error == WN_SUCCESS)
            Job->Error = ReadNames(Job, &Server);
    }
    FinishJob(Job);
    return 0;
}

static VOID
Browse(HWND hDlg, HTREEITEM Item, PCWSTR Remote)
{
    JOB *Job = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Job));

    if (!Job)
        return;
    Job->hDlg = hDlg;
    Job->Item = Item;
    StringCchCopyW(Job->Remote, _countof(Job->Remote), Remote);
    StartJob(BrowseThread, Job);
}

/* lParam of an item: 0 = just a note, 1 = computer, 2 = computer that was asked, 3 = folder */
static HTREEITEM
AddItem(HWND hTree, HTREEITEM Parent, PCWSTR Text, LPARAM Kind)
{
    TVINSERTSTRUCTW Insert = { 0 };

    Insert.hParent = Parent;
    Insert.hInsertAfter = Kind ? TVI_SORT : TVI_LAST;
    Insert.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
    Insert.item.pszText = (PWSTR)Text;
    Insert.item.lParam = Kind;
    Insert.item.cChildren = Kind == 1;
    Insert.item.iImage = Insert.item.iSelectedImage = Kind == 1 ? 0 : Kind == 3 ? 1 : 2;
    return TreeView_InsertItem(hTree, &Insert);
}

static LPARAM
ReadItem(HWND hTree, HTREEITEM hItem, PWSTR Text, INT Count)
{
    TVITEMW Item = { TVIF_TEXT | TVIF_PARAM };

    Text[0] = 0;
    Item.hItem = hItem;
    Item.pszText = Text;
    Item.cchTextMax = Count;
    return hItem && TreeView_GetItem(hTree, &Item) ? Item.lParam : 0;
}

static VOID
RemoveChildren(HWND hTree, HTREEITEM Parent)
{
    HTREEITEM Child;

    while ((Child = TreeView_GetChild(hTree, Parent)))
        TreeView_DeleteItem(hTree, Child);
}

static VOID
AddNote(HWND hTree, HTREEITEM Parent, UINT Id)
{
    WCHAR Text[200];

    LoadStringW(hInstance, Id, Text, _countof(Text));
    AddItem(hTree, Parent, Text, 0);
}

static BOOL
ChosenFolder(HWND hDlg, PWSTR Remote, INT Count)
{
    HWND hTree = GetDlgItem(hDlg, IDC_BROWSE_TREE);
    HTREEITEM Item = TreeView_GetSelection(hTree);
    WCHAR Server[MAX_PATH], Share[MAX_PATH];

    if (ReadItem(hTree, Item, Share, _countof(Share)) != 3)
        return FALSE;
    ReadItem(hTree, TreeView_GetParent(hTree, Item), Server, _countof(Server));
    return SUCCEEDED(StringCchPrintfW(Remote, Count, L"\\\\%s\\%s", Server, Share));
}

static INT_PTR CALLBACK
BrowseProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    HWND hTree = GetDlgItem(hDlg, IDC_BROWSE_TREE);
    WCHAR Text[MAX_PATH + 2];
    DWORD i;

    switch (Msg)
    {
        case WM_INITDIALOG:
        {
            INT cx = GetSystemMetrics(SM_CXSMICON), cy = GetSystemMetrics(SM_CYSMICON);
            /* My Computer, a shared folder, nothing */
            static const INT Icons[] = { 16, 10 };
            HIMAGELIST hImages = ImageList_Create(cx, cy, ILC_COLOR32 | ILC_MASK, 3, 0);
            HMODULE hShell32 = GetModuleHandleW(L"shell32.dll");

            for (i = 0; i < _countof(Icons); ++i)
            {
                HICON hIcon = LoadImageW(hShell32, MAKEINTRESOURCEW(Icons[i]), IMAGE_ICON, cx, cy, 0);
                ImageList_AddIcon(hImages, hIcon);
                DestroyIcon(hIcon);
            }
            TreeView_SetImageList(hTree, hImages, TVSIL_NORMAL);
            SetWindowLongPtrW(hDlg, DWLP_USER, lParam);
            EnableWindow(GetDlgItem(hDlg, IDOK), FALSE);
            AddNote(hTree, TVI_ROOT, IDS_MAP_LOOKING);
            Browse(hDlg, NULL, L"");
            return TRUE;
        }

        case WM_JOB_DONE:
        {
            JOB *Job = (JOB *)lParam;
            HTREEITEM Parent = Job->Item ? Job->Item : TVI_ROOT;

            if (Job->Item)
                RemoveChildren(hTree, Parent);
            else
                TreeView_DeleteAllItems(hTree);
            for (i = 0; i < Job->Count; ++i)
            {
                PCWSTR Name = Job->Names[i] + (Job->Item ? lstrlenW(Job->Remote) + 1 : 2);
                AddItem(hTree, Parent, Name, Job->Item ? 3 : 1);
            }
            if (!Job->Item && Job->Count)
            {
                TreeView_SelectItem(hTree, TreeView_GetRoot(hTree));
                SetFocus(hTree);
            }
            if (!Job->Count)
                AddNote(hTree, Parent, Job->Item ? IDS_MAP_NOSHARES : IDS_MAP_NOSERVERS);
            if (Job->Item)
            {
                TreeView_Expand(hTree, Parent, TVE_EXPAND);
                if (Job->Error != WN_SUCCESS)
                {
                    /* Another click asks again */
                    TVITEMW Item = { TVIF_PARAM | TVIF_CHILDREN };
                    RemoveChildren(hTree, Parent);
                    Item.hItem = Parent;
                    Item.lParam = 1;
                    Item.cChildren = 1;
                    TreeView_SetItem(hTree, &Item);
                    ShowError(hDlg, Job->Error, Job->Remote);
                }
            }
            FreeJob(Job);
            return TRUE;
        }

        case WM_NOTIFY:
        {
            LPNMTREEVIEWW Tree = (LPNMTREEVIEWW)lParam;

            if (Tree->hdr.idFrom != IDC_BROWSE_TREE)
                break;
            if (Tree->hdr.code == TVN_ITEMEXPANDINGW && Tree->action == TVE_EXPAND &&
                ReadItem(hTree, Tree->itemNew.hItem, Text + 2, MAX_PATH) == 1)
            {
                TVITEMW Item = { TVIF_PARAM };

                Item.hItem = Tree->itemNew.hItem;
                Item.lParam = 2;
                TreeView_SetItem(hTree, &Item);
                Text[0] = Text[1] = L'\\';
                AddNote(hTree, Item.hItem, IDS_MAP_LOOKING);
                Browse(hDlg, Item.hItem, Text);
            }
            else if (Tree->hdr.code == TVN_SELCHANGEDW)
            {
                EnableWindow(GetDlgItem(hDlg, IDOK), ChosenFolder(hDlg, Text, _countof(Text)));
            }
            else if (Tree->hdr.code == NM_DBLCLK && IsWindowEnabled(GetDlgItem(hDlg, IDOK)))
            {
                PostMessageW(hDlg, WM_COMMAND, IDOK, 0);
            }
            break;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK)
            {
                if (ChosenFolder(hDlg, (PWSTR)GetWindowLongPtrW(hDlg, DWLP_USER), MAX_PATH * 2))
                    EndDialog(hDlg, IDOK);
                return TRUE;
            }
            if (LOWORD(wParam) == IDCANCEL)
            {
                EndDialog(hDlg, IDCANCEL);
                return TRUE;
            }
            break;

        case WM_DESTROY:
            ImageList_Destroy(TreeView_SetImageList(hTree, NULL, TVSIL_NORMAL));
            break;
    }
    return FALSE;
}

/* ---- the window itself ---- */

static DWORD WINAPI
ConnectThread(LPVOID Param)
{
    NETRESOURCEW Resource = { 0 };
    JOB *Job = Param;

    Resource.dwType = RESOURCETYPE_DISK;
    Resource.lpRemoteName = Job->Remote;
    Resource.lpLocalName = Job->Local[0] ? Job->Local : NULL;
    Job->Error = WNetAddConnection3W(Job->hDlg, &Resource, NULL, NULL, Job->Flags);
    FinishJob(Job);
    return 0;
}

static VOID
SetBusy(HWND hDlg, MAPDATA *Data, BOOL Busy)
{
    static const INT Controls[] = { IDC_MAP_DRIVE, IDC_MAP_FOLDER, IDC_MAP_BROWSE, IDC_MAP_RECONNECT,
                                    IDC_MAP_OTHERUSER, IDOK };
    WCHAR Text[200] = L"";
    UINT i;

    Data->Busy = Busy;
    for (i = 0; i < _countof(Controls); ++i)
        EnableWindow(GetDlgItem(hDlg, Controls[i]), !Busy);
    if (Busy)
        LoadStringW(hInstance, IDS_MAP_CONNECTING, Text, _countof(Text));
    SetDlgItemTextW(hDlg, IDC_MAP_STATUS, Text);
}

static VOID
FillLetters(HWND hCombo)
{
    WCHAR Letter[] = L"Z:", Text[MAX_PATH * 2 + 8], Remote[MAX_PATH * 2], Device[MAX_PATH];
    INT Item, Chosen = -1;
    DWORD Count;

    for (; Letter[0] >= L'D'; --Letter[0])
    {
        Count = _countof(Remote);
        if (WNetGetConnectionW(Letter, Remote, &Count) == WN_SUCCESS)
        {
            StringCchPrintfW(Text, _countof(Text), L"%s  %s", Letter, Remote);
            Item = (INT)SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)Text);
        }
        else if (!QueryDosDeviceW(Letter, Device, _countof(Device)) && GetLastError() == ERROR_FILE_NOT_FOUND)
        {
            Item = (INT)SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)Letter);
            if (Chosen < 0)
                Chosen = Item;
        }
    }
    LoadStringW(hInstance, IDS_MAP_NOLETTER, Text, _countof(Text));
    Item = (INT)SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)Text);
    SendMessageW(hCombo, CB_SETCURSEL, Chosen < 0 ? Item : Chosen, 0);
}

/* What was typed last time, newest first: the same list as the Run window keeps */
static const WCHAR MruKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Map Network Drive MRU";

static VOID
LoadHistory(HWND hCombo)
{
    WCHAR Order[27] = L"", Name[2] = L"", Path[MAX_PATH * 2];
    DWORD Size = sizeof(Order) - sizeof(WCHAR), i;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, MruKey, 0, KEY_READ, &hKey))
        return;
    RegQueryValueExW(hKey, L"MRUList", NULL, NULL, (LPBYTE)Order, &Size);
    for (i = 0; Order[i]; ++i)
    {
        Name[0] = Order[i];
        Size = sizeof(Path) - sizeof(WCHAR);
        ZeroMemory(Path, sizeof(Path));
        if (!RegQueryValueExW(hKey, Name, NULL, NULL, (LPBYTE)Path, &Size) && Path[0])
            SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)Path);
    }
    RegCloseKey(hKey);
}

static VOID
SaveHistory(PCWSTR Remote)
{
    WCHAR Order[27] = L"", New[27], Name[2] = L"", Path[MAX_PATH * 2];
    DWORD Size = sizeof(Order) - sizeof(WCHAR), i, n = 1;
    WCHAR Letter = 0;
    HKEY hKey;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, MruKey, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &hKey, NULL))
        return;
    RegQueryValueExW(hKey, L"MRUList", NULL, NULL, (LPBYTE)Order, &Size);
    for (i = 0; Order[i] && !Letter; ++i)
    {
        Name[0] = Order[i];
        Size = sizeof(Path) - sizeof(WCHAR);
        ZeroMemory(Path, sizeof(Path));
        if (!RegQueryValueExW(hKey, Name, NULL, NULL, (LPBYTE)Path, &Size) && !lstrcmpiW(Path, Remote))
            Letter = Order[i];
    }
    if (!Letter)
        Letter = i < 10 ? (WCHAR)(L'a' + i) : Order[i - 1];
    New[0] = Letter;
    for (i = 0; Order[i]; ++i)
    {
        if (Order[i] != Letter)
            New[n++] = Order[i];
    }
    New[n] = 0;
    Name[0] = Letter;
    RegSetValueExW(hKey, Name, 0, REG_SZ, (const BYTE *)Remote, (lstrlenW(Remote) + 1) * sizeof(WCHAR));
    RegSetValueExW(hKey, L"MRUList", 0, REG_SZ, (const BYTE *)New, (n + 1) * sizeof(WCHAR));
    RegCloseKey(hKey);
}

static VOID
Finish(HWND hDlg, MAPDATA *Data)
{
    WCHAR Text[MAX_PATH * 2 + 8], *Start, *p;
    JOB *Job;
    INT Length;

    Job = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Job));
    if (!Job)
        return;
    GetDlgItemTextW(hDlg, IDC_MAP_FOLDER, Text, MAX_PATH);
    for (p = Text; *p; ++p)
    {
        if (*p == L'/')         /* people with a Linux server may type //server/share */
            *p = L'\\';
    }
    for (Start = Text; *Start == L' '; ++Start)
        ;
    Length = lstrlenW(Start);
    while (Length > 2 && (Start[Length - 1] == L' ' || Start[Length - 1] == L'\\'))
        Start[--Length] = 0;
    if (!_wcsnicmp(Start, L"smb:", 4))
        Start += 4;
    p = Start[0] == L'\\' && Start[1] == L'\\' ? wcschr(Start + 2, L'\\') : NULL;
    if (!p || p == Start + 2 || !p[1])
    {
        WCHAR Hint[300], Caption[100];

        LoadStringW(hInstance, IDS_MAP_CAPTION, Caption, _countof(Caption));
        LoadStringW(hInstance, IDS_MAP_BADNAME, Hint, _countof(Hint));
        MessageBoxW(hDlg, Hint, Caption, MB_OK | MB_ICONINFORMATION);
        HeapFree(GetProcessHeap(), 0, Job);
        SetFocus(GetDlgItem(hDlg, IDC_MAP_FOLDER));
        return;
    }
    Job->hDlg = hDlg;
    StringCchCopyW(Job->Remote, _countof(Job->Remote), Start);
    GetDlgItemTextW(hDlg, IDC_MAP_DRIVE, Text, _countof(Text));
    if (Text[0] && Text[1] == L':')
    {
        Job->Local[0] = Text[0];
        Job->Local[1] = L':';
        if (Text[2])
        {
            WCHAR Question[300], Caption[100];

            /* The letter is in use, like in XP it can be taken over */
            LoadStringW(hInstance, IDS_MAP_CAPTION, Caption, _countof(Caption));
            LoadStringW(hInstance, IDS_MAP_REPLACE, Question, _countof(Question));
            if (MessageBoxW(hDlg, Question, Caption, MB_YESNO | MB_ICONQUESTION) != IDYES ||
                WNetCancelConnection2W(Job->Local, CONNECT_UPDATE_PROFILE, FALSE) != WN_SUCCESS)
            {
                HeapFree(GetProcessHeap(), 0, Job);
                return;
            }
        }
    }
    Job->Flags = CONNECT_INTERACTIVE;
    if (IsDlgButtonChecked(hDlg, IDC_MAP_RECONNECT) && Job->Local[0])
        Job->Flags |= CONNECT_UPDATE_PROFILE;
    if (IsDlgButtonChecked(hDlg, IDC_MAP_OTHERUSER))
        Job->Flags |= CONNECT_PROMPT;
    SetBusy(hDlg, Data, TRUE);
    if (!StartJob(ConnectThread, Job))
        SetBusy(hDlg, Data, FALSE);
}

static INT_PTR CALLBACK
MapProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    MAPDATA *Data = (MAPDATA *)GetWindowLongPtrW(hDlg, DWLP_USER);

    switch (Msg)
    {
        case WM_INITDIALOG:
        {
            HICON hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_DISCONNECT_NET_DRIVES));
            LPNETRESOURCEW Resource;

            Data = (MAPDATA *)lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, lParam);
            Resource = Data->Connect ? Data->Connect->lpConnRes : NULL;
            SendMessageW(hDlg, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
            SendMessageW(hDlg, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);
            SendDlgItemMessageW(hDlg, IDC_MAP_FOLDER, CB_LIMITTEXT, MAX_PATH - 1, 0);
            FillLetters(GetDlgItem(hDlg, IDC_MAP_DRIVE));
            LoadHistory(GetDlgItem(hDlg, IDC_MAP_FOLDER));
            if (Resource && Resource->lpRemoteName && Resource->lpRemoteName[0])
            {
                SetDlgItemTextW(hDlg, IDC_MAP_FOLDER, Resource->lpRemoteName);
                if (Data->Connect->dwFlags & CONNDLG_RO_PATH)
                {
                    EnableWindow(GetDlgItem(hDlg, IDC_MAP_FOLDER), FALSE);
                    EnableWindow(GetDlgItem(hDlg, IDC_MAP_BROWSE), FALSE);
                }
            }
            CheckDlgButton(hDlg, IDC_MAP_RECONNECT,
                           Data->Connect && (Data->Connect->dwFlags & CONNDLG_NOT_PERSIST) ? BST_UNCHECKED
                                                                                           : BST_CHECKED);
            if (Data->Connect && (Data->Connect->dwFlags & CONNDLG_HIDE_BOX))
                ShowWindow(GetDlgItem(hDlg, IDC_MAP_RECONNECT), SW_HIDE);
            SetFocus(GetDlgItem(hDlg, IDC_MAP_FOLDER));
            return FALSE;
        }

        case WM_JOB_DONE:
        {
            JOB *Job = (JOB *)lParam;

            SetBusy(hDlg, Data, FALSE);
            if (Job->Error == WN_SUCCESS)
            {
                SaveHistory(Job->Remote);
                if (Job->Local[0])
                {
                    WCHAR Root[4] = { Job->Local[0], L':', L'\\', 0 };

                    if (Data->Connect)
                        Data->Connect->dwDevNum = Job->Local[0] - L'A' + 1;
                    SHChangeNotify(SHCNE_DRIVEADD, SHCNF_PATHW, Root, NULL);
                    StringCchCopyW(Data->Remote, _countof(Data->Remote), Root);
                }
                else
                {
                    if (Data->Connect)
                        Data->Connect->dwDevNum = (DWORD)-1;
                    StringCchCopyW(Data->Remote, _countof(Data->Remote), Job->Remote);
                }
                EndDialog(hDlg, IDOK);
            }
            else
            {
                ShowError(hDlg, Job->Error, Job->Remote);
                SetFocus(GetDlgItem(hDlg, IDC_MAP_FOLDER));
            }
            FreeJob(Job);
            return TRUE;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_MAP_BROWSE:
                    if (DialogBoxParamW(hInstance, MAKEINTRESOURCEW(IDD_MAP_BROWSE), hDlg, BrowseProc,
                                        (LPARAM)Data->Remote) == IDOK)
                        SetDlgItemTextW(hDlg, IDC_MAP_FOLDER, Data->Remote);
                    return TRUE;

                case IDOK:
                    if (!Data->Busy)
                        Finish(hDlg, Data);
                    return TRUE;

                case IDCANCEL:
                    /* A connection on its way finishes by itself in the thread */
                    EndDialog(hDlg, IDCANCEL);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

/* Called by WNetConnectionDialog1W. Connect may be NULL. Open: show the new drive afterwards. */
DWORD WINAPI
SHMapNetDrive(HWND hWnd, LPCONNECTDLGSTRUCTW Connect, BOOL Open)
{
    MAPDATA Data = { Connect };
    INT_PTR Result = DialogBoxParamW(hInstance, MAKEINTRESOURCEW(IDD_MAP), hWnd, MapProc, (LPARAM)&Data);

    if (Result == IDCANCEL)
        return (DWORD)-1;
    if (Result != IDOK)
        return GetLastError();
    if (Open)
        ShellExecuteW(hWnd, L"open", Data.Remote, NULL, NULL, SW_SHOWNORMAL);
    return WN_SUCCESS;
}
