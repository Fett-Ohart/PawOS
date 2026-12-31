/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Window layouts: Win+Z picks a place for a window, Shift while dragging drops it into one
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Dragging to an edge or corner without Shift is done by win32k (win32ss/user/ntuser/nonclient.c). It has no way to
 * draw over other windows, so the outline that shows where the window will land comes from here.
 */

#include "precomp.h"
#include "canvas.h"
#include "clip.h"
#include "zones.h"
#include "pack.h"

#define MARGIN      14
#define PAD         14
#define CY_HEADER   44
#define CX_TILE     150
#define CY_TILE     94
#define GAP         14
#define COLUMNS     3
#define CY_BUTTON   34
#define CY_FOOT     30

#define MAX_ZONES   8
#define MAX_OWN     4
#define BUILTIN     5
#define FULL        1000        /* places are in thousandths of the work area */

#define TIMER_DRAG  1

struct CZones
{
    INT Count;
    RECT Rc[MAX_ZONES];
};

static const CZones s_Builtin[BUILTIN] =
{
    { 2, { { 0, 0, 500, 1000 }, { 500, 0, 1000, 1000 } } },
    { 3, { { 0, 0, 333, 1000 }, { 333, 0, 667, 1000 }, { 667, 0, 1000, 1000 } } },
    { 3, { { 0, 0, 600, 1000 }, { 600, 0, 1000, 500 }, { 600, 500, 1000, 1000 } } },
    { 3, { { 0, 0, 250, 1000 }, { 250, 0, 750, 1000 }, { 750, 0, 1000, 1000 } } },
    { 4, { { 0, 0, 500, 500 }, { 500, 0, 1000, 500 }, { 0, 500, 500, 1000 }, { 500, 500, 1000, 1000 } } },
};

enum { HIT_NONE = -1, HIT_SAVE = -2, HIT_PACK = -3 };

static const WCHAR s_szKey[] = L"Software\\Rune Paw\\PawOS\\Kit\\Layouts";
static CZones s_Own[MAX_OWN];
static INT s_cOwn, s_Chosen;                    /* the layout that Shift uses */
static HWND s_hwnd, s_hwndBefore;               /* the panel, and the window it is for */
static CCanvas s_Canvas;
static INT s_HotLayout = HIT_NONE, s_HotZone;
static BOOL s_HotSave, s_HotPack;
static LPARAM s_Mouse;                          /* where it was, to tell a real move from the panel opening under it */

static HWND s_hwndFrame, s_hwndDrag;            /* the outline, and the window being dragged */
static INT s_Shown = -1;                        /* what the outline shows now, so it is only drawn when that changes */
static HBRUSH s_FrameBrush;

static INT LayoutCount() { return BUILTIN + s_cOwn; }
static const CZones &Layout(INT index) { return index < BUILTIN ? s_Builtin[index] : s_Own[index - BUILTIN]; }

/***** keeping them *****/

static void Load()
{
    DWORD size = sizeof(s_Chosen);
    if (SHGetValueW(HKEY_CURRENT_USER, s_szKey, L"Chosen", NULL, &s_Chosen, &size) != ERROR_SUCCESS)
        s_Chosen = 0;
    s_cOwn = 0;
    for (INT i = 0; i < MAX_OWN; i++)
    {
        WCHAR name[16];
        CZones zones = { 0 };
        DWORD type;
        StringCchPrintfW(name, _countof(name), L"Own%d", i + 1);
        size = sizeof(zones);
        if (SHGetValueW(HKEY_CURRENT_USER, s_szKey, name, &type, &zones, &size) != ERROR_SUCCESS || type != REG_BINARY ||
            size != sizeof(zones) || zones.Count < 1 || zones.Count > MAX_ZONES)
        {
            continue;
        }
        BOOL good = TRUE;
        for (INT j = 0; j < zones.Count; j++)
        {
            const RECT &rc = zones.Rc[j];
            good = good && rc.left >= 0 && rc.top >= 0 && rc.right <= FULL && rc.bottom <= FULL && rc.left < rc.right && rc.top < rc.bottom;
        }
        if (good)
            s_Own[s_cOwn++] = zones;
    }
    if (s_Chosen < 0 || s_Chosen >= LayoutCount())
        s_Chosen = 0;
}

static void Save()
{
    SHSetValueW(HKEY_CURRENT_USER, s_szKey, L"Chosen", REG_DWORD, &s_Chosen, sizeof(s_Chosen));
    for (INT i = 0; i < MAX_OWN; i++)
    {
        WCHAR name[16];
        StringCchPrintfW(name, _countof(name), L"Own%d", i + 1);
        if (i < s_cOwn)
            SHSetValueW(HKEY_CURRENT_USER, s_szKey, name, REG_BINARY, &s_Own[i], sizeof(s_Own[i]));
        else
            SHDeleteValueW(HKEY_CURRENT_USER, s_szKey, name);
    }
}

/***** windows *****/

static BOOL IsMovable(HWND hwnd)
{
    LONG style = GetWindowLongW(hwnd, GWL_STYLE);
    return hwnd && IsWindowVisible(hwnd) && !IsIconic(hwnd) && (style & WS_THICKFRAME) && !(style & WS_CHILD) &&
           !(GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW);
}

static RECT WorkArea(HMONITOR hMonitor)
{
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(hMonitor, &mi);
    return mi.rcWork;
}

static RECT OnScreen(const RECT &zone, const RECT &work)
{
    INT w = work.right - work.left, h = work.bottom - work.top;
    RECT rc = { work.left + MulDiv(zone.left, w, FULL), work.top + MulDiv(zone.top, h, FULL),
                work.left + MulDiv(zone.right, w, FULL), work.top + MulDiv(zone.bottom, h, FULL) };
    return rc;
}

static void PutWindow(HWND hwnd, const RECT &rc)
{
    if (IsZoomed(hwnd))
        ShowWindowAsync(hwnd, SW_RESTORE);
    SetWindowPos(hwnd, HWND_TOP, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

static INT Area(const RECT &rc) { return (rc.right - rc.left) * (rc.bottom - rc.top); }

struct CCollect
{
    CZones Zones;
    HMONITOR hMonitor;
    RECT Work;
};

static INT ToEdge(INT x)
{
    return x < 15 ? 0 : x > FULL - 15 ? FULL : x;
}

static BOOL CALLBACK Collect(HWND hwnd, LPARAM lParam)
{
    CCollect *all = (CCollect *)lParam;
    RECT rc, part;
    if (!IsMovable(hwnd) || IsZoomed(hwnd) || MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) != all->hMonitor ||
        !GetWindowRect(hwnd, &rc) || !IntersectRect(&rc, &rc, &all->Work))
    {
        return TRUE;
    }
    INT w = all->Work.right - all->Work.left, h = all->Work.bottom - all->Work.top;
    RECT zone = { ToEdge(MulDiv(rc.left - all->Work.left, FULL, w)), ToEdge(MulDiv(rc.top - all->Work.top, FULL, h)),
                  ToEdge(MulDiv(rc.right - all->Work.left, FULL, w)), ToEdge(MulDiv(rc.bottom - all->Work.top, FULL, h)) };
    if (zone.right - zone.left < 50 || zone.bottom - zone.top < 50)
        return TRUE;
    /* windows that lie on top of each other are one place */
    for (INT i = 0; i < all->Zones.Count; i++)
    {
        if (IntersectRect(&part, &zone, &all->Zones.Rc[i]) && Area(part) * 10 > min(Area(zone), Area(all->Zones.Rc[i])) * 8)
            return TRUE;
    }
    all->Zones.Rc[all->Zones.Count++] = zone;
    return all->Zones.Count < MAX_ZONES;
}

/***** the outline *****/

static void HideFrame()
{
    if (s_Shown != -1)
        ShowWindow(s_hwndFrame, SW_HIDE);
    s_Shown = -1;
}

/* rings around each place, the hot one thick */
static void ShowFrame(const RECT *rects, INT count, INT hot, INT what)
{
    if (s_Shown == what)
        return;
    INT x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    INT dpi = s_Canvas.Dpi ? s_Canvas.Dpi : 96;
    HRGN hrgn = CreateRectRgn(0, 0, 0, 0);
    for (INT i = 0; i < count; i++)
    {
        INT gap = MulDiv(4, dpi, 96), width = MulDiv(i == hot ? 6 : 2, dpi, 96), r = MulDiv(18, dpi, 96);
        RECT rc = rects[i];
        OffsetRect(&rc, -x, -y);
        InflateRect(&rc, -gap, -gap);
        HRGN outer = CreateRoundRectRgn(rc.left, rc.top, rc.right + 1, rc.bottom + 1, r, r);
        InflateRect(&rc, -width, -width);
        r = max(r - 2 * width, 1);
        HRGN inner = CreateRoundRectRgn(rc.left, rc.top, rc.right + 1, rc.bottom + 1, r, r);
        CombineRgn(outer, outer, inner, RGN_DIFF);
        CombineRgn(hrgn, hrgn, outer, RGN_OR);
        DeleteObject(outer);
        DeleteObject(inner);
    }
    if (!SetWindowRgn(s_hwndFrame, hrgn, TRUE))
        DeleteObject(hrgn);
    SetWindowPos(s_hwndFrame, HWND_TOPMOST, x, y, GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN),
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    s_Shown = what;
}

/* The same places as GetSnapActivationPoint in win32k */
static BOOL EdgePlace(POINT pt, const RECT &wa, RECT *rc, INT *what)
{
    BOOL on = FALSE, moving = FALSE;
    SystemParametersInfoW(SPI_GETWINARRANGING, 0, &on, 0);
    SystemParametersInfoW(SPI_GETDOCKMOVING, 0, &moving, 0);
    if (!on || !moving)
        return FALSE;
    INT corner = (wa.bottom - wa.top) / 5, cx = (wa.right - wa.left) / 2, cy = (wa.bottom - wa.top) / 2;
    *rc = wa;
    *what = 1000;
    if (pt.x <= wa.left || pt.x >= wa.right - 1)
    {
        if (pt.x <= wa.left)
            rc->right = wa.left + cx;
        else
            rc->left = wa.right - cx, *what += 1;
        if (pt.y < wa.top + corner)
            rc->bottom = wa.top + cy, *what += 2;
        else if (pt.y >= wa.bottom - corner)
            rc->top = wa.bottom - cy, *what += 4;
        return TRUE;
    }
    *what = 2000;
    return pt.y <= wa.top;
}

static INT ZoneAt(const CZones &zones, POINT pt, const RECT &work, RECT *rects)
{
    INT hot = -1;
    for (INT i = 0; i < zones.Count; i++)
    {
        rects[i] = OnScreen(zones.Rc[i], work);
        /* where places overlap, the smallest one wins */
        if (PtInRect(&rects[i], pt) && (hot < 0 || Area(rects[i]) < Area(rects[hot])))
            hot = i;
    }
    return hot;
}

static void Drag()
{
    POINT pt;
    RECT rc, rects[MAX_ZONES];
    INT what;
    GetCursorPos(&pt);
    RECT work = WorkArea(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST));
    if (GetAsyncKeyState(VK_SHIFT) < 0)
    {
        INT hot = ZoneAt(Layout(s_Chosen), pt, work, rects);
        ShowFrame(rects, Layout(s_Chosen).Count, hot, 3000 + hot);
    }
    else if (EdgePlace(pt, work, &rc, &what))
        ShowFrame(&rc, 1, 0, what);
    else
        HideFrame();
}

static void CALLBACK DragEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG, DWORD, DWORD)
{
    if (idObject != OBJID_WINDOW)
        return;
    if (event == EVENT_SYSTEM_MOVESIZESTART)
    {
        POINT pt;
        DWORD_PTR hit = HTNOWHERE;
        GetCursorPos(&pt);
        s_hwndDrag = NULL;
        /* only moving, not changing the size */
        if (IsMovable(hwnd) && GetAsyncKeyState(VK_LBUTTON) < 0 &&
            SendMessageTimeoutW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(pt.x, pt.y), SMTO_NORMAL, 200, &hit) && hit == HTCAPTION)
        {
            s_hwndDrag = hwnd;
            SetTimer(s_hwndFrame, TIMER_DRAG, 30, NULL);
        }
    }
    else if (event == EVENT_SYSTEM_MOVESIZEEND && s_hwndDrag)
    {
        POINT pt;
        RECT rects[MAX_ZONES];
        KillTimer(s_hwndFrame, TIMER_DRAG);
        HideFrame();
        GetCursorPos(&pt);
        if (hwnd == s_hwndDrag && GetAsyncKeyState(VK_SHIFT) < 0 && GetAsyncKeyState(VK_ESCAPE) >= 0)
        {
            INT hot = ZoneAt(Layout(s_Chosen), pt, WorkArea(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST)), rects);
            if (hot >= 0)
                PutWindow(hwnd, rects[hot]);
        }
        s_hwndDrag = NULL;
    }
}

static LRESULT CALLBACK FrameProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
        case WM_TIMER:
            /* the end of a drag never came: its program is gone */
            if (!IsWindow(s_hwndDrag) || GetAsyncKeyState(VK_LBUTTON) >= 0)
            {
                KillTimer(hwnd, TIMER_DRAG);
                HideFrame();
            }
            else
                Drag();
            return 0;

        case WM_ERASEBKGND:
        {
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect((HDC)wParam, &rc, s_FrameBrush);
            return TRUE;
        }

        case WM_NCHITTEST:
            return HTTRANSPARENT;

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

/***** the panel *****/

static RECT TileRect(INT index)
{
    CCanvas &c = s_Canvas;
    INT x = c.S(MARGIN + PAD) + index % COLUMNS * c.S(CX_TILE + GAP), y = c.S(MARGIN + CY_HEADER) + index / COLUMNS * c.S(CY_TILE + GAP);
    RECT rc = { x, y, x + c.S(CX_TILE), y + c.S(CY_TILE) };
    return rc;
}

static RECT ZoneRect(INT layout, INT zone)
{
    RECT rc = OnScreen(Layout(layout).Rc[zone], TileRect(layout));
    InflateRect(&rc, -s_Canvas.S(2), -s_Canvas.S(2));
    return rc;
}

static INT Rows() { return (LayoutCount() + COLUMNS - 1) / COLUMNS; }

static RECT SaveRect()
{
    CCanvas &c = s_Canvas;
    INT y = c.S(MARGIN + CY_HEADER) + Rows() * c.S(CY_TILE + GAP);
    RECT rc = { c.S(MARGIN + PAD), y, c.cx - c.S(MARGIN + PAD), y + c.S(CY_BUTTON) };
    return rc;
}

static RECT PackRect()
{
    RECT rc = SaveRect();
    OffsetRect(&rc, 0, s_Canvas.S(CY_BUTTON + 8));
    return rc;
}

static void Draw()
{
    CCanvas &c = s_Canvas;
    WCHAR text[256];
    c.Clear();
    RECT rc = { c.S(MARGIN + PAD), c.S(MARGIN), c.cx - c.S(MARGIN + PAD), c.S(MARGIN + CY_HEADER) };
    LoadStringW(g_hInstance, IDS_ZONES_TITLE, text, _countof(text));
    c.Text(c.Bold, c.Words, text, rc);
    for (INT i = 0; i < LayoutCount(); i++)
    {
        for (INT j = 0; j < Layout(i).Count; j++)
        {
            rc = ZoneRect(i, j);
            if (i == s_HotLayout && j == s_HotZone)
                c.Plate(rc, c.S(6), c.Accent, c.Accent, 150, c.Accent, 256);
            else
                c.Plate(rc, c.S(6), c.Words, c.Words, 34, i == s_Chosen ? c.Accent : c.Sub, i == s_Chosen ? 200 : 90);
        }
    }
    rc = SaveRect();
    c.Plate(rc, c.S(8), c.Words, c.Words, s_HotSave ? 60 : 20, c.Sub, s_HotSave ? 220 : 90);
    LoadStringW(g_hInstance, s_cOwn < MAX_OWN ? IDS_ZONES_SAVE : IDS_ZONES_FULL, text, _countof(text));
    c.Text(c.Font, c.Words, text, rc, DT_CENTER);
    rc = PackRect();
    c.Plate(rc, c.S(8), c.Words, c.Words, s_HotPack ? 60 : 20, c.Sub, s_HotPack ? 220 : 90);
    LoadStringW(g_hInstance, IDS_ZONES_PACK, text, _countof(text));
    c.Text(c.Font, c.Words, text, rc, DT_CENTER);
    rc.top = rc.bottom + c.S(4);
    rc.bottom = rc.top + c.S(CY_FOOT);
    LoadStringW(g_hInstance, s_HotLayout >= BUILTIN ? IDS_ZONES_FORGET : IDS_ZONES_SHIFT, text, _countof(text));
    c.Text(c.Small, c.Sub, text, rc);
}

static void Hide()
{
    ShowWindow(s_hwnd, SW_HIDE);
    s_Canvas.Free();
}

static BOOL Show()
{
    CCanvas &c = s_Canvas;
    RECT work = WorkArea(MonitorFromWindow(s_hwndBefore, MONITOR_DEFAULTTOPRIMARY));
    c.ReadColors();
    INT cx = c.S(2 * (MARGIN + PAD) + COLUMNS * CX_TILE + (COLUMNS - 1) * GAP);
    INT cy = c.S(2 * MARGIN + CY_HEADER) + Rows() * c.S(CY_TILE + GAP) + c.S(2 * CY_BUTTON + 12 + CY_FOOT);
    INT x = (work.left + work.right - cx) / 2, y = max(work.top, work.top + (work.bottom - work.top - cy) / 3);
    ShowWindow(s_hwnd, SW_HIDE);
    if (!c.Glass(x, y, cx, cy, c.S(MARGIN)))
        return FALSE;
    s_HotSave = s_HotPack = FALSE;
    s_Mouse = -1;
    SetWindowPos(s_hwnd, HWND_TOPMOST, x, y, cx, cy, SWP_SHOWWINDOW);
    SetForegroundWindow(s_hwnd);
    SetFocus(s_hwnd);
    return TRUE;
}

static void Use(INT layout, INT zone)
{
    HWND hwnd = s_hwndBefore;
    s_Chosen = layout;
    Save();
    Hide();
    if (!IsMovable(hwnd))
        return;
    PutWindow(hwnd, OnScreen(Layout(layout).Rc[zone], WorkArea(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST))));
    SetForegroundWindow(hwnd);
}

static void SaveOwn()
{
    CCollect all = { { 0 } };
    if (s_cOwn == MAX_OWN)
        return;
    all.hMonitor = MonitorFromWindow(s_hwndBefore, MONITOR_DEFAULTTOPRIMARY);
    all.Work = WorkArea(all.hMonitor);
    Hide();
    EnumWindows(Collect, (LPARAM)&all);
    if (!all.Zones.Count)
    {
        WCHAR title[128], line[128];
        LoadStringW(g_hInstance, IDS_ZONES_NONE, title, _countof(title));
        LoadStringW(g_hInstance, IDS_ZONES_NONELINE, line, _countof(line));
        Toast(title, line, NULL);
        return;
    }
    s_Own[s_cOwn++] = all.Zones;
    s_Chosen = s_HotLayout = LayoutCount() - 1;
    s_HotZone = 0;
    Save();
    Show();
}

static void Forget(INT layout)
{
    if (layout < BUILTIN)
        return;
    s_cOwn--;
    for (INT i = layout - BUILTIN; i < s_cOwn; i++)
        s_Own[i] = s_Own[i + 1];
    if (s_Chosen == layout)
        s_Chosen = 0;
    else if (s_Chosen > layout)
        s_Chosen--;
    s_HotLayout = s_Chosen;
    s_HotZone = 0;
    Save();
    Hide();
    Show();
}

/* the next place, through all layouts */
static void Step(INT by)
{
    s_HotSave = s_HotPack = FALSE;
    if (s_HotLayout < 0)
        s_HotLayout = s_HotZone = 0;
    else
    {
        s_HotZone += by;
        if (s_HotZone < 0)
        {
            s_HotLayout = (s_HotLayout + LayoutCount() - 1) % LayoutCount();
            s_HotZone = Layout(s_HotLayout).Count - 1;
        }
        else if (s_HotZone >= Layout(s_HotLayout).Count)
        {
            s_HotLayout = (s_HotLayout + 1) % LayoutCount();
            s_HotZone = 0;
        }
    }
    InvalidateRect(s_hwnd, NULL, FALSE);
}

static INT HitTest(LPARAM lParam, INT *zone)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    RECT rc = SaveRect(), rects[MAX_ZONES];
    *zone = 0;
    if (PtInRect(&rc, pt))
        return HIT_SAVE;
    rc = PackRect();
    if (PtInRect(&rc, pt))
        return HIT_PACK;
    for (INT i = 0; i < LayoutCount(); i++)
    {
        rc = TileRect(i);
        if (PtInRect(&rc, pt))
        {
            *zone = ZoneAt(Layout(i), pt, rc, rects);
            return *zone < 0 ? HIT_NONE : i;
        }
    }
    return HIT_NONE;
}

static LRESULT CALLBACK ZonesProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    INT zone, hit;
    switch (message)
    {
        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (s_Canvas.hdc)
            {
                Draw();
                s_Canvas.Show(hdc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && IsWindowVisible(hwnd))
                Hide();
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE)
                Hide();
            else if (wParam == VK_LEFT || wParam == VK_UP)
                Step(-1);
            else if (wParam == VK_RIGHT || wParam == VK_DOWN || wParam == VK_TAB)
                Step(1);
            else if (wParam == VK_RETURN && s_HotLayout >= 0)
                Use(s_HotLayout, s_HotZone);
            else if (wParam == VK_DELETE)
                Forget(s_HotLayout);
            else if (wParam == 'S')
                SaveOwn();
            else if (wParam == 'P')
            {
                Hide();
                Pack_Window();
            }
            return 0;

        case WM_MOUSEMOVE:
            if (s_Mouse == -1 || s_Mouse == lParam)
            {
                s_Mouse = lParam;
                return 0;
            }
            s_Mouse = lParam;
            hit = HitTest(lParam, &zone);
            if ((hit == HIT_SAVE) != s_HotSave || (hit == HIT_PACK) != s_HotPack || (hit >= 0 && (hit != s_HotLayout || zone != s_HotZone)))
            {
                s_HotSave = hit == HIT_SAVE;
                s_HotPack = hit == HIT_PACK;
                if (hit >= 0)
                {
                    s_HotLayout = hit;
                    s_HotZone = zone;
                }
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;

        case WM_LBUTTONUP:
            hit = HitTest(lParam, &zone);
            if (hit == HIT_SAVE)
                SaveOwn();
            else if (hit == HIT_PACK)
            {
                Hide();
                Pack_Window();
            }
            else if (hit >= 0)
                Use(hit, zone);
            return 0;

        case WM_CLOSE:
            Hide();
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void Zones_Init()
{
    WCHAR title[64];
    Load();
    s_FrameBrush = CreateSolidBrush(RGB(255, 92, 170));
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = ZonesProc;
    wc.hInstance = g_hInstance;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"PawKitZones";
    RegisterClassExW(&wc);
    LoadStringW(g_hInstance, IDS_ZONES_TITLE, title, _countof(title));
    s_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, title, WS_POPUP, 0, 0, 10, 10, NULL, NULL,
                             g_hInstance, NULL);
    wc.lpfnWndProc = FrameProc;
    wc.lpszClassName = L"PawKitFrame";
    RegisterClassExW(&wc);
    s_hwndFrame = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, wc.lpszClassName, NULL, WS_POPUP, 0, 0, 10, 10,
                                  NULL, NULL, g_hInstance, NULL);
    SetWinEventHook(EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND, NULL, DragEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
}

void Zones_Toggle()
{
    if (IsWindowVisible(s_hwnd))
    {
        Hide();
        return;
    }
    s_hwndBefore = GetForegroundWindow();
    s_HotLayout = s_Chosen;
    s_HotZone = 0;
    Show();
}
