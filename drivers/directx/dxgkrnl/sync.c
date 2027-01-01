/*
 * PROJECT:     PawOS DirectX Graphics Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Fences, mutexes and semaphores between programs and the graphics card
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * Written from Microsoft's public documentation: "Context monitoring" in
 * windows-driver-docs, and the pages of the D3DKMT...SynchronizationObject...
 * calls and their structures in windows-driver-docs-ddi.
 *
 * How it works
 * ------------
 *   - A fence is a 64-bit number that grows. A mutex is a semaphore that counts
 *     to one. A CPU notification is an event of the program.
 *   - The number of a monitored fence lies in a page of its own. The program sees
 *     the page read-only, the graphics card reads and writes it at an address in
 *     the process's space, so either can look without asking us.
 *   - Waits and signals of a context are jobs in its queue (DXGKRNL_SYNC_JOB);
 *     the scheduler's thread carries them out when their turn comes. The call
 *     that puts them there doesn't wait, so a wait may come before its signal.
 *   - Who waits with the CPU is on a list. Whenever a number may have changed (a
 *     signal, a finished job of the card) DxgkSyncCheck goes through it.
 *   - Destroyed objects count as signaled: nobody waits for something that's gone.
 *   - After a reset the fences of the devices that lost their jobs jump to the
 *     highest number there is, unless the program asked us not to.
 *
 * Sharing between devices and processes isn't there yet; creating a shared
 * object is refused.
 */

#include "dxgkrnl_private.h"
#include "context.h"
#include "sched.h"
#include "gpummu.h"
#include "sync.h"

#include <pseh/pseh2.h>

/* Events that may be waiting at the same time. Ours. */
#define SYNC_MAX_WAITERS    16384
#define SYNC_LOST_VALUE     MAXULONGLONG

typedef struct _SYNC_WAITER
{
    LIST_ENTRY              Entry;
    PKEVENT                 Event;          /* the program's, held; NULL: a thread waits for Done */
    KEVENT                  Done;
    BOOLEAN                 Any;
    ULONG                   Count;
    PDXGKRNL_SYNC_OBJECT    Objects[D3DDDI_MAX_OBJECT_WAITED_ON];   /* held */
    UINT64                  Values[D3DDDI_MAX_OBJECT_WAITED_ON];
} SYNC_WAITER, *PSYNC_WAITER;

/* Guards the list of objects, their counts, their flags and the waiters. */
static FAST_MUTEX SyncLock;
static LIST_ENTRY SyncObjects;
static LIST_ENTRY SyncWaiters;
static ULONG SyncWaiterCount;
static ULONG SyncNextHandle;

#define SYNC_COOKIE         0x434E5953      /* "SYNC" */

VOID
DxgkSyncInitialize(VOID)
{
    ExInitializeFastMutex(&SyncLock);
    InitializeListHead(&SyncObjects);
    InitializeListHead(&SyncWaiters);
}

/* OBJECTS ********************************************************************/

static VOID
SyncpRelease(_In_ PDXGKRNL_SYNC_OBJECT Object)
{
    if (InterlockedDecrement(&Object->RefCount) != 0)
        return;

    if (Object->PageMdl != NULL)
        IoFreeMdl(Object->PageMdl);
    if (Object->Page != NULL)
        ExFreePoolWithTag(Object->Page, TAG_DXGK_SYNC);
    if (Object->Event != NULL)
        ObDereferenceObject(Object->Event);
    ExFreePoolWithTag(Object, TAG_DXGK_SYNC);
}

/* An object of this device, held. */
static PDXGKRNL_SYNC_OBJECT
SyncpFind(_In_ D3DKMT_HANDLE Handle, _In_ D3DKMT_HANDLE hDevice)
{
    PDXGKRNL_SYNC_OBJECT Found = NULL;
    PLIST_ENTRY Entry;

    if (Handle == 0)
        return NULL;
    ExAcquireFastMutex(&SyncLock);
    for (Entry = SyncObjects.Flink; Entry != &SyncObjects; Entry = Entry->Flink)
    {
        PDXGKRNL_SYNC_OBJECT Object = CONTAINING_RECORD(Entry, DXGKRNL_SYNC_OBJECT, Entry);

        if (Object->Handle == Handle && Object->hDevice == hDevice)
        {
            InterlockedIncrement(&Object->RefCount);
            Found = Object;
            break;
        }
    }
    ExReleaseFastMutex(&SyncLock);
    return Found;
}

D3DDDI_SYNCHRONIZATIONOBJECT_TYPE
DxgkSyncGetType(_In_ D3DKMT_HANDLE Handle)
{
    D3DDDI_SYNCHRONIZATIONOBJECT_TYPE Type = 0;
    PLIST_ENTRY Entry;

    ExAcquireFastMutex(&SyncLock);
    for (Entry = SyncObjects.Flink; Entry != &SyncObjects; Entry = Entry->Flink)
    {
        PDXGKRNL_SYNC_OBJECT Object = CONTAINING_RECORD(Entry, DXGKRNL_SYNC_OBJECT, Entry);

        if (Object->Handle == Handle && Object->Process == PsGetCurrentProcess())
        {
            Type = Object->Type;
            break;
        }
    }
    ExReleaseFastMutex(&SyncLock);
    return Type;
}

/* All or none of them. */
static NTSTATUS
SyncpFindAll(
    _In_ const D3DKMT_HANDLE *Handles,
    _In_ UINT Count,
    _In_ D3DKMT_HANDLE hDevice,
    _In_ BOOLEAN Signal,
    _Out_ PDXGKRNL_SYNC_OBJECT *Objects)
{
    NTSTATUS Status = STATUS_SUCCESS;
    UINT i;

    for (i = 0; i < Count; ++i)
    {
        Objects[i] = SyncpFind(Handles[i], hDevice);
        if (Objects[i] == NULL)
        {
            Status = STATUS_INVALID_HANDLE;
            break;
        }
        if (Signal ? Objects[i]->NoSignal : Objects[i]->NoWait)
        {
            Status = STATUS_ACCESS_DENIED;
            ++i;
            break;
        }
    }
    if (!NT_SUCCESS(Status))
    {
        while (i-- != 0)
            SyncpRelease(Objects[i]);
    }
    return Status;
}

static UINT64
SyncpRead(_In_ PDXGKRNL_SYNC_OBJECT Object)
{
    UINT64 Value = (UINT64)InterlockedCompareExchange64(Object->Value, 0, 0);

    /* A card that writes 32 bits: the rest is where we last were, give or take 2^31. */
    if (Object->Narrow)
    {
        if (Object->Last == SYNC_LOST_VALUE)
            return SYNC_LOST_VALUE;
        Value = Object->Last + (LONG64)(LONG)((ULONG)Value - (ULONG)Object->Last);
        Object->Last = Value;
    }
    return Value;
}

static VOID
SyncpWrite(_In_ PDXGKRNL_SYNC_OBJECT Object, _In_ UINT64 Value)
{
    if (Object->Narrow)
    {
        Object->Last = Value;
        InterlockedExchange((volatile LONG *)Object->Value, (LONG)Value);
    }
    else
    {
        InterlockedExchange64(Object->Value, (LONG64)Value);
    }
}

/* Lock held. Takes one off a mutex or semaphore. */
static BOOLEAN
SyncpTake(_In_ PDXGKRNL_SYNC_OBJECT Object, _In_ UINT64 Value)
{
    if (Object->Destroyed)
        return TRUE;
    switch (Object->Type)
    {
        case D3DDDI_SYNCHRONIZATION_MUTEX:
        case D3DDDI_SEMAPHORE:
            if (Object->Count == 0)
                return FALSE;
            Object->Count--;
            return TRUE;
        case D3DDDI_FENCE:
        case D3DDDI_MONITORED_FENCE:
            return SyncpRead(Object) >= Value;
        default:
            return TRUE;
    }
}

static VOID
SyncpGiveBack(_In_ PDXGKRNL_SYNC_OBJECT Object)
{
    if (Object->Type == D3DDDI_SYNCHRONIZATION_MUTEX || Object->Type == D3DDDI_SEMAPHORE)
        Object->Count = min(Object->Count + 1, Object->MaxCount);
}

/* Lock held. */
static VOID
SyncpSignal(_In_ PDXGKRNL_SYNC_OBJECT Object, _In_ UINT64 Value, _In_ BOOLEAN AllowRewind)
{
    if (Object->Destroyed)
        return;
    switch (Object->Type)
    {
        case D3DDDI_SYNCHRONIZATION_MUTEX:
        case D3DDDI_SEMAPHORE:
            SyncpGiveBack(Object);
            break;
        case D3DDDI_FENCE:
        case D3DDDI_MONITORED_FENCE:
            if (AllowRewind || Value > SyncpRead(Object))
                SyncpWrite(Object, Value);
            break;
        case D3DDDI_CPU_NOTIFICATION:
            KeSetEvent(Object->Event, IO_NO_INCREMENT, FALSE);
            break;
        default:
            break;
    }
}

/* The page of a monitored fence, for us and for the program. */
static NTSTATUS
SyncpMakePage(_In_ PDXGKRNL_SYNC_OBJECT Object)
{
    NTSTATUS Status = STATUS_SUCCESS;

    /* A whole page of the pool: it stays where it is, and nothing else is in it. */
    Object->Page = ExAllocatePoolWithTag(NonPagedPool, PAGE_SIZE, TAG_DXGK_SYNC);
    if (Object->Page == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Object->Page, PAGE_SIZE);
    Object->Value = Object->Page;

    Object->PageMdl = IoAllocateMdl(Object->Page, PAGE_SIZE, FALSE, FALSE, NULL);
    if (Object->PageMdl == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    MmBuildMdlForNonPagedPool(Object->PageMdl);
    _SEH2_TRY
    {
        Object->UserPage = MmMapLockedPagesSpecifyCache(Object->PageMdl, UserMode, MmCached, NULL, FALSE,
                                                        NormalPagePriority | MdlMappingNoWrite);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (NT_SUCCESS(Status) && Object->UserPage == NULL)
        Status = STATUS_INSUFFICIENT_RESOURCES;
    return Status;
}

/* Nobody finds it any more; the ways to its page go. */
static VOID
SyncpDestroy(_In_ PDXGKRNL_SYNC_OBJECT Object)
{
    PDXGKRNL_ADAPTER Adapter = Object->Adapter;
    KAPC_STATE ApcState;
    BOOLEAN Attach;

    if (Object->GpuAddress != 0)
        DxgkMmuUnmapSystemPage(Adapter, Object->Process, Object->GpuAddress);
    /* The address space of a process that ends is still there when its devices go. */
    if (Object->UserPage != NULL)
    {
        Attach = Object->Process != PsGetCurrentProcess();
        if (Attach)
            KeStackAttachProcess((PKPROCESS)Object->Process, &ApcState);
        MmUnmapLockedPages(Object->UserPage, Object->PageMdl);
        if (Attach)
            KeUnstackDetachProcess(&ApcState);
        Object->UserPage = NULL;
    }
    SyncpRelease(Object);
}

NTSTATUS
DxgkSyncCreate(
    _In_ D3DKMT_HANDLE hDevice,
    _Inout_ D3DDDI_SYNCHRONIZATIONOBJECTINFO2 *Info,
    _Out_ D3DKMT_HANDLE *Handle)
{
    PDXGKRNL_SYNC_OBJECT Object;
    PDXGKRNL_ADAPTER Adapter;
    PDXGKRNL_DEVICE Device;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    *Handle = 0;
    if (Info->Flags.Shared || Info->Flags.NtSecuritySharing || Info->Flags.CrossAdapter)
        return STATUS_NOT_SUPPORTED;
    if (Info->Type != D3DDDI_MONITORED_FENCE &&
        (Info->Flags.TopOfPipeline || Info->Flags.NoSignal || Info->Flags.NoWait))
    {
        return STATUS_INVALID_PARAMETER;
    }
    if (Info->Flags.NoSignal && Info->Flags.NoWait)
        return STATUS_INVALID_PARAMETER;

    Device = DxgkReferenceDevice(hDevice);
    if (Device == NULL)
        return STATUS_INVALID_HANDLE;
    Adapter = Device->Adapter;

    Object = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Object), TAG_DXGK_SYNC);
    if (Object == NULL)
    {
        DxgkReleaseDevice(Device);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(Object, sizeof(*Object));
    Object->RefCount = 1;
    Object->hDevice = hDevice;
    Object->Adapter = Adapter;
    Object->Process = PsGetCurrentProcess();
    Object->Type = Info->Type;
    Object->Value = &Object->OwnValue;
    Object->NoSignal = Info->Flags.NoSignal;
    Object->NoWait = Info->Flags.NoWait;
    Object->StaysWhenLost = Info->Flags.NoSignalMaxValueOnTdr;

    switch (Info->Type)
    {
        case D3DDDI_SYNCHRONIZATION_MUTEX:
            Object->MaxCount = 1;
            Object->Count = Info->SynchronizationMutex.InitialState ? 0 : 1;
            break;
        case D3DDDI_SEMAPHORE:
            Object->MaxCount = Info->Semaphore.MaxCount;
            Object->Count = Info->Semaphore.InitialCount;
            if (Object->MaxCount == 0 || Object->MaxCount > MAXLONG || Object->Count > Object->MaxCount)
                Status = STATUS_INVALID_PARAMETER;
            break;
        case D3DDDI_FENCE:
            Object->OwnValue = (LONG64)Info->Fence.FenceValue;
            break;
        case D3DDDI_CPU_NOTIFICATION:
            Status = ObReferenceObjectByHandle(Info->CPUNotification.Event, EVENT_MODIFY_STATE,
                                               *ExEventObjectType, UserMode, (PVOID *)&Object->Event, NULL);
            if (!NT_SUCCESS(Status))
                Object->Event = NULL;
            break;
        case D3DDDI_MONITORED_FENCE:
            Status = SyncpMakePage(Object);
            if (NT_SUCCESS(Status) && !Info->Flags.NoGPUAccess &&
                Adapter->Sched != NULL && Adapter->Sched->Mmu != NULL)
            {
                Object->Narrow = Adapter->Sched->No64BitAtomics;
                Status = DxgkMmuMapSystemPage(Adapter, MmGetPhysicalAddress(Object->Page), &Object->GpuAddress);
            }
            if (NT_SUCCESS(Status))
            {
                SyncpWrite(Object, Info->MonitoredFence.InitialFenceValue);
                Info->MonitoredFence.FenceValueCPUVirtualAddress = Object->UserPage;
                Info->MonitoredFence.FenceValueGPUVirtualAddress = Object->GpuAddress;
            }
            break;
        default:
            Status = STATUS_NOT_SUPPORTED;
            break;
    }

    if (NT_SUCCESS(Status))
    {
        ExAcquireFastMutex(&SyncLock);
        do
            Object->Handle = ++SyncNextHandle ^ SYNC_COOKIE;
        while (Object->Handle == 0);
        *Handle = Object->Handle;
        InsertTailList(&SyncObjects, &Object->Entry);
        ExReleaseFastMutex(&SyncLock);
    }
    else
    {
        SyncpDestroy(Object);
    }
    /* Held until here, so that the device can't go without taking the object along. */
    DxgkReleaseDevice(Device);
    return Status;
}

/* Handle 0: one of this device's, any. FALSE: there's none. */
static BOOLEAN
SyncpRemove(_In_opt_ D3DKMT_HANDLE Handle, _In_opt_ D3DKMT_HANDLE hDevice)
{
    PDXGKRNL_SYNC_OBJECT Found = NULL;
    PDXGKRNL_ADAPTER Adapter;
    PLIST_ENTRY Entry;

    ExAcquireFastMutex(&SyncLock);
    for (Entry = SyncObjects.Flink; Entry != &SyncObjects; Entry = Entry->Flink)
    {
        PDXGKRNL_SYNC_OBJECT Object = CONTAINING_RECORD(Entry, DXGKRNL_SYNC_OBJECT, Entry);

        if (Handle != 0 ? (Object->Handle == Handle && Object->Process == PsGetCurrentProcess())
                        : Object->hDevice == hDevice)
        {
            RemoveEntryList(&Object->Entry);
            Object->Destroyed = TRUE;
            Found = Object;
            break;
        }
    }
    ExReleaseFastMutex(&SyncLock);
    if (Found == NULL)
        return FALSE;

    Adapter = Found->Adapter;
    DxgkSyncCheck();
    DxgkSchedKick(Adapter);
    SyncpDestroy(Found);
    return TRUE;
}

NTSTATUS
DxgkSyncDestroy(_In_ D3DKMT_HANDLE Handle)
{
    return Handle != 0 && SyncpRemove(Handle, 0) ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

VOID
NTAPI
DxgkCleanupDeviceSynchronizationObjects(_In_ PDXGKRNL_DEVICE Device)
{
    while (SyncpRemove(0, Device->Handle))
        ;
}

VOID
DxgkSyncDeviceLost(_In_ D3DKMT_HANDLE hDevice)
{
    PLIST_ENTRY Entry;

    ExAcquireFastMutex(&SyncLock);
    for (Entry = SyncObjects.Flink; Entry != &SyncObjects; Entry = Entry->Flink)
    {
        PDXGKRNL_SYNC_OBJECT Object = CONTAINING_RECORD(Entry, DXGKRNL_SYNC_OBJECT, Entry);

        if (Object->hDevice == hDevice && Object->Type == D3DDDI_MONITORED_FENCE && !Object->StaysWhenLost)
            SyncpWrite(Object, SYNC_LOST_VALUE);
    }
    ExReleaseFastMutex(&SyncLock);
}

/* JOBS ***********************************************************************/

static VOID
SyncpFreeJob(_In_ PDXGKRNL_SYNC_JOB Job)
{
    ULONG i;

    for (i = 0; i < Job->Count; ++i)
        SyncpRelease(Job->Objects[i]);
    if (Job->Event != NULL)
        ObDereferenceObject(Job->Event);
    ExFreePoolWithTag(Job, TAG_DXGK_SYNC);
}

BOOLEAN
DxgkSyncTryWait(_In_ PDXGKRNL_SYNC_JOB Job)
{
    ULONG i;

    ExAcquireFastMutex(&SyncLock);
    for (i = 0; i < Job->Count; ++i)
    {
        if (!SyncpTake(Job->Objects[i], Job->Values[i]))
            break;
    }
    if (i < Job->Count)
    {
        /* Not all of them: then none, somebody else may need them. */
        while (i-- != 0)
            SyncpGiveBack(Job->Objects[i]);
        ExReleaseFastMutex(&SyncLock);
        return FALSE;
    }
    ExReleaseFastMutex(&SyncLock);
    SyncpFreeJob(Job);
    return TRUE;
}

VOID
DxgkSyncReached(_In_ PDXGKRNL_SYNC_JOB Job)
{
    ULONG i;

    /* A signal for several contexts counts once all of them are there. */
    if (InterlockedDecrement(&Job->RefCount) != 0)
        return;
    if (Job->Signal)
    {
        ExAcquireFastMutex(&SyncLock);
        for (i = 0; i < Job->Count; ++i)
            SyncpSignal(Job->Objects[i], Job->Values[i], Job->AllowRewind);
        ExReleaseFastMutex(&SyncLock);
        if (Job->Event != NULL)
            KeSetEvent(Job->Event, IO_NO_INCREMENT, FALSE);
    }
    SyncpFreeJob(Job);
}

NTSTATUS
DxgkSyncQueue(
    _In_reads_(ContextCount) const D3DKMT_HANDLE *Contexts,
    _In_ UINT ContextCount,
    _In_reads_(Count) const D3DKMT_HANDLE *Handles,
    _In_reads_opt_(Count) const UINT64 *Values,
    _In_ UINT Count,
    _In_ BOOLEAN Signal,
    _In_ D3DDDICB_SIGNALFLAGS Flags,
    _In_opt_ HANDLE EventHandle)
{
    PDXGKRNL_CONTEXT Held[D3DDDI_MAX_BROADCAST_CONTEXT + 1];
    UINT Holding = 0, i;
    PDXGKRNL_SYNC_JOB Job;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    C_ASSERT(D3DDDI_MAX_OBJECT_WAITED_ON <= D3DDDI_MAX_OBJECT_SIGNALED);
    if (ContextCount == 0 || ContextCount > RTL_NUMBER_OF(Held) || Count > D3DDDI_MAX_OBJECT_SIGNALED)
        return STATUS_INVALID_PARAMETER;
    /* Only an event, or only objects. */
    if (Flags.EnqueueCpuEvent ? (!Signal || Count != 0 || EventHandle == NULL) : Count == 0)
        return STATUS_INVALID_PARAMETER;

    Job = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Job), TAG_DXGK_SYNC);
    if (Job == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Job, sizeof(*Job));
    Job->Signal = Signal;
    Job->AtSubmission = Flags.SignalAtSubmission;
    Job->AllowRewind = Flags.AllowFenceRewind;

    for (; Holding < ContextCount && NT_SUCCESS(Status); ++Holding)
    {
        Held[Holding] = DxgkReferenceContext(Contexts[Holding]);
        if (Held[Holding] == NULL)
            break;
        if (Held[Holding]->Device->Process != PsGetCurrentProcess() ||
            Held[Holding]->Device != Held[0]->Device)
        {
            Status = STATUS_INVALID_PARAMETER;
        }
    }
    if (NT_SUCCESS(Status) && Holding < ContextCount)
        Status = STATUS_INVALID_HANDLE;
    if (NT_SUCCESS(Status) && Flags.EnqueueCpuEvent)
    {
        Status = ObReferenceObjectByHandle(EventHandle, EVENT_MODIFY_STATE, *ExEventObjectType,
                                           UserMode, (PVOID *)&Job->Event, NULL);
        if (!NT_SUCCESS(Status))
            Job->Event = NULL;
    }
    if (NT_SUCCESS(Status))
        Status = SyncpFindAll(Handles, Count, Held[0]->Device->Handle, Signal, Job->Objects);
    if (NT_SUCCESS(Status))
    {
        Job->Count = Count;
        for (i = 0; i < Count; ++i)
        {
            /* The oldest calls know no fences. They get the next number. */
            if (Values != NULL)
                Job->Values[i] = Values[i];
            else
                Job->Values[i] = Signal ? SyncpRead(Job->Objects[i]) + 1 : 1;
        }
        Status = DxgkSchedQueueSync(Held, ContextCount, Job);
    }
    if (!NT_SUCCESS(Status))
        SyncpFreeJob(Job);
    while (Holding-- != 0)
        DxgkReleaseContext(Held[Holding]);
    return Status;
}

/* THE CPU ********************************************************************/

/* Lock held. */
static BOOLEAN
SyncpIsOver(_In_ PSYNC_WAITER Waiter)
{
    BOOLEAN All = TRUE, Any = FALSE;
    ULONG i;

    for (i = 0; i < Waiter->Count; ++i)
    {
        PDXGKRNL_SYNC_OBJECT Object = Waiter->Objects[i];
        BOOLEAN There = Object->Destroyed || SyncpRead(Object) >= Waiter->Values[i];

        All = All && There;
        Any = Any || There;
    }
    return Waiter->Any ? Any : All;
}

static VOID
SyncpFreeWaiter(_In_ PSYNC_WAITER Waiter)
{
    ULONG i;

    for (i = 0; i < Waiter->Count; ++i)
        SyncpRelease(Waiter->Objects[i]);
    if (Waiter->Event != NULL)
        ObDereferenceObject(Waiter->Event);
    ExFreePoolWithTag(Waiter, TAG_DXGK_SYNC);
}

VOID
DxgkSyncCheck(VOID)
{
    PLIST_ENTRY Entry, Next;
    LIST_ENTRY Over;

    InitializeListHead(&Over);
    ExAcquireFastMutex(&SyncLock);
    for (Entry = SyncWaiters.Flink; Entry != &SyncWaiters; Entry = Next)
    {
        PSYNC_WAITER Waiter = CONTAINING_RECORD(Entry, SYNC_WAITER, Entry);

        Next = Entry->Flink;
        if (!SyncpIsOver(Waiter))
            continue;
        RemoveEntryList(Entry);
        SyncWaiterCount--;
        InitializeListHead(Entry);
        if (Waiter->Event != NULL)
        {
            KeSetEvent(Waiter->Event, IO_NO_INCREMENT, FALSE);
            InsertTailList(&Over, Entry);
        }
        else
        {
            /* From here on it belongs to the thread that waits. */
            KeSetEvent(&Waiter->Done, IO_NO_INCREMENT, FALSE);
        }
    }
    ExReleaseFastMutex(&SyncLock);

    while (!IsListEmpty(&Over))
        SyncpFreeWaiter(CONTAINING_RECORD(RemoveHeadList(&Over), SYNC_WAITER, Entry));
}

NTSTATUS
DxgkSyncCpuSignal(
    _In_ D3DKMT_HANDLE hDevice,
    _In_reads_(Count) const D3DKMT_HANDLE *Handles,
    _In_reads_(Count) const UINT64 *Values,
    _In_ UINT Count,
    _In_ BOOLEAN AllowRewind)
{
    PDXGKRNL_SYNC_OBJECT Objects[D3DDDI_MAX_OBJECT_SIGNALED];
    PDXGKRNL_DEVICE Device;
    NTSTATUS Status;
    UINT i;

    if (Count == 0 || Count > RTL_NUMBER_OF(Objects))
        return STATUS_INVALID_PARAMETER;
    Device = DxgkReferenceDevice(hDevice);
    if (Device == NULL)
        return STATUS_INVALID_HANDLE;
    Status = SyncpFindAll(Handles, Count, hDevice, TRUE, Objects);
    if (NT_SUCCESS(Status))
    {
        ExAcquireFastMutex(&SyncLock);
        for (i = 0; i < Count; ++i)
            SyncpSignal(Objects[i], Values[i], AllowRewind);
        ExReleaseFastMutex(&SyncLock);
        for (i = 0; i < Count; ++i)
            SyncpRelease(Objects[i]);
        DxgkSyncCheck();
        DxgkSchedKick(Device->Adapter);
    }
    DxgkReleaseDevice(Device);
    return Status;
}

NTSTATUS
DxgkSyncCpuWait(
    _In_ D3DKMT_HANDLE hDevice,
    _In_reads_(Count) const D3DKMT_HANDLE *Handles,
    _In_reads_(Count) const UINT64 *Values,
    _In_ UINT Count,
    _In_ BOOLEAN Any,
    _In_opt_ HANDLE EventHandle,
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;
    PSYNC_WAITER Waiter;
    PDXGKRNL_DEVICE Device;
    BOOLEAN Mine;
    NTSTATUS Status;
    ULONG Waited = 0;
    UINT i;

    if (Count == 0 || Count > D3DDDI_MAX_OBJECT_WAITED_ON)
        return STATUS_INVALID_PARAMETER;

    /* The device isn't held while we wait: it may go, its objects then count as signaled. */
    Device = DxgkReferenceDevice(hDevice);
    if (Device == NULL)
        return STATUS_INVALID_HANDLE;
    DxgkReleaseDevice(Device);

    Waiter = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Waiter), TAG_DXGK_SYNC);
    if (Waiter == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Waiter, sizeof(*Waiter));
    KeInitializeEvent(&Waiter->Done, NotificationEvent, FALSE);
    Waiter->Any = Any;
    Status = SyncpFindAll(Handles, Count, hDevice, FALSE, Waiter->Objects);
    if (NT_SUCCESS(Status))
    {
        Waiter->Count = Count;
        for (i = 0; i < Count && NT_SUCCESS(Status); ++i)
        {
            Waiter->Values[i] = Values[i];
            if (Waiter->Objects[i]->Type != D3DDDI_FENCE && Waiter->Objects[i]->Type != D3DDDI_MONITORED_FENCE)
                Status = STATUS_INVALID_PARAMETER;
        }
    }
    if (NT_SUCCESS(Status) && EventHandle != NULL)
    {
        Status = ObReferenceObjectByHandle(EventHandle, EVENT_MODIFY_STATE, *ExEventObjectType,
                                           UserMode, (PVOID *)&Waiter->Event, NULL);
        if (!NT_SUCCESS(Status))
            Waiter->Event = NULL;
    }
    if (NT_SUCCESS(Status))
    {
        ExAcquireFastMutex(&SyncLock);
        if (SyncWaiterCount >= SYNC_MAX_WAITERS)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
        }
        else
        {
            InsertTailList(&SyncWaiters, &Waiter->Entry);
            SyncWaiterCount++;
        }
        ExReleaseFastMutex(&SyncLock);
    }
    if (!NT_SUCCESS(Status))
    {
        SyncpFreeWaiter(Waiter);
        return Status;
    }

    DxgkSyncCheck();
    if (EventHandle != NULL)
        return STATUS_SUCCESS;

    /* The card may move the fence without a word, so a look now and then does no harm. */
    Interval.QuadPart = -10 * 10000LL;
    while (KeWaitForSingleObject(&Waiter->Done, Executive, KernelMode, FALSE, &Interval) == STATUS_TIMEOUT)
    {
        Waited += 10;
        if (PsIsThreadTerminating(PsGetCurrentThread()))
            Status = STATUS_CANCELLED;
        else if (Milliseconds != 0 && Waited >= Milliseconds)
            Status = STATUS_IO_TIMEOUT;     /* STATUS_TIMEOUT counts as success */
        if (!NT_SUCCESS(Status))
        {
            ExAcquireFastMutex(&SyncLock);
            Mine = !IsListEmpty(&Waiter->Entry);
            if (Mine)
            {
                RemoveEntryList(&Waiter->Entry);
                SyncWaiterCount--;
            }
            ExReleaseFastMutex(&SyncLock);
            if (!Mine)
                Status = STATUS_SUCCESS;    /* just now */
            break;
        }
        DxgkSyncCheck();
    }
    SyncpFreeWaiter(Waiter);
    return Status;
}

/* THE CALLS ******************************************************************/

NTSTATUS
NTAPI
DxgkCreateSynchronizationObject(
    _Inout_ D3DKMT_CREATESYNCHRONIZATIONOBJECT *pCreateSyncObject)
{
    D3DDDI_SYNCHRONIZATIONOBJECTINFO2 Info;

    if (pCreateSyncObject == NULL)
        return STATUS_INVALID_PARAMETER;

    /* Only these two; but programs that came with our own drivers ask for a fence here. */
    RtlZeroMemory(&Info, sizeof(Info));
    Info.Type = pCreateSyncObject->Info.Type;
    switch (Info.Type)
    {
        case D3DDDI_SYNCHRONIZATION_MUTEX:
            Info.SynchronizationMutex.InitialState = pCreateSyncObject->Info.SynchronizationMutex.InitialState;
            break;
        case D3DDDI_SEMAPHORE:
            Info.Semaphore.MaxCount = pCreateSyncObject->Info.Semaphore.MaxCount;
            Info.Semaphore.InitialCount = pCreateSyncObject->Info.Semaphore.InitialCount;
            break;
        case D3DDDI_FENCE:
            break;
        default:
            return STATUS_INVALID_PARAMETER;
    }
    return DxgkSyncCreate(pCreateSyncObject->hDevice, &Info, &pCreateSyncObject->hSyncObject);
}

NTSTATUS
NTAPI
DxgkDestroySynchronizationObject(
    _In_ D3DKMT_DESTROYSYNCHRONIZATIONOBJECT *pDestroySyncObject)
{
    if (pDestroySyncObject == NULL)
        return STATUS_INVALID_PARAMETER;
    return DxgkSyncDestroy(pDestroySyncObject->hSyncObject);
}

NTSTATUS
NTAPI
DxgkSignalSynchronizationObject(
    _In_ D3DKMT_SIGNALSYNCHRONIZATIONOBJECT *pSignalSyncObject)
{
    if (pSignalSyncObject == NULL || pSignalSyncObject->ObjectCount > D3DDDI_MAX_OBJECT_SIGNALED)
        return STATUS_INVALID_PARAMETER;
    return DxgkSyncQueue(&pSignalSyncObject->hContext, 1, pSignalSyncObject->ObjectHandleArray, NULL,
                         pSignalSyncObject->ObjectCount, TRUE, pSignalSyncObject->Flags, NULL);
}

NTSTATUS
NTAPI
DxgkWaitForSynchronizationObject(
    _In_ D3DKMT_WAITFORSYNCHRONIZATIONOBJECT *pWaitSyncObject)
{
    D3DDDICB_SIGNALFLAGS None;

    if (pWaitSyncObject == NULL || pWaitSyncObject->ObjectCount > D3DDDI_MAX_OBJECT_WAITED_ON)
        return STATUS_INVALID_PARAMETER;
    None.Value = 0;
    return DxgkSyncQueue(&pWaitSyncObject->hContext, 1, pWaitSyncObject->ObjectHandleArray, NULL,
                         pWaitSyncObject->ObjectCount, FALSE, None, NULL);
}

/* EOF */
