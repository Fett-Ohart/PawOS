/*
 * PROJECT:     PawOS shared look
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A window in the PawOS style to copy from: side bar, headings, rows, switch, bar, buttons
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Built as pawui_example.exe, not part of the CD.
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <windowsx.h>
#include <reactos/pawui.h>

static PAWUI g_Ui;
static INT g_Hot = -1, g_Page = 0;
static BOOL g_On = TRUE;

static const PCWSTR g_Pages[] = { L"Overview", L"Drives", L"History", L"Settings" };

/* Every clickable thing has a number and a place. Sizes are for 96 dpi and get scaled in one spot. */
enum { ITEM_SWITCH = 4, ITEM_DO, ITEM_PLAIN, ITEM_DANGER, ITEM_COUNT };

static RECT
Place(INT Item)
{
    static const RECT Places[] =
    {
        { 8, 10, 158, 42 }, { 8, 46, 158, 78 }, { 8, 82, 158, 114 }, { 8, 118, 158, 150 },
        { 484, 116, 520, 136 }, { 184, 288, 304, 318 }, { 312, 288, 412, 318 }, { 420, 288, 520, 318 },
    };
    RECT rc;

    rc.left = PawUi_Scale(&g_Ui, Places[Item].left);
    rc.top = PawUi_Scale(&g_Ui, Places[Item].top);
    rc.right = PawUi_Scale(&g_Ui, Places[Item].right);
    rc.bottom = PawUi_Scale(&g_Ui, Places[Item].bottom);
    return rc;
}

static RECT
Box(INT Left, INT Top, INT Right, INT Bottom)
{
    RECT rc;

    SetRect(&rc, PawUi_Scale(&g_Ui, Left), PawUi_Scale(&g_Ui, Top), PawUi_Scale(&g_Ui, Right), PawUi_Scale(&g_Ui, Bottom));
    return rc;
}

static VOID
Paint(HDC hdc, const RECT *Client)
{
    PCPAWUI Ui = &g_Ui;
    RECT rc;
    UINT State;
    INT i;

    /* 1. One color from edge to edge. No panels, no cards, no frames on top of it. */
    FillRect(hdc, Client, Ui->FaceBrush);

    /* 2. The side bar: only the chosen page and the one under the mouse have something behind them */
    for (i = 0; i < 4; ++i)
    {
        State = (i == g_Page ? PAWUI_CHOSEN : 0) | (i == g_Hot ? PAWUI_HOT : 0);
        rc = Place(i);
        PawUi_Row(Ui, hdc, &rc, State);
        rc.left += PawUi_Scale(Ui, 12);
        PawUi_Text(Ui, hdc, Ui->Bold, PawUi_RowText(Ui, State), g_Pages[i], &rc, 0);
    }

    /* 3. One title, then parts with a heading and a line instead of a box */
    rc = Box(184, 10, 520, 44);
    PawUi_Text(Ui, hdc, Ui->Title, Ui->Text, g_Pages[g_Page], &rc, 0);
    rc = Box(184, 44, 520, 64);
    PawUi_Text(Ui, hdc, Ui->Small, Ui->Dim, L"One short line that says what this page is for.", &rc, 0);

    rc = Box(184, 80, 520, 100);
    PawUi_Heading(Ui, hdc, &rc, L"Something to switch");
    rc = Box(184, 106, 470, 126);
    PawUi_Text(Ui, hdc, Ui->Bold, Ui->Text, L"Keep an eye on it", &rc, 0);
    rc = Box(184, 126, 470, 146);
    PawUi_Text(Ui, hdc, Ui->Font, Ui->Dim, g_On ? L"On. You hear from it when something is up." : L"Off", &rc, 0);
    rc = Place(ITEM_SWITCH);
    PawUi_Switch(Ui, hdc, &rc, (g_On ? PAWUI_CHOSEN : 0) | (g_Hot == ITEM_SWITCH ? PAWUI_HOT : 0));

    rc = Box(184, 164, 520, 184);
    PawUi_Heading(Ui, hdc, &rc, L"Something with a number");
    rc = Box(184, 190, 420, 210);
    PawUi_Text(Ui, hdc, Ui->Bold, Ui->Text, L"PawOS (C:)", &rc, 0);
    rc = Box(420, 190, 520, 210);
    PawUi_Text(Ui, hdc, Ui->Bold, Ui->Accent, L"64%", &rc, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
    rc = Box(184, 214, 520, 220);
    PawUi_Bar(Ui, hdc, &rc, 640, Ui->Accent);
    rc = Box(184, 230, 420, 250);
    PawUi_Text(Ui, hdc, Ui->Bold, Ui->Text, L"Games (D:)", &rc, 0);
    rc = Box(420, 230, 520, 250);
    PawUi_Text(Ui, hdc, Ui->Bold, Ui->Text, L"Almost full", &rc, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
    rc = Box(184, 254, 520, 260);
    PawUi_Bar(Ui, hdc, &rc, 960, Ui->Danger);

    /* 4. One main button, the others quiet, the red one only for what can't be undone */
    rc = Place(ITEM_DO);
    PawUi_Button(Ui, hdc, &rc, L"Do it", PAWUI_DO, g_Hot == ITEM_DO ? PAWUI_HOT : 0);
    rc = Place(ITEM_PLAIN);
    PawUi_Button(Ui, hdc, &rc, L"Not now", PAWUI_PLAIN, g_Hot == ITEM_PLAIN ? PAWUI_HOT : 0);
    rc = Place(ITEM_DANGER);
    PawUi_Button(Ui, hdc, &rc, L"Delete", PAWUI_DANGER, g_Hot == ITEM_DANGER ? PAWUI_HOT : 0);
}

static LRESULT CALLBACK
WndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_CREATE:
            PawUi_Load(&g_Ui, hWnd);
            return 0;

        /* The look or the size of the letters changed */
        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            PawUi_Load(&g_Ui, hWnd);
            InvalidateRect(hWnd, NULL, FALSE);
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

            /* Drawn out of sight first, so nothing flickers */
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
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            INT i, Hot = -1;

            if (Msg == WM_MOUSEMOVE)
            {
                TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hWnd, 0 };
                TrackMouseEvent(&Track);
                for (i = 0; i < ITEM_COUNT; ++i)
                {
                    RECT rc = Place(i);
                    if (PtInRect(&rc, pt))
                        Hot = i;
                }
            }
            if (Hot != g_Hot)
            {
                g_Hot = Hot;
                InvalidateRect(hWnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONDOWN:
            if (g_Hot == ITEM_SWITCH)
                g_On = !g_On;
            else if (g_Hot >= 0 && g_Hot < 4)
                g_Page = g_Hot;
            InvalidateRect(hWnd, NULL, FALSE);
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
    WNDCLASSW Class = { 0 };
    MSG Msg;

    Class.lpfnWndProc = WndProc;
    Class.hInstance = hInstance;
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.lpszClassName = L"PawUiExample";
    RegisterClassW(&Class);
    CreateWindowW(L"PawUiExample", L"Example", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 180, 60, 548, 364, NULL, NULL, hInstance, NULL);

    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&Msg);
        DispatchMessageW(&Msg);
    }
    return 0;
}
