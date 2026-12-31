/*
 * PROJECT:     PawOS Player
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window: plays songs and videos
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include "engine.h"
#include "cisco.h"
#include "extras.h"
#include "ui.h"

#define PLAYER_CLASS    L"PawOS Player"
#define KEY             L"Software\\PawOS\\Player"
#define COPY_OPEN       0x504C4159
#define TIMER_TICK      1
#define TIMER_HIDE      2
#define CY_BAR          84
#define HIDE_MS         2500

enum { CMD_OPEN = 1, CMD_REPEAT, CMD_FULL, CMD_CISCO, CMD_LICENCE };

/* the buttons in the bar, in the order of their tips */
enum Button { B_OPEN, B_PREVIOUS, B_BACK, B_PLAY, B_FORWARD, B_NEXT, B_SOUND, B_FULL, B_MORE, B_COUNT, B_SEEK, B_VOLUME, B_ACTION, B_NONE };

enum Notice { NOTICE_NONE, NOTICE_EMPTY, NOTICE_TEXT, NOTICE_CISCO, NOTICE_CISCO_OFF, NOTICE_CISCO_BUSY, NOTICE_EXTRAS };

HINSTANCE g_hInstance;

static HWND s_hwnd, s_hwndTip;
static CCanvas s_Bar, s_Stage;
static CMedia *s_Media;
static INT s_Id;
static WCHAR s_Path[MAX_PATH * 4];
static Notice s_Notice = NOTICE_EMPTY;
static std::wstring s_Text;
static HBITMAP s_Cover;
static INT s_cxCover, s_cyCover, s_CoverSize;
static BOOL s_StageDirty = TRUE;
static INT s_Volume = 80, s_Progress;
static BOOL s_Muted, s_Repeat, s_Full, s_BarHidden, s_Ended;
static Button s_Hot = B_NONE, s_Down = B_NONE;
static double s_SeekAt;
static RECT s_Action;
static WINDOWPLACEMENT s_Before = { sizeof(s_Before) };
static POINT s_LastMouse;

static std::wstring Str(UINT id)
{
    WCHAR text[1024];
    text[0] = 0;
    LoadStringW(g_hInstance, id, text, _countof(text));
    return text;
}

static std::wstring Format(UINT id, LPCWSTR value)
{
    WCHAR text[1536];
    StringCchPrintfW(text, _countof(text), Str(id).c_str(), value);
    return text;
}

static DWORD ReadSetting(LPCWSTR name, DWORD value)
{
    DWORD size = sizeof(value);
    SHGetValueW(HKEY_CURRENT_USER, KEY, name, NULL, &value, &size);
    return value;
}

static void WriteSetting(LPCWSTR name, DWORD value)
{
    SHSetValueW(HKEY_CURRENT_USER, KEY, name, REG_DWORD, &value, sizeof(value));
}

/***** where things are *****/

static RECT BarRect()
{
    RECT rc;
    GetClientRect(s_hwnd, &rc);
    rc.top = max((LONG)0, rc.bottom - s_Bar.S(CY_BAR));
    return rc;
}

static RECT StageRect()
{
    RECT rc;
    GetClientRect(s_hwnd, &rc);
    if (!s_Full)
        rc.bottom = max(rc.top, rc.bottom - s_Bar.S(CY_BAR));
    return rc;
}

/* the picture, as big as fits */
static RECT PictureRect()
{
    RECT rc = StageRect();
    if (!s_Media || !s_Media->HasVideo)
        return rc;
    INT w = rc.right - rc.left, h = rc.bottom - rc.top;
    INT cx = w, cy = (INT)((LONGLONG)w * s_Media->cyVideo / s_Media->cxVideo);
    if (cy > h)
    {
        cy = h;
        cx = (INT)((LONGLONG)h * s_Media->cxVideo / s_Media->cyVideo);
    }
    rc.left += (w - cx) / 2;
    rc.top += (h - cy) / 2;
    rc.right = rc.left + cx;
    rc.bottom = rc.top + cy;
    return rc;
}

/* inside the bar */
static RECT ButtonRect(Button button)
{
    CCanvas &c = s_Bar;
    INT cx = c.cx, middle = c.S(52), half = c.S(17), x = 0;
    RECT rc = { 0, 0, 0, 0 };
    switch (button)
    {
        case B_SEEK:
        {
            RECT seek = { c.S(70), c.S(6), cx - c.S(70), c.S(28) };
            return seek;
        }
        case B_VOLUME:
        {
            RECT volume = { cx - c.S(188), middle - c.S(12), cx - c.S(98), middle + c.S(12) };
            return volume;
        }
        case B_OPEN:     x = c.S(30); break;
        case B_PREVIOUS: x = cx / 2 - c.S(96); break;
        case B_BACK:     x = cx / 2 - c.S(52); break;
        case B_PLAY:     x = cx / 2; half = c.S(22); break;
        case B_FORWARD:  x = cx / 2 + c.S(52); break;
        case B_NEXT:     x = cx / 2 + c.S(96); break;
        case B_SOUND:    x = cx - c.S(208); break;
        case B_FULL:     x = cx - c.S(68); break;
        case B_MORE:     x = cx - c.S(30); break;
        default:         return rc;
    }
    /* narrow windows: the middle wins */
    if ((button == B_SOUND || button == B_VOLUME) && cx < c.S(500))
        return rc;
    SetRect(&rc, x - half, middle - half, x + half, middle + half);
    return rc;
}

static Button HitTest(POINT pt)
{
    if (!IsRectEmpty(&s_Action) && PtInRect(&s_Action, pt))
        return B_ACTION;
    RECT bar = BarRect();
    if (s_BarHidden || !PtInRect(&bar, pt))
        return B_NONE;
    pt.y -= bar.top;
    for (INT i = 0; i < B_ACTION; i++)
    {
        RECT rc = ButtonRect((Button)i);
        if (i == B_SEEK)
            InflateRect(&rc, s_Bar.S(8), 0);
        if (i != B_COUNT && PtInRect(&rc, pt) && !(i == B_VOLUME && s_Bar.cx < s_Bar.S(500)))
            return (Button)i;
    }
    return B_NONE;
}

/***** drawing *****/

static void TimeText(double seconds, LPWSTR text, INT length)
{
    INT s = (INT)max(0.0, seconds);
    if (s >= 3600)
        StringCchPrintfW(text, length, L"%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else
        StringCchPrintfW(text, length, L"%d:%02d", s / 60, s % 60);
}

static void DrawBar()
{
    CCanvas &c = s_Bar;
    if (!c.hdc)
        return;
    c.Clear();
    COLORREF soft = Mix(c.Face, c.Words, 60);
    BOOL playing = s_Media && !s_Media->IsPaused() && !s_Ended;
    double at = s_Down == B_SEEK ? s_SeekAt : s_Media ? s_Media->Position() : 0, length = s_Media ? s_Media->Duration : 0;

    RECT seek = ButtonRect(B_SEEK);
    INT y = (seek.top + seek.bottom) / 2, w = max((LONG)1, seek.right - seek.left);
    WCHAR text[32];
    RECT rc = { 0, seek.top, seek.left - c.S(10), seek.bottom };
    TimeText(at, text, _countof(text));
    c.Text(c.Small, c.Words, s_Media ? text : L"0:00", rc, DT_RIGHT);
    SetRect(&rc, seek.right + c.S(10), seek.top, c.cx, seek.bottom);
    TimeText(length, text, _countof(text));
    c.Text(c.Small, c.Sub, length > 0 ? text : L"-:--", rc);
    RECT line = { seek.left, y - c.S(3), seek.right, y + c.S(3) };
    c.Plate(line, c.S(3), soft, soft, 256, 0, 0);
    if (length > 0)
    {
        INT x = seek.left + (INT)(w * min(1.0, at / length));
        line.right = max(line.left + c.S(6), (LONG)x);
        c.Plate(line, c.S(3), c.Accent, c.Accent, 256, 0, 0);
        INT r = c.S(s_Hot == B_SEEK || s_Down == B_SEEK ? 8 : 6);
        RECT knob = { x - r, y - r, x + r, y + r };
        c.Plate(knob, r, c.Accent, c.Accent, 256, 0, 0);
    }

    static const Icon icons[] = { ICON_OPEN, ICON_PREVIOUS, ICON_BACK, ICON_PLAY, ICON_FORWARD, ICON_NEXT, ICON_SOUND, ICON_FULL, ICON_MORE };
    for (INT i = 0; i < B_COUNT; i++)
    {
        RECT b = ButtonRect((Button)i);
        if (IsRectEmpty(&b))
            continue;
        BOOL hot = s_Hot == i, down = s_Down == i;
        float x0 = (b.left + b.right) / 2.0f, y0 = (b.top + b.bottom) / 2.0f;
        if (i == B_PLAY)
        {
            COLORREF face = down ? Mix(c.Accent, c.Face, 80) : hot ? Mix(c.Accent, c.Words, 40) : c.Accent;
            c.Plate(b, (b.right - b.left) / 2, face, face, 256, 0, 0);
            DrawIcon(c, playing ? ICON_PAUSE : ICON_PLAY, x0, y0, (float)c.S(11), ReadableOn(c.Accent));
            continue;
        }
        if (hot || down)
            c.Plate(b, c.S(9), c.Words, c.Words, down ? 60 : 30, 0, 0);
        BOOL off = !s_Media && i >= B_PREVIOUS && i <= B_NEXT;
        DrawIcon(c, i == B_SOUND && (s_Muted || !s_Volume) ? ICON_MUTE : icons[i], x0, y0, (float)c.S(9), off ? c.Sub : c.Words);
    }
    if (c.cx >= c.S(500))
    {
        RECT v = ButtonRect(B_VOLUME);
        INT vy = (v.top + v.bottom) / 2, at_ = s_Muted ? 0 : s_Volume;
        RECT track = { v.left, vy - c.S(2), v.right, vy + c.S(2) };
        c.Plate(track, c.S(2), soft, soft, 256, 0, 0);
        INT x = v.left + MulDiv(v.right - v.left, at_, 100), r = c.S(6);
        track.right = max(track.left, (LONG)x);
        if (track.right > track.left)
            c.Plate(track, c.S(2), c.Accent, c.Accent, 256, 0, 0);
        RECT knob = { x - r, vy - r, x + r, vy + r };
        c.Plate(knob, r, c.Words, c.Words, 256, 0, 0);
    }
}

/* What there is to see without a video: the cover, or what is the matter */
static void DrawStage()
{
    CCanvas &c = s_Stage;
    RECT stage = StageRect();
    INT w = stage.right - stage.left, h = stage.bottom - stage.top;
    SetRectEmpty(&s_Action);
    if (w <= 0 || h <= 0 || ((c.cx != w || c.cy != h || !c.hdc) && !c.Plain(w, h, s_Bar.Face)))
        return;
    c.Clear();

    if (s_Notice == NOTICE_NONE && s_Media)
    {
        INT size = max(c.S(60), min(h - c.S(150), min(w - c.S(60), c.S(420))));
        if (s_CoverSize != size)
        {
            if (s_Cover)
                DeleteObject(s_Cover);
            s_Cover = CoverBitmap(s_Media->Cover, size, s_cxCover, s_cyCover);
            s_CoverSize = size;
        }
        INT top = max(c.S(10), (h - size - c.S(100)) / 2);
        if (s_Cover)
        {
            GdiFlush();
            HDC hdc = CreateCompatibleDC(c.hdc);
            HGDIOBJ old = SelectObject(hdc, s_Cover);
            BitBlt(c.hdc, (w - s_cxCover) / 2, top + (size - s_cyCover) / 2, s_cxCover, s_cyCover, hdc, 0, 0, SRCCOPY);
            SelectObject(hdc, old);
            DeleteDC(hdc);
            GdiFlush();
        }
        else
        {
            DrawIcon(c, ICON_NOTE, w / 2.0f, top + size / 2.0f, size * 0.36f, c.Accent);
        }
        RECT rc = { c.S(20), top + size + c.S(16), w - c.S(20), top + size + c.S(46) };
        std::wstring title = s_Media->Title.empty() ? PathFindFileNameW(s_Path) : s_Media->Title, by = s_Media->Artist;
        if (!s_Media->Album.empty())
            by += (by.empty() ? L"" : L", ") + s_Media->Album;
        if (!s_Text.empty())
            by = s_Text;
        c.Text(c.Big, c.Words, title.c_str(), rc, DT_CENTER);
        SetRect(&rc, c.S(20), rc.bottom + c.S(4), w - c.S(20), rc.bottom + c.S(48));
        c.Text(c.Font, c.Sub, by.c_str(), rc, DT_CENTER | DT_WORDBREAK | DT_NOCLIP);
        return;
    }

    std::wstring text = s_Text, action;
    if (s_Notice == NOTICE_EMPTY)
        text = Str(IDS_EMPTY);
    else if (s_Notice == NOTICE_CISCO_BUSY)
        text = Format(IDS_CISCO_BUSY, std::to_wstring(s_Progress).c_str());
    else if (s_Notice == NOTICE_CISCO)
        action = Str(IDS_CISCO_GET);
    else if (s_Notice == NOTICE_CISCO_OFF)
        action = Str(IDS_CISCO_TURNON);
    else if (s_Notice == NOTICE_EXTRAS)
        action = Str(IDS_EXTRAS_GET);
    INT width = min(w - c.S(40), c.S(460));
    HGDIOBJ old = SelectObject(c.hdc, c.Font);
    RECT size = { 0, 0, width, 0 };
    DrawTextW(c.hdc, text.c_str(), -1, &size, DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX);
    SelectObject(c.hdc, old);
    INT high = size.bottom + c.S(70) + (action.empty() ? 0 : c.S(56)), y = max(c.S(8), (h - high) / 2);
    DrawIcon(c, ICON_NOTE, w / 2.0f, y + c.S(22), (float)c.S(20), c.Accent);
    RECT rc = { (w - width) / 2, y + c.S(66), (w + width) / 2, y + c.S(68) + size.bottom };
    c.Text(c.Font, c.Words, text.c_str(), rc, DT_CENTER | DT_WORDBREAK | DT_NOCLIP);
    if (!action.empty())
    {
        INT wide = c.Width(c.Bold, action.c_str()) + c.S(44);
        SetRect(&s_Action, (w - wide) / 2, rc.bottom + c.S(18), (w + wide) / 2, rc.bottom + c.S(50));
        COLORREF face = s_Down == B_ACTION ? Mix(c.Accent, c.Face, 80) : s_Hot == B_ACTION ? Mix(c.Accent, c.Words, 40) : c.Accent;
        c.Plate(s_Action, c.S(9), face, face, 256, 0, 0);
        c.Text(c.Bold, ReadableOn(c.Accent), action.c_str(), s_Action, DT_CENTER);
    }
}

static BOOL ShowsVideo() { return s_Notice == NOTICE_NONE && s_Media && s_Media->HasVideo; }

static void Paint(HDC hdc)
{
    RECT stage = StageRect(), bar = BarRect();
    INT saved = SaveDC(hdc);
    if (s_Full && !s_BarHidden)
        ExcludeClipRect(hdc, bar.left, bar.top, bar.right, bar.bottom);
    if (ShowsVideo())
    {
        RECT rc = PictureRect();
        s_Media->Paint(hdc, rc);
        ExcludeClipRect(hdc, rc.left, rc.top, rc.right, rc.bottom);
        FillRect(hdc, &stage, (HBRUSH)GetStockObject(BLACK_BRUSH));
    }
    else
    {
        if (s_StageDirty)
            DrawStage();
        s_StageDirty = FALSE;
        if (s_Stage.hdc)
            BitBlt(hdc, stage.left, stage.top, s_Stage.cx, s_Stage.cy, s_Stage.hdc, 0, 0, SRCCOPY);
    }
    RestoreDC(hdc, saved);
    if (!s_BarHidden && s_Bar.hdc && RectVisible(hdc, &bar))
    {
        DrawBar();
        GdiFlush();
        BitBlt(hdc, bar.left, bar.top, s_Bar.cx, s_Bar.cy, s_Bar.hdc, 0, 0, SRCCOPY);
    }
}

static void RedrawBar()
{
    RECT rc = BarRect();
    InvalidateRect(s_hwnd, &rc, FALSE);
}

static void RedrawAll()
{
    s_StageDirty = TRUE;
    InvalidateRect(s_hwnd, NULL, FALSE);
}

static void Layout()
{
    RECT rc;
    GetClientRect(s_hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0)
        return;
    if (s_Bar.cx != rc.right || !s_Bar.hdc)
        s_Bar.Plain(rc.right, s_Bar.S(CY_BAR), s_Bar.Face);
    if (s_Media && s_Media->HasVideo)
    {
        RECT pic = PictureRect();
        s_Media->SetSize(pic.right - pic.left, pic.bottom - pic.top);
        if (s_Media->IsPaused() && !s_Ended)
            s_Media->Seek(s_Media->Position());
    }
    for (INT i = 0; i < B_COUNT; i++)
    {
        TOOLINFOW ti = { TTTOOLINFOW_V1_SIZE, 0, s_hwnd, (UINT_PTR)i };
        ti.rect = ButtonRect((Button)i);
        OffsetRect(&ti.rect, 0, BarRect().top);
        SendMessageW(s_hwndTip, TTM_NEWTOOLRECTW, 0, (LPARAM)&ti);
    }
    RedrawAll();
}

/***** playing *****/

static void ApplyVolume()
{
    /* quiet steps matter more than loud ones */
    if (s_Media)
        s_Media->SetVolume(s_Muted ? 0 : (s_Volume * s_Volume * 256 + 5000) / 10000);
}

static void StayAwake()
{
    BOOL playing = s_Media && !s_Media->IsPaused() && !s_Ended;
    SetThreadExecutionState(ES_CONTINUOUS | (playing ? ES_SYSTEM_REQUIRED : 0) |
                            (playing && s_Media->HasVideo ? ES_DISPLAY_REQUIRED : 0));
}

static void CloseFile()
{
    delete s_Media;
    s_Media = NULL;
    if (s_Cover)
        DeleteObject(s_Cover);
    s_Cover = NULL;
    s_CoverSize = 0;
    s_Text.clear();
}

static void ShowBar()
{
    if (s_BarHidden)
    {
        s_BarHidden = FALSE;
        SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_ARROW));
        RedrawAll();
    }
    if (s_Full)
        SetTimer(s_hwnd, TIMER_HIDE, HIDE_MS, NULL);
}

/* The program that adds optional pieces, the same ones as the box in Setup. Not every PawOS has it */
static BOOL ExtrasProgram(LPWSTR path)
{
    UINT length = GetSystemDirectoryW(path, MAX_PATH);
    return length && length < MAX_PATH && PathAppendW(path, L"pawextra.exe") && PathFileExistsW(path);
}

/* The sound plays on under this notice */
static void NoAv1(Notice other)
{
    WCHAR path[MAX_PATH];
    s_Text = Str(IDS_NO_AV1);
    s_Notice = ExtrasProgram(path) ? NOTICE_EXTRAS : other;
}

static BOOL OpenFile(LPCWSTR path)
{
    HCURSOR old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    WCHAR full[_countof(s_Path)];
    if (!GetFullPathNameW(path, _countof(full), full, NULL))
        lstrcpynW(full, path, _countof(full));
    CloseFile();
    lstrcpynW(s_Path, full, _countof(s_Path));
    s_Ended = FALSE;
    s_Notice = NOTICE_NONE;
    s_Media = new CMedia(s_hwnd, ++s_Id);
    MediaResult result = s_Media->Open(s_Path);
    LPCWSTR name = PathFindFileNameW(s_Path);
    switch (result)
    {
        case MEDIA_OK:
            if (s_Media->HasAudio && !s_Media->HasVideo && !s_Media->Missing.empty())
            {
                if (s_Media->NeedsExtras)
                    NoAv1(NOTICE_NONE);
                else
                    s_Text = Format(IDS_NO_PICTURE, s_Media->Missing.c_str());
            }
            else if (s_Media->HasAudio && !waveOutGetNumDevs())
                s_Text = Str(IDS_NO_SOUND);
            break;
        case MEDIA_NEEDS_H264:
            if (Cisco_IsHere() && Cisco_IsOn())
            {
                /* the decoder is fine, but it can't start or make sense of this one */
                s_Notice = NOTICE_TEXT;
                s_Text = Format(IDS_NO_DECODER, L"H.264");
                break;
            }
            s_Notice = Cisco_IsHere() ? NOTICE_CISCO_OFF : NOTICE_CISCO;
            s_Text = Str(s_Notice == NOTICE_CISCO ? IDS_CISCO_ASK : IDS_CISCO_OFF);
            break;
        case MEDIA_NO_DECODER:
            s_Notice = NOTICE_TEXT;
            if (s_Media->NeedsExtras)
                NoAv1(NOTICE_TEXT);
            else
                s_Text = Format(IDS_NO_DECODER, s_Media->Missing.c_str());
            break;
        default:
            s_Notice = NOTICE_TEXT;
            s_Text = Format(result == MEDIA_NOTHING ? IDS_NOTHING : IDS_BROKEN, name);
    }
    if (result != MEDIA_OK)
    {
        delete s_Media;
        s_Media = NULL;
    }
    WCHAR title[MAX_PATH + 64];
    StringCchPrintfW(title, _countof(title), L"%s - %s", name, Str(IDS_PLAYER).c_str());
    SetWindowTextW(s_hwnd, title);
    ApplyVolume();
    Layout();
    if (s_Media)
        s_Media->SetPaused(FALSE);
    StayAwake();
    ShowBar();
    SetCursor(old);
    return result == MEDIA_OK;
}

static void PlayPause()
{
    if (!s_Media)
        return;
    if (s_Ended)
    {
        s_Ended = FALSE;
        s_Media->Seek(0);
        s_Media->SetPaused(FALSE);
    }
    else
    {
        s_Media->SetPaused(!s_Media->IsPaused());
    }
    StayAwake();
    RedrawBar();
}

static void Jump(double seconds)
{
    if (!s_Media)
        return;
    s_Ended = FALSE;
    s_Media->Seek(max(0.0, seconds));
    RedrawBar();
}

static const WCHAR s_Songs[] = L".mp3\0.m4a\0.m4b\0.aac\0.flac\0.ogg\0.oga\0.opus\0.wav\0.wma\0.aif\0.aiff\0.ape\0.wv\0.mp2\0.amr\0.mka\0.ac3\0.au\0.caf\0";
static const WCHAR s_Videos[] = L".mp4\0.m4v\0.mov\0.mkv\0.webm\0.avi\0.mpg\0.mpeg\0.wmv\0.asf\0.flv\0.3gp\0.3g2\0.ogv\0.ts\0.mts\0.m2ts\0.vob\0";

static BOOL IsOneOf(LPCWSTR name, LPCWSTR list)
{
    LPCWSTR ext = PathFindExtensionW(name);
    for (LPCWSTR p = list; *p; p += lstrlenW(p) + 1)
    {
        if (!lstrcmpiW(p, ext))
            return TRUE;
    }
    return FALSE;
}

/* The next (or the one before) of the same kind in the same folder, in the order the folder window shows them */
static BOOL Neighbor(BOOL forward)
{
    BOOL video = IsOneOf(s_Path, s_Videos);
    LPCWSTR name = PathFindFileNameW(s_Path);
    WCHAR path[_countof(s_Path)];
    lstrcpynW(path, s_Path, _countof(path));
    PathRemoveFileSpecW(path);
    PathAppendW(path, L"*");
    WIN32_FIND_DATAW fd;
    std::wstring best;
    HANDLE hFind = FindFirstFileW(path, &fd);
    if (hFind == INVALID_HANDLE_VALUE)
        return FALSE;
    do
    {
        if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN)) || !IsOneOf(fd.cFileName, video ? s_Videos : s_Songs))
            continue;
        INT order = StrCmpLogicalW(fd.cFileName, name);
        if ((forward ? order > 0 : order < 0) &&
            (best.empty() || (forward ? StrCmpLogicalW(fd.cFileName, best.c_str()) < 0 : StrCmpLogicalW(fd.cFileName, best.c_str()) > 0)))
            best = fd.cFileName;
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
    if (best.empty())
        return FALSE;
    PathRemoveFileSpecW(path);
    PathAppendW(path, best.c_str());
    OpenFile(path);
    return TRUE;
}

static void SetVolume(INT volume)
{
    s_Volume = max(0, min(100, volume));
    s_Muted = FALSE;
    ApplyVolume();
    RedrawBar();
}

static void SetFull(BOOL full)
{
    if (full == s_Full)
        return;
    DWORD style = GetWindowLongW(s_hwnd, GWL_STYLE);
    s_Full = full;
    if (full)
    {
        MONITORINFO mi = { sizeof(mi) };
        GetWindowPlacement(s_hwnd, &s_Before);
        GetMonitorInfoW(MonitorFromWindow(s_hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLongW(s_hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
        SetWindowPos(s_hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
        SetTimer(s_hwnd, TIMER_HIDE, HIDE_MS, NULL);
    }
    else
    {
        KillTimer(s_hwnd, TIMER_HIDE);
        s_BarHidden = FALSE;
        SetWindowLongW(s_hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(s_hwnd, &s_Before);
        SetWindowPos(s_hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    }
    Layout();
}

static void AskForFile()
{
    WCHAR path[_countof(s_Path)] = L"", filter[512];
    lstrcpynW(filter, Str(IDS_FILTER).c_str(), _countof(filter) - 1);
    filter[lstrlenW(filter) + 1] = 0;
    for (LPWSTR p = filter; *p; p++)
    {
        if (*p == L'|')
            *p = 0;
    }
    OPENFILENAMEW ofn = { sizeof(ofn) };
    ofn.hwndOwner = s_hwnd;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = path;
    ofn.nMaxFile = _countof(path);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER;
    if (GetOpenFileNameW(&ofn))
        OpenFile(path);
}

/***** Cisco's decoder *****/

static LRESULT CALLBACK LicenceProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_SIZE)
        MoveWindow(GetWindow(hwnd, GW_CHILD), 0, 0, LOWORD(lParam), HIWORD(lParam), TRUE);
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static void ShowLicence()
{
    HRSRC found = FindResourceW(g_hInstance, MAKEINTRESOURCEW(IDR_CISCO_LICENCE), (LPCWSTR)RT_RCDATA);
    HGLOBAL loaded = found ? LoadResource(g_hInstance, found) : NULL;
    if (!loaded)
        return;
    INT size = SizeofResource(g_hInstance, found);
    std::wstring raw(size + 1, 0), text;
    raw.resize(MultiByteToWideChar(CP_UTF8, 0, (LPCSTR)LockResource(loaded), size, &raw[0], size));
    for (size_t i = 0; i < raw.size(); i++)
    {
        if (raw[i] == L'\n' && (!i || raw[i - 1] != L'\r'))
            text += L'\r';
        text += raw[i];
    }
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = LicenceProc;
    wc.hInstance = g_hInstance;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"PawOS Player Licence";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, Str(IDS_LICENCE).c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                s_Bar.S(640), s_Bar.S(480), s_hwnd, NULL, g_hInstance, NULL);
    HWND edit = CreateWindowExW(0, L"EDIT", text.c_str(), WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY,
                                0, 0, 0, 0, hwnd, NULL, g_hInstance, NULL);
    SendMessageW(edit, WM_SETFONT, (WPARAM)s_Bar.Font, 0);
    ShowWindow(hwnd, SW_SHOW);
}

static void GetCisco()
{
    s_Progress = 0;
    s_Notice = NOTICE_CISCO_BUSY;
    if (!Cisco_Fetch(s_hwnd))
        s_Notice = NOTICE_CISCO;
    RedrawAll();
}

static void Menu(POINT pt)
{
    HMENU menu = CreatePopupMenu(), cisco = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, CMD_OPEN, Str(IDS_MENU_OPEN).c_str());
    AppendMenuW(menu, MF_STRING | (s_Repeat ? MF_CHECKED : 0), CMD_REPEAT, Str(IDS_MENU_REPEAT).c_str());
    AppendMenuW(menu, MF_STRING | (s_Full ? MF_CHECKED : 0), CMD_FULL, Str(IDS_MENU_FULL).c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    /* Cisco's conditions: the switch and the words beside it */
    AppendMenuW(cisco, MF_STRING | (Cisco_IsOn() && Cisco_IsHere() ? MF_CHECKED : 0), CMD_CISCO, Str(IDS_MENU_CISCO).c_str());
    AppendMenuW(cisco, MF_STRING, CMD_LICENCE, Str(IDS_MENU_LICENCE).c_str());
    AppendMenuW(cisco, MF_SEPARATOR, 0, NULL);
    AppendMenuW(cisco, MF_STRING | MF_GRAYED, 0, L"OpenH264 Video Codec provided by Cisco Systems, Inc.");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)cisco, Str(IDS_MENU_CREDIT).c_str());
    INT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, s_hwnd, NULL);
    DestroyMenu(menu);
    if (cmd)
        SendMessageW(s_hwnd, WM_COMMAND, cmd, 0);
}

/***** the window *****/

static void MoveTo(POINT pt)
{
    if (s_Down == B_SEEK && s_Media && s_Media->Duration > 0)
    {
        RECT rc = ButtonRect(B_SEEK);
        double at = (pt.x - rc.left) / (double)max((LONG)1, rc.right - rc.left);
        s_SeekAt = max(0.0, min(1.0, at)) * s_Media->Duration;
        RedrawBar();
    }
    else if (s_Down == B_VOLUME)
    {
        RECT rc = ButtonRect(B_VOLUME);
        SetVolume(MulDiv(pt.x - rc.left, 100, max((LONG)1, rc.right - rc.left)));
    }
}

static void Press(Button button)
{
    switch (button)
    {
        case B_OPEN:     AskForFile(); break;
        case B_PREVIOUS:
            if (s_Media && s_Media->Position() > 4)
                Jump(0);
            else
                Neighbor(FALSE);
            break;
        case B_NEXT:     Neighbor(TRUE); break;
        case B_BACK:     Jump((s_Media ? s_Media->Position() : 0) - 10); break;
        case B_FORWARD:  Jump((s_Media ? s_Media->Position() : 0) + 10); break;
        case B_PLAY:     PlayPause(); break;
        case B_SOUND:
            s_Muted = !s_Muted;
            ApplyVolume();
            break;
        case B_FULL:     SetFull(!s_Full); break;
        case B_MORE:
        {
            RECT rc = ButtonRect(B_MORE), bar = BarRect();
            POINT pt = { rc.left, bar.top + rc.top };
            ClientToScreen(s_hwnd, &pt);
            Menu(pt);
            break;
        }
        case B_ACTION:
            if (s_Notice == NOTICE_CISCO)
            {
                GetCisco();
            }
            else if (s_Notice == NOTICE_CISCO_OFF)
            {
                Cisco_SetOn(TRUE);
                OpenFile(std::wstring(s_Path).c_str());
            }
            else if (s_Notice == NOTICE_EXTRAS)
            {
                WCHAR program[MAX_PATH];
                if (ExtrasProgram(program))
                    ShellExecuteW(s_hwnd, NULL, program, L"/add video", NULL, SW_SHOWNORMAL);
            }
            break;
        default: break;
    }
    RedrawBar();
}

static BOOL Key(WPARAM key)
{
    switch (key)
    {
        case VK_SPACE:
        case VK_MEDIA_PLAY_PAUSE: PlayPause(); return TRUE;
        case VK_LEFT:       Press(B_BACK); return TRUE;
        case VK_RIGHT:      Press(B_FORWARD); return TRUE;
        case VK_UP:         SetVolume(s_Volume + 5); return TRUE;
        case VK_DOWN:       SetVolume(s_Volume - 5); return TRUE;
        case VK_HOME:       Jump(0); return TRUE;
        case VK_PRIOR:      Neighbor(FALSE); return TRUE;
        case VK_NEXT:       Neighbor(TRUE); return TRUE;
        case 'M':           Press(B_SOUND); return TRUE;
        case 'F':
        case VK_F11:        SetFull(!s_Full); return TRUE;
        case VK_ESCAPE:     SetFull(FALSE); return TRUE;
        case 'O':
            if (GetKeyState(VK_CONTROL) < 0)
                AskForFile();
            return TRUE;
    }
    return FALSE;
}

static LRESULT CALLBACK PlayerProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
        case WM_ERASEBKGND:
            return 1;

        case WM_SIZE:
            if (s_hwnd && wParam != SIZE_MINIMIZED)
                Layout();
            return 0;

        case WM_GETMINMAXINFO:
            ((MINMAXINFO *)lParam)->ptMinTrackSize.x = s_Bar.S(360);
            ((MINMAXINFO *)lParam)->ptMinTrackSize.y = s_Bar.S(240);
            return 0;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (s_hwnd)
                Paint(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_SYSCOLORCHANGE:
        case WM_THEMECHANGED:
        case WM_SETTINGCHANGE:
            s_Bar.ReadColors();
            s_Stage.ReadColors();
            s_Bar.Free();
            s_Stage.Free();
            Layout();
            return 0;

        case WM_MEDIA_FRAME:
            if (s_Media && (INT)wParam == s_Media->Id && ShowsVideo())
            {
                RECT rc = PictureRect();
                InvalidateRect(hwnd, &rc, FALSE);
            }
            return 0;

        case WM_MEDIA_END:
            if (!s_Media || (INT)wParam != s_Media->Id)
                return 0;
            if (s_Repeat)
            {
                s_Media->Seek(0);
                return 0;
            }
            /* an album plays on, a film doesn't */
            if (!s_Media->HasVideo && Neighbor(TRUE))
                return 0;
            s_Ended = TRUE;
            StayAwake();
            ShowBar();
            RedrawBar();
            return 0;

        case WM_ACTIVATE:
            /* back from adding the extras: now with the picture */
            if (LOWORD(wParam) != WA_INACTIVE && s_Notice == NOTICE_EXTRAS && Av1_Load())
                OpenFile(std::wstring(s_Path).c_str());
            break;

        case WM_CISCO_PROGRESS:
            s_Progress = (INT)wParam;
            RedrawAll();
            return 0;

        case WM_CISCO_DONE:
            if (s_Notice != NOTICE_CISCO_BUSY)
                return 0;
            if (wParam == CISCO_OK)
            {
                Cisco_SetOn(TRUE);
                OpenFile(std::wstring(s_Path).c_str());
                return 0;
            }
            s_Notice = NOTICE_CISCO;
            s_Text = Str(IDS_CISCO_ERROR + (UINT)wParam);
            RedrawAll();
            return 0;

        case WM_TIMER:
            if (wParam == TIMER_TICK)
            {
                if (s_Media && !s_BarHidden && !s_Media->IsPaused() && !s_Ended)
                    RedrawBar();
            }
            else if (wParam == TIMER_HIDE)
            {
                if (s_Full && ShowsVideo() && !s_Media->IsPaused() && !s_Ended && s_Down == B_NONE && s_Hot == B_NONE)
                {
                    KillTimer(hwnd, TIMER_HIDE);
                    s_BarHidden = TRUE;
                    SetCursor(NULL);
                    RedrawAll();
                }
            }
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && s_BarHidden)
            {
                SetCursor(NULL);
                return TRUE;
            }
            break;

        case WM_MOUSEMOVE:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            if (pt.x != s_LastMouse.x || pt.y != s_LastMouse.y)
                ShowBar();
            s_LastMouse = pt;
            if (s_Down == B_SEEK || s_Down == B_VOLUME)
            {
                MoveTo(pt);
                return 0;
            }
            Button hot = HitTest(pt);
            if (hot != s_Hot)
            {
                BOOL action = hot == B_ACTION || s_Hot == B_ACTION;
                s_Hot = hot;
                if (action)
                    RedrawAll();
                else
                    RedrawBar();
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            s_Hot = B_NONE;
            RedrawAll();
            return 0;

        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            s_Down = HitTest(pt);
            if (s_Down == B_NONE)
            {
                if (ShowsVideo())
                {
                    if (message == WM_LBUTTONDBLCLK)
                        SetFull(!s_Full);
                    /* the second click of a double click undoes the pause of the first */
                    PlayPause();
                }
                return 0;
            }
            SetCapture(hwnd);
            MoveTo(pt);
            RedrawAll();
            return 0;
        }

        case WM_LBUTTONUP:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            Button down = s_Down;
            if (down == B_NONE)
                return 0;
            if (down == B_SEEK)
                MoveTo(pt);
            s_Down = B_NONE;
            ReleaseCapture();
            if (down == B_SEEK)
                Jump(s_SeekAt);
            else if (down != B_VOLUME && HitTest(pt) == down)
                Press(down);
            RedrawAll();
            return 0;
        }

        case WM_CAPTURECHANGED:
            s_Down = B_NONE;
            return 0;

        case WM_CONTEXTMENU:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            if (lParam == -1)
            {
                pt.x = pt.y = 0;
                ClientToScreen(hwnd, &pt);
            }
            Menu(pt);
            return 0;
        }

        case WM_MOUSEWHEEL:
            SetVolume(s_Volume + GET_WHEEL_DELTA_WPARAM(wParam) / 24);
            ShowBar();
            return 0;

        case WM_KEYDOWN:
            if (Key(wParam))
            {
                ShowBar();
                return 0;
            }
            break;

        case WM_APPCOMMAND:
            switch (GET_APPCOMMAND_LPARAM(lParam))
            {
                case APPCOMMAND_MEDIA_PLAY_PAUSE:    PlayPause(); return TRUE;
                case APPCOMMAND_MEDIA_NEXTTRACK:     Neighbor(TRUE); return TRUE;
                case APPCOMMAND_MEDIA_PREVIOUSTRACK: Neighbor(FALSE); return TRUE;
                case APPCOMMAND_MEDIA_PLAY:
                    if (s_Media && (s_Media->IsPaused() || s_Ended))
                        PlayPause();
                    return TRUE;
                case APPCOMMAND_MEDIA_PAUSE:
                case APPCOMMAND_MEDIA_STOP:
                    if (s_Media && !s_Media->IsPaused())
                        PlayPause();
                    return TRUE;
            }
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case CMD_OPEN:    AskForFile(); return 0;
                case CMD_REPEAT:
                    s_Repeat = !s_Repeat;
                    return 0;
                case CMD_FULL:    SetFull(!s_Full); return 0;
                case CMD_LICENCE: ShowLicence(); return 0;
                case CMD_CISCO:
                    if (!Cisco_IsHere())
                    {
                        CloseFile();
                        s_Notice = NOTICE_CISCO;
                        s_Text = Str(IDS_CISCO_ASK);
                        RedrawAll();
                        return 0;
                    }
                    Cisco_SetOn(!Cisco_IsOn());
                    if (*s_Path)
                        OpenFile(std::wstring(s_Path).c_str());
                    return 0;
            }
            break;

        case WM_DROPFILES:
        {
            WCHAR path[_countof(s_Path)];
            if (DragQueryFileW((HDROP)wParam, 0, path, _countof(path)))
                OpenFile(path);
            DragFinish((HDROP)wParam);
            return 0;
        }

        case WM_COPYDATA:
        {
            const COPYDATASTRUCT *data = (const COPYDATASTRUCT *)lParam;
            if (data->dwData == COPY_OPEN && data->cbData >= sizeof(WCHAR) && data->cbData <= sizeof(s_Path))
            {
                std::wstring path((LPCWSTR)data->lpData, data->cbData / sizeof(WCHAR) - 1);
                ReplyMessage(TRUE);
                if (IsIconic(hwnd))
                    ShowWindow(hwnd, SW_RESTORE);
                SetForegroundWindow(hwnd);
                OpenFile(path.c_str());
                return TRUE;
            }
            return FALSE;
        }

        case WM_DESTROY:
            CloseFile();
            WriteSetting(L"Volume", s_Volume);
            WriteSetting(L"Repeat", s_Repeat);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static void MakeTips()
{
    s_hwndTip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                0, 0, 0, 0, s_hwnd, NULL, g_hInstance, NULL);
    for (INT i = 0; i < B_COUNT; i++)
    {
        std::wstring text = Str(IDS_TIP + i);
        TOOLINFOW ti = { TTTOOLINFOW_V1_SIZE, TTF_SUBCLASS, s_hwnd, (UINT_PTR)i };
        ti.lpszText = &text[0];
        SendMessageW(s_hwndTip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int show)
{
    g_hInstance = hInstance;
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    LPCWSTR path = argv && argc > 1 ? argv[1] : NULL;

    /* one player: a second song plays instead of the first, not on top of it */
    HWND other = FindWindowW(PLAYER_CLASS, NULL);
    if (other)
    {
        if (path)
        {
            WCHAR full[MAX_PATH * 4];
            if (!GetFullPathNameW(path, _countof(full), full, NULL))
                lstrcpynW(full, path, _countof(full));
            COPYDATASTRUCT data = { COPY_OPEN, (DWORD)((lstrlenW(full) + 1) * sizeof(WCHAR)), full };
            DWORD pid;
            DWORD_PTR result;
            GetWindowThreadProcessId(other, &pid);
            AllowSetForegroundWindow(pid);
            if (SendMessageTimeoutW(other, WM_COPYDATA, 0, (LPARAM)&data, SMTO_NORMAL, 5000, &result) && result)
                return 0;
        }
        else
        {
            if (IsIconic(other))
                ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
            return 0;
        }
    }

    av_log_set_level(AV_LOG_QUIET);
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);
    s_Bar.ReadColors();
    s_Stage.ReadColors();
    s_Volume = min((DWORD)100, ReadSetting(L"Volume", 80));
    s_Repeat = ReadSetting(L"Repeat", 0) != 0;

    WNDCLASSEXW wc = { sizeof(wc), CS_DBLCLKS };
    wc.lpfnWndProc = PlayerProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_PLAYER));
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = PLAYER_CLASS;
    RegisterClassExW(&wc);
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    INT cx = min((INT)(work.right - work.left), s_Bar.S(860)), cy = min((INT)(work.bottom - work.top), s_Bar.S(600));
    HWND hwnd = CreateWindowExW(WS_EX_ACCEPTFILES, PLAYER_CLASS, Str(IDS_PLAYER).c_str(), WS_OVERLAPPEDWINDOW,
                                work.left + (work.right - work.left - cx) / 2, work.top + (work.bottom - work.top - cy) / 2,
                                cx, cy, NULL, NULL, hInstance, NULL);
    if (!hwnd)
        return 1;
    s_hwnd = hwnd;
    MakeTips();
    Layout();
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);
    SetTimer(hwnd, TIMER_TICK, 250, NULL);
    if (path)
        OpenFile(path);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
