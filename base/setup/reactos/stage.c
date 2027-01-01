/*
 * PROJECT:     PawOS Setup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What stands behind the Setup window when there is no desktop
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * A quiet picture over the whole screen, the steps on the left, and pictures with a line about PawOS while files
 * are copied. It has its own thread, so it goes on while Setup works, and it only needs plain drawing.
 * The drawings behind it and all sizes: media/pawos/setup/README.md
 */

#ifndef STAGE_ALONE
#include "reactos.h"
#endif

#include <objbase.h>
#include <gdiplus.h>

#include "resource.h"
#include "stage.h"

#define STAGE_CLASS     L"PawSetupStage"
#define WM_STAGE_STEP   (WM_APP + 1)
#define WM_STAGE_COPY   (WM_APP + 2)
#define WM_STAGE_PLACE  (WM_APP + 3)
#define WM_STAGE_END    (WM_APP + 4)

#define STEPS           4
#define SLIDES          4
#define TIMER_NEXT      1
#define TIMER_FADE      2
#define TIMER_PLACE     3
#define SLIDE_TIME      20000
#define FADE_TIME       40
#define FADE_STEPS      12

/* This is a picture of ours, not a window: its colors belong to it and don't follow the look */
#define COLOR_NIGHT     RGB(30, 15, 68)
#define COLOR_WHITE     RGB(255, 255, 255)
#define COLOR_SOFT      RGB(213, 202, 245)
#define COLOR_PINK      RGB(255, 159, 206)
#define COLOR_RING      RGB(141, 124, 201)
#define COLOR_LINE      RGB(93, 77, 150)
#define COLOR_DONE      RGB(31, 201, 184)
#define COLOR_NOW       RGB(95, 245, 228)
#define COLOR_TICK      RGB(7, 34, 46)

typedef struct _PICTURE
{
    HDC hdc;
    HBITMAP hbmp, hbmpOld;
    DWORD *Bits;
    INT cx, cy;
} PICTURE, *PPICTURE;

typedef struct _STAGE
{
    HWND hwnd;
    HWND hwndWizard;
    INT cx, cy;
    INT Unit;           /* 1024 = the sizes of the drawings, which are 1920 x 1080 */
    INT Step;
    INT Slide;          /* -1 = none */
    INT Fade;
    RECT rcSlide;
    POINT ptWizard;     /* where it belongs, until it got there */
    INT PlaceTries;
    PICTURE Back;       /* the picture with everything that doesn't change */
    PICTURE Whole;      /* what is on the screen */
    PICTURE Now, Before;
    HFONT hfLogo, hfStep, hfStepNow, hfNote, hfTitle;
} STAGE, *PSTAGE;

static HINSTANCE s_hInstance;
static HANDLE s_hThread;
static HWND s_hwndStage;

static INT
Px(const STAGE *pStage, INT Size)
{
    return MulDiv(Size, pStage->Unit, 1024);
}

/* PICTURES *******************************************************************/

static VOID
PictureFree(PPICTURE Picture)
{
    if (Picture->hdc)
    {
        SelectObject(Picture->hdc, Picture->hbmpOld);
        DeleteObject(Picture->hbmp);
        DeleteDC(Picture->hdc);
    }
    ZeroMemory(Picture, sizeof(*Picture));
}

static BOOL
PictureMake(PPICTURE Picture, INT cx, INT cy)
{
    BITMAPINFO bmi;

    PictureFree(Picture);
    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = cx;
    bmi.bmiHeader.biHeight = -cy;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;

    Picture->hdc = CreateCompatibleDC(NULL);
    if (!Picture->hdc)
        return FALSE;
    Picture->hbmp = CreateDIBSection(Picture->hdc, &bmi, DIB_RGB_COLORS, (PVOID*)&Picture->Bits, NULL, 0);
    if (!Picture->hbmp)
    {
        DeleteDC(Picture->hdc);
        Picture->hdc = NULL;
        return FALSE;
    }
    Picture->hbmpOld = SelectObject(Picture->hdc, Picture->hbmp);
    Picture->cx = cx;
    Picture->cy = cy;
    SetBkMode(Picture->hdc, TRANSPARENT);
    return TRUE;
}

/* A picture from the resources, drawn into rc and cut off at the edges of the target */
static BOOL
PictureLoad(PPICTURE Target, UINT Id, const RECT *rc)
{
    HRSRC hRes = FindResourceW(s_hInstance, MAKEINTRESOURCEW(Id), (PCWSTR)RT_RCDATA);
    HGLOBAL hData = hRes ? LoadResource(s_hInstance, hRes) : NULL, hCopy;
    DWORD Size = hRes ? SizeofResource(s_hInstance, hRes) : 0;
    GpImage *Image = NULL;
    GpGraphics *Graphics = NULL;
    GpImageAttributes *Attributes = NULL;
    IStream *Stream = NULL;
    BOOL bOk = FALSE;
    UINT cx, cy;

    if (!hData || !Size || !(hCopy = GlobalAlloc(GMEM_FIXED, Size)))
        return FALSE;
    CopyMemory((PVOID)hCopy, LockResource(hData), Size);
    if (FAILED(CreateStreamOnHGlobal(hCopy, TRUE, &Stream)))
    {
        GlobalFree(hCopy);
        return FALSE;
    }

    if (GdipLoadImageFromStream(Stream, &Image) == Ok &&
        GdipGetImageWidth(Image, &cx) == Ok && GdipGetImageHeight(Image, &cy) == Ok &&
        GdipCreateFromHDC(Target->hdc, &Graphics) == Ok)
    {
        GdipSetInterpolationMode(Graphics, InterpolationModeHighQualityBicubic);
        GdipSetPixelOffsetMode(Graphics, PixelOffsetModeHalf);
        /* Don't mix the edge with nothing */
        if (GdipCreateImageAttributes(&Attributes) == Ok)
            GdipSetImageAttributesWrapMode(Attributes, WrapModeTileFlipXY, 0, FALSE);
        bOk = GdipDrawImageRectRectI(Graphics, Image, rc->left, rc->top, rc->right - rc->left, rc->bottom - rc->top,
                                     0, 0, cx, cy, UnitPixel, Attributes, NULL, NULL) == Ok;
    }
    if (Attributes)
        GdipDisposeImageAttributes(Attributes);
    if (Graphics)
        GdipDeleteGraphics(Graphics);
    if (Image)
        GdipDisposeImage(Image);
    Stream->lpVtbl->Release(Stream);
    GdiFlush();
    return bOk;
}

/* Amount from 0 to 256 */
static VOID
Blend(DWORD *Pixel, COLORREF Color, INT Amount)
{
    INT r = GetBValue(*Pixel), g = GetGValue(*Pixel), b = GetRValue(*Pixel); /* a pixel has them the other way round */

    r += (GetRValue(Color) - r) * Amount / 256;
    g += (GetGValue(Color) - g) * Amount / 256;
    b += (GetBValue(Color) - b) * Amount / 256;
    *Pixel = 0xFF000000 | (r << 16) | (g << 8) | b;
}

static INT
SquareRoot(INT Value)
{
    INT Bit, Result = 0;

    for (Bit = 1 << 15; Bit; Bit >>= 1)
    {
        if ((Result + Bit) <= 46340 && (Result + Bit) * (Result + Bit) <= Value)
            Result += Bit;
    }
    return Result;
}

/* A smooth ring around x, y, or a disc if Inner is negative. All numbers in 16ths of a pixel. */
static VOID
Ring(PPICTURE Picture, INT x, INT y, INT Outer, INT Inner, COLORREF Color)
{
    INT i, j, d, a;

    for (j = max(0, (y - Outer) / 16 - 1); j <= min(Picture->cy - 1, (y + Outer) / 16 + 1); j++)
    {
        for (i = max(0, (x - Outer) / 16 - 1); i <= min(Picture->cx - 1, (x + Outer) / 16 + 1); i++)
        {
            INT dx = i * 16 + 8 - x, dy = j * 16 + 8 - y;

            d = SquareRoot(dx * dx + dy * dy);
            a = min(16, max(0, Outer - d + 8));
            if (Inner >= 0)
                a = min(a, max(0, d - Inner + 8));
            if (a > 0)
                Blend(&Picture->Bits[j * Picture->cx + i], Color, a * 16);
        }
    }
}

/* A thick line with round ends, in 16ths of a pixel */
static VOID
Stroke(PPICTURE Picture, INT x0, INT y0, INT x1, INT y1, INT Half, COLORREF Color)
{
    INT Steps = max(abs(x1 - x0), abs(y1 - y0)) / 8 + 1, i, j;
    INT l = max(0, (min(x0, x1) - Half) / 16 - 1), r = min(Picture->cx - 1, (max(x0, x1) + Half) / 16 + 1);
    INT t = max(0, (min(y0, y1) - Half) / 16 - 1), b = min(Picture->cy - 1, (max(y0, y1) + Half) / 16 + 1), k;

    for (j = t; j <= b; j++)
    {
        for (i = l; i <= r; i++)
        {
            INT Best = 0x7FFF, a;

            for (k = 0; k <= Steps; k++)
            {
                INT dx = i * 16 + 8 - (x0 + (x1 - x0) * k / Steps), dy = j * 16 + 8 - (y0 + (y1 - y0) * k / Steps);
                if (abs(dx) < 1024 && abs(dy) < 1024)
                    Best = min(Best, SquareRoot(dx * dx + dy * dy));
            }
            a = min(16, max(0, Half - Best + 8));
            if (a > 0)
                Blend(&Picture->Bits[j * Picture->cx + i], Color, a * 16);
        }
    }
}

/* DRAWING ********************************************************************/

static HFONT
MakeFont(const STAGE *pStage, INT Size, INT Weight)
{
    NONCLIENTMETRICSW ncm;
    LOGFONTW lf;

    ZeroMemory(&lf, sizeof(lf));
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
        lf = ncm.lfMessageFont;
    lf.lfHeight = -max(12, Px(pStage, Size));
    lf.lfWidth = 0;
    lf.lfWeight = Weight;
    lf.lfQuality = ANTIALIASED_QUALITY;
    return CreateFontIndirectW(&lf);
}

static INT
Write(HDC hdc, HFONT hFont, COLORREF Color, UINT Id, PCWSTR Text, INT x, INT y, INT cx, INT cy)
{
    WCHAR szText[256];
    HFONT hfOld;
    RECT rc = { x, y, x + cx, y + cy };
    INT Height;

    if (!Text)
    {
        if (!LoadStringW(s_hInstance, Id, szText, _countof(szText)))
            return 0;
        Text = szText;
    }
    hfOld = SelectObject(hdc, hFont);
    SetTextColor(hdc, Color);
    Height = DrawTextW(hdc, Text, -1, &rc, DT_NOPREFIX | DT_WORDBREAK | DT_WORD_ELLIPSIS);
    SelectObject(hdc, hfOld);
    return Height;
}

static INT
LeftEdge(const STAGE *pStage)
{
    return max(24, pStage->cx * 3 / 80);
}

static INT
StepsWidth(const STAGE *pStage)
{
    return min(Px(pStage, 330), pStage->cx * 3 / 10);
}

/* Everything but the pictures */
static VOID
DrawWhole(PSTAGE pStage)
{
    PPICTURE p = &pStage->Whole;
    INT x = LeftEdge(pStage), y = pStage->cy * 5 / 18, i, r = Px(pStage, 15), cx = StepsWidth(pStage);
    INT Row = Px(pStage, 84), Next, Thick = max(16, Px(pStage, 32));
    SIZE size = { 0, 0 };
    HFONT hfOld;

    BitBlt(p->hdc, 0, 0, p->cx, p->cy, pStage->Back.hdc, 0, 0, SRCCOPY);

    /* The name, in its two colors */
    hfOld = SelectObject(p->hdc, pStage->hfLogo);
    GetTextExtentPoint32W(p->hdc, L"Paw", 3, &size);
    SelectObject(p->hdc, hfOld);
    Write(p->hdc, pStage->hfLogo, COLOR_WHITE, 0, L"Paw", x, pStage->cy * 3 / 50, cx, Px(pStage, 80));
    Write(p->hdc, pStage->hfLogo, COLOR_PINK, 0, L"OS", x + size.cx, pStage->cy * 3 / 50, cx, Px(pStage, 80));
    GdiFlush();

    for (i = 0; i < STEPS; i++, y += Next)
    {
        INT mx = (x + r) * 16, my = (y + r) * 16, tx = x + 2 * r + Px(pStage, 20), th;
        BOOL bNow = i == pStage->Step, bDone = i < pStage->Step;

        if (bDone)
        {
            Ring(p, mx, my, r * 16, -1, COLOR_DONE);
            Stroke(p, mx - r * 7, my + r, mx - r * 2, my + r * 6, Thick * 5 / 8, COLOR_TICK);
            Stroke(p, mx - r * 2, my + r * 6, mx + r * 7, my - r * 5, Thick * 5 / 8, COLOR_TICK);
        }
        else
        {
            Ring(p, mx, my, r * 16, r * 16 - Thick, bNow ? COLOR_NOW : COLOR_RING);
            if (bNow)
                Ring(p, mx, my, r * 16 * 2 / 5, -1, COLOR_NOW);
        }

        th = Write(p->hdc, bNow ? pStage->hfStepNow : pStage->hfStep, bNow || bDone ? COLOR_WHITE : COLOR_SOFT,
                   IDS_STAGE_STEP + i, NULL, tx, y, x + cx - tx, Row);
        if (bNow)
            th += Write(p->hdc, pStage->hfNote, COLOR_SOFT, IDS_STAGE_NOTE + i, NULL, tx, y + th, x + cx - tx, 2 * Row);
        GdiFlush();

        /* A note of two lines pushes the next step down */
        Next = max(Row, th + Px(pStage, 26));
        if (i + 1 < STEPS)
            Stroke(p, mx, my + (r + Px(pStage, 5)) * 16, mx, my + (Next - r - Px(pStage, 5)) * 16, Thick / 2, bDone ? COLOR_DONE : COLOR_LINE);
    }
}

/* One of the pictures with its words. It sinks into the night at the bottom and has round corners. */
static BOOL
DrawSlide(PSTAGE pStage, PPICTURE p, INT Slide)
{
    INT cx = pStage->rcSlide.right - pStage->rcSlide.left, cy = pStage->rcSlide.bottom - pStage->rcSlide.top;
    INT x, y, r = Px(pStage, 18), Edge = max(12, cx / 24), th;
    RECT rc = { 0, 0, cx, cy };

    if (!PictureMake(p, cx, cy) || !PictureLoad(p, IDR_STAGE_SLIDE1 + Slide, &rc))
        return FALSE;

    for (y = cy * 2 / 5; y < cy; y++)
    {
        INT a = min(244, (y - cy * 2 / 5) * 256 * 5 / (cy * 9 / 5));
        for (x = 0; x < cx; x++)
            Blend(&p->Bits[y * cx + x], COLOR_NIGHT, a);
    }

    th = pStage->hfTitle ? Px(pStage, 30) * 3 / 2 : 0;
    y = cy - Edge - Px(pStage, 17) * 3 - th;
    y += Write(p->hdc, pStage->hfTitle, COLOR_WHITE, IDS_STAGE_SLIDE + 2 * Slide, NULL, Edge, y, cx - 2 * Edge, th * 2);
    Write(p->hdc, pStage->hfNote, COLOR_SOFT, IDS_STAGE_SLIDE + 2 * Slide + 1, NULL, Edge, y, cx - 2 * Edge, cy - y);
    GdiFlush();

    /* Outside of the round corners it shows what is behind it */
    for (y = 0; y < r; y++)
    {
        for (x = 0; x < r; x++)
        {
            INT dx = (r - x) * 16 - 8, dy = (r - y) * 16 - 8, a = min(16, max(0, SquareRoot(dx * dx + dy * dy) - r * 16 + 8)) * 16, k;

            if (!a)
                continue;
            for (k = 0; k < 4; k++)
            {
                INT px = k & 1 ? cx - 1 - x : x, py = k & 2 ? cy - 1 - y : y;
                DWORD Behind = pStage->Back.Bits[(pStage->rcSlide.top + py) * pStage->cx + pStage->rcSlide.left + px];
                Blend(&p->Bits[py * cx + px], RGB(GetBValue(Behind), GetGValue(Behind), GetRValue(Behind)), a);
            }
        }
    }
    return TRUE;
}

/* THE WINDOW *****************************************************************/

/* The wizard may be busy, so nobody waits for it here. Of two moves in a row one can get lost: look again. */
static VOID
MoveWizard(PSTAGE pStage)
{
    RECT rc;

    if (pStage->PlaceTries-- > 0 && GetWindowRect(pStage->hwndWizard, &rc) &&
        (rc.left != pStage->ptWizard.x || rc.top != pStage->ptWizard.y))
    {
        SetWindowPos(pStage->hwndWizard, NULL, pStage->ptWizard.x, pStage->ptWizard.y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
        SetTimer(pStage->hwnd, TIMER_PLACE, 300, NULL);
    }
    else
    {
        KillTimer(pStage->hwnd, TIMER_PLACE);
    }
}

/* Where the wizard and the pictures go: beside the steps, one above the other */
static VOID
Arrange(PSTAGE pStage)
{
    INT Left = LeftEdge(pStage) + StepsWidth(pStage), Width = pStage->cx - Left - 8, Gap = Px(pStage, 24);
    INT cx = 0, cy = 0, h = 0, w = 0, Top;
    RECT rc;

    SetRectEmpty(&pStage->rcSlide);
    if (!IsWindow(pStage->hwndWizard))
        pStage->hwndWizard = NULL;
    if (pStage->hwndWizard && GetWindowRect(pStage->hwndWizard, &rc))
    {
        cx = rc.right - rc.left;
        cy = rc.bottom - rc.top;
    }

    if (pStage->Slide >= 0)
    {
        h = min(Px(pStage, 440), pStage->cy - cy - 3 * Gap);
        w = min(h * 5 / 2, Width - Gap);
        h = w * 2 / 5;
        if (h < 150)
            h = w = 0; /* no room for pictures on this screen */
    }

    Top = max(0, (pStage->cy - cy - (h ? h + Gap : 0)) / 2);
    if (h)
        SetRect(&pStage->rcSlide, Left + (Width - w) / 2, Top, Left + (Width - w) / 2 + w, Top + h);
    if (pStage->hwndWizard)
    {
        pStage->ptWizard.x = max(0, min(Left + (Width - cx) / 2, pStage->cx - cx));
        pStage->ptWizard.y = Top + (h ? h + Gap : 0);
        pStage->PlaceTries = 5;
        MoveWizard(pStage);
    }
}

static VOID
StopSlides(PSTAGE pStage)
{
    KillTimer(pStage->hwnd, TIMER_NEXT);
    KillTimer(pStage->hwnd, TIMER_FADE);
    PictureFree(&pStage->Now);
    PictureFree(&pStage->Before);
    pStage->Slide = -1;
    SetRectEmpty(&pStage->rcSlide);
}

static VOID
ShowSlide(PSTAGE pStage, INT Slide)
{
    PictureFree(&pStage->Before);
    pStage->Before = pStage->Now;
    ZeroMemory(&pStage->Now, sizeof(pStage->Now));
    pStage->Slide = Slide;
    if (IsRectEmpty(&pStage->rcSlide))
        return;
    if (!DrawSlide(pStage, &pStage->Now, Slide))
    {
        StopSlides(pStage);
        InvalidateRect(pStage->hwnd, NULL, FALSE);
        return;
    }
    pStage->Fade = 0;
    SetTimer(pStage->hwnd, TIMER_FADE, FADE_TIME, NULL);
}

/* The screen has a size, or a new one */
static BOOL
Build(PSTAGE pStage)
{
    RECT rc = { 0, 0, 0, 0 };
    INT Slide = pStage->Slide;

    pStage->cx = GetSystemMetrics(SM_CXSCREEN);
    pStage->cy = GetSystemMetrics(SM_CYSCREEN);
    /* Smaller screens don't get letters nobody can read */
    pStage->Unit = max(820, min(MulDiv(1024, pStage->cx, 1920), MulDiv(1024, pStage->cy, 1080)));

    /* As high as the screen; what is too much goes away on the right, where nothing stands */
    rc.right = max(pStage->cx, MulDiv(pStage->cy, 16, 9));
    rc.bottom = max(pStage->cy, MulDiv(rc.right, 9, 16));
    if (!PictureMake(&pStage->Back, pStage->cx, pStage->cy) || !PictureMake(&pStage->Whole, pStage->cx, pStage->cy) ||
        !PictureLoad(&pStage->Back, IDR_STAGE_BACK, &rc))
    {
        return FALSE;
    }

    if (pStage->hfLogo) DeleteObject(pStage->hfLogo);
    if (pStage->hfStep) DeleteObject(pStage->hfStep);
    if (pStage->hfStepNow) DeleteObject(pStage->hfStepNow);
    if (pStage->hfNote) DeleteObject(pStage->hfNote);
    if (pStage->hfTitle) DeleteObject(pStage->hfTitle);
    pStage->hfLogo = MakeFont(pStage, 44, FW_BOLD);
    pStage->hfStep = MakeFont(pStage, 20, FW_NORMAL);
    pStage->hfStepNow = MakeFont(pStage, 20, FW_BOLD);
    pStage->hfNote = MakeFont(pStage, 16, FW_NORMAL);
    pStage->hfTitle = MakeFont(pStage, 30, FW_BOLD);

    DrawWhole(pStage);
    Arrange(pStage);
    if (Slide >= 0)
    {
        PictureFree(&pStage->Now);
        ShowSlide(pStage, Slide);
    }
    return TRUE;
}

static VOID
Paint(PSTAGE pStage, HDC hdc, const RECT *prc)
{
    const RECT *r = &pStage->rcSlide;
    BLENDFUNCTION Mix = { AC_SRC_OVER, 0, 0, 0 };
    RECT rcBoth;
    PICTURE Old;

    if (!pStage->Now.hdc || IsRectEmpty(r) || !IntersectRect(&rcBoth, prc, r))
    {
        BitBlt(hdc, prc->left, prc->top, prc->right - prc->left, prc->bottom - prc->top, pStage->Whole.hdc, prc->left, prc->top, SRCCOPY);
        return;
    }

    /* What is around the picture */
    SaveDC(hdc);
    ExcludeClipRect(hdc, r->left, r->top, r->right, r->bottom);
    BitBlt(hdc, prc->left, prc->top, prc->right - prc->left, prc->bottom - prc->top, pStage->Whole.hdc, prc->left, prc->top, SRCCOPY);
    RestoreDC(hdc, -1);

    if (pStage->Fade >= FADE_STEPS)
    {
        BitBlt(hdc, r->left, r->top, r->right - r->left, r->bottom - r->top, pStage->Now.hdc, 0, 0, SRCCOPY);
        return;
    }

    /* From one picture to the next, put together out of sight */
    ZeroMemory(&Old, sizeof(Old));
    if (!PictureMake(&Old, pStage->Now.cx, pStage->Now.cy))
        return;
    if (pStage->Before.hdc)
        BitBlt(Old.hdc, 0, 0, Old.cx, Old.cy, pStage->Before.hdc, 0, 0, SRCCOPY);
    else
        BitBlt(Old.hdc, 0, 0, Old.cx, Old.cy, pStage->Whole.hdc, r->left, r->top, SRCCOPY);
    Mix.SourceConstantAlpha = 255 * pStage->Fade / FADE_STEPS;
    GdiAlphaBlend(Old.hdc, 0, 0, Old.cx, Old.cy, pStage->Now.hdc, 0, 0, Old.cx, Old.cy, Mix);
    BitBlt(hdc, r->left, r->top, Old.cx, Old.cy, Old.hdc, 0, 0, SRCCOPY);
    PictureFree(&Old);
}

static LRESULT CALLBACK
StageProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PSTAGE pStage = (PSTAGE)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    if (!pStage)
        return DefWindowProcW(hwnd, uMsg, wParam, lParam);

    switch (uMsg)
    {
        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);

            Paint(pStage, hdc, &ps.rcPaint);
            EndPaint(hwnd, &ps);
            return 0;
        }

        /* It stays behind everything, and no click brings it to the front */
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATEANDEAT;
        case WM_WINDOWPOSCHANGING:
            ((LPWINDOWPOS)lParam)->hwndInsertAfter = HWND_BOTTOM;
            ((LPWINDOWPOS)lParam)->flags &= ~SWP_NOZORDER;
            return 0;
        case WM_CLOSE:
            return 0;
        case WM_SYSCOMMAND:
            return 0;
        case WM_SETCURSOR:
            SetCursor(LoadCursorW(NULL, (PCWSTR)IDC_ARROW));
            return TRUE;

        case WM_DISPLAYCHANGE:
            if (!Build(pStage))
            {
                DestroyWindow(hwnd);
                return 0;
            }
            SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, pStage->cx, pStage->cy, SWP_NOACTIVATE);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_STAGE_PLACE:
            pStage->hwndWizard = (HWND)wParam;
            Arrange(pStage);
            return 0;

        case WM_STAGE_STEP:
        {
            BOOL bSlides = pStage->Slide >= 0;

            if (pStage->Step == (INT)wParam)
                return 0;
            pStage->Step = (INT)wParam;
            StopSlides(pStage);
            DrawWhole(pStage);
            if (bSlides)
                Arrange(pStage);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_STAGE_COPY:
            if ((INT)wParam >= 100)
            {
                if (pStage->Slide >= 0)
                {
                    StopSlides(pStage);
                    Arrange(pStage);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            else if (pStage->Slide < 0)
            {
                if (pStage->Step != STAGE_COPY)
                    SendMessageW(hwnd, WM_STAGE_STEP, STAGE_COPY, 0);
                pStage->Slide = 0;
                Arrange(pStage);
                ShowSlide(pStage, 0);
                if (pStage->Slide >= 0)
                    SetTimer(hwnd, TIMER_NEXT, SLIDE_TIME, NULL);
            }
            return 0;

        case WM_TIMER:
            if (wParam == TIMER_NEXT)
            {
                ShowSlide(pStage, (pStage->Slide + 1) % SLIDES);
            }
            else if (wParam == TIMER_FADE)
            {
                if (++pStage->Fade >= FADE_STEPS)
                {
                    KillTimer(hwnd, TIMER_FADE);
                    PictureFree(&pStage->Before);
                }
                InvalidateRect(hwnd, &pStage->rcSlide, FALSE);
            }
            else if (wParam == TIMER_PLACE)
            {
                MoveWizard(pStage);
            }
            return 0;

        case WM_STAGE_END:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            StopSlides(pStage);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static DWORD WINAPI
StageThread(PVOID Param)
{
    HANDLE hReady = Param;
    struct GdiplusStartupInput Input = { 1, NULL, FALSE, FALSE };
    ULONG_PTR Token = 0;
    WNDCLASSW wc;
    STAGE Stage;
    MSG msg;

    ZeroMemory(&Stage, sizeof(Stage));
    Stage.Slide = -1;
    if (GdiplusStartup(&Token, &Input, NULL) != Ok)
        Token = 0;

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = StageProc;
    wc.hInstance = s_hInstance;
    wc.lpszClassName = STAGE_CLASS;
    RegisterClassW(&wc);

    if (Token && Build(&Stage))
    {
        Stage.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, STAGE_CLASS, L"", WS_POPUP,
                                     0, 0, Stage.cx, Stage.cy, NULL, NULL, s_hInstance, NULL);
    }
    if (Stage.hwnd)
    {
        SetWindowLongPtrW(Stage.hwnd, GWLP_USERDATA, (LONG_PTR)&Stage);
        SetWindowPos(Stage.hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        UpdateWindow(Stage.hwnd);
    }
    s_hwndStage = Stage.hwnd;
    SetEvent(hReady); /* from here on it belongs to StageCreate() again */

    while (Stage.hwnd && GetMessageW(&msg, NULL, 0, 0) > 0)
        DispatchMessageW(&msg);

    s_hwndStage = NULL;
    PictureFree(&Stage.Back);
    PictureFree(&Stage.Whole);
    if (Stage.hfLogo) DeleteObject(Stage.hfLogo);
    if (Stage.hfStep) DeleteObject(Stage.hfStep);
    if (Stage.hfStepNow) DeleteObject(Stage.hfStepNow);
    if (Stage.hfNote) DeleteObject(Stage.hfNote);
    if (Stage.hfTitle) DeleteObject(Stage.hfTitle);
    if (Token)
        GdiplusShutdown(Token);
    UnregisterClassW(STAGE_CLASS, s_hInstance);
    return 0;
}

/* FOR THE WIZARD *************************************************************/

BOOL
StageCreate(HINSTANCE hInstance)
{
    HANDLE hReady;

    if (s_hThread)
        return s_hwndStage != NULL;

    /* Both are loaded when they are first used. A disc without them gets Setup without the pictures. */
    if (!LoadLibraryW(L"gdiplus.dll") || !LoadLibraryW(L"ole32.dll"))
        return FALSE;

    s_hInstance = hInstance;
    hReady = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!hReady)
        return FALSE;
    s_hThread = CreateThread(NULL, 0, StageThread, hReady, 0, NULL);
    if (s_hThread)
        WaitForSingleObject(hReady, INFINITE);
    CloseHandle(hReady);

    if (s_hThread && !s_hwndStage)
        StageDestroy();
    return s_hThread != NULL;
}

void
StageDestroy(void)
{
    if (!s_hThread)
        return;
    if (s_hwndStage)
        PostMessageW(s_hwndStage, WM_STAGE_END, 0, 0);
    WaitForSingleObject(s_hThread, 5000);
    CloseHandle(s_hThread);
    s_hThread = NULL;
}

void
StagePlaceWindow(HWND hwndWizard)
{
    if (s_hwndStage)
        PostMessageW(s_hwndStage, WM_STAGE_PLACE, (WPARAM)hwndWizard, 0);
}

void
StageSetStep(INT Step)
{
    if (s_hwndStage)
        PostMessageW(s_hwndStage, WM_STAGE_STEP, Step, 0);
}

void
StageSetProgress(INT Percent)
{
    if (s_hwndStage)
        PostMessageW(s_hwndStage, WM_STAGE_COPY, max(0, Percent), 0);
}
