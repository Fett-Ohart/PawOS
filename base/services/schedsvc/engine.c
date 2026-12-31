/*
 * PROJECT:     PawOS task service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     When tasks start
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The engine looks at the clock when the next task is due, when something happens, and at least once a
 * minute. Looking that often costs nothing and makes it right again after sleep and after somebody set the
 * clock.
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(schedsvc);

/* Later than this doesn't count as on time: the PC was off, asleep, or somebody changed the clock */
#define LATE            (5 * TASK_MINUTE)
#define LOOK_AGAIN      60000

static BOOL g_LogonNoted;
static TASKTIME g_LastLook;

static ULONG
Random(ULONG Below)
{
    static ULONG Seed;

    if (!Seed)
        Seed = GetTickCount();
    return Below ? RtlRandomEx(&Seed) % Below : 0;
}

static BOOL
HasClock(const TASKTRIGGER *Trigger)
{
    return Trigger->When >= TaskWhenOnce && Trigger->When <= TaskWhenMonthlyWeekday;
}

static void
Plan(PTRIGGERSTATE State, TASKTIME After)
{
    if (HasClock(&State->Trigger))
    {
        State->Base = TaskTrigger_Next(&State->Trigger, After);
        State->Due = State->Base;
        if (State->Base != TASK_NEVER)
            State->Due += Random(State->Trigger.RandomDelay + 1) * TASK_SECOND;
    }
    else
    {
        State->Base = State->Due = TaskTrigger_NextRepeat(&State->Trigger, State->Anchor, After);
    }
}

/* Reads the schedule out of the task */
void
ResetTriggers(PTASK Task)
{
    PTASKNODE Node;
    TASKTIME Now = TaskTime_Now(), After;
    ULONG i;

    Task->Enabled = TaskNode_GetBool(Task->Root, L"Settings/Enabled", TRUE);
    TaskMem_Free(Task->Triggers);
    Task->Triggers = NULL;
    Task->TriggerCount = 0;
    Node = TaskNode_Find(Task->Root, L"Triggers");
    for (Node = Node ? Node->Child : NULL; Node && Task->TriggerCount < MAX_TRIGGERS; Node = Node->Next)
        ++Task->TriggerCount;
    if (Task->TriggerCount)
        Task->Triggers = TaskMem_Alloc(Task->TriggerCount * sizeof(TRIGGERSTATE));
    if (!Task->Triggers)
        Task->TriggerCount = 0;
    Node = TaskNode_Find(Task->Root, L"Triggers");
    Node = Node ? Node->Child : NULL;
    for (i = 0; i < Task->TriggerCount; ++i, Node = Node->Next)
    {
        if (FAILED(TaskTrigger_Read(Node, &Task->Triggers[i].Trigger)))
            Task->Triggers[i].Trigger.Enabled = FALSE;
    }

    /* "Start as soon as possible after a missed start" looks back to the last time it ran */
    After = Now;
    if (Task->Enabled && TaskNode_GetBool(Task->Root, L"Settings/StartWhenAvailable", FALSE))
        After = min(Now, TaskTime_FromUtc(max(Task->LastRun, Task->Registered)));
    for (i = 0; i < Task->TriggerCount; ++i)
        Plan(&Task->Triggers[i], After);
}

/* Something happened that starts tasks: logging on, idle and so on. UserSid may be NULL. */
void
FireTriggers(PTASK Task, TASKWHEN When, PCWSTR UserSid, DWORD Session)
{
    WCHAR Sid[SECURITY_MAX_SID_SIZE * 3];
    TASKTIME Now = TaskTime_Now();
    PTRIGGERSTATE State;
    ULONG i;

    if (!Task->Enabled)
        return;
    for (i = 0; i < Task->TriggerCount; ++i)
    {
        State = &Task->Triggers[i];
        if (State->Trigger.When != When || !State->Trigger.Enabled)
            continue;
        if ((State->Trigger.Start != TASK_NEVER && Now < State->Trigger.Start) ||
            (State->Trigger.End != TASK_NEVER && Now > State->Trigger.End))
        {
            continue;
        }
        if (UserSid && *State->Trigger.User &&
            (!ResolveUser(State->Trigger.User, Sid, _countof(Sid)) || wcscmp(Sid, UserSid)))
        {
            continue;
        }
        State->Due = State->Base = Now + (State->Trigger.Delay + Random(State->Trigger.RandomDelay + 1)) * TASK_SECOND;
        State->Anchor = State->Due;
        Task->LogonSession = Session;
        TRACE("%S goes off, reason %d\n", Task->Path, When);
    }
}

void
FireAll(TASKWHEN When, PCWSTR UserSid, DWORD Session)
{
    PLIST_ENTRY Entry;

    for (Entry = g_Tasks.Flink; Entry != &g_Tasks; Entry = Entry->Flink)
        FireTriggers(CONTAINING_RECORD(Entry, TASK, Entry), When, UserSid, Session);
}

void
NoteLogon(void)
{
    g_LogonNoted = TRUE;
    SetEvent(g_Wake);
}

TASKTIME
NextRunOf(PTASK Task)
{
    TASKTIME Best = TASK_NEVER, Due;
    ULONG i;

    if (!Task->Enabled)
        return TASK_NEVER;
    for (i = 0; i < Task->TriggerCount; ++i)
    {
        Due = Task->Triggers[i].Due;
        if (Due != TASK_NEVER && (Best == TASK_NEVER || Due < Best))
            Best = Due;
    }
    return Best;
}

DWORD
StateOf(PTASK Task)
{
    if (CountRuns(Task))
        return TS_STATE_RUNNING;
    if (!Task->Enabled)
        return TS_STATE_DISABLED;
    return Task->Queued || Task->WaitUntil != TASK_NEVER ? TS_STATE_QUEUED : TS_STATE_READY;
}

/* Conditions *****************************************************************/

/* How long nobody touched mouse or keyboard, in seconds */
static ULONG
IdleSeconds(void)
{
    LASTINPUTINFO Info = { sizeof(Info) };

    if (!GetLastInputInfo(&Info))
        return 0;
    return (GetTickCount() - Info.dwTime) / 1000;
}

static BOOL
IsOnBattery(void)
{
    SYSTEM_POWER_STATUS Status;

    return GetSystemPowerStatus(&Status) && Status.ACLineStatus == 0;
}

static BOOL
IsOnline(void)
{
    DWORD Index;

    /* Is there a way out? Nothing gets sent. */
    return GetBestInterface(0x08080808, &Index) == NO_ERROR;
}

static ULONG
Span(PTASK Task, PCWSTR Path, ULONG Default)
{
    PCWSTR Text = TaskNode_Get(Task->Root, Path);
    ULONG Seconds;

    return Text && TaskSpan_Parse(Text, &Seconds) ? Seconds : Default;
}

/* Starts it now, if its settings allow it */
static void
TryStart(PTASK Task, TASKTIME Now, BOOL ByIdle)
{
    BOOL NeedsIdle = TaskNode_GetBool(Task->Root, L"Settings/RunOnlyIfIdle", FALSE);
    PCWSTR Policy;
    HRESULT hr;
    PRUN Run;

    if (!Task->Enabled)
        return;
    if (TaskNode_GetBool(Task->Root, L"Settings/DisallowStartIfOnBatteries", TRUE) && IsOnBattery())
    {
        LogLine(Task->Path, L"Not started, the computer runs on battery");
        Task->LastResult = SCHED_E_TASK_ATTEMPTED;
        return;
    }
    if (TaskNode_GetBool(Task->Root, L"Settings/RunOnlyIfNetworkAvailable", FALSE) && !IsOnline())
    {
        LogLine(Task->Path, L"Not started, there is no network");
        Task->LastResult = SCHED_E_TASK_ATTEMPTED;
        ++Task->Missed;
        SaveTaskState(Task);
        return;
    }
    if (NeedsIdle && IdleSeconds() < Span(Task, L"Settings/IdleSettings/Duration", 600))
    {
        if (Task->WaitUntil == TASK_NEVER)
            Task->WaitUntil = Now + Span(Task, L"Settings/IdleSettings/WaitTimeout", 3600) * TASK_SECOND;
        return;
    }
    Task->WaitUntil = TASK_NEVER;

    if (CountRuns(Task))
    {
        Policy = TaskNode_Get(Task->Root, L"Settings/MultipleInstancesPolicy");
        if (Policy && !wcscmp(Policy, L"Queue"))
        {
            Task->Queued = TRUE;
            return;
        }
        if (Policy && !wcscmp(Policy, L"StopExisting"))
        {
            PLIST_ENTRY Entry;

            for (Entry = g_Runs.Flink; Entry != &g_Runs; Entry = Entry->Flink)
            {
                Run = CONTAINING_RECORD(Entry, RUN, Entry);
                if (Run->Task == Task)
                    StopRun(Run);
            }
        }
        else if (!Policy || wcscmp(Policy, L"Parallel"))
        {
            LogLine(Task->Path, L"Not started, it is still running from the last time");
            return;
        }
    }

    hr = StartRun(Task, NULL, (NeedsIdle || ByIdle) &&
                  TaskNode_GetBool(Task->Root, L"Settings/IdleSettings/StopOnIdleEnd", TRUE), &Run);
    if (SUCCEEDED(hr))
    {
        Task->Retries = 0;
        Task->Waiting = FALSE;
    }
    else if (hr == SCHED_E_USER_NOT_LOGGED_ON &&
             TaskNode_GetBool(Task->Root, L"Settings/StartWhenAvailable", FALSE))
    {
        /* As soon as they are there */
        if (!Task->Waiting)
            LogLine(Task->Path, L"Waits until its user logs on");
        Task->Waiting = TRUE;
        Task->RetryAt = Now + TASK_MINUTE;
    }
    else if (Task->Retries < (ULONG)TaskNode_GetInt(Task->Root, L"Settings/RestartOnFailure/Count", 0))
    {
        ++Task->Retries;
        Task->RetryAt = Now + max(60, Span(Task, L"Settings/RestartOnFailure/Interval", 60)) * TASK_SECOND;
    }
}

/* Has it an end, is that over, and does it want to be deleted then? */
static BOOL
IsUsedUp(PTASK Task, TASKTIME Now)
{
    TASKTIME End = TASK_NEVER;
    ULONG i;

    if (!TaskNode_Get(Task->Root, L"Settings/DeleteExpiredTaskAfter") || !Task->TriggerCount || CountRuns(Task))
        return FALSE;
    for (i = 0; i < Task->TriggerCount; ++i)
    {
        if (Task->Triggers[i].Trigger.End == TASK_NEVER)
            return FALSE;
        End = max(End, Task->Triggers[i].Trigger.End);
    }
    return Now > End + Span(Task, L"Settings/DeleteExpiredTaskAfter", 0) * TASK_SECOND;
}

DWORD
RunEngine(void)
{
    TASKTIME Now = TaskTime_Now(), Next = Now + LOOK_AGAIN * (TASK_SECOND / 1000), Due;
    PLIST_ENTRY Entry, Following;
    PTRIGGERSTATE State;
    BOOL Start, ByIdle, Late, ClockBack = Now + TASK_MINUTE < g_LastLook;
    TASKTIME Jump = ClockBack ? g_LastLook - Now : 0;
    BOOL IsIdle = IdleSeconds() >= 60;
    PTASK Task;
    ULONG i, Idle = IdleSeconds();

    g_LastLook = Now;
    CheckRuns(IsIdle);
    CheckLogons(FALSE);
    if (g_LogonNoted)
    {
        /* The shell needs a moment to come up. Look every two seconds until it did. */
        static ULONG Tries;

        Next = Now + 2 * TASK_SECOND;
        if (++Tries >= 30)
        {
            Tries = 0;
            g_LogonNoted = FALSE;
        }
    }

    for (Entry = g_Tasks.Flink; Entry != &g_Tasks; Entry = Following)
    {
        Following = Entry->Flink;
        Task = CONTAINING_RECORD(Entry, TASK, Entry);
        if (g_Paused)
            continue;
        /* When summer time ends, the hour comes twice. What runs once a day shouldn't. */
        for (i = 0; i < Task->TriggerCount && ClockBack; ++i)
        {
            if (Jump > 61 * TASK_MINUTE || Task->Triggers[i].Trigger.RepeatEvery)
                Plan(&Task->Triggers[i], Now);
        }
        if (IsUsedUp(Task, Now))
        {
            LogLine(Task->Path, L"Deleted, its time is over");
            DeleteTask(Task);
            continue;
        }

        Start = ByIdle = FALSE;
        for (i = 0; i < Task->TriggerCount; ++i)
        {
            State = &Task->Triggers[i];
            /* Idle tasks go off once each time the PC falls idle, so not if they did since it began */
            if (State->Trigger.When == TaskWhenIdle && IsIdle &&
                Idle >= Span(Task, L"Settings/IdleSettings/Duration", 600) &&
                State->Anchor + Idle * TASK_SECOND < Now)
            {
                FireTriggers(Task, TaskWhenIdle, NULL, 0);
            }
            if (State->Due == TASK_NEVER || State->Due > Now)
                continue;
            Late = Now - State->Due > LATE;
            Plan(State, HasClock(&State->Trigger) ? max(Now, State->Base) : Now);
            if (Late && !TaskNode_GetBool(Task->Root, L"Settings/StartWhenAvailable", FALSE))
            {
                ++Task->Missed;
                SaveTaskState(Task);
                LogLine(Task->Path, L"Missed, the computer was off or asleep");
                continue;
            }
            Start = TRUE;
            ByIdle |= State->Trigger.When == TaskWhenIdle;
        }
        if (Task->RetryAt != TASK_NEVER && Task->RetryAt <= Now)
        {
            Task->RetryAt = TASK_NEVER;
            Start = TRUE;
        }
        if (Task->Queued && !CountRuns(Task))
        {
            Task->Queued = FALSE;
            Start = TRUE;
        }
        if (Task->WaitUntil != TASK_NEVER)
        {
            if (Now > Task->WaitUntil)
            {
                Task->WaitUntil = TASK_NEVER;
                ++Task->Missed;
                SaveTaskState(Task);
                LogLine(Task->Path, L"Not started, the computer was never idle");
            }
            else
            {
                Start = TRUE;
            }
        }
        if (Start)
            TryStart(Task, Now, ByIdle);

        Due = NextRunOf(Task);
        if (Due != TASK_NEVER && Due < Next)
            Next = Due;
        if (Task->RetryAt != TASK_NEVER && Task->RetryAt < Next)
            Next = Task->RetryAt;
    }

    for (Entry = g_Runs.Flink; Entry != &g_Runs; Entry = Entry->Flink)
    {
        PRUN Run = CONTAINING_RECORD(Entry, RUN, Entry);

        if (Run->Deadline != TASK_NEVER && Run->Deadline < Next)
            Next = Run->Deadline;
        if (Run->StopOnActivity)
            Next = min(Next, Now + 5 * TASK_SECOND);
    }
    if (Next <= Now)
        return 100;
    return (DWORD)min((Next - Now) / (TASK_SECOND / 1000) + 20, LOOK_AGAIN);
}
