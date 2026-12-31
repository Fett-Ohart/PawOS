/*
 * PROJECT:     PawOS Scheduled Tasks
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The part of a window that says when a task runs
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"

static const PCWSTR g_Weeks[] = { L"first", L"second", L"third", L"fourth", L"last" };

typedef struct _WHEN
{
    TASKWHEN When;
    BOOL Filling;       /* we change things, not the user */
} WHEN, *PWHEN;

static void
ShowRange(HWND hDlg, INT First, INT Last, BOOL Show)
{
    HWND hItem;
    INT i;

    for (i = First; i <= Last; ++i)
    {
        hItem = GetDlgItem(hDlg, i);
        if (hItem)
            ShowWindow(hItem, Show ? SW_SHOW : SW_HIDE);
    }
}

static void
SetRange(HWND hDlg, INT Spin, INT Min, INT Max)
{
    SendDlgItemMessageW(hDlg, Spin, UDM_SETRANGE32, Min, Max);
}

static ULONG
Mask(HWND hDlg, INT First, ULONG Count)
{
    ULONG Bits = 0, i;

    for (i = 0; i < Count; ++i)
    {
        if (IsDlgButtonChecked(hDlg, First + i) == BST_CHECKED)
            Bits |= 1UL << i;
    }
    return Bits;
}

static void
ShowMask(HWND hDlg, INT First, ULONG Count, ULONG Bits)
{
    ULONG i;

    for (i = 0; i < Count; ++i)
        CheckDlgButton(hDlg, First + i, (Bits & (1UL << i)) ? BST_CHECKED : BST_UNCHECKED);
}

static void
EnableMonthly(HWND hDlg)
{
    BOOL ByDay = IsDlgButtonChecked(hDlg, IDC_BY_DAY) == BST_CHECKED;

    EnableWindow(GetDlgItem(hDlg, IDC_DAY), ByDay);
    EnableWindow(GetDlgItem(hDlg, IDC_DAY_SPIN), ByDay);
    EnableWindow(GetDlgItem(hDlg, IDC_WEEK), !ByDay);
    EnableWindow(GetDlgItem(hDlg, IDC_WEEKDAY), !ByDay);
}

/* Hours and minutes the way this country writes them. A task isn't about seconds. */
static void
HideSeconds(HWND hTime)
{
    WCHAR Format[80];
    PWSTR Seconds, End;

    if (!GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_STIMEFORMAT, Format, _countof(Format)))
        return;
    Seconds = wcschr(Format, L's');
    if (!Seconds || Seconds == Format)
        return;
    for (End = Seconds; *End == L's'; ++End);
    MoveMemory(Seconds - 1, End, (wcslen(End) + 1) * sizeof(WCHAR));
    DateTime_SetFormat(hTime, Format);
}

static INT_PTR CALLBACK
WhenProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    PWHEN When = (PWHEN)GetWindowLongPtrW(hDlg, DWLP_USER);
    WCHAR Name[64];
    INT i;

    switch (Msg)
    {
        case WM_INITDIALOG:
            When = TaskMem_Alloc(sizeof(*When));
            if (!When)
                return FALSE;
            ZeroMemory(When, sizeof(*When));
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)When);
            HideSeconds(GetDlgItem(hDlg, IDC_TIME));
            for (i = 0; i < 5; ++i)
                SendDlgItemMessageW(hDlg, IDC_WEEK, CB_ADDSTRING, 0, (LPARAM)g_Weeks[i]);
            for (i = 0; i < 7; ++i)
            {
                /* Windows begins with Monday, a task with Sunday */
                GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SDAYNAME1 + (i + 6) % 7, Name, _countof(Name));
                SendDlgItemMessageW(hDlg, IDC_WEEKDAY, CB_ADDSTRING, 0, (LPARAM)Name);
            }
            return FALSE;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_BY_DAY || LOWORD(wParam) == IDC_BY_WEEK)
                EnableMonthly(hDlg);
            if (When && !When->Filling &&
                (HIWORD(wParam) == BN_CLICKED || HIWORD(wParam) == EN_CHANGE || HIWORD(wParam) == CBN_SELCHANGE))
            {
                SendMessageW(GetParent(hDlg), WM_WHEN_CHANGED, 0, 0);
            }
            return TRUE;

        case WM_NOTIFY:
            if (((NMHDR *)lParam)->code == DTN_DATETIMECHANGE && When && !When->Filling)
                SendMessageW(GetParent(hDlg), WM_WHEN_CHANGED, 0, 0);
            return FALSE;

        case WM_DESTROY:
            SetWindowLongPtrW(hDlg, DWLP_USER, 0);
            TaskMem_Free(When);
            return FALSE;
    }
    return FALSE;
}

HWND
When_Create(HWND Parent, INT Place)
{
    HWND hPlace = GetDlgItem(Parent, Place);
    HWND hWhen = CreateDialogParamW(g_hInstance, MAKEINTRESOURCEW(IDD_WHEN), Parent, WhenProc, 0);
    RECT Rect;

    if (!hWhen)
        return NULL;
    GetWindowRect(hPlace, &Rect);
    MapWindowPoints(NULL, Parent, (POINT *)&Rect, 2);
    SetWindowPos(hWhen, hPlace, Rect.left, Rect.top, Rect.right - Rect.left, Rect.bottom - Rect.top, SWP_SHOWWINDOW);
    return hWhen;
}

void
When_Default(PTASKTRIGGER Trigger, TASKWHEN When)
{
    TASKTIME Start = Trigger->Start, Now = TaskTime_Now();
    SYSTEMTIME Today;

    if (Start == TASK_NEVER)
        Start = Now / TASK_MINUTE * TASK_MINUTE;
    ZeroMemory(Trigger, sizeof(*Trigger));
    TaskTime_ToSystem(Now, &Today);
    Trigger->When = When;
    Trigger->Enabled = TRUE;
    Trigger->Every = 1;
    Trigger->Months = TASK_ALL_MONTHS;
    Trigger->Weekdays = 1UL << Today.wDayOfWeek;
    Trigger->Weeks = 1;
    Trigger->Days = 1UL << (Today.wDay - 1);
    if (When <= TaskWhenMonthlyWeekday)
        Trigger->Start = Start;
}

void
When_Show(HWND hWhen, const TASKTRIGGER *Trigger, ULONG IdleMinutes)
{
    PWHEN Data = (PWHEN)GetWindowLongPtrW(hWhen, DWLP_USER);
    TASKWHEN When = Trigger->When;
    BOOL Monthly = When == TaskWhenMonthly || When == TaskWhenMonthlyWeekday, Timed;
    PCWSTR Note = L"";
    SYSTEMTIME Time;
    ULONG i;

    if (!Data)
        return;
    Data->Filling = TRUE;
    Data->When = When;
    Timed = When >= TaskWhenOnce && When <= TaskWhenMonthlyWeekday;
    ShowRange(hWhen, IDC_TIME_LABEL, IDC_TIME, Timed);
    ShowRange(hWhen, IDC_DATE_LABEL, IDC_DATE, When == TaskWhenOnce);
    ShowRange(hWhen, IDC_EVERY_LABEL, IDC_EVERY_UNIT, When == TaskWhenDaily || When == TaskWhenWeekly);
    ShowRange(hWhen, IDC_SUNDAY, IDC_SUNDAY + 6, When == TaskWhenWeekly);
    ShowRange(hWhen, IDC_BY_DAY, IDC_MONTHS_LABEL, Monthly);
    ShowRange(hWhen, IDC_IDLE_LABEL, IDC_IDLE_UNIT, When == TaskWhenIdle);
    ShowRange(hWhen, IDC_NOTHING, IDC_NOTHING, !Timed && When != TaskWhenIdle);

    switch (When)
    {
        case TaskWhenBoot: Note = L"The task runs each time the computer starts."; break;
        case TaskWhenLogon: Note = L"The task runs each time somebody it is for signs in."; break;
        case TaskWhenRegistered: Note = L"The task runs once, when it is set up or changed."; break;
        case TaskWhenSession: Note = L"This task waits for the PC to be locked or unlocked. PawOS can't tell it that yet, so it doesn't run by itself."; break;
        case TaskWhenEvent: Note = L"This task waits for something in the event log. PawOS can't tell it that yet, so it doesn't run by itself."; break;
        default: break;
    }
    SetDlgItemTextW(hWhen, IDC_NOTHING, Note);

    if (Timed)
    {
        TaskTime_ToSystem(Trigger->Start == TASK_NEVER ? TaskTime_Now() : Trigger->Start, &Time);
        DateTime_SetSystemtime(GetDlgItem(hWhen, IDC_TIME), GDT_VALID, &Time);
        DateTime_SetSystemtime(GetDlgItem(hWhen, IDC_DATE), GDT_VALID, &Time);
    }
    SetRange(hWhen, IDC_EVERY_SPIN, 1, When == TaskWhenDaily ? 365 : 52);
    SetDlgItemInt(hWhen, IDC_EVERY, max(Trigger->Every, 1), FALSE);
    SetDlgItemTextW(hWhen, IDC_EVERY_UNIT, When == TaskWhenDaily ? L"day(s)" : L"week(s) on:");
    ShowMask(hWhen, IDC_SUNDAY, 7, Trigger->Weekdays);
    if (Monthly)
    {
        CheckRadioButton(hWhen, IDC_BY_DAY, IDC_BY_WEEK, When == TaskWhenMonthly ? IDC_BY_DAY : IDC_BY_WEEK);
        SetRange(hWhen, IDC_DAY_SPIN, 1, 31);
        for (i = 0; i < 31 && !(Trigger->Days & (1UL << i)); ++i);
        SetDlgItemInt(hWhen, IDC_DAY, i < 31 ? i + 1 : 31, FALSE);
        for (i = 0; i < 4 && !(Trigger->Weeks & (1UL << i)); ++i);
        SendDlgItemMessageW(hWhen, IDC_WEEK, CB_SETCURSEL, i, 0);
        for (i = 0; i < 6 && !(Trigger->Weekdays & (1UL << i)); ++i);
        SendDlgItemMessageW(hWhen, IDC_WEEKDAY, CB_SETCURSEL, i, 0);
        ShowMask(hWhen, IDC_JANUARY, 12, Trigger->Months);
        EnableMonthly(hWhen);
    }
    SetRange(hWhen, IDC_IDLE_SPIN, 1, 999);
    SetDlgItemInt(hWhen, IDC_IDLE, IdleMinutes ? IdleMinutes : 10, FALSE);
    Data->Filling = FALSE;
}

static BOOL
Complain(HWND hWhen, INT Item, PCWSTR Text)
{
    Ask(GetAncestor(hWhen, GA_ROOT), MB_OK | MB_ICONWARNING, L"%s", Text);
    SetFocus(GetDlgItem(hWhen, Item));
    return FALSE;
}

BOOL
When_Read(HWND hWhen, PTASKTRIGGER Trigger, ULONG *IdleMinutes)
{
    PWHEN Data = (PWHEN)GetWindowLongPtrW(hWhen, DWLP_USER);
    SYSTEMTIME Time, Day;
    ULONG Value;

    if (!Data)
        return FALSE;
    if (Data->When >= TaskWhenOnce && Data->When <= TaskWhenMonthlyWeekday)
    {
        DateTime_GetSystemtime(GetDlgItem(hWhen, IDC_TIME), &Time);
        if (Data->When == TaskWhenOnce)
            DateTime_GetSystemtime(GetDlgItem(hWhen, IDC_DATE), &Day);
        else
            TaskTime_ToSystem(Trigger->Start == TASK_NEVER ? TaskTime_Now() : Trigger->Start, &Day);
        Day.wHour = Time.wHour;
        Day.wMinute = Time.wMinute;
        Day.wSecond = Time.wSecond;
        Day.wMilliseconds = 0;
        Trigger->Start = TaskTime_FromSystem(&Day);
    }
    if (Data->When == TaskWhenDaily || Data->When == TaskWhenWeekly)
    {
        Value = GetDlgItemInt(hWhen, IDC_EVERY, NULL, FALSE);
        if (!Value || Value > (Data->When == TaskWhenDaily ? 365 : 52))
            return IdleMinutes && Complain(hWhen, IDC_EVERY, Data->When == TaskWhenDaily ? L"Type a number of days from 1 to 365." :
                                                                            L"Type a number of weeks from 1 to 52.");
        Trigger->Every = Value;
    }
    if (Data->When == TaskWhenWeekly)
    {
        Trigger->Weekdays = Mask(hWhen, IDC_SUNDAY, 7);
        if (!Trigger->Weekdays)
            return IdleMinutes && Complain(hWhen, IDC_SUNDAY, L"Pick at least one day of the week.");
    }
    if (Data->When == TaskWhenMonthly || Data->When == TaskWhenMonthlyWeekday)
    {
        Trigger->Months = Mask(hWhen, IDC_JANUARY, 12);
        if (!Trigger->Months)
            return IdleMinutes && Complain(hWhen, IDC_JANUARY, L"Pick at least one month.");
        if (IsDlgButtonChecked(hWhen, IDC_BY_DAY) == BST_CHECKED)
        {
            Value = GetDlgItemInt(hWhen, IDC_DAY, NULL, FALSE);
            if (!Value || Value > 31)
                return IdleMinutes && Complain(hWhen, IDC_DAY, L"Type a day from 1 to 31.");
            Trigger->When = TaskWhenMonthly;
            /* Several days, set up by a program, stay as they are if this one is still among them */
            if (!(Trigger->Days & (1UL << (Value - 1))) || (Trigger->Days & ((1UL << (Value - 1)) - 1)))
                Trigger->Days = 1UL << (Value - 1);
        }
        else
        {
            Trigger->When = TaskWhenMonthlyWeekday;
            Trigger->Weeks = 1UL << SendDlgItemMessageW(hWhen, IDC_WEEK, CB_GETCURSEL, 0, 0);
            Trigger->Weekdays = 1UL << SendDlgItemMessageW(hWhen, IDC_WEEKDAY, CB_GETCURSEL, 0, 0);
        }
    }
    if (Data->When == TaskWhenIdle)
    {
        Value = GetDlgItemInt(hWhen, IDC_IDLE, NULL, FALSE);
        if (!Value || Value > 999)
            return IdleMinutes && Complain(hWhen, IDC_IDLE, L"Type a number of minutes from 1 to 999.");
        if (IdleMinutes)
            *IdleMinutes = Value;
    }
    return TRUE;
}

/* Advanced Schedule Options **************************************************/

static void
EnableRepeat(HWND hDlg)
{
    BOOL Repeat = IsDlgButtonChecked(hDlg, IDC_REPEAT) == BST_CHECKED;
    BOOL For = Repeat && IsDlgButtonChecked(hDlg, IDC_FOR) == BST_CHECKED;
    INT i;

    for (i = IDC_REPEAT_EVERY; i <= IDC_FOR; ++i)
        EnableWindow(GetDlgItem(hDlg, i), Repeat);
    for (i = IDC_FOR_HOURS; i <= IDC_STOP; ++i)
        EnableWindow(GetDlgItem(hDlg, i), For);
    EnableWindow(GetDlgItem(hDlg, IDC_END_DATE), IsDlgButtonChecked(hDlg, IDC_HAS_END) == BST_CHECKED);
}

static BOOL
ReadAdvanced(HWND hDlg, PTASKTRIGGER Trigger)
{
    SYSTEMTIME Day;
    TASKTIME Start = Trigger->Start, End = TASK_NEVER;
    ULONG Every = 0, For = 0;

    DateTime_GetSystemtime(GetDlgItem(hDlg, IDC_START_DATE), &Day);
    Day.wHour = Day.wMinute = Day.wSecond = Day.wMilliseconds = 0;
    if (Trigger->When <= TaskWhenMonthlyWeekday || TaskTime_FromSystem(&Day) != TaskTime_Now() / TASK_DAY * TASK_DAY)
        Start = TaskTime_FromSystem(&Day) + Start % TASK_DAY;
    if (IsDlgButtonChecked(hDlg, IDC_HAS_END) == BST_CHECKED)
    {
        DateTime_GetSystemtime(GetDlgItem(hDlg, IDC_END_DATE), &Day);
        Day.wHour = 23;
        Day.wMinute = Day.wSecond = 59;
        Day.wMilliseconds = 0;
        End = TaskTime_FromSystem(&Day);
        if (End < Start)
        {
            Ask(hDlg, MB_OK | MB_ICONWARNING, L"The end date can't be before the start date.");
            return FALSE;
        }
    }
    if (IsDlgButtonChecked(hDlg, IDC_REPEAT) == BST_CHECKED)
    {
        Every = GetDlgItemInt(hDlg, IDC_REPEAT_EVERY, NULL, FALSE);
        if (SendDlgItemMessageW(hDlg, IDC_REPEAT_UNIT, CB_GETCURSEL, 0, 0) == 1 && Every < 1000)
            Every *= 60;
        if (!Every || Every > 31 * 1440)
        {
            Ask(hDlg, MB_OK | MB_ICONWARNING, L"A task can repeat every 1 minute up to every 744 hours.");
            return FALSE;
        }
        if (IsDlgButtonChecked(hDlg, IDC_FOR) == BST_CHECKED)
        {
            For = GetDlgItemInt(hDlg, IDC_FOR_HOURS, NULL, FALSE) * 60 +
                  GetDlgItemInt(hDlg, IDC_FOR_MINUTES, NULL, FALSE);
            if (For <= Every || For > 9999 * 60)
            {
                Ask(hDlg, MB_OK | MB_ICONWARNING,
                    L"The time it goes on for has to be longer than the time between two starts.");
                return FALSE;
            }
        }
    }
    Trigger->Start = Start;
    Trigger->End = End;
    Trigger->RepeatEvery = Every * 60;
    Trigger->RepeatFor = For * 60;
    Trigger->StopAtEnd = For && IsDlgButtonChecked(hDlg, IDC_STOP) == BST_CHECKED;
    return TRUE;
}

static INT_PTR CALLBACK
AdvancedProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    PTASKTRIGGER Trigger = (PTASKTRIGGER)GetWindowLongPtrW(hDlg, DWLP_USER);
    SYSTEMTIME Day;
    BOOL Hours;

    switch (Msg)
    {
        case WM_INITDIALOG:
            SetWindowLongPtrW(hDlg, DWLP_USER, lParam);
            Trigger = (PTASKTRIGGER)lParam;
            SendDlgItemMessageW(hDlg, IDC_REPEAT_UNIT, CB_ADDSTRING, 0, (LPARAM)L"minutes");
            SendDlgItemMessageW(hDlg, IDC_REPEAT_UNIT, CB_ADDSTRING, 0, (LPARAM)L"hours");
            SetRange(hDlg, IDC_REPEAT_SPIN, 1, 9999);
            SetRange(hDlg, IDC_FOR_HOURS_SPIN, 0, 9999);
            SetRange(hDlg, IDC_FOR_MINUTES_SPIN, 0, 59);
            TaskTime_ToSystem(Trigger->Start == TASK_NEVER ? TaskTime_Now() : Trigger->Start, &Day);
            DateTime_SetSystemtime(GetDlgItem(hDlg, IDC_START_DATE), GDT_VALID, &Day);
            if (Trigger->End != TASK_NEVER)
                TaskTime_ToSystem(Trigger->End, &Day);
            DateTime_SetSystemtime(GetDlgItem(hDlg, IDC_END_DATE), GDT_VALID, &Day);
            CheckDlgButton(hDlg, IDC_HAS_END, Trigger->End != TASK_NEVER);
            CheckDlgButton(hDlg, IDC_REPEAT, Trigger->RepeatEvery != 0);
            Hours = Trigger->RepeatEvery && !(Trigger->RepeatEvery % 3600);
            SetDlgItemInt(hDlg, IDC_REPEAT_EVERY, !Trigger->RepeatEvery ? 10 :
                          Trigger->RepeatEvery / (Hours ? 3600 : 60), FALSE);
            SendDlgItemMessageW(hDlg, IDC_REPEAT_UNIT, CB_SETCURSEL, Hours, 0);
            CheckRadioButton(hDlg, IDC_FOREVER, IDC_FOR,
                             Trigger->RepeatEvery && !Trigger->RepeatFor ? IDC_FOREVER : IDC_FOR);
            SetDlgItemInt(hDlg, IDC_FOR_HOURS, Trigger->RepeatFor ? Trigger->RepeatFor / 3600 : 1, FALSE);
            SetDlgItemInt(hDlg, IDC_FOR_MINUTES, Trigger->RepeatFor / 60 % 60, FALSE);
            CheckDlgButton(hDlg, IDC_STOP, Trigger->StopAtEnd);
            EnableRepeat(hDlg);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_REPEAT:
                case IDC_FOREVER:
                case IDC_FOR:
                case IDC_HAS_END:
                    EnableRepeat(hDlg);
                    break;
                case IDOK:
                    if (ReadAdvanced(hDlg, Trigger))
                        EndDialog(hDlg, TRUE);
                    break;
                case IDCANCEL:
                    EndDialog(hDlg, FALSE);
                    break;
            }
            return TRUE;
    }
    return FALSE;
}

BOOL
When_Advanced(HWND Parent, PTASKTRIGGER Trigger)
{
    return DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_ADVANCED), Parent, AdvancedProc, (LPARAM)Trigger) == TRUE;
}
