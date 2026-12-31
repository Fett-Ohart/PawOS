/*
 * PROJECT:     PawOS display driver for plain framebuffers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Draws in normal memory and copies what changed to the screen
 * COPYRIGHT:   Copyright 2026 Ahmed Arif <arif193@gmail.com> (the hooks, from cdd/present.c)
 *              Copyright 2026 Rune Paw
 *
 * Real graphics memory is quick to write and very slow to read: about a hundred
 * megabytes per second. See-through things and moving windows read the screen a
 * lot, and a 4K screen has 33 megabytes. So GDI's engine draws into a copy in
 * normal memory (the shadow), and these hooks only learn which rectangle
 * changed and write it to the screen.
 */

#include "framebuf.h"

/* Copies a rectangle, or everything, from the shadow to the screen */
VOID
ShadowShow(
   PPDEV ppdev,
   const RECTL *prcl)
{
   LONG Left = 0, Top = 0, Right = ppdev->ScreenWidth, Bottom = ppdev->ScreenHeight, y;
   ULONG Bytes = ppdev->BitsPerPixel / 8;
   PUCHAR From, To;

   if (ppdev->ShadowPtr == NULL || ppdev->ScreenPtr == NULL)
      return;

   if (prcl != NULL)
   {
      Left = max(Left, prcl->left);
      Top = max(Top, prcl->top);
      Right = min(Right, prcl->right);
      Bottom = min(Bottom, prcl->bottom);
   }
   if (Left >= Right || Top >= Bottom)
      return;

   /* Whole lines of 64 bytes go to the graphics memory in one piece */
   Left = Left * Bytes & ~63;
   Right = min((Right * Bytes + 63) & ~63, ppdev->ScreenWidth * Bytes);

   From = (PUCHAR)ppdev->ShadowPtr + Top * ppdev->ShadowDelta + Left;
   To = (PUCHAR)ppdev->ScreenPtr + Top * (LONG)ppdev->ScreenDelta + Left;
   for (y = Top; y < Bottom; ++y)
   {
      RtlCopyMemory(To, From, Right - Left);
      From += ppdev->ShadowDelta;
      To += (LONG)ppdev->ScreenDelta;
   }
}

/* Present the target rectangle, narrowed by the clip bounding box if any. */
static VOID
ShadowShowTarget(
   SURFOBJ *psoTrg,
   const RECTL *prclTrg,
   CLIPOBJ *pco)
{
   PPDEV ppdev;
   RECTL rcl;

   if (psoTrg == NULL || psoTrg->dhpdev == NULL)
      return;

   ppdev = (PPDEV)psoTrg->dhpdev;
   if (psoTrg->pvScan0 != ppdev->ShadowPtr)
      return;

   if (prclTrg == NULL)
   {
      /* No usable bounds — present the whole screen. */
      ShadowShow(ppdev, NULL);
      return;
   }

   rcl = *prclTrg;
   if (rcl.right < rcl.left)
   {
      rcl.left = prclTrg->right;
      rcl.right = prclTrg->left;
   }
   if (rcl.bottom < rcl.top)
   {
      rcl.top = prclTrg->bottom;
      rcl.bottom = prclTrg->top;
   }

   if (pco != NULL && pco->iDComplexity != DC_TRIVIAL)
   {
      rcl.left = max(rcl.left, pco->rclBounds.left);
      rcl.top = max(rcl.top, pco->rclBounds.top);
      rcl.right = min(rcl.right, pco->rclBounds.right);
      rcl.bottom = min(rcl.bottom, pco->rclBounds.bottom);
   }

   ShadowShow(ppdev, &rcl);
}

/*
 * DrvBitBlt
 *
 * Punt the blit to the GDI engine, then present the touched rectangle.
 */
BOOL APIENTRY
DrvBitBlt(
   IN SURFOBJ *psoTrg,
   IN SURFOBJ *psoSrc,
   IN SURFOBJ *psoMask,
   IN CLIPOBJ *pco,
   IN XLATEOBJ *pxlo,
   IN RECTL *prclTrg,
   IN POINTL *pptlSrc,
   IN POINTL *pptlMask,
   IN BRUSHOBJ *pbo,
   IN POINTL *pptlBrush,
   IN ROP4 rop4)
{
   BOOL Result;

   Result = EngBitBlt(psoTrg, psoSrc, psoMask, pco, pxlo, prclTrg, pptlSrc, pptlMask, pbo, pptlBrush, rop4);
   if (Result)
      ShadowShowTarget(psoTrg, prclTrg, pco);

   return Result;
}

/*
 * DrvCopyBits
 *
 * Punt the copy to the GDI engine, then present the touched rectangle.
 */
BOOL APIENTRY
DrvCopyBits(
   IN SURFOBJ *psoDest,
   IN SURFOBJ *psoSrc,
   IN CLIPOBJ *pco,
   IN XLATEOBJ *pxlo,
   IN RECTL *prclDest,
   IN POINTL *pptlSrc)
{
   BOOL Result;

   Result = EngCopyBits(psoDest, psoSrc, pco, pxlo, prclDest, pptlSrc);
   if (Result)
      ShadowShowTarget(psoDest, prclDest, pco);

   return Result;
}

/*
 * DrvSynchronizeSurface
 *
 * GDI signals direct engine writes to the shadow with DSS_FLUSH_EVENT; present
 * the affected rectangle.
 */
VOID APIENTRY
DrvSynchronizeSurface(
   IN SURFOBJ *pso,
   IN RECTL *prcl,
   IN FLONG fl)
{
   if (!(fl & DSS_FLUSH_EVENT) || pso == NULL || pso->dhpdev == NULL)
      return;

   if (pso->pvScan0 != ((PPDEV)pso->dhpdev)->ShadowPtr)
      return;

   ShadowShow((PPDEV)pso->dhpdev, prcl);
}

/* Bounding box of a path in pixels (PATHOBJ bounds are 28.4 fixed point);
 * padded a pixel for pen width rounding. */
static VOID
ShadowPathBounds(
   PATHOBJ *ppo,
   RECTL *prcl)
{
   RECTFX rcfx;

   PATHOBJ_vGetBounds(ppo, &rcfx);
   prcl->left   = (rcfx.xLeft >> 4) - 1;
   prcl->top    = (rcfx.yTop >> 4) - 1;
   prcl->right  = ((rcfx.xRight + 15) >> 4) + 1;
   prcl->bottom = ((rcfx.yBottom + 15) >> 4) + 1;
}

/*
 * The remaining ways to draw. Each one is hooked for the same reason: nothing
 * may change the shadow without the screen hearing about it.
 */
BOOL APIENTRY
DrvTextOut(
   IN SURFOBJ *pso,
   IN STROBJ *pstro,
   IN FONTOBJ *pfo,
   IN CLIPOBJ *pco,
   IN RECTL *prclExtra,
   IN RECTL *prclOpaque,
   IN BRUSHOBJ *pboFore,
   IN BRUSHOBJ *pboOpaque,
   IN POINTL *pptlOrg,
   IN MIX mix)
{
   BOOL Result;

   Result = EngTextOut(pso, pstro, pfo, pco, prclExtra, prclOpaque,
                       pboFore, pboOpaque, pptlOrg, mix);
   if (Result)
   {
      RECTL rcl;

      if (pstro != NULL)
      {
         rcl = pstro->rclBkGround;
         if (prclOpaque != NULL)
         {
            rcl.left   = min(rcl.left, prclOpaque->left);
            rcl.top    = min(rcl.top, prclOpaque->top);
            rcl.right  = max(rcl.right, prclOpaque->right);
            rcl.bottom = max(rcl.bottom, prclOpaque->bottom);
         }
      }
      else if (prclOpaque != NULL)
      {
         rcl = *prclOpaque;
      }
      else if (pco != NULL)
      {
         rcl = pco->rclBounds;
      }
      else
      {
         ShadowShowTarget(pso, NULL, NULL);
         return Result;
      }

      ShadowShowTarget(pso, &rcl, pco);
   }

   return Result;
}

BOOL APIENTRY
DrvLineTo(
   IN SURFOBJ *pso,
   IN CLIPOBJ *pco,
   IN BRUSHOBJ *pbo,
   IN LONG x1,
   IN LONG y1,
   IN LONG x2,
   IN LONG y2,
   IN RECTL *prclBounds,
   IN MIX mix)
{
   BOOL Result;

   Result = EngLineTo(pso, pco, pbo, x1, y1, x2, y2, prclBounds, mix);
   if (Result)
      ShadowShowTarget(pso, prclBounds != NULL ? prclBounds :
                             (pco != NULL ? &pco->rclBounds : NULL), pco);

   return Result;
}

BOOL APIENTRY
DrvStrokePath(
   IN SURFOBJ *pso,
   IN PATHOBJ *ppo,
   IN CLIPOBJ *pco,
   IN XFORMOBJ *pxo,
   IN BRUSHOBJ *pbo,
   IN POINTL *pptlBrushOrg,
   IN LINEATTRS *plineattrs,
   IN MIX mix)
{
   BOOL Result;

   Result = EngStrokePath(pso, ppo, pco, pxo, pbo, pptlBrushOrg, plineattrs, mix);
   if (Result)
   {
      RECTL rcl;
      ShadowPathBounds(ppo, &rcl);
      ShadowShowTarget(pso, &rcl, pco);
   }

   return Result;
}

BOOL APIENTRY
DrvFillPath(
   IN SURFOBJ *pso,
   IN PATHOBJ *ppo,
   IN CLIPOBJ *pco,
   IN BRUSHOBJ *pbo,
   IN POINTL *pptlBrushOrg,
   IN MIX mix,
   IN FLONG flOptions)
{
   BOOL Result;

   Result = EngFillPath(pso, ppo, pco, pbo, pptlBrushOrg, mix, flOptions);
   if (Result)
   {
      RECTL rcl;
      ShadowPathBounds(ppo, &rcl);
      ShadowShowTarget(pso, &rcl, pco);
   }

   return Result;
}

BOOL APIENTRY
DrvStrokeAndFillPath(
   IN SURFOBJ *pso,
   IN PATHOBJ *ppo,
   IN CLIPOBJ *pco,
   IN XFORMOBJ *pxo,
   IN BRUSHOBJ *pboStroke,
   IN LINEATTRS *plineattrs,
   IN BRUSHOBJ *pboFill,
   IN POINTL *pptlBrushOrg,
   IN MIX mixFill,
   IN FLONG flOptions)
{
   BOOL Result;

   Result = EngStrokeAndFillPath(pso, ppo, pco, pxo, pboStroke, plineattrs,
                                 pboFill, pptlBrushOrg, mixFill, flOptions);
   if (Result)
   {
      RECTL rcl;
      ShadowPathBounds(ppo, &rcl);
      ShadowShowTarget(pso, &rcl, pco);
   }

   return Result;
}

BOOL APIENTRY
DrvStretchBlt(
   IN SURFOBJ *psoDest,
   IN SURFOBJ *psoSrc,
   IN SURFOBJ *psoMask,
   IN CLIPOBJ *pco,
   IN XLATEOBJ *pxlo,
   IN COLORADJUSTMENT *pca,
   IN POINTL *pptlHTOrg,
   IN RECTL *prclDest,
   IN RECTL *prclSrc,
   IN POINTL *pptlMask,
   IN ULONG iMode)
{
   BOOL Result;

   Result = EngStretchBlt(psoDest, psoSrc, psoMask, pco, pxlo, pca, pptlHTOrg,
                          prclDest, prclSrc, pptlMask, iMode);
   if (Result)
      ShadowShowTarget(psoDest, prclDest, pco);

   return Result;
}

BOOL APIENTRY
DrvAlphaBlend(
   IN SURFOBJ *psoDest,
   IN SURFOBJ *psoSrc,
   IN CLIPOBJ *pco,
   IN XLATEOBJ *pxlo,
   IN RECTL *prclDest,
   IN RECTL *prclSrc,
   IN BLENDOBJ *pBlendObj)
{
   BOOL Result;

   Result = EngAlphaBlend(psoDest, psoSrc, pco, pxlo, prclDest, prclSrc, pBlendObj);
   if (Result)
      ShadowShowTarget(psoDest, prclDest, pco);

   return Result;
}

BOOL APIENTRY
DrvTransparentBlt(
   IN SURFOBJ *psoDst,
   IN SURFOBJ *psoSrc,
   IN CLIPOBJ *pco,
   IN XLATEOBJ *pxlo,
   IN RECTL *prclDst,
   IN RECTL *prclSrc,
   IN ULONG iTransColor,
   IN ULONG ulReserved)
{
   BOOL Result;

   Result = EngTransparentBlt(psoDst, psoSrc, pco, pxlo, prclDst, prclSrc,
                              iTransColor, ulReserved);
   if (Result)
      ShadowShowTarget(psoDst, prclDst, pco);

   return Result;
}

BOOL APIENTRY
DrvGradientFill(
   IN SURFOBJ *psoDest,
   IN CLIPOBJ *pco,
   IN XLATEOBJ *pxlo,
   IN TRIVERTEX *pVertex,
   IN ULONG nVertex,
   IN PVOID pMesh,
   IN ULONG nMesh,
   IN RECTL *prclExtents,
   IN POINTL *pptlDitherOrg,
   IN ULONG ulMode)
{
   BOOL Result;

   Result = EngGradientFill(psoDest, pco, pxlo, pVertex, nVertex, pMesh, nMesh,
                            prclExtents, pptlDitherOrg, ulMode);
   if (Result)
      ShadowShowTarget(psoDest, prclExtents, pco);

   return Result;
}
