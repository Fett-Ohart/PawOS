/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the peek window and the smaller copies both need to know about pictures
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include <gdiplus.h>
using namespace Gdiplus;
using namespace DllExports;

int Smaller_Run();      /* smaller.cpp */

static inline BOOL IsOneOf(LPCWSTR path, LPCWSTR list)
{
    LPCWSTR ext = PathFindExtensionW(path);
    INT length = lstrlenW(ext);
    for (LPCWSTR p = length > 1 ? list : L""; *p; p += lstrlenW(p) + 1)
    {
        if (!lstrcmpiW(p, ext))
            return TRUE;
    }
    return FALSE;
}

/* Finds the orientation in the notes a camera puts at the start of a JPEG: 1 (as it is) to 8 */
static inline WORD WhichWayUp(LPCWSTR path)
{
    const DWORD size = 128 * 1024;
    WORD way = 1;
    DWORD got = 0;
    HANDLE hFile = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return way;
    BYTE *raw = (BYTE *)malloc(size);
    if (!raw || !ReadFile(hFile, raw, size, &got, NULL))
        got = 0;
    CloseHandle(hFile);
    for (DWORD at = 2; at + 4 < got && raw[at] == 0xFF && raw[at + 1] != 0xDA;)
    {
        DWORD length = (raw[at + 2] << 8) | raw[at + 3], end = at + 2 + length;
        const BYTE *tiff = raw + at + 10;
        if (length < 2 || end > got)
            break;
        if (raw[at + 1] == 0xE1 && length > 24 && !memcmp(raw + at + 4, "Exif\0", 6))
        {
            BOOL big = tiff[0] == 'M';
            DWORD room = end - (at + 10);
            #define GET16(p) (big ? ((p)[0] << 8) | (p)[1] : ((p)[1] << 8) | (p)[0])
            DWORD dir = big ? (tiff[4] << 24) | (tiff[5] << 16) | (tiff[6] << 8) | tiff[7]
                            : (tiff[7] << 24) | (tiff[6] << 16) | (tiff[5] << 8) | tiff[4];
            if (dir < room - 2)
            {
                DWORD count = GET16(tiff + dir);
                for (DWORD i = 0; i < count && dir + 2 + (i + 1) * 12 <= room; i++)
                {
                    const BYTE *entry = tiff + dir + 2 + i * 12;
                    if (GET16(entry) == 0x0112)
                        way = (WORD)GET16(entry + 8);
                }
            }
            #undef GET16
            break;
        }
        at = end;
    }
    free(raw);
    return way >= 1 && way <= 8 ? way : 1;
}

/* Makes a big picture smaller with every pixel weighed in. GDI+ only looks at a few of them, which makes photos crawl */
static inline BOOL Shrink(GpImage *image, UINT w, UINT h, DWORD *bits, INT cx, INT cy)
{
    BitmapData data = { 0 };
    GpRect all(0, 0, w, h);
    if (GdipBitmapLockBits((GpBitmap *)image, &all, ImageLockModeRead, PixelFormat32bppPARGB, &data) != Ok)
        return FALSE;
    DWORD *sums = (DWORD *)malloc(cx * 5 * sizeof(DWORD));
    INT *column = (INT *)malloc(w * sizeof(INT));
    if (sums && column)
    {
        for (UINT x = 0; x < w; x++)
            column[x] = (INT)((ULONGLONG)x * cx / w) * 5;
        for (INT y = 0; y < cy; y++)
        {
            UINT from = (UINT)((ULONGLONG)y * h / cy), to = max(from + 1, (UINT)((ULONGLONG)(y + 1) * h / cy));
            /* very big pictures: at most 8 rows for each new one, so the sums can't overflow and it stays quick */
            UINT step = max(1u, (to - from) / 8);
            ZeroMemory(sums, cx * 5 * sizeof(DWORD));
            for (UINT j = from; j < to; j += step)
            {
                const DWORD *line = (const DWORD *)((const BYTE *)data.Scan0 + (INT_PTR)j * data.Stride);
                for (UINT x = 0; x < w; x++)
                {
                    DWORD c = line[x], *sum = sums + column[x];
                    sum[0] += c & 255;
                    sum[1] += (c >> 8) & 255;
                    sum[2] += (c >> 16) & 255;
                    sum[3] += c >> 24;
                    sum[4]++;
                }
            }
            for (INT x = 0; x < cx; x++)
            {
                const DWORD *sum = sums + x * 5;
                DWORD n = max(1u, sum[4]);
                bits[y * cx + x] = ((sum[3] / n) << 24) | ((sum[2] / n) << 16) | ((sum[1] / n) << 8) | (sum[0] / n);
            }
        }
    }
    BOOL done = sums && column;
    free(sums);
    free(column);
    GdipBitmapUnlockBits((GpBitmap *)image, &data);
    return done;
}

/* Phones say which way is up instead of turning the picture */
static inline void TurnUpright(GpImage *image, LPCWSTR path)
{
    static const RotateFlipType turns[] = { RotateNoneFlipNone, RotateNoneFlipX, Rotate180FlipNone, Rotate180FlipX,
                                            Rotate90FlipX, Rotate90FlipNone, Rotate270FlipX, Rotate270FlipNone };
    WORD way = IsOneOf(path, L".jpg\0.jpeg\0.jpe\0.jfif\0") ? WhichWayUp(path) : 1;
    if (way > 1)
        GdipImageRotateFlip(image, turns[way - 1]);
}
