/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Page device: a printer driver that draws a sheet into a bitmap
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * Modern printers take plain pictures of pages, so there's no need for a
 * driver per printer. Every printer DC gets its own PDEV, whose surface is a
 * 32 bpp bitmap of the printable part of the sheet. gdi32 reads it back with
 * PAWPRINT_ESC_READPAGE at the end of every page.
 */

#include <win32k.h>
#include <pawprint.h>

#define NDEBUG
#include <debug.h>

#define DIRTY_DEFAULT (DIRTY_CHARSET | DIRTY_BACKGROUND | DIRTY_TEXT | DIRTY_LINE | DIRTY_FILL)

#define TAG_PRNPDEV 'pwaP'

/* Biggest bitmap we hold for one page: A3 at 600 dpi just fits */
#define PRN_MAX_PIXELS (72 * 1000 * 1000)

typedef struct _PRNPDEV
{
    HDEV hdev;
    HPALETTE hpal;
    HSURF hsurf;
    SIZEL szl;
} PRNPDEV, *PPRNPDEV;

static PLDEVOBJ gpldevPrinter;

/* Lengths when a program gives us a DEVMODE without our private part */
static const PAWPRINT_DEVMODE gDefaultPage =
{
    PAWPRINT_DEVMODE_MAGIC, sizeof(PAWPRINT_DEVMODE),
    21590, 27940, 423, 423, 423, 423, 300, TRUE
};

static
BOOL
PrnbInitCaps(
    _In_opt_ PDEVMODEW pdm,
    _Out_ PGDIINFO pgdi,
    _Out_ PDEVINFO pdi)
{
    PAWPRINT_DEVMODE Page = gDefaultPage;
    ULONG cx, cy, cxPhys, cyPhys, xOffs, yOffs, xEnd, yEnd, ulDpi;
    BOOL bLandscape = FALSE;

    if (pdm && pdm->dmSize >= sizeof(DEVMODEW))
    {
        if (pdm->dmDriverExtra >= sizeof(Page))
        {
            RtlCopyMemory(&Page, (PUCHAR)pdm + pdm->dmSize, sizeof(Page));
            if (Page.ulMagic != PAWPRINT_DEVMODE_MAGIC)
                Page = gDefaultPage;
        }

        bLandscape = ((pdm->dmFields & DM_ORIENTATION) &&
                      pdm->dmOrientation == DMORIENT_LANDSCAPE);
    }

    /* These come from user mode. 1/2 inch to 2 meters is plenty */
    ulDpi = Page.ulDpi;
    if (ulDpi < 72 || ulDpi > 1200 ||
        Page.ulPaperWidth < 1270 || Page.ulPaperWidth > 200000 ||
        Page.ulPaperHeight < 1270 || Page.ulPaperHeight > 200000 ||
        Page.ulMarginLeft > Page.ulPaperWidth / 4 ||
        Page.ulMarginRight > Page.ulPaperWidth / 4 ||
        Page.ulMarginTop > Page.ulPaperHeight / 4 ||
        Page.ulMarginBottom > Page.ulPaperHeight / 4)
    {
        return FALSE;
    }

    if (bLandscape)
    {
        /* The sheet is turned a quarter to the left: its right edge is up */
        cxPhys = PAWPRINT_HMM_TO_PELS(Page.ulPaperHeight, ulDpi);
        cyPhys = PAWPRINT_HMM_TO_PELS(Page.ulPaperWidth, ulDpi);
        xOffs = PAWPRINT_HMM_TO_PELS(Page.ulMarginTop, ulDpi);
        yOffs = PAWPRINT_HMM_TO_PELS(Page.ulMarginRight, ulDpi);
        xEnd = PAWPRINT_HMM_TO_PELS(Page.ulMarginBottom, ulDpi);
        yEnd = PAWPRINT_HMM_TO_PELS(Page.ulMarginLeft, ulDpi);
    }
    else
    {
        cxPhys = PAWPRINT_HMM_TO_PELS(Page.ulPaperWidth, ulDpi);
        cyPhys = PAWPRINT_HMM_TO_PELS(Page.ulPaperHeight, ulDpi);
        xOffs = PAWPRINT_HMM_TO_PELS(Page.ulMarginLeft, ulDpi);
        yOffs = PAWPRINT_HMM_TO_PELS(Page.ulMarginTop, ulDpi);
        xEnd = PAWPRINT_HMM_TO_PELS(Page.ulMarginRight, ulDpi);
        yEnd = PAWPRINT_HMM_TO_PELS(Page.ulMarginBottom, ulDpi);
    }

    cx = cxPhys - xOffs - xEnd;
    cy = cyPhys - yOffs - yEnd;
    if ((ULONGLONG)cx * cy > PRN_MAX_PIXELS)
        return FALSE;

    RtlZeroMemory(pgdi, sizeof(*pgdi));
    pgdi->ulVersion = GDI_DRIVER_VERSION;
    pgdi->ulTechnology = DT_RASPRINTER;
    pgdi->ulHorzSize = (cx * 254 / ulDpi + 5) / 10;
    pgdi->ulVertSize = (cy * 254 / ulDpi + 5) / 10;
    pgdi->ulHorzRes = cx;
    pgdi->ulVertRes = cy;
    pgdi->ulPanningHorzRes = cx;
    pgdi->ulPanningVertRes = cy;
    pgdi->cBitsPixel = 32;
    pgdi->cPlanes = 1;
    pgdi->ulNumColors = (ULONG)-1;
    pgdi->ulLogPixelsX = ulDpi;
    pgdi->ulLogPixelsY = ulDpi;
    pgdi->flTextCaps = TC_RA_ABLE;
    pgdi->ulDACRed = 8;
    pgdi->ulDACGreen = 8;
    pgdi->ulDACBlue = 8;
    pgdi->ulAspectX = ulDpi;
    pgdi->ulAspectY = ulDpi;
    pgdi->ulAspectXY = ulDpi * 1414 / 1000;
    /* Dashes keep the length they have on a 96 dpi screen */
    pgdi->xStyleStep = 1;
    pgdi->yStyleStep = 1;
    pgdi->denStyleStep = max(ulDpi / 32, 3);
    pgdi->ptlPhysOffset.x = xOffs;
    pgdi->ptlPhysOffset.y = yOffs;
    pgdi->szlPhysSize.cx = cxPhys;
    pgdi->szlPhysSize.cy = cyPhys;
    pgdi->ulBltAlignment = 1;
    pgdi->ulPrimaryOrder = PRIMARY_ORDER_CBA;
    pgdi->ulHTPatternSize = HT_PATSIZE_4x4_M;
    pgdi->ulHTOutputFormat = HT_FORMAT_32BPP;
    pgdi->flHTFlags = HT_FLAG_ADDITIVE_PRIMS;
    pgdi->flShadeBlend = SB_CONST_ALPHA | SB_PIXEL_ALPHA |
                         SB_GRAD_RECT | SB_GRAD_TRI;

    pdi->flGraphicsCaps = GCAPS_OPAQUERECT | GCAPS_ALTERNATEFILL |
                          GCAPS_WINDINGFILL;
    pdi->iDitherFormat = BMF_32BPP;

    return TRUE;
}

DHPDEV
APIENTRY
PrnEnablePDEV(
    _In_ PDEVMODEW pdm,
    _In_ LPWSTR pwszLogAddress,
    _In_ ULONG cPat,
    _In_reads_opt_(cPat) HSURF *phsurfPatterns,
    _In_ ULONG cjCaps,
    _Out_writes_bytes_(cjCaps) PULONG pdevcaps,
    _In_ ULONG cjDevInfo,
    _Out_writes_bytes_(cjDevInfo) PDEVINFO pdi,
    _In_ HDEV hdev,
    _In_ LPWSTR pwszDeviceName,
    _In_ HANDLE hDriver)
{
    PPRNPDEV pprn;

    if (cjCaps < sizeof(GDIINFO) || cjDevInfo < sizeof(DEVINFO))
        return NULL;

    if (!PrnbInitCaps(pdm, (PGDIINFO)pdevcaps, pdi))
    {
        DPRINT1("Unusable paper settings\n");
        return NULL;
    }

    pprn = EngAllocMem(FL_ZERO_MEMORY, sizeof(*pprn), TAG_PRNPDEV);
    if (!pprn)
        return NULL;

    pprn->hpal = EngCreatePalette(PAL_BITFIELDS, 0, NULL,
                                  0x00FF0000, 0x0000FF00, 0x000000FF);
    if (!pprn->hpal)
    {
        EngFreeMem(pprn);
        return NULL;
    }

    pdi->hpalDefault = pprn->hpal;
    pprn->szl.cx = ((PGDIINFO)pdevcaps)->ulHorzRes;
    pprn->szl.cy = ((PGDIINFO)pdevcaps)->ulVertRes;
    return (DHPDEV)pprn;
}

VOID
APIENTRY
PrnCompletePDEV(
    _In_ DHPDEV dhpdev,
    _In_ HDEV hdev)
{
    ((PPRNPDEV)dhpdev)->hdev = hdev;
}

VOID
APIENTRY
PrnDisablePDEV(
    _In_ DHPDEV dhpdev)
{
    PPRNPDEV pprn = (PPRNPDEV)dhpdev;

    EngDeletePalette(pprn->hpal);
    EngFreeMem(pprn);
}

HSURF
APIENTRY
PrnEnableSurface(
    _In_ DHPDEV dhpdev)
{
    PPRNPDEV pprn = (PPRNPDEV)dhpdev;

    pprn->hsurf = (HSURF)EngCreateBitmap(pprn->szl,
                                         pprn->szl.cx * 4,
                                         BMF_32BPP,
                                         BMF_TOPDOWN,
                                         NULL);
    if (!pprn->hsurf)
        return NULL;

    if (!EngAssociateSurface(pprn->hsurf, pprn->hdev, 0))
    {
        EngDeleteSurface(pprn->hsurf);
        pprn->hsurf = NULL;
    }

    return pprn->hsurf;
}

VOID
APIENTRY
PrnDisableSurface(
    _In_ DHPDEV dhpdev)
{
    PPRNPDEV pprn = (PPRNPDEV)dhpdev;

    EngDeleteSurface(pprn->hsurf);
    pprn->hsurf = NULL;
}

ULONG
APIENTRY
PrnEscape(
    _In_ SURFOBJ *pso,
    _In_ ULONG iEsc,
    _In_ ULONG cjIn,
    _In_reads_bytes_(cjIn) PVOID pvIn,
    _In_ ULONG cjOut,
    _Out_writes_bytes_(cjOut) PVOID pvOut)
{
    PPAWPRINT_READPAGE pRead = pvIn;
    PUCHAR pjSrc, pjDst;
    ULONG y;

    if (iEsc == QUERYESCSUPPORT)
        return (cjIn >= sizeof(ULONG) && *(PULONG)pvIn == PAWPRINT_ESC_READPAGE);

    if (iEsc != PAWPRINT_ESC_READPAGE)
        return 0;

    if (cjIn != sizeof(*pRead) || !pvOut ||
        pRead->x > (ULONG)pso->sizlBitmap.cx ||
        pRead->y > (ULONG)pso->sizlBitmap.cy ||
        pRead->cx > (ULONG)pso->sizlBitmap.cx - pRead->x ||
        pRead->cy > (ULONG)pso->sizlBitmap.cy - pRead->y ||
        (ULONGLONG)pRead->cx * pRead->cy * 4 > cjOut)
    {
        return 0;
    }

    pjSrc = (PUCHAR)pso->pvScan0 + (LONG_PTR)pRead->y * pso->lDelta + pRead->x * 4;
    pjDst = pvOut;
    for (y = 0; y < pRead->cy; y++)
    {
        RtlCopyMemory(pjDst, pjSrc, pRead->cx * 4);
        pjSrc += pso->lDelta;
        pjDst += pRead->cx * 4;
    }

    return 1;
}

static DRVFN gaPrnDrvFn[] =
{
    { INDEX_DrvEnablePDEV,     (PFN)PrnEnablePDEV     },
    { INDEX_DrvCompletePDEV,   (PFN)PrnCompletePDEV   },
    { INDEX_DrvDisablePDEV,    (PFN)PrnDisablePDEV    },
    { INDEX_DrvEnableSurface,  (PFN)PrnEnableSurface  },
    { INDEX_DrvDisableSurface, (PFN)PrnDisableSurface },
    { INDEX_DrvEscape,         (PFN)PrnEscape         },
};

static
BOOL
APIENTRY
PrnEnableDriver(
    _In_ ULONG iEngineVersion,
    _In_ ULONG cj,
    _Inout_bytecount_(cj) PDRVENABLEDATA pded)
{
    pded->iDriverVersion = DDI_DRIVER_VERSION_NT5;
    pded->c = RTL_NUMBER_OF(gaPrnDrvFn);
    pded->pdrvfn = gaPrnDrvFn;
    return TRUE;
}

/* Makes the PDEV for one printer DC. It never enters the list of displays */
PPDEVOBJ
NTAPI
PRNPDEV_Create(
    _In_opt_ PDEVMODEW pdm)
{
    PPDEVOBJ ppdev;
    PLDEVOBJ pldev, pldevOld;

    /* The first one loads the driver, which then stays for good */
    pldev = gpldevPrinter;
    if (!pldev)
    {
        pldev = LDEVOBJ_pLoadInternal(PrnEnableDriver, LDEV_DEVICE_PRINTER);
        if (!pldev)
            return NULL;

        pldevOld = InterlockedCompareExchangePointer((PVOID*)&gpldevPrinter,
                                                     pldev, NULL);
        if (pldevOld)
            pldev = pldevOld; /* Someone was faster. Ours is only a small table */
    }

    ppdev = PDEVOBJ_AllocPDEV();
    if (!ppdev)
        return NULL;

    LDEVOBJ_vReference(pldev);
    ppdev->pldev = pldev;
    ppdev->pfn = pldev->pfn;
    ppdev->flFlags = PDEV_PRINTER;

    /* No mouse pointer on paper */
    ppdev->Pointer.Exclude.right = -1;

    if (!PDEVOBJ_bEnablePDEV(ppdev, pdm, NULL))
    {
        PDEVOBJ_vRelease(ppdev);
        return NULL;
    }

    PDEVOBJ_vCompletePDEV(ppdev);
    return ppdev;
}

/* Fetches a clean sheet. The first page of a DC also allocates the bitmap,
 * so that DCs only made for measuring stay small. DC must be locked. */
BOOL
NTAPI
PRNPDEV_bStartPage(
    _Inout_ PDC pdc)
{
    PPDEVOBJ ppdev = pdc->ppdev;
    PSURFACE psurf;

    ASSERT(ppdev->flFlags & PDEV_PRINTER);

    EngAcquireSemaphore(ppdev->hsemDevLock);

    if (pdc->dclevel.pSurface == NULL)
    {
        psurf = PDEVOBJ_pSurface(ppdev);
        if (!psurf)
        {
            EngReleaseSemaphore(ppdev->hsemDevLock);
            EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }

        pdc->dclevel.pSurface = psurf;
        pdc->dctype = DCTYPE_DIRECT;
        pdc->fs |= DC_DIRTY_RAO;
        pdc->pdcattr->ulDirty_ |= DIRTY_DEFAULT;
    }

    psurf = pdc->dclevel.pSurface;
    RtlFillMemory(psurf->SurfObj.pvBits, psurf->SurfObj.cjBits, 0xFF);

    EngReleaseSemaphore(ppdev->hsemDevLock);
    return TRUE;
}

/* Changes paper size or direction between two pages. DC must be locked. */
BOOL
NTAPI
PRNPDEV_bReset(
    _Inout_ PDC pdc,
    _In_opt_ PDEVMODEW pdm)
{
    PPDEVOBJ ppdevNew, ppdevOld = pdc->ppdev;

    ASSERT(ppdevOld->flFlags & PDEV_PRINTER);

    ppdevNew = PRNPDEV_Create(pdm);
    if (!ppdevNew)
        return FALSE;

    /* The surface comes back with the next page */
    if (pdc->dclevel.pSurface)
    {
        SURFACE_ShareUnlockSurface(pdc->dclevel.pSurface);
        pdc->dclevel.pSurface = NULL;
    }
    pdc->dctype = DCTYPE_INFO;

    pdc->ppdev = ppdevNew;
    pdc->dhpdev = ppdevNew->dhpdev;
    pdc->hsem = ppdevNew->hsemDevLock;
    pdc->dclevel.sizl.cx = ppdevNew->gdiinfo.ulHorzRes;
    pdc->dclevel.sizl.cy = ppdevNew->gdiinfo.ulVertRes;
    pdc->erclWindow.left = 0;
    pdc->erclWindow.top = 0;
    pdc->erclWindow.right = pdc->dclevel.sizl.cx;
    pdc->erclWindow.bottom = pdc->dclevel.sizl.cy;
    pdc->pdcattr->szlVirtualDevicePixel.cx = ppdevNew->gdiinfo.ulHorzRes;
    pdc->pdcattr->szlVirtualDevicePixel.cy = ppdevNew->gdiinfo.ulVertRes;
    pdc->pdcattr->szlVirtualDeviceMm.cx = ppdevNew->gdiinfo.ulHorzSize;
    pdc->pdcattr->szlVirtualDeviceMm.cy = ppdevNew->gdiinfo.ulVertSize;

    if (pdc->prgnVis)
        REGION_Delete(pdc->prgnVis);
    pdc->prgnVis = IntSysCreateRectpRgn(0, 0,
                                        pdc->dclevel.sizl.cx,
                                        pdc->dclevel.sizl.cy);
    UpdateVisRgn(pdc);

    pdc->fs |= DC_DIRTY_RAO;
    pdc->pdcattr->ulDirty_ |= DIRTY_DEFAULT;

    PDEVOBJ_vRelease(ppdevOld);
    return TRUE;
}

/* EOF */
