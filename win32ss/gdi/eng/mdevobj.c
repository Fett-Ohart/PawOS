/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * PURPOSE:          Support for meta devices
 * FILE:             win32ss/gdi/eng/mdevobj.c
 * PROGRAMER:        Hervé Poussineau
 */

#include <win32k.h>
#define NDEBUG
#include <debug.h>
DBG_DEFAULT_CHANNEL(EngMDev);

PMDEVOBJ gpmdev = NULL; /* FIXME: should be stored in gpDispInfo->pmdev */

VOID
MDEVOBJ_vEnable(
    _Inout_ PMDEVOBJ pmdev)
{
    ULONG i;

    for (i = 0; i < pmdev->cDev; i++)
    {
        PDEVOBJ_vEnableDisplay(pmdev->dev[i].ppdev);
    }
}

BOOL
MDEVOBJ_bDisable(
    _Inout_ PMDEVOBJ pmdev)
{
    BOOL bSuccess = TRUE;
    ULONG i, j;

    for (i = 0; i < pmdev->cDev; i++)
    {
        if (!PDEVOBJ_bDisableDisplay(pmdev->dev[i].ppdev))
        {
            bSuccess = FALSE;
            break;
        }
    }

    if (!bSuccess)
    {
        /* Failed to disable all PDEVs. Reenable those we have disabled */
        for (j = 0; j < i; j++)
        {
            PDEVOBJ_vEnableDisplay(pmdev->dev[j].ppdev);
        }
    }

    return bSuccess;
}

PMDEVOBJ
MDEVOBJ_Alloc(VOID)
{
    PMDEVOBJ pmdev = ExAllocatePoolZero(PagedPool, sizeof(MDEVOBJ), GDITAG_MDEV);
    if (!pmdev)
        ERR("Failed to allocate memory for MDEV\n");
    return pmdev;
}

/* Do the rectangles share a piece of an edge? */
static
BOOL
MDEVOBJ_bTouch(
    _In_ const RECTL *prcl1,
    _In_ const RECTL *prcl2)
{
    if (prcl1->left == prcl2->right || prcl1->right == prcl2->left)
        return prcl1->top < prcl2->bottom && prcl2->top < prcl1->bottom;
    if (prcl1->top == prcl2->bottom || prcl1->bottom == prcl2->top)
        return prcl1->left < prcl2->right && prcl2->left < prcl1->right;
    return FALSE;
}

/* TRUE if a display can be at prcl next to the ones that already have a place */
static
BOOL
MDEVOBJ_bFits(
    _In_ PMDEVOBJ pmdev,
    _In_ ULONG fPlaced,
    _In_ const RECTL *prcl)
{
    RECTL rcl;
    ULONG i;
    BOOL bTouch = FALSE;

    for (i = 0; i < pmdev->cDev; i++)
    {
        if (!(fPlaced & (1 << i)))
            continue;
        if (RECTL_bIntersectRect(&rcl, &pmdev->dev[i].rcl, prcl))
            return FALSE;
        bTouch |= MDEVOBJ_bTouch(&pmdev->dev[i].rcl, prcl);
    }
    return bTouch;
}

/* Finds the closest place to prcl that fits */
static
VOID
MDEVOBJ_vSnap(
    _In_ PMDEVOBJ pmdev,
    _In_ ULONG fPlaced,
    _Inout_ RECTL *prcl)
{
    RECTL rclBest = *prcl, rclTry, rclAll = {0, 0, 0, 0};
    LONG cx = prcl->right - prcl->left, cy = prcl->bottom - prcl->top;
    ULONGLONG ullBest = MAXULONGLONG, ull;
    LONGLONG dx, dy;
    ULONG i, iSide;

    for (i = 0; i < pmdev->cDev; i++)
    {
        const RECTL *prclOther = &pmdev->dev[i].rcl;

        if (!(fPlaced & (1 << i)))
            continue;
        RECTL_bUnionRect(&rclAll, &rclAll, prclOther);

        for (iSide = 0; iSide < 4; iSide++)
        {
            LONG x = prcl->left, y = prcl->top;

            if (iSide < 2)
            {
                x = (iSide == 0) ? prclOther->right : prclOther->left - cx;
                y = min(max(y, prclOther->top - cy + 1), prclOther->bottom - 1);
            }
            else
            {
                y = (iSide == 2) ? prclOther->bottom : prclOther->top - cy;
                x = min(max(x, prclOther->left - cx + 1), prclOther->right - 1);
            }

            RECTL_vSetRect(&rclTry, x, y, x + cx, y + cy);
            dx = (LONGLONG)x - prcl->left;
            dy = (LONGLONG)y - prcl->top;
            ull = dx * dx + dy * dy;
            if (ull < ullBest && MDEVOBJ_bFits(pmdev, fPlaced, &rclTry))
            {
                ullBest = ull;
                rclBest = rclTry;
            }
        }
    }

    if (ullBest == MAXULONGLONG)
        RECTL_vSetRect(&rclBest, rclAll.right, 0, rclAll.right + cx, cy);
    *prcl = rclBest;
}

VOID
MDEVOBJ_vArrange(
    _Inout_ PMDEVOBJ pmdev)
{
    ULONG i, j, iNext, fPlaced;
    LONG x, y;
    RECTL rcl;

    ASSERT(pmdev->cDev > 0 && pmdev->cDev <= MAX_DISPLAYS);

    /* The primary display is the one at (0,0) */
    pmdev->iPrimary = pmdev->cDev;
    for (i = 0; i < pmdev->cDev; i++)
    {
        pmdev->dev[i].iMaster = i;
        if (pmdev->iPrimary == pmdev->cDev && pmdev->dev[i].bPosition &&
            pmdev->dev[i].rcl.left == 0 && pmdev->dev[i].rcl.top == 0)
        {
            pmdev->iPrimary = i;
        }
    }

    /* None (it may have been unplugged): the first one takes over */
    if (pmdev->iPrimary == pmdev->cDev)
    {
        pmdev->iPrimary = 0;
        x = pmdev->dev[0].bPosition ? pmdev->dev[0].rcl.left : 0;
        y = pmdev->dev[0].bPosition ? pmdev->dev[0].rcl.top : 0;
        for (i = 0; i < pmdev->cDev; i++)
        {
            if (pmdev->dev[i].bPosition)
                RECTL_vOffsetRect(&pmdev->dev[i].rcl, -x, -y);
        }
        pmdev->dev[0].bPosition = TRUE;
        RECTL_vOffsetRect(&pmdev->dev[0].rcl, -pmdev->dev[0].rcl.left, -pmdev->dev[0].rcl.top);
    }
    fPlaced = 1 << pmdev->iPrimary;

    /* Two displays at the same position show the same thing */
    for (i = 0; i < pmdev->cDev; i++)
    {
        if ((fPlaced & (1 << i)) || !pmdev->dev[i].bPosition)
            continue;

        for (j = 0; j < pmdev->cDev; j++)
        {
            if (j != i && pmdev->dev[j].bPosition && pmdev->dev[j].iMaster == j &&
                (j < i || j == pmdev->iPrimary) &&
                pmdev->dev[j].rcl.left == pmdev->dev[i].rcl.left &&
                pmdev->dev[j].rcl.top == pmdev->dev[i].rcl.top)
            {
                pmdev->dev[i].iMaster = j;
                break;
            }
        }
    }

    /* Now give all others a place, those that fit where they want to be first */
    while (TRUE)
    {
        iNext = pmdev->cDev;
        for (i = 0; i < pmdev->cDev; i++)
        {
            if ((fPlaced & (1 << i)) || pmdev->dev[i].iMaster != i)
                continue;
            if (pmdev->dev[i].bPosition && MDEVOBJ_bFits(pmdev, fPlaced, &pmdev->dev[i].rcl))
            {
                iNext = i;
                break;
            }
            if (iNext == pmdev->cDev || (pmdev->dev[i].bPosition && !pmdev->dev[iNext].bPosition))
                iNext = i;
        }
        if (iNext == pmdev->cDev)
            break;

        if (!pmdev->dev[iNext].bPosition)
        {
            /* To the right of everything else */
            RECTL_vSetEmptyRect(&rcl);
            for (i = 0; i < pmdev->cDev; i++)
            {
                if (fPlaced & (1 << i))
                    RECTL_bUnionRect(&rcl, &rcl, &pmdev->dev[i].rcl);
            }
            RECTL_vOffsetRect(&pmdev->dev[iNext].rcl,
                              rcl.right - pmdev->dev[iNext].rcl.left,
                              -pmdev->dev[iNext].rcl.top);
            pmdev->dev[iNext].bPosition = TRUE;
        }
        if (!MDEVOBJ_bFits(pmdev, fPlaced, &pmdev->dev[iNext].rcl))
            MDEVOBJ_vSnap(pmdev, fPlaced, &pmdev->dev[iNext].rcl);
        fPlaced |= 1 << iNext;
    }

    RECTL_vSetEmptyRect(&pmdev->rclVirtual);
    for (i = 0; i < pmdev->cDev; i++)
    {
        pmdev->dev[i].rcl = pmdev->dev[pmdev->dev[i].iMaster].rcl;
        RECTL_bUnionRect(&pmdev->rclVirtual, &pmdev->rclVirtual, &pmdev->dev[i].rcl);
    }
}

/* Used once, when the desktop starts: puts the displays into the MDEV that were
 * part of the desktop last time, and those that are new and have a monitor. */
PMDEVOBJ
MDEVOBJ_Create(VOID)
{
    PMDEVOBJ pmdev;
    PPDEVOBJ ppdev;
    PGRAPHICS_DEVICE pGraphicsDevice;
    PMDEVDISPLAY pDisplay;
    DEVMODEW dmDefault;
    PDEVMODEW pdm;
    ULONG iPass, iDevNum;
    BOOL bAttach, bPosition;
    POINTL ptl;

    pmdev = MDEVOBJ_Alloc();
    if (!pmdev)
        return NULL;

    /* The monitors can't be found yet while the graphics cards start, so look again */
    for (iDevNum = 0; (pGraphicsDevice = EngpFindGraphicsDevice(NULL, iDevNum)) != NULL; iDevNum++)
    {
        if (pGraphicsDevice->dwMonCnt == 0)
            EngpUpdateMonitorDevices(pGraphicsDevice);
    }

    /* 1st pass: displays that belong to the desktop. 2nd pass: if there was none, any display */
    for (iPass = 0; iPass < 2 && pmdev->cDev == 0; iPass++)
    {
        for (iDevNum = 0;
             pmdev->cDev < MAX_DISPLAYS && (pGraphicsDevice = EngpFindGraphicsDevice(NULL, iDevNum)) != NULL;
             iDevNum++)
        {
            EngpGetDisplayAttachment(pGraphicsDevice, &bAttach, &bPosition, &ptl);

            /* A card without a monitor would be a place where windows get lost */
            if (iPass == 0 && (!bAttach || pGraphicsDevice->dwMonCnt == 0))
                continue;

            /* No settings requested. LDEVOBJ_bProbeAndCaptureDevmode
             * will read default settings from registry */
            RtlZeroMemory(&dmDefault, sizeof(dmDefault));
            dmDefault.dmSize = sizeof(dmDefault);
            ppdev = NULL;
            if (LDEVOBJ_bProbeAndCaptureDevmode(pGraphicsDevice, &dmDefault, &pdm, TRUE))
            {
                ppdev = PDEVOBJ_Create(pGraphicsDevice,
                                       pdm,
                                       EngpGetDisplayDriverAccelerationLevel(pGraphicsDevice),
                                       LDEV_DEVICE_DISPLAY);
                ExFreePoolWithTag(pdm, GDITAG_DEVMODE);
            }

            if (!ppdev)
            {
                WARN("Failed to add '%S' to MDEV %p\n", pGraphicsDevice->szWinDeviceName, pmdev);
                continue;
            }

            pDisplay = &pmdev->dev[pmdev->cDev++];
            pDisplay->ppdev = ppdev;
            pDisplay->pGraphicsDevice = pGraphicsDevice;
            pDisplay->bPosition = bPosition;
            RECTL_vSetRect(&pDisplay->rcl,
                           ptl.x,
                           ptl.y,
                           ptl.x + ppdev->gdiinfo.ulHorzRes,
                           ptl.y + ppdev->gdiinfo.ulVertRes);

            /* As before several displays were known: one is enough here */
            if (iPass == 1)
                break;
        }
    }

    if (pmdev->cDev == 0)
    {
        TRACE("Failed to add any device to MDEV. Returning NULL\n");
        MDEVOBJ_vDestroy(pmdev);
        return NULL;
    }

    MDEVOBJ_vArrange(pmdev);
    TRACE("Returning new MDEV %p with %d devices\n", pmdev, pmdev->cDev);
    return pmdev;
}

VOID
MDEVOBJ_vDestroy(
    _Inout_ PMDEVOBJ pmdev)
{
    ULONG i;

    for (i = 0; i < pmdev->cDev; i++)
    {
        PDEVOBJ_vRelease(pmdev->dev[i].ppdev);
    }

    if (pmdev->cDev > 1 && pmdev->ppdevGlobal)
        PDEVOBJ_vRelease(pmdev->ppdevGlobal);

    ExFreePoolWithTag(pmdev, GDITAG_MDEV);
}
