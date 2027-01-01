/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * FILE:        win32ss/gdi/eng/multidisp.c
 * PURPOSE:     Multi-Display driver: one desktop on several displays
 *
 * As soon as the desktop spans more than one display, the global PDEV is a
 * "meta" PDEV that belongs to this driver. Its surface is a plain bitmap in
 * memory which covers the whole virtual screen; everything is drawn there, the
 * mouse pointer included. Drawing only marks an area as dirty, and a thread
 * copies dirty areas to the displays that show them, at most once per clock
 * tick. Displays that show the same area ("duplicate") simply get the same part.
 *
 * The virtual screen may start at negative coordinates (a display to the left
 * of the primary one), the surface always starts at (0,0). The difference is
 * PDEVOBJ::ptlOrigion, and it is applied where a DC gets its origin.
 */

/* INCLUDES *******************************************************************/

#include <win32k.h>
#define NDEBUG
#include <debug.h>
DBG_DEFAULT_CHANNEL(EngMDev);

typedef struct _MULTIDISPLAY
{
    PPDEVOBJ ppdev;
    RECTL rclSurf;      /* The part of the surface that this display shows */
    RECTL rclDirty;     /* In surface coordinates, empty if there is nothing to do */
} MULTIDISPLAY, *PMULTIDISPLAY;

typedef struct _MULTIPDEV
{
    HDEV hdev;
    HSURF hsurf;
    HPALETTE hpal;
    SIZEL sizl;
    ULONG cDev;
    MULTIDISPLAY dev[ANYSIZE_ARRAY];
} MULTIPDEV, *PMULTIPDEV;

static PPDEVOBJ gppdevMulti;    /* The global PDEV. It keeps its address for ever */
static KEVENT gMultiFlushEvent;
static BOOLEAN gbMultiThread;

/* COPYING TO THE DISPLAYS ****************************************************/

static
VOID
MultiShowRect(
    _In_ PSURFACE psurfSrc,
    _In_ PMULTIDISPLAY pdisp)
{
    PPDEVOBJ ppdev = pdisp->ppdev;
    PSURFACE psurfDst;
    EXLATEOBJ exlo;
    RECTL rclDst;
    LONG cxSrc, cySrc, cxDst, cyDst;

    if (!ppdev || (ppdev->flFlags & PDEV_DISABLED))
        return;

    EngAcquireSemaphore(ppdev->hsemDevLock);

    psurfDst = ppdev->pSurface;
    if (psurfDst)
    {
        EXLATEOBJ_vInitialize(&exlo, psurfSrc->ppal, psurfDst->ppal, 0, 0, 0);

        cxSrc = pdisp->rclSurf.right - pdisp->rclSurf.left;
        cySrc = pdisp->rclSurf.bottom - pdisp->rclSurf.top;
        cxDst = psurfDst->SurfObj.sizlBitmap.cx;
        cyDst = psurfDst->SurfObj.sizlBitmap.cy;

        if (cxSrc == cxDst && cySrc == cyDst)
        {
            rclDst = pdisp->rclDirty;
            RECTL_vOffsetRect(&rclDst, -pdisp->rclSurf.left, -pdisp->rclSurf.top);
            IntEngCopyBits(&psurfDst->SurfObj,
                           &psurfSrc->SurfObj,
                           (CLIPOBJ*)&gxcoTrivial,
                           &exlo.xlo,
                           &rclDst,
                           (POINTL*)&pdisp->rclDirty);

            /* The driver may show a copy of this surface: tell it what changed */
            IntEngFlushChange(&psurfDst->SurfObj, &rclDst, NULL);
        }
        else
        {
            /* This display repeats another one that has a different resolution:
             * as large as it fits, with black bars around it */
            if ((LONGLONG)cxSrc * cyDst > (LONGLONG)cySrc * cxDst)
            {
                LONG cy = (LONG)((LONGLONG)cySrc * cxDst / cxSrc);
                RECTL_vSetRect(&rclDst, 0, (cyDst - cy) / 2, cxDst, (cyDst - cy) / 2 + cy);
            }
            else
            {
                LONG cx = (LONG)((LONGLONG)cxSrc * cyDst / cySrc);
                RECTL_vSetRect(&rclDst, (cxDst - cx) / 2, 0, (cxDst - cx) / 2 + cx, cyDst);
            }

            IntEngStretchBlt(&psurfDst->SurfObj,
                             &psurfSrc->SurfObj,
                             NULL,
                             (CLIPOBJ*)&gxcoTrivial,
                             &exlo.xlo,
                             NULL,
                             &rclDst,
                             &pdisp->rclSurf,
                             NULL,
                             NULL,
                             NULL,
                             COLORONCOLOR,
                             ROP4_FROM_INDEX(R3_OPINDEX_SRCCOPY));
        }

        EXLATEOBJ_vCleanup(&exlo);
    }

    EngReleaseSemaphore(ppdev->hsemDevLock);
}

/* The caller holds the lock of the meta PDEV */
static
VOID
MultiFlush(
    _In_ PPDEVOBJ ppdevMeta)
{
    PMULTIPDEV pmpdev = (PMULTIPDEV)ppdevMeta->dhpdev;
    ULONG i;

    if (!ppdevMeta->pSurface || (ppdevMeta->flFlags & PDEV_DISABLED))
        return;

    for (i = 0; i < pmpdev->cDev; i++)
    {
        if (RECTL_bIsEmptyRect(&pmpdev->dev[i].rclDirty))
            continue;

        MultiShowRect(ppdevMeta->pSurface, &pmpdev->dev[i]);
        RECTL_vSetEmptyRect(&pmpdev->dev[i].rclDirty);
    }
}

static
VOID
NTAPI
MultiFlushThread(
    _In_ PVOID Context)
{
    LARGE_INTEGER liPause;

    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    liPause.QuadPart = -10000LL; /* Till the next clock tick */

    while (TRUE)
    {
        KeWaitForSingleObject(&gMultiFlushEvent, Executive, KernelMode, FALSE, NULL);

        EngAcquireSemaphore(gppdevMulti->hsemDevLock);
        if (gppdevMulti->flFlags & PDEV_META_DEVICE)
            MultiFlush(gppdevMulti);
        EngReleaseSemaphore(gppdevMulti->hsemDevLock);

        /* Let some more drawing come together */
        KeDelayExecutionThread(KernelMode, FALSE, &liPause);
    }
}

/* Something was drawn (or is about to be, under the same lock).
 * The caller holds the lock of the meta PDEV. */
VOID
NTAPI
MULTI_vMarkDirty(
    _In_ PPDEVOBJ ppdev,
    _In_opt_ const RECTL *prcl)
{
    PMULTIPDEV pmpdev;
    RECTL rcl;
    ULONG i;
    BOOL bWake = FALSE;

    if (!(ppdev->flFlags & PDEV_META_DEVICE))
        return;

    pmpdev = (PMULTIPDEV)ppdev->dhpdev;
    for (i = 0; i < pmpdev->cDev; i++)
    {
        rcl = pmpdev->dev[i].rclSurf;
        if (prcl && !RECTL_bIntersectRect(&rcl, &rcl, prcl))
            continue;

        if (RECTL_bIsEmptyRect(&pmpdev->dev[i].rclDirty))
            pmpdev->dev[i].rclDirty = rcl;
        else
            RECTL_bUnionRect(&pmpdev->dev[i].rclDirty, &pmpdev->dev[i].rclDirty, &rcl);
        bWake = TRUE;
    }

    if (bWake && gbMultiThread)
        KeSetEvent(&gMultiFlushEvent, IO_NO_INCREMENT, FALSE);
}

/* Remembers the global PDEV and starts the thread, once */
BOOL
NTAPI
MULTI_bStart(
    _In_ PPDEVOBJ ppdevGlobal)
{
    NTSTATUS Status;
    HANDLE hThread;

    ASSERT(!gppdevMulti || gppdevMulti == ppdevGlobal);
    gppdevMulti = ppdevGlobal;

    if (gbMultiThread)
        return TRUE;

    KeInitializeEvent(&gMultiFlushEvent, SynchronizationEvent, TRUE);
    Status = PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL, MultiFlushThread, NULL);
    if (!NT_SUCCESS(Status))
    {
        ERR("Could not start the thread for several displays, 0x%lx\n", Status);
        return FALSE;
    }
    ZwClose(hThread);
    gbMultiThread = TRUE;
    return TRUE;
}

/* When the global PDEV turns into the meta PDEV, what it was before moves to
 * another PDEVOBJ, and the driver has to look there from now on */
VOID
NTAPI
MULTI_vReplaceDisplay(
    _In_ PPDEVOBJ ppdevMeta,
    _In_ PPDEVOBJ ppdevOld,
    _In_ PPDEVOBJ ppdevNew)
{
    PMULTIPDEV pmpdev = (PMULTIPDEV)ppdevMeta->dhpdev;
    ULONG i;

    for (i = 0; i < pmpdev->cDev; i++)
    {
        if (pmpdev->dev[i].ppdev == ppdevOld)
            pmpdev->dev[i].ppdev = ppdevNew;
    }
}

/* DRIVER FUNCTIONS ***********************************************************/

static
DHPDEV
APIENTRY
MultiEnablePDEV(
    _In_ DEVMODEW *pdm,
    _In_ LPWSTR pwszLogAddress,
    _In_ ULONG cPat,
    _Out_opt_ HSURF *phsurfPatterns,
    _In_ ULONG cjCaps,
    _Out_ ULONG *pdevcaps,
    _In_ ULONG cjDevInfo,
    _Out_ DEVINFO *pdi,
    _In_ HDEV hdev,
    _In_ LPWSTR pwszDeviceName,
    _In_ HANDLE hDriver)
{
    /* See PDEVOBJ_Create: a meta device gets a MDEVOBJ instead of a DEVMODE */
    PMDEVOBJ pmdev = (PMDEVOBJ)pdm;
    PMDEVDISPLAY pPrimary = &pmdev->dev[pmdev->iPrimary];
    PPDEVOBJ ppdev = (PPDEVOBJ)hdev;
    PGDIINFO pgdiinfo = (PGDIINFO)pdevcaps;
    PMULTIPDEV pmpdev;
    ULONG i;

    pmpdev = ExAllocatePoolZero(PagedPool,
                                FIELD_OFFSET(MULTIPDEV, dev[pmdev->cDev]),
                                GDITAG_MDEV);
    if (!pmpdev)
        return NULL;

    pmpdev->hpal = EngCreatePalette(PAL_BITFIELDS, 0, NULL, 0xFF0000, 0x00FF00, 0x0000FF);
    if (!pmpdev->hpal)
    {
        ExFreePoolWithTag(pmpdev, GDITAG_MDEV);
        return NULL;
    }

    pmpdev->hdev = hdev;
    pmpdev->sizl.cx = pmdev->rclVirtual.right - pmdev->rclVirtual.left;
    pmpdev->sizl.cy = pmdev->rclVirtual.bottom - pmdev->rclVirtual.top;
    pmpdev->cDev = pmdev->cDev;
    for (i = 0; i < pmdev->cDev; i++)
    {
        pmpdev->dev[i].ppdev = pmdev->dev[i].ppdev;
        pmpdev->dev[i].rclSurf = pmdev->dev[i].rcl;
        RECTL_vOffsetRect(&pmpdev->dev[i].rclSurf, -pmdev->rclVirtual.left, -pmdev->rclVirtual.top);
        pmpdev->dev[i].rclDirty = pmpdev->dev[i].rclSurf;
    }

    ppdev->flFlags |= PDEV_META_DEVICE;
    ppdev->szlMetaRes = pmpdev->sizl;
    ppdev->ptlOrigion.x = pmdev->rclVirtual.left;
    ppdev->ptlOrigion.y = pmdev->rclVirtual.top;

    /* Programs that ask about "the display" hear about the primary one */
    *pgdiinfo = pPrimary->ppdev->gdiinfo;
    pgdiinfo->ulHorzRes = pPrimary->rcl.right - pPrimary->rcl.left;
    pgdiinfo->ulVertRes = pPrimary->rcl.bottom - pPrimary->rcl.top;
    pgdiinfo->cBitsPixel = 32;
    pgdiinfo->cPlanes = 1;
    pgdiinfo->ulNumColors = (ULONG)-1;
    pgdiinfo->ulNumPalReg = 0;
    pgdiinfo->ulHTOutputFormat = HT_FORMAT_32BPP;

    *pdi = pPrimary->ppdev->devinfo;
    pdi->flGraphicsCaps &= ~(GCAPS_PALMANAGED | GCAPS_PANNING);
    pdi->iDitherFormat = BMF_32BPP;
    pdi->hpalDefault = pmpdev->hpal;

    return (DHPDEV)pmpdev;
}

static
VOID
APIENTRY
MultiCompletePDEV(
    _In_ DHPDEV dhpdev,
    _In_ HDEV hdev)
{
    ((PMULTIPDEV)dhpdev)->hdev = hdev;
}

static
VOID
APIENTRY
MultiDisablePDEV(
    _In_ DHPDEV dhpdev)
{
    PMULTIPDEV pmpdev = (PMULTIPDEV)dhpdev;

    EngDeletePalette(pmpdev->hpal);
    ExFreePoolWithTag(pmpdev, GDITAG_MDEV);
}

static
HSURF
APIENTRY
MultiEnableSurface(
    _In_ DHPDEV dhpdev)
{
    PMULTIPDEV pmpdev = (PMULTIPDEV)dhpdev;

    pmpdev->hsurf = (HSURF)EngCreateBitmap(pmpdev->sizl,
                                           pmpdev->sizl.cx * sizeof(ULONG),
                                           BMF_32BPP,
                                           BMF_TOPDOWN,
                                           NULL);
    if (!pmpdev->hsurf)
    {
        ERR("No memory for a desktop of %ld x %ld\n", pmpdev->sizl.cx, pmpdev->sizl.cy);
        return NULL;
    }

    /* No hooks: win32k draws, and tells us through MULTI_vMarkDirty */
    if (!EngAssociateSurface(pmpdev->hsurf, pmpdev->hdev, 0))
    {
        EngDeleteSurface(pmpdev->hsurf);
        pmpdev->hsurf = NULL;
    }

    return pmpdev->hsurf;
}

static
VOID
APIENTRY
MultiDisableSurface(
    _In_ DHPDEV dhpdev)
{
    PMULTIPDEV pmpdev = (PMULTIPDEV)dhpdev;

    if (pmpdev->hsurf)
        EngDeleteSurface(pmpdev->hsurf);
    pmpdev->hsurf = NULL;
}

static
BOOL
APIENTRY
MultiAssertMode(
    _In_ DHPDEV dhpdev,
    _In_ BOOL bEnable)
{
    PMULTIPDEV pmpdev = (PMULTIPDEV)dhpdev;
    ULONG i;

    for (i = 0; i < pmpdev->cDev; i++)
    {
        if (!bEnable)
        {
            PDEVOBJ_bDisableDisplay(pmpdev->dev[i].ppdev);
        }
        else
        {
            PDEVOBJ_vEnableDisplay(pmpdev->dev[i].ppdev);
            pmpdev->dev[i].rclDirty = pmpdev->dev[i].rclSurf;
        }
    }

    if (bEnable && gbMultiThread)
        KeSetEvent(&gMultiFlushEvent, IO_NO_INCREMENT, FALSE);

    return TRUE;
}

static
VOID
APIENTRY
MultiDisableDriver(VOID)
{
}

static DRVFN gMultiDrvFn[] =
{
    {INDEX_DrvEnablePDEV,       (PFN)MultiEnablePDEV},
    {INDEX_DrvCompletePDEV,     (PFN)MultiCompletePDEV},
    {INDEX_DrvDisablePDEV,      (PFN)MultiDisablePDEV},
    {INDEX_DrvEnableSurface,    (PFN)MultiEnableSurface},
    {INDEX_DrvDisableSurface,   (PFN)MultiDisableSurface},
    {INDEX_DrvAssertMode,       (PFN)MultiAssertMode},
    {INDEX_DrvDisableDriver,    (PFN)MultiDisableDriver},
};

BOOL
APIENTRY
MultiEnableDriver(
    _In_ ULONG iEngineVersion,
    _In_ ULONG cj,
    _Inout_bytecount_(cj) PDRVENABLEDATA pded)
{
    if (cj < sizeof(DRVENABLEDATA))
        return FALSE;

    pded->iDriverVersion = DDI_DRIVER_VERSION_NT5_01;
    pded->c = ARRAYSIZE(gMultiDrvFn);
    pded->pdrvfn = gMultiDrvFn;
    return TRUE;
}
