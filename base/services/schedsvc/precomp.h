/*
 * PROJECT:     PawOS task service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the parts of the service share
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#ifndef _SCHEDSVC_PCH_
#define _SCHEDSVC_PCH_

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winsvc.h>
#include <winnls.h>
#include <winuser.h>
#include <sddl.h>
#include <userenv.h>
#include <strsafe.h>
#include <shlwapi.h>
#include <iphlpapi.h>
#include <tlhelp32.h>

#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>

#include <atsvc_s.h>
#include <pawtask_s.h>
#include <reactos/pawtasks.h>

#include <wine/debug.h>

#ifndef APE_AT_ID_NOT_FOUND
#define APE_AT_ID_NOT_FOUND 3802
#endif

#define MAX_TASK_PATH       200
#define MAX_TASK_XML        (128 * 1024)    /* characters */
#define MAX_TRIGGERS        48
#define MAX_TASKS           4096

/* A task that is on file */

typedef struct _TRIGGERSTATE
{
    TASKTRIGGER Trigger;
    TASKTIME Base;              /* the time by the schedule */
    TASKTIME Due;               /* the same with the random delay */
    TASKTIME Anchor;            /* when it went off; for things without a clock */
} TRIGGERSTATE, *PTRIGGERSTATE;

typedef struct _TASK
{
    LIST_ENTRY Entry;
    WCHAR Path[MAX_TASK_PATH + 1];
    PTASKNODE Root;
    WCHAR Owner[SECURITY_MAX_SID_SIZE * 3];     /* who set it up, a SID */
    TASKTIME Registered;        /* UTC, like all that is stored */
    TASKTIME LastRun;
    DWORD LastResult;
    DWORD Missed;
    BOOL Enabled;
    BOOL Queued;                /* starts when the current run is over */
    TASKTIME WaitUntil;         /* due, but the PC has to be idle first */
    TASKTIME RetryAt;           /* it couldn't be started */
    DWORD Retries;
    BOOL Waiting;               /* for its user to log on */
    DWORD LogonSession;         /* of the logon that set it off */
    ULONG TriggerCount;
    PTRIGGERSTATE Triggers;
} TASK, *PTASK;

/* A task that is running */

typedef struct _RUN
{
    LIST_ENTRY Entry;
    GUID Id;
    PTASK Task;                 /* NULL if it was deleted meanwhile */
    WCHAR Path[MAX_TASK_PATH + 1];
    WCHAR User[SECURITY_MAX_SID_SIZE * 3];
    PTASKNODE Root;             /* the task as it was at the start */
    ULONG Action;               /* counts from 0 */
    PWSTR Argument;             /* for $(Arg0) */
    PWSTR Command;              /* what is running, for people */
    HANDLE Token;               /* NULL for the system itself */
    HANDLE Process;
    HANDLE Profile;
    HANDLE Wait;
    DWORD Pid;
    TASKTIME Deadline;
    BOOL StopOnActivity;
    BOOL Stopped;
} RUN, *PRUN;

typedef struct _CALLER
{
    WCHAR Sid[SECURITY_MAX_SID_SIZE * 3];
    BOOL Admin;
} CALLER, *PCALLER;

NTSYSAPI ULONG NTAPI RtlRandomEx(PULONG Seed);

extern CRITICAL_SECTION g_Lock;     /* everything below */
extern LIST_ENTRY g_Tasks;
extern LIST_ENTRY g_Runs;
extern HANDLE g_Wake;               /* something changed, look again */
extern BOOL g_Paused;

/* store.c: tasks and folders in the registry */
BOOL IsGoodPath(PCWSTR Path);
PTASK FindTask(PCWSTR Path);
HRESULT LoadTasks(void);
HRESULT SaveTask(PTASK Task);
void SaveTaskState(PTASK Task);
HRESULT StoreTask(PCWSTR Path, PTASKNODE Root, PCWSTR Owner, PTASK *Result);
HRESULT DeleteTask(PTASK Task);
BOOL FolderExists(PCWSTR Path);
HRESULT CreateFolder(PCWSTR Path);
HRESULT DeleteFolder(PCWSTR Path);
HRESULT EnumFolders(PCWSTR Path, DWORD *Count, PTS_NAME *Names);
BOOL IsFirstStartSinceBoot(void);
HRESULT StorePassword(PCWSTR Sid, PCWSTR Password);
PWSTR GetPassword(PCWSTR Sid);

/* engine.c: when */
void ResetTriggers(PTASK Task);
void FireTriggers(PTASK Task, TASKWHEN When, PCWSTR UserSid, DWORD Session);
void FireAll(TASKWHEN When, PCWSTR UserSid, DWORD Session);
TASKTIME NextRunOf(PTASK Task);
DWORD RunEngine(void);              /* gives back how long to sleep, in ms */
void NoteLogon(void);
DWORD StateOf(PTASK Task);

/* run.c: how */
HRESULT StartRun(PTASK Task, PCWSTR Argument, BOOL StopOnActivity, PRUN *Result);
void StopRun(PRUN Run);
void CheckRuns(BOOL Idle);
ULONG CountRuns(PTASK Task);
void ForgetTask(PTASK Task);
void CheckLogons(BOOL First);
BOOL ResolveUser(PCWSTR Name, PWSTR Sid, ULONG Size);
BOOL IsSystemSid(PCWSTR Sid);

/* caller.c: who asks */
HRESULT GetCaller(RPC_BINDING_HANDLE Binding, PCALLER Caller);
BOOL MayRead(const CALLER *Caller, PTASK Task);
BOOL MayChange(const CALLER *Caller, PTASK Task);

/* log.c */
void LogLine(PCWSTR Path, PCWSTR Format, ...);

/* server.c */
DWORD WINAPI RpcThreadRoutine(LPVOID Parameter);
HRESULT RegisterTask(const CALLER *Caller, PCWSTR Path, PTASKNODE Root, DWORD Flags, DWORD LogonType,
                     PCWSTR User, PCWSTR Password, PTASK *Result);
PWSTR RpcDup(PCWSTR Text);

#endif /* _SCHEDSVC_PCH_ */
