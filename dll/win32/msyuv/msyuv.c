/*
 * PROJECT:     PawOS system libraries
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Video for Windows decoder for the kinds of pictures that
 *              cameras send: YUY2, UYVY, NV12 and Motion JPEG
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * DirectShow uses it too, through its "AVI Decompressor", whenever a program
 * wants plain colors from a camera.
 */

#include <stdarg.h>

#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <mmsystem.h>
#include <vfw.h>

#include <camclient.h>

static LONG GetStride(const BITMAPINFOHEADER *Header)
{
    return ((Header->biWidth * Header->biBitCount + 31) / 32) * 4;
}

static BOOL GetFormat(const BITMAPINFOHEADER *In, PAWCAM_FORMAT *Format)
{
    ZeroMemory(Format, sizeof(*Format));
    Format->FourCC = In->biCompression;
    Format->Width = In->biWidth;
    Format->Height = abs(In->biHeight);

    /* The limits keep the sizes below within 32 bits */
    return In->biWidth > 0 && In->biWidth <= 16384 && Format->Height && Format->Height <= 16384 &&
           CamCanConvert(Format);
}

static LRESULT Query(const BITMAPINFOHEADER *In, const BITMAPINFOHEADER *Out)
{
    PAWCAM_FORMAT Format;

    if (!In || !GetFormat(In, &Format))
        return ICERR_BADFORMAT;

    if (Out && (Out->biCompression != BI_RGB || (Out->biBitCount != 24 && Out->biBitCount != 32) ||
                Out->biWidth != In->biWidth || abs(Out->biHeight) != abs(In->biHeight)))
    {
        return ICERR_BADFORMAT;
    }

    return ICERR_OK;
}

static LRESULT GetOutput(const BITMAPINFOHEADER *In, BITMAPINFOHEADER *Out)
{
    if (Query(In, NULL) != ICERR_OK)
        return ICERR_BADFORMAT;
    if (!Out)
        return sizeof(*Out);

    ZeroMemory(Out, sizeof(*Out));
    Out->biSize = sizeof(*Out);
    Out->biWidth = In->biWidth;
    Out->biHeight = abs(In->biHeight);
    Out->biPlanes = 1;
    Out->biBitCount = 24;
    Out->biCompression = BI_RGB;
    Out->biSizeImage = GetStride(Out) * Out->biHeight;
    return ICERR_OK;
}

static LRESULT Decompress(const BITMAPINFOHEADER *In, const BYTE *Data, const BITMAPINFOHEADER *Out, BYTE *Bits)
{
    PAWCAM_FORMAT Format;
    LONG Stride;

    if (Query(In, Out) != ICERR_OK || !Data || !Out || !Bits)
        return ICERR_BADFORMAT;

    GetFormat(In, &Format);
    Stride = GetStride(Out);
    if (Out->biHeight > 0)
    {
        /* The lowest line comes first */
        Bits += Stride * (Out->biHeight - 1);
        Stride = -Stride;
    }

    /* A damaged picture isn't worth stopping the video for: the last one stays */
    CamToBgr(&Format, Data, In->biSizeImage, Bits, Stride, Out->biBitCount / 8);
    return ICERR_OK;
}

static LRESULT GetInfo(ICINFO *Info, DWORD Size)
{
    if (!Info)
        return sizeof(*Info);
    if (Size < sizeof(*Info))
        return 0;

    ZeroMemory(Info, sizeof(*Info));
    Info->dwSize = sizeof(*Info);
    Info->fccType = ICTYPE_VIDEO;
    Info->fccHandler = mmioFOURCC('Y', 'U', 'Y', '2');
    Info->dwVersionICM = ICVERSION;
    lstrcpynW(Info->szName, L"Camera", ARRAYSIZE(Info->szName));
    lstrcpynW(Info->szDescription, L"Camera pictures", ARRAYSIZE(Info->szDescription));
    return sizeof(*Info);
}

LRESULT WINAPI DriverProc(DWORD_PTR Id, HDRVR Driver, UINT Message, LPARAM lParam1, LPARAM lParam2)
{
    switch (Message)
    {
        case DRV_LOAD:
        case DRV_FREE:
        case DRV_ENABLE:
        case DRV_DISABLE:
        case DRV_CLOSE:
            return 1;

        case DRV_OPEN:
        {
            const ICOPEN *Open = (const ICOPEN *)lParam2;

            /* There is nothing to remember between pictures */
            return !Open || Open->fccType == ICTYPE_VIDEO;
        }

        case ICM_GETINFO:
            return GetInfo((ICINFO *)lParam1, (DWORD)lParam2);

        case ICM_DECOMPRESS_QUERY:
            return Query((const BITMAPINFOHEADER *)lParam1, (const BITMAPINFOHEADER *)lParam2);

        case ICM_DECOMPRESS_GET_FORMAT:
            return GetOutput((const BITMAPINFOHEADER *)lParam1, (BITMAPINFOHEADER *)lParam2);

        case ICM_DECOMPRESS_BEGIN:
            return Query((const BITMAPINFOHEADER *)lParam1, (const BITMAPINFOHEADER *)lParam2);

        case ICM_DECOMPRESS:
        {
            const ICDECOMPRESS *Job = (const ICDECOMPRESS *)lParam1;
            return Decompress(Job->lpbiInput, Job->lpInput, Job->lpbiOutput, Job->lpOutput);
        }

        case ICM_DECOMPRESS_END:
            return ICERR_OK;
    }

    if (Message < DRV_USER)
        return DefDriverProc(Id, Driver, Message, lParam1, lParam2);
    return ICERR_UNSUPPORTED;
}
