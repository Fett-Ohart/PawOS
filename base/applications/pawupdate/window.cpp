/*
 * PROJECT:     PawOS Updates
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window: what you would get, and nothing happens before you press a button
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Everything is done by the service. The window looks at its shared memory, and can be closed at any time.
 * How a PawOS window looks: media/pawos/STYLE.md. The picture for this one: "7-Update".
 */

#include "pawupdate.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <shlobj.h>
#include <stdlib.h>
#include <reactos/pawui.h>
#include <reactos/buildno.h>
#include "../pawkit/canvas.h"
#include "../pawkit/updateset.h"
#include "resource.h"

#define PAGE        L"https://github.com/Fett-Ohart/PawOS/releases"
#define CX_WINDOW   760             /* at 96 dpi */
#define CY_WINDOW   470
#define EDGE        28
#define SHOWN       4               /* parts that fit */
#define TIMER_LOOK  1

enum { HIT_NONE = -1, HIT_PART = 0, HIT_MAIN = 100, HIT_SECOND, HIT_THIRD, HIT_NEWS, HIT_WEEKLY, HIT_TAKEOFF };
enum { VIEW_IDLE, VIEW_LOOKING, VIEW_NEWEST, VIEW_FOUND, VIEW_GETTING, VIEW_READY, VIEW_ARMED, VIEW_TRYING, VIEW_OFF };

static HINSTANCE s_hInstance;
static HWND s_hwnd;
static BOOL s_Quiet;
static CCanvas s_Canvas;
static PAWUI s_Ui;
static CPic s_Big, s_BackupPic, s_PartPics[4];
static const struct { const char *Name; INT Icon; } s_Icons[4] =
    { { "chip", IDI_CHIP }, { "shield", IDI_GUARD }, { "brush", IDI_BRUSH }, { "", IDI_APP } };

static const PU_SHARED *s_Shared;
static PU_SHARED s_Now;             /* a copy that doesn't change while it is drawn */
static BOOL s_NoService;
static INT s_View;
static DWORD s_Armed;
static WCHAR s_Failed[24], s_Installed[24];
static INT s_LookedFor;             /* 0: not asked, 1: asked, 2: got an answer */
static UINT s_Ticks;

static struct { INT Id; RECT Rc; } s_Hits[16];
static INT s_cHits, s_Hot = HIT_NONE, s_Focus = HIT_NONE, s_Down = HIT_NONE;

struct CStr
{
    WCHAR Text[500];
    CStr(UINT id, ...)
    {
        WCHAR format[500];
        va_list args;
        if (!LoadStringW(s_hInstance, id, format, _countof(format)))
            format[0] = 0;
        va_start(args, id);
        StringCchVPrintfW(Text, _countof(Text), format, args);
        va_end(args);
    }
    operator LPCWSTR() const { return Text; }
};

struct CWide
{
    WCHAR Text[300];
    CWide(const char *utf8)
    {
        if (!MultiByteToWideChar(CP_UTF8, 0, utf8, -1, Text, _countof(Text)))
            Text[0] = 0;
        Text[_countof(Text) - 1] = 0;
    }
    operator LPCWSTR() const { return Text; }
};

struct CSize
{
    WCHAR Text[40];
    CSize(ULONGLONG bytes) { StrFormatByteSizeW(bytes, Text, _countof(Text)); }
    operator LPCWSTR() const { return Text; }
};

/***** the service *****/

BOOL Ask(DWORD what)
{
    SC_HANDLE manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    SC_HANDLE service = manager ? OpenServiceW(manager, SERVICE_NAME, SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_USER_DEFINED_CONTROL) : NULL;
    SERVICE_STATUS status = { 0 };
    BOOL good = FALSE;

    if (service)
    {
        for (INT i = 0; i < 40 && QueryServiceStatus(service, &status) && status.dwCurrentState != SERVICE_RUNNING; i++)
        {
            if (status.dwCurrentState == SERVICE_STOPPED && !StartServiceW(service, 0, NULL) &&
                GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
            {
                break;
            }
            Sleep(250);
        }
        good = ControlService(service, what, &status);
        CloseServiceHandle(service);
    }
    if (manager)
        CloseServiceHandle(manager);
    s_NoService = !good;
    return good;
}

static void ReadShared()
{
    if (!s_Shared)
    {
        HANDLE section = OpenFileMappingW(FILE_MAP_READ, FALSE, PU_SHARED_NAME);
        if (section)
        {
            s_Shared = (const PU_SHARED *)MapViewOfFile(section, FILE_MAP_READ, 0, 0, sizeof(PU_SHARED));
            CloseHandle(section);
        }
    }
    for (INT i = 0; s_Shared && i < 100; i++)
    {
        LONG before = s_Shared->Change;
        MemoryBarrier();
        if (!(before & 1))
        {
            s_Now = *s_Shared;
            MemoryBarrier();
            if (s_Shared->Change == before)
                break;
        }
        Sleep(0);
    }
    s_Now.Note.PartCount = min(s_Now.Note.PartCount, PU_MAX_PARTS);
    s_Now.News[sizeof(s_Now.News) - 1] = 0;
    s_Armed = ReadNumberValue(L"Armed", 0);
    ReadText(L"Failed", s_Failed, _countof(s_Failed));
    ReadText(L"Installed", s_Installed, _countof(s_Installed));

    switch (s_Armed == 2 ? -1 : s_Now.State)
    {
        case -1:            s_View = VIEW_OFF; break;
        case PS_LOOKING:    s_View = VIEW_LOOKING; break;
        case PS_NOTHING:    s_View = VIEW_NEWEST; break;
        case PS_FOUND:      s_View = VIEW_FOUND; break;
        case PS_GETTING:    s_View = VIEW_GETTING; break;
        case PS_READY:      s_View = s_Armed == 1 ? VIEW_ARMED : VIEW_READY; break;
        case PS_TRYING:     s_View = VIEW_TRYING; break;
        default:            s_View = VIEW_IDLE;
    }
}

/***** parts *****/

static BOOL IsOn(UINT part)
{
    PU_ENTRY entry = { 0 };
    entry.Part = (uint8_t)part;
    return s_Now.PartFiles[part] && IsWanted(&s_Now.Note, &entry);
}

static UINT Picked(ULONGLONG *bytes)
{
    UINT count = 0;
    *bytes = 0;
    for (UINT i = 0; i < s_Now.Note.PartCount; i++)
    {
        if (!IsOn(i))
            continue;
        count++;
        *bytes += s_Now.PartBytes[i];
    }
    return count;
}

/* "Off" in the registry: the parts that are off, also the ones that would have been off anyway */
static void Turn(UINT part)
{
    WCHAR off[600] = L"";
    for (UINT i = 0; i < s_Now.Note.PartCount; i++)
    {
        PU_ENTRY entry = { 0 };
        entry.Part = (uint8_t)i;
        if (IsWanted(&s_Now.Note, &entry) != (i == part) || s_Now.Note.Parts[i].Ask == PU_ALWAYS)
            continue;
        if (off[0])
            StringCchCatW(off, _countof(off), L" ");
        StringCchCatW(off, _countof(off), CWide(s_Now.Note.Parts[i].Id));
    }
    WriteText(L"Off", off);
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

static UINT State(INT id)
{
    return (s_Hot == id ? PAWUI_HOT : 0) | (s_Hot == id && s_Down == id ? PAWUI_PRESSED : 0) | (s_Focus == id ? PAWUI_FOCUS : 0);
}

/* As wide as its words. Returns where the next one goes. */
static INT Button(INT id, INT x, INT y, LPCWSTR text, UINT kind, BOOL on = TRUE)
{
    INT width = MulDiv(s_Canvas.Width(s_Ui.Bold, text), 96, s_Canvas.Dpi) + 36;
    RECT rc = Box(x, y, width, 34);
    PawUi_Button(&s_Ui, s_Canvas.hdc, &rc, text, kind, on ? State(id) : PAWUI_DISABLED);
    if (on)
        Hit(id, rc);
    return x + width + 10;
}

static void Heading(INT y, UINT id)
{
    RECT rc = Box(EDGE, y, CX_WINDOW - 2 * EDGE, 22);
    PawUi_Heading(&s_Ui, s_Canvas.hdc, &rc, CStr(id));
}

static void Words(INT x, INT y, INT width, LPCWSTR name, LPCWSTR about)
{
    s_Canvas.Text(s_Ui.Bold, s_Ui.Text, name, Box(x, y, width, 20));
    s_Canvas.Text(s_Ui.Font, s_Ui.Dim, about, Box(x, y + 20, width, 20));
}

static void Switch(INT id, INT y, BOOL on, BOOL can = TRUE)
{
    RECT rc = Box(CX_WINDOW - EDGE - 40, y + 10, 40, 22);
    PawUi_Switch(&s_Ui, s_Canvas.hdc, &rc, (on ? PAWUI_CHOSEN : 0) | (can ? State(id) : PAWUI_DISABLED));
    if (can)
        Hit(id, rc);
}

static void ThinLine(INT y)
{
    RECT rc = Box(EDGE, y, CX_WINDOW - 2 * EDGE, 1);
    rc.bottom = rc.top + 1;
    HBRUSH brush = CreateSolidBrush(PawUi_Mix(s_Ui.Face, s_Ui.Line, 128));
    FillRect(s_Canvas.hdc, &rc, brush);
    DeleteObject(brush);
}

static INT DrawParts(INT y)
{
    Heading(y, IDS_PARTS);
    y += 28;
    for (UINT i = 0; i < s_Now.Note.PartCount && i < SHOWN; i++)
    {
        const PU_PART &part = s_Now.Note.Parts[i];
        UINT pic = 0;
        while (pic < 3 && strcmp(s_Icons[pic].Name, part.Icon))
            pic++;
        s_Canvas.Picture(s_PartPics[pic], s_Canvas.S(EDGE + 4), s_Canvas.S(y + 6));
        Words(EDGE + 50, y + 2, 470, CWide(part.Title), CWide(part.About));
        s_Canvas.Text(s_Ui.Font, s_Ui.Text, s_Now.PartFiles[i] ? (LPCWSTR)CSize(s_Now.PartBytes[i]) : (LPCWSTR)CStr(IDS_NONE),
                      Box(CX_WINDOW - EDGE - 190, y + 10, s_Now.PartFiles[i] ? 136 : 190, 22), DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
        if (s_Now.PartFiles[i])
            Switch(HIT_PART + i, y, IsOn(i), s_View == VIEW_FOUND && part.Ask != PU_ALWAYS);
        y += 46;
        ThinLine(y - 1);
    }
    return y;
}

static void DrawBackup(INT y)
{
    s_Canvas.Picture(s_BackupPic, s_Canvas.S(EDGE + 4), s_Canvas.S(y + 4));
    s_Canvas.Text(s_Ui.Bold, s_Ui.Accent, CStr(IDS_BACKUP), Box(EDGE + 50, y, 500, 20));
    s_Canvas.Text(s_Ui.Font, s_Ui.Dim, CStr(IDS_BACKUP_SUB), Box(EDGE + 50, y + 20, 500, 20));
}

static BOOL WhenText(HKEY root, LPCWSTR key, LPCWSTR name, BOOL time, LPWSTR text, INT size)
{
    FILETIME utc, local;
    SYSTEMTIME st;
    DWORD bytes = sizeof(utc);
    WCHAR clock[40];
    if (SHGetValueW(root, key, name, NULL, &utc, &bytes) || bytes != sizeof(utc) || !FileTimeToLocalFileTime(&utc, &local) ||
        !FileTimeToSystemTime(&local, &st) || !GetDateFormatW(LOCALE_USER_DEFAULT, 0, &st, L"MMMM d", text, size))
    {
        return FALSE;
    }
    if (time && GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &st, NULL, clock, _countof(clock)))
    {
        StringCchCatW(text, size, L", ");
        StringCchCatW(text, size, clock);
    }
    return TRUE;
}

/* When there is nothing to install */
static void DrawQuiet(INT y)
{
    WCHAR when[80];
    if (s_Installed[0])
    {
        Heading(y, IDS_LAST);
        s_Canvas.Picture(s_BackupPic, s_Canvas.S(EDGE + 4), s_Canvas.S(y + 34));
        Words(EDGE + 50, y + 30, 400, CStr(IDS_LAST_NAME, s_Installed),
              WhenText(HKEY_LOCAL_MACHINE, PU_KEY_NAME, L"InstalledAt", TRUE, when, _countof(when)) ? CStr(IDS_LAST_SUB, when) : CStr(IDS_LAST_NODATE));
        if (s_View != VIEW_OFF && s_View != VIEW_LOOKING)
        {
            CStr text(IDS_TAKEOFF);
            INT width = MulDiv(s_Canvas.Width(s_Ui.Bold, text), 96, s_Canvas.Dpi) + 36;
            Button(HIT_TAKEOFF, CX_WINDOW - EDGE - width, y + 32, text, PAWUI_PLAIN);
        }
        y += 94;
    }
    Heading(y, IDS_HOW);
    Words(EDGE + 50, y + 30, 560, CStr(IDS_WEEKLY), CStr(IDS_WEEKLY_SUB));
    s_Canvas.Picture(s_PartPics[3], s_Canvas.S(EDGE + 4), s_Canvas.S(y + 34));
    Switch(HIT_WEEKLY, y + 28, Update_IsWeekly());
    y += 76;
    if (WhenText(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Rune Paw\\PawOS\\Lists", L"Refreshed", TRUE, when, _countof(when)))
    {
        ThinLine(y);
        s_Canvas.Picture(s_PartPics[1], s_Canvas.S(EDGE + 4), s_Canvas.S(y + 10));
        Words(EDGE + 50, y + 6, 560, CStr(IDS_LISTS), CStr(IDS_LISTS_SUB, when));
    }
}

static void Draw()
{
    const INT bottom = CY_WINDOW - 54;
    CCanvas &c = s_Canvas;
    CWide next(s_Now.Note.Version);
    WCHAR head[500], sub[500];
    COLORREF color = s_Ui.Dim;
    ULONGLONG bytes;
    UINT count = Picked(&bytes);
    INT x = EDGE;

    s_cHits = 0;
    c.Clear();
    c.Picture(s_Big, c.S(EDGE), c.S(16));

    switch (s_View)
    {
        case VIEW_FOUND:
            /* what is there, not what is picked: the heading shouldn't jump with every switch */
            count = 0;
            for (UINT i = 0; i < s_Now.Note.PartCount; i++)
                count += s_Now.PartFiles[i] != 0;
            StringCchCopyW(head, _countof(head), count == 1 ? CStr(IDS_HEAD_ONE) : CStr(IDS_HEAD_FOUND, count));
            StringCchCopyW(sub, _countof(sub), CStr(s_Now.CanInstall ? IDS_SUB_FOUND : IDS_CANT));
            count = Picked(&bytes);
            break;
        case VIEW_NEWEST:
            StringCchCopyW(head, _countof(head), CStr(IDS_HEAD_NEWEST));
            StringCchCopyW(sub, _countof(sub), CStr(IDS_SUB_NEWEST, TEXT(PAWOS_VERSION_STR)));
            break;
        case VIEW_LOOKING:
            StringCchCopyW(head, _countof(head), CStr(IDS_HEAD_LOOKING));
            StringCchCopyW(sub, _countof(sub), CStr(IDS_SUB_LOOKING));
            break;
        case VIEW_GETTING:
            StringCchCopyW(head, _countof(head), CStr(IDS_HEAD_GETTING, next.Text));
            StringCchCopyW(sub, _countof(sub), CStr(IDS_SUB_GETTING));
            break;
        case VIEW_READY:
            StringCchCopyW(head, _countof(head), CStr(IDS_HEAD_READY, next.Text));
            StringCchCopyW(sub, _countof(sub), CStr(IDS_SUB_READY));
            break;
        case VIEW_ARMED:
            StringCchCopyW(head, _countof(head), CStr(IDS_HEAD_ARMED, next.Text));
            StringCchCopyW(sub, _countof(sub), CStr(IDS_SUB_ARMED));
            break;
        case VIEW_TRYING:
            StringCchCopyW(head, _countof(head), CStr(IDS_HEAD_TRYING, TEXT(PAWOS_VERSION_STR)));
            StringCchCopyW(sub, _countof(sub), CStr(IDS_SUB_TRYING));
            break;
        case VIEW_OFF:
            StringCchCopyW(head, _countof(head), CStr(IDS_HEAD_OFF, s_Installed));
            StringCchCopyW(sub, _countof(sub), CStr(IDS_SUB_OFF));
            break;
        default:
            StringCchCopyW(head, _countof(head), CStr(IDS_HEAD_IDLE, TEXT(PAWOS_VERSION_STR)));
            StringCchCopyW(sub, _countof(sub), CStr(IDS_SUB_IDLE));
    }
    if (s_View != VIEW_LOOKING && s_View != VIEW_GETTING && s_View != VIEW_ARMED && s_View != VIEW_OFF)
    {
        color = s_Ui.Danger;
        if (s_NoService)
            StringCchCopyW(sub, _countof(sub), CStr(IDS_NOSERVICE));
        else if (s_Now.Error)
            StringCchCopyW(sub, _countof(sub), CStr(IDS_ERROR + s_Now.Error));
        /* Somebody who is being offered a newer one has no use for old news */
        else if (s_Failed[0] && ((s_View != VIEW_FOUND && s_View != VIEW_READY) || !lstrcmpW(s_Failed, next.Text)))
            StringCchCopyW(sub, _countof(sub), CStr(IDS_FAILED, s_Failed));
        else
            color = s_Ui.Dim;
        /* The color alone wouldn't be readable in every look */
        if (color == s_Ui.Danger)
            color = s_Ui.Text;
    }
    c.Text(s_Ui.Title, s_Ui.Text, head, Box(EDGE + 82, 20, CX_WINDOW - 2 * EDGE - 82, 30));
    c.Text(s_Ui.Font, color, sub, Box(EDGE + 82, 50, CX_WINDOW - 2 * EDGE - 82, 22));

    if (s_View == VIEW_FOUND || s_View == VIEW_GETTING || s_View == VIEW_READY || s_View == VIEW_ARMED)
    {
        INT y = DrawParts(94);
        DrawBackup(y + 14);
        if (s_Now.News[0])
        {
            CStr text(IDS_READMORE);
            INT width = MulDiv(c.Width(s_Ui.Bold, text), 96, c.Dpi) + 36;
            Button(HIT_NEWS, CX_WINDOW - EDGE - width, y + 18, text, PAWUI_PLAIN);
        }
    }
    else
        DrawQuiet(100);

    switch (s_View)
    {
        case VIEW_IDLE:
        case VIEW_NEWEST:
            x = Button(HIT_MAIN, x, bottom, CStr(IDS_LOOK), PAWUI_DO);
            if (s_Now.CanInstall)
                Button(HIT_SECOND, x, bottom, CStr(IDS_FOLDER), PAWUI_PLAIN);
            break;
        case VIEW_FOUND:
            if (!s_Now.CanInstall)
            {
                Button(HIT_MAIN, x, bottom, CStr(IDS_GETIT), PAWUI_DO);
                break;
            }
            x = Button(HIT_MAIN, x, bottom, count == 1 ? CStr(IDS_INSTALL_ONE) : count ? CStr(IDS_INSTALL, count) : CStr(IDS_NOTHING_PICKED), PAWUI_DO, count != 0);
            x = Button(HIT_SECOND, x, bottom, CStr(IDS_TONIGHT), PAWUI_PLAIN, count != 0);
            Button(HIT_THIRD, x, bottom, CStr(IDS_LATER), PAWUI_PLAIN);
            if (count)
                c.Text(s_Ui.Font, s_Ui.Dim, CStr(IDS_TIME), Box(CX_WINDOW - EDGE - 180, bottom + 6, 180, 22), DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
            break;
        case VIEW_GETTING:
        {
            RECT bar = Box(EDGE + 90, bottom + 14, CX_WINDOW - 2 * EDGE - 90 - 170, 6);
            Button(HIT_MAIN, x, bottom, CStr(IDS_STOP), PAWUI_PLAIN);
            PawUi_Bar(&s_Ui, c.hdc, &bar, s_Now.Total ? (INT)(s_Now.Done * 1000 / s_Now.Total) : 0, s_Ui.Accent);
            c.Text(s_Ui.Font, s_Ui.Text, CStr(IDS_PROGRESS, CSize(s_Now.Done).Text, CSize(s_Now.Total).Text),
                   Box(CX_WINDOW - EDGE - 160, bottom + 6, 160, 22), DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
            break;
        }
        case VIEW_READY:
            x = Button(HIT_MAIN, x, bottom, CStr(IDS_RESTART), PAWUI_DO);
            Button(HIT_SECOND, x, bottom, CStr(IDS_ATSHUTDOWN), PAWUI_PLAIN);
            break;
        case VIEW_ARMED:
        case VIEW_OFF:
            x = Button(HIT_MAIN, x, bottom, CStr(IDS_RESTART), PAWUI_DO);
            Button(HIT_SECOND, x, bottom, CStr(IDS_DONT), PAWUI_PLAIN);
            break;
    }
}

static void LoadPic(CPic &pic, INT id, INT size)
{
    HICON hIcon = (HICON)LoadImageW(s_hInstance, MAKEINTRESOURCEW(id), IMAGE_ICON, 128, 128, 0);
    if (hIcon)
    {
        pic.FromIcon(hIcon, s_Canvas.S(size));
        DestroyIcon(hIcon);
    }
}

static void Look(HWND hwnd, BOOL first)
{
    const DWORD style = GetWindowLongW(hwnd, GWL_STYLE);
    RECT work, rc = { 0, 0, 0, 0 };

    PawUi_Load(&s_Ui, hwnd);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    AdjustWindowRect(&rc, style, FALSE);
    /* Large letters on a small screen: as large as there is room */
    s_Ui.Dpi = max(72, min(s_Ui.Dpi, min(MulDiv(work.right - work.left - (rc.right - rc.left), 96, CX_WINDOW),
                                       MulDiv(work.bottom - work.top - (rc.bottom - rc.top), 96, CY_WINDOW))));
    s_Canvas.Dpi = s_Ui.Dpi;
    INT width = rc.right - rc.left + s_Canvas.S(CX_WINDOW), height = rc.bottom - rc.top + s_Canvas.S(CY_WINDOW);
    SetWindowPos(hwnd, NULL, max(work.left, (work.left + work.right - width) / 2), max(work.top, (work.top + work.bottom - height) / 2),
                 width, height, SWP_NOZORDER | SWP_NOACTIVATE | (first ? 0 : SWP_NOMOVE));
    s_Canvas.Plain(s_Canvas.S(CX_WINDOW), s_Canvas.S(CY_WINDOW), s_Ui.Face);
    LoadPic(s_Big, IDI_UPDATE, 62);
    LoadPic(s_BackupPic, IDI_BACKUP, 34);
    for (UINT i = 0; i < _countof(s_Icons); i++)
        LoadPic(s_PartPics[i], s_Icons[i].Icon, 34);
}

/***** pressing *****/

static INT_PTR CALLBACK NewsProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM)
{
    if (message == WM_INITDIALOG)
    {
        static WCHAR news[sizeof(s_Now.News)], lines[2 * sizeof(s_Now.News)];
        INT length = 0;
        MultiByteToWideChar(CP_UTF8, 0, s_Now.News, -1, news, _countof(news));
        news[_countof(news) - 1] = 0;
        for (LPCWSTR p = news; *p; p++)
        {
            if (*p == L'\n')
                lines[length++] = L'\r';
            lines[length++] = *p;
        }
        lines[length] = 0;
        SetDlgItemTextW(hwnd, IDC_NEWS, lines);
        SetFocus(GetDlgItem(hwnd, IDCANCEL));
        return FALSE;
    }
    if (message == WM_COMMAND && LOWORD(wParam) == IDCANCEL)
        EndDialog(hwnd, 0);
    return message == WM_COMMAND;
}

static void SetMine(LPCWSTR name, DWORD value)
{
    SHSetValueW(HKEY_CURRENT_USER, UPDATE_KEY, name, REG_DWORD, &value, sizeof(value));
}

/* The user pressed a button that says so. Programs with unsaved things ask, and can stop it. */
static void Restart()
{
    HANDLE token;
    TOKEN_PRIVILEGES privileges = { 1 };
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token))
    {
        privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        if (LookupPrivilegeValueW(NULL, SE_SHUTDOWN_NAME, &privileges.Privileges[0].Luid))
            AdjustTokenPrivileges(token, FALSE, &privileges, 0, NULL, NULL);
        CloseHandle(token);
    }
    ExitWindowsEx(EWX_REBOOT, 0);
}

static void AskLook()
{
    s_LookedFor = Ask(ASK_LOOK) ? 1 : 0;
}

static BOOL PickFolder(LPWSTR folder)
{
    CStr title(IDS_FOLDER_ASK);
    BROWSEINFOW info = { s_hwnd, NULL, NULL, title, BIF_RETURNONLYFSDIRS };
    LPITEMIDLIST list = SHBrowseForFolderW(&info);
    BOOL good = list && SHGetPathFromIDListW(list, folder);
    CoTaskMemFree(list);
    if (good)
        PathRemoveBackslashW(folder);
    return good;
}

static void Press(INT id)
{
    if (id >= HIT_PART && id < HIT_PART + SHOWN)
        Turn(id - HIT_PART);
    else if (id == HIT_WEEKLY)
        SetMine(L"Weekly", !Update_IsWeekly());
    else if (id == HIT_NEWS)
        DialogBoxParamW(s_hInstance, MAKEINTRESOURCEW(IDD_NEWS), s_hwnd, NewsProc, 0);
    else if (id == HIT_TAKEOFF)
    {
        INT answer = MessageBoxW(s_hwnd, CStr(IDS_TAKEOFF_ASK, s_Installed), CStr(IDS_TITLE), MB_YESNOCANCEL | MB_ICONQUESTION);
        if (answer != IDCANCEL)
            WriteNumberValue(L"Armed", 2);
        if (answer == IDYES)
            Restart();
    }
    else switch (s_View)
    {
        case VIEW_IDLE:
        case VIEW_NEWEST:
            if (id == HIT_SECOND)
            {
                WCHAR folder[MAX_PATH];
                if (!PickFolder(folder))
                    break;
                WriteText(L"From", folder);
            }
            else
                WriteText(L"From", NULL);
            AskLook();
            break;
        case VIEW_FOUND:
            if (!s_Now.CanInstall)
            {
                if ((INT_PTR)ShellExecuteW(s_hwnd, NULL, PAGE, NULL, NULL, SW_SHOWNORMAL) <= 32)
                    MessageBoxW(s_hwnd, CStr(IDS_NOBROWSER, PAGE), CStr(IDS_TITLE), MB_ICONINFORMATION);
                break;
            }
            if (id == HIT_THIRD)
            {
                SetMine(L"Remind", Update_Hour() + UPDATE_HOURS);
                DestroyWindow(s_hwnd);
                return;
            }
            WriteNumberValue(L"ArmWhenReady", id == HIT_SECOND);
            Ask(ASK_GET);
            break;
        case VIEW_GETTING:
            Ask(ASK_STOP);
            break;
        case VIEW_READY:
            WriteNumberValue(L"Armed", 1);
            if (id == HIT_MAIN)
                Restart();
            break;
        case VIEW_ARMED:
        case VIEW_OFF:
            if (id == HIT_MAIN)
                Restart();
            else
                WriteNumberValue(L"Armed", 0);
            break;
    }
    ReadShared();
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

static void Key(WPARAM key)
{
    INT at = -1, main = -1;
    for (INT i = 0; i < s_cHits; i++)
    {
        if (s_Hits[i].Id == s_Focus)
            at = i;
        if (s_Hits[i].Id == HIT_MAIN)
            main = i;
    }
    if (key == VK_TAB && s_cHits)
        s_Focus = s_Hits[at < 0 ? (GetKeyState(VK_SHIFT) < 0 ? s_cHits - 1 : 0) : (at + (GetKeyState(VK_SHIFT) < 0 ? s_cHits - 1 : 1)) % s_cHits].Id;
    else if ((key == VK_RETURN || key == VK_SPACE) && at >= 0)
    {
        Press(s_Focus);
        return;
    }
    /* Enter is the filled button, as everywhere. But no restart just because somebody was typing. */
    else if (key == VK_RETURN && main >= 0 && (s_View == VIEW_IDLE || s_View == VIEW_NEWEST || s_View == VIEW_FOUND))
    {
        Press(HIT_MAIN);
        return;
    }
    else if (key == VK_ESCAPE)
    {
        DestroyWindow(s_hwnd);
        return;
    }
    InvalidateRect(s_hwnd, NULL, FALSE);
}

/* /quiet: nobody sees anything unless there is something to say */
static void Quiet()
{
    DWORD remind = 0, size = sizeof(remind);
    if (s_LookedFor == 1 || s_View == VIEW_LOOKING || s_View == VIEW_GETTING || s_View == VIEW_TRYING)
        return;
    SHGetValueW(HKEY_CURRENT_USER, UPDATE_KEY, L"Remind", NULL, &remind, &size);
    /* nor for a version that was here already and didn't work out */
    if ((s_View != VIEW_FOUND && s_View != VIEW_READY) || s_Now.Error || remind > Update_Hour() ||
        (s_Failed[0] && !lstrcmpW(s_Failed, CWide(s_Now.Note.Version).Text)))
    {
        DestroyWindow(s_hwnd);
        return;
    }
    s_Quiet = FALSE;
    ShowWindow(s_hwnd, SW_SHOWNOACTIVATE);      /* not into somebody's typing. The taskbar has it */
    FLASHWINFO flash = { sizeof(flash), s_hwnd, FLASHW_TRAY, 3, 0 };
    FlashWindowEx(&flash);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
        case WM_CREATE:
            s_hwnd = hwnd;
            Look(hwnd, TRUE);
            ReadShared();
            SetTimer(hwnd, TIMER_LOOK, 500, NULL);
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
            ReadShared();
            /* It got an answer: the kit doesn't have to look again for a week */
            if (s_LookedFor == 1 && s_Now.State != PS_LOOKING && ++s_Ticks > 3 && (s_Now.State == PS_NOTHING || s_Now.State == PS_FOUND || s_Now.Error || s_Ticks > 1200))
            {
                s_LookedFor = 2;
                s_Ticks = 0;
                if (!s_Now.Error)
                    SetMine(L"Asked", Update_Hour());
            }
            if (s_Quiet)
                Quiet();
            else
            {
                /* the service stays as long as the window does */
                static UINT s_Beat;
                if (++s_Beat % 120 == 0)
                    Ask(ASK_STAY);
                InvalidateRect(hwnd, NULL, FALSE);
            }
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

        case WM_KEYDOWN:
            Key(wParam);
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            Look(hwnd, FALSE);
            InvalidateRect(hwnd, NULL, FALSE);
            break;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

int Window_Run(HINSTANCE hInstance, int show, BOOL quiet)
{
    static const WCHAR Class[] = L"PawOSUpdate";
    WNDCLASSEXW wc = { sizeof(wc) };
    MSG msg;

    s_hInstance = hInstance;
    s_Quiet = quiet;
    HWND other = FindWindowW(Class, NULL);
    if (other)
    {
        if (!quiet)
        {
            ShowWindow(other, SW_SHOWNORMAL);
            SetForegroundWindow(other);
        }
        return 0;
    }
    if (quiet && !Update_IsWeekly())
        return 0;
    InitCommonControls();
    CoInitialize(NULL);
    if (quiet)
        WriteText(L"From", NULL);       /* the weekly look is for the internet */

    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_UPDATE));
    wc.hIconSm = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_UPDATE), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wc.lpszClassName = Class;
    RegisterClassExW(&wc);

    /* It has to be there before its memory can be read. A window that only gets opened looks at nothing by itself. */
    Ask(ASK_STAY);
    HWND hwnd = CreateWindowExW(0, Class, CStr(IDS_TITLE), WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                CW_USEDEFAULT, CW_USEDEFAULT, 400, 300, NULL, NULL, hInstance, NULL);
    if (!hwnd)
        return 1;
    if (quiet)
        AskLook();
    else
        ShowWindow(hwnd, show);
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

/* For test PCs: no window, no questions. The PC still doesn't restart by itself. */
int From_Run(LPCWSTR folder)
{
    WCHAR path[MAX_PATH];
    INT i, idle = 0;

    StringCchCopyW(path, _countof(path), folder);
    PathUnquoteSpacesW(path);
    PathRemoveBackslashW(path);
    WriteText(L"From", path);
    if (!Ask(ASK_LOOK))
        return PE_BROKEN;
    /* PS_FOUND can be from before, so look only after the service has had time to begin */
    for (i = 0; i < 2 * 3600; i++)
    {
        Sleep(500);
        ReadShared();
        if (s_Now.State == PS_LOOKING || s_Now.State == PS_TRYING || ++idle < 4)
            continue;
        break;
    }
    if (s_Now.Error || s_Now.State != PS_FOUND)
        return s_Now.Error ? s_Now.Error : PE_SAME;
    if (!s_Now.CanInstall)
        return PE_BROKEN;
    WriteNumberValue(L"ArmWhenReady", 1);
    if (!Ask(ASK_GET))
        return PE_BROKEN;
    for (i = 0, idle = 0; i < 2 * 3600; i++)
    {
        Sleep(500);
        ReadShared();
        if (s_Now.State == PS_READY && s_Armed == 1)
            return PE_NONE;
        if (s_Now.State == PS_FOUND && s_Now.Error)
            return s_Now.Error;
        if (s_Now.State != PS_GETTING && ++idle > 20)
            break;
    }
    return PE_BROKEN;
}
