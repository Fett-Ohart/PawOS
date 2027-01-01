/*
 * PROJECT:     PawOS Explorer
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The small sign that shows the brightness of a laptop's screen, and lets it be changed
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * win32k does the brightness keys and tells all windows the new level. Here it is only shown: a sun, a bar, a
 * number, for a moment. The bar can be dragged. The sign never takes the keyboard away from a program.
 */

#include "precomp.h"
#include <reactos/pawui.h>
#include <winioctl.h>
#include <ntddvdeo.h>
#include <drivers/pawlaptop.h>
#include "brightness.h"

#define TIMER_HIDE      1
#define SHOW_AFTER_KEY  1500
#define SHOW_FROM_MENU  6000

/* Planned for 96 dpi */
#define SIGN_WIDTH      280
#define SIGN_HEIGHT     52
#define BAR_LEFT        52
#define BAR_RIGHT       220
#define BAR_THICK       6

static HWND s_hwnd;
static PAWUI s_Ui;
static UINT s_Level;
static BOOL s_bDragging;

/* The door to the brightness, and its levels from dark to bright. The caller closes it. */
static HANDLE OpenDoor(BYTE Levels[256], DWORD *pCount)
{
    static const LPCWSTR Doors[] = { L"\\\\.\\PawBacklight0", L"\\\\.\\PawBacklight1" };

    for (UINT i = 0; i < _countof(Doors); i++)
    {
        HANDLE hDoor = CreateFileW(Doors[i], 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (hDoor == INVALID_HANDLE_VALUE)
            continue;
        if (DeviceIoControl(hDoor, IOCTL_VIDEO_QUERY_SUPPORTED_BRIGHTNESS, NULL, 0, Levels, 256, pCount, NULL) &&
            *pCount >= 2)
        {
            return hDoor;
        }
        CloseHandle(hDoor);
    }
    return INVALID_HANDLE_VALUE;
}

static BOOL ReadLevel(UINT *pLevel)
{
    BYTE Levels[256];
    DISPLAY_BRIGHTNESS Brightness;
    DWORD Count;
    HANDLE hDoor = OpenDoor(Levels, &Count);

    if (hDoor == INVALID_HANDLE_VALUE)
        return FALSE;
    BOOL bOk = DeviceIoControl(hDoor, IOCTL_VIDEO_QUERY_DISPLAY_BRIGHTNESS, NULL, 0,
                               &Brightness, sizeof(Brightness), &Count, NULL);
    CloseHandle(hDoor);
    if (bOk)
        *pLevel = Brightness.ucACBrightness;
    return bOk;
}

static void SetLevel(UINT Wanted)
{
    BYTE Levels[256];
    DISPLAY_BRIGHTNESS Brightness;
    DWORD Count, Best;
    HANDLE hDoor = OpenDoor(Levels, &Count);

    if (hDoor == INVALID_HANDLE_VALUE)
        return;

    /* Zero can mean off, and then nobody finds the way back */
    Best = (Levels[0] == 0 && Count > 2) ? 1 : 0;
    for (DWORD i = Best + 1; i < Count; i++)
    {
        if (abs((int)Levels[i] - (int)Wanted) < abs((int)Levels[Best] - (int)Wanted))
            Best = i;
    }

    if (Levels[Best] != s_Level)
    {
        Brightness.ucDisplayPolicy = DISPLAYPOLICY_BOTH;
        Brightness.ucACBrightness = Brightness.ucDCBrightness = Levels[Best];
        if (DeviceIoControl(hDoor, IOCTL_VIDEO_SET_DISPLAY_BRIGHTNESS, &Brightness, sizeof(Brightness),
                            NULL, 0, &Count, NULL))
        {
            s_Level = Levels[Best];
        }
    }
    CloseHandle(hDoor);
}

static void DrawSign(HWND hwnd, HDC hdcScreen)
{
    RECT rc, rcPart;
    WCHAR Text[16];
    INT Middle, x, Radius, i;

    /* A dot around the sun every 45 degrees, in 1/1000 of the distance */
    static const POINT Rays[] = { {0,-1000}, {707,-707}, {1000,0}, {707,707}, {0,1000}, {-707,707}, {-1000,0}, {-707,-707} };

    GetClientRect(hwnd, &rc);
    HDC hdc = CreateCompatibleDC(hdcScreen);
    HBITMAP hbm = CreateCompatibleBitmap(hdcScreen, rc.right, rc.bottom);
    HGDIOBJ hOld = SelectObject(hdc, hbm);

    FillRect(hdc, &rc, s_Ui.FaceBrush);
    Middle = rc.bottom / 2;

    x = PawUi_Scale(&s_Ui, 27);
    Radius = PawUi_Scale(&s_Ui, 5);
    SetRect(&rcPart, x - Radius, Middle - Radius, x + Radius, Middle + Radius);
    PawUi_RoundRect(hdc, &rcPart, Radius, s_Ui.Text, s_Ui.Text, 256, 0, 0);
    for (i = 0; i < (INT)_countof(Rays); i++)
    {
        INT Far = PawUi_Scale(&s_Ui, 10), Dot = max(1, PawUi_Scale(&s_Ui, 3) / 2);
        INT cx = x + MulDiv(Far, Rays[i].x, 1000), cy = Middle + MulDiv(Far, Rays[i].y, 1000);
        SetRect(&rcPart, cx - Dot, cy - Dot, cx + Dot, cy + Dot);
        PawUi_RoundRect(hdc, &rcPart, Dot, s_Ui.Text, s_Ui.Text, 256, 0, 0);
    }

    SetRect(&rcPart, PawUi_Scale(&s_Ui, BAR_LEFT), Middle - PawUi_Scale(&s_Ui, BAR_THICK) / 2,
            PawUi_Scale(&s_Ui, BAR_RIGHT), 0);
    rcPart.bottom = rcPart.top + PawUi_Scale(&s_Ui, BAR_THICK);
    PawUi_Bar(&s_Ui, hdc, &rcPart, s_Level * 10, s_Ui.Accent);

    SetRect(&rcPart, rcPart.right, 0, rc.right - PawUi_Scale(&s_Ui, 16), rc.bottom);
    StringCchPrintfW(Text, _countof(Text), L"%u%%", s_Level);
    PawUi_Text(&s_Ui, hdc, s_Ui.Bold, s_Ui.Text, Text, &rcPart, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);

    BitBlt(hdcScreen, 0, 0, rc.right, rc.bottom, hdc, 0, 0, SRCCOPY);
    SelectObject(hdc, hOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
}

static void DragTo(HWND hwnd, INT x)
{
    INT Left = PawUi_Scale(&s_Ui, BAR_LEFT), Right = PawUi_Scale(&s_Ui, BAR_RIGHT);

    SetLevel(MulDiv(max(0, min(x - Left, Right - Left)), 100, Right - Left));
    InvalidateRect(hwnd, NULL, FALSE);
}

static LRESULT CALLBACK SignProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            DrawSign(hwnd, hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_LBUTTONDOWN:
            s_bDragging = TRUE;
            SetCapture(hwnd);
            DragTo(hwnd, GET_X_LPARAM(lParam));
            return 0;

        case WM_MOUSEMOVE:
            if (s_bDragging)
                DragTo(hwnd, GET_X_LPARAM(lParam));
            return 0;

        case WM_LBUTTONUP:
            ReleaseCapture();
            return 0;

        case WM_CAPTURECHANGED:
            s_bDragging = FALSE;
            SetTimer(hwnd, TIMER_HIDE, SHOW_AFTER_KEY, NULL);
            return 0;

        case WM_TIMER:
        {
            /* Not while somebody is at it */
            POINT pt;
            RECT rc;
            GetCursorPos(&pt);
            GetWindowRect(hwnd, &rc);
            if (!s_bDragging && !PtInRect(&rc, pt))
            {
                KillTimer(hwnd, TIMER_HIDE);
                ShowWindow(hwnd, SW_HIDE);
            }
            return 0;
        }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

/* Level: what it is now, or PAW_BRIGHTNESS_ASK from the battery's menu */
void ShowBrightness(HWND hwndTray, WPARAM Level)
{
    BOOL bAsk = (Level > 100);
    MONITORINFO Monitor = { sizeof(Monitor) };
    INT cx, cy;

    if (!bAsk)
        s_Level = (UINT)Level;
    else if (!ReadLevel(&s_Level))
        return;

    if (!s_hwnd)
    {
        WNDCLASSW Class = { 0 };
        Class.style = CS_DROPSHADOW;
        Class.lpfnWndProc = SignProc;
        Class.hInstance = hExplorerInstance;
        Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        Class.lpszClassName = L"PawBrightnessSign";
        RegisterClassW(&Class);
        s_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, Class.lpszClassName, NULL,
                                 WS_POPUP, 0, 0, 1, 1, NULL, NULL, hExplorerInstance, NULL);
        if (!s_hwnd)
            return;
    }

    if (!IsWindowVisible(s_hwnd))
    {
        /* The look and the size of the letters may be new since the last time */
        PawUi_Load(&s_Ui, s_hwnd);
        cx = PawUi_Scale(&s_Ui, SIGN_WIDTH);
        cy = PawUi_Scale(&s_Ui, SIGN_HEIGHT);
        GetMonitorInfoW(MonitorFromWindow(hwndTray, MONITOR_DEFAULTTOPRIMARY), &Monitor);
        SetWindowRgn(s_hwnd, CreateRoundRectRgn(0, 0, cx + 1, cy + 1, PawUi_Scale(&s_Ui, 16), PawUi_Scale(&s_Ui, 16)), FALSE);
        SetWindowPos(s_hwnd, HWND_TOPMOST,
                     (Monitor.rcWork.left + Monitor.rcWork.right - cx) / 2,
                     Monitor.rcWork.bottom - cy - PawUi_Scale(&s_Ui, 40),
                     cx, cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    InvalidateRect(s_hwnd, NULL, FALSE);
    UpdateWindow(s_hwnd);
    SetTimer(s_hwnd, TIMER_HIDE, bAsk ? SHOW_FROM_MENU : SHOW_AFTER_KEY, NULL);
}
