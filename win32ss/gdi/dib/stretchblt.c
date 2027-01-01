/*
 * PROJECT:         ReactOS Win32k subsystem
 * LICENSE:         See COPYING in the top level directory
 * FILE:            win32ss/gdi/dib/stretchblt.c
 * PURPOSE:         StretchBlt implementation suitable for all bit depths
 * PROGRAMMERS:     Magnus Olsen
 *                  Evgeniy Boltik
 *                  Gregor Schneider
 *                  Doug Lyons
 */

#include <win32k.h>

#define NDEBUG
#include <debug.h>

/*
 * The common case without asking a function for every single pixel: 32 bits on
 * both sides, a plain copy, nothing mirrored, all of the source inside its
 * bitmap. Gives the same picture as the long way below.
 */
static VOID
DIB_32BPP_StretchCopy(SURFOBJ *DestSurf, SURFOBJ *SourceSurf,
                      const RECTL *DestRect, const RECTL *SourceRect,
                      BOOLEAN Average)
{
  LONG DstWidth = DestRect->right - DestRect->left;
  LONG DstHeight = DestRect->bottom - DestRect->top;
  LONG SrcWidth = SourceRect->right - SourceRect->left;
  LONG SrcHeight = SourceRect->bottom - SourceRect->top;
  LONG StepX = SrcWidth / DstWidth, RestX = SrcWidth % DstWidth;
  LONG x, y, sx, sy, NextX, NextY, EndX, EndY, Rest, SrcX, SrcY, LastY = -1;
  PUCHAR SrcBits = (PUCHAR)SourceSurf->pvScan0 + SourceRect->left * 4;
  PULONG Dst, LastDst = NULL;

  for (y = 0; y < DstHeight; y++)
  {
    Dst = (PULONG)((PUCHAR)DestSurf->pvScan0 + (DestRect->top + y) * DestSurf->lDelta) + DestRect->left;
    sy = y * SrcHeight / DstHeight;
    sx = 0;
    Rest = 0;

    if (!Average)
    {
      const ULONG *Src = (const ULONG *)(SrcBits + (SourceRect->top + sy) * SourceSurf->lDelta);

      if (sy == LastY)
      {
        /* A bigger picture repeats its lines */
        RtlCopyMemory(Dst, LastDst, DstWidth * sizeof(ULONG));
        continue;
      }
      LastY = sy;
      LastDst = Dst;

      for (x = 0; x < DstWidth; x++)
      {
        Dst[x] = Src[sx];
        sx += StepX;
        Rest += RestX;
        if (Rest >= DstWidth)
        {
          Rest -= DstWidth;
          sx++;
        }
      }
      continue;
    }

    NextY = (y + 1) * SrcHeight / DstHeight;
    EndY = max(NextY, sy + 1);
    for (x = 0; x < DstWidth; x++, sx = NextX)
    {
      ULONGLONG Sum02 = 0, Sum13 = 0;
      ULONG Count, Half;

      NextX = sx + StepX;
      Rest += RestX;
      if (Rest >= DstWidth)
      {
        Rest -= DstWidth;
        NextX++;
      }
      EndX = max(NextX, sx + 1);
      Count = (EndX - sx) * (EndY - sy);
      Half = Count / 2;

      for (SrcY = sy; SrcY < EndY; SrcY++)
      {
        const ULONG *Src = (const ULONG *)(SrcBits + (SourceRect->top + SrcY) * SourceSurf->lDelta);

        for (SrcX = sx; SrcX < EndX; SrcX++)
        {
          ULONG Pixel = Src[SrcX];

          Sum02 += (Pixel & 0xFF) | ((ULONGLONG)(Pixel & 0xFF0000) << 16);
          Sum13 += ((Pixel >> 8) & 0xFF) | ((ULONGLONG)(Pixel >> 24) << 32);
        }
      }

      Dst[x] = (((ULONG)Sum02 + Half) / Count) |
               ((((ULONG)Sum13 + Half) / Count) << 8) |
               ((((ULONG)(Sum02 >> 32) + Half) / Count) << 16) |
               ((((ULONG)(Sum13 >> 32) + Half) / Count) << 24);
    }
  }
}

BOOLEAN DIB_XXBPP_StretchBlt(SURFOBJ *DestSurf, SURFOBJ *SourceSurf, SURFOBJ *MaskSurf,
                            SURFOBJ *PatternSurface,
                            RECTL *DestRect, RECTL *SourceRect,
                            POINTL *MaskOrigin, BRUSHOBJ *Brush,
                            POINTL *BrushOrigin, XLATEOBJ *ColorTranslation,
                            ULONG Mode,
                            ROP4 ROP)
{
  LONG sx = 0;
  LONG sy = 0;
  LONG DesX;
  LONG DesY;

  LONG DstHeight;
  LONG DstWidth;
  LONG SrcHeight;
  LONG SrcWidth;
  LONG MaskCy;
  LONG SourceCy;

  ULONG Color;
  ULONG Dest, Source = 0, Pattern = 0;
  ULONG xxBPPMask;
  BOOLEAN CanDraw;

  PFN_DIB_GetPixel fnSource_GetPixel = NULL;
  PFN_DIB_GetPixel fnDest_GetPixel = NULL;
  PFN_DIB_PutPixel fnDest_PutPixel = NULL;
  PFN_DIB_GetPixel fnPattern_GetPixel = NULL;
  PFN_DIB_GetPixel fnMask_GetPixel = NULL;

  LONG PatternX = 0, PatternY = 0;

  BOOL UsesSource = ROP4_USES_SOURCE(ROP);
  BOOL UsesPattern = ROP4_USES_PATTERN(ROP);
  BOOLEAN bTopToBottom, bLeftToRight;

  ASSERT(IS_VALID_ROP4(ROP));

  fnDest_GetPixel = DibFunctionsForBitmapFormat[DestSurf->iBitmapFormat].DIB_GetPixel;
  fnDest_PutPixel = DibFunctionsForBitmapFormat[DestSurf->iBitmapFormat].DIB_PutPixel;

  DPRINT("Dest BPP: %u, DestRect: (%d,%d)-(%d,%d)\n",
    BitsPerFormat(DestSurf->iBitmapFormat), DestRect->left, DestRect->top, DestRect->right, DestRect->bottom);

  DstHeight = DestRect->bottom - DestRect->top;
  DstWidth = DestRect->right - DestRect->left;
  SrcHeight = SourceRect->bottom - SourceRect->top;
  SrcWidth = SourceRect->right - SourceRect->left;

  /* Here we do the tests and set our conditions */
  if (((SrcWidth < 0) && (DstWidth < 0)) || ((SrcWidth >= 0) && (DstWidth >= 0)))
    bLeftToRight = FALSE;
  else
    bLeftToRight = TRUE;

  if (((SrcHeight < 0) && (DstHeight < 0)) || ((SrcHeight >= 0) && (DstHeight >= 0)))
    bTopToBottom = FALSE;
  else
    bTopToBottom = TRUE;

  /* Make Well Ordered to start */
  RECTL_vMakeWellOrdered(DestRect);

  if (UsesSource)
  {
    SourceCy = SourceSurf->sizlBitmap.cy;
    fnSource_GetPixel = DibFunctionsForBitmapFormat[SourceSurf->iBitmapFormat].DIB_GetPixel;
    DPRINT("Source BPP: %u, SourceRect: (%d,%d)-(%d,%d)\n",
      BitsPerFormat(SourceSurf->iBitmapFormat), SourceRect->left, SourceRect->top, SourceRect->right, SourceRect->bottom);
  }

  if (MaskSurf)
  {
    DPRINT("MaskSurf is not NULL.\n");
    fnMask_GetPixel = DibFunctionsForBitmapFormat[MaskSurf->iBitmapFormat].DIB_GetPixel;
    MaskCy = MaskSurf->sizlBitmap.cy;
  }

  DstHeight = DestRect->bottom - DestRect->top;
  DstWidth = DestRect->right - DestRect->left;
  SrcHeight = SourceRect->bottom - SourceRect->top;
  SrcWidth = SourceRect->right - SourceRect->left;

  /* FIXME: MaskOrigin? */

  switch(DestSurf->iBitmapFormat)
  {
  case BMF_1BPP: xxBPPMask = 0x1; break;
  case BMF_4BPP: xxBPPMask = 0xF; break;
  case BMF_8BPP: xxBPPMask = 0xFF; break;
  case BMF_16BPP: xxBPPMask = 0xFFFF; break;
  case BMF_24BPP: xxBPPMask = 0xFFFFFF; break;
  default:
    xxBPPMask = 0xFFFFFFFF;
  }
  DPRINT("xxBPPMask is 0x%x.\n", xxBPPMask);

  if (UsesPattern)
  {
    DPRINT("UsesPattern is not NULL.\n");
    if (PatternSurface)
    {
      PatternY = (DestRect->top - BrushOrigin->y) % PatternSurface->sizlBitmap.cy;
      if (PatternY < 0)
      {
        PatternY += PatternSurface->sizlBitmap.cy;
      }
      fnPattern_GetPixel = DibFunctionsForBitmapFormat[PatternSurface->iBitmapFormat].DIB_GetPixel;
    }
    else
    {
      if (Brush)
        Pattern = Brush->iSolidColor;
    }
  }

  if (PatternSurface)
  {
    DPRINT("PatternSurface is not NULL.\n");
  }

  DPRINT("bLeftToRight is '%d' and bTopToBottom is '%d'.\n", bLeftToRight, bTopToBottom);

  if (UsesSource && !UsesPattern && !MaskSurf &&
      ((ROP & 0xFF) == R3_OPINDEX_SRCCOPY) &&
      DestSurf->iBitmapFormat == BMF_32BPP && SourceSurf->iBitmapFormat == BMF_32BPP &&
      (ColorTranslation == NULL || (ColorTranslation->flXlate & XO_TRIVIAL)) &&
      SourceSurf->pvScan0 != DestSurf->pvScan0 &&
      !bLeftToRight && !bTopToBottom &&
      DstWidth > 0 && DstHeight > 0 && SrcWidth > 0 && SrcHeight > 0 &&
      SourceRect->left >= 0 && SourceRect->top >= 0 &&
      SourceRect->right <= SourceSurf->sizlBitmap.cx && SourceRect->bottom <= SourceCy &&
      (((Mode != BLACKONWHITE) && (Mode != WHITEONBLACK)) || (SrcWidth <= DstWidth && SrcHeight <= DstHeight)))
  {
    DIB_32BPP_StretchCopy(DestSurf, SourceSurf, DestRect, SourceRect,
                          (Mode == HALFTONE) && (SrcWidth > DstWidth || SrcHeight > DstHeight));
    return TRUE;
  }

  for (DesY = DestRect->top; DesY < DestRect->bottom; DesY++)
  {
    if (PatternSurface)
    {
      PatternX = (DestRect->left - BrushOrigin->x) % PatternSurface->sizlBitmap.cx;
      if (PatternX < 0)
      {
        PatternX += PatternSurface->sizlBitmap.cx;
      }
    }
    if (UsesSource)
    {
      if (bTopToBottom)
      {
        sy = SourceRect->bottom-(DesY - DestRect->top) * SrcHeight / DstHeight;  // flips about the x-axis
      }
      else
      {
        sy = SourceRect->top+(DesY - DestRect->top) * SrcHeight / DstHeight;
      }
    }

    for (DesX = DestRect->left; DesX < DestRect->right; DesX++)
    {
      CanDraw = TRUE;

      if (fnMask_GetPixel)
      {
        if (bLeftToRight)
        {
          sx = SourceRect->right - (DesX - DestRect->left) * SrcWidth / DstWidth;  // flips about the y-axis
        }
        else
        {
          sx = SourceRect->left+(DesX - DestRect->left) * SrcWidth / DstWidth;
        }
        if (sx < 0 || sy < 0 ||
          MaskSurf->sizlBitmap.cx <= sx || MaskCy <= sy ||
          fnMask_GetPixel(MaskSurf, sx, sy) != 0)
        {
          CanDraw = FALSE;
        }
      }

      if (UsesSource && CanDraw)
      {
        if (bLeftToRight)
        {
          sx = SourceRect->right-(DesX - DestRect->left) * SrcWidth / DstWidth;  // flips about the y-axis
        }
        else
        {
          sx = SourceRect->left + (DesX - DestRect->left) * SrcWidth / DstWidth;
        }
        if (sx >= 0 && sy >= 0 &&
          SourceSurf->sizlBitmap.cx > sx && SourceCy > sy)
        {
          if (((Mode == BLACKONWHITE) || (Mode == WHITEONBLACK)) &&
              ((ROP & 0xFF) == R3_OPINDEX_SRCCOPY) &&
              !bLeftToRight && !bTopToBottom &&
              (DstWidth == 1) && (DstHeight == 1) &&
              !(SourceSurf->fjBitmap & BMF_TOPDOWN) &&
              (SrcWidth > DstWidth) && (SrcHeight > DstHeight))
          {
            LONG SrcX1, SrcX2, SrcY1, SrcY2, SrcX, SrcY;

            SrcX1 = SourceRect->left;
            SrcX2 = SourceRect->right - 1;
            SrcY1 = SourceRect->top;
            SrcY2 = SourceRect->bottom - 1;

            Source = XLATEOBJ_iXlate(ColorTranslation, fnSource_GetPixel(SourceSurf, sx, sy));
            for (SrcY = SrcY1; SrcY <= SrcY2; SrcY++)
            {
              if (SrcY < 0 || SourceCy <= SrcY)
                continue;

              for (SrcX = SrcX1; SrcX <= SrcX2; SrcX++)
              {
                ULONG Pixel;

                if (SrcX < 0 || SourceSurf->sizlBitmap.cx <= SrcX)
                  continue;

                Pixel = XLATEOBJ_iXlate(ColorTranslation, fnSource_GetPixel(SourceSurf, SrcX, SrcY));
                if (Mode == BLACKONWHITE)
                  Source &= Pixel;
                else
                  Source |= Pixel;
              }
            }
          }
          else if (((Mode == BLACKONWHITE) || (Mode == WHITEONBLACK)) &&
              ((ROP & 0xFF) == R3_OPINDEX_SRCCOPY) &&
              !bLeftToRight && !bTopToBottom &&
              (SrcWidth > DstWidth))
          {
            LONG SrcX1, SrcX2, SrcX;

            SrcX1 = SourceRect->left + (DesX - DestRect->left) * SrcWidth / DstWidth;
            SrcX2 = SourceRect->left + (DesX + 1 - DestRect->left) * SrcWidth / DstWidth - 1;
            if (DstWidth == 1)
              SrcX2--;

            Source = XLATEOBJ_iXlate(ColorTranslation, fnSource_GetPixel(SourceSurf, sx, sy));
            for (SrcX = SrcX1; SrcX <= SrcX2; SrcX++)
            {
              ULONG Pixel;

              if (SrcX < 0 || SourceSurf->sizlBitmap.cx <= SrcX)
                continue;

              Pixel = XLATEOBJ_iXlate(ColorTranslation, fnSource_GetPixel(SourceSurf, SrcX, sy));
              if (Mode == BLACKONWHITE)
                Source &= Pixel;
              else
                Source |= Pixel;
            }
          }
          else if (((Mode == BLACKONWHITE) || (Mode == WHITEONBLACK)) &&
                   ((ROP & 0xFF) == R3_OPINDEX_SRCCOPY) &&
                   bLeftToRight && !bTopToBottom &&
                   (DstWidth == 1) &&
                   (SrcWidth > DstWidth))
          {
            LONG SrcX1, SrcX2, SrcX;

            SrcX1 = sx - SrcWidth + 1;
            SrcX2 = sx;

            Source = XLATEOBJ_iXlate(ColorTranslation, fnSource_GetPixel(SourceSurf, sx, sy));
            for (SrcX = SrcX1; SrcX <= SrcX2; SrcX++)
            {
              ULONG Pixel;

              if (SrcX < 0 || SourceSurf->sizlBitmap.cx <= SrcX)
                continue;

              Pixel = XLATEOBJ_iXlate(ColorTranslation, fnSource_GetPixel(SourceSurf, SrcX, sy));
              if (Mode == BLACKONWHITE)
                Source &= Pixel;
              else
                Source |= Pixel;
            }
          }
          else if ((Mode == HALFTONE) &&
                   ((ROP & 0xFF) == R3_OPINDEX_SRCCOPY) &&
                   (xxBPPMask >= 0xFFFFFF) &&
                   !bLeftToRight && !bTopToBottom &&
                   ((SrcWidth > DstWidth) || (SrcHeight > DstHeight)))
          {
            /* A smaller picture: the average of all pixels that end up in this
             * one. Every format with 24 or 32 bits has one byte per colour. */
            LONG SrcX2, SrcY2, SrcX, SrcY;
            ULONG Pixel, Count = 0, Sum[4] = { 0, 0, 0, 0 };

            SrcX2 = SourceRect->left + (DesX + 1 - DestRect->left) * SrcWidth / DstWidth;
            SrcY2 = SourceRect->top + (DesY + 1 - DestRect->top) * SrcHeight / DstHeight;
            SrcX2 = min(max(SrcX2, sx + 1), SourceSurf->sizlBitmap.cx);
            SrcY2 = min(max(SrcY2, sy + 1), SourceCy);

            for (SrcY = sy; SrcY < SrcY2; SrcY++)
            {
              for (SrcX = sx; SrcX < SrcX2; SrcX++)
              {
                Pixel = XLATEOBJ_iXlate(ColorTranslation, fnSource_GetPixel(SourceSurf, SrcX, SrcY));
                Sum[0] += Pixel & 0xFF;
                Sum[1] += (Pixel >> 8) & 0xFF;
                Sum[2] += (Pixel >> 16) & 0xFF;
                Sum[3] += Pixel >> 24;
                Count++;
              }
            }

            Source = ((Sum[0] + Count / 2) / Count) |
                     (((Sum[1] + Count / 2) / Count) << 8) |
                     (((Sum[2] + Count / 2) / Count) << 16) |
                     (((Sum[3] + Count / 2) / Count) << 24);
          }
          else
          {
            Source = XLATEOBJ_iXlate(ColorTranslation, fnSource_GetPixel(SourceSurf, sx, sy));
          }
        }
        else
        {
          Source = 0;
          CanDraw = ((ROP & 0xFF) != R3_OPINDEX_SRCCOPY);
        }
      }

      if (CanDraw)
      {
        if (UsesPattern && PatternSurface)
        {
          Pattern = fnPattern_GetPixel(PatternSurface, PatternX, PatternY);
          PatternX++;
          PatternX %= PatternSurface->sizlBitmap.cx;
        }

        Dest = fnDest_GetPixel(DestSurf, DesX, DesY);
        Color = DIB_DoRop(ROP, Dest, Source, Pattern) & xxBPPMask;

        fnDest_PutPixel(DestSurf, DesX, DesY, Color);
      }
    }

    if (PatternSurface)
    {
      PatternY++;
      PatternY %= PatternSurface->sizlBitmap.cy;
    }
  }

  return TRUE;
}

/* EOF */
