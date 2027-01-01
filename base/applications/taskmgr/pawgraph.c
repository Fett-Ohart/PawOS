/*
 * PROJECT:     PawOS Task Manager
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Smooth graphs in the colors of the chosen look
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include <shlwapi.h>

#define STRIP_CLASS L"PawTaskGraphs"

PAWUI PawUi;
COLORREF PawColorCpu, PawColorMem, PawColorKernel;

static HWND hStrip;

extern TM_GRAPH_CONTROL PerformancePageCpuUsageHistoryGraph;
extern TM_GRAPH_CONTROL PerformancePageMemUsageHistoryGraph;

/*
 * Colors
 */
static INT Light(COLORREF Color)
{
    return (GetRValue(Color) * 77 + GetGValue(Color) * 151 + GetBValue(Color) * 28) >> 8;
}

/* A second color that is as strong as the first, but can't be mistaken for it */
static COLORREF Neighbor(COLORREF Color)
{
    WORD Hue, Luminance, Saturation;
    COLORREF New;
    INT Step;

    ColorRGBToHLS(Color, &Hue, &Luminance, &Saturation);
    New = ColorHLSToRGB((Hue + 70) % 240, Luminance, max(Saturation, 120));

    /* It has to be readable as text too */
    for (Step = 0; Step < 8 && abs(Light(New) - Light(PawUi.Face)) < 90; Step++)
        New = PawUi_Mix(New, PawUi.Text, 40);
    return New;
}

void PawGraph_LoadLook(void)
{
    PawUi_Load(&PawUi, hMainWnd);
    PawColorCpu = PawUi.Accent;
    PawColorMem = Neighbor(PawUi.Accent);
    PawColorKernel = PawUi.Danger;
}

/*
 * Graphs
 */
static void Blend(DWORD *Pixel, COLORREF Color, INT Alpha)
{
    INT r = (*Pixel >> 16) & 0xFF, g = (*Pixel >> 8) & 0xFF, b = *Pixel & 0xFF;

    if (Alpha <= 0)
        return;
    r += (GetRValue(Color) - r) * Alpha / 256;
    g += (GetGValue(Color) - g) * Alpha / 256;
    b += (GetBValue(Color) - b) * Alpha / 256;
    *Pixel = (r << 16) | (g << 8) | b;
}

/* Where the line is at column x, counted from the right, in 1/256 pixels from the top */
static INT HeightAt(const PAWPLOT *Plot, INT x, INT Step, INT Height)
{
    UINT Back = x / Step;
    INT Part = x % Step, First, Second;

    if (Back + 1 >= Plot->Count)
        return Height * 256;

    First = Plot->Points[(Plot->Newest + Plot->Count - Back) % Plot->Count];
    Second = Plot->Points[(Plot->Newest + Plot->Count - Back - 1) % Plot->Count];
    First = min(First, 100) * Step + (min(Second, 100) - min(First, 100)) * Part;
    return Height * 256 - First * 256 / (100 * Step) * Height;
}

static void DrawPlot(DWORD *Bits, INT cx, INT cy, const PAWPLOT *Plot, INT Step, INT Thick)
{
    INT Room = cy - Thick - 1;  /* a line at 0 or 100 percent stays whole */
    INT x, y, Before, After, Top, Bottom, Cover;
    DWORD *Column;

    if (!Plot->Points || !Plot->Count || Room < 1)
        return;

    After = HeightAt(Plot, 0, Step, Room);
    for (x = 0; x < cx; x++)
    {
        /* Nothing is drawn for the time before the start */
        UINT Back = x / Step + 1;
        if (Back >= Plot->Count || Plot->Points[(Plot->Newest + Plot->Count - Back) % Plot->Count] == NO_POINT)
            break;
        Column = Bits + (cx - 1 - x);
        Before = After;
        After = HeightAt(Plot, x + 1, Step, Room);
        Top = min(Before, After);
        Bottom = max(Before, After) + Thick * 256;

        for (y = Top / 256; y < cy; y++)
        {
            /* How much of this pixel is covered by the line */
            Cover = min((y + 1) * 256, Bottom) - max(y * 256, Top);
            if (Cover < 0)
                Cover = 0;
            if (Plot->Fill)
                Blend(&Column[y * cx], Plot->Color, (256 - Cover) * (92 - 56 * y / cy) / 256);
            else if (!Cover)
                break;
            Blend(&Column[y * cx], Plot->Color, Cover);
        }
    }
}

void PawGraph_Draw(HDC hdc, const RECT *Rect, const PAWPLOT *Plots, UINT PlotCount, PCWSTR Name)
{
    INT cx = Rect->right - Rect->left, cy = Rect->bottom - Rect->top, x, y;
    INT Thick = max(2, PawUi_Scale(&PawUi, 2)), Step = max(3, PawUi_Scale(&PawUi, 4));
    BITMAPINFO Info = {{ sizeof(Info.bmiHeader), cx, -cy, 1, 32, BI_RGB }};
    COLORREF Grid = PawUi_Mix(PawUi.Face, PawUi.Line, 72);
    HBITMAP hBitmap;
    HDC hdcMem;
    DWORD *Bits, Face, Line;
    UINT i;

    if (cx <= 0 || cy <= 0)
        return;
    hBitmap = CreateDIBSection(hdc, &Info, DIB_RGB_COLORS, (PVOID *)&Bits, NULL, 0);
    hdcMem = CreateCompatibleDC(hdc);
    if (hBitmap && hdcMem)
    {
        HGDIOBJ hOld = SelectObject(hdcMem, hBitmap);

        Face = RGB(GetBValue(PawUi.Face), GetGValue(PawUi.Face), GetRValue(PawUi.Face));
        Line = RGB(GetBValue(Grid), GetGValue(Grid), GetRValue(Grid));
        for (y = 0; y < cy; y++)
        {
            /* Only the quarters, and the ground everything stands on */
            BOOL Quarter = (y == cy - 1) || (y < cy - 1 && y % max(1, cy / 4) == 0 && y / max(1, cy / 4) < 4);

            for (x = 0; x < cx; x++)
                Bits[y * cx + x] = Quarter ? Line : Face;
        }
        if (Name)
        {
            RECT rc = { Thick * 2, Thick, cx, cy };

            PawUi_Text(&PawUi, hdcMem, PawUi.Small, PawUi.Dim, Name, &rc, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
            GdiFlush();
        }
        for (i = 0; i < PlotCount; i++)
            DrawPlot(Bits, cx, cy, &Plots[i], Step, Thick);

        GdiFlush();
        BitBlt(hdc, Rect->left, Rect->top, cx, cy, hdcMem, 0, 0, SRCCOPY);
        SelectObject(hdcMem, hOld);
    }
    if (hdcMem)
        DeleteDC(hdcMem);
    if (hBitmap)
        DeleteObject(hBitmap);
}

/* A ladder of small bars with the number below it */
void PawGraph_Meter(HDC hdc, const RECT *Rect, INT Percent, INT SecondPercent, COLORREF Color, PCWSTR Text)
{
    INT cx = Rect->right - Rect->left, cy = Rect->bottom - Rect->top;
    INT Letters = PawUi_Scale(&PawUi, 20), Bar = max(2, PawUi_Scale(&PawUi, 3)), Pitch = Bar + max(1, PawUi_Scale(&PawUi, 2));
    INT Width = min(cx, PawUi_Scale(&PawUi, 44)), Bars = max(1, (cy - Letters) / Pitch), i;
    COLORREF Empty = PawUi_Mix(PawUi.Face, PawUi.Line, 110);
    HBITMAP hBitmap = CreateCompatibleBitmap(hdc, cx, cy);
    HDC hdcMem = CreateCompatibleDC(hdc);
    HGDIOBJ hOld;
    RECT rc;

    if (hBitmap && hdcMem)
    {
        hOld = SelectObject(hdcMem, hBitmap);
        SetRect(&rc, 0, 0, cx, cy);
        FillRect(hdcMem, &rc, PawUi.FaceBrush);
        for (i = 0; i < Bars; i++)
        {
            /* Whatever is above zero shows at least one bar */
            COLORREF This = Empty;

            if (i * 100 < Percent * Bars)
                This = Color;
            if (i * 100 < SecondPercent * Bars)
                This = PawColorKernel;
            rc.left = (cx - Width) / 2;
            rc.right = rc.left + Width;
            rc.bottom = cy - Letters - i * Pitch;
            rc.top = rc.bottom - Bar;
            FillSolidRect(hdcMem, &rc, This);
        }
        SetRect(&rc, 0, cy - Letters, cx, cy);
        PawUi_Text(&PawUi, hdcMem, PawUi.Bold, PawUi.Text, Text, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        BitBlt(hdc, Rect->left, Rect->top, cx, cy, hdcMem, 0, 0, SRCCOPY);
        SelectObject(hdcMem, hOld);
    }
    if (hdcMem)
        DeleteDC(hdcMem);
    if (hBitmap)
        DeleteObject(hBitmap);
}

/*
 * The strip above the list of programs
 */
static void DrawPart(HDC hdc, const RECT *Rect, UINT Name, PCWSTR Value, COLORREF Color, PTM_GRAPH_CONTROL Graph,
                     UINT Which)
{
    PAWPLOT Plot = { NULL, Graph->NumberOfPoints, Graph->CurrIndex, Color, TRUE };
    WCHAR Text[64];
    RECT rc = *Rect;

    if (Graph->PointBuffer)
        Plot.Points = Graph->PointBuffer + Which * Graph->NumberOfPoints;

    rc.bottom = rc.top + PawUi_Scale(&PawUi, 24);
    LoadStringW(hInst, Name, Text, _countof(Text));
    PawUi_Text(&PawUi, hdc, PawUi.Bold, PawUi.Text, Text, &rc, 0);
    PawUi_Text(&PawUi, hdc, PawUi.Bold, Color, Value, &rc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    rc.top = rc.bottom;
    rc.bottom = Rect->bottom;
    PawGraph_Draw(hdc, &rc, &Plot, 1, NULL);
}

static void Strip_Paint(HWND hWnd, HDC hdcOut)
{
    RECT Client, rc;
    WCHAR Value[96], Format[48], Of[16];
    ULONG Total = PerfDataGetPhysicalMemoryTotalK(), Free = PerfDataGetPhysicalMemoryAvailableK();
    ULONG Used = (Total > Free) ? Total - Free : 0;
    INT Gap = PawUi_Scale(&PawUi, 24);
    HBITMAP hBitmap;
    HDC hdc;
    HGDIOBJ hOld;

    GetClientRect(hWnd, &Client);
    hBitmap = CreateCompatibleBitmap(hdcOut, Client.right, Client.bottom);
    hdc = CreateCompatibleDC(hdcOut);
    if (hBitmap && hdc)
    {
        hOld = SelectObject(hdc, hBitmap);
        FillRect(hdc, &Client, PawUi.FaceBrush);

        rc = Client;
        rc.right = (Client.right - Gap) / 2;
        wsprintfW(Value, L"%lu%%", PerfDataGetProcessorUsage());
        DrawPart(hdc, &rc, IDS_PAW_PROCESSOR, Value, PawColorCpu, &PerformancePageCpuUsageHistoryGraph, 0);

        rc.left = rc.right + Gap;
        rc.right = Client.right;
        /* In tenths of a GB. The PC keeps a little for itself: 15.9 is sold as 16 */
        LoadStringW(hInst, IDS_PAW_MEMORY_OF, Format, _countof(Format));
        Used = (ULONG)(((ULONGLONG)Used * 10 + 512 * 1024) / (1024 * 1024));
        if (Total >= 4 * 1024 * 1024 - 256 * 1024)
            wsprintfW(Of, L"%lu", (Total + 512 * 1024) / (1024 * 1024));
        else
            wsprintfW(Of, L"%lu.%lu", (Total + 51 * 1024) / (1024 * 1024), (Total + 51 * 1024) % (1024 * 1024) * 10 / (1024 * 1024));
        wsprintfW(Value, Format, Used / 10, Used % 10, Of);
        DrawPart(hdc, &rc, IDS_PAW_MEMORY, Value, PawColorMem, &PerformancePageMemUsageHistoryGraph, 1);

        BitBlt(hdcOut, 0, 0, Client.right, Client.bottom, hdc, 0, 0, SRCCOPY);
        SelectObject(hdc, hOld);
    }
    if (hdc)
        DeleteDC(hdc);
    if (hBitmap)
        DeleteObject(hBitmap);
}

static LRESULT CALLBACK Strip_WndProc(HWND hWnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT ps;

    switch (Message)
    {
        case WM_ERASEBKGND:
            return TRUE;
        case WM_PAINT:
            BeginPaint(hWnd, &ps);
            Strip_Paint(hWnd, ps.hdc);
            EndPaint(hWnd, &ps);
            return 0;
        case WM_LBUTTONDBLCLK:
            /* The big ones */
            TabCtrl_SetCurFocus(hTabWnd, 2);
            return 0;
    }
    return DefWindowProcW(hWnd, Message, wParam, lParam);
}

BOOL PawStrip_Create(HWND hParent)
{
    WNDCLASSW Class = { CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS, Strip_WndProc };

    Class.hInstance = hInst;
    Class.hCursor = LoadCursorW(NULL, (PCWSTR)IDC_ARROW);
    Class.lpszClassName = STRIP_CLASS;
    RegisterClassW(&Class);
    hStrip = CreateWindowW(STRIP_CLASS, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 0, 0,
                           hParent, NULL, hInst, NULL);
    return hStrip != NULL;
}

INT PawStrip_Height(void)
{
    return PawUi_Scale(&PawUi, 96);
}

void PawStrip_Move(INT x, INT y, INT cx)
{
    MoveWindow(hStrip, x, y, cx, PawStrip_Height(), TRUE);
}

void PawStrip_Update(void)
{
    if (hStrip)
        InvalidateRect(hStrip, NULL, FALSE);
}
