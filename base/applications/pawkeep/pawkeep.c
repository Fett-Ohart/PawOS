/*
 * PROJECT:     Let Claude keep testing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A switch: Claude Code runs on this PC, also after a restart or a blue screen
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Off until somebody switches it on, and as long as it is on there is a sign beside the clock.
 * It listens to nothing. Claude Code comes from its maker and only connects outward.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winreg.h>
#include <winuser.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <reactos/pawui.h>
#include "signin.h"

#define NAME        L"Let Claude keep testing"
#define SETTINGS    L"Software\\PawOS\\KeepTesting"
#define RUN_KEY     L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define CRASH_KEY   L"SYSTEM\\CurrentControlSet\\Control\\CrashControl"

#define WM_TRAY     (WM_APP + 1)
#define WM_SHOWME   (WM_APP + 2)
#define TIMER_LOOK  1
#define WIDTH       500
#define HEIGHT      452
#define SHORT_RUN   600     /* a crash within ten minutes counts as "soon after the start" */
#define NOTE_SIZE   (512 * 1024)

enum { ITEM_SWITCH, ITEM_FREE, ITEM_CLAUDE, ITEM_SIGNIN, ITEM_NOTES, ITEM_COUNT };
enum { SIGN_UNKNOWN, SIGN_NO, SIGN_YES };

static PAWUI g_Ui;
static HINSTANCE g_hInstance;
static HWND g_hWnd;
static INT g_Hot = -1, g_Focus = -1;
static UINT g_TaskbarCreated;

static BOOL g_On, g_Free;               /* the two switches */
static WCHAR g_Claude[MAX_PATH];        /* claude.exe, empty if it isn't there */
static WCHAR g_Place[MAX_PATH];         /* the folder that Claude works in */
static INT g_SignedIn;
static INT g_Notes;                     /* how many crash notes there are */
static HANDLE g_hProcess, g_hAsk;       /* Claude, and the question whether it's signed in */
static ULONGLONG g_Started, g_NextStart, g_NextAsk, g_LastSign;
static INT g_ShortTries;
static WCHAR g_Trouble[256];

EXECUTION_STATE WINAPI SetThreadExecutionState(EXECUTION_STATE);

/***** settings *****/

static DWORD
Get(HKEY Root, PCWSTR Key, PCWSTR Name, DWORD Default)
{
    DWORD Value = Default, Size = sizeof(Value), Type;
    HKEY hKey;

    if (RegOpenKeyExW(Root, Key, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return Default;
    if (RegQueryValueExW(hKey, Name, NULL, &Type, (PBYTE)&Value, &Size) != ERROR_SUCCESS || Type != REG_DWORD)
        Value = Default;
    RegCloseKey(hKey);
    return Value;
}

/* On the drive when it returns: the next thing that happens may be a crash */
static BOOL
Set(HKEY Root, PCWSTR Key, PCWSTR Name, DWORD Value)
{
    LONG Error;
    HKEY hKey;

    Error = RegCreateKeyExW(Root, Key, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL);
    if (Error != ERROR_SUCCESS)
        return FALSE;
    Error = RegSetValueExW(hKey, Name, 0, REG_DWORD, (PBYTE)&Value, sizeof(Value));
    RegFlushKey(hKey);
    RegCloseKey(hKey);
    return Error == ERROR_SUCCESS;
}

static DWORD
Now(VOID)
{
    ULARGE_INTEGER Time;
    FILETIME File;

    GetSystemTimeAsFileTime(&File);
    Time.LowPart = File.dwLowDateTime;
    Time.HighPart = File.dwHighDateTime;
    return (DWORD)((Time.QuadPart - 116444736000000000ULL) / 10000000);
}

static VOID
StartWithPawOS(BOOL On)
{
    WCHAR Path[MAX_PATH + 16] = L"\"";
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_WRITE, &hKey) != ERROR_SUCCESS)
        return;
    if (On)
    {
        GetModuleFileNameW(NULL, Path + 1, MAX_PATH);
        wcscat(Path, L"\" /start");
        RegSetValueExW(hKey, L"KeepTesting", 0, REG_SZ, (PBYTE)Path, (DWORD)(wcslen(Path) + 1) * sizeof(WCHAR));
    }
    else
    {
        RegDeleteValueW(hKey, L"KeepTesting");
    }
    RegFlushKey(hKey);
    RegCloseKey(hKey);
}

/***** what's on this PC *****/

static VOID
FindClaude(VOID)
{
    WCHAR Pattern[MAX_PATH];
    WIN32_FIND_DATAW Find;
    HANDLE hFind;

    ExpandEnvironmentStringsW(L"%USERPROFILE%\\.local\\bin\\claude.exe", g_Claude, _countof(g_Claude));
    if (GetFileAttributesW(g_Claude) == INVALID_FILE_ATTRIBUTES &&
        !SearchPathW(NULL, L"claude.exe", NULL, _countof(g_Claude), g_Claude, NULL))
    {
        *g_Claude = 0;
    }

    g_Notes = 0;
    _snwprintf(Pattern, _countof(Pattern), L"%s\\crashes\\*.txt", g_Place);
    hFind = FindFirstFileW(Pattern, &Find);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        do
            ++g_Notes;
        while (FindNextFileW(hFind, &Find));
        FindClose(hFind);
    }
}

/* Claude Code works through the command line of Git */
static VOID
TellWhereGitIs(VOID)
{
    static const PCWSTR Places[] = { L"%SystemDrive%\\Claude\\git\\bin\\bash.exe", L"%ProgramFiles%\\Git\\bin\\bash.exe" };
    WCHAR Path[MAX_PATH];
    INT i;

    if (GetEnvironmentVariableW(L"CLAUDE_CODE_GIT_BASH_PATH", Path, _countof(Path)))
        return;
    for (i = 0; i < _countof(Places); ++i)
    {
        ExpandEnvironmentStringsW(Places[i], Path, _countof(Path));
        if (GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES)
        {
            SetEnvironmentVariableW(L"CLAUDE_CODE_GIT_BASH_PATH", Path);
            return;
        }
    }
}

/* PawOS on a stick keeps its temporary files in memory, 32 MB of it. That's far too little for Claude Code. */
static VOID
TellWhereRoomIs(VOID)
{
    WCHAR Path[MAX_PATH];

    CreateDirectoryW(g_Place, NULL);
    _snwprintf(Path, _countof(Path), L"%s\\temp", g_Place);
    CreateDirectoryW(Path, NULL);
    if (GetFileAttributesW(Path) == INVALID_FILE_ATTRIBUTES)
        return;
    SetEnvironmentVariableW(L"TEMP", Path);
    SetEnvironmentVariableW(L"TMP", Path);
}

static VOID
MakePlace(VOID)
{
    WCHAR Path[MAX_PATH];
    HANDLE hFile;
    HRSRC hRes = FindResourceW(NULL, MAKEINTRESOURCEW(2), (LPCWSTR)RT_RCDATA);
    DWORD Written;

    CreateDirectoryW(g_Place, NULL);
    _snwprintf(Path, _countof(Path), L"%s\\crashes", g_Place);
    CreateDirectoryW(Path, NULL);

    /* The rules for Claude. Whoever changed them keeps the changes. */
    _snwprintf(Path, _countof(Path), L"%s\\CLAUDE.md", g_Place);
    hFile = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE)
    {
        if (hRes)
            WriteFile(hFile, LockResource(LoadResource(NULL, hRes)), SizeofResource(NULL, hRes), &Written, NULL);
        CloseHandle(hFile);
    }
}

/***** the sign beside the clock *****/

static VOID
Tray(DWORD Message, PCWSTR Balloon)
{
    NOTIFYICONDATAW Icon = { sizeof(Icon) };

    Icon.hWnd = g_hWnd;
    Icon.uID = 1;
    Icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    Icon.uCallbackMessage = WM_TRAY;
    Icon.hIcon = LoadIconW(g_hInstance, MAKEINTRESOURCEW(1));
    lstrcpynW(Icon.szTip, g_hProcess ? L"Claude is testing this PC. Click to switch it off." :
                                       L"Claude may test this PC, but isn't running right now", _countof(Icon.szTip));
    if (Balloon)
    {
        Icon.uFlags |= NIF_INFO;
        Icon.dwInfoFlags = NIIF_INFO;
        Icon.uTimeout = 10000;
        lstrcpynW(Icon.szInfoTitle, NAME, _countof(Icon.szInfoTitle));
        lstrcpynW(Icon.szInfo, Balloon, _countof(Icon.szInfo));
    }
    Shell_NotifyIconW(Message, &Icon);
}

/***** Claude *****/

static HANDLE
Start(PCWSTR Command, BOOL Visible, PCWSTR Title)
{
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    WCHAR Line[1024];

    TellWhereRoomIs();
    lstrcpynW(Line, Command, _countof(Line));
    Startup.lpTitle = (PWSTR)Title;
    if (!CreateProcessW(NULL, Line, NULL, NULL, FALSE, Visible ? CREATE_NEW_CONSOLE : CREATE_NO_WINDOW, NULL, g_Place, &Startup, &Process))
        return NULL;
    CloseHandle(Process.hThread);
    return Process.hProcess;
}

static VOID
AskSignedIn(VOID)
{
    WCHAR Line[MAX_PATH + 32];

    g_NextAsk = GetTickCount64() + 30000;
    if (g_hAsk || !*g_Claude)
        return;
    _snwprintf(Line, _countof(Line), L"\"%s\" auth status", g_Claude);
    g_hAsk = Start(Line, FALSE, NULL);
}

static VOID
StartClaude(VOID)
{
    WCHAR Line[MAX_PATH + 128];

    MakePlace();
    _snwprintf(Line, _countof(Line), L"\"%s\" remote-control --name \"PawOS test PC\"%s", g_Claude,
               g_Free ? L" --permission-mode auto" : L"");
    g_hProcess = Start(Line, TRUE, L"Claude is testing this PC");
    g_Started = GetTickCount64();
    if (!g_hProcess)
    {
        g_NextStart = g_Started + 60000;
        wcscpy(g_Trouble, L"Claude Code couldn't be started. Trying again in a minute.");
    }
    Tray(NIM_MODIFY, NULL);
}

static VOID
ClaudeEnded(VOID)
{
    ULONGLONG Time = GetTickCount64();
    DWORD Wait;

    CloseHandle(g_hProcess);
    g_hProcess = NULL;

    /* No network, a question answered with no: don't open a new window every few seconds */
    g_ShortTries = Time - g_Started < 60000 ? g_ShortTries + 1 : 0;
    Wait = g_ShortTries >= 5 ? 300 : g_ShortTries >= 2 ? 60 : 15;
    g_NextStart = Time + Wait * 1000;
    g_SignedIn = SIGN_UNKNOWN;
    g_NextAsk = 0;
    _snwprintf(g_Trouble, _countof(g_Trouble), L"Claude Code ended. It starts again in %s.",
               Wait == 300 ? L"5 minutes" : Wait == 60 ? L"a minute" : L"15 seconds");
    if (g_On)
        Tray(NIM_MODIFY, NULL);
}

/***** crash notes *****/

/* The last session never said goodbye: save what the log knows, before the next restart takes it away */
static VOID
SaveCrashNote(VOID)
{
    WCHAR Log[MAX_PATH], Path[MAX_PATH];
    HANDLE hLog, hNote;
    LARGE_INTEGER Size, From = { { 0 } };
    SYSTEMTIME Time;
    PCHAR Text, Blue, Next;
    CHAR Head[512];
    DWORD Length = 0, Written, Alive = Get(HKEY_CURRENT_USER, SETTINGS, L"Alive", 0), Began = Get(HKEY_CURRENT_USER, SETTINGS, L"Began", 0);

    MakePlace();
    GetLocalTime(&Time);
    _snwprintf(Path, _countof(Path), L"%s\\crashes\\%04u-%02u-%02u %02u-%02u-%02u.txt", g_Place,
               Time.wYear, Time.wMonth, Time.wDay, Time.wHour, Time.wMinute, Time.wSecond);
    hNote = CreateFileW(Path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hNote == INVALID_HANDLE_VALUE)
        return;

    _snprintf(Head, sizeof(Head),
              "PawOS stopped without shutting down: a blue screen, a freeze or no power.\r\n"
              "This note was written at the next start, %04u-%02u-%02u %02u:%02u.\r\n"
              "The PC had been running with Claude for about %lu minute(s).\r\n\r\n",
              Time.wYear, Time.wMonth, Time.wDay, Time.wHour, Time.wMinute, Alive > Began ? (Alive - Began) / 60 : 0);
    WriteFile(hNote, Head, (DWORD)strlen(Head), &Written, NULL);

    GetWindowsDirectoryW(Log, _countof(Log) - 24);
    wcscat(Log, L"\\PawOS-log-before.txt");
    hLog = CreateFileW(Log, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    Text = malloc(NOTE_SIZE + 1);
    if (hLog != INVALID_HANDLE_VALUE && Text)
    {
        GetFileSizeEx(hLog, &Size);
        if (Size.QuadPart > NOTE_SIZE)
            From.QuadPart = Size.QuadPart - NOTE_SIZE;
        SetFilePointerEx(hLog, From, NULL, FILE_BEGIN);
        ReadFile(hLog, Text, NOTE_SIZE, &Length, NULL);
        Text[Length] = 0;

        /* The reason first, if the system still got to say it */
        Blue = NULL;
        for (Next = Text; (Next = strstr(Next, "*** BLUE SCREEN")); ++Next)
            Blue = Next;
        if (Blue)
            WriteFile(hNote, Blue, (DWORD)min(strlen(Blue), 4096), &Written, NULL);
        else
            WriteFile(hNote, "No blue screen in the log. The last lines before it stopped are at the very end.\r\n", 83, &Written, NULL);
        WriteFile(hNote, "\r\n\r\n===== The end of the log =====\r\n\r\n", 37, &Written, NULL);
        WriteFile(hNote, Text, Length, &Written, NULL);
    }
    else
    {
        WriteFile(hNote, "There is no log from that time. It is kept from the first restart on after the switch was turned on.\r\n", 102, &Written, NULL);
    }
    if (hLog != INVALID_HANDLE_VALUE)
        CloseHandle(hLog);
    free(Text);
    FlushFileBuffers(hNote);
    CloseHandle(hNote);
}

/***** on and off *****/

static VOID
KeepAwake(BOOL On)
{
    SetThreadExecutionState(On ? ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED : ES_CONTINUOUS);
    /* Not saved, so after the next start the screen saver is as it was */
    if (On)
        SystemParametersInfoW(SPI_SETSCREENSAVEACTIVE, FALSE, NULL, 0);
    else
        SystemParametersInfoW(SPI_SETSCREENSAVEACTIVE, Get(HKEY_CURRENT_USER, SETTINGS, L"Saver", TRUE), NULL, 0);
}

static VOID
SwitchOff(VOID)
{
    g_On = FALSE;
    Set(HKEY_CURRENT_USER, SETTINGS, L"On", 0);
    Set(HKEY_CURRENT_USER, SETTINGS, L"Running", 0);
    StartWithPawOS(FALSE);
    Set(HKEY_LOCAL_MACHINE, CRASH_KEY, L"AutoReboot", Get(HKEY_CURRENT_USER, SETTINGS, L"OldReboot", 0));
    Set(HKEY_LOCAL_MACHINE, CRASH_KEY, L"KeepLog", 0);
    KeepAwake(FALSE);
    if (g_hProcess)
    {
        /* Everything Claude started goes with it: closing its window would leave those running */
        WCHAR Line[64];
        HANDLE hKill;

        _snwprintf(Line, _countof(Line), L"taskkill /t /f /pid %lu", GetProcessId(g_hProcess));
        if ((hKill = Start(Line, FALSE, NULL)))
        {
            WaitForSingleObject(hKill, 5000);
            CloseHandle(hKill);
        }
        TerminateProcess(g_hProcess, 0);
        CloseHandle(g_hProcess);
        g_hProcess = NULL;
    }
    *g_Trouble = 0;
    Tray(NIM_DELETE, NULL);
}

static VOID
Began(VOID)
{
    Set(HKEY_CURRENT_USER, SETTINGS, L"Began", Now());
    Set(HKEY_CURRENT_USER, SETTINGS, L"Alive", Now());
    Set(HKEY_CURRENT_USER, SETTINGS, L"Running", 1);
    g_LastSign = GetTickCount64();
    KeepAwake(TRUE);
    Tray(NIM_ADD, L"Claude can use this PC, all of it. A click on this sign lets you switch it off.");
}

static VOID
SwitchOn(VOID)
{
    BOOL Saver = TRUE;

    if (MessageBoxW(g_hWnd,
                    L"Claude can then use this whole PC without you sitting there: files, settings, drivers, restarts.\n\n"
                    L"Only do this on a PC that you test with and that has nothing on it you'd miss.\n\n"
                    L"Switch it on?",
                    NAME, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
    {
        return;
    }

    SystemParametersInfoW(SPI_GETSCREENSAVEACTIVE, 0, &Saver, 0);
    Set(HKEY_CURRENT_USER, SETTINGS, L"Saver", Saver);
    Set(HKEY_CURRENT_USER, SETTINGS, L"OldReboot", Get(HKEY_LOCAL_MACHINE, CRASH_KEY, L"AutoReboot", 0));

    /* 2: start again after a blue screen, but not when it comes right at the start. That would go on forever. */
    if (!Set(HKEY_LOCAL_MACHINE, CRASH_KEY, L"AutoReboot", 2) || !Set(HKEY_LOCAL_MACHINE, CRASH_KEY, L"KeepLog", 1))
    {
        MessageBoxW(g_hWnd, L"Only an administrator of this PC can switch this on.", NAME, MB_ICONWARNING);
        return;
    }

    g_On = TRUE;
    Set(HKEY_CURRENT_USER, SETTINGS, L"On", 1);
    Set(HKEY_CURRENT_USER, SETTINGS, L"ShortRuns", 0);
    StartWithPawOS(TRUE);
    MakePlace();
    g_NextStart = g_ShortTries = 0;
    Began();
}

/* The program starts with the switch on: after a restart, or after a crash */
static VOID
Back(VOID)
{
    DWORD Runs, Lived;

    if (Get(HKEY_CURRENT_USER, SETTINGS, L"Running", 0))
    {
        SaveCrashNote();
        Lived = Get(HKEY_CURRENT_USER, SETTINGS, L"Alive", 0) - Get(HKEY_CURRENT_USER, SETTINGS, L"Began", 0);
        Runs = Lived < SHORT_RUN ? Get(HKEY_CURRENT_USER, SETTINGS, L"ShortRuns", 0) + 1 : 0;
        Set(HKEY_CURRENT_USER, SETTINGS, L"ShortRuns", Runs);
        if (Runs >= 3)
        {
            SwitchOff();
            ShowWindow(g_hWnd, SW_SHOWNORMAL);
            wcscpy(g_Trouble, L"This PC crashed three times in a row soon after starting, so Claude is off. Look at the notes first.");
            return;
        }
    }
    else
    {
        Set(HKEY_CURRENT_USER, SETTINGS, L"ShortRuns", 0);
    }

    Began();
    /* The network needs a moment after a start */
    g_NextStart = GetTickCount64() + 20000;
}

static VOID
Look(VOID)
{
    ULONGLONG Time = GetTickCount64();
    DWORD Code;

    if (g_hAsk && WaitForSingleObject(g_hAsk, 0) == WAIT_OBJECT_0)
    {
        GetExitCodeProcess(g_hAsk, &Code);
        CloseHandle(g_hAsk);
        g_hAsk = NULL;
        g_SignedIn = Code == 0 ? SIGN_YES : SIGN_NO;
        g_NextAsk = Time + 30000;
    }
    if (g_hProcess && WaitForSingleObject(g_hProcess, 0) == WAIT_OBJECT_0)
        ClaudeEnded();
    if (g_On && Time - g_LastSign >= 60000)
    {
        Set(HKEY_CURRENT_USER, SETTINGS, L"Alive", Now());
        g_LastSign = Time;
        SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
    }

    FindClaude();
    if (!g_hProcess && g_SignedIn != SIGN_YES && Time >= g_NextAsk && (g_On || IsWindowVisible(g_hWnd)))
        AskSignedIn();
    if (g_On && !g_hProcess && *g_Claude && g_SignedIn == SIGN_YES && Time >= g_NextStart)
    {
        *g_Trouble = 0;
        StartClaude();
    }
    if (IsWindowVisible(g_hWnd))
        InvalidateRect(g_hWnd, NULL, FALSE);
}

/***** the window *****/

static RECT
Box(INT Left, INT Top, INT Right, INT Bottom)
{
    RECT rc;

    SetRect(&rc, PawUi_Scale(&g_Ui, Left), PawUi_Scale(&g_Ui, Top), PawUi_Scale(&g_Ui, Right), PawUi_Scale(&g_Ui, Bottom));
    return rc;
}

static RECT
Place(INT Item)
{
    switch (Item)
    {
        case ITEM_SWITCH: return Box(440, 26, 476, 46);
        case ITEM_FREE: return Box(440, 254, 476, 274);
        case ITEM_CLAUDE: return Box(346, 326, 476, 356);
        case ITEM_SIGNIN: return Box(346, 364, 476, 394);
        default: return Box(346, 402, 476, 432);
    }
}

static UINT
State(INT Item)
{
    return (g_Hot == Item ? PAWUI_HOT : 0) | (g_Focus == Item ? PAWUI_FOCUS : 0);
}

static PCWSTR
StatusText(VOID)
{
    if (*g_Trouble && !g_hProcess)
        return g_Trouble;
    if (!g_On)
        return L"Off. Claude does nothing on this PC.";
    if (g_hProcess)
        return L"On. Claude is running, you find this PC at claude.ai/code and in the Claude app.";
    if (!*g_Claude)
        return L"On, but Claude Code isn't on this PC yet. See below.";
    if (g_SignedIn == SIGN_NO)
        return L"On, but Claude Code isn't signed in yet. See below.";
    return L"On. Claude starts in a moment.";
}

static VOID
Paint(HDC hdc, const RECT *Client)
{
    static const PCWSTR Lines[] =
    {
        L"Claude can use this whole PC: files, settings, drivers, restarts, the screen.",
        L"The PC stays awake, and starts again by itself after a blue screen.",
        L"After a restart or a crash Claude starts again, with notes on what happened.",
        L"Nothing on this PC waits for calls from outside. Claude Code only connects",
        L"outward, to the Claude account that you sign in with.",
    };
    PCPAWUI Ui = &g_Ui;
    WCHAR Text[128];
    RECT rc;
    INT i;

    FillRect(hdc, Client, Ui->FaceBrush);

    rc = Box(24, 14, 430, 42);
    PawUi_Text(Ui, hdc, Ui->Title, Ui->Text, NAME, &rc, 0);
    rc = Box(24, 44, 430, 80);
    PawUi_Text(Ui, hdc, Ui->Font, g_On ? Ui->Text : Ui->Dim, StatusText(), &rc, DT_WORDBREAK);
    rc = Place(ITEM_SWITCH);
    PawUi_Switch(Ui, hdc, &rc, State(ITEM_SWITCH) | (g_On ? PAWUI_CHOSEN : 0));

    rc = Box(24, 90, 476, 110);
    PawUi_Heading(Ui, hdc, &rc, L"While it's on");
    for (i = 0; i < _countof(Lines); ++i)
    {
        rc = Box(24, 116 + 20 * i, 476, 136 + 20 * i);
        PawUi_Text(Ui, hdc, Ui->Font, Ui->Text, Lines[i], &rc, 0);
    }

    rc = Box(24, 226, 476, 246);
    PawUi_Heading(Ui, hdc, &rc, L"Questions");
    rc = Box(24, 250, 430, 268);
    PawUi_Text(Ui, hdc, Ui->Bold, Ui->Text, L"Fewer questions", &rc, 0);
    rc = Box(24, 268, 430, 286);
    PawUi_Text(Ui, hdc, Ui->Font, Ui->Dim, g_Free ? L"Claude decides ordinary steps on its own" :
                                                    L"Claude asks you before each step, in the Claude app", &rc, 0);
    rc = Place(ITEM_FREE);
    PawUi_Switch(Ui, hdc, &rc, State(ITEM_FREE) | (g_Free ? PAWUI_CHOSEN : 0));

    rc = Box(24, 298, 476, 318);
    PawUi_Heading(Ui, hdc, &rc, L"On this PC");
    rc = Box(24, 326, 340, 356);
    PawUi_Text(Ui, hdc, Ui->Font, Ui->Text, *g_Claude ? L"Claude Code is here" : L"Claude Code isn't here yet", &rc, 0);
    rc = Box(24, 364, 340, 394);
    PawUi_Text(Ui, hdc, Ui->Font, Ui->Text, !*g_Claude ? L"Then you sign in" : g_hProcess || g_SignedIn == SIGN_YES ? L"Signed in" :
                                            g_SignedIn == SIGN_NO ? L"Not signed in" : L"Looking whether it's signed in...", &rc, 0);
    rc = Box(24, 402, 340, 432);
    _snwprintf(Text, _countof(Text), g_Notes == 0 ? L"No crash notes" : g_Notes == 1 ? L"1 crash note" : L"%d crash notes", g_Notes);
    PawUi_Text(Ui, hdc, Ui->Font, Ui->Text, Text, &rc, 0);

    rc = Place(ITEM_CLAUDE);
    PawUi_Button(Ui, hdc, &rc, L"Get Claude Code", *g_Claude ? PAWUI_PLAIN : PAWUI_DO, State(ITEM_CLAUDE) | (*g_Claude ? PAWUI_DISABLED : 0));
    rc = Place(ITEM_SIGNIN);
    PawUi_Button(Ui, hdc, &rc, L"Sign in", *g_Claude && g_SignedIn == SIGN_NO ? PAWUI_DO : PAWUI_PLAIN,
                 State(ITEM_SIGNIN) | (*g_Claude && g_SignedIn == SIGN_NO && !g_hProcess ? 0 : PAWUI_DISABLED));
    rc = Place(ITEM_NOTES);
    PawUi_Button(Ui, hdc, &rc, L"Open the folder", PAWUI_PLAIN, State(ITEM_NOTES));
}

static VOID
Press(INT Item)
{
    WCHAR Line[MAX_PATH + 32];
    HANDLE hProcess = NULL;

    switch (Item)
    {
        case ITEM_SWITCH:
            if (g_On)
                SwitchOff();
            else
                SwitchOn();
            Look();
            break;

        case ITEM_FREE:
            g_Free = !g_Free;
            Set(HKEY_CURRENT_USER, SETTINGS, L"FewerQuestions", g_Free);
            if (g_hProcess)
                MessageBoxW(g_hWnd, L"This counts from the next time Claude starts. Switch Claude off and on again to have it now.", NAME, MB_ICONINFORMATION);
            break;

        case ITEM_CLAUDE:
            if (*g_Claude)
                return;
            MakePlace();
            ExpandEnvironmentStringsW(L"%ComSpec% /c getclaude.cmd", Line, _countof(Line));
            hProcess = Start(Line, TRUE, L"Get Claude Code");
            break;

        case ITEM_SIGNIN:
            if (!*g_Claude || g_SignedIn != SIGN_NO || g_hProcess)
                return;
            MakePlace();
            TellWhereRoomIs();
            SignIn_Open(g_hWnd, g_Claude, g_Place);
            g_NextAsk = GetTickCount64() + 10000;
            break;

        case ITEM_NOTES:
            MakePlace();
            ShellExecuteW(g_hWnd, L"open", g_Place, NULL, NULL, SW_SHOWNORMAL);
            break;
    }
    if (hProcess)
        CloseHandle(hProcess);
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static VOID
ShowMe(VOID)
{
    ShowWindow(g_hWnd, SW_SHOWNORMAL);
    SetForegroundWindow(g_hWnd);
    Look();
}

static VOID
Resize(VOID)
{
    RECT rc = Box(0, 0, WIDTH, HEIGHT);

    AdjustWindowRect(&rc, GetWindowLongW(g_hWnd, GWL_STYLE), FALSE);
    SetWindowPos(g_hWnd, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static LRESULT CALLBACK
WndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == g_TaskbarCreated && g_TaskbarCreated)
    {
        if (g_On)
            Tray(NIM_ADD, NULL);
        return 0;
    }

    switch (Msg)
    {
        case WM_CREATE:
            g_hWnd = hWnd;
            PawUi_Load(&g_Ui, hWnd);
            Resize();
            SetTimer(hWnd, TIMER_LOOK, 2000, NULL);
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            PawUi_Load(&g_Ui, hWnd);
            Resize();
            InvalidateRect(hWnd, NULL, FALSE);
            break;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HBITMAP hBitmap;
            HGDIOBJ hOld;
            RECT rc;
            HDC hdc = BeginPaint(hWnd, &ps), hdcMem = CreateCompatibleDC(hdc);

            GetClientRect(hWnd, &rc);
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

        case WM_TIMER:
            Look();
            return 0;

        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            INT i, Hot = -1;

            if (Msg == WM_MOUSEMOVE)
            {
                TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hWnd, 0 };
                TrackMouseEvent(&Track);
                for (i = 0; i < ITEM_COUNT; ++i)
                {
                    RECT rc = Place(i);
                    if (PtInRect(&rc, pt))
                        Hot = i;
                }
            }
            if (Hot != g_Hot)
            {
                g_Hot = Hot;
                InvalidateRect(hWnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONUP:
            g_Focus = -1;
            if (g_Hot >= 0)
                Press(g_Hot);
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_TAB)
            {
                g_Focus = GetKeyState(VK_SHIFT) < 0 ? (g_Focus <= 0 ? ITEM_COUNT - 1 : g_Focus - 1) : (g_Focus + 1) % ITEM_COUNT;
                InvalidateRect(hWnd, NULL, FALSE);
            }
            else if ((wParam == VK_SPACE || wParam == VK_RETURN) && g_Focus >= 0)
            {
                Press(g_Focus);
            }
            else if (wParam == VK_ESCAPE)
            {
                PostMessageW(hWnd, WM_CLOSE, 0, 0);
            }
            return 0;

        case WM_TRAY:
            if (lParam == WM_LBUTTONUP || lParam == WM_RBUTTONUP || lParam == NIN_BALLOONUSERCLICK)
                ShowMe();
            return 0;

        case WM_SHOWME:
            ShowMe();
            return 0;

        /* With the switch on it stays beside the clock */
        case WM_CLOSE:
            if (g_On)
                ShowWindow(hWnd, SW_HIDE);
            else
                DestroyWindow(hWnd);
            return 0;

        /* A goodbye. Without one, the next start knows that something went wrong. */
        case WM_ENDSESSION:
            if (wParam && g_On)
            {
                Set(HKEY_CURRENT_USER, SETTINGS, L"Alive", Now());
                Set(HKEY_CURRENT_USER, SETTINGS, L"Running", 0);
            }
            return 0;

        case WM_DESTROY:
            SignIn_Close();
            PawUi_Free(&g_Ui);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

int WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow)
{
    static const WCHAR ClassName[] = L"PawKeepTesting";
    BOOL Quiet = wcsstr(lpCmdLine, L"/start") != NULL;
    WNDCLASSW Class = { 0 };
    HWND hWnd;
    MSG Msg;

    if (SignIn_TakeAddress(lpCmdLine))
        return 0;

    CreateMutexW(NULL, FALSE, L"PawKeepTesting");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if ((hWnd = FindWindowW(ClassName, NULL)) && !Quiet)
        {
            AllowSetForegroundWindow(ASFW_ANY);
            PostMessageW(hWnd, WM_SHOWME, 0, 0);
        }
        return 0;
    }

    g_hInstance = hInstance;
    g_On = Get(HKEY_CURRENT_USER, SETTINGS, L"On", 0) != 0;
    g_Free = Get(HKEY_CURRENT_USER, SETTINGS, L"FewerQuestions", 0) != 0;
    ExpandEnvironmentStringsW(L"%SystemDrive%\\Claude", g_Place, _countof(g_Place));
    if (Quiet && !g_On)
        return 0;
    TellWhereGitIs();

    g_TaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    Class.lpfnWndProc = WndProc;
    Class.hInstance = hInstance;
    Class.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.lpszClassName = ClassName;
    RegisterClassW(&Class);
    CreateWindowW(ClassName, NAME, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                  CW_USEDEFAULT, CW_USEDEFAULT, WIDTH, HEIGHT, NULL, NULL, hInstance, NULL);
    if (!g_hWnd)
        return 1;

    if (!Quiet)
    {
        ShowWindow(g_hWnd, SW_SHOWNORMAL);
        UpdateWindow(g_hWnd);
    }
    if (g_On)
        Back();
    Look();

    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        if (SignIn_Message(&Msg))
            continue;
        TranslateMessage(&Msg);
        DispatchMessageW(&Msg);
    }
    return 0;
}
