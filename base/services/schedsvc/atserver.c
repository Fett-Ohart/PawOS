/*
 * PROJECT:     PawOS task service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The old way in, for at.exe and NetScheduleJobAdd
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * As in Windows XP such a job is a task like all others, named At1, At2 and so on, and runs as the system
 * itself. Only administrators can use this.
 *
 * XP let such jobs show windows, which put a program with all rights in front of whoever sat there. Here a
 * job that wants to be seen runs as the administrator who set it up instead.
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(schedsvc);

/* What the job was asked to be, kept in the task's Data */
#define AT_FORMAT   L"at %lu %lx %x %x"

static BOOL
ReadJob(PTASK Task, AT_ENUM *Job)
{
    PCWSTR Text = TaskNode_Get(Task->Root, L"Data");
    ULONG Time, Weekdays, Flags;
    PWSTR End;

    if (!Text || _wcsnicmp(Task->Path, L"\\At", 3))
        return FALSE;
    Job->JobId = wcstoul(Task->Path + 3, &End, 10);
    if (*End || !Job->JobId || swscanf(Text, AT_FORMAT, &Time, &Job->DaysOfMonth, &Weekdays, &Flags) != 4)
        return FALSE;
    Job->JobTime = Time;
    Job->DaysOfWeek = (UCHAR)Weekdays;
    Job->Flags = (UCHAR)Flags;
    Job->Command = (PWSTR)TaskNode_Get(Task->Root, L"RegistrationInfo/Description");
    return Job->Command != NULL;
}

static NET_API_STATUS
EnterAsAdmin(PCALLER Caller)
{
    /* These functions have no binding of their own, 0 is the call that runs in this thread */
    if (FAILED(GetCaller(NULL, Caller)) || !Caller->Admin)
        return ERROR_ACCESS_DENIED;
    EnterCriticalSection(&g_Lock);
    return ERROR_SUCCESS;
}

static BOOL
SetCommand(PTASKNODE Root, PCWSTR Command)
{
    PTASKNODE Exec = TaskNode_Make(Root, L"Actions/Exec");
    PCWSTR End;
    PWSTR Program;
    BOOL Good;

    if (*Command == L'"')
        End = wcschr(++Command, L'"');
    else
        End = wcschr(Command, L' ');
    if (!End)
        End = Command + wcslen(Command);
    Program = TaskMem_Dup(Command);
    if (!Program || !Exec)
    {
        TaskMem_Free(Program);
        return FALSE;
    }
    Program[End - Command] = 0;
    if (*End)
        ++End;
    while (*End == L' ')
        ++End;
    Good = TaskNode_Set(Exec, L"Command", Program) && (!*End || TaskNode_Set(Exec, L"Arguments", End));
    TaskMem_Free(Program);
    return Good;
}

static BOOL
AddTrigger(PTASKNODE Root, const TASKTRIGGER *Trigger)
{
    PTASKNODE Node = TaskTrigger_Write(Trigger), Parent = TaskNode_Make(Root, L"Triggers");

    if (Node && Parent)
        TaskNode_Append(Parent, Node);
    TaskNode_Release(Node);
    return Node && Parent;
}

/* Function 0 */
NET_API_STATUS WINAPI
NetrJobAdd(ATSVC_HANDLE ServerName, LPAT_INFO pAtInfo, LPDWORD pJobId)
{
    TASKTRIGGER Trigger = { TaskWhenDaily, TRUE };
    TASKTIME Now = TaskTime_Now(), Today = Now - Now % TASK_DAY, Next, First = TASK_NEVER;
    WCHAR Path[32], Data[64];
    PTASKNODE Root;
    SYSTEMTIME Date;
    CALLER Caller;
    AT_ENUM Other;
    PTASK Task;
    ULONG Days = pAtInfo->DaysOfMonth & 0x7FFFFFFF, Weekdays, Id;
    BOOL Again = pAtInfo->Flags & JOB_RUN_PERIODICALLY, Good = TRUE;
    NET_API_STATUS Error;
    HRESULT hr;

    *pJobId = 0;
    if (!pAtInfo->Command || !*pAtInfo->Command || wcslen(pAtInfo->Command) > 1024 ||
        pAtInfo->JobTime >= 86400000 || (pAtInfo->Flags & ~JOB_INPUT_FLAGS))
    {
        WARN("Time %Iu, flags %x\n", pAtInfo->JobTime, pAtInfo->Flags);
        return ERROR_INVALID_PARAMETER;
    }
    Error = EnterAsAdmin(&Caller);
    if (Error)
        return Error;

    Root = TaskXml_New();
    if (!Root)
    {
        LeaveCriticalSection(&g_Lock);
        return ERROR_OUTOFMEMORY;
    }
    /* Here Monday comes first, in our triggers Sunday */
    Weekdays = ((pAtInfo->DaysOfWeek << 1) | (pAtInfo->DaysOfWeek >> 6)) & 0x7F;
    if (pAtInfo->Flags & JOB_ADD_CURRENT_DATE)
    {
        TaskTime_ToSystem(Today + pAtInfo->JobTime * 10000 > Now ? Today : Today + TASK_DAY, &Date);
        Days |= 1UL << (Date.wDay - 1);
    }
    Trigger.Start = Today + pAtInfo->JobTime * 10000;
    Trigger.Every = 1;
    Trigger.Months = TASK_ALL_MONTHS;
    if (Weekdays)
    {
        Trigger.When = TaskWhenWeekly;
        Trigger.Weekdays = Weekdays;
        First = TaskTrigger_Next(&Trigger, Now);
        if (Again)
            Good = AddTrigger(Root, &Trigger);
    }
    if (Days)
    {
        Trigger.When = TaskWhenMonthly;
        Trigger.Days = Days;
        Next = TaskTrigger_Next(&Trigger, Now);
        if (First == TASK_NEVER || Next < First)
            First = Next;
        if (Again)
            Good = Good && AddTrigger(Root, &Trigger);
    }
    if (!Weekdays && !Days)
    {
        Trigger.When = TaskWhenDaily;
        First = TaskTrigger_Next(&Trigger, Now);
        if (Again)
            Good = AddTrigger(Root, &Trigger);
    }
    if (!Again)
    {
        /* Once, at the next of these times. Then it goes away by itself. */
        Trigger.When = TaskWhenOnce;
        Trigger.Start = First;
        Trigger.End = First + TASK_MINUTE;
        Good = AddTrigger(Root, &Trigger);
        TaskNode_Set(Root, L"Settings/DeleteExpiredTaskAfter", L"PT0S");
    }
    TaskNode_SetBool(Root, L"Settings/DisallowStartIfOnBatteries", FALSE);
    TaskNode_SetBool(Root, L"Settings/StopIfGoingOnBatteries", FALSE);
    StringCchPrintfW(Data, _countof(Data), AT_FORMAT, (ULONG)pAtInfo->JobTime, pAtInfo->DaysOfMonth,
                     pAtInfo->DaysOfWeek, pAtInfo->Flags);
    Good = Good && SetCommand(Root, pAtInfo->Command) && TaskNode_Set(Root, L"Data", Data) &&
           TaskNode_Set(Root, L"RegistrationInfo/Description", pAtInfo->Command);

    for (Id = 1; ; ++Id)
    {
        StringCchPrintfW(Path, _countof(Path), L"\\At%lu", Id);
        if (!FindTask(Path) && !FolderExists(Path))
            break;
    }
    hr = E_OUTOFMEMORY;
    if (Good)
    {
        hr = RegisterTask(&Caller, Path, Root, TS_CREATE, 0,
                          pAtInfo->Flags & JOB_NONINTERACTIVE ? L"S-1-5-18" : Caller.Sid, NULL, &Task);
    }
    TaskNode_Release(Root);
    if (SUCCEEDED(hr) && ReadJob(Task, &Other))
        *pJobId = Other.JobId;
    LeaveCriticalSection(&g_Lock);
    if (SUCCEEDED(hr))
        return ERROR_SUCCESS;
    WARN("Error 0x%08lx\n", hr);
    return HRESULT_FACILITY(hr) == FACILITY_WIN32 ? HRESULT_CODE(hr) : ERROR_INVALID_PARAMETER;
}

/* Function 1 */
NET_API_STATUS WINAPI
NetrJobDel(ATSVC_HANDLE ServerName, DWORD MinJobId, DWORD MaxJobId)
{
    PLIST_ENTRY Entry, Following;
    CALLER Caller;
    AT_ENUM Job;
    PTASK Task;
    NET_API_STATUS Error;
    BOOL Any = FALSE;

    if (MinJobId > MaxJobId)
        return ERROR_INVALID_PARAMETER;
    Error = EnterAsAdmin(&Caller);
    if (Error)
        return Error;
    for (Entry = g_Tasks.Flink; Entry != &g_Tasks; Entry = Following)
    {
        Following = Entry->Flink;
        Task = CONTAINING_RECORD(Entry, TASK, Entry);
        if (ReadJob(Task, &Job) && Job.JobId >= MinJobId && Job.JobId <= MaxJobId)
        {
            DeleteTask(Task);
            Any = TRUE;
        }
    }
    LeaveCriticalSection(&g_Lock);
    /* One that isn't there is an error, "all of them" when there are none isn't */
    return Any || MinJobId != MaxJobId ? ERROR_SUCCESS : APE_AT_ID_NOT_FOUND;
}

/* Function 2 */
NET_API_STATUS WINAPI
NetrJobEnum(ATSVC_HANDLE ServerName, LPAT_ENUM_CONTAINER pEnumContainer, DWORD PreferedMaximumLength,
            LPDWORD pTotalEntries, LPDWORD pResumeHandle)
{
    DWORD Total = 0, Index = 0, Start = pResumeHandle ? *pResumeHandle : 0, Size = 0;
    PLIST_ENTRY Entry;
    CALLER Caller;
    AT_ENUM Job;
    PAT_ENUM Jobs = NULL;
    NET_API_STATUS Error;

    *pTotalEntries = 0;
    if (!pEnumContainer)
        return ERROR_INVALID_PARAMETER;
    pEnumContainer->EntriesRead = 0;
    pEnumContainer->Buffer = NULL;
    Error = EnterAsAdmin(&Caller);
    if (Error)
        return Error;
    for (Entry = g_Tasks.Flink; Entry != &g_Tasks; Entry = Entry->Flink)
    {
        if (ReadJob(CONTAINING_RECORD(Entry, TASK, Entry), &Job))
            ++Total;
    }
    if (Total > Start)
    {
        Jobs = midl_user_allocate((Total - Start) * sizeof(AT_ENUM));
        if (!Jobs)
            Error = ERROR_OUTOFMEMORY;
    }
    for (Entry = g_Tasks.Flink; Jobs && Entry != &g_Tasks; Entry = Entry->Flink)
    {
        if (!ReadJob(CONTAINING_RECORD(Entry, TASK, Entry), &Job) || Index++ < Start)
            continue;
        Size += sizeof(Job) + (DWORD)((wcslen(Job.Command) + 1) * sizeof(WCHAR));
        if (Size > PreferedMaximumLength && pEnumContainer->EntriesRead)
        {
            Error = ERROR_MORE_DATA;
            break;
        }
        Job.Command = RpcDup(Job.Command);
        if (!Job.Command)
            break;
        Jobs[pEnumContainer->EntriesRead++] = Job;
    }
    pEnumContainer->Buffer = Jobs;
    LeaveCriticalSection(&g_Lock);
    *pTotalEntries = Total;
    if (pResumeHandle)
        *pResumeHandle = Error == ERROR_MORE_DATA ? Start + pEnumContainer->EntriesRead : 0;
    return Error;
}

/* Function 3 */
NET_API_STATUS WINAPI
NetrJobGetInfo(ATSVC_HANDLE ServerName, DWORD JobId, LPAT_INFO *ppAtInfo)
{
    PLIST_ENTRY Entry;
    CALLER Caller;
    AT_ENUM Job;
    PAT_INFO Info;
    NET_API_STATUS Error;

    *ppAtInfo = NULL;
    Error = EnterAsAdmin(&Caller);
    if (Error)
        return Error;
    Error = APE_AT_ID_NOT_FOUND;
    for (Entry = g_Tasks.Flink; Entry != &g_Tasks; Entry = Entry->Flink)
    {
        if (!ReadJob(CONTAINING_RECORD(Entry, TASK, Entry), &Job) || Job.JobId != JobId)
            continue;
        Info = midl_user_allocate(sizeof(*Info));
        if (Info)
            Info->Command = RpcDup(Job.Command);
        if (!Info || !Info->Command)
        {
            midl_user_free(Info);
            Error = ERROR_OUTOFMEMORY;
            break;
        }
        Info->JobTime = Job.JobTime;
        Info->DaysOfMonth = Job.DaysOfMonth;
        Info->DaysOfWeek = Job.DaysOfWeek;
        Info->Flags = Job.Flags;
        *ppAtInfo = Info;
        Error = ERROR_SUCCESS;
        break;
    }
    LeaveCriticalSection(&g_Lock);
    return Error;
}
