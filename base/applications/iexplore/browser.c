/*
 * PROJECT:     PawOS Internet Browser
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Opens the web browser of this PC, or gets one
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * PawOS has no browser of its own. The Internet Browser icon and web links
 * come here. If a browser is installed, it opens. If none is, a window offers
 * to fetch Firefox: always the newest one, unchanged, straight from Mozilla,
 * so nothing of Mozilla's has to be on the PawOS disc.
 */

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <wininet.h>
#include <strsafe.h>

#include "resource.h"

#define FIREFOX_URL L"https://download.mozilla.org/?product=firefox-latest-ssl&os=win64&lang=en-US"

/* A real installer is far bigger, an error page far smaller */
#define SMALLEST_SETUP (20 * 1024 * 1024)

#define WM_APP_STEP     (WM_APP + 1)    /* wParam: MB done, lParam: MB in all */
#define WM_APP_SETUP    (WM_APP + 2)    /* The download is complete */
#define WM_APP_DONE     (WM_APP + 3)    /* wParam: 0 or the text to show, lParam: code */

static HINSTANCE Instance;
static const WCHAR *Page;               /* What to open afterwards */
static volatile LONG Stop;
static BOOL Working, SettingUp;
static HFONT BoldFont;

static BOOL
FileExists(const WCHAR *Path)
{
    DWORD Attributes = GetFileAttributesW(Path);
    return Attributes != INVALID_FILE_ATTRIBUTES && !(Attributes & FILE_ATTRIBUTE_DIRECTORY);
}

/* Reads the program out of a command such as "C:\...\firefox.exe" -url */
static BOOL
ProgramFromCommand(HKEY Key, const WCHAR *SubKey, WCHAR *Program, DWORD Length)
{
    WCHAR Command[MAX_PATH * 2], Self[MAX_PATH];
    DWORD Size = sizeof(Command);

    if (RegGetValueW(Key, SubKey, NULL, RRF_RT_REG_SZ, NULL, Command, &Size) != ERROR_SUCCESS)
        return FALSE;

    PathRemoveArgsW(Command);
    PathUnquoteSpacesW(Command);
    if (!FileExists(Command))
        return FALSE;

    /* Never ourselves: that would go round in circles */
    GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self));
    if (!lstrcmpiW(PathFindFileNameW(Command), PathFindFileNameW(Self)))
        return FALSE;

    return SUCCEEDED(StringCchCopyW(Program, Length, Command));
}

/* The browsers that signed up under Clients\StartMenuInternet, the chosen one first */
static BOOL
FindRegisteredBrowser(HKEY Root, REGSAM View, WCHAR *Program, DWORD Length)
{
    WCHAR Name[256], SubKey[300];
    DWORD Size = sizeof(Name), Index;
    BOOL Found = FALSE;
    HKEY Clients;

    if (RegOpenKeyExW(Root, L"Software\\Clients\\StartMenuInternet", 0, KEY_READ | View, &Clients) != ERROR_SUCCESS)
        return FALSE;

    if (RegQueryValueExW(Clients, NULL, NULL, NULL, (LPBYTE)Name, &Size) == ERROR_SUCCESS)
    {
        Name[ARRAYSIZE(Name) - 1] = UNICODE_NULL;
        StringCchPrintfW(SubKey, ARRAYSIZE(SubKey), L"%s\\shell\\open\\command", Name);
        Found = ProgramFromCommand(Clients, SubKey, Program, Length);
    }

    for (Index = 0; !Found; Index++)
    {
        Size = ARRAYSIZE(Name);
        if (RegEnumKeyExW(Clients, Index, Name, &Size, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        StringCchPrintfW(SubKey, ARRAYSIZE(SubKey), L"%s\\shell\\open\\command", Name);
        Found = ProgramFromCommand(Clients, SubKey, Program, Length);
    }

    RegCloseKey(Clients);
    return Found;
}

static BOOL
FindBrowser(WCHAR *Program, DWORD Length)
{
    static const WCHAR *Paths[] =
    {
        L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\firefox.exe",
        L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\chrome.exe",
    };
    static const WCHAR *Files[] =
    {
        L"%ProgramFiles%\\Mozilla Firefox\\firefox.exe",
        L"%ProgramW6432%\\Mozilla Firefox\\firefox.exe",
        L"%ProgramFiles(x86)%\\Mozilla Firefox\\firefox.exe",
        L"%LOCALAPPDATA%\\Mozilla Firefox\\firefox.exe",
    };
    WCHAR File[MAX_PATH];
    DWORD Size;
    UINT i;

    if (FindRegisteredBrowser(HKEY_CURRENT_USER, 0, Program, Length) ||
        FindRegisteredBrowser(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, Program, Length) ||
        FindRegisteredBrowser(HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY, Program, Length))
    {
        return TRUE;
    }

    for (i = 0; i < ARRAYSIZE(Paths); i++)
    {
        if (ProgramFromCommand(HKEY_CURRENT_USER, Paths[i], Program, Length) ||
            ProgramFromCommand(HKEY_LOCAL_MACHINE, Paths[i], Program, Length))
        {
            return TRUE;
        }
    }

    /* A live stick keeps the files over a restart, but not the registry: look where Firefox puts itself */
    for (i = 0; i < ARRAYSIZE(Files); i++)
    {
        Size = ExpandEnvironmentStringsW(Files[i], File, ARRAYSIZE(File));
        if (Size && Size <= ARRAYSIZE(File) && FileExists(File))
            return SUCCEEDED(StringCchCopyW(Program, Length, File));
    }
    return FALSE;
}

static BOOL
OpenIn(const WCHAR *Program)
{
    SHELLEXECUTEINFOW Info = { sizeof(Info) };

    /* The page keeps the quotes it came with */
    Info.fMask = SEE_MASK_FLAG_NO_UI;
    Info.lpFile = Program;
    Info.lpParameters = Page;
    Info.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&Info);
}

static DWORD
Download(HWND Window, const WCHAR *Target, UINT *Problem)
{
    HINTERNET Internet, Request = NULL;
    HANDLE File = INVALID_HANDLE_VALUE;
    DWORD Status = 0, Total = 0, Done = 0, Got, Written, Size, LastMb = MAXDWORD, Error = ERROR_SUCCESS;
    BYTE *Buffer = NULL;

    *Problem = IDS_TEXT_NONET;
    Internet = InternetOpenW(L"PawOS", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (Internet)
    {
        Request = InternetOpenUrlW(Internet, FIREFOX_URL, NULL, 0,
                                   INTERNET_FLAG_SECURE | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_RELOAD |
                                   INTERNET_FLAG_NO_UI | INTERNET_FLAG_NO_COOKIES, 0);
    }
    if (!Request)
    {
        Error = GetLastError();
        goto Cleanup;
    }

    Size = sizeof(Status);
    if (!HttpQueryInfoW(Request, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &Status, &Size, NULL) ||
        Status != HTTP_STATUS_OK)
    {
        Error = Status ? Status : ERROR_HTTP_INVALID_SERVER_RESPONSE;
        goto Cleanup;
    }
    Size = sizeof(Total);
    if (!HttpQueryInfoW(Request, HTTP_QUERY_CONTENT_LENGTH | HTTP_QUERY_FLAG_NUMBER, &Total, &Size, NULL))
        Total = 0;

    Buffer = HeapAlloc(GetProcessHeap(), 0, 65536);
    File = CreateFileW(Target, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (!Buffer || File == INVALID_HANDLE_VALUE)
    {
        *Problem = IDS_TEXT_DISK;
        Error = Buffer ? GetLastError() : ERROR_NOT_ENOUGH_MEMORY;
        goto Cleanup;
    }

    for (;;)
    {
        if (Stop)
        {
            Error = ERROR_CANCELLED;
            goto Cleanup;
        }
        if (!InternetReadFile(Request, Buffer, 65536, &Got))
        {
            Error = GetLastError();
            goto Cleanup;
        }
        if (!Got)
            break;
        if (!WriteFile(File, Buffer, Got, &Written, NULL) || Written != Got)
        {
            *Problem = IDS_TEXT_DISK;
            Error = GetLastError();
            if (!Error)
                Error = ERROR_DISK_FULL;
            goto Cleanup;
        }
        Done += Got;
        if (Done >> 20 != LastMb)
        {
            LastMb = Done >> 20;
            PostMessageW(Window, WM_APP_STEP, LastMb, (Total + (1 << 20) - 1) >> 20);
        }
    }

    /* A line that broke off looks like the end */
    if ((Total && Done != Total) || Done < SMALLEST_SETUP)
        Error = ERROR_HANDLE_EOF;

Cleanup:
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    if (Buffer)
        HeapFree(GetProcessHeap(), 0, Buffer);
    if (Request)
        InternetCloseHandle(Request);
    if (Internet)
        InternetCloseHandle(Internet);
    return Error;
}

static DWORD WINAPI
GetThread(void *Parameter)
{
    HWND Window = Parameter;
    WCHAR Folder[MAX_PATH], Target[MAX_PATH], Command[MAX_PATH + 32], Program[MAX_PATH];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    UINT Problem;
    DWORD Error;

    /* A folder of our own, so that no file somebody else left there gets loaded */
    if (!GetTempPathW(ARRAYSIZE(Folder), Folder) ||
        FAILED(StringCchPrintfW(Target, ARRAYSIZE(Target), L"%sPawBrowser-%08lx", Folder,
                                GetTickCount() ^ (GetCurrentProcessId() << 12))) ||
        !CreateDirectoryW(Target, NULL))
    {
        PostMessageW(Window, WM_APP_DONE, IDS_TEXT_DISK, GetLastError());
        return 0;
    }
    StringCchCopyW(Folder, ARRAYSIZE(Folder), Target);
    PathAppendW(Target, L"Firefox Setup.exe");

    Error = Download(Window, Target, &Problem);
    if (Error == ERROR_SUCCESS)
    {
        PostMessageW(Window, WM_APP_SETUP, 0, 0);
        Problem = IDS_TEXT_SETUPFAIL;
        StringCchPrintfW(Command, ARRAYSIZE(Command), L"\"%s\" /S", Target);
        if (CreateProcessW(Target, Command, NULL, NULL, FALSE, 0, NULL, Folder, &Startup, &Process))
        {
            WaitForSingleObject(Process.hProcess, INFINITE);
            GetExitCodeProcess(Process.hProcess, &Error);
            CloseHandle(Process.hThread);
            CloseHandle(Process.hProcess);
            /* What counts is whether it's there now */
            if (FindBrowser(Program, ARRAYSIZE(Program)))
                Error = ERROR_SUCCESS;
            else if (!Error)
                Error = ERROR_FILE_NOT_FOUND;
        }
        else
        {
            Error = GetLastError();
        }
    }

    DeleteFileW(Target);
    RemoveDirectoryW(Folder);
    PostMessageW(Window, WM_APP_DONE, Error ? Problem : 0, Error);
    return 0;
}

static void
Say(HWND Window, UINT Head, UINT Text, ...)
{
    WCHAR Format[512], Buffer[600];
    va_list Arguments;

    if (Head)
    {
        LoadStringW(Instance, Head, Buffer, ARRAYSIZE(Buffer));
        SetDlgItemTextW(Window, IDC_HEAD, Buffer);
    }

    LoadStringW(Instance, Text, Format, ARRAYSIZE(Format));
    va_start(Arguments, Text);
    Buffer[0] = UNICODE_NULL;
    FormatMessageW(FORMAT_MESSAGE_FROM_STRING, Format, 0, 0, Buffer, ARRAYSIZE(Buffer), &Arguments);
    va_end(Arguments);
    SetDlgItemTextW(Window, IDC_TEXT, Buffer);
}

static void
SetButton(HWND Window, UINT Button, UINT Text)
{
    WCHAR Buffer[64];

    LoadStringW(Instance, Text, Buffer, ARRAYSIZE(Buffer));
    SetDlgItemTextW(Window, Button, Buffer);
}

static void
Begin(HWND Window)
{
    HANDLE Thread;

    Stop = FALSE;
    Working = TRUE;
    SettingUp = FALSE;
    Say(Window, IDS_HEAD_LOAD, IDS_TEXT_CONNECT);
    SetButton(Window, IDCANCEL, IDS_CANCEL);
    EnableWindow(GetDlgItem(Window, IDCANCEL), TRUE);
    ShowWindow(GetDlgItem(Window, IDOK), SW_HIDE);
    SendDlgItemMessageW(Window, IDC_BAR, PBM_SETPOS, 0, 0);
    ShowWindow(GetDlgItem(Window, IDC_BAR), SW_SHOW);

    Thread = CreateThread(NULL, 0, GetThread, Window, 0, NULL);
    if (Thread)
        CloseHandle(Thread);
    else
        PostMessageW(Window, WM_APP_DONE, IDS_TEXT_DISK, GetLastError());
}

static INT_PTR CALLBACK
GetDialogProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam)
{
    LOGFONTW Font;

    switch (Message)
    {
        case WM_INITDIALOG:
            SendMessageW(Window, WM_SETICON, ICON_BIG, (LPARAM)LoadIconW(Instance, MAKEINTRESOURCEW(1)));
            if (GetObjectW((HFONT)SendMessageW(Window, WM_GETFONT, 0, 0), sizeof(Font), &Font))
            {
                Font.lfWeight = FW_BOLD;
                BoldFont = CreateFontIndirectW(&Font);
                SendDlgItemMessageW(Window, IDC_HEAD, WM_SETFONT, (WPARAM)BoldFont, FALSE);
            }
            Say(Window, IDS_HEAD_ASK, IDS_TEXT_ASK);
            return TRUE;

        case WM_APP_STEP:
            if (Stop)
                return TRUE;
            if (lParam)
            {
                Say(Window, 0, IDS_TEXT_LOAD, (UINT)wParam, (UINT)lParam);
                SendDlgItemMessageW(Window, IDC_BAR, PBM_SETRANGE32, 0, lParam);
                SendDlgItemMessageW(Window, IDC_BAR, PBM_SETPOS, wParam, 0);
            }
            return TRUE;

        case WM_APP_SETUP:
            SettingUp = TRUE;
            Say(Window, IDS_HEAD_SETUP, IDS_TEXT_SETUP);
            /* Half an installation helps nobody */
            EnableWindow(GetDlgItem(Window, IDCANCEL), FALSE);
            return TRUE;

        case WM_APP_DONE:
            Working = SettingUp = FALSE;
            if (Stop)
            {
                EndDialog(Window, IDCANCEL);
                return TRUE;
            }
            if (!wParam)
            {
                EndDialog(Window, IDOK);
                return TRUE;
            }
            ShowWindow(GetDlgItem(Window, IDC_BAR), SW_HIDE);
            Say(Window, IDS_HEAD_FAIL, (UINT)wParam, (UINT)lParam);
            SetButton(Window, IDOK, IDS_AGAIN);
            SetButton(Window, IDCANCEL, IDS_CLOSE);
            EnableWindow(GetDlgItem(Window, IDCANCEL), TRUE);
            ShowWindow(GetDlgItem(Window, IDOK), SW_SHOW);
            SetFocus(GetDlgItem(Window, IDOK));
            return TRUE;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK && !Working)
            {
                Begin(Window);
            }
            else if (LOWORD(wParam) == IDCANCEL)
            {
                if (!Working)
                {
                    EndDialog(Window, IDCANCEL);
                }
                else if (!SettingUp)
                {
                    /* The thread cleans up and then closes the window */
                    Stop = TRUE;
                    EnableWindow(GetDlgItem(Window, IDCANCEL), FALSE);
                }
            }
            return TRUE;

        case WM_DESTROY:
            if (BoldFont)
                DeleteObject(BoldFont);
            return TRUE;
    }
    return FALSE;
}

int
open_real_browser(HINSTANCE hInstance, const WCHAR *CommandLine)
{
    INITCOMMONCONTROLSEX Controls = { sizeof(Controls), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
    WCHAR Program[MAX_PATH];
    HANDLE Mutex;

    Instance = hInstance;
    Page = CommandLine;

    if (FindBrowser(Program, ARRAYSIZE(Program)))
        return OpenIn(Program) ? 0 : 1;

    /* A second click brings the window back instead of a second download */
    Mutex = CreateMutexW(NULL, FALSE, L"PawOS Internet Browser");
    if (Mutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        LPCWSTR Title = L"Internet Browser";
        HWND Other = FindWindowW(L"#32770", Title);

        if (Other)
        {
            ShowWindow(Other, SW_RESTORE);
            SetForegroundWindow(Other);
        }
        CloseHandle(Mutex);
        return 0;
    }

    InitCommonControlsEx(&Controls);
    if (DialogBoxParamW(Instance, MAKEINTRESOURCEW(IDD_GET), NULL, GetDialogProc, 0) != IDOK)
        return 1;

    return FindBrowser(Program, ARRAYSIZE(Program)) && OpenIn(Program) ? 0 : 1;
}
