/*
 * PROJECT:     PawOS pawdesk
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Looks at the desktop and uses it from the command line: pictures, windows, mouse, keyboard
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * It listens to nothing and stays nowhere: every call does one thing and ends.
 */

#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <objbase.h>
#include <conutils.h>

/* The part of GDI+ that is needed, its own header is for C++ */
typedef struct { UINT32 Version; PVOID Callback; BOOL NoThread, NoCodecs; } STARTUPINPUT;
int WINAPI GdiplusStartup(ULONG_PTR *, const STARTUPINPUT *, PVOID);
void WINAPI GdiplusShutdown(ULONG_PTR);
int WINAPI GdipCreateBitmapFromHBITMAP(HBITMAP, HPALETTE, PVOID *);
int WINAPI GdipSaveImageToFile(PVOID, const WCHAR *, const CLSID *, PVOID);
int WINAPI GdipDisposeImage(PVOID);
BOOL WINAPI SetProcessDPIAware(VOID);
static const CLSID g_Png = { 0x557cf406, 0x1a04, 0x11d3, { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e } };

static const WCHAR g_Usage[] =
    L"Looks at the desktop and uses it. Places are in pixels from the top left corner of the screen.\n\n"
    L"pawdesk shot FILE.png [WINDOW]       picture of the screen, or of one window\n"
    L"pawdesk windows                      open windows: number, program, place, title\n"
    L"pawdesk controls WINDOW              buttons, fields and lists in a window, with their places\n"
    L"pawdesk front WINDOW                 brings a window to the front\n"
    L"pawdesk close WINDOW                 asks a window to close, like its X\n"
    L"pawdesk move X Y\n"
    L"pawdesk click X Y [right | middle | double]\n"
    L"pawdesk drag X Y TO-X TO-Y\n"
    L"pawdesk wheel STEPS                  up is positive\n"
    L"pawdesk type \"TEXT\"\n"
    L"pawdesk keys KEY [KEY...]            like enter, ctrl+s, win+r, alt+f4, f5\n\n"
    L"WINDOW is the number from \"pawdesk windows\" or a part of the title.\n";

static PCWSTR g_Title;
static HWND g_Found;

static BOOL CALLBACK
FindProc(HWND hWnd, LPARAM lParam)
{
    WCHAR Title[512], Wanted[512];

    if (!IsWindowVisible(hWnd) || !GetWindowTextW(hWnd, Title, _countof(Title)))
        return TRUE;
    lstrcpynW(Wanted, g_Title, _countof(Wanted));
    if (!wcsstr(CharLowerW(Title), CharLowerW(Wanted)))
        return TRUE;
    g_Found = hWnd;
    return FALSE;
}

static HWND
Window(PCWSTR Text)
{
    PWSTR End;
    HWND hWnd = (HWND)(ULONG_PTR)_wcstoui64(Text, &End, 16);

    if (!*End && IsWindow(hWnd))
        return hWnd;
    g_Title = Text;
    g_Found = NULL;
    EnumWindows(FindProc, 0);
    if (!g_Found)
        ConPrintf(StdErr, L"No such window: %ls\n", Text);
    return g_Found;
}

static int
Shot(PCWSTR File, HWND hWnd)
{
    STARTUPINPUT Input = { 1 };
    RECT rc = { GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN) };
    HDC hScreen = GetDC(NULL), hMemory;
    CURSORINFO Cursor = { sizeof(Cursor) };
    WCHAR Full[MAX_PATH];
    ULONG_PTR Token;
    PVOID Image;
    HBITMAP hBitmap;
    HGDIOBJ hOld;
    ICONINFO Icon;
    int Result = -1;

    rc.right = rc.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    rc.bottom = rc.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (hWnd)
        GetWindowRect(hWnd, &rc);
    if (!hScreen || IsRectEmpty(&rc) || !GetFullPathNameW(File, _countof(Full), Full, NULL))
    {
        ConPuts(StdErr, L"There is nothing to take a picture of.\n");
        return 1;
    }

    hMemory = CreateCompatibleDC(hScreen);
    hBitmap = CreateCompatibleBitmap(hScreen, rc.right - rc.left, rc.bottom - rc.top);
    hOld = SelectObject(hMemory, hBitmap);
    BitBlt(hMemory, 0, 0, rc.right - rc.left, rc.bottom - rc.top, hScreen, rc.left, rc.top, SRCCOPY | CAPTUREBLT);
    if (GetCursorInfo(&Cursor) && (Cursor.flags & CURSOR_SHOWING) && GetIconInfo(Cursor.hCursor, &Icon))
    {
        DrawIconEx(hMemory, Cursor.ptScreenPos.x - rc.left - Icon.xHotspot, Cursor.ptScreenPos.y - rc.top - Icon.yHotspot,
                   Cursor.hCursor, 0, 0, 0, NULL, DI_NORMAL);
        DeleteObject(Icon.hbmMask);
        if (Icon.hbmColor)
            DeleteObject(Icon.hbmColor);
    }
    SelectObject(hMemory, hOld);

    if (!GdiplusStartup(&Token, &Input, NULL))
    {
        if (!GdipCreateBitmapFromHBITMAP(hBitmap, NULL, &Image))
        {
            Result = GdipSaveImageToFile(Image, Full, &g_Png, NULL);
            GdipDisposeImage(Image);
        }
        GdiplusShutdown(Token);
    }
    DeleteObject(hBitmap);
    DeleteDC(hMemory);
    ReleaseDC(NULL, hScreen);
    if (Result)
    {
        ConPrintf(StdErr, L"The picture couldn't be saved to %ls (%d)\n", Full, Result);
        return 1;
    }
    ConPrintf(StdOut, L"%ls, %ld x %ld\n", Full, rc.right - rc.left, rc.bottom - rc.top);
    return 0;
}

static BOOL CALLBACK
ListProc(HWND hWnd, LPARAM lParam)
{
    WCHAR Title[256] = L"", Class[128] = L"";
    DWORD Process = 0;
    RECT rc;

    if (!IsWindowVisible(hWnd))
        return TRUE;
    if (lParam)
        SendMessageTimeoutW(hWnd, WM_GETTEXT, _countof(Title), (LPARAM)Title, SMTO_ABORTIFHUNG, 1000, NULL);
    else
        GetWindowTextW(hWnd, Title, _countof(Title));
    if (!lParam && !*Title)
        return TRUE;
    GetClassNameW(hWnd, Class, _countof(Class));
    GetWindowRect(hWnd, &rc);
    GetWindowThreadProcessId(hWnd, &Process);
    if (lParam)
    {
        ConPrintf(StdOut, L"%08lx  %-20ls %5ld,%-5ld %4ldx%-4ld %ls %ls\n", (ULONG)(ULONG_PTR)hWnd, Class, rc.left, rc.top,
                  rc.right - rc.left, rc.bottom - rc.top, IsWindowEnabled(hWnd) ? L" " : L"off", Title);
    }
    else
    {
        ConPrintf(StdOut, L"%08lx  %5lu  %5ld,%-5ld %4ldx%-4ld %ls %ls%ls\n", (ULONG)(ULONG_PTR)hWnd, Process, rc.left, rc.top,
                  rc.right - rc.left, rc.bottom - rc.top, hWnd == GetForegroundWindow() ? L"*" : L" ", Title,
                  IsIconic(hWnd) ? L" (minimized)" : IsHungAppWindow(hWnd) ? L" (doesn't answer)" : L"");
    }
    return TRUE;
}

static VOID
Mouse(DWORD Flags, LONG x, LONG y, DWORD Data)
{
    INPUT Input = { INPUT_MOUSE };

    if (Flags & MOUSEEVENTF_ABSOLUTE)
    {
        LONG cx = GetSystemMetrics(SM_CXVIRTUALSCREEN), cy = GetSystemMetrics(SM_CYVIRTUALSCREEN);

        Input.mi.dx = ((x - GetSystemMetrics(SM_XVIRTUALSCREEN)) * 65536 + 32768) / max(cx, 1);
        Input.mi.dy = ((y - GetSystemMetrics(SM_YVIRTUALSCREEN)) * 65536 + 32768) / max(cy, 1);
        Flags |= MOUSEEVENTF_VIRTUALDESK;
    }
    Input.mi.dwFlags = Flags;
    Input.mi.mouseData = Data;
    SendInput(1, &Input, sizeof(Input));
    Sleep(30);
}

static VOID
MoveTo(LONG x, LONG y)
{
    Mouse(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE, x, y, 0);
    /* To the pixel, whatever the rounding above made of it */
    SetCursorPos(x, y);
    Sleep(30);
}

static VOID
Key(WORD Code, WCHAR Letter, BOOL Up)
{
    INPUT Input = { INPUT_KEYBOARD };

    Input.ki.wVk = Code;
    Input.ki.wScan = Letter ? Letter : (WORD)MapVirtualKeyW(Code, MAPVK_VK_TO_VSC);
    Input.ki.dwFlags = (Letter ? KEYEVENTF_UNICODE : 0) | (Up ? KEYEVENTF_KEYUP : 0);
    if (Code == VK_LWIN || (Code >= VK_PRIOR && Code <= VK_DOWN) || Code == VK_INSERT || Code == VK_DELETE)
        Input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    SendInput(1, &Input, sizeof(Input));
}

static WORD
KeyCode(PCWSTR Name)
{
    static const struct { PCWSTR Name; WORD Code; } Keys[] =
    {
        { L"ctrl", VK_CONTROL }, { L"alt", VK_MENU }, { L"shift", VK_SHIFT }, { L"win", VK_LWIN },
        { L"enter", VK_RETURN }, { L"esc", VK_ESCAPE }, { L"tab", VK_TAB }, { L"space", VK_SPACE },
        { L"backspace", VK_BACK }, { L"delete", VK_DELETE }, { L"insert", VK_INSERT }, { L"home", VK_HOME },
        { L"end", VK_END }, { L"pageup", VK_PRIOR }, { L"pagedown", VK_NEXT }, { L"up", VK_UP },
        { L"down", VK_DOWN }, { L"left", VK_LEFT }, { L"right", VK_RIGHT }, { L"menu", VK_APPS },
        { L"printscreen", VK_SNAPSHOT }, { L"plus", VK_ADD }, { L"minus", VK_SUBTRACT },
        { L"volumeup", VK_VOLUME_UP }, { L"volumedown", VK_VOLUME_DOWN }, { L"mute", VK_VOLUME_MUTE },
    };
    SHORT Scan;
    INT i;

    for (i = 0; i < _countof(Keys); ++i)
    {
        if (!_wcsicmp(Name, Keys[i].Name))
            return Keys[i].Code;
    }
    if ((*Name == L'f' || *Name == L'F') && Name[1])
    {
        i = _wtoi(Name + 1);
        return i >= 1 && i <= 24 ? (WORD)(VK_F1 + i - 1) : 0;
    }
    if (Name[0] && !Name[1])
    {
        Scan = VkKeyScanW(Name[0]);
        return Scan == -1 ? 0 : LOBYTE(Scan);
    }
    return 0;
}

static int
Keys(PCWSTR Combination)
{
    WCHAR Text[128], *Part, *Next;
    WORD Codes[8];
    INT Count = 0, i;

    lstrcpynW(Text, Combination, _countof(Text));
    for (Part = Text; Part && Count < _countof(Codes); Part = Next)
    {
        if ((Next = wcschr(Part, L'+')))
            *Next++ = 0;
        if (!(Codes[Count] = KeyCode(Part)))
        {
            ConPrintf(StdErr, L"No such key: %ls\n", Part);
            return 1;
        }
        ++Count;
    }
    for (i = 0; i < Count; ++i)
    {
        Key(Codes[i], 0, FALSE);
        Sleep(20);
    }
    while (i--)
        Key(Codes[i], 0, TRUE);
    Sleep(50);
    return 0;
}

int
wmain(int argc, WCHAR *argv[])
{
    PCWSTR Command = argc > 1 ? argv[1] : L"";
    HWND hWnd = NULL;
    PCWSTR p;
    int i;

    ConInitStdStreams();
    SetProcessDPIAware();

    if (!_wcsicmp(Command, L"shot") && argc > 2)
    {
        if (argc > 3 && !(hWnd = Window(argv[3])))
            return 1;
        return Shot(argv[2], hWnd);
    }
    if (!_wcsicmp(Command, L"windows"))
    {
        ConPuts(StdOut, L"window    program  place, size         title (* is in front)\n");
        EnumWindows(ListProc, 0);
        return 0;
    }
    if (argc > 2 && (!_wcsicmp(Command, L"controls") || !_wcsicmp(Command, L"front") || !_wcsicmp(Command, L"close")))
    {
        if (!(hWnd = Window(argv[2])))
            return 1;
        if (!_wcsicmp(Command, L"controls"))
        {
            EnumChildWindows(hWnd, ListProc, 1);
            return 0;
        }
        if (!_wcsicmp(Command, L"close"))
            return PostMessageW(hWnd, WM_SYSCOMMAND, SC_CLOSE, 0) ? 0 : 1;
        if (IsIconic(hWnd))
            ShowWindowAsync(hWnd, SW_RESTORE);
        SwitchToThisWindow(hWnd, TRUE);
        Sleep(200);
        return GetForegroundWindow() == hWnd ? 0 : 1;
    }
    if (!_wcsicmp(Command, L"move") && argc > 3)
    {
        MoveTo(_wtoi(argv[2]), _wtoi(argv[3]));
        return 0;
    }
    if (!_wcsicmp(Command, L"click") && argc > 3)
    {
        PCWSTR How = argc > 4 ? argv[4] : L"";
        DWORD Down = !_wcsicmp(How, L"right") ? MOUSEEVENTF_RIGHTDOWN : !_wcsicmp(How, L"middle") ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_LEFTDOWN;

        MoveTo(_wtoi(argv[2]), _wtoi(argv[3]));
        for (i = !_wcsicmp(How, L"double") ? 2 : 1; i; --i)
        {
            Mouse(Down, 0, 0, 0);
            Mouse(Down << 1, 0, 0, 0);
        }
        return 0;
    }
    if (!_wcsicmp(Command, L"drag") && argc > 5)
    {
        LONG x = _wtoi(argv[2]), y = _wtoi(argv[3]), x2 = _wtoi(argv[4]), y2 = _wtoi(argv[5]);

        MoveTo(x, y);
        Mouse(MOUSEEVENTF_LEFTDOWN, 0, 0, 0);
        for (i = 1; i <= 10; ++i)
            MoveTo(x + (x2 - x) * i / 10, y + (y2 - y) * i / 10);
        Mouse(MOUSEEVENTF_LEFTUP, 0, 0, 0);
        return 0;
    }
    if (!_wcsicmp(Command, L"wheel") && argc > 2)
    {
        Mouse(MOUSEEVENTF_WHEEL, 0, 0, (DWORD)(_wtoi(argv[2]) * WHEEL_DELTA));
        return 0;
    }
    if (!_wcsicmp(Command, L"type") && argc > 2)
    {
        for (p = argv[2]; *p; ++p)
        {
            Key(0, *p, FALSE);
            Key(0, *p, TRUE);
            Sleep(10);
        }
        return 0;
    }
    if (!_wcsicmp(Command, L"keys") && argc > 2)
    {
        for (i = 2; i < argc; ++i)
        {
            if (Keys(argv[i]))
                return 1;
        }
        return 0;
    }

    ConPuts(StdOut, g_Usage);
    return argc < 2 || !wcscmp(Command, L"/?") ? 0 : 1;
}
