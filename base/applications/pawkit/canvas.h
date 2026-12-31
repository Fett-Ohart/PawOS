/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Draws a glass panel, round boxes, lines, icons and words, in the theme's colors
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The same way of drawing as the Start menu (base/shell/explorer/pawstart.cpp).
 */

#pragma once

static inline BYTE Mix8(INT a, INT b, INT f) { return (BYTE)(a + (b - a) * f / 256); }

/* f from 0 (a) to 256 (b) */
static inline COLORREF Mix(COLORREF a, COLORREF b, INT f)
{
    return RGB(Mix8(GetRValue(a), GetRValue(b), f), Mix8(GetGValue(a), GetGValue(b), f), Mix8(GetBValue(a), GetBValue(b), f));
}

/* A picture with see-through parts, colors already multiplied by them */
struct CPic
{
    INT cx;
    DWORD *Bits;
    CPic() : cx(0), Bits(NULL) {}
    ~CPic() { delete[] Bits; }
    void FromIcon(HICON hIcon, INT size);
    void Scale(const DWORD *src, INT sw, INT sh, INT size);
private:
    CPic(const CPic &);
    CPic &operator=(const CPic &);
};

class CCanvas
{
    HBITMAP m_hbm, m_hbmOld;
    DWORD *m_Bits, *m_Back;
    BOOL Make(INT width, INT height);

public:
    HDC hdc;
    INT cx, cy, Dpi;
    COLORREF Words, Sub, Accent, Face, Page, LineColor;
    BOOL Dark;
    HFONT Font, Bold, Big, Small;

    CCanvas();
    ~CCanvas();

    INT S(INT x) const { return MulDiv(x, Dpi, 96); }
    void ReadColors();                          /* and the fonts */
    BOOL Glass(INT x, INT y, INT width, INT height, INT margin);
    BOOL Plain(INT width, INT height, COLORREF back);   /* one color, for a strip inside a window */
    void Free();
    void Clear();                               /* back to the empty panel */
    void Show(HDC to) { GdiFlush(); BitBlt(to, 0, 0, cx, cy, hdc, 0, 0, SRCCOPY); }

    void Blend(INT x, INT y, COLORREF cr, INT a);
    void Plate(const RECT &rc, INT r, COLORREF top, COLORREF bottom, INT alpha, COLORREF edge, INT edgeAlpha);
    void Line(float x1, float y1, float x2, float y2, float w, COLORREF cr, INT alpha = 256);
    void Ring(float x, float y, float r, float w, COLORREF cr, INT alpha = 256);
    void Text(HFONT font, COLORREF cr, LPCWSTR text, RECT rc, UINT flags = 0);
    INT Width(HFONT font, LPCWSTR text, INT length = -1);
    void Picture(const CPic &pic, INT x, INT y);
    COLORREF Field() const { return Dark ? Mix(Page, 0, 90) : RGB(255, 255, 255); }
};
