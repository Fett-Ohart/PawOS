/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Loads a strip of toolbar pictures in the size that fits "Size of everything"
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * A strip is a row of square 32-bit pictures. Resource Id holds them at 100%,
 * Id + 2000 at 200% and Id + 3000 at 300%. Sizes in between are made smaller
 * from the next bigger strip, so nothing is ever blown up below 300%.
 */
#pragma once

#include <commctrl.h>

/* A size planned for 96 dpi, in real pixels. The icon size says how big everything is */
static __inline INT PawStrip_Scale(INT Size)
{
    return MulDiv(Size, GetSystemMetrics(SM_CXICON), 32);
}

static __inline HBITMAP PawStrip_Shrink(const BYTE *Src, LONG SrcStride, INT From, INT To, INT Count)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), To * Count, To, 1, 32, BI_RGB } };
    DWORD *Dst;
    HBITMAP hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void **)&Dst, NULL, 0);
    INT n, x, y, sx, sy, c;

    if (!hbm)
        return NULL;

    /* Every new pixel is the average of the old area under it; colors count by how solid they are */
    for (n = 0; n < Count; n++)
        for (y = 0; y < To; y++)
            for (x = 0; x < To; x++)
            {
                INT x1 = x * From, x2 = x1 + From, y1 = y * From, y2 = y1 + From;
                ULONGLONG sum[4] = { 0 }, all = 0;
                BYTE *d = (BYTE *)&Dst[y * To * Count + n * To + x];

                for (sy = y1 / To; sy * To < y2; sy++)
                    for (sx = x1 / To; sx * To < x2; sx++)
                    {
                        const BYTE *s = Src + sy * SrcStride + (n * From + sx) * 4;
                        ULONGLONG w = (ULONGLONG)(min(x2, (sx + 1) * To) - max(x1, sx * To)) *
                                      (min(y2, (sy + 1) * To) - max(y1, sy * To));
                        all += w;
                        sum[3] += w * s[3];
                        for (c = 0; c < 3; c++)
                            sum[c] += w * s[3] * s[c];
                    }
                for (c = 0; c < 3; c++)
                    d[c] = sum[3] ? (BYTE)((sum[c] + sum[3] / 2) / sum[3]) : 0;
                d[3] = (BYTE)((sum[3] + all / 2) / all);
            }
    return hbm;
}

/* Size is the size of one picture at 100% */
static __inline HIMAGELIST PawStrip_Load(HINSTANCE hInst, UINT Id, INT Size)
{
    INT want = PawStrip_Scale(Size), step;
    HIMAGELIST himl = NULL;

    for (step = want <= Size ? 1 : 2; step <= 3 && !himl; step++)
    {
        HBITMAP hbm, small_ = NULL;
        DIBSECTION ds;

        if (step < 3 && want > Size * step)
            continue;
        hbm = (HBITMAP)LoadImageW(hInst, MAKEINTRESOURCEW(step == 1 ? Id : Id + step * 1000),
                                  IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
        if (!hbm)
            continue;
        if (GetObjectW(hbm, sizeof(ds), &ds) == sizeof(ds) && ds.dsBm.bmBitsPixel == 32 && ds.dsBm.bmBits)
        {
            INT from = ds.dsBm.bmHeight, count = ds.dsBm.bmWidth / from;
            INT to = min(want, from);

            if (to != from)
                small_ = PawStrip_Shrink((const BYTE *)ds.dsBm.bmBits, ds.dsBm.bmWidthBytes, from, to, count);
            himl = ImageList_Create(to, to, ILC_COLOR32 | ILC_MASK, count, 0);
            if (himl)
                ImageList_Add(himl, small_ ? small_ : hbm, NULL);
        }
        if (small_)
            DeleteObject(small_);
        DeleteObject(hbm);
    }

    if (!himl)
        himl = ImageList_LoadImageW(hInst, MAKEINTRESOURCEW(Id), Size, 0, RGB(255, 0, 255), IMAGE_BITMAP, LR_CREATEDIBSECTION);
    return himl;
}
