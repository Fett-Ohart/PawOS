/*
 * PROJECT:     PawOS wevtutil
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads, saves and clears the event logs
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winuser.h>
#include <conutils.h>

#define LOGS L"SYSTEM\\CurrentControlSet\\Services\\EventLog"

static const WCHAR g_Usage[] =
    L"Reads, saves and clears the event logs.\n\n"
    L"wevtutil el                          names of the logs\n"
    L"wevtutil gli LOG                     how many entries a log has\n"
    L"wevtutil qe LOG [/c:NUMBER] [/rd:true] [/errors]\n"
    L"                                     entries as text; /rd:true starts with the newest\n"
    L"wevtutil epl LOG FILE.evt            saves a log\n"
    L"wevtutil cl LOG [/bu:FILE.evt]       clears a log, after saving it\n";

static int
Fail(PCWSTR What)
{
    DWORD Error = GetLastError();
    ConPrintf(StdErr, L"%ls: error %lu\n", What, Error);
    return Error ? (int)Error : 1;
}

/* OpenEventLog gives out "Application" for names that don't exist, better say so */
static HANDLE
Open(PCWSTR Log)
{
    WCHAR Key[512];
    HKEY hKey;

    if (wcslen(Log) > 200)
        return NULL;
    wsprintfW(Key, LOGS L"\\%s", Log);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Key, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
    {
        SetLastError(ERROR_FILE_NOT_FOUND);
        return NULL;
    }
    RegCloseKey(hKey);
    return OpenEventLogW(NULL, Log);
}

static int
List(VOID)
{
    WCHAR Name[256];
    HKEY hKey;
    DWORD i;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, LOGS, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return 1;
    for (i = 0; RegEnumKeyW(hKey, i, Name, _countof(Name)) == ERROR_SUCCESS; ++i)
        ConPrintf(StdOut, L"%ls\n", Name);
    RegCloseKey(hKey);
    return 0;
}

/* The words of an event are in a file of the program that wrote it */
static PWSTR
Message(PCWSTR Log, PCWSTR Source, const EVENTLOGRECORD *Record, PWSTR *Strings)
{
    WCHAR Key[1024], Files[1024], Path[1024], *File, *Next;
    DWORD Size = sizeof(Files) - sizeof(WCHAR);
    PWSTR Text = NULL;
    HMODULE Module;
    HKEY hKey;

    if (wcslen(Log) + wcslen(Source) > 800)
        return NULL;
    wsprintfW(Key, LOGS L"\\%s\\%s", Log, Source);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Key, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return NULL;
    ZeroMemory(Files, sizeof(Files));
    if (RegQueryValueExW(hKey, L"EventMessageFile", NULL, NULL, (PBYTE)Files, &Size) != ERROR_SUCCESS)
        *Files = 0;
    RegCloseKey(hKey);

    for (File = Files; File && *File && !Text; File = Next)
    {
        if ((Next = wcschr(File, L';')))
            *Next++ = 0;
        ExpandEnvironmentStringsW(File, Path, _countof(Path));
        Module = LoadLibraryExW(Path, NULL, LOAD_LIBRARY_AS_DATAFILE);
        if (!Module)
            continue;
        FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_ARGUMENT_ARRAY,
                       Module, Record->EventID, 0, (PWSTR)&Text, 0, (va_list *)Strings);
        FreeLibrary(Module);
    }
    return Text;
}

static PCWSTR
Level(WORD Type)
{
    switch (Type)
    {
        case EVENTLOG_ERROR_TYPE: return L"Error";
        case EVENTLOG_WARNING_TYPE: return L"Warning";
        case EVENTLOG_AUDIT_SUCCESS: return L"Audit success";
        case EVENTLOG_AUDIT_FAILURE: return L"Audit failure";
        default: return L"Information";
    }
}

static VOID
Show(PCWSTR Log, const EVENTLOGRECORD *Record, DWORD Number)
{
    PCWSTR Source = (PCWSTR)(Record + 1), Computer = Source + wcslen(Source) + 1;
    PWSTR Strings[100], p = (PWSTR)((PBYTE)Record + Record->StringOffset), Text;
    ULONGLONG Time = (ULONGLONG)Record->TimeGenerated * 10000000 + 116444736000000000ULL;
    FILETIME Utc = { (DWORD)Time, (DWORD)(Time >> 32) }, Local;
    SYSTEMTIME When;
    DWORD i;

    for (i = 0; i < _countof(Strings); ++i)
    {
        Strings[i] = L"";
        if (i < Record->NumStrings)
        {
            Strings[i] = p;
            p += wcslen(p) + 1;
        }
    }
    FileTimeToLocalFileTime(&Utc, &Local);
    FileTimeToSystemTime(&Local, &When);

    ConPrintf(StdOut, L"Event[%lu]\n  Log Name: %ls\n  Source: %ls\n  Date: %04u-%02u-%02uT%02u:%02u:%02u\n  Event ID: %lu\n  Level: %ls\n  Computer: %ls\n",
              Number, Log, Source, When.wYear, When.wMonth, When.wDay, When.wHour, When.wMinute, When.wSecond,
              Record->EventID & 0xFFFF, Level(Record->EventType), Computer);
    ConPuts(StdOut, L"  Description:\n");
    if ((Text = Message(Log, Source, Record, Strings)))
    {
        ConPrintf(StdOut, L"%ls\n", Text);
        LocalFree(Text);
    }
    else
    {
        for (i = 0; i < Record->NumStrings && i < _countof(Strings); ++i)
            ConPrintf(StdOut, L"%ls\n", Strings[i]);
        if (!Record->NumStrings)
            ConPuts(StdOut, L"(no text)\n");
        ConPuts(StdOut, L"\n");
    }
}

static int
Query(PCWSTR Log, DWORD Count, BOOL Newest, BOOL Errors)
{
    DWORD Size = 0x40000, Read, Needed, Number = 0;
    PBYTE Buffer = malloc(Size), p;
    HANDLE hLog = Open(Log);

    if (!hLog || !Buffer)
        return Fail(Log);
    while (Number < Count)
    {
        if (!ReadEventLogW(hLog, EVENTLOG_SEQUENTIAL_READ | (Newest ? EVENTLOG_BACKWARDS_READ : EVENTLOG_FORWARDS_READ),
                           0, Buffer, Size, &Read, &Needed))
        {
            if (GetLastError() == ERROR_HANDLE_EOF)
                break;
            CloseEventLog(hLog);
            return Fail(L"Reading the log");
        }
        for (p = Buffer; p < Buffer + Read && Number < Count; p += ((EVENTLOGRECORD *)p)->Length)
        {
            EVENTLOGRECORD *Record = (EVENTLOGRECORD *)p;

            if (Record->Length < sizeof(*Record))
                break;
            if (Errors && Record->EventType != EVENTLOG_ERROR_TYPE && Record->EventType != EVENTLOG_WARNING_TYPE)
                continue;
            Show(Log, Record, Number++);
        }
    }
    CloseEventLog(hLog);
    free(Buffer);
    if (!Number)
        ConPuts(StdOut, L"Nothing there.\n");
    return 0;
}

static BOOL
Is(PCWSTR Text, PCWSTR Short, PCWSTR Long)
{
    return !_wcsicmp(Text, Short) || !_wcsicmp(Text, Long);
}

int
wmain(int argc, WCHAR *argv[])
{
    PCWSTR Command = argc > 1 ? argv[1] : L"", Backup = NULL;
    DWORD Count = MAXDWORD, Entries = 0;
    BOOL Newest = FALSE, Errors = FALSE, Ok;
    HANDLE hLog;
    int a;

    ConInitStdStreams();
    if (Is(Command, L"el", L"enum-logs"))
        return List();
    if (argc < 3)
    {
        ConPuts(StdOut, g_Usage);
        return argc < 2 || !wcscmp(Command, L"/?") ? 0 : 1;
    }

    if (Is(Command, L"qe", L"query-events"))
    {
        for (a = 3; a < argc; ++a)
        {
            if (!_wcsnicmp(argv[a], L"/c:", 3)) Count = wcstoul(argv[a] + 3, NULL, 10);
            else if (!_wcsnicmp(argv[a], L"/count:", 7)) Count = wcstoul(argv[a] + 7, NULL, 10);
            else if (!_wcsicmp(argv[a], L"/rd:true") || !_wcsicmp(argv[a], L"/reversedirection:true")) Newest = TRUE;
            else if (!_wcsicmp(argv[a], L"/rd:false") || !_wcsicmp(argv[a], L"/f:text") || !_wcsicmp(argv[a], L"/format:text")) continue;
            else if (!_wcsicmp(argv[a], L"/errors")) Errors = TRUE;
            else
            {
                ConPrintf(StdErr, L"Not known here: %ls\n", argv[a]);
                return 1;
            }
        }
        return Query(argv[2], Count, Newest, Errors);
    }

    if (!(hLog = Open(argv[2])))
        return Fail(argv[2]);
    if (Is(Command, L"gli", L"get-log-info"))
    {
        Ok = GetNumberOfEventLogRecords(hLog, &Entries);
        if (Ok)
            ConPrintf(StdOut, L"numberOfLogRecords: %lu\n", Entries);
    }
    else if (Is(Command, L"epl", L"export-log") && argc > 3)
    {
        Ok = BackupEventLogW(hLog, argv[3]);
    }
    else if (Is(Command, L"cl", L"clear-log"))
    {
        if (argc > 3 && !_wcsnicmp(argv[3], L"/bu:", 4))
            Backup = argv[3] + 4;
        Ok = ClearEventLogW(hLog, Backup);
    }
    else
    {
        ConPuts(StdOut, g_Usage);
        CloseEventLog(hLog);
        return 1;
    }
    a = Ok ? 0 : Fail(argv[2]);
    CloseEventLog(hLog);
    return a;
}
