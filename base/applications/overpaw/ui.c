/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Buttons, switches and sliders. A page is a function that draws
 *              its controls top to bottom, and each control says at once
 *              whether it was used.
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#include "overpaw.h"

UI Ui;

const char *f(const char *format, ...)
{
    static char ring[96][256];
    static int at;
    char *t = ring[at = (at + 1) % ARRAYSIZE(ring)];
    va_list va;
    va_start(va, format);
    _vsnprintf(t, sizeof(ring[0]) - 1, format, va);
    va_end(va);
    t[sizeof(ring[0]) - 1] = 0;
    return t;
}

/* Counts the control in, and says whether it was clicked or its key pressed. */
BOOL ui_hit(float x, float y, float w, float h, int *id)
{
    CANVAS *c = Ui.c;
    float s = c->s;
    BOOL over;

    *id = ++Ui.count;
    if (!Ui.enabled)
        return FALSE;
    if (*id == Ui.focus)
    {
        Ui.focus_y = y;
        Ui.focus_h = h;
    }
    over = Ui.mx >= x && Ui.mx < x + w && Ui.my >= y && Ui.my < y + h && Ui.mx * s >= c->clip.left && Ui.mx * s < c->clip.right &&
           Ui.my * s >= c->clip.top && Ui.my * s < c->clip.bottom;
    if (over && (!Ui.active || Ui.active == *id))
        Ui.hot = *id;
    if (over && Ui.pressed)
    {
        Ui.active = Ui.focus = *id;
        Ui.show_focus = FALSE;
    }
    if (Ui.focus == *id && Ui.key == VK_SPACE)
    {
        Ui.key = 0;
        return Ui.changed = TRUE;
    }
    if (over && Ui.released && Ui.active == *id)
        return Ui.changed = TRUE;
    return FALSE;
}

static void focus_ring(int id, float x, float y, float w, float h, float r)
{
    if (Ui.show_focus && Ui.focus == id && Ui.enabled)
        draw_edge(Ui.c, x - 3, y - 3, w + 6, h + 6, r + 3, 2, WHITE);
}

float ui_button_width(const char *text)
{
    return text_width(Ui.c, 14 | BOLD, text) + 34;
}

BOOL ui_button(float x, float y, float w, const char *text, int kind)
{
    CANVAS *c = Ui.c;
    int id;
    BOOL used = ui_hit(x, y, w, 36, &id), hot = Ui.hot == id;
    COLOR ink = WHITE;

    if (!Ui.enabled)
    {
        draw_edge(c, x, y, w, 36, 11, 1.4f, 0x38d6c4ff);
        ink = 0xffa79cc9;
    }
    else if (kind)
    {
        draw_glow(c, x, y, w, 36, 11, hot ? 16.0f : 10.0f, 0x5022e6cf);
        draw_box(c, x, y, w, 36, 11, hot ? 0xffc4fff7 : 0xff8ff9ec, hot ? 0xff2ad6c8 : 0xff14bfb2);
        ink = NIGHT;
    }
    else
    {
        draw_box(c, x, y, w, 36, 11, hot ? 0x5cd6c4ff : 0x33d6c4ff, hot ? 0x5cd6c4ff : 0x33d6c4ff);
        draw_edge(c, x, y, w, 36, 11, 1.4f, 0x8cd6c4ff);
    }
    draw_text(c, x + w / 2, y + 8, 14 | BOLD, ink, CENTER, w - 8, text);
    focus_ring(id, x, y, w, 36, 11);
    return used;
}

BOOL ui_nav(float x, float y, float w, float h, int pic, const char *text, BOOL on)
{
    CANVAS *c = Ui.c;
    int id;
    BOOL used = ui_hit(x, y, w, h, &id);

    if (on)
    {
        draw_glow(c, x, y, w, h, 11, 9, 0x3022e6cf);
        draw_box(c, x, y, w, h, 11, 0x9a2f86b0, 0x9a2a6f9e);
        draw_edge(c, x, y, w, h, 11, 1.5f, 0xff43dccd);
    }
    else if (Ui.hot == id)
        draw_box(c, x, y, w, h, 11, 0x2cd6c4ff, 0x2cd6c4ff);
    draw_pic(c, pic, x + 10, y + (h - 27) / 2, 27, 1);
    draw_text(c, x + 47, y + h / 2 - 10, 14 | BOLD, WHITE, LEFT, w - 52, text);
    focus_ring(id, x, y, w, h, 11);
    return used;
}

BOOL ui_switch(float x, float y, int *on)
{
    CANVAS *c = Ui.c;
    int id;
    BOOL used = ui_hit(x, y, 46, 24, &id);
    float dim = Ui.enabled ? 1.0f : 0.4f;

    if (used)
        *on = !*on;
    if (*on)
        draw_box(c, x, y, 46, 24, 12, Ui.enabled ? 0xff5ff3e0 : 0x665ff3e0, Ui.enabled ? 0xff14bfb2 : 0x6614bfb2);
    else
    {
        draw_box(c, x, y, 46, 24, 12, 0xa00a0422, 0xa00a0422);
        draw_edge(c, x, y, 46, 24, 12, 1.4f, Ui.enabled ? 0x8cd6c4ff : 0x38d6c4ff);
    }
    draw_box(c, *on ? x + 25 : x + 3, y + 3, 18, 18, 9, (DWORD)(255 * dim) << 24 | 0xffffff, (DWORD)(255 * dim) << 24 | 0xd8cdf4);
    focus_ring(id, x, y, 46, 24, 12);
    return used;
}

BOOL ui_slider(float x, float y, float w, int *v, int lo, int hi, int step)
{
    CANVAS *c = Ui.c;
    int id, old = *v, want = *v;
    float at;

    ui_hit(x - 9, y, w + 18, 26, &id);
    if (Ui.enabled && Ui.active == id && (Ui.down || Ui.released))
    {
        float t = (Ui.mx - x) / w;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        want = lo + (int)((t * (hi - lo)) / step + 0.5f) * step;
    }
    if (Ui.enabled && Ui.focus == id && (Ui.key == VK_LEFT || Ui.key == VK_RIGHT))
    {
        want += Ui.key == VK_LEFT ? -step : step;
        Ui.key = 0;
    }
    want = max(lo, min(hi, want));
    if (want != old && (Ui.active == id || Ui.focus == id))
    {
        *v = want;
        Ui.changed = TRUE;
    }
    at = hi > lo ? (float)(max(lo, min(hi, *v)) - lo) / (hi - lo) : 0;
    draw_box(c, x, y + 9, w, 8, 4, 0xb00a0422, 0xb00a0422);
    if (Ui.enabled)
    {
        draw_box(c, x, y + 9, max(8, w * at), 8, 4, 0xff63f5e4, 0xff1cc9bb);
        if (Ui.hot == id || Ui.active == id)
            draw_glow(c, x + w * at - 9, y + 4, 18, 18, 9, 9, 0x60ffffff);
        draw_box(c, x + w * at - 9, y + 4, 18, 18, 9, 0xffffffff, 0xffcfc4ee);
    }
    else
        draw_box(c, x + w * at - 9, y + 4, 18, 18, 9, 0xff7d72a5, 0xff7d72a5);
    focus_ring(id, x - 6, y + 1, w + 12, 24, 12);
    return *v != old;
}

/* A row of buttons, one of them on. Returns the one pressed, or -1. */
int ui_choice(float x, float y, const char *const *names, int n, int now)
{
    int i, got = -1;
    for (i = 0; i < n; i++)
    {
        float w = ui_button_width(names[i]);
        if (x + w > Ui.left + Ui.width && i)
        {
            x = Ui.left;
            y += 44;
            Ui.y += 44;
        }
        if (ui_button(x, y, w, names[i], i == now ? ON : PLAIN))
            got = i;
        x += w + 8;
    }
    return got;
}

void ui_heading(const char *text)
{
    float w = draw_text(Ui.c, Ui.left, Ui.y, 15 | BOLD, PINK, LEFT, 0, text);
    draw_line(Ui.c, Ui.left + w + 14, Ui.y + 11, Ui.left + Ui.width, Ui.y + 11, 1, 0x50ff9fce);
    Ui.y += 34;
}

void ui_words(const char *text, COLOR col)
{
    Ui.y += draw_words(Ui.c, Ui.left, Ui.y, Ui.width, 13, col, text, TRUE);
}

/* A thing worth stopping for: a colored line at its side instead of a box. */
void ui_note(const char *title, const char *text, COLOR col)
{
    float h = 22 + draw_words(Ui.c, 0, 0, Ui.width - 18, 13, SOFT, text, FALSE);
    draw_box(Ui.c, Ui.left, Ui.y + 1, 4, h, 2, col, col);
    draw_text(Ui.c, Ui.left + 18, Ui.y, 14 | BOLD, WHITE, LEFT, Ui.width - 18, title);
    draw_words(Ui.c, Ui.left + 18, Ui.y + 22, Ui.width - 18, 13, SOFT, text, TRUE);
    Ui.y += h + 18;
}
