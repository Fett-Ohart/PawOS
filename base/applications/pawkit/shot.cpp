/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Win+Shift+S: drag a box, and that part of the screen is copied and saved
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include <math.h>
#include <gdiplus.h>
#include "canvas.h"
#include "find.h"
#include "clip.h"

using namespace Gdiplus;
using namespace Gdiplus::DllExports;

#define TIMER_TOAST 1

static HWND s_hwnd, s_hwndToast;
static HBITMAP s_hbmScreen, s_hbmDim;
static INT s_x, s_y, s_cx, s_cy;            /* all screens together */
static POINT s_From, s_To;
static BOOL s_Down, s_Dragged;
static RECT s_rcWindow;                     /* the window under the mouse: a click takes all of it */
static HWND *s_Windows;
static RECT *s_Rects;
static INT s_cWindows;

static CCanvas s_ToastCanvas;
static WCHAR s_ToastTitle[128], s_ToastLine[256], s_ToastPath[MAX_PATH];

/***** a note in the corner *****/

static LRESULT CALLBACK ToastProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    CCanvas &c = s_ToastCanvas;
    switch (message)
    {
        case WM_ERASEBKGND:
            return TRUE;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (c.hdc)
            {
                c.Clear();
                RECT title = { c.S(30), c.S(24), c.cx - c.S(28), c.S(46) }, line = { c.S(30), c.S(46), c.cx - c.S(28), c.S(68) };
                c.Text(c.Bold, c.Words, s_ToastTitle, title);
                c.Text(c.Small, c.Sub, s_ToastLine, line);
                c.Show(hdc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_LBUTTONUP:
            if (s_ToastPath[0])
            {
                /* a picture opens where it can be drawn on */
                WCHAR params[MAX_PATH + 16];
                StringCchPrintfW(params, _countof(params), L"/draw \"%s\"", s_ToastPath);
                if (lstrcmpiW(PathFindExtensionW(s_ToastPath), L".png") || !Snap_Run(params))
                    ShellExecuteW(NULL, NULL, s_ToastPath, NULL, NULL, SW_SHOWNORMAL);
            }
            /* fall through */
        case WM_TIMER:
            KillTimer(hwnd, TIMER_TOAST);
            ShowWindow(hwnd, SW_HIDE);
            c.Free();
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

/* path is what a click on it opens, or NULL */
void Toast(LPCWSTR title, LPCWSTR line, LPCWSTR path)
{
    CCanvas &c = s_ToastCanvas;
    ShowWindow(s_hwndToast, SW_HIDE);
    lstrcpynW(s_ToastTitle, title, _countof(s_ToastTitle));
    lstrcpynW(s_ToastLine, line, _countof(s_ToastLine));
    lstrcpynW(s_ToastPath, path ? path : L"", _countof(s_ToastPath));
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    c.ReadColors();
    INT cx = c.S(360), cy = c.S(92), x = work.right - cx, y = work.bottom - cy;
    if (!c.Glass(x, y, cx, cy, c.S(14)))
        return;
    SetWindowPos(s_hwndToast, HWND_TOPMOST, x, y, cx, cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(s_hwndToast, NULL, FALSE);
    SetTimer(s_hwndToast, TIMER_TOAST, 5000, NULL);
}

/***** keeping the picture *****/

static BOOL SavePng(HBITMAP hbm, LPWSTR path)
{
    static const CLSID png = { 0x557cf406, 0x1a04, 0x11d3, { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e } };
    WCHAR folder[MAX_PATH], name[64], pattern[64], sub[64];
    SYSTEMTIME st;
    if (!SHGetSpecialFolderPathW(NULL, folder, CSIDL_MYPICTURES, TRUE))
        return FALSE;
    LoadStringW(g_hInstance, IDS_SHOT_FOLDER, sub, _countof(sub));
    PathAppendW(folder, sub);
    CreateDirectoryW(folder, NULL);
    GetLocalTime(&st);
    LoadStringW(g_hInstance, IDS_SHOT_NAME, pattern, _countof(pattern));
    StringCchPrintfW(name, _countof(name), pattern, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    if (!PathCombineW(path, folder, name))
        return FALSE;

    ULONG_PTR token;
    GdiplusStartupInput input;
    if (GdiplusStartup(&token, &input, NULL) != Ok)
        return FALSE;
    GpBitmap *bitmap = NULL;
    BOOL done = GdipCreateBitmapFromHBITMAP(hbm, NULL, &bitmap) == Ok &&
                GdipSaveImageToFile(bitmap, path, &png, NULL) == Ok;
    if (bitmap)
        GdipDisposeImage(bitmap);
    GdiplusShutdown(token);
    if (!done)
        DeleteFileW(path);
    return done;
}

static BOOL CopyPicture(HBITMAP hbm, INT cx, INT cy)
{
    SIZE_T line = ((SIZE_T)cx * 3 + 3) & ~3, size = sizeof(BITMAPINFOHEADER) + line * cy;
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size);
    if (!hMem)
        return FALSE;
    BITMAPINFOHEADER *bih = (BITMAPINFOHEADER *)GlobalLock(hMem);
    bih->biSize = sizeof(*bih);
    bih->biWidth = cx;
    bih->biHeight = cy;
    bih->biPlanes = 1;
    bih->biBitCount = 24;
    bih->biSizeImage = (DWORD)(line * cy);
    HDC hdc = GetDC(NULL);
    GetDIBits(hdc, hbm, 0, cy, bih + 1, (BITMAPINFO *)bih, DIB_RGB_COLORS);
    ReleaseDC(NULL, hdc);
    GlobalUnlock(hMem);
    BOOL done = FALSE;
    if (OpenClipboard(s_hwnd))
    {
        EmptyClipboard();
        done = SetClipboardData(CF_DIB, hMem) != NULL;
        CloseClipboard();
    }
    if (!done)
        GlobalFree(hMem);
    return done;
}

static void Finish()
{
    ShowWindow(s_hwnd, SW_HIDE);
    DeleteObject(s_hbmScreen);
    DeleteObject(s_hbmDim);
    s_hbmScreen = s_hbmDim = NULL;
    delete[] s_Windows;
    delete[] s_Rects;
    s_Windows = NULL;
    s_Rects = NULL;
    s_cWindows = 0;
}

static void Take(RECT rc)
{
    RECT all = { 0, 0, s_cx, s_cy };
    if (!IntersectRect(&rc, &rc, &all))
    {
        Finish();
        return;
    }
    INT cx = rc.right - rc.left, cy = rc.bottom - rc.top;
    HDC hdc = GetDC(NULL), from = CreateCompatibleDC(hdc), to = CreateCompatibleDC(hdc);
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 24, BI_RGB } };
    void *bits;
    HBITMAP hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ old1 = SelectObject(from, s_hbmScreen), old2 = SelectObject(to, hbm);
    BitBlt(to, 0, 0, cx, cy, from, rc.left, rc.top, SRCCOPY);
    GdiFlush();
    SelectObject(from, old1);
    SelectObject(to, old2);
    DeleteDC(from);
    DeleteDC(to);
    ReleaseDC(NULL, hdc);
    Finish();
    if (!hbm)
        return;

    WCHAR path[MAX_PATH], title[128], line[128];
    BOOL copied = CopyPicture(hbm, cx, cy), saved = SavePng(hbm, path);
    DeleteObject(hbm);
    LoadStringW(g_hInstance, copied ? IDS_SHOT_COPIED : saved ? IDS_SHOT_ONLYSAVED : IDS_SHOT_FAILED, title, _countof(title));
    LoadStringW(g_hInstance, saved ? IDS_SHOT_SAVED : IDS_SHOT_NOTSAVED, line, _countof(line));
    Toast(title, line, saved ? path : NULL);
}

/***** choosing *****/

static BOOL CALLBACK CountWindow(HWND hwnd, LPARAM)
{
    RECT rc;
    if (hwnd == s_hwnd || !IsWindowVisible(hwnd) || IsIconic(hwnd) || !GetWindowRect(hwnd, &rc) || IsRectEmpty(&rc))
        return TRUE;
    if (s_cWindows == 256)
        return FALSE;
    OffsetRect(&rc, -s_x, -s_y);
    s_Windows[s_cWindows] = hwnd;
    s_Rects[s_cWindows++] = rc;
    return TRUE;
}

static RECT WindowAt(POINT pt)
{
    for (INT i = 0; i < s_cWindows; i++)
    {
        if (PtInRect(&s_Rects[i], pt))
            return s_Rects[i];
    }
    RECT all = { 0, 0, s_cx, s_cy };
    return all;
}

static RECT Chosen()
{
    if (!s_Dragged)
        return s_rcWindow;
    RECT rc = { min(s_From.x, s_To.x), min(s_From.y, s_To.y), max(s_From.x, s_To.x) + 1, max(s_From.y, s_To.y) + 1 };
    return rc;
}

static void DrawFrame(HDC hdc, const RECT &rc, INT width, COLORREF cr)
{
    HBRUSH brush = CreateSolidBrush(cr);
    RECT sides[] =
    {
        { rc.left - width, rc.top - width, rc.right + width, rc.top }, { rc.left - width, rc.bottom, rc.right + width, rc.bottom + width },
        { rc.left - width, rc.top, rc.left, rc.bottom }, { rc.right, rc.top, rc.right + width, rc.bottom },
    };
    for (INT i = 0; i < 4; i++)
        FillRect(hdc, &sides[i], brush);
    DeleteObject(brush);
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
    SelectObject(from, s_hbmScreen);
    BitBlt(mem, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, from, rc.left, rc.top, SRCCOPY);
    RECT all = { 2, 2, s_cx - 2, s_cy - 2 }, frame;
    if (IntersectRect(&frame, &rc, &all))
        DrawFrame(mem, frame, 2, RGB(255, 92, 170));

    /* how big it is, or what to do */
    WCHAR text[160], pattern[160];
    if (s_Dragged)
        StringCchPrintfW(text, _countof(text), L"%d x %d", rc.right - rc.left, rc.bottom - rc.top);
    else
    {
        LoadStringW(g_hInstance, IDS_SHOT_HOW, pattern, _countof(pattern));
        lstrcpynW(text, pattern, _countof(text));
    }
    HGDIOBJ oldFont = SelectObject(mem, s_ToastCanvas.Bold);
    SIZE size;
    GetTextExtentPoint32W(mem, text, lstrlenW(text), &size);
    INT x, y;
    if (s_Dragged)
    {
        x = max(4, min((INT)rc.left, s_cx - size.cx - 24));
        y = rc.top >= size.cy + 18 ? rc.top - size.cy - 16 : rc.top + 8;
    }
    else
    {
        /* at the top of the main screen */
        x = -s_x + (GetSystemMetrics(SM_CXSCREEN) - size.cx - 20) / 2;
        y = -s_y + 24;
    }
    RECT box = { x, y, x + size.cx + 20, y + size.cy + 10 };
    HBRUSH brush = CreateSolidBrush(RGB(24, 18, 44));
    FillRect(mem, &box, brush);
    DeleteObject(brush);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, RGB(255, 255, 255));
    DrawTextW(mem, text, -1, &box, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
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
    InflateRect(&both, 4, 60);
    if (both.right - both.left < 200)
        both.right = both.left + 200;
    InvalidateRect(s_hwnd, &both, FALSE);
}

static LRESULT CALLBACK ShotProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    switch (message)
    {
        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (s_hbmScreen)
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
            if (!s_hbmScreen)
                return 0;
            RECT before = Chosen();
            if (s_Down)
            {
                s_To = pt;
                if (!s_Dragged && (abs((INT)(pt.x - s_From.x)) > 4 || abs((INT)(pt.y - s_From.y)) > 4))
                {
                    s_Dragged = TRUE;
                    InvalidateRect(hwnd, NULL, FALSE);
                    return 0;
                }
            }
            else
            {
                s_rcWindow = WindowAt(pt);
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
                Take(Chosen());
            }
            return 0;

        case WM_RBUTTONUP:
            Finish();
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE)
                Finish();
            else if (wParam == VK_RETURN)
            {
                RECT all = { 0, 0, s_cx, s_cy };
                Take(all);
            }
            return 0;

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && s_hbmScreen)
                Finish();
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void Shot_Init()
{
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = ShotProc;
    wc.hInstance = g_hInstance;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_CROSS);
    wc.lpszClassName = L"PawKitShot";
    RegisterClassExW(&wc);
    s_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, NULL, WS_POPUP, 0, 0, 10, 10, NULL, NULL,
                             g_hInstance, NULL);
    wc.lpfnWndProc = ToastProc;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"PawKitToast";
    RegisterClassExW(&wc);
    s_hwndToast = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, wc.lpszClassName, NULL, WS_POPUP,
                                  0, 0, 10, 10, NULL, NULL, g_hInstance, NULL);
}

void Shot_Start()
{
    if (s_hbmScreen)
        return;
    ShowWindow(s_hwndToast, SW_HIDE);
    s_ToastCanvas.ReadColors();
    s_x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    s_y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    s_cx = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    s_cy = GetSystemMetrics(SM_CYVIRTUALSCREEN);

    HDC hdc = GetDC(NULL), mem = CreateCompatibleDC(hdc);
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), s_cx, -s_cy, 1, 32, BI_RGB } };
    DWORD *screen = NULL, *dim = NULL;
    s_hbmScreen = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&screen, NULL, 0);
    s_hbmDim = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)&dim, NULL, 0);
    if (s_hbmScreen && s_hbmDim)
    {
        HGDIOBJ old = SelectObject(mem, s_hbmScreen);
        BitBlt(mem, 0, 0, s_cx, s_cy, hdc, s_x, s_y, SRCCOPY | CAPTUREBLT);
        SelectObject(mem, old);
        GdiFlush();
        for (INT i = 0; i < s_cx * s_cy; i++)
            dim[i] = (screen[i] >> 1) & 0x7F7F7F;
    }
    DeleteDC(mem);
    ReleaseDC(NULL, hdc);
    if (!s_hbmScreen || !s_hbmDim)
    {
        Finish();
        return;
    }
    s_Windows = new HWND[256];
    s_Rects = new RECT[256];
    s_cWindows = 0;
    EnumWindows(CountWindow, 0);

    POINT pt;
    GetCursorPos(&pt);
    pt.x -= s_x;
    pt.y -= s_y;
    s_Down = s_Dragged = FALSE;
    s_rcWindow = WindowAt(pt);
    SetWindowPos(s_hwnd, HWND_TOPMOST, s_x, s_y, s_cx, s_cy, SWP_SHOWWINDOW);
    SetForegroundWindow(s_hwnd);
    SetFocus(s_hwnd);
}
