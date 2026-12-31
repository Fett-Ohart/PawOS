/*
 * PROJECT:     PawOS task service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What programs can ask for, through taskschd.dll
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(schedsvc);

#define E_NO_SUCH_TASK  HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)

DWORD WINAPI
RpcThreadRoutine(LPVOID Parameter)
{
    RPC_STATUS Status;

    /* Already there if the service was stopped and started again */
    Status = RpcServerUseProtseqEpW(L"ncacn_np", 20, PAWTASK_PIPE, NULL);
    if (Status != RPC_S_OK && Status != RPC_S_DUPLICATE_ENDPOINT)
        ERR("RpcServerUseProtseqEpW() failed (Status %lx)\n", Status);
    Status = RpcServerRegisterIf(pawtask_v1_0_s_ifspec, NULL, NULL);
    if (Status != RPC_S_OK)
        ERR("RpcServerRegisterIf() failed (Status %lx)\n", Status);
    Status = RpcServerRegisterIf(atsvc_v1_0_s_ifspec, NULL, NULL);
    if (Status != RPC_S_OK)
        ERR("RpcServerRegisterIf() failed (Status %lx)\n", Status);
    /* Other services in this process may be listening */
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    if (Status != RPC_S_OK && Status != RPC_S_ALREADY_LISTENING)
        ERR("RpcServerListen() failed (Status %lx)\n", Status);
    return 0;
}

void __RPC_FAR * __RPC_USER midl_user_allocate(SIZE_T len)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, len);
}

void __RPC_USER midl_user_free(void __RPC_FAR * ptr)
{
    HeapFree(GetProcessHeap(), 0, ptr);
}

PWSTR
RpcDup(PCWSTR Text)
{
    SIZE_T Size = (wcslen(Text) + 1) * sizeof(WCHAR);
    PWSTR Copy = midl_user_allocate(Size);

    if (Copy)
        memcpy(Copy, Text, Size);
    return Copy;
}

/* Says who asks, and takes the lock if that worked */
static HRESULT
Enter(handle_t Binding, PCALLER Caller)
{
    HRESULT hr = GetCaller(Binding, Caller);

    if (SUCCEEDED(hr))
        EnterCriticalSection(&g_Lock);
    return hr;
}

static HRESULT
Leave(HRESULT hr)
{
    LeaveCriticalSection(&g_Lock);
    return hr;
}

/* Setting up a task **********************************************************/

/* Works out as whom it runs, and writes that into the task. This is where rights are decided: people who
 * aren't administrators can only set up tasks that run as themselves. */
static HRESULT
SetPrincipal(const CALLER *Caller, PTASKNODE Root, DWORD LogonType, PCWSTR User, PCWSTR Password)
{
    static const PCWSTR Types[] =
        { NULL, L"Password", L"S4U", L"InteractiveToken", NULL, NULL, L"InteractiveTokenOrPassword" };
    PTASKNODE Principals = TaskNode_Make(Root, L"Principals"), Principal;
    WCHAR Sid[SECURITY_MAX_SID_SIZE * 3], Name[256], Domain[256];
    DWORD NameSize = _countof(Name), DomainSize = _countof(Domain);
    PCWSTR Wanted, Type = NULL;
    BOOL Group = FALSE, Service, Good;
    SID_NAME_USE Use;
    HANDLE Token;
    PSID Binary;

    Principal = TaskNode_Make(Principals, L"Principal");
    if (!Principal)
        return E_OUTOFMEMORY;
    if (Principal->Next)
        return SCHED_E_UNEXPECTEDNODE;
    if (!TaskNode_GetAttr(Principal, L"id"))
        TaskNode_SetAttr(Principal, L"id", L"Author");

    Wanted = User && *User ? User : TaskNode_Get(Principal, L"UserId");
    if (!Wanted || !*Wanted)
        Wanted = TaskNode_Get(Principal, L"GroupId");
    if (Wanted && *Wanted)
    {
        if (!ResolveUser(Wanted, Sid, _countof(Sid)))
            return HRESULT_FROM_WIN32(ERROR_NONE_MAPPED);
    }
    else
    {
        StringCchCopyW(Sid, _countof(Sid), Caller->Sid);
    }

    Service = IsSystemSid(Sid) || !wcscmp(Sid, L"S-1-5-19") || !wcscmp(Sid, L"S-1-5-20");
    if (!ConvertStringSidToSidW(Sid, &Binary))
        return HRESULT_FROM_WIN32(ERROR_NONE_MAPPED);
    Good = LookupAccountSidW(NULL, Binary, Name, &NameSize, Domain, &DomainSize, &Use);
    LocalFree(Binary);
    if (!Service && (!wcscmp(Sid, L"S-1-5-4") || !wcsncmp(Sid, L"S-1-5-32-", 9) ||
                     (Good && (Use == SidTypeAlias || Use == SidTypeGroup || Use == SidTypeWellKnownGroup))))
    {
        Group = TRUE;
    }
    if (!Caller->Admin && (Group || wcscmp(Sid, Caller->Sid)))
        return E_ACCESSDENIED;

    if (!Group && !Service)
    {
        if (LogonType < _countof(Types))
            Type = Types[LogonType];
        if (!Type)
            Type = TaskNode_Get(Principal, L"LogonType");
        if (!Type || !*Type)
            Type = L"InteractiveToken";
        if (Password && *Password)
        {
            if (!Good)
                return HRESULT_FROM_WIN32(ERROR_NONE_MAPPED);
            if (!LogonUserW(Name, Domain, (PWSTR)Password, LOGON32_LOGON_NETWORK, LOGON32_PROVIDER_DEFAULT, &Token))
                return HRESULT_FROM_WIN32(GetLastError());
            CloseHandle(Token);
            if (FAILED(StorePassword(Sid, Password)))
                return SCHED_E_NO_SECURITY_SERVICES;
        }
    }

    if (!TaskNode_Set(Principal, Group ? L"GroupId" : L"UserId", Sid) ||
        !TaskNode_Set(Principal, Group ? L"UserId" : L"GroupId", NULL) ||
        !TaskNode_Set(Principal, L"LogonType", Type))
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

/* Changes Root. The lock is held. */
HRESULT
RegisterTask(const CALLER *Caller, PCWSTR Path, PTASKNODE Root, DWORD Flags, DWORD LogonType,
             PCWSTR User, PCWSTR Password, PTASK *Result)
{
    WCHAR Parent[MAX_TASK_PATH + 1], Now[32];
    PTASK Task;
    PWSTR Slash;
    HRESULT hr;

    *Result = NULL;
    hr = TaskXml_Check(Root);
    if (FAILED(hr))
        return hr;
    if (!IsGoodPath(Path))
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    Task = FindTask(Path);
    if (Task && !MayChange(Caller, Task))
        return E_ACCESSDENIED;
    if (!Task && !(Flags & TS_VALIDATE_ONLY) && FolderExists(Path))
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    if (Task && !(Flags & TS_UPDATE) && !(Flags & TS_VALIDATE_ONLY))
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    if (!Task && (Flags & (TS_CREATE | TS_UPDATE)) == TS_UPDATE)
        return E_NO_SUCH_TASK;

    hr = SetPrincipal(Caller, Root, LogonType, User, Flags & TS_VALIDATE_ONLY ? NULL : Password);
    if (FAILED(hr) || (Flags & TS_VALIDATE_ONLY))
        return hr;
    TaskNode_Set(Root, L"RegistrationInfo/URI", Path);
    if (!TaskNode_Get(Root, L"RegistrationInfo/Date"))
    {
        TaskTime_Format(TaskTime_Now(), Now);
        TaskNode_Set(Root, L"RegistrationInfo/Date", Now);
    }
    if (Flags & TS_DISABLE)
        TaskNode_SetBool(Root, L"Settings/Enabled", FALSE);

    StringCchCopyW(Parent, _countof(Parent), Path);
    Slash = wcsrchr(Parent, L'\\');
    if (Slash != Parent)
    {
        *Slash = 0;
        hr = CreateFolder(Parent);
        if (FAILED(hr))
            return hr;
    }
    hr = StoreTask(Path, Root, Caller->Sid, &Task);
    if (FAILED(hr))
        return hr;
    if (!(Flags & TS_IGNORE_REGISTERED))
        FireTriggers(Task, TaskWhenRegistered, NULL, 0);
    LogLine(Path, L"Set up");
    SetEvent(g_Wake);
    *Result = Task;
    return S_OK;
}

HRESULT __stdcall
TsRegister(handle_t Binding, const wchar_t *Path, const wchar_t *Xml, DWORD Flags, DWORD LogonType,
           const wchar_t *User, const wchar_t *Password, wchar_t **ActualPath, DWORD *Line, DWORD *Column)
{
    WCHAR Full[MAX_TASK_PATH + 2];
    PTASKNODE Root;
    CALLER Caller;
    PTASK Task;
    PCWSTR Uri;
    GUID Id;
    HRESULT hr;

    *ActualPath = NULL;
    *Line = *Column = 0;
    if (wcslen(Xml) > MAX_TASK_XML)
        return SCHED_E_TOO_MANY_NODES;
    hr = TaskXml_Parse(Xml, &Root, Line, Column);
    if (FAILED(hr))
        return hr;

    if (!Path || !*Path)
    {
        Uri = TaskNode_Get(Root, L"RegistrationInfo/URI");
        Path = Uri && *Uri ? Uri : NULL;
    }
    if (Path)
    {
        hr = StringCchPrintfW(Full, _countof(Full), *Path == L'\\' ? L"%s" : L"\\%s", Path);
    }
    else
    {
        UuidCreate(&Id);
        StringCchPrintfW(Full, _countof(Full), L"\\{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                         Id.Data1, Id.Data2, Id.Data3, Id.Data4[0], Id.Data4[1], Id.Data4[2], Id.Data4[3],
                         Id.Data4[4], Id.Data4[5], Id.Data4[6], Id.Data4[7]);
    }
    if (FAILED(hr))
        hr = HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    else
        hr = Enter(Binding, &Caller);
    if (SUCCEEDED(hr))
    {
        hr = Leave(RegisterTask(&Caller, Full, Root, Flags, LogonType, User, Password, &Task));
        if (SUCCEEDED(hr))
            *ActualPath = RpcDup(Full);
    }
    TaskNode_Release(Root);
    return hr;
}

/* Looking ********************************************************************/

/* A task the caller may see. To others it isn't there. */
static PTASK
FindFor(const CALLER *Caller, PCWSTR Path)
{
    PTASK Task = FindTask(Path);

    return Task && MayRead(Caller, Task) ? Task : NULL;
}

HRESULT __stdcall
TsGetXml(handle_t Binding, const wchar_t *Path, wchar_t **Xml)
{
    CALLER Caller;
    PWSTR Text;
    PTASK Task;
    HRESULT hr;

    *Xml = NULL;
    hr = Enter(Binding, &Caller);
    if (FAILED(hr))
        return hr;
    Task = FindFor(&Caller, Path);
    if (!Task)
        return Leave(E_NO_SUCH_TASK);
    Text = TaskXml_Write(Task->Root);
    if (Text)
        *Xml = RpcDup(Text);
    TaskMem_Free(Text);
    return Leave(*Xml ? S_OK : E_OUTOFMEMORY);
}

HRESULT __stdcall
TsGetInfo(handle_t Binding, const wchar_t *Path, TS_INFO *Info)
{
    CALLER Caller;
    TASKTIME Next;
    PTASK Task;
    HRESULT hr;

    midl_user_free(Info->Owner);
    ZeroMemory(Info, sizeof(*Info));
    hr = Enter(Binding, &Caller);
    if (FAILED(hr))
        return hr;
    Task = FindFor(&Caller, Path);
    if (!Task)
        return Leave(E_NO_SUCH_TASK);
    Next = NextRunOf(Task);
    Info->State = StateOf(Task);
    Info->Enabled = Task->Enabled;
    Info->LastResult = Task->LastResult;
    Info->Missed = Task->Missed;
    Info->LastRun = Task->LastRun;
    Info->NextRun = Next == TASK_NEVER ? 0 : TaskTime_ToUtc(Next);
    Info->Owner = RpcDup(Task->Owner);
    return Leave(S_OK);
}

HRESULT __stdcall
TsEnum(handle_t Binding, const wchar_t *Folder, DWORD Folders, DWORD Hidden, DWORD *Count, TS_NAME **Names)
{
    PLIST_ENTRY Entry;
    SIZE_T Length;
    ULONG Total = 0;
    CALLER Caller;
    PTASK Task;
    HRESULT hr;

    *Count = 0;
    *Names = NULL;
    hr = Enter(Binding, &Caller);
    if (FAILED(hr))
        return hr;
    if (wcscmp(Folder, L"\\") && !IsGoodPath(Folder))
        return Leave(HRESULT_FROM_WIN32(ERROR_INVALID_NAME));
    if (Folders)
        return Leave(EnumFolders(Folder, Count, Names));
    if (!FolderExists(Folder))
        return Leave(E_NO_SUCH_TASK);

    Length = wcslen(Folder);
    if (Length == 1)
        Length = 0;     /* the top one, "\" */
    for (Entry = g_Tasks.Flink; Entry != &g_Tasks; Entry = Entry->Flink)
        ++Total;
    *Names = Total ? midl_user_allocate(Total * sizeof(TS_NAME)) : NULL;
    for (Entry = g_Tasks.Flink; *Names && Entry != &g_Tasks; Entry = Entry->Flink)
    {
        Task = CONTAINING_RECORD(Entry, TASK, Entry);
        if (_wcsnicmp(Task->Path, Folder, Length) || Task->Path[Length] != L'\\' ||
            wcschr(Task->Path + Length + 1, L'\\') || !MayRead(&Caller, Task))
        {
            continue;
        }
        if (!Hidden && TaskNode_GetBool(Task->Root, L"Settings/Hidden", FALSE))
            continue;
        (*Names)[*Count].Name = RpcDup(Task->Path + Length + 1);
        if ((*Names)[*Count].Name)
            ++*Count;
    }
    return Leave(S_OK);
}

/* Changing *******************************************************************/

HRESULT __stdcall
TsCreateFolder(handle_t Binding, const wchar_t *Path)
{
    CALLER Caller;
    HRESULT hr = Enter(Binding, &Caller);

    if (FAILED(hr))
        return hr;
    if (!IsGoodPath(Path))
        return Leave(HRESULT_FROM_WIN32(ERROR_INVALID_NAME));
    if (FolderExists(Path))
        return Leave(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
    return Leave(CreateFolder(Path));
}

HRESULT __stdcall
TsDelete(handle_t Binding, const wchar_t *Path, DWORD Folder)
{
    CALLER Caller;
    PTASK Task;
    HRESULT hr = Enter(Binding, &Caller);

    if (FAILED(hr))
        return hr;
    if (Folder)
        return Leave(Caller.Admin ? DeleteFolder(Path) : E_ACCESSDENIED);
    Task = FindFor(&Caller, Path);
    if (!Task)
        return Leave(E_NO_SUCH_TASK);
    if (!MayChange(&Caller, Task))
        return Leave(E_ACCESSDENIED);
    hr = DeleteTask(Task);
    if (SUCCEEDED(hr))
        LogLine(Path, L"Deleted");
    return Leave(hr);
}

HRESULT __stdcall
TsEnable(handle_t Binding, const wchar_t *Path, DWORD Enable)
{
    PTASKNODE Root, Old;
    CALLER Caller;
    PTASK Task;
    HRESULT hr = Enter(Binding, &Caller);

    if (FAILED(hr))
        return hr;
    Task = FindFor(&Caller, Path);
    if (!Task)
        return Leave(E_NO_SUCH_TASK);
    if (!MayChange(&Caller, Task))
        return Leave(E_ACCESSDENIED);
    /* A run may still hold the old tree */
    Root = TaskNode_Clone(Task->Root);
    if (!Root || !TaskNode_SetBool(Root, L"Settings/Enabled", Enable != 0))
    {
        TaskNode_Release(Root);
        return Leave(E_OUTOFMEMORY);
    }
    Old = Task->Root;
    Task->Root = Root;
    hr = SaveTask(Task);
    if (FAILED(hr))
    {
        Task->Root = Old;
        Old = Root;
    }
    TaskNode_Release(Old);
    ResetTriggers(Task);
    SetEvent(g_Wake);
    return Leave(hr);
}

HRESULT __stdcall
TsRun(handle_t Binding, const wchar_t *Path, const wchar_t *Argument, DWORD Flags, GUID *Id)
{
    PCWSTR Policy;
    CALLER Caller;
    PTASK Task;
    PRUN Run;
    HRESULT hr;

    ZeroMemory(Id, sizeof(*Id));
    hr = Enter(Binding, &Caller);
    if (FAILED(hr))
        return hr;
    Task = FindFor(&Caller, Path);
    if (!Task)
        return Leave(E_NO_SUCH_TASK);
    if (!Task->Enabled)
        return Leave(SCHED_E_TASK_DISABLED);
    if (!TaskNode_GetBool(Task->Root, L"Settings/AllowStartOnDemand", TRUE) && !(Flags & TS_RUN_IGNORE_CONSTRAINTS))
        return Leave(SCHED_E_START_ON_DEMAND);
    if (CountRuns(Task))
    {
        Policy = TaskNode_Get(Task->Root, L"Settings/MultipleInstancesPolicy");
        if (!Policy || (wcscmp(Policy, L"Parallel") && wcscmp(Policy, L"Queue") && wcscmp(Policy, L"StopExisting")))
            return Leave(SCHED_E_ALREADY_RUNNING);
        if (!wcscmp(Policy, L"Queue"))
        {
            Task->Queued = TRUE;
            return Leave(SCHED_S_TASK_QUEUED);
        }
        if (!wcscmp(Policy, L"StopExisting"))
        {
            PLIST_ENTRY Entry;

            for (Entry = g_Runs.Flink; Entry != &g_Runs; Entry = Entry->Flink)
            {
                Run = CONTAINING_RECORD(Entry, RUN, Entry);
                if (Run->Task == Task)
                    StopRun(Run);
            }
        }
    }
    hr = StartRun(Task, Argument, FALSE, &Run);
    if (SUCCEEDED(hr))
        *Id = Run->Id;
    SetEvent(g_Wake);
    return Leave(hr);
}

HRESULT __stdcall
TsEnumRuns(handle_t Binding, const wchar_t *Path, DWORD Hidden, DWORD *Count, TS_RUN **Runs)
{
    PLIST_ENTRY Entry;
    ULONG Total = 0;
    CALLER Caller;
    PTS_RUN Out;
    PRUN Run;
    HRESULT hr;

    *Count = 0;
    *Runs = NULL;
    hr = Enter(Binding, &Caller);
    if (FAILED(hr))
        return hr;
    CheckRuns(TRUE);    /* so that nothing is in it that is over */
    for (Entry = g_Runs.Flink; Entry != &g_Runs; Entry = Entry->Flink)
        ++Total;
    *Runs = Total ? midl_user_allocate(Total * sizeof(TS_RUN)) : NULL;
    for (Entry = g_Runs.Flink; *Runs && Entry != &g_Runs; Entry = Entry->Flink)
    {
        Run = CONTAINING_RECORD(Entry, RUN, Entry);
        if ((Path && _wcsicmp(Path, Run->Path)) || (Run->Task && !MayRead(&Caller, Run->Task)) ||
            (!Run->Task && !Caller.Admin))
        {
            continue;
        }
        if (!Hidden && TaskNode_GetBool(Run->Root, L"Settings/Hidden", FALSE))
            continue;
        Out = &(*Runs)[*Count];
        Out->Id = Run->Id;
        Out->Pid = Run->Pid;
        Out->State = TS_STATE_RUNNING;
        Out->Path = RpcDup(Run->Path);
        Out->Action = RpcDup(Run->Command ? Run->Command : L"");
        if (!Out->Path || !Out->Action)
            break;
        ++*Count;
    }
    return Leave(S_OK);
}

HRESULT __stdcall
TsStop(handle_t Binding, const wchar_t *Path, const GUID *Id)
{
    PLIST_ENTRY Entry;
    CALLER Caller;
    PTASK Task = NULL;
    PRUN Run;
    HRESULT hr = Enter(Binding, &Caller);
    BOOL Any = FALSE;

    if (FAILED(hr))
        return hr;
    if (Path)
    {
        Task = FindFor(&Caller, Path);
        if (!Task)
            return Leave(E_NO_SUCH_TASK);
        if (!MayChange(&Caller, Task))
            return Leave(E_ACCESSDENIED);
        Task->Queued = FALSE;
        Task->WaitUntil = Task->RetryAt = TASK_NEVER;
    }
    else if (!Id)
    {
        return Leave(E_INVALIDARG);
    }
    for (Entry = g_Runs.Flink; Entry != &g_Runs; Entry = Entry->Flink)
    {
        Run = CONTAINING_RECORD(Entry, RUN, Entry);
        if ((Task && Run->Task != Task) || (Id && memcmp(Id, &Run->Id, sizeof(GUID))))
            continue;
        if (!Task && (Run->Task ? !MayChange(&Caller, Run->Task) : !Caller.Admin))
            return Leave(E_ACCESSDENIED);
        StopRun(Run);
        Any = TRUE;
    }
    SetEvent(g_Wake);
    return Leave(Any || Path ? S_OK : SCHED_E_TASK_NOT_RUNNING);
}
