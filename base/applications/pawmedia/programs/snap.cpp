/*
 * PROJECT:     Pawparazzi, PawOS's screenshots and recordings
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window, the little bar while recording, and what happens in which order
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

/*
 * pawsnap.exe                  the window
 * pawsnap.exe /record          starts a recording with the choices made last, or stops the one that runs
 * pawsnap.exe /shot            a picture the same way
 * pawsnap.exe /draw FILE       opens a picture to draw on
 * pawsnap.exe /file FILE.webm [/for SECONDS] [/part X,Y,CX,CY] [/mic] [/quiet]
 *                              records without asking, for scripts and tests. The ending says which kind of video
 */
#include "precomp.h"
#include "snap.h"
#include "record.h"
#include "cisco.h"

#define TIMER_NEXT      1   /* our own windows are off the screen now */
#define TIMER_TICK      2
#define TIMER_CARD      3
#define WM_TRAY         (WM_APP + 40)
#define HOTKEY_RECORD   1
#define TRAY_ID         1

enum
{
    ID_SCREEN = 1, ID_WINDOW, ID_PART, ID_POINTER, ID_AFTER0, ID_AFTER3, ID_AFTER5, ID_AFTER10, ID_SOUND, ID_MIC, ID_SMOOTH,
    ID_MP4, ID_WEBM, ID_RECORD, ID_PICTURE, ID_GET, ID_LICENCE, ID_PAUSE, ID_STOP, ID_PLAY, ID_FOLDER
};
enum Job { JOB_NONE, JOB_PICTURE, JOB_RECORD };
enum Step { STEP_NONE, STEP_PICK, STEP_COUNT, STEP_GO };
enum BarKind { BAR_NONE, BAR_COUNT, BAR_RECORD, BAR_CARD };

HINSTANCE g_hInstance;
HWND g_hwnd;

static CPanel s_Main, s_Bar;
static BarKind s_BarKind;
static CRecorder *s_Recorder;
static Job s_Job;
static Step s_Step;
static RECT s_Area;
static HWND s_Window, s_Frame[4];
static INT s_CountLeft;
static BOOL s_Return, s_Tray, s_Quiet;  /* s_Return: the main window comes back afterwards */
static HICON s_hTrayIcon;
static UINT s_TaskbarCreated;
static std::wstring s_Made, s_MadeFacts, s_CiscoText, s_File;
static INT s_CiscoPercent = -1;         /* 0 and up: fetching */
static DWORD s_For;
static BOOL s_CiscoHere;

static struct
{
    DWORD What, After, Pointer, Sound, Mic, Smooth, Mp4, Made;
} s_Set;

std::wstring Str(UINT id)
{
    WCHAR text[1024] = L"";
    LoadStringW(g_hInstance, id, text, _countof(text));
    return text;
}

std::wstring Format(UINT id, LPCWSTR value)
{
    WCHAR text[1536];
    StringCchPrintfW(text, _countof(text), Str(id).c_str(), value);
    return text;
}

/***** choices *****/

static DWORD Read(LPCWSTR name, DWORD value)
{
    DWORD size = sizeof(value);
    SHGetValueW(HKEY_CURRENT_USER, SNAP_KEY, name, NULL, &value, &size);
    return value;
}

static void Write(LPCWSTR name, DWORD value)
{
    SHSetValueW(HKEY_CURRENT_USER, SNAP_KEY, name, REG_DWORD, &value, sizeof(value));
}

static void ReadChoices()
{
    s_Set.What = min((DWORD)WHAT_PART, Read(L"What", WHAT_SCREEN));
    s_Set.After = min((DWORD)10, Read(L"After", 0));
    s_Set.Pointer = Read(L"Pointer", 1);
    s_Set.Sound = Read(L"Sound", 1);
    s_Set.Mic = Read(L"Microphone", 0);
    s_Set.Smooth = Read(L"Smooth", 0);
    s_Set.Mp4 = Read(L"Mp4", 1);
    s_Set.Made = Read(L"Made", 0);
}

static void WriteChoices()
{
    Write(L"What", s_Set.What);
    Write(L"After", s_Set.After);
    Write(L"Pointer", s_Set.Pointer);
    Write(L"Sound", s_Set.Sound);
    Write(L"Microphone", s_Set.Mic);
    Write(L"Smooth", s_Set.Smooth);
    Write(L"Mp4", s_Set.Mp4);
}

static BOOL UseMp4()
{
    return s_Set.Mp4 && s_CiscoHere;
}

/* My Pictures\Screenshots or My Videos\Recordings, with the time as the name */
static std::wstring NewName(BOOL video)
{
    WCHAR folder[MAX_PATH], name[96];
    SYSTEMTIME st;
    if (FAILED(SHGetFolderPathW(NULL, (video ? CSIDL_MYVIDEO : CSIDL_MYPICTURES) | CSIDL_FLAG_CREATE, NULL, SHGFP_TYPE_CURRENT, folder)) &&
        FAILED(SHGetFolderPathW(NULL, CSIDL_PERSONAL | CSIDL_FLAG_CREATE, NULL, SHGFP_TYPE_CURRENT, folder)))
        GetTempPathW(_countof(folder), folder);
    PathAppendW(folder, Str(video ? IDS_S_VIDEOS : IDS_S_PICTURES).c_str());
    CreateDirectoryW(folder, NULL);
    GetLocalTime(&st);
    StringCchPrintfW(name, _countof(name), Str(video ? IDS_S_VIDEO_NAME : IDS_S_PICTURE_NAME).c_str(), st.wYear, st.wMonth, st.wDay,
                     st.wHour, st.wMinute, st.wSecond);
    return std::wstring(folder) + L"\\" + name + (video ? UseMp4() ? L".mp4" : L".webm" : L"");
}

static std::wstring Clock(INT seconds)
{
    WCHAR text[32];
    if (seconds >= 3600)
        StringCchPrintfW(text, _countof(text), L"%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
    else
        StringCchPrintfW(text, _countof(text), L"%d:%02d", seconds / 60, seconds % 60);
    return text;
}

static std::wstring Size(ULONGLONG bytes)
{
    WCHAR text[32];
    ULONGLONG tenth = max(bytes * 10 / (1024 * 1024), 1ULL);
    if (tenth < 100)
        StringCchPrintfW(text, _countof(text), L"%d.%d", (INT)(tenth / 10), (INT)(tenth % 10));
    else
        StringCchPrintfW(text, _countof(text), L"%d", (INT)(tenth / 10));
    return Format(IDS_S_MB, text);
}

/***** the main window *****/

#define CX_MAIN 500

static INT Row(INT &y, INT height)
{
    INT top = y;
    y += s_Main.c.S(height);
    return top;
}

/* draw FALSE: only says how high the window has to be */
static INT LayoutMain(BOOL draw)
{
    CPanel &p = s_Main;
    CCanvas &c = p.c;
    INT left = c.S(22), right = c.S(CX_MAIN - 22), y = c.S(14), top;
    BOOL mp4 = UseMp4();
    if (draw)
    {
        p.Items.clear();
        c.Clear();
    }
#define BOX(a, b, h) RECT { a, top, b, top + c.S(h) }

    top = Row(y, 30);
    if (draw)
        p.DrawHeading(BOX(left, right, 20), IDS_S_WHAT);
    top = Row(y, 76);
    INT third = (right - left - c.S(16)) / 3;
    for (INT i = 0; draw && i < 3; i++)
    {
        INT x = left + i * (third + c.S(8));
        p.Add(ID_SCREEN + i, ITEM_TILE, BOX(x, x + third, 68), Str(IDS_S_SCREEN + i), s_Set.What == (DWORD)i, (SnapIcon)(SNAP_SCREEN + i));
    }
    top = Row(y, 30);
    if (draw)
        p.Add(ID_POINTER, ITEM_SWITCH, BOX(left, right, 30), Str(IDS_S_POINTER), s_Set.Pointer);

    auto choices = [&](UINT name, const UINT *texts, const INT *ids, const BOOL *on, INT count)
    {
        RECT words = BOX(left, right, 30);
        c.Text(c.Font, c.Words, Str(name).c_str(), words);
        INT x = right + c.S(7);
        for (INT i = count - 1; i >= 0; i--)
        {
            std::wstring text = Str(texts[i]);
            INT w = c.Width(c.Bold, text.c_str()) + c.S(16);
            p.Add(ids[i], ITEM_CHOICE, BOX(x - w, x, 30), text, on[i]);
            x -= w;
        }
    };
    top = Row(y, 38);
    if (draw)
    {
        const UINT texts[] = { IDS_S_AFTER0, IDS_S_AFTER3, IDS_S_AFTER5, IDS_S_AFTER10 };
        const INT ids[] = { ID_AFTER0, ID_AFTER3, ID_AFTER5, ID_AFTER10 };
        const BOOL on[] = { s_Set.After == 0, s_Set.After == 3, s_Set.After == 5, s_Set.After == 10 };
        choices(IDS_S_AFTER, texts, ids, on, 4);
    }

    top = Row(y, 28);
    if (draw)
        p.DrawHeading(BOX(left, right, 20), IDS_S_RECORDING);
    const DWORD switches[] = { s_Set.Sound, s_Set.Mic, s_Set.Smooth };
    for (INT i = 0; i < 3; i++)
    {
        top = Row(y, 30);
        if (draw)
            p.Add(ID_SOUND + i, ITEM_SWITCH, BOX(left, right, 30), Str(IDS_S_SOUND + i), switches[i]);
    }
    top = Row(y, 34);
    if (draw)
    {
        const UINT texts[] = { IDS_S_MP4, IDS_S_WEBM };
        const INT ids[] = { ID_MP4, ID_WEBM };
        const BOOL on[] = { mp4, !mp4 };
        choices(IDS_S_TYPE, texts, ids, on, 2);
    }
    if (mp4)
    {
        /* Cisco's conditions: say where it comes from, show the licence. Switched off by choosing WebM */
        top = Row(y, 24);
        if (draw)
        {
            std::wstring licence = Str(IDS_S_CISCO_LICENCE);
            INT w = c.Width(c.Small, licence.c_str());
            c.Text(c.Small, c.Sub, Str(IDS_S_CISCO_CREDIT).c_str(), BOX(left, right - w - c.S(10), 18));
            p.Add(ID_LICENCE, ITEM_LINK, BOX(right - w, right, 18), licence);
        }
    }
    else if (!s_CiscoHere)
    {
        top = Row(y, 56);
        if (draw)
        {
            std::wstring text = s_CiscoPercent >= 0 ? Format(IDS_CISCO_BUSY, std::to_wstring(s_CiscoPercent).c_str()) :
                                !s_CiscoText.empty() ? s_CiscoText : Str(IDS_S_CISCO_ASK);
            std::wstring get = Str(IDS_S_CISCO_GET);
            INT w = c.Width(c.Bold, get.c_str()) + c.S(28);
            c.Text(c.Small, c.Sub, text.c_str(), BOX(left, right - w - c.S(14), 50), DT_WORDBREAK);
            if (s_CiscoPercent < 0)
                p.Add(ID_GET, ITEM_BUTTON, { right - w, top + c.S(6), right, top + c.S(36) }, get);
        }
    }

    y += c.S(8);
    top = Row(y, 50);
    if (draw)
    {
        INT w = c.Width(c.Bold, Str(IDS_S_RECORD).c_str()) + c.S(50), w2 = c.Width(c.Bold, Str(IDS_S_PICTURE).c_str()) + c.S(32);
        p.Add(ID_RECORD, ITEM_DANGER, BOX(left, left + w, 34), Str(IDS_S_RECORD), FALSE, SNAP_DOT);
        p.Add(ID_PICTURE, ITEM_DO, BOX(left + w + c.S(10), left + w + w2 + c.S(10), 34), Str(IDS_S_PICTURE));
        RECT keys = { left + w + w2 + c.S(24), top - c.S(1), right, top + c.S(40) };
        c.Text(c.Small, c.Sub, Str(IDS_S_KEYS).c_str(), keys, DT_WORDBREAK);
        p.DrawItems();
    }
    return y;
#undef BOX
}

static void SizeMain()
{
    RECT rc = { 0, 0, s_Main.c.S(CX_MAIN), LayoutMain(FALSE) }, now;
    s_Main.c.Plain(rc.right, rc.bottom, s_Main.c.Face);
    AdjustWindowRect(&rc, (DWORD)GetWindowLongPtrW(g_hwnd, GWL_STYLE), FALSE);
    GetWindowRect(g_hwnd, &now);
    if (now.right - now.left != rc.right - rc.left || now.bottom - now.top != rc.bottom - rc.top)
        SetWindowPos(g_hwnd, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void ShowMain()
{
    s_CiscoHere = Cisco_IsHere() && Cisco_IsOn();
    SizeMain();
    RECT rc;
    GetWindowRect(g_hwnd, &rc);
    if (!IsWindowVisible(g_hwnd))
    {
        MONITORINFO mi = { sizeof(mi) };
        POINT pt;
        GetCursorPos(&pt);
        GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
        INT x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - (rc.right - rc.left)) / 2;
        INT y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - (rc.bottom - rc.top)) / 2;
        SetWindowPos(g_hwnd, HWND_TOP, x, max((INT)mi.rcWork.top, y), 0, 0, SWP_NOSIZE);
    }
    ShowWindow(g_hwnd, IsIconic(g_hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(g_hwnd);
}

static void MaybeQuit()
{
    if (!IsWindowVisible(g_hwnd) && s_Job == JOB_NONE && !s_Recorder && s_BarKind == BAR_NONE && !Draw_Count())
        PostQuitMessage(0);
}

/***** the bar, the red dot by the clock, the frame around a part *****/

static void Tray(DWORD what)
{
    NOTIFYICONDATAW nid = { };
    nid.cbSize = NOTIFYICONDATAW_V2_SIZE;
    nid.hWnd = g_hwnd;
    nid.uID = TRAY_ID;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY;
    if (!s_hTrayIcon)
    {
        INT size = GetSystemMetrics(SM_CXSMICON);
        BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB } };
        DWORD *bits;
        ICONINFO ii = { TRUE };
        ii.hbmColor = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
        std::vector<BYTE> none((size_t)size * size, 0);
        ii.hbmMask = CreateBitmap(size, size, 1, 1, none.data());
        for (INT i = 0; ii.hbmColor && i < size * size; i++)
        {
            float x = i % size + 0.5f - size / 2.0f, y = i / size + 0.5f - size / 2.0f, d = size * 0.40f - sqrtf(x * x + y * y);
            bits[i] = (DWORD)(max(0.0f, min(1.0f, d + 0.5f)) * 255) << 24 | 0xF0285A;
        }
        GdiFlush();
        s_hTrayIcon = CreateIconIndirect(&ii);
        DeleteObject(ii.hbmColor);
        DeleteObject(ii.hbmMask);
    }
    nid.hIcon = s_hTrayIcon;
    if (s_Recorder)
        lstrcpynW(nid.szTip, Format(IDS_S_TRAY, Clock(s_Recorder->Seconds()).c_str()).c_str(), _countof(nid.szTip));
    Shell_NotifyIconW(what, &nid);
    s_Tray = what != NIM_DELETE;
}

static void HideBar()
{
    KillTimer(g_hwnd, TIMER_CARD);
    s_BarKind = BAR_NONE;
    ShowWindow(s_Bar.hwnd, SW_HIDE);
    s_Bar.Items.clear();
    s_Bar.c.Free();
}

/* Lets the glass see what is behind it: so it has to be gone for a moment first */
static BOOL ShowBar(BarKind kind, INT cx, INT cy, INT x, INT y)
{
    CCanvas &c = s_Bar.c;
    ShowWindow(s_Bar.hwnd, SW_HIDE);
    s_Bar.ReadColors();
    if (!c.Glass(x, y, c.S(cx), c.S(cy), c.S(12)))
        return FALSE;
    s_BarKind = kind;
    s_Bar.Hot = s_Bar.Down = 0;
    SetWindowPos(s_Bar.hwnd, HWND_TOPMOST, x, y, c.cx, c.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(s_Bar.hwnd, NULL, FALSE);
    return TRUE;
}

static void DrawBar()
{
    CPanel &p = s_Bar;
    CCanvas &c = p.c;
    INT left = c.S(28), right = c.cx - c.S(26), middle = c.cy / 2;
    p.Items.clear();
    c.Clear();
    if (s_BarKind == BAR_COUNT)
    {
        BOOL hint = s_Job == JOB_RECORD && s_Set.What == WHAT_SCREEN;
        RECT rc = { left, hint ? c.S(20) : 0, right, hint ? c.S(50) : c.cy };
        c.Text(c.Big, c.Words, Format(IDS_S_STARTS, std::to_wstring(s_CountLeft).c_str()).c_str(), rc, DT_CENTER);
        if (hint)
        {
            RECT line = { left, c.S(50), right, c.S(72) };
            c.Text(c.Font, c.Sub, Str(IDS_S_HINT).c_str(), line, DT_CENTER);
        }
    }
    else if (s_BarKind == BAR_RECORD && s_Recorder)
    {
        BOOL paused = s_Recorder->IsPaused();
        INT w = c.Width(c.Bold, Str(IDS_S_STOP).c_str()) + c.S(44);
        INT w2 = max(c.Width(c.Bold, Str(IDS_S_PAUSE).c_str()), c.Width(c.Bold, Str(IDS_S_GOON).c_str())) + c.S(28);
        if (!paused && s_Recorder->Seconds() % 2 == 0)
            c.Line(left + c.S(5), middle, left + c.S(5), middle, (float)c.S(12), p.Danger);
        else
            c.Ring(left + c.S(5), middle, (float)c.S(5), (float)c.S(1), p.Danger);
        RECT rc = { left + c.S(20), c.S(12), right, c.S(38) }, line = { rc.left, c.S(36), right, c.S(54) };
        c.Text(c.Big, c.Words, Clock(s_Recorder->Seconds()).c_str(), rc);
        c.Text(c.Small, c.Sub, paused ? Str(IDS_S_PAUSED).c_str() : Size(s_Recorder->Bytes()).c_str(), line);
        /* how loud it is, so that one sees that the sound arrives */
        INT from = left + c.S(104), step = c.S(6), lit = (INT)(min(1.0f, sqrtf(s_Recorder->Level()) * 1.2f) * 8 + 0.5f);
        for (INT i = 0; i < 8 && (s_Set.Sound || s_Set.Mic); i++)
            c.Line(from + i * step, middle + c.S(8), from + i * step, middle + c.S(8 - 2 * (i + 1)), (float)c.S(3), c.Accent, i < lit ? 256 : 60);
        p.Add(ID_PAUSE, ITEM_BUTTON, { right - w - c.S(8) - w2, middle - c.S(15), right - w - c.S(8), middle + c.S(15) },
              Str(paused ? IDS_S_GOON : IDS_S_PAUSE));
        p.Add(ID_STOP, ITEM_DANGER, { right - w, middle - c.S(15), right, middle + c.S(15) }, Str(IDS_S_STOP), FALSE, SNAP_STOP);
    }
    else if (s_BarKind == BAR_CARD)
    {
        RECT rc = { left, c.S(22), right, c.S(48) }, line = { left, c.S(48), right, c.S(68) };
        c.Text(c.Big, c.Words, Str(IDS_S_SAVED).c_str(), rc);
        c.Text(c.Small, c.Sub, s_MadeFacts.c_str(), line);
        INT w = c.Width(c.Bold, Str(IDS_S_PLAY).c_str()) + c.S(36), w2 = c.Width(c.Bold, Str(IDS_S_FOLDER).c_str()) + c.S(28), y = c.S(78);
        p.Add(ID_PLAY, ITEM_DO, { left, y, left + w, y + c.S(30) }, Str(IDS_S_PLAY));
        p.Add(ID_FOLDER, ITEM_BUTTON, { left + w + c.S(8), y, left + w + c.S(8) + w2, y + c.S(30) }, Str(IDS_S_FOLDER));
    }
    p.DrawItems();
}

/* Four thin windows around the part, just outside of the video */
static void ShowFrame(const RECT *area)
{
    INT w = max(2, s_Bar.c.S(2));
    for (INT i = 0; i < 4; i++)
    {
        if (!area)
        {
            ShowWindow(s_Frame[i], SW_HIDE);
            continue;
        }
        RECT rc = *area;
        if (i == 0)
            rc.bottom = rc.top, rc.top -= w, rc.left -= w, rc.right += w;
        else if (i == 1)
            rc.top = rc.bottom, rc.bottom += w, rc.left -= w, rc.right += w;
        else if (i == 2)
            rc.right = rc.left, rc.left -= w;
        else
            rc.left = rc.right, rc.right += w;
        SetWindowPos(s_Frame[i], HWND_TOPMOST, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

/* A place for the bar that isn't in the video. FALSE: there is none, the red dot has to do */
static BOOL PlaceBar(INT cx, INT cy, INT *px, INT *py)
{
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(MonitorFromRect(&s_Area, MONITOR_DEFAULTTONEAREST), &mi);
    RECT w = mi.rcWork, area = s_Area, hit;
    InflateRect(&area, 6, 6);
    const POINT places[] = { { w.right - cx, w.bottom - cy }, { w.left, w.bottom - cy }, { w.right - cx, w.top }, { w.left, w.top } };
    for (const POINT &pt : places)
    {
        RECT rc = { pt.x, pt.y, pt.x + cx, pt.y + cy };
        if (!IntersectRect(&hit, &rc, &area))
        {
            *px = pt.x;
            *py = pt.y;
            return TRUE;
        }
    }
    return FALSE;
}

/***** one thing after the other *****/

static void Error(INT result)
{
    if (!s_Quiet)
        MessageBoxW(IsWindowVisible(g_hwnd) ? g_hwnd : NULL, Str(IDS_S_ERROR + result).c_str(), Str(IDS_SNAP).c_str(), MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
}

static void JobDone()
{
    s_Job = JOB_NONE;
    s_Step = STEP_NONE;
    if (s_Return)
        ShowMain();
    s_Return = FALSE;
    MaybeQuit();
}

static void StartRecording()
{
    RecordWish wish;
    wish.Area = s_Area;
    wish.Window = s_Window;
    wish.Path = s_File.empty() ? NewName(TRUE) : s_File;
    wish.Mp4 = !lstrcmpiW(PathFindExtensionW(wish.Path.c_str()), L".mp4");
    wish.Sound = s_Set.Sound;
    wish.Microphone = s_Set.Mic;
    wish.Pointer = s_Set.Pointer;
    wish.Smooth = s_Set.Smooth;
    s_Recorder = new CRecorder;
    RecordResult result = s_Recorder->Start(g_hwnd, wish);
    if (result != RECORD_OK)
    {
        delete s_Recorder;
        s_Recorder = NULL;
        ShowFrame(NULL);
        Error(result);
        JobDone();
        return;
    }
    Tray(NIM_ADD);
    INT x, y;
    s_Bar.c.ReadColors();
    if (PlaceBar(s_Bar.c.S(390), s_Bar.c.S(66), &x, &y) && !s_Quiet)
        ShowBar(BAR_RECORD, 390, 66, x, y);
    SetTimer(g_hwnd, TIMER_TICK, 250, NULL);
}

static void StopRecording(INT result = RECORD_OK)
{
    if (!s_Recorder)
        return;
    KillTimer(g_hwnd, TIMER_TICK);
    HideBar();
    ShowFrame(NULL);
    HCURSOR old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    RecordResult end = s_Recorder->Stop();
    SetCursor(old);
    if (result == RECORD_OK)
        result = end;
    s_Made = s_Recorder->Wish().Path;
    s_MadeFacts = Clock(s_Recorder->Seconds()) + L"  \x00B7  " + Size(s_Recorder->Bytes());
    if (s_Quiet)
    {
        WCHAR text[200];
        DWORD written;
        FILETIME made, ended, kernel = { }, user = { };
        GetProcessTimes(GetCurrentProcess(), &made, &ended, &kernel, &user);
        StringCchPrintfW(text, _countof(text), L"result %d, %d s, %d pictures, %d left out, %I64u bytes, %u ms kernel, %u ms user\r\n",
                         result, s_Recorder->Seconds(), (INT)s_Recorder->Pictures, (INT)s_Recorder->Dropped, s_Recorder->Bytes(),
                         kernel.dwLowDateTime / 10000, user.dwLowDateTime / 10000);
        char narrow[200];
        INT length = WideCharToMultiByte(CP_ACP, 0, text, -1, narrow, sizeof(narrow), NULL, NULL);
        HANDLE hFile = CreateFileW((s_Made + L".txt").c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (hFile != INVALID_HANDLE_VALUE)
        {
            WriteFile(hFile, narrow, length - 1, &written, NULL);
            CloseHandle(hFile);
        }
    }
    Tray(NIM_DELETE);
    delete s_Recorder;
    s_Recorder = NULL;
    Write(L"Made", ++s_Set.Made);
    if (!s_Quiet)
    {
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(MonitorFromRect(&s_Area, MONITOR_DEFAULTTONEAREST), &mi);
        if (ShowBar(BAR_CARD, 330, 132, mi.rcWork.right - s_Bar.c.S(330), mi.rcWork.bottom - s_Bar.c.S(132)))
            SetTimer(g_hwnd, TIMER_CARD, 15000, NULL);
    }
    if (result != RECORD_OK)
        Error(result);
    JobDone();
}

static void TakePicture()
{
    HBITMAP hbm = GrabScreen(s_Area, s_Set.Pointer);
    if (hbm)
    {
        std::wstring path = NewName(FALSE);
        CopyPicture(g_hwnd, hbm);
        if (!SavePicture(hbm, path.c_str()))
            path.clear();
        if (!Draw_Open(hbm, path.c_str()))
            DeleteObject(hbm);
    }
    JobDone();
}

static void Next(Step step)
{
    s_Step = step;
    SetTimer(g_hwnd, TIMER_NEXT, 300, NULL);    /* time for the others to paint what was under our windows */
}

static void Go()
{
    if (s_Job == JOB_RECORD)
        StartRecording();
    else
        TakePicture();
}

static void Count()
{
    BOOL hint = s_Job == JOB_RECORD && s_Set.What == WHAT_SCREEN;
    s_CountLeft = s_Quiet ? 0 : s_Set.After ? (INT)s_Set.After : hint && s_Set.Made < 3 ? 3 : 0;
    if (!s_CountLeft)
    {
        Go();
        return;
    }
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(MonitorFromRect(&s_Area, MONITOR_DEFAULTTONEAREST), &mi);
    s_Bar.ReadColors();
    INT cx = hint ? 480 : 240, cy = hint ? 92 : 76;
    ShowBar(BAR_COUNT, cx, cy, (mi.rcWork.left + mi.rcWork.right - s_Bar.c.S(cx)) / 2, mi.rcWork.bottom - s_Bar.c.S(cy + 20));
    s_Step = STEP_COUNT;
    SetTimer(g_hwnd, TIMER_NEXT, 1000, NULL);
}

static void Begin(Job job)
{
    if (s_Job != JOB_NONE || s_Recorder)
        return;
    s_Job = job;
    s_Window = NULL;
    HMONITOR monitor = IsWindowVisible(g_hwnd) ? MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTONEAREST) : NULL;
    if (!monitor)
    {
        POINT pt;
        GetCursorPos(&pt);
        monitor = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    }
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(monitor, &mi);
    s_Area = mi.rcMonitor;
    s_Return = IsWindowVisible(g_hwnd) && job == JOB_RECORD;
    HideBar();
    ShowWindow(g_hwnd, SW_HIDE);
    Next(s_Set.What == WHAT_SCREEN ? STEP_COUNT : STEP_PICK);
}

static void OnNext()
{
    KillTimer(g_hwnd, TIMER_NEXT);
    switch (s_Step)
    {
        case STEP_PICK:
            s_Step = STEP_NONE;
            Pick_Start((What)s_Set.What);
            break;
        case STEP_COUNT:
            if (s_BarKind != BAR_COUNT)
            {
                Count();
                break;
            }
            if (--s_CountLeft > 0)
            {
                InvalidateRect(s_Bar.hwnd, NULL, FALSE);
                SetTimer(g_hwnd, TIMER_NEXT, 1000, NULL);
                break;
            }
            HideBar();
            Next(STEP_GO);
            break;
        case STEP_GO:
            s_Step = STEP_NONE;
            Go();
            break;
        default:
            break;
    }
}

static void OnPicked(BOOL picked)
{
    if (!picked)
    {
        s_Return = s_Return || s_Job == JOB_PICTURE;
        JobDone();
        return;
    }
    s_Area = g_Picked.Area;
    s_Window = g_Picked.Window;
    if (s_Job == JOB_RECORD && !s_Window)
    {
        s_Bar.c.ReadColors();
        ShowFrame(&s_Area);
    }
    Next(STEP_COUNT);
}

/* Also while it still counts down: then it doesn't even start */
static void ToggleRecording()
{
    if (s_Recorder)
        StopRecording();
    else if (s_Job == JOB_NONE)
        Begin(JOB_RECORD);
    else if (s_Step == STEP_COUNT || s_Step == STEP_GO)
    {
        KillTimer(g_hwnd, TIMER_NEXT);
        HideBar();
        ShowFrame(NULL);
        JobDone();
    }
}

static void ShowInFolder(const std::wstring &path)
{
    ShellExecuteW(NULL, NULL, L"explorer.exe", (L"/select,\"" + path + L"\"").c_str(), NULL, SW_SHOWNORMAL);
}

/***** Cisco's licence *****/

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
    wc.lpszClassName = L"PawSnapLicence";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, Str(IDS_LICENCE).c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                s_Main.c.S(640), s_Main.c.S(480), g_hwnd, NULL, g_hInstance, NULL);
    HWND edit = CreateWindowExW(0, L"EDIT", text.c_str(), WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY,
                                0, 0, 0, 0, hwnd, NULL, g_hInstance, NULL);
    SendMessageW(edit, WM_SETFONT, (WPARAM)s_Main.c.Font, 0);
    ShowWindow(hwnd, SW_SHOW);
}

static void GetCisco()
{
    if (s_CiscoPercent >= 0)
        return;
    s_CiscoText.clear();
    if (Cisco_IsHere())         /* was only switched off */
    {
        Cisco_SetOn(TRUE);
        s_CiscoHere = TRUE;
    }
    else if (Cisco_Fetch(g_hwnd))
        s_CiscoPercent = 0;
    SizeMain();
}

/***** what was pressed *****/

static void Press(INT id)
{
    switch (id)
    {
        case ID_SCREEN: case ID_WINDOW: case ID_PART:
            s_Set.What = id - ID_SCREEN;
            break;
        case ID_POINTER:
            s_Set.Pointer = !s_Set.Pointer;
            break;
        case ID_AFTER0:  s_Set.After = 0;  break;
        case ID_AFTER3:  s_Set.After = 3;  break;
        case ID_AFTER5:  s_Set.After = 5;  break;
        case ID_AFTER10: s_Set.After = 10; break;
        case ID_SOUND:
            s_Set.Sound = !s_Set.Sound;
            break;
        case ID_MIC:
            s_Set.Mic = !s_Set.Mic;
            break;
        case ID_SMOOTH:
            s_Set.Smooth = !s_Set.Smooth;
            break;
        case ID_MP4:
            s_Set.Mp4 = TRUE;
            if (!s_CiscoHere && Cisco_IsHere())
                GetCisco();
            SizeMain();
            break;
        case ID_WEBM:
            s_Set.Mp4 = FALSE;
            SizeMain();
            break;
        case ID_GET:
            s_Set.Mp4 = TRUE;
            GetCisco();
            break;
        case ID_LICENCE:
            ShowLicence();
            return;
        case ID_RECORD:
            Begin(JOB_RECORD);
            return;
        case ID_PICTURE:
            Begin(JOB_PICTURE);
            return;
        case ID_PAUSE:
            if (s_Recorder)
                s_Recorder->Pause(!s_Recorder->IsPaused());
            InvalidateRect(s_Bar.hwnd, NULL, FALSE);
            return;
        case ID_STOP:
            StopRecording();
            return;
        case ID_PLAY:
            ShellExecuteW(NULL, NULL, s_Made.c_str(), NULL, NULL, SW_SHOWNORMAL);
            HideBar();
            MaybeQuit();
            return;
        case ID_FOLDER:
            ShowInFolder(s_Made);
            HideBar();
            MaybeQuit();
            return;
    }
    WriteChoices();
    InvalidateRect(g_hwnd, NULL, FALSE);
}

/* TRUE: there is something to do, so the window isn't needed */
static BOOL Command(LPCWSTR line)
{
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(line, &argc);
    BOOL done = FALSE;
    std::wstring file;
    s_For = 0;
    for (int i = 1; argv && i < argc; i++)
    {
        LPCWSTR next = i + 1 < argc ? argv[i + 1] : L"";
        if (!lstrcmpiW(argv[i], L"/record"))
            ToggleRecording(), done = TRUE;
        else if (!lstrcmpiW(argv[i], L"/shot"))
            Begin(JOB_PICTURE), done = TRUE;
        else if (!lstrcmpiW(argv[i], L"/draw") && *next)
        {
            if (!Draw_OpenFile(next))
                MessageBoxW(NULL, Format(IDS_D_OPENFAIL, PathFindFileNameW(next)).c_str(), Str(IDS_SNAP).c_str(), MB_OK | MB_ICONINFORMATION);
            done = TRUE;
            i++;
        }
        else if (!lstrcmpiW(argv[i], L"/file") && *next)
        {
            WCHAR full[MAX_PATH];
            file = GetFullPathNameW(next, _countof(full), full, NULL) ? full : next;
            i++;
        }
        else if (!lstrcmpiW(argv[i], L"/for"))
            s_For = StrToIntW(next), i++;
        else if (!lstrcmpiW(argv[i], L"/mic"))
            s_Set.Mic = TRUE;
        else if (!lstrcmpiW(argv[i], L"/smooth"))
            s_Set.Smooth = TRUE;
        else if (!lstrcmpiW(argv[i], L"/quiet"))
            s_Quiet = TRUE;
        else if (!lstrcmpiW(argv[i], L"/part"))
        {
            INT at[4] = { };
            LPCWSTR p = next;
            for (INT k = 0; k < 4 && p; k++)
            {
                at[k] = StrToIntW(p);
                p = StrChrW(p, L',');
                p = p ? p + 1 : NULL;
            }
            SetRect(&s_Area, at[0], at[1], at[0] + at[2], at[1] + at[3]);
            i++;
        }
    }
    if (argv)
        LocalFree(argv);
    if (!file.empty() && s_Job == JOB_NONE && !s_Recorder)
    {
        s_File = file;
        s_Job = JOB_RECORD;
        s_Window = NULL;
        if (IsRectEmpty(&s_Area))
            SetRect(&s_Area, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
        StartRecording();
        s_File.clear();
        done = TRUE;
    }
    return done;
}

static void Repaint(CPanel &p, void (*draw)())
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(p.hwnd, &ps);
    if (p.c.hdc)
    {
        draw();
        p.c.Show(hdc);
    }
    EndPaint(p.hwnd, &ps);
}

static LRESULT CALLBACK BarProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    INT pressed;
    if (s_Bar.Handle(message, wParam, lParam, &pressed))
    {
        if (pressed)
            Press(pressed);
        return 0;
    }
    switch (message)
    {
        case WM_ERASEBKGND:
            return TRUE;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_PAINT:
            Repaint(s_Bar, DrawBar);
            return 0;
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
            if (s_BarKind == BAR_CARD)
            {
                HideBar();
                MaybeQuit();
            }
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static LRESULT CALLBACK FrameProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HBRUSH pink = CreateSolidBrush(RGB(255, 92, 170));
        FillRect(BeginPaint(hwnd, &ps), &ps.rcPaint, pink);
        EndPaint(hwnd, &ps);
        DeleteObject(pink);
        return 0;
    }
    return message == WM_ERASEBKGND ? TRUE : message == WM_NCHITTEST ? HTTRANSPARENT : DefWindowProcW(hwnd, message, wParam, lParam);
}

static LRESULT CALLBACK MainProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    INT pressed;
    if (s_Main.hwnd && s_Main.Handle(message, wParam, lParam, &pressed))
    {
        if (pressed)
            Press(pressed);
        return 0;
    }
    switch (message)
    {
        case WM_ERASEBKGND:
            return TRUE;
        case WM_PAINT:
            Repaint(s_Main, [] { LayoutMain(TRUE); });
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            s_Main.ReadColors();
            SizeMain();
            break;

        case WM_TIMER:
            if (wParam == TIMER_NEXT)
                OnNext();
            else if (wParam == TIMER_CARD)
            {
                if (s_Bar.Hot)
                    return 0;
                HideBar();
                MaybeQuit();
            }
            else if (wParam == TIMER_TICK && s_Recorder)
            {
                if (s_For && (DWORD)s_Recorder->Seconds() >= s_For)
                {
                    StopRecording();
                    return 0;
                }
                if (s_BarKind == BAR_RECORD)
                    InvalidateRect(s_Bar.hwnd, NULL, FALSE);
                static INT last;
                if (s_Recorder->Seconds() != last)
                    Tray(NIM_MODIFY);
                last = s_Recorder->Seconds();
            }
            return 0;

        case WM_TRAY:
            if (lParam == WM_LBUTTONUP || lParam == WM_RBUTTONUP)
                StopRecording();
            return 0;

        case WM_HOTKEY:
            ToggleRecording();
            return 0;

        case WM_PICKED:
            OnPicked((BOOL)wParam);
            return 0;

        case WM_RECORD_ENDED:
            StopRecording((INT)wParam);
            return 0;

        case WM_CLOSED_DRAW:
            MaybeQuit();
            return 0;

        case WM_CISCO_PROGRESS:
            s_CiscoPercent = (INT)wParam;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_CISCO_DONE:
            s_CiscoPercent = -1;
            if (wParam == CISCO_OK)
                Cisco_SetOn(TRUE);
            else
                s_CiscoText = Str(IDS_CISCO_ERROR + (UINT)wParam);
            s_CiscoHere = Cisco_IsHere() && Cisco_IsOn();
            SizeMain();
            return 0;

        case WM_COPYDATA:
        {
            const COPYDATASTRUCT *data = (const COPYDATASTRUCT *)lParam;
            LPCWSTR text = (LPCWSTR)data->lpData;
            if (data->cbData < sizeof(WCHAR) || text[data->cbData / sizeof(WCHAR) - 1])
                return FALSE;
            std::wstring line = text;
            ReplyMessage(TRUE);
            if (!Command(line.c_str()) && s_Job == JOB_NONE && !s_Recorder)
                ShowMain();
            return TRUE;
        }

        case WM_CLOSE:
            ShowWindow(hwnd, SW_HIDE);
            MaybeQuit();
            return 0;

        case WM_QUERYENDSESSION:
            return TRUE;
        case WM_ENDSESSION:
            if (wParam && s_Recorder)   /* shutting down: the video is made whole first */
            {
                s_Quiet = TRUE;
                StopRecording();
            }
            return 0;
    }
    if (s_TaskbarCreated && message == s_TaskbarCreated && s_Tray)
        Tray(NIM_ADD);
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int)
{
    g_hInstance = hInstance;
    HANDLE mutex = CreateMutexW(NULL, TRUE, L"Local\\PawSnapRunning");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        /* the other one may only just have started */
        for (INT i = 0; i < 50; i++, Sleep(100))
        {
            HWND other = FindWindowW(SNAP_CLASS, NULL);
            if (!other)
                continue;
            LPCWSTR line = GetCommandLineW();
            COPYDATASTRUCT data = { 1, (DWORD)((lstrlenW(line) + 1) * sizeof(WCHAR)), (PVOID)line };
            DWORD pid;
            GetWindowThreadProcessId(other, &pid);
            AllowSetForegroundWindow(pid);
            SendMessageW(other, WM_COPYDATA, 0, (LPARAM)&data);
            return 0;
        }
        return 1;
    }

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    InitCommonControls();
    av_log_set_level(AV_LOG_QUIET);
    ReadChoices();
    s_TaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc = { sizeof(wc), CS_DBLCLKS };
    wc.lpfnWndProc = MainProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_SNAP));
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = SNAP_CLASS;
    RegisterClassExW(&wc);
    g_hwnd = CreateWindowExW(0, SNAP_CLASS, Str(IDS_SNAP).c_str(), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                             CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, NULL, NULL, hInstance, NULL);
    if (!g_hwnd)
        return 1;
    s_Main.hwnd = g_hwnd;
    s_Main.ReadColors();

    wc.style = 0;
    wc.hIcon = NULL;
    wc.lpfnWndProc = BarProc;
    wc.lpszClassName = L"PawSnapBar";
    RegisterClassExW(&wc);
    s_Bar.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, wc.lpszClassName, NULL, WS_POPUP, 0, 0, 10, 10,
                                 NULL, NULL, hInstance, NULL);
    wc.lpfnWndProc = FrameProc;
    wc.lpszClassName = L"PawSnapFrame";
    RegisterClassExW(&wc);
    for (INT i = 0; i < 4; i++)
        s_Frame[i] = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, wc.lpszClassName, NULL,
                                     WS_POPUP, 0, 0, 1, 1, NULL, NULL, hInstance, NULL);

    RegisterHotKey(g_hwnd, HOTKEY_RECORD, MOD_WIN | MOD_SHIFT, 'R');    /* fails if the PawOS Kit has it: then that one asks us */
    s_CiscoHere = Cisco_IsHere() && Cisco_IsOn();
    if (!Command(GetCommandLineW()))
        ShowMain();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (s_Tray)
        Tray(NIM_DELETE);
    return 0;
}
