/*
 * PROJECT:     Pawparazzi, PawOS's screenshots and recordings
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows that draw themselves, in the colors of the chosen look
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include <uxtheme.h>
#include <vssym32.h>
#include "snap.h"

void CPanel::ReadColors()
{
    c.ReadColors();
    Heading = c.Accent;
    Danger = RGB(196, 43, 60);
    if (!IsAppThemed())
        return;
    HTHEME theme = OpenThemeData(hwnd, L"WINDOW");
    if (theme)
    {
        GetThemeColor(theme, WP_CLOSEBUTTON, CBS_NORMAL, TMT_FILLCOLORHINT, &Danger);
        CloseThemeData(theme);
    }
    theme = OpenThemeData(hwnd, L"BUTTON");
    if (theme)
    {
        GetThemeColor(theme, BP_GROUPBOX, GBS_NORMAL, TMT_TEXTCOLOR, &Heading);
        CloseThemeData(theme);
    }
}

void CPanel::Add(INT id, ItemKind kind, RECT rc, std::wstring text, BOOL on, SnapIcon icon, COLORREF color)
{
    Items.push_back({ id, kind, rc, text, icon, on, color });
}

void CPanel::DrawHeading(const RECT &rc, UINT id)
{
    std::wstring text = Str(id);
    c.Text(c.Bold, Heading, text.c_str(), rc);
    INT from = rc.left + c.Width(c.Bold, text.c_str()) + c.S(12), y = (rc.top + rc.bottom) / 2, length = rc.right - from;
    for (INT x = 0; x < length; x++)
        c.Blend(from + x, y, Heading, 160 - x * 160 / length);
}

void DrawSnapIcon(CCanvas &c, SnapIcon icon, float x, float y, float s, COLORREF cr)
{
    float w = max(1.4f, s * 0.2f);
    RECT box = { (INT)(x - s * 1.25f), (INT)(y - s * 0.85f), (INT)(x + s * 1.25f), (INT)(y + s * 0.7f) };
    switch (icon)
    {
        case SNAP_SCREEN:
            for (INT i = 0; i < 4; i++)
            {
                float x1 = i & 1 ? box.right : box.left, y1 = i & 2 ? box.bottom : box.top;
                float x2 = i == 0 ? box.right : i == 3 ? box.left : x1, y2 = i == 1 ? box.bottom : i == 2 ? box.top : y1;
                c.Line(x1, y1, x2, y2, w, cr);
            }
            c.Line(x - s * 0.5f, y + s * 1.1f, x + s * 0.5f, y + s * 1.1f, w, cr);
            break;
        case SNAP_WINDOW:
        case SNAP_BOX:
            c.Line(box.left, box.top, box.right, box.top, w, cr);
            c.Line(box.right, box.top, box.right, box.bottom, w, cr);
            c.Line(box.right, box.bottom, box.left, box.bottom, w, cr);
            c.Line(box.left, box.bottom, box.left, box.top, w, cr);
            if (icon == SNAP_WINDOW)
                c.Line(box.left, y - s * 0.4f, box.right, y - s * 0.4f, w, cr);
            break;
        case SNAP_PART:
            for (INT i = 0; i < 3; i++)
            {
                float a = box.left + (box.right - box.left) * (i * 0.36f + 0.02f), b = a + (box.right - box.left) * 0.22f;
                c.Line(a, box.top, b, box.top, w, cr);
                c.Line(a, box.bottom, b, box.bottom, w, cr);
            }
            for (INT i = 0; i < 2; i++)
            {
                float a = box.top + (box.bottom - box.top) * (i * 0.5f + 0.1f), b = a + (box.bottom - box.top) * 0.28f;
                c.Line(box.left, a, box.left, b, w, cr);
                c.Line(box.right, a, box.right, b, w, cr);
            }
            break;
        case SNAP_ARROW:
            c.Line(x - s * 0.8f, y + s * 0.8f, x + s * 0.7f, y - s * 0.7f, w, cr);
            c.Line(x + s * 0.7f, y - s * 0.7f, x - s * 0.1f, y - s * 0.7f, w, cr);
            c.Line(x + s * 0.7f, y - s * 0.7f, x + s * 0.7f, y + s * 0.1f, w, cr);
            break;
        case SNAP_PEN:
            c.Line(x - s * 0.5f, y + s * 0.5f, x + s * 0.7f, y - s * 0.7f, w * 2, cr);
            c.Line(x - s * 0.9f, y + s * 0.9f, x - s * 0.5f, y + s * 0.5f, w * 0.8f, cr);
            break;
        case SNAP_MARKER:
            c.Line(x - s * 0.1f, y, x + s * 0.7f, y - s * 0.8f, w * 3, cr);
            c.Line(x - s, y + s * 0.9f, x + s, y + s * 0.9f, w * 1.6f, cr, 130);
            break;
        case SNAP_TEXT:
            c.Line(x - s * 0.7f, y - s * 0.8f, x + s * 0.7f, y - s * 0.8f, w, cr);
            c.Line(x, y - s * 0.8f, x, y + s * 0.8f, w, cr);
            break;
        case SNAP_NUMBER:
            c.Ring(x, y, s * 0.95f, w * 0.8f, cr);
            c.Line(x - s * 0.2f, y - s * 0.3f, x + s * 0.1f, y - s * 0.5f, w * 0.8f, cr);
            c.Line(x + s * 0.1f, y - s * 0.5f, x + s * 0.1f, y + s * 0.5f, w * 0.8f, cr);
            break;
        case SNAP_HIDE:
            for (INT i = 0; i < 9; i++)
            {
                if (i & 1)
                    continue;
                float q = s * 0.58f, l = x - s * 0.87f + i % 3 * q, t = y - s * 0.87f + i / 3 * q;
                RECT rc = { (INT)l, (INT)t, (INT)(l + q + 0.5f), (INT)(t + q + 0.5f) };
                c.Plate(rc, 0, cr, cr, 256, 0, 0);
            }
            break;
        case SNAP_CROP:
            c.Line(x - s * 0.5f, y - s, x - s * 0.5f, y + s * 0.5f, w, cr);
            c.Line(x - s * 0.5f, y + s * 0.5f, x + s, y + s * 0.5f, w, cr);
            c.Line(x - s, y - s * 0.5f, x + s * 0.5f, y - s * 0.5f, w, cr);
            c.Line(x + s * 0.5f, y - s * 0.5f, x + s * 0.5f, y + s, w, cr);
            break;
        case SNAP_UNDO:
            c.Line(x - s * 0.8f, y - s * 0.2f, x + s * 0.3f, y - s * 0.2f, w, cr);
            c.Line(x - s * 0.8f, y - s * 0.2f, x - s * 0.35f, y - s * 0.65f, w, cr);
            c.Line(x - s * 0.8f, y - s * 0.2f, x - s * 0.35f, y + s * 0.25f, w, cr);
            c.Line(x + s * 0.3f, y - s * 0.2f, x + s * 0.7f, y + s * 0.2f, w, cr);
            c.Line(x + s * 0.7f, y + s * 0.2f, x + s * 0.3f, y + s * 0.65f, w, cr);
            c.Line(x + s * 0.3f, y + s * 0.65f, x - s * 0.3f, y + s * 0.65f, w, cr);
            break;
        case SNAP_DOT:
            c.Line(x, y, x, y, s * 1.3f, cr);
            break;
        case SNAP_STOP:
        {
            RECT rc = { (INT)(x - s * 0.6f), (INT)(y - s * 0.6f), (INT)(x + s * 0.6f), (INT)(y + s * 0.6f) };
            c.Plate(rc, 2, cr, cr, 256, 0, 0);
            break;
        }
        default:
            break;
    }
}

void CPanel::DrawItems()
{
    for (const CItem &item : Items)
    {
        BOOL hot = item.Id == Hot, down = hot && item.Id == Down;
        RECT rc = item.rc;
        float middle = (rc.top + rc.bottom) / 2.0f;
        switch (item.Kind)
        {
            case ITEM_TILE:
            {
                if (item.On)
                    c.Plate(rc, c.S(8), c.Accent, c.Accent, 46, c.Accent, 170);
                else if (hot)
                    c.Plate(rc, c.S(8), c.Accent, c.Accent, 22, 0, 0);
                COLORREF cr = item.On ? c.Accent : c.Words;
                if (rc.bottom - rc.top > c.S(50))   /* the picture above the words */
                {
                    DrawSnapIcon(c, item.Icon, (rc.left + rc.right) / 2.0f, rc.top + (float)c.S(22), (float)c.S(11), cr);
                    RECT words = { rc.left + 2, rc.bottom - c.S(28), rc.right - 2, rc.bottom - c.S(8) };
                    c.Text(c.Bold, c.Words, item.Text.c_str(), words, DT_CENTER);
                }
                else
                {
                    INT w = c.Width(c.Bold, item.Text.c_str()), x = (rc.left + rc.right - w - c.S(24)) / 2;
                    DrawSnapIcon(c, item.Icon, (float)(x + c.S(8)), middle, (float)c.S(7), cr);
                    RECT words = { x + c.S(24), rc.top, rc.right, rc.bottom };
                    c.Text(c.Bold, c.Words, item.Text.c_str(), words);
                }
                break;
            }
            case ITEM_SWITCH:
            {
                RECT words = { rc.left, rc.top, rc.right - c.S(50), rc.bottom };
                c.Text(c.Font, c.Words, item.Text.c_str(), words);
                INT top = (INT)middle - c.S(10);
                RECT s = { rc.right - c.S(36), top, rc.right, top + c.S(20) };
                COLORREF back = item.On ? c.Accent : Mix(c.Words, c.Face, 190);
                if (hot)
                    back = Mix(back, c.Words, 30);
                c.Plate(s, c.S(10), back, back, 256, 0, 0);
                float x = item.On ? s.right - c.S(10) : s.left + c.S(10);
                c.Line(x, top + c.S(10), x, top + c.S(10), (float)c.S(14), item.On ? ReadableOn(c.Accent) : c.Words);
                break;
            }
            case ITEM_CHOICE:
                c.Text(item.On ? c.Bold : c.Font, item.On || hot ? c.Accent : c.Words, item.Text.c_str(), rc, DT_CENTER);
                if (item.On)
                    c.Line(rc.left + c.S(7), rc.bottom - c.S(3), rc.right - c.S(7), rc.bottom - c.S(3), (float)c.S(2), c.Accent);
                break;
            case ITEM_LINK:
                c.Text(c.Small, c.Accent, item.Text.c_str(), rc);
                if (hot)
                    c.Line(rc.left, rc.bottom - c.S(2), rc.left + c.Width(c.Small, item.Text.c_str()), rc.bottom - c.S(2), 1, c.Accent);
                break;
            case ITEM_COLOR:
                c.Line((rc.left + rc.right) / 2.0f, middle, (rc.left + rc.right) / 2.0f, middle, (float)c.S(item.On ? 18 : 14), item.Color);
                c.Ring((rc.left + rc.right) / 2.0f, middle, (float)c.S(item.On ? 11 : 7), (float)c.S(item.On ? 2 : 1), item.On || hot ? c.Words : c.LineColor);
                break;
            default:
            {
                COLORREF back = item.Kind == ITEM_DO ? c.Accent : item.Kind == ITEM_DANGER ? Danger : c.Face, words = c.Words;
                if (item.Kind == ITEM_BUTTON)
                    c.Plate(rc, c.S(8), c.Words, c.Words, down ? 50 : hot ? 28 : 0, Mix(c.Words, c.Face, 110), 256);
                else
                {
                    if (hot)
                        back = Mix(back, down ? RGB(0, 0, 0) : RGB(255, 255, 255), 40);
                    c.Plate(rc, c.S(8), back, back, 256, 0, 0);
                    words = ReadableOn(back);
                }
                INT w = c.Width(c.Bold, item.Text.c_str()), x = (rc.left + rc.right - w) / 2;
                if (item.Icon != SNAP_NONE)
                {
                    x += c.S(9);
                    DrawSnapIcon(c, item.Icon, x - (float)c.S(14), middle, (float)c.S(8), words);
                }
                RECT text = { x, rc.top, rc.right, rc.bottom };
                c.Text(c.Bold, words, item.Text.c_str(), text);
            }
        }
        if (Keys && item.Id == Focus)
        {
            RECT ring = rc;
            InflateRect(&ring, c.S(3), c.S(item.Kind == ITEM_SWITCH ? 0 : 3));
            c.Plate(ring, c.S(8), 0, 0, 0, c.Accent, 256);
        }
    }
}

INT CPanel::At(LPARAM lParam) const
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    for (const CItem &item : Items)
    {
        if (PtInRect(&item.rc, pt))
            return item.Id;
    }
    return 0;
}

BOOL CPanel::Handle(UINT message, WPARAM wParam, LPARAM lParam, INT *pressed)
{
    *pressed = 0;
    INT old = Hot;
    switch (message)
    {
        case WM_MOUSEMOVE:
        {
            TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&track);
            Hot = At(lParam);
            if (Hot != old)
                InvalidateRect(hwnd, NULL, FALSE);
            return Hot || Down;
        }
        case WM_MOUSELEAVE:
            Hot = 0;
            if (Hot != old)
                InvalidateRect(hwnd, NULL, FALSE);
            return FALSE;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            Hot = Down = At(lParam);
            if (!Down)
                return FALSE;
            Keys = FALSE;
            Focus = Down;
            SetCapture(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return TRUE;
        case WM_LBUTTONUP:
            if (!Down)
                return FALSE;
            if (At(lParam) == Down)
                *pressed = Down;
            Down = 0;
            ReleaseCapture();
            InvalidateRect(hwnd, NULL, FALSE);
            return TRUE;
        case WM_CAPTURECHANGED:
            Down = 0;
            return FALSE;
        case WM_KEYDOWN:
            if (wParam == VK_TAB && !Items.empty())
            {
                INT count = (INT)Items.size(), at = -1, step = GetKeyState(VK_SHIFT) < 0 ? count - 1 : 1;
                for (INT i = 0; i < count; i++)
                {
                    if (Items[i].Id == Focus)
                        at = i;
                }
                Focus = Items[at < 0 ? 0 : (at + (Keys ? step : 0)) % count].Id;
                Keys = TRUE;
                InvalidateRect(hwnd, NULL, FALSE);
                return TRUE;
            }
            if ((wParam == VK_SPACE || wParam == VK_RETURN) && Keys && Focus)
            {
                *pressed = Focus;
                return TRUE;
            }
            return FALSE;
    }
    return FALSE;
}
