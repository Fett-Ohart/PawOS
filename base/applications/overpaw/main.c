/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window, its keys and its clock
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * overpaw.exe [/pretend] [/page:NUMBER] [/graphics] [/check]
 *   /pretend  starts with the pretend cards
 *   /graphics from the Graphics button in Control Panel: opens the maker's app instead, if the person switched that on
 *   /check    from the desktop at every logon, before the programs start: keeps a maker's app from starting that nobody
 *             asked for, and ends. /note then says so, once
 *   /page     opens a page, counted from 0
 */
#include "overpaw.h"
#include "maker.h"
#include <math.h>
#include <windowsx.h>

int Page;
HWND Window;
char Said[200];
double SaidUntil;

static CANVAS Canvas, Strip;
static HWND Overlay;
static float Scroll, PageHeight, Scale = 1;
static BOOL Leaving, Tracking;
static HINSTANCE Inst;

#define SIDE 206
#define HEAD 70
#define WM_TRAY (WM_APP + 1)

void say(const char *format, ...)
{
    va_list va;
    va_start(va, format);
    _vsnprintf(Said, sizeof(Said) - 1, format, va);
    va_end(va);
    SaidUntil = seconds() + 8;
}

/* The bar at the bottom that counts down. Returns its height. */
static float bar(float w, float h)
{
    static int at_start, was;
    static double asked;
    CARD *c = THE_CARD;
    BOOL card = c && c->engine.pending && !Test.on;
    float x = SIDE + 24, y = h - 62;
    double left;
    char text[96];

    if (!card && !ModeBack)
    {
        if (SaidUntil < seconds())
            return 0;
        draw_box(&Canvas, SIDE + 12, h - 50, w - SIDE - 24, 38, 11, Skin.face, Skin.face);
        draw_edge(&Canvas, SIDE + 12, h - 50, w - SIDE - 24, 38, 11, 1.4f, Skin.line);
        draw_text(&Canvas, x + 2, h - 41, 14, Skin.text, LEFT, w - SIDE - 56, Said);
        return 50;
    }
    draw_box(&Canvas, SIDE + 12, y - 4, w - SIDE - 24, 54, 13, Skin.face, Skin.face);
    draw_edge(&Canvas, SIDE + 12, y - 4, w - SIDE - 24, 54, 13, 1.5f, Skin.warn);
    left = (ModeBack ? ModeBack : c->engine.pending_end) - seconds();
    lstrcpynA(text, f(ModeBack ? "Can you read this? Goes back in %d s." : "The old settings come back in %d s.", max(0, (int)left + 1)), sizeof(text));
    draw_text(&Canvas, x + 4, y + 13, 14 | BOLD, Skin.text, LEFT, 0, text);
    x = w - 24;
    if (ui_button(x - 100, y + 5, 90, "Go back", PLAIN))
    {
        if (ModeBack)
            mode_back();
        else if (!tune_undo(c))
            say("%s", c->engine.error);
    }
    if (ui_button(x - 200, y + 5, 90, "Keep", MAIN))
    {
        if (ModeBack)
            mode_keep();
        else
            say(tune_keep(c, at_start) && (at_start || !was || tune_at_start(c, FALSE)) ? "Kept. On the page Tuning you can save it as a profile, and \"As it came\" undoes it." : "%s", c->engine.error);
    }
    if (!ModeBack && w > 900)
    {
        /* A new question starts with what is chosen on the page Tuning; that is off until somebody turns it on. */
        if (asked != c->engine.pending_end)
        {
            if (fabs(asked - c->engine.pending_end) > 2)
                /* A profile that somebody chose for every start isn't replaced by the way. */
                at_start = was = c->engine.saved.at_start && set_at_start() < 0;
            asked = c->engine.pending_end;
        }
        ui_switch(x - 262, y + 11, &at_start);
        draw_text(&Canvas, x - 272, y + 13, 14, Skin.text, RIGHT, 0, "Set on boot");
    }
    return 66;
}

static void draw(void)
{
    static const int pics[PAGE_COUNT] = {PIC_ORB, PIC_GAMES, PIC_RADAR, PIC_GEAR, PIC_CLOCK, PIC_MOON, PIC_COMPUTER, PIC_CAMERA, PIC_CHIP};
    static int before = PAGE_COUNT;
    float w = Canvas.w / Canvas.s, h = Canvas.h / Canvas.s, step, foot, y;
    int i, page = Page;
    CARD *c = THE_CARD;

    Ui.c = &Canvas;
    Ui.count = Ui.hot = 0;
    Ui.enabled = TRUE;
    Ui.typing = FALSE;
    Ui.focus_h = 0;
    canvas_unclip(&Canvas);
    draw_box(&Canvas, -1, -1, w + 2, h + 2, 0, Skin.face, Skin.face);

    draw_pic(&Canvas, PIC_ORB, 18, 16, 38, 1);
    draw_text(&Canvas, 66, 20, 22 | BOLD, Skin.text, LEFT, 0, "Overpaw");
    if (Aside)
    {
        /* Only the way back is left. */
        foot = bar(w, h);
        canvas_clip(&Canvas, 0, 62, w, h - foot - 62);
        Ui.left = 28;
        Ui.width = min(w - 56, 900);
        Ui.y = Ui.top = HEAD - Scroll;
        page_aside();
        Scroll = min(Scroll, max(0, Ui.y + Scroll + 20 - (h - foot)));
        canvas_unclip(&Canvas);
        return;
    }
    step = (h - 78 - 46) / PAGE_COUNT;
    step = step > 48 ? 48 : step < 34 ? 34 : step;
    for (i = 0; i < PAGE_COUNT; i++)
        if (ui_nav(12, 74 + i * step, SIDE - 24, step - 4, pics[i], PageNames[i], i == Page))
        {
            Page = i;
            Scroll = 0;
        }
    if (h > 74 + PAGE_COUNT * step + 40)
    {
        const char *where = c ? card_place(c) : "";
        draw_text(&Canvas, 24, h - (where[0] ? 48 : 32), 13, c && c->pretend ? Skin.warn : Skin.dim, LEFT, SIDE - 30, c ? c->pretend ? "Pretend card" : c->name : drivers_waking() && FoundCount ? "Waking up..." : "No card driver yet");
        if (where[0])
            draw_text(&Canvas, 24, h - 30, 13, Skin.dim, LEFT, SIDE - 30, where);
    }
    draw_line(&Canvas, SIDE, 16, SIDE, h - 16, 1, Skin.line);

    /* The bar comes first, so its buttons keep their numbers on every page. */
    foot = bar(w, h);
    if (Ui.count != before && Ui.focus > PAGE_COUNT)
        Ui.focus = max(0, Ui.focus + Ui.count - before); /* stay on the same control when the bar comes or goes */
    before = Ui.count;
    canvas_clip(&Canvas, SIDE + 1, 0, w - SIDE - 1, h - foot);
    Ui.left = SIDE + 28;
    Ui.width = min(w - SIDE - 56, 900);
    Ui.y = Ui.top = HEAD - Scroll;
    draw_text(&Canvas, Ui.left, 22 - Scroll, 24 | BOLD, Skin.text, LEFT, 0, PageNames[page]);
    page_draw(page);
    if (page != Page)
        return;
    PageHeight = Ui.y + Scroll + 20;
    y = max(0, PageHeight - (h - foot));
    if (Scroll > y)
        Scroll = y;
    if (y > 0)
    {
        float room = h - foot - 16, size = max(30, room * (h - foot) / PageHeight);
        draw_box(&Canvas, w - 10, 8 + (room - size) * Scroll / y, 4, size, 2, TINT(Skin.text, 112), TINT(Skin.text, 112));
    }
    canvas_unclip(&Canvas);
}

/* Once for what the person did, once more to show what came of it. */
static void frame(BOOL input)
{
    RECT r;
    int w, h;

    GetClientRect(Window, &r);
    w = r.right, h = r.bottom;
    if (w < 1 || h < 1)
        return;
    if (Canvas.w != w || Canvas.h != h || Canvas.s != Scale)
    {
        if (!canvas_size(&Canvas, w, h, Scale))
            return;
    }
    draw();
    if (input)
    {
        BOOL was = Ui.released;
        Ui.pressed = Ui.released = FALSE;
        Ui.key = 0;
        if (was)
            Ui.active = 0;
        if (Ui.changed || was)
        {
            Ui.changed = FALSE;
            draw();
        }
    }
    InvalidateRect(Window, NULL, FALSE);
}

static void tray(BOOL on)
{
    NOTIFYICONDATAW n;
    ZeroMemory(&n, sizeof(n));
    n.cbSize = sizeof(n);
    n.hWnd = Window;
    n.uID = 1;
    n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    n.uCallbackMessage = WM_TRAY;
    n.hIcon = LoadIconW(Inst, MAKEINTRESOURCEW(IDI_OVERPAW));
    lstrcpyW(n.szTip, L"Overpaw");
    Shell_NotifyIconW(on ? NIM_ADD : NIM_DELETE, &n);
}

static void come_back(void)
{
    if (!IsWindowVisible(Window))
        tray(FALSE);
    ShowWindow(Window, IsIconic(Window) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(Window);
    frame(FALSE);
}

static LRESULT CALLBACK strip_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    PAINTSTRUCT ps;
    if (msg == WM_PAINT)
    {
        BeginPaint(hwnd, &ps);
        if (Strip.dc)
            BitBlt(ps.hdc, 0, 0, Strip.w, Strip.h, Strip.dc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_NCHITTEST)
        return HTTRANSPARENT;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void strip_tick(void)
{
    if (!Overlay || !canvas_size(&Strip, (int)(700 * Scale), (int)(28 * Scale), Scale))
        return;
    canvas_unclip(&Strip);
    overlay_draw(&Strip);
    SetWindowPos(Overlay, HWND_TOPMOST, (int)(12 * Scale), (int)(12 * Scale), Strip.clip.right, Strip.h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(Overlay, NULL, FALSE);
}

void overlay_show(BOOL on)
{
    if (on && !Overlay)
        Overlay = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, L"OverpawStrip", L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, Inst, NULL);
    else if (!on && Overlay)
    {
        DestroyWindow(Overlay);
        Overlay = NULL;
    }
    strip_tick();
}

static void keys(BOOL on)
{
    static const int letters[] = {'P', 'S', 'O'};
    int i;
    for (i = 0; i < 3; i++)
        if (on)
            RegisterHotKey(Window, i + 1, MOD_CONTROL | MOD_SHIFT, letters[i]);
        else
            UnregisterHotKey(Window, i + 1);
}

/* Gets out of the way when the person uses the maker's app, and comes back when they don't. */
static void aside_or_not(void)
{
    static int was = -1;
    if (was == Aside)
        return;
    was = Aside;
    keys(!Aside);
    overlay_show(!Aside && Options.overlay);
    if (Aside)
    {
        if (ModeBack)
            mode_back();
        log_stop();
    }
    Scroll = 0;
    Ui.focus = 0;
}

static void focus_into_view(void)
{
    float h = Canvas.h / Canvas.s - 70;
    if (Ui.focus <= PAGE_COUNT || !Ui.focus_h)
        return;
    if (Ui.focus_y < 10)
        Scroll = max(0, Scroll + Ui.focus_y - 60);
    else if (Ui.focus_y + Ui.focus_h > h)
        Scroll += Ui.focus_y + Ui.focus_h - h + 40;
}

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    static int second;
    PAINTSTRUCT ps;
    int old;

    switch (msg)
    {
        case WM_CREATE:
            Window = hwnd;
            SetTimer(hwnd, 1, 1000, NULL);
            return 0;
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED)
                frame(FALSE);
            return 0;
        case WM_GETMINMAXINFO:
            ((MINMAXINFO *)lp)->ptMinTrackSize.x = (int)(780 * Scale);
            ((MINMAXINFO *)lp)->ptMinTrackSize.y = (int)(480 * Scale);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            BeginPaint(hwnd, &ps);
            if (Canvas.dc)
                BitBlt(ps.hdc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top, Canvas.dc, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
            EndPaint(hwnd, &ps);
            return 0;
        case WM_TIMER:
            second++;
            /* While drivers are starting, each one shows up at once. */
            if (second % (drivers_waking() ? 2 : 10) == 0 && cards_again())
                aside_or_not();
            if (Aside)
            {
                if (!IsWindowVisible(hwnd))
                    DestroyWindow(hwnd);
                else if (!IsIconic(hwnd))
                    frame(FALSE);
                return 0;
            }
            cards_tick();
            games_tick(second);
            if (ModeBack && seconds() >= ModeBack)
                mode_back();
            if (Options.log)
                log_line();
            if (Overlay)
                strip_tick();
            if (IsWindowVisible(hwnd) && !IsIconic(hwnd))
                frame(FALSE);
            return 0;
        case WM_MOUSEMOVE:
            old = Ui.hot;
            Ui.mx = GET_X_LPARAM(lp) / Scale;
            Ui.my = GET_Y_LPARAM(lp) / Scale;
            if (!Tracking)
            {
                TRACKMOUSEEVENT t = {sizeof(t), TME_LEAVE, hwnd, 0};
                Tracking = TrackMouseEvent(&t);
            }
            draw();
            if (Ui.changed)
            {
                Ui.changed = FALSE;
                draw();
            }
            if (Ui.hot != old || Ui.down || Page == PAGE_LIVE)
                InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_MOUSELEAVE:
            Tracking = FALSE;
            Ui.mx = Ui.my = -1000;
            frame(FALSE);
            return 0;
        case WM_LBUTTONDOWN:
            SetCapture(hwnd);
            Ui.mx = GET_X_LPARAM(lp) / Scale;
            Ui.my = GET_Y_LPARAM(lp) / Scale;
            Ui.down = Ui.pressed = TRUE;
            Ui.focus = 0;
            frame(TRUE);
            return 0;
        case WM_LBUTTONUP:
            if (!Ui.down)
                return 0;
            Ui.mx = GET_X_LPARAM(lp) / Scale;
            Ui.my = GET_Y_LPARAM(lp) / Scale;
            Ui.down = FALSE;
            Ui.released = TRUE;
            ReleaseCapture();
            frame(TRUE);
            return 0;
        case WM_CAPTURECHANGED:
            if (Ui.down)
            {
                Ui.down = FALSE;
                Ui.active = 0;
            }
            return 0;
        case WM_MOUSEWHEEL:
            Scroll = max(0, Scroll - GET_WHEEL_DELTA_WPARAM(wp) * 0.7f);
            frame(FALSE); /* finds out where the page ends */
            frame(FALSE);
            return 0;
        case WM_KEYDOWN:
            switch (wp)
            {
                case VK_TAB:
                    if (GetKeyState(VK_CONTROL) < 0)
                    {
                        Page = (Page + (GetKeyState(VK_SHIFT) < 0 ? PAGE_COUNT - 1 : 1)) % PAGE_COUNT;
                        Scroll = 0;
                        Ui.focus = Page + 1;
                    }
                    else
                    {
                        Ui.focus += GetKeyState(VK_SHIFT) < 0 ? -1 : 1;
                        if (Ui.focus < 1)
                            Ui.focus = Ui.count;
                        if (Ui.focus > Ui.count)
                            Ui.focus = 1;
                    }
                    Ui.show_focus = TRUE;
                    frame(FALSE);
                    focus_into_view();
                    frame(FALSE);
                    return 0;
                case VK_PRIOR:
                case VK_NEXT:
                    Scroll = max(0, Scroll + (wp == VK_NEXT ? 400 : -400));
                    frame(FALSE);
                    frame(FALSE);
                    return 0;
                case VK_RETURN:
                case VK_SPACE:
                    if (Ui.typing)
                        return 0;
                    Ui.key = VK_SPACE;
                    frame(TRUE);
                    return 0;
                case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
                    Ui.key = (int)wp;
                    frame(TRUE);
                    return 0;
            }
            return 0;
        case WM_CHAR:
            if (Ui.typing)
            {
                page_typed((WCHAR)wp);
                frame(FALSE);
            }
            return 0;
        case WM_HOTKEY:
            if (wp == 4 && Aside)
            {
                app_open(app_in_charge(0));
                return 0;
            }
            if (wp == 1 || wp == 4)
                come_back();
            if (wp == 2)
            {
                char text[200];
                screenshot(text, sizeof(text));
                say("%s", text);
            }
            if (wp == 3)
            {
                Options.overlay = !Options.overlay;
                overlay_show(Options.overlay);
                settings_save();
            }
            frame(FALSE);
            return 0;
        case WM_ADDGAME:
            game_ask();
            frame(FALSE);
            return 0;
        case WM_APPSWITCH:
            if (cards_again())
                aside_or_not();
            frame(FALSE);
            return 0;
        case WM_TRAY:
            if (lp == WM_LBUTTONUP || lp == WM_RBUTTONUP)
            {
                if (lp == WM_LBUTTONUP)
                    come_back();
                else
                {
                    HMENU m = CreatePopupMenu();
                    POINT p;
                    int got;
                    AppendMenuW(m, 0, 1, L"Open Overpaw");
                    AppendMenuW(m, 0, 2, L"Close it completely");
                    GetCursorPos(&p);
                    SetForegroundWindow(hwnd);
                    got = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd, NULL);
                    DestroyMenu(m);
                    if (got == 1)
                        come_back();
                    if (got == 2)
                    {
                        Leaving = TRUE;
                        DestroyWindow(hwnd);
                    }
                }
            }
            return 0;
        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            Scale = skin_load(hwnd);
            strip_tick();
            frame(FALSE);
            return 0;
        case WM_DISPLAYCHANGE:
            modes_load();
            frame(FALSE);
            return 0;
        case WM_CLOSE:
            if (Options.tray && !Leaving && !Aside)
            {
                tray(TRUE);
                ShowWindow(hwnd, SW_HIDE);
                return 0;
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_ENDSESSION:
            if (wp)
            {
                cards_finish();
                settings_save();
                ini_flush();
            }
            return 0;
        case WM_DESTROY:
            if (!IsWindowVisible(hwnd))
                tray(FALSE);
            if (ModeBack)
                mode_back();
            cards_finish();
            log_stop();
            settings_save();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show)
{
    const WCHAR *arg;
    WNDCLASSEXW wc;
    RECT area, r;
    HWND other;
    MSG msg;
    int w, h;

    Inst = inst;
    if (wcsstr(cmd, L"/check"))
        return app_check();
    if (wcsstr(cmd, L"/note"))
        return app_note(inst);
    other = FindWindowW(L"Overpaw", NULL);
    if (other)
    {
        PostMessageW(other, WM_HOTKEY, wcsstr(cmd, L"/graphics") ? 4 : 1, 0);
        return 0;
    }
    CoInitialize(NULL);
    Scale = skin_load(NULL);
    if (!draw_start(inst))
        return 1;
    settings_load();
    app_new();
    cards_start(wcsstr(cmd, L"/pretend") != NULL);
    if (Aside && wcsstr(cmd, L"/graphics"))
    {
        app_open(app_in_charge(0));
        return 0;
    }
    modes_load();
    cards_tick();
    arg = wcsstr(cmd, L"/page:");
    if (arg)
        Page = max(0, min(PAGE_COUNT - 1, _wtoi(arg + 6)));

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = strip_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"OverpawStrip";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = proc;
    wc.hIcon = wc.hIconSm = LoadIconW(inst, MAKEINTRESOURCEW(IDI_OVERPAW));
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"Overpaw";
    if (!RegisterClassExW(&wc))
        return 1;

    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    SetRect(&r, 0, 0, (int)(1060 * Scale), (int)(700 * Scale));
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    w = min(r.right - r.left, area.right - area.left);
    h = min(r.bottom - r.top, area.bottom - area.top);
    if (!CreateWindowExW(0, L"Overpaw", L"Overpaw (Graphics)", WS_OVERLAPPEDWINDOW, area.left + (area.right - area.left - w) / 2, area.top + (area.bottom - area.top - h) / 2, w, h, NULL, NULL, inst, NULL))
        return 1;
    cards_again(); /* remembers how things stand */
    aside_or_not();
    ShowWindow(Window, show);

    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return (int)msg.wParam;
}
