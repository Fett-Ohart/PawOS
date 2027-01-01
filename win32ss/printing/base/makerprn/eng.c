/*
 * PROJECT:     PawOS print system
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The drawing functions that a maker's printer driver asks for
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * The only thing ever drawn is a picture of the whole page, so there are no paths, fonts and patterns.
 */

#include "makerprn.h"

XLATEOBJ xloTrivial = { 0, XO_TRIVIAL, PAL_BGR, PAL_BGR, 0, NULL };

/* SURFACES ******************************************************************/

static ULONG
BitsOf(ULONG iFormat)
{
    switch (iFormat)
    {
        case BMF_1BPP: return 1;
        case BMF_4BPP: return 4;
        case BMF_8BPP: return 8;
        case BMF_16BPP: return 16;
        case BMF_24BPP: return 24;
        case BMF_32BPP: return 32;
    }
    return 0;
}

SURFOBJ * APIENTRY
HostLockSurface(HSURF hsurf)
{
    return hsurf ? &((HOSTSURF*)hsurf)->so : NULL;
}

static VOID APIENTRY HostUnlockSurface(SURFOBJ *pso) { }

HBITMAP APIENTRY
HostCreateBitmap(SIZEL sizl, LONG lWidth, ULONG iFormat, FLONG fl, PVOID pvBits)
{
    HOSTSURF *p;
    ULONG cBits = BitsOf(iFormat);
    ULONG_PTR cb;

    Trace("EngCreateBitmap(%ld x %ld, %ld, format %lu, %lx, %p)", sizl.cx, sizl.cy, lWidth, iFormat, fl, pvBits);
    if (!cBits || sizl.cx <= 0 || sizl.cy <= 0)
        return NULL;
    p = calloc(1, sizeof(*p));
    if (!p)
        return NULL;
    if (!pvBits || !lWidth)
        lWidth = ((sizl.cx * cBits + 31) >> 5) << 2;
    if (lWidth < 0) lWidth = -lWidth;
    cb = (ULONG_PTR)lWidth * sizl.cy;
    if (!pvBits)
    {
        pvBits = VirtualAlloc(NULL, cb, MEM_COMMIT, PAGE_READWRITE);
        if (!pvBits)
        {
            free(p);
            return NULL;
        }
        p->bOwnBits = TRUE;
    }
    p->so.hsurf = (HSURF)p;
    p->so.sizlBitmap = sizl;
    p->so.cjBits = (ULONG)cb;
    p->so.pvBits = pvBits;
    p->so.lDelta = (fl & BMF_TOPDOWN) ? lWidth : -lWidth;
    p->so.pvScan0 = (fl & BMF_TOPDOWN) ? pvBits : (PBYTE)pvBits + cb - lWidth;
    p->so.iBitmapFormat = iFormat;
    p->so.iType = STYPE_BITMAP;
    p->so.fjBitmap = (USHORT)(fl & BMF_TOPDOWN);
    return (HBITMAP)p;
}

static HSURF APIENTRY
HostCreateDeviceSurface(DHSURF dhsurf, SIZEL sizl, ULONG iFormat)
{
    HOSTSURF *p = calloc(1, sizeof(*p));

    Trace("EngCreateDeviceSurface(%ld x %ld, format %lu)", sizl.cx, sizl.cy, iFormat);
    if (!p)
        return NULL;
    p->so.dhsurf = dhsurf;
    p->so.hsurf = (HSURF)p;
    p->so.sizlBitmap = sizl;
    p->so.iBitmapFormat = iFormat;
    p->so.iType = STYPE_DEVICE;
    return p->so.hsurf;
}

static HBITMAP APIENTRY
HostCreateDeviceBitmap(DHSURF dhsurf, SIZEL sizl, ULONG iFormat)
{
    HSURF hsurf = HostCreateDeviceSurface(dhsurf, sizl, iFormat);

    if (hsurf) HostLockSurface(hsurf)->iType = STYPE_DEVBITMAP;
    return (HBITMAP)hsurf;
}

BOOL APIENTRY
HostDeleteSurface(HSURF hsurf)
{
    HOSTSURF *p = (HOSTSURF*)hsurf;

    if (p && p->bOwnBits)
        VirtualFree(p->so.pvBits, 0, MEM_RELEASE);
    free(p);
    return TRUE;
}

static BOOL APIENTRY
HostAssociateSurface(HSURF hsurf, HDEV hdev, FLONG flHooks)
{
    Trace("EngAssociateSurface(%lx)", flHooks);
    if (!hsurf) return FALSE;
    HostLockSurface(hsurf)->hdev = hdev;
    HostLockSurface(hsurf)->dhpdev = DriverDevice();
    ((HOSTSURF*)hsurf)->flHooks = flHooks;
    return TRUE;
}

static BOOL APIENTRY
HostMarkBandingSurface(HSURF hsurf)
{
    ((HOSTSURF*)hsurf)->bBanding = TRUE;
    return TRUE;
}

static BOOL APIENTRY HostCheckAbort(SURFOBJ *pso) { return FALSE; }

/* CLIPPING AND COLORS *******************************************************/

VOID
HostInitClip(HOSTCLIP *pClip, const RECTL *prcl)
{
    ZeroMemory(pClip, sizeof(*pClip));
    pClip->co.rclBounds = *prcl;
    pClip->co.iDComplexity = DC_RECT;
    pClip->co.iFComplexity = FC_RECT;
    pClip->co.iMode = TC_RECTANGLES;
}

static CLIPOBJ * APIENTRY
HostCreateClip(VOID)
{
    static const RECTL rcl = { 0, 0, 0x7FFFFFF, 0x7FFFFFF };
    HOSTCLIP *pClip = malloc(sizeof(*pClip));

    if (pClip)
    {
        HostInitClip(pClip, &rcl);
        pClip->co.iDComplexity = DC_TRIVIAL;
    }
    return pClip ? &pClip->co : NULL;
}

static VOID APIENTRY HostDeleteClip(CLIPOBJ *pco) { free(pco); }

static ULONG APIENTRY
HostClipStart(CLIPOBJ *pco, BOOL bAll, ULONG iType, ULONG iDirection, ULONG cLimit)
{
    CONTAINING_RECORD(pco, HOSTCLIP, co)->bDone = FALSE;
    return 1;
}

static BOOL APIENTRY
HostClipEnum(CLIPOBJ *pco, ULONG cj, ULONG *pul)
{
    HOSTCLIP *pClip = CONTAINING_RECORD(pco, HOSTCLIP, co);
    ENUMRECTS *per = (PVOID)pul;

    per->c = 0;
    if (!pClip->bDone && cj >= FIELD_OFFSET(ENUMRECTS, arcl) + sizeof(RECTL))
    {
        per->c = 1;
        per->arcl[0] = pco->rclBounds;
        pClip->bDone = TRUE;
    }
    return FALSE;
}

static PATHOBJ * APIENTRY HostClipPath(CLIPOBJ *pco) { return NULL; }

static ULONG APIENTRY
HostXlate(XLATEOBJ *pxlo, ULONG iColor)
{
    if (pxlo && (pxlo->flXlate & XO_TABLE) && pxlo->pulXlate && iColor < pxlo->cEntries)
        return pxlo->pulXlate[iColor];
    return iColor;
}

static ULONG APIENTRY HostGetPalette(XLATEOBJ *pxlo, ULONG iPal, ULONG cPal, ULONG *pPal) { return 0; }
static HANDLE APIENTRY HostGetColorTransform(XLATEOBJ *pxlo) { return NULL; }
static ULONG APIENTRY HostBrushColor(BRUSHOBJ *pbo) { return pbo->iSolidColor; }
static PVOID APIENTRY HostGetRbrush(BRUSHOBJ *pbo) { return pbo->pvRbrush; }
static PVOID APIENTRY HostAllocRbrush(BRUSHOBJ *pbo, ULONG cj) { return pbo->pvRbrush = calloc(1, cj); }

static HPALETTE APIENTRY
HostCreatePalette(ULONG iMode, ULONG cColors, ULONG *pul, FLONG flRed, FLONG flGreen, FLONG flBlue)
{
    Trace("EngCreatePalette(%lu, %lu colors)", iMode, cColors);
    return (HPALETTE)calloc(1, 16);
}

static BOOL APIENTRY HostDeletePalette(HPALETTE hpal) { free(hpal); return TRUE; }

VOID
HostDefaultColorAdjustment(COLORADJUSTMENT *pca)
{
    ZeroMemory(pca, sizeof(*pca));
    pca->caSize = sizeof(*pca);
    pca->caRedGamma = pca->caGreenGamma = pca->caBlueGamma = 10000;
    pca->caReferenceWhite = REFERENCE_WHITE_MAX;
}

/* PICTURES ******************************************************************/

/* A dot as 0x00RRGGBB */
static ULONG
GetDot(const SURFOBJ *pso, LONG x, LONG y)
{
    const BYTE *pj = (PBYTE)pso->pvScan0 + (SSIZE_T)y * pso->lDelta;

    switch (pso->iBitmapFormat)
    {
        case BMF_1BPP: return (pj[x >> 3] >> (7 - (x & 7))) & 1;
        case BMF_4BPP: return (pj[x >> 1] >> ((x & 1) ? 0 : 4)) & 15;
        case BMF_8BPP: return pj[x];
        case BMF_16BPP: return ((const USHORT*)pj)[x];
        case BMF_24BPP: pj += x * 3; return pj[0] | (pj[1] << 8) | (pj[2] << 16);
        case BMF_32BPP: return ((const ULONG*)pj)[x];
    }
    return 0;
}

static VOID
SetDot(SURFOBJ *pso, LONG x, LONG y, ULONG ul)
{
    BYTE *pj = (PBYTE)pso->pvScan0 + (SSIZE_T)y * pso->lDelta;

    switch (pso->iBitmapFormat)
    {
        case BMF_1BPP: pj[x >> 3] = (pj[x >> 3] & ~(0x80 >> (x & 7))) | ((ul & 1) << (7 - (x & 7))); break;
        case BMF_4BPP: pj[x >> 1] = (x & 1) ? (pj[x >> 1] & 0xF0) | (ul & 15) : (pj[x >> 1] & 15) | (ul << 4); break;
        case BMF_8BPP: pj[x] = (BYTE)ul; break;
        case BMF_16BPP: ((USHORT*)pj)[x] = (USHORT)ul; break;
        case BMF_24BPP: pj += x * 3; pj[0] = (BYTE)ul; pj[1] = (BYTE)(ul >> 8); pj[2] = (BYTE)(ul >> 16); break;
        case BMF_32BPP: ((ULONG*)pj)[x] = ul; break;
    }
}

static BOOL
CropToSurface(RECTL *prcl, const RECTL *prclDst, const SURFOBJ *pso, const CLIPOBJ *pco)
{
    prcl->left = max(prclDst->left, 0);
    prcl->top = max(prclDst->top, 0);
    prcl->right = min(prclDst->right, pso->sizlBitmap.cx);
    prcl->bottom = min(prclDst->bottom, pso->sizlBitmap.cy);
    if (pco && pco->iDComplexity != DC_TRIVIAL)
    {
        prcl->left = max(prcl->left, pco->rclBounds.left);
        prcl->top = max(prcl->top, pco->rclBounds.top);
        prcl->right = min(prcl->right, pco->rclBounds.right);
        prcl->bottom = min(prcl->bottom, pco->rclBounds.bottom);
    }
    return prcl->left < prcl->right && prcl->top < prcl->bottom;
}

/** Copies, larger or smaller where needed. Smaller takes the average, so that thin lines stay. */
BOOL APIENTRY
HostStretchBlt(SURFOBJ *psoDst, SURFOBJ *psoSrc, SURFOBJ *psoMask, CLIPOBJ *pco, XLATEOBJ *pxlo, COLORADJUSTMENT *pca,
               POINTL *pptlHTOrg, RECTL *prclDst, RECTL *prclSrc, POINTL *pptlMask, ULONG iMode)
{
    RECTL rcl;
    LONG x, y, sx, sy, sx1, sy1, cxDst = prclDst->right - prclDst->left, cyDst = prclDst->bottom - prclDst->top;
    LONG cxSrc = prclSrc->right - prclSrc->left, cySrc = prclSrc->bottom - prclSrc->top;
    BOOL bAverage = psoSrc->iBitmapFormat >= BMF_24BPP && (cxSrc > cxDst || cySrc > cyDst);
    BOOL bXlate = pxlo && (pxlo->flXlate & XO_TABLE);
    ULONG ul, r, g, b, c;

    Trace("EngStretchBlt(%ld,%ld %ldx%ld format %lu type %u <- %ld,%ld %ldx%ld format %lu)", prclDst->left,
          prclDst->top, cxDst, cyDst, psoDst->iBitmapFormat, psoDst->iType, prclSrc->left, prclSrc->top, cxSrc, cySrc,
          psoSrc->iBitmapFormat);
    if (!psoDst->pvScan0 || !psoSrc->pvScan0 || cxDst <= 0 || cyDst <= 0 || cxSrc <= 0 || cySrc <= 0)
        return FALSE;
    if (!CropToSurface(&rcl, prclDst, psoDst, pco))
        return TRUE;

    for (y = rcl.top; y < rcl.bottom; y++)
    {
        sy = prclSrc->top + (LONG)((LONGLONG)(y - prclDst->top) * cySrc / cyDst);
        sy1 = prclSrc->top + (LONG)((LONGLONG)(y + 1 - prclDst->top) * cySrc / cyDst);
        if (sy < 0 || sy >= psoSrc->sizlBitmap.cy) continue;
        sy1 = min(max(sy1, sy + 1), psoSrc->sizlBitmap.cy);
        if (cxSrc == cxDst && !bAverage && !bXlate && psoSrc->iBitmapFormat == psoDst->iBitmapFormat &&
            psoSrc->iBitmapFormat >= BMF_8BPP)
        {
            c = BitsOf(psoSrc->iBitmapFormat) / 8;
            sx = prclSrc->left + rcl.left - prclDst->left;
            if (sx < 0) return FALSE;
            memmove((PBYTE)psoDst->pvScan0 + (SSIZE_T)y * psoDst->lDelta + rcl.left * c,
                    (PBYTE)psoSrc->pvScan0 + (SSIZE_T)sy * psoSrc->lDelta + sx * c,
                    min(rcl.right - rcl.left, psoSrc->sizlBitmap.cx - sx) * c);
            continue;
        }
        for (x = rcl.left; x < rcl.right; x++)
        {
            sx = prclSrc->left + (LONG)((LONGLONG)(x - prclDst->left) * cxSrc / cxDst);
            if (sx < 0 || sx >= psoSrc->sizlBitmap.cx) continue;
            if (bAverage)
            {
                LONG i, j;
                sx1 = prclSrc->left + (LONG)((LONGLONG)(x + 1 - prclDst->left) * cxSrc / cxDst);
                sx1 = min(max(sx1, sx + 1), psoSrc->sizlBitmap.cx);
                r = g = b = c = 0;
                for (j = sy; j < sy1; j++)
                    for (i = sx; i < sx1; i++, c++)
                    {
                        ul = GetDot(psoSrc, i, j);
                        b += ul & 255;
                        g += (ul >> 8) & 255;
                        r += (ul >> 16) & 255;
                    }
                ul = (b / c) | ((g / c) << 8) | ((r / c) << 16);
            }
            else
            {
                ul = GetDot(psoSrc, sx, sy);
            }
            SetDot(psoDst, x, y, bXlate ? HostXlate(pxlo, ul) : ul);
        }
    }
    return TRUE;
}

BOOL APIENTRY
HostCopyBits(SURFOBJ *psoDst, SURFOBJ *psoSrc, CLIPOBJ *pco, XLATEOBJ *pxlo, RECTL *prclDst, POINTL *pptlSrc)
{
    RECTL rclSrc;

    rclSrc.left = pptlSrc->x;
    rclSrc.top = pptlSrc->y;
    rclSrc.right = rclSrc.left + prclDst->right - prclDst->left;
    rclSrc.bottom = rclSrc.top + prclDst->bottom - prclDst->top;
    return HostStretchBlt(psoDst, psoSrc, NULL, pco, pxlo, NULL, NULL, prclDst, &rclSrc, NULL, COLORONCOLOR);
}

static BOOL APIENTRY
HostEraseSurface(SURFOBJ *pso, RECTL *prcl, ULONG iColor)
{
    RECTL rcl;
    LONG x, y;

    if (!pso->pvScan0 || !CropToSurface(&rcl, prcl, pso, NULL))
        return FALSE;
    for (y = rcl.top; y < rcl.bottom; y++)
        for (x = rcl.left; x < rcl.right; x++)
            SetDot(pso, x, y, iColor);
    return TRUE;
}

static BOOL APIENTRY
HostBitBlt(SURFOBJ *psoDst, SURFOBJ *psoSrc, SURFOBJ *psoMask, CLIPOBJ *pco, XLATEOBJ *pxlo, RECTL *prclDst,
           POINTL *pptlSrc, POINTL *pptlMask, BRUSHOBJ *pbo, POINTL *pptlBrush, ROP4 rop4)
{
    RECTL rcl;

    Trace("EngBitBlt(rop %lx)", rop4);
    if (rop4 == 0xCCCC && psoSrc)
        return HostCopyBits(psoDst, psoSrc, pco, pxlo, prclDst, pptlSrc);
    if (!CropToSurface(&rcl, prclDst, psoDst, pco))
        return TRUE;
    if (rop4 == 0xFFFF)
        return HostEraseSurface(psoDst, &rcl, 0xFFFFFF);
    if (rop4 == 0)
        return HostEraseSurface(psoDst, &rcl, 0);
    if (rop4 == 0xF0F0 && pbo)
        return HostEraseSurface(psoDst, &rcl, pbo->iSolidColor);
    return FALSE;
}

static BOOL APIENTRY
HostStretchBltROP(SURFOBJ *psoDst, SURFOBJ *psoSrc, SURFOBJ *psoMask, CLIPOBJ *pco, XLATEOBJ *pxlo,
                  COLORADJUSTMENT *pca, POINTL *pptlHTOrg, RECTL *prclDst, RECTL *prclSrc, POINTL *pptlMask,
                  ULONG iMode, BRUSHOBJ *pbo, DWORD rop4)
{
    return rop4 == 0xCCCC &&
           HostStretchBlt(psoDst, psoSrc, NULL, pco, pxlo, pca, pptlHTOrg, prclDst, prclSrc, NULL, iMode);
}

/* Nobody draws these here */
static ULONG_PTR APIENTRY
HostNothing(VOID)
{
    Say("The driver wants to draw something that isn't there");
    return 0;
}

/* SMALL THINGS **************************************************************/

static VOID APIENTRY
HostGetCurrentCodePage(USHORT *pOem, USHORT *pAnsi)
{
    *pOem = (USHORT)GetOEMCP();
    *pAnsi = (USHORT)GetACP();
}

static VOID APIENTRY
HostQueryLocalTime(PENG_TIME_FIELDS ptf)
{
    SYSTEMTIME st;

    GetLocalTime(&st);
    ptf->usYear = st.wYear;
    ptf->usMonth = st.wMonth;
    ptf->usDay = st.wDay;
    ptf->usHour = st.wHour;
    ptf->usMinute = st.wMinute;
    ptf->usSecond = st.wSecond;
    ptf->usMilliseconds = st.wMilliseconds;
    ptf->usWeekday = st.wDayOfWeek;
}

const HOSTFN aEngFns[] =
{
    { "EngGetCurrentCodePage", (PROC)HostGetCurrentCodePage },
    { "EngQueryLocalTime", (PROC)HostQueryLocalTime },
    { "EngLockSurface", (PROC)HostLockSurface },
    { "EngUnlockSurface", (PROC)HostUnlockSurface },
    { "EngCreateBitmap", (PROC)HostCreateBitmap },
    { "EngCreateDeviceSurface", (PROC)HostCreateDeviceSurface },
    { "EngCreateDeviceBitmap", (PROC)HostCreateDeviceBitmap },
    { "EngDeleteSurface", (PROC)HostDeleteSurface },
    { "EngAssociateSurface", (PROC)HostAssociateSurface },
    { "EngMarkBandingSurface", (PROC)HostMarkBandingSurface },
    { "EngCheckAbort", (PROC)HostCheckAbort },
    { "EngCreateClip", (PROC)HostCreateClip },
    { "EngDeleteClip", (PROC)HostDeleteClip },
    { "CLIPOBJ_cEnumStart", (PROC)HostClipStart },
    { "CLIPOBJ_bEnum", (PROC)HostClipEnum },
    { "CLIPOBJ_ppoGetPath", (PROC)HostClipPath },
    { "XLATEOBJ_iXlate", (PROC)HostXlate },
    { "XLATEOBJ_cGetPalette", (PROC)HostGetPalette },
    { "XLATEOBJ_hGetColorTransform", (PROC)HostGetColorTransform },
    { "BRUSHOBJ_ulGetBrushColor", (PROC)HostBrushColor },
    { "BRUSHOBJ_pvGetRbrush", (PROC)HostGetRbrush },
    { "BRUSHOBJ_pvAllocRbrush", (PROC)HostAllocRbrush },
    { "BRUSHOBJ_hGetColorTransform", (PROC)HostGetColorTransform },
    { "EngCreatePalette", (PROC)HostCreatePalette },
    { "EngDeletePalette", (PROC)HostDeletePalette },
    { "EngStretchBlt", (PROC)HostStretchBlt },
    { "EngStretchBltROP", (PROC)HostStretchBltROP },
    { "EngCopyBits", (PROC)HostCopyBits },
    { "EngBitBlt", (PROC)HostBitBlt },
    { "EngEraseSurface", (PROC)HostEraseSurface },
    { "EngAlphaBlend", (PROC)HostNothing },
    { "EngTransparentBlt", (PROC)HostNothing },
    { "EngGradientFill", (PROC)HostNothing },
    { "EngPlgBlt", (PROC)HostNothing },
    { "EngPaint", (PROC)HostNothing },
    { "EngLineTo", (PROC)HostNothing },
    { "EngTextOut", (PROC)HostNothing },
    { "EngFillPath", (PROC)HostNothing },
    { "EngStrokePath", (PROC)HostNothing },
    { "EngStrokeAndFillPath", (PROC)HostNothing },
    { NULL, NULL }
};
