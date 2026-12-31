/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Draws a glass panel, round boxes, lines, icons and words, in the theme's colors
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include <math.h>
#include "canvas.h"

/* How far a pixel's middle is outside (+) or inside (-) a box with round corners */
static float BoxDistance(float x, float y, const RECT &rc, float r)
{
    float cx = (rc.left + rc.right) / 2.0f, cy = (rc.top + rc.bottom) / 2.0f;
    float dx = fabsf(x - cx) - ((rc.right - rc.left) / 2.0f - r);
    float dy = fabsf(y - cy) - ((rc.bottom - rc.top) / 2.0f - r);
    float ox = max(dx, 0.0f), oy = max(dy, 0.0f);
    return sqrtf(ox * ox + oy * oy) + min(max(dx, dy), 0.0f) - r;
}

static INT Cover(float d, INT a)
{
    return d <= -0.5f ? a : d >= 0.5f ? 0 : (INT)((0.5f - d) * a);
}

/***** pictures *****/

/* Makes a picture of the wanted size from straight-alpha pixels, every source pixel weighed in */
void CPic::Scale(const DWORD *src, INT sw, INT sh, INT size)
{
    delete[] Bits;
    cx = size;
    Bits = new DWORD[size * size];
    for (INT y = 0; y < size; y++)
    {
        for (INT x = 0; x < size; x++)
        {
            float x1 = (float)x * sw / size, x2 = (float)(x + 1) * sw / size;
            float y1 = (float)y * sh / size, y2 = (float)(y + 1) * sh / size;
            float a = 0, r = 0, g = 0, b = 0, sum = 0;
            for (INT j = (INT)y1; j < sh && j < y2; j++)
            {
                float wy = min(y2, (float)(j + 1)) - max(y1, (float)j);
                for (INT i = (INT)x1; i < sw && i < x2; i++)
                {
                    float w = wy * (min(x2, (float)(i + 1)) - max(x1, (float)i));
                    DWORD c = src[j * sw + i];
                    float ca = (c >> 24) * w;
                    sum += w;
                    a += ca;
                    r += ((c >> 16) & 255) * ca / 255;
                    g += ((c >> 8) & 255) * ca / 255;
                    b += (c & 255) * ca / 255;
                }
            }
            if (sum <= 0)
                sum = 1;
            Bits[y * size + x] = ((DWORD)(a / sum + 0.5f) << 24) | ((DWORD)(r / sum + 0.5f) << 16) |
                                 ((DWORD)(g / sum + 0.5f) << 8) | (DWORD)(b / sum + 0.5f);
        }
    }
}

static DWORD *GetPixels(HBITMAP hbm, INT &cx, INT &cy)
{
    BITMAP bm;
    if (!hbm || !GetObjectW(hbm, sizeof(bm), &bm))
        return NULL;
    cx = bm.bmWidth;
    cy = bm.bmHeight < 0 ? -bm.bmHeight : bm.bmHeight;
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
    DWORD *bits = new DWORD[cx * cy];
    ZeroMemory(bits, cx * cy * sizeof(DWORD));
    HDC hdc = GetDC(NULL);
    GetDIBits(hdc, hbm, 0, cy, bits, &bmi, DIB_RGB_COLORS);
    ReleaseDC(NULL, hdc);
    return bits;
}

void CPic::FromIcon(HICON hIcon, INT size)
{
    ICONINFO ii;
    if (!hIcon || !GetIconInfo(hIcon, &ii))
        return;
    INT w = 0, h = 0, mx = 0, my = 0;
    DWORD *color = GetPixels(ii.hbmColor, w, h);
    if (color)
    {
        BOOL alpha = FALSE;
        for (INT i = 0; i < w * h && !alpha; i++)
            alpha = (color[i] >> 24) != 0;
        if (!alpha)
        {
            DWORD *mask = GetPixels(ii.hbmMask, mx, my);
            for (INT i = 0; i < w * h; i++)
            {
                if (!mask || i >= mx * my || !(mask[i] & 0xFFFFFF))
                    color[i] |= 0xFF000000;
            }
            delete[] mask;
        }
        Scale(color, w, h, size);
        delete[] color;
    }
    if (ii.hbmColor)
        DeleteObject(ii.hbmColor);
    if (ii.hbmMask)
        DeleteObject(ii.hbmMask);
}

/***** the canvas *****/

CCanvas::CCanvas() : m_hbm(NULL), m_hbmOld(NULL), m_Bits(NULL), m_Back(NULL), hdc(NULL), cx(0), cy(0), Dpi(96),
    Words(0), Sub(0), Accent(0), Face(0), Page(0), LineColor(0), Dark(FALSE), Font(NULL), Bold(NULL), Big(NULL), Small(NULL)
{
}

CCanvas::~CCanvas()
{
    Free();
    DeleteObject(Font);
    DeleteObject(Bold);
    DeleteObject(Big);
    DeleteObject(Small);
}

void CCanvas::Free()
{
    if (hdc)
    {
        SelectObject(hdc, m_hbmOld);
        DeleteObject(m_hbm);
        DeleteDC(hdc);
        hdc = NULL;
    }
    delete[] m_Back;
    m_Back = NULL;
    m_Bits = NULL;
}

void CCanvas::ReadColors()
{
    HDC screen = GetDC(NULL);
    Dpi = GetDeviceCaps(screen, LOGPIXELSY);
    ReleaseDC(NULL, screen);
    Words = GetSysColor(COLOR_WINDOWTEXT);
    Face = GetSysColor(COLOR_BTNFACE);
    Page = GetSysColor(COLOR_WINDOW);
    Accent = GetSysColor(COLOR_HOTLIGHT);
    LineColor = GetSysColor(COLOR_BTNSHADOW);
    Sub = Mix(Words, Face, 60);
    Dark = GetRValue(Face) + GetGValue(Face) + GetBValue(Face) < 384;

    DeleteObject(Font);
    DeleteObject(Bold);
    DeleteObject(Big);
    DeleteObject(Small);
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    LOGFONTW lf = ncm.lfMenuFont;
    lf.lfWidth = 0;
    lf.lfWeight = FW_NORMAL;
    lf.lfHeight = -S(14);
    Font = CreateFontIndirectW(&lf);
    lf.lfHeight = -S(12);
    Small = CreateFontIndirectW(&lf);
    lf.lfHeight = -S(20);
    Big = CreateFontIndirectW(&lf);
    lf.lfHeight = -S(14);
    lf.lfWeight = FW_BOLD;
    Bold = CreateFontIndirectW(&lf);
}

/* Three passes of a running average look like frosted glass */
static void Blur(DWORD *bits, INT cx, INT cy, INT r)
{
    INT n = max(cx, cy);
    DWORD *line = new DWORD[n];
    for (INT pass = 0; pass < 6; pass++)
    {
        BOOL down = pass & 1;
        INT len = down ? cy : cx, count = down ? cx : cy, step = down ? cx : 1;
        for (INT i = 0; i < count; i++)
        {
            DWORD *p = down ? bits + i : bits + i * cx;
            INT R = 0, G = 0, B = 0, w = 2 * r + 1;
            for (INT k = 0; k < len; k++)
                line[k] = p[k * step];
            for (INT k = -r; k <= r; k++)
            {
                DWORD c = line[min(max(k, 0), len - 1)];
                R += (c >> 16) & 255;
                G += (c >> 8) & 255;
                B += c & 255;
            }
            for (INT k = 0; k < len; k++)
            {
                p[k * step] = 0xFF000000 | ((R / w) << 16) | ((G / w) << 8) | (B / w);
                DWORD in = line[min(k + r + 1, len - 1)], out = line[max(k - r, 0)];
                R += (INT)((in >> 16) & 255) - (INT)((out >> 16) & 255);
                G += (INT)((in >> 8) & 255) - (INT)((out >> 8) & 255);
                B += (INT)(in & 255) - (INT)(out & 255);
            }
        }
    }
    delete[] line;
}

BOOL CCanvas::Make(INT width, INT height)
{
    Free();
    cx = width;
    cy = height;
    HDC screen = GetDC(NULL);
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
    hdc = CreateCompatibleDC(screen);
    m_hbm = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, (void **)&m_Bits, NULL, 0);
    if (!hdc || !m_hbm)
    {
        if (hdc)
            DeleteDC(hdc);
        if (m_hbm)
            DeleteObject(m_hbm);
        hdc = NULL;
        m_Bits = NULL;
        m_hbm = NULL;
        ReleaseDC(NULL, screen);
        return FALSE;
    }
    m_hbmOld = (HBITMAP)SelectObject(hdc, m_hbm);
    ReleaseDC(NULL, screen);
    return TRUE;
}

BOOL CCanvas::Plain(INT width, INT height, COLORREF back)
{
    if (!Make(width, height))
        return FALSE;
    m_Back = new DWORD[cx * cy];
    for (INT i = 0; i < cx * cy; i++)
        m_Back[i] = 0xFF000000 | (GetRValue(back) << 16) | (GetGValue(back) << 8) | GetBValue(back);
    Clear();
    return TRUE;
}

/* Copies the screen behind the window and makes the empty glass panel from it */
BOOL CCanvas::Glass(INT x, INT y, INT width, INT height, INT margin)
{
    if (!Make(width, height))
        return FALSE;
    HDC screen = GetDC(NULL);
    BitBlt(hdc, 0, 0, cx, cy, screen, x, y, SRCCOPY);
    ReleaseDC(NULL, screen);
    GdiFlush();

    DWORD *sharp = new DWORD[cx * cy];
    CopyMemory(sharp, m_Bits, cx * cy * sizeof(DWORD));
    Blur(m_Bits, cx, cy, S(9));

    /* dark themes glow a little at the top, light ones get lighter */
    COLORREF top = Mix(Face, Dark ? RGB(124, 100, 214) : RGB(255, 255, 255), Dark ? 70 : 150);
    RECT rc = { margin, margin, cx - margin, cy - margin };
    Plate(rc, 0, top, Dark ? Page : Face, Dark ? 224 : 232, 0, 0);

    /* put the sharp screen back around the round corners, under a soft shadow */
    float r = (float)S(14), m = (float)margin;
    for (INT j = 0; j < cy; j++)
    {
        for (INT i = 0; i < cx; i++)
        {
            float d = BoxDistance(i + 0.5f, j + 0.5f, rc, r);
            if (d <= -1.5f)
                continue;
            DWORD panel = m_Bits[j * cx + i], c = sharp[j * cx + i];
            float f = max(0.0f, 1 - max(d, 0.0f) / m);
            INT shade = (INT)(110 * f * f), in = Cover(d, 256);
            INT rr = Mix8((c >> 16) & 255, 0, shade), gg = Mix8((c >> 8) & 255, 0, shade), bb = Mix8(c & 255, 0, shade);
            m_Bits[j * cx + i] = 0xFF000000 | (Mix8(rr, (panel >> 16) & 255, in) << 16) |
                                 (Mix8(gg, (panel >> 8) & 255, in) << 8) | Mix8(bb, panel & 255, in);
            Blend(i, j, Dark ? RGB(200, 180, 255) : LineColor, Cover(fabsf(d + 0.5f) - 0.5f, Dark ? 110 : 256));
        }
    }
    delete[] sharp;
    m_Back = new DWORD[cx * cy];
    CopyMemory(m_Back, m_Bits, cx * cy * sizeof(DWORD));
    return TRUE;
}

void CCanvas::Clear()
{
    GdiFlush();
    if (m_Bits && m_Back)
        CopyMemory(m_Bits, m_Back, cx * cy * sizeof(DWORD));
}

void CCanvas::Blend(INT x, INT y, COLORREF cr, INT a)
{
    if (a <= 0 || x < 0 || y < 0 || x >= cx || y >= cy)
        return;
    DWORD &d = m_Bits[y * cx + x];
    INT r = (d >> 16) & 255, g = (d >> 8) & 255, b = d & 255;
    d = 0xFF000000 | (Mix8(r, GetRValue(cr), a) << 16) | (Mix8(g, GetGValue(cr), a) << 8) | Mix8(b, GetBValue(cr), a);
}

void CCanvas::Plate(const RECT &rc, INT r, COLORREF top, COLORREF bottom, INT alpha, COLORREF edge, INT edgeAlpha)
{
    INT h = max(1, (INT)(rc.bottom - rc.top - 1));
    for (INT y = rc.top; y < rc.bottom; y++)
    {
        COLORREF cr = Mix(top, bottom, (y - rc.top) * 256 / h);
        for (INT x = rc.left; x < rc.right; x++)
        {
            float d = BoxDistance(x + 0.5f, y + 0.5f, rc, (float)r);
            Blend(x, y, cr, Cover(d, alpha));
            if (edgeAlpha)
                Blend(x, y, edge, Cover(fabsf(d + 0.5f) - 0.5f, edgeAlpha));
        }
    }
}

void CCanvas::Line(float x1, float y1, float x2, float y2, float w, COLORREF cr, INT alpha)
{
    float dx = x2 - x1, dy = y2 - y1, len = dx * dx + dy * dy;
    for (INT y = (INT)(min(y1, y2) - w - 1); y <= (INT)(max(y1, y2) + w + 1); y++)
    {
        for (INT x = (INT)(min(x1, x2) - w - 1); x <= (INT)(max(x1, x2) + w + 1); x++)
        {
            float px = x + 0.5f - x1, py = y + 0.5f - y1;
            float t = len > 0 ? max(0.0f, min(1.0f, (px * dx + py * dy) / len)) : 0;
            px -= t * dx;
            py -= t * dy;
            Blend(x, y, cr, Cover(sqrtf(px * px + py * py) - w / 2, alpha));
        }
    }
}

void CCanvas::Ring(float x0, float y0, float r, float w, COLORREF cr, INT alpha)
{
    for (INT y = (INT)(y0 - r - w - 1); y <= (INT)(y0 + r + w + 1); y++)
    {
        for (INT x = (INT)(x0 - r - w - 1); x <= (INT)(x0 + r + w + 1); x++)
        {
            float px = x + 0.5f - x0, py = y + 0.5f - y0;
            Blend(x, y, cr, Cover(fabsf(sqrtf(px * px + py * py) - r) - w / 2, alpha));
        }
    }
}

void CCanvas::Text(HFONT font, COLORREF cr, LPCWSTR text, RECT rc, UINT flags)
{
    HGDIOBJ old = SelectObject(hdc, font);
    SetTextColor(hdc, cr);
    SetBkMode(hdc, TRANSPARENT);
    if (!(flags & DT_WORDBREAK))
        flags |= DT_SINGLELINE | DT_VCENTER;
    DrawTextW(hdc, text, -1, &rc, DT_NOPREFIX | DT_END_ELLIPSIS | flags);
    SelectObject(hdc, old);
    GdiFlush();
}

INT CCanvas::Width(HFONT font, LPCWSTR text, INT length)
{
    HGDIOBJ old = SelectObject(hdc, font);
    SIZE size = { 0 };
    GetTextExtentPoint32W(hdc, text, length < 0 ? lstrlenW(text) : length, &size);
    SelectObject(hdc, old);
    return size.cx;
}

void CCanvas::Picture(const CPic &pic, INT x0, INT y0)
{
    if (!pic.Bits)
        return;
    for (INT y = 0; y < pic.cx; y++)
    {
        for (INT x = 0; x < pic.cx; x++)
        {
            DWORD s = pic.Bits[y * pic.cx + x];
            INT keep = 255 - (s >> 24), dx = x0 + x, dy = y0 + y;
            if (keep == 255 || dx < 0 || dy < 0 || dx >= cx || dy >= cy)
                continue;
            DWORD &d = m_Bits[dy * cx + dx];
            DWORD r = ((s >> 16) & 255) + ((d >> 16) & 255) * keep / 255;
            DWORD g = ((s >> 8) & 255) + ((d >> 8) & 255) * keep / 255;
            DWORD b = (s & 255) + (d & 255) * keep / 255;
            d = 0xFF000000 | (min(r, 255u) << 16) | (min(g, 255u) << 8) | min(b, 255u);
        }
    }
}
