/*
 * PROJECT:     PawOS Task Scheduler for old programs (mstask.dll)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The way programs from Windows 98 to XP set up tasks: ITaskScheduler, ITask and ITaskTrigger
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * There are no .job files any more. The tasks are the same ones that taskschd.dll and the Scheduled Tasks window
 * show, and the names of .job files that these functions hand out are only names. What a task holds beyond what an
 * old program can see is kept when it is changed here.
 */

#include "precomp.h"
#include <oleauto.h>
#include <shellapi.h>
#include <strsafe.h>
#include <sddl.h>
#include <pawtasks.h>
#include <pawtaskc.h>

/* rpcproxy.h, which has these, is only for C */
extern "C" HRESULT __cdecl __wine_register_resources(HMODULE Module);
extern "C" HRESULT __cdecl __wine_unregister_resources(HMODULE Module);

WINE_DEFAULT_DEBUG_CHANNEL(mstask);

#define MAX_TASK_PATH 260
#ifndef TASK_MAX_RUN_TIMES
#define TASK_MAX_RUN_TIMES 1440
#endif

#define FLAG_INTERACTIVE            0x0001
#define FLAG_DELETE_WHEN_DONE       0x0002
#define FLAG_DISABLED               0x0004
#define FLAG_ONLY_IF_IDLE           0x0010
#define FLAG_KILL_ON_IDLE_END       0x0020
#define FLAG_NOT_ON_BATTERIES       0x0040
#define FLAG_KILL_ON_BATTERIES      0x0080
#define FLAG_HIDDEN                 0x0200
#define FLAG_ONLY_IF_ONLINE         0x0400
#define FLAG_RESTART_ON_IDLE        0x0800
#define FLAG_WAKE                   0x1000
#define FLAG_ONLY_IF_LOGGED_ON      0x2000

/* TASK_LOGON_TYPE in taskschd.idl */
#define LOGON_NONE                  0
#define LOGON_PASSWORD              1
#define LOGON_INTERACTIVE           3
#define LOGON_SERVICE               5

static HINSTANCE g_hInstance;
static LONG g_Objects;

class CBase
{
public:
    static void *operator new(size_t Size) throw() { return TaskMem_Alloc(Size); }
    static void operator delete(void *Memory) { TaskMem_Free(Memory); }

    CBase() : m_Ref(1) { InterlockedIncrement(&g_Objects); }
    virtual ~CBase() { InterlockedDecrement(&g_Objects); }

    ULONG More() { return InterlockedIncrement(&m_Ref); }
    ULONG Less()
    {
        LONG Ref = InterlockedDecrement(&m_Ref);

        if (!Ref)
            delete this;
        return Ref;
    }

private:
    LONG m_Ref;
};

#define REFERENCES \
    STDMETHOD_(ULONG, AddRef)() { return More(); } \
    STDMETHOD_(ULONG, Release)() { return Less(); }

static HRESULT
TextOut(PCWSTR Text, PWSTR *Out)
{
    SIZE_T Size;

    if (!Text)
        Text = L"";
    Size = (wcslen(Text) + 1) * sizeof(WCHAR);
    *Out = (PWSTR)CoTaskMemAlloc(Size);
    if (!*Out)
        return E_OUTOFMEMORY;
    memcpy(*Out, Text, Size);
    return S_OK;
}

static BOOL
SetTime(ULONGLONG Utc, SYSTEMTIME *Out)
{
    ZeroMemory(Out, sizeof(*Out));
    if (!Utc)
        return FALSE;
    TaskTime_ToSystem(TaskTime_FromUtc(Utc), Out);
    return TRUE;
}

/* "Name" or "Name.job", but nothing else with a dot, as in XP */
static HRESULT
PathFromName(PCWSTR Name, WCHAR (&Path)[MAX_TASK_PATH])
{
    SIZE_T Length;
    PWSTR Dot;

    if (!Name || !*Name)
        return E_INVALIDARG;
    if (FAILED(StringCchPrintfW(Path, _countof(Path), L"\\%s", Name)))
        return E_INVALIDARG;
    Length = wcslen(Path);
    Dot = Length > 4 ? Path + Length - 4 : NULL;
    if (Dot && !_wcsicmp(Dot, L".job"))
        *Dot = 0;
    else if (wcschr(Path, L'.'))
        return E_INVALIDARG;
    return wcschr(Path + 1, L'\\') ? E_INVALIDARG : S_OK;
}

/* C:\Windows\Tasks\Name.job to \Name */
static HRESULT
PathFromFile(PCWSTR File, WCHAR (&Path)[MAX_TASK_PATH])
{
    PCWSTR Slash = File ? wcsrchr(File, L'\\') : NULL;

    return PathFromName(Slash ? Slash + 1 : File, Path);
}

/* Triggers: XP's structure and ours ******************************************/

static BOOL
ToOld(const TASKTRIGGER *In, TASK_TRIGGER *Out)
{
    SYSTEMTIME Time;
    ULONG i;

    ZeroMemory(Out, sizeof(*Out));
    Out->cbTriggerSize = sizeof(*Out);
    switch (In->When)
    {
        case TaskWhenOnce:
            Out->TriggerType = TASK_TIME_TRIGGER_ONCE;
            break;
        case TaskWhenDaily:
            Out->TriggerType = TASK_TIME_TRIGGER_DAILY;
            Out->Type.Daily.DaysInterval = (WORD)In->Every;
            break;
        case TaskWhenWeekly:
            Out->TriggerType = TASK_TIME_TRIGGER_WEEKLY;
            Out->Type.Weekly.WeeksInterval = (WORD)In->Every;
            Out->Type.Weekly.rgfDaysOfTheWeek = (WORD)In->Weekdays;
            break;
        case TaskWhenMonthly:
            if (In->Days & TASK_DAY_LAST)
                return FALSE;
            Out->TriggerType = TASK_TIME_TRIGGER_MONTHLYDATE;
            Out->Type.MonthlyDate.rgfDays = In->Days;
            Out->Type.MonthlyDate.rgfMonths = (WORD)In->Months;
            break;
        case TaskWhenMonthlyWeekday:
            /* The old structure has room for one week */
            for (i = 0; i < 5 && In->Weeks != (1UL << i); ++i);
            if (i == 5)
                return FALSE;
            Out->TriggerType = TASK_TIME_TRIGGER_MONTHLYDOW;
            Out->Type.MonthlyDOW.wWhichWeek = (WORD)(i + 1);
            Out->Type.MonthlyDOW.rgfDaysOfTheWeek = (WORD)In->Weekdays;
            Out->Type.MonthlyDOW.rgfMonths = (WORD)In->Months;
            break;
        case TaskWhenIdle:
            Out->TriggerType = TASK_EVENT_TRIGGER_ON_IDLE;
            break;
        case TaskWhenBoot:
            Out->TriggerType = TASK_EVENT_TRIGGER_AT_SYSTEMSTART;
            break;
        case TaskWhenLogon:
            Out->TriggerType = TASK_EVENT_TRIGGER_AT_LOGON;
            break;
        default:
            return FALSE;
    }
    TaskTime_ToSystem(In->Start == TASK_NEVER ? TaskTime_Now() : In->Start, &Time);
    Out->wBeginYear = Time.wYear;
    Out->wBeginMonth = Time.wMonth;
    Out->wBeginDay = Time.wDay;
    Out->wStartHour = Time.wHour;
    Out->wStartMinute = Time.wMinute;
    if (In->End != TASK_NEVER)
    {
        TaskTime_ToSystem(In->End, &Time);
        Out->wEndYear = Time.wYear;
        Out->wEndMonth = Time.wMonth;
        Out->wEndDay = Time.wDay;
        Out->rgFlags |= TASK_TRIGGER_FLAG_HAS_END_DATE;
    }
    if (In->RepeatEvery)
    {
        Out->MinutesInterval = max(In->RepeatEvery / 60, 1);
        /* The old structure can't say "for ever", and wants it longer than one interval */
        Out->MinutesDuration = In->RepeatFor ? In->RepeatFor / 60 : 1440;
        if (Out->MinutesDuration <= Out->MinutesInterval)
            Out->MinutesDuration = Out->MinutesInterval + 1;
    }
    if (In->StopAtEnd)
        Out->rgFlags |= TASK_TRIGGER_FLAG_KILL_AT_DURATION_END;
    if (!In->Enabled)
        Out->rgFlags |= TASK_TRIGGER_FLAG_DISABLED;
    return TRUE;
}

static PTASKNODE
FromOld(const TASK_TRIGGER *In, BOOL NeedsEnd)
{
    static const TASKWHEN When[] =
    {
        TaskWhenOnce, TaskWhenDaily, TaskWhenWeekly, TaskWhenMonthly, TaskWhenMonthlyWeekday, TaskWhenIdle,
        TaskWhenBoot, TaskWhenLogon,
    };
    TASKTRIGGER Out;
    SYSTEMTIME Time;

    ZeroMemory(&Out, sizeof(Out));
    ZeroMemory(&Time, sizeof(Time));
    Out.When = When[In->TriggerType];
    Out.Enabled = !(In->rgFlags & TASK_TRIGGER_FLAG_DISABLED);
    Out.Every = 1;
    Out.Months = TASK_ALL_MONTHS;
    Time.wYear = In->wBeginYear;
    Time.wMonth = In->wBeginMonth;
    Time.wDay = In->wBeginDay;
    Time.wHour = In->wStartHour;
    Time.wMinute = In->wStartMinute;
    Out.Start = TaskTime_FromSystem(&Time);
    if (In->rgFlags & TASK_TRIGGER_FLAG_HAS_END_DATE)
    {
        /* The last day still counts */
        Time.wYear = In->wEndYear;
        Time.wMonth = In->wEndMonth;
        Time.wDay = In->wEndDay;
        Time.wHour = 23;
        Time.wMinute = Time.wSecond = 59;
        Out.End = TaskTime_FromSystem(&Time);
    }
    else if (NeedsEnd && Out.When == TaskWhenOnce)
    {
        Out.End = Out.Start + max(In->MinutesDuration, 1) * TASK_MINUTE;
    }
    if (In->MinutesInterval)
    {
        Out.RepeatEvery = min(In->MinutesInterval, 31 * 1440) * 60;
        Out.RepeatFor = min(In->MinutesDuration, 366 * 1440) * 60;
    }
    Out.StopAtEnd = (In->rgFlags & TASK_TRIGGER_FLAG_KILL_AT_DURATION_END) != 0;
    switch (In->TriggerType)
    {
        case TASK_TIME_TRIGGER_DAILY:
            Out.Every = min(max(In->Type.Daily.DaysInterval, 1), 365);
            break;
        case TASK_TIME_TRIGGER_WEEKLY:
            Out.Every = min(max(In->Type.Weekly.WeeksInterval, 1), 52);
            Out.Weekdays = In->Type.Weekly.rgfDaysOfTheWeek & 0x7F;
            break;
        case TASK_TIME_TRIGGER_MONTHLYDATE:
            Out.Days = In->Type.MonthlyDate.rgfDays & 0x7FFFFFFF;
            Out.Months = In->Type.MonthlyDate.rgfMonths & TASK_ALL_MONTHS;
            break;
        case TASK_TIME_TRIGGER_MONTHLYDOW:
            Out.Weeks = 1 << (min(max(In->Type.MonthlyDOW.wWhichWeek, 1), 5) - 1);
            Out.Weekdays = In->Type.MonthlyDOW.rgfDaysOfTheWeek & 0x7F;
            Out.Months = In->Type.MonthlyDOW.rgfMonths & TASK_ALL_MONTHS;
            break;
        default:
            break;
    }
    return TaskTrigger_Write(&Out);
}

/* A date with a time that exists */
static BOOL
IsTime(WORD Year, WORD Month, WORD Day, WORD Hour, WORD Minute)
{
    SYSTEMTIME Time = { Year, Month, 0, Day, Hour, Minute, 0, 0 };
    FILETIME File;

    return SystemTimeToFileTime(&Time, &File);
}

/* The task *******************************************************************/

typedef struct _OLDTRIGGER
{
    TASK_TRIGGER Data;
    PTASKNODE Node;     /* what it was loaded from, as long as nobody changed it */
} OLDTRIGGER;

class CTask : public ITask, public IPersistFile, public CBase
{
    friend class CTrigger;

public:
    CTask(PCWSTR Path) : m_Root(TaskXml_New()), m_Triggers(NULL), m_Count(0), m_Account(NULL), m_Password(NULL),
                         m_Data(NULL), m_DataSize(0), m_Flags(0), m_MaxRunTime(259200000), m_IdleWait(10),
                         m_IdleDeadline(60), m_Priority(NORMAL_PRIORITY_CLASS), m_Dirty(FALSE), m_Saved(FALSE)
    {
        StringCchCopyW(m_Path, _countof(m_Path), Path);
        if (m_Root)
            TaskNode_Make(m_Root, L"Actions/Exec/Command");
    }
    ~CTask()
    {
        while (m_Count)
            RemoveTrigger(0);
        TaskMem_Free(m_Triggers);
        TaskMem_Free(m_Account);
        ForgetPassword();
        TaskMem_Free(m_Data);
        TaskNode_Release(m_Root);
    }
    BOOL IsGood() { return m_Root != NULL; }

    REFERENCES
    STDMETHOD(QueryInterface)(REFIID riid, void **Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IScheduledWorkItem) || IsEqualIID(riid, IID_ITask))
            *Out = static_cast<ITask *>(this);
        else if (IsEqualIID(riid, IID_IPersist) || IsEqualIID(riid, IID_IPersistFile))
            *Out = static_cast<IPersistFile *>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

    /* When */

    STDMETHOD(CreateTrigger)(WORD *Index, ITaskTrigger **Out);
    STDMETHOD(GetTrigger)(WORD Index, ITaskTrigger **Out);
    STDMETHOD(DeleteTrigger)(WORD Index)
    {
        if (Index >= m_Count)
            return SCHED_E_TRIGGER_NOT_FOUND;
        RemoveTrigger(Index);
        m_Dirty = TRUE;
        return S_OK;
    }
    STDMETHOD(GetTriggerCount)(WORD *Out)
    {
        *Out = m_Count;
        return S_OK;
    }
    STDMETHOD(GetTriggerString)(WORD Index, LPWSTR *Out)
    {
        WCHAR Text[256];
        TASKTRIGGER Trigger;
        PTASKNODE Node;

        if (Index >= m_Count)
            return SCHED_E_TRIGGER_NOT_FOUND;
        *Text = 0;
        Node = NodeOf(Index);
        if (Node && SUCCEEDED(TaskTrigger_Read(Node, &Trigger)))
            TaskTrigger_Describe(&Trigger, Text, _countof(Text));
        TaskNode_Release(Node);
        return TextOut(Text, Out);
    }
    STDMETHOD(GetRunTimes)(const LPSYSTEMTIME Begin, const LPSYSTEMTIME End, WORD *Count, LPSYSTEMTIME *Out)
    {
        TASKTIME Time, Last;
        LPSYSTEMTIME Times;
        WORD Room = min(*Count, TASK_MAX_RUN_TIMES), i;

        *Count = 0;
        *Out = NULL;
        if (m_Flags & FLAG_DISABLED)
            return SCHED_S_TASK_DISABLED;
        if (!m_Count)
            return SCHED_S_TASK_NO_VALID_TRIGGERS;
        Times = (LPSYSTEMTIME)CoTaskMemAlloc((Room + 1) * sizeof(*Times));
        if (!Times)
            return E_OUTOFMEMORY;
        Time = TaskTime_FromSystem(Begin) - 1;      /* a run right at the start counts */
        Last = End ? TaskTime_FromSystem(End) : ~(TASKTIME)0;
        for (i = 0; i < Room; ++i)
        {
            Time = NextAfter(Time);
            if (Time == TASK_NEVER || Time >= Last)
                break;
            TaskTime_ToSystem(Time, &Times[i]);
        }
        if (!i)
        {
            CoTaskMemFree(Times);
            return SCHED_S_TASK_NO_MORE_RUNS;
        }
        *Count = i;
        *Out = Times;
        return i == Room ? S_OK : S_FALSE;
    }
    STDMETHOD(GetNextRunTime)(SYSTEMTIME *Out)
    {
        TASKTIME Next;
        BOOL Events = FALSE;
        WORD i;

        ZeroMemory(Out, sizeof(*Out));
        if (m_Flags & FLAG_DISABLED)
            return SCHED_S_TASK_DISABLED;
        Next = NextAfter(TaskTime_Now());
        if (Next != TASK_NEVER)
        {
            TaskTime_ToSystem(Next, Out);
            return S_OK;
        }
        for (i = 0; i < m_Count; ++i)
        {
            if (m_Triggers[i].Data.TriggerType >= TASK_EVENT_TRIGGER_ON_IDLE &&
                !(m_Triggers[i].Data.rgFlags & TASK_TRIGGER_FLAG_DISABLED))
            {
                Events = TRUE;
            }
        }
        return Events ? SCHED_S_EVENT_TRIGGER : SCHED_S_TASK_NO_VALID_TRIGGERS;
    }
    STDMETHOD(SetIdleWait)(WORD Wait, WORD Deadline)
    {
        m_IdleWait = Wait;
        m_IdleDeadline = Deadline;
        m_Dirty = TRUE;
        return S_OK;
    }
    STDMETHOD(GetIdleWait)(WORD *Wait, WORD *Deadline)
    {
        *Wait = m_IdleWait;
        *Deadline = m_IdleDeadline;
        return S_OK;
    }

    /* Right now */

    STDMETHOD(Run)()
    {
        GUID Id;

        return m_Saved ? TaskCall_Run(m_Path, NULL, 0, &Id) : SCHED_E_TASK_NOT_READY;
    }
    STDMETHOD(Terminate)()
    {
        TS_INFO Info;

        if (!GetInfo(&Info) || Info.State != TS_STATE_RUNNING)
            return SCHED_E_TASK_NOT_RUNNING;
        return TaskCall_Stop(m_Path, NULL);
    }
    STDMETHOD(EditWorkItem)(HWND Parent, DWORD)
    {
        WCHAR Line[MAX_TASK_PATH + 40];
        SHELLEXECUTEINFOW Info = { sizeof(Info) };

        if (!m_Saved)
            return SCHED_E_TASK_NOT_READY;
        StringCchPrintfW(Line, _countof(Line), L"/properties \"%s\"", m_Path);
        Info.fMask = SEE_MASK_NOCLOSEPROCESS;
        Info.hwnd = Parent;
        Info.lpFile = L"schedtasks.exe";
        Info.lpParameters = Line;
        Info.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&Info))
            return HRESULT_FROM_WIN32(GetLastError());
        if (Info.hProcess)
        {
            WaitForSingleObject(Info.hProcess, INFINITE);
            CloseHandle(Info.hProcess);
        }
        return Load();
    }
    STDMETHOD(GetMostRecentRunTime)(SYSTEMTIME *Out)
    {
        TS_INFO Info;

        if (GetInfo(&Info) && SetTime(Info.LastRun, Out))
            return S_OK;
        ZeroMemory(Out, sizeof(*Out));
        return SCHED_S_TASK_HAS_NOT_RUN;
    }
    STDMETHOD(GetStatus)(HRESULT *Out)
    {
        TS_INFO Info;

        *Out = SCHED_S_TASK_NOT_SCHEDULED;
        if (!GetInfo(&Info))
            return S_OK;
        if (Info.State == TS_STATE_RUNNING)
            *Out = SCHED_S_TASK_RUNNING;
        else if (!Info.Enabled)
            *Out = SCHED_S_TASK_DISABLED;
        else if (m_Count)
            *Out = Info.LastRun ? SCHED_S_TASK_READY : SCHED_S_TASK_HAS_NOT_RUN;
        return S_OK;
    }
    STDMETHOD(GetExitCode)(DWORD *Out)
    {
        TS_INFO Info;

        *Out = 0;
        if (!GetInfo(&Info) || !Info.LastRun)
            return SCHED_S_TASK_HAS_NOT_RUN;
        /* A program that couldn't be started gives the reason instead */
        if (FAILED((HRESULT)Info.LastResult) && HRESULT_FACILITY(Info.LastResult) == FACILITY_WIN32)
            return Info.LastResult;
        *Out = Info.LastResult;
        return S_OK;
    }

    /* About it */

    STDMETHOD(SetComment)(LPCWSTR Text) { return Put(L"RegistrationInfo/Description", Text); }
    STDMETHOD(GetComment)(LPWSTR *Out) { return Get(L"RegistrationInfo/Description", Out); }
    STDMETHOD(SetCreator)(LPCWSTR Text) { return Put(L"RegistrationInfo/Author", Text); }
    STDMETHOD(GetCreator)(LPWSTR *Out) { return Get(L"RegistrationInfo/Author", Out); }
    STDMETHOD(SetWorkItemData)(WORD Size, BYTE *Data)
    {
        BYTE *New = NULL;

        if (!Size != !Data)
            return E_INVALIDARG;
        if (Size)
        {
            New = (BYTE *)TaskMem_Alloc(Size);
            if (!New)
                return E_OUTOFMEMORY;
            memcpy(New, Data, Size);
        }
        TaskMem_Free(m_Data);
        m_Data = New;
        m_DataSize = Size;
        m_Dirty = TRUE;
        return S_OK;
    }
    STDMETHOD(GetWorkItemData)(WORD *Size, BYTE **Out)
    {
        *Size = 0;
        *Out = NULL;
        if (!m_DataSize)
            return S_OK;
        *Out = (BYTE *)CoTaskMemAlloc(m_DataSize);
        if (!*Out)
            return E_OUTOFMEMORY;
        memcpy(*Out, m_Data, m_DataSize);
        *Size = m_DataSize;
        return S_OK;
    }
    /* XP never had these four either */
    STDMETHOD(SetErrorRetryCount)(WORD) { return E_NOTIMPL; }
    STDMETHOD(GetErrorRetryCount)(WORD *) { return E_NOTIMPL; }
    STDMETHOD(SetErrorRetryInterval)(WORD) { return E_NOTIMPL; }
    STDMETHOD(GetErrorRetryInterval)(WORD *) { return E_NOTIMPL; }
    STDMETHOD(SetFlags)(DWORD Flags)
    {
        m_Flags = Flags & 0x7FFF;
        m_Dirty = TRUE;
        return S_OK;
    }
    STDMETHOD(GetFlags)(DWORD *Out)
    {
        *Out = m_Flags;
        return S_OK;
    }

    /* As whom. Empty is the system itself. */

    STDMETHOD(SetAccountInformation)(LPCWSTR Account, LPCWSTR Password)
    {
        PWSTR New = TaskMem_Dup(Account ? Account : L"");

        if (!New)
            return E_OUTOFMEMORY;
        TaskMem_Free(m_Account);
        m_Account = New;
        ForgetPassword();
        if (Password)
            m_Password = TaskMem_Dup(Password);
        m_Dirty = TRUE;
        return S_OK;
    }
    STDMETHOD(GetAccountInformation)(LPWSTR *Out)
    {
        WCHAR Name[256], Domain[256], Both[520];
        DWORD NameSize = _countof(Name), DomainSize = _countof(Domain);
        SID_NAME_USE Use;
        PCWSTR User;
        PSID Sid;
        BOOL Good;

        if (m_Account)
            return TextOut(m_Account, Out);
        User = TaskNode_Get(m_Root, L"Principals/Principal/UserId");
        if (!m_Saved || !User)
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        if (!wcscmp(User, L"S-1-5-18"))
            return TextOut(L"", Out);
        if (!ConvertStringSidToSidW(User, &Sid))
            return TextOut(User, Out);
        Good = LookupAccountSidW(NULL, Sid, Name, &NameSize, Domain, &DomainSize, &Use);
        LocalFree(Sid);
        if (!Good)
            return SCHED_E_ACCOUNT_NAME_NOT_FOUND;
        StringCchPrintfW(Both, _countof(Both), L"%s\\%s", Domain, Name);
        return TextOut(Both, Out);
    }

    /* What it starts */

    STDMETHOD(SetApplicationName)(LPCWSTR Name)
    {
        WCHAR Full[MAX_PATH];
        DWORD Length;

        if (Name && *Name)
        {
            Length = SearchPathW(NULL, Name, NULL, _countof(Full), Full, NULL);
            if (Length && Length < _countof(Full))
                Name = Full;
        }
        m_Dirty = TRUE;
        return TaskNode_Set(m_Root, L"Actions/Exec/Command", Name ? Name : L"") ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHOD(GetApplicationName)(LPWSTR *Out) { return Get(L"Actions/Exec/Command", Out); }
    STDMETHOD(SetParameters)(LPCWSTR Text) { return Put(L"Actions/Exec/Arguments", Text); }
    STDMETHOD(GetParameters)(LPWSTR *Out) { return Get(L"Actions/Exec/Arguments", Out); }
    STDMETHOD(SetWorkingDirectory)(LPCWSTR Text) { return Put(L"Actions/Exec/WorkingDirectory", Text); }
    STDMETHOD(GetWorkingDirectory)(LPWSTR *Out) { return Get(L"Actions/Exec/WorkingDirectory", Out); }
    STDMETHOD(SetPriority)(DWORD Priority)
    {
        if (Priority != REALTIME_PRIORITY_CLASS && Priority != HIGH_PRIORITY_CLASS &&
            Priority != NORMAL_PRIORITY_CLASS && Priority != IDLE_PRIORITY_CLASS &&
            Priority != ABOVE_NORMAL_PRIORITY_CLASS && Priority != BELOW_NORMAL_PRIORITY_CLASS)
        {
            return E_INVALIDARG;
        }
        m_Priority = Priority;
        m_Dirty = TRUE;
        return S_OK;
    }
    STDMETHOD(GetPriority)(DWORD *Out)
    {
        *Out = m_Priority;
        return S_OK;
    }
    /* There are none */
    STDMETHOD(SetTaskFlags)(DWORD) { return E_NOTIMPL; }
    STDMETHOD(GetTaskFlags)(DWORD *Out)
    {
        *Out = 0;
        return S_OK;
    }
    STDMETHOD(SetMaxRunTime)(DWORD Milliseconds)
    {
        m_MaxRunTime = Milliseconds;
        m_Dirty = TRUE;
        return S_OK;
    }
    STDMETHOD(GetMaxRunTime)(DWORD *Out)
    {
        *Out = m_MaxRunTime;
        return S_OK;
    }

    /* Its "file" */

    STDMETHOD(GetClassID)(CLSID *Out)
    {
        *Out = CLSID_CTask;
        return S_OK;
    }
    STDMETHOD(IsDirty)() { return m_Dirty ? S_OK : S_FALSE; }
    STDMETHOD(Load)(LPCOLESTR File, DWORD)
    {
        WCHAR Path[MAX_TASK_PATH];
        HRESULT hr = PathFromFile(File, Path);

        if (FAILED(hr))
            return hr;
        StringCchCopyW(m_Path, _countof(m_Path), Path);
        return Load();
    }
    STDMETHOD(Save)(LPCOLESTR File, BOOL Remember)
    {
        WCHAR Path[MAX_TASK_PATH];
        HRESULT hr;

        if (!File)
            return SaveAs(m_Path, TS_CREATE | TS_UPDATE);
        hr = PathFromFile(File, Path);
        if (SUCCEEDED(hr))
            hr = SaveAs(Path, TS_CREATE);
        if (SUCCEEDED(hr) && Remember)
            StringCchCopyW(m_Path, _countof(m_Path), Path);
        return hr;
    }
    STDMETHOD(SaveCompleted)(LPCOLESTR) { return S_OK; }
    STDMETHOD(GetCurFile)(LPOLESTR *Out)
    {
        WCHAR File[MAX_PATH + MAX_TASK_PATH];

        *File = 0;
        GetWindowsDirectoryW(File, MAX_PATH);
        StringCchCatW(File, _countof(File), L"\\Tasks");
        StringCchCatW(File, _countof(File), m_Path);
        StringCchCatW(File, _countof(File), L".job");
        return TextOut(File, Out);
    }

    HRESULT Load();

private:
    HRESULT Get(PCWSTR Path, LPWSTR *Out) { return TextOut(TaskNode_Get(m_Root, Path), Out); }
    HRESULT Put(PCWSTR Path, PCWSTR Text)
    {
        m_Dirty = TRUE;
        return TaskNode_Set(m_Root, Path, Text && *Text ? Text : NULL) ? S_OK : E_OUTOFMEMORY;
    }
    BOOL GetInfo(TS_INFO *Info)
    {
        if (!m_Saved || FAILED(TaskCall_GetInfo(m_Path, Info)))
            return FALSE;
        TaskCall_Free(Info->Owner);
        return TRUE;
    }
    void ForgetPassword()
    {
        if (m_Password)
            SecureZeroMemory(m_Password, wcslen(m_Password) * sizeof(WCHAR));
        TaskMem_Free(m_Password);
        m_Password = NULL;
    }
    OLDTRIGGER *AddTrigger()
    {
        OLDTRIGGER *New;

        if (m_Count >= 48)
            return NULL;
        New = (OLDTRIGGER *)TaskMem_Alloc((m_Count + 1) * sizeof(*New));
        if (!New)
            return NULL;
        if (m_Count)
            memcpy(New, m_Triggers, m_Count * sizeof(*New));
        TaskMem_Free(m_Triggers);
        m_Triggers = New;
        ZeroMemory(&New[m_Count], sizeof(*New));
        return &New[m_Count++];
    }
    void RemoveTrigger(WORD Index)
    {
        TaskNode_Release(m_Triggers[Index].Node);
        --m_Count;
        memmove(&m_Triggers[Index], &m_Triggers[Index + 1], (m_Count - Index) * sizeof(*m_Triggers));
    }
    /* The caller releases it */
    PTASKNODE NodeOf(WORD Index)
    {
        OLDTRIGGER *Trigger = &m_Triggers[Index];

        if (Trigger->Node)
            return TaskNode_Clone(Trigger->Node);
        return FromOld(&Trigger->Data, (m_Flags & FLAG_DELETE_WHEN_DONE) != 0);
    }
    TASKTIME NextAfter(TASKTIME Time)
    {
        TASKTIME Next, Best = TASK_NEVER;
        TASKTRIGGER Trigger;
        PTASKNODE Node;
        WORD i;

        for (i = 0; i < m_Count; ++i)
        {
            Node = NodeOf(i);
            if (Node && SUCCEEDED(TaskTrigger_Read(Node, &Trigger)))
            {
                Next = TaskTrigger_Next(&Trigger, Time);
                if (Next != TASK_NEVER && (Best == TASK_NEVER || Next < Best))
                    Best = Next;
            }
            TaskNode_Release(Node);
        }
        return Best;
    }
    HRESULT SaveAs(PCWSTR Path, DWORD Flags);

    PTASKNODE m_Root;
    OLDTRIGGER *m_Triggers;
    WORD m_Count;
    PWSTR m_Account, m_Password;
    BYTE *m_Data;
    WORD m_DataSize;
    DWORD m_Flags, m_MaxRunTime;
    WORD m_IdleWait, m_IdleDeadline;
    DWORD m_Priority;
    BOOL m_Dirty, m_Saved;
    WCHAR m_Path[MAX_TASK_PATH];
};

/* The flags that say the same as something in the XML. Default is what a missing one means there. */
static const struct
{
    DWORD Flag;
    PCWSTR Path;
    BOOL Turned, Default;
} g_Flags[] =
{
    { FLAG_DISABLED, L"Settings/Enabled", TRUE, TRUE },
    { FLAG_HIDDEN, L"Settings/Hidden", FALSE, FALSE },
    { FLAG_ONLY_IF_IDLE, L"Settings/RunOnlyIfIdle", FALSE, FALSE },
    { FLAG_KILL_ON_IDLE_END, L"Settings/IdleSettings/StopOnIdleEnd", FALSE, TRUE },
    { FLAG_RESTART_ON_IDLE, L"Settings/IdleSettings/RestartOnIdle", FALSE, FALSE },
    { FLAG_NOT_ON_BATTERIES, L"Settings/DisallowStartIfOnBatteries", FALSE, TRUE },
    { FLAG_KILL_ON_BATTERIES, L"Settings/StopIfGoingOnBatteries", FALSE, TRUE },
    { FLAG_ONLY_IF_ONLINE, L"Settings/RunOnlyIfNetworkAvailable", FALSE, FALSE },
    { FLAG_WAKE, L"Settings/WakeToRun", FALSE, FALSE },
};

static const struct
{
    DWORD Class;
    LONG First, Best;       /* from here on up, and what to write */
} g_Priorities[] =
{
    { IDLE_PRIORITY_CLASS, 9, 9 },
    { BELOW_NORMAL_PRIORITY_CLASS, 7, 7 },
    { NORMAL_PRIORITY_CLASS, 4, 5 },
    { ABOVE_NORMAL_PRIORITY_CLASS, 2, 3 },
    { HIGH_PRIORITY_CLASS, 1, 1 },
    { REALTIME_PRIORITY_CLASS, 0, 0 },
};

HRESULT
CTask::Load()
{
    PTASKNODE Root, Node, Next;
    TASKTRIGGER Trigger;
    TASK_TRIGGER Old;
    OLDTRIGGER *Added;
    ULONG i, Seconds;
    PCWSTR Text;
    PWSTR Xml;
    LONG Priority;
    HRESULT hr;

    hr = TaskCall_GetXml(m_Path, &Xml);
    if (FAILED(hr))
        return hr;
    hr = TaskXml_Parse(Xml, &Root, NULL, NULL);
    TaskCall_Free(Xml);
    if (FAILED(hr))
        return hr;
    TaskNode_Release(m_Root);
    m_Root = Root;

    while (m_Count)
        RemoveTrigger(0);
    Node = TaskNode_Find(Root, L"Triggers");
    for (Node = Node ? Node->Child : NULL; Node; Node = Next)
    {
        Next = Node->Next;
        /* Those an old program can't understand stay where they are */
        if (FAILED(TaskTrigger_Read(Node, &Trigger)) || !ToOld(&Trigger, &Old))
            continue;
        Added = AddTrigger();
        if (!Added)
            return E_OUTOFMEMORY;
        Added->Data = Old;
        Added->Node = TaskNode_AddRef(Node);
        TaskNode_Remove(Node);
    }

    m_Flags = 0;
    for (i = 0; i < _countof(g_Flags); ++i)
    {
        if (TaskNode_GetBool(Root, g_Flags[i].Path, g_Flags[i].Default) != g_Flags[i].Turned)
            m_Flags |= g_Flags[i].Flag;
    }
    if (TaskNode_Get(Root, L"Settings/DeleteExpiredTaskAfter"))
        m_Flags |= FLAG_DELETE_WHEN_DONE;
    Text = TaskNode_Get(Root, L"Principals/Principal/LogonType");
    if (Text && !wcscmp(Text, L"InteractiveToken"))
        m_Flags |= FLAG_INTERACTIVE | FLAG_ONLY_IF_LOGGED_ON;

    m_MaxRunTime = 259200000;
    Text = TaskNode_Get(Root, L"Settings/ExecutionTimeLimit");
    if (Text && TaskSpan_Parse(Text, &Seconds))
        m_MaxRunTime = Seconds && Seconds < INFINITE / 1000 ? Seconds * 1000 : INFINITE;
    m_IdleWait = 10;
    m_IdleDeadline = 60;
    Text = TaskNode_Get(Root, L"Settings/IdleSettings/Duration");
    if (Text && TaskSpan_Parse(Text, &Seconds))
        m_IdleWait = (WORD)min(Seconds / 60, 0xFFFF);
    Text = TaskNode_Get(Root, L"Settings/IdleSettings/WaitTimeout");
    if (Text && TaskSpan_Parse(Text, &Seconds))
        m_IdleDeadline = (WORD)min(Seconds / 60, 0xFFFF);
    Priority = TaskNode_GetInt(Root, L"Settings/Priority", 7);
    for (i = 0; i < _countof(g_Priorities) - 1 && Priority < g_Priorities[i].First; ++i);
    m_Priority = g_Priorities[i].Class;

    /* Our own way to write bytes, see SaveAs */
    TaskMem_Free(m_Data);
    m_Data = NULL;
    m_DataSize = 0;
    Text = TaskNode_Get(Root, L"Data");
    if (Text && !wcsncmp(Text, L"hex:", 4) && wcslen(Text + 4) / 2 <= 0xFFFF)
    {
        WORD Size = (WORD)(wcslen(Text + 4) / 2), j;
        WCHAR Digits[3] = { 0 };

        m_Data = Size ? (BYTE *)TaskMem_Alloc(Size) : NULL;
        for (j = 0; m_Data && j < Size; ++j)
        {
            Digits[0] = Text[4 + j * 2];
            Digits[1] = Text[5 + j * 2];
            m_Data[j] = (BYTE)wcstoul(Digits, NULL, 16);
        }
        m_DataSize = m_Data ? Size : 0;
    }
    TaskMem_Free(m_Account);
    m_Account = NULL;
    ForgetPassword();
    m_Dirty = FALSE;
    m_Saved = TRUE;
    return S_OK;
}

HRESULT
CTask::SaveAs(PCWSTR Path, DWORD Flags)
{
    PTASKNODE Root = TaskNode_Clone(m_Root), Triggers, Node;
    DWORD LogonType = LOGON_NONE;
    PCWSTR User = NULL;
    WCHAR Span[32];
    PWSTR Xml, Actual, Hex;
    BOOL HasEnd = FALSE;
    ULONG i;
    HRESULT hr;

    Triggers = Root ? TaskNode_Make(Root, L"Triggers") : NULL;
    if (!Triggers)
    {
        TaskNode_Release(Root);
        return E_OUTOFMEMORY;
    }
    for (i = 0; i < m_Count; ++i)
    {
        Node = NodeOf((WORD)i);
        if (!Node)
            continue;
        if (TaskNode_Get(Node, L"EndBoundary"))
            HasEnd = TRUE;
        TaskNode_Append(Triggers, Node);
        TaskNode_Release(Node);
    }

    for (i = 0; i < _countof(g_Flags); ++i)
        TaskNode_SetBool(Root, g_Flags[i].Path, ((m_Flags & g_Flags[i].Flag) != 0) != g_Flags[i].Turned);
    /* A task without an end never is done */
    if (!(m_Flags & FLAG_DELETE_WHEN_DONE) || !HasEnd)
        TaskNode_Set(Root, L"Settings/DeleteExpiredTaskAfter", NULL);
    else if (!TaskNode_Get(Root, L"Settings/DeleteExpiredTaskAfter"))
        TaskNode_Set(Root, L"Settings/DeleteExpiredTaskAfter", L"PT0S");
    TaskSpan_Format(m_MaxRunTime == INFINITE ? 0 : max((m_MaxRunTime + 999ULL) / 1000, 1), Span);
    TaskNode_Set(Root, L"Settings/ExecutionTimeLimit", Span);
    TaskSpan_Format(m_IdleWait * 60, Span);
    TaskNode_Set(Root, L"Settings/IdleSettings/Duration", Span);
    TaskSpan_Format(m_IdleDeadline * 60, Span);
    TaskNode_Set(Root, L"Settings/IdleSettings/WaitTimeout", Span);
    for (i = 0; i < _countof(g_Priorities); ++i)
    {
        if (g_Priorities[i].Class == m_Priority)
            TaskNode_SetInt(Root, L"Settings/Priority", g_Priorities[i].Best);
    }
    if (m_DataSize)
    {
        Hex = (PWSTR)TaskMem_Alloc((m_DataSize * 2 + 5) * sizeof(WCHAR));
        if (Hex)
        {
            wcscpy(Hex, L"hex:");
            for (i = 0; i < m_DataSize; ++i)
                StringCchPrintfW(Hex + 4 + i * 2, 3, L"%02x", m_Data[i]);
            TaskNode_Set(Root, L"Data", Hex);
            TaskMem_Free(Hex);
        }
    }

    if (m_Account && !*m_Account)
    {
        User = L"S-1-5-18";
        LogonType = LOGON_SERVICE;
    }
    else if (m_Account)
    {
        User = m_Account;
        LogonType = m_Password && !(m_Flags & FLAG_ONLY_IF_LOGGED_ON) ? LOGON_PASSWORD : LOGON_INTERACTIVE;
    }
    Xml = TaskXml_Write(Root);
    TaskNode_Release(Root);
    if (!Xml)
        return E_OUTOFMEMORY;
    hr = TaskCall_Register(Path, Xml, Flags, LogonType, User, m_Password, &Actual, NULL, NULL);
    TaskMem_Free(Xml);
    if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS))
        return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
    if (FAILED(hr))
        return hr;
    TaskCall_Free(Actual);
    m_Dirty = FALSE;
    m_Saved = TRUE;
    return S_OK;
}

/* A trigger is a number in its task, as in XP */

class CTrigger : public ITaskTrigger, public CBase
{
public:
    CTrigger(CTask *Task, WORD Index) : m_Task(Task), m_Index(Index) { Task->AddRef(); }
    ~CTrigger() { m_Task->Release(); }

    REFERENCES
    STDMETHOD(QueryInterface)(REFIID riid, void **Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_ITaskTrigger))
            return E_NOINTERFACE;
        *Out = static_cast<ITaskTrigger *>(this);
        AddRef();
        return S_OK;
    }
    STDMETHOD(SetTrigger)(const PTASK_TRIGGER In)
    {
        OLDTRIGGER *Trigger;

        if (!In || In->cbTriggerSize != sizeof(*In))
            return E_INVALIDARG;
        if (m_Index >= m_Task->m_Count)
            return SCHED_E_TRIGGER_NOT_FOUND;
        if (In->TriggerType > TASK_EVENT_TRIGGER_AT_LOGON ||
            !IsTime(In->wBeginYear, In->wBeginMonth, In->wBeginDay, In->wStartHour, In->wStartMinute) ||
            ((In->rgFlags & TASK_TRIGGER_FLAG_HAS_END_DATE) &&
             !IsTime(In->wEndYear, In->wEndMonth, In->wEndDay, 0, 0)) ||
            (In->MinutesInterval && In->MinutesDuration <= In->MinutesInterval))
        {
            return E_INVALIDARG;
        }
        Trigger = &m_Task->m_Triggers[m_Index];
        TaskNode_Release(Trigger->Node);
        Trigger->Node = NULL;
        Trigger->Data = *In;
        Trigger->Data.Reserved1 = Trigger->Data.Reserved2 = Trigger->Data.wRandomMinutesInterval = 0;
        m_Task->m_Dirty = TRUE;
        return S_OK;
    }
    STDMETHOD(GetTrigger)(PTASK_TRIGGER Out)
    {
        TRIGGER_TYPE_UNION Type;
        SIZE_T Size;

        if (!Out)
            return E_INVALIDARG;
        if (m_Index >= m_Task->m_Count)
            return SCHED_E_TRIGGER_NOT_FOUND;
        /* XP leaves alone what the type has no use for */
        Type = Out->Type;
        *Out = m_Task->m_Triggers[m_Index].Data;
        switch (Out->TriggerType)
        {
            case TASK_TIME_TRIGGER_DAILY: Size = sizeof(Type.Daily); break;
            case TASK_TIME_TRIGGER_WEEKLY: Size = sizeof(Type.Weekly); break;
            case TASK_TIME_TRIGGER_MONTHLYDATE: Size = sizeof(Type.MonthlyDate); break;
            case TASK_TIME_TRIGGER_MONTHLYDOW: Size = sizeof(Type.MonthlyDOW); break;
            default: Size = 0; break;
        }
        memcpy(&Type, &m_Task->m_Triggers[m_Index].Data.Type, Size);
        Out->Type = Type;
        return S_OK;
    }
    STDMETHOD(GetTriggerString)(LPWSTR *Out) { return m_Task->GetTriggerString(m_Index, Out); }

private:
    CTask *m_Task;
    WORD m_Index;
};

HRESULT STDMETHODCALLTYPE
CTask::GetTrigger(WORD Index, ITaskTrigger **Out)
{
    if (Index >= m_Count)
        return SCHED_E_TRIGGER_NOT_FOUND;
    *Out = new CTrigger(this, Index);
    return *Out ? S_OK : E_OUTOFMEMORY;
}

HRESULT STDMETHODCALLTYPE
CTask::CreateTrigger(WORD *Index, ITaskTrigger **Out)
{
    OLDTRIGGER *New = AddTrigger();
    SYSTEMTIME Time;
    HRESULT hr;

    if (!New)
        return E_OUTOFMEMORY;
    GetLocalTime(&Time);
    New->Data.cbTriggerSize = sizeof(New->Data);
    New->Data.wBeginYear = Time.wYear;
    New->Data.wBeginMonth = Time.wMonth;
    New->Data.wBeginDay = Time.wDay;
    New->Data.wStartHour = Time.wHour;
    New->Data.wStartMinute = Time.wMinute;
    New->Data.rgFlags = TASK_TRIGGER_FLAG_DISABLED;
    New->Data.TriggerType = TASK_TIME_TRIGGER_DAILY;
    New->Data.Type.Daily.DaysInterval = 1;
    hr = GetTrigger(m_Count - 1, Out);
    if (FAILED(hr))
    {
        RemoveTrigger(m_Count - 1);
        return hr;
    }
    *Index = m_Count - 1;
    m_Dirty = TRUE;
    return S_OK;
}

/* The list of tasks **********************************************************/

class CEnumTasks : public IEnumWorkItems, public CBase
{
public:
    CEnumTasks(ULONG At) : m_Names(NULL), m_Count(0), m_At(At) { }
    ~CEnumTasks() { TaskCall_FreeNames(m_Count, m_Names); }
    HRESULT Load() { return TaskCall_Enum(L"\\", FALSE, TRUE, &m_Count, &m_Names); }

    REFERENCES
    STDMETHOD(QueryInterface)(REFIID riid, void **Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_IEnumWorkItems))
            return E_NOINTERFACE;
        *Out = static_cast<IEnumWorkItems *>(this);
        AddRef();
        return S_OK;
    }
    STDMETHOD(Next)(ULONG Count, LPWSTR **Names, ULONG *Fetched)
    {
        WCHAR Name[MAX_TASK_PATH + 4];
        LPWSTR *List;
        ULONG i, Room;

        if (!Count || !Names || (!Fetched && Count > 1))
            return E_INVALIDARG;
        *Names = NULL;
        if (Fetched)
            *Fetched = 0;
        Room = m_At < m_Count ? min(Count, m_Count - m_At) : 0;
        if (!Room)
            return S_FALSE;
        List = (LPWSTR *)CoTaskMemAlloc(Room * sizeof(*List));
        if (!List)
            return E_OUTOFMEMORY;
        for (i = 0; i < Room; ++i)
        {
            StringCchPrintfW(Name, _countof(Name), L"%s.job", m_Names[m_At + i].Name);
            if (FAILED(TextOut(Name, &List[i])))
            {
                while (i)
                    CoTaskMemFree(List[--i]);
                CoTaskMemFree(List);
                return E_OUTOFMEMORY;
            }
        }
        m_At += Room;
        *Names = List;
        if (Fetched)
            *Fetched = Room;
        return Room == Count ? S_OK : S_FALSE;
    }
    STDMETHOD(Skip)(ULONG Count)
    {
        ULONG Left = m_At < m_Count ? m_Count - m_At : 0;

        m_At += min(Count, Left);
        return Count <= Left ? S_OK : S_FALSE;
    }
    STDMETHOD(Reset)()
    {
        m_At = 0;
        return S_OK;
    }
    STDMETHOD(Clone)(IEnumWorkItems **Out)
    {
        CEnumTasks *New = new CEnumTasks(m_At);
        HRESULT hr = New ? New->Load() : E_OUTOFMEMORY;

        *Out = NULL;
        if (SUCCEEDED(hr))
            *Out = New;
        else if (New)
            New->Release();
        return hr;
    }

private:
    TS_NAME *m_Names;
    DWORD m_Count;
    ULONG m_At;
};

/* Where programs start *******************************************************/

class CScheduler : public ITaskScheduler, public CBase
{
public:
    REFERENCES
    STDMETHOD(QueryInterface)(REFIID riid, void **Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_ITaskScheduler))
            return E_NOINTERFACE;
        *Out = static_cast<ITaskScheduler *>(this);
        AddRef();
        return S_OK;
    }
    /* Tasks on other PCs aren't supported */
    STDMETHOD(SetTargetComputer)(LPCWSTR Computer)
    {
        WCHAR Name[MAX_COMPUTERNAME_LENGTH + 1];
        DWORD Size = _countof(Name);

        if (!Computer || !*Computer)
            return S_OK;
        if (Computer[0] == L'\\' && Computer[1] == L'\\')
            Computer += 2;
        if (!GetComputerNameW(Name, &Size))
            return HRESULT_FROM_WIN32(GetLastError());
        return _wcsicmp(Name, Computer) ? HRESULT_FROM_WIN32(ERROR_BAD_NETPATH) : S_OK;
    }
    STDMETHOD(GetTargetComputer)(LPWSTR *Out)
    {
        WCHAR Name[MAX_COMPUTERNAME_LENGTH + 3] = L"\\\\";
        DWORD Size = _countof(Name) - 2;

        if (!Out)
            return E_INVALIDARG;
        if (!GetComputerNameW(Name + 2, &Size))
            return HRESULT_FROM_WIN32(GetLastError());
        return TextOut(Name, Out);
    }
    STDMETHOD(Enum)(IEnumWorkItems **Out)
    {
        CEnumTasks *List;
        HRESULT hr;

        if (!Out)
            return E_INVALIDARG;
        *Out = NULL;
        List = new CEnumTasks(0);
        hr = List ? List->Load() : E_OUTOFMEMORY;
        if (SUCCEEDED(hr))
            *Out = List;
        else if (List)
            List->Release();
        return hr;
    }
    STDMETHOD(Activate)(LPCWSTR Name, REFIID riid, IUnknown **Out)
    {
        WCHAR Path[MAX_TASK_PATH];
        CTask *Task;
        HRESULT hr = PathFromName(Name, Path);

        if (FAILED(hr))
            return hr;
        Task = new CTask(Path);
        if (!Task)
            return E_OUTOFMEMORY;
        hr = Task->IsGood() ? Task->Load() : E_OUTOFMEMORY;
        if (SUCCEEDED(hr))
            hr = Task->QueryInterface(riid, (void **)Out);
        Task->CBase::Less();
        return hr;
    }
    STDMETHOD(Delete)(LPCWSTR Name)
    {
        WCHAR Path[MAX_TASK_PATH];
        HRESULT hr = PathFromName(Name, Path);

        return SUCCEEDED(hr) ? TaskCall_Delete(Path, FALSE) : hr;
    }
    STDMETHOD(NewWorkItem)(LPCWSTR Name, REFCLSID rclsid, REFIID riid, IUnknown **Out)
    {
        WCHAR Path[MAX_TASK_PATH];
        CTask *Task;
        HRESULT hr;

        if (!IsEqualCLSID(rclsid, CLSID_CTask))
            return CLASS_E_CLASSNOTAVAILABLE;
        hr = PathFromName(Name, Path);
        if (FAILED(hr))
            return hr;
        Task = new CTask(Path);
        if (!Task)
            return E_OUTOFMEMORY;
        hr = Task->IsGood() ? Task->QueryInterface(riid, (void **)Out) : E_OUTOFMEMORY;
        Task->CBase::Less();
        return hr;
    }
    STDMETHOD(AddWorkItem)(LPCWSTR Name, IScheduledWorkItem *Item)
    {
        WCHAR Path[MAX_TASK_PATH];
        IPersistFile *File;
        HRESULT hr = PathFromName(Name, Path);

        if (FAILED(hr))
            return hr;
        if (!Item)
            return E_INVALIDARG;
        hr = Item->QueryInterface(IID_IPersistFile, (void **)&File);
        if (FAILED(hr))
            return hr;
        if (SUCCEEDED(StringCchCatW(Path, _countof(Path), L".job")))
            hr = File->Save(Path, TRUE);
        else
            hr = E_INVALIDARG;
        File->Release();
        return hr;
    }
    STDMETHOD(IsOfType)(LPCWSTR Name, REFIID riid)
    {
        WCHAR Path[MAX_TASK_PATH];
        TS_INFO Info;
        HRESULT hr = PathFromName(Name, Path);

        if (SUCCEEDED(hr))
            hr = TaskCall_GetInfo(Path, &Info);
        if (FAILED(hr))
            return hr;
        TaskCall_Free(Info.Owner);
        return IsEqualIID(riid, IID_ITask) || IsEqualIID(riid, IID_IScheduledWorkItem) ? S_OK : S_FALSE;
    }
};

/* The DLL ********************************************************************/

class CFactory : public IClassFactory
{
public:
    STDMETHOD(QueryInterface)(REFIID riid, void **Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_IClassFactory))
            return E_NOINTERFACE;
        *Out = static_cast<IClassFactory *>(this);
        return S_OK;
    }
    STDMETHOD_(ULONG, AddRef)() { return 2; }
    STDMETHOD_(ULONG, Release)() { return 1; }
    STDMETHOD(CreateInstance)(IUnknown *Outer, REFIID riid, void **Out)
    {
        CScheduler *Scheduler;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        if (Outer)
            return CLASS_E_NOAGGREGATION;
        Scheduler = new CScheduler();
        if (!Scheduler)
            return E_OUTOFMEMORY;
        hr = Scheduler->QueryInterface(riid, Out);
        Scheduler->Release();
        return hr;
    }
    STDMETHOD(LockServer)(BOOL Lock)
    {
        if (Lock)
            InterlockedIncrement(&g_Objects);
        else
            InterlockedDecrement(&g_Objects);
        return S_OK;
    }
};

static CFactory g_Factory;

STDAPI
DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *Out)
{
    if (!Out)
        return E_POINTER;
    *Out = NULL;
    if (!IsEqualCLSID(rclsid, CLSID_CTaskScheduler))
        return CLASS_E_CLASSNOTAVAILABLE;
    return g_Factory.QueryInterface(riid, Out);
}

STDAPI
DllCanUnloadNow(void)
{
    return g_Objects ? S_FALSE : S_OK;
}

STDAPI
DllRegisterServer(void)
{
    return __wine_register_resources(g_hInstance);
}

STDAPI
DllUnregisterServer(void)
{
    return __wine_unregister_resources(g_hInstance);
}

extern "C" BOOL WINAPI
DllMain(HINSTANCE hInstance, DWORD Reason, LPVOID)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        g_hInstance = hInstance;
        DisableThreadLibraryCalls(hInstance);
    }
    return TRUE;
}
