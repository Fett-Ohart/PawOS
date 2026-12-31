/*
 * PROJECT:     Paw Guard window
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Draws the Moon Glass look: glass, soft boxes, buttons and pictures
 *
 * Everything is mixed by hand into a 32 bit picture, because round edges need
 * half-covered pixels and GDI can't draw those.
 */

#include "guard.h"
#include <math.h>

BOOL
CanvasCreate(PCANVAS Canvas, HDC hdcLike, int cx, int cy)
{
    BITMAPINFO Info;

    ZeroMemory(Canvas, sizeof(*Canvas));
    ZeroMemory(&Info, sizeof(Info));
    Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
    Info.bmiHeader.biWidth = cx;
    Info.bmiHeader.biHeight = -cy;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 32;
    Info.bmiHeader.biCompression = BI_RGB;

    Canvas->hBitmap = CreateDIBSection(hdcLike, &Info, DIB_RGB_COLORS, (PVOID*)&Canvas->Bits, NULL, 0);
    if (!Canvas->hBitmap)
        return FALSE;
    Canvas->hdc = CreateCompatibleDC(hdcLike);
    if (!Canvas->hdc)
    {
        DeleteObject(Canvas->hBitmap);
        Canvas->hBitmap = NULL;
        return FALSE;
    }
    Canvas->hOldBitmap = SelectObject(Canvas->hdc, Canvas->hBitmap);
    Canvas->cx = cx;
    Canvas->cy = cy;
    SetBkMode(Canvas->hdc, TRANSPARENT);
    return TRUE;
}

VOID
CanvasDelete(PCANVAS Canvas)
{
    if (Canvas->hdc)
    {
        SelectObject(Canvas->hdc, Canvas->hOldBitmap);
        DeleteDC(Canvas->hdc);
    }
    if (Canvas->hBitmap)
        DeleteObject(Canvas->hBitmap);
    ZeroMemory(Canvas, sizeof(*Canvas));
}

/* Amount 0..256 of the way from a to b */
static
DWORD
Mix(DWORD a, DWORD b, int Amount)
{
    DWORD rb = ((a & 0xFF00FF) * (256 - Amount) + (b & 0xFF00FF) * Amount) >> 8;
    DWORD g = ((a & 0x00FF00) * (256 - Amount) + (b & 0x00FF00) * Amount) >> 8;
    return (rb & 0xFF00FF) | (g & 0x00FF00);
}

/* THE GLASS ******************************************************************/

static
DWORD
GlassColor(PCANVAS Canvas, int x, int y)
{
    /* Light from the top left, and a pink glow low in the middle like the hills outside */
    float t = (x * 0.34f + y * 0.94f) / (Canvas->cx * 0.34f + Canvas->cy * 0.94f);
    float dx = (x - Canvas->cx * 0.55f) / (Canvas->cx * 0.62f);
    float dy = (y - Canvas->cy * 0.72f) / (Canvas->cy * 0.34f);
    float Glow = 1.0f - dx * dx - dy * dy;
    DWORD Color;

    Color = t < 0.45f ? Mix(0x433292, 0x231252, (int)(t / 0.45f * 256))
                      : Mix(0x231252, 0x150A36, (int)((t - 0.45f) / 0.55f * 256));
    if (Glow > 0)
        Color = Mix(Color, 0x7A2468, (int)(Glow * 88));
    return Color;
}

VOID
DrawGlass(PCANVAS Canvas, int Strength)
{
    int x, y;

    GdiFlush();
    for (y = 0; y < Canvas->cy; y++)
    {
        PDWORD Row = Canvas->Bits + y * Canvas->cx;
        for (x = 0; x < Canvas->cx; x++)
            Row[x] = Mix(Row[x], GlassColor(Canvas, x, y), Strength + (Strength >> 7));
    }
}

VOID
DrawFadeLine(PCANVAS Canvas, int x, int y, int cx, DWORD Color)
{
    PDWORD Row = Canvas->Bits + y * Canvas->cx;
    int i;

    if (y < 0 || y >= Canvas->cy || x < 0)
        return;
    GdiFlush();
    for (i = 0; i < cx && x + i < Canvas->cx; i++)
        Row[x + i] = Mix(Row[x + i], Color, 170 * (cx - i) / cx);
}

/* Averages the neighbours, first along the rows and then along the columns */
static
VOID
BlurLine(PDWORD Line, PDWORD Copy, int Count, int Step, int Radius)
{
    int i, r = 0, g = 0, b = 0, Size = Radius * 2 + 1;

    for (i = 0; i < Count; i++)
        Copy[i] = Line[i * Step];
#define PIXEL(n) Copy[(n) < 0 ? 0 : (n) >= Count ? Count - 1 : (n)]
    for (i = -Radius; i <= Radius; i++)
    {
        r += (PIXEL(i) >> 16) & 0xFF; g += (PIXEL(i) >> 8) & 0xFF; b += PIXEL(i) & 0xFF;
    }
    for (i = 0; i < Count; i++)
    {
        DWORD New = PIXEL(i + Radius + 1), Old = PIXEL(i - Radius);
        Line[i * Step] = ((r / Size) << 16) | ((g / Size) << 8) | (b / Size);
        r += (int)((New >> 16) & 0xFF) - (int)((Old >> 16) & 0xFF);
        g += (int)((New >> 8) & 0xFF) - (int)((Old >> 8) & 0xFF);
        b += (int)(New & 0xFF) - (int)(Old & 0xFF);
    }
#undef PIXEL
}

VOID
BlurCanvas(PCANVAS Canvas, int Radius)
{
    PDWORD Copy = HeapAlloc(GetProcessHeap(), 0, max(Canvas->cx, Canvas->cy) * sizeof(DWORD));
    int i, Pass;

    if (!Copy)
        return;
    GdiFlush();
    for (Pass = 0; Pass < 2; Pass++)
    {
        for (i = 0; i < Canvas->cy; i++)
            BlurLine(Canvas->Bits + i * Canvas->cx, Copy, Canvas->cx, 1, Radius);
        for (i = 0; i < Canvas->cx; i++)
            BlurLine(Canvas->Bits + i, Copy, Canvas->cy, Canvas->cx, Radius);
    }
    HeapFree(GetProcessHeap(), 0, Copy);
}

/* BOXES **********************************************************************/

/* How far a pixel is inside (below 0) or outside the edge of a rounded box */
static
float
EdgeDistance(const RECT *rc, int Radius, int x, int y)
{
    float hx = (rc->right - rc->left) * 0.5f, hy = (rc->bottom - rc->top) * 0.5f;
    float dx = fabsf(x + 0.5f - rc->left - hx) - (hx - Radius);
    float dy = fabsf(y + 0.5f - rc->top - hy) - (hy - Radius);
    float ox = dx > 0 ? dx : 0, oy = dy > 0 ? dy : 0;
    float Inside = dx > dy ? dx : dy;

    if (ox > 0 && oy > 0)
        return sqrtf(ox * ox + oy * oy) - Radius;
    return Inside - Radius;
}

static
VOID
Paint(PCANVAS Canvas, const RECT *rc, int Radius, DWORD Top, DWORD Bottom, int Alpha, BOOL bFrame)
{
    int x, y, Left = max(rc->left, 0), Right = min(rc->right, Canvas->cx);
    int Height = max(rc->bottom - rc->top, 1);

    Radius = min(Radius, min(rc->right - rc->left, rc->bottom - rc->top) / 2);
    GdiFlush();
    for (y = max(rc->top, 0); y < min(rc->bottom, Canvas->cy); y++)
    {
        PDWORD Row = Canvas->Bits + y * Canvas->cx;
        DWORD Color = Mix(Top, Bottom, (y - rc->top) * 256 / Height);

        for (x = Left; x < Right; x++)
        {
            float d = EdgeDistance(rc, Radius, x, y);
            float Cover = bFrame ? 1.0f - fabsf(d + 0.6f) : 0.5f - d;

            if (Cover <= 0)
                continue;
            if (Cover > 1)
                Cover = 1;
            Row[x] = Mix(Row[x], Color, (int)(Cover * Alpha * 256 / 255));
        }
    }
}

VOID
DrawBox(PCANVAS Canvas, const RECT *rc, int Radius, DWORD Top, DWORD Bottom, int Alpha)
{
    Paint(Canvas, rc, Radius, Top, Bottom, Alpha, FALSE);
}

VOID
DrawFrame(PCANVAS Canvas, const RECT *rc, int Radius, DWORD Color, int Alpha)
{
    Paint(Canvas, rc, Radius, Color, Color, Alpha, TRUE);
}

/* PICTURES *******************************************************************/

/* Frame number Frame of Frames, which stand side by side */
static
VOID
DrawPart(PCANVAS Canvas, int x, int y, UINT idPicture, int cxFit, int Frame, int Frames)
{
    HRSRC hResource = FindResourceW(hApplet, MAKEINTRESOURCEW(idPicture), (LPCWSTR)RT_RCDATA);
    const BYTE *Data = hResource ? LockResource(LoadResource(hApplet, hResource)) : NULL;
    int cx, cy, cxAll, i, j;

    if (!Data || SizeofResource(hApplet, hResource) < 4)
        return;
    cxAll = Data[0] | (Data[1] << 8);
    cy = Data[2] | (Data[3] << 8);
    if (SizeofResource(hApplet, hResource) < 4 + (DWORD)cxAll * cy * 4)
        return;
    cx = cxAll / Frames;
    Data += 4 + Frame * cx * 4;

    /* In the middle of a square of cxFit */
    x += (cxFit - cx) / 2;
    y += (cxFit - cy) / 2;
    GdiFlush();
    for (j = 0; j < cy; j++, Data += (cxAll - cx) * 4)
    {
        for (i = 0; i < cx; i++, Data += 4)
        {
            PDWORD Pixel;
            DWORD Old, Rest = 255 - Data[3];

            if (!Data[3] || x + i < 0 || y + j < 0 || x + i >= Canvas->cx || y + j >= Canvas->cy)
                continue;
            Pixel = Canvas->Bits + (y + j) * Canvas->cx + x + i;
            Old = *Pixel;
            *Pixel = ((Data[2] + ((Old >> 16) & 0xFF) * Rest / 255) << 16) |
                     ((Data[1] + ((Old >> 8) & 0xFF) * Rest / 255) << 8) |
                     (Data[0] + (Old & 0xFF) * Rest / 255);
        }
    }
}

VOID
DrawPicture(PCANVAS Canvas, int x, int y, UINT idPicture, int cxFit)
{
    DrawPart(Canvas, x, y, idPicture, cxFit, 0, 1);
}

VOID
DrawMovie(PCANVAS Canvas, int x, int y, UINT idPicture, int cxFit, int Frame)
{
    DrawPart(Canvas, x, y, idPicture, cxFit, max(0, min(Frame, MOVIE_FRAMES - 1)), MOVIE_FRAMES);
}

int
MovieFrame(DWORD dwStart)
{
    DWORD Frame = (GetTickCount() - dwStart) / MOVIE_FRAME_MS;
    BOOL bOn = TRUE;

    if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &bOn, 0))
        bOn = TRUE;
    return bOn && Frame < MOVIE_FRAMES ? (int)Frame : MOVIE_FRAMES - 1;
}

/* WORDS **********************************************************************/

static
int
CALLBACK
FoundFont(const LOGFONTW *lf, const TEXTMETRICW *tm, DWORD dwType, LPARAM lParam)
{
    *(PBOOL)lParam = TRUE;
    return 0;
}

static
HFONT
GetFont(FONT Font)
{
    static const struct { int Height, Weight; } Sizes[FontCount] =
    {
        { -13, FW_NORMAL }, { -13, FW_BOLD }, { -16, FW_BOLD }, { -28, FW_BOLD }
    };
    static HFONT Fonts[FontCount];
    static WCHAR szFace[LF_FACESIZE];

    if (!szFace[0])
    {
        NONCLIENTMETRICSW Metrics;
        LOGFONTW lf;
        BOOL bFound = FALSE;
        HDC hdc = GetDC(NULL);

        /* The letters of the PawOS look, else whatever the system uses */
        ZeroMemory(&lf, sizeof(lf));
        lf.lfCharSet = DEFAULT_CHARSET;
        StringCchCopyW(lf.lfFaceName, _countof(lf.lfFaceName), L"Nunito");
        EnumFontFamiliesExW(hdc, &lf, FoundFont, (LPARAM)&bFound, 0);
        ReleaseDC(NULL, hdc);

        Metrics.cbSize = sizeof(Metrics);
        if (!bFound && SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, 0))
            StringCchCopyW(szFace, _countof(szFace), Metrics.lfMessageFont.lfFaceName);
        else
            StringCchCopyW(szFace, _countof(szFace), bFound ? L"Nunito" : L"Tahoma");
    }
    if (!Fonts[Font])
    {
        Fonts[Font] = CreateFontW(Sizes[Font].Height, 0, 0, 0, Sizes[Font].Weight, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  ANTIALIASED_QUALITY, DEFAULT_PITCH, szFace);
    }
    return Fonts[Font];
}

int
DrawWords(PCANVAS Canvas, const RECT *rc, PCWSTR Text, FONT Font, DWORD Color, UINT uFormat)
{
    RECT rcText = *rc;
    HGDIOBJ hOld = SelectObject(Canvas->hdc, GetFont(Font));
    int Height;

    SetTextColor(Canvas->hdc, RGB(Color >> 16, Color >> 8, Color));
    Height = DrawTextW(Canvas->hdc, Text, -1, &rcText, uFormat | DT_NOPREFIX);
    SelectObject(Canvas->hdc, hOld);
    return Height;
}

int
WordsHeight(HDC hdc, int cx, PCWSTR Text, FONT Font)
{
    RECT rc = { 0, 0, cx, 0 };
    HGDIOBJ hOld = SelectObject(hdc, GetFont(Font));

    DrawTextW(hdc, Text, -1, &rc, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(hdc, hOld);
    return rc.bottom;
}

int
WordsWidth(HDC hdc, PCWSTR Text, FONT Font)
{
    HGDIOBJ hOld = SelectObject(hdc, GetFont(Font));
    SIZE Size = { 0 };

    GetTextExtentPoint32W(hdc, Text, (int)wcslen(Text), &Size);
    SelectObject(hdc, hOld);
    return Size.cx;
}

/* THE WINDOW'S GLASS *********************************************************/

static CANVAS Frost;        /* the finished glass, kept until the window moves */

VOID
ForgetBackground(VOID)
{
    CanvasDelete(&Frost);
}

static
VOID
MakeFrost(HDC hdcLike, int cx, int cy, int xScreen, int yScreen)
{
    int cxScreen = GetSystemMetrics(SM_CXSCREEN), cyScreen = GetSystemMetrics(SM_CYSCREEN);
    BOOL bWallpaper = FALSE;
    CANVAS Screen;
    int x, y;

    if (!CanvasCreate(&Frost, hdcLike, cx, cy))
        return;

    /* Only the wallpaper, not other windows: it needs no new drawing when they move */
    if (CanvasCreate(&Screen, hdcLike, cxScreen, cyScreen))
    {
        bWallpaper = PaintDesktop(Screen.hdc);
        BitBlt(Frost.hdc, 0, 0, cx, cy, Screen.hdc, min(max(xScreen, 0), max(cxScreen - cx, 0)),
               min(max(yScreen, 0), max(cyScreen - cy, 0)), SRCCOPY);
        CanvasDelete(&Screen);
        BlurCanvas(&Frost, 24);
        BlurCanvas(&Frost, 24);
    }

    GdiFlush();
    for (y = 0; y < cy; y++)
    {
        PDWORD Row = Frost.Bits + y * cx;
        /* All of the title bar's color at the top, then more and more of the wallpaper */
        int Dark = 256 - (bWallpaper ? min(y, 110) * 62 / 110 : 0);
        DWORD Color = Mix(0x24174E, 0x140930, y * 256 / cy);

        for (x = 0; x < cx; x++)
            Row[x] = Mix(Row[x], Color, Dark);
    }
}

VOID
DrawBackground(PCANVAS Canvas, HDC hdcLike, int xScreen, int yScreen)
{
    if (!Frost.hdc)
        MakeFrost(hdcLike, Canvas->cx, Canvas->cy, xScreen, yScreen);
    if (Frost.hdc)
        BitBlt(Canvas->hdc, 0, 0, Canvas->cx, Canvas->cy, Frost.hdc, 0, 0, SRCCOPY);
    else
        DrawGlass(Canvas, 255);
}

/* BUTTONS ********************************************************************/

VOID
DrawButton(PCANVAS Canvas, const RECT *rc, PCWSTR Text, LOOK Look, BOOL bHot, BOOL bFocus)
{
    const UINT uMiddle = DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS;
    int Radius = 11;
    RECT rcRing, rcKnob;

    switch (Look)
    {
        case LookMain:
            DrawBox(Canvas, rc, Radius, bHot ? 0xC4FFF8 : 0x9BFBEF, bHot ? 0x25D3C5 : 0x14BFB2, 255);
            DrawWords(Canvas, rc, Text, FontBold, COLOR_DARK, uMiddle);
            break;

        case LookPlain:
            DrawBox(Canvas, rc, Radius, 0xD6C4FF, 0xD6C4FF, bHot ? 84 : 48);
            DrawFrame(Canvas, rc, Radius, 0xD6C4FF, 140);
            DrawWords(Canvas, rc, Text, FontBold, COLOR_WHITE, uMiddle);
            break;

        case LookLink:
            DrawWords(Canvas, rc, Text, FontBold, bHot ? COLOR_WHITE : COLOR_TEAL,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            break;

        case LookSwitchOn:
        case LookSwitchOff:
            Radius = (rc->bottom - rc->top) / 2;
            if (Look == LookSwitchOn)
                DrawBox(Canvas, rc, Radius, 0x0FA69C, 0x22D9CA, 255);
            else
                DrawBox(Canvas, rc, Radius, 0x050019, 0x050019, 160);
            DrawFrame(Canvas, rc, Radius, 0xBEA5FF, bHot ? 200 : 90);
            rcKnob = *rc;
            InflateRect(&rcKnob, -3, -3);
            if (Look == LookSwitchOn)
                rcKnob.left = rcKnob.right - (rcKnob.bottom - rcKnob.top);
            else
                rcKnob.right = rcKnob.left + (rcKnob.bottom - rcKnob.top);
            DrawBox(Canvas, &rcKnob, Radius, 0xFFFFFF, 0xDDD2F7, Look == LookSwitchOn ? 255 : 200);
            break;

        case LookClose:
        {
            int i, x = (rc->left + rc->right) / 2 - 4, y = (rc->top + rc->bottom) / 2 - 4;

            if (bHot)
                DrawBox(Canvas, rc, 7, 0xD6C4FF, 0xD6C4FF, 70);
            for (i = 0; i < 9; i++)
            {
                RECT rc1 = { x + i, y + i, x + i + 2, y + i + 1 }, rc2 = { x + 8 - i, y + i, x + 10 - i, y + i + 1 };
                DrawBox(Canvas, &rc1, 0, COLOR_WHITE, COLOR_WHITE, 230);
                DrawBox(Canvas, &rc2, 0, COLOR_WHITE, COLOR_WHITE, 230);
            }
            break;
        }
    }

    if (bFocus)
    {
        rcRing = *rc;
        InflateRect(&rcRing, 3, 3);
        DrawFrame(Canvas, &rcRing, Radius + 3, COLOR_WHITE, 230);
    }
}
