/*
 * PROJECT:     PawOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Full color boot animation for 32-bit framebuffers
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Stars drift in, join up into a paw that turns to glass, the name fades in,
 * and a trail of paw prints follows the boot progress.
 *
 * The screen is made of tiles. A frame redraws only the tiles where something
 * changed, plus as many others as there is time for, so the sky keeps moving
 * without slowing down the boot. Whole numbers only: no floating point here.
 * Pictures are made by media/pawos/boot/make_fx.py for a 1920x1080 screen.
 * On a 4K screen every pixel is drawn as 2x2, which costs little more than 1080p.
 */

#ifndef FX_TEST
#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>
#endif

#include "bootfx.h"
#include "bootfxdata.h"

#define FX_TILE_W   64
#define FX_TILE_H   32
#define FX_TINY     900     /* Small stars in the sky */
#define FX_TRAIL    12      /* Pieces in the tail of a flying star */
#define FX_REACH    12      /* Lines glow this far (pixels) */
#define FX_STARS    RTL_NUMBER_OF(FxStars)
#define FX_LINES    RTL_NUMBER_OF(FxLines)
#define TAG_FX      'xFwP'

/* The flash when everything is loaded, and the fade to black after it (ms) */
#define FX_FLASH_UP     250
#define FX_FLASH_DOWN   1100
#define FX_OUT_START    750
#define FX_OUT_END      1500

typedef struct _FX_LAYER
{
    PUCHAR Bits;
    LONG Left, Top, Width, Height;
} FX_LAYER, *PFX_LAYER;

typedef struct _FX_STAR
{
    LONG X, Y;              /* Now, 1/16 pixel */
    LONG TrailX[FX_TRAIL], TrailY[FX_TRAIL];
    LONG Left, Top, Right, Bottom;
    UCHAR Trail;            /* Pieces in the tail */
    LONG Bright, Flare;     /* 1/256 */
} FX_STAR, *PFX_STAR;

typedef struct _FX_TINY_STAR
{
    SHORT X, Y, Next;
    UCHAR Bright, Group;
} FX_TINY_STAR;

typedef struct _FX_CONTEXT
{
    PUCHAR Frame;
    ULONG Pitch;
    LONG Width, Height, TilesX, TilesY;
    LONG Zoom;              /* Screen pixels per device pixel, each way */
    ULONG Scale;            /* Device pixels per picture pixel, 1/65536 */
    ULONG SkyStep;          /* Sky pixels per device pixel, 1/65536 */
    const UCHAR* Data;
    FX_LAYER Glass, GlassAlpha, Hat, HatAlpha, PawText, OsText, Credit, Print, PrintGlow;
    FX_STAR Stars[FX_STARS];
    FX_TINY_STAR Tiny[FX_TINY];
    PSHORT TinyFirst;       /* Per tile */
    PUCHAR Dirty;           /* Per tile */
    LONG NextSky, SkyLeft, LastBreath;
    ULONG PrintTime[FX_PRINTS]; /* When each print lit up, 0 if not yet */
    ULONG Lit;
    UCHAR LineGlow[FX_REACH * 16 + 1];
    /* This frame */
    LONG Time, In, Out, Flash, Paw, Breath, Drift, Name[2], NameDrop[2], HatShown, HatDrop;
    BOOLEAN HasHat;
    LONG Lines[FX_LINES];
    LONG Sum[FX_TILE_W * FX_TILE_H][3]; /* 1/16 color steps: blue, green, red */
} FX_CONTEXT;

/* HELPERS ********************************************************************/

/* How far Now is between From and To, eased at both ends. 0..1024 */
static LONG
FxStep(LONG Now, LONG From, LONG To)
{
    LONG u;
    if (Now <= From) return 0;
    if (Now >= To) return 1024;
    u = (Now - From) * 1024 / (To - From);
    return (u * u / 1024) * (3 * 1024 - 2 * u) / 1024;
}

static LONG
FxSin(LONG Time, LONG Period, LONG Phase)
{
    return FxSine[((ULONG)Time % (ULONG)Period * 256 / (ULONG)Period + (ULONG)Phase) & 255];
}

static ULONG
FxSqrt(ULONG Value)
{
    ULONG Root = 0, Bit = 1UL << 30;
    while (Bit > Value) Bit >>= 2;
    for (; Bit; Bit >>= 2)
    {
        if (Value >= Root + Bit)
        {
            Value -= Root + Bit;
            Root = (Root >> 1) + Bit;
        }
        else
        {
            Root >>= 1;
        }
    }
    return Root;
}

static ULONG
FxRandom(PULONG Seed)
{
    *Seed = *Seed * 1103515245 + 12345;
    return (*Seed >> 16) & 0x7FFF;
}

/* A picture position to a device position. Fraction is 1 or 16. */
static LONG
FxPlaceX(FX_CONTEXT* Fx, LONG X, LONG Fraction)
{
    return Fx->Width * Fraction / 2 + (LONG)(((LONGLONG)X * Fx->Scale * Fraction) >> 16);
}

static LONG
FxPlaceY(FX_CONTEXT* Fx, LONG Y, LONG Fraction)
{
    return Fx->Height * Fraction / 2 + (LONG)(((LONGLONG)Y * Fx->Scale * Fraction) >> 16);
}

/* Shrinks or grows one direction of a picture, smoothly */
static VOID
FxResizeLine(const UCHAR* In, LONG InStep, LONG InSize, PUCHAR Out, LONG OutStep, LONG OutSize)
{
    LONG i, k, From, To, Reach, Center, Weight, Total, Sum;

    /* Positions are in 1/256 of an input pixel */
    Reach = max(256, InSize * 256 / OutSize);
    for (i = 0; i < OutSize; ++i)
    {
        Center = (LONG)((LONGLONG)(2 * i + 1) * InSize * 128 / OutSize) - 128;
        From = max(0, (Center - Reach) / 256);
        To = min(InSize - 1, (Center + Reach) / 256 + 1);
        Total = Sum = 0;
        for (k = From; k <= To; ++k)
        {
            Weight = Reach - abs(k * 256 - Center);
            if (Weight <= 0) continue;
            Total += Weight;
            Sum += Weight * In[k * InStep];
        }
        Out[i * OutStep] = Total ? (UCHAR)((Sum + Total / 2) / Total) : 0;
    }
}

/* Makes a layer the right size for this screen. Left and Top count from the center of the picture. */
static BOOLEAN
FxMakeLayer(FX_CONTEXT* Fx, PFX_LAYER Layer, ULONG Picture, LONG Left, LONG Top, LONG PixelSize)
{
    LONG w = FxPictures[Picture].Width, h = FxPictures[Picture].Height, c = FxPictures[Picture].Channels;
    const UCHAR* In = Fx->Data + FxPictures[Picture].Offset;
    PUCHAR Half;
    LONG i, k;

    Layer->Left = FxPlaceX(Fx, Left, 1);
    Layer->Top = FxPlaceY(Fx, Top, 1);
    Layer->Width = max(1, (LONG)(((ULONGLONG)w * PixelSize * Fx->Scale + 32768) >> 16));
    Layer->Height = max(1, (LONG)(((ULONGLONG)h * PixelSize * Fx->Scale + 32768) >> 16));
    Layer->Bits = ExAllocatePoolWithTag(PagedPool, Layer->Width * Layer->Height * c, TAG_FX);
    Half = ExAllocatePoolWithTag(PagedPool, Layer->Width * h * c, TAG_FX);
    if (!Layer->Bits || !Half)
    {
        if (Half) ExFreePoolWithTag(Half, TAG_FX);
        return FALSE;
    }
    for (k = 0; k < c; ++k)
    {
        for (i = 0; i < h; ++i)
            FxResizeLine(In + i * w * c + k, c, w, Half + i * Layer->Width * c + k, c, Layer->Width);
        for (i = 0; i < Layer->Width; ++i)
            FxResizeLine(Half + i * c + k, Layer->Width * c, h, Layer->Bits + i * c + k, Layer->Width * c, Layer->Height);
    }
    ExFreePoolWithTag(Half, TAG_FX);
    return TRUE;
}

static VOID
FxMark(FX_CONTEXT* Fx, LONG Left, LONG Top, LONG Right, LONG Bottom)
{
    LONG x, y;
    if (Right <= 0 || Bottom <= 0 || Left >= Fx->Width || Top >= Fx->Height || Left >= Right || Top >= Bottom)
        return;
    Left = max(Left, 0) / FX_TILE_W;
    Top = max(Top, 0) / FX_TILE_H;
    Right = (min(Right, Fx->Width) - 1) / FX_TILE_W;
    Bottom = (min(Bottom, Fx->Height) - 1) / FX_TILE_H;
    for (y = Top; y <= Bottom; ++y)
        for (x = Left; x <= Right; ++x)
            Fx->Dirty[y * Fx->TilesX + x] = 1;
}

static VOID
FxMarkPicture(FX_CONTEXT* Fx, LONG Left, LONG Top, LONG Right, LONG Bottom)
{
    FxMark(Fx, FxPlaceX(Fx, Left, 1), FxPlaceY(Fx, Top, 1), FxPlaceX(Fx, Right, 1) + 1, FxPlaceY(Fx, Bottom, 1) + 1);
}

/* DRAWING INTO A TILE ********************************************************/

typedef struct _FX_TILE
{
    LONG Left, Top, Width, Height;
} FX_TILE, *PFX_TILE;

/* The part of a box that is in the tile, counted from the tile. FALSE if there is none. */
static BOOLEAN
FxClip(PFX_TILE Tile, LONG Left, LONG Top, LONG Right, LONG Bottom, PLONG x0, PLONG y0, PLONG x1, PLONG y1)
{
    *x0 = max(Left - Tile->Left, 0);
    *y0 = max(Top - Tile->Top, 0);
    *x1 = min(Right - Tile->Left, Tile->Width);
    *y1 = min(Bottom - Tile->Top, Tile->Height);
    return (*x0 < *x1) && (*y0 < *y1);
}

static VOID
FxDrawSky(FX_CONTEXT* Fx, PFX_TILE Tile)
{
    const LONG w = FxPictures[FX_SKY].Width, h = FxPictures[FX_SKY].Height;
    const LONG sw = FxPictures[FX_SHADE].Width, sh = FxPictures[FX_SHADE].Height;
    const UCHAR* Sky = Fx->Data + FxPictures[FX_SKY].Offset;
    const UCHAR* Shade = Fx->Data + FxPictures[FX_SHADE].Offset;
    LONG x, y, k, Dark, u, v, fx, fy, su, sv, i;
    LONG Bright = Fx->In * (230 + Fx->Flash * 60 / 1024) / 256;

    for (y = 0; y < Tile->Height; ++y)
    {
        LONG (*Sum)[3] = &Fx->Sum[y * FX_TILE_W];
        /* The middle of the screen is the middle of the sky */
        v = (h << 15) - 32768 + (LONG)(((LONGLONG)(2 * (Tile->Top + y) + 1 - Fx->Height) * Fx->SkyStep) / 2);
        v = min(max(v, 0), ((h - 1) << 16) - 1);
        fy = (v >> 8) & 255;
        sv = min(v / 2, ((sh - 1) << 16) - 1);
        u = (480 << 15) - 32768 + Fx->Drift + (LONG)(((LONGLONG)(2 * Tile->Left + 1 - Fx->Width) * Fx->SkyStep) / 2);
        su = max(0, (u - Fx->Drift) / 2);
        u = max(u, 0);
        for (x = 0; x < Tile->Width; ++x, u += Fx->SkyStep, su += Fx->SkyStep / 2)
        {
            const UCHAR* a = Sky + ((v >> 16) * w + min(u >> 16, w - 2)) * 3;
            const UCHAR* b = a + w * 3;
            LONG w11, w10, w01, w00;
            fx = (u >> 8) & 255;
            w11 = fx * fy >> 8; w10 = fy - w11; w01 = fx - w11; w00 = 256 - fx - fy + w11;
            i = (sv >> 16) * sw + min(su >> 16, sw - 2);
            k = (su >> 8) & 255;
            Dark = ((Shade[i] * (256 - k) + Shade[i + 1] * k) * (256 - ((sv >> 8) & 255)) +
                    (Shade[i + sw] * (256 - k) + Shade[i + sw + 1] * k) * ((sv >> 8) & 255)) >> 16;
            Dark = Dark * Bright >> 10; /* 0..230 */
            for (k = 0; k < 3; ++k)
                Sum[x][k] = (a[k] * w00 + a[k + 3] * w01 + b[k] * w10 + b[k + 3] * w11) * Dark >> 13; /* The sky is stored at double strength */
        }
    }
    /* Small stars */
    for (i = Fx->TinyFirst[Tile->Top / FX_TILE_H * Fx->TilesX + Tile->Left / FX_TILE_W]; i >= 0; i = Fx->Tiny[i].Next)
    {
        static const UCHAR Dot[3][3] = {{26, 70, 26}, {70, 255, 70}, {26, 70, 26}};
        LONG Light = Fx->Tiny[i].Bright * (640 + FxSin(Fx->Time, 5700 - 1200 * Fx->Tiny[i].Group, Fx->Tiny[i].Group * 85) * 3 / 8) / 1024 * Fx->In / 1024;
        for (y = 0; y < 3; ++y)
            for (x = 0; x < 3; ++x)
            {
                LONG px = Fx->Tiny[i].X - Tile->Left + x - 1, py = Fx->Tiny[i].Y - Tile->Top + y - 1;
                if (px < 0 || py < 0 || px >= Tile->Width || py >= Tile->Height) continue;
                k = Dot[y][x] * Light >> 4;
                Fx->Sum[py * FX_TILE_W + px][0] += k;
                Fx->Sum[py * FX_TILE_W + px][1] += k * 15 / 16;
                Fx->Sum[py * FX_TILE_W + px][2] += k * 14 / 16;
            }
    }
}

/* Adds a small picture, stretched smoothly, as light of one color. Strength is 1/1024. */
static VOID
FxAddGlow(FX_CONTEXT* Fx, PFX_TILE Tile, ULONG Picture, LONG Left, LONG Top, LONG PixelSize, ULONG Color, LONG Strength)
{
    const LONG w = FxPictures[Picture].Width, h = FxPictures[Picture].Height;
    const UCHAR* Bits = Fx->Data + FxPictures[Picture].Offset;
    const ULONG Step = (ULONG)(((ULONGLONG)1 << 32) / ((ULONGLONG)Fx->Scale * PixelSize));
    LONG l = FxPlaceX(Fx, Left, 1), t = FxPlaceY(Fx, Top, 1);
    LONG r = FxPlaceX(Fx, Left + (w - 1) * PixelSize, 1), b = FxPlaceY(Fx, Top + (h - 1) * PixelSize, 1);
    LONG x, y, x0, y0, x1, y1, c0 = Color & 255, c1 = (Color >> 8) & 255, c2 = (Color >> 16) & 255;

    if (Strength <= 0 || !FxClip(Tile, l, t, r, b, &x0, &y0, &x1, &y1))
        return;
    for (y = y0; y < y1; ++y)
    {
        ULONG v = min((ULONG)(Tile->Top + y - t) * Step, (ULONG)((h - 1) << 16) - 1);
        ULONG u = (ULONG)(Tile->Left + x0 - l) * Step;
        const UCHAR* a = Bits + (v >> 16) * w;
        LONG fy = (v >> 8) & 255;
        for (x = x0; x < x1; ++x, u += Step)
        {
            LONG i = min((LONG)(u >> 16), w - 2), fx = (u >> 8) & 255, k;
            k = ((a[i] * (256 - fx) + a[i + 1] * fx) * (256 - fy) + (a[i + w] * (256 - fx) + a[i + w + 1] * fx) * fy) >> 8; /* 1/256 */
            if (!k) continue;
            k = (k * Strength) >> 14; /* 0..4096 */
            Fx->Sum[y * FX_TILE_W + x][0] += k * c0 >> 8;
            Fx->Sum[y * FX_TILE_W + x][1] += k * c1 >> 8;
            Fx->Sum[y * FX_TILE_W + x][2] += k * c2 >> 8;
        }
    }
}

/* Paints a color through a mask. The color runs from Upper to Lower. */
static VOID
FxPaint(FX_CONTEXT* Fx, PFX_TILE Tile, PFX_LAYER Layer, LONG Drop, ULONG Upper, ULONG Lower, LONG Strength, LONG Light)
{
    LONG x, y, k, x0, y0, x1, y1, a, c[3];

    if (Strength <= 0 || !FxClip(Tile, Layer->Left, Layer->Top + Drop, Layer->Left + Layer->Width, Layer->Top + Drop + Layer->Height, &x0, &y0, &x1, &y1))
        return;
    for (y = y0; y < y1; ++y)
    {
        LONG Row = Tile->Top + y - Layer->Top - Drop;
        const UCHAR* Mask = Layer->Bits + Row * Layer->Width + Tile->Left - Layer->Left;
        for (k = 0; k < 3; ++k)
        {
            LONG From = (Upper >> (8 * k)) & 255, To = (Lower >> (8 * k)) & 255;
            c[k] = min(((From * 16 + (To - From) * 16 * Row / Layer->Height) * Light) >> 10, 4080);
        }
        for (x = x0; x < x1; ++x)
        {
            if (!(a = Mask[x])) continue;
            a = a * Strength / 255;
            for (k = 0; k < 3; ++k)
                Fx->Sum[y * FX_TILE_W + x][k] += (c[k] - Fx->Sum[y * FX_TILE_W + x][k]) * a >> 10;
        }
    }
}

/* Paints a color picture through its mask. The colors are half as big as the mask. */
static VOID
FxBlend(FX_CONTEXT* Fx, PFX_TILE Tile, PFX_LAYER Colors, PFX_LAYER Layer, LONG Drop, LONG Strength, LONG Light)
{
    LONG x, y, k, x0, y0, x1, y1, a, Top = Layer->Top + Drop;

    if (!FxClip(Tile, Layer->Left, Top, Layer->Left + Layer->Width, Top + Layer->Height, &x0, &y0, &x1, &y1))
        return;
    for (y = y0; y < y1; ++y)
    {
        LONG Row = Tile->Top + y - Top;
        const UCHAR* Mask = Layer->Bits + Row * Layer->Width + Tile->Left - Layer->Left;
        const UCHAR* Color = Colors->Bits + min(Row, Colors->Height - 1) * Colors->Width * 3;
        for (x = x0; x < x1; ++x)
        {
            const UCHAR* c = Color + min(Tile->Left + x - Layer->Left, Colors->Width - 1) * 3;
            if (!(a = Mask[x])) continue;
            a = a * Strength / 255;
            for (k = 0; k < 3; ++k)
                Fx->Sum[y * FX_TILE_W + x][k] += ((c[k] * Light >> 6) - Fx->Sum[y * FX_TILE_W + x][k]) * a >> 10;
        }
    }
}

static VOID
FxDrawGlass(FX_CONTEXT* Fx, PFX_TILE Tile)
{
    if (Fx->Paw <= 0)
        return;
    FxBlend(Fx, Tile, &Fx->Glass, &Fx->GlassAlpha, 0, Fx->Paw * 13 / 16, 880 + Fx->Breath * 122 / 1024 + Fx->Flash * 230 / 1024);
    FxAddGlow(Fx, Tile, FX_HALO, 480 - 960, 0 - 540, 8, 0x5FE6D2, Fx->Paw * (690 + Fx->Breath * 300 / 1024 + Fx->Flash * 900 / 1024) / 1024);
}

/* A glowing line between two points, both in 1/16 pixel. Strength is 1/1024 at each end. */
static VOID
FxDrawLine(FX_CONTEXT* Fx, PFX_TILE Tile, LONG ax, LONG ay, LONG bx, LONG by, ULONG Color, LONG From, LONG To, BOOLEAN OpenEnds)
{
    LONG x, y, k, x0, y0, x1, y1, dx = bx - ax, dy = by - ay, Length, ux, uy;

    if (!FxClip(Tile, min(ax, bx) / 16 - FX_REACH, min(ay, by) / 16 - FX_REACH, max(ax, bx) / 16 + FX_REACH + 1, max(ay, by) / 16 + FX_REACH + 1,
                &x0, &y0, &x1, &y1))
        return;
    Length = FxSqrt((ULONG)(dx * dx + dy * dy));
    if (Length < 4)
        return;
    ux = dx * 4096 / Length;
    uy = dy * 4096 / Length;
    for (y = y0; y < y1; ++y)
        for (x = x0; x < x1; ++x)
        {
            LONG px = (Tile->Left + x) * 16 - ax, py = (Tile->Top + y) * 16 - ay;
            LONG Along = (px * ux + py * uy) >> 12, Off = abs((px * uy - py * ux) >> 12), Past;
            if (Off >= FX_REACH * 16) continue;
            Past = (Along < 0) ? -Along : Along - Length;
            if (Past > 0)
            {
                if (OpenEnds || Past >= FX_REACH * 16) continue;
                Off = FxSqrt((ULONG)(Off * Off + Past * Past));
                if (Off >= FX_REACH * 16) continue;
                Along = min(max(Along, 0), Length);
            }
            k = Fx->LineGlow[Off];
            if (!k) continue;
            k = k * (From + (To - From) * Along / Length) >> 6; /* 0..4096 */
            Fx->Sum[y * FX_TILE_W + x][0] += k * (LONG)(Color & 255) >> 8;
            Fx->Sum[y * FX_TILE_W + x][1] += k * (LONG)((Color >> 8) & 255) >> 8;
            Fx->Sum[y * FX_TILE_W + x][2] += k * (LONG)((Color >> 16) & 255) >> 8;
        }
}

/* A small light at a position in 1/16 pixel. Strength is 1/256. */
static VOID
FxDrawLight(FX_CONTEXT* Fx, PFX_TILE Tile, ULONG Picture, LONG cx, LONG cy, LONG Strength)
{
    const LONG Size = FxPictures[Picture].Width, Half = Size / 2 - 1;
    const UCHAR* Bits = Fx->Data + FxPictures[Picture].Offset;
    LONG x, y, k, x0, y0, x1, y1, fx = 15 - (cx & 15), fy = 15 - (cy & 15);
    LONG Left = (cx >> 4) - Half, Top = (cy >> 4) - Half;

    if (Strength <= 0 || !FxClip(Tile, Left, Top, Left + Size - 1, Top + Size - 1, &x0, &y0, &x1, &y1))
        return;
    for (y = y0; y < y1; ++y)
    {
        const UCHAR* a = Bits + (Tile->Top + y - Top) * Size + Tile->Left - Left;
        for (x = x0; x < x1; ++x)
        {
            k = (a[x] * (16 - fx) + a[x + 1] * fx) * (16 - fy) + (a[x + Size] * (16 - fx) + a[x + Size + 1] * fx) * fy; /* 1/256 */
            if (k < 128) continue;
            k = k * Strength >> 12;
            Fx->Sum[y * FX_TILE_W + x][0] += k * 250 >> 8;
            Fx->Sum[y * FX_TILE_W + x][1] += k;
            Fx->Sum[y * FX_TILE_W + x][2] += k * 228 >> 8;
        }
    }
}

static VOID
FxDrawPrints(FX_CONTEXT* Fx, PFX_TILE Tile)
{
    LONG i;
    if (Tile->Top > Fx->Print.Top + Fx->Print.Height + FX_PLACE_STAGGER(Fx) || Tile->Top + Tile->Height < Fx->Print.Top)
        return;
    for (i = 0; i < FX_PRINTS; ++i)
    {
        FX_LAYER One = Fx->Print, Glow = Fx->PrintGlow;
        LONG Fresh, On;
        One.Left = Glow.Left = FxPlaceX(Fx, (2 * i + 1 - FX_PRINTS) * 31 - 44, 1);
        One.Top = Glow.Top = Fx->Print.Top + ((i & 1) ? 0 : FX_PLACE_STAGGER(Fx));
        if (One.Left >= Tile->Left + Tile->Width || One.Left + One.Width <= Tile->Left)
            continue;
        FxPaint(Fx, Tile, &One, 0, 0xA592E0, 0x8F7BD0, FxStep(Fx->Time, 400 + i * 30, 1200 + i * 30) * 72 / 256, 1024);
        if (!Fx->PrintTime[i])
            continue;
        On = FxStep(Fx->Time, Fx->PrintTime[i] - 1, Fx->PrintTime[i] + 350);
        Fresh = 1024 - FxStep(Fx->Time, Fx->PrintTime[i] + 60, Fx->PrintTime[i] + 900);
        FxPaint(Fx, Tile, &Glow, 0, 0xFF4F9A, 0xFF4F9A, On * (330 + Fresh * 330 / 1024 + Fx->Flash * 200 / 1024) / 1024, 1024);
        FxPaint(Fx, Tile, &One, 0, 0xFFD0E4, 0xFF62A6, On, 1024 + Fresh * 180 / 1024 + Fx->Flash * 150 / 1024);
    }
}

static VOID
FxDrawTile(FX_CONTEXT* Fx, LONG Column, LONG Row)
{
    /* Spreads the rounding, so that the dark sky has no visible steps */
    static const UCHAR Even[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    FX_TILE Tile;
    LONG i, k, x, y, r, b;

    Tile.Left = Column * FX_TILE_W;
    Tile.Top = Row * FX_TILE_H;
    Tile.Width = min(FX_TILE_W, Fx->Width - Tile.Left);
    Tile.Height = min(FX_TILE_H, Fx->Height - Tile.Top);
    r = Tile.Left + Tile.Width;
    b = Tile.Top + Tile.Height;

    FxDrawSky(Fx, &Tile);
    FxDrawGlass(Fx, &Tile);
    for (i = 0; i < FX_LINES; ++i)
    {
        PFX_STAR From = &Fx->Stars[FxLines[i].From], To = &Fx->Stars[FxLines[i].To];
        LONG Light = 1024 - Fx->Paw * 740 / 1024;
        if (Fx->Lines[i])
            FxDrawLine(Fx, &Tile, From->X, From->Y, From->X + (To->X - From->X) * Fx->Lines[i] / 1024,
                       From->Y + (To->Y - From->Y) * Fx->Lines[i] / 1024, 0x7DF5E2, Light, Light, FALSE);
    }
    for (i = 0; i < FX_STARS; ++i)
    {
        PFX_STAR Star = &Fx->Stars[i];
        LONG px = Star->X, py = Star->Y;
        if (Star->Left >= r || Star->Right <= Tile.Left || Star->Top >= b || Star->Bottom <= Tile.Top)
            continue;
        for (k = 0; k < Star->Trail; ++k)
        {
            LONG a = 640 * (FX_TRAIL - k) / FX_TRAIL * (FX_TRAIL - k) / FX_TRAIL, z = 640 * (FX_TRAIL - k - 1) / FX_TRAIL * (FX_TRAIL - k - 1) / FX_TRAIL;
            FxDrawLine(Fx, &Tile, px, py, Star->TrailX[k], Star->TrailY[k], 0x9FD8FF, a, z, TRUE);
            px = Star->TrailX[k];
            py = Star->TrailY[k];
        }
        FxDrawLight(Fx, &Tile, FX_SPARK, Star->X, Star->Y, Star->Bright);
        FxDrawLight(Fx, &Tile, FX_FLARE, Star->X, Star->Y, Star->Flare);
    }
    if (Fx->HatShown)
        FxBlend(Fx, &Tile, &Fx->Hat, &Fx->HatAlpha, Fx->HatDrop, Fx->HatShown, 1024);
    if (Fx->Name[0])
    {
        LONG Light = 1024 + Fx->Flash * 250 / 1024;
        FxAddGlow(Fx, &Tile, FX_PAW_GLOW, -400, 20, 8, 0x5FE6D2, Fx->Name[0] * (330 + Fx->Flash * 400 / 1024) / 1024);
        FxAddGlow(Fx, &Tile, FX_OS_GLOW, -400, 20, 8, 0xFF4F9A, Fx->Name[1] * (430 + Fx->Flash * 400 / 1024) / 1024);
        FxPaint(Fx, &Tile, &Fx->PawText, Fx->NameDrop[0], 0xE4FFF9, 0x4FE3CF, Fx->Name[0], Light);
        FxPaint(Fx, &Tile, &Fx->OsText, Fx->NameDrop[1], 0xFFC4DD, 0xFF4F9A, Fx->Name[1], Light);
    }
    FxPaint(Fx, &Tile, &Fx->Credit, 0, 0xB9AEE6, 0xB9AEE6, FxStep(Fx->Time, 400, 1600) * 7 / 8, 1024);
    FxDrawPrints(Fx, &Tile);

    for (y = 0; y < Tile.Height; ++y)
    {
        LONG (*Sum)[3] = &Fx->Sum[y * FX_TILE_W], zx, zy;
        ULONG Line[FX_TILE_W];
        for (x = 0; x < Tile.Width; ++x)
        {
            LONG c[3], d = Even[y & 3][x & 3];
            for (k = 0; k < 3; ++k)
                c[k] = min(((Sum[x][k] * Fx->Out >> 10) + d) >> 4, 255);
            Line[x] = 0xFF000000 | (c[2] << 16) | (c[1] << 8) | c[0];
        }
        for (zy = 0; zy < Fx->Zoom; ++zy)
        {
            volatile ULONG* Pixel = (volatile ULONG*)(Fx->Frame + ((Tile.Top + y) * Fx->Zoom + zy) * Fx->Pitch) + Tile.Left * Fx->Zoom;
            for (x = 0; x < Tile.Width; ++x)
                for (zx = 0; zx < Fx->Zoom; ++zx)
                    *Pixel++ = Line[x];
        }
    }
    Fx->Dirty[Row * Fx->TilesX + Column] = 0;
}

/* MOVING THINGS **************************************************************/

/* Where a star is, 1/16 pixel. It slows down as it arrives, on a slightly bent path. Returns how far it got, 0..1024. */
static LONG
FxFly(FX_CONTEXT* Fx, ULONG Star, LONG Time, PLONG X, PLONG Y)
{
    LONG u = min(max(Time - FxStars[Star].Leave, 0), FX_FLY_TIME) * 4096 / FX_FLY_TIME;
    LONG v = 4096 - u, dx = FxStars[Star].ToX - FxStars[Star].FromX, dy = FxStars[Star].ToY - FxStars[Star].FromY, Bend;
    v = v * v >> 12;
    v = v * v >> 12;
    u = 4096 - v;
    Bend = FxSine[u >> 5 & 127] * (4096 - u * 3 / 10) / 4096 * FxStars[Star].Bend / 1024; /* 1/1024 */
    *X = FxPlaceX(Fx, 0, 16) + (LONG)(((LONGLONG)(FxStars[Star].FromX * 4096 + dx * u - dy * Bend * 4) * Fx->Scale) >> 24);
    *Y = FxPlaceY(Fx, 0, 16) + (LONG)(((LONGLONG)(FxStars[Star].FromY * 4096 + dy * u + dx * Bend * 4) * Fx->Scale) >> 24);
    return u >> 2;
}

static VOID
FxMoveStar(FX_CONTEXT* Fx, ULONG Index)
{
    PFX_STAR Star = &Fx->Stars[Index];
    LONG u, k, Age, Bright, Flare, Trail = 0, Leave = FxStars[Index].Leave;
    LONG l, t, r, b, Reach;

    if (Fx->Time <= Leave)
        return;
    u = FxFly(Fx, Index, Fx->Time, &Star->X, &Star->Y);
    if (u < 1008)
    {
        for (; Trail < FX_TRAIL; ++Trail)
            FxFly(Fx, Index, Fx->Time - (Trail + 1) * 14, &Star->TrailX[Trail], &Star->TrailY[Trail]);
        Bright = 255;
        Flare = 0;
    }
    else
    {
        LONG Twinkle = max(0, FxSin(Fx->Time, 3300, Index * 94));
        Twinkle = Twinkle * Twinkle / 1024 * Twinkle / 1024 * Twinkle / 1024;
        Age = Fx->Time - Leave - FX_FLY_TIME + 650;
        k = 1024 - FxStep(Age, 0, 1000);
        Bright = (230 + k / 5) * (1024 - Fx->Paw / 3) / 1024 + Twinkle / 9 + Fx->Flash / 8;
        Flare = 60 + k / 4 + Twinkle / 5 + Fx->Flash / 4;
        /* Skip changes that nobody can see */
        Bright &= ~7;
        Flare &= ~7;
    }
    if (Star->Bright == Bright && Star->Flare == Flare && !Star->Trail && !Trail)
        return;
    /* The place it leaves, and the place it goes to */
    FxMark(Fx, Star->Left, Star->Top, Star->Right, Star->Bottom);
    Star->Bright = Bright;
    Star->Flare = Flare;
    Star->Trail = (UCHAR)Trail;
    Reach = Flare ? 49 : 25;
    l = r = Star->X / 16;
    t = b = Star->Y / 16;
    for (k = 0; k < Trail; ++k)
    {
        l = min(l, Star->TrailX[k] / 16); r = max(r, Star->TrailX[k] / 16);
        t = min(t, Star->TrailY[k] / 16); b = max(b, Star->TrailY[k] / 16);
    }
    Star->Left = l - Reach;
    Star->Top = t - Reach;
    Star->Right = r + Reach + 1;
    Star->Bottom = b + Reach + 1;
    FxMark(Fx, Star->Left, Star->Top, Star->Right, Star->Bottom);
}

/* PUBLIC *********************************************************************/

ULONG
FxDataSize(VOID)
{
    return FX_DATA_SIZE;
}

FX_CONTEXT*
FxCreate(PVOID FrameBuffer, ULONG Width, ULONG Height, ULONG Pitch, const UCHAR* Data, BOOLEAN Hat)
{
    FX_CONTEXT* Fx;
    ULONG i, Seed = 2004, Zoom = 1;

    while (Width / Zoom > 2560 || Height / Zoom > 1600)
        ++Zoom;

    Fx = ExAllocatePoolWithTag(PagedPool, sizeof(*Fx), TAG_FX);
    if (!Fx) return NULL;
    RtlZeroMemory(Fx, sizeof(*Fx));
    Fx->Zoom = Zoom;
    /* If it doesn't come out even, the leftover is split between the two sides */
    Fx->Frame = (PUCHAR)FrameBuffer + Height % Zoom / 2 * Pitch + Width % Zoom / 2 * sizeof(ULONG);
    Width /= Zoom;
    Height /= Zoom;
    Fx->Width = Width;
    Fx->Height = Height;
    Fx->Pitch = Pitch;
    Fx->Data = Data;
    Fx->HasHat = Hat;
    Fx->TilesX = (Width + FX_TILE_W - 1) / FX_TILE_W;
    Fx->TilesY = (Height + FX_TILE_H - 1) / FX_TILE_H;
    /* The paw prints and the credits need 1160 x 1080 */
    Fx->Scale = min((Width << 16) / 1160, (Height << 16) / 1080);
    /* The sky covers all of the screen */
    Fx->SkyStep = min((480 << 16) / Width, (270 << 16) / Height);
    Fx->LastBreath = -1000;

    Fx->Dirty = ExAllocatePoolWithTag(PagedPool, Fx->TilesX * Fx->TilesY, TAG_FX);
    Fx->TinyFirst = ExAllocatePoolWithTag(PagedPool, Fx->TilesX * Fx->TilesY * sizeof(SHORT), TAG_FX);
    if (!Fx->Dirty || !Fx->TinyFirst ||
        !FxMakeLayer(Fx, &Fx->Glass, FX_GLASS, -240, -380, 2) ||
        !FxMakeLayer(Fx, &Fx->GlassAlpha, FX_GLASS_ALPHA, -240, -380, 1) ||
        (Hat && !FxMakeLayer(Fx, &Fx->Hat, FX_HAT, 760 - 960, 90 - 540, 2)) ||
        (Hat && !FxMakeLayer(Fx, &Fx->HatAlpha, FX_HAT_ALPHA, 760 - 960, 90 - 540, 1)) ||
        !FxMakeLayer(Fx, &Fx->PawText, FX_PAW_TEXT, -320, 100, 1) ||
        !FxMakeLayer(Fx, &Fx->OsText, FX_OS_TEXT, -320, 100, 1) ||
        !FxMakeLayer(Fx, &Fx->Credit, FX_CREDIT, -320, 415, 1) ||
        !FxMakeLayer(Fx, &Fx->Print, FX_PRINT, 0, 269, 1) ||
        !FxMakeLayer(Fx, &Fx->PrintGlow, FX_PRINT_GLOW, 0, 269, 1))
    {
        FxDestroy(Fx);
        return NULL;
    }
    RtlFillMemory(Fx->Dirty, Fx->TilesX * Fx->TilesY, 1);
    RtlFillMemory(Fx->TinyFirst, Fx->TilesX * Fx->TilesY * sizeof(SHORT), 0xFF);

    /* Glow around a line: a sharp core and a soft edge, falling off with the distance squared */
    for (i = 0; i < FX_REACH * 16; ++i)
    {
        ULONG d = i * i; /* 1/256 */
        ULONG Core = 190 * 256 / (256 + d + d * d / 330), Soft = 46 * 8192 / (8192 + d + d * d / 5000);
        ULONG Edge = min(256, (FX_REACH * 16 - i) * 4);
        Fx->LineGlow[i] = (UCHAR)((Core + Soft) * Edge >> 8);
    }

    for (i = 0; i < FX_TINY; ++i)
    {
        ULONG Tile, b = FxRandom(&Seed) >> 7;
        Fx->Tiny[i].X = (SHORT)(FxRandom(&Seed) * Width >> 15);
        Fx->Tiny[i].Y = (SHORT)(FxRandom(&Seed) * Height >> 15);
        Fx->Tiny[i].Bright = (UCHAR)(34 + (b * b >> 8) * b / 340);
        Fx->Tiny[i].Group = (UCHAR)(i % 3);
        Tile = Fx->Tiny[i].Y / FX_TILE_H * Fx->TilesX + Fx->Tiny[i].X / FX_TILE_W;
        Fx->Tiny[i].Next = Fx->TinyFirst[Tile];
        Fx->TinyFirst[Tile] = (SHORT)i;
    }
    return Fx;
}

VOID
FxDestroy(FX_CONTEXT* Fx)
{
    PFX_LAYER Layers[] = {&Fx->Glass, &Fx->GlassAlpha, &Fx->Hat, &Fx->HatAlpha, &Fx->PawText, &Fx->OsText, &Fx->Credit, &Fx->Print, &Fx->PrintGlow};
    ULONG i;
    for (i = 0; i < RTL_NUMBER_OF(Layers); ++i)
        if (Layers[i]->Bits) ExFreePoolWithTag(Layers[i]->Bits, TAG_FX);
    if (Fx->Dirty) ExFreePoolWithTag(Fx->Dirty, TAG_FX);
    if (Fx->TinyFirst) ExFreePoolWithTag(Fx->TinyFirst, TAG_FX);
    ExFreePoolWithTag(Fx, TAG_FX);
}

/*
 * Draws what changed. Time is in ms. Lit is how many prints are lit. End is when the finale starts, 0 if not yet.
 * Returns FALSE when the finale is over.
 */
BOOLEAN
FxFrame(FX_CONTEXT* Fx, ULONG Time, ULONG Lit, ULONG End, FX_KEEP_GOING KeepGoing)
{
    LONG i, Old, Tiles = Fx->TilesX * Fx->TilesY, Since;
    BOOLEAN Fading;

    Fx->Time = (LONG)Time;
    Old = Fx->In;
    Fx->In = FxStep(Time, 0, 1300);
    Since = End ? (LONG)(Time - End) : -1;
    Fx->Flash = (Since < 0) ? 0 : (Since < FX_FLASH_UP) ? FxStep(Since, 0, FX_FLASH_UP) : 1024 - FxStep(Since, FX_FLASH_UP, FX_FLASH_UP + FX_FLASH_DOWN);
    Fx->Out = 1024 - FxStep(Since, FX_OUT_START, FX_OUT_END);
    Fading = (Old < 1024) || (Since >= 0); /* Also once when it is all there */
    if (Fading || !Fx->SkyLeft)
    {
        /* The sky drifts a step after every full round, small enough that a slow computer shows no patches */
        LONG Goal = ((80 * 1024 + FxSin(Time, 28500, 0) * 40) / 4) * 64;
        Fx->Drift = Fx->Drift ? min(max(Goal, Fx->Drift - 8192), Fx->Drift + 8192) : Goal;
        Fx->SkyLeft = Tiles;
    }

    /* The paw breathes slowly, a few steps a second are enough */
    Old = Fx->Paw;
    Fx->Paw = FxStep(Time, FX_PAW_DONE - 150, FX_PAW_DONE + 950);
    if (Fx->Paw != Old || (Fx->Paw && Fx->Time - Fx->LastBreath >= 90))
    {
        Fx->LastBreath = Time;
        Fx->Breath = 512 + FxSin(Time - FX_PAW_DONE, 3300, 207) / 2;
        FxMarkPicture(Fx, -400, -470, 400, 190);
    }
    if (Fx->HasHat && Fx->HatShown < 1024 + 1)
    {
        /* The holiday hat drops onto the paw and hops once. HatShown is 1025 when it has landed. */
        LONG Fall = (LONG)Time - (FX_PAW_DONE + 700), Drop = 0;
        if (Fall > 0)
        {
            if (Fall < 420)
                Drop = -190 * (420 * 420 - Fall * Fall) / (420 * 420);
            else if (Fall < 680)
                Drop = -16 * FxSine[(Fall - 420) * 128 / 260] / 1024;
            Fx->HatShown = (Fall >= 680) ? 1025 : max(1, FxStep(Fall, 0, 240));
            Fx->HatDrop = (LONG)(((LONGLONG)Drop * Fx->Scale) / 65536);
            FxMarkPicture(Fx, 760 - 960, 90 - 540 - 200, 1200 - 960, 340 - 540);
        }
    }
    for (i = 0; i < 2; ++i)
    {
        LONG Start = FX_PAW_DONE + 350 + i * 250, Strength = FxStep(Time, Start, Start + 950);
        LONG Left = 1024 - min(max(Fx->Time - Start, 0), 1200) * 1024 / 1200, Drop;
        Left = Left * Left / 1024 * Left / 1024;
        Drop = (LONG)(((LONGLONG)Left * 18 * Fx->Scale) >> 26);
        if (Strength != Fx->Name[i] || Drop != Fx->NameDrop[i])
            FxMarkPicture(Fx, -400, 20, 400, 340);
        Fx->Name[i] = Strength;
        Fx->NameDrop[i] = Drop;
    }
    for (i = 0; i < (LONG)FX_STARS; ++i)
        FxMoveStar(Fx, i);
    for (i = 0; i < (LONG)FX_LINES; ++i)
    {
        PFX_STAR a = &Fx->Stars[FxLines[i].From], b = &Fx->Stars[FxLines[i].To];
        Old = Fx->Lines[i];
        Fx->Lines[i] = FxStep(Time, FxLines[i].Start, FxLines[i].Start + FX_LINE_TIME);
        if (Fx->Lines[i] != Old || (Fx->Lines[i] && (a->Trail || b->Trail)))
            FxMark(Fx, min(a->X, b->X) / 16 - FX_REACH, min(a->Y, b->Y) / 16 - FX_REACH, max(a->X, b->X) / 16 + FX_REACH + 1, max(a->Y, b->Y) / 16 + FX_REACH + 1);
    }
    for (i = 0; i < FX_PRINTS; ++i)
    {
        /* Light them one after another, also when the progress jumps */
        if (!Fx->PrintTime[i] && i < (LONG)Lit && Time > 700 && (i == 0 || (Fx->PrintTime[i - 1] && Time >= Fx->PrintTime[i - 1] + 70)))
            Fx->PrintTime[i] = Time;
        if (Fx->PrintTime[i] && Time < Fx->PrintTime[i] + 1000)
            FxMarkPicture(Fx, (2 * i + 1 - FX_PRINTS) * 31 - 46, 265, (2 * i + 1 - FX_PRINTS) * 31 + 46, 380);
    }
    if (Fading)
        RtlFillMemory(Fx->Dirty, Tiles, 1);
    else if (Time < 2300)
        FxMarkPicture(Fx, -540, 265, 540, 500); /* The prints and the credits fade in */

    /* First what changed, then the sky, for as long as there is time */
    for (i = 0; i < Tiles; ++i)
    {
        /* Rows of the finale are mixed, so that a slow computer doesn't show a moving edge */
        if (Fx->Dirty[i])
            FxDrawTile(Fx, i % Fx->TilesX, i / Fx->TilesX);
    }
    for (i = 0; i < Tiles && !Fading && KeepGoing(); ++i)
    {
        /* Tiles that aren't a multiple of 37 are all visited once in a round */
        Fx->NextSky = (Fx->NextSky + 37) % Tiles;
        if (--Fx->SkyLeft == 0) i = Tiles; /* The next round starts with the next frame */
        FxDrawTile(Fx, Fx->NextSky % Fx->TilesX, Fx->NextSky / Fx->TilesX);
    }
    return (Since < FX_OUT_END);
}

/* Whether the paw and the name had their moment, so that the finale may start */
BOOLEAN
FxReady(FX_CONTEXT* Fx, ULONG Time)
{
    return (Time > FX_PAW_DONE + 1700) && Fx->PrintTime[FX_PRINTS - 1] && (Time > Fx->PrintTime[FX_PRINTS - 1] + 300);
}
