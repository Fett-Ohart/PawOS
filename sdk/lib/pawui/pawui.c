/*
 * PROJECT:     PawOS shared look
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The colors, letters and shapes of the chosen look, for windows that draw themselves
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <uxtheme.h>
#include <vsstyle.h>
#include <vssym32.h>
#include <reactos/pawui.h>

/* Height of the letters that the looks have at 96 dpi and normal size */
#define NORMAL_LETTERS 12

static BYTE
Mix8(INT From, INT To, INT Amount)
{
    return (BYTE)(From + (To - From) * Amount / 256);
}

COLORREF
PawUi_Mix(COLORREF From, COLORREF To, INT Amount)
{
    return RGB(Mix8(GetRValue(From), GetRValue(To), Amount),
               Mix8(GetGValue(From), GetGValue(To), Amount),
               Mix8(GetBValue(From), GetBValue(To), Amount));
}

static INT
Brightness(COLORREF Color)
{
    return (GetRValue(Color) * 299 + GetGValue(Color) * 587 + GetBValue(Color) * 114) / 1000;
}

COLORREF
PawUi_ReadableOn(COLORREF Back)
{
    return Brightness(Back) > 128 ? RGB(16, 16, 28) : RGB(255, 255, 255);
}

INT
PawUi_Scale(PCPAWUI Ui, INT Size)
{
    return MulDiv(Size, Ui->Dpi, 96);
}

static HFONT
MakeFont(const LOGFONTW *Base, INT Percent, INT Weight)
{
    LOGFONTW Font = *Base;

    Font.lfHeight = MulDiv(Font.lfHeight, Percent, 100);
    Font.lfWidth = 0;
    Font.lfWeight = Weight;
    return CreateFontIndirectW(&Font);
}

void
PawUi_Free(PPAWUI Ui)
{
    HGDIOBJ Objects[6];
    UINT i;

    Objects[0] = Ui->Font;
    Objects[1] = Ui->Bold;
    Objects[2] = Ui->Title;
    Objects[3] = Ui->Small;
    Objects[4] = Ui->FaceBrush;
    Objects[5] = Ui->PageBrush;
    for (i = 0; i < 6; ++i)
    {
        if (Objects[i])
            DeleteObject(Objects[i]);
    }
    ZeroMemory(Ui, sizeof(*Ui));
}

void
PawUi_Load(PPAWUI Ui, HWND hWnd)
{
    NONCLIENTMETRICSW Metrics;
    HTHEME hTheme;
    HDC hdc;
    INT Letters;

    PawUi_Free(Ui);
    Ui->hWnd = hWnd;

    Ui->Face = GetSysColor(COLOR_BTNFACE);
    Ui->Page = GetSysColor(COLOR_WINDOW);
    Ui->Text = GetSysColor(COLOR_BTNTEXT);
    Ui->Line = GetSysColor(COLOR_BTNSHADOW);
    Ui->Accent = GetSysColor(COLOR_HOTLIGHT);
    Ui->Pick = GetSysColor(COLOR_HIGHLIGHT);
    Ui->PickText = GetSysColor(COLOR_HIGHLIGHTTEXT);
    Ui->Dim = PawUi_Mix(Ui->Text, Ui->Face, 60);
    Ui->Dark = Brightness(Ui->Face) < 128;

    /* The looks keep the color of their close button here */
    Ui->Danger = RGB(196, 43, 60);
    hTheme = IsAppThemed() ? OpenThemeData(hWnd, L"WINDOW") : NULL;
    if (hTheme)
    {
        GetThemeColor(hTheme, WP_CLOSEBUTTON, CBS_NORMAL, TMT_FILLCOLORHINT, &Ui->Danger);
        CloseThemeData(hTheme);
    }
    Ui->Heading = Ui->Accent;
    hTheme = IsAppThemed() ? OpenThemeData(hWnd, L"BUTTON") : NULL;
    if (hTheme)
    {
        GetThemeColor(hTheme, BP_GROUPBOX, GBS_NORMAL, TMT_TEXTCOLOR, &Ui->Heading);
        CloseThemeData(hTheme);
    }
    Ui->DangerText = PawUi_ReadableOn(Ui->Danger);

    hdc = GetDC(NULL);
    Ui->Dpi = GetDeviceCaps(hdc, LOGPIXELSY);
    ReleaseDC(NULL, hdc);

    ZeroMemory(&Metrics, sizeof(Metrics));
    Metrics.cbSize = sizeof(Metrics);
#if (WINVER >= 0x0600)
    Metrics.cbSize -= sizeof(Metrics.iPaddedBorderWidth);   /* unknown to the 5.x that PawOS says it is */
#endif
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, Metrics.cbSize, &Metrics, 0);

    /* Large letters need a larger window around them */
    Letters = Metrics.lfMessageFont.lfHeight;
    if (Letters < 0)
        Letters = -Letters;
    Ui->Dpi = max(Ui->Dpi, MulDiv(96, Letters, NORMAL_LETTERS));

    Ui->Font = MakeFont(&Metrics.lfMessageFont, 108, FW_NORMAL);
    Ui->Bold = MakeFont(&Metrics.lfMessageFont, 108, FW_BOLD);
    Ui->Title = MakeFont(&Metrics.lfMessageFont, 160, FW_BOLD);
    Ui->Small = MakeFont(&Metrics.lfMessageFont, 100, FW_NORMAL);
    Ui->FaceBrush = CreateSolidBrush(Ui->Face);
    Ui->PageBrush = CreateSolidBrush(Ui->Page);
}

HBRUSH
PawUi_CtlColor(PCPAWUI Ui, HDC hdc)
{
    SetTextColor(hdc, Ui->Text);
    SetBkColor(hdc, Ui->Face);
    SetBkMode(hdc, TRANSPARENT);
    return Ui->FaceBrush;
}

/* How much of a pixel lies inside a circle, in 1/256, from 4 x 4 points in it. Works on whole numbers:
 * the middle of the circle is at (Radius, Radius), the pixel at (x, y) left above of it. */
static INT
Corner(INT x, INT y, INT Radius)
{
    INT i, j, dx, dy, Inside = 0;

    for (j = 1; j < 8; j += 2)
    {
        for (i = 1; i < 8; i += 2)
        {
            dx = (Radius - x) * 8 - i;
            dy = (Radius - y) * 8 - j;
            if (dx * dx + dy * dy <= Radius * Radius * 64)
                ++Inside;
        }
    }
    return Inside * 16;
}

/* The same for a pixel of a rounded rectangle */
static INT
Cover(INT x, INT y, INT Width, INT Height, INT Radius)
{
    if (x < 0 || y < 0 || x >= Width || y >= Height)
        return 0;
    if (x >= Width - Radius)
        x = Width - 1 - x;
    if (y >= Height - Radius)
        y = Height - 1 - y;
    if (x >= Radius || y >= Radius)
        return 256;
    return Corner(x, y, Radius);
}

static DWORD
Blend(DWORD Pixel, COLORREF Color, INT Amount)
{
    return (Mix8((Pixel >> 16) & 255, GetRValue(Color), Amount) << 16) |
           (Mix8((Pixel >> 8) & 255, GetGValue(Color), Amount) << 8) |
           Mix8(Pixel & 255, GetBValue(Color), Amount);
}

void
PawUi_RoundRect(HDC hdc, const RECT *Rect, INT Radius, COLORREF Top, COLORREF Bottom, INT Alpha,
                COLORREF Edge, INT EdgeAlpha)
{
    INT Width = Rect->right - Rect->left, Height = Rect->bottom - Rect->top;
    BITMAPINFO Info;
    DWORD *Pixels;
    HBITMAP hBitmap;
    HGDIOBJ hOld;
    HDC hdcMem;
    INT x, y, Outer, Inner;
    COLORREF Color;

    if (Width <= 0 || Height <= 0 || !RectVisible(hdc, Rect))
        return;
    Radius = min(Radius, min(Width, Height) / 2);

    ZeroMemory(&Info, sizeof(Info));
    Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
    Info.bmiHeader.biWidth = Width;
    Info.bmiHeader.biHeight = -Height;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 32;

    hdcMem = CreateCompatibleDC(hdc);
    if (!hdcMem)
        return;
    hBitmap = CreateDIBSection(hdc, &Info, DIB_RGB_COLORS, (PVOID *)&Pixels, NULL, 0);
    if (!hBitmap)
    {
        DeleteDC(hdcMem);
        return;
    }

    hOld = SelectObject(hdcMem, hBitmap);
    BitBlt(hdcMem, 0, 0, Width, Height, hdc, Rect->left, Rect->top, SRCCOPY);
    GdiFlush();

    for (y = 0; y < Height; ++y)
    {
        Color = PawUi_Mix(Top, Bottom, Height > 1 ? y * 256 / (Height - 1) : 0);
        for (x = 0; x < Width; ++x, ++Pixels)
        {
            Outer = Cover(x, y, Width, Height, Radius);
            if (!Outer)
                continue;
            if (Alpha)
                *Pixels = Blend(*Pixels, Color, Outer * Alpha / 256);
            if (EdgeAlpha)
            {
                Inner = Cover(x - 1, y - 1, Width - 2, Height - 2, max(Radius - 1, 0));
                if (Outer > Inner)
                    *Pixels = Blend(*Pixels, Edge, (Outer - Inner) * EdgeAlpha / 256);
            }
        }
    }

    BitBlt(hdc, Rect->left, Rect->top, Width, Height, hdcMem, 0, 0, SRCCOPY);
    SelectObject(hdcMem, hOld);
    DeleteObject(hBitmap);
    DeleteDC(hdcMem);
}

void
PawUi_Text(PCPAWUI Ui, HDC hdc, HFONT hFont, COLORREF Color, PCWSTR Text, const RECT *Rect, UINT Flags)
{
    HGDIOBJ hOld = SelectObject(hdc, hFont ? hFont : Ui->Font);
    INT OldMode = SetBkMode(hdc, TRANSPARENT);
    COLORREF OldColor = SetTextColor(hdc, Color);
    RECT rc = *Rect;

    if (!Flags)
        Flags = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX;
    DrawTextW(hdc, Text, -1, &rc, Flags);

    SetTextColor(hdc, OldColor);
    SetBkMode(hdc, OldMode);
    SelectObject(hdc, hOld);
}

void
PawUi_Heading(PCPAWUI Ui, HDC hdc, const RECT *Rect, PCWSTR Text)
{
    HGDIOBJ hOld;
    SIZE Size;
    INT x, y, Start, Length;

    PawUi_Text(Ui, hdc, Ui->Bold, Ui->Heading, Text, Rect, 0);

    hOld = SelectObject(hdc, Ui->Bold);
    GetTextExtentPoint32W(hdc, Text, lstrlenW(Text), &Size);
    SelectObject(hdc, hOld);

    Start = Rect->left + Size.cx + PawUi_Scale(Ui, 10);
    Length = Rect->right - Start;
    y = (Rect->top + Rect->bottom) / 2;
    for (x = 0; x < Length; ++x)
        SetPixelV(hdc, Start + x, y, PawUi_Mix(Ui->Heading, Ui->Face, 96 + x * 160 / Length));
}

void
PawUi_Row(PCPAWUI Ui, HDC hdc, const RECT *Rect, UINT State)
{
    INT Radius = PawUi_Scale(Ui, 8);

    if (State & PAWUI_CHOSEN)
        PawUi_RoundRect(hdc, Rect, Radius, Ui->Pick, Ui->Pick, 256, Ui->Accent, 256);
    else if ((State & PAWUI_HOT) && !(State & PAWUI_DISABLED))
        PawUi_RoundRect(hdc, Rect, Radius, Ui->Pick, Ui->Pick, 90, Ui->Accent, 0);
    else if (State & PAWUI_FOCUS)
        PawUi_RoundRect(hdc, Rect, Radius, 0, 0, 0, Ui->Accent, 160);
}

COLORREF
PawUi_RowText(PCPAWUI Ui, UINT State)
{
    if (State & PAWUI_DISABLED)
        return GetSysColor(COLOR_GRAYTEXT);
    return (State & PAWUI_CHOSEN) ? Ui->PickText : Ui->Text;
}

void
PawUi_Button(PCPAWUI Ui, HDC hdc, const RECT *Rect, PCWSTR Text, UINT Kind, UINT State)
{
    UINT Flags = DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_END_ELLIPSIS;
    COLORREF Color = Ui->Text, Fill, Edge;
    INT ThemeState;
    HTHEME hTheme;
    RECT rc = *Rect;

    /* The look's own buttons, so they match those of every other program */
    hTheme = (Kind != PAWUI_DANGER || (State & PAWUI_DISABLED)) && IsAppThemed() ? OpenThemeData(Ui->hWnd, L"BUTTON") : NULL;
    if (hTheme)
    {
        if (State & PAWUI_DISABLED)
            ThemeState = PBS_DISABLED;
        else if (State & PAWUI_PRESSED)
            ThemeState = PBS_PRESSED;
        else if (State & PAWUI_HOT)
            ThemeState = PBS_HOT;
        else
            ThemeState = Kind == PAWUI_DO ? PBS_DEFAULTED : PBS_NORMAL;
        DrawThemeBackground(hTheme, hdc, BP_PUSHBUTTON, ThemeState, &rc, NULL);
        GetThemeColor(hTheme, BP_PUSHBUTTON, ThemeState, TMT_TEXTCOLOR, &Color);
        CloseThemeData(hTheme);
    }
    else
    {
        Fill = Kind == PAWUI_DANGER ? Ui->Danger : Kind == PAWUI_DO ? Ui->Accent : Ui->Face;
        Edge = Kind == PAWUI_PLAIN ? Ui->Line : PawUi_Mix(Fill, PawUi_ReadableOn(Fill), 90);
        Color = PawUi_ReadableOn(Fill);
        if (State & PAWUI_DISABLED)
        {
            Fill = Ui->Face;
            Color = GetSysColor(COLOR_GRAYTEXT);
        }
        else if (State & PAWUI_PRESSED)
            Fill = PawUi_Mix(Fill, RGB(0, 0, 0), 50);
        else if (State & PAWUI_HOT)
            Fill = PawUi_Mix(Fill, Color, 28);
        PawUi_RoundRect(hdc, &rc, PawUi_Scale(Ui, 6), Fill, Fill, 256, Edge, 256);
    }

    InflateRect(&rc, -PawUi_Scale(Ui, 4), 0);
    PawUi_Text(Ui, hdc, Ui->Bold, Color, Text, &rc, Flags);

    if (State & PAWUI_FOCUS)
    {
        rc = *Rect;
        InflateRect(&rc, -2, -2);
        PawUi_RoundRect(hdc, &rc, PawUi_Scale(Ui, 5), 0, 0, 0, Color, 150);
    }
}

void
PawUi_DrawItemButton(PCPAWUI Ui, const DRAWITEMSTRUCT *Item, UINT Kind)
{
    WCHAR Text[128];
    UINT State = 0;

    FillRect(Item->hDC, &Item->rcItem, Ui->FaceBrush);
    GetWindowTextW(Item->hwndItem, Text, ARRAYSIZE(Text));
    if (Item->itemState & ODS_DISABLED)
        State |= PAWUI_DISABLED;
    if (Item->itemState & ODS_SELECTED)
        State |= PAWUI_PRESSED;
    if ((Item->itemState & ODS_FOCUS) && !(Item->itemState & ODS_NOFOCUSRECT))
        State |= PAWUI_FOCUS;
    PawUi_Button(Ui, Item->hDC, &Item->rcItem, Text, Kind, State);
}

void
PawUi_Switch(PCPAWUI Ui, HDC hdc, const RECT *Rect, UINT State)
{
    INT Height = Rect->bottom - Rect->top, Gap = max(2, Height / 7);
    BOOL On = (State & PAWUI_CHOSEN) != 0, Off = (State & PAWUI_DISABLED) != 0;
    COLORREF Track = On ? Ui->Accent : PawUi_Mix(Ui->Face, Ui->Text, 50);
    COLORREF Knob = On ? PawUi_ReadableOn(Ui->Accent) : Ui->Text;
    RECT rc = *Rect;

    if ((State & PAWUI_HOT) && !Off)
        Track = PawUi_Mix(Track, Ui->Text, 30);
    PawUi_RoundRect(hdc, &rc, Height / 2, Track, Track, Off ? 110 : 256, Ui->Text, On ? 0 : 150);

    rc.top += Gap;
    rc.bottom -= Gap;
    if (On)
    {
        rc.right -= Gap;
        rc.left = rc.right - (rc.bottom - rc.top);
    }
    else
    {
        rc.left += Gap;
        rc.right = rc.left + (rc.bottom - rc.top);
    }
    PawUi_RoundRect(hdc, &rc, Height, Knob, Knob, Off ? 130 : 256, 0, 0);

    if (State & PAWUI_FOCUS)
    {
        rc = *Rect;
        InflateRect(&rc, 3, 3);
        PawUi_RoundRect(hdc, &rc, Height, 0, 0, 0, Ui->Accent, 200);
    }
}

void
PawUi_Bar(PCPAWUI Ui, HDC hdc, const RECT *Rect, INT Permille, COLORREF Color)
{
    INT Height = Rect->bottom - Rect->top;
    COLORREF Track = PawUi_Mix(Ui->Face, Ui->Text, 44);
    RECT rc = *Rect;

    Permille = max(0, min(1000, Permille));
    PawUi_RoundRect(hdc, &rc, Height / 2, Track, Track, 256, 0, 0);
    if (Permille)
    {
        rc.right = rc.left + max(Height, MulDiv(rc.right - rc.left, Permille, 1000));
        PawUi_RoundRect(hdc, &rc, Height / 2, Color, Color, 256, 0, 0);
    }
}
