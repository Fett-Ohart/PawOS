/*
 * PROJECT:     PawOS task service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Starting programs as the right user, and keeping an eye on them
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"


WINE_DEFAULT_DEBUG_CHANNEL(schedsvc);

/* Without a limit of its own a task may take three days, as in Windows */
#define DEFAULT_LIMIT   (72 * 3600)

/* Users **********************************************************************/

BOOL
IsSystemSid(PCWSTR Sid)
{
    return !wcscmp(Sid, L"S-1-5-18");
}

/* From a name, in any of the ways programs write it, to a SID */
BOOL
ResolveUser(PCWSTR Name, PWSTR Sid, ULONG Size)
{
    static const struct { PCWSTR Name; PCWSTR Sid; } Known[] =
    {
        { L"SYSTEM", L"S-1-5-18" }, { L"LocalSystem", L"S-1-5-18" }, { L"NT AUTHORITY\\SYSTEM", L"S-1-5-18" },
        { L"LocalService", L"S-1-5-19" }, { L"LOCAL SERVICE", L"S-1-5-19" },
        { L"NT AUTHORITY\\LocalService", L"S-1-5-19" }, { L"NT AUTHORITY\\LOCAL SERVICE", L"S-1-5-19" },
        { L"NetworkService", L"S-1-5-20" }, { L"NETWORK SERVICE", L"S-1-5-20" },
        { L"NT AUTHORITY\\NetworkService", L"S-1-5-20" }, { L"NT AUTHORITY\\NETWORK SERVICE", L"S-1-5-20" },
        { L"BUILTIN\\Users", L"S-1-5-32-545" }, { L"Users", L"S-1-5-32-545" },
        { L"BUILTIN\\Administrators", L"S-1-5-32-544" }, { L"Administrators", L"S-1-5-32-544" },
        { L"INTERACTIVE", L"S-1-5-4" }, { L"NT AUTHORITY\\INTERACTIVE", L"S-1-5-4" },
    };
    BYTE Buffer[SECURITY_MAX_SID_SIZE];
    WCHAR Domain[256];
    DWORD SidSize = sizeof(Buffer), DomainSize = _countof(Domain);
    SID_NAME_USE Use;
    PSID Parsed;
    PWSTR Text;
    ULONG i;
    BOOL Good;

    if (!_wcsnicmp(Name, L"S-1-", 4))
    {
        if (!ConvertStringSidToSidW(Name, &Parsed))
            return FALSE;
        Good = ConvertSidToStringSidW(Parsed, &Text);
        LocalFree(Parsed);
    }
    else
    {
        for (i = 0; i < _countof(Known); ++i)
        {
            if (!_wcsicmp(Name, Known[i].Name))
                return SUCCEEDED(StringCchCopyW(Sid, Size, Known[i].Sid));
        }
        if (Name[0] == L'.' && Name[1] == L'\\')
            Name += 2;
        if (!LookupAccountNameW(NULL, Name, Buffer, &SidSize, Domain, &DomainSize, &Use) || Use == SidTypeDomain)
            return FALSE;
        Good = ConvertSidToStringSidW(Buffer, &Text);
    }
    if (!Good)
        return FALSE;
    Good = SUCCEEDED(StringCchCopyW(Sid, Size, Text));
    LocalFree(Text);
    return Good;
}

static BOOL
IsInGroup(HANDLE Token, PCWSTR Group)
{
    HANDLE Impersonation;
    BOOL Member = FALSE;
    PSID Sid;

    if (!ConvertStringSidToSidW(Group, &Sid))
        return FALSE;
    if (DuplicateTokenEx(Token, TOKEN_QUERY, NULL, SecurityIdentification, TokenImpersonation, &Impersonation))
    {
        if (!CheckTokenMembership(Impersonation, Sid, &Member))
            Member = FALSE;
        CloseHandle(Impersonation);
    }
    LocalFree(Sid);
    return Member;
}

static BOOL
SidOf(HANDLE Token, PWSTR Sid, ULONG Size)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD Got;
    PWSTR Text;
    BOOL Good;

    if (!GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Got) ||
        !ConvertSidToStringSidW(((PTOKEN_USER)Buffer)->User.Sid, &Text))
    {
        return FALSE;
    }
    Good = SUCCEEDED(StringCchCopyW(Sid, Size, Text));
    LocalFree(Text);
    return Good;
}

/* Calls back for every process of somebody who sits at the PC. Shell: only for the one with the taskbar. */
typedef BOOL (*TOKENFOUND)(HANDLE Token, PCWSTR Sid, void *Context);

static void
ForEachToken(BOOL Shell, TOKENFOUND Found, void *Context)
{
    PROCESSENTRY32W Entry = { sizeof(Entry) };
    WCHAR Sid[SECURITY_MAX_SID_SIZE * 3];
    HANDLE Snapshot, Process, Token;
    BOOL More, GoOn = TRUE;

    Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (Snapshot == INVALID_HANDLE_VALUE)
        return;
    for (More = Process32FirstW(Snapshot, &Entry); More && GoOn; More = Process32NextW(Snapshot, &Entry))
    {
        if (!Entry.th32ProcessID || (Shell && _wcsicmp(Entry.szExeFile, L"explorer.exe")))
            continue;
        Process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, Entry.th32ProcessID);
        if (!Process)
            continue;
        if (OpenProcessToken(Process, TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY, &Token))
        {
            if (SidOf(Token, Sid, _countof(Sid)) && wcsncmp(Sid, L"S-1-5-18", 9) &&
                (Shell || IsInGroup(Token, L"S-1-5-4")))
            {
                GoOn = Found(Token, Sid, Context);
            }
            CloseHandle(Token);
        }
        CloseHandle(Process);
    }
    CloseHandle(Snapshot);
}

typedef struct _WANTED
{
    PCWSTR User;                /* NULL for anybody */
    PCWSTR Group;               /* NULL for any */
    HANDLE Token;
} WANTED;

static BOOL
TakeToken(HANDLE Token, PCWSTR Sid, void *Context)
{
    WANTED *Wanted = Context;

    if ((Wanted->User && wcscmp(Wanted->User, Sid)) || (Wanted->Group && !IsInGroup(Token, Wanted->Group)))
        return TRUE;
    if (!DuplicateTokenEx(Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Wanted->Token))
        Wanted->Token = NULL;
    return Wanted->Token == NULL;
}

/* Logons we know about. One that we don't is somebody who just logged on. */
static LUID g_Logons[64];
static ULONG g_LogonCount;

static BOOL
SeeLogon(HANDLE Token, PCWSTR Sid, void *Context)
{
    TOKEN_STATISTICS Statistics;
    DWORD Size, Session = 0;
    ULONG i;

    if (!GetTokenInformation(Token, TokenStatistics, &Statistics, sizeof(Statistics), &Size))
        return TRUE;
    for (i = 0; i < min(g_LogonCount, _countof(g_Logons)); ++i)
    {
        if (RtlEqualLuid(&g_Logons[i], &Statistics.AuthenticationId))
            return TRUE;
    }
    g_Logons[g_LogonCount++ % _countof(g_Logons)] = Statistics.AuthenticationId;
    if (*(BOOL *)Context)
        return TRUE;
    GetTokenInformation(Token, TokenSessionId, &Session, sizeof(Session), &Size);
    TRACE("%S logged on\n", Sid);
    FireAll(TaskWhenLogon, Sid, Session);
    return TRUE;
}

/* First: only remember who is there */
void
CheckLogons(BOOL First)
{
    ForEachToken(TRUE, SeeLogon, &First);
}

/* Programs look for APPDATA. Winlogon sets it for people who sign in, nobody does it for a task. */
static void
SetAppData(HKEY User)
{
    static const struct { PCWSTR Name, Folder; } Folders[] =
        { { L"APPDATA", L"AppData" }, { L"LOCALAPPDATA", L"Local AppData" } };
    HKEY From, To;
    WCHAR Path[MAX_PATH + 1];
    DWORD Size, i;

    if (RegOpenKeyExW(User, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Folders",
                      0, KEY_READ, &From) != ERROR_SUCCESS)
    {
        return;
    }
    if (RegCreateKeyExW(User, L"Volatile Environment", 0, NULL, REG_OPTION_VOLATILE, KEY_WRITE,
                        NULL, &To, NULL) == ERROR_SUCCESS)
    {
        for (i = 0; i < _countof(Folders); ++i)
        {
            Size = MAX_PATH * sizeof(WCHAR);
            ZeroMemory(Path, sizeof(Path));
            if (RegQueryValueExW(From, Folders[i].Folder, NULL, NULL, (BYTE *)Path, &Size) == ERROR_SUCCESS && *Path)
                RegSetValueExW(To, Folders[i].Name, 0, REG_SZ, (BYTE *)Path, (wcslen(Path) + 1) * sizeof(WCHAR));
        }
        RegCloseKey(To);
    }
    RegCloseKey(From);
}

static HRESULT
LogonAs(PCWSTR SidText, HANDLE *Token, HANDLE *Profile)
{
    WCHAR Name[256], Domain[256];
    DWORD NameSize = _countof(Name), DomainSize = _countof(Domain), Type = LOGON32_LOGON_BATCH;
    PROFILEINFOW Info = { sizeof(Info) };
    PWSTR Password = NULL;
    SID_NAME_USE Use;
    HRESULT hr = S_OK;
    PSID Sid;
    BOOL Good, Service = !wcscmp(SidText, L"S-1-5-19") || !wcscmp(SidText, L"S-1-5-20");

    if (Service)
    {
        StringCchCopyW(Domain, _countof(Domain), L"NT AUTHORITY");
        StringCchCopyW(Name, _countof(Name), SidText[7] == L'9' ? L"LocalService" : L"NetworkService");
        Type = LOGON32_LOGON_SERVICE;
    }
    else
    {
        Password = GetPassword(SidText);
        if (!Password)
            return SCHED_E_USER_NOT_LOGGED_ON;
        Good = ConvertStringSidToSidW(SidText, &Sid);
        if (Good)
        {
            Good = LookupAccountSidW(NULL, Sid, Name, &NameSize, Domain, &DomainSize, &Use);
            LocalFree(Sid);
        }
        if (!Good)
            hr = SCHED_E_ACCOUNT_NAME_NOT_FOUND;
    }
    if (SUCCEEDED(hr) && !LogonUserW(Name, Domain, Password ? Password : L"", Type, LOGON32_PROVIDER_DEFAULT, Token))
        hr = HRESULT_FROM_WIN32(GetLastError());
    if (Password)
    {
        SecureZeroMemory(Password, wcslen(Password) * sizeof(WCHAR));
        TaskMem_Free(Password);
    }
    if (SUCCEEDED(hr))
    {
        Info.lpUserName = Name;
        Info.dwFlags = PI_NOUI;
        if (LoadUserProfileW(*Token, &Info))
        {
            *Profile = Info.hProfile;
            SetAppData(Info.hProfile);
        }
    }
    return hr;
}

/* The token a task runs with. Token stays NULL for the system itself; Desktop: its user sees it. */
static HRESULT
FindToken(PTASK Task, PRUN Run, BOOL *Desktop)
{
    PTASKNODE Principal = TaskNode_Find(Task->Root, L"Principals/Principal");
    WANTED Wanted = { TaskNode_Get(Principal, L"UserId"), TaskNode_Get(Principal, L"GroupId"), NULL };
    PCWSTR LogonType = TaskNode_Get(Principal, L"LogonType");
    HRESULT hr;

    *Desktop = FALSE;
    if (Wanted.User && !*Wanted.User)
        Wanted.User = NULL;
    if (Wanted.Group && !*Wanted.Group)
        Wanted.Group = NULL;
    /* The service writes in who set the task up if it doesn't say, see RegisterTask */
    if (!Wanted.User && !Wanted.Group)
        Wanted.User = Task->Owner;
    if (Wanted.User)
    {
        Wanted.Group = NULL;
        StringCchCopyW(Run->User, _countof(Run->User), Wanted.User);
        if (IsSystemSid(Wanted.User))
            return S_OK;
    }

    if (!Wanted.User || (wcscmp(Wanted.User, L"S-1-5-19") && wcscmp(Wanted.User, L"S-1-5-20")))
    {
        ForEachToken(TRUE, TakeToken, &Wanted);
        if (!Wanted.Token)
            ForEachToken(FALSE, TakeToken, &Wanted);
        if (Wanted.Token)
        {
            *Desktop = TRUE;
            Run->Token = Wanted.Token;
            SidOf(Run->Token, Run->User, _countof(Run->User));
            return S_OK;
        }
        if (!Wanted.User || (LogonType && !wcscmp(LogonType, L"InteractiveToken")))
            return SCHED_E_USER_NOT_LOGGED_ON;
    }
    hr = LogonAs(Wanted.User, &Run->Token, &Run->Profile);
    return hr;
}

/* Programs *******************************************************************/

/* %SystemRoot% and so on as the user has them. Free with TaskMem_Free. */
static PWSTR
Expand(PRUN Run, PCWSTR Text)
{
    ULONG Size = 32767;
    PWSTR Result, Final, Arg;
    size_t Length;
    BOOL Good;

    if (!Text)
        return NULL;
    Result = TaskMem_Alloc(Size * sizeof(WCHAR));
    if (!Result)
        return NULL;
    if (Run->Token)
        Good = ExpandEnvironmentStringsForUserW(Run->Token, Text, Result, Size);
    else
        Good = ExpandEnvironmentStringsW(Text, Result, Size) != 0;
    if (!Good)
        StringCchCopyW(Result, Size, Text);

    /* What a program gave to IRegisteredTask::Run */
    Arg = wcsstr(Result, L"$(Arg0)");
    if (Arg)
    {
        Length = wcslen(Result) + (Run->Argument ? wcslen(Run->Argument) : 0) + 1;
        Final = TaskMem_Alloc(Length * sizeof(WCHAR));
        if (Final)
        {
            *Arg = 0;
            StringCchPrintfW(Final, Length, L"%s%s%s", Result, Run->Argument ? Run->Argument : L"", Arg + 7);
            TaskMem_Free(Result);
            Result = Final;
        }
    }
    return Result;
}

static DWORD
PriorityClass(PTASKNODE Root)
{
    LONG Priority = TaskNode_GetInt(Root, L"Settings/Priority", 7);

    return Priority <= 1 ? HIGH_PRIORITY_CLASS : Priority <= 3 ? ABOVE_NORMAL_PRIORITY_CLASS :
           Priority <= 6 ? NORMAL_PRIORITY_CLASS : Priority <= 8 ? BELOW_NORMAL_PRIORITY_CLASS : IDLE_PRIORITY_CLASS;
}

static void CALLBACK
ProgramEnded(PVOID Context, BOOLEAN TimedOut)
{
    SetEvent(g_Wake);
}

static HRESULT
StartProgram(PRUN Run, PTASKNODE Action, BOOL Desktop)
{
    static WCHAR DesktopName[] = L"WinSta0\\Default";
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Info = { 0 };
    PWSTR Command, Arguments, Directory, Line = NULL;
    PVOID Environment = NULL;
    WCHAR System[MAX_PATH];
    size_t Size;
    DWORD Flags, Error = ERROR_SUCCESS, Try;
    PCWSTR Quote;
    BOOL Good = FALSE;

    if (wcscmp(Action->Name, L"Exec"))
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

    Command = Expand(Run, TaskNode_Get(Action, L"Command"));
    Arguments = Expand(Run, TaskNode_Get(Action, L"Arguments"));
    Directory = Expand(Run, TaskNode_Get(Action, L"WorkingDirectory"));
    if (!Command)
        goto Done;
    if (Directory)
        PathUnquoteSpacesW(Directory);
    GetSystemDirectoryW(System, _countof(System));
    Size = wcslen(Command) + (Arguments ? wcslen(Arguments) : 0) + MAX_PATH + 64;
    Line = TaskMem_Alloc(Size * sizeof(WCHAR));
    if (!Line)
        goto Done;
    CreateEnvironmentBlock(&Environment, Run->Token, FALSE);

    Startup.dwFlags = STARTF_USESHOWWINDOW;
    Startup.wShowWindow = SW_SHOWNORMAL;
    if (Desktop)
        Startup.lpDesktop = DesktopName;
    Flags = PriorityClass(Run->Root) | (Desktop ? CREATE_NEW_CONSOLE : CREATE_NO_WINDOW) |
            CREATE_DEFAULT_ERROR_MODE;
    if (Environment)
        Flags |= CREATE_UNICODE_ENVIRONMENT;

    /* First as a program. What isn't one gets opened with its program, like a double-click. */
    Quote = *Command == L'"' ? L"" : L"\"";
    for (Try = 0; Try < 2 && !Good; ++Try)
    {
        if (Try && Error != ERROR_BAD_EXE_FORMAT)
            break;
        StringCchPrintfW(Line, Size, Try ? L"\"%s\\rundll32.exe\" shell32.dll,ShellExec_RunDLL %s%s%s%s%s" :
                         L"%.0s%s%s%s%s%s", System, Quote, Command, Quote,
                         Arguments && *Arguments ? L" " : L"", Arguments ? Arguments : L"");

        if (Run->Token)
        {
            Good = CreateProcessAsUserW(Run->Token, NULL, Line, NULL, NULL, FALSE, Flags, Environment,
                                        Directory && *Directory ? Directory : System, &Startup, &Info);
        }
        else
        {
            Good = CreateProcessW(NULL, Line, NULL, NULL, FALSE, Flags, Environment,
                                  Directory && *Directory ? Directory : System, &Startup, &Info);
        }
        if (!Good)
            Error = GetLastError();
    }
    if (Good)
    {
        Error = ERROR_SUCCESS;
        CloseHandle(Info.hThread);
        Run->Process = Info.hProcess;
        Run->Pid = Info.dwProcessId;
        TaskMem_Free(Run->Command);
        Run->Command = TaskMem_Dup(Command);
        if (!RegisterWaitForSingleObject(&Run->Wait, Run->Process, ProgramEnded, NULL, INFINITE, WT_EXECUTEONLYONCE))
            Run->Wait = NULL;   /* the engine looks once a minute anyway */
        LogLine(Run->Path, L"Started %.400s", Command);
    }
    else
    {
        LogLine(Run->Path, L"Could not start %.400s (error %lu)", Command, Error);
    }

Done:
    if (Environment)
        DestroyEnvironmentBlock(Environment);
    TaskMem_Free(Line);
    TaskMem_Free(Command);
    TaskMem_Free(Arguments);
    TaskMem_Free(Directory);
    if (Good)
        return S_OK;
    return Error ? HRESULT_FROM_WIN32(Error) : E_OUTOFMEMORY;
}

static PTASKNODE
ActionNumber(PTASKNODE Root, ULONG Number)
{
    PTASKNODE Node = TaskNode_Find(Root, L"Actions");

    for (Node = Node ? Node->Child : NULL; Node && Number; Node = Node->Next)
        --Number;
    return Node;
}

static void
CloseProgram(PRUN Run)
{
    if (Run->Wait)
        UnregisterWait(Run->Wait);
    if (Run->Process)
        CloseHandle(Run->Process);
    Run->Wait = Run->Process = NULL;
}

static void
FreeRun(PRUN Run)
{
    CloseProgram(Run);
    if (Run->Profile)
        UnloadUserProfile(Run->Token, Run->Profile);
    if (Run->Token)
        CloseHandle(Run->Token);
    TaskNode_Release(Run->Root);
    TaskMem_Free(Run->Argument);
    TaskMem_Free(Run->Command);
    TaskMem_Free(Run);
}

HRESULT
StartRun(PTASK Task, PCWSTR Argument, BOOL StopOnActivity, PRUN *Result)
{
    FILETIME Now;
    PCWSTR Text;
    ULONG Limit = DEFAULT_LIMIT;
    BOOL Desktop;
    HRESULT hr;
    PRUN Run;

    *Result = NULL;
    Run = TaskMem_Alloc(sizeof(*Run));
    if (!Run)
        return E_OUTOFMEMORY;
    Run->Root = TaskNode_AddRef(Task->Root);
    Run->Argument = TaskMem_Dup(Argument);
    Run->StopOnActivity = StopOnActivity;
    StringCchCopyW(Run->Path, _countof(Run->Path), Task->Path);
    UuidCreate(&Run->Id);

    hr = FindToken(Task, Run, &Desktop);
    if (SUCCEEDED(hr))
        hr = StartProgram(Run, ActionNumber(Run->Root, 0), Desktop);
    else if (hr != SCHED_E_USER_NOT_LOGGED_ON)
        LogLine(Task->Path, L"Could not start, no way in as its user (error 0x%lx)", hr);
    if (hr != SCHED_E_USER_NOT_LOGGED_ON || !Task->Waiting)
    {
        GetSystemTimeAsFileTime(&Now);
        if (SUCCEEDED(hr))
            Task->LastRun = ((ULONGLONG)Now.dwHighDateTime << 32) | Now.dwLowDateTime;
        Task->LastResult = SUCCEEDED(hr) ? (DWORD)SCHED_S_TASK_RUNNING : (DWORD)hr;
        SaveTaskState(Task);
    }
    if (FAILED(hr))
    {
        FreeRun(Run);
        return hr;
    }

    Text = TaskNode_Get(Run->Root, L"Settings/ExecutionTimeLimit");
    if (Text && !TaskSpan_Parse(Text, &Limit))
        Limit = DEFAULT_LIMIT;
    if (Limit)
        Run->Deadline = TaskTime_Now() + Limit * TASK_SECOND;
    Run->Task = Task;
    InsertTailList(&g_Runs, &Run->Entry);
    *Result = Run;
    return S_OK;
}

/* The program and what it started, youngest first */
static void
StopTree(HANDLE Snapshot, DWORD Pid, ULONG Depth)
{
    PROCESSENTRY32W Entry = { sizeof(Entry) };
    FILETIME Mine, Theirs, Unused;
    HANDLE Process, Child;
    BOOL More, Younger;

    Process = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_INFORMATION, FALSE, Pid);
    if (!Process)
        return;
    for (More = Process32FirstW(Snapshot, &Entry); More && Depth < 8; More = Process32NextW(Snapshot, &Entry))
    {
        if (Entry.th32ParentProcessID != Pid || Entry.th32ProcessID == Pid)
            continue;
        /* A number gets used again, so somebody older isn't a child */
        Child = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, Entry.th32ProcessID);
        if (!Child)
            continue;
        Younger = GetProcessTimes(Process, &Mine, &Unused, &Unused, &Unused) &&
                  GetProcessTimes(Child, &Theirs, &Unused, &Unused, &Unused) && CompareFileTime(&Mine, &Theirs) <= 0;
        CloseHandle(Child);
        if (Younger)
            StopTree(Snapshot, Entry.th32ProcessID, Depth + 1);
    }
    TerminateProcess(Process, (UINT)SCHED_S_TASK_TERMINATED);
    CloseHandle(Process);
}

void
StopRun(PRUN Run)
{
    HANDLE Snapshot;

    Run->Stopped = TRUE;
    Run->Deadline = TASK_NEVER;
    Run->StopOnActivity = FALSE;
    if (!Run->Process || WaitForSingleObject(Run->Process, 0) == WAIT_OBJECT_0)
        return;
    LogLine(Run->Path, L"Stopped");
    Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (Snapshot != INVALID_HANDLE_VALUE)
    {
        StopTree(Snapshot, Run->Pid, 0);
        CloseHandle(Snapshot);
    }
    TerminateProcess(Run->Process, (UINT)SCHED_S_TASK_TERMINATED);
}

/* What is over, what comes next, what takes too long */
void
CheckRuns(BOOL Idle)
{
    PLIST_ENTRY Entry, Following;
    TASKTIME Now = TaskTime_Now();
    PTASKNODE Action;
    DWORD Code;
    PRUN Run;

    for (Entry = g_Runs.Flink; Entry != &g_Runs; Entry = Following)
    {
        Following = Entry->Flink;
        Run = CONTAINING_RECORD(Entry, RUN, Entry);
        if (WaitForSingleObject(Run->Process, 0) != WAIT_OBJECT_0)
        {
            if (Run->Deadline != TASK_NEVER && Now >= Run->Deadline)
            {
                LogLine(Run->Path, L"Took longer than it may");
                StopRun(Run);
            }
            else if (Run->StopOnActivity && !Idle)
            {
                LogLine(Run->Path, L"Somebody is using the computer again");
                StopRun(Run);
            }
            continue;
        }
        if (!GetExitCodeProcess(Run->Process, &Code))
            Code = 0;
        CloseProgram(Run);
        if (Run->Stopped)
        {
            Code = SCHED_S_TASK_TERMINATED;
        }
        else
        {
            LogLine(Run->Path, L"Finished with code %lu", Code);
            Action = ActionNumber(Run->Root, ++Run->Action);
            if (Action && SUCCEEDED(StartProgram(Run, Action, Run->Token && !Run->Profile)))
                continue;
        }
        if (Run->Task)
        {
            Run->Task->LastResult = Code;
            SaveTaskState(Run->Task);
        }
        RemoveEntryList(&Run->Entry);
        FreeRun(Run);
    }
}

ULONG
CountRuns(PTASK Task)
{
    PLIST_ENTRY Entry;
    ULONG Count = 0;

    for (Entry = g_Runs.Flink; Entry != &g_Runs; Entry = Entry->Flink)
    {
        if (CONTAINING_RECORD(Entry, RUN, Entry)->Task == Task)
            ++Count;
    }
    return Count;
}

void
ForgetTask(PTASK Task)
{
    PLIST_ENTRY Entry;

    for (Entry = g_Runs.Flink; Entry != &g_Runs; Entry = Entry->Flink)
    {
        if (CONTAINING_RECORD(Entry, RUN, Entry)->Task == Task)
            CONTAINING_RECORD(Entry, RUN, Entry)->Task = NULL;
    }
}
