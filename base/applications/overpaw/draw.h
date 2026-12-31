/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Soft shapes, pictures and text drawn by the processor, so the
 *              window looks the same with and without a graphics driver
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#pragma once

/* All places and sizes are in points: 1 point is 1 pixel at 96 dpi. Colors are 0xAARRGGBB. */
typedef DWORD COLOR;

typedef struct CANVAS
{
    HDC dc;
    HBITMAP bmp, old;
    DWORD *px;
    int w, h; /* pixels */
    float s;  /* pixels in a point */
    RECT clip;
} CANVAS;

enum { LEFT, CENTER, RIGHT };
#define BOLD 0x100

BOOL canvas_size(CANVAS *c, int w, int h, float scale);
void canvas_free(CANVAS *c);
void canvas_clip(CANVAS *c, float x, float y, float w, float h);
void canvas_unclip(CANVAS *c);

BOOL draw_start(HINSTANCE inst); /* fonts and pictures */
void draw_backdrop(CANVAS *c);
void draw_box(CANVAS *c, float x, float y, float w, float h, float r, COLOR top, COLOR bottom);
void draw_edge(CANVAS *c, float x, float y, float w, float h, float r, float thick, COLOR col);
void draw_glow(CANVAS *c, float x, float y, float w, float h, float r, float size, COLOR col);
void draw_line(CANVAS *c, float x0, float y0, float x1, float y1, float thick, COLOR col);
/* v holds n heights from 0 to 1, or below 0 for "nothing known". */
void draw_graph(CANVAS *c, float x, float y, float w, float h, const float *v, int n, COLOR col);
void draw_pic(CANVAS *c, int pic, float x, float y, float size, float strength);
/* size: points, or'ed with BOLD. Returns the width. Text too wide for `max` ends in "..." (0: no end). */
float draw_text(CANVAS *c, float x, float y, int size, COLOR col, int align, float max, const char *utf8);
float text_width(CANVAS *c, int size, const char *utf8);
/* Breaks lines at spaces. Returns the height; draws nothing when `draw` is 0. */
float draw_words(CANVAS *c, float x, float y, float w, int size, COLOR col, const char *utf8, BOOL draw);
