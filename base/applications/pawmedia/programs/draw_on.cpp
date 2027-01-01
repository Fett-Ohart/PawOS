/*
 * PROJECT:     Pawparazzi, PawOS's screenshots and recordings
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Arrows, boxes, words and so on, drawn on a picture
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include <gdiplus.h>
#include "snap.h"

#define DRAW_CLASS  L"PawSnapDraw"
#define TIMER_NOTE  1

enum Tool { TOOL_ARROW, TOOL_BOX, TOOL_PEN, TOOL_MARKER, TOOL_TEXT, TOOL_NUMBER, TOOL_HIDE, TOOL_CROP, TOOL_UNDO, TOOL_COUNT };
enum { ID_TOOL = 1, ID_COPY = 20, ID_SAVE, ID_SAVEAS, ID_FOLDER, ID_COLOR = 30 };

static const COLORREF Colors[] = { RGB(255, 64, 150), RGB(20, 200, 180), RGB(255, 205, 60), RGB(255, 255, 255), RGB(20, 18, 30) };

struct CShape
{
    Tool What;
    POINT From, To;             /* in the picture */
    COLORREF Color;
    std::vector<POINT> Way;     /* the pen */
    std::wstring Text;
    INT Number;
};

struct CDraw
{
    CPanel Panel;
    CCanvas Stage;              /* the picture, as big as it is */
    HBITMAP Picture;
    INT cx, cy;
    std::wstring Path;
    std::vector<CShape> Shapes;
    Tool Chosen = TOOL_ARROW;
    INT Color = 0;
    BOOL Drawing = FALSE, Typing = FALSE, Changed = FALSE;
    RECT View;                  /* where the picture is in the window */
    std::wstring Note;          /* "Copied", for a moment */
};

static INT s_Count;

INT Draw_Count()
{
    return s_Count;
}

/***** pictures in and out *****/

struct CGdiplus
{
    ULONG_PTR Token = 0;
    CGdiplus()
    {
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&Token, &input, NULL);
    }
    ~CGdiplus() { Gdiplus::GdiplusShutdown(Token); }
};

BOOL SavePicture(HBITMAP hbm, LPCWSTR path)
{
    static const CLSID png = { 0x557cf406, 0x1a04, 0x11d3, { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e } };
    static const CLSID jpeg = { 0x557cf401, 0x1a04, 0x11d3, { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e } };
    LPCWSTR ending = PathFindExtensionW(path);
    BOOL isJpeg = !lstrcmpiW(ending, L".jpg") || !lstrcmpiW(ending, L".jpeg"), done;
    CGdiplus start;
    {
        Gdiplus::Bitmap bitmap(hbm, (HPALETTE)NULL);
        ULONG quality = 92;
        Gdiplus::EncoderParameters params;
        params.Count = 1;
        params.Parameter[0].Guid = { 0x1d5be4b5, 0xfa4a, 0x452d, { 0x9c, 0xdd, 0x5d, 0xb3, 0x51, 0x05, 0xe7, 0xeb } };
        params.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
        params.Parameter[0].NumberOfValues = 1;
        params.Parameter[0].Value = &quality;
        /* first beside it: a full drive must not cost the picture that is there already */
        std::wstring beside = std::wstring(path) + L".new";
        done = bitmap.Save(beside.c_str(), isJpeg ? &jpeg : &png, isJpeg ? &params : NULL) == Gdiplus::Ok &&
               MoveFileExW(beside.c_str(), path, MOVEFILE_REPLACE_EXISTING);
        if (!done)
            DeleteFileW(beside.c_str());
    }
    return done;
}

static HBITMAP LoadPicture(LPCWSTR path)
{
    CGdiplus start;
    HBITMAP hbm = NULL;
    {
        Gdiplus::Bitmap file(path);
        INT cx = file.GetWidth(), cy = file.GetHeight();
        if (file.GetLastStatus() != Gdiplus::Ok || cx < 1 || cy < 1 || (LONGLONG)cx * cy > 100000000)
            return NULL;
        BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
        void *bits;
        HDC mem = CreateCompatibleDC(NULL);
        hbm = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
        if (hbm)
        {
            HGDIOBJ old = SelectObject(mem, hbm);
            PatBlt(mem, 0, 0, cx, cy, WHITENESS);
            {
                Gdiplus::Graphics graphics(mem);
                graphics.DrawImage(&file, 0, 0, cx, cy);
            }
            SelectObject(mem, old);
            GdiFlush();
        }
        DeleteDC(mem);
    }
    return hbm;
}

BOOL CopyPicture(HWND hwnd, HBITMAP hbm)
{
    BITMAP bm;
    if (!GetObjectW(hbm, sizeof(bm), &bm))
        return FALSE;
    INT cx = bm.bmWidth, cy = abs(bm.bmHeight);
    SIZE_T line = ((SIZE_T)cx * 3 + 3) & ~(SIZE_T)3, size = sizeof(BITMAPINFOHEADER) + line * cy;
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size);
    if (!hMem)
        return FALSE;
    BITMAPINFOHEADER *bih = (BITMAPINFOHEADER *)GlobalLock(hMem);
    bih->biSize = sizeof(*bih);
    bih->biWidth = cx;
    bih->biHeight = cy;
    bih->biPlanes = 1;
    bih->biBitCount = 24;
    bih->biSizeImage = (DWORD)(line * cy);
    HDC hdc = GetDC(NULL);
    GetDIBits(hdc, hbm, 0, cy, bih + 1, (BITMAPINFO *)bih, DIB_RGB_COLORS);
    ReleaseDC(NULL, hdc);
    GlobalUnlock(hMem);
    BOOL done = FALSE;
    for (INT i = 0; i < 10 && !done; i++)   /* somebody else may have it open for a moment */
    {
        if (!OpenClipboard(hwnd))
        {
            Sleep(20);
            continue;
        }
        EmptyClipboard();
        done = SetClipboardData(CF_DIB, hMem) != NULL;
        CloseClipboard();
    }
    if (!done)
        GlobalFree(hMem);
    return done;
}

/***** drawing *****/

static float Thick(const CDraw &d)
{
    return max(4.0f, min(14.0f, (d.cx + d.cy) / 550.0f));
}

static INT Letters(const CDraw &d)
{
    return (INT)(Thick(d) * 6.5f);
}

static RECT Between(const CShape &s)
{
    return { min(s.From.x, s.To.x), min(s.From.y, s.To.y), max(s.From.x, s.To.x), max(s.From.y, s.To.y) };
}

/* Big blocks. Each gets a little random shade, so that nobody can work out from them what letters were there */
static void Hide(CCanvas &c, RECT rc)
{
    RECT all = { 0, 0, c.cx, c.cy };
    if (!IntersectRect(&rc, &rc, &all))
        return;
    INT block = max(16, min((INT)(rc.right - rc.left), (INT)(rc.bottom - rc.top)) / 4);
    DWORD seed = rc.left * 7919 + rc.top * 104729 + 1;
    for (INT y = rc.top; y < rc.bottom; y += block)
    {
        for (INT x = rc.left; x < rc.right; x += block)
        {
            RECT b = { x, y, min(x + block, (INT)rc.right), min(y + block, (INT)rc.bottom) };
            INT r = 0, g = 0, bl = 0, n = 0;
            for (INT i = 0; i < 16; i++)
            {
                COLORREF cr = GetPixel(c.hdc, b.left + (b.right - b.left) * (i % 4) / 4, b.top + (b.bottom - b.top) * (i / 4) / 4);
                r += GetRValue(cr);
                g += GetGValue(cr);
                bl += GetBValue(cr);
                n++;
            }
            seed = seed * 1103515245 + 12345;
            COLORREF cr = Mix(RGB(r / n, g / n, bl / n), (seed >> 16) & 1 ? RGB(255, 255, 255) : RGB(0, 0, 0), (seed >> 20) % 70);
            HBRUSH brush = CreateSolidBrush(cr);
            FillRect(c.hdc, &b, brush);
            DeleteObject(brush);
        }
    }
    GdiFlush();
}

static void DrawShape(CDraw &d, const CShape &s, BOOL typing)
{
    CCanvas &c = d.Stage;
    float w = Thick(d), x1 = s.From.x, y1 = s.From.y, x2 = s.To.x, y2 = s.To.y;
    switch (s.What)
    {
        case TOOL_ARROW:
        {
            float dx = x2 - x1, dy = y2 - y1, length = sqrtf(dx * dx + dy * dy);
            if (length < 1)
                break;
            dx /= length;
            dy /= length;
            float head = min(w * 4.5f, length), half = head * 0.55f, bx = x2 - dx * head, by = y2 - dy * head;
            c.Line(x1, y1, bx + dx * w * 0.5f, by + dy * w * 0.5f, w, s.Color);
            float a[] = { x2, y2, bx - dy * half, by + dx * half, bx + dy * half, by - dx * half };
            Fill(c, a, 3, s.Color);
            break;
        }
        case TOOL_BOX:
            c.Line(x1, y1, x2, y1, w, s.Color);
            c.Line(x2, y1, x2, y2, w, s.Color);
            c.Line(x2, y2, x1, y2, w, s.Color);
            c.Line(x1, y2, x1, y1, w, s.Color);
            break;
        case TOOL_PEN:
            for (size_t i = 0; i < s.Way.size(); i++)
            {
                const POINT &a = s.Way[i ? i - 1 : 0], &b = s.Way[i];
                c.Line((float)a.x, (float)a.y, (float)b.x, (float)b.y, w, s.Color);
            }
            break;
        case TOOL_MARKER:
            c.Line(x1, y1, x2, y2, w * 5, s.Color, 110);
            break;
        case TOOL_TEXT:
        {
            LOGFONTW lf = { };
            GetObjectW(c.Bold, sizeof(lf), &lf);
            lf.lfHeight = -Letters(d);
            HFONT font = CreateFontIndirectW(&lf);
            std::wstring text = s.Text + (typing ? L"|" : L"");
            RECT rc = { s.From.x, s.From.y - Letters(d) * 2 / 3, c.cx * 4, s.From.y + Letters(d) * 2 / 3 };
            if (s.Text.empty() && typing)
                text = Str(IDS_D_TYPE);
            /* a thin edge, so that it can be read on everything */
            for (INT i = 0; i < 9; i++)
            {
                RECT edge = rc;
                OffsetRect(&edge, (i % 3 - 1) * 2, (i / 3 - 1) * 2);
                c.Text(font, ReadableOn(s.Color), text.c_str(), edge);
            }
            c.Text(font, s.Color, text.c_str(), rc);
            DeleteObject(font);
            break;
        }
        case TOOL_NUMBER:
        {
            float r = Letters(d) * 0.8f;
            WCHAR text[16];
            StringCchPrintfW(text, _countof(text), L"%d", s.Number);
            c.Line(x1, y1, x1, y1, r * 2, s.Color);
            LOGFONTW lf = { };
            GetObjectW(c.Bold, sizeof(lf), &lf);
            lf.lfHeight = -(INT)(r * 1.15f);
            HFONT font = CreateFontIndirectW(&lf);
            RECT rc = { (INT)(x1 - r), (INT)(y1 - r), (INT)(x1 + r), (INT)(y1 + r) };
            c.Text(font, ReadableOn(s.Color), text, rc, DT_CENTER);
            DeleteObject(font);
            break;
        }
        case TOOL_HIDE:
            Hide(c, Between(s));
            break;
        default:
            break;
    }
}

/* What is left after cutting */
static RECT Kept(const CDraw &d, BOOL withNewest)
{
    RECT rc = { 0, 0, d.cx, d.cy };
    size_t count = d.Shapes.size() - (d.Drawing && !withNewest ? 1 : 0);
    for (size_t i = 0; i < count; i++)
    {
        RECT cut = Between(d.Shapes[i]), both;
        if (d.Shapes[i].What == TOOL_CROP && IntersectRect(&both, &rc, &cut) && both.right - both.left >= 8 && both.bottom - both.top >= 8)
            rc = both;
    }
    return rc;
}

static void Render(CDraw &d)
{
    CCanvas &c = d.Stage;
    if (!c.hdc)
        return;
    HDC mem = CreateCompatibleDC(c.hdc);
    HGDIOBJ old = SelectObject(mem, d.Picture);
    BitBlt(c.hdc, 0, 0, d.cx, d.cy, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteDC(mem);
    GdiFlush();
    for (const CShape &s : d.Shapes)
        DrawShape(d, s, d.Typing && &s == &d.Shapes.back());
}

/* The finished picture, cut */
static HBITMAP Finished(CDraw &d)
{
    d.Typing = FALSE;
    Render(d);
    RECT rc = Kept(d, TRUE);
    INT cx = rc.right - rc.left, cy = rc.bottom - rc.top;
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
    void *bits;
    HBITMAP hbm = CreateDIBSection(d.Stage.hdc, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (hbm)
    {
        HDC mem = CreateCompatibleDC(d.Stage.hdc);
        HGDIOBJ old = SelectObject(mem, hbm);
        BitBlt(mem, 0, 0, cx, cy, d.Stage.hdc, rc.left, rc.top, SRCCOPY);
        SelectObject(mem, old);
        DeleteDC(mem);
        GdiFlush();
    }
    return hbm;
}

/***** the window *****/

static void Layout(CDraw &d)
{
    CPanel &p = d.Panel;
    CCanvas &c = p.c;
    INT left = c.S(16), right = c.cx - c.S(16), x = left, top = c.S(10);
    p.Items.clear();
    c.Clear();
    for (INT i = 0; i < TOOL_COUNT; i++)
    {
        std::wstring text = Str(IDS_S_TOOL + i);
        INT w = c.Width(c.Bold, text.c_str()) + c.S(44);
        p.Add(ID_TOOL + i, ITEM_TILE, { x, top, x + w, top + c.S(32) }, text, d.Chosen == i, (SnapIcon)(SNAP_ARROW + i));
        x += w + c.S(2);
    }
    x = left;
    top = c.cy - c.S(44);
    const UINT texts[] = { IDS_D_COPY, IDS_D_SAVE, IDS_D_SAVEAS, IDS_D_FOLDER };
    for (INT i = 0; i < 4; i++)
    {
        std::wstring text = Str(texts[i]);
        INT w = c.Width(c.Bold, text.c_str()) + c.S(30);
        if (i == 3 && d.Path.empty())
            continue;
        p.Add(ID_COPY + i, i ? ITEM_BUTTON : ITEM_DO, { x, top, x + w, top + c.S(32) }, text);
        x += w + c.S(8);
    }
    INT colors = right - c.S(28) * (INT)ARRAYSIZE(Colors);
    RECT note = { x + c.S(4), top, colors, top + c.S(32) };
    c.Text(c.Font, c.Accent, d.Note.c_str(), note);
    for (INT i = 0; i < (INT)ARRAYSIZE(Colors); i++)
        p.Add(ID_COLOR + i, ITEM_COLOR, { colors + i * c.S(28), top, colors + (i + 1) * c.S(28), top + c.S(32) }, L"", d.Color == i, SNAP_COLOR, Colors[i]);
    p.DrawItems();

    /* the picture as big as fits, but not bigger than it is */
    RECT kept = Kept(d, FALSE), room = { left, c.S(52), right, c.cy - c.S(56) };
    INT w = room.right - room.left, h = room.bottom - room.top, pw = kept.right - kept.left, ph = kept.bottom - kept.top;
    double f = min(1.0, min((double)w / pw, (double)h / ph));
    INT vw = max(1, (INT)(pw * f)), vh = max(1, (INT)(ph * f));
    d.View.left = room.left + (w - vw) / 2;
    d.View.top = room.top + (h - vh) / 2;
    d.View.right = d.View.left + vw;
    d.View.bottom = d.View.top + vh;
    if (w < 1 || h < 1)
        return;
    SetStretchBltMode(c.hdc, HALFTONE);
    SetBrushOrgEx(c.hdc, 0, 0, NULL);
    StretchBlt(c.hdc, d.View.left, d.View.top, vw, vh, d.Stage.hdc, kept.left, kept.top, pw, ph, SRCCOPY);
    GdiFlush();
    if (d.Drawing && d.Shapes.back().What == TOOL_CROP)
    {
        RECT cut = Between(d.Shapes.back());
        RECT box = { d.View.left + (INT)((cut.left - kept.left) * f), d.View.top + (INT)((cut.top - kept.top) * f),
                     d.View.left + (INT)((cut.right - kept.left) * f), d.View.top + (INT)((cut.bottom - kept.top) * f) };
        RECT dim[] = { { d.View.left, d.View.top, d.View.right, box.top }, { d.View.left, box.bottom, d.View.right, d.View.bottom },
                       { d.View.left, box.top, box.left, box.bottom }, { box.right, box.top, d.View.right, box.bottom } };
        for (const RECT &rc : dim)
            c.Plate(rc, 0, 0, 0, 140, 0, 0);
    }
}

static POINT ToPicture(const CDraw &d, LPARAM lParam)
{
    RECT kept = Kept(d, FALSE);
    INT vw = max(1, (INT)(d.View.right - d.View.left)), vh = max(1, (INT)(d.View.bottom - d.View.top));
    LONG x = kept.left + MulDiv(GET_X_LPARAM(lParam) - d.View.left, kept.right - kept.left, vw);
    LONG y = kept.top + MulDiv(GET_Y_LPARAM(lParam) - d.View.top, kept.bottom - kept.top, vh);
    return { max(kept.left, min(kept.right, x)), max(kept.top, min(kept.bottom, y)) };
}

static void Refresh(CDraw &d)
{
    Render(d);
    InvalidateRect(d.Panel.hwnd, NULL, FALSE);
}

static void EndTyping(CDraw &d)
{
    if (!d.Typing)
        return;
    d.Typing = FALSE;
    if (d.Shapes.back().Text.empty())
        d.Shapes.pop_back();
    Refresh(d);
}

static void Say(CDraw &d, UINT id)
{
    d.Note = Str(id);
    SetTimer(d.Panel.hwnd, TIMER_NOTE, 2500, NULL);
    InvalidateRect(d.Panel.hwnd, NULL, FALSE);
}

static void SetTitle(CDraw &d)
{
    LPCWSTR name = PathFindFileNameW(d.Path.c_str());
    SetWindowTextW(d.Panel.hwnd, d.Path.empty() ? Str(IDS_SNAP).c_str() : Format(IDS_D_TITLE, name).c_str());
}

static BOOL Save(CDraw &d, BOOL ask)
{
    EndTyping(d);
    std::wstring path = d.Path;
    if (ask || path.empty())
    {
        WCHAR file[MAX_PATH], filter[200];
        lstrcpynW(file, path.empty() ? L"Screenshot.png" : path.c_str(), _countof(file));
        LoadStringW(g_hInstance, IDS_D_FILTER, filter, _countof(filter));
        for (LPWSTR p = filter; *p; p++)
        {
            if (*p == L'|')
                *p = 0;
        }
        OPENFILENAMEW ofn = { sizeof(ofn) };
        ofn.hwndOwner = d.Panel.hwnd;
        ofn.lpstrFilter = filter;
        ofn.lpstrFile = file;
        ofn.nMaxFile = _countof(file);
        ofn.lpstrDefExt = L"png";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
        LPCWSTR old = PathFindExtensionW(file);
        ofn.nFilterIndex = !lstrcmpiW(old, L".jpg") || !lstrcmpiW(old, L".jpeg") ? 2 : 1;
        PathRemoveExtensionW(file);
        if (!GetSaveFileNameW(&ofn))
            return FALSE;
        LPCWSTR ending = PathFindExtensionW(file);
        if (lstrcmpiW(ending, L".png") && lstrcmpiW(ending, L".jpg") && lstrcmpiW(ending, L".jpeg"))
            StringCchCatW(file, _countof(file), ofn.nFilterIndex == 2 ? L".jpg" : L".png");
        path = file;
    }
    HBITMAP hbm = Finished(d);
    BOOL done = hbm && SavePicture(hbm, path.c_str());
    DeleteObject(hbm);
    if (!done)
    {
        MessageBoxW(d.Panel.hwnd, Str(IDS_D_FAIL).c_str(), Str(IDS_SNAP).c_str(), MB_OK | MB_ICONINFORMATION);
        return FALSE;
    }
    d.Path = path;
    d.Changed = FALSE;
    SetTitle(d);
    Say(d, IDS_D_SAVED);
    return TRUE;
}

static void Copy(CDraw &d)
{
    EndTyping(d);
    HBITMAP hbm = Finished(d);
    if (hbm && CopyPicture(d.Panel.hwnd, hbm))
        Say(d, IDS_D_COPIED);
    DeleteObject(hbm);
}

static void Undo(CDraw &d)
{
    d.Typing = FALSE;
    if (!d.Shapes.empty() && !d.Drawing)
    {
        d.Shapes.pop_back();
        d.Changed = TRUE;
        Refresh(d);
    }
}

static void Press(CDraw &d, INT id)
{
    if (id >= ID_COLOR)
    {
        d.Color = id - ID_COLOR;
        if (d.Typing)
        {
            d.Shapes.back().Color = Colors[d.Color];
            Render(d);
        }
    }
    else if (id == ID_COPY)
        Copy(d);
    else if (id == ID_SAVE || id == ID_SAVEAS)
        Save(d, id == ID_SAVEAS);
    else if (id == ID_FOLDER)
        ShellExecuteW(NULL, NULL, L"explorer.exe", (L"/select,\"" + d.Path + L"\"").c_str(), NULL, SW_SHOWNORMAL);
    else if (id == ID_TOOL + TOOL_UNDO)
        Undo(d);
    else
    {
        EndTyping(d);
        d.Chosen = (Tool)(id - ID_TOOL);
    }
    InvalidateRect(d.Panel.hwnd, NULL, FALSE);
}

static BOOL OnKey(CDraw &d, WPARAM key)
{
    BOOL ctrl = GetKeyState(VK_CONTROL) < 0;
    if (ctrl && key == 'Z')
        Undo(d);
    else if (ctrl && key == 'C')
        Copy(d);
    else if (ctrl && key == 'S')
        Save(d, GetKeyState(VK_SHIFT) < 0);
    else if (key == VK_ESCAPE && d.Typing)
    {
        d.Typing = FALSE;
        d.Shapes.pop_back();
        Refresh(d);
    }
    else if (key == VK_ESCAPE)
        PostMessageW(d.Panel.hwnd, WM_CLOSE, 0, 0);
    else
        return FALSE;
    return TRUE;
}

static void OnDown(CDraw &d, LPARAM lParam)
{
    POINT at = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    EndTyping(d);
    if (!PtInRect(&d.View, at))
        return;
    CShape s = { d.Chosen };
    s.From = s.To = ToPicture(d, lParam);
    s.Color = Colors[d.Color];
    d.Panel.Keys = FALSE;
    if (d.Chosen == TOOL_NUMBER)
    {
        s.Number = 1;
        for (const CShape &old : d.Shapes)
            s.Number += old.What == TOOL_NUMBER;
    }
    else if (d.Chosen == TOOL_TEXT)
        d.Typing = TRUE;
    else
    {
        d.Drawing = TRUE;
        s.Way.push_back(s.From);
        SetCapture(d.Panel.hwnd);
    }
    d.Shapes.push_back(s);
    if (d.Chosen == TOOL_NUMBER)
        d.Changed = TRUE;
    Refresh(d);
}

static void OnUp(CDraw &d)
{
    d.Drawing = FALSE;
    const CShape &s = d.Shapes.back();
    RECT rc = Between(s);
    INT w = rc.right - rc.left, h = rc.bottom - rc.top;
    BOOL area = s.What == TOOL_HIDE || s.What == TOOL_CROP;
    if (area ? w < 8 || h < 8 : s.What != TOOL_PEN && w < 4 && h < 4)
        d.Shapes.pop_back();        /* only a click */
    else
        d.Changed = TRUE;
    Refresh(d);
}

static LRESULT CALLBACK DrawProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    CDraw *d = (CDraw *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    INT pressed;
    if (!d)
        return DefWindowProcW(hwnd, message, wParam, lParam);
    if (!d->Drawing && !(d->Typing && message == WM_KEYDOWN) && d->Panel.Handle(message, wParam, lParam, &pressed))
    {
        if (pressed)
            Press(*d, pressed);
        return 0;
    }
    switch (message)
    {
        case WM_ERASEBKGND:
            return TRUE;
        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED)
                d->Panel.c.Plain(max(1, (INT)LOWORD(lParam)), max(1, (INT)HIWORD(lParam)), d->Panel.c.Face);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_GETMINMAXINFO:
        {
            MINMAXINFO *mm = (MINMAXINFO *)lParam;
            mm->ptMinTrackSize.x = d->Panel.c.S(880);
            mm->ptMinTrackSize.y = d->Panel.c.S(320);
            return 0;
        }
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (d->Panel.c.hdc)
            {
                Layout(*d);
                d->Panel.c.Show(hdc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
        {
            RECT rc;
            d->Panel.ReadColors();
            GetClientRect(hwnd, &rc);
            d->Panel.c.Plain(max(1, (INT)rc.right), max(1, (INT)rc.bottom), d->Panel.c.Face);
            InvalidateRect(hwnd, NULL, FALSE);
            break;
        }
        case WM_SETCURSOR:
        {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (LOWORD(lParam) == HTCLIENT && PtInRect(&d->View, pt))
            {
                SetCursor(LoadCursorW(NULL, (LPCWSTR)(d->Chosen == TOOL_TEXT ? IDC_IBEAM : IDC_CROSS)));
                return TRUE;
            }
            break;
        }
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            OnDown(*d, lParam);
            return 0;
        case WM_MOUSEMOVE:
            if (d->Drawing)
            {
                CShape &s = d->Shapes.back();
                POINT to = ToPicture(*d, lParam);
                if (to.x == s.To.x && to.y == s.To.y)
                    return 0;
                s.To = to;
                if (s.What == TOOL_PEN)
                    s.Way.push_back(to);
                Refresh(*d);
            }
            return 0;
        case WM_LBUTTONUP:
            if (d->Drawing)
            {
                OnUp(*d);
                ReleaseCapture();
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (d->Drawing)
                OnUp(*d);
            return 0;
        case WM_KEYDOWN:
            if (OnKey(*d, wParam))
                return 0;
            break;
        case WM_CHAR:
            if (d->Typing)
            {
                std::wstring &text = d->Shapes.back().Text;
                if (wParam == '\r')
                {
                    EndTyping(*d);
                    return 0;
                }
                if (wParam == '\b' && !text.empty())
                    text.pop_back();
                else if (wParam >= ' ' && text.size() < 200)
                {
                    text += (WCHAR)wParam;
                    d->Changed = TRUE;
                }
                Refresh(*d);
            }
            return 0;
        case WM_TIMER:
            KillTimer(hwnd, TIMER_NOTE);
            d->Note.clear();
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_CLOSE:
            EndTyping(*d);
            if (d->Changed)
            {
                INT answer = MessageBoxW(hwnd, Str(IDS_D_ASK).c_str(), Str(IDS_SNAP).c_str(), MB_YESNOCANCEL | MB_ICONQUESTION);
                if (answer == IDCANCEL || (answer == IDYES && !Save(*d, FALSE)))
                    return 0;
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            DeleteObject(d->Picture);
            delete d;
            s_Count--;
            PostMessageW(g_hwnd, WM_CLOSED_DRAW, 0, 0);
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

BOOL Draw_Open(HBITMAP hbm, LPCWSTR path)
{
    static BOOL registered;
    BITMAP bm;
    if (!GetObjectW(hbm, sizeof(bm), &bm))
        return FALSE;
    if (!registered)
    {
        WNDCLASSEXW wc = { sizeof(wc), CS_DBLCLKS };
        wc.lpfnWndProc = DrawProc;
        wc.hInstance = g_hInstance;
        wc.hIcon = LoadIconW(g_hInstance, MAKEINTRESOURCEW(IDI_SNAP));
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        wc.lpszClassName = DRAW_CLASS;
        registered = RegisterClassExW(&wc) != 0;
    }
    CDraw *d = new CDraw;
    d->cx = bm.bmWidth;
    d->cy = abs(bm.bmHeight);
    d->Path = path;
    SetRectEmpty(&d->View);
    d->Panel.ReadColors();
    d->Stage.ReadColors();
    MONITORINFO mi = { sizeof(mi) };
    POINT pt;
    GetCursorPos(&pt);
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    INT w = mi.rcWork.right - mi.rcWork.left, h = mi.rcWork.bottom - mi.rcWork.top;
    INT cx = min(w, max(d->Panel.c.S(900), min(w * 9 / 10, d->cx + d->Panel.c.S(50))));
    INT cy = min(h, max(d->Panel.c.S(360), min(h * 9 / 10, d->cy + d->Panel.c.S(150))));
    if (!d->Stage.Plain(d->cx, d->cy, 0))
    {
        delete d;
        return FALSE;
    }
    d->Picture = hbm;
    HWND hwnd = CreateWindowExW(0, DRAW_CLASS, NULL, WS_OVERLAPPEDWINDOW, mi.rcWork.left + (w - cx) / 2, mi.rcWork.top + (h - cy) / 2, cx, cy,
                                NULL, NULL, g_hInstance, NULL);
    if (!hwnd)
    {
        delete d;
        return FALSE;
    }
    d->Panel.hwnd = hwnd;
    d->Panel.ReadColors();
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)d);
    s_Count++;
    SetTitle(*d);
    Render(*d);
    RECT rc;
    GetClientRect(hwnd, &rc);
    d->Panel.c.Plain(max(1, (INT)rc.right), max(1, (INT)rc.bottom), d->Panel.c.Face);
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    return TRUE;
}

BOOL Draw_OpenFile(LPCWSTR path)
{
    HBITMAP hbm = LoadPicture(path);
    if (!hbm)
        return FALSE;
    LPCWSTR ending = PathFindExtensionW(path);
    BOOL same = !lstrcmpiW(ending, L".png") || !lstrcmpiW(ending, L".jpg") || !lstrcmpiW(ending, L".jpeg");
    WCHAR full[MAX_PATH];
    if (!GetFullPathNameW(path, _countof(full), full, NULL))
        lstrcpynW(full, path, _countof(full));
    if (Draw_Open(hbm, same ? full : L""))
        return TRUE;
    DeleteObject(hbm);
    return FALSE;
}
