/*
 * PROJECT:     PawOS DirectX Graphics Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Fences, mutexes and semaphores between programs and the graphics card
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * See the top of sync.c for how it works and where it comes from.
 */

#pragma once

/* Waits for some objects, or signals them. Lies in the queue of a context. */
typedef struct _DXGKRNL_SYNC_JOB
{
    volatile LONG               RefCount;       /* contexts it has yet to come up in */
    BOOLEAN                     Signal;         /* else it's a wait */
    BOOLEAN                     AtSubmission;   /* doesn't wait for the jobs before it */
    BOOLEAN                     AllowRewind;
    PKEVENT                     Event;          /* to be set, too; held */
    ULONG                       Count;
    struct _DXGKRNL_SYNC_OBJECT *Objects[D3DDDI_MAX_OBJECT_SIGNALED];   /* held */
    UINT64                      Values[D3DDDI_MAX_OBJECT_SIGNALED];
} DXGKRNL_SYNC_JOB, *PDXGKRNL_SYNC_JOB;

/* For the scheduler's thread. TRUE: the wait is over and the job is gone. */
BOOLEAN DxgkSyncTryWait(_In_ PDXGKRNL_SYNC_JOB Job);
/* A signal came up in one of its contexts; or a job isn't wanted any more. */
VOID DxgkSyncReached(_In_ PDXGKRNL_SYNC_JOB Job);
/* Looks after the threads and events that wait: some values may have changed. */
VOID DxgkSyncCheck(VOID);
/* Nobody will signal these fences any more. */
VOID DxgkSyncDeviceLost(_In_ D3DKMT_HANDLE hDevice);

/* Which kind it is; 0: none of this process's. */
D3DDDI_SYNCHRONIZATIONOBJECT_TYPE DxgkSyncGetType(_In_ D3DKMT_HANDLE Handle);

/* For the current process, hDevice is its own. */
NTSTATUS DxgkSyncCreate(
    _In_ D3DKMT_HANDLE hDevice,
    _Inout_ D3DDDI_SYNCHRONIZATIONOBJECTINFO2 *Info,
    _Out_ D3DKMT_HANDLE *Handle);
NTSTATUS DxgkSyncDestroy(_In_ D3DKMT_HANDLE Handle);

/* In the order of the contexts' jobs. Values NULL: the old calls that have none. */
NTSTATUS DxgkSyncQueue(
    _In_reads_(ContextCount) const D3DKMT_HANDLE *Contexts,
    _In_ UINT ContextCount,
    _In_reads_(Count) const D3DKMT_HANDLE *Handles,
    _In_reads_opt_(Count) const UINT64 *Values,
    _In_ UINT Count,
    _In_ BOOLEAN Signal,
    _In_ D3DDDICB_SIGNALFLAGS Flags,
    _In_opt_ HANDLE EventHandle);

/* By the program itself, now. */
NTSTATUS DxgkSyncCpuSignal(
    _In_ D3DKMT_HANDLE hDevice,
    _In_reads_(Count) const D3DKMT_HANDLE *Handles,
    _In_reads_(Count) const UINT64 *Values,
    _In_ UINT Count,
    _In_ BOOLEAN AllowRewind);

/* EventHandle: comes back at once, the event is set later. Milliseconds 0: no limit. */
NTSTATUS DxgkSyncCpuWait(
    _In_ D3DKMT_HANDLE hDevice,
    _In_reads_(Count) const D3DKMT_HANDLE *Handles,
    _In_reads_(Count) const UINT64 *Values,
    _In_ UINT Count,
    _In_ BOOLEAN Any,
    _In_opt_ HANDLE EventHandle,
    _In_ ULONG Milliseconds);

/* EOF */
