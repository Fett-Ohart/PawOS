/*
 * PROJECT:     FreeLoader UEFI Support
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What people see before the boot animation: a paw that fills up, and sharp text
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * Everything is drawn from outlines at the screen's own size, on black, because
 * the kernel's animation (ntoskrnl/inbv/bootfx.c) fades in from black and builds
 * its big paw around the same spot. The shape and the font come from
 * media/pawos/boot/make_start.py. Whole numbers only: no floating point here.
 */

#include <uefildr.h>
#include "../vidfb.h"
#include "uefipaint.h"
#include "uefipaw.h"
#include "uefi_start_font.h"

#include <ft2build.h>
#include FT_FREETYPE_H

extern EFI_SYSTEM_TABLE* GlobalSystemTable;

#define PAW_MAX         400     /* Pixels. Enough for a screen of 4320 lines, if it has to be. */
#define PAW_LINES       8       /* Looks at each pixel line this many times */
#define PAW_CROSSINGS   16
#define HINT_Y          1000
#define TEXT_WIDTH      2048
#define TEXT_HEIGHT     192

static ULONG ScreenWidth, ScreenHeight;
static ULONG Scale;             /* Pixels per step of a 1920x1080 screen, 1/1024 */
static UCHAR PawMask[PAW_MAX * PAW_MAX];
static ULONG PawMaskWidth, PawMaskHeight;
static ULONG PawFill, PawWait;
static BOOLEAN PawVisible, HintVisible;
static UCHAR TextLine[TEXT_HEIGHT][TEXT_WIDTH];
static ULONG PixelLine[TEXT_WIDTH];
static FT_Library TextLibrary;
static FT_Face TextFace;

/* One color on black, at a part of its strength (0..255) */
static ULONG
Shade(ULONG Color, ULONG Strength)
{
    return ((((Color >> 16) & 255) * Strength / 255) << 16) |
           ((((Color >> 8) & 255) * Strength / 255) << 8) |
           ((Color & 255) * Strength / 255);
}

/* From one color to another, Part is 0..256 */
static ULONG
Mix(ULONG From, ULONG To, ULONG Part)
{
    ULONG Color = 0, i;

    for (i = 0; i < 24; i += 8)
        Color |= ((((From >> i) & 255) * (256 - Part) + ((To >> i) & 255) * Part) >> 8) << i;
    return Color;
}

/* Fills the outlines. Returns the size in *Width and *Height, in pixels. */
static VOID
MakePaw(
    _Out_ UCHAR* Mask,
    _In_ ULONG MaxPixels,
    _In_ ULONG Height,
    _Out_ PULONG MaskWidth,
    _Out_ PULONG MaskHeight)
{
    static ULONG Sum[PAW_MAX + 1];
    LONG Cross[PAW_CROSSINGS];
    ULONG Width, x, y, Line, Shape;

    Height = min(max(Height, 8), MaxPixels);
    Width = Height * PAW_WIDTH / PAW_HEIGHT + 1;
    if (Width > MaxPixels)
    {
        Width = MaxPixels;
        Height = (Width - 1) * PAW_HEIGHT / PAW_WIDTH;
    }

    for (y = 0; y < Height; ++y)
    {
        RtlZeroMemory(Sum, sizeof(Sum));
        for (Line = 0; Line < PAW_LINES; ++Line)
        {
            /* This line in the outline's steps, never exactly on a point */
            LONG At = (LONG)(((2 * (y * PAW_LINES + Line) + 1) * PAW_HEIGHT * 8) / (Height * PAW_LINES)) | 1;
            const SHORT (*Points)[2] = PawPoints;

            for (Shape = 0; Shape < RTL_NUMBER_OF(PawShapes); Points += PawShapes[Shape++])
            {
                ULONG Count = 0, i, k;

                for (i = 0; i < PawShapes[Shape]; ++i)
                {
                    const SHORT* a = Points[i];
                    const SHORT* b = Points[(i + 1 == PawShapes[Shape]) ? 0 : i + 1];
                    LONG ay = a[1] * 16, by = b[1] * 16, X;

                    if ((ay < At) == (by < At) || Count == PAW_CROSSINGS)
                        continue;
                    /* 1/256 pixel */
                    X = a[0] * 256 + (LONG)((LONGLONG)(b[0] - a[0]) * 256 * (At - ay) / (by - ay));
                    X = (LONG)((LONGLONG)X * (Width - 1) / PAW_WIDTH);
                    for (k = Count++; k > 0 && Cross[k - 1] > X; --k)
                        Cross[k] = Cross[k - 1];
                    Cross[k] = X;
                }
                for (i = 0; i + 1 < Count; i += 2)
                {
                    LONG From = max(Cross[i], 0), To = min(Cross[i + 1], (LONG)Width * 256);

                    for (x = From / 256; (LONG)x * 256 < To; ++x)
                        Sum[x] += min(To, (LONG)(x + 1) * 256) - max(From, (LONG)x * 256);
                }
            }
        }
        for (x = 0; x < Width; ++x)
            Mask[y * Width + x] = (UCHAR)min(Sum[x] * 255 / (256 * PAW_LINES), 255);
    }
    *MaskWidth = Width;
    *MaskHeight = Height;
}

static VOID
DrawPaw(
    _In_ ULONG Strength) /* 0..256 */
{
    /* The same teal as the kernel's glass paw, and the violet of its unlit prints */
    const ULONG Upper = 0x8DF9E8, Lower = 0x1FA3B4, Dark = 0x3D3363, Calm = 0x5D4F90;
    ULONG Left = (ScreenWidth - PawMaskWidth) / 2;
    ULONG Top = UefiPaintY(405) - PawMaskHeight / 2;
    ULONG Edge = max(PawMaskHeight / 10, 1);
    ULONG Empty, x, y;
    LONG Water, Part;

    /* Breathes while it waits: 128 steps up, 128 down */
    Part = PawWait & 255;
    Part = (Part < 128) ? Part : 255 - Part;
    Part = Part * Part * (3 * 128 - 2 * Part) / (128 * 128 / 2); /* 0..256 */
    Empty = Mix(Dark, Calm, Part);

    /* Where the color starts, with a soft edge. Nothing at 0, all of it at 100. */
    Water = PawMaskHeight - (LONG)(PawFill * (PawMaskHeight + Edge) / 10000);

    for (y = 0; y < PawMaskHeight; ++y)
    {
        ULONG Color = Mix(Upper, Lower, y * 256 / PawMaskHeight);

        Part = ((LONG)y - Water) * 256 / (LONG)Edge;
        Color = Mix(Empty, Color, min(max(Part, 0), 256));
        Color = Mix(0, Color, Strength);
        for (x = 0; x < PawMaskWidth; ++x)
            PixelLine[x] = Shade(Color, PawMask[y * PawMaskWidth + x]);
        VidFbDrawPixels(Left, Top + y, PawMaskWidth, PixelLine);
    }
    UefiVideoSync();
}

ULONG
UefiPaintY(
    _In_ ULONG Y)
{
    /* Counted from the middle, so that it also fits on a screen of another shape */
    return (ULONG)((LONG)(ScreenHeight / 2) + ((LONG)Y - 540) * (LONG)Scale / 1024);
}

ULONG
UefiPaintSize(
    _In_ ULONG Size)
{
    return Size * Scale / 1024;
}

/* Call it when the screen has a (new) size. Everything after it is black. */
VOID
UefiPaintStart(VOID)
{
    ULONG Depth;

    VidFbGetDisplaySize(&ScreenWidth, &ScreenHeight, &Depth);
    /* As in the kernel's animation */
    Scale = min(ScreenWidth * 1024 / 1160, ScreenHeight * 1024 / 1080);
    MakePaw(PawMask, PAW_MAX, UefiPaintSize(170), &PawMaskWidth, &PawMaskHeight);
    PawVisible = FALSE;
}

/* Percent is 0..10000 */
VOID
UefiPaintPaw(
    _In_ ULONG Percent)
{
    if (HintVisible)
    {
        /* Too late for a key */
        HintVisible = FALSE;
        UefiPaintErase(UefiPaintY(HINT_Y) - UefiPaintSize(30), UefiPaintSize(60));
        UefiPaintCloseFont();
    }

    Percent = min(Percent, 10000);
    if (PawVisible && Percent == PawFill)
        return;
    PawFill = Percent;
    PawVisible = TRUE;
    DrawPaw(256);
}

/* Somebody may still press a key. Call it about 100 times a second. */
VOID
UefiPaintWaiting(VOID)
{
    if (++PawWait % 2 == 0)
        DrawPaw(256);
}

/* One small line while a key still does something */
VOID
UefiPaintHint(
    _In_ PCWSTR Text)
{
    if (HintVisible || !UefiPaintOpenFont())
        return;
    HintVisible = TRUE;
    UefiPaintCentered(UefiPaintY(HINT_Y), UefiPaintSize(25), 0x9A8FC4, Text);
}

/* The way into the animation, which starts black */
VOID
UefiPaintFadeOut(VOID)
{
    ULONG i;

    if (!PawVisible)
        return;
    for (i = 8; i-- > 0; )
    {
        DrawPaw(i * 32);
        GlobalSystemTable->BootServices->Stall(16000);
    }
    PawVisible = FALSE;
}

/* The small paw in front of a line. X and Y are its middle. */
VOID
UefiPaintMark(
    _In_ ULONG X,
    _In_ ULONG Y,
    _In_ ULONG Size,
    _In_ ULONG Color)
{
    static UCHAR Mask[64 * 64];
    ULONG Width, Height, i, k;

    MakePaw(Mask, 64, Size, &Width, &Height);
    for (k = 0; k < Height; ++k)
    {
        for (i = 0; i < Width; ++i)
            PixelLine[i] = Shade(Color, Mask[k * Width + i]);
        VidFbDrawPixels(X - Width / 2, Y - Height / 2 + k, Width, PixelLine);
    }
    UefiVideoSync();
}

BOOLEAN
UefiPaintOpenFont(VOID)
{
    if (TextFace)
        return TRUE;
    if (FT_Init_FreeType(&TextLibrary) != FT_Err_Ok)
        return FALSE;
    if (FT_New_Memory_Face(TextLibrary, uefi_start_font_data, uefi_start_font_data_SIZE, 0, &TextFace) != FT_Err_Ok)
    {
        UefiPaintCloseFont();
        return FALSE;
    }
    return TRUE;
}

VOID
UefiPaintCloseFont(VOID)
{
    if (TextLibrary)
        FT_Done_FreeType(TextLibrary);
    TextLibrary = NULL;
    TextFace = NULL;
}

/* Draws a line of text, Y is its middle. Returns how wide it is. Black only measures. */
ULONG
UefiPaintText(
    _In_ ULONG X,
    _In_ ULONG Y,
    _In_ ULONG Size,
    _In_ ULONG Color,
    _In_ PCWSTR Text)
{
    LONG Base, At = 0; /* 1/64 pixel */
    ULONG Height, Width, i, k;

    if (!TextFace || Size == 0 || FT_Set_Pixel_Sizes(TextFace, 0, Size) != FT_Err_Ok)
        return 0;

    Height = min(Size * 3 / 2, TEXT_HEIGHT);
    Base = Height / 2 + Size * 9 / 25; /* Half a capital letter below the middle */
    if (Color)
        RtlZeroMemory(TextLine, sizeof(TextLine));

    for (; *Text; ++Text)
    {
        FT_GlyphSlot Slot = TextFace->glyph;
        LONG Left, Top;

        /* Only plain English characters, in order (see make_start.py) */
        if (FT_Load_Glyph(TextFace, (*Text >= 0x20 && *Text < 0x7F) ? *Text - 0x1F : L'?' - 0x1F,
                          FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) != FT_Err_Ok)
            continue;
        if (Color && FT_Render_Glyph(Slot, FT_RENDER_MODE_NORMAL) == FT_Err_Ok &&
            Slot->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY)
        {
            Left = ((At + 32) >> 6) + Slot->bitmap_left;
            Top = Base - Slot->bitmap_top;
            for (k = 0; k < Slot->bitmap.rows; ++k)
            {
                if (Top + (LONG)k < 0 || Top + (LONG)k >= (LONG)Height)
                    continue;
                for (i = 0; i < Slot->bitmap.width; ++i)
                {
                    LONG Column = Left + (LONG)i;
                    UCHAR Ink = Slot->bitmap.buffer[k * Slot->bitmap.pitch + i];

                    if (Column >= 0 && Column < TEXT_WIDTH && Ink > TextLine[Top + k][Column])
                        TextLine[Top + k][Column] = Ink;
                }
            }
        }
        At += Slot->advance.x;
    }

    Width = min((ULONG)((At + 63) >> 6) + 1, TEXT_WIDTH);
    if (Color)
    {
        for (k = 0; k < Height; ++k)
        {
            for (i = 0; i < Width; ++i)
                PixelLine[i] = Shade(Color, TextLine[k][i]);
            VidFbDrawPixels(X, Y - Height / 2 + k, Width, PixelLine);
        }
        UefiVideoSync();
    }
    return Width;
}

ULONG
UefiPaintCentered(
    _In_ ULONG Y,
    _In_ ULONG Size,
    _In_ ULONG Color,
    _In_ PCWSTR Text)
{
    ULONG Width = UefiPaintText(0, 0, Size, 0, Text);

    return UefiPaintText((ScreenWidth - min(Width, ScreenWidth)) / 2, Y, Size, Color, Text);
}

/* Makes a strip over the whole width black */
VOID
UefiPaintErase(
    _In_ ULONG Y,
    _In_ ULONG Height)
{
    VidFbFillBlack(Y, Height);
    UefiVideoSync();
}
