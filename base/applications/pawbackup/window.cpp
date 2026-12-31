/*
 * PROJECT:     PawOS Backup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window: a trail of paw prints, one for each day you can go back to
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Anything that takes time happens in one worker thread, the window only looks at its JOB.
 */

#include "win.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <math.h>
#include <stdlib.h>
#include <reactos/pawui.h>
#include "canvas.h"
#include "resource.h"

HINSTANCE g_hInstance;

#define CX_MOST     960             /* the window is smaller than this on a small screen */
#define CX_LEAST    760
#define CY_MOST     570
#define CY_LEAST    500
#define SHOWN       8               /* paws at a time at most, the last one is today */
#define TIMER_BUSY  1
#define WM_FINISHED (WM_APP + 1)

enum { HIT_NONE = -1, HIT_PAW = 0, HIT_NOW = 100, HIT_GOBACK, HIT_ONEFILE, HIT_CHOOSE, HIT_DAILY, HIT_BEFORE, HIT_OLDER, HIT_NEWER, HIT_STOP };
enum { DO_NOTHING, DO_LIST, DO_SAVE, DO_GOBACK };

static HWND s_hwnd;
static CCanvas s_Canvas;
static CPic s_Box;
static CPic s_Drive;                /* the backup disk */
static PAWUI s_Ui;                  /* colors, letters and sizes of the chosen look */
static INT s_CX, s_CY, s_Gap;       /* the window at 96 dpi, and the air between its parts */
static UINT s_Shown = SHOWN;

static TRACK *s_Tracks;
static UINT s_cTracks, s_Top;       /* s_Top: the first paw that is shown */
static UINT s_Selected;             /* s_cTracks is today */
static PLAN s_Plan;
static BOOL s_Good, s_DiskThere, s_Waiting;
static ULARGE_INTEGER s_DiskSize, s_DiskFree;
static WCHAR s_News[500];           /* what the last job had to say */

static struct { INT Id; RECT Rc; } s_Hits[24];
static INT s_cHits, s_Hot = HIT_NONE, s_Focus = HIT_NONE, s_Down = HIT_NONE;

static JOB s_Job;
static INT s_Doing;
static PB_STATUS s_Result;
static BOOL s_OnDisk, s_NewKeys;
static char s_Code[PB_CODE_TEXT], s_GoId[40];

/***** words *****/

struct CStr
{
    WCHAR Text[500];
    CStr(UINT id, ...)
    {
        WCHAR format[500];
        va_list args;
        if (!LoadStringW(g_hInstance, id, format, _countof(format)))
            format[0] = 0;
        va_start(args, id);
        StringCchVPrintfW(Text, _countof(Text), format, args);
        va_end(args);
    }
    operator LPCWSTR() const { return Text; }
};

struct CNumber
{
    WCHAR Text[40];
    CNumber(uint64_t value)
    {
        WCHAR plain[32], point[8] = L"";
        NUMBERFMTW format = { 0, 0, 3, point, point, 0 };
        WCHAR comma[8] = L",";
        format.lpThousandSep = comma;
        GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_STHOUSAND, comma, _countof(comma));
        StringCchPrintfW(plain, _countof(plain), L"%I64u", value);
        if (!GetNumberFormatW(LOCALE_USER_DEFAULT, 0, plain, &format, Text, _countof(Text)))
            StringCchCopyW(Text, _countof(Text), plain);
    }
    operator LPCWSTR() const { return Text; }
};

struct CSize
{
    WCHAR Text[40];
    CSize(uint64_t bytes) { StrFormatByteSizeW(bytes, Text, _countof(Text)); }
    operator LPCWSTR() const { return Text; }
};

static void LocalTime(uint64_t time, SYSTEMTIME *local)
{
    FILETIME utc = { (DWORD)time, (DWORD)(time >> 32) }, file;
    FileTimeToLocalFileTime(&utc, &file);
    FileTimeToSystemTime(&file, local);
}

static void DateText(uint64_t time, LPCWSTR format, LPWSTR text, INT size)
{
    SYSTEMTIME local;
    LocalTime(time, &local);
    if (!GetDateFormatW(LOCALE_USER_DEFAULT, 0, &local, format, text, size))
        text[0] = 0;
}

static BOOL SameDay(const TRACK &a, const TRACK &b)
{
    SYSTEMTIME x, y;
    LocalTime(a.Time, &x);
    LocalTime(b.Time, &y);
    return x.wDay == y.wDay && x.wMonth == y.wMonth && x.wYear == y.wYear;
}

/* "December 29", with the time if there is more than one that day */
static void NameOf(UINT index, BOOL longname, LPWSTR text, INT size)
{
    const TRACK &track = s_Tracks[index];
    SYSTEMTIME local;
    WCHAR time[40];
    DateText(track.Time, longname ? L"dddd, MMMM d" : L"MMM d", text, size);
    if ((index && SameDay(track, s_Tracks[index - 1])) || (index + 1 < s_cTracks && SameDay(track, s_Tracks[index + 1])))
    {
        LocalTime(track.Time, &local);
        if (GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &local, NULL, time, _countof(time)))
        {
            StringCchCatW(text, size, L", ");
            StringCchCatW(text, size, time);
        }
    }
}

/***** the worker *****/

static void DrivePicture();

static void ReadDisk()
{
    WCHAR root[8];
    Plan_Read(&s_Plan);
    s_DiskThere = Plan_FindDisk(&s_Plan);
    StringCchPrintfW(root, _countof(root), L"%c:\\", s_Plan.Folder[0]);
    if (!s_DiskThere || !GetDiskFreeSpaceExW(root, NULL, &s_DiskSize, &s_DiskFree))
        s_DiskSize.QuadPart = s_DiskFree.QuadPart = 0;
}

static TRACK *s_NewTracks;
static UINT s_cNewTracks;

static DWORD WINAPI Worker(LPVOID)
{
    HANDLE lock = Plan_Lock(s_Doing == DO_LIST ? 2000 : 5000);
    PB_STATUS status = PB_OK;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (s_Doing != DO_LIST)
    {
        if (!lock)
            status = PB_BUSY;
        else if (s_Doing == DO_SAVE)
            status = Plan_BackUp(s_News, FALSE, &s_Job, &s_OnDisk);
        else
            status = Plan_GoBack(s_GoId, s_NewKeys ? s_Code : NULL, &s_Job);
    }
    /* while the daily copy is made the disk can't be asked, the drive can */
    if (lock)
        Plan_List(&s_NewTracks, &s_cNewTracks);
    else
        Tracks_List(&s_NewTracks, &s_cNewTracks);
    Plan_Unlock(lock);
    s_Result = status;
    pb_wipe(s_Code, sizeof(s_Code));
    CoUninitialize();
    PostMessageW(s_hwnd, WM_FINISHED, 0, 0);
    return 0;
}

static void Start(INT what)
{
    DWORD id;
    if (s_Doing != DO_NOTHING)
        return;
    memset(&s_Job, 0, sizeof(s_Job));
    s_Doing = what;
    s_NewTracks = NULL;
    s_cNewTracks = 0;
    HANDLE hThread = CreateThread(NULL, 0, Worker, NULL, 0, &id);
    if (!hThread)
    {
        s_Doing = DO_NOTHING;
        return;
    }
    CloseHandle(hThread);
    SetTimer(s_hwnd, TIMER_BUSY, 250, NULL);
    InvalidateRect(s_hwnd, NULL, FALSE);
}

static void Finished()
{
    INT did = s_Doing;
    BOOL today = s_Selected >= s_cTracks;
    char selected[40] = "";

    if (!today)
        StringCchCopyA(selected, sizeof(selected), s_Tracks[s_Selected].Id);
    KillTimer(s_hwnd, TIMER_BUSY);
    s_Doing = DO_NOTHING;
    free(s_Tracks);
    s_Tracks = s_NewTracks;
    s_cTracks = s_cNewTracks;
    s_Selected = s_cTracks;
    for (UINT i = 0; i < s_cTracks && !today; i++)
        if (!strcmp(s_Tracks[i].Id, selected))
            s_Selected = i;
    s_Top = s_cTracks + 1 > s_Shown ? s_cTracks + 1 - s_Shown : 0;
    if (s_Selected < s_Top)
        s_Top = s_Selected;
    ReadDisk();
    DrivePicture();
    s_Waiting = Tracks_SwitchPending();

    if (did == DO_SAVE || did == DO_GOBACK)
    {
        s_News[0] = 0;
        if (s_Result)
            StringCchCopyW(s_News, _countof(s_News), CStr(IDS_ERROR + s_Result));
        else if (did == DO_SAVE && s_Job.Skipped)
            StringCchCopyW(s_News, _countof(s_News), CStr(IDS_SOME_SKIPPED, s_Job.Skipped, s_Job.FirstSkipped));
        else if (did == DO_SAVE)
            StringCchCopyW(s_News, _countof(s_News), CStr(s_OnDisk ? IDS_SAVED_DISK : IDS_SAVED));
        else
        {
            StringCchCopyW(s_News, _countof(s_News), CStr(IDS_WAITING));
            Plan_Restart();
        }
    }
    InvalidateRect(s_hwnd, NULL, FALSE);
}

/***** drawing *****/

static void Hit(INT id, const RECT &rc)
{
    if (s_cHits < (INT)_countof(s_Hits))
    {
        s_Hits[s_cHits].Id = id;
        s_Hits[s_cHits++].Rc = rc;
    }
}

static RECT Box(INT x, INT y, INT width, INT height)
{
    RECT rc = { s_Canvas.S(x), s_Canvas.S(y), s_Canvas.S(x + width), s_Canvas.S(y + height) };
    return rc;
}

static UINT State(INT id, BOOL on)
{
    if (!on)
        return PAWUI_DISABLED;
    return (s_Hot == id ? PAWUI_HOT : 0) | (s_Hot == id && s_Down == id ? PAWUI_PRESSED : 0) | (s_Focus == id ? PAWUI_FOCUS : 0);
}

static void Button(INT id, INT x, INT y, INT width, LPCWSTR text, UINT kind, BOOL on = TRUE)
{
    RECT rc = Box(x, y, width, 32);
    PawUi_Button(&s_Ui, s_Canvas.hdc, &rc, text, kind, State(id, on));
    if (on)
        Hit(id, rc);
}

static void Switch(INT id, INT x, INT y, INT width, LPCWSTR text, BOOL on)
{
    RECT rc = Box(x, y, width - 46, 20), sw = Box(x + width - 36, y, 36, 20);
    s_Canvas.Text(s_Ui.Font, s_Ui.Text, text, rc);
    PawUi_Switch(&s_Ui, s_Canvas.hdc, &sw, State(id, TRUE) | (on ? PAWUI_CHOSEN : 0));
    rc.right = sw.right;
    Hit(id, rc);
}

/* One toe */
static void Oval(float x0, float y0, float rx, float ry, float angle, COLORREF cr, INT alpha)
{
    float s = sinf(angle), co = cosf(angle), r = max(rx, ry);
    for (INT y = (INT)(y0 - r - 1); y <= (INT)(y0 + r + 1); y++)
    {
        for (INT x = (INT)(x0 - r - 1); x <= (INT)(x0 + r + 1); x++)
        {
            float px = x + 0.5f - x0, py = y + 0.5f - y0;
            float u = (px * co + py * s) / rx, v = (py * co - px * s) / ry;
            float k = sqrtf(u * u + v * v);
            float d = (k - 1) * min(rx, ry);            /* close enough to the distance, near the edge */
            s_Canvas.Blend(x, y, cr, d <= -0.5f ? alpha : d >= 0.5f ? 0 : (INT)((0.5f - d) * alpha));
        }
    }
}

/* Walks to the right. size: from the middle to the toes */
static void Paw(float x, float y, float size, COLORREF cr, INT alpha)
{
    static const struct { float X, Y, Rx, Ry, Angle; } Toes[] =
    {
        { -0.08f, -0.80f, 0.23f, 0.33f, -1.30f }, { 0.60f, -0.56f, 0.24f, 0.36f, -1.75f },
        {  0.70f,  0.14f, 0.24f, 0.36f, -1.45f }, { 0.16f, 0.70f, 0.23f, 0.33f, -1.15f }
    };
    /* the big pad is three soft balls grown together. Drawn into one shape, so they don't show through each other. */
    static const float Balls[][3] = { { -0.12f, -0.12f, 0.36f }, { -0.50f, -0.30f, 0.27f }, { -0.42f, 0.28f, 0.29f } };
    const float turn = -0.21f, s = sinf(turn), c = cosf(turn);

    for (INT j = (INT)(y - size); j <= (INT)(y + size); j++)
    {
        for (INT i = (INT)(x - size * 1.2f); i <= (INT)(x + size); i++)
        {
            float px = (i + 0.5f - x) / size, py = (j + 0.5f - y) / size, sum = 0;
            float u = px * c + py * s, v = py * c - px * s;
            for (INT k = 0; k < 3; k++)
            {
                float dx = u - Balls[k][0], dy = v - Balls[k][1];
                float d = sqrtf(dx * dx + dy * dy) - Balls[k][2];
                sum += expf(-d * 9);
            }
            float d = -logf(sum + 1e-9f) / 9 * size;
            s_Canvas.Blend(i, j, cr, d <= -0.5f ? alpha : d >= 0.5f ? 0 : (INT)((0.5f - d) * alpha));
        }
    }
    for (UINT k = 0; k < _countof(Toes); k++)
    {
        float u = Toes[k].X * size, v = Toes[k].Y * size;
        Oval(x + u * c - v * s, y + u * s + v * c, Toes[k].Rx * size, Toes[k].Ry * size, Toes[k].Angle + turn + 0.2f, cr, alpha);
    }
}

static void DrawTrail()
{
    static const INT Rise[SHOWN] = { 0, -44, -4, -50, -12, -58, -24, -70 };
    CCanvas &c = s_Canvas;
    UINT count = min(s_cTracks + 1 - s_Top, s_Shown), i;
    const INT step = (s_CX - 200) / (s_Shown - 1);
    float x[SHOWN], y[SHOWN];

    if (!s_cTracks)
    {
        RECT rc = Box(40, 170 + s_Gap, s_CX - 80, 60);
        c.Text(s_Ui.Font, s_Ui.Dim, s_Good ? CStr(s_Doing == DO_LIST ? IDS_READING : IDS_EMPTY) : CStr(IDS_NOTBTRFS), rc, DT_CENTER | DT_WORDBREAK);
        return;
    }
    for (i = 0; i < count; i++)
    {
        /* fewer than eight start at the right, where today is */
        INT place = i + s_Shown - count;
        x[i] = (float)c.S(100 + place * step);
        y[i] = (float)c.S(216 + s_Gap + Rise[place + SHOWN - s_Shown]);
    }
    for (i = 0; i + 1 < count; i++)
    {
        float dx = x[i + 1] - x[i], dy = y[i + 1] - y[i], length = sqrtf(dx * dx + dy * dy);
        for (float t = (float)c.S(34); t < length - c.S(30); t += c.S(9))
            c.Line(x[i] + dx * t / length, y[i] + dy * t / length, x[i] + dx * (t + c.S(3)) / length, y[i] + dy * (t + c.S(3)) / length,
                   (float)c.S(2), s_Ui.Accent, 120);
    }
    for (i = 0; i < count; i++)
    {
        UINT index = s_Top + i;
        BOOL picked = index == s_Selected, hot = s_Hot == (INT)(HIT_PAW + i) && s_Doing != DO_GOBACK;
        WCHAR name[100];
        if (index < s_cTracks)
            NameOf(index, FALSE, name, _countof(name));
        else
            StringCchCopyW(name, _countof(name), CStr(IDS_TODAY));
        if (picked)
        {
            RECT ring = { (INT)x[i] - c.S(46), (INT)y[i] - c.S(46), (INT)x[i] + c.S(46), (INT)y[i] + c.S(46) };
            c.Plate(ring, c.S(46), s_Ui.Heading, s_Ui.Heading, 50, 0, 0);
            c.Ring(x[i], y[i], (float)c.S(46), (float)c.S(2), s_Focus == HIT_PAW ? s_Ui.Text : s_Ui.Heading);
        }
        INT age = count > 1 ? (INT)i * 130 / (INT)(count - 1) : 130;
        Paw(x[i], y[i], (float)c.S(picked ? 34 : hot ? 28 : 25), picked ? s_Ui.Heading : s_Ui.Accent, picked || hot ? 256 : 126 + age);
        RECT rc = { (INT)x[i] - c.S(56), (INT)y[i] + c.S(picked ? 50 : 34), (INT)x[i] + c.S(56), (INT)y[i] + c.S(picked ? 72 : 56) };
        /* a long name with the time in it takes two lines */
        LPWSTR comma = index < s_cTracks ? wcsstr(name, L", ") : NULL;
        if (comma)
        {
            *comma = 0;
            RECT below = { rc.left, rc.bottom - c.S(4), rc.right, rc.bottom + c.S(14) };
            c.Text(s_Ui.Small, s_Ui.Dim, comma + 2, below, DT_CENTER);
        }
        c.Text(s_Ui.Bold, picked ? s_Ui.Heading : s_Ui.Text, name, rc, DT_CENTER);
        RECT hit = { (INT)x[i] - c.S(50), (INT)y[i] - c.S(46), (INT)x[i] + c.S(50), rc.bottom };
        Hit(HIT_PAW + i, hit);
    }
    /* arrows when the trail is longer than the window */
    for (i = 0; i < 2; i++)
    {
        if (i ? s_Top + s_Shown >= s_cTracks + 1 : !s_Top)
            continue;
        INT id = i ? HIT_NEWER : HIT_OLDER;
        float ax = (float)c.S(i ? s_CX - 22 : 22), ay = (float)c.S(186 + s_Gap), u = (float)c.S(i ? 5 : -5);
        RECT rc = { (INT)ax - c.S(16), (INT)ay - c.S(24), (INT)ax + c.S(16), (INT)ay + c.S(24) };
        PawUi_Row(&s_Ui, c.hdc, &rc, State(id, TRUE));
        c.Line(ax - u, ay - c.S(9), ax + u, ay, (float)c.S(2), s_Ui.Text);
        c.Line(ax + u, ay, ax - u, ay + c.S(9), (float)c.S(2), s_Ui.Text);
        Hit(id, rc);
    }
}

static void DrawBar(INT x, INT y, INT width, INT part, INT whole)
{
    RECT rc = Box(x, y, width, 6);
    PawUi_Bar(&s_Ui, s_Canvas.hdc, &rc, whole > 0 ? MulDiv(min(part, whole), 1000, whole) : 0, s_Ui.Accent);
}

static void DrawDay()
{
    CCanvas &c = s_Canvas;
    BOOL today = s_Selected >= s_cTracks, idle = s_Doing == DO_NOTHING;
    const INT y = 292 + s_Gap * 2, width = s_CX / 2 - 60;
    WCHAR text[300];

    if (s_cTracks)
    {
        if (today)
            StringCchCopyW(text, _countof(text), CStr(IDS_TODAY));
        else
            NameOf(s_Selected, TRUE, text, _countof(text));
        c.Text(s_Ui.Title, s_Ui.Heading, text, Box(34, y, width, 28));
        if (today)
            c.Text(s_Ui.Font, s_Ui.Text, CStr(IDS_TODAY_TEXT), Box(34, y + 32, width, 20));
        else
        {
            const TRACK &track = s_Tracks[s_Selected];
            c.Text(s_Ui.Font, s_Ui.Text, track.Title, Box(34, y + 32, width, 20));
            if (track.Files)
                c.Text(s_Ui.Font, s_Ui.Text, CStr(IDS_COUNTS, CNumber(track.Photos).Text, CNumber(track.Documents).Text, CNumber(track.Programs).Text),
                       Box(34, y + 53, width, 20));
            c.Text(s_Ui.Small, s_Ui.Dim, CStr(track.Here ? track.OnDisk ? IDS_WHERE_BOTH : IDS_WHERE_HERE : IDS_WHERE_DISK), Box(34, y + 76, width, 18));
        }
    }

    const INT down = s_CY - 92;
    if (s_Doing > DO_LIST)
    {
        uint64_t done = s_Job.Done, total = s_Job.Total;
        c.Text(s_Ui.Bold, s_Ui.Text, CStr(IDS_STEP + (s_Job.Step ? s_Job.Step : STEP_TRACK)), Box(34, down, width - 160, 20));
        if (total && s_Job.Step != STEP_TRACK && s_Job.Step != STEP_SWITCH)
        {
            INT part = (INT)(min(done, total) * 1000 / total);
            StringCchPrintfW(text, _countof(text), L"%d%%", part / 10);
            c.Text(s_Ui.Bold, s_Ui.Accent, text, Box(34 + width - 160, down, 60, 20), DT_RIGHT);
            DrawBar(34, down + 24, width - 100, part, 1000);
        }
        else
            DrawBar(34, down + 24, width - 100, (GetTickCount() / 250) % 40, 40);
        Button(HIT_STOP, 34 + width - 84, down, 84, CStr(IDS_STOP), PAWUI_PLAIN, !s_Job.Stop && s_Job.Step != STEP_SWITCH);
        return;
    }
    if (s_cTracks)
    {
        Button(HIT_GOBACK, 34, down, 160, CStr(IDS_GOBACK), PAWUI_DO, !today && idle && Tracks_CanSwitch() && !s_Waiting);
        Button(HIT_ONEFILE, 202, down, 136, CStr(IDS_ONEFILE), PAWUI_PLAIN, !today && idle);
    }
    RECT news = Box(34, s_CY - 50, s_CX - 68, 40);
    if (s_News[0])
        c.Text(s_Ui.Font, s_Ui.Text, s_News, news, DT_WORDBREAK);
    else if (s_Waiting)
        c.Text(s_Ui.Font, s_Ui.Text, CStr(IDS_WAITING), news, DT_WORDBREAK);
    else if (s_Good && !Tracks_CanSwitch())
        c.Text(s_Ui.Small, s_Ui.Dim, CStr(IDS_NOSWITCH), news, DT_WORDBREAK);
}

static void DrawDisk()
{
    const INT x = s_CX / 2 + 30, width = s_CX - 34 - x, y = 292 + s_Gap * 2;
    CCanvas &c = s_Canvas;

    if (!s_Good)
        return;
    if (!s_Plan.Folder[0])
    {
        c.Text(s_Ui.Font, s_Ui.Text, CStr(IDS_NODISK), Box(x, y, width, 40), DT_WORDBREAK);
        Button(HIT_CHOOSE, x, y + 44, 170, CStr(IDS_CHOOSE), PAWUI_PLAIN, s_Doing == DO_NOTHING);
    }
    else
    {
        c.Picture(s_Drive, c.S(x), c.S(y + 6));
        c.Text(s_Ui.Bold, s_Ui.Text, CStr(IDS_DISK, s_Plan.Folder[0]), Box(x + 44, y, width - 114, 20));
        RECT rc = Box(x + width - 64, y, 64, 20);
        if (s_Doing == DO_NOTHING)
            Hit(HIT_CHOOSE, rc);
        if (s_Focus == HIT_CHOOSE)
            PawUi_Row(&s_Ui, c.hdc, &rc, PAWUI_FOCUS);
        PawUi_Text(&s_Ui, c.hdc, s_Ui.Bold, s_Hot == HIT_CHOOSE || s_Focus == HIT_CHOOSE ? s_Ui.Text : s_Ui.Accent, CStr(IDS_CHANGE), &rc,
                   DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (s_DiskThere)
        {
            uint64_t used = s_DiskSize.QuadPart - s_DiskFree.QuadPart;
            DrawBar(x + 44, y + 25, width - 44, (INT)(s_DiskSize.QuadPart ? used * 1000 / s_DiskSize.QuadPart : 0), 1000);
            c.Text(s_Ui.Small, s_Ui.Dim, CStr(IDS_FREE, CSize(s_DiskFree.QuadPart).Text, CSize(s_DiskSize.QuadPart).Text), Box(x + 44, y + 35, width - 44, 18));
            c.Text(s_Ui.Small, s_Ui.Dim, CStr(s_Plan.Locked ? IDS_ISSAFE : IDS_NOTLOCKED), Box(x + 44, y + 53, width - 44, 18));
        }
        else
            c.Text(s_Ui.Font, s_Ui.Text, CStr(IDS_AWAY), Box(x + 44, y + 24, width - 44, 40), DT_WORDBREAK);
    }
    Switch(HIT_DAILY, x, y + 86, width, CStr(IDS_DAILY), s_Plan.Daily);
    Switch(HIT_BEFORE, x, y + 114, width, CStr(IDS_BEFORE), s_Plan.BeforeInstall);
}

static void Draw()
{
    CCanvas &c = s_Canvas;
    s_cHits = 0;
    c.Clear();
    c.Picture(s_Box, c.S(30), c.S(16));
    c.Text(s_Ui.Title, s_Ui.Text, CStr(IDS_HEAD), Box(100, 20, s_CX - 280, 30));
    c.Text(s_Ui.Font, s_Ui.Dim, CStr(s_Plan.Daily ? IDS_SUB : IDS_SUB_OFF), Box(100, 50, s_CX - 280, 20));
    Button(HIT_NOW, s_CX - 34 - 124, 28, 124, CStr(IDS_NOW), PAWUI_DO, s_Good && s_Doing == DO_NOTHING && !s_Waiting);
    DrawTrail();
    DrawDay();
    DrawDisk();
}

/* The window at its size for this screen and these letters */
static void Fit(HWND hwnd, BOOL middle)
{
    const DWORD style = GetWindowLongW(hwnd, GWL_STYLE);
    RECT work, rc = { 0, 0, 0, 0 }, now;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    AdjustWindowRect(&rc, style, FALSE);
    INT width = work.right - work.left - (rc.right - rc.left), height = work.bottom - work.top - (rc.bottom - rc.top);
    /* Large letters on a small screen: as large as there is room */
    s_Ui.Dpi = max(72, min(s_Ui.Dpi, min(MulDiv(width, 96, CX_LEAST), MulDiv(height, 96, CY_LEAST))));
    s_CX = max(CX_LEAST, min(CX_MOST, MulDiv(width, 96, s_Ui.Dpi)));
    s_CY = max(CY_LEAST, min(CY_MOST, MulDiv(height, 96, s_Ui.Dpi)));
    s_Gap = (s_CY - CY_LEAST) / 3;
    s_Shown = s_CX >= 900 ? SHOWN : SHOWN - 2;
    s_Canvas.Dpi = s_Ui.Dpi;
    rc.right += s_Canvas.S(s_CX);
    rc.bottom += s_Canvas.S(s_CY);
    width = rc.right - rc.left;
    height = rc.bottom - rc.top;
    GetWindowRect(hwnd, &now);
    if (middle)
        SetWindowPos(hwnd, NULL, max((INT)work.left, (INT)(work.left + work.right - width) / 2),
                     max((INT)work.top, (INT)(work.top + work.bottom - height) / 2), width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    else if (now.right - now.left != width || now.bottom - now.top != height)
        SetWindowPos(hwnd, NULL, 0, 0, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE);
}

static void DrivePicture()
{
    SHFILEINFOW info;
    WCHAR root[8];
    if (!s_Plan.Folder[0])
        return;
    StringCchPrintfW(root, _countof(root), L"%c:\\", s_Plan.Folder[0]);
    /* one that isn't plugged in gets the picture of any drive */
    if (!SHGetFileInfoW(s_DiskThere ? root : L"C:\\", 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON) || !info.hIcon)
        return;
    s_Drive.FromIcon(info.hIcon, s_Canvas.S(34));
    DestroyIcon(info.hIcon);
}

static void Look(HWND hwnd, BOOL first)
{
    PawUi_Load(&s_Ui, hwnd);
    Fit(hwnd, first);
    s_Canvas.Plain(s_Canvas.S(s_CX), s_Canvas.S(s_CY), s_Ui.Face);
    HICON hIcon = (HICON)LoadImageW(g_hInstance, MAKEINTRESOURCEW(IDI_BACKUP), IMAGE_ICON, 128, 128, 0);
    s_Box.FromIcon(hIcon, s_Canvas.S(58));
    DestroyIcon(hIcon);
    DrivePicture();
}

/***** the small windows *****/

static void Column(HWND hwndList, INT index, LPCWSTR text, INT width)
{
    LVCOLUMNW column = { LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM };
    column.pszText = (LPWSTR)text;
    column.cx = width;
    column.iSubItem = index;
    SendMessageW(hwndList, LVM_INSERTCOLUMNW, index, (LPARAM)&column);
}

struct CPlace { WCHAR Folder[MAX_PATH]; BOOL Ours, Locked; };
static CPlace s_Places[64];
static INT s_cPlaces;

static void AddPlace(HWND hwndList, WCHAR drive, LPCWSTR folder, LPCWSTR text, BOOL ours, BOOL locked)
{
    WCHAR name[120], label[60] = L"", root[8];
    LVITEMW item = { LVIF_TEXT };
    if (s_cPlaces == _countof(s_Places))
        return;
    StringCchPrintfW(root, _countof(root), L"%c:\\", drive);
    GetVolumeInformationW(root, label, _countof(label), NULL, NULL, NULL, NULL, 0);
    StringCchPrintfW(name, _countof(name), L"%s (%c:)", label, drive);
    StringCchCopyW(s_Places[s_cPlaces].Folder, MAX_PATH, folder);
    s_Places[s_cPlaces].Ours = ours;
    s_Places[s_cPlaces].Locked = locked;
    item.iItem = s_cPlaces++;
    item.pszText = name[0] == L' ' ? name + 1 : name;
    SendMessageW(hwndList, LVM_INSERTITEMW, 0, (LPARAM)&item);
    item.iSubItem = 1;
    item.pszText = (LPWSTR)text;
    SendMessageW(hwndList, LVM_SETITEMTEXTW, item.iItem, (LPARAM)&item);
}

static void FillPlaces(HWND hwnd)
{
    HWND hwndList = GetDlgItem(hwnd, IDC_LIST);
    DWORD drives = GetLogicalDrives();
    UINT mode = SetErrorMode(SEM_FAILCRITICALERRORS);

    ListView_DeleteAllItems(hwndList);
    s_cPlaces = 0;
    for (WCHAR letter = L'A'; letter <= L'Z'; letter++)
    {
        WCHAR root[8], pattern[MAX_PATH], folder[MAX_PATH];
        ULARGE_INTEGER room, size;
        WIN32_FIND_DATAW data;
        StringCchPrintfW(root, _countof(root), L"%c:\\", letter);
        UINT type = GetDriveTypeW(root);
        if (!(drives & (1u << (letter - L'A'))) || letter == Tracks_Drive() || (type != DRIVE_FIXED && type != DRIVE_REMOVABLE) ||
            !GetDiskFreeSpaceExW(root, NULL, &size, &room))
            continue;
        StringCchPrintfW(pattern, _countof(pattern), L"%sPawOS Backup\\*", root);
        HANDLE find = FindFirstFileW(pattern, &data);
        if (find != INVALID_HANDLE_VALUE)
        {
            do
            {
                char utf8[MAX_PATH * 3];
                int locked;
                StringCchPrintfW(folder, _countof(folder), L"%sPawOS Backup\\%s", root, data.cFileName);
                WideCharToMultiByte(CP_UTF8, 0, folder, -1, utf8, sizeof(utf8), NULL, NULL);
                if (data.cFileName[0] != L'.' && (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !pb_is_locked(utf8, &locked))
                    AddPlace(hwndList, letter, folder, CStr(IDS_OURS, data.cFileName), TRUE, locked);
            }
            while (FindNextFileW(find, &data));
            FindClose(find);
        }
        AddPlace(hwndList, letter, root, CStr(IDS_NEWDISK, CSize(room.QuadPart).Text), FALSE, FALSE);
    }
    SetErrorMode(mode);
    ListView_SetItemState(hwndList, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
}

static INT_PTR CALLBACK CodeProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    static HFONT s_Font;
    switch (message)
    {
        case WM_INITDIALOG:
        {
            LOGFONTW lf;
            GetObjectW(s_Ui.Bold, sizeof(lf), &lf);
            lf.lfHeight = -s_Canvas.S(17);
            s_Font = CreateFontIndirectW(&lf);
            SendDlgItemMessageW(hwnd, IDC_CODE, WM_SETFONT, (WPARAM)s_Font, 0);
            SetDlgItemTextA(hwnd, IDC_CODE, (LPCSTR)lParam);
            SetFocus(GetDlgItem(hwnd, IDC_WROTE));
            return FALSE;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_WROTE)
                EnableWindow(GetDlgItem(hwnd, IDOK), IsDlgButtonChecked(hwnd, IDC_WROTE));
            else if (LOWORD(wParam) == IDC_COPY)
            {
                SendDlgItemMessageW(hwnd, IDC_CODE, EM_SETSEL, 0, -1);
                SendDlgItemMessageW(hwnd, IDC_CODE, WM_COPY, 0, 0);
                SetDlgItemTextW(hwnd, IDC_TEXT, CStr(IDS_COPIED));
            }
            else if (LOWORD(wParam) == IDCANCEL || (LOWORD(wParam) == IDOK && IsDlgButtonChecked(hwnd, IDC_WROTE)))
            {
                EndDialog(hwnd, LOWORD(wParam));
                DeleteObject(s_Font);
            }
            return TRUE;
    }
    return FALSE;
}

/* lParam: the folder */
static INT_PTR CALLBACK EnterProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    char typed[100], code[PB_CODE_TEXT];
    if (message == WM_INITDIALOG)
    {
        SetWindowLongPtrW(hwnd, DWLP_USER, lParam);
        return TRUE;
    }
    if (message != WM_COMMAND || (LOWORD(wParam) != IDOK && LOWORD(wParam) != IDCANCEL))
        return FALSE;
    if (LOWORD(wParam) == IDOK)
    {
        GetDlgItemTextA(hwnd, IDC_CODE, typed, sizeof(typed));
        PB_STATUS status = pb_code_read(typed, code) ? Plan_UseDisk((LPCWSTR)GetWindowLongPtrW(hwnd, DWLP_USER), code) : PB_WRONG_KEY;
        pb_wipe(typed, sizeof(typed));
        pb_wipe(code, sizeof(code));
        if (status)
        {
            SetDlgItemTextW(hwnd, IDC_TEXT, status == PB_WRONG_KEY ? CStr(IDS_BADCODE) : CStr(IDS_ERROR + status));
            return TRUE;
        }
    }
    EndDialog(hwnd, LOWORD(wParam));
    return TRUE;
}

static BOOL TakePlace(HWND hwnd, INT index)
{
    const CPlace &place = s_Places[index];
    PB_STATUS status;
    if (place.Ours && place.Locked)
        return DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_ENTER), hwnd, EnterProc, (LPARAM)place.Folder) == IDOK;
    if (place.Ours)
        status = Plan_UseDisk(place.Folder, NULL);
    else
    {
        BOOL lock = IsDlgButtonChecked(hwnd, IDC_LOCK);
        char code[PB_CODE_TEXT];
        /* shown before anything is made, so there is never a locked backup without a code on paper */
        if (lock && (!pb_code_make(code) ||
                     DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_CODE), hwnd, CodeProc, (LPARAM)code) != IDOK))
            return FALSE;
        status = Plan_CreateDisk(place.Folder[0], lock ? code : NULL);
        pb_wipe(code, sizeof(code));
    }
    if (status)
        MessageBoxW(hwnd, CStr(IDS_ERROR + status), CStr(IDS_TITLE), MB_OK | MB_ICONWARNING);
    return !status;
}

static INT_PTR CALLBACK DiskProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    HWND hwndList = GetDlgItem(hwnd, IDC_LIST);
    INT index;
    switch (message)
    {
        case WM_INITDIALOG:
        {
            RECT rc;
            GetClientRect(hwndList, &rc);
            Column(hwndList, 0, L"", rc.right * 4 / 10);
            Column(hwndList, 1, L"", rc.right * 6 / 10 - GetSystemMetrics(SM_CXVSCROLL));
            ListView_SetExtendedListViewStyle(hwndList, LVS_EX_FULLROWSELECT);
            CheckDlgButton(hwnd, IDC_LOCK, BST_CHECKED);
            FillPlaces(hwnd);
            return TRUE;
        }
        case WM_DEVICECHANGE:
            FillPlaces(hwnd);
            return TRUE;

        case WM_NOTIFY:
            if (((NMHDR *)lParam)->idFrom == IDC_LIST && ((NMHDR *)lParam)->code == LVN_ITEMCHANGED)
            {
                index = ListView_GetNextItem(hwndList, -1, LVNI_SELECTED);
                EnableWindow(GetDlgItem(hwnd, IDOK), index >= 0);
                EnableWindow(GetDlgItem(hwnd, IDC_LOCK), index >= 0 && !s_Places[index].Ours);
            }
            return FALSE;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDCANCEL)
                EndDialog(hwnd, IDCANCEL);
            else if (LOWORD(wParam) == IDOK)
            {
                index = ListView_GetNextItem(hwndList, -1, LVNI_SELECTED);
                if (index >= 0 && index < s_cPlaces && TakePlace(hwnd, index))
                    EndDialog(hwnd, IDOK);
            }
            return TRUE;
    }
    return FALSE;
}

static INT_PTR CALLBACK GoBackProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_INITDIALOG)
    {
        SetDlgItemTextW(hwnd, IDC_TEXT, CStr(IDS_GOBACK_TEXT, (LPCWSTR)lParam));
        SetFocus(GetDlgItem(hwnd, IDOK));
        return FALSE;
    }
    if (message == WM_COMMAND && (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL))
    {
        s_NewKeys = IsDlgButtonChecked(hwnd, IDC_NEWKEYS);
        EndDialog(hwnd, LOWORD(wParam));
        return TRUE;
    }
    return FALSE;
}

/***** one file of a day that is only on the backup disk *****/

static WCHAR *s_Names;              /* all paths, one after the other */
static size_t s_cchNames, s_cchRoom;
static UINT *s_At, *s_Found;        /* where each one starts, and the ones that fit what was typed */
static UINT s_cAt, s_cAtRoom, s_cFound;
static char s_FileDay[40];
static volatile BOOL s_ListReady;

static DWORD WINAPI ReadNames(LPVOID param)
{
    PB_ENTRY *entry = (PB_ENTRY *)malloc(sizeof(PB_ENTRY));
    HANDLE lock = Plan_Lock(60000);
    PB_REPO *repo = NULL;
    PB_DAY day;
    PB_STATUS status = lock && entry ? Plan_OpenDisk(&repo) : PB_BUSY;

    if (!status && !(status = pb_day_read(repo, s_FileDay, &day)))
    {
        PB_READER *reader = pb_reader_new(repo, &day);
        while (reader && !(status = pb_reader_next(reader, entry)))
        {
            if (!entry->PathChars)
                continue;
            if (s_cchNames + entry->PathChars + 1 > s_cchRoom)
            {
                size_t room = s_cchRoom * 2 + 65536 + entry->PathChars;
                WCHAR *bigger = (WCHAR *)realloc(s_Names, room * sizeof(WCHAR));
                if (!bigger)
                    break;
                s_Names = bigger;
                s_cchRoom = room;
            }
            if (s_cAt == s_cAtRoom)
            {
                UINT room = s_cAtRoom * 2 + 4096;
                UINT *bigger = (UINT *)realloc(s_At, room * sizeof(UINT));
                if (!bigger)
                    break;
                s_At = bigger;
                s_cAtRoom = room;
            }
            s_At[s_cAt++] = (UINT)s_cchNames;
            memcpy(s_Names + s_cchNames, entry->Path, entry->PathChars * sizeof(WCHAR));
            s_cchNames += entry->PathChars;
            s_Names[s_cchNames++] = 0;
        }
        pb_reader_free(reader);
        pb_day_free(&day);
    }
    pb_close(repo);
    Plan_Unlock(lock);
    free(entry);
    s_Found = (UINT *)malloc((s_cAt + 1) * sizeof(UINT));
    s_ListReady = TRUE;
    PostMessageW((HWND)param, WM_FINISHED, 0, 0);
    return 0;
}

static void FindNames(HWND hwnd)
{
    WCHAR want[200];
    if (!s_ListReady || !s_Found)
        return;
    GetDlgItemTextW(hwnd, IDC_FIND, want, _countof(want));
    s_cFound = 0;
    for (UINT i = 0; i < s_cAt; i++)
    {
        LPCWSTR path = s_Names + s_At[i];
        if (!want[0] || StrStrIW(wcschr(want, L'\\') ? path : PathFindFileNameW(path), want))
            s_Found[s_cFound++] = i;
    }
    HWND hwndList = GetDlgItem(hwnd, IDC_LIST);
    SendMessageW(hwndList, LVM_SETITEMCOUNT, s_cFound, 0);
    ListView_SetItemState(hwndList, -1, 0, LVIS_SELECTED);
    InvalidateRect(hwndList, NULL, TRUE);
    SetDlgItemTextW(hwnd, IDC_TEXT, CStr(IDS_FILE_COUNT, CNumber(s_cFound).Text));
}

static void GetOne(HWND hwnd, uint64_t time)
{
    INT index = ListView_GetNextItem(GetDlgItem(hwnd, IDC_LIST), -1, LVNI_SELECTED);
    WCHAR folder[MAX_PATH], date[80];
    PB_REPO *repo;
    PB_STATUS status;
    PB_DAY day;
    JOB job;

    if (index < 0 || (UINT)index >= s_cFound)
        return;
    memset(&job, 0, sizeof(job));
    DateText(time, L"MMMM d", date, _countof(date));
    CStr name(IDS_FROM, date);
    if (!SHGetSpecialFolderPathW(NULL, folder, CSIDL_DESKTOPDIRECTORY, TRUE) || !PathAppendW(folder, name))
        return;
    CreateDirectoryW(folder, NULL);
    HCURSOR old = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    HANDLE lock = Plan_Lock(5000);
    status = lock ? Plan_OpenDisk(&repo) : PB_BUSY;
    if (!status)
    {
        status = pb_day_read(repo, s_FileDay, &day);
        if (!status)
        {
            status = PutBackOne(repo, &day, s_Names + s_At[s_Found[index]], folder, &job);
            pb_day_free(&day);
        }
        pb_close(repo);
    }
    Plan_Unlock(lock);
    SetCursor(old);
    if (!status && job.Skipped)
        status = PB_DAMAGED;
    SetDlgItemTextW(hwnd, IDC_TEXT, status ? CStr(IDS_ERROR + status) : CStr(IDS_GOT, name.Text));
}

static INT_PTR CALLBACK FilesProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    static uint64_t s_Time;
    HWND hwndList = GetDlgItem(hwnd, IDC_LIST);
    switch (message)
    {
        case WM_INITDIALOG:
        {
            RECT rc;
            DWORD id;
            s_Time = ((TRACK *)lParam)->Time;
            StringCchCopyA(s_FileDay, sizeof(s_FileDay), ((TRACK *)lParam)->Id);
            GetClientRect(hwndList, &rc);
            Column(hwndList, 0, CStr(IDS_COL_NAME), rc.right * 45 / 100);
            Column(hwndList, 1, CStr(IDS_COL_FOLDER), rc.right * 55 / 100 - GetSystemMetrics(SM_CXVSCROLL));
            ListView_SetExtendedListViewStyle(hwndList, LVS_EX_FULLROWSELECT);
            SetDlgItemTextW(hwnd, IDC_TEXT, CStr(IDS_FILE_READING));
            s_ListReady = FALSE;
            s_cAt = s_cFound = 0;
            s_cchNames = 0;
            HANDLE hThread = CreateThread(NULL, 0, ReadNames, hwnd, 0, &id);
            if (hThread)
                CloseHandle(hThread);
            return TRUE;
        }
        case WM_FINISHED:
            FindNames(hwnd);
            return TRUE;

        case WM_NOTIFY:
            if (((NMHDR *)lParam)->code == LVN_GETDISPINFOW)
            {
                LVITEMW &item = ((NMLVDISPINFOW *)lParam)->item;
                if ((item.mask & LVIF_TEXT) && (UINT)item.iItem < s_cFound)
                {
                    LPCWSTR path = s_Names + s_At[s_Found[item.iItem]], name = PathFindFileNameW(path);
                    if (item.iSubItem)
                        StringCchCopyNW(item.pszText, item.cchTextMax, path, min((size_t)item.cchTextMax - 1, (size_t)(name - path)));
                    else
                        StringCchCopyW(item.pszText, item.cchTextMax, name);
                }
            }
            else if (((NMHDR *)lParam)->idFrom == IDC_LIST && ((NMHDR *)lParam)->code == NM_DBLCLK)
                GetOne(hwnd, s_Time);
            return FALSE;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_FIND && HIWORD(wParam) == EN_CHANGE)
                FindNames(hwnd);
            else if (LOWORD(wParam) == IDOK)
                GetOne(hwnd, s_Time);
            else if (LOWORD(wParam) == IDCANCEL && s_ListReady)     /* the thread still writes into the list */
            {
                SendMessageW(hwndList, LVM_SETITEMCOUNT, 0, 0);
                s_cFound = 0;
                free(s_Found);
                s_Found = NULL;
                EndDialog(hwnd, 0);
            }
            return TRUE;
    }
    return FALSE;
}

/***** what the person does *****/

static void OneFile()
{
    TRACK &track = s_Tracks[s_Selected];
    if (track.Here)
    {
        WCHAR path[MAX_PATH];
        Tracks_Path(track.Id, path);
        ShellExecuteW(s_hwnd, L"explore", path, NULL, NULL, SW_SHOWNORMAL);
    }
    else
        DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_FILES), s_hwnd, FilesProc, (LPARAM)&track);
}

static void GoBack()
{
    WCHAR name[100];
    NameOf(s_Selected, TRUE, name, _countof(name));
    if (DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_GOBACK), s_hwnd, GoBackProc, (LPARAM)name) != IDOK)
        return;
    if (s_NewKeys && s_Plan.Folder[0])
    {
        if (!s_DiskThere)
        {
            MessageBoxW(s_hwnd, CStr(IDS_ERROR + PB_NOT_FOUND), CStr(IDS_TITLE), MB_OK | MB_ICONINFORMATION);
            return;
        }
        if (!pb_code_make(s_Code) || DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_CODE), s_hwnd, CodeProc, (LPARAM)s_Code) != IDOK)
            return;
    }
    StringCchCopyA(s_GoId, sizeof(s_GoId), s_Tracks[s_Selected].Id);
    s_News[0] = 0;
    Start(DO_GOBACK);
}

static void Press(INT id)
{
    if (id >= HIT_PAW && id < HIT_PAW + SHOWN)
        s_Selected = min(s_Top + (id - HIT_PAW), s_cTracks);
    switch (id)
    {
        case HIT_NOW:
            StringCchCopyW(s_News, _countof(s_News), CStr(IDS_BYHAND));      /* the title, until it is done */
            Start(DO_SAVE);
            break;
        case HIT_GOBACK:
            GoBack();
            break;
        case HIT_ONEFILE:
            OneFile();
            break;
        case HIT_CHOOSE:
            if (s_Plan.Folder[0] && MessageBoxW(s_hwnd, CStr(IDS_FORGET), CStr(IDS_TITLE), MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
                break;
            if (DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_DISK), s_hwnd, DiskProc, 0) == IDOK)
            {
                ReadDisk();
                s_News[0] = 0;
                Start(DO_LIST);
            }
            break;
        case HIT_DAILY:
            Plan_SetSwitch(L"Daily", s_Plan.Daily = !s_Plan.Daily);
            break;
        case HIT_BEFORE:
            Plan_SetSwitch(L"BeforeInstall", s_Plan.BeforeInstall = !s_Plan.BeforeInstall);
            break;
        case HIT_OLDER:
            s_Top = s_Top > s_Shown / 2 ? s_Top - s_Shown / 2 : 0;
            break;
        case HIT_NEWER:
            s_Top = min(s_Top + s_Shown / 2, s_cTracks + 1 - s_Shown);
            break;
        case HIT_STOP:
            s_Job.Stop = 1;
            break;
    }
    InvalidateRect(s_hwnd, NULL, FALSE);
}

static INT HitTest(LPARAM lParam)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    for (INT i = 0; i < s_cHits; i++)
        if (PtInRect(&s_Hits[i].Rc, pt))
            return s_Hits[i].Id;
    return HIT_NONE;
}

/* Tab goes through everything, the paws together are one stop with the arrows inside */
static void NextFocus(BOOL back)
{
    INT at = -1, order[_countof(s_Hits)], count = 0;
    for (INT i = 0; i < s_cHits; i++)
    {
        if (s_Hits[i].Id > HIT_PAW && s_Hits[i].Id < HIT_PAW + SHOWN)
            continue;
        if (s_Hits[i].Id == s_Focus)
            at = count;
        order[count++] = s_Hits[i].Id;
    }
    if (count)
        s_Focus = order[at < 0 ? back ? count - 1 : 0 : (at + (back ? count - 1 : 1)) % count];
}

static void Key(WPARAM key)
{
    switch (key)
    {
        case VK_LEFT:
            if (s_Selected)
                s_Selected--;
            break;
        case VK_RIGHT:
            if (s_Selected < s_cTracks)
                s_Selected++;
            break;
        case VK_HOME:
            s_Selected = 0;
            break;
        case VK_END:
            s_Selected = s_cTracks;
            break;
        case VK_TAB:
            NextFocus(GetKeyState(VK_SHIFT) < 0);
            break;
        case VK_RETURN:
        case VK_SPACE:
            if (s_Focus > HIT_PAW + SHOWN)
            {
                for (INT i = 0; i < s_cHits; i++)
                    if (s_Hits[i].Id == s_Focus)
                    {
                        Press(s_Focus);
                        break;
                    }
            }
            break;
        case VK_F5:
            Start(DO_LIST);
            break;
        default:
            return;
    }
    if (key == VK_LEFT || key == VK_RIGHT || key == VK_HOME || key == VK_END)
    {
        s_Focus = HIT_PAW;
        if (s_Selected < s_Top)
            s_Top = s_Selected;
        if (s_Selected >= s_Top + s_Shown)
            s_Top = s_Selected + 1 - s_Shown;
    }
    InvalidateRect(s_hwnd, NULL, FALSE);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
        case WM_CREATE:
            s_hwnd = hwnd;
            ReadDisk();
            Look(hwnd, TRUE);
            s_Waiting = Tracks_SwitchPending();
            Start(DO_LIST);
            return 0;

        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            Draw();
            s_Canvas.Show(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_TIMER:
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_FINISHED:
            Finished();
            return 0;

        case WM_MOUSEMOVE:
        {
            INT hot = HitTest(lParam);
            if (hot != s_Hot)
            {
                TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, hwnd, 0 };
                s_Hot = hot;
                TrackMouseEvent(&track);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            SetCursor(LoadCursorW(NULL, hot == HIT_NONE ? IDC_ARROW : IDC_HAND));
            return 0;
        }

        case WM_MOUSELEAVE:
            s_Hot = HIT_NONE;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_LBUTTONDOWN:
            s_Down = HitTest(lParam);
            s_Focus = HIT_NONE;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_LBUTTONUP:
        {
            INT id = HitTest(lParam), down = s_Down;
            s_Down = HIT_NONE;
            if (id != HIT_NONE && id == down)
                Press(id);
            else
                InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_MOUSEWHEEL:
            if (s_cTracks + 1 > s_Shown)
            {
                if (GET_WHEEL_DELTA_WPARAM(wParam) > 0 && s_Top)
                    s_Top--;
                else if (GET_WHEEL_DELTA_WPARAM(wParam) < 0 && s_Top + s_Shown < s_cTracks + 1)
                    s_Top++;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;

        case WM_KEYDOWN:
            Key(wParam);
            return 0;

        case WM_DEVICECHANGE:
            if (s_Doing == DO_NOTHING)
                Start(DO_LIST);
            return TRUE;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            Look(hwnd, FALSE);
            InvalidateRect(hwnd, NULL, FALSE);
            break;

        case WM_CLOSE:
            if (s_Doing > DO_LIST)
            {
                /* It would be cut off in the middle. That does no harm, but the person should know. */
                ShowWindow(hwnd, SW_MINIMIZE);
                return 0;
            }
            break;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

int Window_Run(HINSTANCE hInstance, int show)
{
    static const WCHAR Class[] = L"PawOSBackup";
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES };
    WNDCLASSEXW wc = { sizeof(wc) };
    MSG msg;

    g_hInstance = hInstance;
    HWND other = FindWindowW(Class, NULL);
    if (other)
    {
        ShowWindow(other, SW_RESTORE);
        SetForegroundWindow(other);
        return 0;
    }
    InitCommonControlsEx(&icc);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    s_Good = Tracks_Init();

    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_BACKUP));
    wc.hIconSm = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_BACKUP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wc.lpszClassName = Class;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, Class, CStr(IDS_TITLE), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                CW_USEDEFAULT, CW_USEDEFAULT, 400, 300, NULL, NULL, hInstance, NULL);
    if (!hwnd)
        return 1;
    ShowWindow(hwnd, show);
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return 0;
}
