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

/*
 * Single pictures: logos, banners, the tall ones in wizards. PawPicture_Load gives the picture in
 * the size that fits. Resource Id is the picture at 100%; Id + 2000 and Id + 3000, if they are
 * there, are the same drawn two and three times as big. The result is a 32-bit DIB section.
 */

/* One line: each new pixel is a weighted average of the old ones around it. Works both ways. */
static __inline VOID PawPicture_Line(const BYTE *Src, INT SrcStep, INT From, BYTE *Dst, INT DstStep, INT To)
{
    INT reach = max(From, To), i, x, c;

    for (i = 0; i < To; i++)
    {
        /* Everything is counted in 1/(2 * To) of an old pixel */
        LONGLONG middle = (LONGLONG)(2 * i + 1) * From, sum[4] = { 0 }, all = 0;
        INT first = (INT)((middle - 2 * (LONGLONG)reach) / (2 * To)) - 1, last = (INT)((middle + 2 * (LONGLONG)reach) / (2 * To)) + 1;

        for (x = first; x <= last; x++)
        {
            LONGLONG far_ = (LONGLONG)(2 * x + 1) * To - middle, w;
            const BYTE *s = Src + (INT_PTR)min(max(x, 0), From - 1) * SrcStep;

            w = 2 * (LONGLONG)reach - (far_ < 0 ? -far_ : far_);
            if (w <= 0)
                continue;
            all += w;
            for (c = 0; c < 4; c++)
                sum[c] += w * s[c];
        }
        for (c = 0; c < 4; c++)
            Dst[(INT_PTR)i * DstStep + c] = (BYTE)((sum[c] + all / 2) / all);
    }
}

/* A copy in another size. The colors of a picture with see-through parts are already multiplied by them. */
static __inline HBITMAP PawPicture_Resize(HBITMAP hbm, INT cx, INT cy)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), 0, 0, 1, 32, BI_RGB } };
    BYTE *src, *half, *dst;
    HBITMAP hbmNew = NULL;
    BITMAP bm;
    HDC hdc;
    INT i;

    if (!GetObjectW(hbm, sizeof(bm), &bm) || cx <= 0 || cy <= 0)
        return NULL;

    src = (BYTE *)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)bm.bmWidth * bm.bmHeight * 4);
    half = (BYTE *)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)cx * bm.bmHeight * 4);
    hdc = CreateCompatibleDC(NULL);
    bmi.bmiHeader.biWidth = bm.bmWidth;
    bmi.bmiHeader.biHeight = -bm.bmHeight;
    if (src && half && hdc && GetDIBits(hdc, hbm, 0, bm.bmHeight, src, &bmi, DIB_RGB_COLORS))
    {
        bmi.bmiHeader.biWidth = cx;
        bmi.bmiHeader.biHeight = -cy;
        bmi.bmiHeader.biSizeImage = 0;
        hbmNew = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void **)&dst, NULL, 0);
        if (hbmNew)
        {
            for (i = 0; i < bm.bmHeight; i++)
                PawPicture_Line(src + (SIZE_T)i * bm.bmWidth * 4, 4, bm.bmWidth, half + (SIZE_T)i * cx * 4, 4, cx);
            for (i = 0; i < cx; i++)
                PawPicture_Line(half + i * 4, cx * 4, bm.bmHeight, dst + i * 4, cx * 4, cy);
        }
    }
    if (hdc)
        DeleteDC(hdc);
    if (src)
        HeapFree(GetProcessHeap(), 0, src);
    if (half)
        HeapFree(GetProcessHeap(), 0, half);
    return hbmNew;
}

/* cx and cy are the size in real pixels, or 0 for the picture's own size times the scale */
static __inline HBITMAP PawPicture_LoadSize(HINSTANCE hInst, LPCWSTR Name, INT cx, INT cy)
{
    HBITMAP hbm = (HBITMAP)LoadImageW(hInst, Name, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION), hbmNew;
    BITMAP bm;

    if (!hbm || !GetObjectW(hbm, sizeof(bm), &bm))
        return hbm;
    if (!cx || !cy)
    {
        cx = PawStrip_Scale(bm.bmWidth);
        cy = PawStrip_Scale(bm.bmHeight);
    }
    if (cx == bm.bmWidth && cy == bm.bmHeight)
        return hbm;

    if (IS_INTRESOURCE(Name) && cy > bm.bmHeight)
    {
        UINT step = cy > 2 * bm.bmHeight ? 3 : 2, i;
        BITMAP bmNew;

        /* The one that is just big enough, or else the other */
        for (i = 0, hbmNew = NULL; i < 2 && !hbmNew; i++, step = 5 - step)
        {
            hbmNew = (HBITMAP)LoadImageW(hInst, MAKEINTRESOURCEW(LOWORD(Name) + step * 1000), IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);

            /* Another program may use that number for something else */
            if (hbmNew && (!GetObjectW(hbmNew, sizeof(bmNew), &bmNew) ||
                           bmNew.bmWidth != bm.bmWidth * (LONG)step || bmNew.bmHeight != bm.bmHeight * (LONG)step))
            {
                DeleteObject(hbmNew);
                hbmNew = NULL;
            }
        }
        if (hbmNew)
        {
            DeleteObject(hbm);
            hbm = hbmNew;
            if (GetObjectW(hbm, sizeof(bm), &bm) && cx == bm.bmWidth && cy == bm.bmHeight)
                return hbm;
        }
    }
    hbmNew = PawPicture_Resize(hbm, cx, cy);
    if (!hbmNew)
        return hbm;
    DeleteObject(hbm);
    return hbmNew;
}

static __inline HBITMAP PawPicture_Load(HINSTANCE hInst, UINT Id)
{
    return PawPicture_LoadSize(hInst, MAKEINTRESOURCEW(Id), 0, 0);
}

/* For a picture that a dialog template names itself: puts the fitting size into the control */
static __inline VOID PawPicture_SetControl(HWND hCtl, HINSTANCE hInst, UINT Id, BOOL FillControl)
{
    HBITMAP hbm;
    RECT rc = { 0 };

    if (!hCtl || PawStrip_Scale(96) == 96)
        return;
    if (FillControl)
        GetClientRect(hCtl, &rc);
    hbm = PawPicture_LoadSize(hInst, MAKEINTRESOURCEW(Id), rc.right, rc.bottom);
    hbm = (HBITMAP)SendMessageW(hCtl, STM_SETIMAGE, IMAGE_BITMAP, (LPARAM)hbm);
    if (hbm)
        DeleteObject(hbm);
}

static __inline VOID PawPicture_Set(HWND hDlg, INT ControlId, HINSTANCE hInst, UINT Id, BOOL FillControl)
{
    PawPicture_SetControl(GetDlgItem(hDlg, ControlId), hInst, Id, FillControl);
}
