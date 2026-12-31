/*
 * PROJECT:     Test this PC
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window, and the list of checks
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Every check runs in a process of its own ("pawtest /check 3 FILE"). One that crashes or hangs is
 * stopped and noted, and the next one starts. If the whole PC freezes, the file still says at which check.
 */

#include "pawtest.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <reactos/pawui.h>

const CHECK g_Checks[] =
{
    { L"This PC", CheckPc, FALSE, 20 },
    { L"Screen", CheckScreen, FALSE, 20 },
    { L"Drives", CheckDrives, FALSE, 60 },
    { L"Drivers", CheckDrivers, FALSE, 30 },
    { L"Parts", CheckParts, FALSE, 60 },
    { L"Graphics cards", CheckCards, FALSE, 30 },
    { L"Mouse and keyboard", CheckInput, FALSE, 30 },
    { L"USB", CheckUsb, FALSE, 60 },
    { L"Sound devices", CheckSound, FALSE, 30 },
    { L"Network", CheckNetwork, FALSE, 60 },
    { L"Battery", CheckBattery, FALSE, 20 },
    { L"Firmware tables", CheckTables, FALSE, 60 },
    { L"Start log", CheckStartLog, FALSE, 120 },

    { L"Sound, the old way", CheckBeepOld, TRUE, 15 },
    { L"Sound, the new way", CheckBeepNew, TRUE, 15 },
    { L"Microphone", CheckMicrophone, TRUE, 15 },
    { L"Controller", CheckPad, TRUE, 25 },
};
const int g_CheckCount = _countof(g_Checks);

#define FIRST_BY_HAND   13
#define ROWS_BY_HAND    6       /* the four above and two questions */
C_ASSERT(_countof(g_Checks) == FIRST_BY_HAND + 4);

/* WRITING THE FILE ***********************************************************/

static HANDLE g_hOut = INVALID_HANDLE_VALUE;
static DWORD g_Flushed;

void
OutOpen(HANDLE hFile)
{
    g_hOut = hFile;
}

static void
Write(const char *Text, size_t Length)
{
    DWORD Written;

    SetFilePointer(g_hOut, 0, NULL, FILE_END);  /* the window and its child take turns writing */
    WriteFile(g_hOut, Text, (DWORD)Length, &Written, NULL);
    /* Not after every line, that would take minutes on a USB stick */
    if (GetTickCount() - g_Flushed > 250)
    {
        FlushFileBuffers(g_hOut);
        g_Flushed = GetTickCount();
    }
}

static void
WriteHidden(char *Line, size_t Size)
{
    HideLine(Line, Size - 2);
    strcat(Line, "\r\n");
    Write(Line, strlen(Line));
}

void
Out(PCWSTR Format, ...)
{
    WCHAR Text[2048];
    char Line[8192];
    va_list Args;

    va_start(Args, Format);
    _vsnwprintf(Text, _countof(Text) - 1, Format, Args);
    va_end(Args);
    Text[_countof(Text) - 1] = 0;
    Line[0] = 0;
    WideCharToMultiByte(CP_UTF8, 0, Text, -1, Line, sizeof(Line) - 64, NULL, NULL);
    WriteHidden(Line, sizeof(Line));
}

void
OutText(PCSTR Text, int Length)
{
    char Line[2048];
    int i, n = 0;

    for (i = 0; i < Length && Text[i]; ++i)
    {
        if (Text[i] == '\n' || n == 1200)
        {
            Line[n] = 0;
            WriteHidden(Line, sizeof(Line));
            n = 0;
        }
        if (Text[i] != '\n' && Text[i] != '\r')
            Line[n++] = Text[i];
    }
    if (n)
    {
        Line[n] = 0;
        WriteHidden(Line, sizeof(Line));
    }
}

void
OutHex(const BYTE *Data, DWORD Size)
{
    static const char Digits[] = "0123456789ABCDEF";
    char Line[160];
    DWORD i;
    int n = 0;

    for (i = 0; i < Size; ++i)
    {
        if (!n)
            n = sprintf(Line, "    %05lX ", i);
        Line[n++] = Digits[Data[i] >> 4];
        Line[n++] = Digits[Data[i] & 15];
        if (i % 48 == 47 || i + 1 == Size)
        {
            Line[n++] = '\r';
            Line[n++] = '\n';
            Write(Line, n);
            n = 0;
        }
    }
}

static const PCWSTR g_ResultWords[] = { L"=> ", L"=> LOOK: ", L"=> NOTHING: " };

void
Result(int Code, PCWSTR Format, ...)
{
    WCHAR Text[256];
    va_list Args;

    va_start(Args, Format);
    _vsnwprintf(Text, _countof(Text) - 1, Format, Args);
    va_end(Args);
    Text[_countof(Text) - 1] = 0;
    Out(L"%s%s", g_ResultWords[Code], Text);
    FlushFileBuffers(g_hOut);
}

static void
KnowNames(void)
{
    WCHAR Name[128];
    char Text[256];
    DWORD Size = _countof(Name);

    if (GetUserNameW(Name, &Size) && WideCharToMultiByte(CP_UTF8, 0, Name, -1, Text, sizeof(Text), NULL, NULL))
        HideName(Text);
    Size = _countof(Name);
    if (GetComputerNameW(Name, &Size) && WideCharToMultiByte(CP_UTF8, 0, Name, -1, Text, sizeof(Text), NULL, NULL))
        HideName(Text);
}

static HANDLE
OpenReport(PCWSTR Path)
{
    return CreateFileW(Path, FILE_APPEND_DATA | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
}

/* RUNNING ONE CHECK **********************************************************/

static WCHAR g_Report[MAX_PATH];
static WCHAR g_Said[_countof(g_Checks)][256];   /* what the window shows behind a check's name */
static int g_Code[_countof(g_Checks)];

/* What the check wrote behind its last "=>" */
static BOOL
ReadResult(int Number, LONGLONG From)
{
    HANDLE hFile = CreateFileW(g_Report, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER Size, Place;
    char Text[1024], *Line = NULL, *p;
    DWORD Got = 0;
    int i;

    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    GetFileSizeEx(hFile, &Size);
    Place.QuadPart = max(From, Size.QuadPart - (LONGLONG)sizeof(Text) + 1);
    if (SetFilePointerEx(hFile, Place, NULL, FILE_BEGIN))
        ReadFile(hFile, Text, sizeof(Text) - 1, &Got, NULL);
    CloseHandle(hFile);
    Text[Got] = 0;
    for (p = Text; (p = strstr(p, "\n=> ")) != NULL; ++p)
        Line = p + 1;
    if (!Line)
        return FALSE;
    if ((p = strchr(Line, '\r')) != NULL)
        *p = 0;
    MultiByteToWideChar(CP_UTF8, 0, Line, -1, g_Said[Number], _countof(g_Said[Number]));
    g_Said[Number][_countof(g_Said[Number]) - 1] = 0;
    for (i = _countof(g_ResultWords) - 1; i >= 0; --i)
    {
        size_t Length = wcslen(g_ResultWords[i]);

        if (!wcsncmp(g_Said[Number], g_ResultWords[i], Length))
        {
            g_Code[Number] = i;
            memmove(g_Said[Number], g_Said[Number] + Length, (wcslen(g_Said[Number] + Length) + 1) * sizeof(WCHAR));
            break;
        }
    }
    return TRUE;
}

static void
RunCheck(int Number)
{
    WCHAR Me[MAX_PATH], Command[2 * MAX_PATH + 32];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    LARGE_INTEGER Size = { { 0 } };
    DWORD Code = 0, Start = GetTickCount();
    BOOL InTime = FALSE;
    HANDLE hFile;

    hFile = OpenReport(g_Report);
    OutOpen(hFile);
    Out(L"");
    Out(L"========== %s ==========", g_Checks[Number].Name);
    FlushFileBuffers(hFile);
    GetFileSizeEx(hFile, &Size);
    Size.QuadPart -= 2;     /* so that a result in the first line has its line feed in front */

    GetModuleFileNameW(NULL, Me, _countof(Me));
    _snwprintf(Command, _countof(Command), L"\"%s\" /check %d %s", Me, Number, g_Report);
    if (!CreateProcessW(Me, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
    {
        Result(RESULT_LOOK, L"Didn't start, error %lu", GetLastError());
    }
    else
    {
        InTime = WaitForSingleObject(Process.hProcess, g_Checks[Number].Seconds * 1000) == WAIT_OBJECT_0;
        if (!InTime)
            TerminateProcess(Process.hProcess, 1);
        GetExitCodeProcess(Process.hProcess, &Code);
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
        if (!InTime)
            Result(RESULT_LOOK, L"Didn't come back after %lu seconds", g_Checks[Number].Seconds);
        else if (Code)
            Result(RESULT_LOOK, L"The check itself crashed (%08lX)", Code);
    }
    Out(L"(took %lu ms)", GetTickCount() - Start);
    FlushFileBuffers(hFile);
    CloseHandle(hFile);
    OutOpen(INVALID_HANDLE_VALUE);
    if (!ReadResult(Number, Size.QuadPart))
    {
        g_Code[Number] = RESULT_LOOK;
        wcscpy(g_Said[Number], L"No answer");
    }
}

static int
ChildMain(int Number, PCWSTR Path)
{
    HANDLE hFile;

    if (Number < 0 || Number >= g_CheckCount)
        return 2;
    /* No box about a missing disc or a crash: nobody would know what it's about */
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    KnowNames();
    hFile = OpenReport(Path);
    if (hFile == INVALID_HANDLE_VALUE)
        return 3;
    OutOpen(hFile);
    g_Checks[Number].Run();
    CloseHandle(hFile);
    return 0;
}

/* WHERE THE FILE GOES ********************************************************/

static BOOL
TryFolder(PCWSTR Folder)
{
    SYSTEMTIME Now;
    HANDLE hFile;
    size_t Length = wcslen(Folder);

    GetLocalTime(&Now);
    _snwprintf(g_Report, _countof(g_Report) - 1, L"%s%sPawOS-test-%04u-%02u-%02u-%02u%02u%02u.txt", Folder,
               Length && Folder[Length - 1] == L'\\' ? L"" : L"\\", Now.wYear, Now.wMonth, Now.wDay, Now.wHour,
               Now.wMinute, Now.wSecond);
    hFile = OpenReport(g_Report);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    Write("", 0);
    CloseHandle(hFile);
    return TRUE;
}

/* On the PawOS stick if there is one, because it can be carried to another PC. Else the desktop.
 * Never on any other drive: a backup drive that happens to be plugged in stays as it is. */
static BOOL
ChooseFile(void)
{
    WCHAR Roots[256], Path[MAX_PATH], *Root;
    HKEY hKey;
    BOOL Live;

    ZeroMemory(Roots, sizeof(Roots));
    SetErrorMode(SEM_FAILCRITICALERRORS);
    Live = !RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\MiniNT", 0, KEY_READ, &hKey);
    if (Live)
        RegCloseKey(hKey);
    GetWindowsDirectoryW(Path, _countof(Path));
    GetLogicalDriveStringsW(_countof(Roots) - 2, Roots);
    for (Root = Roots; *Root; Root += wcslen(Root) + 1)
    {
        WCHAR Log[MAX_PATH];
        UINT Kind = GetDriveTypeW(Root);

        _snwprintf(Log, _countof(Log), L"%spawos.log", Root);
        if ((Kind == DRIVE_REMOVABLE || (Live && Kind == DRIVE_FIXED && towupper(Root[0]) == towupper(Path[0]))) &&
            GetFileAttributesW(Log) != INVALID_FILE_ATTRIBUTES && TryFolder(Root))
            return TRUE;
    }
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, Path)) && TryFolder(Path))
        return TRUE;
    return GetTempPathW(_countof(Path), Path) && TryFolder(Path);
}

/* THE WINDOW *****************************************************************/

#define WIDTH   620
#define HEIGHT  520
#define WM_CHECKDONE    (WM_APP + 1)    /* wParam: number of the check, or -1 when all are through */

enum { PAGE_START, PAGE_RUN, PAGE_HAND, PAGE_DONE };

enum
{
    ID_START = 100, ID_NEXT, ID_FINISH, ID_LOOK, ID_FOLDER,
    ID_DO = 200,        /* + row: Play, Listen, Try */
    ID_YES = 220,       /* + row */
    ID_NO = 240,
};

static PAWUI g_Ui;
static HWND g_hWnd;
static int g_Page = PAGE_START;
static volatile LONG g_Now = -1;        /* the check that is running */
static BOOL g_Busy, g_NoFile;

static const struct { PCWSTR Name, Say, Do, Yes, No; } g_Rows[ROWS_BY_HAND] =
{
    { L"Sound, the old way", L"One soft beep. Headphones too? Plug them in and play it again.", L"Play", L"I hear it", L"Nothing" },
    { L"Sound, the new way", L"The same, a little higher.", L"Play", L"I hear it", L"Nothing" },
    { L"Microphone", L"Say something for two seconds. Only the loudness is kept.", L"Listen", NULL, NULL },
    { L"Controller", L"Got one plugged in? Press and move everything for ten seconds.", L"Try", NULL, NULL },
    { L"Touchpad", L"Does it move the arrow?", NULL, L"Yes", L"No" },
    { L"Picture", L"Does it look right, without flicker or stripes?", NULL, L"Yes", L"No" },
};
static int g_Answer[ROWS_BY_HAND];      /* 0 not yet, 1 yes, 2 no */

static RECT
Box(int Left, int Top, int Right, int Bottom)
{
    RECT rc;

    SetRect(&rc, PawUi_Scale(&g_Ui, Left), PawUi_Scale(&g_Ui, Top), PawUi_Scale(&g_Ui, Right), PawUi_Scale(&g_Ui, Bottom));
    return rc;
}

static void
Text(HDC hdc, HFONT hFont, COLORREF Color, PCWSTR What, int Left, int Top, int Right, int Bottom, UINT Flags)
{
    RECT rc = Box(Left, Top, Right, Bottom);

    PawUi_Text(&g_Ui, hdc, hFont, Color, What, &rc, Flags);
}

/* Which button is on which page, and where */
static void
PlaceButtons(void)
{
    static const struct { int Id, Page, Left, Right; } Bottom[] =
    {
        { ID_START, PAGE_START, 24, 184 }, { IDCANCEL, PAGE_START, 496, 596 },
        { ID_NEXT, PAGE_RUN, 24, 184 },
        { ID_FINISH, PAGE_HAND, 24, 184 },
        { ID_LOOK, PAGE_DONE, 24, 184 }, { ID_FOLDER, PAGE_DONE, 194, 344 }, { IDCANCEL, PAGE_DONE, 496, 596 },
    };
    BOOL Close = FALSE;
    HWND hButton;
    RECT rc;
    int i;

    for (i = 0; i < _countof(Bottom); ++i)
    {
        BOOL Show = Bottom[i].Page == g_Page;

        hButton = GetDlgItem(g_hWnd, Bottom[i].Id);
        rc = Box(Bottom[i].Left, HEIGHT - 50, Bottom[i].Right, HEIGHT - 20);
        MoveWindow(hButton, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, TRUE);
        if (Bottom[i].Id == IDCANCEL)
            Close |= Show;
        else
            ShowWindow(hButton, Show ? SW_SHOW : SW_HIDE);
    }
    ShowWindow(GetDlgItem(g_hWnd, IDCANCEL), Close ? SW_SHOW : SW_HIDE);
    EnableWindow(GetDlgItem(g_hWnd, ID_NEXT), !g_Busy);
    EnableWindow(GetDlgItem(g_hWnd, ID_FINISH), !g_Busy);

    for (i = 0; i < ROWS_BY_HAND; ++i)
    {
        int Top = 92 + 60 * i;
        BOOL Hand = g_Page == PAGE_HAND, Played = !g_Rows[i].Do || g_Said[FIRST_BY_HAND + min(i, 3)][0];
        const struct { int Id, Left, Right; BOOL Show; } Buttons[] =
        {
            { ID_DO + i, 332, 402, g_Rows[i].Do != NULL },
            { ID_YES + i, 412, 502, g_Rows[i].Yes && Played },
            { ID_NO + i, 512, 596, g_Rows[i].No && Played },
        };
        int j;

        for (j = 0; j < _countof(Buttons); ++j)
        {
            hButton = GetDlgItem(g_hWnd, Buttons[j].Id);
            rc = Box(Buttons[j].Left, Top, Buttons[j].Right, Top + 30);
            MoveWindow(hButton, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, TRUE);
            EnableWindow(hButton, !g_Busy);
            ShowWindow(hButton, Hand && Buttons[j].Show ? SW_SHOW : SW_HIDE);
        }
    }
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void
Paint(HDC hdc, const RECT *Client)
{
    PCPAWUI Ui = &g_Ui;
    RECT rc;
    int i, Top, Looks = 0;

    FillRect(hdc, Client, Ui->FaceBrush);
    switch (g_Page)
    {
        case PAGE_START:
            Text(hdc, Ui->Title, Ui->Text, L"Test this PC", 24, 16, 596, 50, 0);
            Text(hdc, Ui->Font, Ui->Dim, L"Finds out what PawOS knows about this PC and writes it into one file.", 24, 50, 596, 70, 0);
            rc = Box(24, 92, 596, 112);
            PawUi_Heading(Ui, hdc, &rc, L"What it does");
            Text(hdc, Ui->Font, Ui->Text,
                 L"It looks at the parts, their drivers, the screen, drives, network, sound, USB, battery and the start log. "
                 L"That takes one or two minutes. Then there are a few things to try by hand.\n\n"
                 L"It only looks. Your drives are only read, no graphics driver is started, nothing gets stressed.",
                 24, 118, 596, 218, DT_WORDBREAK);
            rc = Box(24, 228, 596, 248);
            PawUi_Heading(Ui, hdc, &rc, L"What stays out of the file");
            Text(hdc, Ui->Font, Ui->Text,
                 L"Your name, the PC's name, passwords, Wi-Fi names and keys, network addresses, serial numbers, and "
                 L"the names of your own files. You can read all of it before you give it to anybody.",
                 24, 254, 596, 310, DT_WORDBREAK);
            rc = Box(24, 320, 596, 340);
            PawUi_Heading(Ui, hdc, &rc, L"Internet");
            Text(hdc, Ui->Font, Ui->Text,
                 L"To see if the cable works, it says hello to github.com, where PawOS lives, and hangs up again. "
                 L"The file isn't sent anywhere. That's up to you.", 24, 346, 596, 402, DT_WORDBREAK);
            if (g_NoFile)
                Text(hdc, Ui->Bold, Ui->Danger, L"The file can't be written, neither to a stick nor to the desktop.", 24, 420, 596, 444, 0);
            break;

        case PAGE_RUN:
            for (i = 0; i < FIRST_BY_HAND; ++i)
                Looks += g_Said[i][0] && g_Code[i] == RESULT_LOOK;
            Text(hdc, Ui->Title, Ui->Text, g_Busy ? L"Looking around..." : L"Had a good look", 24, 16, 596, 50, 0);
            for (i = 0; i < FIRST_BY_HAND; ++i)
            {
                WCHAR Said[300];

                Top = 66 + 28 * i;
                Text(hdc, Ui->Bold, i <= g_Now || !g_Busy ? Ui->Text : Ui->Dim, g_Checks[i].Name, 24, Top, 190, Top + 24, 0);
                if (g_Said[i][0])
                    _snwprintf(Said, _countof(Said), L"%s%s", g_Code[i] == RESULT_LOOK ? L"Look here: " : L"", g_Said[i]);
                else
                    wcscpy(Said, i == g_Now ? L"looking..." : L"");
                Text(hdc, Ui->Font, !g_Said[i][0] || g_Code[i] == RESULT_NONE ? Ui->Dim : Ui->Text, Said, 196, Top, 596, Top + 24,
                     DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
            }
            rc = Box(24, HEIGHT - 72, 596, HEIGHT - 66);
            if (g_Busy)
                PawUi_Bar(Ui, hdc, &rc, max(0, g_Now) * 1000 / FIRST_BY_HAND, Ui->Accent);
            else if (Looks)
                Text(hdc, Ui->Font, Ui->Dim, L"\"Look here\" is for us, nothing for you to fix.", 24, HEIGHT - 82, 596, HEIGHT - 58, 0);
            break;

        case PAGE_HAND:
            Text(hdc, Ui->Title, Ui->Text, L"Now you", 24, 16, 596, 50, 0);
            Text(hdc, Ui->Font, Ui->Dim, L"Skip whatever you like. Every try is written down, more than one is fine.", 24, 50, 596, 70, 0);
            for (i = 0; i < ROWS_BY_HAND; ++i)
            {
                int Number = FIRST_BY_HAND + i;
                PCWSTR Say = g_Rows[i].Say;
                COLORREF Color = Ui->Dim;

                Top = 86 + 60 * i;
                Text(hdc, Ui->Bold, Ui->Text, g_Rows[i].Name, 24, Top, 320, Top + 20, 0);
                if (g_Answer[i])
                    Say = g_Answer[i] == 1 ? L"Yes, noted. Thank you!" : L"No, noted. Thank you!", Color = Ui->Text;
                else if (g_Rows[i].Do && g_Busy && g_Now == Number)
                    Say = i < 2 ? L"Playing..." : i == 2 ? L"Listening..." : L"Press and move everything...", Color = Ui->Text;
                else if (g_Rows[i].Do && g_Said[Number][0])
                    Say = g_Said[Number], Color = Ui->Text;
                Text(hdc, Ui->Font, Color, Say, 24, Top + 19, 322, Top + 55, DT_WORDBREAK | DT_END_ELLIPSIS);
            }
            break;

        case PAGE_DONE:
            Text(hdc, Ui->Title, Ui->Text, L"Done, good paw!", 24, 16, 596, 50, 0);
            Text(hdc, Ui->Font, Ui->Text, L"Everything is in this one file:", 24, 62, 596, 82, 0);
            Text(hdc, Ui->Bold, Ui->Accent, g_Report, 24, 84, 596, 124, DT_WORDBREAK | DT_EDITCONTROL);
            rc = Box(24, 140, 596, 160);
            PawUi_Heading(Ui, hdc, &rc, L"What now");
            Text(hdc, Ui->Font, Ui->Text,
                 L"Have a look inside if you like. The long rows of numbers near the end are the firmware's own tables, "
                 L"they tell how this PC is wired.\n\n"
                 L"Nothing was sent. To pass it on, give the file to Claude in your project chat, from this PC or "
                 L"from any other one.", 24, 166, 596, 270, DT_WORDBREAK);
            break;
    }
}

static DWORD WINAPI
RunAll(LPVOID Unused)
{
    int i;

    for (i = 0; i < FIRST_BY_HAND; ++i)
    {
        InterlockedExchange(&g_Now, i);
        PostMessageW(g_hWnd, WM_CHECKDONE, i, 0);
        RunCheck(i);
    }
    InterlockedExchange(&g_Now, -1);
    PostMessageW(g_hWnd, WM_CHECKDONE, (WPARAM)-1, 0);
    return 0;
}

static DWORD WINAPI
RunOne(LPVOID Number)
{
    RunCheck((int)(INT_PTR)Number);
    InterlockedExchange(&g_Now, -1);
    PostMessageW(g_hWnd, WM_CHECKDONE, (WPARAM)-1, 0);
    return 0;
}

static void
Begin(LPTHREAD_START_ROUTINE Routine, int Number)
{
    HANDLE hThread;

    g_Busy = TRUE;
    InterlockedExchange(&g_Now, Number);
    hThread = CreateThread(NULL, 0, Routine, (LPVOID)(INT_PTR)Number, 0, NULL);
    if (hThread)
        CloseHandle(hThread);
    else
        g_Busy = FALSE;
    PlaceButtons();
}

/* One line from the window itself, not from a check */
static void
Note(PCWSTR Line)
{
    HANDLE hFile = OpenReport(g_Report);

    if (hFile == INVALID_HANDLE_VALUE)
        return;
    OutOpen(hFile);
    Out(L"%s", Line);
    FlushFileBuffers(hFile);
    CloseHandle(hFile);
    OutOpen(INVALID_HANDLE_VALUE);
}

static void
Start(void)
{
    static const char Mark[] = "\xEF\xBB\xBF";  /* tells Notepad that it's UTF-8 */
    HANDLE hFile;

    g_NoFile = !ChooseFile();
    if (g_NoFile)
    {
        InvalidateRect(g_hWnd, NULL, FALSE);
        return;
    }
    hFile = OpenReport(g_Report);
    OutOpen(hFile);
    Write(Mark, 3);
    CloseHandle(hFile);
    OutOpen(INVALID_HANDLE_VALUE);
    Note(L"Test this PC, version 1. Names, addresses, serial numbers and the names of your own files are replaced by (hidden).");
    Note(L"\"LOOK\" means that somebody should have a look, not that something is broken.");
    g_Page = PAGE_RUN;
    Begin(RunAll, 0);
}

static void
Command(int Id)
{
    WCHAR Line[2 * MAX_PATH];
    int Row;

    if (Id == IDCANCEL)
    {
        SendMessageW(g_hWnd, WM_CLOSE, 0, 0);
        return;
    }
    if (g_Busy)
        return;
    switch (Id)
    {
        case ID_START:
            Start();
            return;
        case ID_NEXT:
            g_Page = PAGE_HAND;
            PlaceButtons();
            return;
        case ID_FINISH:
            Note(L"");
            Note(L"========== The end ==========");
            g_Page = PAGE_DONE;
            PlaceButtons();
            SetFocus(GetDlgItem(g_hWnd, ID_LOOK));
            return;
        case ID_LOOK:
            ShellExecuteW(g_hWnd, NULL, L"notepad.exe", g_Report, NULL, SW_SHOWNORMAL);
            return;
        case ID_FOLDER:
            _snwprintf(Line, _countof(Line), L"/select,\"%s\"", g_Report);
            ShellExecuteW(g_hWnd, NULL, L"explorer.exe", Line, NULL, SW_SHOWNORMAL);
            return;
    }
    if (Id >= ID_DO && Id < ID_DO + 4)
    {
        Row = Id - ID_DO;
        g_Answer[Row] = 0;
        g_Said[FIRST_BY_HAND + Row][0] = 0;
        Begin(RunOne, FIRST_BY_HAND + Row);
    }
    else if (Id >= ID_YES && Id < ID_NO + ROWS_BY_HAND)
    {
        BOOL Yes = Id < ID_NO;

        Row = Id - (Yes ? ID_YES : ID_NO);
        if (Row >= ROWS_BY_HAND)
            return;
        g_Answer[Row] = Yes ? 1 : 2;
        _snwprintf(Line, _countof(Line), L"Answer from the person: %s, %s", g_Rows[Row].Name, Yes ? g_Rows[Row].Yes : g_Rows[Row].No);
        Note(Line);
        InvalidateRect(g_hWnd, NULL, FALSE);
    }
}

static void
AddButton(int Id, PCWSTR Name)
{
    CreateWindowW(L"BUTTON", Name, WS_CHILD | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 10, 10, g_hWnd, (HMENU)(INT_PTR)Id,
                  GetModuleHandleW(NULL), NULL);
}

/* The window grows with Large letters */
static void
FitWindow(void)
{
    RECT rc = Box(0, 0, WIDTH, HEIGHT);

    AdjustWindowRect(&rc, GetWindowLongW(g_hWnd, GWL_STYLE), FALSE);
    SetWindowPos(g_hWnd, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static LRESULT CALLBACK
WndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    int i;

    switch (Msg)
    {
        case WM_CREATE:
            g_hWnd = hWnd;
            PawUi_Load(&g_Ui, hWnd);
            AddButton(ID_START, L"Start the test");
            AddButton(ID_NEXT, L"Next");
            for (i = 0; i < ROWS_BY_HAND; ++i)
            {
                AddButton(ID_DO + i, g_Rows[i].Do ? g_Rows[i].Do : L"");
                AddButton(ID_YES + i, g_Rows[i].Yes ? g_Rows[i].Yes : L"");
                AddButton(ID_NO + i, g_Rows[i].No ? g_Rows[i].No : L"");
            }
            AddButton(ID_FINISH, L"Finish");
            AddButton(ID_LOOK, L"Look inside");
            AddButton(ID_FOLDER, L"Show the folder");
            AddButton(IDCANCEL, L"Close");
            FitWindow();
            PlaceButtons();
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            PawUi_Load(&g_Ui, hWnd);
            FitWindow();
            PlaceButtons();
            break;

        case WM_ERASEBKGND:
            return 1;

        case WM_CTLCOLORBTN:
            return (LRESULT)PawUi_CtlColor(&g_Ui, (HDC)wParam);

        case WM_DRAWITEM:
        {
            const DRAWITEMSTRUCT *Item = (const DRAWITEMSTRUCT *)lParam;
            BOOL Main = Item->CtlID == ID_START || Item->CtlID == ID_NEXT || Item->CtlID == ID_FINISH || Item->CtlID == ID_LOOK;

            PawUi_DrawItemButton(&g_Ui, Item, Main ? PAWUI_DO : PAWUI_PLAIN);
            return TRUE;
        }

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            RECT rc;
            HDC hdc = BeginPaint(hWnd, &ps), hdcMem;
            HBITMAP hBitmap;
            HGDIOBJ hOld;

            GetClientRect(hWnd, &rc);
            hdcMem = CreateCompatibleDC(hdc);
            hBitmap = CreateCompatibleBitmap(hdc, max(1, rc.right), max(1, rc.bottom));
            hOld = SelectObject(hdcMem, hBitmap);
            Paint(hdcMem, &rc);
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, hdcMem, 0, 0, SRCCOPY);
            SelectObject(hdcMem, hOld);
            DeleteObject(hBitmap);
            DeleteDC(hdcMem);
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_CHECKDONE:
            if (wParam == (WPARAM)-1)
            {
                g_Busy = FALSE;
                PlaceButtons();
                if (g_Page == PAGE_RUN)
                    SetFocus(GetDlgItem(hWnd, ID_NEXT));
            }
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;

        case WM_COMMAND:
            /* Enter: IsDialogMessage says IDOK, we mean the button with the focus */
            if (LOWORD(wParam) == IDOK)
                wParam = GetDlgCtrlID(GetFocus());
            if (HIWORD(wParam) == BN_CLICKED)
                Command(LOWORD(wParam));
            return 0;

        case WM_DESTROY:
            PawUi_Free(&g_Ui);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

int WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow)
{
    WNDCLASSEXW Class = { sizeof(Class) };
    DWORD Style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    WCHAR *Path;
    MSG Msg;

    if (!wcsncmp(lpCmdLine, L"/check ", 7))
    {
        int Number = wcstol(lpCmdLine + 7, &Path, 10);

        return ChildMain(Number, *Path ? Path + 1 : Path);
    }
    KnowNames();
    Class.lpfnWndProc = WndProc;
    Class.hInstance = hInstance;
    Class.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    Class.hIconSm = Class.hIcon;
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.lpszClassName = L"PawTest";
    RegisterClassExW(&Class);
    CreateWindowW(L"PawTest", L"Test this PC", Style, CW_USEDEFAULT, CW_USEDEFAULT, WIDTH, HEIGHT, NULL, NULL, hInstance, NULL);
    ShowWindow(g_hWnd, nCmdShow);
    SetFocus(GetDlgItem(g_hWnd, ID_START));

    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        if (!IsDialogMessageW(g_hWnd, &Msg))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
    }
    return 0;
}
