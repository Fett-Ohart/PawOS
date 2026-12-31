/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Clipboard history: Win+V brings back what was copied before
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Off until someone turns it on. What was copied stays in memory only: it is never written to a drive and is gone after
 * logging off. Programs that mark a copy as private, as password managers do, are left out.
 */

#include "precomp.h"
#include <math.h>
#include "canvas.h"
#include "find.h"
#include "clip.h"

#define MARGIN      14
#define CX_PANEL    400
#define CY_HEADER   48
#define CY_ROW      54
#define CY_FOOT     32
#define PAD         12
#define ROWS        7
#define MAX_CLIPS   25
#define MAX_TEXT    (512 * 1024)            /* letters */
#define MAX_PICTURE (64 * 1024 * 1024)      /* bytes */
#define TIMER_PASTE 1

struct CClip
{
    LPWSTR Text;
    BYTE *Dib;
    SIZE_T Size;
    INT cx, cy;
    CPic Pic;
    CClip() : Text(NULL), Dib(NULL), Size(0), cx(0), cy(0) {}
    ~CClip()
    {
        if (Text)
            SecureZeroMemory(Text, Size);
        free(Text);
        free(Dib);
    }
};

enum { BUTTON_NONE = -1, BUTTON_ON = -2, BUTTON_CLEAR = -3 };

static const WCHAR s_szKey[] = L"Software\\Rune Paw\\PawOS\\Kit";
static HWND s_hwnd, s_hwndBefore;
static CCanvas s_Canvas;
static CClip *s_Clips[MAX_CLIPS];
static INT s_cClips, s_Hot, s_Top, s_Button = BUTTON_NONE;
static BOOL s_On, s_Own;
static UINT s_Private[3], s_Include;

BOOL Clip_IsOn()
{
    return s_On;
}

static void ClearAll()
{
    while (s_cClips)
        delete s_Clips[--s_cClips];
    s_Hot = s_Top = 0;
}

static void TurnOn(BOOL on)
{
    DWORD value = on;
    s_On = on;
    SHSetValueW(HKEY_CURRENT_USER, s_szKey, L"ClipboardHistory", REG_DWORD, &value, sizeof(value));
    if (!on)
        ClearAll();
    else
        Clip_Changed();
}

/***** remembering *****/

/* Password managers put one of these beside a copy that nobody should keep */
static BOOL IsPrivate()
{
    for (INT i = 0; i < 3; i++)
    {
        if (IsClipboardFormatAvailable(s_Private[i]))
            return TRUE;
    }
    if (IsClipboardFormatAvailable(s_Include))
    {
        HGLOBAL hMem = GetClipboardData(s_Include);
        DWORD *p = hMem && GlobalSize(hMem) >= sizeof(DWORD) ? (DWORD *)GlobalLock(hMem) : NULL;
        BOOL no = p && !*p;
        if (p)
            GlobalUnlock(hMem);
        return no;
    }
    return FALSE;
}

/* Where the pixels start in a DIB from the clipboard, or 0 for one that isn't right */
static SIZE_T DibOffset(const BITMAPINFOHEADER *bih, SIZE_T size)
{
    if (size < sizeof(*bih) || bih->biSize < sizeof(*bih) || bih->biSize > size || bih->biWidth <= 0 || !bih->biHeight ||
        bih->biWidth > 32767 || bih->biHeight > 32767 || bih->biHeight < -32767)
    {
        return 0;
    }
    SIZE_T offset = bih->biSize;
    if (bih->biCompression == BI_BITFIELDS && bih->biSize == sizeof(*bih))
        offset += 12;
    if (bih->biBitCount <= 8)
    {
        DWORD most = 1u << bih->biBitCount;
        offset += (bih->biClrUsed && bih->biClrUsed <= most ? bih->biClrUsed : most) * sizeof(RGBQUAD);
    }
    else
    {
        if (bih->biClrUsed > 256)
            return 0;
        offset += bih->biClrUsed * sizeof(RGBQUAD);
    }
    if (bih->biCompression == BI_RGB || bih->biCompression == BI_BITFIELDS)
    {
        SIZE_T line = ((SIZE_T)bih->biWidth * bih->biBitCount + 31) / 32 * 4;
        if (offset + line * abs((INT)bih->biHeight) > size)
            return 0;
    }
    return offset < size ? offset : 0;
}

static CClip *ReadClip()
{
    CClip *clip = new CClip;
    HGLOBAL hMem;
    if (IsClipboardFormatAvailable(CF_UNICODETEXT) && (hMem = GetClipboardData(CF_UNICODETEXT)) != NULL)
    {
        SIZE_T size = GlobalSize(hMem);
        LPCWSTR p = size && size <= MAX_TEXT * sizeof(WCHAR) ? (LPCWSTR)GlobalLock(hMem) : NULL;
        if (p)
        {
            clip->Size = size + sizeof(WCHAR);
            clip->Text = (LPWSTR)calloc(1, clip->Size);
            if (clip->Text)
                CopyMemory(clip->Text, p, size);
            GlobalUnlock(hMem);
            if (clip->Text && clip->Text[0])
                return clip;
        }
    }
    else if (IsClipboardFormatAvailable(CF_DIB) && (hMem = GetClipboardData(CF_DIB)) != NULL)
    {
        SIZE_T size = GlobalSize(hMem);
        const BITMAPINFOHEADER *p = size && size <= MAX_PICTURE ? (const BITMAPINFOHEADER *)GlobalLock(hMem) : NULL;
        if (p)
        {
            if (DibOffset(p, size))
            {
                clip->Dib = (BYTE *)malloc(size);
                clip->Size = size;
                clip->cx = p->biWidth;
                clip->cy = abs((INT)p->biHeight);
                if (clip->Dib)
                    CopyMemory(clip->Dib, p, size);
            }
            GlobalUnlock(hMem);
            if (clip->Dib)
                return clip;
        }
    }
    delete clip;
    return NULL;
}

static void MoveToTop(INT index)
{
    CClip *clip = s_Clips[index];
    for (; index > 0; index--)
        s_Clips[index] = s_Clips[index - 1];
    s_Clips[0] = clip;
}

void Clip_Changed()
{
    if (s_Own)
    {
        s_Own = FALSE;      /* that was us, bringing one back */
        return;
    }
    if (!s_On || !OpenClipboard(s_hwnd))
        return;
    CClip *clip = IsPrivate() ? NULL : ReadClip();
    CloseClipboard();
    if (!clip)
        return;

    for (INT i = 0; i < s_cClips; i++)
    {
        CClip *p = s_Clips[i];
        if ((p->Text && clip->Text && !lstrcmpW(p->Text, clip->Text)) ||
            (p->Dib && clip->Dib && p->Size == clip->Size && !memcmp(p->Dib, clip->Dib, p->Size)))
        {
            delete clip;
            MoveToTop(i);
            clip = NULL;
            break;
        }
    }
    if (clip)
    {
        if (s_cClips == MAX_CLIPS)
            delete s_Clips[--s_cClips];
        s_Clips[s_cClips++] = clip;
        MoveToTop(s_cClips - 1);
    }
    if (IsWindowVisible(s_hwnd))
        InvalidateRect(s_hwnd, NULL, FALSE);
}

/***** drawing *****/

static RECT RowRect(INT i)
{
    CCanvas &c = s_Canvas;
    INT x = c.S(MARGIN + PAD), y = c.S(MARGIN + CY_HEADER + (i - s_Top) * CY_ROW);
    RECT rc = { x, y, c.cx - x, y + c.S(CY_ROW - 4) };
    return rc;
}

static RECT ButtonRect(INT button)
{
    CCanvas &c = s_Canvas;
    if (button == BUTTON_ON && !s_On)
    {
        RECT rc = { c.S(MARGIN + PAD), c.S(MARGIN + 208), c.S(MARGIN + PAD + 140), c.S(MARGIN + 242) };
        return rc;
    }
    INT right = c.cx - c.S(MARGIN + PAD) - (button == BUTTON_ON ? 0 : c.S(82));
    RECT rc = { right - c.S(76), c.S(MARGIN + 11), right, c.S(MARGIN + 37) };
    return rc;
}

static void ThumbNail(CClip *clip, INT size)
{
    if (clip->Pic.cx == size)
        return;
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB } };
    DWORD *bits = NULL;
    HDC hdc = CreateCompatibleDC(NULL);
    HBITMAP hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (hdc && hbm)
    {
        HGDIOBJ old = SelectObject(hdc, hbm);
        const BITMAPINFO *info = (const BITMAPINFO *)clip->Dib;
        INT cx = clip->cx >= clip->cy ? size : max(1, size * clip->cx / clip->cy);
        INT cy = clip->cy >= clip->cx ? size : max(1, size * clip->cy / clip->cx);
        INT x = (size - cx) / 2, y = (size - cy) / 2;
        ZeroMemory(bits, size * size * sizeof(DWORD));
        SetStretchBltMode(hdc, HALFTONE);
        StretchDIBits(hdc, x, y, cx, cy, 0, 0, clip->cx, clip->cy, clip->Dib + DibOffset(&info->bmiHeader, clip->Size),
                      info, DIB_RGB_COLORS, SRCCOPY);
        GdiFlush();
        for (INT j = y; j < y + cy; j++)
        {
            for (INT i = x; i < x + cx; i++)
                bits[j * size + i] |= 0xFF000000;
        }
        clip->Pic.Scale(bits, size, size, size);
        SelectObject(hdc, old);
    }
    if (hbm)
        DeleteObject(hbm);
    if (hdc)
        DeleteDC(hdc);
}

static void Button(INT button, UINT text, BOOL strong)
{
    CCanvas &c = s_Canvas;
    WCHAR label[64];
    RECT rc = ButtonRect(button);
    BOOL hot = s_Button == button;
    LoadStringW(g_hInstance, text, label, _countof(label));
    if (strong)
        c.Plate(rc, c.S(8), Mix(RGB(207, 47, 116), RGB(255, 255, 255), hot ? 50 : 0), RGB(156, 14, 76), 256, RGB(255, 200, 225), hot ? 256 : 110);
    else
        c.Plate(rc, c.S(8), c.Words, c.Words, hot ? 60 : 20, c.Sub, hot ? 220 : 90);
    c.Text(strong ? c.Bold : c.Small, strong ? RGB(255, 255, 255) : c.Words, label, rc, DT_CENTER);
}

static void Draw()
{
    CCanvas &c = s_Canvas;
    WCHAR text[512];
    c.Clear();
    RECT title = { c.S(MARGIN + PAD + 2), c.S(MARGIN), c.cx - c.S(MARGIN + PAD), c.S(MARGIN + CY_HEADER) };
    LoadStringW(g_hInstance, IDS_CLIP_TITLE, text, _countof(text));
    c.Text(c.Bold, c.Words, text, title);

    if (!s_On)
    {
        RECT rc = { title.left, c.S(MARGIN + CY_HEADER), title.right, c.S(MARGIN + 204) };
        LoadStringW(g_hInstance, IDS_CLIP_OFFER, text, _countof(text));
        c.Text(c.Font, c.Sub, text, rc, DT_WORDBREAK);
        Button(BUTTON_ON, IDS_CLIP_TURNON, TRUE);
        return;
    }
    Button(BUTTON_ON, IDS_CLIP_TURNOFF, FALSE);
    if (s_cClips)
        Button(BUTTON_CLEAR, IDS_CLIP_CLEAR, FALSE);
    else
    {
        RECT rc = RowRect(s_Top);
        LoadStringW(g_hInstance, IDS_CLIP_EMPTY, text, _countof(text));
        c.Text(c.Font, c.Sub, text, rc, DT_CENTER);
    }

    for (INT i = s_Top; i < s_cClips && i < s_Top + ROWS; i++)
    {
        CClip *clip = s_Clips[i];
        RECT rc = RowRect(i);
        if (i == s_Hot)
            c.Plate(rc, c.S(9), c.Accent, c.Accent, 56, c.Accent, 200);
        else
            c.Plate(rc, c.S(9), c.Words, c.Words, 12, 0, 0);
        rc.left += c.S(12);
        rc.right -= c.S(12);
        if (clip->Dib)
        {
            INT size = c.S(42);
            ThumbNail(clip, size);
            c.Picture(clip->Pic, rc.left, (rc.top + rc.bottom - size) / 2);
            WCHAR pattern[64];
            LoadStringW(g_hInstance, IDS_CLIP_PICTURE, pattern, _countof(pattern));
            StringCchPrintfW(text, _countof(text), pattern, clip->cx, clip->cy);
            rc.left += size + c.S(12);
            c.Text(c.Font, c.Words, text, rc);
            continue;
        }
        /* two lines of it, without the empty room at the start and in between */
        INT at = 0;
        BOOL space = TRUE;
        for (LPCWSTR p = clip->Text; *p && at < (INT)_countof(text) - 1; p++)
        {
            BOOL blank = *p <= L' ';
            if (!blank || !space)
                text[at++] = blank ? L' ' : *p;
            space = blank;
        }
        text[at] = 0;
        rc.top += c.S(6);
        rc.bottom -= c.S(4);
        c.Text(c.Font, c.Words, text, rc, DT_WORDBREAK | DT_EDITCONTROL);
    }
    RECT foot = { title.left, c.cy - c.S(MARGIN + CY_FOOT), title.right, c.cy - c.S(MARGIN + 4) };
    LoadStringW(g_hInstance, IDS_CLIP_KEYS, text, _countof(text));
    c.Text(c.Small, c.Sub, text, foot);
}

/***** the window *****/

static void Hide()
{
    ShowWindow(s_hwnd, SW_HIDE);
    s_Canvas.Free();
}

static void Paste(INT index)
{
    if (index < 0 || index >= s_cClips)
        return;
    CClip *clip = s_Clips[index];
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, clip->Size);
    if (!hMem)
        return;
    CopyMemory(GlobalLock(hMem), clip->Text ? (LPVOID)clip->Text : clip->Dib, clip->Size);
    GlobalUnlock(hMem);
    BOOL done = FALSE;
    if (OpenClipboard(s_hwnd))
    {
        s_Own = TRUE;
        EmptyClipboard();
        done = SetClipboardData(clip->Text ? CF_UNICODETEXT : CF_DIB, hMem) != NULL;
        CloseClipboard();
    }
    if (!done)
    {
        s_Own = FALSE;
        GlobalFree(hMem);
        return;
    }
    MoveToTop(index);
    Hide();
    /* back to where the typing was, and paste it there once that window is awake */
    if (s_hwndBefore && IsWindow(s_hwndBefore))
    {
        SetForegroundWindow(s_hwndBefore);
        SetTimer(s_hwnd, TIMER_PASTE, 120, NULL);
    }
}

static void MoveHot(INT index)
{
    s_Hot = max(0, min(index, s_cClips - 1));
    if (s_Hot < s_Top)
        s_Top = s_Hot;
    if (s_Hot >= s_Top + ROWS)
        s_Top = s_Hot - ROWS + 1;
    InvalidateRect(s_hwnd, NULL, FALSE);
}

static void Remove(INT index)
{
    if (index < 0 || index >= s_cClips)
        return;
    delete s_Clips[index];
    s_cClips--;
    for (; index < s_cClips; index++)
        s_Clips[index] = s_Clips[index + 1];
    s_Top = max(0, min(s_Top, s_cClips - ROWS));
    MoveHot(s_Hot);
}

static INT HitTest(LPARAM lParam)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    RECT rc = ButtonRect(BUTTON_ON);
    if (PtInRect(&rc, pt))
        return BUTTON_ON;
    rc = ButtonRect(BUTTON_CLEAR);
    if (s_On && s_cClips && PtInRect(&rc, pt))
        return BUTTON_CLEAR;
    for (INT i = s_Top; s_On && i < s_cClips && i < s_Top + ROWS; i++)
    {
        rc = RowRect(i);
        if (PtInRect(&rc, pt))
            return i;
    }
    return BUTTON_NONE;
}

static LRESULT CALLBACK ClipProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (s_Canvas.hdc)
            {
                Draw();
                s_Canvas.Show(hdc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && IsWindowVisible(hwnd))
                Hide();
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE)
                Hide();
            else if (!s_On)
            {
                if (wParam == VK_RETURN)
                {
                    TurnOn(TRUE);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            else if (wParam == VK_RETURN)
                Paste(s_Hot);
            else if (wParam == VK_UP)
                MoveHot(s_Hot - 1);
            else if (wParam == VK_DOWN)
                MoveHot(s_Hot + 1);
            else if (wParam == VK_PRIOR)
                MoveHot(s_Hot - ROWS);
            else if (wParam == VK_NEXT)
                MoveHot(s_Hot + ROWS);
            else if (wParam == VK_DELETE)
                Remove(s_Hot);
            return 0;

        case WM_MOUSEMOVE:
        {
            INT hit = HitTest(lParam), button = hit < 0 ? hit : BUTTON_NONE;
            if ((hit >= 0 && hit != s_Hot) || button != s_Button)
            {
                if (hit >= 0)
                    s_Hot = hit;
                s_Button = button;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_MOUSEWHEEL:
            s_Top = max(0, min(s_Top - GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA, s_cClips - ROWS));
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_LBUTTONUP:
        {
            INT hit = HitTest(lParam);
            if (hit == BUTTON_ON)
                TurnOn(!s_On);
            else if (hit == BUTTON_CLEAR)
                ClearAll();
            else if (hit >= 0)
                Paste(hit);
            if (IsWindowVisible(hwnd))
                InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_TIMER:
            KillTimer(hwnd, wParam);
            if (GetForegroundWindow() == s_hwndBefore)
            {
                keybd_event(VK_CONTROL, 0, 0, 0);
                keybd_event('V', 0, 0, 0);
                keybd_event('V', 0, KEYEVENTF_KEYUP, 0);
                keybd_event(VK_CONTROL, 0, KEYEVENTF_KEYUP, 0);
            }
            return 0;

        case WM_CLOSE:
            Hide();
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void Clip_Init(HWND)
{
    DWORD value = 0, size = sizeof(value);
    SHGetValueW(HKEY_CURRENT_USER, s_szKey, L"ClipboardHistory", NULL, &value, &size);
    s_On = value == 1;
    s_Private[0] = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    s_Private[1] = RegisterClipboardFormatW(L"Clipboard Viewer Ignore");
    s_Private[2] = RegisterClipboardFormatW(L"x-kde-passwordManagerHint");
    s_Include = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = ClipProc;
    wc.hInstance = g_hInstance;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"PawKitClip";
    RegisterClassExW(&wc);
    WCHAR title[64];
    LoadStringW(g_hInstance, IDS_CLIP_TITLE, title, _countof(title));
    s_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, title, WS_POPUP, 0, 0, 10, 10, NULL, NULL,
                             g_hInstance, NULL);
}

void Clip_Toggle()
{
    if (IsWindowVisible(s_hwnd))
    {
        Hide();
        return;
    }
    s_hwndBefore = GetForegroundWindow();

    /* beside the place where you are typing, else beside the mouse */
    POINT pt;
    GUITHREADINFO gti = { sizeof(gti) };
    if (GetGUIThreadInfo(0, &gti) && gti.hwndCaret)
    {
        pt.x = gti.rcCaret.left;
        pt.y = gti.rcCaret.bottom;
        ClientToScreen(gti.hwndCaret, &pt);
    }
    else
    {
        GetCursorPos(&pt);
    }
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    CCanvas &c = s_Canvas;
    c.ReadColors();
    INT cx = c.S(CX_PANEL + 2 * MARGIN), cy = c.S(2 * MARGIN + CY_HEADER + ROWS * CY_ROW + CY_FOOT);
    INT x = max(mi.rcWork.left, min(pt.x, mi.rcWork.right - cx));
    INT y = max(mi.rcWork.top, min(pt.y, mi.rcWork.bottom - cy));
    if (!c.Glass(x, y, cx, cy, c.S(MARGIN)))
        return;
    s_Hot = s_Top = 0;
    s_Button = BUTTON_NONE;
    SetWindowPos(s_hwnd, HWND_TOPMOST, x, y, cx, cy, SWP_SHOWWINDOW);
    SetForegroundWindow(s_hwnd);
    SetFocus(s_hwnd);
}
