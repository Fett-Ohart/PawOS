/*
 * PROJECT:     PawOS system libraries
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Asks once before a program uses the camera, and shows when it's on
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The camera driver (drivers/usb/pawcam) tells whoever watches it which
 * program wants the camera, and keeps it off until the answer comes. A thread
 * for each camera does the watching and answers by itself for programs that
 * the user decided about before. All windows live in the thread of the tray.
 */

#include "precomp.h"

#include <wingdi.h>
#include <windowsx.h>
#include <shlwapi.h>
#include <winver.h>
#include <pawui.h>
#include <camclient.h>

#define MAX_CAMERAS     8
#define WM_CAMERA       (WM_USER + 300)     /* wParam: slot, lParam: CAMERA_NEWS, ours to free */
#define PROGRAMS_KEY    L"Software\\PawOS\\Camera\\Programs"

#define ID_MENU_OFF     1
#define ID_MENU_PROGRAM 100

struct CAMERA_NEWS
{
    PAWCAM_WATCH Watch;
    BOOL IsBlocked;         /* the thread said no */
    WCHAR Program[MAX_PATH];
};

struct CAMERA_SLOT
{
    volatile LONG InUse;
    HANDLE Device;
    WCHAR Path[MAX_PATH];
    CAMERA_NEWS News;
};

static CAMERA_SLOT g_Cameras[MAX_CAMERAS];
static HWND g_hTray;
static HWND g_hCard;
static UINT g_CardSlot;
static BOOL g_IsIconThere;
static WCHAR g_Blocked[MAX_PATH];           /* the balloon is about this one */
static HICON g_hIconCamera;
static HICON g_hIconCameraNo;               /* somebody was told no, the camera is off */
static PAWUI g_Ui;
static UINT g_HotButton, g_PressedButton;   /* 1: no, 2: yes */

/* What the user said before ************************************************/

/* -1: never asked */
static int GetDecision(PCWSTR Program)
{
    DWORD Value, Size = sizeof(Value), Type;
    HKEY hKey;
    int Result = -1;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, PROGRAMS_KEY, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return -1;
    if (RegQueryValueExW(hKey, Program, NULL, &Type, (LPBYTE)&Value, &Size) == ERROR_SUCCESS && Type == REG_DWORD)
        Result = (Value != 0);
    RegCloseKey(hKey);
    return Result;
}

static void SetDecision(PCWSTR Program, BOOL IsAllowed)
{
    DWORD Value = !!IsAllowed;
    HKEY hKey;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, PROGRAMS_KEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return;
    RegSetValueExW(hKey, Program, 0, REG_DWORD, (LPBYTE)&Value, sizeof(Value));
    RegCloseKey(hKey);
}

static BOOL GetProgramOfProcess(DWORD ProcessId, PWSTR Program, DWORD Length)
{
    typedef BOOL (WINAPI *PFN_QUERYNAME)(HANDLE, DWORD, LPWSTR, PDWORD);
    PFN_QUERYNAME pfnQueryName;
    HANDLE hProcess;
    BOOL Result = FALSE;

    pfnQueryName = (PFN_QUERYNAME)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "QueryFullProcessImageNameW");
    hProcess = OpenProcess(0x1000 /* PROCESS_QUERY_LIMITED_INFORMATION */, FALSE, ProcessId);
    if (!hProcess)
        hProcess = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, ProcessId);
    if (hProcess)
    {
        Result = pfnQueryName && pfnQueryName(hProcess, 0, Program, &Length);
        CloseHandle(hProcess);
    }
    if (!Result)
        *Program = UNICODE_NULL;
    return Result;
}

/* "Firefox" for C:\Program Files\Mozilla Firefox\firefox.exe */
static void GetProgramName(PCWSTR Program, PWSTR Name, UINT Length)
{
    DWORD Handle, Size = GetFileVersionInfoSizeW(Program, &Handle);
    PWSTR Dot;

    if (!*Program)
    {
        LoadStringW(g_hInstance, IDS_CAMERA_SOMEBODY, Name, Length);
        return;
    }

    if (Size)
    {
        PVOID Info = HeapAlloc(GetProcessHeap(), 0, Size);
        struct { WORD Language, CodePage; } *Translation;
        WCHAR Block[64];
        PWSTR Text;
        UINT Bytes;

        if (Info && GetFileVersionInfoW(Program, 0, Size, Info) &&
            VerQueryValueW(Info, L"\\VarFileInfo\\Translation", (PVOID *)&Translation, &Bytes) &&
            Bytes >= sizeof(*Translation))
        {
            StringCchPrintfW(Block, _countof(Block), L"\\StringFileInfo\\%04x%04x\\FileDescription",
                             Translation->Language, Translation->CodePage);
            if (VerQueryValueW(Info, Block, (PVOID *)&Text, &Bytes) && Bytes > 1 && *Text)
            {
                StringCchCopyW(Name, Length, Text);
                HeapFree(GetProcessHeap(), 0, Info);
                return;
            }
        }
        if (Info)
            HeapFree(GetProcessHeap(), 0, Info);
    }

    StringCchCopyW(Name, Length, PathFindFileNameW(Program));
    Dot = PathFindExtensionW(Name);
    *Dot = UNICODE_NULL;
}

/* One thread for each camera ***********************************************/

/* The driver only listens to the handle that watches. It is opened overlapped, so
 * this gets through while the watching thread sits waiting on the same one. */
static void Answer(UINT Slot, DWORD ProcessId, BOOL IsAllowed)
{
    PAWCAM_ANSWER Reply = { ProcessId, (ULONG)IsAllowed };
    OVERLAPPED Overlapped = { 0 };
    DWORD Done;

    if (!g_Cameras[Slot].Device)
        return;

    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!DeviceIoControl(g_Cameras[Slot].Device, IOCTL_PAWCAM_ANSWER, &Reply, sizeof(Reply), NULL, 0, &Done, &Overlapped) &&
        GetLastError() == ERROR_IO_PENDING)
    {
        GetOverlappedResult(g_Cameras[Slot].Device, &Overlapped, &Done, TRUE);
    }
    CloseHandle(Overlapped.hEvent);
}

static DWORD WINAPI WatchThread(PVOID Parameter)
{
    UINT Slot = PtrToUlong(Parameter);
    CAMERA_SLOT *Camera = &g_Cameras[Slot];
    PAWCAM_WATCH Watch = { 0 };
    OVERLAPPED Overlapped = { 0 };
    CAMERA_NEWS *News;
    ULONG Change = 0;
    DWORD Done;
    int Decision;

    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);

    for (;;)
    {
        if (!DeviceIoControl(Camera->Device, IOCTL_PAWCAM_WATCH, &Watch, sizeof(Watch), &Watch, sizeof(Watch), &Done, &Overlapped) &&
            (GetLastError() != ERROR_IO_PENDING || !GetOverlappedResult(Camera->Device, &Overlapped, &Done, TRUE)))
        {
            break;
        }

        if (Watch.Change == Change)
            continue;
        Change = Watch.Change;

        News = (CAMERA_NEWS *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*News));
        if (!News)
            continue;

        News->Watch = Watch;
        if (Watch.State != PAWCAM_STATE_OFF)
            GetProgramOfProcess(Watch.ProcessId, News->Program, _countof(News->Program));

        if (Watch.State == PAWCAM_STATE_ASKING)
        {
            Decision = GetDecision(News->Program);
            if (Decision >= 0)
            {
                Answer(Slot, Watch.ProcessId, Decision);
                if (Decision)
                {
                    HeapFree(GetProcessHeap(), 0, News);
                    continue;
                }
                News->IsBlocked = TRUE;
                News->Watch.State = PAWCAM_STATE_OFF;
            }
        }

        if (!PostMessageW(g_hTray, WM_CAMERA, Slot, (LPARAM)News))
            HeapFree(GetProcessHeap(), 0, News);
    }

    CloseHandle(Overlapped.hEvent);

    News = (CAMERA_NEWS *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*News));
    if (News && !PostMessageW(g_hTray, WM_CAMERA, Slot, (LPARAM)News))
        HeapFree(GetProcessHeap(), 0, News);

    CloseHandle(Camera->Device);
    Camera->Device = NULL;
    InterlockedExchange(&Camera->InUse, FALSE);
    return 0;
}

static void FindCameras()
{
    WCHAR Path[MAX_PATH];
    UINT Index, Slot, Free;
    HANDLE hThread;

    for (Index = 0; CamEnum(Index, Path, _countof(Path), NULL, 0); Index++)
    {
        for (Slot = 0, Free = MAX_CAMERAS; Slot < MAX_CAMERAS; Slot++)
        {
            if (!g_Cameras[Slot].InUse)
                Free = min(Free, Slot);
            else if (!_wcsicmp(g_Cameras[Slot].Path, Path))
                break;
        }
        if (Slot < MAX_CAMERAS || Free == MAX_CAMERAS)
            continue;

        CAMERA_SLOT *Camera = &g_Cameras[Free];
        HANDLE Device = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                    OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        if (Device == INVALID_HANDLE_VALUE)
            continue;

        StringCchCopyW(Camera->Path, _countof(Camera->Path), Path);
        ZeroMemory(&Camera->News, sizeof(Camera->News));
        Camera->Device = Device;
        Camera->InUse = TRUE;
        hThread = CreateThread(NULL, 0, WatchThread, UlongToPtr(Free), 0, NULL);
        if (hThread)
        {
            CloseHandle(hThread);
        }
        else
        {
            CloseHandle(Device);
            Camera->Device = NULL;
            Camera->InUse = FALSE;
        }
    }
}

/* The card with the question ***********************************************/

#define CARD_WIDTH  340
#define CARD_HEIGHT 150

static void GetCardButton(HWND hWnd, UINT Button, RECT *Rect)
{
    RECT rc;
    INT Width = PawUi_Scale(&g_Ui, 110), Gap = PawUi_Scale(&g_Ui, 10), Edge = PawUi_Scale(&g_Ui, 16);

    GetClientRect(hWnd, &rc);
    Rect->bottom = rc.bottom - Edge;
    Rect->top = Rect->bottom - PawUi_Scale(&g_Ui, 30);
    Rect->right = rc.right - Edge - (Button == 1 ? 0 : Width + Gap);
    Rect->left = Rect->right - Width;
}

static UINT CardButtonAt(HWND hWnd, LPARAM lParam)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    RECT rc;

    for (UINT Button = 1; Button <= 2; Button++)
    {
        GetCardButton(hWnd, Button, &rc);
        if (PtInRect(&rc, pt))
            return Button;
    }
    return 0;
}

static void PaintCard(HWND hWnd, HDC hdcScreen)
{
    CAMERA_NEWS *News = &g_Cameras[g_CardSlot].News;
    WCHAR Name[128], Format[128], Text[256];
    RECT rc, rcText;
    INT Edge = PawUi_Scale(&g_Ui, 16), Icon = PawUi_Scale(&g_Ui, 32);

    GetClientRect(hWnd, &rc);
    HDC hdc = CreateCompatibleDC(hdcScreen);
    HBITMAP hbm = CreateCompatibleBitmap(hdcScreen, rc.right, rc.bottom);
    HGDIOBJ hOld = SelectObject(hdc, hbm);

    FillRect(hdc, &rc, g_Ui.FaceBrush);
    HBRUSH hLine = CreateSolidBrush(g_Ui.Line);
    FrameRect(hdc, &rc, hLine);
    DeleteObject(hLine);

    HICON hIcon = (HICON)LoadImageW(g_hInstance, MAKEINTRESOURCEW(IDI_CAMERA), IMAGE_ICON, Icon, Icon, 0);
    DrawIconEx(hdc, Edge, Edge, hIcon, Icon, Icon, 0, NULL, DI_NORMAL);
    DestroyIcon(hIcon);

    GetProgramName(News->Program, Name, _countof(Name));
    LoadStringW(g_hInstance, IDS_CAMERA_WANTS, Format, _countof(Format));
    StringCchPrintfW(Text, _countof(Text), Format, Name);

    SetRect(&rcText, Edge + Icon + PawUi_Scale(&g_Ui, 12), Edge, rc.right - Edge, Edge + PawUi_Scale(&g_Ui, 38));
    PawUi_Text(&g_Ui, hdc, g_Ui.Bold, g_Ui.Text, Text, &rcText, DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS);

    LoadStringW(g_hInstance, IDS_CAMERA_ONCE, Text, _countof(Text));
    rcText.top = rcText.bottom;
    rcText.bottom += PawUi_Scale(&g_Ui, 36);
    PawUi_Text(&g_Ui, hdc, g_Ui.Font, g_Ui.Dim, Text, &rcText, DT_WORDBREAK | DT_NOPREFIX);

    for (UINT Button = 1; Button <= 2; Button++)
    {
        UINT State = (g_HotButton == Button ? PAWUI_HOT : 0) | (g_PressedButton == Button ? PAWUI_PRESSED : 0);

        GetCardButton(hWnd, Button, &rcText);
        LoadStringW(g_hInstance, Button == 1 ? IDS_CAMERA_NO : IDS_CAMERA_YES, Text, _countof(Text));
        PawUi_Button(&g_Ui, hdc, &rcText, Text, Button == 1 ? PAWUI_PLAIN : PAWUI_DO, State);
    }

    BitBlt(hdcScreen, 0, 0, rc.right, rc.bottom, hdc, 0, 0, SRCCOPY);
    SelectObject(hdc, hOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
}

static LRESULT CALLBACK CardProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_CREATE:
            PawUi_Load(&g_Ui, hWnd);
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            PawUi_Load(&g_Ui, hWnd);
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;

        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            PaintCard(hWnd, BeginPaint(hWnd, &ps));
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_MOUSEMOVE:
        {
            UINT Button = CardButtonAt(hWnd, lParam);
            TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hWnd };

            TrackMouseEvent(&Track);
            if (Button != g_HotButton)
            {
                g_HotButton = Button;
                InvalidateRect(hWnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            g_HotButton = 0;
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;

        case WM_LBUTTONDOWN:
            g_PressedButton = CardButtonAt(hWnd, lParam);
            SetCapture(hWnd);
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;

        case WM_LBUTTONUP:
        {
            UINT Button = CardButtonAt(hWnd, lParam);
            CAMERA_NEWS News = g_Cameras[g_CardSlot].News;

            ReleaseCapture();
            if (Button && Button == g_PressedButton)
            {
                /* The answer changes the state, and that closes the card */
                ShowWindow(hWnd, SW_HIDE);
                if (News.Program[0])
                    SetDecision(News.Program, Button == 2);
                Answer(g_CardSlot, News.Watch.ProcessId, Button == 2);
            }
            g_PressedButton = 0;
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;
        }

        case WM_DESTROY:
            g_hCard = NULL;
            return 0;
    }

    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static void ShowCard(UINT Slot)
{
    WNDCLASSW wc = { CS_DROPSHADOW };
    RECT rcWork;
    INT Width, Height, Gap;

    wc.lpfnWndProc = CardProc;
    wc.hInstance = g_hInstance;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"PawCameraCard";
    RegisterClassW(&wc);

    g_CardSlot = Slot;
    g_HotButton = g_PressedButton = 0;
    if (!g_hCard)
    {
        g_hCard = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"",
                                  WS_POPUP, 0, 0, 10, 10, NULL, NULL, g_hInstance, NULL);
        if (!g_hCard)
            return;
    }

    SystemParametersInfoW(SPI_GETWORKAREA, 0, &rcWork, 0);
    Width = PawUi_Scale(&g_Ui, CARD_WIDTH);
    Height = PawUi_Scale(&g_Ui, CARD_HEIGHT);
    Gap = PawUi_Scale(&g_Ui, 12);
    SetWindowPos(g_hCard, HWND_TOPMOST, rcWork.right - Width - Gap, rcWork.bottom - Height - Gap, Width, Height,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_hCard, NULL, FALSE);
}

/* The sign by the clock ****************************************************/

static UINT FindSlot(ULONG State)
{
    for (UINT Slot = 0; Slot < MAX_CAMERAS; Slot++)
    {
        if (g_Cameras[Slot].InUse && g_Cameras[Slot].News.Watch.State == State)
            return Slot;
    }
    return MAX_CAMERAS;
}

static void UpdateIcon(CSysTray *pSysTray)
{
    WCHAR Name[64], Format[64], Tip[128];
    UINT Slot = FindSlot(PAWCAM_STATE_ON);
    BOOL IsNeeded = Slot < MAX_CAMERAS || g_Blocked[0];

    if (IsNeeded)
    {
        GetProgramName(Slot < MAX_CAMERAS ? g_Cameras[Slot].News.Program : g_Blocked, Name, _countof(Name));
        LoadStringW(g_hInstance, Slot < MAX_CAMERAS ? IDS_CAMERA_ON : IDS_CAMERA_BLOCKED, Format, _countof(Format));
        StringCchPrintfW(Tip, _countof(Tip), Format, Name);
        pSysTray->NotifyIcon(g_IsIconThere ? NIM_MODIFY : NIM_ADD, ID_ICON_CAMERA,
                             Slot < MAX_CAMERAS ? g_hIconCamera : g_hIconCameraNo, Tip);
    }
    else if (g_IsIconThere)
    {
        pSysTray->NotifyIcon(NIM_DELETE, ID_ICON_CAMERA, NULL, NULL);
    }
    g_IsIconThere = IsNeeded;
}

/* Somebody was told no because of an earlier answer. That may be long ago. */
static void ShowBlocked(CSysTray *pSysTray, PCWSTR Program)
{
    NOTIFYICONDATAW nim = { sizeof(nim) };
    WCHAR Name[64], Format[128];

    if (!_wcsicmp(g_Blocked, Program))
        return;     /* one that keeps trying doesn't get to nag */

    StringCchCopyW(g_Blocked, _countof(g_Blocked), Program);
    UpdateIcon(pSysTray);

    GetProgramName(Program, Name, _countof(Name));
    nim.hWnd = pSysTray->GetHWnd();
    nim.uID = ID_ICON_CAMERA;
    nim.uFlags = NIF_INFO;
    nim.dwInfoFlags = NIIF_NONE;
    nim.uTimeout = 10000;
    LoadStringW(g_hInstance, IDS_CAMERA_BLOCKED, Format, _countof(Format));
    StringCchPrintfW(nim.szInfoTitle, _countof(nim.szInfoTitle), Format, Name);
    LoadStringW(g_hInstance, IDS_CAMERA_CHANGE, nim.szInfo, _countof(nim.szInfo));
    Shell_NotifyIconW(NIM_MODIFY, &nim);
    SetTimer(pSysTray->GetHWnd(), CAMERA_TIMER_ID, 60000, NULL);
}

static void ShowMenu(CSysTray *pSysTray)
{
    static WCHAR Programs[32][MAX_PATH];
    WCHAR Name[64], Format[64], Text[128];
    UINT Slot = FindSlot(PAWCAM_STATE_ON), Count = 0;
    HMENU hMenu = CreatePopupMenu();
    DWORD Value, Size, Length;
    HKEY hKey;
    POINT pt;

    if (Slot < MAX_CAMERAS)
    {
        GetProgramName(g_Cameras[Slot].News.Program, Name, _countof(Name));
        LoadStringW(g_hInstance, IDS_CAMERA_OFF, Format, _countof(Format));
        StringCchPrintfW(Text, _countof(Text), Format, Name);
        AppendMenuW(hMenu, MF_STRING, ID_MENU_OFF, Text);
        AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    }

    LoadStringW(g_hInstance, IDS_CAMERA_PROGRAMS, Text, _countof(Text));
    AppendMenuW(hMenu, MF_STRING | MF_GRAYED, 0, Text);

    if (RegOpenKeyExW(HKEY_CURRENT_USER, PROGRAMS_KEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        while (Count < _countof(Programs))
        {
            Size = sizeof(Value);
            Length = MAX_PATH;
            if (RegEnumValueW(hKey, Count, Programs[Count], &Length, NULL, NULL, (LPBYTE)&Value, &Size) != ERROR_SUCCESS)
                break;
            GetProgramName(Programs[Count], Name, _countof(Name));
            AppendMenuW(hMenu, MF_STRING | (Value ? MF_CHECKED : 0), ID_MENU_PROGRAM + Count, Name);
            Count++;
        }
        RegCloseKey(hKey);
    }

    GetCursorPos(&pt);
    SetForegroundWindow(pSysTray->GetHWnd());
    UINT Command = TrackPopupMenuEx(hMenu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTALIGN | TPM_BOTTOMALIGN,
                                    pt.x, pt.y, pSysTray->GetHWnd(), NULL);
    PostMessageW(pSysTray->GetHWnd(), WM_NULL, 0, 0);
    DestroyMenu(hMenu);

    if (Command == ID_MENU_OFF)
    {
        CAMERA_NEWS News = g_Cameras[Slot].News;

        if (News.Program[0])
            SetDecision(News.Program, FALSE);
        Answer(Slot, News.Watch.ProcessId, FALSE);
    }
    else if (Command >= ID_MENU_PROGRAM && Command < ID_MENU_PROGRAM + Count)
    {
        PCWSTR Program = Programs[Command - ID_MENU_PROGRAM];
        BOOL IsAllowed = !GetDecision(Program);

        SetDecision(Program, IsAllowed);
        if (!IsAllowed && Slot < MAX_CAMERAS && !_wcsicmp(g_Cameras[Slot].News.Program, Program))
            Answer(Slot, g_Cameras[Slot].News.Watch.ProcessId, FALSE);
        if (IsAllowed && !_wcsicmp(g_Blocked, Program))
        {
            g_Blocked[0] = UNICODE_NULL;
            UpdateIcon(pSysTray);
        }
    }
}

/* Called by the tray *******************************************************/

HRESULT STDMETHODCALLTYPE Camera_Init(_In_ CSysTray *pSysTray)
{
    g_hTray = pSysTray->GetHWnd();
    g_hIconCamera = (HICON)LoadImageW(g_hInstance, MAKEINTRESOURCEW(IDI_CAMERA), IMAGE_ICON,
                                      GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    g_hIconCameraNo = (HICON)LoadImageW(g_hInstance, MAKEINTRESOURCEW(IDI_CAMERA_NO), IMAGE_ICON,
                                        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    SetTimer(g_hTray, CAMERA_FIND_TIMER_ID, 1000, NULL);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE Camera_Shutdown(_In_ CSysTray *pSysTray)
{
    if (g_hCard)
        DestroyWindow(g_hCard);
    if (g_IsIconThere)
        pSysTray->NotifyIcon(NIM_DELETE, ID_ICON_CAMERA, NULL, NULL);
    g_IsIconThere = FALSE;
    PawUi_Free(&g_Ui);
    DestroyIcon(g_hIconCamera);
    DestroyIcon(g_hIconCameraNo);
    g_hIconCamera = g_hIconCameraNo = NULL;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE Camera_Update(_In_ CSysTray *pSysTray)
{
    return S_OK;
}

HRESULT STDMETHODCALLTYPE Camera_Message(_In_ CSysTray *pSysTray, UINT uMsg, WPARAM wParam, LPARAM lParam, LRESULT &lResult)
{
    UINT Slot;

    switch (uMsg)
    {
        case WM_CAMERA:
        {
            CAMERA_NEWS *News = (CAMERA_NEWS *)lParam;

            g_Cameras[wParam].News = *News;
            if (News->Watch.State == PAWCAM_STATE_ON)
                g_Blocked[0] = UNICODE_NULL;
            if (News->IsBlocked)
                ShowBlocked(pSysTray, News->Program);
            HeapFree(GetProcessHeap(), 0, News);

            Slot = FindSlot(PAWCAM_STATE_ASKING);
            if (Slot < MAX_CAMERAS)
                ShowCard(Slot);
            else if (g_hCard)
                DestroyWindow(g_hCard);
            UpdateIcon(pSysTray);
            return S_OK;
        }

        case WM_TIMER:
            if (wParam == CAMERA_FIND_TIMER_ID)
            {
                KillTimer(pSysTray->GetHWnd(), CAMERA_FIND_TIMER_ID);
                FindCameras();
                return S_OK;
            }
            if (wParam == CAMERA_TIMER_ID)
            {
                KillTimer(pSysTray->GetHWnd(), CAMERA_TIMER_ID);
                g_Blocked[0] = UNICODE_NULL;
                UpdateIcon(pSysTray);
                return S_OK;
            }
            return S_FALSE;

        case WM_DEVICECHANGE:
            /* Others want to hear this too */
            SetTimer(pSysTray->GetHWnd(), CAMERA_FIND_TIMER_ID, 300, NULL);
            return S_FALSE;

        case ID_ICON_CAMERA:
            if (lParam == WM_LBUTTONUP || lParam == WM_RBUTTONUP || lParam == NIN_BALLOONUSERCLICK)
                ShowMenu(pSysTray);
            return S_OK;
    }

    return S_FALSE;
}
