/*
 * PROJECT:     ReactOS system libraries
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     StickyKeys, FilterKeys and MouseKeys notification icons
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"

/*
 * The StickyKeys icon is a tiny keyboard corner: a wide Shift key, below it Ctrl,
 * Windows and Alt. A key that waits for the next one is filled halfway, a locked
 * one is full. It is drawn here, because that would be dozens of icon files.
 */

static HICON g_SkIcon, g_FkIcon, g_MkIcon;
static BOOL g_SkShown, g_FkShown, g_MkShown;

#define COLOR_LINE  0xFFF4F6FF
#define COLOR_BACK  0xB0202A44
#define COLOR_FULL  0xFFFFC24A

static void
FillBox(DWORD *Bits, int Size, int x0, int y0, int x1, int y1, DWORD Color)
{
    /* Icons want their colors multiplied by the alpha value only on newer systems: ours takes them plain */
    for (int y = max(y0, 0); y < min(y1, Size); y++)
        for (int x = max(x0, 0); x < min(x1, Size); x++)
            Bits[y * Size + x] = Color;
}

static void
DrawKey(DWORD *Bits, int Size, int x0, int y0, int x1, int y1, bool bLatched, bool bLocked)
{
    int Line = max(1, Size / 16);

    FillBox(Bits, Size, x0, y0, x1, y1, COLOR_LINE);
    x0 += Line;
    y0 += Line;
    x1 -= Line;
    y1 -= Line;
    FillBox(Bits, Size, x0, y0, x1, y1, COLOR_BACK);
    if (bLocked)
        FillBox(Bits, Size, x0, y0, x1, y1, COLOR_FULL);
    else if (bLatched)
        FillBox(Bits, Size, x0, y0 + (y1 - y0) / 2, x1, y1, COLOR_FULL);
}

static HICON
MakeIcon(void (*Draw)(DWORD *Bits, int Size, DWORD dwFlags), DWORD dwFlags)
{
    int Size = GetSystemMetrics(SM_CXSMICON);
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), Size, -Size, 1, 32, BI_RGB } };
    ICONINFO Info = { TRUE };
    DWORD *Bits = NULL;
    HICON hIcon = NULL;

    Info.hbmColor = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void **)&Bits, NULL, 0);
    if (!Info.hbmColor)
        return NULL;
    ZeroMemory(Bits, Size * Size * sizeof(DWORD));
    Draw(Bits, Size, dwFlags);

    /* The mask, for places that don't know transparency: 1 = see through */
    int Stride = ((Size + 15) / 16) * 2;
    BYTE *Mask = (BYTE *)LocalAlloc(LPTR, Stride * Size);
    if (Mask)
    {
        for (int y = 0; y < Size; y++)
            for (int x = 0; x < Size; x++)
                if (!Bits[y * Size + x])
                    Mask[y * Stride + x / 8] |= 0x80 >> (x % 8);
        Info.hbmMask = CreateBitmap(Size, Size, 1, 1, Mask);
        LocalFree(Mask);
    }

    if (Info.hbmMask)
    {
        hIcon = CreateIconIndirect(&Info);
        DeleteObject(Info.hbmMask);
    }
    DeleteObject(Info.hbmColor);
    return hIcon;
}

static void
DrawSticky(DWORD *Bits, int Size, DWORD dwFlags)
{
    int Middle = Size / 2, Third = Size / 3;

    DrawKey(Bits, Size, 0, Size / 8, Size, Middle,
            dwFlags & (SKF_LSHIFTLATCHED | SKF_RSHIFTLATCHED),
            dwFlags & (SKF_LSHIFTLOCKED | SKF_RSHIFTLOCKED));
    DrawKey(Bits, Size, 0, Middle, Third, Size - Size / 8,
            dwFlags & (SKF_LCTLLATCHED | SKF_RCTLLATCHED),
            dwFlags & (SKF_LCTLLOCKED | SKF_RCTLLOCKED));
    DrawKey(Bits, Size, Third, Middle, Size - Third, Size - Size / 8,
            dwFlags & (SKF_LWINLATCHED | SKF_RWINLATCHED),
            dwFlags & (SKF_LWINLOCKED | SKF_RWINLOCKED));
    DrawKey(Bits, Size, Size - Third, Middle, Size, Size - Size / 8,
            dwFlags & (SKF_LALTLATCHED | SKF_RALTLATCHED),
            dwFlags & (SKF_LALTLOCKED | SKF_RALTLOCKED));
}

/* A stopwatch, because the keys need some time */
static void
DrawFilter(DWORD *Bits, int Size, DWORD dwFlags)
{
    int Radius = Size * 7 / 16, cx = Size / 2, cy = Size - Radius - 1;
    int Line = max(1, Size / 16);

    FillBox(Bits, Size, cx - Line, 0, cx + Line, cy, COLOR_LINE);
    for (int y = 0; y < Size; y++)
    {
        for (int x = 0; x < Size; x++)
        {
            int Distance = (2 * x + 1 - 2 * cx) * (2 * x + 1 - 2 * cx) +
                           (2 * y + 1 - 2 * cy) * (2 * y + 1 - 2 * cy);
            if (Distance <= 4 * (Radius - Line) * (Radius - Line))
                Bits[y * Size + x] = COLOR_BACK;
            else if (Distance <= 4 * Radius * Radius)
                Bits[y * Size + x] = COLOR_LINE;
        }
    }
    FillBox(Bits, Size, cx - Line / 2, cy - Radius * 2 / 3, cx - Line / 2 + Line, cy + 1, COLOR_FULL);
    FillBox(Bits, Size, cx, cy, cx + Radius / 2 + 1, cy + Line, COLOR_FULL);
}

/*
 * A mouse. The button that a click would use is filled halfway, one that is held
 * down is full. While the number pad types numbers, the mouse is only an outline.
 */
static void
DrawMouse(DWORD *Bits, int Size, DWORD dwFlags)
{
    int Side = Size / 8, Line = max(1, Size / 16), Buttons = Size / 2;
    bool bMouse = !!(dwFlags & MKF_MOUSEMODE);

    FillBox(Bits, Size, Side + Line, 0, Size - Side - Line, Size, COLOR_LINE);
    FillBox(Bits, Size, Side, Line, Size - Side, Size - Line, COLOR_LINE);
    FillBox(Bits, Size, Side + Line, Line, Size - Side - Line, Size - Line, COLOR_BACK);
    if (!bMouse)
        return;

    DrawKey(Bits, Size, Side, 0, Size / 2 + (Line + 1) / 2, Buttons,
            dwFlags & MKF_LEFTBUTTONSEL, dwFlags & MKF_LEFTBUTTONDOWN);
    DrawKey(Bits, Size, Size / 2 - Line / 2, 0, Size - Side, Buttons,
            dwFlags & MKF_RIGHTBUTTONSEL, dwFlags & MKF_RIGHTBUTTONDOWN);
    FillBox(Bits, Size, Side + Line, Buttons, Size - Side - Line, Size - Line, COLOR_LINE);
}

static HRESULT
UpdateIcon(CSysTray *pSysTray, UINT uId, UINT uTip, bool bShow, BOOL *pbShown, HICON *phIcon,
           void (*Draw)(DWORD *, int, DWORD), DWORD dwFlags)
{
    WCHAR szTip[64];
    HICON hOld = *phIcon;
    HRESULT hr = S_OK;

    if (!bShow)
    {
        if (*pbShown)
            hr = pSysTray->NotifyIcon(NIM_DELETE, uId, NULL, NULL);
        *pbShown = FALSE;
        *phIcon = NULL;
    }
    else
    {
        if (!LoadStringW(g_hInstance, uTip, szTip, _countof(szTip)))
            szTip[0] = UNICODE_NULL;
        *phIcon = MakeIcon(Draw, dwFlags);
        hr = pSysTray->NotifyIcon(*pbShown ? NIM_MODIFY : NIM_ADD, uId, *phIcon, szTip);
        *pbShown = SUCCEEDED(hr);
    }

    if (hOld)
        DestroyIcon(hOld);
    return hr;
}

HRESULT STDMETHODCALLTYPE StickyKeys_Update(_In_ CSysTray *pSysTray)
{
    STICKYKEYS sk = { sizeof(sk) };

    if (!SystemParametersInfoW(SPI_GETSTICKYKEYS, sizeof(sk), &sk, 0))
        return E_FAIL;

    return UpdateIcon(pSysTray, ID_ICON_STICKY, IDS_KEYS_STICKY,
                      (sk.dwFlags & (SKF_STICKYKEYSON | SKF_INDICATOR)) == (SKF_STICKYKEYSON | SKF_INDICATOR),
                      &g_SkShown, &g_SkIcon, DrawSticky, sk.dwFlags);
}

HRESULT STDMETHODCALLTYPE StickyKeys_Init(_In_ CSysTray *pSysTray)
{
    return StickyKeys_Update(pSysTray);
}

HRESULT STDMETHODCALLTYPE StickyKeys_Shutdown(_In_ CSysTray *pSysTray)
{
    return UpdateIcon(pSysTray, ID_ICON_STICKY, 0, false, &g_SkShown, &g_SkIcon, NULL, 0);
}

HRESULT STDMETHODCALLTYPE FilterKeys_Update(_In_ CSysTray *pSysTray)
{
    FILTERKEYS fk = { sizeof(fk) };

    if (!SystemParametersInfoW(SPI_GETFILTERKEYS, sizeof(fk), &fk, 0))
        return E_FAIL;

    return UpdateIcon(pSysTray, ID_ICON_FILTER, IDS_KEYS_FILTER,
                      (fk.dwFlags & (FKF_FILTERKEYSON | FKF_INDICATOR)) == (FKF_FILTERKEYSON | FKF_INDICATOR),
                      &g_FkShown, &g_FkIcon, DrawFilter, fk.dwFlags);
}

HRESULT STDMETHODCALLTYPE FilterKeys_Init(_In_ CSysTray *pSysTray)
{
    return FilterKeys_Update(pSysTray);
}

HRESULT STDMETHODCALLTYPE FilterKeys_Shutdown(_In_ CSysTray *pSysTray)
{
    return UpdateIcon(pSysTray, ID_ICON_FILTER, 0, false, &g_FkShown, &g_FkIcon, NULL, 0);
}

HRESULT STDMETHODCALLTYPE MouseKeys_Update(_In_ CSysTray *pSysTray)
{
    MOUSEKEYS mk = { sizeof(mk) };

    if (!SystemParametersInfoW(SPI_GETMOUSEKEYS, sizeof(mk), &mk, 0))
        return E_FAIL;

    return UpdateIcon(pSysTray, ID_ICON_MOUSE, IDS_KEYS_MOUSE,
                      (mk.dwFlags & (MKF_MOUSEKEYSON | MKF_INDICATOR)) == (MKF_MOUSEKEYSON | MKF_INDICATOR),
                      &g_MkShown, &g_MkIcon, DrawMouse, mk.dwFlags);
}

HRESULT STDMETHODCALLTYPE MouseKeys_Init(_In_ CSysTray *pSysTray)
{
    return MouseKeys_Update(pSysTray);
}

HRESULT STDMETHODCALLTYPE MouseKeys_Shutdown(_In_ CSysTray *pSysTray)
{
    return UpdateIcon(pSysTray, ID_ICON_MOUSE, 0, false, &g_MkShown, &g_MkIcon, NULL, 0);
}

HRESULT STDMETHODCALLTYPE MouseKeys_Message(_In_ CSysTray *pSysTray, UINT uMsg, WPARAM wParam, LPARAM lParam, LRESULT &lResult)
{
    if (uMsg == ID_ICON_MOUSE && (lParam == WM_LBUTTONDBLCLK || lParam == WM_RBUTTONDBLCLK))
    {
        pSysTray->RunAccessCpl(",,4");
        return S_OK;
    }
    return S_FALSE;
}

HRESULT STDMETHODCALLTYPE Keys_Message(_In_ CSysTray *pSysTray, UINT uMsg, WPARAM wParam, LPARAM lParam, LRESULT &lResult)
{
    if ((uMsg == ID_ICON_STICKY || uMsg == ID_ICON_FILTER) &&
        (lParam == WM_LBUTTONDBLCLK || lParam == WM_RBUTTONDBLCLK))
    {
        pSysTray->RunAccessCpl(",,1");
        return S_OK;
    }
    return S_FALSE;
}
