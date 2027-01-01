/*
 * PROJECT:     ReactOS uxtheme.dll
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     See-through title bars and taskbar, without a graphics driver
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * A look asks for it with "Composited = true" on a part (Sea Glass does it for the title bar, the edges of a
 * window and the taskbar) and brings half see-through pictures for these parts.
 *
 * Nothing here needs a compositor. The desktop's wallpaper is blurred once, and what a title bar shows is
 * the piece of that blurred picture which lies behind it: one plain copy and one blend per title bar. Other
 * windows behind the title bar don't show through, only the wallpaper does.
 *
 * All programs share one blurred picture. Its name says how the wallpaper looks, so a new wallpaper
 * leads to a new picture, and Windows throws the old one away when the last program lets go of it.
 */

#include "uxthemep.h"

#define SHRINK  4   /* The blur works on a picture this many times smaller */
#define RADIUS  5   /* of three running averages, in pixels of the small picture */
#define SAMPLES 24  /* Lines of the wallpaper that go into the name */
#define READY   0x57415047

static struct
{
    HDC hdc;
    HBITMAP hbmp, hbmpOld;
    HANDLE hSection;
    INT cx, cy;
    BOOL bTried;
} g_Glass;

static CRITICAL_SECTION g_csGlass;

void UXTHEME_GlassInit(void)
{
    InitializeCriticalSection(&g_csGlass);
}

static void GlassFree(void)
{
    if (g_Glass.hdc)
    {
        SelectObject(g_Glass.hdc, g_Glass.hbmpOld);
        DeleteDC(g_Glass.hdc);
    }
    if (g_Glass.hbmp)
        DeleteObject(g_Glass.hbmp);
    if (g_Glass.hSection)
        CloseHandle(g_Glass.hSection);
    ZeroMemory(&g_Glass, sizeof(g_Glass));
}

/* The wallpaper or the look changed: get the picture anew with the next title bar */
void UXTHEME_GlassReset(void)
{
    EnterCriticalSection(&g_csGlass);
    GlassFree();
    LeaveCriticalSection(&g_csGlass);
}

static HBITMAP GlassBitmap(HDC hdc, INT cx, INT cy, HANDLE hSection, DWORD **ppBits)
{
    BITMAPINFO bmi;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = cx;
    bmi.bmiHeader.biHeight = -cy;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    *ppBits = NULL;
    return CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (void **)ppBits, hSection, 0);
}

/* A number that is different for every wallpaper: some of its lines, as they are on the screen */
static BOOL GlassName(HDC hdc, INT cx, INT cy, PWSTR pszName)
{
    ULONGLONG hash = 0xcbf29ce484222325ULL;
    HBITMAP hbmp, hbmpOld;
    DWORD *bits;
    INT i, x;

    hbmp = GlassBitmap(hdc, cx, 1, NULL, &bits);
    if (!hbmp)
        return FALSE;

    hbmpOld = SelectObject(hdc, hbmp);
    for (i = 0; i < SAMPLES; i++)
    {
        SetViewportOrgEx(hdc, 0, -(cy * (2 * i + 1) / (2 * SAMPLES)), NULL);
        PaintDesktop(hdc);
        GdiFlush();
        for (x = 0; x < cx; x++)
            hash = (hash ^ (bits[x] & 0xffffff)) * 0x100000001b3ULL;
    }
    SetViewportOrgEx(hdc, 0, 0, NULL);
    SelectObject(hdc, hbmpOld);
    DeleteObject(hbmp);

    wsprintfW(pszName, L"Local\\PawGlass-%dx%d-%08x%08x", cx, cy, (UINT)(hash >> 32), (UINT)hash);
    return TRUE;
}

/* One running average along a line of n pixels that are step apart */
static void Average(const BYTE *src, BYTE *dst, INT n, INT step, INT r)
{
    INT c, i, sum, full = 2 * r + 1;

    for (c = 0; c < 3; c++)
    {
        sum = src[c] * (r + 1);
        for (i = 1; i <= r; i++)
            sum += src[min(i, n - 1) * step + c];
        for (i = 0; i < n; i++)
        {
            dst[i * step + c] = (BYTE)(sum / full);
            sum += src[min(i + r + 1, n - 1) * step + c] - src[max(i - r, 0) * step + c];
        }
    }
}

/* Shrinks the wallpaper, blurs it and makes it big again */
static BOOL GlassBlur(const DWORD *from, DWORD *to, INT cx, INT cy)
{
    INT w = (cx + SHRINK - 1) / SHRINK, h = (cy + SHRINK - 1) / SHRINK, x, y, c, i;
    BYTE *a = HeapAlloc(GetProcessHeap(), 0, w * h * 4), *b = HeapAlloc(GetProcessHeap(), 0, w * h * 4);

    if (!a || !b)
    {
        HeapFree(GetProcessHeap(), 0, a);
        HeapFree(GetProcessHeap(), 0, b);
        return FALSE;
    }

    for (y = 0; y < h; y++)
    {
        for (x = 0; x < w; x++)
        {
            INT sum[3] = {0}, n = 0, sx, sy;
            for (sy = y * SHRINK; sy < min(cy, (y + 1) * SHRINK); sy++)
            {
                const BYTE *p = (const BYTE *)(from + sy * cx + x * SHRINK);
                for (sx = x * SHRINK; sx < min(cx, (x + 1) * SHRINK); sx++, p += 4, n++)
                    for (c = 0; c < 3; c++)
                        sum[c] += p[c];
            }
            for (c = 0; c < 3; c++)
                a[(y * w + x) * 4 + c] = (BYTE)(sum[c] / n);
        }
    }

    for (i = 0; i < 3; i++)
    {
        for (y = 0; y < h; y++)
            Average(a + y * w * 4, b + y * w * 4, w, 4, RADIUS);
        for (x = 0; x < w; x++)
            Average(b + x * 4, a + x * 4, h, w * 4, RADIUS);
    }

    for (y = 0; y < cy; y++)
    {
        /* Between the middles of the small pixels, in 256ths */
        INT v = max(0, ((2 * y + 1) * 256) / (2 * SHRINK) - 128), y0 = min(v >> 8, h - 1), y1 = min(y0 + 1, h - 1), fy = v & 255;
        const BYTE *p0 = a + y0 * w * 4, *p1 = a + y1 * w * 4;
        BYTE *d = (BYTE *)(to + y * cx);

        for (x = 0; x < cx; x++, d += 4)
        {
            INT u = max(0, ((2 * x + 1) * 256) / (2 * SHRINK) - 128), x0 = min(u >> 8, w - 1), x1 = min(x0 + 1, w - 1), fx = u & 255;

            for (c = 0; c < 3; c++)
            {
                INT top = p0[x0 * 4 + c] * (256 - fx) + p0[x1 * 4 + c] * fx;
                INT low = p1[x0 * 4 + c] * (256 - fx) + p1[x1 * 4 + c] * fx;
                d[c] = (BYTE)((top * (256 - fy) + low * fy) >> 16);
            }
            d[3] = 255;
        }
    }

    HeapFree(GetProcessHeap(), 0, a);
    HeapFree(GetProcessHeap(), 0, b);
    return TRUE;
}

static BOOL GlassMake(HDC hdc, DWORD *bits, INT cx, INT cy)
{
    DWORD *wall;
    HBITMAP hbmp = GlassBitmap(hdc, cx, cy, NULL, &wall), hbmpOld;
    BOOL ret;

    if (!hbmp)
        return FALSE;
    hbmpOld = SelectObject(hdc, hbmp);
    ret = PaintDesktop(hdc);
    GdiFlush();
    if (ret)
        ret = GlassBlur(wall, bits, cx, cy);
    SelectObject(hdc, hbmpOld);
    DeleteObject(hbmp);
    return ret;
}

/* Called with the lock held */
static BOOL GlassLoad(void)
{
    INT cx = GetSystemMetrics(SM_CXSCREEN), cy = GetSystemMetrics(SM_CYSCREEN), i;
    WCHAR szName[80];
    DWORD *bits, cb = cx * cy * 4;
    volatile DWORD *mark;
    BOOL bMine = TRUE, bOk = FALSE;

    if (g_Glass.bTried && g_Glass.cx == cx && g_Glass.cy == cy)
        return g_Glass.hbmp != NULL;

    GlassFree();
    g_Glass.bTried = TRUE;
    g_Glass.cx = cx;
    g_Glass.cy = cy;
    g_Glass.hdc = CreateCompatibleDC(NULL);
    if (!g_Glass.hdc)
        return FALSE;

    if (GlassName(g_Glass.hdc, cx, cy, szName))
    {
        g_Glass.hSection = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, cb + sizeof(DWORD), szName);
        bMine = GetLastError() != ERROR_ALREADY_EXISTS;
    }

    g_Glass.hbmp = GlassBitmap(g_Glass.hdc, cx, cy, g_Glass.hSection, &bits);
    if (!g_Glass.hbmp && g_Glass.hSection)
    {
        CloseHandle(g_Glass.hSection);
        g_Glass.hSection = NULL;
        bMine = TRUE;
        g_Glass.hbmp = GlassBitmap(g_Glass.hdc, cx, cy, NULL, &bits);
    }

    if (g_Glass.hbmp)
    {
        /* The last number in the shared memory says that the picture is done */
        mark = g_Glass.hSection ? (DWORD *)MapViewOfFile(g_Glass.hSection, FILE_MAP_WRITE, 0, 0, 0) : NULL;
        for (i = 0; mark && !bMine && !bOk && i < 100; i++)
        {
            bOk = mark[cx * cy] == READY;
            if (!bOk)
                Sleep(10);
        }
        if (!bOk)
        {
            /* Ours to make, or whoever wanted to make it is gone. Both would write the same picture. */
            bOk = GlassMake(g_Glass.hdc, bits, cx, cy);
            if (bOk && mark)
                mark[cx * cy] = READY;
        }
        if (mark)
            UnmapViewOfFile((void *)mark);
    }

    if (bOk)
    {
        g_Glass.hbmpOld = SelectObject(g_Glass.hdc, g_Glass.hbmp);
    }
    else
    {
        ERR("No picture of the desktop for the glass\n");
        GlassFree();
        g_Glass.bTried = TRUE;
        g_Glass.cx = cx;
        g_Glass.cy = cy;
    }
    return bOk;
}

/* Does the look want glass behind this part? */
BOOL UXTHEME_IsGlass(HTHEME hTheme, int iPartId, int iStateId)
{
    BOOL bGlass = FALSE;

    return hTheme && SUCCEEDED(GetThemeBool(hTheme, iPartId, iStateId, TMT_COMPOSITED, &bGlass)) && bGlass;
}

/* Title bars and window edges are drawn out of sight, only nonclient.c knows where they belong */
BOOL UXTHEME_IsWindowClass(HTHEME hTheme)
{
    PTHEME_CLASS pClass = ValidateHandle(hTheme);

    return pClass && lstrcmpiW(pClass->szClassName, L"Window") == 0;
}

/* What lies behind a part: the blurred desktop, or one plain color where there is none.
 * pt is the place of the upper left corner on the screen; without it, the color is all there is. */
void UXTHEME_DrawGlass(HTHEME hTheme, HDC hdc, int iPartId, int iStateId, const RECT *prc, const POINT *pt)
{
    INT cx = prc->right - prc->left, cy = prc->bottom - prc->top;
    COLORREF color = RGB(255, 255, 255);
    HBRUSH hbr;

    EnterCriticalSection(&g_csGlass);
    if (!pt || !GlassLoad() || pt->x < 0 || pt->y < 0 || pt->x + cx > g_Glass.cx || pt->y + cy > g_Glass.cy)
    {
        GetThemeColor(hTheme, iPartId, iStateId, TMT_FILLCOLORHINT, &color);
        hbr = CreateSolidBrush(color);
        FillRect(hdc, prc, hbr);
        DeleteObject(hbr);
    }
    if (pt && g_Glass.hbmp)
    {
        INT x = max(pt->x, 0), y = max(pt->y, 0), r = min(pt->x + cx, g_Glass.cx), b = min(pt->y + cy, g_Glass.cy);

        if (r > x && b > y)
            BitBlt(hdc, prc->left + x - pt->x, prc->top + y - pt->y, r - x, b - y, g_Glass.hdc, x, y, SRCCOPY);
    }
    LeaveCriticalSection(&g_csGlass);
}

/* The same for a part that is drawn right into a window */
void UXTHEME_DrawGlassInWindow(HTHEME hTheme, HDC hdc, int iPartId, int iStateId, const RECT *prc)
{
    POINT org, pt = { prc->left, prc->top };

    if (WindowFromDC(hdc) == NULL || !GetDCOrgEx(hdc, &org))
    {
        UXTHEME_DrawGlass(hTheme, hdc, iPartId, iStateId, prc, NULL);
        return;
    }
    LPtoDP(hdc, &pt, 1);
    pt.x += org.x;
    pt.y += org.y;
    UXTHEME_DrawGlass(hTheme, hdc, iPartId, iStateId, prc, &pt);
}

/* A soft light behind the title, so that it can be read on every wallpaper */
void UXTHEME_DrawGlow(HDC hdc, const RECT *prc, COLORREF color, INT strength)
{
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    INT cx = prc->right - prc->left, cy = prc->bottom - prc->top, x, y;
    INT soft = min(cx / 2, cy);
    HBITMAP hbmp, hbmpOld;
    DWORD *bits;
    HDC hdcMem;

    if (cx <= 0 || cy <= 2 || !(hdcMem = CreateCompatibleDC(hdc)))
        return;

    hbmp = GlassBitmap(hdcMem, cx, cy, NULL, &bits);
    if (hbmp)
    {
        for (y = 0; y < cy; y++)
        {
            /* Strongest in the middle, nothing at the edge */
            INT v = 256 - max(2 * y + 1 - cy, cy - 2 * y - 1) * 256 / cy;
            v = v * (512 - v) / 256;
            for (x = 0; x < cx; x++)
            {
                INT u = min(256, min(x + 1, cx - x) * 256 / max(soft, 1));
                INT a = strength * (u * (512 - u) / 256) / 256 * v / 256;
                bits[y * cx + x] = (a << 24) | ((GetRValue(color) * a / 255) << 16) |
                                   ((GetGValue(color) * a / 255) << 8) | (GetBValue(color) * a / 255);
            }
        }
        GdiFlush();
        hbmpOld = SelectObject(hdcMem, hbmp);
        GdiAlphaBlend(hdc, prc->left, prc->top, cx, cy, hdcMem, 0, 0, cx, cy, blend);
        SelectObject(hdcMem, hbmpOld);
        DeleteObject(hbmp);
    }
    DeleteDC(hdcMem);
}
