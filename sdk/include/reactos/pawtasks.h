/*
 * PROJECT:     PawOS scheduled tasks
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reading, changing and writing task files, and working out when a task runs next
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * A task is kept as the tree of its XML file (the format of Task Scheduler 2.0, documented in [MS-TSCH]),
 * so that everything a program wrote into it survives, also the parts PawOS doesn't use.
 * Shared by the service (schedsvc), taskschd.dll, mstask.dll, schtasks.exe and the Scheduled Tasks window.
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* The tree. A node lives as long as somebody holds it or it hangs in a tree that somebody holds. */

typedef struct _TASKATTR
{
    struct _TASKATTR *Next;
    PWSTR Value;
    WCHAR Name[1];
} TASKATTR, *PTASKATTR;

typedef struct _TASKNODE
{
    LONG Ref;
    struct _TASKNODE *Parent;
    struct _TASKNODE *Child;
    struct _TASKNODE *Next;
    PTASKATTR Attr;
    PWSTR Text;                 /* NULL if there is none */
    WCHAR Name[1];
} TASKNODE, *PTASKNODE;

PTASKNODE TaskNode_Create(PCWSTR Name);
PTASKNODE TaskNode_AddRef(PTASKNODE Node);
void TaskNode_Release(PTASKNODE Node);
PTASKNODE TaskNode_Clone(PTASKNODE Node);
/* Puts a node into a tree, which then holds it too. Schema order for known names, else at the end. */
void TaskNode_Insert(PTASKNODE Parent, PTASKNODE Node);
void TaskNode_Append(PTASKNODE Parent, PTASKNODE Node);
void TaskNode_Remove(PTASKNODE Node);
void TaskNode_Clear(PTASKNODE Node);            /* all children and the text */

/* Paths look like L"Settings/IdleSettings/Duration". NULL or L"" is the node itself. */
PTASKNODE TaskNode_Find(PTASKNODE Node, PCWSTR Path);
PTASKNODE TaskNode_Make(PTASKNODE Node, PCWSTR Path);
PCWSTR TaskNode_Get(PTASKNODE Node, PCWSTR Path);               /* NULL if it isn't there */
BOOL TaskNode_Set(PTASKNODE Node, PCWSTR Path, PCWSTR Value);   /* NULL takes it out */
BOOL TaskNode_GetBool(PTASKNODE Node, PCWSTR Path, BOOL Default);
BOOL TaskNode_SetBool(PTASKNODE Node, PCWSTR Path, BOOL Value);
LONG TaskNode_GetInt(PTASKNODE Node, PCWSTR Path, LONG Default);
BOOL TaskNode_SetInt(PTASKNODE Node, PCWSTR Path, LONG Value);
PCWSTR TaskNode_GetAttr(PTASKNODE Node, PCWSTR Name);
BOOL TaskNode_SetAttr(PTASKNODE Node, PCWSTR Name, PCWSTR Value);

/* S_OK or a SCHED_E_... code. Line and Column may be NULL. */
HRESULT TaskXml_Parse(PCWSTR Xml, PTASKNODE *Root, DWORD *Line, DWORD *Column);
PWSTR TaskXml_Write(PTASKNODE Root);            /* free with TaskMem_Free */
/* Is it a task that can be stored? */
HRESULT TaskXml_Check(PTASKNODE Root);
PTASKNODE TaskXml_New(void);                    /* an empty task */

void *TaskMem_Alloc(SIZE_T Size);
void TaskMem_Free(void *Memory);
PWSTR TaskMem_Dup(PCWSTR Text);

/* Times. Inside, everything is local time in 100 ns units since 1601, as in FILETIME. */

typedef ULONGLONG TASKTIME;
#define TASK_NEVER      ((TASKTIME)0)
#define TASK_SECOND     10000000ULL
#define TASK_MINUTE     (60 * TASK_SECOND)
#define TASK_DAY        (86400 * TASK_SECOND)

TASKTIME TaskTime_Now(void);
TASKTIME TaskTime_ToUtc(TASKTIME Local);
TASKTIME TaskTime_FromUtc(TASKTIME Utc);
TASKTIME TaskTime_FromSystem(const SYSTEMTIME *Time);
void TaskTime_ToSystem(TASKTIME Time, SYSTEMTIME *Result);
BOOL TaskTime_Parse(PCWSTR Text, TASKTIME *Time);           /* 2027-01-31T09:00:00, also with Z or +02:00 */
void TaskTime_Format(TASKTIME Time, PWSTR Buffer);          /* 20 characters */
BOOL TaskSpan_Parse(PCWSTR Text, ULONG *Seconds);           /* PT15M, P1DT2H */
void TaskSpan_Format(ULONG Seconds, PWSTR Buffer);          /* 32 characters */

/* What starts a task */

typedef enum _TASKWHEN
{
    TaskWhenUnknown,
    TaskWhenOnce,
    TaskWhenDaily,
    TaskWhenWeekly,
    TaskWhenMonthly,            /* on days of the month */
    TaskWhenMonthlyWeekday,     /* on the first Monday */
    TaskWhenBoot,
    TaskWhenLogon,
    TaskWhenIdle,
    TaskWhenRegistered,
    TaskWhenSession,
    TaskWhenEvent
} TASKWHEN;

#define TASK_DAY_LAST       0x80000000      /* in Days */
#define TASK_WEEK_LAST      0x10            /* in Weeks */
#define TASK_ALL_MONTHS     0xFFF

typedef struct _TASKTRIGGER
{
    TASKWHEN When;
    BOOL Enabled;
    TASKTIME Start;             /* TASK_NEVER if there is none */
    TASKTIME End;
    ULONG Every;                /* days or weeks between */
    ULONG Days;                 /* bit 0 is the 1st */
    ULONG Months;               /* bit 0 is January */
    ULONG Weekdays;             /* bit 0 is Sunday */
    ULONG Weeks;                /* bit 0 is the first week */
    ULONG RepeatEvery;          /* seconds, 0 for once */
    ULONG RepeatFor;            /* seconds, 0 for ever */
    BOOL StopAtEnd;
    ULONG Delay;                /* seconds */
    ULONG RandomDelay;
    ULONG Limit;                /* seconds a run may take, 0 if not said */
    WCHAR User[128];
} TASKTRIGGER, *PTASKTRIGGER;

HRESULT TaskTrigger_Read(PTASKNODE Node, PTASKTRIGGER Trigger);
PTASKNODE TaskTrigger_Write(const TASKTRIGGER *Trigger);
/* The first run after a moment, TASK_NEVER if there is none. Triggers without a clock never have one. */
TASKTIME TaskTrigger_Next(const TASKTRIGGER *Trigger, TASKTIME After);
/* The next repetition for a trigger that went off at Anchor */
TASKTIME TaskTrigger_NextRepeat(const TASKTRIGGER *Trigger, TASKTIME Anchor, TASKTIME After);
/* The same for a whole task */
TASKTIME Task_Next(PTASKNODE Root, TASKTIME After);
/* In words: "At 9:00 AM every day" */
void TaskTrigger_Describe(const TASKTRIGGER *Trigger, PWSTR Buffer, ULONG Size);
void Task_Describe(PTASKNODE Root, PWSTR Buffer, ULONG Size);

#ifdef __cplusplus
}
#endif
