/*
 * PROJECT:     Pawparazzi, PawOS's screenshots and recordings
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Choosing a window or a part of the screen
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include "snap.h"

CPicked g_Picked;

static HWND s_hwnd;
static CCanvas s_Fonts;
static HBITMAP s_hbmScreen, s_hbmDim;
static INT s_x, s_y, s_cx, s_cy;            /* all screens together */
static POINT s_From, s_To;
static BOOL s_Down, s_Dragged;
static What s_What;
static RECT s_rcWindow;
static HWND s_Window;
static std::vector<std::pair<HWND, RECT>> s_Windows;

HBITMAP GrabScreen(const RECT &area, BOOL pointer)
{
    INT cx = area.right - area.left, cy = area.bottom - area.top;
    HDC hdc = GetDC(NULL), mem = CreateCompatibleDC(hdc);
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
    void *bits;
    HBITMAP hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (hbm)
    {
        HGDIOBJ old = SelectObject(mem, hbm);
        BitBlt(mem, 0, 0, cx, cy, hdc, area.left, area.top, SRCCOPY | CAPTUREBLT);
        CURSORINFO ci = { sizeof(ci) };
        ICONINFO ii;
        if (pointer && GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) && GetIconInfo(ci.hCursor, &ii))
        {
            DrawIconEx(mem, ci.ptScreenPos.x - ii.xHotspot - area.left, ci.ptScreenPos.y - ii.yHotspot - area.top, ci.hCursor,
                       0, 0, 0, NULL, DI_NORMAL);
            if (ii.hbmColor)
                DeleteObject(ii.hbmColor);
            DeleteObject(ii.hbmMask);
        }
        SelectObject(mem, old);
        GdiFlush();
    }
    DeleteDC(mem);
    ReleaseDC(NULL, hdc);
    return hbm;
}

static BOOL CALLBACK CountWindow(HWND hwnd, LPARAM)
{
    RECT rc;
    WCHAR name[64] = L"";
    if (hwnd == s_hwnd || !IsWindowVisible(hwnd) || IsIconic(hwnd) || !GetWindowRect(hwnd, &rc) || IsRectEmpty(&rc))
        return TRUE;
    GetClassNameW(hwnd, name, _countof(name));
    if (!lstrcmpW(name, L"Progman") || !lstrcmpW(name, L"WorkerW"))
        return TRUE;
    s_Windows.push_back({ hwnd, rc });
    return s_Windows.size() < 256;
}

static void FindWindowAt(POINT pt)
{
    pt.x += s_x;
    pt.y += s_y;
    s_Window = NULL;
    SetRectEmpty(&s_rcWindow);
    for (const auto &w : s_Windows)
    {
        if (!PtInRect(&w.second, pt))
            continue;
        s_Window = w.first;
        s_rcWindow = w.second;
        RECT all = { s_x, s_y, s_x + s_cx, s_y + s_cy };
        IntersectRect(&s_rcWindow, &s_rcWindow, &all);
        OffsetRect(&s_rcWindow, -s_x, -s_y);
        return;
    }
}

static RECT Chosen()
{
    if (!s_Dragged)
        return s_rcWindow;
    RECT rc = { min(s_From.x, s_To.x), min(s_From.y, s_To.y), max(s_From.x, s_To.x) + 1, max(s_From.y, s_To.y) + 1 };
    return rc;
}

static void Finish(BOOL picked)
{
    RECT rc = Chosen(), all = { 0, 0, s_cx, s_cy };
    if (picked)
        picked = IntersectRect(&rc, &rc, &all) && rc.right - rc.left >= 16 && rc.bottom - rc.top >= 16;
    OffsetRect(&rc, s_x, s_y);
    g_Picked.Area = rc;
    g_Picked.Window = s_Dragged ? NULL : s_Window;
    /* first of all: hiding the window says WM_ACTIVATE to it, which must not end up here again */
    HBITMAP screen = s_hbmScreen;
    s_hbmScreen = NULL;
    SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_ARROW));   /* or the cross would be in the picture */
    ShowWindow(s_hwnd, SW_HIDE);
    DeleteObject(screen);
    DeleteObject(s_hbmDim);
    s_hbmDim = NULL;
    s_Windows.clear();
    PostMessageW(g_hwnd, WM_PICKED, picked, 0);
}

static void Paint(HDC hdc, const RECT &part)
{
    INT w = part.right - part.left, h = part.bottom - part.top;
    if (w <= 0 || h <= 0)
        return;
    HDC mem = CreateCompatibleDC(hdc), from = CreateCompatibleDC(hdc);
    HBITMAP hbm = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ old = SelectObject(mem, hbm), old2 = SelectObject(from, s_hbmDim);
    BitBlt(mem, 0, 0, w, h, from, part.left, part.top, SRCCOPY);
    SetViewportOrgEx(mem, -part.left, -part.top, NULL);
    RECT rc = Chosen();
    if (!IsRectEmpty(&rc))
    {
        SelectObject(from, s_hbmScreen);
        BitBlt(mem, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, from, rc.left, rc.top, SRCCOPY);
        HBRUSH pink = CreateSolidBrush(RGB(255, 92, 170));
        RECT frame = rc;
        for (INT i = 0; i < 2; i++)
        {
            InflateRect(&frame, 1, 1);
            FrameRect(mem, &frame, pink);
        }
        DeleteObject(pink);
    }

    /* how big it is, or what to do */
    std::wstring text;
    if (s_Dragged)
        text = std::to_wstring(rc.right - rc.left) + L" x " + std::to_wstring(rc.bottom - rc.top);
    else
        text = Str(s_What == WHAT_WINDOW ? IDS_S_PICK_WINDOW : IDS_S_PICK_PART);
    HGDIOBJ oldFont = SelectObject(mem, s_Fonts.Bold);
    SIZE size;
    GetTextExtentPoint32W(mem, text.c_str(), (INT)text.size(), &size);
    INT x = -s_x + (GetSystemMetrics(SM_CXSCREEN) - size.cx - 28) / 2, y = -s_y + 24;
    if (s_Dragged)
    {
        x = max(4, min((INT)rc.left, s_cx - (INT)size.cx - 32));
        y = rc.top >= size.cy + 18 ? rc.top - size.cy - 16 : rc.top + 8;
    }
    RECT box = { x, y, x + size.cx + 28, y + size.cy + 12 };
    HBRUSH brush = CreateSolidBrush(RGB(24, 18, 44));
    FillRect(mem, &box, brush);
    DeleteObject(brush);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, RGB(255, 255, 255));
    DrawTextW(mem, text.c_str(), -1, &box, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(mem, oldFont);

    SetViewportOrgEx(mem, 0, 0, NULL);
    BitBlt(hdc, part.left, part.top, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    SelectObject(from, old2);
    DeleteObject(hbm);
    DeleteDC(mem);
    DeleteDC(from);
}

/* Only what changed, or a big screen would crawl */
static void Update(const RECT &before)
{
    RECT now = Chosen(), both;
    UnionRect(&both, &before, &now);
    InflateRect(&both, 4, 64);
    both.right = max(both.right, both.left + 260);
    both.left = min(both.left, both.right - 260);
    InvalidateRect(s_hwnd, &both, FALSE);
}

static LRESULT CALLBACK PickProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    if (!s_hbmScreen)
        return DefWindowProcW(hwnd, message, wParam, lParam);
    switch (message)
    {
        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            Paint(hdc, ps.rcPaint);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_LBUTTONDOWN:
            s_Down = TRUE;
            s_From = s_To = pt;
            SetCapture(hwnd);
            return 0;

        case WM_MOUSEMOVE:
        {
            RECT before = Chosen();
            if (s_Down)
            {
                s_To = pt;
                if (!s_Dragged && (abs(pt.x - s_From.x) > 4 || abs(pt.y - s_From.y) > 4))
                {
                    s_Dragged = TRUE;
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
            }
            else
            {
                FindWindowAt(pt);
                if (EqualRect(&before, &s_rcWindow))
                    return 0;
            }
            Update(before);
            return 0;
        }

        case WM_LBUTTONUP:
            if (s_Down)
            {
                s_Down = FALSE;
                ReleaseCapture();
                Finish(TRUE);
            }
            return 0;

        case WM_RBUTTONUP:
            Finish(FALSE);
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE)
                Finish(FALSE);
            return 0;

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE)
                Finish(FALSE);
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void Pick_Start(What what)
{
    if (s_hbmScreen)
        return;
    s_What = what;
    s_Fonts.ReadColors();
    if (!s_hwnd)
    {
        WNDCLASSEXW wc = { sizeof(wc) };
        wc.lpfnWndProc = PickProc;
        wc.hInstance = g_hInstance;
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_CROSS);
        wc.lpszClassName = L"PawSnapPick";
        RegisterClassExW(&wc);
        s_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, NULL, WS_POPUP, 0, 0, 10, 10, NULL, NULL,
                                 g_hInstance, NULL);
    }
    s_x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    s_y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    s_cx = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    s_cy = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    RECT all = { s_x, s_y, s_x + s_cx, s_y + s_cy };
    HBITMAP screen = GrabScreen(all, FALSE);
    s_hbmDim = GrabScreen(all, FALSE);
    BITMAP bm = { };
    if (!screen || !s_hbmDim || !GetObjectW(s_hbmDim, sizeof(bm), &bm))
    {
        DeleteObject(screen);
        DeleteObject(s_hbmDim);
        s_hbmDim = NULL;
        PostMessageW(g_hwnd, WM_PICKED, FALSE, 0);
        return;
    }
    DWORD *dim = (DWORD *)bm.bmBits;
    for (INT i = 0; i < s_cx * s_cy; i++)
        dim[i] = (dim[i] >> 1) & 0x7F7F7F;
    s_hbmScreen = screen;
    s_Windows.clear();
    EnumWindows(CountWindow, 0);

    POINT pt;
    GetCursorPos(&pt);
    pt.x -= s_x;
    pt.y -= s_y;
    s_Down = s_Dragged = FALSE;
    FindWindowAt(pt);
    SetWindowPos(s_hwnd, HWND_TOPMOST, s_x, s_y, s_cx, s_cy, SWP_SHOWWINDOW);
    SetForegroundWindow(s_hwnd);
    SetFocus(s_hwnd);
}
