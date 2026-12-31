/*
 * PROJECT:     PawOS scheduled tasks
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A schedule in words, the way Windows XP said it
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "pawtasks_p.h"

typedef struct _WORDS
{
    PWSTR End;
    size_t Left;
} WORDS;

static void
Say(WORDS *Words, PCWSTR Format, ...)
{
    va_list Args;

    va_start(Args, Format);
    StringCchVPrintfExW(Words->End, Words->Left, &Words->End, &Words->Left, 0, Format, Args);
    va_end(Args);
}

/* Day and month names in the language of the PC */
static void
SayNames(WORDS *Words, LCTYPE First, ULONG Count, ULONG Shift, ULONG Mask)
{
    WCHAR Name[32];
    BOOL Any = FALSE;
    ULONG i;

    for (i = 0; i < Count; ++i)
    {
        if (!(Mask & (1 << i)))
            continue;
        if (!GetLocaleInfoW(LOCALE_USER_DEFAULT, First + (i + Shift) % Count, Name, _countof(Name)))
            continue;
        Say(Words, Any ? L", %s" : L"%s", Name);
        Any = TRUE;
    }
}

static void
SayTime(WORDS *Words, TASKTIME Time)
{
    SYSTEMTIME System;
    WCHAR Buffer[40];

    TaskTime_ToSystem(Time, &System);
    GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &System, NULL, Buffer, _countof(Buffer));
    Say(Words, L"%s", Buffer);
}

static void
SayDate(WORDS *Words, TASKTIME Time)
{
    SYSTEMTIME System;
    WCHAR Buffer[40];

    TaskTime_ToSystem(Time, &System);
    GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &System, NULL, Buffer, _countof(Buffer));
    Say(Words, L"%s", Buffer);
}

static void
SaySpan(WORDS *Words, ULONG Seconds)
{
    static const struct { ULONG Seconds; PCWSTR Name; } Units[] =
        { { 86400, L"day" }, { 3600, L"hour" }, { 60, L"minute" }, { 1, L"second" } };
    ULONG i;

    for (i = 0; Seconds % Units[i].Seconds; ++i);
    Seconds /= Units[i].Seconds;
    if (Seconds == 1)
        Say(Words, L"%s", Units[i].Name);
    else
        Say(Words, L"%lu %ss", Seconds, Units[i].Name);
}

static PCWSTR
Ending(ULONG Number)
{
    if (Number % 100 >= 11 && Number % 100 <= 13)
        return L"th";
    return Number % 10 == 1 ? L"st" : Number % 10 == 2 ? L"nd" : Number % 10 == 3 ? L"rd" : L"th";
}

void
TaskTrigger_Describe(const TASKTRIGGER *Trigger, PWSTR Buffer, ULONG Size)
{
    static const PCWSTR Weeks[] = { L"first", L"second", L"third", L"fourth", L"last" };
    WORDS Words = { Buffer, Size };
    BOOL Any = FALSE;
    ULONG i;

    *Buffer = 0;
    if (Trigger->When >= TaskWhenOnce && Trigger->When <= TaskWhenMonthlyWeekday)
    {
        Say(&Words, L"At ");
        SayTime(&Words, Trigger->Start);
    }
    switch (Trigger->When)
    {
        case TaskWhenOnce:
            Say(&Words, L" on ");
            SayDate(&Words, Trigger->Start);
            break;

        case TaskWhenDaily:
            if (Trigger->Every == 1)
                Say(&Words, L" every day");
            else
                Say(&Words, L" every %lu days", Trigger->Every);
            break;

        case TaskWhenWeekly:
            Say(&Words, L" every ");
            if ((Trigger->Weekdays & 0x7F) == 0x3E)
                Say(&Words, L"weekday");
            else if ((Trigger->Weekdays & 0x7F) == 0x7F)
                Say(&Words, L"day");
            else    /* the system counts from Monday, we from Sunday */
                SayNames(&Words, LOCALE_SDAYNAME1, 7, 6, Trigger->Weekdays);
            if (Trigger->Every > 1)
                Say(&Words, L" of every %lu weeks", Trigger->Every);
            break;

        case TaskWhenMonthly:
            Say(&Words, L" on the ");
            for (i = 0; i < 31; ++i)
            {
                if (Trigger->Days & (1UL << i))
                {
                    Say(&Words, Any ? L", %lu%s" : L"%lu%s", i + 1, Ending(i + 1));
                    Any = TRUE;
                }
            }
            if (Trigger->Days & TASK_DAY_LAST)
                Say(&Words, Any ? L", last day" : L"last day");
            break;

        case TaskWhenMonthlyWeekday:
            Say(&Words, L" on the ");
            for (i = 0; i < _countof(Weeks); ++i)
            {
                if (Trigger->Weeks & (1 << i))
                {
                    Say(&Words, Any ? L", %s" : L"%s", Weeks[i]);
                    Any = TRUE;
                }
            }
            Say(&Words, L" ");
            SayNames(&Words, LOCALE_SDAYNAME1, 7, 6, Trigger->Weekdays);
            break;

        case TaskWhenBoot:
            Say(&Words, L"When the computer starts");
            break;

        case TaskWhenLogon:
            Say(&Words, *Trigger->User ? L"When you log on" : L"When somebody logs on");
            break;

        case TaskWhenIdle:
            Say(&Words, L"When the computer is idle");
            break;

        case TaskWhenRegistered:
            Say(&Words, L"When the task is set up or changed");
            break;

        case TaskWhenSession:
            Say(&Words, L"When the screen is locked or unlocked");
            break;

        case TaskWhenEvent:
            Say(&Words, L"When a certain event is logged (PawOS can't do this yet)");
            break;

        default:
            break;
    }
    if (Trigger->When == TaskWhenMonthly || Trigger->When == TaskWhenMonthlyWeekday)
    {
        Say(&Words, L" of ");
        if ((Trigger->Months & TASK_ALL_MONTHS) == TASK_ALL_MONTHS)
            Say(&Words, L"every month");
        else
            SayNames(&Words, LOCALE_SMONTHNAME1, 12, 0, Trigger->Months);
    }
    if (Trigger->RepeatEvery)
    {
        Say(&Words, L", then every ");
        SaySpan(&Words, Trigger->RepeatEvery);
        if (Trigger->RepeatFor)
        {
            Say(&Words, L" for ");
            if (Trigger->RepeatFor == 86400 || Trigger->RepeatFor == 3600 || Trigger->RepeatFor == 60)
                Say(&Words, L"one ");
            SaySpan(&Words, Trigger->RepeatFor);
        }
    }
    if (Trigger->When != TaskWhenOnce && Trigger->Start > TaskTime_Now())
    {
        Say(&Words, L", starting ");
        SayDate(&Words, Trigger->Start);
    }
    if (Trigger->End != TASK_NEVER)
    {
        Say(&Words, L", until ");
        SayDate(&Words, Trigger->End);
    }
}

void
Task_Describe(PTASKNODE Root, PWSTR Buffer, ULONG Size)
{
    PTASKNODE Node = TaskNode_Find(Root, L"Triggers");
    TASKTRIGGER Trigger;

    Node = Node ? Node->Child : NULL;
    if (!Node)
        StringCchCopyW(Buffer, Size, L"Only when you start it");
    else if (Node->Next)
        StringCchCopyW(Buffer, Size, L"Multiple schedule times");
    else if (SUCCEEDED(TaskTrigger_Read(Node, &Trigger)))
        TaskTrigger_Describe(&Trigger, Buffer, Size);
    else
        *Buffer = 0;
}
