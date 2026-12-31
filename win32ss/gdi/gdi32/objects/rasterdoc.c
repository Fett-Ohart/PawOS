/*
 * PROJECT:     ReactOS GDI32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Writes printed pages into the spooler as PWG Raster
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * PWG Raster (PWG 5102.4) is a plain compressed picture of a page. Every
 * driverless printer reads it or something very close to it.
 */

#include <precomp.h>
#include <pawprint.h>

#define NDEBUG
#include <debug.h>

#define PWG_HEADER_SIZE     1796
#define PWG_CS_SGRAY        18
#define PWG_CS_SRGB         19

#define BAND_HEIGHT         64
#define OUT_BUFFER_SIZE     65536

typedef struct _RASTERJOB
{
    HANDLE hPrinter;
    BOOL bFailed;
    ULONG cjUsed;
    BYTE ajOut[OUT_BUFFER_SIZE];
} RASTERJOB, *PRASTERJOB;

static
VOID
RasterFlush(
    _Inout_ PRASTERJOB pJob)
{
    DWORD cbWritten;
    ULONG cjDone = 0;

    while (cjDone < pJob->cjUsed && !pJob->bFailed)
    {
        if (!fpWritePrinter(pJob->hPrinter,
                            pJob->ajOut + cjDone,
                            pJob->cjUsed - cjDone,
                            &cbWritten) || cbWritten == 0)
        {
            DPRINT1("WritePrinter failed, error %lu\n", GetLastError());
            pJob->bFailed = TRUE;
            break;
        }
        cjDone += cbWritten;
    }

    pJob->cjUsed = 0;
}

static
VOID
RasterWrite(
    _Inout_ PRASTERJOB pJob,
    _In_reads_bytes_(cj) const VOID *pv,
    _In_ ULONG cj)
{
    const BYTE *pj = pv;

    while (cj)
    {
        ULONG cjNow = min(cj, OUT_BUFFER_SIZE - pJob->cjUsed);

        RtlCopyMemory(pJob->ajOut + pJob->cjUsed, pj, cjNow);
        pJob->cjUsed += cjNow;
        pj += cjNow;
        cj -= cjNow;

        if (pJob->cjUsed == OUT_BUFFER_SIZE)
            RasterFlush(pJob);
    }
}

static
VOID
PutBe32(
    _Out_ PBYTE pjHeader,
    _In_ ULONG ulOffset,
    _In_ ULONG ulValue)
{
    pjHeader[ulOffset + 0] = (BYTE)(ulValue >> 24);
    pjHeader[ulOffset + 1] = (BYTE)(ulValue >> 16);
    pjHeader[ulOffset + 2] = (BYTE)(ulValue >> 8);
    pjHeader[ulOffset + 3] = (BYTE)ulValue;
}

/* Packs one line: first how often the line repeats, then runs of pixels */
static
VOID
RasterWriteLine(
    _Inout_ PRASTERJOB pJob,
    _In_ const BYTE *pjLine,
    _In_ ULONG cx,
    _In_ ULONG cjPixel,
    _In_ ULONG cRepeat)
{
    BYTE jCode = (BYTE)(cRepeat - 1);
    ULONG x = 0, cRun;

#define SAME(a, b) (!memcmp(pjLine + (a) * cjPixel, pjLine + (b) * cjPixel, cjPixel))

    RasterWrite(pJob, &jCode, 1);

    while (x < cx)
    {
        cRun = 1;
        if (x + 1 < cx && SAME(x, x + 1))
        {
            while (cRun < 128 && x + cRun < cx && SAME(x, x + cRun))
                cRun++;
            jCode = (BYTE)(cRun - 1);
            RasterWrite(pJob, &jCode, 1);
            RasterWrite(pJob, pjLine + x * cjPixel, cjPixel);
        }
        else
        {
            while (cRun < 128 && x + cRun < cx &&
                   !(x + cRun + 1 < cx && SAME(x + cRun, x + cRun + 1)))
            {
                cRun++;
            }
            jCode = (cRun == 1) ? 0 : (BYTE)(257 - cRun);
            RasterWrite(pJob, &jCode, 1);
            RasterWrite(pJob, pjLine + x * cjPixel, cRun * cjPixel);
        }
        x += cRun;
    }

#undef SAME
}

BOOL
FASTCALL
RasterDocStart(
    _In_ HANDLE hPrinter)
{
    DWORD cbWritten;

    return fpWritePrinter(hPrinter, (PVOID)"RaS2", 4, &cbWritten) && cbWritten == 4;
}

BOOL
FASTCALL
RasterDocPage(
    _In_ HDC hdc,
    _In_ HANDLE hPrinter,
    _In_ PDEVMODEW pdm)
{
    PAWPRINT_DEVMODE Page;
    PAWPRINT_READPAGE Read;
    PRASTERJOB pJob;
    PBYTE pjBand = NULL, pjLines = NULL, pjSrc, pjDst, pjPending = NULL, pjNext;
    PBYTE pjHeader;
    ULONG cxPage, cyPage, cxPrint, cyPrint, xOffs, yOffs, cjPixel, cjLine;
    ULONG x, y, yBand, cyBand, cRepeat = 0, ulDpi, cxPoints, cyPoints;
    BOOL bLandscape, bSuccess = FALSE;

    if (!pdm || pdm->dmDriverExtra < sizeof(Page))
        return FALSE;

    RtlCopyMemory(&Page, (PBYTE)pdm + pdm->dmSize, sizeof(Page));
    if (Page.ulMagic != PAWPRINT_DEVMODE_MAGIC)
        return FALSE;

    bLandscape = ((pdm->dmFields & DM_ORIENTATION) &&
                  pdm->dmOrientation == DMORIENT_LANDSCAPE);
    ulDpi = Page.ulDpi;
    cjPixel = Page.fColor ? 3 : 1;

    /* The sheet is always sent upright. The DC only covers its printable
     * part, so take the exact sizes from there and fill up with white. */
    cxPage = PAWPRINT_HMM_TO_PELS(Page.ulPaperWidth, ulDpi);
    cyPage = PAWPRINT_HMM_TO_PELS(Page.ulPaperHeight, ulDpi);
    xOffs = PAWPRINT_HMM_TO_PELS(Page.ulMarginLeft, ulDpi);
    yOffs = PAWPRINT_HMM_TO_PELS(Page.ulMarginTop, ulDpi);
    cxPrint = GetDeviceCaps(hdc, bLandscape ? VERTRES : HORZRES);
    cyPrint = GetDeviceCaps(hdc, bLandscape ? HORZRES : VERTRES);
    if (!cxPrint || !cyPrint || xOffs + cxPrint > cxPage || yOffs + cyPrint > cyPage)
        return FALSE;

    cjLine = cxPage * cjPixel;

    pJob = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pJob));
    pjHeader = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, PWG_HEADER_SIZE);
    pjBand = HeapAlloc(GetProcessHeap(), 0, cxPrint * BAND_HEIGHT * 4);
    /* One line that waits to be written, and one that is being built */
    pjLines = HeapAlloc(GetProcessHeap(), 0, cjLine * 2);
    if (!pJob || !pjHeader || !pjBand || !pjLines)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto Cleanup;
    }
    pJob->hPrinter = hPrinter;

    cxPoints = (Page.ulPaperWidth * 72 + 1270) / 2540;
    cyPoints = (Page.ulPaperHeight * 72 + 1270) / 2540;
    strcpy((PCHAR)pjHeader, "PwgRaster");
    if ((pdm->dmFields & DM_DUPLEX) && pdm->dmDuplex > DMDUP_SIMPLEX)
    {
        PutBe32(pjHeader, 272, 1);                              /* Duplex */
        PutBe32(pjHeader, 368, pdm->dmDuplex == DMDUP_HORIZONTAL); /* Tumble */
    }
    PutBe32(pjHeader, 276, ulDpi);
    PutBe32(pjHeader, 280, ulDpi);
    PutBe32(pjHeader, 264, (pdm->dmFields & DM_COLLATE) &&
                           pdm->dmCollate == DMCOLLATE_TRUE);
    PutBe32(pjHeader, 340, (pdm->dmFields & DM_COPIES) && pdm->dmCopies > 0 ?
                           pdm->dmCopies : 1);
    PutBe32(pjHeader, 352, cxPoints);
    PutBe32(pjHeader, 356, cyPoints);
    PutBe32(pjHeader, 372, cxPage);
    PutBe32(pjHeader, 376, cyPage);
    PutBe32(pjHeader, 384, 8);                  /* Bits per color */
    PutBe32(pjHeader, 388, cjPixel * 8);        /* Bits per pixel */
    PutBe32(pjHeader, 392, cjLine);
    PutBe32(pjHeader, 400, cjPixel == 3 ? PWG_CS_SRGB : PWG_CS_SGRAY);
    PutBe32(pjHeader, 420, cjPixel);            /* Number of colors */
    PutBe32(pjHeader, 456, 1);                  /* Cross feed transform */
    PutBe32(pjHeader, 460, 1);                  /* Feed transform */
    RasterWrite(pJob, pjHeader, PWG_HEADER_SIZE);

    pjNext = pjLines;
    cyBand = 0;
    yBand = 0;

    for (y = 0; y < cyPage && !pJob->bFailed; y++)
    {
        FillMemory(pjNext, cjLine, 0xFF);

        if (y >= yOffs && y < yOffs + cyPrint)
        {
            ULONG yPrint = y - yOffs;

            if (yPrint >= yBand + cyBand)
            {
                /* Fetch the next part of the page */
                yBand = yPrint;
                cyBand = min(BAND_HEIGHT, cyPrint - yPrint);
                if (bLandscape)
                {
                    /* A line on the upright sheet is a column for the DC */
                    Read.x = yBand;
                    Read.y = 0;
                    Read.cx = cyBand;
                    Read.cy = cxPrint;
                }
                else
                {
                    Read.x = 0;
                    Read.y = yBand;
                    Read.cx = cxPrint;
                    Read.cy = cyBand;
                }
                if (NtGdiExtEscape(hdc, NULL, 0, PAWPRINT_ESC_READPAGE,
                                   sizeof(Read), (LPSTR)&Read,
                                   cxPrint * cyBand * 4, (LPSTR)pjBand) <= 0)
                {
                    DPRINT1("Could not read the page\n");
                    goto Cleanup;
                }
            }

            pjDst = pjNext + xOffs * cjPixel;
            for (x = 0; x < cxPrint; x++)
            {
                if (bLandscape)
                    pjSrc = pjBand + ((cxPrint - 1 - x) * cyBand + (yPrint - yBand)) * 4;
                else
                    pjSrc = pjBand + ((yPrint - yBand) * cxPrint + x) * 4;

                if (cjPixel == 3)
                {
                    pjDst[0] = pjSrc[2];
                    pjDst[1] = pjSrc[1];
                    pjDst[2] = pjSrc[0];
                }
                else
                {
                    pjDst[0] = (BYTE)((pjSrc[2] * 77 + pjSrc[1] * 150 + pjSrc[0] * 29) >> 8);
                }
                pjDst += cjPixel;
            }
        }

        if (pjPending && cRepeat < 256 && !memcmp(pjPending, pjNext, cjLine))
        {
            cRepeat++;
            continue;
        }

        if (pjPending)
            RasterWriteLine(pJob, pjPending, cxPage, cjPixel, cRepeat);

        /* The line just built now waits, the other buffer is free */
        pjPending = pjNext;
        pjNext = (pjPending == pjLines) ? pjLines + cjLine : pjLines;
        cRepeat = 1;
    }

    if (pjPending)
        RasterWriteLine(pJob, pjPending, cxPage, cjPixel, cRepeat);
    RasterFlush(pJob);
    bSuccess = !pJob->bFailed;

Cleanup:
    if (pjLines) HeapFree(GetProcessHeap(), 0, pjLines);
    if (pjBand) HeapFree(GetProcessHeap(), 0, pjBand);
    if (pjHeader) HeapFree(GetProcessHeap(), 0, pjHeader);
    if (pJob) HeapFree(GetProcessHeap(), 0, pJob);
    return bSuccess;
}

/* EOF */
