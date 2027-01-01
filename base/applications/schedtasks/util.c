/*
 * PROJECT:     PawOS Scheduled Tasks
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Small things several parts need
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"

INT
Ask(HWND Parent, UINT Flags, PCWSTR Format, ...)
{
    WCHAR Text[1024];
    va_list Args;

    va_start(Args, Format);
    StringCchVPrintfW(Text, _countof(Text), Format, Args);
    va_end(Args);
    return MessageBoxW(Parent, Text, TITLE, Flags);
}

void
ShowError(HWND Parent, PCWSTR What, HRESULT hr)
{
    WCHAR System[512] = L"";
    PCWSTR Why = NULL;

    switch (hr)
    {
        case SCHED_E_SERVICE_NOT_RUNNING:
            Why = L"The Task Scheduler is off. Turn it on in the Advanced menu.";
            break;
        case SCHED_E_ALREADY_RUNNING:
            Why = L"The task is already running.";
            break;
        case SCHED_E_TASK_DISABLED:
            Why = L"The task is turned off. Check \"Enabled\" in its Properties first.";
            break;
        case SCHED_E_START_ON_DEMAND:
            Why = L"This task may only be started by its schedule.";
            break;
        case SCHED_E_MISSINGNODE:
        case SCHED_E_INVALIDVALUE:
        case SCHED_E_UNEXPECTEDNODE:
            Why = L"Something in the task is missing or doesn't make sense.";
            break;
        case HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS):
            Why = L"There is already a task with that name.";
            break;
        case HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND):
            Why = L"The task, or what it starts, isn't there.";
            break;
        case HRESULT_FROM_WIN32(ERROR_INVALID_NAME):
            Why = L"A task name can't contain any of these: \\ / : * ? \" < > |";
            break;
        case HRESULT_FROM_WIN32(ERROR_NONE_MAPPED):
            Why = L"There is nobody with that user name on this PC.";
            break;
        case HRESULT_FROM_WIN32(ERROR_LOGON_FAILURE):
            Why = L"The user name or the password isn't right.";
            break;
        case HRESULT_FROM_WIN32(ERROR_ACCOUNT_RESTRICTION):
            Why = L"An account without a password can only run tasks while that person is signed in.";
            break;
        case E_ACCESSDENIED:
            Why = L"Only an administrator, or whoever set it up, can do that.";
            break;
    }
    if (!Why)
    {
        if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL,
                            HRESULT_FACILITY(hr) == FACILITY_WIN32 ? HRESULT_CODE(hr) : hr, 0, System, _countof(System),
                            NULL))
        {
            StringCchPrintfW(System, _countof(System), L"Error 0x%08lx.", hr);
        }
        Why = System;
    }
    Ask(Parent, MB_OK | MB_ICONERROR, L"%s\n\n%s", What, Why);
}

void
FormatWhen(TASKTIME Time, PWSTR Buffer, ULONG Size)
{
    WCHAR Clock[64];
    SYSTEMTIME Parts;

    TaskTime_ToSystem(Time, &Parts);
    *Buffer = 0;
    if (GetTimeFormatW(LOCALE_USER_DEFAULT, 0, &Parts, NULL, Clock, _countof(Clock)))
        StringCchCopyW(Buffer, Size, Clock);
    if (GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &Parts, NULL, Clock, _countof(Clock)))
    {
        StringCchCatW(Buffer, Size, L"  ");
        StringCchCatW(Buffer, Size, Clock);
    }
}

void
UserName(PCWSTR Sid, PWSTR Buffer, ULONG Size)
{
    WCHAR Name[256], Domain[256];
    DWORD NameSize = _countof(Name), DomainSize = _countof(Domain);
    SID_NAME_USE Use;
    PSID Binary;

    StringCchCopyW(Buffer, Size, Sid ? Sid : L"");
    if (!Sid || !ConvertStringSidToSidW(Sid, &Binary))
        return;
    if (LookupAccountSidW(NULL, Binary, Name, &NameSize, Domain, &DomainSize, &Use))
    {
        if (!wcscmp(Sid, L"S-1-5-18"))
            StringCchCopyW(Buffer, Size, L"SYSTEM");
        else
            StringCchPrintfW(Buffer, Size, L"%s\\%s", Domain, Name);
    }
    LocalFree(Binary);
}

void
SplitCommand(PCWSTR Line, PWSTR Program, ULONG Size, PCWSTR *Arguments)
{
    WCHAR Expanded[MAX_PATH];
    PCWSTR End, First;
    DWORD Kind;

    while (*Line == L' ')
        ++Line;
    if (*Line == L'"' && (End = wcschr(Line + 1, L'"')))
    {
        StringCchCopyNW(Program, Size, Line + 1, End - Line - 1);
        ++End;
    }
    else
    {
        /* C:\Program Files\Some Program\some.exe argument: the first beginning that is a file */
        First = Line + wcscspn(Line, L" ");
        for (End = First; ; End += 1 + wcscspn(End + 1, L" "))
        {
            StringCchCopyNW(Program, Size, Line, End - Line);
            if (ExpandEnvironmentStringsW(Program, Expanded, _countof(Expanded)) - 1 < _countof(Expanded))
            {
                Kind = GetFileAttributesW(Expanded);
                if (Kind != INVALID_FILE_ATTRIBUTES && !(Kind & FILE_ATTRIBUTE_DIRECTORY))
                    break;
            }
            if (!*End)
            {
                End = First;
                StringCchCopyNW(Program, Size, Line, End - Line);
                break;
            }
        }
    }
    while (*End == L' ')
        ++End;
    *Arguments = End;
}

BOOL
BrowseProgram(HWND Parent, PWSTR Path, ULONG Size)
{
    OPENFILENAMEW Open = { sizeof(Open) };

    *Path = 0;
    Open.hwndOwner = Parent;
    Open.lpstrFilter = L"Programs\0*.exe;*.com;*.bat;*.cmd;*.scr\0All files\0*.*\0";
    Open.lpstrFile = Path;
    Open.nMaxFile = Size;
    Open.lpstrTitle = L"Select Program to Schedule";
    Open.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_EXPLORER;
    return GetOpenFileNameW(&Open);
}

HICON
ProgramIcon(PCWSTR Program, BOOL Small)
{
    WCHAR Path[MAX_PATH], Full[MAX_PATH];
    SHFILEINFOW Info;
    DWORD Length;

    if (!Program || !*Program || ExpandEnvironmentStringsW(Program, Path, _countof(Path)) - 1 >= _countof(Path))
        return NULL;
    Length = SearchPathW(NULL, Path, L".exe", _countof(Full), Full, NULL);
    if (!Length || Length >= _countof(Full))
        return NULL;
    if (!SHGetFileInfoW(Full, 0, &Info, sizeof(Info), SHGFI_ICON | (Small ? SHGFI_SMALLICON : SHGFI_LARGEICON)))
        return NULL;
    return Info.hIcon;
}

HRESULT
LoadTask(PCWSTR Path, PTASKNODE *Root)
{
    PWSTR Xml;
    HRESULT hr;

    *Root = NULL;
    hr = TaskCall_GetXml(Path, &Xml);
    if (FAILED(hr))
        return hr;
    hr = TaskXml_Parse(Xml, Root, NULL, NULL);
    TaskCall_Free(Xml);
    return hr;
}

static INT_PTR CALLBACK
PasswordProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    WCHAR Again[256];
    PWSTR Buffer;

    switch (Msg)
    {
        case WM_INITDIALOG:
            SetWindowLongPtrW(hDlg, DWLP_USER, lParam);
            SendDlgItemMessageW(hDlg, IDC_PASSWORD, EM_LIMITTEXT, _countof(Again) - 1, 0);
            SendDlgItemMessageW(hDlg, IDC_CONFIRM, EM_LIMITTEXT, _countof(Again) - 1, 0);
            return TRUE;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDCANCEL)
            {
                EndDialog(hDlg, FALSE);
            }
            else if (LOWORD(wParam) == IDOK)
            {
                Buffer = (PWSTR)GetWindowLongPtrW(hDlg, DWLP_USER);
                GetDlgItemTextW(hDlg, IDC_PASSWORD, Buffer, _countof(Again));
                GetDlgItemTextW(hDlg, IDC_CONFIRM, Again, _countof(Again));
                if (wcscmp(Buffer, Again))
                    Ask(hDlg, MB_OK | MB_ICONWARNING, L"The two passwords aren't the same. Type them again.");
                else
                    EndDialog(hDlg, TRUE);
                SecureZeroMemory(Again, sizeof(Again));
            }
            return TRUE;
    }
    return FALSE;
}

/* Buffer takes 256 characters */
BOOL
AskPassword(HWND Parent, PWSTR Buffer, ULONG Size)
{
    if (Size < 256)
        return FALSE;
    return DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_PASSWORD), Parent, PasswordProc, (LPARAM)Buffer) == TRUE;
}
