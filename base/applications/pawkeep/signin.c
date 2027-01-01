/*
 * PROJECT:     Let Claude keep testing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window for signing in, with a browser here or on any other PC
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * Claude Code does the signing in ("claude auth login"). This window only shows its address, and hands over the code that
 * the person puts in. The code goes straight to Claude Code: it isn't saved, and it isn't in the saved file either.
 *
 * There are two addresses. The one for a browser on this PC reports back by itself. It comes through BROWSER, where
 * Claude Code finds this program. The one for other PCs is in the text that Claude Code prints, and ends with a code.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winioctl.h>
#include <ntddstor.h>
#include <shellapi.h>
#include <shlobj.h>
#include <reactos/pawui.h>
#include "signin.h"

#define CLASS_NAME      L"PawKeepSignIn"
#define TITLE           L"Sign in to Claude"
#define WIDTH           520
#define HEIGHT          414
#define TEXT_SIZE       16384

#define WM_OUTPUT       (WM_APP + 10)   /* wParam: which start, lParam: new text or NULL at its end */
#define WM_BEGIN        (WM_APP + 11)
#define TIMER_ANSWER    1
#define FROM_BROWSER    0x50415753

enum { ID_HERE = 100, ID_ADDRESS, ID_COPY, ID_SAVE, ID_CODE, ID_PASTE, ID_SIGNIN };

typedef struct
{
    HWND hWnd;
    HANDLE hRead;
    WPARAM Start;
} READER;

static PAWUI g_Ui;
static HWND g_hWnd;
static WCHAR g_Claude[MAX_PATH], g_Place[MAX_PATH];
static WCHAR g_Local[2048];             /* for a browser on this PC */
static WCHAR g_Address[1024];           /* for every other one */
static WCHAR g_Say[300];
static BOOL g_Bad;                      /* g_Say is about something that went wrong */
static CHAR g_Output[TEXT_SIZE];
static HANDLE g_hProcess, g_hWrite;
static WPARAM g_Start;
static BOOL g_CodeSent;                 /* this try got a code */
static BOOL g_Checking;                 /* and Claude Code hasn't answered yet */

static VOID
Say(BOOL Bad, PCWSTR Text)
{
    g_Bad = Bad;
    lstrcpynW(g_Say, Text, _countof(g_Say));
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static BOOL
IsClaudeAddress(PCWSTR Address)
{
    return !wcsncmp(Address, L"https://claude.ai/", 18) || !wcsncmp(Address, L"https://claude.com/", 19) ||
           !wcsncmp(Address, L"https://platform.claude.com/", 28);
}

/***** Claude Code *****/

static DWORD WINAPI
ReadThread(PVOID Param)
{
    READER Reader = *(READER *)Param;
    CHAR Buffer[1024];
    DWORD Read;

    free(Param);
    while (ReadFile(Reader.hRead, Buffer, sizeof(Buffer) - 1, &Read, NULL) && Read)
    {
        Buffer[Read] = 0;
        PostMessageW(Reader.hWnd, WM_OUTPUT, Reader.Start, (LPARAM)_strdup(Buffer));
    }
    CloseHandle(Reader.hRead);
    PostMessageW(Reader.hWnd, WM_OUTPUT, Reader.Start, 0);
    return 0;
}

static VOID
Stop(VOID)
{
    ++g_Start;
    if (g_hWrite)
        CloseHandle(g_hWrite);
    if (g_hProcess)
    {
        TerminateProcess(g_hProcess, 1);
        CloseHandle(g_hProcess);
    }
    g_hWrite = g_hProcess = NULL;
}

static VOID
Begin(VOID)
{
    SECURITY_ATTRIBUTES Inherit = { sizeof(Inherit), NULL, TRUE };
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    WCHAR Line[MAX_PATH + 32], Self[MAX_PATH], Before[MAX_PATH];
    HANDLE hInRead = NULL, hInWrite = NULL, hOutRead = NULL, hOutWrite = NULL, hThread;
    READER *Reader;
    BOOL Started, HadBrowser;
    DWORD Error;
    INT Try;

    Stop();
    *g_Local = *g_Address = *g_Output = 0;
    g_CodeSent = g_Checking = FALSE;
    SetDlgItemTextW(g_hWnd, ID_ADDRESS, L"");
    EnableWindow(GetDlgItem(g_hWnd, ID_HERE), FALSE);
    EnableWindow(GetDlgItem(g_hWnd, ID_COPY), FALSE);
    EnableWindow(GetDlgItem(g_hWnd, ID_SAVE), FALSE);

    Reader = malloc(sizeof(*Reader));
    if (!Reader || !CreatePipe(&hInRead, &hInWrite, &Inherit, 0) || !CreatePipe(&hOutRead, &hOutWrite, &Inherit, 0))
    {
        Error = GetLastError();
        goto Failed;
    }
    SetHandleInformation(hInWrite, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hOutRead, HANDLE_FLAG_INHERIT, 0);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = hInRead;
    Startup.hStdOutput = Startup.hStdError = hOutWrite;

    GetModuleFileNameW(NULL, Self, _countof(Self));
    HadBrowser = GetEnvironmentVariableW(L"BROWSER", Before, _countof(Before)) - 1 < _countof(Before) - 1;
    SetEnvironmentVariableW(L"BROWSER", Self);
    /* Right after the last one ended its file or its memory may not be free yet */
    for (Started = FALSE, Error = 0, Try = 0; !Started && Try < 4; ++Try)
    {
        if (Try)
            Sleep(700);
        _snwprintf(Line, _countof(Line), L"\"%s\" auth login", g_Claude);
        Started = CreateProcessW(NULL, Line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, g_Place, &Startup, &Process);
        if (!Started)
            Error = GetLastError();
    }
    SetEnvironmentVariableW(L"BROWSER", HadBrowser ? Before : NULL);
    if (!Started)
        goto Failed;

    CloseHandle(Process.hThread);
    CloseHandle(hInRead);
    CloseHandle(hOutWrite);
    g_hProcess = Process.hProcess;
    g_hWrite = hInWrite;
    Reader->hWnd = g_hWnd;
    Reader->hRead = hOutRead;
    Reader->Start = g_Start;
    hThread = CreateThread(NULL, 0, ReadThread, Reader, 0, NULL);
    if (hThread)
        CloseHandle(hThread);
    return;

Failed:
    free(Reader);
    if (hInRead) CloseHandle(hInRead);
    if (hInWrite) CloseHandle(hInWrite);
    if (hOutRead) CloseHandle(hOutRead);
    if (hOutWrite) CloseHandle(hOutWrite);
    _snwprintf(Line, _countof(Line), L"Claude Code couldn't be started (code %lu). Close this window and try again.", Error);
    Say(TRUE, Line);
}

/* The last thing that Claude Code said */
static VOID
LastWords(PWSTR Text, INT Count)
{
    CHAR *Line = g_Output + strlen(g_Output), *End;

    while (Line > g_Output && (UCHAR)Line[-1] <= ' ')
        --Line;
    End = Line;
    while (Line > g_Output && Line[-1] != '\n')
        --Line;
    /* The answer to a code can follow its question on the same line */
    if (!strncmp(Line, "Paste code", 10) && strstr(Line, " > ") && strstr(Line, " > ") + 3 < End)
        Line = strstr(Line, " > ") + 3;
    Count = MultiByteToWideChar(CP_UTF8, 0, Line, (INT)(End - Line), Text, Count - 1);
    Text[Count] = 0;
}

static VOID
Output(CHAR *Text)
{
    WCHAR Words[256];
    DWORD Code = 1;
    CHAR *Found;
    INT i;

    if (Text)
    {
        if (strlen(g_Output) + strlen(Text) < sizeof(g_Output))
            strcat(g_Output, Text);
        /* An answer to the code. If Claude Code is still there in a moment, it wants a better one. */
        if (g_Checking)
            SetTimer(g_hWnd, TIMER_ANSWER, 2500, NULL);
        Found = strstr(g_Output, "https://");
        if (!*g_Address && Found && strpbrk(Found, "\r\n"))
        {
            for (i = 0; i < _countof(g_Address) - 1 && (UCHAR)Found[i] > ' '; ++i)
                g_Address[i] = Found[i];
            g_Address[i] = 0;
            if (!IsClaudeAddress(g_Address))
            {
                *g_Address = 0;
                return;
            }
            SetDlgItemTextW(g_hWnd, ID_ADDRESS, g_Address);
            EnableWindow(GetDlgItem(g_hWnd, ID_HERE), TRUE);
            EnableWindow(GetDlgItem(g_hWnd, ID_COPY), TRUE);
            EnableWindow(GetDlgItem(g_hWnd, ID_SAVE), TRUE);
            if (!g_Bad)
                Say(FALSE, L"Ready. Pick one of the two ways.");
        }
        return;
    }

    /* It ended */
    KillTimer(g_hWnd, TIMER_ANSWER);
    if (g_hProcess && WaitForSingleObject(g_hProcess, 5000) == WAIT_OBJECT_0)
        GetExitCodeProcess(g_hProcess, &Code);
    if (Code == 0)
    {
        MessageBoxW(g_hWnd, L"You're signed in.", TITLE, MB_ICONINFORMATION);
        DestroyWindow(g_hWnd);
        return;
    }
    LastWords(Words, _countof(Words));
    if (!*g_Address)
    {
        Stop();
        Say(TRUE, *Words ? Words : L"Claude Code ended without an address. Is this PC online? Close this window and try again.");
        return;
    }
    /* An address is good for one try */
    SetDlgItemTextW(g_hWnd, ID_CODE, L"");
    Say(TRUE, g_CodeSent ? L"That code didn't work. Here comes a new address: an older one and its code no longer count." :
                           L"That took too long or was canceled. Here comes a new address, the older one no longer counts.");
    Begin();
}

static VOID
AskAgain(VOID)
{
    WCHAR Words[256];

    KillTimer(g_hWnd, TIMER_ANSWER);
    if (!g_Checking || !g_hProcess || WaitForSingleObject(g_hProcess, 0) != WAIT_TIMEOUT)
        return;
    LastWords(Words, _countof(Words));
    /* "Finishing sign-in..." and other good news: it isn't waiting for anything */
    if (!*Words || Words[wcslen(Words) - 1] == 0x2026 || wcsstr(Words, L"...") || wcsstr(Words, L"success"))
        return;
    g_Checking = FALSE;
    Say(TRUE, Words);
}

/***** the buttons *****/

static BOOL
ToClipboard(PCWSTR Text)
{
    SIZE_T Size = (wcslen(Text) + 1) * sizeof(WCHAR);
    HGLOBAL hText = GlobalAlloc(GMEM_MOVEABLE, Size);

    if (!hText || !OpenClipboard(g_hWnd))
    {
        GlobalFree(hText);
        return FALSE;
    }
    CopyMemory(GlobalLock(hText), Text, Size);
    GlobalUnlock(hText);
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, hText))
        GlobalFree(hText);
    CloseClipboard();
    return TRUE;
}

/* A page with a button: every system opens it with a double click */
static BOOL
SavePage(PCWSTR Path)
{
    static const CHAR Page[] =
        "<!DOCTYPE html>\r\n<html lang=\"en\"><head><meta charset=\"utf-8\"><title>Sign in to Claude</title>\r\n"
        "<style>body{font:18px sans-serif;max-width:36em;margin:3em auto;padding:0 1em;line-height:1.5}"
        "a{display:inline-block;padding:.5em 1.2em;border-radius:8px;background:#1b7f79;color:#fff;text-decoration:none}</style>"
        "</head><body>\r\n<h1>Sign in to Claude for the other PC</h1>\r\n"
        "<p><a href=\"%ls\">Open the sign-in page</a></p>\r\n"
        "<p>Sign in there. At the end it shows a code. Copy it into a text file on this stick, and bring the stick back to the "
        "other PC. Leave the sign-in window open there: this address only counts as long as it is.</p>\r\n"
        "<p>You can delete this file afterwards.</p>\r\n</body></html>\r\n";
    CHAR Text[sizeof(Page) + _countof(g_Address)];
    HANDLE hFile;
    DWORD Written;
    INT Length = _snprintf(Text, sizeof(Text), Page, g_Address);
    BOOL Done;

    /* Nothing in an address can end the quotes around it */
    if (Length <= 0 || wcspbrk(g_Address, L"\"<>"))
        return FALSE;
    hFile = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    /* On the stick for good when this returns: people pull it right away */
    Done = WriteFile(hFile, Text, Length, &Written, NULL) && Written == (DWORD)Length && FlushFileBuffers(hFile);
    return CloseHandle(hFile) && Done;
}

/* Sticks say "removable", USB drives for bigger things say "fixed" */
static BOOL
IsStick(WCHAR Letter)
{
    WCHAR Root[] = L"?:\\", Device[] = L"\\\\.\\?:", System[MAX_PATH];
    STORAGE_PROPERTY_QUERY Query = { StorageDeviceProperty, PropertyStandardQuery };
    union { STORAGE_DEVICE_DESCRIPTOR Descriptor; BYTE Room[1024]; } Answer;
    HANDLE hDevice;
    DWORD Got;
    UINT Type;
    BOOL Usb;

    Root[0] = Device[4] = Letter;
    Type = GetDriveTypeW(Root);
    if (Type != DRIVE_REMOVABLE && Type != DRIVE_FIXED)
        return FALSE;
    /* PawOS itself may run from a stick, that one stays in */
    if (GetWindowsDirectoryW(System, _countof(System)) && towupper(System[0]) == Letter)
        return FALSE;
    if (Type == DRIVE_REMOVABLE)
        return TRUE;
    hDevice = CreateFileW(Device, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hDevice == INVALID_HANDLE_VALUE)
        return FALSE;
    Usb = DeviceIoControl(hDevice, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), &Answer, sizeof(Answer), &Got, NULL) &&
          Got >= FIELD_OFFSET(STORAGE_DEVICE_DESCRIPTOR, RawPropertiesLength) && Answer.Descriptor.BusType == BusTypeUsb;
    CloseHandle(hDevice);
    return Usb;
}

static VOID
Save(VOID)
{
    WCHAR Path[MAX_PATH], Root[] = L"A:\\", Text[300];
    ULARGE_INTEGER Free;
    UINT Mode = SetErrorMode(SEM_FAILCRITICALERRORS);
    DWORD Drives = GetLogicalDrives();
    BOOL Done = FALSE;
    INT i;

    for (i = 2; i < 26 && !Done; ++i)
    {
        Root[0] = L'A' + i;
        if (!(Drives & (1 << i)) || !IsStick(Root[0]) || !GetDiskFreeSpaceExW(Root, &Free, NULL, NULL))
            continue;
        _snwprintf(Path, _countof(Path), L"%sClaude sign-in.html", Root);
        Done = SavePage(Path);
    }
    SetErrorMode(Mode);
    if (Done)
    {
        _snwprintf(Text, _countof(Text), L"Saved as \"Claude sign-in\" on the stick (%c:). Open it there, and leave this window open.", Root[0]);
        Say(FALSE, Text);
        return;
    }
    if (SHGetSpecialFolderPathW(g_hWnd, Path, CSIDL_DESKTOPDIRECTORY, TRUE) && wcslen(Path) < _countof(Path) - 32)
    {
        wcscat(Path, L"\\Claude sign-in.html");
        Done = SavePage(Path);
    }
    Say(!Done, Done ? L"No stick here that can be written to, so it's on the desktop, as \"Claude sign-in\"." :
                      L"Saving didn't work. You can copy the address instead.");
}

static VOID
Paste(VOID)
{
    SetDlgItemTextW(g_hWnd, ID_CODE, L"");
    SendDlgItemMessageW(g_hWnd, ID_CODE, WM_PASTE, 0, 0);
    SetFocus(GetDlgItem(g_hWnd, ID_CODE));
}

static VOID
SendCode(VOID)
{
    WCHAR Code[1024];
    CHAR Line[1024];
    DWORD Written;
    INT i, Length = 0;

    if (!g_hWrite || g_Checking)
        return;
    GetDlgItemTextW(g_hWnd, ID_CODE, Code, _countof(Code));
    /* Copied codes bring spaces along */
    for (i = 0; Code[i]; ++i)
    {
        if (Code[i] > L' ' && Code[i] < 0x7F)
            Line[Length++] = (CHAR)Code[i];
    }
    if (!Length)
    {
        Say(FALSE, L"Put the code in first. The page shows it at the end.");
        return;
    }
    Line[Length++] = '\n';
    g_CodeSent = g_Checking = TRUE;
    Say(FALSE, L"Signing in...");
    if (!WriteFile(g_hWrite, Line, Length, &Written, NULL))
        Say(TRUE, L"Claude Code isn't there any more. Close this window and try again.");
    SecureZeroMemory(Code, sizeof(Code));
    SecureZeroMemory(Line, sizeof(Line));
}

static VOID
OpenHere(VOID)
{
    if ((INT_PTR)ShellExecuteW(g_hWnd, L"open", *g_Local ? g_Local : g_Address, NULL, NULL, SW_SHOWNORMAL) <= 32)
        Say(TRUE, L"There is no browser on this PC. \"Internet Browser\" on the desktop gets one.");
    else
        Say(FALSE, *g_Local ? L"Sign in there. This window closes by itself afterwards." : L"Sign in there, then put the code in below.");
}

/***** the window *****/

static RECT
Box(INT Left, INT Top, INT Right, INT Bottom)
{
    RECT rc;

    SetRect(&rc, PawUi_Scale(&g_Ui, Left), PawUi_Scale(&g_Ui, Top), PawUi_Scale(&g_Ui, Right), PawUi_Scale(&g_Ui, Bottom));
    return rc;
}

static const struct { INT Id, Left, Top, Right, Bottom; PCWSTR Text; } g_Controls[] =
{
    { ID_HERE, 346, 84, 496, 114, L"Open the browser" },
    { ID_ADDRESS, 30, 191, 490, 209, NULL },
    { ID_SAVE, 190, 222, 340, 252, L"Save to a stick" },
    { ID_COPY, 346, 222, 496, 252, L"Copy the address" },
    { ID_CODE, 30, 297, 334, 315, NULL },
    { ID_PASTE, 346, 291, 416, 321, L"Paste" },
    { ID_SIGNIN, 422, 291, 496, 321, L"Sign in" },
};

static VOID
Arrange(VOID)
{
    RECT rc = Box(0, 0, WIDTH, HEIGHT);
    INT i;

    AdjustWindowRect(&rc, GetWindowLongW(g_hWnd, GWL_STYLE), FALSE);
    SetWindowPos(g_hWnd, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    for (i = 0; i < _countof(g_Controls); ++i)
    {
        HWND hItem = GetDlgItem(g_hWnd, g_Controls[i].Id);

        rc = Box(g_Controls[i].Left, g_Controls[i].Top, g_Controls[i].Right, g_Controls[i].Bottom);
        MoveWindow(hItem, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, TRUE);
        SendMessageW(hItem, WM_SETFONT, (WPARAM)(g_Controls[i].Text ? g_Ui.Bold : g_Ui.Font), TRUE);
    }
}

static VOID
Field(HDC hdc, INT Left, INT Top, INT Right, INT Bottom)
{
    RECT rc = Box(Left, Top, Right, Bottom);

    PawUi_RoundRect(hdc, &rc, PawUi_Scale(&g_Ui, 6), g_Ui.Page, g_Ui.Page, 256, g_Ui.Line, 256);
}

static VOID
Paint(HDC hdc, const RECT *Client)
{
    PCPAWUI Ui = &g_Ui;
    RECT rc;

    FillRect(hdc, Client, Ui->FaceBrush);
    rc = Box(24, 14, 496, 42);
    PawUi_Text(Ui, hdc, Ui->Title, Ui->Text, TITLE, &rc, 0);

    rc = Box(24, 54, 496, 74);
    PawUi_Heading(Ui, hdc, &rc, L"With a browser on this PC");
    rc = Box(24, 84, 340, 114);
    PawUi_Text(Ui, hdc, Ui->Font, Ui->Text, L"You sign in there, the rest goes by itself.", &rc, 0);

    rc = Box(24, 132, 496, 152);
    PawUi_Heading(Ui, hdc, &rc, L"Or on any other PC");
    rc = Box(24, 158, 496, 178);
    PawUi_Text(Ui, hdc, Ui->Font, Ui->Text, L"1. Open this address there and sign in. Leave this window open.", &rc, 0);
    Field(hdc, 24, 185, 496, 215);
    rc = Box(24, 264, 496, 284);
    PawUi_Text(Ui, hdc, Ui->Font, Ui->Text, L"2. The page shows a code at the end. Put it in here.", &rc, 0);
    Field(hdc, 24, 291, 340, 321);

    rc = Box(24, 336, 496, 402);
    PawUi_Text(Ui, hdc, g_Bad ? Ui->Bold : Ui->Font, g_Bad ? Ui->Text : Ui->Dim, g_Say, &rc, DT_WORDBREAK);
}

static LRESULT CALLBACK
SignInProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    INT i;

    switch (Msg)
    {
        case WM_CREATE:
            g_hWnd = hWnd;
            PawUi_Load(&g_Ui, hWnd);
            for (i = 0; i < _countof(g_Controls); ++i)
            {
                INT Id = g_Controls[i].Id;

                CreateWindowExW(0, g_Controls[i].Text ? L"BUTTON" : L"EDIT", g_Controls[i].Text, WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                (g_Controls[i].Text ? BS_OWNERDRAW : ES_AUTOHSCROLL) | (Id == ID_ADDRESS ? ES_READONLY : 0),
                                0, 0, 0, 0, hWnd, (HMENU)(INT_PTR)Id, GetModuleHandleW(NULL), NULL);
            }
            SendDlgItemMessageW(hWnd, ID_CODE, EM_LIMITTEXT, 1000, 0);
            Arrange();
            Say(FALSE, L"Claude Code is making an address, one moment...");
            return 0;

        case WM_BEGIN:
            Begin();
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            PawUi_Load(&g_Ui, hWnd);
            Arrange();
            InvalidateRect(hWnd, NULL, TRUE);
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

        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORSTATIC:
            SetTextColor((HDC)wParam, g_Ui.Text);
            SetBkColor((HDC)wParam, g_Ui.Page);
            return (LRESULT)g_Ui.PageBrush;

        case WM_CTLCOLORBTN:
            return (LRESULT)PawUi_CtlColor(&g_Ui, (HDC)wParam);

        case WM_DRAWITEM:
            PawUi_DrawItemButton(&g_Ui, (const DRAWITEMSTRUCT *)lParam, wParam == ID_HERE ? PAWUI_DO : PAWUI_PLAIN);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case ID_HERE: OpenHere(); break;
                case ID_SAVE: Save(); break;
                case ID_PASTE: Paste(); break;
                case ID_SIGNIN:
                case IDOK: SendCode(); break;
                case IDCANCEL: PostMessageW(hWnd, WM_CLOSE, 0, 0); break;
                case ID_COPY:
                    Say(FALSE, ToClipboard(g_Address) ? L"Copied. Leave this window open until you have the code." :
                                                        L"Another program is holding the clipboard. Try once more.");
                    break;
            }
            return 0;

        /* Claude Code "opened the browser" */
        case WM_COPYDATA:
        {
            const COPYDATASTRUCT *Data = (const COPYDATASTRUCT *)lParam;
            PCWSTR Address = Data->lpData;

            if (Data->dwData != FROM_BROWSER || Data->cbData < sizeof(WCHAR) || Data->cbData > sizeof(g_Local) ||
                Address[Data->cbData / sizeof(WCHAR) - 1] || !IsClaudeAddress(Address))
                return FALSE;
            wcscpy(g_Local, Address);
            return TRUE;
        }

        case WM_TIMER:
            AskAgain();
            return 0;

        case WM_OUTPUT:
            if (wParam == g_Start)
                Output((CHAR *)lParam);
            free((PVOID)lParam);
            return 0;

        case WM_DESTROY:
            Stop();
            PawUi_Free(&g_Ui);
            ZeroMemory(&g_Ui, sizeof(g_Ui));
            g_hWnd = NULL;
            return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

VOID
SignIn_Open(HWND hOwner, PCWSTR Claude, PCWSTR Place)
{
    WNDCLASSW Class = { 0 };
    BOOL New = !g_hWnd;
    RECT rc;

    if (New)
    {
        lstrcpynW(g_Claude, Claude, _countof(g_Claude));
        lstrcpynW(g_Place, Place, _countof(g_Place));
        g_Bad = FALSE;
        GetWindowRect(hOwner, &rc);
        Class.lpfnWndProc = SignInProc;
        Class.hInstance = GetModuleHandleW(NULL);
        Class.hIcon = LoadIconW(Class.hInstance, MAKEINTRESOURCEW(1));
        Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
        Class.lpszClassName = CLASS_NAME;
        RegisterClassW(&Class);
        CreateWindowW(CLASS_NAME, TITLE, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                      rc.left + 30, rc.top + 30, WIDTH, HEIGHT, NULL, NULL, Class.hInstance, NULL);
    }
    ShowWindow(g_hWnd, SW_SHOWNORMAL);
    SetForegroundWindow(g_hWnd);
    if (!New)
        return;
    /* Starting Claude Code for the first time can take several seconds: a whole window first */
    UpdateWindow(g_hWnd);
    PostMessageW(g_hWnd, WM_BEGIN, 0, 0);
}

BOOL
SignIn_Message(MSG *Msg)
{
    return g_hWnd && IsDialogMessageW(g_hWnd, Msg);
}

BOOL
SignIn_TakeAddress(PCWSTR CommandLine)
{
    WCHAR Address[_countof(g_Local)];
    COPYDATASTRUCT Data;
    DWORD_PTR Result;
    HWND hWnd;
    INT Length;

    while (*CommandLine == L' ' || *CommandLine == L'"')
        ++CommandLine;
    if (wcsncmp(CommandLine, L"https://", 8))
        return FALSE;
    Length = (INT)wcscspn(CommandLine, L" \"");
    hWnd = FindWindowW(CLASS_NAME, NULL);
    if (Length < _countof(Address) && hWnd)
    {
        lstrcpynW(Address, CommandLine, Length + 1);
        Data.dwData = FROM_BROWSER;
        Data.cbData = (Length + 1) * sizeof(WCHAR);
        Data.lpData = Address;
        SendMessageTimeoutW(hWnd, WM_COPYDATA, 0, (LPARAM)&Data, SMTO_ABORTIFHUNG, 5000, &Result);
    }
    return TRUE;
}

/* When the program ends, Claude Code must not stay behind */
VOID
SignIn_Close(VOID)
{
    if (g_hWnd)
        DestroyWindow(g_hWnd);
}
