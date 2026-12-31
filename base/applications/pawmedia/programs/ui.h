/*
 * PROJECT:     PawOS Player and Reader
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Little drawn buttons, in the theme's colors
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include "../../pawkit/canvas.h"

enum Icon
{
    ICON_OPEN, ICON_PREVIOUS, ICON_BACK, ICON_PLAY, ICON_FORWARD, ICON_NEXT, ICON_SOUND, ICON_MUTE, ICON_FULL, ICON_MORE,
    ICON_PAUSE, ICON_MINUS, ICON_PLUS, ICON_WIDTH, ICON_PAGE, ICON_TURN, ICON_PRINT, ICON_UP, ICON_DOWN, ICON_NOTE, ICON_SAVE
};

/* near black or white, whatever can be read on it */
static inline COLORREF ReadableOn(COLORREF back)
{
    return GetRValue(back) * 299 + GetGValue(back) * 587 + GetBValue(back) * 114 > 128000 ? RGB(16, 16, 28) : RGB(255, 255, 255);
}

/* a corner list, filled, with soft edges. The corners go clockwise */
static inline void Fill(CCanvas &c, const float *xy, INT corners, COLORREF cr, INT alpha = 256)
{
    float left = xy[0], right = xy[0], top = xy[1], bottom = xy[1];
    for (INT i = 1; i < corners; i++)
    {
        left = min(left, xy[i * 2]);
        right = max(right, xy[i * 2]);
        top = min(top, xy[i * 2 + 1]);
        bottom = max(bottom, xy[i * 2 + 1]);
    }
    for (INT y = (INT)top - 1; y <= (INT)bottom + 1; y++)
    {
        for (INT x = (INT)left - 1; x <= (INT)right + 1; x++)
        {
            float d = -1000;
            for (INT i = 0; i < corners; i++)
            {
                INT j = (i + 1) % corners;
                float dx = xy[j * 2] - xy[i * 2], dy = xy[j * 2 + 1] - xy[i * 2 + 1], length = sqrtf(dx * dx + dy * dy);
                if (length > 0)
                    d = max(d, ((x + 0.5f - xy[i * 2]) * dy - (y + 0.5f - xy[i * 2 + 1]) * dx) / length);
            }
            c.Blend(x, y, cr, d <= -0.5f ? alpha : d >= 0.5f ? 0 : (INT)((0.5f - d) * alpha));
        }
    }
}

/* x, y: the middle. s: half its size */
static inline void DrawIcon(CCanvas &c, Icon icon, float x, float y, float s, COLORREF cr)
{
    float w = max(1.4f, s * 0.2f);
    switch (icon)
    {
        case ICON_PLAY:
        {
            float a[] = { x - s * 0.6f, y - s * 0.9f, x + s * 0.95f, y, x - s * 0.6f, y + s * 0.9f };
            Fill(c, a, 3, cr);
            break;
        }
        case ICON_PAUSE:
            c.Line(x - s * 0.42f, y - s * 0.65f, x - s * 0.42f, y + s * 0.65f, s * 0.42f, cr);
            c.Line(x + s * 0.42f, y - s * 0.65f, x + s * 0.42f, y + s * 0.65f, s * 0.42f, cr);
            break;
        case ICON_PREVIOUS:
        case ICON_NEXT:
        {
            float f = icon == ICON_NEXT ? 1.0f : -1.0f;
            float a[] = { x - f * s * 0.7f, y - s * 0.7f, x + f * s * 0.5f, y, x - f * s * 0.7f, y + s * 0.7f };
            if (f < 0)
            {
                float t = a[1];
                a[1] = a[5];
                a[5] = t;
            }
            Fill(c, a, 3, cr);
            c.Line(x + f * s * 0.7f, y - s * 0.62f, x + f * s * 0.7f, y + s * 0.62f, w * 1.2f, cr);
            break;
        }
        case ICON_BACK:
        case ICON_FORWARD:
        {
            float f = icon == ICON_FORWARD ? 1.0f : -1.0f;
            for (INT i = 0; i < 2; i++)
            {
                float at = x + f * s * (i ? 0.45f : -0.25f);
                c.Line(at - f * s * 0.35f, y - s * 0.55f, at + f * s * 0.2f, y, w, cr);
                c.Line(at + f * s * 0.2f, y, at - f * s * 0.35f, y + s * 0.55f, w, cr);
            }
            break;
        }
        case ICON_OPEN:
        {
            RECT rc = { (INT)(x - s), (INT)(y - s * 0.45f), (INT)(x + s), (INT)(y + s * 0.8f) };
            c.Line(x - s * 0.8f, y - s * 0.65f, x - s * 0.2f, y - s * 0.65f, w * 1.4f, cr);
            c.Plate(rc, (INT)(s * 0.25f), cr, cr, 256, 0, 0);
            break;
        }
        case ICON_SOUND:
        case ICON_MUTE:
        {
            float a[] = { x - s * 0.45f, y - s * 0.3f, x + s * 0.05f, y - s * 0.8f, x + s * 0.05f, y + s * 0.8f, x - s * 0.45f, y + s * 0.3f };
            RECT rc = { (INT)(x - s * 0.95f), (INT)(y - s * 0.3f), (INT)(x - s * 0.4f), (INT)(y + s * 0.35f) };
            c.Plate(rc, 0, cr, cr, 256, 0, 0);
            Fill(c, a, 4, cr);
            if (icon == ICON_MUTE)
            {
                c.Line(x + s * 0.4f, y - s * 0.35f, x + s * 1.0f, y + s * 0.35f, w, cr);
                c.Line(x + s * 1.0f, y - s * 0.35f, x + s * 0.4f, y + s * 0.35f, w, cr);
            }
            else
            {
                c.Line(x + s * 0.4f, y - s * 0.3f, x + s * 0.5f, y, w, cr);
                c.Line(x + s * 0.5f, y, x + s * 0.4f, y + s * 0.3f, w, cr);
                c.Line(x + s * 0.75f, y - s * 0.6f, x + s * 0.95f, y, w, cr);
                c.Line(x + s * 0.95f, y, x + s * 0.75f, y + s * 0.6f, w, cr);
            }
            break;
        }
        case ICON_FULL:
            for (INT i = 0; i < 4; i++)
            {
                float fx = i & 1 ? 1.0f : -1.0f, fy = i & 2 ? 1.0f : -1.0f;
                c.Line(x + fx * s * 0.8f, y + fy * s * 0.7f, x + fx * s * 0.3f, y + fy * s * 0.7f, w, cr);
                c.Line(x + fx * s * 0.8f, y + fy * s * 0.7f, x + fx * s * 0.8f, y + fy * s * 0.2f, w, cr);
            }
            break;
        case ICON_MORE:
            for (INT i = -1; i <= 1; i++)
                c.Line(x + i * s * 0.65f, y, x + i * s * 0.65f, y, w * 1.7f, cr);
            break;
        case ICON_MINUS:
        case ICON_PLUS:
            c.Line(x - s * 0.7f, y, x + s * 0.7f, y, w, cr);
            if (icon == ICON_PLUS)
                c.Line(x, y - s * 0.7f, x, y + s * 0.7f, w, cr);
            break;
        case ICON_WIDTH:
            c.Line(x - s * 0.9f, y - s * 0.7f, x - s * 0.9f, y + s * 0.7f, w, cr);
            c.Line(x + s * 0.9f, y - s * 0.7f, x + s * 0.9f, y + s * 0.7f, w, cr);
            c.Line(x - s * 0.5f, y, x + s * 0.5f, y, w, cr);
            for (INT f = -1; f <= 1; f += 2)
            {
                c.Line(x + f * s * 0.55f, y, x + f * s * 0.25f, y - s * 0.3f, w, cr);
                c.Line(x + f * s * 0.55f, y, x + f * s * 0.25f, y + s * 0.3f, w, cr);
            }
            break;
        case ICON_PAGE:
        {
            RECT rc = { (INT)(x - s * 0.65f), (INT)(y - s * 0.9f), (INT)(x + s * 0.7f), (INT)(y + s * 0.9f) };
            c.Plate(rc, (INT)(s * 0.2f), 0, 0, 0, cr, 256);
            for (INT i = -1; i <= 1; i++)
                c.Line(x - s * 0.3f, y + i * s * 0.35f, x + s * 0.35f, y + i * s * 0.35f, max(1.0f, w * 0.7f), cr);
            break;
        }
        case ICON_TURN:
        {
            for (INT i = 0; i < 14; i++)
            {
                float a = (i * 20 - 50) * 3.14159f / 180, b = ((i + 1) * 20 - 50) * 3.14159f / 180;
                c.Line(x + cosf(a) * s * 0.75f, y + sinf(a) * s * 0.75f, x + cosf(b) * s * 0.75f, y + sinf(b) * s * 0.75f, w, cr);
            }
            float a[] = { x + s * 0.75f, y - s * 1.05f, x + s * 0.75f, y - s * 0.2f, x + s * 0.0f, y - s * 0.45f };
            Fill(c, a, 3, cr);
            break;
        }
        case ICON_SAVE:     /* into the tray */
            c.Line(x, y - s * 0.9f, x, y + s * 0.3f, w, cr);
            c.Line(x - s * 0.42f, y - s * 0.12f, x, y + s * 0.3f, w, cr);
            c.Line(x + s * 0.42f, y - s * 0.12f, x, y + s * 0.3f, w, cr);
            c.Line(x - s * 0.8f, y + s * 0.3f, x - s * 0.8f, y + s * 0.8f, w, cr);
            c.Line(x - s * 0.8f, y + s * 0.8f, x + s * 0.8f, y + s * 0.8f, w, cr);
            c.Line(x + s * 0.8f, y + s * 0.8f, x + s * 0.8f, y + s * 0.3f, w, cr);
            break;
        case ICON_PRINT:
        {
            RECT body = { (INT)(x - s * 0.95f), (INT)(y - s * 0.3f), (INT)(x + s * 0.95f), (INT)(y + s * 0.45f) };
            RECT paper = { (INT)(x - s * 0.55f), (INT)(y + s * 0.15f), (INT)(x + s * 0.55f), (INT)(y + s * 0.95f) };
            c.Plate(body, (INT)(s * 0.2f), cr, cr, 256, 0, 0);
            c.Line(x - s * 0.5f, y - s * 0.7f, x + s * 0.5f, y - s * 0.7f, w * 1.3f, cr);
            c.Plate(paper, 0, c.Face, c.Face, 256, cr, 256);
            break;
        }
        case ICON_UP:
        case ICON_DOWN:
        {
            float f = icon == ICON_DOWN ? 1.0f : -1.0f;
            c.Line(x - s * 0.65f, y - f * s * 0.3f, x, y + f * s * 0.35f, w, cr);
            c.Line(x, y + f * s * 0.35f, x + s * 0.65f, y - f * s * 0.3f, w, cr);
            break;
        }
        case ICON_NOTE:
            c.Line(x - s * 0.3f, y - s * 0.75f, x - s * 0.3f, y + s * 0.6f, w * 0.7f, cr);
            c.Line(x + s * 0.65f, y - s * 0.95f, x + s * 0.65f, y + s * 0.4f, w * 0.7f, cr);
            c.Line(x - s * 0.3f, y - s * 0.72f, x + s * 0.65f, y - s * 0.92f, w * 1.3f, cr);
            c.Line(x - s * 0.52f, y + s * 0.62f, x - s * 0.45f, y + s * 0.6f, s * 0.42f, cr);
            c.Line(x + s * 0.43f, y + s * 0.42f, x + s * 0.5f, y + s * 0.4f, s * 0.42f, cr);
            break;
    }
}
