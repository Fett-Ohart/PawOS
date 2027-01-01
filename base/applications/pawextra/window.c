/*
 * PROJECT:     PawOS Optional Extras
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window: one switch, what it brings, and where that is from
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "pawextra.h"

#define WM_STEP     (WM_APP + 1)    /* number, count */
#define WM_DONE     (WM_APP + 2)    /* GOT, FETCH */
#define WM_LOOKED   (WM_APP + 3)

#define WIDTH       500
#define HEIGHT      396

enum { ITEM_SWITCH, ITEM_GET, ITEM_FOLDER, ITEM_DETAILS, ITEM_COUNT };

static HWND g_Wnd, g_Edit;
static PAWUI g_Ui;
static INT g_Hot = -1, g_Focus = -1;
static BOOL g_Live, g_CloseAfter, g_OnlyAbout, g_Wanted, g_Admin, g_Looked, g_Busy, g_Restart, g_ShowDetails;
static UINT g_Number, g_Count, g_Message;
static volatile LONG g_Stop;
static WCHAR g_Folder[MAX_PATH];

static PCWSTR Text(UINT Id)
{
    static WCHAR Texts[4][512];
    static UINT Turn;
    PWSTR Out = Texts[Turn++ % 4];

    if (!LoadStringW(NULL, Id, Out, 512))
        *Out = 0;
    return Out;
}

static RECT Box(INT Left, INT Top, INT Right, INT Bottom)
{
    RECT rc;

    SetRect(&rc, PawUi_Scale(&g_Ui, Left), PawUi_Scale(&g_Ui, Top), PawUi_Scale(&g_Ui, Right), PawUi_Scale(&g_Ui, Bottom));
    return rc;
}

static RECT Place(INT Item)
{
    switch (Item)
    {
        case ITEM_SWITCH:   return Box(444, 92, 480, 112);
        case ITEM_GET:      return Box(20, 350, 140, 380);
        case ITEM_FOLDER:   return Box(150, 350, 280, 380);
        default:            return Box(350, 350, 480, 380);
    }
}

static BOOL Enabled(INT Item)
{
    switch (Item)
    {
        case ITEM_SWITCH:   return !g_ShowDetails && g_Admin && !g_Busy;
        case ITEM_GET:      return !g_ShowDetails && g_Admin && !g_Busy && g_Looked && List_Missing();
        case ITEM_FOLDER:   return !g_ShowDetails && g_Admin && !g_Busy && g_Looked && List_Missing();
        default:            return TRUE;
    }
}

static VOID Refresh(VOID)
{
    InvalidateRect(g_Wnd, NULL, FALSE);
}

/********************** The work, beside the window **********************/

static VOID Step(PVOID Context, UINT Number, UINT Count)
{
    PostMessageW(g_Wnd, WM_STEP, Number, Count);
}

static DWORD WINAPI FetchThread(PVOID Param)
{
    FETCH *Fetch = Param;

    PostMessageW(g_Wnd, WM_DONE, Fetch_Run(Fetch), (LPARAM)Fetch);
    return 0;
}

static DWORD WINAPI LookThread(PVOID Param)
{
    List_Look();
    PostMessageW(g_Wnd, WM_LOOKED, 0, 0);
    return 0;
}

static VOID Start(PCWSTR Folder)
{
    FETCH *Fetch = calloc(1, sizeof(FETCH));
    HANDLE Thread;

    if (!Fetch || g_Busy)
    {
        free(Fetch);
        return;
    }
    if (Folder)
        StringCchCopyW(g_Folder, _countof(g_Folder), Folder);
    Fetch->Folder = Folder ? g_Folder : NULL;
    Fetch->Step = Step;
    Fetch->Stop = &g_Stop;
    g_Message = 0;
    g_Number = 0;
    Thread = CreateThread(NULL, 0, FetchThread, Fetch, 0, NULL);
    g_Busy = Thread != NULL;
    if (Thread)
        CloseHandle(Thread);
    else
        free(Fetch);
    Refresh();
}

static VOID SwitchTo(BOOL On)
{
    if (!Wanted_Set(On))
        return;
    g_Wanted = On;
    g_Message = 0;
    if (On)
        Start(NULL);
    else
        Fetch_Remove();
    Refresh();
}

/********************** What it shows **********************/

static VOID ShowDetails(BOOL Show)
{
    static BOOL Filled;
    const SIZE_T Room = 1 << 20;
    PWSTR All, Licence;
    WCHAR Url[600], Name[MAX_PATH], Kind[100];
    HRSRC Resource;
    UINT i, Id;

    g_ShowDetails = Show;
    if (Show && !Filled)
    {
        All = calloc(Room, sizeof(WCHAR));
        for (i = 0; All && i < g_ExtraCount; i++)
        {
            if (!g_Extras[i].Needed)
                continue;
            MultiByteToWideChar(CP_UTF8, 0, g_Extras[i].Target, -1, Name, _countof(Name));
            MultiByteToWideChar(CP_UTF8, 0, g_Extras[i].Url, -1, Url, _countof(Url));
            MultiByteToWideChar(CP_UTF8, 0, g_Extras[i].Licence, -1, Kind, _countof(Kind));
            StringCchPrintfW(All + wcslen(All), Room - wcslen(All), Text(IDS_DETAIL_FILE), Name, Url, Kind);
            StringCchCatW(All, Room, L"\r\n");
        }
        for (Id = IDR_LICENCES; All && (Resource = FindResourceW(NULL, MAKEINTRESOURCEW(Id), RT_RCDATA)); Id++)
        {
            PCSTR From = LockResource(LoadResource(NULL, Resource));
            INT Size = SizeofResource(NULL, Resource), k;
            PWSTR Wide = calloc(Size + 1, sizeof(WCHAR));

            /* An edit control wants both characters at the end of a line */
            StringCchCatW(All, Room, L"\r\n");
            Licence = All + wcslen(All);
            Size = Wide ? MultiByteToWideChar(CP_UTF8, 0, From, Size, Wide, Size) : 0;
            for (k = 0; k < Size && Licence < All + Room - 2; k++)
            {
                if (Wide[k] == L'\r')
                    continue;
                if (Wide[k] == L'\n')
                    *Licence++ = L'\r';
                *Licence++ = Wide[k];
            }
            free(Wide);
        }
        if (All)
            SetWindowTextW(g_Edit, All);
        free(All);
        Filled = TRUE;
    }
    ShowWindow(g_Edit, Show ? SW_SHOW : SW_HIDE);
    SetFocus(Show ? g_Edit : g_Wnd);
    Refresh();
}

static VOID PaintPart(HDC hdc, INT *Top, PCWSTR Name, PCWSTR About, BOOL Listed, BOOL Needed, BOOL Here)
{
    RECT rc;

    if (!Listed)
        return;
    rc = Box(20, *Top, 360, *Top + 20);
    PawUi_Text(&g_Ui, hdc, g_Ui.Bold, g_Ui.Text, Name, &rc, 0);
    rc = Box(360, *Top, 480, *Top + 20);
    if (g_Looked)
        PawUi_Text(&g_Ui, hdc, g_Ui.Bold, Needed && Here ? g_Ui.Accent : g_Ui.Dim,
                   Text(!Needed ? IDS_NOT_NEEDED : Here ? IDS_READY : IDS_MISSING), &rc, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
    rc = Box(20, *Top + 19, 480, *Top + 37);
    PawUi_Text(&g_Ui, hdc, g_Ui.Font, g_Ui.Dim, About, &rc, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    *Top += 44;
}

static VOID Paint(HDC hdc, const RECT *Client)
{
    WCHAR Status[600];
    RECT rc;
    BOOL Listed[4] = { 0 }, Needed[4] = { 0 }, Here[4] = { TRUE, TRUE, TRUE, TRUE };
    INT Top = 164, i;

    FillRect(hdc, Client, g_Ui.FaceBrush);
    rc = Box(20, 12, 480, 40);
    PawUi_Text(&g_Ui, hdc, g_Ui.Title, g_Ui.Text, Text(g_ShowDetails ? IDS_DETAILS : IDS_TITLE), &rc, 0);

    if (!g_ShowDetails)
    {
        rc = Box(20, 44, 480, 80);
        PawUi_Text(&g_Ui, hdc, g_Ui.Font, g_Ui.Dim, Text(IDS_WHY), &rc, DT_WORDBREAK);

        rc = Box(20, 86, 430, 104);
        PawUi_Text(&g_Ui, hdc, g_Ui.Bold, g_Ui.Text, Text(IDS_SWITCH), &rc, 0);
        if (g_Busy)
        {
            StringCchPrintfW(Status, _countof(Status), Text(IDS_WORKING), max(g_Number, 1), max(g_Count, 1));
        }
        else
        {
            StringCchCopyW(Status, _countof(Status),
                           Text(g_Live ? IDS_LIVE : !g_Admin ? IDS_NOT_ADMIN : g_Message ? g_Message : !g_Wanted ? IDS_OFF :
                                g_Restart ? IDS_RESTART : !g_Looked ? IDS_SWITCH : List_Missing() ? IDS_SOME_MISSING : IDS_ALL_HERE));
        }
        rc = Box(20, 104, 430, 122);
        if (g_Looked || g_Busy || !g_Admin)
            PawUi_Text(&g_Ui, hdc, g_Ui.Font, g_Ui.Dim, Status, &rc, 0);
        rc = Place(ITEM_SWITCH);
        PawUi_Switch(&g_Ui, hdc, &rc, (g_Wanted ? PAWUI_CHOSEN : 0) | (g_Hot == ITEM_SWITCH ? PAWUI_HOT : 0) |
                     (g_Focus == ITEM_SWITCH ? PAWUI_FOCUS : 0) | (Enabled(ITEM_SWITCH) ? 0 : PAWUI_DISABLED));

        rc = Box(20, 136, 480, 156);
        PawUi_Heading(&g_Ui, hdc, &rc, Text(IDS_WHAT));
        for (i = 0; i < (INT)g_ExtraCount; i++)
        {
            const EXTRA *Extra = &g_Extras[i];
            INT Row = Extra->Part == PART_PICTURES ? 0 : Extra->Part == PART_WIFI ? 3 : strstr(Extra->Target, "264") ? 1 : 2;

            Listed[Row] = TRUE;
            Needed[Row] |= Extra->Needed;
            if (Extra->Needed && !Extra->Here)
                Here[Row] = FALSE;
            /* AVIF pictures use the same one */
            if (!strcmp(Extra->Target, "dav1d.dll") && !Extra->Here)
                Here[0] = FALSE;
        }
        PaintPart(hdc, &Top, Text(IDS_PICTURES), Text(IDS_PICTURES_TEXT), Listed[0], Needed[0], Here[0]);
        PaintPart(hdc, &Top, Text(IDS_VIDEO), Text(IDS_VIDEO_TEXT), Listed[1], Needed[1], Here[1]);
        PaintPart(hdc, &Top, Text(IDS_WEBVIDEO), Text(IDS_WEBVIDEO_TEXT), Listed[2], Needed[2], Here[2]);
        PaintPart(hdc, &Top, Text(IDS_WIFI), Text(IDS_WIFI_TEXT), Listed[3], Needed[3], Here[3]);
    }

    for (i = ITEM_GET; i < ITEM_COUNT; i++)
    {
        if (g_ShowDetails && i != ITEM_DETAILS)
            continue;
        rc = Place(i);
        PawUi_Button(&g_Ui, hdc, &rc, Text(i == ITEM_GET ? IDS_GET : i == ITEM_FOLDER ? IDS_FOLDER : g_OnlyAbout ? IDS_CLOSE : g_ShowDetails ? IDS_BACK : IDS_DETAILS),
                     i == ITEM_GET ? PAWUI_DO : PAWUI_PLAIN,
                     (g_Hot == i ? PAWUI_HOT : 0) | (g_Focus == i ? PAWUI_FOCUS : 0) | (Enabled(i) ? 0 : PAWUI_DISABLED));
    }
}

/********************** What it does **********************/

static VOID PickFolder(VOID)
{
    WCHAR Path[MAX_PATH], Below[MAX_PATH];
    BROWSEINFOW Info = { g_Wnd, NULL, Path, Text(IDS_PICK_FOLDER), BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE };
    LPITEMIDLIST Item = SHBrowseForFolderW(&Info);

    if (!Item)
        return;
    if (SHGetPathFromIDListW(Item, Path))
    {
        /* Whoever picks the stick itself means the folder on it */
        if (PathCombineW(Below, Path, L"PawOS Extras") && PathIsDirectoryW(Below))
            StringCchCopyW(Path, _countof(Path), Below);
        Start(Path);
    }
    CoTaskMemFree(Item);
}

static VOID Click(INT Item)
{
    if (Item < 0 || !Enabled(Item))
        return;
    switch (Item)
    {
        case ITEM_SWITCH:
            SwitchTo(!g_Wanted);
            break;
        case ITEM_GET:
            SwitchTo(TRUE);
            break;
        case ITEM_FOLDER:
            PickFolder();
            break;
        case ITEM_DETAILS:
            if (g_OnlyAbout)
                PostMessageW(g_Wnd, WM_CLOSE, 0, 0);
            else
                ShowDetails(!g_ShowDetails);
            break;
    }
}

static VOID LoadLook(HWND hWnd)
{
    RECT rc;

    PawUi_Load(&g_Ui, hWnd);
    rc = Box(20, 48, 480, 338);
    MoveWindow(g_Edit, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, TRUE);
    SendMessageW(g_Edit, WM_SETFONT, (WPARAM)g_Ui.Font, TRUE);
    InvalidateRect(hWnd, NULL, FALSE);
}

static INT ItemAt(LPARAM lParam)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    INT i;

    for (i = 0; i < ITEM_COUNT; i++)
    {
        RECT rc = Place(i);
        if (PtInRect(&rc, pt) && Enabled(i))
            return i;
    }
    return -1;
}

static LRESULT CALLBACK WndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    INT i;

    switch (Msg)
    {
        case WM_CREATE:
            g_Wnd = hWnd;
            g_Edit = CreateWindowExW(0, L"EDIT", NULL, WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                     0, 0, 0, 0, hWnd, NULL, ((LPCREATESTRUCTW)lParam)->hInstance, NULL);
            SendMessageW(g_Edit, EM_SETLIMITTEXT, 0, 0);
            LoadLook(hWnd);
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            LoadLook(hWnd);
            break;

        case WM_CTLCOLORSTATIC:
            return (LRESULT)PawUi_CtlColor(&g_Ui, (HDC)wParam);

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            RECT rc;
            HDC hdc = BeginPaint(hWnd, &ps), hdcMem = CreateCompatibleDC(hdc);
            HBITMAP hBitmap;
            HGDIOBJ hOld;

            GetClientRect(hWnd, &rc);
            hBitmap = CreateCompatibleBitmap(hdc, max(1, rc.right), max(1, rc.bottom));
            hOld = SelectObject(hdcMem, hBitmap);
            Paint(hdcMem, &rc);
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, hdcMem, 0, 0, SRCCOPY);
            SelectObject(hdcMem, hOld);
            DeleteObject(hBitmap);
            DeleteDC(hdcMem);
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
            i = -1;
            if (Msg == WM_MOUSEMOVE)
            {
                TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hWnd, 0 };
                TrackMouseEvent(&Track);
                i = ItemAt(lParam);
            }
            if (i != g_Hot)
            {
                g_Hot = i;
                Refresh();
            }
            return 0;

        case WM_LBUTTONUP:
            g_Focus = -1;
            Click(ItemAt(lParam));
            return 0;

        case WM_STEP:
            g_Number = (UINT)wParam;
            g_Count = (UINT)lParam;
            Refresh();
            return 0;

        case WM_LOOKED:
            g_Looked = TRUE;
            Refresh();
            return 0;

        case WM_DONE:
        {
            FETCH *Fetch = (FETCH *)lParam;

            g_Busy = FALSE;
            g_Looked = TRUE;
            g_Restart |= Fetch->NewWifi;
            g_Message = wParam == GOT_OFFLINE ? IDS_OFFLINE : wParam == GOT_BROKEN ? IDS_BROKEN : wParam == GOT_NO_ROOM ? IDS_DISK :
                        wParam == GOT_NOTHING ? IDS_NOTHING_THERE : Fetch->Folder && !Fetch->NewWifi ? IDS_TAKEN : 0;
            free(Fetch);
            Refresh();
            /* The program that asked waits for this one to end, and then opens the picture or the video */
            if (g_CloseAfter && wParam == GOT_ALL && !g_Restart)
                SetTimer(hWnd, 1, 1500, NULL);
            return 0;
        }

        case WM_TIMER:
            KillTimer(hWnd, 1);
            if (!g_Busy)
                PostMessageW(hWnd, WM_CLOSE, 0, 0);
            return 0;

        case WM_CLOSE:
            /* What is wanted and still missing goes on without the window */
            if (g_Wanted && g_Admin && !g_OnlyAbout && (g_Busy || (g_Looked && List_Missing())))
            {
                WCHAR Path[MAX_PATH];
                GetModuleFileNameW(NULL, Path, _countof(Path));
                ShellExecuteW(NULL, NULL, Path, L"/quiet", NULL, SW_HIDE);
            }
            InterlockedExchange(&g_Stop, 1);
            break;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

/* The keyboard: Tab, Space, Enter, Escape */
static BOOL Key(const MSG *Msg)
{
    INT i;

    if (Msg->message != WM_KEYDOWN)
        return FALSE;
    switch (Msg->wParam)
    {
        case VK_TAB:
            for (i = 0; i < ITEM_COUNT; i++)
            {
                g_Focus = (g_Focus + (GetKeyState(VK_SHIFT) < 0 ? ITEM_COUNT + (g_Focus < 0) - 1 : 1)) % ITEM_COUNT;
                if (Enabled(g_Focus))
                    break;
            }
            Refresh();
            return TRUE;
        case VK_SPACE:
        case VK_RETURN:
            Click(g_Focus);
            return TRUE;
        case VK_ESCAPE:
            if (g_ShowDetails && !g_OnlyAbout)
                ShowDetails(FALSE);
            else
                SendMessageW(g_Wnd, WM_CLOSE, 0, 0);
            return TRUE;
    }
    return FALSE;
}

static BOOL IsLive(VOID)
{
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\MiniNT", 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(Key);
    return TRUE;
}

INT Window_Run(HINSTANCE Instance, INT Show, BOOL StartNow, BOOL OnlyAbout)
{
    static const WCHAR ClassName[] = L"PawExtraWindow";
    const DWORD Style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    WNDCLASSW Class = { 0 };
    PAWUI Ui = { 0 };
    RECT rc;
    HWND hWnd = FindWindowW(ClassName, NULL);
    MSG Msg;

    if (hWnd)
    {
        ShowWindow(hWnd, SW_RESTORE);
        SetForegroundWindow(hWnd);
        return 0;
    }
    CoInitialize(NULL);
    g_OnlyAbout = OnlyAbout;
    g_Wanted = Wanted_Get();
    /* Started from the disc or the stick, nothing can be saved */
    g_Live = IsLive();
    g_Admin = !g_Live && IsUserAnAdmin();

    Class.lpfnWndProc = WndProc;
    Class.hInstance = Instance;
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.hIcon = LoadIconW(Instance, MAKEINTRESOURCEW(IDI_MAIN));
    Class.lpszClassName = ClassName;
    RegisterClassW(&Class);

    PawUi_Load(&Ui, NULL);
    SetRect(&rc, 0, 0, PawUi_Scale(&Ui, WIDTH), PawUi_Scale(&Ui, HEIGHT));
    PawUi_Free(&Ui);
    AdjustWindowRect(&rc, Style, FALSE);
    hWnd = CreateWindowW(ClassName, Text(IDS_NAME), Style, (GetSystemMetrics(SM_CXSCREEN) - rc.right + rc.left) / 2,
                         (GetSystemMetrics(SM_CYSCREEN) - rc.bottom + rc.top) / 3, rc.right - rc.left, rc.bottom - rc.top,
                         NULL, NULL, Instance, NULL);
    if (!hWnd)
        return 1;
    ShowWindow(hWnd, Show);
    if (OnlyAbout)
    {
        ShowDetails(TRUE);
    }
    else if (StartNow && g_Admin)
    {
        g_CloseAfter = TRUE;
        SwitchTo(TRUE);
    }
    else
    {
        HANDLE Thread = CreateThread(NULL, 0, LookThread, NULL, 0, NULL);
        if (Thread)
            CloseHandle(Thread);
    }

    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        if (Key(&Msg))
            continue;
        TranslateMessage(&Msg);
        DispatchMessageW(&Msg);
    }
    return 0;
}
