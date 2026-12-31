/*
 * PROJECT:     PawOS AutoPlay
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Asks what to do when a stick, a memory card or a disc goes in
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * autoplay.exe E:          the kit starts it like this (base/applications/pawkit/insert.cpp)
 * autoplay.exe E: /ask     asks even if there is an answer for always
 *
 * Nothing from the stick or disc is ever started by itself. A disc's own program is one of the choices, never the one
 * that is picked already, and "always" doesn't work for it.
 */

#include "precomp.h"

#define CLASS_NAME      L"PawAutoPlay"
#define KEY             L"Software\\Rune Paw\\PawOS\\AutoPlay"
#define WM_BALLOON      (WM_APP + 1)
#define TIMER_THERE     1
#define TIMER_BALLOON   2

/* The numbers are saved in the registry: add new ones at the end */
enum { DO_OPEN, DO_PICTURES, DO_MUSIC, DO_VIDEO, DO_AUDIOCD, DO_NOTHING, DO_PROGRAM, DO_COUNT };

#define CX              420
#define ROW_CY          40
#define TOP_CY          96

static HINSTANCE s_hInstance;
static PAWUI s_Ui;
static HWND s_hwnd, s_hwndList, s_hwndAlways, s_hwndOk, s_hwndCancel;
static WCHAR s_Root[4] = L"?:\\", s_Name[128];
static CLook s_Found;
static HICON s_Icons[DO_COUNT];
static BOOL s_Balloon;
static ULONG s_Count;

static INT S(INT Size)
{
    return PawUi_Scale(&s_Ui, Size);
}

static LPCWSTR Str(UINT Id, WCHAR (&Buffer)[256])
{
    if (!LoadStringW(s_hInstance, Id, Buffer, _countof(Buffer)))
        Buffer[0] = 0;
    return Buffer;
}

/* FALSE: it was taken out. Count changes when something else is put in */
static BOOL IsThere(ULONG *Count)
{
    WCHAR Path[] = { L'\\', L'\\', L'.', L'\\', s_Root[0], L':', 0 };
    HANDLE hDrive = CreateFileW(Path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD Got;
    BOOL There;

    *Count = 0;
    if (hDrive == INVALID_HANDLE_VALUE)
        return FALSE;
    There = DeviceIoControl(hDrive, IOCTL_STORAGE_CHECK_VERIFY2, NULL, 0, Count, sizeof(*Count), &Got, NULL) ||
            (GetLastError() != ERROR_NOT_READY && GetLastError() != ERROR_NO_MEDIA_IN_DRIVE);
    CloseHandle(hDrive);
    return There;
}

static BOOL CanDo(INT What)
{
    switch (What)
    {
        case DO_OPEN: return s_Found.Kind != KIND_AUDIOCD;
        case DO_PICTURES: return s_Found.Picture[0];
        case DO_MUSIC: return s_Found.Music[0];
        case DO_VIDEO: return s_Found.Video[0];
        case DO_AUDIOCD: return s_Found.Track[0];
        case DO_PROGRAM: return s_Found.Program[0];
        case DO_NOTHING: return TRUE;
    }
    return FALSE;
}

static void Do(INT What)
{
    LPCWSTR File = NULL;

    switch (What)
    {
        case DO_OPEN:
            ShellExecuteW(NULL, L"open", L"explorer.exe", s_Root, NULL, SW_SHOWNORMAL);
            return;
        case DO_PICTURES: File = s_Found.Picture; break;
        case DO_MUSIC: File = s_Found.Music; break;
        case DO_VIDEO: File = s_Found.Video; break;
        case DO_AUDIOCD: File = s_Found.Track; break;
        case DO_PROGRAM:
            ShellExecuteW(NULL, L"open", s_Found.Program, s_Found.Arguments, s_Root, SW_SHOWNORMAL);
            return;
    }
    if (File)
        ShellExecuteW(NULL, NULL, File, NULL, NULL, SW_SHOWNORMAL);
}

static void ActionText(INT What, LPWSTR Text, INT Max)
{
    WCHAR Format[256];

    Str(IDS_DO_OPEN + What, Format);
    if (What == DO_PROGRAM)
        StringCchPrintfW(Text, Max, Format, PathFindFileNameW(s_Found.Program));
    else
        lstrcpynW(Text, Format, Max);
}

static void LoadIcons()
{
    static const WCHAR * const Like[DO_COUNT] = { L"folder", L"x.jpg", NULL, L"x.avi" };
    /* Pictures of shell32, by their numbers there: a page of notes, a music CD, "no", a program */
    static const WORD Shell[DO_COUNT] = { 0, 0, 225, 0, 41, 200, 3 };

    for (INT i = 0; i < DO_COUNT; i++)
    {
        SHFILEINFOW Info = { 0 };
        if (Like[i] && SHGetFileInfoW(Like[i], i == DO_OPEN ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &Info,
                                      sizeof(Info), SHGFI_ICON | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES))
            s_Icons[i] = Info.hIcon;
        else if (Shell[i])
            s_Icons[i] = (HICON)LoadImageW(GetModuleHandleW(L"shell32.dll"), MAKEINTRESOURCEW(Shell[i]), IMAGE_ICON,
                                           S(28), S(28), 0);
    }
}

static INT Chosen()
{
    INT Item = ListBox_GetCurSel(s_hwndList);
    return Item < 0 ? -1 : (INT)ListBox_GetItemData(s_hwndList, Item);
}

static void SaveAlways(INT What)
{
    WCHAR Name[16];
    DWORD Value = What;
    StringCchPrintfW(Name, _countof(Name), L"%d", s_Found.Kind);
    SHSetValueW(HKEY_CURRENT_USER, KEY, Name, REG_DWORD, &Value, sizeof(Value));
}

static void ForgetAlways()
{
    WCHAR Name[16];
    StringCchPrintfW(Name, _countof(Name), L"%d", s_Found.Kind);
    SHDeleteValueW(HKEY_CURRENT_USER, KEY, Name);
}

static INT ReadAlways()
{
    WCHAR Name[16];
    DWORD Value, cb = sizeof(Value), Type;
    StringCchPrintfW(Name, _countof(Name), L"%d", s_Found.Kind);
    if (SHGetValueW(HKEY_CURRENT_USER, KEY, Name, &Type, &Value, &cb) != ERROR_SUCCESS || Type != REG_DWORD ||
        Value >= DO_PROGRAM || !CanDo(Value))
        return -1;
    return Value;
}

static void Accept()
{
    INT What = Chosen();

    if (What < 0)
        return;
    ShowWindow(s_hwnd, SW_HIDE);
    if (What != DO_PROGRAM)
    {
        if (Button_GetCheck(s_hwndAlways) == BST_CHECKED)
            SaveAlways(What);
        else
            ForgetAlways();
    }
    Do(What);
    DestroyWindow(s_hwnd);
}

static void Place()
{
    RECT rc;
    INT x = S(20), cyList = ListBox_GetCount(s_hwndList) * S(ROW_CY), y = S(TOP_CY), cx = S(CX);

    ListBox_SetItemHeight(s_hwndList, 0, S(ROW_CY));
    MoveWindow(s_hwndList, x, y, cx - 2 * x, cyList, TRUE);
    y += cyList + S(10);
    MoveWindow(s_hwndAlways, x + S(4), y, cx - 2 * x, S(22), TRUE);
    y += S(34);
    MoveWindow(s_hwndOk, cx - x - S(90) * 2 - S(8), y, S(90), S(30), TRUE);
    MoveWindow(s_hwndCancel, cx - x - S(90), y, S(90), S(30), TRUE);
    SetRect(&rc, 0, 0, cx, y + S(46));
    AdjustWindowRect(&rc, GetWindowLongW(s_hwnd, GWL_STYLE), FALSE);
    SetWindowPos(s_hwnd, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void LoadLook()
{
    PawUi_Load(&s_Ui, s_hwnd);
    SendMessageW(s_hwndList, WM_SETFONT, (WPARAM)s_Ui.Font, TRUE);
    SendMessageW(s_hwndAlways, WM_SETFONT, (WPARAM)s_Ui.Font, TRUE);
}

static void Fill()
{
    static const INT Order[] = { DO_AUDIOCD, DO_PICTURES, DO_MUSIC, DO_VIDEO, DO_OPEN, DO_PROGRAM, DO_NOTHING };
    INT Always = ReadAlways(), Select = 0;
    WCHAR Text[256];

    for (UINT i = 0; i < _countof(Order); i++)
    {
        if (!CanDo(Order[i]))
            continue;
        ActionText(Order[i], Text, _countof(Text));
        INT Item = ListBox_AddString(s_hwndList, Text);
        ListBox_SetItemData(s_hwndList, Item, Order[i]);
        if (Order[i] == Always || (Always < 0 && s_Found.Kind == KIND_MIXED && Order[i] == DO_OPEN))
            Select = Item;
    }
    ListBox_SetCurSel(s_hwndList, Select);
    Button_SetCheck(s_hwndAlways, Always >= 0 ? BST_CHECKED : BST_UNCHECKED);
}

static HWND Child(LPCWSTR Class, UINT Id, UINT Text, DWORD Style)
{
    WCHAR Buffer[256];
    return CreateWindowW(Class, Text ? Str(Text, Buffer) : L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | Style, 0, 0, 0, 0,
                         s_hwnd, (HMENU)(UINT_PTR)Id, s_hInstance, NULL);
}

static void Paint(HDC hdc, const RECT *Client)
{
    PCPAWUI Ui = &s_Ui;
    WCHAR Text[256];
    RECT rc;

    FillRect(hdc, Client, Ui->FaceBrush);
    SetRect(&rc, S(24), S(10), Client->right - S(20), S(38));
    PawUi_Text(Ui, hdc, Ui->Title, Ui->Text, s_Name, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SetRect(&rc, S(24), S(38), Client->right - S(20), S(56));
    PawUi_Text(Ui, hdc, Ui->Font, Ui->Dim, Str(IDS_FOUND_PICTURES + s_Found.Kind, Text), &rc, 0);
    SetRect(&rc, S(24), S(66), Client->right - S(20), S(86));
    PawUi_Heading(Ui, hdc, &rc, Str(IDS_ASK, Text));
}

static void DrawRow(const DRAWITEMSTRUCT *Item)
{
    PCPAWUI Ui = &s_Ui;
    UINT State = Item->itemState & ODS_SELECTED ? PAWUI_CHOSEN : 0;
    RECT rc = Item->rcItem;
    WCHAR Text[256];
    INT What = (INT)Item->itemData;

    FillRect(Item->hDC, &rc, Ui->FaceBrush);
    if ((INT)Item->itemID < 0)
        return;
    InflateRect(&rc, 0, -S(1));
    PawUi_Row(Ui, Item->hDC, &rc, State);
    if (What < DO_COUNT && s_Icons[What])
        DrawIconEx(Item->hDC, rc.left + S(8), (rc.top + rc.bottom - S(28)) / 2, s_Icons[What], S(28), S(28), 0, NULL, DI_NORMAL);
    rc.left += S(46);
    rc.right -= S(6);
    ListBox_GetText(Item->hwndItem, Item->itemID, Text);
    PawUi_Text(Ui, Item->hDC, Ui->Bold, PawUi_RowText(Ui, State), Text, &rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

/* The answer was "always": do it, and leave a way to change it. */
static void ShowBalloon(INT What)
{
    NOTIFYICONDATAW Data = { sizeof(Data) };
    WCHAR Format[256], Text[200];

    Data.hWnd = s_hwnd;
    Data.uID = 1;
    Data.uFlags = NIF_ICON | NIF_TIP | NIF_INFO | NIF_MESSAGE;
    Data.uCallbackMessage = WM_BALLOON;
    Data.hIcon = s_Icons[What] ? s_Icons[What] : s_Icons[DO_OPEN];
    lstrcpynW(Data.szTip, s_Name, _countof(Data.szTip));
    lstrcpynW(Data.szInfoTitle, s_Name, _countof(Data.szInfoTitle));
    ActionText(What, Text, _countof(Text));
    StringCchPrintfW(Data.szInfo, _countof(Data.szInfo), Str(IDS_DID, Format), Text);
    Data.uTimeout = 10000;
    s_Balloon = Shell_NotifyIconW(NIM_ADD, &Data);
    SetTimer(s_hwnd, TIMER_BALLOON, 12000, NULL);
}

static void HideBalloon()
{
    NOTIFYICONDATAW Data = { sizeof(Data) };

    Data.hWnd = s_hwnd;
    Data.uID = 1;
    if (s_Balloon)
        Shell_NotifyIconW(NIM_DELETE, &Data);
    s_Balloon = FALSE;
    KillTimer(s_hwnd, TIMER_BALLOON);
}

/* Not over a game or a film that fills the screen */
static BOOL IsScreenTaken()
{
    HWND hwnd = GetForegroundWindow();
    WCHAR Class[32] = L"";
    MONITORINFO Info = { sizeof(Info) };
    RECT rc;

    if (!hwnd || hwnd == GetShellWindow() || hwnd == GetDesktopWindow())
        return FALSE;
    GetClassNameW(hwnd, Class, _countof(Class));
    if (!lstrcmpiW(Class, L"Progman") || !lstrcmpiW(Class, L"WorkerW"))
        return FALSE;
    return !(GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION) && GetWindowRect(hwnd, &rc) &&
           GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &Info) &&
           rc.left <= Info.rcMonitor.left && rc.top <= Info.rcMonitor.top &&
           rc.right >= Info.rcMonitor.right && rc.bottom >= Info.rcMonitor.bottom;
}

static void ShowQuestion()
{
    RECT rc, Work;

    GetWindowRect(s_hwnd, &rc);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
    SetWindowPos(s_hwnd, NULL, (Work.left + Work.right - (rc.right - rc.left)) / 2,
                 (Work.top + Work.bottom - (rc.bottom - rc.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (IsScreenTaken())
    {
        ShowWindow(s_hwnd, SW_SHOWMINNOACTIVE);
        return;
    }
    ShowWindow(s_hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(s_hwnd);
    SetFocus(s_hwndList);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    WCHAR Text[256];

    switch (Msg)
    {
        case WM_CREATE:
            s_hwnd = hwnd;
            PawUi_Load(&s_Ui, hwnd);
            LoadIcons();
            s_hwndList = Child(L"LISTBOX", IDC_LIST, 0, LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT);
            SetWindowTextW(s_hwndList, Str(IDS_ASK, Text));
            s_hwndAlways = Child(L"BUTTON", IDC_ALWAYS, IDS_ALWAYS_PICTURES + s_Found.Kind, BS_AUTOCHECKBOX);
            s_hwndOk = Child(L"BUTTON", IDOK, IDS_OK, BS_OWNERDRAW);
            s_hwndCancel = Child(L"BUTTON", IDCANCEL, IDS_CANCEL, BS_OWNERDRAW);
            Fill();
            LoadLook();
            Place();
            SetTimer(hwnd, TIMER_THERE, 1500, NULL);
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            LoadLook();
            Place();
            RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
            break;

        case WM_TIMER:
        {
            ULONG Count;
            if (wParam == TIMER_BALLOON)
            {
                HideBalloon();
                DestroyWindow(hwnd);
            }
            /* Taken out again: then there is nothing left to ask */
            else if (!IsThere(&Count) || Count != s_Count)
                DestroyWindow(hwnd);
            return 0;
        }

        case WM_BALLOON:
            if (lParam == NIN_BALLOONUSERCLICK || lParam == WM_LBUTTONUP)
            {
                HideBalloon();
                ShowQuestion();
            }
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            RECT rc;
            HDC hdc = BeginPaint(hwnd, &ps);
            GetClientRect(hwnd, &rc);
            Paint(hdc, &rc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MEASUREITEM:
            ((MEASUREITEMSTRUCT *)lParam)->itemHeight = S(ROW_CY);
            return TRUE;

        case WM_DRAWITEM:
            if (wParam == IDC_LIST)
                DrawRow((const DRAWITEMSTRUCT *)lParam);
            else
                PawUi_DrawItemButton(&s_Ui, (const DRAWITEMSTRUCT *)lParam, wParam == IDOK ? PAWUI_DO : PAWUI_PLAIN);
            return TRUE;

        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            return (LRESULT)PawUi_CtlColor(&s_Ui, (HDC)wParam);

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDOK:
                    Accept();
                    break;
                case IDCANCEL:
                    DestroyWindow(hwnd);
                    break;
                case IDC_LIST:
                    if (HIWORD(wParam) == LBN_DBLCLK)
                        Accept();
                    else if (HIWORD(wParam) == LBN_SELCHANGE)
                        EnableWindow(s_hwndAlways, Chosen() != DO_PROGRAM);
                    break;
            }
            return 0;

        case WM_DESTROY:
            HideBalloon();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, Msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR CmdLine, int)
{
    WCHAR Title[256], Mutex[64];
    WNDCLASSEXW Class = { sizeof(Class) };
    SHFILEINFOW Info = { 0 };
    INT Always;
    MSG Msg;

    s_hInstance = hInstance;
    CmdLine += StrSpnW(CmdLine, L" \"");
    if (!((*CmdLine | 0x20) >= L'a' && (*CmdLine | 0x20) <= L'z') || CmdLine[1] != L':')
        return 1;
    s_Root[0] = *CmdLine & ~0x20;

    /* One question for each drive is enough */
    StringCchPrintfW(Mutex, _countof(Mutex), L"Local\\PawAutoPlay%c", s_Root[0]);
    HANDLE hMutex = CreateMutexW(NULL, FALSE, Mutex);
    /* After a quick swap the question about the last disc goes away in a moment */
    if (WaitForSingleObject(hMutex, 4000) == WAIT_TIMEOUT)
        return 0;

    SetErrorMode(SEM_FAILCRITICALERRORS);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (!Look(s_Root, &s_Found))
        return 0;
    IsThere(&s_Count);
    SHGetFileInfoW(s_Root, 0, &Info, sizeof(Info), SHGFI_DISPLAYNAME | SHGFI_ICON | SHGFI_LARGEICON);
    /* The name somebody gave it says more than "Removable Disk" */
    if (GetVolumeInformationW(s_Root, Title, 64, NULL, NULL, NULL, NULL, 0) && Title[0])
        StringCchPrintfW(s_Name, _countof(s_Name), L"%s (%c:)", Title, s_Root[0]);
    else if (Info.szDisplayName[0])
        lstrcpynW(s_Name, Info.szDisplayName, _countof(s_Name));
    else
        lstrcpynW(s_Name, Str(IDS_NO_NAME, Title), _countof(s_Name));

    Class.lpfnWndProc = WndProc;
    Class.hInstance = hInstance;
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.hIcon = Info.hIcon;
    Class.lpszClassName = CLASS_NAME;
    RegisterClassExW(&Class);
    if (!CreateWindowExW(0, CLASS_NAME, Str(IDS_TITLE, Title), WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                         0, 0, 100, 100, NULL, NULL, hInstance, NULL))
        return 1;

    Always = StrStrIW(CmdLine, L"/ask") ? -1 : ReadAlways();
    if (Always >= 0)
    {
        Do(Always);
        /* Somebody who said "nothing" gets nothing, not even a word */
        if (Always == DO_NOTHING)
            return 0;
        ShowBalloon(Always);
    }
    else
        ShowQuestion();

    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        if (Msg.message == WM_KEYDOWN && Msg.wParam == VK_RETURN && GetFocus() != s_hwndCancel)
        {
            Accept();
            continue;
        }
        if (IsDialogMessageW(s_hwnd, &Msg))
            continue;
        TranslateMessage(&Msg);
        DispatchMessageW(&Msg);
    }
    return 0;
}
