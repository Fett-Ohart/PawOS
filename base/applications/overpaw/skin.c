/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Takes the colors from the look that PawOS wears
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#include "overpaw.h"
#include <reactos/pawui.h>

SKIN Skin;

static COLOR own(COLORREF c)
{
    return 0xff000000 | GetRValue(c) << 16 | GetGValue(c) << 8 | GetBValue(c);
}

/* About as bright as the eye sees it, 0 to 1. Squares are near enough to the real curve. */
static float light(COLORREF c)
{
    return (0.2126f * GetRValue(c) * GetRValue(c) + 0.7152f * GetGValue(c) * GetGValue(c) + 0.0722f * GetBValue(c) * GetBValue(c)) / 65025;
}

static float contrast(COLORREF a, COLORREF b)
{
    float x = light(a) + 0.05f, y = light(b) + 0.05f;
    return x > y ? x / y : y / x;
}

/* Moves a color towards black or white until words in it can be read on both grounds. */
static COLOR readable(const PAWUI *look, COLORREF c)
{
    COLORREF end = look->Dark ? RGB(255, 255, 255) : RGB(0, 0, 0), now = c;
    int i;
    for (i = 0; i <= 256 && (contrast(now, look->Face) < 4.5f || contrast(now, look->Page) < 4.5f); i += 16)
        now = PawUi_Mix(c, end, i);
    return own(now);
}

/* Black or white, whichever is easier to read on it. */
static COLOR ink_on(COLOR c)
{
    COLORREF back = RGB((c >> 16) & 255, (c >> 8) & 255, c & 255);
    return contrast(back, RGB(16, 16, 28)) > contrast(back, RGB(255, 255, 255)) ? 0xff10101c : 0xffffffff;
}

float skin_load(HWND hwnd)
{
    PAWUI look;
    float scale;

    ZeroMemory(&look, sizeof(look));
    PawUi_Load(&look, hwnd);
    Skin.face = own(look.Face);
    Skin.page = own(look.Page);
    Skin.text = own(look.Text);
    Skin.dim = readable(&look, look.Dim);
    Skin.off = own(PawUi_Mix(look.Text, look.Face, 130));
    Skin.line = own(look.Line);
    Skin.heading = readable(&look, look.Heading);
    Skin.accent = readable(&look, look.Accent);
    Skin.on_accent = ink_on(Skin.accent);
    Skin.pick = own(look.Pick);
    Skin.on_pick = own(look.PickText);
    Skin.bad = readable(&look, look.Danger);
    /* No look has these two: amber for "careful", violet for "good to know" */
    Skin.warn = readable(&look, RGB(255, 198, 107));
    Skin.info = readable(&look, RGB(199, 166, 255));
    scale = look.Dpi / 96.0f;
    PawUi_Free(&look);
    return scale;
}
