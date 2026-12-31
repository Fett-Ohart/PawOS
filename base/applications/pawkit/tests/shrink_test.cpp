/* g++ -O2 -Wall -Wextra tests/shrink_test.cpp -o /tmp/shrink_test && /tmp/shrink_test */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <math.h>
#include <vector>
typedef int BOOL, INT;
typedef unsigned UINT, DWORD;
typedef unsigned char BYTE;
#include "../shrink.h"

int main()
{
    int failed = 0;
    /* one color stays that color, and a slope stays a slope, at every size */
    for (UINT w = 1; w < 90; w += 4)
        for (UINT h = 1; h < 60; h += 7)
            for (INT cx = 1; cx <= (INT)w; cx += 3)
                for (INT cy = 1; cy <= (INT)h; cy += 2)
                {
                    std::vector<DWORD> from(w * h), to(cx * cy, 0);
                    for (UINT y = 0; y < h; y++)
                        for (UINT x = 0; x < w; x++)
                            from[y * w + x] = 0xFF0000C8 | (x * 2 << 16) | (y * 4 << 8);
                    ShrinkFine((BYTE *)&from[0], w * 4, w, h, &to[0], cx, cy);
                    for (INT y = 0; y < cy; y++)
                        for (INT x = 0; x < cx; x++)
                        {
                            DWORD c = to[y * cx + x];
                            double red = ((x + 0.5) * w / cx - 0.5) * 2, green = ((y + 0.5) * h / cy - 0.5) * 4;
                            if ((c >> 24) != 255 || (c & 255) != 200 || fabs(((c >> 16) & 255) - red) > 1.01 || fabs(((c >> 8) & 255) - green) > 1.51)
                                failed++;
                        }
                }
    printf(failed ? "FAILED: %d\n" : "all passed\n", failed);
    return failed != 0;
}
