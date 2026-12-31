/*
 * PROJECT:     PawOS scheduled tasks
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Times, triggers, and when a task runs next
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Schedules are in local time, so that "every day at 9" stays at 9 when the clocks change.
 */

#include "pawtasks_p.h"

/* A schedule that doesn't come up within this many days (February 29 in a leap year does) never will */
#define MAX_DAYS    (9 * 366)

static const PCWSTR g_Weekdays[] =
    { L"Sunday", L"Monday", L"Tuesday", L"Wednesday", L"Thursday", L"Friday", L"Saturday" };
static const PCWSTR g_Months[] =
    { L"January", L"February", L"March", L"April", L"May", L"June", L"July",
      L"August", L"September", L"October", L"November", L"December" };

static const struct { PCWSTR Name; TASKWHEN When; } g_Kinds[] =
{
    { L"TimeTrigger", TaskWhenOnce }, { L"BootTrigger", TaskWhenBoot }, { L"LogonTrigger", TaskWhenLogon },
    { L"IdleTrigger", TaskWhenIdle }, { L"RegistrationTrigger", TaskWhenRegistered },
    { L"SessionStateChangeTrigger", TaskWhenSession }, { L"EventTrigger", TaskWhenEvent },
};

/* Times **********************************************************************/

TASKTIME
TaskTime_FromSystem(const SYSTEMTIME *Time)
{
    FILETIME File;

    if (!SystemTimeToFileTime(Time, &File))
        return TASK_NEVER;
    return ((ULONGLONG)File.dwHighDateTime << 32) | File.dwLowDateTime;
}

void
TaskTime_ToSystem(TASKTIME Time, SYSTEMTIME *Result)
{
    FILETIME File;

    File.dwLowDateTime = (DWORD)Time;
    File.dwHighDateTime = (DWORD)(Time >> 32);
    if (!FileTimeToSystemTime(&File, Result))
        ZeroMemory(Result, sizeof(*Result));
}

TASKTIME
TaskTime_ToUtc(TASKTIME Local)
{
    SYSTEMTIME Time, Utc;

    TaskTime_ToSystem(Local, &Time);
    if (!TzSpecificLocalTimeToSystemTime(NULL, &Time, &Utc))
        return Local;
    return TaskTime_FromSystem(&Utc);
}

TASKTIME
TaskTime_FromUtc(TASKTIME Utc)
{
    SYSTEMTIME Time, Local;

    TaskTime_ToSystem(Utc, &Time);
    if (!SystemTimeToTzSpecificLocalTime(NULL, &Time, &Local))
        return Utc;
    return TaskTime_FromSystem(&Local);
}

TASKTIME
TaskTime_Now(void)
{
    SYSTEMTIME Time;

    GetLocalTime(&Time);
    return TaskTime_FromSystem(&Time);
}

static BOOL
Digits(PCWSTR *Text, ULONG Count, WORD *Value)
{
    ULONG Result = 0;

    while (Count--)
    {
        if (**Text < L'0' || **Text > L'9')
            return FALSE;
        Result = Result * 10 + (*(*Text)++ - L'0');
    }
    *Value = (WORD)Result;
    return TRUE;
}

BOOL
TaskTime_Parse(PCWSTR Text, TASKTIME *Time)
{
    SYSTEMTIME System = { 0 };
    WORD Hours, Minutes;
    TASKTIME Offset;
    WCHAR Sign;

    *Time = TASK_NEVER;
    if (!Digits(&Text, 4, &System.wYear) || *Text++ != L'-' ||
        !Digits(&Text, 2, &System.wMonth) || *Text++ != L'-' ||
        !Digits(&Text, 2, &System.wDay))
    {
        return FALSE;
    }
    if (*Text)
    {
        if (*Text++ != L'T' ||
            !Digits(&Text, 2, &System.wHour) || *Text++ != L':' ||
            !Digits(&Text, 2, &System.wMinute))
        {
            return FALSE;
        }
        if (*Text == L':' && (++Text, !Digits(&Text, 2, &System.wSecond)))
            return FALSE;
        if (*Text == L'.')
        {
            ++Text;
            while (*Text >= L'0' && *Text <= L'9')
                ++Text;
        }
    }
    *Time = TaskTime_FromSystem(&System);
    if (*Time == TASK_NEVER)
        return FALSE;
    if (!*Text)
        return TRUE;

    /* It says where in the world: that moment, on our clock */
    Sign = *Text++;
    if (Sign == L'+' || Sign == L'-')
    {
        if (!Digits(&Text, 2, &Hours) || *Text++ != L':' || !Digits(&Text, 2, &Minutes))
            return FALSE;
        Offset = (Hours * 60 + Minutes) * TASK_MINUTE;
        *Time = Sign == L'+' ? *Time - Offset : *Time + Offset;
    }
    else if (Sign != L'Z')
    {
        return FALSE;
    }
    *Time = TaskTime_FromUtc(*Time);
    return !*Text;
}

void
TaskTime_Format(TASKTIME Time, PWSTR Buffer)
{
    SYSTEMTIME System;

    TaskTime_ToSystem(Time, &System);
    StringCchPrintfW(Buffer, 20, L"%04u-%02u-%02uT%02u:%02u:%02u", System.wYear, System.wMonth, System.wDay,
                     System.wHour, System.wMinute, System.wSecond);
}

BOOL
TaskSpan_Parse(PCWSTR Text, ULONG *Seconds)
{
    static const struct { WCHAR Unit; BOOL Time; ULONG Seconds; } Units[] =
        { { L'Y', FALSE, 365 * 86400 }, { L'M', FALSE, 30 * 86400 }, { L'D', FALSE, 86400 },
          { L'H', TRUE, 3600 }, { L'M', TRUE, 60 }, { L'S', TRUE, 1 } };
    ULONGLONG Total = 0, Number;
    BOOL Time = FALSE, Any = FALSE;
    ULONG i = 0;

    *Seconds = 0;
    if (*Text++ != L'P')
        return FALSE;
    while (*Text)
    {
        if (*Text == L'T' && !Time)
        {
            Time = TRUE;
            ++Text;
        }
        if (*Text < L'0' || *Text > L'9')
            return FALSE;
        for (Number = 0; *Text >= L'0' && *Text <= L'9'; ++Text)
        {
            Number = Number * 10 + (*Text - L'0');
            if (Number > LONG_MAX)
                return FALSE;
        }
        while (i < _countof(Units) && (Units[i].Unit != *Text || Units[i].Time != Time))
            ++i;
        if (i == _countof(Units))
            return FALSE;
        Total += Number * Units[i++].Seconds;
        ++Text;
        Any = TRUE;
    }
    if (!Any || Total > ULONG_MAX)
        return FALSE;
    *Seconds = (ULONG)Total;
    return TRUE;
}

void
TaskSpan_Format(ULONG Seconds, PWSTR Buffer)
{
    ULONG Days = Seconds / 86400, Hours = Seconds / 3600 % 24, Minutes = Seconds / 60 % 60;
    size_t Left = 32;

    if (!Seconds)
    {
        StringCchCopyW(Buffer, Left, L"PT0S");
        return;
    }
    StringCchCopyExW(Buffer, Left, L"P", &Buffer, &Left, 0);
    if (Days)
        StringCchPrintfExW(Buffer, Left, &Buffer, &Left, 0, L"%luD", Days);
    if (Seconds % 86400)
        StringCchCopyExW(Buffer, Left, L"T", &Buffer, &Left, 0);
    if (Hours)
        StringCchPrintfExW(Buffer, Left, &Buffer, &Left, 0, L"%luH", Hours);
    if (Minutes)
        StringCchPrintfExW(Buffer, Left, &Buffer, &Left, 0, L"%luM", Minutes);
    if (Seconds % 60)
        StringCchPrintfExW(Buffer, Left, &Buffer, &Left, 0, L"%luS", Seconds % 60);
}

/* Triggers *******************************************************************/

/* <DaysOfWeek><Monday/><Friday/></DaysOfWeek> */
static HRESULT
ReadNames(PTASKNODE Node, const PCWSTR *Names, ULONG Count, ULONG *Mask)
{
    ULONG i;

    *Mask = 0;
    for (Node = Node ? Node->Child : NULL; Node; Node = Node->Next)
    {
        for (i = 0; i < Count && wcscmp(Node->Name, Names[i]); ++i);
        if (i == Count)
            return SCHED_E_UNEXPECTEDNODE;
        *Mask |= 1 << i;
    }
    return S_OK;
}

/* <DaysOfMonth><Day>1</Day><Day>Last</Day></DaysOfMonth> */
static HRESULT
ReadNumbers(PTASKNODE Node, PCWSTR Name, ULONG Count, ULONG Last, ULONG *Mask)
{
    LONG Value;

    *Mask = 0;
    for (Node = Node ? Node->Child : NULL; Node; Node = Node->Next)
    {
        if (wcscmp(Node->Name, Name))
            return SCHED_E_UNEXPECTEDNODE;
        if (Node->Text && !_wcsicmp(Node->Text, L"Last"))
        {
            *Mask |= Last;
            continue;
        }
        Value = TaskNode_GetInt(Node, NULL, 0);
        if (Value < 1 || Value > (LONG)Count)
            return SCHED_E_INVALIDVALUE;
        *Mask |= 1 << (Value - 1);
    }
    return S_OK;
}

static HRESULT
ReadSpan(PTASKNODE Node, PCWSTR Path, ULONG *Seconds)
{
    PCWSTR Text = TaskNode_Get(Node, Path);

    *Seconds = 0;
    return !Text || TaskSpan_Parse(Text, Seconds) ? S_OK : SCHED_E_INVALIDVALUE;
}

static HRESULT
ReadCalendar(PTASKNODE Node, PTASKTRIGGER Trigger)
{
    PTASKNODE Part;
    LONG Every;
    HRESULT hr;

    Trigger->Every = 1;
    Trigger->Months = TASK_ALL_MONTHS;
    if ((Part = TaskNode_Find(Node, L"ScheduleByDay")))
    {
        Trigger->When = TaskWhenDaily;
        Every = TaskNode_GetInt(Part, L"DaysInterval", 1);
        if (Every < 1 || Every > 365)
            return SCHED_E_INVALIDVALUE;
        Trigger->Every = Every;
        return S_OK;
    }
    if ((Part = TaskNode_Find(Node, L"ScheduleByWeek")))
    {
        Trigger->When = TaskWhenWeekly;
        Every = TaskNode_GetInt(Part, L"WeeksInterval", 1);
        if (Every < 1 || Every > 52)
            return SCHED_E_INVALIDVALUE;
        Trigger->Every = Every;
        return ReadNames(TaskNode_Find(Part, L"DaysOfWeek"), g_Weekdays, 7, &Trigger->Weekdays);
    }
    if ((Part = TaskNode_Find(Node, L"ScheduleByMonth")))
    {
        Trigger->When = TaskWhenMonthly;
        hr = ReadNumbers(TaskNode_Find(Part, L"DaysOfMonth"), L"Day", 31, TASK_DAY_LAST, &Trigger->Days);
        if (FAILED(hr))
            return hr;
    }
    else if ((Part = TaskNode_Find(Node, L"ScheduleByMonthDayOfWeek")))
    {
        Trigger->When = TaskWhenMonthlyWeekday;
        hr = ReadNumbers(TaskNode_Find(Part, L"Weeks"), L"Week", 4, TASK_WEEK_LAST, &Trigger->Weeks);
        if (FAILED(hr))
            return hr;
        hr = ReadNames(TaskNode_Find(Part, L"DaysOfWeek"), g_Weekdays, 7, &Trigger->Weekdays);
        if (FAILED(hr))
            return hr;
    }
    else
    {
        return SCHED_E_MISSINGNODE;
    }
    Node = TaskNode_Find(Part, L"Months");
    return Node ? ReadNames(Node, g_Months, 12, &Trigger->Months) : S_OK;
}

HRESULT
TaskTrigger_Read(PTASKNODE Node, PTASKTRIGGER Trigger)
{
    PCWSTR Text;
    ULONG i;
    HRESULT hr = S_OK;

    ZeroMemory(Trigger, sizeof(*Trigger));
    if (!wcscmp(Node->Name, L"CalendarTrigger"))
    {
        hr = ReadCalendar(Node, Trigger);
    }
    else
    {
        for (i = 0; i < _countof(g_Kinds) && wcscmp(Node->Name, g_Kinds[i].Name); ++i);
        if (i == _countof(g_Kinds))
            return SCHED_E_UNEXPECTEDNODE;
        Trigger->When = g_Kinds[i].When;
    }
    if (FAILED(hr))
        return hr;

    Trigger->Enabled = TaskNode_GetBool(Node, L"Enabled", TRUE);
    Text = TaskNode_Get(Node, L"StartBoundary");
    if (Text && *Text && !TaskTime_Parse(Text, &Trigger->Start))
        return SCHED_E_INVALIDVALUE;
    Text = TaskNode_Get(Node, L"EndBoundary");
    if (Text && *Text && !TaskTime_Parse(Text, &Trigger->End))
        return SCHED_E_INVALIDVALUE;
    if (Trigger->When <= TaskWhenMonthlyWeekday && Trigger->Start == TASK_NEVER)
        return SCHED_E_MISSINGNODE;

    if (FAILED(hr = ReadSpan(Node, L"Repetition/Interval", &Trigger->RepeatEvery)) ||
        FAILED(hr = ReadSpan(Node, L"Repetition/Duration", &Trigger->RepeatFor)) ||
        FAILED(hr = ReadSpan(Node, L"ExecutionTimeLimit", &Trigger->Limit)) ||
        FAILED(hr = ReadSpan(Node, L"Delay", &Trigger->Delay)) ||
        FAILED(hr = ReadSpan(Node, L"RandomDelay", &Trigger->RandomDelay)))
    {
        return hr;
    }
    /* From one minute to 31 days, as documented */
    if (TaskNode_Get(Node, L"Repetition/Interval") &&
        (Trigger->RepeatEvery < 60 || Trigger->RepeatEvery > 31 * 86400))
    {
        return SCHED_E_INVALIDVALUE;
    }
    Trigger->StopAtEnd = TaskNode_GetBool(Node, L"Repetition/StopAtDurationEnd", FALSE);
    Text = TaskNode_Get(Node, L"UserId");
    if (Text)
        StringCchCopyW(Trigger->User, _countof(Trigger->User), Text);
    return S_OK;
}

static void
WriteSpan(PTASKNODE Node, PCWSTR Path, ULONG Seconds)
{
    WCHAR Buffer[32];

    if (!Seconds)
        return;
    TaskSpan_Format(Seconds, Buffer);
    TaskNode_Set(Node, Path, Buffer);
}

static void
WriteNames(PTASKNODE Node, PCWSTR Path, const PCWSTR *Names, ULONG Count, ULONG Mask)
{
    PTASKNODE Child;
    ULONG i;

    Node = TaskNode_Make(Node, Path);
    for (i = 0; Node && i < Count; ++i)
    {
        if ((Mask & (1 << i)) && (Child = TaskNode_Create(Names[i])))
        {
            TaskNode_Append(Node, Child);
            TaskNode_Release(Child);
        }
    }
}

static void
WriteNumbers(PTASKNODE Node, PCWSTR Path, PCWSTR Name, ULONG Count, ULONG Last, ULONG Mask)
{
    PTASKNODE Child;
    ULONG i;

    Node = TaskNode_Make(Node, Path);
    for (i = 0; Node && i <= Count; ++i)
    {
        if (!(Mask & (i == Count ? Last : 1UL << i)) || !(Child = TaskNode_Create(Name)))
            continue;
        if (i == Count)
            TaskNode_Set(Child, NULL, L"Last");
        else
            TaskNode_SetInt(Child, NULL, i + 1);
        TaskNode_Append(Node, Child);
        TaskNode_Release(Child);
    }
}

PTASKNODE
TaskTrigger_Write(const TASKTRIGGER *Trigger)
{
    PTASKNODE Node;
    PCWSTR Name = L"CalendarTrigger";
    WCHAR Buffer[32];
    ULONG i;

    for (i = 0; i < _countof(g_Kinds); ++i)
    {
        if (g_Kinds[i].When == Trigger->When)
            Name = g_Kinds[i].Name;
    }
    Node = TaskNode_Create(Name);
    if (!Node)
        return NULL;
    if (Trigger->Start != TASK_NEVER)
    {
        TaskTime_Format(Trigger->Start, Buffer);
        TaskNode_Set(Node, L"StartBoundary", Buffer);
    }
    if (Trigger->End != TASK_NEVER)
    {
        TaskTime_Format(Trigger->End, Buffer);
        TaskNode_Set(Node, L"EndBoundary", Buffer);
    }
    TaskNode_SetBool(Node, L"Enabled", Trigger->Enabled);
    if (Trigger->RepeatEvery)
    {
        WriteSpan(Node, L"Repetition/Interval", Trigger->RepeatEvery);
        WriteSpan(Node, L"Repetition/Duration", Trigger->RepeatFor);
        TaskNode_SetBool(Node, L"Repetition/StopAtDurationEnd", Trigger->StopAtEnd);
    }
    WriteSpan(Node, L"ExecutionTimeLimit", Trigger->Limit);
    WriteSpan(Node, L"RandomDelay", Trigger->RandomDelay);
    WriteSpan(Node, L"Delay", Trigger->Delay);
    if (*Trigger->User)
        TaskNode_Set(Node, L"UserId", Trigger->User);

    switch (Trigger->When)
    {
        case TaskWhenDaily:
            TaskNode_SetInt(Node, L"ScheduleByDay/DaysInterval", Trigger->Every);
            break;

        case TaskWhenWeekly:
            TaskNode_SetInt(Node, L"ScheduleByWeek/WeeksInterval", Trigger->Every);
            WriteNames(Node, L"ScheduleByWeek/DaysOfWeek", g_Weekdays, 7, Trigger->Weekdays);
            break;

        case TaskWhenMonthly:
            WriteNumbers(Node, L"ScheduleByMonth/DaysOfMonth", L"Day", 31, TASK_DAY_LAST, Trigger->Days);
            WriteNames(Node, L"ScheduleByMonth/Months", g_Months, 12, Trigger->Months);
            break;

        case TaskWhenMonthlyWeekday:
            WriteNumbers(Node, L"ScheduleByMonthDayOfWeek/Weeks", L"Week", 4, TASK_WEEK_LAST, Trigger->Weeks);
            WriteNames(Node, L"ScheduleByMonthDayOfWeek/DaysOfWeek", g_Weekdays, 7, Trigger->Weekdays);
            WriteNames(Node, L"ScheduleByMonthDayOfWeek/Months", g_Months, 12, Trigger->Months);
            break;

        default:
            break;
    }
    return Node;
}

/* When next ******************************************************************/

static ULONG
DaysInMonth(WORD Year, WORD Month)
{
    static const BYTE Days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

    if (Month == 2 && (Year % 4 == 0 && (Year % 100 != 0 || Year % 400 == 0)))
        return 29;
    return Days[Month - 1];
}

/* Day counts from January 1, 1601, a Monday */
static BOOL
IsOnDay(const TASKTRIGGER *Trigger, ULONG Day)
{
    ULONG First = (ULONG)(Trigger->Start / TASK_DAY), Length;
    SYSTEMTIME Date;

    if (Day < First)
        return FALSE;
    switch (Trigger->When)
    {
        case TaskWhenOnce:
            return Day == First;

        case TaskWhenDaily:
            return (Day - First) % Trigger->Every == 0;

        case TaskWhenWeekly:
            /* Weeks start on Sunday */
            return ((Day + 1) / 7 - (First + 1) / 7) % Trigger->Every == 0 &&
                   (Trigger->Weekdays & (1 << ((Day + 1) % 7)));

        case TaskWhenMonthly:
        case TaskWhenMonthlyWeekday:
            TaskTime_ToSystem(Day * TASK_DAY, &Date);
            if (!(Trigger->Months & (1 << (Date.wMonth - 1))))
                return FALSE;
            Length = DaysInMonth(Date.wYear, Date.wMonth);
            if (Trigger->When == TaskWhenMonthly)
            {
                return ((Trigger->Days & ~TASK_DAY_LAST) & (1UL << (Date.wDay - 1))) ||
                       ((Trigger->Days & TASK_DAY_LAST) && Date.wDay == Length);
            }
            if (!(Trigger->Weekdays & (1 << Date.wDayOfWeek)))
                return FALSE;
            if ((Trigger->Weeks & TASK_WEEK_LAST) && Date.wDay + 7 > Length)
                return TRUE;
            return Date.wDay <= 28 && (Trigger->Weeks & (1 << ((Date.wDay - 1) / 7)));

        default:
            return FALSE;
    }
}

/* The first start after a moment, repetitions left out */
static TASKTIME
NextStart(const TASKTRIGGER *Trigger, TASKTIME After)
{
    TASKTIME TimeOfDay = Trigger->Start % TASK_DAY;
    ULONG Day, i;

    if (After < Trigger->Start)
        After = Trigger->Start - 1;
    if (Trigger->When == TaskWhenOnce)
        return After < Trigger->Start ? Trigger->Start : TASK_NEVER;
    Day = (ULONG)(After / TASK_DAY);
    for (i = 0; i < MAX_DAYS; ++i, ++Day)
    {
        if (Day * TASK_DAY + TimeOfDay > After && IsOnDay(Trigger, Day))
            return Day * TASK_DAY + TimeOfDay;
    }
    return TASK_NEVER;
}

/* The last start up to a moment */
static TASKTIME
LastStart(const TASKTRIGGER *Trigger, TASKTIME Until)
{
    TASKTIME TimeOfDay = Trigger->Start % TASK_DAY;
    ULONG Day, i;

    if (Until < Trigger->Start)
        return TASK_NEVER;
    if (Trigger->When == TaskWhenOnce)
        return Trigger->Start;
    Day = (ULONG)(Until / TASK_DAY);
    for (i = 0; i < MAX_DAYS && Day; ++i, --Day)
    {
        if (Day * TASK_DAY + TimeOfDay <= Until && IsOnDay(Trigger, Day))
            return Day * TASK_DAY + TimeOfDay;
    }
    return TASK_NEVER;
}

TASKTIME
TaskTrigger_NextRepeat(const TASKTRIGGER *Trigger, TASKTIME Anchor, TASKTIME After)
{
    TASKTIME Every = Trigger->RepeatEvery * TASK_SECOND, Next;

    if (!Every || Anchor == TASK_NEVER)
        return TASK_NEVER;
    if (After < Anchor)
        After = Anchor;
    Next = Anchor + ((After - Anchor) / Every + 1) * Every;
    if (Trigger->RepeatFor && Next - Anchor >= Trigger->RepeatFor * TASK_SECOND)
        return TASK_NEVER;
    if (Trigger->End != TASK_NEVER && Next > Trigger->End)
        return TASK_NEVER;
    return Next;
}

TASKTIME
TaskTrigger_Next(const TASKTRIGGER *Trigger, TASKTIME After)
{
    TASKTIME Next, Repeat;

    if (!Trigger->Enabled || Trigger->When < TaskWhenOnce || Trigger->When > TaskWhenMonthlyWeekday)
        return TASK_NEVER;
    Next = NextStart(Trigger, After);
    if (Trigger->RepeatEvery)
    {
        Repeat = TaskTrigger_NextRepeat(Trigger, LastStart(Trigger, After), After);
        if (Repeat != TASK_NEVER && (Next == TASK_NEVER || Repeat < Next))
            Next = Repeat;
    }
    if (Next != TASK_NEVER && Trigger->End != TASK_NEVER && Next > Trigger->End)
        return TASK_NEVER;
    return Next;
}

TASKTIME
Task_Next(PTASKNODE Root, TASKTIME After)
{
    PTASKNODE Node = TaskNode_Find(Root, L"Triggers");
    TASKTIME Best = TASK_NEVER, Next;
    TASKTRIGGER Trigger;

    if (!TaskNode_GetBool(Root, L"Settings/Enabled", TRUE))
        return TASK_NEVER;
    for (Node = Node ? Node->Child : NULL; Node; Node = Node->Next)
    {
        if (FAILED(TaskTrigger_Read(Node, &Trigger)))
            continue;
        Next = TaskTrigger_Next(&Trigger, After);
        if (Next != TASK_NEVER && (Best == TASK_NEVER || Next < Best))
            Best = Next;
    }
    return Best;
}
