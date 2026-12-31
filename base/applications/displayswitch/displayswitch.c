/*
 * PROJECT:     PawOS Screen Switcher
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The box for Win+P: this screen, both the same, one big desktop, or the other screen
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Programs and scripts can use it like the one on Windows:
 *   displayswitch /internal, /clone, /extend, /external
 * Positions, the main screen and sizes are in Display Properties, Settings.
 */

#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <windowsx.h>
#include <strsafe.h>
#include <reactos/pawui.h>
#include "resource.h"

#define CLASS_NAME      L"PawOSDisplaySwitch"
#define SETTINGS_KEY    L"Software\\PawOS\\Screens"
#define WM_NEXTCHOICE   (WM_APP + 1)
#define MAX_SCREENS     16

/* Sizes for 96 dpi */
#define BOX_WIDTH       320
#define ROW_HEIGHT      54
#define MARGIN          10
#define NOTE_HEIGHT     28

typedef enum { INTERNAL, CLONE, EXTEND, EXTERNAL, CHOICES } CHOICE;

typedef struct
{
    WCHAR szName[32];
    BOOL bAttached;
    BOOL bPrimary;
    DEVMODEW Mode;      /* the one it has, or the one it would get */
} SCREEN;

/* Where a screen was while the desktop was extended */
typedef struct
{
    LONG x, y, cx, cy;
    BOOL bPrimary;
} PLACE;

static HINSTANCE g_hInstance;
static PAWUI g_Ui;
static SCREEN g_Screens[MAX_SCREENS];
static INT g_cScreens;
static INT g_Now = -1, g_Hot = -1;
static UINT g_uNote;

/* The mode for a screen that is off: the one it had before, or else its biggest one */
static BOOL
FindMode(PCWSTR pszName, DEVMODEW *pMode)
{
    DEVMODEW dm;
    ULONGLONG ullBest = 0, ullValue;
    DWORD i;

    ZeroMemory(pMode, sizeof(*pMode));
    pMode->dmSize = sizeof(*pMode);
    if (EnumDisplaySettingsExW(pszName, ENUM_REGISTRY_SETTINGS, pMode, 0) && pMode->dmPelsWidth >= 640)
        return TRUE;

    for (i = 0; ; i++)
    {
        ZeroMemory(&dm, sizeof(dm));
        dm.dmSize = sizeof(dm);
        if (!EnumDisplaySettingsExW(pszName, i, &dm, 0))
            break;

        /* Size first, then colors, then 60 pictures a second */
        ullValue = ((ULONGLONG)dm.dmPelsWidth * dm.dmPelsHeight << 16) |
                   (dm.dmBitsPerPel << 8) | (dm.dmDisplayFrequency == 60);
        if (ullValue > ullBest)
        {
            ullBest = ullValue;
            *pMode = dm;
        }
    }
    return ullBest != 0;
}

static VOID
LoadScreens(VOID)
{
    DISPLAY_DEVICEW Device, Monitor;
    SCREEN *Screen;
    DWORD i;

    g_cScreens = 0;
    Device.cb = sizeof(Device);
    for (i = 0; g_cScreens < MAX_SCREENS && EnumDisplayDevicesW(NULL, i, &Device, 0); i++)
    {
        Screen = &g_Screens[g_cScreens];
        if (Device.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER)
            continue;

        StringCchCopyW(Screen->szName, _countof(Screen->szName), Device.DeviceName);
        Screen->bAttached = (Device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) != 0;
        Screen->bPrimary = (Device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0;

        if (Screen->bAttached)
        {
            ZeroMemory(&Screen->Mode, sizeof(Screen->Mode));
            Screen->Mode.dmSize = sizeof(Screen->Mode);
            if (!EnumDisplaySettingsExW(Screen->szName, ENUM_CURRENT_SETTINGS, &Screen->Mode, 0))
                continue;
        }
        else
        {
            /* Is there anything to look at? */
            Monitor.cb = sizeof(Monitor);
            if (!EnumDisplayDevicesW(Screen->szName, 0, &Monitor, 0) || !FindMode(Screen->szName, &Screen->Mode))
                continue;
        }
        g_cScreens++;
    }
}

static INT
GetChoice(VOID)
{
    INT i, cOn = 0, cPlaces = 0;

    for (i = 0; i < g_cScreens; i++)
    {
        if (!g_Screens[i].bAttached)
            continue;
        cOn++;
        if (g_Screens[i].bPrimary || g_Screens[i].Mode.dmPosition.x != 0 || g_Screens[i].Mode.dmPosition.y != 0)
            cPlaces++;
    }

    if (cPlaces > 1)
        return EXTEND;
    if (cOn > 1)
        return CLONE;
    return g_cScreens > 0 && g_Screens[0].bAttached ? INTERNAL : EXTERNAL;
}

static VOID
RememberPlaces(VOID)
{
    PLACE Place;
    HKEY hKey;
    INT i;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, SETTINGS_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return;

    for (i = 0; i < g_cScreens; i++)
    {
        Place.x = g_Screens[i].Mode.dmPosition.x;
        Place.y = g_Screens[i].Mode.dmPosition.y;
        Place.cx = g_Screens[i].Mode.dmPelsWidth;
        Place.cy = g_Screens[i].Mode.dmPelsHeight;
        Place.bPrimary = g_Screens[i].bPrimary;
        if (g_Screens[i].bAttached)
            RegSetValueExW(hKey, g_Screens[i].szName, 0, REG_BINARY, (PBYTE)&Place, sizeof(Place));
        else
            RegDeleteValueW(hKey, g_Screens[i].szName);
    }
    RegCloseKey(hKey);
}

/* FALSE if this set of screens wasn't extended before */
static BOOL
RecallPlaces(PLACE *Places)
{
    DWORD dwType, cb;
    BOOL bRet = TRUE;
    INT i, cPrimary = 0;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, SETTINGS_KEY, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return FALSE;

    for (i = 0; i < g_cScreens && bRet; i++)
    {
        cb = sizeof(*Places);
        bRet = RegQueryValueExW(hKey, g_Screens[i].szName, NULL, &dwType, (PBYTE)&Places[i], &cb) == ERROR_SUCCESS &&
               dwType == REG_BINARY && cb == sizeof(*Places) &&
               Places[i].cx == (LONG)g_Screens[i].Mode.dmPelsWidth &&
               Places[i].cy == (LONG)g_Screens[i].Mode.dmPelsHeight;
        if (bRet && Places[i].bPrimary)
            cPrimary++;
    }
    RegCloseKey(hKey);
    return bRet && cPrimary == 1;
}

static BOOL
SaveScreen(const SCREEN *Screen, BOOL bOn, LONG x, LONG y, BOOL bPrimary)
{
    DEVMODEW dm;

    ZeroMemory(&dm, sizeof(dm));
    dm.dmSize = sizeof(dm);
    dm.dmFields = DM_POSITION | DM_PELSWIDTH | DM_PELSHEIGHT;
    if (bOn)
    {
        dm.dmFields |= DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
        dm.dmPelsWidth = Screen->Mode.dmPelsWidth;
        dm.dmPelsHeight = Screen->Mode.dmPelsHeight;
        dm.dmBitsPerPel = Screen->Mode.dmBitsPerPel;
        dm.dmDisplayFrequency = Screen->Mode.dmDisplayFrequency;
        dm.dmPosition.x = x;
        dm.dmPosition.y = y;
    }
    return ChangeDisplaySettingsExW(Screen->szName, &dm, NULL,
                                    CDS_UPDATEREGISTRY | CDS_NORESET | (bPrimary ? CDS_SET_PRIMARY : 0),
                                    NULL) == DISP_CHANGE_SUCCESSFUL;
}

static BOOL
Apply(INT Choice)
{
    PLACE Places[MAX_SCREENS];
    INT i, iPass, Now = GetChoice();
    LONG Right = 0;
    BOOL bOn;

    if (Choice == Now || (Choice != INTERNAL && g_cScreens < 2))
        return Choice == Now;

    if (Now == EXTEND)
        RememberPlaces();

    ZeroMemory(Places, sizeof(Places));
    if (Choice != EXTEND || !RecallPlaces(Places))
    {
        ZeroMemory(Places, sizeof(Places));
        Places[Choice == EXTERNAL ? 1 : 0].bPrimary = TRUE;
        for (i = 0; i < g_cScreens && Choice == EXTEND; i++)
        {
            Places[i].x = Right;
            Right += g_Screens[i].Mode.dmPelsWidth;
        }
    }

    /* First the main one, because that moves the others */
    for (iPass = 0; iPass < 2; iPass++)
    {
        for (i = 0; i < g_cScreens; i++)
        {
            if (Places[i].bPrimary != (iPass == 0))
                continue;
            bOn = Choice == CLONE || Choice == EXTEND || Places[i].bPrimary;
            if (!SaveScreen(&g_Screens[i], bOn, Places[i].x, Places[i].y, Places[i].bPrimary))
                return FALSE;
        }
    }
    return ChangeDisplaySettingsExW(NULL, NULL, NULL, 0, NULL) == DISP_CHANGE_SUCCESSFUL;
}

static RECT
Box(INT Left, INT Top, INT Right, INT Bottom)
{
    RECT rc;

    SetRect(&rc, PawUi_Scale(&g_Ui, Left), PawUi_Scale(&g_Ui, Top), PawUi_Scale(&g_Ui, Right), PawUi_Scale(&g_Ui, Bottom));
    return rc;
}

static RECT
Row(INT i)
{
    return Box(MARGIN, MARGIN + i * ROW_HEIGHT, BOX_WIDTH - MARGIN, MARGIN + (i + 1) * ROW_HEIGHT - 4);
}

/* Two little screens. The ones that show something are filled. */
static VOID
DrawScreens(HDC hdc, INT Choice, const RECT *Rect, COLORREF Color)
{
    RECT rc;
    INT i, cx = PawUi_Scale(&g_Ui, 22), cy = PawUi_Scale(&g_Ui, 15), Foot = PawUi_Scale(&g_Ui, 4);
    BOOL bOn;

    for (i = 0; i < 2; i++)
    {
        bOn = Choice == CLONE || Choice == EXTEND || (Choice == INTERNAL ? i == 0 : i == 1);
        rc.left = Rect->left + i * (cx + (Choice == EXTEND ? 1 : PawUi_Scale(&g_Ui, 5)));
        rc.top = (Rect->top + Rect->bottom - cy - Foot) / 2;
        rc.right = rc.left + cx;
        rc.bottom = rc.top + cy;
        PawUi_RoundRect(hdc, &rc, PawUi_Scale(&g_Ui, 2), Color, Color, bOn ? 256 : 0, Color, bOn ? 256 : 120);

        /* The foot */
        rc.left += cx / 2 - PawUi_Scale(&g_Ui, 5);
        rc.right = rc.left + PawUi_Scale(&g_Ui, 10);
        rc.top = rc.bottom + Foot / 2;
        rc.bottom = rc.top + max(1, Foot / 2);
        PawUi_RoundRect(hdc, &rc, 1, Color, Color, bOn ? 256 : 120, Color, 0);
    }
}

static VOID
Paint(HDC hdc, const RECT *Client)
{
    WCHAR szText[128];
    COLORREF Text;
    RECT rc, rcRow;
    UINT State;
    INT i;

    FillRect(hdc, Client, g_Ui.FaceBrush);

    for (i = 0; i < CHOICES; i++)
    {
        rcRow = Row(i);
        State = (i == g_Now ? PAWUI_CHOSEN : 0) | (i == g_Hot ? PAWUI_HOT : 0);
        if (g_cScreens < 2 && i != INTERNAL)
            State = PAWUI_DISABLED;
        PawUi_Row(&g_Ui, hdc, &rcRow, State);
        Text = (State & PAWUI_DISABLED) ? g_Ui.Dim : PawUi_RowText(&g_Ui, State);

        rc = rcRow;
        rc.left += PawUi_Scale(&g_Ui, 14);
        DrawScreens(hdc, i, &rc, Text);

        rc.left += PawUi_Scale(&g_Ui, 66);
        rc.bottom = (rcRow.top + rcRow.bottom) / 2;
        rc.top += PawUi_Scale(&g_Ui, 4);
        LoadStringW(g_hInstance, IDS_CHOICE + 2 * i, szText, _countof(szText));
        PawUi_Text(&g_Ui, hdc, g_Ui.Bold, Text, szText, &rc, 0);
        rc.top = rc.bottom;
        rc.bottom = rcRow.bottom - PawUi_Scale(&g_Ui, 4);
        LoadStringW(g_hInstance, IDS_CHOICE + 2 * i + 1, szText, _countof(szText));
        PawUi_Text(&g_Ui, hdc, g_Ui.Font, (State & PAWUI_CHOSEN) ? Text : g_Ui.Dim, szText, &rc, 0);
    }

    if (g_uNote)
    {
        rc = Box(MARGIN + 14, MARGIN + CHOICES * ROW_HEIGHT, BOX_WIDTH - MARGIN, MARGIN + CHOICES * ROW_HEIGHT + NOTE_HEIGHT - 6);
        LoadStringW(g_hInstance, g_uNote, szText, _countof(szText));
        PawUi_Text(&g_Ui, hdc, g_Ui.Font, g_uNote == IDS_FAILED ? g_Ui.Danger : g_Ui.Dim, szText, &rc, 0);
    }
}

/* In the middle of the main screen, as big as the letters need */
static VOID
PlaceWindow(HWND hWnd)
{
    RECT rc = Box(0, 0, BOX_WIDTH, 2 * MARGIN + CHOICES * ROW_HEIGHT - 4 + (g_uNote ? NOTE_HEIGHT : 0));

    AdjustWindowRectEx(&rc, GetWindowLongW(hWnd, GWL_STYLE), FALSE, GetWindowLongW(hWnd, GWL_EXSTYLE));
    rc.right -= rc.left;
    rc.bottom -= rc.top;
    SetWindowPos(hWnd, HWND_TOPMOST, (GetSystemMetrics(SM_CXSCREEN) - rc.right) / 2,
                 (GetSystemMetrics(SM_CYSCREEN) - rc.bottom) / 2, rc.right, rc.bottom, SWP_NOACTIVATE);
    InvalidateRect(hWnd, NULL, FALSE);
}

static VOID
Reload(HWND hWnd)
{
    LoadScreens();
    g_Now = GetChoice();
    g_uNote = g_cScreens < 2 ? IDS_ONLYONE : 0;
    PlaceWindow(hWnd);
}

static VOID
Choose(HWND hWnd, INT Choice)
{
    if (Choice < 0 || (g_cScreens < 2 && Choice != INTERNAL))
        return;

    if (Apply(Choice))
    {
        DestroyWindow(hWnd);
        return;
    }
    Reload(hWnd);
    g_uNote = IDS_FAILED;
    PlaceWindow(hWnd);
}

static VOID
MoveHot(HWND hWnd, INT Step)
{
    if (g_cScreens < 2)
        return;
    g_Hot = ((g_Hot < 0 ? g_Now : g_Hot) + Step + CHOICES) % CHOICES;
    InvalidateRect(hWnd, NULL, FALSE);
}

static LRESULT CALLBACK
WndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_CREATE:
            PawUi_Load(&g_Ui, hWnd);
            Reload(hWnd);
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            PawUi_Load(&g_Ui, hWnd);
            PlaceWindow(hWnd);
            break;

        case WM_DISPLAYCHANGE:
            Reload(hWnd);
            break;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            RECT rc;
            HDC hdc = BeginPaint(hWnd, &ps), hdcMem;
            HBITMAP hBitmap;
            HGDIOBJ hOld;

            GetClientRect(hWnd, &rc);
            hdcMem = CreateCompatibleDC(hdc);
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
        case WM_LBUTTONUP:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            static POINT ptLast = { -1, -1 };
            INT i, Hot = -1;
            RECT rc;

            /* The box opened under a pointer that rests: that's not a choice */
            if (Msg == WM_MOUSEMOVE)
            {
                BOOL bFirst = ptLast.x == -1 && ptLast.y == -1;
                BOOL bSame = ptLast.x == pt.x && ptLast.y == pt.y;

                ptLast = pt;
                if (bFirst || bSame)
                    return 0;
            }

            if (Msg != WM_MOUSELEAVE)
            {
                TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hWnd, 0 };
                TrackMouseEvent(&Track);
                for (i = 0; i < CHOICES; i++)
                {
                    rc = Row(i);
                    if (PtInRect(&rc, pt))
                        Hot = i;
                }
            }
            if (Hot != g_Hot)
            {
                g_Hot = Hot;
                InvalidateRect(hWnd, NULL, FALSE);
            }
            if (Msg == WM_LBUTTONUP)
                Choose(hWnd, Hot);
            return 0;
        }

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE)
                DestroyWindow(hWnd);
            else if (wParam == VK_DOWN || wParam == VK_TAB || wParam == 'P')
                MoveHot(hWnd, 1);
            else if (wParam == VK_UP)
                MoveHot(hWnd, -1);
            else if (wParam == VK_RETURN || wParam == VK_SPACE)
                Choose(hWnd, g_Hot);
            return 0;

        /* Win+P once more */
        case WM_NEXTCHOICE:
            MoveHot(hWnd, 1);
            SetForegroundWindow(hWnd);
            return 0;

        /* Clicking somewhere else closes it */
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE)
                PostMessageW(hWnd, WM_CLOSE, 0, 0);
            return 0;

        case WM_DESTROY:
            PawUi_Free(&g_Ui);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

int WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow)
{
    static const PCWSTR Words[CHOICES] = { L"internal", L"clone", L"extend", L"external" };
    WCHAR szTitle[64];
    WNDCLASSW Class = { 0 };
    HWND hWnd;
    MSG Msg;
    INT i;

    g_hInstance = hInstance;

    while (*lpCmdLine == L' ' || *lpCmdLine == L'/' || *lpCmdLine == L'-')
        lpCmdLine++;
    for (i = 0; i < CHOICES; i++)
    {
        if (!_wcsnicmp(lpCmdLine, Words[i], wcslen(Words[i])))
        {
            LoadScreens();
            return Apply(i) ? 0 : 1;
        }
    }

    hWnd = FindWindowW(CLASS_NAME, NULL);
    if (hWnd)
    {
        SendMessageW(hWnd, WM_NEXTCHOICE, 0, 0);
        return 0;
    }

    Class.lpfnWndProc = WndProc;
    Class.hInstance = hInstance;
    Class.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_DISPLAYSWITCH));
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.lpszClassName = CLASS_NAME;
    RegisterClassW(&Class);

    LoadStringW(hInstance, IDS_TITLE, szTitle, _countof(szTitle));
    hWnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, CLASS_NAME, szTitle, WS_POPUP | WS_CAPTION | WS_SYSMENU,
                           0, 0, 100, 100, NULL, NULL, hInstance, NULL);
    if (!hWnd)
        return 1;
    ShowWindow(hWnd, SW_SHOW);
    SetForegroundWindow(hWnd);

    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&Msg);
        DispatchMessageW(&Msg);
    }
    return 0;
}
