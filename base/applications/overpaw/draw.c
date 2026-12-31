/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Soft shapes, pictures and text drawn by the processor
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#include "overpaw.h"
#include <math.h>

static const BYTE *Pics;
static struct { int size, px; HFONT font; } Fonts[24];
static BOOL HaveFont;

static float minf(float a, float b) { return a < b ? a : b; }
static float maxf(float a, float b) { return a > b ? a : b; }
static float unit(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

BOOL draw_start(HINSTANCE inst)
{
    HRSRC r = FindResourceW(inst, MAKEINTRESOURCEW(IDR_PICS), (LPCWSTR)RT_RCDATA);
    int id;

    if (!r || SizeofResource(inst, r) < PIC_COUNT * PIC_SIZE * PIC_SIZE * 4)
        return FALSE;
    Pics = LockResource(LoadResource(inst, r));
    HaveFont = TRUE;
    for (id = IDR_REGULAR; id <= IDR_BOLD; id++)
    {
        DWORD n = 0;
        r = FindResourceW(inst, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
        if (!r || !AddFontMemResourceEx(LockResource(LoadResource(inst, r)), SizeofResource(inst, r), NULL, &n) || !n)
            HaveFont = FALSE; /* Tahoma then */
    }
    return Pics != NULL;
}

BOOL canvas_size(CANVAS *c, int w, int h, float scale)
{
    BITMAPINFO bi;
    if (c->dc && c->w == w && c->h == h && c->s == scale)
        return TRUE;
    canvas_free(c);
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    c->dc = CreateCompatibleDC(NULL);
    c->bmp = CreateDIBSection(c->dc, &bi, DIB_RGB_COLORS, (void **)&c->px, NULL, 0);
    if (!c->dc || !c->bmp)
    {
        canvas_free(c);
        return FALSE;
    }
    c->old = SelectObject(c->dc, c->bmp);
    SetBkMode(c->dc, TRANSPARENT);
    c->w = w;
    c->h = h;
    c->s = scale;
    canvas_unclip(c);
    return TRUE;
}

void canvas_free(CANVAS *c)
{
    if (c->old)
        SelectObject(c->dc, c->old);
    if (c->bmp)
        DeleteObject(c->bmp);
    if (c->dc)
        DeleteDC(c->dc);
    ZeroMemory(c, sizeof(*c));
}

void canvas_clip(CANVAS *c, float x, float y, float w, float h)
{
    HRGN rgn;
    c->clip.left = max(0, (int)(x * c->s));
    c->clip.top = max(0, (int)(y * c->s));
    c->clip.right = min(c->w, (int)ceil((x + w) * c->s));
    c->clip.bottom = min(c->h, (int)ceil((y + h) * c->s));
    rgn = CreateRectRgnIndirect(&c->clip);
    SelectClipRgn(c->dc, rgn);
    DeleteObject(rgn);
}

void canvas_unclip(CANVAS *c)
{
    SetRect(&c->clip, 0, 0, c->w, c->h);
    SelectClipRgn(c->dc, NULL);
}

static void blend(DWORD *p, COLOR col, unsigned a /* 0 to 256 */)
{
    DWORD d = *p, rb = d & 0xff00ff, g = d & 0xff00;
    rb += (((col & 0xff00ff) - rb) * a) >> 8;
    g += (((col & 0xff00) - g) * a) >> 8;
    *p = (rb & 0xff00ff) | (g & 0xff00);
}

static COLOR mix(COLOR a, COLOR b, float t)
{
    COLOR out = 0;
    int i;
    for (i = 0; i < 32; i += 8)
    {
        float x = (float)((a >> i) & 255), y = (float)((b >> i) & 255);
        out |= (COLOR)(x + (y - x) * t + 0.5f) << i;
    }
    return out;
}

/* How far a pixel is outside (above 0) or inside a rounded box. */
static float distance(float px, float py, float cx, float cy, float hw, float hh, float r)
{
    float qx = (float)fabs(px - cx) - hw + r, qy = (float)fabs(py - cy) - hh + r;
    float ox = maxf(qx, 0), oy = maxf(qy, 0);
    return (ox > 0 && oy > 0 ? (float)sqrt(ox * ox + oy * oy) : maxf(ox, oy)) + minf(maxf(qx, qy), 0) - r;
}

enum { FILL, EDGE, GLOW };

static void shape(CANVAS *c, float x, float y, float w, float h, float r, COLOR top, COLOR bottom, int kind, float size)
{
    float s = c->s, cx, cy, hw, hh, grow;
    int x0, y0, x1, y1, i, j, in0, in1;

    x *= s, y *= s, w *= s, h *= s, r *= s, size *= s;
    if (w <= 0 || h <= 0)
        return;
    r = minf(r, minf(w, h) / 2);
    hw = w / 2, hh = h / 2, cx = x + hw, cy = y + hh;
    grow = kind == GLOW ? size : 1;
    x0 = max(c->clip.left, (int)floor(x - grow)), x1 = min(c->clip.right, (int)ceil(x + w + grow));
    y0 = max(c->clip.top, (int)floor(y - grow)), y1 = min(c->clip.bottom, (int)ceil(y + h + grow));
    /* Between these columns only the distance to the top and bottom counts. */
    in0 = (int)ceil(x + maxf(r, size)) + 1, in1 = (int)floor(x + w - maxf(r, size)) - 1;

    for (j = y0; j < y1; j++)
    {
        DWORD *p = c->px + (size_t)j * c->w;
        COLOR col = top == bottom ? top : mix(top, bottom, unit((j + 0.5f - y) / h));
        float alpha = (col >> 24) / 255.0f * 256;
        int same = -1;
        for (i = x0; i < x1; i++)
        {
            float d, a;
            int k;
            if (same >= 0 && i > in0 && i < in1)
            {
                if (!same)
                {
                    i = in1 - 1;
                    continue;
                }
                blend(p + i, col, same);
                continue;
            }
            d = distance(i + 0.5f, j + 0.5f, cx, cy, hw, hh, r);
            if (kind == FILL)
                a = unit(0.5f - d);
            else if (kind == EDGE)
                a = unit(0.5f - d) * unit(d + size + 0.5f);
            else
                a = d < 0 ? 0 : (float)pow(unit(1 - d / size), 2) * unit(d + 0.5f);
            k = (int)(a * alpha);
            if (i >= in0 && i < in1)
                same = k;
            if (k)
                blend(p + i, col, k);
        }
    }
}

void draw_box(CANVAS *c, float x, float y, float w, float h, float r, COLOR top, COLOR bottom)
{
    shape(c, x, y, w, h, r, top, bottom, FILL, 0);
}

void draw_edge(CANVAS *c, float x, float y, float w, float h, float r, float thick, COLOR col)
{
    shape(c, x, y, w, h, r, col, col, EDGE, thick);
}

void draw_glow(CANVAS *c, float x, float y, float w, float h, float r, float size, COLOR col)
{
    shape(c, x, y, w, h, r, col, col, GLOW, size);
}

void draw_line(CANVAS *c, float ax, float ay, float bx, float by, float thick, COLOR col)
{
    float s = c->s, dx, dy, len, half;
    int i, j, x0, x1, y0, y1;

    ax *= s, ay *= s, bx *= s, by *= s, half = thick * s / 2;
    dx = bx - ax, dy = by - ay, len = maxf(dx * dx + dy * dy, 0.0001f);
    x0 = max(c->clip.left, (int)floor(minf(ax, bx) - half - 1)), x1 = min(c->clip.right, (int)ceil(maxf(ax, bx) + half + 1));
    y0 = max(c->clip.top, (int)floor(minf(ay, by) - half - 1)), y1 = min(c->clip.bottom, (int)ceil(maxf(ay, by) + half + 1));
    for (j = y0; j < y1; j++)
        for (i = x0; i < x1; i++)
        {
            float px = i + 0.5f - ax, py = j + 0.5f - ay, t = unit((px * dx + py * dy) / len), a;
            px -= t * dx, py -= t * dy;
            a = unit(half + 0.5f - (float)sqrt(px * px + py * py));
            if (a > 0)
                blend(c->px + (size_t)j * c->w + i, col, (unsigned)(a * (col >> 24) * 256 / 255));
        }
}

void draw_graph(CANVAS *c, float x, float y, float w, float h, const float *v, int n, COLOR col)
{
    int i, j, x0 = max(c->clip.left, (int)(x * c->s)), x1 = min(c->clip.right, (int)((x + w) * c->s));
    int end = min(c->clip.bottom, (int)((y + h) * c->s));

    if (n < 2)
        return;
    for (i = x0; i < x1; i++)
    {
        float at = unit((i + 0.5f - x * c->s) / (w * c->s)) * (n - 1), top, a;
        int k = min((int)at, n - 2);
        if (v[k] < 0 || v[k + 1] < 0)
            continue;
        top = (y + h - h * unit(v[k] + (v[k + 1] - v[k]) * (at - k))) * c->s;
        for (j = max(c->clip.top, (int)top); j < end; j++)
        {
            a = 0.42f - 0.26f * (j - top) / (h * c->s);
            blend(c->px + (size_t)j * c->w + i, col, (unsigned)(a * 256 * unit(j + 1 - top)));
        }
    }
    for (i = 0; i < n - 1; i++)
        if (v[i] >= 0 && v[i + 1] >= 0)
            draw_line(c, x + w * i / (n - 1), y + h - h * unit(v[i]), x + w * (i + 1) / (n - 1), y + h - h * unit(v[i + 1]), 2, col);
}

void draw_pic(CANVAS *c, int pic, float x, float y, float size, float strength)
{
    const BYTE *src = Pics + pic * PIC_SIZE * PIC_SIZE * 4;
    int px = (int)(size * c->s + 0.5f), left = (int)(x * c->s), top = (int)(y * c->s), i, j, k, a, b;
    unsigned power = (unsigned)(strength * 256);

    for (j = 0; j < px; j++)
    {
        int sy0 = j * PIC_SIZE / px, sy1 = max(sy0 + 1, (j + 1) * PIC_SIZE / px);
        if (top + j < c->clip.top || top + j >= c->clip.bottom)
            continue;
        for (i = 0; i < px; i++)
        {
            int sx0 = i * PIC_SIZE / px, sx1 = max(sx0 + 1, (i + 1) * PIC_SIZE / px);
            unsigned sum[4] = {0}, n = (sx1 - sx0) * (sy1 - sy0);
            BYTE *d;
            if (left + i < c->clip.left || left + i >= c->clip.right)
                continue;
            for (b = sy0; b < sy1; b++)
                for (a = sx0; a < sx1; a++)
                    for (k = 0; k < 4; k++)
                        sum[k] += src[(b * PIC_SIZE + a) * 4 + k];
            d = (BYTE *)(c->px + (size_t)(top + j) * c->w + left + i);
            for (k = 0; k < 4; k++)
                sum[k] = (sum[k] / n * power) >> 8;
            for (k = 0; k < 3; k++)
                d[k] = (BYTE)min(255, sum[k] + d[k] * (255 - sum[3]) / 255);
        }
    }
}

/* Evening sky behind everything: Moon Glass, solid until PawOS has real glass. */
void draw_backdrop(CANVAS *c)
{
    int i, j;
    for (j = 0; j < c->h; j++)
    {
        float v = (float)j / c->h;
        for (i = 0; i < c->w; i++)
        {
            float u = (float)i / c->w, r, g, b, k, n;
            /* blue-violet at the top left, down to a deep purple night */
            k = unit(1.15f - (u * 0.75f + v * 1.05f));
            r = 27 + 34 * k, g = 14 + 44 * k, b = 66 + 70 * k;
            /* a band of pink light */
            k = 1 - (float)fabs(v - 0.72f - 0.10f * (u - 0.5f)) / 0.30f;
            k = unit(k) * unit(k) * (0.35f + 0.65f * (float)fabs(u - 0.45f));
            r += 46 * k, g += 2 * k, b += 22 * k;
            k = v > 0.8f ? (v - 0.8f) * 2.2f : 0;
            r *= 1 - k * 0.5f, g *= 1 - k * 0.6f, b *= 1 - k * 0.45f;
            /* a pinch of noise, or the steps between the shades show */
            n = ((i * 7 + j * 13 + ((i * j) & 7)) & 15) / 16.0f;
            c->px[(size_t)j * c->w + i] = ((DWORD)(r + n) << 16) | ((DWORD)(g + n) << 8) | (DWORD)(b + n);
        }
    }
}

static HFONT font(CANVAS *c, int size)
{
    int i, px = (int)((size & 255) * c->s + 0.5f);
    for (i = 0; i < ARRAYSIZE(Fonts) - 1 && Fonts[i].font; i++)
        if (Fonts[i].size == size && Fonts[i].px == px)
            return Fonts[i].font;
    if (Fonts[i].font)
        DeleteObject(Fonts[i].font);
    Fonts[i].size = size;
    Fonts[i].px = px;
    Fonts[i].font = CreateFontW(-px, 0, 0, 0, HaveFont || !(size & BOLD) ? FW_NORMAL : FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                                ANTIALIASED_QUALITY, 0, !HaveFont ? L"Tahoma" : size & BOLD ? L"Overpaw Nunito Bold" : L"Overpaw Nunito Regular");
    return Fonts[i].font;
}

static int wide(const char *utf8, int bytes, WCHAR *w, int size)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, bytes, w, size - 1);
    if (n > 0 && bytes < 0)
        n--;
    w[n] = 0;
    return n;
}

static float width(CANVAS *c, int size, const WCHAR *w, int n)
{
    SIZE sz = {0};
    SelectObject(c->dc, font(c, size));
    GetTextExtentPoint32W(c->dc, w, n, &sz);
    return sz.cx / c->s;
}

float text_width(CANVAS *c, int size, const char *utf8)
{
    WCHAR w[512];
    int n = wide(utf8, -1, w, ARRAYSIZE(w));
    return width(c, size, w, n);
}

static float put(CANVAS *c, float x, float y, int size, COLOR col, int align, float max, WCHAR *w, int n)
{
    float wd = width(c, size, w, n);
    if (max > 0 && wd > max)
    {
        while (n > 1 && wd > max)
        {
            w[--n] = 0;
            w[n - 1] = 0x2026;
            wd = width(c, size, w, n);
        }
    }
    x -= align == RIGHT ? wd : align == CENTER ? wd / 2 : 0;
    SetTextColor(c->dc, RGB((col >> 16) & 255, (col >> 8) & 255, col & 255));
    TextOutW(c->dc, (int)(x * c->s + 0.5f), (int)(y * c->s + 0.5f), w, n);
    GdiFlush();
    return wd;
}

float draw_text(CANVAS *c, float x, float y, int size, COLOR col, int align, float max, const char *utf8)
{
    WCHAR w[512];
    int n = wide(utf8, -1, w, ARRAYSIZE(w));
    return n ? put(c, x, y, size, col, align, max, w, n) : 0;
}

float draw_words(CANVAS *c, float x, float y, float w, int size, COLOR col, const char *utf8, BOOL draw)
{
    float step = (size & 255) * 1.42f, h = 0;
    const char *from = utf8;

    while (*from)
    {
        const char *end = from, *next = from;
        WCHAR line[512];
        int n = 0;
        while (*next)
        {
            const char *word = next + (*next == ' ');
            const char *stop = word + strcspn(word, " \n");
            WCHAR t[512];
            int k = wide(from, (int)(stop - from), t, ARRAYSIZE(t));
            if (end != from && width(c, size, t, k) > w)
                break;
            end = next = stop;
            n = k;
            memcpy(line, t, (k + 1) * sizeof(WCHAR));
            if (*next == '\n')
                break;
        }
        if (draw && n)
            put(c, x, y + h, size, col, LEFT, 0, line, n);
        h += step;
        from = end + (*end == ' ' || *end == '\n');
    }
    return h;
}
