/*
 * PROJECT:     PawOS Shell
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Moving wallpaper behind the desktop icons
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * A wallpaper program (Wallpaper Engine, Lively Wallpaper, our own pawlive.exe) sends message 0x052C to the
 * Progman window. The shell then moves the icons into a window of class WorkerW and makes a second, empty WorkerW
 * behind it. The program finds that one with FindWindowEx and puts its own window into it.
 *
 * How the icons end up on top of the moving picture is explained in win32ss/user/ntuser/live.c. Our part: say
 * where the icons are, and blend them with every new picture there. Nothing here runs until a program asks.
 */

#include "shelldesktop.h"
#include <commctrl.h>
#include <shlwapi_undoc.h>
#include "CLiveDesktop.h"

WINE_DEFAULT_DEBUG_CHANNEL(desktop);

#define WM_PAWLIVE_FRAME (WM_USER + 0x5057) /* also in win32ss/include/ntuser.h */
#define TILE 16
#define TIMER_CHECK 1
#define TIMER_START 2

static BOOL IsSpiWallpaper(UINT uMsg, WPARAM wParam)
{
    return uMsg == WM_SETTINGCHANGE && wParam == SPI_SETDESKWALLPAPER;
}

CLiveDesktop::~CLiveDesktop()
{
    End();
    if (m_hwndIcons)
        ::DestroyWindow(m_hwndIcons);
    if (m_hwndBack)
        ::DestroyWindow(m_hwndBack);
}

void CLiveDesktop::Attach(HWND hwndProgman, HWND hwndView)
{
    m_hwndProgman = hwndProgman;
    m_hwndView = hwndView;
}

static HWND CreateWorker(WNDPROC proc, CLiveDesktop *that, DWORD dwExStyle)
{
    HWND hwnd = SHCreateWorkerWindowW(NULL, NULL, WS_EX_TOOLWINDOW | dwExStyle,
                                      WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, NULL, (LONG_PTR)that);
    if (hwnd)
        ::SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)proc);
    return hwnd;
}

/* The answer to message 0x052C. Programs send it more than once */
void CLiveDesktop::Spawn()
{
    RECT rc;
    HWND hwndAbove;

    if (m_hwndBack || !m_hwndView)
        return;

    m_hwndIcons = CreateWorker(IconsProc, this, 0);
    m_hwndBack = CreateWorker(BackProc, this, WS_EX_NOACTIVATE);
    if (!m_hwndIcons || !m_hwndBack)
    {
        if (m_hwndIcons)
            ::DestroyWindow(m_hwndIcons);
        if (m_hwndBack)
            ::DestroyWindow(m_hwndBack);
        m_hwndIcons = m_hwndBack = NULL;
        return;
    }

    ::GetWindowRect(m_hwndProgman, &rc);
    Resize(rc);

    /* From top to bottom: programs, icons, moving wallpaper, Progman */
    HWND hwndFocus = ::GetFocus();
    m_Placing = TRUE;
    hwndAbove = ::GetWindow(m_hwndProgman, GW_HWNDPREV);
    while (hwndAbove && (hwndAbove == m_hwndIcons || hwndAbove == m_hwndBack))
        hwndAbove = ::GetWindow(hwndAbove, GW_HWNDPREV);
    ::SetWindowPos(m_hwndIcons, hwndAbove ? hwndAbove : HWND_TOP, 0, 0, 0, 0,
                   SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    ::SetParent(m_hwndView, m_hwndIcons);
    /* ShowWindow would bring it to the front */
    ::SetWindowPos(m_hwndBack, m_hwndIcons, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    m_Placing = FALSE;
    if (hwndFocus && ::IsChild(m_hwndIcons, hwndFocus))
        ::SetFocus(hwndFocus);

    /* Marks both as the desktop's own for win32k, so that other windows stay above them */
    ::SetPropW(m_hwndIcons, L"PawLiveIcons", NULL);
    ::SetPropW(m_hwndBack, L"PawLiveBack", NULL);

    ::SetTimer(m_hwndBack, TIMER_CHECK, 1000, NULL);
}

/* rc: where Progman is. The wallpaper goes over all screens, behind the taskbar too */
void CLiveDesktop::Resize(const RECT &rc)
{
    if (!m_hwndBack)
        return;

    m_Placing = TRUE;
    ::SetWindowPos(m_hwndIcons, NULL, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, SWP_NOZORDER | SWP_NOACTIVATE);
    ::SetWindowPos(m_hwndBack, NULL,
                   GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                   GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN),
                   SWP_NOZORDER | SWP_NOACTIVATE);
    m_Placing = FALSE;

    if (m_Live)
    {
        End();
        Check();
    }
}

/* Is there a window of a wallpaper program? */
BOOL CLiveDesktop::HasWallpaperWindow()
{
    RECT rc;

    for (HWND hwnd = ::GetWindow(m_hwndBack, GW_CHILD); hwnd; hwnd = ::GetWindow(hwnd, GW_HWNDNEXT))
    {
        if (::IsWindowVisible(hwnd) && ::GetWindowRect(hwnd, &rc) && !::IsRectEmpty(&rc))
            return TRUE;
    }
    return FALSE;
}

void CLiveDesktop::Check()
{
    BOOL Has = HasWallpaperWindow();

    if (Has && !m_Live)
        Begin();
    else if (!Has && m_Live)
        End();
    else if (m_Live && m_ListShown != ::IsWindowVisible(m_hwndList))
        UpdateRegion();
}

void CLiveDesktop::Begin()
{
    m_hwndList = ::FindWindowExW(m_hwndView, NULL, WC_LISTVIEWW, NULL);
    if (!m_hwndList || !MakeLayers())
        return;
    if (!::SetPropW(m_hwndBack, L"PawLiveBack", (HANDLE)(ULONG_PTR)TRUE))
    {
        FreeLayers();
        return;
    }

    m_Live = TRUE;
    ::SetWindowSubclass(m_hwndList, ListProc, 0, (DWORD_PTR)this);
    DrawIcons(NULL);
    UpdateRegion();
    ::RedrawWindow(m_hwndBack, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    Blend(NULL);
}

void CLiveDesktop::End()
{
    if (!m_Live)
        return;

    m_Live = FALSE;
    ::RemoveWindowSubclass(m_hwndList, ListProc, 0);
    ::SetPropW(m_hwndIcons, L"PawLiveIcons", NULL);
    ::SetPropW(m_hwndBack, L"PawLiveBack", NULL);
    FreeLayers();
    ::RedrawWindow(m_hwndIcons, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

static HBITMAP MakeLayer(INT cx, INT cy, HDC &hdc, DWORD *&Bits)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
    HBITMAP hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void **)&Bits, NULL, 0);

    if (!hbm)
        return NULL;
    hdc = CreateCompatibleDC(NULL);
    if (hdc)
        SelectObject(hdc, hbm);
    return hbm;
}

BOOL CLiveDesktop::MakeLayers()
{
    RECT rc;

    FreeLayers();
    ::GetClientRect(m_hwndList, &rc);
    m_cx = rc.right;
    m_cy = rc.bottom;
    if (m_cx <= 0 || m_cy <= 0)
        return FALSE;

    m_hbmBlack = MakeLayer(m_cx, m_cy, m_hdcBlack, m_Black);
    m_hbmWhite = MakeLayer(m_cx, m_cy, m_hdcWhite, m_White);
    m_hbmFrame = MakeLayer(m_cx, m_cy, m_hdcFrame, m_Frame);
    m_cTilesX = (m_cx + TILE - 1) / TILE;
    m_cTilesY = (m_cy + TILE - 1) / TILE;
    m_Tiles = (BYTE *)LocalAlloc(LPTR, m_cTilesX * m_cTilesY);
    if (m_hdcBlack && m_hdcWhite && m_hdcFrame && m_Tiles)
        return TRUE;

    FreeLayers();
    return FALSE;
}

void CLiveDesktop::FreeLayers()
{
    HDC *DCs[] = { &m_hdcBlack, &m_hdcWhite, &m_hdcFrame };
    HBITMAP *Bitmaps[] = { &m_hbmBlack, &m_hbmWhite, &m_hbmFrame };

    for (UINT i = 0; i < _countof(DCs); i++)
    {
        if (*DCs[i])
            DeleteDC(*DCs[i]);
        if (*Bitmaps[i])
            DeleteObject(*Bitmaps[i]);
        *DCs[i] = NULL;
        *Bitmaps[i] = NULL;
    }
    m_Black = m_White = m_Frame = NULL;
    LocalFree(m_Tiles);
    LocalFree(m_Rects);
    m_Tiles = NULL;
    m_Rects = NULL;
    m_cRects = 0;
    if (m_hrgn)
        DeleteObject(m_hrgn);
    m_hrgn = NULL;
}

/* Lets the list draw itself into our two bitmaps. prc: only this part changed */
void CLiveDesktop::DrawIcons(const RECT *prc)
{
    RECT rcAll = { 0, 0, m_cx, m_cy }, rc = rcAll;
    INT x, y, px, py;

    if (prc && !IntersectRect(&rc, prc, &rcAll))
        return;

    /* Whole squares, because they are looked at as a whole below */
    rc.left -= rc.left % TILE;
    rc.top -= rc.top % TILE;
    rc.right = min(m_cx, (rc.right + TILE - 1) / TILE * TILE);
    rc.bottom = min(m_cy, (rc.bottom + TILE - 1) / TILE * TILE);

    HDC DCs[] = { m_hdcBlack, m_hdcWhite };
    for (UINT i = 0; i < _countof(DCs); i++)
    {
        INT Saved = SaveDC(DCs[i]);
        IntersectClipRect(DCs[i], rc.left, rc.top, rc.right, rc.bottom);
        PatBlt(DCs[i], rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, i ? WHITENESS : BLACKNESS);
        ::DefSubclassProc(m_hwndList, WM_PAINT, (WPARAM)DCs[i], 0);
        RestoreDC(DCs[i], Saved);
    }
    GdiFlush();

    for (y = rc.top / TILE; y * TILE < rc.bottom; y++)
    {
        for (x = rc.left / TILE; x * TILE < rc.right; x++)
        {
            DWORD Any = 0;
            for (py = y * TILE; py < min((y + 1) * TILE, m_cy); py++)
            {
                const DWORD *b = m_Black + py * m_cx, *w = m_White + py * m_cx;
                for (px = x * TILE; px < min((x + 1) * TILE, m_cx); px++)
                    Any |= b[px] | ~w[px];
            }
            m_Tiles[y * m_cTilesX + x] = (Any & 0xFFFFFF) != 0;
        }
    }
}

/* Makes rectangles from the squares, and tells win32k where the icons' window has something to show */
void CLiveDesktop::UpdateRegion()
{
    INT x, y, x2, y2, c = 0;
    HRGN hrgn = CreateRectRgn(0, 0, 0, 0), hrgnPart = CreateRectRgn(0, 0, 0, 0);
    POINT pt = { 0, 0 };
    BYTE *Used;

    m_ListShown = ::IsWindowVisible(m_hwndList);
    LocalFree(m_Rects);
    m_cRects = 0;
    m_Rects = (RECT *)LocalAlloc(LPTR, m_cTilesX * m_cTilesY * sizeof(RECT));
    Used = (BYTE *)LocalAlloc(LPTR, m_cTilesX * m_cTilesY);

    ::MapWindowPoints(m_hwndList, m_hwndIcons, &pt, 1);
    for (y = 0; m_ListShown && m_Rects && Used && y < m_cTilesY; y++)
    {
        for (x = 0; x < m_cTilesX; x++)
        {
            const INT i = y * m_cTilesX;
            if (!m_Tiles[i + x] || Used[i + x])
                continue;
            for (x2 = x; x2 < m_cTilesX && m_Tiles[i + x2] && !Used[i + x2]; x2++)
                ;
            for (y2 = y + 1; y2 < m_cTilesY; y2++)
            {
                INT k = x;
                while (k < x2 && m_Tiles[y2 * m_cTilesX + k] && !Used[y2 * m_cTilesX + k])
                    k++;
                if (k < x2)
                    break;
            }
            for (INT k = y; k < y2; k++)
                FillMemory(Used + k * m_cTilesX + x, x2 - x, 1);

            RECT &rc = m_Rects[c++];
            SetRect(&rc, x * TILE, y * TILE, min(x2 * TILE, m_cx), min(y2 * TILE, m_cy));
            SetRectRgn(hrgnPart, rc.left + pt.x, rc.top + pt.y, rc.right + pt.x, rc.bottom + pt.y);
            CombineRgn(hrgn, hrgn, hrgnPart, RGN_OR);
        }
    }
    m_cRects = c;
    LocalFree(Used);

    /* The box for a new name, and whatever else sits inside the list */
    for (HWND hwnd = m_ListShown ? ::GetWindow(m_hwndList, GW_CHILD) : NULL; hwnd; hwnd = ::GetWindow(hwnd, GW_HWNDNEXT))
    {
        RECT rc;
        if (!::IsWindowVisible(hwnd))
            continue;
        ::GetWindowRect(hwnd, &rc);
        ::MapWindowPoints(NULL, m_hwndIcons, (POINT *)&rc, 2);
        SetRectRgn(hrgnPart, rc.left, rc.top, rc.right, rc.bottom);
        CombineRgn(hrgn, hrgn, hrgnPart, RGN_OR);
    }

    if (m_hrgn && EqualRgn(m_hrgn, hrgn))
    {
        DeleteObject(hrgn);
        DeleteObject(hrgnPart);
        return;
    }

    ::SetPropW(m_hwndIcons, L"PawLiveIcons", hrgn);

    /* Where an icon went away, the picture behind has to come back even if it stands still */
    if (m_hrgn && CombineRgn(hrgnPart, m_hrgn, hrgn, RGN_DIFF) > NULLREGION)
    {
        pt.x = pt.y = 0;
        ::MapWindowPoints(m_hwndIcons, m_hwndBack, &pt, 1);
        OffsetRgn(hrgnPart, pt.x, pt.y);
        ::RedrawWindow(m_hwndBack, NULL, hrgnPart, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }
    DeleteObject(hrgnPart);
    if (m_hrgn)
        DeleteObject(m_hrgn);
    m_hrgn = hrgn;
}

/* Puts the icons over the newest picture */
void CLiveDesktop::Blend(const RECT *prcOnly)
{
    HDC hdcBack = ::GetDC(m_hwndBack), hdcList = ::GetDCEx(m_hwndList, NULL, DCX_CACHE | DCX_CLIPCHILDREN | DCX_CLIPSIBLINGS);
    POINT pt = { 0, 0 };
    INT i, x, y;

    ::MapWindowPoints(m_hwndList, m_hwndBack, &pt, 1);

    /* Reading tells win32k that we are ready for the next picture, even when there are no icons */
    if (!m_cRects)
        BitBlt(m_hdcFrame, 0, 0, 1, 1, hdcBack, 0, 0, SRCCOPY);

    for (i = 0; i < m_cRects; i++)
    {
        RECT rc = m_Rects[i];
        if (prcOnly && !IntersectRect(&rc, &rc, prcOnly))
            continue;
        BitBlt(m_hdcFrame, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
               hdcBack, rc.left + pt.x, rc.top + pt.y, SRCCOPY);
    }
    GdiFlush();

    for (i = 0; i < m_cRects; i++)
    {
        RECT rc = m_Rects[i];
        if (prcOnly && !IntersectRect(&rc, &rc, prcOnly))
            continue;

        for (y = rc.top; y < rc.bottom; y++)
        {
            const DWORD *b = m_Black + y * m_cx, *w = m_White + y * m_cx;
            DWORD *f = m_Frame + y * m_cx;
            for (x = rc.left; x < rc.right; x++)
            {
                DWORD Black = b[x] & 0xFFFFFF, White = w[x] & 0xFFFFFF, Under, Out;
                if (!Black && White == 0xFFFFFF)
                    continue;               /* nothing here */
                if (Black == White)
                {
                    f[x] = Black;           /* covers everything */
                    continue;
                }
                /* What white adds is how much shows through. Below zero where the list inverts */
                Under = f[x];
                Out = 0;
                for (INT Shift = 0; Shift < 24; Shift += 8)
                {
                    INT k = (Black >> Shift) & 0xFF;
                    INT v = k + ((INT)((White >> Shift) & 0xFF) - k) * (INT)((Under >> Shift) & 0xFF) / 255;
                    Out |= (DWORD)max(0, min(255, v)) << Shift;
                }
                f[x] = Out;
            }
        }
        BitBlt(hdcList, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, m_hdcFrame, rc.left, rc.top, SRCCOPY);
    }

    ::ReleaseDC(m_hwndList, hdcList);
    ::ReleaseDC(m_hwndBack, hdcBack);
}

/* The list of icons, while the wallpaper moves */
LRESULT CALLBACK CLiveDesktop::ListProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR ref)
{
    CLiveDesktop *that = (CLiveDesktop *)ref;
    LRESULT Ret;
    RECT rc;

    switch (uMsg)
    {
        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
            if (wParam)
                break;
            if (::GetUpdateRect(hwnd, &rc, FALSE))
            {
                ::ValidateRect(hwnd, NULL);
                that->DrawIcons(&rc);
                that->UpdateRegion();
                that->Blend(&rc);
            }
            return 0;

        case WM_PARENTNOTIFY:
        case WM_SHOWWINDOW:
            /* A box for a new name comes or goes, or the icons are hidden: look once that is done */
            Ret = ::DefSubclassProc(hwnd, uMsg, wParam, lParam);
            ::InvalidateRect(hwnd, NULL, FALSE);
            ::PostMessageW(that->m_hwndBack, WM_TIMER, TIMER_CHECK, 0);
            return Ret;

        case WM_NCDESTROY:
            that->End();
            break;
    }
    return ::DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

LRESULT CALLBACK CLiveDesktop::IconsProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    CLiveDesktop *that = (CLiveDesktop *)::GetWindowLongPtrW(hwnd, 0);

    switch (uMsg)
    {
        case WM_ERASEBKGND:
            return that->m_Live || PaintDesktop((HDC)wParam);

        case WM_WINDOWPOSCHANGING:
            /* The desktop never comes to the front, not even when it is clicked */
            if (!that->m_Placing)
                ((WINDOWPOS *)lParam)->flags |= SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE;
            return 0;

        case WM_SETFOCUS:
            ::SetFocus(that->m_hwndView);
            return 0;

        case WM_COMMAND:
        case WM_CLOSE:
        case WM_SPAWN_WORKER:
            return ::SendMessageW(that->m_hwndProgman, uMsg, wParam, lParam);
    }
    return ::DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

LRESULT CALLBACK CLiveDesktop::BackProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    CLiveDesktop *that = (CLiveDesktop *)::GetWindowLongPtrW(hwnd, 0);

    switch (uMsg)
    {
        case WM_PAWLIVE_FRAME:
            if (that->m_Live)
                that->Blend(NULL);
            return 0;

        case WM_TIMER:
            if (wParam == TIMER_CHECK)
                that->Check();
            return 0;

        case WM_PARENTNOTIFY:
            ::PostMessageW(hwnd, WM_TIMER, TIMER_CHECK, 0);
            return 0;

        case WM_ERASEBKGND:
            return PaintDesktop((HDC)wParam);

        case WM_SETTINGCHANGE:
            if (IsSpiWallpaper(uMsg, wParam))
            {
                if (that->m_Live)
                    ::SetPropW(hwnd, L"PawLiveBack", (HANDLE)(ULONG_PTR)TRUE);
                ::RedrawWindow(hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
                if (that->m_Live)
                    that->Blend(NULL);
            }
            return 0;

        case WM_DISPLAYCHANGE:
        {
            RECT rc;
            ::GetWindowRect(that->m_hwndProgman, &rc);
            that->Resize(rc);
            return 0;
        }

        case WM_WINDOWPOSCHANGING:
            if (!that->m_Placing)
                ((WINDOWPOS *)lParam)->flags |= SWP_NOZORDER | SWP_NOMOVE | SWP_NOSIZE;
            return 0;

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_CLOSE:
            return 0;
    }
    return ::DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

/* The wallpaper that was picked in Display Properties. See base/applications/pawmedia/programs/live.cpp */
static VOID CALLBACK StartOursProc(HWND hwnd, UINT uMsg, UINT_PTR id, DWORD dwTime)
{
    WCHAR szPath[MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;

    ::KillTimer(hwnd, id);
    GetSystemDirectoryW(szPath, _countof(szPath));
    PathAppendW(szPath, L"pawlive.exe");
    if (CreateProcessW(szPath, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

void CLiveDesktop::StartOurs()
{
    WCHAR szSource[MAX_PATH] = L"";
    DWORD cb = sizeof(szSource);

    if (SHGetValueW(HKEY_CURRENT_USER, L"Software\\PawOS\\LiveWallpaper", L"Source", NULL, szSource, &cb) == ERROR_SUCCESS &&
        szSource[0])
    {
        /* The desktop comes first */
        ::SetTimer(m_hwndProgman, TIMER_START, 2000, StartOursProc);
    }
}
