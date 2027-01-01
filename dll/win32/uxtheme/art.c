/*
 * PROJECT:     PawOS uxtheme
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Theme pictures at the size of the screen
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * A theme brings its pictures drawn for 100 %. A PawOS theme also brings them
 * drawn for 125 % and more, one pack per size, made by media/pawos/theme.
 * Themes without packs, and sizes without one, get their pictures enlarged.
 *
 * A pack is a resource PAWART "ART<dpi>": ART_HEADER, then ART_ENTRYs, then the
 * pictures. A picture is a zlib stream of its lines, bottom one first, 3 or 4
 * bytes a pixel; every byte is the difference to the byte in the line before.
 */

#include "uxthemep.h"
#define Z_SOLO
#include <zlib.h>

#include <pshpack1.h>
typedef struct _ART_HEADER
{
    DWORD dwMagic;      /* 'PART' */
    WORD wDpi;
    WORD wCount;
} ART_HEADER;

typedef struct _ART_ENTRY
{
    CHAR szName[52];
    WORD wWidth;
    WORD wHeight;
    DWORD dwBytesPerPixel;
    DWORD dwOffset;     /* from the start of the pack */
    DWORD dwSize;
} ART_ENTRY;
#include <poppack.h>

#define ART_MAGIC 0x54524150

/* The size of everything, 96 = 100 %. win32k makes big icons 32 pixels at 96. */
int UXTHEME_GetDpi(void)
{
    int dpi = GetSystemMetrics(SM_CXICON) * 3;
    return (dpi < 96 || dpi > 960) ? 96 : dpi;
}

/* Pixels of the theme to pixels of the screen. Themes are written for 96. */
int UXTHEME_Scale(int value)
{
    int dpi = UXTHEME_GetDpi();
    if (dpi == 96 || value == 0)
        return value;
    return value > 0 ? (value * dpi + 48) / 96 : -((-value * dpi + 48) / 96);
}

static voidpf ArtAlloc(voidpf opaque, uInt items, uInt size)
{
    return HeapAlloc(GetProcessHeap(), 0, (SIZE_T)items * size);
}

static void ArtFree(voidpf opaque, voidpf p)
{
    HeapFree(GetProcessHeap(), 0, p);
}

static HBITMAP CreateArt(int width, int height, int bytes, BYTE **bits, int *stride)
{
    BITMAPINFO bmi;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = bytes * 8;
    bmi.bmiHeader.biCompression = BI_RGB;
    *stride = (width * bytes + 3) & ~3;
    return CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void **)bits, NULL, 0);
}

static HBITMAP LoadArt(HMODULE hTheme, LPCWSTR lpName, int dpi)
{
    WCHAR szPack[16];
    CHAR szName[52];
    HRSRC hRes;
    const BYTE *pack;
    const ART_HEADER *header;
    const ART_ENTRY *entry;
    DWORD size;
    WORD i;
    HBITMAP hbmp;
    BYTE *bits;
    int stride, row, x, y, ret = Z_OK;
    z_stream z;

    wsprintfW(szPack, L"ART%d", dpi);
    if (!(hRes = FindResourceW(hTheme, szPack, L"PAWART")))
        return NULL;
    size = SizeofResource(hTheme, hRes);
    pack = LockResource(LoadResource(hTheme, hRes));
    header = (const ART_HEADER *)pack;
    if (!pack || size < sizeof(*header) || header->dwMagic != ART_MAGIC ||
        size < sizeof(*header) + header->wCount * sizeof(*entry))
        return NULL;

    if (!WideCharToMultiByte(CP_ACP, 0, lpName, -1, szName, sizeof(szName), NULL, NULL))
        return NULL;
    entry = (const ART_ENTRY *)(header + 1);
    for (i = 0; i < header->wCount; i++, entry++)
    {
        if (!lstrcmpiA(entry->szName, szName))
            break;
    }
    if (i == header->wCount || !entry->wWidth || !entry->wHeight ||
        (entry->dwBytesPerPixel != 3 && entry->dwBytesPerPixel != 4) ||
        entry->dwOffset > size || entry->dwSize > size - entry->dwOffset)
        return NULL;

    hbmp = CreateArt(entry->wWidth, entry->wHeight, entry->dwBytesPerPixel, &bits, &stride);
    if (!hbmp)
        return NULL;

    ZeroMemory(&z, sizeof(z));
    z.zalloc = ArtAlloc;
    z.zfree = ArtFree;
    z.next_in = (z_const Bytef *)(pack + entry->dwOffset);
    z.avail_in = entry->dwSize;
    if (inflateInit(&z) != Z_OK)
    {
        DeleteObject(hbmp);
        return NULL;
    }
    row = entry->wWidth * entry->dwBytesPerPixel;
    for (y = 0; y < entry->wHeight; y++, bits += stride)
    {
        z.next_out = bits;
        z.avail_out = row;
        ret = inflate(&z, Z_SYNC_FLUSH);
        if ((ret != Z_OK && ret != Z_STREAM_END) || z.avail_out)
            break;
        if (y)
        {
            for (x = 0; x < row; x++)
                bits[x] += bits[x - stride];
        }
    }
    inflateEnd(&z);
    if (y < entry->wHeight)
    {
        ERR("Damaged picture %s\n", szName);
        DeleteObject(hbmp);
        return NULL;
    }
    return hbmp;
}

/* Makes a picture bigger without mixing its colors, so what is see-through stays
 * see-through. Each of its cells keeps its own whole number of pixels. */
static HBITMAP EnlargeArt(HBITMAP hSource, int from, int to, int cells, BOOL vertical)
{
    DIBSECTION dib;
    HBITMAP hbmp, hCopy = NULL;
    const BYTE *src;
    BYTE *bits;
    int stride, srcstride, bytes, cx, cy, cw, ch, nx, ny, w, h, x, y, sx, sy, n;

    if (GetObjectW(hSource, sizeof(dib), &dib) != sizeof(dib))
        return NULL;
    if (dib.dsBm.bmBitsPixel != 24 && dib.dsBm.bmBitsPixel != 32)
    {
        hCopy = CopyImage(hSource, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
        if (!hCopy)
            return NULL;
        /* Few colors: let GDI turn them into 24 bits */
        {
            HDC hdc1 = CreateCompatibleDC(NULL), hdc2 = CreateCompatibleDC(NULL);
            HBITMAP hTrue = CreateArt(dib.dsBm.bmWidth, dib.dsBm.bmHeight, 3, &bits, &stride);
            HGDIOBJ old1 = SelectObject(hdc1, hCopy), old2 = SelectObject(hdc2, hTrue);
            BitBlt(hdc2, 0, 0, dib.dsBm.bmWidth, dib.dsBm.bmHeight, hdc1, 0, 0, SRCCOPY);
            SelectObject(hdc1, old1);
            SelectObject(hdc2, old2);
            DeleteDC(hdc1);
            DeleteDC(hdc2);
            DeleteObject(hCopy);
            hCopy = hTrue;
        }
        GdiFlush();
        if (!hCopy || GetObjectW(hCopy, sizeof(dib), &dib) != sizeof(dib))
            return NULL;
    }

    nx = vertical ? 1 : max(cells, 1);
    ny = vertical ? max(cells, 1) : 1;
    cw = dib.dsBm.bmWidth / nx;
    ch = dib.dsBm.bmHeight / ny;
    if (!cw || !ch)
    {
        nx = ny = 1;
        cw = dib.dsBm.bmWidth;
        ch = dib.dsBm.bmHeight;
    }
    cx = max(1, (cw * to + from / 2) / from);
    cy = max(1, (ch * to + from / 2) / from);
    w = cx * nx;
    h = cy * ny;
    bytes = dib.dsBm.bmBitsPixel / 8;
    srcstride = dib.dsBm.bmWidthBytes;
    src = dib.dsBm.bmBits;

    hbmp = CreateArt(w, h, bytes, &bits, &stride);
    if (hbmp)
    {
        for (y = 0; y < h; y++)
        {
            /* counted from the top, the lines are stored bottom first */
            sy = (y / cy) * ch + (y % cy) * ch / cy;
            for (x = 0; x < w; x++)
            {
                const BYTE *s;
                BYTE *d = bits + (h - 1 - y) * stride + x * bytes;
                sx = (x / cx) * cw + (x % cx) * cw / cx;
                s = src + (dib.dsBm.bmHeight - 1 - sy) * srcstride + sx * bytes;
                for (n = 0; n < bytes; n++)
                    d[n] = s[n];
            }
        }
    }
    if (hCopy)
        DeleteObject(hCopy);
    return hbmp;
}

/*
 * The picture for a size other than 100 %: drawn for it if the theme has that, else enlarged.
 * cells: how many pictures there are in it, below each other (vertical) or side by side.
 */
HBITMAP UXTHEME_LoadArt(HMODULE hTheme, LPCWSTR lpName, int dpi, int cells, BOOL vertical)
{
    HBITMAP hbmp, hSource;
    int part;

    if ((hbmp = LoadArt(hTheme, lpName, dpi)))
        return hbmp;

    /* a half or a third of the size, made two or three times as big, stays sharp */
    for (part = 2; part <= 5; part++)
    {
        if (dpi % part == 0 && dpi / part > 96 && (hSource = LoadArt(hTheme, lpName, dpi / part)))
        {
            hbmp = EnlargeArt(hSource, dpi / part, dpi, cells, vertical);
            DeleteObject(hSource);
            return hbmp;
        }
    }

    hSource = LoadImageW(hTheme, lpName, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
    if (!hSource)
        return NULL;
    hbmp = EnlargeArt(hSource, 96, dpi, cells, vertical);
    DeleteObject(hSource);
    return hbmp;
}
