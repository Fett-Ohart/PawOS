/*
 * PROJECT:     PawOS schtasks command
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Scheduled tasks from the command line, with the switches of Windows' schtasks
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#define WIN32_NO_STATUS
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <winuser.h>
#include <wincon.h>
#include <sddl.h>
#include <strsafe.h>
#include <pawtasks.h>
#include <pawtaskc.h>

#define MAX_TASK_PATH 260

#define LOGON_NONE          0
#define LOGON_PASSWORD      1
#define LOGON_S4U           2
#define LOGON_INTERACTIVE   3
#define LOGON_SERVICE       5

typedef enum _OPTION
{
    OptTask, OptForce, OptXml, OptUser, OptPassword, OptSchedule, OptModifier, OptDays, OptMonths, OptIdle, OptRun,
    OptStart, OptInterval, OptEndTime, OptDuration, OptKill, OptStartDate, OptEndDate, OptInteractive, OptNoPassword,
    OptDeleteAfter, OptV1, OptLevel, OptDelay, OptChannel, OptFormat, OptNoHeader, OptVerbose, OptEnable, OptDisable,
    OptIgnore, OptServer, OptServerUser, OptServerPassword, OptHandle, OptCount
} OPTION;

/* 0 takes nothing, 1 takes a value, 2 may take one */
static const struct
{
    PCWSTR Name;
    BYTE Value;
} g_Options[OptCount] =
{
    { L"TN", 1 }, { L"F", 0 }, { L"XML", 2 }, { L"RU", 1 }, { L"RP", 2 }, { L"SC", 1 }, { L"MO", 1 }, { L"D", 1 },
    { L"M", 1 }, { L"I", 2 }, { L"TR", 1 }, { L"ST", 1 }, { L"RI", 1 }, { L"ET", 1 }, { L"DU", 1 }, { L"K", 0 },
    { L"SD", 1 }, { L"ED", 1 }, { L"IT", 0 }, { L"NP", 0 }, { L"Z", 0 }, { L"V1", 0 }, { L"RL", 1 }, { L"DELAY", 1 },
    { L"EC", 1 }, { L"FO", 1 }, { L"NH", 0 }, { L"V", 0 }, { L"ENABLE", 0 }, { L"DISABLE", 0 }, { L"IGNORE", 0 },
    { L"S", 1 }, { L"U", 1 }, { L"P", 2 }, { L"HRESULT", 0 },
};

static PCWSTR g_Given[OptCount];        /* L"" for those without a value */

#define HAS(Opt) (g_Given[Opt] != NULL)

static void
Say(DWORD Where, PCWSTR Format, ...)
{
    HANDLE Out = GetStdHandle(Where);
    WCHAR Buffer[2048];
    char Bytes[4096];
    DWORD Mode, Done;
    va_list Args;
    int Size;

    va_start(Args, Format);
    StringCchVPrintfW(Buffer, _countof(Buffer), Format, Args);
    va_end(Args);
    if (GetConsoleMode(Out, &Mode))
    {
        WriteConsoleW(Out, Buffer, wcslen(Buffer), &Done, NULL);
        return;
    }
    Size = WideCharToMultiByte(CP_OEMCP, 0, Buffer, -1, Bytes, sizeof(Bytes), NULL, NULL);
    if (Size > 1)
        WriteFile(Out, Bytes, Size - 1, &Done, NULL);
}

/* For XML, which may be long */
static void
SayLong(PCWSTR Text)
{
    WCHAR Part[1024];

    while (*Text)
    {
        StringCchCopyW(Part, _countof(Part), Text);
        Text += wcslen(Part);
        Say(STD_OUTPUT_HANDLE, L"%s", Part);
    }
}

static int
Wrong(PCWSTR Format, ...)
{
    WCHAR Buffer[1024];
    va_list Args;

    va_start(Args, Format);
    StringCchVPrintfW(Buffer, _countof(Buffer), Format, Args);
    va_end(Args);
    Say(STD_ERROR_HANDLE, L"ERROR: %s\r\n", Buffer);
    return 1;
}

static int
Failed(HRESULT hr)
{
    WCHAR Text[512];
    PCWSTR Known = NULL;

    switch (hr)
    {
        case SCHED_E_SERVICE_NOT_RUNNING:
            Known = L"The Task Scheduler service is not running.";
            break;
        case SCHED_E_ALREADY_RUNNING:
            Known = L"The task is already running.";
            break;
        case SCHED_E_TASK_DISABLED:
            Known = L"The task is turned off.";
            break;
        case SCHED_E_TASK_NOT_RUNNING:
            Known = L"The task is not running.";
            break;
        case SCHED_E_MALFORMEDXML:
        case SCHED_E_UNEXPECTEDNODE:
        case SCHED_E_NAMESPACE:
        case SCHED_E_INVALIDVALUE:
        case SCHED_E_MISSINGNODE:
        case SCHED_E_TOO_MANY_NODES:
            Known = L"The task isn't complete, or something in it doesn't make sense.";
            break;
    }
    if (Known)
    {
        Wrong(L"%s", Known);
    }
    else if (FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL,
                            HRESULT_FACILITY(hr) == FACILITY_WIN32 ? HRESULT_CODE(hr) : hr, 0, Text, _countof(Text),
                            NULL))
    {
        Say(STD_ERROR_HANDLE, L"ERROR: %s", Text);
    }
    else
    {
        Wrong(L"Error 0x%08lx.", hr);
    }
    return HAS(OptHandle) ? (int)hr : 1;
}

/* Reads a line from the keyboard (or whatever is piped in) */
static BOOL
ReadAnswer(PWSTR Buffer, DWORD Size, BOOL Hidden)
{
    HANDLE In = GetStdHandle(STD_INPUT_HANDLE);
    DWORD Mode, Done = 0;
    char Bytes[512];
    BOOL Console = GetConsoleMode(In, &Mode), Good;

    *Buffer = 0;
    if (Console)
    {
        if (Hidden)
            SetConsoleMode(In, Mode & ~ENABLE_ECHO_INPUT);
        Good = ReadConsoleW(In, Buffer, Size - 1, &Done, NULL);
        if (Hidden)
        {
            SetConsoleMode(In, Mode);
            Say(STD_OUTPUT_HANDLE, L"\r\n");
        }
        Buffer[Done] = 0;
    }
    else
    {
        Good = ReadFile(In, Bytes, sizeof(Bytes) - 1, &Done, NULL) && Done;
        Bytes[Done] = 0;
        if (Good && !MultiByteToWideChar(CP_OEMCP, 0, Bytes, -1, Buffer, Size))
            Good = FALSE;
        SecureZeroMemory(Bytes, sizeof(Bytes));
    }
    Buffer[wcscspn(Buffer, L"\r\n")] = 0;
    return Good;
}

static BOOL
Confirm(PCWSTR Question, PCWSTR Name)
{
    WCHAR Answer[64];

    Say(STD_OUTPUT_HANDLE, Question, Name);
    return ReadAnswer(Answer, _countof(Answer), FALSE) && (*Answer == L'y' || *Answer == L'Y');
}

static BOOL
FullPath(PCWSTR Name, WCHAR (*Path)[MAX_TASK_PATH])
{
    return *Name && SUCCEEDED(StringCchPrintfW(*Path, _countof(*Path), *Name == L'\\' ? L"%s" : L"\\%s", Name));
}

/* What was typed *************************************************************/

static BOOL
Number(PCWSTR Text, ULONG Min, ULONG Max, ULONG *Value)
{
    PWSTR End;

    if (*Text < L'0' || *Text > L'9')
        return FALSE;
    *Value = wcstoul(Text, &End, 10);
    return !*End && *Value >= Min && *Value <= Max;
}

/* 09:30, or with Hours as large as you like for a duration */
static BOOL
Clock(PCWSTR Text, ULONG MaxHours, ULONG *Minutes)
{
    ULONG Hours = 0, Rest;
    PWSTR End;

    if (*Text < L'0' || *Text > L'9')
        return FALSE;
    Hours = wcstoul(Text, &End, 10);
    if (*End != L':' || Hours > MaxHours || !Number(End + 1, 0, 59, &Rest))
        return FALSE;
    *Minutes = Hours * 60 + Rest;
    return TRUE;
}

/* In the order the Control Panel says */
static BOOL
Date(PCWSTR Text, SYSTEMTIME *Date)
{
    WCHAR Order[4] = L"0";
    ULONG Part[3] = { 0 }, i;
    FILETIME Check;
    PWSTR End;

    for (i = 0; i < 3; ++i)
    {
        if (*Text < L'0' || *Text > L'9')
            return FALSE;
        Part[i] = wcstoul(Text, &End, 10);
        if (i < 2 && !*End)
            return FALSE;
        Text = End + (*End != 0);
    }
    if (*Text)
        return FALSE;
    GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_IDATE, Order, _countof(Order));
    ZeroMemory(Date, sizeof(*Date));
    if (Part[0] > 31 || *Order == L'2')
    {
        Date->wYear = (WORD)Part[0];
        Date->wMonth = (WORD)Part[1];
        Date->wDay = (WORD)Part[2];
    }
    else
    {
        Date->wYear = (WORD)Part[2];
        Date->wMonth = (WORD)Part[*Order == L'1' ? 1 : 0];
        Date->wDay = (WORD)Part[*Order == L'1' ? 0 : 1];
    }
    return Date->wYear >= 1900 && SystemTimeToFileTime(Date, &Check);
}

static const PCWSTR g_Weekdays[] = { L"SUN", L"MON", L"TUE", L"WED", L"THU", L"FRI", L"SAT" };
static const PCWSTR g_Months[] =
    { L"JAN", L"FEB", L"MAR", L"APR", L"MAY", L"JUN", L"JUL", L"AUG", L"SEP", L"OCT", L"NOV", L"DEC" };
static const PCWSTR g_Weeks[] = { L"FIRST", L"SECOND", L"THIRD", L"FOURTH", L"LAST" };

/* "MON,FRI" or "*" */
static BOOL
Names(PCWSTR Text, const PCWSTR *List, ULONG Count, ULONG *Mask)
{
    SIZE_T Length;
    ULONG i;

    *Mask = 0;
    if (!wcscmp(Text, L"*"))
    {
        *Mask = (1UL << Count) - 1;
        return TRUE;
    }
    for (;;)
    {
        while (*Text == L' ')
            ++Text;
        Length = wcscspn(Text, L", ");
        for (i = 0; i < Count && (_wcsnicmp(Text, List[i], Length) || List[i][Length] || !Length); ++i);
        if (i == Count)
            return FALSE;
        *Mask |= 1UL << i;
        Text += Length;
        while (*Text == L' ')
            ++Text;
        if (!*Text)
            return TRUE;
        if (*Text++ != L',')
            return FALSE;
    }
}

/* Splits a command line as Explorer's Run box would: the longest beginning that is a program */
static void
SplitCommand(PCWSTR Line, PWSTR Program, ULONG Size, PCWSTR *Arguments)
{
    WCHAR Expanded[MAX_PATH];
    PCWSTR End;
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
        for (End = Line; ; ++End)
        {
            End += wcscspn(End, L" ");
            StringCchCopyNW(Program, Size, Line, End - Line);
            if (!*End)
                break;
            if (ExpandEnvironmentStringsW(Program, Expanded, _countof(Expanded)) - 1 < _countof(Expanded))
            {
                Kind = GetFileAttributesW(Expanded);
                if (Kind != INVALID_FILE_ATTRIBUTES && !(Kind & FILE_ATTRIBUTE_DIRECTORY))
                    break;
            }
        }
        if (!*End)
        {
            /* Unless all of it is a file: the first word */
            Kind = GetFileAttributesW(Program);
            if (Kind == INVALID_FILE_ATTRIBUTES)
            {
                End = Line + wcscspn(Line, L" ");
                StringCchCopyNW(Program, Size, Line, End - Line);
            }
        }
    }
    while (*End == L' ')
        ++End;
    *Arguments = End;
}

/* /ST, /SD, /ED, /RI, /ET, /DU and /K, which both /Create and /Change have. 0 if all is well. */
static int
ReadTimes(PTASKTRIGGER Trigger)
{
    SYSTEMTIME Day;
    ULONG Minutes, Until;

    if (HAS(OptStartDate))
    {
        if (!Date(g_Given[OptStartDate], &Day))
            return Wrong(L"Invalid Start Date value.");
        Trigger->Start = TaskTime_FromSystem(&Day) + Trigger->Start % TASK_DAY;
    }
    if (HAS(OptStart))
    {
        if (!Clock(g_Given[OptStart], 23, &Minutes))
            return Wrong(L"Invalid Starttime value.");
        Trigger->Start = Trigger->Start / TASK_DAY * TASK_DAY + Minutes * TASK_MINUTE;
    }
    if (HAS(OptEndDate))
    {
        if (!Date(g_Given[OptEndDate], &Day))
            return Wrong(L"Invalid End Date value.");
        Trigger->End = TaskTime_FromSystem(&Day) + TASK_DAY - TASK_SECOND;
        if (Trigger->End < Trigger->Start)
            return Wrong(L"The End Date can't be before the Start Date.");
    }
    if (HAS(OptInterval))
    {
        if (!Number(g_Given[OptInterval], 1, 31 * 1440, &Minutes))
            return Wrong(L"Invalid value for the /RI option. It is a number of minutes, up to 44640.");
        Trigger->RepeatEvery = Minutes * 60;
        if (!HAS(OptEndTime) && !HAS(OptDuration) && !Trigger->RepeatFor)
            Trigger->RepeatFor = 3600;
    }
    if (HAS(OptEndTime))
    {
        if (!Clock(g_Given[OptEndTime], 23, &Until))
            return Wrong(L"Invalid value for the /ET option.");
        Minutes = (ULONG)(Trigger->Start % TASK_DAY / TASK_MINUTE);
        Trigger->RepeatFor = (Until + 1440 - Minutes) % 1440 * 60;
        if (!Trigger->RepeatFor)
            Trigger->RepeatFor = 86400;
    }
    if (HAS(OptDuration))
    {
        if (!Clock(g_Given[OptDuration], 9999, &Minutes) || !Minutes)
            return Wrong(L"Invalid value for the /DU option. It is hours and minutes: 0024:00.");
        Trigger->RepeatFor = Minutes * 60;
    }
    if (HAS(OptKill))
        Trigger->StopAtEnd = TRUE;
    return 0;
}

/* /SC and what goes with it. 0 if all is well. */
static int
ReadSchedule(PTASKTRIGGER Trigger)
{
    PCWSTR Type = g_Given[OptSchedule], Modifier = g_Given[OptModifier], Days = g_Given[OptDays];
    ULONG Value = 1, i, Month;
    SYSTEMTIME Now;

    ZeroMemory(Trigger, sizeof(*Trigger));
    GetLocalTime(&Now);
    Now.wSecond = Now.wMilliseconds = 0;
    Trigger->Enabled = TRUE;
    Trigger->Every = 1;
    Trigger->Months = TASK_ALL_MONTHS;
    Trigger->Start = TaskTime_FromSystem(&Now);

    if (HAS(OptMonths) && _wcsicmp(Type, L"MONTHLY"))
        return Wrong(L"/M goes only with a MONTHLY schedule.");
    if (HAS(OptMonths) && !Names(g_Given[OptMonths], g_Months, 12, &Trigger->Months))
        return Wrong(L"Invalid value for the /M option.");

    if (!_wcsicmp(Type, L"MINUTE") || !_wcsicmp(Type, L"HOURLY"))
    {
        BOOL Hours = !_wcsicmp(Type, L"HOURLY");

        if (Modifier && !Number(Modifier, 1, Hours ? 23 : 1439, &Value))
            return Wrong(L"Invalid value for the /MO option.");
        Trigger->When = TaskWhenOnce;
        Trigger->RepeatEvery = Value * (Hours ? 3600 : 60);
    }
    else if (!_wcsicmp(Type, L"DAILY"))
    {
        if (Modifier && !Number(Modifier, 1, 365, &Trigger->Every))
            return Wrong(L"Invalid value for the /MO option.");
        Trigger->When = TaskWhenDaily;
    }
    else if (!_wcsicmp(Type, L"WEEKLY"))
    {
        if (Modifier && !Number(Modifier, 1, 52, &Trigger->Every))
            return Wrong(L"Invalid value for the /MO option.");
        Trigger->When = TaskWhenWeekly;
        Trigger->Weekdays = 1 << Now.wDayOfWeek;
        if (Days && !Names(Days, g_Weekdays, 7, &Trigger->Weekdays))
            return Wrong(L"Invalid value for the /D option.");
    }
    else if (!_wcsicmp(Type, L"MONTHLY"))
    {
        Trigger->When = TaskWhenMonthly;
        Trigger->Days = 1;
        if (Modifier && !_wcsicmp(Modifier, L"LASTDAY"))
        {
            if (!HAS(OptMonths))
                return Wrong(L"LASTDAY needs the months: /M JAN,FEB or /M *.");
            Trigger->Days = TASK_DAY_LAST;
        }
        else if (Modifier && Names(Modifier, g_Weeks, 5, &Trigger->Weeks))
        {
            Trigger->When = TaskWhenMonthlyWeekday;
            if (!Days || !Names(Days, g_Weekdays, 7, &Trigger->Weekdays))
                return Wrong(L"Say which day of the week: /D MON.");
        }
        else
        {
            if (Modifier && !Number(Modifier, 1, 12, &Value))
                return Wrong(L"Invalid value for the /MO option.");
            if (Days && !wcscmp(Days, L"*"))
                Trigger->Days = 0x7FFFFFFF;
            else if (Days && !Number(Days, 1, 31, &i))
                return Wrong(L"Invalid value for the /D option.");
            else if (Days)
                Trigger->Days = 1UL << (i - 1);
            if (Value > 1)
            {
                Trigger->Months = 0;
                for (i = 0, Month = Now.wMonth - 1; i < 12; i += Value)
                    Trigger->Months |= 1 << ((Month + i) % 12);
            }
        }
    }
    else if (!_wcsicmp(Type, L"ONCE"))
    {
        if (!HAS(OptStart))
            return Wrong(L"ONCE needs a time: /ST 14:30.");
        Trigger->When = TaskWhenOnce;
    }
    else if (!_wcsicmp(Type, L"ONSTART") || !_wcsicmp(Type, L"ONLOGON") || !_wcsicmp(Type, L"ONIDLE"))
    {
        Trigger->When = !_wcsicmp(Type, L"ONSTART") ? TaskWhenBoot :
                        !_wcsicmp(Type, L"ONLOGON") ? TaskWhenLogon : TaskWhenIdle;
        if (Trigger->When == TaskWhenIdle && !HAS(OptIdle))
            return Wrong(L"ONIDLE needs the minutes: /I 10.");
        if (!HAS(OptStartDate))
            Trigger->Start = TASK_NEVER;
    }
    else if (!_wcsicmp(Type, L"ONEVENT"))
    {
        return Wrong(L"PawOS can't start tasks on events from the event log yet.");
    }
    else
    {
        return Wrong(L"Invalid Schedule Type specified.");
    }
    if (HAS(OptDelay))
    {
        /* mmmm:ss */
        PWSTR End;

        Value = wcstoul(g_Given[OptDelay], &End, 10);
        if (*End != L':' || Value > 9999 || !Number(End + 1, 0, 59, &i))
            return Wrong(L"Invalid value for the /DELAY option. It is minutes and seconds: 0005:00.");
        Trigger->Delay = Value * 60 + i;
    }
    return ReadTimes(Trigger);
}

/* What /Create and /Change both can set. 0 if all is well. */
static int
ReadCommon(PTASKNODE Root)
{
    WCHAR Program[1024], Span[32];
    PCWSTR Arguments;
    ULONG Minutes;

    if (HAS(OptRun))
    {
        SplitCommand(g_Given[OptRun], Program, _countof(Program), &Arguments);
        TaskNode_Set(Root, L"Actions/Exec/Command", Program);
        TaskNode_Set(Root, L"Actions/Exec/Arguments", *Arguments ? Arguments : NULL);
    }
    if (HAS(OptIdle) && *g_Given[OptIdle])
    {
        if (!Number(g_Given[OptIdle], 1, 999, &Minutes))
            return Wrong(L"Invalid value for the /I option.");
        TaskSpan_Format(Minutes * 60, Span);
        TaskNode_Set(Root, L"Settings/IdleSettings/Duration", Span);
    }
    if (HAS(OptLevel))
    {
        if (!_wcsicmp(g_Given[OptLevel], L"HIGHEST"))
            TaskNode_Set(Root, L"Principals/Principal/RunLevel", L"HighestAvailable");
        else if (!_wcsicmp(g_Given[OptLevel], L"LIMITED"))
            TaskNode_Set(Root, L"Principals/Principal/RunLevel", L"LeastPrivilege");
        else
            return Wrong(L"Invalid value for the /RL option. It is LIMITED or HIGHEST.");
    }
    if (HAS(OptDeleteAfter))
        TaskNode_Set(Root, L"Settings/DeleteExpiredTaskAfter", L"PT0S");
    return 0;
}

static PWSTR
ReadFileText(PCWSTR Name)
{
    HANDLE File = CreateFileW(Name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    BYTE *Data = NULL;
    PWSTR Text = NULL;
    DWORD Size, Done;
    UINT Page = CP_UTF8;
    int Length;

    if (File == INVALID_HANDLE_VALUE)
        return NULL;
    Size = GetFileSize(File, NULL);
    if (Size < 4 * 1024 * 1024)
        Data = TaskMem_Alloc(Size + 2);
    if (Data && ReadFile(File, Data, Size, &Done, NULL) && Done == Size)
    {
        if (Size >= 2 && Data[0] == 0xFF && Data[1] == 0xFE)
        {
            Text = TaskMem_Dup((PCWSTR)Data + 1);
        }
        else if (Size >= 2 && Data[0] && !Data[1])
        {
            Text = TaskMem_Dup((PCWSTR)Data);
        }
        else
        {
            PCSTR Bytes = (PCSTR)Data + (Size >= 3 && !memcmp(Data, "\xEF\xBB\xBF", 3) ? 3 : 0);

            Length = MultiByteToWideChar(Page, 0, Bytes, -1, NULL, 0);
            Text = TaskMem_Alloc((Length + 1) * sizeof(WCHAR));
            if (Text)
                MultiByteToWideChar(Page, 0, Bytes, -1, Text, Length);
        }
    }
    else
    {
        SetLastError(ERROR_READ_FAULT);
    }
    TaskMem_Free(Data);
    CloseHandle(File);
    return Text;
}

/* As whom, from /RU, /RP, /IT and /NP. Password points into Buffer, or to what was typed. */
static DWORD
ReadUser(PCWSTR *User, PCWSTR *Password, PWSTR Buffer, ULONG Size)
{
    static const PCWSTR Services[] =
        { L"SYSTEM", L"NT AUTHORITY\\SYSTEM", L"S-1-5-18", L"NT AUTHORITY\\LOCALSERVICE", L"NT AUTHORITY\\NETWORKSERVICE",
          L"LOCAL SERVICE", L"NETWORK SERVICE", L"NT AUTHORITY\\LOCAL SERVICE", L"NT AUTHORITY\\NETWORK SERVICE",
          L"S-1-5-19", L"S-1-5-20" };
    ULONG i;

    *User = g_Given[OptUser];
    *Password = NULL;
    if (*User && !**User)
        *User = L"SYSTEM";
    for (i = 0; *User && i < _countof(Services); ++i)
    {
        if (_wcsicmp(*User, Services[i]))
            continue;
        if (i < 3)
            *User = L"S-1-5-18";
        return LOGON_SERVICE;
    }
    if (HAS(OptNoPassword))
        return LOGON_S4U;
    if (HAS(OptPassword))
    {
        *Password = g_Given[OptPassword];
        if (!**Password || !wcscmp(*Password, L"*"))
        {
            Say(STD_OUTPUT_HANDLE, L"Please enter the run as password for %s: ", *User ? *User : L"yourself");
            ReadAnswer(Buffer, Size, TRUE);
            *Password = Buffer;
        }
        if (!HAS(OptInteractive))
            return LOGON_PASSWORD;
    }
    return LOGON_INTERACTIVE;
}

/* The verbs ******************************************************************/

static int
Register(PCWSTR Path, PTASKNODE Root, DWORD Flags, BOOL KeepUser)
{
    WCHAR Typed[256];
    PCWSTR User = NULL, Password = NULL;
    DWORD LogonType = LOGON_NONE;
    PWSTR Xml = TaskXml_Write(Root), Actual;
    HRESULT hr;

    if (!Xml)
        return Failed(E_OUTOFMEMORY);
    if (!KeepUser || HAS(OptUser) || HAS(OptPassword))
        LogonType = ReadUser(&User, &Password, Typed, _countof(Typed));
    hr = TaskCall_Register(Path, Xml, Flags, LogonType, User, Password, &Actual, NULL, NULL);
    SecureZeroMemory(Typed, sizeof(Typed));
    TaskMem_Free(Xml);
    if (FAILED(hr))
        return Failed(hr);
    TaskCall_Free(Actual);
    return 0;
}

static int
Create(void)
{
    WCHAR Path[MAX_TASK_PATH], Name[256], Now[32];
    DWORD Size = _countof(Name);
    TASKTRIGGER Trigger;
    PTASKNODE Root, Node;
    TS_INFO Info;
    PWSTR Xml;
    HRESULT hr;
    int Result;

    if (!HAS(OptTask) || !FullPath(g_Given[OptTask], &Path))
        return Wrong(L"Invalid syntax. Mandatory option /TN is missing.");
    if (HAS(OptXml))
    {
        if (!*g_Given[OptXml])
            return Wrong(L"Invalid syntax. /XML needs the name of a file.");
        Xml = ReadFileText(g_Given[OptXml]);
        if (!Xml)
            return Failed(HRESULT_FROM_WIN32(GetLastError()));
        hr = TaskXml_Parse(Xml, &Root, NULL, NULL);
        TaskMem_Free(Xml);
        if (FAILED(hr))
            return Failed(hr);
    }
    else
    {
        if (!HAS(OptRun))
            return Wrong(L"Invalid syntax. Mandatory option /TR is missing.");
        if (!HAS(OptSchedule))
            return Wrong(L"Invalid syntax. Mandatory option /SC is missing.");
        Result = ReadSchedule(&Trigger);
        if (Result)
            return Result;
        if (HAS(OptDeleteAfter) && Trigger.End == TASK_NEVER)
        {
            if (Trigger.When != TaskWhenOnce || (Trigger.RepeatEvery && !Trigger.RepeatFor))
                return Wrong(L"/Z needs an end: /ED.");
            Trigger.End = Trigger.Start + max(Trigger.RepeatFor, 60) * TASK_SECOND;
        }
        Root = TaskXml_New();
        Node = Root ? TaskTrigger_Write(&Trigger) : NULL;
        if (!Node)
            return Failed(E_OUTOFMEMORY);
        TaskNode_Append(TaskNode_Make(Root, L"Triggers"), Node);
        TaskNode_Release(Node);
        if (GetUserNameW(Name, &Size))
            TaskNode_Set(Root, L"RegistrationInfo/Author", Name);
        TaskTime_Format(TaskTime_Now(), Now);
        TaskNode_Set(Root, L"RegistrationInfo/Date", Now);
        Result = ReadCommon(Root);
        if (Result)
            return Result;
        if (Trigger.When == TaskWhenOnce && !Trigger.RepeatEvery && Trigger.Start < TaskTime_Now())
        {
            Say(STD_OUTPUT_HANDLE,
                L"WARNING: The task may not run because /ST is earlier than the current time.\r\n");
        }
    }

    if (!HAS(OptForce) && SUCCEEDED(TaskCall_GetInfo(Path, &Info)))
    {
        TaskCall_Free(Info.Owner);
        if (!Confirm(L"WARNING: The task name \"%s\" already exists. Do you want to replace it (Y/N)? ", Path + 1))
            return 0;
    }
    Result = Register(Path, Root, TS_CREATE | TS_UPDATE, HAS(OptXml));
    TaskNode_Release(Root);
    if (!Result)
    {
        Say(STD_OUTPUT_HANDLE, L"SUCCESS: The scheduled task \"%s\" has successfully been created.\r\n",
            g_Given[OptTask]);
    }
    return Result;
}

static HRESULT
LoadTask(PCWSTR Path, PTASKNODE *Root)
{
    PWSTR Xml;
    HRESULT hr = TaskCall_GetXml(Path, &Xml);

    if (FAILED(hr))
        return hr;
    hr = TaskXml_Parse(Xml, Root, NULL, NULL);
    TaskCall_Free(Xml);
    return hr;
}

static int
Change(PCWSTR Path)
{
    PTASKNODE Root, Triggers, Node, New;
    TASKTRIGGER Trigger;
    HRESULT hr;
    int Result = 0;
    BOOL Times = HAS(OptStart) || HAS(OptInterval) || HAS(OptEndTime) || HAS(OptDuration) || HAS(OptKill) ||
                 HAS(OptStartDate) || HAS(OptEndDate), Other;

    Other = Times || HAS(OptRun) || HAS(OptUser) || HAS(OptPassword) || HAS(OptInteractive) || HAS(OptLevel) ||
            HAS(OptDeleteAfter);
    if (!Other && !HAS(OptEnable) && !HAS(OptDisable))
        return Wrong(L"Invalid syntax. Say what to change.");
    if (HAS(OptEnable) && HAS(OptDisable))
        return Wrong(L"Invalid syntax. /ENABLE and /DISABLE can't go together.");
    if (Other)
    {
        hr = LoadTask(Path, &Root);
        if (FAILED(hr))
            return Failed(hr);
        Result = ReadCommon(Root);
        Triggers = TaskNode_Find(Root, L"Triggers");
        Node = Triggers ? Triggers->Child : NULL;
        if (!Result && Times)
        {
            if (!Node || Node->Next || FAILED(TaskTrigger_Read(Node, &Trigger)))
            {
                Result = Wrong(L"This task has more than one schedule, or none. Change it in Scheduled Tasks.");
            }
            else
            {
                Result = ReadTimes(&Trigger);
                New = Result ? NULL : TaskTrigger_Write(&Trigger);
                if (New)
                {
                    TaskNode_Remove(Node);
                    TaskNode_Append(Triggers, New);
                    TaskNode_Release(New);
                }
            }
        }
        if (!Result)
            Result = Register(Path, Root, TS_UPDATE, TRUE);
        TaskNode_Release(Root);
        if (Result)
            return Result;
    }
    if (HAS(OptEnable) || HAS(OptDisable))
    {
        hr = TaskCall_Enable(Path, HAS(OptEnable));
        if (FAILED(hr))
            return Failed(hr);
    }
    Say(STD_OUTPUT_HANDLE, L"SUCCESS: The parameters of scheduled task \"%s\" have been changed.\r\n",
        g_Given[OptTask]);
    return 0;
}

static int
Delete(void)
{
    WCHAR Path[MAX_TASK_PATH];
    TS_NAME *List;
    DWORD Count, i;
    HRESULT hr;
    int Result = 0;

    if (!wcscmp(g_Given[OptTask], L"*"))
    {
        if (!HAS(OptForce) && !Confirm(L"WARNING: Are you sure you want to remove all the tasks (Y/N)? ", L""))
            return 0;
        hr = TaskCall_Enum(L"\\", FALSE, TRUE, &Count, &List);
        if (FAILED(hr))
            return Failed(hr);
        for (i = 0; i < Count; ++i)
        {
            FullPath(List[i].Name, &Path);
            hr = TaskCall_Delete(Path, FALSE);
            if (FAILED(hr))
                Result = Failed(hr);
            else
                Say(STD_OUTPUT_HANDLE, L"SUCCESS: The scheduled task \"%s\" was successfully deleted.\r\n", List[i].Name);
        }
        TaskCall_FreeNames(Count, List);
        return Result;
    }
    FullPath(g_Given[OptTask], &Path);
    if (!HAS(OptForce) &&
        !Confirm(L"WARNING: Are you sure you want to remove the task \"%s\" (Y/N)? ", g_Given[OptTask]))
    {
        return 0;
    }
    hr = TaskCall_Delete(Path, FALSE);
    if (FAILED(hr))
        return Failed(hr);
    Say(STD_OUTPUT_HANDLE, L"SUCCESS: The scheduled task \"%s\" was successfully deleted.\r\n", g_Given[OptTask]);
    return 0;
}

/* Showing ********************************************************************/

static PCWSTR
OrNothing(PCWSTR Text)
{
    return Text ? Text : L"N/A";
}

typedef enum _FORMAT { FormatTable, FormatList, FormatCsv } FORMAT;

typedef struct _FIELD
{
    PCWSTR Name;
    ULONG Width;
    WCHAR Value[512];
} FIELD;

static FORMAT g_Format;

static void
TimeText(ULONGLONG Utc, PCWSTR None, PWSTR Buffer, ULONG Size)
{
    WCHAR Clock[64];
    SYSTEMTIME Time;

    StringCchCopyW(Buffer, Size, None);
    if (!Utc)
        return;
    TaskTime_ToSystem(TaskTime_FromUtc(Utc), &Time);
    if (GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &Time, NULL, Buffer, Size) &&
        GetTimeFormatW(LOCALE_USER_DEFAULT, 0, &Time, NULL, Clock, _countof(Clock)))
    {
        StringCchCatW(Buffer, Size, L" ");
        StringCchCatW(Buffer, Size, Clock);
    }
}

static void
UserText(PCWSTR Sid, PWSTR Buffer, ULONG Size)
{
    WCHAR Name[256], Domain[256];
    DWORD NameSize = _countof(Name), DomainSize = _countof(Domain);
    SID_NAME_USE Use;
    PSID Binary;

    StringCchCopyW(Buffer, Size, Sid ? Sid : L"N/A");
    if (!Sid || !ConvertStringSidToSidW(Sid, &Binary))
        return;
    if (LookupAccountSidW(NULL, Binary, Name, &NameSize, Domain, &DomainSize, &Use))
        StringCchPrintfW(Buffer, Size, wcscmp(Sid, L"S-1-5-18") ? L"%s\\%s" : L"%s%s",
                         wcscmp(Sid, L"S-1-5-18") ? Domain : L"", Name);
    LocalFree(Binary);
}

static void
Show(FIELD *Fields, ULONG Count, BOOL Header)
{
    ULONG i, j;

    for (i = 0; i < Count; ++i)
    {
        switch (g_Format)
        {
            case FormatTable:
                Say(STD_OUTPUT_HANDLE, L"%-*.*s%s", Fields[i].Width, Fields[i].Width,
                    Header ? Fields[i].Name : Fields[i].Value, i + 1 < Count ? L" " : L"\r\n");
                break;
            case FormatList:
                Say(STD_OUTPUT_HANDLE, L"%s:%*s%s\r\n", Fields[i].Name, max(1, 36 - (int)wcslen(Fields[i].Name)), L"",
                    Fields[i].Value);
                break;
            case FormatCsv:
                Say(STD_OUTPUT_HANDLE, L"\"%s\"%s", Header ? Fields[i].Name : Fields[i].Value,
                    i + 1 < Count ? L"," : L"\r\n");
                break;
        }
    }
    if (Header && g_Format == FormatTable)
    {
        for (i = 0; i < Count; ++i)
        {
            for (j = 0; j < Fields[i].Width; ++j)
                Say(STD_OUTPUT_HANDLE, L"=");
            Say(STD_OUTPUT_HANDLE, i + 1 < Count ? L" " : L"\r\n");
        }
    }
}

static HRESULT
ShowTask(PCWSTR Path, BOOL *Header)
{
    static const PCWSTR States[] = { L"Unknown", L"Disabled", L"Queued", L"Ready", L"Running" };
    static FIELD Fields[24];
    WCHAR Computer[64] = L"";
    DWORD Size = _countof(Computer);
    TASKTRIGGER Trigger;
    PTASKNODE Root, Node;
    TS_INFO Info;
    ULONG Count = 0;
    PCWSTR Text, State, Logon;
    BOOL Batteries;
    HRESULT hr;

    hr = TaskCall_GetInfo(Path, &Info);
    if (FAILED(hr))
        return hr;
    TaskCall_Free(Info.Owner);
    hr = LoadTask(Path, &Root);
    if (FAILED(hr))
        return hr;
    GetComputerNameW(Computer, &Size);
    State = States[Info.State < _countof(States) ? Info.State : 0];
    Logon = TaskNode_Get(Root, L"Principals/Principal/LogonType");
    Logon = Logon && !wcscmp(Logon, L"InteractiveToken") ? L"Interactive only" : L"Interactive/Background";

#define ADD(Title, Wide, Text) \
    do { Fields[Count].Name = Title; Fields[Count].Width = Wide; \
         StringCchCopyW(Fields[Count++].Value, _countof(Fields[0].Value), OrNothing(Text)); } while (0)
#define ADDTIME(Title, Wide, Time) \
    do { Fields[Count].Name = Title; Fields[Count].Width = Wide; \
         TimeText(Time, L"N/A", Fields[Count].Value, _countof(Fields[0].Value)); ++Count; } while (0)

    if (g_Format != FormatTable || HAS(OptVerbose))
        ADD(L"HostName", 15, Computer);
    ADD(L"TaskName", 40, g_Format == FormatTable ? wcsrchr(Path, L'\\') + 1 : Path);
    ADDTIME(L"Next Run Time", 22, Info.NextRun);
    ADD(L"Status", 15, State);
    if (g_Format == FormatList || HAS(OptVerbose))
        ADD(L"Logon Mode", 22, Logon);
    if (HAS(OptVerbose))
    {
        ADDTIME(L"Last Run Time", 22, Info.LastRun);
        ADD(L"Last Result", 11, L"");
        StringCchPrintfW(Fields[Count - 1].Value, _countof(Fields[0].Value), L"%ld",
                         Info.LastRun ? (LONG)Info.LastResult : (LONG)SCHED_S_TASK_HAS_NOT_RUN);
        ADD(L"Author", 30, TaskNode_Get(Root, L"RegistrationInfo/Author"));
        Text = TaskNode_Get(Root, L"Actions/Exec/Command");
        ADD(L"Task To Run", 40, Text);
        if (Text && TaskNode_Get(Root, L"Actions/Exec/Arguments"))
        {
            StringCchCatW(Fields[Count - 1].Value, _countof(Fields[0].Value), L" ");
            StringCchCatW(Fields[Count - 1].Value, _countof(Fields[0].Value),
                          TaskNode_Get(Root, L"Actions/Exec/Arguments"));
        }
        ADD(L"Start In", 30, TaskNode_Get(Root, L"Actions/Exec/WorkingDirectory"));
        ADD(L"Comment", 40, TaskNode_Get(Root, L"RegistrationInfo/Description"));
        ADD(L"Scheduled Task State", 20, Info.Enabled ? L"Enabled" : L"Disabled");
        ADD(L"Idle Time", 20, TaskNode_GetBool(Root, L"Settings/RunOnlyIfIdle", FALSE) ?
                              L"Only Start If Idle" : L"Disabled");
        Batteries = TaskNode_GetBool(Root, L"Settings/StopIfGoingOnBatteries", TRUE);
        Text = TaskNode_GetBool(Root, L"Settings/DisallowStartIfOnBatteries", TRUE) ?
               (Batteries ? L"Stop On Battery Mode, No Start On Batteries" : L"No Start On Batteries") :
               (Batteries ? L"Stop On Battery Mode" : L"");
        ADD(L"Power Management", 43, Text);
        Text = TaskNode_Get(Root, L"Principals/Principal/UserId");
        if (!Text)
            Text = TaskNode_Get(Root, L"Principals/Principal/GroupId");
        ADD(L"Run As User", 25, L"");
        UserText(Text, Fields[Count - 1].Value, _countof(Fields[0].Value));
        ADD(L"Delete Task If Not Rescheduled", 30,
            TaskNode_Get(Root, L"Settings/DeleteExpiredTaskAfter") ? L"Enabled" : L"Disabled");
        ADD(L"Stop Task If Runs X Hours and X Mins", 36,
            TaskNode_Get(Root, L"Settings/ExecutionTimeLimit") ? TaskNode_Get(Root, L"Settings/ExecutionTimeLimit") :
            L"PT72H");
        ADD(L"Schedule", 60, L"");
        Task_Describe(Root, Fields[Count - 1].Value, _countof(Fields[0].Value));
        Node = TaskNode_Find(Root, L"Triggers");
        Node = Node ? Node->Child : NULL;
        ZeroMemory(&Trigger, sizeof(Trigger));
        if (Node)
            TaskTrigger_Read(Node, &Trigger);
        ADDTIME(L"Start Date", 22, Trigger.Start != TASK_NEVER ? TaskTime_ToUtc(Trigger.Start) : 0);
        ADDTIME(L"End Date", 22, Trigger.End != TASK_NEVER ? TaskTime_ToUtc(Trigger.End) : 0);
        ADD(L"Repeat: Every", 16, L"");
        if (Trigger.RepeatEvery)
            TaskSpan_Format(Trigger.RepeatEvery, Fields[Count - 1].Value);
        else
            StringCchCopyW(Fields[Count - 1].Value, _countof(Fields[0].Value), L"Disabled");
    }
    if (*Header && !HAS(OptNoHeader) && g_Format != FormatList)
        Show(Fields, Count, TRUE);
    *Header = FALSE;
    Show(Fields, Count, FALSE);
    if (g_Format == FormatList)
        Say(STD_OUTPUT_HANDLE, L"\r\n");
    TaskNode_Release(Root);
    return S_OK;
}

static HRESULT
ShowFolder(PCWSTR Folder, BOOL *Header)
{
    WCHAR Path[MAX_TASK_PATH];
    TS_NAME *List;
    DWORD Count, i;
    HRESULT hr;

    hr = TaskCall_Enum(Folder, FALSE, TRUE, &Count, &List);
    if (FAILED(hr))
        return hr;
    if (Count && g_Format != FormatCsv)
    {
        Say(STD_OUTPUT_HANDLE, L"\r\nFolder: %s\r\n", Folder);
        *Header = TRUE;
    }
    for (i = 0; i < Count; ++i)
    {
        StringCchPrintfW(Path, _countof(Path), L"%s\\%s", Folder[1] ? Folder : L"", List[i].Name);
        ShowTask(Path, Header);     /* it may be gone by now */
    }
    TaskCall_FreeNames(Count, List);

    hr = TaskCall_Enum(Folder, TRUE, TRUE, &Count, &List);
    if (FAILED(hr))
        return hr;
    for (i = 0; i < Count; ++i)
    {
        StringCchPrintfW(Path, _countof(Path), L"%s\\%s", Folder[1] ? Folder : L"", List[i].Name);
        ShowFolder(Path, Header);
    }
    TaskCall_FreeNames(Count, List);
    return S_OK;
}

static int
Query(void)
{
    WCHAR Path[MAX_TASK_PATH];
    TS_NAME *List;
    DWORD Count;
    PWSTR Xml;
    SIZE_T Length;
    BOOL Header = TRUE;
    HRESULT hr;

    if (HAS(OptFormat))
    {
        if (!_wcsicmp(g_Given[OptFormat], L"LIST"))
            g_Format = FormatList;
        else if (!_wcsicmp(g_Given[OptFormat], L"CSV"))
            g_Format = FormatCsv;
        else if (_wcsicmp(g_Given[OptFormat], L"TABLE"))
            return Wrong(L"Invalid value for the /FO option. It is TABLE, LIST or CSV.");
    }
    if (!HAS(OptTask))
    {
        if (HAS(OptXml))
            return Wrong(L"/XML needs the name of a task: /TN.");
        hr = TaskCall_Enum(L"\\", TRUE, TRUE, &Count, &List);
        if (FAILED(hr))
            return Failed(hr);
        TaskCall_FreeNames(Count, List);
        hr = ShowFolder(L"\\", &Header);
        if (Header && SUCCEEDED(hr))
            Say(STD_OUTPUT_HANDLE, L"INFO: There are no scheduled tasks presently available.\r\n");
        return FAILED(hr) ? Failed(hr) : 0;
    }
    if (!FullPath(g_Given[OptTask], &Path))
        return Failed(HRESULT_FROM_WIN32(ERROR_INVALID_NAME));
    if (HAS(OptXml))
    {
        hr = TaskCall_GetXml(Path, &Xml);
        if (FAILED(hr))
            return Failed(hr);
        SayLong(Xml);
        Say(STD_OUTPUT_HANDLE, L"\r\n");
        TaskCall_Free(Xml);
        return 0;
    }
    Length = wcslen(Path);
    if (Length > 1 && Path[Length - 1] == L'\\')
    {
        Path[Length - 1] = 0;
        hr = ShowFolder(Path, &Header);
    }
    else
    {
        hr = ShowTask(Path, &Header);
        if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
            hr = ShowFolder(Path, &Header);
    }
    return FAILED(hr) ? Failed(hr) : 0;
}

static int
Help(void)
{
    Say(STD_OUTPUT_HANDLE,
        L"\r\nSCHTASKS /parameter [arguments]\r\n\r\n"
        L"Lets you set up, delete, show, change, run and end scheduled tasks.\r\n"
        L"The same tasks are in Start, Control Panel, Scheduled Tasks.\r\n\r\n"
        L"  /Create   Sets up a new task:\r\n"
        L"            /TN name  /TR \"program arguments\"  /SC schedule  [/F]\r\n"
        L"            schedule: MINUTE, HOURLY, DAILY, WEEKLY, MONTHLY, ONCE, ONSTART, ONLOGON, ONIDLE\r\n"
        L"            /MO every how many, or FIRST, SECOND, THIRD, FOURTH, LAST, LASTDAY\r\n"
        L"            /D days (MON,FRI or 1 to 31)  /M months (JAN,JUL)  /I idle minutes\r\n"
        L"            /ST start time (09:30)  /SD start date  /ED end date\r\n"
        L"            /RI repeat every how many minutes  /DU for how long (0008:00)  /ET until\r\n"
        L"            /K stop it then  /Z delete the task after its last run\r\n"
        L"            /RU as whom  /RP password  /IT only while signed in  /NP no password\r\n"
        L"            /RL LIMITED or HIGHEST  /DELAY 0005:00  /XML file\r\n"
        L"  /Delete   /TN name (or *)  [/F]\r\n"
        L"  /Query    [/TN name]  [/FO TABLE, LIST or CSV]  [/NH]  [/V]  [/XML]\r\n");
    Say(STD_OUTPUT_HANDLE,
        L"  /Change   /TN name  and what to change, as in /Create, or /ENABLE or /DISABLE\r\n"
        L"  /Run      /TN name\r\n"
        L"  /End      /TN name\r\n");
    return 0;
}

int wmain(int argc, WCHAR **argv)
{
    WCHAR Path[MAX_TASK_PATH];
    TS_INFO Info;
    PCWSTR Verb;
    HRESULT hr;
    GUID Id;
    int i, j;

    if (argc < 2)
    {
        Verb = L"Query";
    }
    else
    {
        Verb = argv[1];
        if (*Verb != L'/' && *Verb != L'-')
            return Wrong(L"Invalid argument/option - '%s'.\r\nType \"SCHTASKS /?\" for usage.", Verb);
        ++Verb;
    }
    for (i = 2; i < argc; ++i)
    {
        if (!wcscmp(argv[i], L"/?") || !wcscmp(argv[i], L"-?"))
            return Help();
        for (j = 0; j < OptCount && (*argv[i] == L'/' || *argv[i] == L'-') &&
                    _wcsicmp(argv[i] + 1, g_Options[j].Name); ++j);
        if (j == OptCount || (*argv[i] != L'/' && *argv[i] != L'-'))
            return Wrong(L"Invalid argument/option - '%s'.\r\nType \"SCHTASKS /%s /?\" for usage.", argv[i], Verb);
        if (HAS(j))
            return Wrong(L"Invalid syntax. '/%s' option is not allowed more than '1' time(s).", g_Options[j].Name);
        g_Given[j] = L"";
        if (g_Options[j].Value && i + 1 < argc && (g_Options[j].Value == 1 || *argv[i + 1] != L'/'))
            g_Given[j] = argv[++i];
        else if (g_Options[j].Value == 1)
            return Wrong(L"Invalid syntax. Value expected for '/%s'.", g_Options[j].Name);
    }
    if (HAS(OptServer))
    {
        DWORD Size = _countof(Path);

        /* Itself is fine */
        if (!GetComputerNameW(Path, &Size) ||
            (_wcsicmp(Path, g_Given[OptServer]) && _wcsicmp(L"localhost", g_Given[OptServer])))
        {
            return Wrong(L"PawOS can only look after the tasks of this PC.");
        }
    }

    if (!_wcsicmp(Verb, L"?"))
        return Help();
    if (!_wcsicmp(Verb, L"Create"))
        return Create();
    if (!_wcsicmp(Verb, L"Query"))
        return Query();
    if (_wcsicmp(Verb, L"Delete") && _wcsicmp(Verb, L"Change") && _wcsicmp(Verb, L"Run") && _wcsicmp(Verb, L"End"))
        return Wrong(L"Invalid argument/option - '/%s'.\r\nType \"SCHTASKS /?\" for usage.", Verb);
    if (!HAS(OptTask) || !FullPath(g_Given[OptTask], &Path))
        return Wrong(L"Invalid syntax. Mandatory option /TN is missing.");
    if (!_wcsicmp(Verb, L"Delete"))
        return Delete();
    if (!_wcsicmp(Verb, L"Change"))
        return Change(Path);
    if (!_wcsicmp(Verb, L"Run"))
    {
        hr = TaskCall_Run(Path, NULL, HAS(OptIdle) ? TS_RUN_IGNORE_CONSTRAINTS : 0, &Id);
        if (FAILED(hr))
            return Failed(hr);
        Say(STD_OUTPUT_HANDLE, L"SUCCESS: Attempted to run the scheduled task \"%s\".\r\n", g_Given[OptTask]);
        return 0;
    }
    hr = TaskCall_GetInfo(Path, &Info);
    if (SUCCEEDED(hr))
    {
        TaskCall_Free(Info.Owner);
        hr = TaskCall_Stop(Path, NULL);
    }
    if (FAILED(hr))
        return Failed(hr);
    Say(STD_OUTPUT_HANDLE, L"SUCCESS: The scheduled task \"%s\" has been terminated successfully.\r\n",
        g_Given[OptTask]);
    return 0;
}
