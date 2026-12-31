/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Makes a picture smaller, every old dot weighed by how much of it falls into the new one
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Builds on any computer: see tests/shrink_test.cpp
 */

#pragma once

/* 4 bytes for each dot. stride may be below zero. cx <= w and cy <= h */
static inline BOOL ShrinkFine(const BYTE *src, INT stride, UINT w, UINT h, DWORD *to, INT cx, INT cy)
{
    float *row = (float *)calloc((size_t)cx * 4, sizeof(float)), *sum = (float *)calloc((size_t)cx * 4, sizeof(float));
    double fx = (double)cx / w, fy = (double)cy / h;
    INT out = 0;
    BOOL done = row && sum;
    for (UINT y = 0; done && y < h && out < cy; y++)
    {
        const BYTE *p = src + (ptrdiff_t)y * stride;
        memset(row, 0, (size_t)cx * 4 * sizeof(float));
        for (UINT x = 0; x < w; x++, p += 4)
        {
            /* one old dot reaches into two new ones at most */
            double left = x * fx, right = left + fx;
            INT a = (INT)left, b = (INT)right;
            float first = (float)fx, second = 0;
            if (b > a)
            {
                second = (float)(right - b);
                first = (float)(b - left);
            }
            if (a < cx)
            {
                for (INT i = 0; i < 4; i++)
                    row[a * 4 + i] += p[i] * first;
            }
            if (second > 0 && b < cx)
            {
                for (INT i = 0; i < 4; i++)
                    row[b * 4 + i] += p[i] * second;
            }
        }
        double top = y * fy, bottom = top + fy;
        BOOL ends = bottom >= out + 1 - 1e-9 || y == h - 1;
        float here = (float)(ends ? out + 1 - top : fy), next = (float)(ends ? bottom - (out + 1) : 0);
        for (INT i = 0; i < cx * 4; i++)
            sum[i] += row[i] * here;
        if (ends)
        {
            BYTE *line = (BYTE *)(to + (size_t)out * cx);
            for (INT i = 0; i < cx * 4; i++)
            {
                float v = sum[i] + 0.5f;
                line[i] = (BYTE)(v < 0 ? 0 : v > 255 ? 255 : v);
                sum[i] = next > 1e-6f ? row[i] * next : 0;
            }
            out++;
        }
    }
    free(row);
    free(sum);
    return done;
}
