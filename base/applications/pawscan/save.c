/*
 * PROJECT:     PawOS Scan
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Pages as files, on the screen and on paper
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#define COBJMACROS
#include "pawscan.h"
#include <objbase.h>
#include <gdiplus.h>

/** Finds out how big the picture is, without unpacking it. */
BOOL
ReadJpegSize(PPAGE pPage)
{
    const BYTE *pj = pPage->pj;
    ULONG cj = pPage->cj, cjPart, off = 2;
    BYTE bMarker;

    if (cj < 4 || pj[0] != 0xFF || pj[1] != 0xD8)
        return FALSE;

    while (off + 4 <= cj)
    {
        if (pj[off] != 0xFF)
            return FALSE;
        bMarker = pj[off + 1];
        if (bMarker == 0xFF)
        {
            off++;
            continue;
        }
        off += 2;
        if (bMarker == 0x01 || (bMarker >= 0xD0 && bMarker <= 0xD8))
            continue;
        if (off + 2 > cj)
            return FALSE;
        cjPart = (pj[off] << 8) | pj[off + 1];
        if (cjPart < 2 || off + cjPart > cj)
            return FALSE;

        if (bMarker == 0xE0 && cjPart >= 14 && !memcmp(pj + off + 2, "JFIF", 5) && !pPage->ulDpi)
        {
            pPage->ulDpi = (pj[off + 10] << 8) | pj[off + 11];
            if (pj[off + 9] == 2)
                pPage->ulDpi = (pPage->ulDpi * 254 + 50) / 100;
            else if (pj[off + 9] != 1)
                pPage->ulDpi = 0;
        }
        else if (bMarker >= 0xC0 && bMarker <= 0xCF && bMarker != 0xC4 && bMarker != 0xC8 && bMarker != 0xCC)
        {
            if (cjPart < 8)
                return FALSE;
            pPage->ulHeight = (pj[off + 3] << 8) | pj[off + 4];
            pPage->ulWidth = (pj[off + 5] << 8) | pj[off + 6];
            pPage->cComponents = pj[off + 7];
            return pPage->ulWidth && pPage->ulHeight && (pPage->cComponents == 1 || pPage->cComponents == 3);
        }
        else if (bMarker == 0xDA || bMarker == 0xD9)
        {
            return FALSE;
        }
        off += cjPart;
    }
    return FALSE;
}

/* PDF ***********************************************************************/

typedef struct _WRITER
{
    HANDLE hFile;
    ULONGLONG off;
    BOOL bFailed;
} WRITER, *PWRITER;

static VOID
Put(PWRITER pWriter, const VOID *pv, DWORD cb)
{
    DWORD cbWritten;

    if (!pWriter->bFailed && (!WriteFile(pWriter->hFile, pv, cb, &cbWritten, NULL) || cbWritten != cb))
        pWriter->bFailed = TRUE;
    pWriter->off += cb;
}

static VOID
PutText(PWRITER pWriter, PCSTR pszFormat, ...)
{
    CHAR sz[512];
    va_list Arguments;

    va_start(Arguments, pszFormat);
    StringCbVPrintfA(sz, sizeof(sz), pszFormat, Arguments);
    va_end(Arguments);
    Put(pWriter, sz, (DWORD)strlen(sz));
}

static BOOL
EndFile(PWRITER pWriter, PCWSTR pwszFile)
{
    if (!CloseHandle(pWriter->hFile))
        pWriter->bFailed = TRUE;
    if (pWriter->bFailed)
        DeleteFileW(pwszFile);
    return !pWriter->bFailed;
}

/** PDF takes JPEG pictures the way they are, so every page is one picture as large as the paper was. */
BOOL
SavePdf(PCWSTR pwszFile, const PAGE *pPages, ULONG cPages)
{
    CHAR szContent[128];
    ULONG cObjects = 2 + cPages * 3, i, ulHeight, ulWidth;
    ULONGLONG *poff, offTable;
    WRITER Writer = { 0 };

    poff = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (cObjects + 1) * sizeof(*poff));
    if (!poff)
        return FALSE;

    Writer.hFile = CreateFileW(pwszFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (Writer.hFile == INVALID_HANDLE_VALUE)
    {
        HeapFree(GetProcessHeap(), 0, poff);
        return FALSE;
    }

    PutText(&Writer, "%%PDF-1.4\n%%\xE2\xE3\xCF\xD3\n");
    poff[1] = Writer.off;
    PutText(&Writer, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    poff[2] = Writer.off;
    PutText(&Writer, "2 0 obj\n<< /Type /Pages /Count %lu /Kids [", cPages);
    for (i = 0; i < cPages; i++)
        PutText(&Writer, " %lu 0 R", 3 + i * 3);
    PutText(&Writer, " ] >>\nendobj\n");

    for (i = 0; i < cPages; i++)
    {
        /* Hundredths of a point, there are 72 points in an inch */
        ulWidth = (ULONG)((ULONGLONG)pPages[i].ulWidth * 7200 / pPages[i].ulDpi);
        ulHeight = (ULONG)((ULONGLONG)pPages[i].ulHeight * 7200 / pPages[i].ulDpi);

        poff[3 + i * 3] = Writer.off;
        PutText(&Writer, "%lu 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %lu.%02lu %lu.%02lu] /Contents %lu 0 R "
                "/Resources << /ProcSet [/PDF /ImageB /ImageC] /XObject << /Im0 %lu 0 R >> >> >>\nendobj\n",
                3 + i * 3, ulWidth / 100, ulWidth % 100, ulHeight / 100, ulHeight % 100, 4 + i * 3, 5 + i * 3);

        StringCbPrintfA(szContent, sizeof(szContent), "q %lu.%02lu 0 0 %lu.%02lu 0 0 cm /Im0 Do Q",
                        ulWidth / 100, ulWidth % 100, ulHeight / 100, ulHeight % 100);
        poff[4 + i * 3] = Writer.off;
        PutText(&Writer, "%lu 0 obj\n<< /Length %lu >>\nstream\n%s\nendstream\nendobj\n",
                4 + i * 3, (ULONG)strlen(szContent), szContent);

        poff[5 + i * 3] = Writer.off;
        PutText(&Writer, "%lu 0 obj\n<< /Type /XObject /Subtype /Image /Width %lu /Height %lu /ColorSpace /%s "
                "/BitsPerComponent 8 /Filter /DCTDecode /Length %lu >>\nstream\n",
                5 + i * 3, pPages[i].ulWidth, pPages[i].ulHeight, pPages[i].cComponents == 1 ? "DeviceGray" : "DeviceRGB", pPages[i].cj);
        Put(&Writer, pPages[i].pj, pPages[i].cj);
        PutText(&Writer, "\nendstream\nendobj\n");
    }

    offTable = Writer.off;
    PutText(&Writer, "xref\n0 %lu\n0000000000 65535 f \n", cObjects + 1);
    for (i = 1; i <= cObjects; i++)
        PutText(&Writer, "%010I64u 00000 n \n", poff[i]);
    PutText(&Writer, "trailer\n<< /Size %lu /Root 1 0 R >>\nstartxref\n%I64u\n%%%%EOF\n", cObjects + 1, offTable);

    HeapFree(GetProcessHeap(), 0, poff);
    return EndFile(&Writer, pwszFile);
}

BOOL
SaveJpeg(PCWSTR pwszFile, const PAGE *pPage)
{
    WRITER Writer = { 0 };

    Writer.hFile = CreateFileW(pwszFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (Writer.hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    Put(&Writer, pPage->pj, pPage->cj);
    return EndFile(&Writer, pwszFile);
}

/* PICTURES ******************************************************************/

static GpBitmap *
Unpack(const PAGE *pPage)
{
    GpBitmap *pBitmap = NULL;
    HGLOBAL hMemory = GlobalAlloc(GMEM_MOVEABLE, pPage->cj);
    IStream *pStream;

    if (!hMemory)
        return NULL;
    CopyMemory(GlobalLock(hMemory), pPage->pj, pPage->cj);
    GlobalUnlock(hMemory);

    if (FAILED(CreateStreamOnHGlobal(hMemory, TRUE, &pStream)))
    {
        GlobalFree(hMemory);
        return NULL;
    }
    if (GdipCreateBitmapFromStream(pStream, &pBitmap) != Ok)
        pBitmap = NULL;
    IStream_Release(pStream);
    return pBitmap;
}

BOOL
SavePng(PCWSTR pwszFile, const PAGE *pPage)
{
    static const CLSID PngEncoder = { 0x557cf406, 0x1a04, 0x11d3, { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e } };
    BOOL bOk;
    GpBitmap *pBitmap = Unpack(pPage);

    if (!pBitmap)
        return FALSE;
    GdipBitmapSetResolution(pBitmap, (REAL)pPage->ulDpi, (REAL)pPage->ulDpi);
    bOk = (GdipSaveImageToFile((GpImage*)pBitmap, pwszFile, &PngEncoder, NULL) == Ok);
    GdipDisposeImage((GpImage*)pBitmap);
    return bOk;
}

/** Makes the picture for the window. */
BOOL
MakeSmall(PPAGE pPage, LONG cxMax, LONG cyMax)
{
    GpBitmap *pBitmap = Unpack(pPage);
    GpGraphics *pGraphics = NULL;
    HBITMAP hbmOld;
    HDC hDC, hScreenDC;
    RECT rc;

    if (!pBitmap)
        return FALSE;

    pPage->cxSmall = cxMax;
    pPage->cySmall = MulDiv(pPage->ulHeight, cxMax, pPage->ulWidth);
    if (pPage->cySmall > cyMax)
    {
        pPage->cySmall = cyMax;
        pPage->cxSmall = MulDiv(pPage->ulWidth, cyMax, pPage->ulHeight);
    }
    pPage->cxSmall = max(pPage->cxSmall, 1);
    pPage->cySmall = max(pPage->cySmall, 1);

    hScreenDC = GetDC(NULL);
    hDC = CreateCompatibleDC(hScreenDC);
    pPage->hbmSmall = CreateCompatibleBitmap(hScreenDC, pPage->cxSmall, pPage->cySmall);
    ReleaseDC(NULL, hScreenDC);
    hbmOld = SelectObject(hDC, pPage->hbmSmall);
    SetRect(&rc, 0, 0, pPage->cxSmall, pPage->cySmall);
    FillRect(hDC, &rc, GetStockObject(WHITE_BRUSH));
    if (GdipCreateFromHDC(hDC, &pGraphics) == Ok)
    {
        GdipSetInterpolationMode(pGraphics, InterpolationModeBilinear);
        GdipDrawImageRectRectI(pGraphics, (GpImage*)pBitmap, 0, 0, pPage->cxSmall, pPage->cySmall,
                               0, 0, pPage->ulWidth, pPage->ulHeight, UnitPixel, NULL, NULL, NULL);
        GdipDeleteGraphics(pGraphics);
    }
    SelectObject(hDC, hbmOld);
    DeleteDC(hDC);
    GdipDisposeImage((GpImage*)pBitmap);
    return TRUE;
}

/* PAPER *********************************************************************/

static BOOL
PrintPage(HDC hDC, const PAGE *pPage)
{
    BITMAPINFOHEADER bmih = { sizeof(bmih) };
    BOOL bOk = FALSE;
    BitmapData Data;
    GpBitmap *pBitmap = Unpack(pPage);
    GpRect Rect = { 0, 0, pPage->ulWidth, pPage->ulHeight };
    int cx, cy, cxPaper = GetDeviceCaps(hDC, HORZRES), cyPaper = GetDeviceCaps(hDC, VERTRES);

    if (!pBitmap)
        return FALSE;

    /* As large as it was, unless that doesn't fit */
    cx = MulDiv(pPage->ulWidth, GetDeviceCaps(hDC, LOGPIXELSX), pPage->ulDpi);
    cy = MulDiv(pPage->ulHeight, GetDeviceCaps(hDC, LOGPIXELSY), pPage->ulDpi);
    if (cx > cxPaper)
    {
        cy = MulDiv(cy, cxPaper, cx);
        cx = cxPaper;
    }
    if (cy > cyPaper)
    {
        cx = MulDiv(cx, cyPaper, cy);
        cy = cyPaper;
    }

    if (GdipBitmapLockBits(pBitmap, &Rect, ImageLockModeRead, PixelFormat24bppRGB, &Data) == Ok)
    {
        bmih.biWidth = Data.Width;
        bmih.biHeight = Data.Stride > 0 ? -(LONG)Data.Height : (LONG)Data.Height;
        bmih.biPlanes = 1;
        bmih.biBitCount = 24;
        SetStretchBltMode(hDC, HALFTONE);
        SetBrushOrgEx(hDC, 0, 0, NULL);
        bOk = StretchDIBits(hDC, (cxPaper - cx) / 2, (cyPaper - cy) / 2, cx, cy, 0, 0, Data.Width, Data.Height,
                            Data.Scan0, (BITMAPINFO*)&bmih, DIB_RGB_COLORS, SRCCOPY) != GDI_ERROR;
        GdipBitmapUnlockBits(pBitmap, &Data);
    }
    GdipDisposeImage((GpImage*)pBitmap);
    return bOk;
}

/** FALSE only if something went wrong, not if the user changed their mind. */
BOOL
PrintPages(HWND hWnd, const PAGE *pPages, ULONG cPages)
{
    BOOL bOk = FALSE;
    DOCINFOW DocInfo = { sizeof(DocInfo) };
    HCURSOR hOld;
    PRINTDLGW Dialog = { sizeof(Dialog) };
    ULONG i;

    Dialog.hwndOwner = hWnd;
    Dialog.Flags = PD_RETURNDC | PD_NOPAGENUMS | PD_NOSELECTION | PD_USEDEVMODECOPIESANDCOLLATE;
    if (!PrintDlgW(&Dialog))
        return CommDlgExtendedError() == 0;

    RedrawWindow(Dialog.hwndOwner, NULL, NULL, RDW_UPDATENOW | RDW_ALLCHILDREN);
    hOld = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    DocInfo.lpszDocName = L"Scan";
    if (StartDocW(Dialog.hDC, &DocInfo) > 0)
    {
        bOk = TRUE;
        for (i = 0; i < cPages && bOk; i++)
            bOk = StartPage(Dialog.hDC) > 0 && PrintPage(Dialog.hDC, &pPages[i]) && EndPage(Dialog.hDC) > 0;
        if (!bOk)
            AbortDoc(Dialog.hDC);
        else
            bOk = EndDoc(Dialog.hDC) > 0;
    }
    SetCursor(hOld);

    DeleteDC(Dialog.hDC);
    if (Dialog.hDevMode)
        GlobalFree(Dialog.hDevMode);
    if (Dialog.hDevNames)
        GlobalFree(Dialog.hDevNames);
    return bOk;
}
