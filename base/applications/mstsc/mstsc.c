/*
 * PROJECT:     PawOS Remote Desktop Connection
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window that asks where to connect, and starts the engine (pawrdp.exe, which is FreeRDP)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "mstsc.h"

#define MRU_KEY         L"Software\\Microsoft\\Terminal Server Client\\Default"
#define MRU_COUNT       10
#define ENGINE_NAME     L"pawrdp.exe"

HINSTANCE g_hInstance;
PAWUI g_Ui;

static HWND g_Pages[PAGE_COUNT];
static HWND g_hTabs;
static HICON g_hIcon, g_hIconSmall;
static BOOL g_Expanded;
static INT g_SmallHeight;               /* the client area without the options */
static WCHAR g_File[MAX_PATH];          /* where "Save" goes */
static WCHAR g_Extra[MAX_VALUE];        /* what the command line adds for the engine */
static BOOL g_Prompt;

PCWSTR
Text(UINT Id)
{
    static WCHAR Buffers[4][1024];
    static INT Next;

    Next = (Next + 1) % ARRAYSIZE(Buffers);
    if (!LoadStringW(g_hInstance, Id, Buffers[Next], ARRAYSIZE(Buffers[0])))
        Buffers[Next][0] = 0;
    return Buffers[Next];
}

static VOID
Say(HWND hWnd, UINT Icon, UINT Id, PCWSTR Name)
{
    WCHAR Line[1500];

    StringCchPrintfW(Line, ARRAYSIZE(Line), Text(Id), Name);
    MessageBoxW(hWnd, Line, Text(IDS_NAMELESS), MB_OK | Icon);
}

/* The computers of before, newest first *******************************************************************/

VOID
FillComputers(HWND hCombo)
{
    WCHAR Name[8], Value[256];
    DWORD Size;
    INT i;

    SendMessageW(hCombo, CB_RESETCONTENT, 0, 0);
    for (i = 0; i < MRU_COUNT; ++i)
    {
        StringCchPrintfW(Name, ARRAYSIZE(Name), L"MRU%d", i);
        Size = sizeof(Value) - sizeof(WCHAR);
        ZeroMemory(Value, sizeof(Value));
        if (SHGetValueW(HKEY_CURRENT_USER, MRU_KEY, Name, NULL, Value, &Size) == ERROR_SUCCESS && *Value)
            SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)Value);
    }
}

static VOID
RememberComputer(PCWSTR Computer)
{
    WCHAR List[MRU_COUNT][256], Name[8];
    DWORD Size;
    INT i, Count = 1;

    StringCchCopyW(List[0], ARRAYSIZE(List[0]), Computer);
    for (i = 0; i < MRU_COUNT && Count < MRU_COUNT; ++i)
    {
        StringCchPrintfW(Name, ARRAYSIZE(Name), L"MRU%d", i);
        Size = sizeof(List[0]) - sizeof(WCHAR);
        ZeroMemory(List[Count], sizeof(List[0]));
        if (SHGetValueW(HKEY_CURRENT_USER, MRU_KEY, Name, NULL, List[Count], &Size) == ERROR_SUCCESS &&
            *List[Count] && _wcsicmp(List[Count], Computer))
        {
            ++Count;
        }
    }
    for (i = 0; i < Count; ++i)
    {
        StringCchPrintfW(Name, ARRAYSIZE(Name), L"MRU%d", i);
        SHSetValueW(HKEY_CURRENT_USER, MRU_KEY, Name, REG_SZ, List[i], (wcslen(List[i]) + 1) * sizeof(WCHAR));
    }
}

static BOOL
DefaultFile(PWSTR File)
{
    return SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PERSONAL | CSIDL_FLAG_CREATE, NULL, SHGFP_TYPE_CURRENT, File)) &&
           PathAppendW(File, L"Default.rdp");
}

/* The engine reads the settings from a file */
static BOOL
SaveForEngine(PWSTR File)
{
    /* The engine opens a window if the file doesn't say, Windows takes the full screen */
    Rdp_SetInt(L"screen mode id", Rdp_GetInt(L"screen mode id", 2));
    if (DefaultFile(File) && Rdp_Save(File))
        return TRUE;

    /* PawOS running from a disc has no My Documents to write to. That's no reason not to connect */
    GetTempPathW(MAX_PATH, File);
    PathAppendW(File, L"Default.rdp");
    return Rdp_Save(File);
}

/* Connecting *********************************************************************************************/

typedef struct _CONNECTING
{
    HANDLE hProcess;
    HANDLE hReady;          /* the engine has something of its own to show */
    PCWSTR Computer;
} CONNECTING, *PCONNECTING;

static INT_PTR CALLBACK
ConnectingProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    PCONNECTING This = (PCONNECTING)GetWindowLongPtrW(hDlg, DWLP_USER);
    WCHAR Line[400];

    switch (Msg)
    {
        case WM_INITDIALOG:
            This = (PCONNECTING)lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, lParam);
            StringCchPrintfW(Line, ARRAYSIZE(Line), Text(IDS_CONNECTINGTO), This->Computer);
            SetDlgItemTextW(hDlg, IDC_WHERE, Line);
            SendMessageW(hDlg, WM_SETICON, ICON_BIG, (LPARAM)g_hIcon);
            SendMessageW(hDlg, WM_SETICON, ICON_SMALL, (LPARAM)g_hIconSmall);
            SendDlgItemMessageW(hDlg, IDC_PROGRESS, PBM_SETMARQUEE, TRUE, 40);
            SetTimer(hDlg, 1, 100, NULL);
            return TRUE;

        case WM_TIMER:
        {
            HANDLE Handles[2] = { This->hProcess, This->hReady };

            if (WaitForMultipleObjects(2, Handles, FALSE, 0) != WAIT_TIMEOUT)
                EndDialog(hDlg, IDOK);
            return TRUE;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDCANCEL)
            {
                TerminateProcess(This->hProcess, ERROR_CANCELLED);
                EndDialog(hDlg, IDCANCEL);
            }
            return TRUE;
    }
    return FALSE;
}

/* TRUE when there was a connection and it's over, FALSE when it's worth showing the window again */
static BOOL
Connect(HWND hWnd, PCWSTR File)
{
    WCHAR Engine[MAX_PATH], Command[MAX_PATH * 2 + MAX_VALUE * 2 + 64], EventName[64];
    PCWSTR User = Rdp_GetString(L"gatewayusername");
    SECURITY_ATTRIBUTES Security = { sizeof(Security), NULL, TRUE };
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    CONNECTING Connecting;
    DWORD ExitCode = 0;

    /* Beside this program. A 32-bit copy of it finds the engine in the 64-bit folder */
    GetModuleFileNameW(NULL, Engine, ARRAYSIZE(Engine));
    PathRemoveFileSpecW(Engine);
    PathAppendW(Engine, ENGINE_NAME);
    if (!PathFileExistsW(Engine))
    {
        GetWindowsDirectoryW(Engine, ARRAYSIZE(Engine));
        PathAppendW(Engine, L"Sysnative\\" ENGINE_NAME);
    }
    if (!PathFileExistsW(Engine))
    {
        Say(hWnd, MB_ICONERROR, IDS_NOENGINE, NULL);
        return FALSE;
    }

    StringCchPrintfW(EventName, ARRAYSIZE(EventName), L"Local\\PawRemote-%lx-%lx", GetCurrentProcessId(), GetTickCount());
    Connecting.hReady = CreateEventW(&Security, TRUE, FALSE, EventName);
    if (!Connecting.hReady)
        return FALSE;
    SetEnvironmentVariableW(L"PAWRDP_READY", EventName);
    SetEnvironmentVariableW(L"PAWRDP_PROMPT", g_Prompt ? L"1" : NULL);

    StringCchPrintfW(Command, ARRAYSIZE(Command), L"\"%s\" \"%s\"%s", Engine, File, g_Extra);
    /* The engine doesn't read these two from the file */
    if (Rdp_GetInt(L"screen mode id", 2) == 1 && Rdp_GetInt(L"dynamic resolution", 1) && !wcsstr(g_Extra, L" /f"))
        StringCchCatW(Command, ARRAYSIZE(Command), L" /dynamic-resolution");
    if (Rdp_GetInt(L"displayconnectionbar", 1))
        StringCchCatW(Command, ARRAYSIZE(Command), L" /floatbar:sticky:on,default:visible,show:fullscreen");
    /* A quote would end the argument early, and no user name has one */
    if (*User && !wcspbrk(User, L"\",") && *Rdp_GetString(L"gatewayhostname"))
    {
        StringCchCatW(Command, ARRAYSIZE(Command), L" \"/gateway:u:");
        StringCchCatW(Command, ARRAYSIZE(Command), User);
        StringCchCatW(Command, ARRAYSIZE(Command), L"\"");
    }

    if (!CreateProcessW(Engine, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
    {
        CloseHandle(Connecting.hReady);
        Say(hWnd, MB_ICONERROR, IDS_NOENGINE, NULL);
        return FALSE;
    }
    CloseHandle(Process.hThread);
    AllowSetForegroundWindow(Process.dwProcessId);

    Connecting.hProcess = Process.hProcess;
    Connecting.Computer = Rdp_GetString(L"full address");
    if (hWnd)
        ShowWindow(hWnd, SW_HIDE);
    DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_CONNECTING), NULL, ConnectingProc, (LPARAM)&Connecting);

    WaitForSingleObject(Process.hProcess, INFINITE);
    GetExitCodeProcess(Process.hProcess, &ExitCode);
    CloseHandle(Process.hProcess);
    CloseHandle(Connecting.hReady);
    return ExitCode == 0;
}

/* The window *********************************************************************************************/

static VOID
Expand(HWND hWnd, BOOL Expanded)
{
    RECT rcWindow, rcClient, rcTabs, rcButton;
    INT Bottom, i, Change;
    static const UINT Small[] = { IDC_COMPUTERLABEL, IDC_COMPUTER, IDC_USERLABEL, IDC_USERNOTE };
    static const UINT Buttons[] = { IDC_OPTIONS, IDOK, IDCANCEL };

    GetClientRect(hWnd, &rcClient);
    if (!g_SmallHeight)
        g_SmallHeight = rcClient.bottom;
    GetWindowRect(g_hTabs, &rcTabs);
    MapWindowPoints(NULL, hWnd, (POINT *)&rcTabs, 2);

    GetWindowRect(GetDlgItem(hWnd, IDOK), &rcButton);
    Bottom = Expanded ? rcTabs.bottom + (rcButton.bottom - rcButton.top) + PawUi_Scale(&g_Ui, 22) : g_SmallHeight;
    Change = Bottom - rcClient.bottom;

    for (i = 0; i < ARRAYSIZE(Buttons); ++i)
    {
        GetWindowRect(GetDlgItem(hWnd, Buttons[i]), &rcButton);
        MapWindowPoints(NULL, hWnd, (POINT *)&rcButton, 2);
        SetWindowPos(GetDlgItem(hWnd, Buttons[i]), NULL, rcButton.left, rcButton.top + Change, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER);
    }
    for (i = 0; i < ARRAYSIZE(Small); ++i)
        ShowWindow(GetDlgItem(hWnd, Small[i]), Expanded ? SW_HIDE : SW_SHOW);
    ShowWindow(g_hTabs, Expanded ? SW_SHOW : SW_HIDE);
    for (i = 0; i < PAGE_COUNT; ++i)
        ShowWindow(g_Pages[i], Expanded && i == TabCtrl_GetCurSel(g_hTabs) ? SW_SHOW : SW_HIDE);

    SetDlgItemTextW(hWnd, IDC_OPTIONS, Text(Expanded ? IDS_OPTIONSLESS : IDS_OPTIONSMORE));

    GetWindowRect(hWnd, &rcWindow);
    /* Growing downwards must not push the buttons off the screen */
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &rcButton, 0);
    Bottom = rcWindow.bottom - rcWindow.top + Change;
    SetWindowPos(hWnd, NULL, rcWindow.left, max(rcButton.top, min(rcWindow.top, rcButton.bottom - Bottom)),
                 rcWindow.right - rcWindow.left, Bottom, SWP_NOZORDER);
    g_Expanded = Expanded;
    InvalidateRect(hWnd, NULL, TRUE);
}

/* The small window and the first page both have the computer's name */
static VOID
LoadSmall(HWND hWnd)
{
    PCWSTR User = Rdp_GetString(L"username");

    SetDlgItemTextW(hWnd, IDC_COMPUTER, Rdp_GetString(L"full address"));
    SetDlgItemTextW(hWnd, IDC_USERNOTE, *User ? User : Text(IDS_ASKPASSWORD));
}

static VOID
Store(HWND hWnd)
{
    WCHAR Computer[256];

    Pages_Store(g_Pages);
    if (!g_Expanded)
    {
        GetDlgItemTextW(hWnd, IDC_COMPUTER, Computer, ARRAYSIZE(Computer));
        StrTrimW(Computer, L" \t");
        Rdp_SetString(L"full address", Computer);
    }
}

static VOID
Load(HWND hWnd)
{
    LoadSmall(hWnd);
    Pages_Load(g_Pages);
}

static BOOL
AskFile(HWND hWnd, PWSTR File, BOOL Save)
{
    WCHAR Filter[256];
    OPENFILENAMEW Ofn = { sizeof(Ofn) };
    INT i;

    StringCchCopyW(Filter, ARRAYSIZE(Filter), Text(IDS_FILTER));
    for (i = 0; Filter[i]; ++i)
    {
        if (Filter[i] == L'|')
            Filter[i] = 0;
    }
    Ofn.hwndOwner = hWnd;
    Ofn.lpstrFilter = Filter;
    Ofn.lpstrFile = File;
    Ofn.nMaxFile = MAX_PATH;
    Ofn.lpstrDefExt = L"rdp";
    Ofn.Flags = OFN_HIDEREADONLY | OFN_PATHMUSTEXIST | (Save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return Save ? GetSaveFileNameW(&Ofn) : GetOpenFileNameW(&Ofn);
}

static VOID
OnCreate(HWND hWnd)
{
    TCITEMW Item = { TCIF_TEXT };
    RECT rc;
    INT i;

    PawUi_Load(&g_Ui, hWnd);
    SendMessageW(hWnd, WM_SETICON, ICON_BIG, (LPARAM)g_hIcon);
    SendMessageW(hWnd, WM_SETICON, ICON_SMALL, (LPARAM)g_hIconSmall);

    FillComputers(GetDlgItem(hWnd, IDC_COMPUTER));
    SendDlgItemMessageW(hWnd, IDC_COMPUTER, CB_LIMITTEXT, 255, 0);

    g_hTabs = GetDlgItem(hWnd, IDC_TABS);
    SendMessageW(g_hTabs, TCM_SETPADDING, 0, MAKELPARAM(PawUi_Scale(&g_Ui, 7), PawUi_Scale(&g_Ui, 3)));
    for (i = 0; i < PAGE_COUNT; ++i)
    {
        Item.pszText = (PWSTR)Text(g_PageNames[i]);
        SendMessageW(g_hTabs, TCM_INSERTITEMW, i, (LPARAM)&Item);
    }
    GetWindowRect(g_hTabs, &rc);
    MapWindowPoints(NULL, hWnd, (POINT *)&rc, 2);
    TabCtrl_AdjustRect(g_hTabs, FALSE, &rc);
    for (i = 0; i < PAGE_COUNT; ++i)
    {
        g_Pages[i] = CreateDialogParamW(g_hInstance, MAKEINTRESOURCEW(g_PageDialogs[i]), hWnd, PageProc, i);
        EnableThemeDialogTexture(g_Pages[i], ETDT_ENABLETAB);
        SetWindowPos(g_Pages[i], HWND_TOP, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, SWP_NOACTIVATE);
    }
    Load(hWnd);
    Expand(hWnd, g_Expanded);
}

static VOID
OnPaint(HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hWnd, &ps);
    RECT rc;

    GetClientRect(hWnd, &rc);
    FillRect(hdc, &ps.rcPaint, g_Ui.FaceBrush);
    DrawIconEx(hdc, PawUi_Scale(&g_Ui, 16), PawUi_Scale(&g_Ui, 14), g_hIcon,
               PawUi_Scale(&g_Ui, 40), PawUi_Scale(&g_Ui, 40), 0, NULL, DI_NORMAL);
    rc.left = PawUi_Scale(&g_Ui, 68);
    rc.top = PawUi_Scale(&g_Ui, 10);
    rc.bottom = PawUi_Scale(&g_Ui, 38);
    PawUi_Text(&g_Ui, hdc, g_Ui.Title, g_Ui.Text, Text(IDS_TITLE), &rc, 0);
    rc.top = rc.bottom;
    rc.bottom = PawUi_Scale(&g_Ui, 58);
    PawUi_Text(&g_Ui, hdc, g_Ui.Font, g_Ui.Dim, Text(IDS_SUBTITLE), &rc, 0);
    EndPaint(hWnd, &ps);
}

static VOID
OnConnect(HWND hWnd)
{
    WCHAR File[MAX_PATH];
    PCWSTR Computer;

    Store(hWnd);
    Computer = Rdp_GetString(L"full address");
    if (!*Computer)
    {
        Say(hWnd, MB_ICONINFORMATION, IDS_NOCOMPUTER, NULL);
        SetFocus(GetDlgItem(g_Expanded ? g_Pages[0] : hWnd, IDC_COMPUTER));
        return;
    }
    RememberComputer(Computer);
    if (!SaveForEngine(File))
    {
        Say(hWnd, MB_ICONERROR, IDS_CANTSAVE, File);
        return;
    }
    if (Connect(hWnd, File))
    {
        EndDialog(hWnd, 0);
        return;
    }
    FillComputers(GetDlgItem(hWnd, IDC_COMPUTER));
    LoadSmall(hWnd);
    ShowWindow(hWnd, SW_SHOW);
    SetForegroundWindow(hWnd);
}

static INT_PTR CALLBACK
MainProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    WCHAR File[MAX_PATH];
    INT i;

    switch (Msg)
    {
        case WM_INITDIALOG:
            OnCreate(hWnd);
            return TRUE;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            PawUi_Load(&g_Ui, hWnd);
            InvalidateRect(hWnd, NULL, TRUE);
            break;

        case WM_PAINT:
            OnPaint(hWnd);
            return TRUE;

        case WM_CTLCOLORSTATIC:
            return (INT_PTR)PawUi_CtlColor(&g_Ui, (HDC)wParam);

        case WM_NOTIFY:
            if (((NMHDR *)lParam)->idFrom == IDC_TABS && ((NMHDR *)lParam)->code == TCN_SELCHANGE)
            {
                for (i = 0; i < PAGE_COUNT; ++i)
                    ShowWindow(g_Pages[i], i == TabCtrl_GetCurSel(g_hTabs) ? SW_SHOW : SW_HIDE);
                return TRUE;
            }
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDOK:
                    OnConnect(hWnd);
                    return TRUE;

                case IDCANCEL:
                    EndDialog(hWnd, 0);
                    return TRUE;

                case IDC_OPTIONS:
                    /* The name goes along from one half of the window to the other */
                    Store(hWnd);
                    Load(hWnd);
                    Expand(hWnd, !g_Expanded);
                    return TRUE;

                case IDC_SAVE:
                case IDC_SAVEAS:
                    StringCchCopyW(File, ARRAYSIZE(File), g_File);
                    if (LOWORD(wParam) == IDC_SAVEAS && !AskFile(hWnd, File, TRUE))
                        return TRUE;
                    Store(hWnd);
                    if (Rdp_Save(File))
                        StringCchCopyW(g_File, ARRAYSIZE(g_File), File);
                    else
                        Say(hWnd, MB_ICONERROR, IDS_CANTSAVE, File);
                    return TRUE;

                case IDC_OPEN:
                    File[0] = 0;
                    if (!AskFile(hWnd, File, FALSE))
                        return TRUE;
                    Rdp_Clear();
                    if (Rdp_Load(File))
                        StringCchCopyW(g_File, ARRAYSIZE(g_File), File);
                    else
                        Say(hWnd, MB_ICONERROR, IDS_CANTOPEN, File);
                    Load(hWnd);
                    return TRUE;
            }
            break;

        case WM_DESTROY:
            PawUi_Free(&g_Ui);
            break;
    }
    return FALSE;
}

/* A file from somebody else can hand out more than the picture of a desktop. Say so before it happens. */
static BOOL
AskAboutFile(VOID)
{
    WCHAR Line[2048];
    static const struct { PCWSTR Key; UINT Text; } Things[] =
    {
        { L"drivestoredirect", IDS_SHARE }, { L"devicestoredirect", IDS_SHARE + 1 },
        { L"usbdevicestoredirect", IDS_SHARE + 1 }, { L"camerastoredirect", IDS_SHARE + 2 },
    };
    BOOL Shares = FALSE;
    INT i;

    StringCchPrintfW(Line, ARRAYSIZE(Line), Text(IDS_FILEASK), Rdp_GetString(L"full address"));
    for (i = 0; i < ARRAYSIZE(Things); ++i)
    {
        if (*Rdp_GetString(Things[i].Key))
        {
            StringCchCatW(Line, ARRAYSIZE(Line), Text(Things[i].Text));
            Shares = TRUE;
        }
    }
    if (Rdp_GetInt(L"redirectdrives", 0) && !*Rdp_GetString(L"drivestoredirect"))
    {
        StringCchCatW(Line, ARRAYSIZE(Line), Text(IDS_SHARE));
        Shares = TRUE;
    }
    if (Rdp_GetInt(L"audiocapturemode", 0))
    {
        StringCchCatW(Line, ARRAYSIZE(Line), Text(IDS_SHARE + 3));
        Shares = TRUE;
    }
    if (Rdp_GetInt(L"redirectprinters", 0) || Rdp_GetInt(L"redirectsmartcards", 0))
    {
        StringCchCatW(Line, ARRAYSIZE(Line), Text(IDS_SHARE + 4));
        Shares = TRUE;
    }
    if (!Shares)
        return TRUE;
    if (Rdp_GetInt(L"redirectclipboard", 1))
        StringCchCatW(Line, ARRAYSIZE(Line), Text(IDS_SHARE + 5));
    StringCchCatW(Line, ARRAYSIZE(Line), Text(IDS_FILETRUST));
    return MessageBoxW(NULL, Line, Text(IDS_NAMELESS), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}

static VOID
AddExtra(PCWSTR Format, INT Value)
{
    WCHAR Part[64];

    StringCchPrintfW(Part, ARRAYSIZE(Part), Format, Value);
    StringCchCatW(g_Extra, ARRAYSIZE(g_Extra), Part);
}

INT WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevious, PWSTR CommandLine, INT Show)
{
    INITCOMMONCONTROLSEX Controls = { sizeof(Controls), ICC_BAR_CLASSES | ICC_TAB_CLASSES | ICC_PROGRESS_CLASS };
    WCHAR File[MAX_PATH] = L"", Computer[256] = L"", Default[MAX_PATH] = L"";
    BOOL Edit = FALSE, Go = FALSE;
    PWSTR *Args, Arg;
    INT Count = 0, i;

    g_hInstance = hInstance;
    InitCommonControlsEx(&Controls);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    g_hIcon = LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_MSTSC), IMAGE_ICON, 48, 48, 0);
    g_hIconSmall = LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_MSTSC), IMAGE_ICON, 16, 16, 0);

    Args = CommandLineToArgvW(GetCommandLineW(), &Count);
    for (i = 1; Args && i < Count; ++i)
    {
        Arg = Args[i];
        if (Arg[0] != L'/' && Arg[0] != L'-')
        {
            StringCchCopyW(File, ARRAYSIZE(File), Arg);
            Go = TRUE;
            continue;
        }
        ++Arg;
        if (!_wcsnicmp(Arg, L"v:", 2))
        {
            StringCchCopyW(Computer, ARRAYSIZE(Computer), Arg + 2);
            Go = TRUE;
        }
        else if (!_wcsicmp(Arg, L"v") && i + 1 < Count)
        {
            StringCchCopyW(Computer, ARRAYSIZE(Computer), Args[++i]);
            Go = TRUE;
        }
        else if (!_wcsicmp(Arg, L"edit"))
            Edit = TRUE;
        else if (!_wcsicmp(Arg, L"f"))
            AddExtra(L" /f", 0);
        else if (!_wcsicmp(Arg, L"admin") || !_wcsicmp(Arg, L"console"))
            AddExtra(L" /admin", 0);
        else if (!_wcsicmp(Arg, L"multimon") || !_wcsicmp(Arg, L"span"))
            AddExtra(L" /f /multimon", 0);
        else if (!_wcsicmp(Arg, L"prompt"))
            g_Prompt = TRUE;
        else if (!_wcsnicmp(Arg, L"w:", 2) && _wtoi(Arg + 2) > 0)
            AddExtra(L" -f /w:%d", _wtoi(Arg + 2));
        else if (!_wcsnicmp(Arg, L"h:", 2) && _wtoi(Arg + 2) > 0)
            AddExtra(L" -f /h:%d", _wtoi(Arg + 2));
        else if (!_wcsicmp(Arg, L"?") || !_wcsicmp(Arg, L"help"))
        {
            MessageBoxW(NULL, Text(IDS_USAGE), Text(IDS_NAMELESS), MB_OK);
            return 0;
        }
        /* Anything else is from a newer Windows and changes nothing important */
    }
    LocalFree(Args);

    DefaultFile(Default);
    if (*File && !Rdp_Load(File))
    {
        Say(NULL, MB_ICONERROR, IDS_CANTOPEN, File);
        return 1;
    }
    if (!*File)
        Rdp_Load(Default);
    if (*Computer)
        Rdp_SetString(L"full address", Computer);

    if (Go && !Edit && *Rdp_GetString(L"full address"))
    {
        if (*File && !AskAboutFile())
            return 1;
        if (*Computer || !*File)
        {
            /* Another computer than in the file: hand the engine what we have now */
            if (!SaveForEngine(File))
            {
                Say(NULL, MB_ICONERROR, IDS_CANTSAVE, File);
                return 1;
            }
        }
        RememberComputer(Rdp_GetString(L"full address"));
        if (Connect(NULL, File))
            return 0;
    }

    StringCchCopyW(g_File, ARRAYSIZE(g_File), *File ? File : Default);
    g_Expanded = Edit;
    DialogBoxParamW(hInstance, MAKEINTRESOURCEW(IDD_MAIN), NULL, MainProc, 0);
    return 0;
}
