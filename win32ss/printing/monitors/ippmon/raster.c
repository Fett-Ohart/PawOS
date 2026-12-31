/*
 * PROJECT:     PawOS IPP Port Monitor
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Page pictures as printers want them: PWG Raster and Apple Raster
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * Written after PWG 5102.4 (PWG Raster Format) and what is publicly known
 * about Apple Raster. Both pack the lines of a page in the same way: a byte
 * with the number of times a line repeats, then runs of equal or different
 * pixels.
 */

#ifdef RASTER_TEST
#include "test/shim.h"
#else
#include "precomp.h"
#endif
#include "raster.h"

#define PWG_CS_SGRAY    18
#define PWG_CS_SRGB     19

typedef struct _RASTER_STREAM
{
    PRASTER_READ pfnRead;
    PRASTER_WRITE pfnWrite;
    PVOID pContext;
    BYTE ajOut[16384];
    ULONG cjOut;
    BOOL bFailed;
} RASTER_STREAM, *PRASTER_STREAM;

static ULONG
GetBe32(const BYTE *pj, ULONG off)
{
    return ((ULONG)pj[off] << 24) | ((ULONG)pj[off + 1] << 16) | ((ULONG)pj[off + 2] << 8) | pj[off + 3];
}

static VOID
PutBe32(PBYTE pj, ULONG off, ULONG ul)
{
    pj[off] = (BYTE)(ul >> 24);
    pj[off + 1] = (BYTE)(ul >> 16);
    pj[off + 2] = (BYTE)(ul >> 8);
    pj[off + 3] = (BYTE)ul;
}

static VOID
Flush(PRASTER_STREAM pStream)
{
    if (pStream->cjOut && !pStream->bFailed && !pStream->pfnWrite(pStream->pContext, pStream->ajOut, pStream->cjOut))
        pStream->bFailed = TRUE;
    pStream->cjOut = 0;
}

static VOID
Put(PRASTER_STREAM pStream, const VOID *pv, ULONG cj)
{
    if (pStream->cjOut + cj > sizeof(pStream->ajOut))
        Flush(pStream);

    if (cj > sizeof(pStream->ajOut))
    {
        if (!pStream->bFailed && !pStream->pfnWrite(pStream->pContext, pv, cj))
            pStream->bFailed = TRUE;
        return;
    }

    memcpy(pStream->ajOut + pStream->cjOut, pv, cj);
    pStream->cjOut += cj;
}

static BOOL
Get(PRASTER_STREAM pStream, PVOID pv, ULONG cj)
{
    return pStream->pfnRead(pStream->pContext, pv, cj);
}

BOOL
RasterParseHeader(const BYTE *pjHeader, PRASTER_JOB pJob)
{
    ULONG ulBits, ulSpace;

    memset(pJob, 0, sizeof(*pJob));

    if (memcmp(pjHeader, "PwgRaster", 10) != 0)
        return FALSE;

    pJob->bCollate = GetBe32(pjHeader, 264) != 0;
    pJob->bDuplex = GetBe32(pjHeader, 272) != 0;
    pJob->ulDpi = GetBe32(pjHeader, 276);
    pJob->cCopies = GetBe32(pjHeader, 340);
    pJob->bTumble = GetBe32(pjHeader, 368) != 0;
    pJob->ulWidth = GetBe32(pjHeader, 372);
    pJob->ulHeight = GetBe32(pjHeader, 376);
    ulBits = GetBe32(pjHeader, 388);
    ulSpace = GetBe32(pjHeader, 400);
    pJob->bColor = (ulBits == 24);
    if (!pJob->cCopies)
        pJob->cCopies = 1;

    /* Only what gdi32 writes. Limit the size, the numbers may be anything */
    if (GetBe32(pjHeader, 384) != 8 || GetBe32(pjHeader, 280) != pJob->ulDpi ||
        !((ulBits == 24 && ulSpace == PWG_CS_SRGB) || (ulBits == 8 && ulSpace == PWG_CS_SGRAY)) ||
        !pJob->ulDpi || pJob->ulDpi > 2400 ||
        !pJob->ulWidth || pJob->ulWidth > 30000 || !pJob->ulHeight || pJob->ulHeight > 60000 ||
        GetBe32(pjHeader, 392) != pJob->ulWidth * (ulBits / 8))
    {
        return FALSE;
    }

    return TRUE;
}

/** Unpacks one line, and tells how many times it is there. */
static BOOL
ReadLine(PRASTER_STREAM pStream, PBYTE pjLine, ULONG cx, ULONG cjPixel, PULONG pcRepeat)
{
    BYTE j, ajPixel[4];
    ULONG c, i, x = 0;

    if (!Get(pStream, &j, 1))
        return FALSE;
    *pcRepeat = j + 1;

    while (x < cx)
    {
        if (!Get(pStream, &j, 1))
            return FALSE;

        if (j == 128)
        {
            /* The rest of the line is white */
            memset(pjLine + x * cjPixel, 0xFF, (cx - x) * cjPixel);
            return TRUE;
        }

        if (j < 128)
        {
            c = j + 1;
            if (c > cx - x || !Get(pStream, ajPixel, cjPixel))
                return FALSE;
            for (i = 0; i < c; i++)
                memcpy(pjLine + (x + i) * cjPixel, ajPixel, cjPixel);
        }
        else
        {
            c = 257 - j;
            if (c > cx - x || !Get(pStream, pjLine + x * cjPixel, c * cjPixel))
                return FALSE;
        }
        x += c;
    }

    return TRUE;
}

static VOID
WriteLine(PRASTER_STREAM pStream, const BYTE *pjLine, ULONG cx, ULONG cjPixel, ULONG cRepeat)
{
    BYTE j;
    ULONG c, x = 0;
    const BYTE *pj;

    j = (BYTE)(cRepeat - 1);
    Put(pStream, &j, 1);

    while (x < cx)
    {
        pj = pjLine + x * cjPixel;
        c = 1;
        while (c < 128 && x + c < cx && !memcmp(pj, pj + c * cjPixel, cjPixel))
            c++;

        if (c > 1 || x + 1 == cx)
        {
            j = (BYTE)(c - 1);
            Put(pStream, &j, 1);
            Put(pStream, pj, cjPixel);
        }
        else
        {
            /* Pixels that differ from their neighbors, up to the next pair of equal ones */
            while (c < 128 && x + c < cx &&
                   (x + c + 1 == cx || memcmp(pj + c * cjPixel, pj + (c + 1) * cjPixel, cjPixel)))
            {
                c++;
            }
            if (c == 1)
            {
                j = 0;
                Put(pStream, &j, 1);
                Put(pStream, pj, cjPixel);
            }
            else
            {
                j = (BYTE)(257 - c);
                Put(pStream, &j, 1);
                Put(pStream, pj, c * cjPixel);
            }
        }
        x += c;
    }
}

/** Builds a line as the printer gets it: turned around, other colors, bigger. */
static VOID
BuildLine(PBYTE pjOut, const BYTE *pjIn, ULONG cx, ULONG cjIn, ULONG cjOutPixel, ULONG ulScale, BOOL bMirror)
{
    ULONG i, x;
    BYTE ajPixel[3];
    const BYTE *pj;

    for (x = 0; x < cx; x++)
    {
        pj = pjIn + (bMirror ? cx - 1 - x : x) * cjIn;
        if (cjIn == cjOutPixel)
            memcpy(ajPixel, pj, cjIn);
        else if (cjIn == 3)
            ajPixel[0] = (BYTE)((pj[0] * 77 + pj[1] * 150 + pj[2] * 29) >> 8);
        else
            ajPixel[0] = ajPixel[1] = ajPixel[2] = pj[0];

        for (i = 0; i < ulScale; i++)
        {
            memcpy(pjOut, ajPixel, cjOutPixel);
            pjOut += cjOutPixel;
        }
    }
}

BOOL
RasterConvert(PRASTER_READ pfnRead, PRASTER_WRITE pfnWrite, PVOID pContext,
              const RASTER_TARGET *pTarget, PULONG pcPages)
{
    PRASTER_STREAM pStream;
    PBYTE pjHeader = NULL, pjPage = NULL, pjOut = NULL, pjSrc;
    BYTE ajUrf[32];
    RASTER_JOB Page;
    ULONG cjPixel, cjOutPixel, cjLine, cRepeat, i, y, ulScale;
    BOOL bBack, bMirrorX, bMirrorY, bSuccess = FALSE;

    *pcPages = 0;

    pStream = HeapAlloc(GetProcessHeap(), 0, sizeof(*pStream));
    pjHeader = HeapAlloc(GetProcessHeap(), 0, PWG_HEADER_SIZE);
    if (!pStream || !pjHeader)
        goto Cleanup;

    pStream->pfnRead = pfnRead;
    pStream->pfnWrite = pfnWrite;
    pStream->pContext = pContext;
    pStream->cjOut = 0;
    pStream->bFailed = FALSE;

    if (pTarget->bUrf)
        Put(pStream, "UNIRAST\0\0\0\0\0", 12);
    else
        Put(pStream, "RaS2", 4);

    /* The document ends where no further header follows */
    while (Get(pStream, pjHeader, PWG_HEADER_SIZE))
    {
        if (!RasterParseHeader(pjHeader, &Page))
            goto Cleanup;

        cjPixel = Page.bColor ? 3 : 1;
        cjOutPixel = cjPixel;
        if (cjPixel == 3 && !pTarget->bColor)
            cjOutPixel = 1;
        else if (cjPixel == 1 && !pTarget->bGray)
            cjOutPixel = 3;

        ulScale = max(1, pTarget->ulDpi / Page.ulDpi);
        cjLine = Page.ulWidth * cjPixel;

        pjPage = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)cjLine * Page.ulHeight);
        pjOut = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)Page.ulWidth * ulScale * cjOutPixel);
        if (!pjPage || !pjOut)
            goto Cleanup;

        for (y = 0; y < Page.ulHeight; y += cRepeat)
        {
            pjSrc = pjPage + (SIZE_T)y * cjLine;
            if (!ReadLine(pStream, pjSrc, Page.ulWidth, cjPixel, &cRepeat) || cRepeat > Page.ulHeight - y)
                goto Cleanup;
            for (i = 1; i < cRepeat; i++)
                memcpy(pjSrc + i * cjLine, pjSrc, cjLine);
        }

        /* Printers feed the back side in different ways, the table is in PWG 5102.4 */
        bBack = Page.bDuplex && (*pcPages & 1);
        bMirrorX = bMirrorY = FALSE;
        if (bBack)
        {
            switch (pTarget->Back)
            {
                case BackNormal:
                    break;
                case BackFlipped:
                    bMirrorX = Page.bTumble;
                    bMirrorY = !Page.bTumble;
                    break;
                case BackRotated:
                    bMirrorX = bMirrorY = !Page.bTumble;
                    break;
                case BackManualTumble:
                    bMirrorX = bMirrorY = Page.bTumble;
                    break;
            }
        }

        if (pTarget->bUrf)
        {
            memset(ajUrf, 0, sizeof(ajUrf));
            ajUrf[0] = (BYTE)(cjOutPixel * 8);
            ajUrf[1] = (cjOutPixel == 3) ? 1 : 0;
            ajUrf[2] = !Page.bDuplex ? 1 : Page.bTumble ? 2 : 3;
            ajUrf[3] = 4;
            PutBe32(ajUrf, 12, Page.ulWidth * ulScale);
            PutBe32(ajUrf, 16, Page.ulHeight * ulScale);
            PutBe32(ajUrf, 20, Page.ulDpi * ulScale);
            Put(pStream, ajUrf, sizeof(ajUrf));
        }
        else
        {
            PutBe32(pjHeader, 276, Page.ulDpi * ulScale);
            PutBe32(pjHeader, 280, Page.ulDpi * ulScale);
            PutBe32(pjHeader, 340, 1);      /* Copies are asked for with the job */
            PutBe32(pjHeader, 372, Page.ulWidth * ulScale);
            PutBe32(pjHeader, 376, Page.ulHeight * ulScale);
            PutBe32(pjHeader, 388, cjOutPixel * 8);
            PutBe32(pjHeader, 392, Page.ulWidth * ulScale * cjOutPixel);
            PutBe32(pjHeader, 400, cjOutPixel == 3 ? PWG_CS_SRGB : PWG_CS_SGRAY);
            PutBe32(pjHeader, 420, cjOutPixel);
            PutBe32(pjHeader, 456, bMirrorX ? (ULONG)-1 : 1);
            PutBe32(pjHeader, 460, bMirrorY ? (ULONG)-1 : 1);
            Put(pStream, pjHeader, PWG_HEADER_SIZE);
        }

        for (y = 0; y < Page.ulHeight && !pStream->bFailed; y += cRepeat)
        {
            pjSrc = pjPage + (SIZE_T)(bMirrorY ? Page.ulHeight - 1 - y : y) * cjLine;

            /* Equal lines go together, 256 at most */
            cRepeat = 1;
            while (y + cRepeat < Page.ulHeight && (cRepeat + 1) * ulScale <= 256 &&
                   !memcmp(pjSrc, bMirrorY ? pjSrc - (SIZE_T)cRepeat * cjLine : pjSrc + (SIZE_T)cRepeat * cjLine, cjLine))
            {
                cRepeat++;
            }

            BuildLine(pjOut, pjSrc, Page.ulWidth, cjPixel, cjOutPixel, ulScale, bMirrorX);
            WriteLine(pStream, pjOut, Page.ulWidth * ulScale, cjOutPixel, cRepeat * ulScale);
        }

        HeapFree(GetProcessHeap(), 0, pjPage);
        HeapFree(GetProcessHeap(), 0, pjOut);
        pjPage = pjOut = NULL;
        ++*pcPages;

        if (pStream->bFailed)
            goto Cleanup;
    }

    Flush(pStream);
    bSuccess = !pStream->bFailed && *pcPages;

Cleanup:
    if (pjPage)
        HeapFree(GetProcessHeap(), 0, pjPage);
    if (pjOut)
        HeapFree(GetProcessHeap(), 0, pjOut);
    if (pjHeader)
        HeapFree(GetProcessHeap(), 0, pjHeader);
    if (pStream)
        HeapFree(GetProcessHeap(), 0, pStream);
    return bSuccess;
}
