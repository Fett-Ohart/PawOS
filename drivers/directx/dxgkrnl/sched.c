/*
 * PROJECT:     PawOS DirectX Graphics Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The GPU's job queue: DMA buffers, submission, completion, timeouts
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * Written from Microsoft's public WDDM documentation only (the display pages
 * of windows-driver-docs and the d3dkmddi pages of windows-driver-docs-ddi).
 *
 * How a job travels
 * -----------------
 *   1. Render or Present, in the program's own thread: the miniport turns the
 *      command buffer into a DMA buffer and lists the places that need
 *      addresses. If it runs out of room it gets another DMA buffer and goes
 *      on where it stopped (MultipassOffset). The buffer joins the queue of
 *      its context.
 *   2. The scheduler thread picks the next buffer: highest context priority
 *      first, contexts of equal priority take turns, at most DXGK_SCHED_DEPTH
 *      buffers per node on the hardware. It brings the buffer's allocations
 *      into the segments (vidmm.c), lets the miniport write the addresses in
 *      (Patch) and submits at DISPATCH_LEVEL.
 *   3. The miniport reports the fence from its interrupt; we only note it
 *      there. The DPC then takes finished buffers off the node, unpins their
 *      allocations and hands the buffers back to their contexts.
 *   4. A buffer that sits on the hardware for longer than TdrDelay (2 seconds)
 *      means the GPU hangs: ResetFromTimeout, everything on it is dropped,
 *      contexts of programs are lost and must be created again,
 *      RestartFromTimeout.
 *
 * Cards with their own page tables (WDDM 2, gpummu.c) have it simpler: the
 * program names the address of its commands (DxgkSchedSubmitVirtual), nothing
 * is copied, brought in or patched, and the buffer goes out through
 * SubmitCommandVirtual. A wrong address makes the card report a page fault:
 * that job's context is lost, the node is reset, the others go on.
 */

#include "dxgkrnl_private.h"
#include "context.h"
#include "vidmm.h"
#include "present.h"
#include "sched.h"
#include "gpummu.h"
#include "sync.h"

#ifndef VIDEO_TDR_FAILURE
#define VIDEO_TDR_FAILURE   0x116       /* documented bug check */
#endif

#define TAG_DXGK_SCHED      'cSxD'

#define DXGK_TICK_1MS       (-10000LL)
#define DXGK_TICK_100MS     (-1000000LL)

/* MINIPORT CALLS *************************************************************/

VOID
DxgkSchedEnterDdi(_In_ PDXGKRNL_ADAPTER Adapter)
{
    if (Adapter->Sched == NULL)
        return;
    KeEnterCriticalRegion();
    ExAcquireResourceSharedLite(&Adapter->Sched->DdiGate, TRUE);
}

VOID
DxgkSchedLeaveDdi(_In_ PDXGKRNL_ADAPTER Adapter)
{
    if (Adapter->Sched == NULL)
        return;
    ExReleaseResourceLite(&Adapter->Sched->DdiGate);
    KeLeaveCriticalRegion();
}

static VOID
DxgkpLock(_In_ PKMUTEX Mutex)
{
    KeWaitForSingleObject(Mutex, Executive, KernelMode, FALSE, NULL);
}

VOID
DxgkSchedLockSubmission(_In_ PDXGKRNL_ADAPTER Adapter)
{
    if (Adapter->Sched != NULL)
        DxgkpLock(&Adapter->Sched->SubmitMutex);
}

VOID
DxgkSchedUnlockSubmission(_In_ PDXGKRNL_ADAPTER Adapter)
{
    if (Adapter->Sched != NULL)
        KeReleaseMutex(&Adapter->Sched->SubmitMutex, FALSE);
}

VOID
DxgkSchedLockMemory(_In_ PDXGKRNL_ADAPTER Adapter)
{
    if (Adapter->Sched != NULL)
        DxgkpLock(&Adapter->Sched->MemoryMutex);
}

VOID
DxgkSchedUnlockMemory(_In_ PDXGKRNL_ADAPTER Adapter)
{
    if (Adapter->Sched != NULL)
        KeReleaseMutex(&Adapter->Sched->MemoryMutex, FALSE);
}

static VOID
DxgkpNap(_In_ LONGLONG Ticks)
{
    LARGE_INTEGER Delay;

    Delay.QuadPart = Ticks;
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
}

/* DMA BUFFERS ****************************************************************/

static VOID
DxgkpFreeDma(_In_ PDXGKRNL_SCHED Sched, _In_opt_ PDXGKRNL_DMA Dma)
{
    if (Dma == NULL)
        return;

    if (Dma->Mapped)
        DxgkMmuUnmapKernelBuffer(Sched->Adapter, Dma->VirtualAddress, Dma->Size);
    if (Dma->Backing != NULL)
        DxgkVidMmFreeBufferInAperture(Sched->Adapter, Dma->Backing);
    else if (Dma->Buffer != NULL)
        MmFreeContiguousMemorySpecifyCache(Dma->Buffer, Dma->Size, MmWriteCombined);
    if (Dma->PrivateData != NULL)
        ExFreePoolWithTag(Dma->PrivateData, TAG_DXGK_SCHED);
    if (Dma->List != NULL)
        ExFreePoolWithTag(Dma->List, TAG_DXGK_SCHED);
    if (Dma->Allocations != NULL)
        ExFreePoolWithTag(Dma->Allocations, TAG_DXGK_SCHED);
    if (Dma->Patches != NULL)
        ExFreePoolWithTag(Dma->Patches, TAG_DXGK_SCHED);
    ExFreePoolWithTag(Dma, TAG_DXGK_SCHED);
}

static PVOID
DxgkpAllocateZeroed(_In_ SIZE_T Size)
{
    PVOID Memory = ExAllocatePoolWithTag(NonPagedPool, Size, TAG_DXGK_SCHED);

    if (Memory != NULL)
        RtlZeroMemory(Memory, Size);
    return Memory;
}

/*
 * SegmentSet 0: contiguous, write-combined system memory, given by its
 * physical address. Size 0: no buffer. Otherwise the buffer is mapped into one of the named
 * aperture segments and given by its address there.
 */
static PDXGKRNL_DMA
DxgkpAllocateDma(
    _In_ PDXGKRNL_SCHED Sched,
    _In_ ULONG Size,
    _In_ UINT SegmentSet,
    _In_ ULONG PrivateSize,
    _In_ UINT Capacity,
    _In_ UINT PatchCapacity)
{
    PHYSICAL_ADDRESS Zero, Highest;
    PDXGKRNL_DMA Dma;

    Dma = DxgkpAllocateZeroed(sizeof(*Dma));
    if (Dma == NULL)
        return NULL;

    KeInitializeEvent(&Dma->Done, NotificationEvent, FALSE);
    InitializeListHead(&Dma->Entry);
    Dma->Size = ROUND_TO_PAGES(Size);
    Dma->PrivateSize = PrivateSize;
    Dma->Capacity = Capacity;
    Dma->PatchCapacity = PatchCapacity;

    if (Size == 0)
    {
        /* Only a record: the commands are somewhere else. */
    }
    else if (SegmentSet != 0)
    {
        Dma->Backing = DxgkVidMmPlaceBufferInAperture(Sched->Adapter, SegmentSet, Dma->Size);
        if (Dma->Backing == NULL)
            goto Fail;
        Dma->Buffer = Dma->Backing->SystemMemory;
        Dma->Address = Dma->Backing->PhysicalAddress;
        Dma->SegmentId = Dma->Backing->SegmentId;
    }
    else
    {
        Zero.QuadPart = 0;
        Highest = Sched->HighestAddress;
        Dma->Buffer = MmAllocateContiguousMemorySpecifyCache(Dma->Size, Zero, Highest, Zero, MmWriteCombined);
        if (Dma->Buffer == NULL)
            goto Fail;
        Dma->Address = MmGetPhysicalAddress(Dma->Buffer);
    }

    /* The miniport may rely on zeroes the first time it sees the private data. */
    if (PrivateSize != 0 && (Dma->PrivateData = DxgkpAllocateZeroed(PrivateSize)) == NULL)
        goto Fail;
    if (Capacity != 0)
    {
        Dma->List = DxgkpAllocateZeroed(Capacity * sizeof(*Dma->List));
        Dma->Allocations = DxgkpAllocateZeroed(Capacity * sizeof(*Dma->Allocations));
        if (Dma->List == NULL || Dma->Allocations == NULL)
            goto Fail;
    }
    if (PatchCapacity != 0 &&
        (Dma->Patches = DxgkpAllocateZeroed(PatchCapacity * sizeof(*Dma->Patches))) == NULL)
    {
        goto Fail;
    }
    return Dma;

Fail:
    DXGKRNL_ERR("DxgkpAllocateDma: no memory for %lu bytes (segments 0x%x)\n", Size, SegmentSet);
    DxgkpFreeDma(Sched, Dma);
    return NULL;
}

/* COMPLETION *****************************************************************/

/* A buffer is through with the GPU, or never got there. Lock held. */
static VOID
DxgkpFinishDma(_In_ PDXGKRNL_SCHED Sched, _In_ PDXGKRNL_DMA Dma, _In_ NTSTATUS Status)
{
    PDXGKRNL_CONTEXT Context = Dma->Context;
    UINT i;

    Dma->Status = Status;

    for (i = 0; i < Dma->Count; ++i)
    {
        if (Dma->Allocations[i] == NULL)
            continue;
        if (Dma->Pinned)
            InterlockedDecrement(&Dma->Allocations[i]->Pins);
        InterlockedDecrement(&Dma->Allocations[i]->Jobs);
        Dma->Allocations[i] = NULL;
    }
    Dma->Pinned = FALSE;
    Dma->Count = 0;

    if (Context == NULL)
    {
        KeSetEvent(&Dma->Done, IO_NO_INCREMENT, FALSE);
        return;
    }

    if (!NT_SUCCESS(Status) && !Context->Lost)
    {
        Context->Lost = TRUE;
        Context->LostStatus = Status;
        InterlockedExchange(&Sched->SomethingLost, 1);
    }

    if (Dma->Sent)
    {
        Dma->Sent = FALSE;
        Context->Done++;
    }
    Context->Finished++;
    InsertTailList(&Context->FreeDmas, &Dma->Entry);
    KeSetEvent(&Context->DmaFreed, IO_NO_INCREMENT, FALSE);
    if (--Context->Pending == 0)
        KeSetEvent(&Context->Idle, IO_NO_INCREMENT, FALSE);
}

VOID
DxgkSchedInterrupt(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_ const DXGKARGCB_NOTIFY_INTERRUPT_DATA *Data)
{
    PDXGKRNL_SCHED Sched = Adapter->Sched;
    PDXGKRNL_NODE Node;
    UINT Ordinal;
    ULONG Fence;

    if (Sched == NULL)
        return;

    switch (Data->InterruptType)
    {
        case DXGK_INTERRUPT_DMA_COMPLETED:
            Ordinal = Data->DmaCompleted.NodeOrdinal;
            Fence = Data->DmaCompleted.SubmissionFenceId;
            break;
        case DXGK_INTERRUPT_DMA_PREEMPTED:
            Ordinal = Data->DmaPreempted.NodeOrdinal;
            Fence = Data->DmaPreempted.LastCompletedFenceId;
            break;
        case DXGK_INTERRUPT_DMA_FAULTED:
            Ordinal = Data->DmaFaulted.NodeOrdinal;
            Fence = Data->DmaFaulted.FaultedFenceId;
            break;
        case DXGK_INTERRUPT_DMA_PAGE_FAULTED:
            /* Which node it was the DPC finds out by the fence. */
            Sched->PageFaultFence = Data->DmaPageFaulted.FaultedFenceId;
            InterlockedExchange(&Sched->PageFault, 1);
            return;
        default:
            return;
    }

    Node = &Sched->Nodes[Ordinal < Sched->NodeCount ? Ordinal : 0];
    if (Data->InterruptType == DXGK_INTERRUPT_DMA_FAULTED)
    {
        InterlockedExchange(&Node->FaultStatus, Data->DmaFaulted.Status);
        InterlockedExchange(&Node->Faulted, (LONG)Fence);
    }
    InterlockedExchange(&Node->Completed, (LONG)Fence);
}

/*
 * A job touched an address nothing is mapped at. Everything before it counts as
 * done, the job has failed, and its node stands still until it is reset. Lock held.
 */
static VOID
DxgkpNotePageFault(_In_ PDXGKRNL_SCHED Sched)
{
    ULONG Fence = Sched->PageFaultFence, i;
    PLIST_ENTRY Entry;

    for (i = 0; i < Sched->NodeCount; ++i)
    {
        PDXGKRNL_NODE Node = &Sched->Nodes[i];

        for (Entry = Node->Running.Flink; Entry != &Node->Running; Entry = Entry->Flink)
        {
            if (CONTAINING_RECORD(Entry, DXGKRNL_DMA, Entry)->Fence != Fence)
                continue;
            InterlockedExchange(&Node->FaultStatus, STATUS_GRAPHICS_GPU_EXCEPTION_ON_DEVICE);
            InterlockedExchange(&Node->Faulted, (LONG)Fence);
            if ((LONG)((ULONG)Node->Completed - Fence) < 0)
                InterlockedExchange(&Node->Completed, (LONG)Fence);
            Node->NeedsReset = TRUE;
            return;
        }
    }
    /* The card can't tell whose fault it was. */
    Sched->ForceReset = TRUE;
}

VOID
DxgkSchedDpc(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_SCHED Sched = Adapter->Sched;
    BOOLEAN Any = FALSE;
    KIRQL OldIrql;
    ULONG i;

    if (Sched == NULL)
        return;

    KeAcquireSpinLock(&Sched->Lock, &OldIrql);
    if (InterlockedExchange(&Sched->PageFault, 0) != 0)
    {
        DxgkpNotePageFault(Sched);
        Any = TRUE;
    }
    for (i = 0; i < Sched->NodeCount; ++i)
    {
        PDXGKRNL_NODE Node = &Sched->Nodes[i];

        while (!IsListEmpty(&Node->Running))
        {
            PDXGKRNL_DMA Dma = CONTAINING_RECORD(Node->Running.Flink, DXGKRNL_DMA, Entry);
            NTSTATUS Status = STATUS_SUCCESS;

            if ((LONG)((ULONG)Node->Completed - Dma->Fence) < 0)
                break;

            if (Node->Faulted != 0 && (ULONG)Node->Faulted == Dma->Fence)
            {
                Status = Node->FaultStatus;
                if (NT_SUCCESS(Status))
                    Status = STATUS_GRAPHICS_GPU_EXCEPTION_ON_DEVICE;
                Node->Faulted = 0;
            }

            RemoveEntryList(&Dma->Entry);
            Node->Depth--;
            if (!IsListEmpty(&Node->Running))
            {
                /* The next one only starts now, so its time does, too. */
                CONTAINING_RECORD(Node->Running.Flink, DXGKRNL_DMA, Entry)->Started =
                    KeQueryInterruptTime();
            }
            DxgkpFinishDma(Sched, Dma, Status);
            Any = TRUE;
        }
    }
    KeReleaseSpinLock(&Sched->Lock, OldIrql);

    if (Any)
        KeSetEvent(&Sched->Wake, IO_NO_INCREMENT, FALSE);
}

/* TIMEOUTS *******************************************************************/

static BOOLEAN
DxgkpIsHung(_In_ PDXGKRNL_SCHED Sched)
{
    BOOLEAN Hung = FALSE;
    ULONGLONG Now;
    KIRQL OldIrql;
    ULONG i;

    if (Sched->ForceReset)
        return TRUE;
    if (Sched->TimeoutDelay == 0)
        return FALSE;

    KeAcquireSpinLock(&Sched->Lock, &OldIrql);
    Now = KeQueryInterruptTime();
    for (i = 0; i < Sched->NodeCount && !Hung; ++i)
    {
        if (!IsListEmpty(&Sched->Nodes[i].Running))
        {
            PDXGKRNL_DMA Dma = CONTAINING_RECORD(Sched->Nodes[i].Running.Flink, DXGKRNL_DMA, Entry);

            Hung = (Now > Dma->Started && Now - Dma->Started > Sched->TimeoutDelay);
        }
    }
    KeReleaseSpinLock(&Sched->Lock, OldIrql);
    return Hung;
}

static NTSTATUS DxgkpSubmitDma(_In_ PDXGKRNL_SCHED Sched, _In_ PDXGKRNL_DMA Dma);

/* After a page fault: gets the node going again, and what was behind the bad job. */
static VOID
DxgkpResetNodes(_In_ PDXGKRNL_SCHED Sched)
{
    PDXGKRNL_ADAPTER Adapter = Sched->Adapter;
    DXGKARG_RESETENGINE Reset;
    LIST_ENTRY Again;
    PDXGKRNL_DMA Dma;
    NTSTATUS Status;
    KIRQL OldIrql;
    ULONG i;

    for (i = 0; i < Sched->NodeCount; ++i)
    {
        PDXGKRNL_NODE Node = &Sched->Nodes[i];

        if (!Node->NeedsReset)
            continue;

        DxgkpLock(&Sched->SubmitMutex);
        InitializeListHead(&Again);
        if (Node->NeedsReset)
        {
            Status = STATUS_NOT_SUPPORTED;
            KeEnterCriticalRegion();
            ExAcquireResourceExclusiveLite(&Sched->DdiGate, TRUE);
            if (DXGK_CB_FULL(Adapter, DxgkDdiResetEngine) != NULL)
            {
                RtlZeroMemory(&Reset, sizeof(Reset));
                Reset.NodeOrdinal = i;
                Status = DXGK_CB_FULL(Adapter, DxgkDdiResetEngine)(Adapter->MiniportDeviceContext, &Reset);
            }
            ExReleaseResourceLite(&Sched->DdiGate);
            KeLeaveCriticalRegion();
            DXGKRNL_WARN("DxgkpResetNodes: page fault on node %lu, reset: 0x%08lx\n", i, Status);

            KeAcquireSpinLock(&Sched->Lock, &OldIrql);
            Node->NeedsReset = FALSE;
            if (!NT_SUCCESS(Status))
                Sched->ForceReset = TRUE;       /* then the whole card */
            /* Its hardware queue is empty now: the innocent ones once more. */
            while (NT_SUCCESS(Status) && !IsListEmpty(&Node->Running))
            {
                InsertTailList(&Again, RemoveHeadList(&Node->Running));
                Node->Depth--;
            }
            KeReleaseSpinLock(&Sched->Lock, OldIrql);

            while (!IsListEmpty(&Again))
            {
                Dma = CONTAINING_RECORD(RemoveHeadList(&Again), DXGKRNL_DMA, Entry);
                Dma->Flags.Resubmission = 1;
                Status = DxgkpSubmitDma(Sched, Dma);
                if (!NT_SUCCESS(Status))
                {
                    KeAcquireSpinLock(&Sched->Lock, &OldIrql);
                    DxgkpFinishDma(Sched, Dma, Status);
                    KeReleaseSpinLock(&Sched->Lock, OldIrql);
                }
            }
        }
        KeReleaseMutex(&Sched->SubmitMutex, FALSE);
    }
}

/* Whoever waits for the GPU looks after it: gets it going again if it hangs. */
static VOID
DxgkpCheckTimeout(_In_ PDXGKRNL_SCHED Sched)
{
    PDXGKRNL_ADAPTER Adapter = Sched->Adapter;
    BOOLEAN OnlyFault;
    ULONGLONG Now;
    NTSTATUS Status;
    KIRQL OldIrql;
    ULONG i;

    DxgkpResetNodes(Sched);
    if (!DxgkpIsHung(Sched))
        return;

    DxgkpLock(&Sched->SubmitMutex);
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&Sched->DdiGate, TRUE);

    if (!DxgkpIsHung(Sched))
        goto Done;      /* somebody else was faster, or it woke up by itself */

    DXGKRNL_ERR("The graphics card stopped answering, resetting it (time %ld)\n",
                Sched->Generation + 1);

    Status = STATUS_NOT_SUPPORTED;
    if (DXGK_CB_FULL(Adapter, DxgkDdiResetFromTimeout) != NULL)
        Status = DXGK_CB_FULL(Adapter, DxgkDdiResetFromTimeout)(Adapter->MiniportDeviceContext);
    if (!NT_SUCCESS(Status))
        KeBugCheckEx(VIDEO_TDR_FAILURE, (ULONG_PTR)Adapter, 0, Status, 1);

    /* Nothing touches memory any more: let go of everything it was busy with. */
    KeAcquireSpinLock(&Sched->Lock, &OldIrql);
    InterlockedIncrement(&Sched->Generation);
    OnlyFault = Sched->ForceReset;
    InterlockedExchange(&Sched->SomethingLost, 1);
    Sched->ForceReset = FALSE;
    for (i = 0; i < Sched->NodeCount; ++i)
    {
        PDXGKRNL_NODE Node = &Sched->Nodes[i];

        while (!IsListEmpty(&Node->Running))
        {
            PDXGKRNL_DMA Dma = CONTAINING_RECORD(RemoveHeadList(&Node->Running), DXGKRNL_DMA, Entry);

            Node->Depth--;
            DxgkpFinishDma(Sched, Dma, STATUS_DEVICE_REMOVED);
        }
        Node->Faulted = 0;
        Node->NeedsReset = FALSE;
    }
    KeReleaseSpinLock(&Sched->Lock, OldIrql);

    if (DXGK_CB_FULL(Adapter, DxgkDdiRestartFromTimeout) != NULL)
        Status = DXGK_CB_FULL(Adapter, DxgkDdiRestartFromTimeout)(Adapter->MiniportDeviceContext);
    if (!NT_SUCCESS(Status))
        KeBugCheckEx(VIDEO_TDR_FAILURE, (ULONG_PTR)Adapter, 0, Status, 2);

    /* A program that touched a wrong address: the card itself is well. */
    if (OnlyFault)
        goto Done;

    /* The sixth time within a minute it's no use (TdrLimitCount, TdrLimitTime). */
    Now = KeQueryInterruptTime();
    i = Sched->Hangs++ % RTL_NUMBER_OF(Sched->ResetTimes);
    if (Sched->ResetTimes[i] != 0 && Now - Sched->ResetTimes[i] < 60ULL * 10000000ULL)
        KeBugCheckEx(VIDEO_TDR_FAILURE, (ULONG_PTR)Adapter, 0, STATUS_IO_TIMEOUT, 3);
    Sched->ResetTimes[i] = Now;

Done:
    ExReleaseResourceLite(&Sched->DdiGate);
    KeLeaveCriticalRegion();
    KeReleaseMutex(&Sched->SubmitMutex, FALSE);
    KeSetEvent(&Sched->Wake, IO_NO_INCREMENT, FALSE);
}

/* SUBMISSION *****************************************************************/

/* Jobs stay in our queues, what the GPU has already gets finished (or reset). */
NTSTATUS
DxgkSchedStopWork(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_SCHED Sched = Adapter->Sched;
    BOOLEAN Busy = TRUE;
    KIRQL OldIrql;
    ULONG i;

    if (Sched == NULL)
        return STATUS_SUCCESS;

    DxgkpLock(&Sched->SubmitMutex);
    while (Busy)
    {
        Busy = FALSE;
        KeAcquireSpinLock(&Sched->Lock, &OldIrql);
        for (i = 0; i < Sched->NodeCount; ++i)
            Busy |= !IsListEmpty(&Sched->Nodes[i].Running);
        KeReleaseSpinLock(&Sched->Lock, OldIrql);
        if (Busy)
        {
            DxgkpCheckTimeout(Sched);
            DxgkpNap(DXGK_TICK_1MS);
        }
    }
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&Sched->DdiGate, TRUE);
    return STATUS_SUCCESS;
}

VOID
DxgkSchedResumeWork(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_SCHED Sched = Adapter->Sched;

    if (Sched == NULL)
        return;
    ExReleaseResourceLite(&Sched->DdiGate);
    KeLeaveCriticalRegion();
    KeReleaseMutex(&Sched->SubmitMutex, FALSE);
}

/* Hands a buffer to the miniport. On failure the caller still owns it. */
static NTSTATUS
DxgkpSubmitDma(_In_ PDXGKRNL_SCHED Sched, _In_ PDXGKRNL_DMA Dma)
{
    PDXGKRNL_ADAPTER Adapter = Sched->Adapter;
    PDXGKRNL_NODE Node = &Sched->Nodes[Dma->Node];
    HANDLE hContext = Dma->Context != NULL ? Dma->Context->hMiniportContext : NULL;
    DXGKARG_SUBMITCOMMANDVIRTUAL Virtual;
    DXGKARG_SUBMITCOMMAND Submit;
    DXGKARG_PATCH Patch;
    NTSTATUS Status = STATUS_SUCCESS;
    KIRQL OldIrql;

    DxgkpLock(&Sched->SubmitMutex);
    DxgkSchedEnterDdi(Adapter);

    Dma->Fence = DxgkAllocateSubmissionFenceId(Adapter);

    if (Sched->Mmu != NULL)
    {
        if (Dma->Context == NULL)
            hContext = Sched->Mmu->Context->hMiniportContext;
    }
    else if (DXGK_CB_FULL(Adapter, DxgkDdiPatch) != NULL)
    {
        RtlZeroMemory(&Patch, sizeof(Patch));
        Patch.hContext = hContext;
        Patch.DmaBufferSegmentId = Dma->SegmentId;
        Patch.DmaBufferPhysicalAddress = Dma->Address;
        Patch.pDmaBuffer = Dma->Buffer;
        Patch.DmaBufferSize = Dma->Size;
        Patch.DmaBufferSubmissionEndOffset = Dma->Bytes;
        Patch.pDmaBufferPrivateData = Dma->PrivateData;
        Patch.DmaBufferPrivateDataSize = Dma->PrivateSize;
        Patch.DmaBufferPrivateDataSubmissionEndOffset = Dma->PrivateUsed;
        if (Dma->Context != NULL)
        {
            Patch.pAllocationList = Dma->List;
            Patch.AllocationListSize = Dma->Count;
            Patch.pPatchLocationList = Dma->Patches;
            Patch.PatchLocationListSize = Dma->PatchCount;
            Patch.PatchLocationListSubmissionLength = Dma->PatchCount;
        }
        Patch.SubmissionFenceId = Dma->Fence;
        Patch.Flags.Paging = Dma->Flags.Paging;
        Patch.Flags.Present = Dma->Flags.Present;

        Status = DXGK_CB_FULL(Adapter, DxgkDdiPatch)(Adapter->MiniportDeviceContext, &Patch);
        if (!NT_SUCCESS(Status))
        {
            DXGKRNL_ERR("DxgkpSubmitDma: Patch says 0x%08lx\n", Status);
            goto Done;
        }
    }

    RtlZeroMemory(&Submit, sizeof(Submit));
    Submit.hContext = hContext;
    Submit.DmaBufferSegmentId = Dma->SegmentId;
    Submit.DmaBufferPhysicalAddress = Dma->Address;
    Submit.DmaBufferSize = Dma->Size;
    Submit.DmaBufferSubmissionEndOffset = Dma->Bytes;
    Submit.pDmaBufferPrivateData = Dma->PrivateData;
    Submit.DmaBufferPrivateDataSize = Dma->PrivateSize;
    Submit.DmaBufferPrivateDataSubmissionEndOffset = Dma->PrivateUsed;
    Submit.SubmissionFenceId = Dma->Fence;
    Submit.VidPnSourceId = Dma->VidPnSourceId;
    Submit.Flags = Dma->Flags;
    Submit.NodeOrdinal = Dma->Node;

    RtlZeroMemory(&Virtual, sizeof(Virtual));
    Virtual.hContext = hContext;
    Virtual.DmaBufferVirtualAddress = Dma->VirtualAddress;
    Virtual.DmaBufferSize = Dma->Bytes;
    Virtual.pDmaBufferPrivateData = Dma->PrivateData;
    Virtual.DmaBufferPrivateDataSize = Dma->PrivateSize;
    Virtual.DmaBufferUmdPrivateDataSize = Dma->UserPrivate;
    Virtual.SubmissionFenceId = Dma->Fence;
    Virtual.VidPnSourceId = Dma->VidPnSourceId;
    Virtual.Flags = Dma->Flags;
    Virtual.NodeOrdinal = Dma->Node;

    /* It can be finished before the call is back, so it's on the list first. */
    KeAcquireSpinLock(&Sched->Lock, &OldIrql);
    Dma->Started = KeQueryInterruptTime();
    InsertTailList(&Node->Running, &Dma->Entry);
    Node->Depth++;
    KeReleaseSpinLockFromDpcLevel(&Sched->Lock);

    /* Only the virtual one may refuse: a program's commands nobody has looked at yet. */
    if (Sched->Mmu != NULL)
        Status = DXGK_CB_FULL(Adapter, DxgkDdiSubmitCommandVirtual)(Adapter->MiniportDeviceContext, &Virtual);
    else
        Status = DXGK_CB_FULL(Adapter, DxgkDdiSubmitCommand)(Adapter->MiniportDeviceContext, &Submit);
    if (!NT_SUCCESS(Status))
    {
        DXGKRNL_ERR("DxgkpSubmitDma: SubmitCommand says 0x%08lx\n", Status);
        KeAcquireSpinLockAtDpcLevel(&Sched->Lock);
        RemoveEntryList(&Dma->Entry);
        Node->Depth--;
        KeReleaseSpinLockFromDpcLevel(&Sched->Lock);
    }
    KeLowerIrql(OldIrql);

Done:
    DxgkSchedLeaveDdi(Adapter);
    KeReleaseMutex(&Sched->SubmitMutex, FALSE);
    return Status;
}

/* Sends off what the paging buffer holds and waits until it's done. */
NTSTATUS
DxgkSchedPagingFlush(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_SCHED Sched = Adapter->Sched;
    PDXGKRNL_DMA Dma = Sched->Paging;
    LARGE_INTEGER Interval;
    NTSTATUS Status;

    /* Some operations need no GPU at all, then nothing was written. */
    if (Dma->Bytes == 0)
    {
        Dma->PrivateUsed = 0;
        return STATUS_SUCCESS;
    }

    if (Dma->PrivateUsed == 0)
        Dma->PrivateUsed = Dma->PrivateSize;
    Dma->Flags.Value = 0;
    Dma->Flags.Paging = 1;
    Dma->Node = Sched->PagingNode;
    KeClearEvent(&Dma->Done);
    Status = DxgkpSubmitDma(Sched, Dma);
    if (NT_SUCCESS(Status))
    {
        Interval.QuadPart = DXGK_TICK_100MS;
        while (KeWaitForSingleObject(&Dma->Done, Executive, KernelMode, FALSE, &Interval) == STATUS_TIMEOUT)
            DxgkpCheckTimeout(Sched);
        Status = Dma->Status;
    }
    Dma->Bytes = 0;
    Dma->PrivateUsed = 0;
    return Status;
}

VOID
DxgkSchedPagingDiscard(_In_ PDXGKRNL_ADAPTER Adapter)
{
    Adapter->Sched->Paging->Bytes = 0;
    Adapter->Sched->Paging->PrivateUsed = 0;
}

/* Writes one more operation into the paging buffer. */
NTSTATUS
DxgkSchedPagingAdd(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _Inout_ DXGKARG_BUILDPAGINGBUFFER *Arguments)
{
    PDXGKRNL_SCHED Sched = Adapter->Sched;
    PDXGKRNL_DMA Dma = Sched->Paging;
    BOOLEAN WasBusy = FALSE;
    ULONG_PTR Bytes, Private;
    NTSTATUS Status, Flushed;
    ULONG Offset;

    Arguments->MultipassOffset = 0;
    for (;;)
    {
        Offset = Arguments->MultipassOffset;
        Arguments->pDmaBuffer = (PUCHAR)Dma->Buffer + Dma->Bytes;
        Arguments->DmaSize = Dma->Size - Dma->Bytes;
        Arguments->pDmaBufferPrivateData = (PUCHAR)Dma->PrivateData + Dma->PrivateUsed;
        Arguments->DmaBufferPrivateDataSize = Dma->PrivateSize - Dma->PrivateUsed;
        if (Sched->Mmu != NULL)
        {
            Arguments->hSystemContext = Sched->Mmu->Context != NULL ? Sched->Mmu->Context->hMiniportContext : NULL;
            Arguments->DmaBufferGpuVirtualAddress = Dma->VirtualAddress;
            Arguments->DmaBufferWriteOffset = Dma->Bytes;
        }

        DxgkSchedEnterDdi(Adapter);
        Status = DXGK_CB_FULL(Adapter, DxgkDdiBuildPagingBuffer)(Adapter->MiniportDeviceContext, Arguments);
        DxgkSchedLeaveDdi(Adapter);

        if (Status == STATUS_GRAPHICS_ALLOCATION_BUSY && !WasBusy)
        {
            /* The miniport wants to do it with the GPU's hands off. */
            WasBusy = TRUE;
            Flushed = DxgkSchedPagingFlush(Adapter);
            if (!NT_SUCCESS(Flushed))
                return Flushed;
            DxgkSchedWaitAll(Adapter);
            if (Arguments->Operation == DXGK_OPERATION_TRANSFER)
                Arguments->Transfer.Flags.AllocationIsIdle = 1;
            continue;
        }
        if (!NT_SUCCESS(Status) && Status != STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER)
            return Status;

        Bytes = (ULONG_PTR)Arguments->pDmaBuffer - (ULONG_PTR)Dma->Buffer;
        Private = (ULONG_PTR)Arguments->pDmaBufferPrivateData - (ULONG_PTR)Dma->PrivateData;
        if (Bytes > Dma->Size)
        {
            DxgkSchedPagingDiscard(Adapter);
            return STATUS_BUFFER_OVERFLOW;
        }
        Dma->Bytes = (ULONG)Bytes;
        Dma->PrivateUsed = Private > Dma->PrivateSize ? Dma->PrivateSize : (ULONG)Private;

        if (Status != STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER)
            return Status;

        /* Full: on with the rest of the operation in an empty one. */
        if (Dma->Bytes == 0 && Arguments->MultipassOffset == Offset)
        {
            DXGKRNL_ERR("DxgkSchedPagingAdd: operation %d gets nowhere with %lu bytes\n",
                        Arguments->Operation, Dma->Size);
            return Status;
        }
        Flushed = DxgkSchedPagingFlush(Adapter);
        if (!NT_SUCCESS(Flushed))
            return Flushed;
    }
}

NTSTATUS
DxgkSchedPaging(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _Inout_ DXGKARG_BUILDPAGINGBUFFER *Arguments)
{
    NTSTATUS Status;

    if (DXGK_CB_FULL(Adapter, DxgkDdiBuildPagingBuffer) == NULL)
        return STATUS_NOT_SUPPORTED;
    if (Adapter->Sched == NULL)
        return DXGK_CB_FULL(Adapter, DxgkDdiBuildPagingBuffer)(Adapter->MiniportDeviceContext, Arguments);

    DxgkSchedLockMemory(Adapter);
    Status = DxgkSchedPagingAdd(Adapter, Arguments);
    if (NT_SUCCESS(Status))
        Status = DxgkSchedPagingFlush(Adapter);
    DxgkSchedUnlockMemory(Adapter);

    if (!NT_SUCCESS(Status))
        DXGKRNL_WARN("DxgkSchedPaging: operation %d: 0x%08lx\n", Arguments->Operation, Status);
    return Status;
}

/* THE THREAD *****************************************************************/

/* The next buffer to submit, already off its context's queue. */
static PDXGKRNL_DMA
DxgkpPickDma(_In_ PDXGKRNL_SCHED Sched)
{
    PDXGKRNL_CONTEXT Best = NULL;
    PDXGKRNL_DMA Dma = NULL;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Sched->Lock, &OldIrql);
    for (Entry = Sched->Contexts.Flink; Entry != &Sched->Contexts; Entry = Entry->Flink)
    {
        PDXGKRNL_CONTEXT Context = CONTAINING_RECORD(Entry, DXGKRNL_CONTEXT, SchedEntry);

        if (IsListEmpty(&Context->Queue) ||
            CONTAINING_RECORD(Context->Queue.Flink, DXGKRNL_DMA, Entry)->Sync != NULL)
        {
            continue;
        }
        /* Lost contexts only need their queue emptied, that's always possible. */
        if (!Context->Lost && Sched->Nodes[Context->Node].Depth >= DXGK_SCHED_DEPTH)
            continue;
        if (Best == NULL || Context->SchedulingPriority > Best->SchedulingPriority)
            Best = Context;
    }
    if (Best != NULL)
    {
        Dma = CONTAINING_RECORD(RemoveHeadList(&Best->Queue), DXGKRNL_DMA, Entry);
        Dma->Sent = TRUE;
        Best->Sent++;
        /* To the back of the row: contexts of the same priority take turns. */
        RemoveEntryList(&Best->SchedEntry);
        InsertTailList(&Sched->Contexts, &Best->SchedEntry);
    }
    KeReleaseSpinLock(&Sched->Lock, OldIrql);
    return Dma;
}

static VOID
DxgkpCancelDma(_In_ PDXGKRNL_SCHED Sched, _In_ PDXGKRNL_DMA Dma)
{
    PDXGKRNL_ADAPTER Adapter = Sched->Adapter;
    DXGKARG_CANCELCOMMAND Cancel;

    if (!Sched->CancelCommandAware ||
        Adapter->MiniportContext->InitData.s.Version < DXGKDDI_INTERFACE_VERSION_WIN8 ||
        DXGK_CB_FULL(Adapter, DxgkDdiCancelCommand) == NULL)
    {
        return;
    }

    RtlZeroMemory(&Cancel, sizeof(Cancel));
    Cancel.hContext = Dma->Context->hMiniportContext;
    Cancel.pDmaBuffer = Dma->Buffer;
    Cancel.DmaBufferSize = Dma->Size;
    Cancel.DmaBufferSubmissionEndOffset = Dma->Bytes;
    Cancel.pDmaBufferPrivateData = Dma->PrivateData;
    Cancel.DmaBufferPrivateDataSize = Dma->PrivateSize;
    Cancel.DmaBufferPrivateDataSubmissionEndOffset = Dma->PrivateUsed;
    Cancel.pAllocationList = Dma->List;
    Cancel.AllocationListSize = Dma->Count;
    Cancel.pPatchLocationList = Dma->Patches;
    Cancel.PatchLocationListSize = Dma->PatchCount;
    Cancel.PatchLocationListSubmissionLength = Dma->PatchCount;

    DxgkSchedEnterDdi(Adapter);
    DXGK_CB_FULL(Adapter, DxgkDdiCancelCommand)(Adapter->MiniportDeviceContext, &Cancel);
    DxgkSchedLeaveDdi(Adapter);
}

/* Brings everything a buffer uses into place and notes where that is. */
static NTSTATUS
DxgkpPageInDma(_In_ PDXGKRNL_SCHED Sched, _In_ PDXGKRNL_DMA Dma)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Attempt;
    UINT i;

    DxgkpLock(&Sched->MemoryMutex);

    /* All of them first, so that none is thrown out to make room for another. */
    for (i = 0; i < Dma->Count; ++i)
    {
        if (Dma->Allocations[i] != NULL)
            InterlockedIncrement(&Dma->Allocations[i]->Pins);
    }
    Dma->Pinned = TRUE;

    for (Attempt = 0; Attempt < 2; ++Attempt)
    {
        for (i = 0; i < Dma->Count; ++i)
        {
            if (Dma->Allocations[i] == NULL)
                continue;
            Status = DxgkVidMmPageIn(Sched->Adapter, Dma->Allocations[i]);
            if (!NT_SUCCESS(Status))
                break;
            if (Dma->Mapped)
                continue;
            Dma->List[i].SegmentId = Dma->Allocations[i]->SegmentId;
            Dma->List[i].PhysicalAddress = Dma->Allocations[i]->PhysicalAddress;
        }
        if (Status != STATUS_GRAPHICS_NO_VIDEO_MEMORY)
            break;
        /* What the running jobs use can go as soon as they are done. */
        DxgkSchedWaitAll(Sched->Adapter);
    }

    KeReleaseMutex(&Sched->MemoryMutex, FALSE);
    return Status;
}

/* TRUE if the context can't be used any more; after a reset, all of them. */
static BOOLEAN
DxgkpIsContextLost(_In_ PDXGKRNL_CONTEXT Context)
{
    PDXGKRNL_SCHED Sched = Context->Device->Adapter->Sched;

    if (Context == Sched->DesktopContext)
    {
        /* Ours just goes on: whatever was lost gets drawn again. */
        Context->Generation = Sched->Generation;
        Context->Lost = FALSE;
        return FALSE;
    }
    if (Context->Generation != Sched->Generation && !Context->Lost)
    {
        Context->Lost = TRUE;
        Context->LostStatus = STATUS_DEVICE_REMOVED;
    }
    return Context->Lost;
}

/* Lock held. */
static VOID
DxgkpFinishSync(_In_ PDXGKRNL_CONTEXT Context, _In_ PDXGKRNL_DMA Dma)
{
    ExFreePoolWithTag(Dma, TAG_DXGK_SCHED);
    Context->Syncs--;
    Context->Finished++;
    if (--Context->Pending == 0)
        KeSetEvent(&Context->Idle, IO_NO_INCREMENT, FALSE);
}

/* The next wait or signal whose turn has come. *Wait: it's a wait, still in the queue. */
static PDXGKRNL_DMA
DxgkpPickSync(_In_ PDXGKRNL_SCHED Sched, _Out_ PBOOLEAN Wait)
{
    PLIST_ENTRY Entry;

    *Wait = FALSE;
    for (Entry = Sched->Contexts.Flink; Entry != &Sched->Contexts; Entry = Entry->Flink)
    {
        PDXGKRNL_CONTEXT Context = CONTAINING_RECORD(Entry, DXGKRNL_CONTEXT, SchedEntry);
        PDXGKRNL_DMA Dma;

        if (!IsListEmpty(&Context->Signals))
        {
            Dma = CONTAINING_RECORD(Context->Signals.Flink, DXGKRNL_DMA, Entry);
            if ((LONG)(Context->Done - Dma->Mark) >= 0)
            {
                RemoveEntryList(&Dma->Entry);
                return Dma;
            }
        }
        while (!IsListEmpty(&Context->Queue))
        {
            Dma = CONTAINING_RECORD(Context->Queue.Flink, DXGKRNL_DMA, Entry);
            if (Dma->Sync == NULL)
                break;
            if (!Dma->Sync->Signal)
            {
                if (Context->Blocked && Context->BlockedAt == Sched->Round && !Context->Lost)
                    break;
                *Wait = TRUE;
                return Dma;
            }
            RemoveEntryList(&Dma->Entry);
            if (Dma->Sync->AtSubmission || (Context->Done == Context->Sent && IsListEmpty(&Context->Signals)))
                return Dma;
            /* The jobs before it are on the card. The ones behind it needn't wait for that. */
            Dma->Mark = Context->Sent;
            InsertTailList(&Context->Signals, &Dma->Entry);
        }
    }
    return NULL;
}

/* Carries out waits and signals as far as it goes. TRUE if there were any. */
static BOOLEAN
DxgkpRunSyncs(_In_ PDXGKRNL_SCHED Sched)
{
    PDXGKRNL_CONTEXT Context;
    PDXGKRNL_DMA Dma;
    BOOLEAN Any = FALSE, Wait, Over;
    KIRQL OldIrql;

    /* Only this thread takes something out of the queues, and a context stays as
     * long as there's something in its own. So nothing goes while the lock is free. */
    KeAcquireSpinLock(&Sched->Lock, &OldIrql);
    Sched->Round++;
    while ((Dma = DxgkpPickSync(Sched, &Wait)) != NULL)
    {
        Context = Dma->Context;
        Over = TRUE;
        if (Wait && !Context->Lost)
        {
            KeReleaseSpinLock(&Sched->Lock, OldIrql);
            Over = DxgkSyncTryWait(Dma->Sync);
            KeAcquireSpinLock(&Sched->Lock, &OldIrql);
        }
        else
        {
            KeReleaseSpinLock(&Sched->Lock, OldIrql);
            DxgkSyncReached(Dma->Sync);
            KeAcquireSpinLock(&Sched->Lock, &OldIrql);
            /* Somebody may have waited for that. */
            if (!Wait)
                Sched->Round++;
        }
        if (!Over)
        {
            Context->Blocked = TRUE;
            Context->BlockedAt = Sched->Round;
            continue;
        }
        if (Wait)
        {
            RemoveEntryList(&Dma->Entry);
            Context->Blocked = FALSE;
        }
        DxgkpFinishSync(Context, Dma);
        Any = TRUE;
    }
    KeReleaseSpinLock(&Sched->Lock, OldIrql);
    return Any;
}

/* The fences of devices that lost their jobs. */
static VOID
DxgkpTellLost(_In_ PDXGKRNL_SCHED Sched)
{
    D3DKMT_HANDLE Devices[32];
    PLIST_ENTRY Entry;
    ULONG Count = 0;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Sched->Lock, &OldIrql);
    for (Entry = Sched->Contexts.Flink; Entry != &Sched->Contexts; Entry = Entry->Flink)
    {
        PDXGKRNL_CONTEXT Context = CONTAINING_RECORD(Entry, DXGKRNL_CONTEXT, SchedEntry);

        if (Context == Sched->DesktopContext || Context->ToldLost ||
            (!Context->Lost && Context->Generation == Sched->Generation))
        {
            continue;
        }
        if (Count == RTL_NUMBER_OF(Devices))
        {
            InterlockedExchange(&Sched->SomethingLost, 1);
            KeSetEvent(&Sched->Wake, IO_NO_INCREMENT, FALSE);
            break;
        }
        /* From now on it's lost for good, its waits, too. */
        if (!Context->Lost)
        {
            Context->Lost = TRUE;
            Context->LostStatus = STATUS_DEVICE_REMOVED;
        }
        Context->ToldLost = TRUE;
        Devices[Count++] = Context->Device->Handle;
    }
    KeReleaseSpinLock(&Sched->Lock, OldIrql);
    while (Count-- != 0)
        DxgkSyncDeviceLost(Devices[Count]);
}

/* A fence changed: waits in the queues may be over. */
VOID
DxgkSchedKick(_In_ PDXGKRNL_ADAPTER Adapter)
{
    if (Adapter->Sched != NULL)
        KeSetEvent(&Adapter->Sched->Wake, IO_NO_INCREMENT, FALSE);
}

/* Puts a wait or a signal behind what the contexts have to do. On success it takes the job. */
NTSTATUS
DxgkSchedQueueSync(
    _In_reads_(Count) PDXGKRNL_CONTEXT *Contexts,
    _In_ UINT Count,
    _In_ PDXGKRNL_SYNC_JOB Job)
{
    PDXGKRNL_SCHED Sched = Contexts[0]->Device->Adapter->Sched;
    PDXGKRNL_DMA Dma[D3DDDI_MAX_BROADCAST_CONTEXT + 1];
    NTSTATUS Status = STATUS_SUCCESS;
    KIRQL OldIrql;
    UINT i;

    if (Count > RTL_NUMBER_OF(Dma))
        return STATUS_INVALID_PARAMETER;
    for (i = 0; i < Count; ++i)
    {
        if (!Contexts[i]->Scheduled)
            return STATUS_NOT_SUPPORTED;
        if (DxgkpIsContextLost(Contexts[i]))
            return STATUS_DEVICE_REMOVED;
    }
    for (i = 0; i < Count; ++i)
    {
        Dma[i] = DxgkpAllocateZeroed(sizeof(*Dma[i]));
        if (Dma[i] == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        Dma[i]->Context = Contexts[i];
        Dma[i]->Sync = Job;
    }
    if (NT_SUCCESS(Status))
    {
        Job->RefCount = (LONG)Count;
        /* In all of the queues at once, so that two of these can't block each other. */
        KeAcquireSpinLock(&Sched->Lock, &OldIrql);
        for (i = 0; i < Count; ++i)
        {
            if (Contexts[i]->Syncs >= DXGK_SCHED_CONTEXT_SYNCS)
                Status = STATUS_INSUFFICIENT_RESOURCES;
        }
        for (i = 0; i < Count && NT_SUCCESS(Status); ++i)
        {
            InsertTailList(&Contexts[i]->Queue, &Dma[i]->Entry);
            Contexts[i]->Syncs++;
            Contexts[i]->Pending++;
            Contexts[i]->Queued++;
            KeClearEvent(&Contexts[i]->Idle);
        }
        KeReleaseSpinLock(&Sched->Lock, OldIrql);
        i = Count;
    }
    if (!NT_SUCCESS(Status))
    {
        while (i-- != 0)
            ExFreePoolWithTag(Dma[i], TAG_DXGK_SCHED);
        return Status;
    }
    KeSetEvent(&Sched->Wake, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

static VOID
NTAPI
DxgkpSchedThread(_In_ PVOID Parameter)
{
    PDXGKRNL_SCHED Sched = Parameter;
    LARGE_INTEGER Interval;
    PDXGKRNL_DMA Dma;
    NTSTATUS Status;
    KIRQL OldIrql;

    /* The desktop and every game wait for this thread. */
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);

    while (!Sched->Stop)
    {
        BOOLEAN Busy = FALSE;
        ULONG i;

        for (i = 0; i < Sched->NodeCount; ++i)
            Busy |= (Sched->Nodes[i].Depth != 0 || Sched->Nodes[i].NeedsReset);
        Interval.QuadPart = DXGK_TICK_100MS;
        KeWaitForSingleObject(&Sched->Wake, Executive, KernelMode, FALSE, Busy ? &Interval : NULL);

        DxgkpCheckTimeout(Sched);
        if (InterlockedExchange(&Sched->SomethingLost, 0) != 0)
            DxgkpTellLost(Sched);

        /* What the card has done may be what somebody waits for. */
        DxgkpRunSyncs(Sched);
        DxgkSyncCheck();

        while ((Dma = DxgkpPickDma(Sched)) != NULL || DxgkpRunSyncs(Sched))
        {
            if (Dma == NULL)
            {
                DxgkSyncCheck();
                continue;
            }
            if (Dma->Context->Lost)
                Status = Dma->Context->LostStatus;
            else if (Dma->Context->Virtual && !Dma->Mapped)
                Status = Dma->Context->Generation == Sched->Generation ? STATUS_SUCCESS : STATUS_DEVICE_REMOVED;
            else
                Status = DxgkpPageInDma(Sched, Dma);
            if (NT_SUCCESS(Status))
                Status = DxgkpSubmitDma(Sched, Dma);
            if (!NT_SUCCESS(Status))
            {
                DXGKRNL_WARN("DxgkpSchedThread: job of context %p dropped: 0x%08lx\n",
                             Dma->Context, Status);
                DxgkpCancelDma(Sched, Dma);
                KeAcquireSpinLock(&Sched->Lock, &OldIrql);
                DxgkpFinishDma(Sched, Dma, Status);
                KeReleaseSpinLock(&Sched->Lock, OldIrql);
            }
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* WAITING ********************************************************************/

/* Lock held. Its next job is behind a wait that isn't over, and the card has none of it. */
static BOOLEAN
DxgkpStandsStill(_In_ PDXGKRNL_CONTEXT Context)
{
    return Context->Blocked && Context->Sent == Context->Done;
}

VOID
DxgkSchedWaitContext(_In_ PDXGKRNL_CONTEXT Context)
{
    LARGE_INTEGER Interval = { .QuadPart = DXGK_TICK_100MS };
    KIRQL OldIrql;

    if (!Context->Scheduled)
        return;

    while (KeWaitForSingleObject(&Context->Idle, Executive, KernelMode, FALSE, &Interval) == STATUS_TIMEOUT)
    {
        /* It may stand at a wait that only the program itself could end. */
        if (Context->Blocked && PsIsThreadTerminating(PsGetCurrentThread()))
            return;
    }
    /* The one who set it is out of the context once the lock is free. */
    KeAcquireSpinLock(&Context->Device->Adapter->Sched->Lock, &OldIrql);
    KeReleaseSpinLock(&Context->Device->Adapter->Sched->Lock, OldIrql);
}

VOID
DxgkSchedWaitDevice(_In_ PDXGKRNL_DEVICE Device)
{
    PDXGKRNL_SCHED Sched = Device->Adapter->Sched;
    PLIST_ENTRY Entry;
    BOOLEAN Busy;
    KIRQL OldIrql;

    while (Sched != NULL)
    {
        Busy = FALSE;
        KeAcquireSpinLock(&Sched->Lock, &OldIrql);
        for (Entry = Sched->Contexts.Flink; Entry != &Sched->Contexts; Entry = Entry->Flink)
        {
            PDXGKRNL_CONTEXT Context = CONTAINING_RECORD(Entry, DXGKRNL_CONTEXT, SchedEntry);

            Busy |= (Context->Device == Device && Context->Pending != 0 && !DxgkpStandsStill(Context));
        }
        KeReleaseSpinLock(&Sched->Lock, OldIrql);
        if (!Busy)
            break;
        DxgkpNap(DXGK_TICK_1MS);
    }
}

VOID
DxgkSchedWaitAllocation(_In_ PDXGKVMM_ALLOCATION Allocation)
{
    while (Allocation->Jobs != 0)
        DxgkpNap(DXGK_TICK_1MS);
}

/* Until the hardware is empty. Jobs in the queues don't count. */
VOID
DxgkSchedWaitAll(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_SCHED Sched = Adapter->Sched;
    ULONG i;

    if (Sched == NULL)
        return;

    for (i = 0; i < Sched->NodeCount; ++i)
    {
        while (Sched->Nodes[i].Depth != 0)
        {
            DxgkpNap(DXGK_TICK_1MS);
            DxgkpCheckTimeout(Sched);
        }
    }
}

VOID
DxgkSchedWaitProcess(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_opt_ PEPROCESS Process)
{
    PDXGKRNL_SCHED Sched = Adapter->Sched;
    BOOLEAN First = TRUE, Busy = TRUE;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    while (Busy)
    {
        Busy = FALSE;
        KeAcquireSpinLock(&Sched->Lock, &OldIrql);
        for (Entry = Sched->Contexts.Flink; Entry != &Sched->Contexts; Entry = Entry->Flink)
        {
            PDXGKRNL_CONTEXT Context = CONTAINING_RECORD(Entry, DXGKRNL_CONTEXT, SchedEntry);

            if (Process != NULL && Context->Device->Process != Process)
                continue;
            /* What comes later doesn't count. Two waiters at once: the later mark holds. */
            if (First)
                Context->WaitMark = Context->Queued;
            Busy |= ((LONG)(Context->Finished - Context->WaitMark) < 0 && !DxgkpStandsStill(Context));
        }
        KeReleaseSpinLock(&Sched->Lock, OldIrql);
        First = FALSE;
        if (Busy)
            DxgkpNap(DXGK_TICK_1MS);
    }
}

/* CONTEXTS *******************************************************************/

static NTSTATUS
DxgkpAllocateUserBuffers(_In_ PDXGKRNL_CONTEXT Context)
{
    SIZE_T Lists = ROUND_TO_PAGES(Context->Info.AllocationListSize * sizeof(D3DDDI_ALLOCATIONLIST));
    SIZE_T Patches = ROUND_TO_PAGES(Context->Info.PatchLocationListSize * sizeof(D3DDDI_PATCHLOCATIONLIST));
    SIZE_T Commands = ROUND_TO_PAGES(Context->Info.DmaBufferSize);
    SIZE_T Size = Commands + Lists + Patches;
    PVOID Base = NULL;
    NTSTATUS Status;

    if (PsGetCurrentProcess() == PsInitialSystemProcess || Size == 0)
        return STATUS_SUCCESS;

    Status = ZwAllocateVirtualMemory(NtCurrentProcess(), &Base, 0, &Size, MEM_COMMIT, PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
        return Status;

    ObReferenceObject(PsGetCurrentProcess());
    Context->UserProcess = PsGetCurrentProcess();
    Context->UserCommands = Base;
    Context->UserAllocations = (PVOID)((PUCHAR)Base + Commands);
    Context->UserPatches = (PVOID)((PUCHAR)Base + Commands + Lists);
    return STATUS_SUCCESS;
}

static VOID
DxgkpFreeUserBuffers(_In_ PDXGKRNL_CONTEXT Context)
{
    PVOID Base = Context->UserCommands;
    KAPC_STATE ApcState;
    SIZE_T Size = 0;

    if (Context->UserProcess == NULL)
        return;

    /* In a process that ended the memory is gone already; then this just fails. */
    KeStackAttachProcess((PKPROCESS)Context->UserProcess, &ApcState);
    ZwFreeVirtualMemory(NtCurrentProcess(), &Base, &Size, MEM_RELEASE);
    KeUnstackDetachProcess(&ApcState);

    ObDereferenceObject(Context->UserProcess);
    Context->UserProcess = NULL;
    Context->UserCommands = NULL;
}

NTSTATUS
DxgkSchedAttachContext(
    _In_ PDXGKRNL_CONTEXT Context,
    _In_ const DXGK_CONTEXTINFO *Info)
{
    PDXGKRNL_SCHED Sched = Context->Device->Adapter->Sched;
    NTSTATUS Status;

    if (Sched == NULL)
        return STATUS_SUCCESS;

    Context->Info = *Info;
    if ((Context->Info.DmaBufferSize == 0 && (!Context->Virtual || Context->Device->Process == NULL) &&
         Context->Device != (Sched->Mmu != NULL ? Sched->Mmu->Device : NULL)) ||
        Context->Info.DmaBufferPrivateDataSize > 1024 * 1024 ||
        Context->Info.DmaBufferSize > 64 * 1024 * 1024 ||
        Context->Info.AllocationListSize > 0x10000 ||
        Context->Info.PatchLocationListSize > 0x100000)
    {
        DXGKRNL_ERR("DxgkSchedAttachContext: impossible sizes %u, %u, %u\n",
                    Info->DmaBufferSize, Info->AllocationListSize, Info->PatchLocationListSize);
        return STATUS_INVALID_PARAMETER;
    }

    KeInitializeMutex(&Context->RenderMutex, 0);
    KeInitializeEvent(&Context->Idle, NotificationEvent, TRUE);
    KeInitializeEvent(&Context->DmaFreed, SynchronizationEvent, FALSE);
    InitializeListHead(&Context->Queue);
    InitializeListHead(&Context->Signals);
    InitializeListHead(&Context->FreeDmas);
    Context->Node = Context->NodeOrdinal < Sched->NodeCount ? Context->NodeOrdinal : 0;
    Context->Generation = Sched->Generation;

    /* With virtual addresses the program keeps its commands in its own allocations. */
    if (!Context->Virtual)
    {
        Status = DxgkpAllocateUserBuffers(Context);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    ExInterlockedInsertTailList(&Sched->Contexts, &Context->SchedEntry, &Sched->Lock);
    Context->Scheduled = TRUE;
    return STATUS_SUCCESS;
}

/* Waits for the context's jobs and takes it out of the row. */
VOID
DxgkSchedDetachContext(_In_ PDXGKRNL_CONTEXT Context)
{
    PDXGKRNL_SCHED Sched = Context->Device->Adapter->Sched;
    LARGE_INTEGER Interval = { .QuadPart = DXGK_TICK_100MS };
    ULONG Tries;
    KIRQL OldIrql;

    if (!Context->Scheduled)
        return;

    /* A wait that may never end doesn't keep it: two seconds, a program that ended gets none. */
    for (Tries = 0;
         KeWaitForSingleObject(&Context->Idle, Executive, KernelMode, FALSE, &Interval) == STATUS_TIMEOUT;
         ++Tries)
    {
        KeAcquireSpinLock(&Sched->Lock, &OldIrql);
        if (Context->Blocked && !Context->Lost &&
            (Tries >= 20 || PsIsThreadTerminating(PsGetCurrentThread())))
        {
            Context->Lost = TRUE;
            Context->LostStatus = STATUS_CANCELLED;
            KeSetEvent(&Sched->Wake, IO_NO_INCREMENT, FALSE);
        }
        KeReleaseSpinLock(&Sched->Lock, OldIrql);
    }

    /* The one who set it is out of the context once the lock is free. */
    KeAcquireSpinLock(&Sched->Lock, &OldIrql);
    RemoveEntryList(&Context->SchedEntry);
    KeReleaseSpinLock(&Sched->Lock, OldIrql);
    Context->Scheduled = FALSE;

    while (!IsListEmpty(&Context->FreeDmas))
        DxgkpFreeDma(Sched, CONTAINING_RECORD(RemoveHeadList(&Context->FreeDmas), DXGKRNL_DMA, Entry));

    DxgkpFreeUserBuffers(Context);
}

/* For our own drawing on a card with page tables: a buffer the GDI process can see. */
static PDXGKRNL_DMA
DxgkpAllocateKernelDma(_In_ PDXGKRNL_CONTEXT Context)
{
    PDXGKRNL_SCHED Sched = Context->Device->Adapter->Sched;
    PDXGKRNL_DMA Dma;
    UINT64 Address;

    Dma = DxgkpAllocateDma(Sched,
                           Context->Info.DmaBufferSize,
                           0,
                           Context->Info.DmaBufferPrivateDataSize,
                           max(Context->Info.AllocationListSize, DXGK_PRESENT_DESTINATION_INDEX + 1),
                           max(Context->Info.PatchLocationListSize, 1));
    if (Dma == NULL)
        return NULL;
    if (!NT_SUCCESS(DxgkMmuMapKernelBuffer(Sched->Adapter, Dma->Address, Dma->Size, &Address)))
    {
        DxgkpFreeDma(Sched, Dma);
        return NULL;
    }
    Dma->VirtualAddress = Address;
    Dma->Mapped = TRUE;
    return Dma;
}

static PDXGKRNL_DMA
DxgkpGetDma(_In_ PDXGKRNL_CONTEXT Context)
{
    PDXGKRNL_SCHED Sched = Context->Device->Adapter->Sched;
    LARGE_INTEGER Interval = { .QuadPart = DXGK_TICK_100MS };
    PDXGKRNL_DMA Dma = NULL;
    KIRQL OldIrql;

    for (;;)
    {
        KeAcquireSpinLock(&Sched->Lock, &OldIrql);
        if (!IsListEmpty(&Context->FreeDmas))
            Dma = CONTAINING_RECORD(RemoveHeadList(&Context->FreeDmas), DXGKRNL_DMA, Entry);
        KeReleaseSpinLock(&Sched->Lock, OldIrql);
        if (Dma != NULL)
            break;

        if (Context->DmaCount < (Context->Virtual && Context->Device->Process != NULL ? DXGK_SCHED_CONTEXT_RECORDS : DXGK_SCHED_CONTEXT_DMAS))
        {
            if (Context->Virtual && Context->Device->Process == NULL)
                Dma = DxgkpAllocateKernelDma(Context);
            else if (Context->Virtual)
                Dma = DxgkpAllocateDma(Sched, 0, 0, Context->Info.DmaBufferPrivateDataSize, 0, 0);
            else
                Dma = DxgkpAllocateDma(Sched,
                                       Context->Info.DmaBufferSize,
                                       Context->Info.DmaBufferSegmentSet,
                                       Context->Info.DmaBufferPrivateDataSize,
                                       max(Context->Info.AllocationListSize, DXGK_PRESENT_DESTINATION_INDEX + 1),
                                       max(Context->Info.PatchLocationListSize, 1));
            if (Dma != NULL)
            {
                Dma->Context = Context;
                Dma->Node = Context->Node;
                Context->DmaCount++;
                break;
            }
            if (Context->DmaCount == 0)
                return NULL;
        }
        /* All of them may be behind a wait only this program can end. */
        if (KeWaitForSingleObject(&Context->DmaFreed, Executive, KernelMode, FALSE, &Interval) == STATUS_TIMEOUT &&
            PsIsThreadTerminating(PsGetCurrentThread()))
        {
            return NULL;
        }
    }

    Dma->Count = 0;
    Dma->PatchCount = 0;
    Dma->Bytes = 0;
    Dma->PrivateUsed = 0;
    Dma->Flags.Value = 0;
    Dma->VidPnSourceId = 0;
    return Dma;
}

static VOID
DxgkpReturnDma(_In_ PDXGKRNL_CONTEXT Context, _In_ PDXGKRNL_DMA Dma)
{
    ExInterlockedInsertHeadList(&Context->FreeDmas, &Dma->Entry, &Context->Device->Adapter->Sched->Lock);
}

/* The buffer takes its own hold on each allocation until it's finished. */
static VOID
DxgkpQueueDma(
    _In_ PDXGKRNL_CONTEXT Context,
    _In_ PDXGKRNL_DMA Dma,
    _In_reads_(Count) PDXGKVMM_ALLOCATION *Allocations,
    _In_ UINT Count)
{
    PDXGKRNL_SCHED Sched = Context->Device->Adapter->Sched;
    KIRQL OldIrql;
    UINT i;

    for (i = 0; i < Count; ++i)
    {
        Dma->Allocations[i] = Allocations[i];
        if (Allocations[i] != NULL)
            InterlockedIncrement(&Allocations[i]->Jobs);
    }
    Dma->Count = Count;

    KeAcquireSpinLock(&Sched->Lock, &OldIrql);
    InsertTailList(&Context->Queue, &Dma->Entry);
    Context->Pending++;
    Context->Queued++;
    KeClearEvent(&Context->Idle);
    KeReleaseSpinLock(&Sched->Lock, OldIrql);
    KeSetEvent(&Sched->Wake, IO_NO_INCREMENT, FALSE);
}

/* Fills the list with handles and the places last known. */
static VOID
DxgkpFillList(
    _In_ PDXGKRNL_DMA Dma,
    _In_reads_(Count) PDXGKVMM_ALLOCATION *Allocations,
    _In_reads_(Count) const DXGK_ALLOCATIONLIST *Template,
    _In_ UINT Count)
{
    UINT i;

    for (i = 0; i < Count; ++i)
    {
        Dma->List[i] = Template[i];
        /* With virtual addresses the template has them already, and they stay. */
        if (Allocations[i] != NULL && Allocations[i]->Resident && !Dma->Mapped)
        {
            Dma->List[i].SegmentId = Allocations[i]->SegmentId;
            Dma->List[i].PhysicalAddress = Allocations[i]->PhysicalAddress;
        }
    }
}

/* How far the miniport moved its three pointers. */
static NTSTATUS
DxgkpMeasureDma(
    _In_ PDXGKRNL_DMA Dma,
    _In_opt_ PVOID BufferEnd,
    _In_opt_ PVOID PrivateEnd,
    _In_opt_ D3DDDI_PATCHLOCATIONLIST *PatchEnd)
{
    ULONG_PTR Bytes = (ULONG_PTR)BufferEnd - (ULONG_PTR)Dma->Buffer;
    ULONG_PTR Private = (ULONG_PTR)PrivateEnd - (ULONG_PTR)Dma->PrivateData;
    ULONG_PTR Patches = ((ULONG_PTR)PatchEnd - (ULONG_PTR)Dma->Patches) / sizeof(*Dma->Patches);

    if (Bytes > Dma->Size || Patches > Dma->PatchCapacity)
    {
        DXGKRNL_ERR("DxgkpMeasureDma: the miniport wrote past the end (%Iu of %lu bytes, %Iu of %u patches)\n",
                    Bytes, Dma->Size, Patches, Dma->PatchCapacity);
        return STATUS_BUFFER_OVERFLOW;
    }
    Dma->Bytes = (ULONG)Bytes;
    Dma->PatchCount = (UINT)Patches;
    Dma->PrivateUsed = (Private == 0 || Private > Dma->PrivateSize) ? Dma->PrivateSize : (ULONG)Private;
    return STATUS_SUCCESS;
}

/* RENDER *********************************************************************/

/* Turns the program's handles into allocations we hold on to. */
static NTSTATUS
DxgkpCaptureAllocations(
    _In_ PDXGKRNL_CONTEXT Context,
    _In_ UINT Count,
    _Out_writes_(Count) PDXGKVMM_ALLOCATION *Allocations,
    _Out_writes_(Count) DXGK_ALLOCATIONLIST *Template)
{
    PDXGKRNL_DEVICE Device = Context->Device;
    D3DDDI_ALLOCATIONLIST Item;
    NTSTATUS Status = STATUS_SUCCESS;
    UINT i;

    for (i = 0; i < Count && NT_SUCCESS(Status); ++i)
    {
        _SEH2_TRY
        {
            Item = Context->UserAllocations[i];
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        if (!NT_SUCCESS(Status))
            break;
        if (Item.hAllocation == 0)
            continue;       /* a gap is allowed */

        Allocations[i] = DxgkVidMmReferenceAllocation(Item.hAllocation);
        if (Allocations[i] == NULL ||
            Allocations[i]->Adapter != Device->Adapter ||
            Allocations[i]->MiniportHandle == NULL ||
            (Allocations[i]->Device != Device &&
             Allocations[i]->Device != NULL &&
             Allocations[i]->Resource == NULL))
        {
            Status = STATUS_INVALID_HANDLE;
            break;
        }

        Template[i].WriteOperation = Item.WriteOperation;
        Status = DxgkSchedOpenAllocation(Allocations[i], Device, &Template[i].hDeviceSpecificAllocation);
    }
    return Status;
}

NTSTATUS
DxgkSchedRender(
    _In_ PDXGKRNL_CONTEXT Context,
    _Inout_ D3DKMT_RENDER *Render)
{
    PDXGKRNL_ADAPTER Adapter = Context->Device->Adapter;
    UINT Count = Render->AllocationCount;
    PDXGKVMM_ALLOCATION *Allocations = NULL;
    DXGK_ALLOCATIONLIST *Template = NULL;
    DXGKARG_RENDER Args;
    UINT Offset = 0, i;
    PDXGKRNL_DMA Dma;
    NTSTATUS Status, More;

    if (DXGK_CB_FULL(Adapter, DxgkDdiRender) == NULL)
        return STATUS_NOT_SUPPORTED;
    if (Context->UserCommands == NULL || Context->UserProcess != PsGetCurrentProcess())
        return STATUS_INVALID_PARAMETER;
    if (Render->CommandOffset > Context->Info.DmaBufferSize ||
        Render->CommandLength > Context->Info.DmaBufferSize - Render->CommandOffset ||
        Count > Context->Info.AllocationListSize ||
        Render->PatchLocationCount > Context->Info.PatchLocationListSize)
    {
        return STATUS_INVALID_PARAMETER;
    }

    DxgkpLock(&Context->RenderMutex);

    if (DxgkpIsContextLost(Context))
    {
        Status = STATUS_DEVICE_REMOVED;
        goto Done;
    }

    if (Render->CommandLength != 0)
    {
        if (Count != 0)
        {
            Allocations = DxgkpAllocateZeroed(Count * sizeof(*Allocations));
            Template = DxgkpAllocateZeroed(Count * sizeof(*Template));
            if (Allocations == NULL || Template == NULL)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                goto Done;
            }
            Status = DxgkpCaptureAllocations(Context, Count, Allocations, Template);
            if (!NT_SUCCESS(Status))
                goto Done;
        }

        do
        {
            Dma = DxgkpGetDma(Context);
            if (Dma == NULL)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                goto Done;
            }
            DxgkpFillList(Dma, Allocations, Template, Count);

            RtlZeroMemory(&Args, sizeof(Args));
            /* The program's memory: the miniport reads it guarded, it has to anyway. */
            Args.pCommand = (PUCHAR)Context->UserCommands + Render->CommandOffset;
            Args.CommandLength = Render->CommandLength;
            Args.pDmaBuffer = Dma->Buffer;
            Args.DmaSize = Context->Info.DmaBufferSize;
            Args.pDmaBufferPrivateData = Dma->PrivateData;
            Args.DmaBufferPrivateDataSize = Dma->PrivateSize;
            Args.pAllocationList = Dma->List;
            Args.AllocationListSize = Count;
            Args.pPatchLocationListIn = Context->UserPatches;
            Args.PatchLocationListInSize = Render->PatchLocationCount;
            Args.pPatchLocationListOut = Dma->Patches;
            Args.PatchLocationListOutSize = Context->Info.PatchLocationListSize;
            Args.MultipassOffset = Offset;
            Args.DmaBufferSegmentId = Dma->SegmentId;
            Args.DmaBufferPhysicalAddress = Dma->Address;

            DxgkSchedEnterDdi(Adapter);
            _SEH2_TRY
            {
                More = DXGK_CB_FULL(Adapter, DxgkDdiRender)(Context->hMiniportContext, &Args);
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                More = _SEH2_GetExceptionCode();
            }
            _SEH2_END;
            DxgkSchedLeaveDdi(Adapter);

            Status = More;
            if (NT_SUCCESS(More) || More == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER)
            {
                Status = DxgkpMeasureDma(Dma, Args.pDmaBuffer, Args.pDmaBufferPrivateData, Args.pPatchLocationListOut);
                if (NT_SUCCESS(Status) && Dma->Bytes == 0 &&
                    !NT_SUCCESS(More) && Args.MultipassOffset == Offset)
                {
                    Status = More;      /* no progress, it would go on forever */
                }
            }
            if (!NT_SUCCESS(Status))
            {
                DXGKRNL_WARN("DxgkSchedRender: context %p: 0x%08lx\n", Context, Status);
                if (Status == STATUS_GRAPHICS_GPU_EXCEPTION_ON_DEVICE)
                {
                    Context->LostStatus = Status;
                    Context->Lost = TRUE;
                }
                DxgkpReturnDma(Context, Dma);
                goto Done;
            }

            Offset = Args.MultipassOffset;
            if (Dma->Bytes != 0)
                DxgkpQueueDma(Context, Dma, Allocations, Count);
            else
                DxgkpReturnDma(Context, Dma);
        } while (More == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);
    }

    /* The commands are copied by now, so the program can go on in the same memory. */
    Status = STATUS_SUCCESS;
    Render->pNewCommandBuffer = Context->UserCommands;
    Render->NewCommandBufferSize = Context->Info.DmaBufferSize;
    Render->pNewAllocationList = Context->UserAllocations;
    Render->NewAllocationListSize = Context->Info.AllocationListSize;
    Render->pNewPatchLocationList = Context->UserPatches;
    Render->NewPatchLocationListSize = Context->Info.PatchLocationListSize;
    Render->QueuedBufferCount = Context->Pending;

Done:
    if (Allocations != NULL)
    {
        for (i = 0; i < Count; ++i)
        {
            if (Allocations[i] != NULL)
                InterlockedDecrement(&Allocations[i]->Jobs);
        }
        ExFreePoolWithTag(Allocations, TAG_DXGK_SCHED);
    }
    if (Template != NULL)
        ExFreePoolWithTag(Template, TAG_DXGK_SCHED);
    KeReleaseMutex(&Context->RenderMutex, FALSE);
    return Status;
}

/*
 * SubmitCommand: the commands lie at an address the program has mapped, nobody
 * copies or patches them. The program's private data opens the miniport's.
 */
NTSTATUS
DxgkSchedSubmitVirtual(
    _In_ PDXGKRNL_CONTEXT Context,
    _In_ const D3DKMT_SUBMITCOMMAND *Submit)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PDXGKRNL_DMA Dma;

    if (!Context->Virtual || !Context->Scheduled ||
        Submit->Commands == 0 || Submit->CommandLength == 0 ||
        Submit->BroadcastContextCount != 1 ||
        Submit->NumPrimaries > D3DDDI_MAX_WRITTEN_PRIMARIES ||
        Submit->PrivateDriverDataSize > Context->Info.DmaBufferPrivateDataSize ||
        (Submit->PrivateDriverDataSize != 0 && Submit->pPrivateDriverData == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    DxgkpLock(&Context->RenderMutex);
    if (DxgkpIsContextLost(Context))
    {
        KeReleaseMutex(&Context->RenderMutex, FALSE);
        return STATUS_DEVICE_REMOVED;
    }

    Dma = DxgkpGetDma(Context);
    if (Dma == NULL)
    {
        KeReleaseMutex(&Context->RenderMutex, FALSE);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (Dma->PrivateSize != 0)
        RtlZeroMemory(Dma->PrivateData, Dma->PrivateSize);
    if (Submit->PrivateDriverDataSize != 0)
    {
        _SEH2_TRY
        {
            RtlCopyMemory(Dma->PrivateData, Submit->pPrivateDriverData, Submit->PrivateDriverDataSize);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    if (NT_SUCCESS(Status))
    {
        Dma->VirtualAddress = Submit->Commands;
        Dma->Bytes = Submit->CommandLength;
        Dma->PrivateUsed = Dma->PrivateSize;
        Dma->UserPrivate = Submit->PrivateDriverDataSize;
        Dma->Flags.NullRendering = Submit->Flags.NullRendering;
        DxgkpQueueDma(Context, Dma, NULL, 0);
    }
    else
    {
        DxgkpReturnDma(Context, Dma);
    }
    KeReleaseMutex(&Context->RenderMutex, FALSE);
    return Status;
}

/* PRESENT ********************************************************************/

NTSTATUS
DxgkSchedPresent(
    _In_ PDXGKRNL_CONTEXT Context,
    _In_ const DXGKRNL_SCHED_PRESENT *Present)
{
    PDXGKRNL_ADAPTER Adapter = Context->Device->Adapter;
    PDXGKVMM_ALLOCATION Allocations[DXGK_PRESENT_DESTINATION_INDEX + 1] = { NULL };
    DXGK_ALLOCATIONLIST Template[DXGK_PRESENT_DESTINATION_INDEX + 1];
    DXGKARG_PRESENT Args;
    PDXGKRNL_DMA Dma;
    UINT Offset = 0, i;
    BOOLEAN ForProgram = FALSE;
    NTSTATUS Status, More;

    if (DXGK_CB_FULL(Adapter, DxgkDdiPresent) == NULL || !Context->Scheduled)
        return STATUS_NOT_SUPPORTED;

    /*
     * With virtual addresses a program's context only sees what the program
     * mapped, and our commands have no business in there. We draw for it, once
     * it's done with what it queued before.
     */
    if (Context->Virtual && Context->Device->Process != NULL)
    {
        if (DxgkpIsContextLost(Context))
            return STATUS_DEVICE_REMOVED;
        DxgkSchedWaitContext(Context);
        if (DxgkpIsContextLost(Context))
            return STATUS_DEVICE_REMOVED;
        Context = DxgkSchedDesktopContext(Adapter);
        if (Context == NULL)
            return STATUS_DEVICE_NOT_READY;
        ForProgram = TRUE;
    }

    RtlZeroMemory(Template, sizeof(Template));
    Allocations[DXGK_PRESENT_SOURCE_INDEX] = Present->Source;
    Allocations[DXGK_PRESENT_DESTINATION_INDEX] = Present->Destination;

    if (Present->Source != NULL)
    {
        Status = DxgkSchedOpenAllocation(Present->Source, Context->Device,
                                         &Template[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    if (Present->Destination != NULL)
    {
        Status = DxgkSchedOpenAllocation(Present->Destination, Context->Device,
                                         &Template[DXGK_PRESENT_DESTINATION_INDEX].hDeviceSpecificAllocation);
        if (!NT_SUCCESS(Status))
            return Status;
        Template[DXGK_PRESENT_DESTINATION_INDEX].WriteOperation = 1;
    }
    for (i = 0; Context->Virtual && i < RTL_NUMBER_OF(Allocations); ++i)
    {
        UINT64 Address;

        if (Allocations[i] == NULL)
            continue;
        Status = DxgkMmuMapForKernel(Allocations[i], &Address);
        if (!NT_SUCCESS(Status))
            return Status;
        Template[i].VirtualAddress = Address;
    }

    DxgkpLock(&Context->RenderMutex);

    if (DxgkpIsContextLost(Context))
    {
        Status = STATUS_DEVICE_REMOVED;
        goto Done;
    }

    do
    {
        Dma = DxgkpGetDma(Context);
        if (Dma == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Done;
        }
        DxgkpFillList(Dma, Allocations, Template, RTL_NUMBER_OF(Allocations));

        RtlZeroMemory(&Args, sizeof(Args));
        Args.pDmaBuffer = Dma->Buffer;
        Args.DmaSize = Context->Info.DmaBufferSize;
        Args.pDmaBufferPrivateData = Dma->PrivateData;
        Args.DmaBufferPrivateDataSize = Dma->PrivateSize;
        Args.pAllocationList = Dma->List;
        Args.pPatchLocationListOut = Dma->Patches;
        Args.PatchLocationListOutSize = Dma->PatchCapacity;
        Args.MultipassOffset = Offset;
        Args.Color = Present->Color;
        Args.SrcRect = Present->SrcRect;
        Args.DstRect = Present->DstRect;
        Args.SubRectCnt = Present->SubRectCount;
        Args.pDstSubRects = Present->SubRects;
        Args.FlipInterval = Present->FlipInterval;
        Args.Flags = Present->Flags;
        Args.DmaBufferSegmentId = Dma->SegmentId;
        Args.DmaBufferPhysicalAddress = Dma->Address;
        Args.DmaBufferGpuVirtualAddress = Dma->VirtualAddress;
        Args.NumSrcAllocations = Present->Source != NULL ? 1 : 0;
        Args.NumDstAllocations = Present->Destination != NULL ? 1 : 0;

        DxgkSchedEnterDdi(Adapter);
        More = DXGK_CB_FULL(Adapter, DxgkDdiPresent)(Context->hMiniportContext, &Args);
        DxgkSchedLeaveDdi(Adapter);

        Status = More;
        if (NT_SUCCESS(More) || More == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER)
        {
            Status = DxgkpMeasureDma(Dma, Args.pDmaBuffer, Args.pDmaBufferPrivateData, Args.pPatchLocationListOut);
            if (NT_SUCCESS(Status) && Dma->Bytes == 0 &&
                !NT_SUCCESS(More) && Args.MultipassOffset == Offset)
            {
                Status = More;
            }
        }
        if (!NT_SUCCESS(Status))
        {
            DXGKRNL_WARN("DxgkSchedPresent: context %p: 0x%08lx\n", Context, Status);
            DxgkpReturnDma(Context, Dma);
            goto Done;
        }

        Offset = Args.MultipassOffset;
        if (Dma->Bytes != 0)
        {
            Dma->Flags.Present = 1;
            Dma->Flags.Flip = Present->Flags.Flip;
            Dma->Flags.FlipWithNoWait = Present->Flags.FlipWithNoWait;
            Dma->VidPnSourceId = Present->VidPnSourceId;
            DxgkpQueueDma(Context, Dma, Allocations, RTL_NUMBER_OF(Allocations));
        }
        else
        {
            DxgkpReturnDma(Context, Dma);
        }
    } while (More == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);

Done:
    KeReleaseMutex(&Context->RenderMutex, FALSE);
    /* The program's next job may write to the same picture, and stands in another row. */
    if (ForProgram)
        DxgkSchedWaitContext(Context);
    return Status;
}

/* Our own device and context, for the desktop and for presents without one. */
PDXGKRNL_CONTEXT
DxgkSchedDesktopContext(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_SCHED Sched = Adapter->Sched;
    PDXGKRNL_CONTEXT Context;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Sched == NULL)
        return NULL;

    DxgkpLock(&Sched->MemoryMutex);
    if (Sched->DesktopDevice == NULL)
        Status = DxgkCreateKernelDevice(Adapter, &Sched->DesktopDevice);
    if (NT_SUCCESS(Status) && Sched->DesktopContext == NULL)
        Status = DxgkCreateKernelContext(Sched->DesktopDevice, 0, &Sched->DesktopContext);
    Context = Sched->DesktopContext;
    KeReleaseMutex(&Sched->MemoryMutex, FALSE);

    if (!NT_SUCCESS(Status))
        DXGKRNL_ERR("DxgkSchedDesktopContext: 0x%08lx\n", Status);
    return Context;
}

/* The desktop is drawn by the CPU into the shadow; this puts it on the screen. */
NTSTATUS
DxgkSchedDesktopPresent(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_ const RECT *Rect)
{
    DXGKRNL_SCHED_PRESENT Present;
    PDXGKRNL_CONTEXT Context = DxgkSchedDesktopContext(Adapter);
    NTSTATUS Status;

    if (Context == NULL)
        return STATUS_UNSUCCESSFUL;

    RtlZeroMemory(&Present, sizeof(Present));
    Present.Source = DxgkVidMmReferenceAllocation((D3DKMT_HANDLE)(ULONG_PTR)Adapter->SharedShadowAllocationHandle);
    Present.Destination = DxgkVidMmReferenceAllocation((D3DKMT_HANDLE)(ULONG_PTR)Adapter->SharedPrimaryAllocationHandle);
    Present.SrcRect = *Rect;
    Present.DstRect = *Rect;
    Present.SubRectCount = 1;
    Present.SubRects = &Present.DstRect;
    Present.Flags.Blt = 1;
    Present.VidPnSourceId = Adapter->SharedPrimaryVidPnSourceId;

    if (Present.Source == NULL || Present.Destination == NULL)
        Status = STATUS_DEVICE_NOT_READY;
    else
        Status = DxgkSchedPresent(Context, &Present);

    if (NT_SUCCESS(Status))
    {
        DxgkSchedWaitContext(Context);
        /* Miniports of virtual cards push the picture out when they hear its address. */
        Status = DxgkPresentShowPrimary(Adapter, Present.Destination);
    }

    if (Present.Source != NULL)
        InterlockedDecrement(&Present.Source->Jobs);
    if (Present.Destination != NULL)
        InterlockedDecrement(&Present.Destination->Jobs);
    return Status;
}

/* OPENING ALLOCATIONS ********************************************************/

/* The handle by which the miniport knows an allocation on this device. */
NTSTATUS
DxgkSchedOpenAllocation(
    _In_ PDXGKVMM_ALLOCATION Allocation,
    _In_ PDXGKRNL_DEVICE Device,
    _Out_ PHANDLE Handle)
{
    PDXGKRNL_ADAPTER Adapter = Device->Adapter;
    PDXGKRNL_SCHED Sched = Adapter->Sched;
    DXGK_OPENALLOCATIONINFO Info;
    DXGKARG_OPENALLOCATION Open;
    PDXGKRNL_OPENING Opening;
    PLIST_ENTRY Entry;
    NTSTATUS Status;

    *Handle = NULL;
    if (Sched == NULL || DXGK_CB_FULL(Adapter, DxgkDdiOpenAllocation) == NULL)
        return STATUS_NOT_SUPPORTED;

    DxgkpLock(&Sched->OpenMutex);

    for (Entry = Allocation->Openings.Flink; Entry != &Allocation->Openings; Entry = Entry->Flink)
    {
        Opening = CONTAINING_RECORD(Entry, DXGKRNL_OPENING, Entry);
        if (Opening->Device == Device)
        {
            *Handle = Opening->Handle;
            Status = STATUS_SUCCESS;
            goto Done;
        }
    }

    Opening = DxgkpAllocateZeroed(sizeof(*Opening));
    if (Opening == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }

    RtlZeroMemory(&Info, sizeof(Info));
    Info.hAllocation = Allocation->Handle;
    Info.pPrivateDriverData = Allocation->PrivateDriverData;
    Info.PrivateDriverDataSize = Allocation->PrivateDriverDataSize;
    RtlZeroMemory(&Open, sizeof(Open));
    Open.NumAllocations = 1;
    Open.pOpenAllocation = &Info;
    Open.Flags.Create = (Allocation->Device == Device);

    DxgkSchedEnterDdi(Adapter);
    Status = DXGK_CB_FULL(Adapter, DxgkDdiOpenAllocation)(Device->hMiniportDevice, &Open);
    DxgkSchedLeaveDdi(Adapter);
    if (!NT_SUCCESS(Status))
    {
        DXGKRNL_WARN("DxgkSchedOpenAllocation: 0x%08lx\n", Status);
        ExFreePoolWithTag(Opening, TAG_DXGK_SCHED);
        goto Done;
    }

    Opening->Device = Device;
    Opening->Handle = Info.hDeviceSpecificAllocation;
    InsertTailList(&Allocation->Openings, &Opening->Entry);
    *Handle = Opening->Handle;

Done:
    KeReleaseMutex(&Sched->OpenMutex, FALSE);
    return Status;
}

/* For one device, or for all when the allocation itself goes. */
VOID
DxgkSchedCloseAllocation(
    _In_ PDXGKVMM_ALLOCATION Allocation,
    _In_opt_ PDXGKRNL_DEVICE Device)
{
    PDXGKRNL_ADAPTER Adapter = Allocation->Adapter;
    PLIST_ENTRY Entry, Next;

    if (Adapter == NULL || Adapter->Sched == NULL)
        return;

    DxgkpLock(&Adapter->Sched->OpenMutex);
    for (Entry = Allocation->Openings.Flink; Entry != &Allocation->Openings; Entry = Next)
    {
        PDXGKRNL_OPENING Opening = CONTAINING_RECORD(Entry, DXGKRNL_OPENING, Entry);
        DXGKARG_CLOSEALLOCATION Close;

        Next = Entry->Flink;
        if (Device != NULL && Opening->Device != Device)
            continue;

        RemoveEntryList(Entry);
        InterlockedExchangeAdd(&Allocation->Pins, -(LONG)Opening->Residents);
        if (DXGK_CB_FULL(Adapter, DxgkDdiCloseAllocation) != NULL)
        {
            RtlZeroMemory(&Close, sizeof(Close));
            Close.NumAllocations = 1;
            Close.pOpenHandleList = &Opening->Handle;
            DxgkSchedEnterDdi(Adapter);
            DXGK_CB_FULL(Adapter, DxgkDdiCloseAllocation)(Opening->Device->hMiniportDevice, &Close);
            DxgkSchedLeaveDdi(Adapter);
        }
        ExFreePoolWithTag(Opening, TAG_DXGK_SCHED);
    }
    KeReleaseMutex(&Adapter->Sched->OpenMutex, FALSE);
}

/* Its opening on a device. OpenMutex is held if there is one. */
static PDXGKRNL_OPENING
DxgkpFindOpening(
    _In_ PDXGKVMM_ALLOCATION Allocation,
    _In_ PDXGKRNL_DEVICE Device)
{
    PDXGKRNL_SCHED Sched = Device->Adapter->Sched;
    PLIST_ENTRY Entry;

    DxgkpLock(&Sched->OpenMutex);
    for (Entry = Allocation->Openings.Flink; Entry != &Allocation->Openings; Entry = Entry->Flink)
    {
        PDXGKRNL_OPENING Opening = CONTAINING_RECORD(Entry, DXGKRNL_OPENING, Entry);

        if (Opening->Device == Device)
            return Opening;
    }
    KeReleaseMutex(&Sched->OpenMutex, FALSE);
    return NULL;
}

NTSTATUS
DxgkSchedMakeResident(
    _In_ PDXGKVMM_ALLOCATION Allocation,
    _In_ PDXGKRNL_DEVICE Device)
{
    PDXGKRNL_ADAPTER Adapter = Device->Adapter;
    PDXGKRNL_OPENING Opening;
    NTSTATUS Status;
    HANDLE Handle;

    Status = DxgkSchedOpenAllocation(Allocation, Device, &Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    DxgkSchedLockMemory(Adapter);
    InterlockedIncrement(&Allocation->Pins);
    Status = DxgkVidMmPageIn(Adapter, Allocation);
    if (NT_SUCCESS(Status))
    {
        Opening = DxgkpFindOpening(Allocation, Device);
        if (Opening != NULL && Opening->Residents < 0x10000)
            Opening->Residents++;
        else
            Status = STATUS_INVALID_PARAMETER;
        if (Opening != NULL)
            KeReleaseMutex(&Adapter->Sched->OpenMutex, FALSE);
    }
    if (!NT_SUCCESS(Status))
        InterlockedDecrement(&Allocation->Pins);
    DxgkSchedUnlockMemory(Adapter);
    return Status;
}

NTSTATUS
DxgkSchedEvict(
    _In_ PDXGKVMM_ALLOCATION Allocation,
    _In_ PDXGKRNL_DEVICE Device)
{
    PDXGKRNL_OPENING Opening = DxgkpFindOpening(Allocation, Device);
    NTSTATUS Status = STATUS_INVALID_PARAMETER;

    if (Opening == NULL)
        return Status;
    if (Opening->Residents != 0)
    {
        /* It may stay where it is until somebody else needs the room. */
        Opening->Residents--;
        InterlockedDecrement(&Allocation->Pins);
        Status = STATUS_SUCCESS;
    }
    KeReleaseMutex(&Device->Adapter->Sched->OpenMutex, FALSE);
    return Status;
}

/* START AND STOP *************************************************************/

/* TdrLevel and TdrDelay, documented for testing and debugging. */
static ULONGLONG
DxgkpReadTimeout(VOID)
{
    RTL_QUERY_REGISTRY_TABLE Table[3];
    ULONG Level = 3, Delay = 2;

    RtlZeroMemory(Table, sizeof(Table));
    Table[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    Table[0].Name = L"TdrLevel";
    Table[0].EntryContext = &Level;
    Table[1].Flags = RTL_QUERY_REGISTRY_DIRECT;
    Table[1].Name = L"TdrDelay";
    Table[1].EntryContext = &Delay;
    RtlQueryRegistryValues(RTL_REGISTRY_CONTROL, L"GraphicsDrivers", Table, NULL, NULL);

    return Level == 0 ? 0 : (ULONGLONG)max(Delay, 1) * 10000000ULL;
}

static VOID
DxgkpFreeSched(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_SCHED Sched = Adapter->Sched;

    DxgkpFreeDma(Sched, Sched->Paging);
    Adapter->Sched = NULL;
    /* A DPC on another core may still be looking at it. */
    KeFlushQueuedDpcs();
    ExDeleteResourceLite(&Sched->DdiGate);
    if (Sched->Mmu != NULL)
        ExFreePoolWithTag(Sched->Mmu, TAG_DXGK_SCHED);
    if (Sched->Nodes != NULL)
        ExFreePoolWithTag(Sched->Nodes, TAG_DXGK_SCHED);
    ExFreePoolWithTag(Sched, TAG_DXGK_SCHED);
}

/* After the miniport started and its segments are known. */
NTSTATUS
DxgkSchedStart(_In_ PDXGKRNL_ADAPTER Adapter)
{
    DXGKARG_QUERYADAPTERINFO Query;
    PDXGK_DRIVERCAPS Caps = NULL;
    PDXGKRNL_SCHED Sched;
    HANDLE ThreadHandle;
    NTSTATUS Status;
    ULONG Size, Private, i;
    UINT SegmentId;
    PDXGKRNL_DMA Dma;

    /* The stand-in display and display-only drivers have no engines. */
    if (Adapter->MiniportContext->IsDisplayOnlyDriver ||
        Adapter->MiniportContext->IsBasicDisplayFallback ||
        Adapter->Segments == NULL ||
        (DXGK_CB_FULL(Adapter, DxgkDdiSubmitCommand) == NULL &&
         (Adapter->MiniportContext->InitData.s.Version < DXGKDDI_INTERFACE_VERSION_WDDM2_0 ||
          DXGK_CB_FULL(Adapter, DxgkDdiSubmitCommandVirtual) == NULL)))
    {
        return STATUS_SUCCESS;
    }

    Caps = DxgkpAllocateZeroed(sizeof(*Caps));
    Sched = DxgkpAllocateZeroed(sizeof(*Sched));
    if (Caps == NULL || Sched == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }

    RtlZeroMemory(&Query, sizeof(Query));
    Query.Type = DXGKQAITYPE_DRIVERCAPS;
    Query.pOutputData = Caps;
    Query.OutputDataSize = sizeof(*Caps);
    Status = DXGK_CB_FULL(Adapter, DxgkDdiQueryAdapterInfo)(Adapter->MiniportDeviceContext, &Query);
    if (!NT_SUCCESS(Status))
    {
        DXGKRNL_ERR("DxgkSchedStart: no capabilities from the miniport: 0x%08lx\n", Status);
        goto Fail;
    }

    if (Adapter->MiniportContext->InitData.s.Version >= DXGKDDI_INTERFACE_VERSION_WDDM2_0 &&
        Caps->MemoryManagementCaps.VirtualAddressingSupported)
    {
        if (!Caps->MemoryManagementCaps.GpuMmuSupported)
        {
            DXGKRNL_WARN("DxgkSchedStart: this card wants to share the CPU's page tables, not supported yet\n");
            Status = STATUS_SUCCESS;
            goto Fail;
        }
        Sched->Mmu = DxgkpAllocateZeroed(sizeof(*Sched->Mmu));
        if (Sched->Mmu == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Fail;
        }
    }
    else if (DXGK_CB_FULL(Adapter, DxgkDdiSubmitCommand) == NULL)
    {
        Status = STATUS_GRAPHICS_DRIVER_MISMATCH;
        goto Fail;
    }

    Sched->Adapter = Adapter;
    KeInitializeSpinLock(&Sched->Lock);
    KeInitializeEvent(&Sched->Wake, SynchronizationEvent, FALSE);
    KeInitializeMutex(&Sched->MemoryMutex, 0);
    KeInitializeMutex(&Sched->SubmitMutex, 0);
    KeInitializeMutex(&Sched->OpenMutex, 0);
    InitializeListHead(&Sched->Contexts);
    Sched->MultiEngineAware = Caps->SchedulingCaps.MultiEngineAware;
    Sched->CancelCommandAware = Caps->SchedulingCaps.CancelCommandAware;
    Sched->No64BitAtomics = Caps->SchedulingCaps.No64BitAtomics;
    Sched->HighestAddress = Caps->HighestAcceptableAddress;
    if (Sched->HighestAddress.QuadPart == 0)
        Sched->HighestAddress.QuadPart = MAXULONG;
    Sched->TimeoutDelay = DxgkpReadTimeout();

    Sched->NodeCount = 1;
    if (Sched->MultiEngineAware && Caps->GpuEngineTopology.NbAsymetricProcessingNodes != 0)
        Sched->NodeCount = min(Caps->GpuEngineTopology.NbAsymetricProcessingNodes, 64);
    if (Sched->MultiEngineAware && Caps->MemoryManagementCaps.PagingNode < Sched->NodeCount)
        Sched->PagingNode = Caps->MemoryManagementCaps.PagingNode;
    Sched->Nodes = DxgkpAllocateZeroed(Sched->NodeCount * sizeof(*Sched->Nodes));
    if (Sched->Nodes == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }
    for (i = 0; i < Sched->NodeCount; ++i)
        InitializeListHead(&Sched->Nodes[i].Running);

    ExInitializeResourceLite(&Sched->DdiGate);
    ExFreePoolWithTag(Caps, TAG_DXGK_SCHED);
    Adapter->Sched = Sched;

    /*
     * The paging buffer. One that lives in an aperture segment has to be mapped
     * there first, which takes a paging buffer: a plain one does that.
     */
    DxgkVidMmGetPagingBufferInfo(Adapter, &SegmentId, &Size, &Private);
    Sched->Paging = DxgkpAllocateDma(Sched, Size, 0, Private, 0, 0);
    if (Sched->Paging != NULL && SegmentId != 0 && Sched->Mmu == NULL)
    {
        Dma = DxgkpAllocateDma(Sched, Size, 1u << (SegmentId - 1), Private, 0, 0);
        if (Dma != NULL)
        {
            DxgkpFreeDma(Sched, Sched->Paging);
            Sched->Paging = Dma;
        }
    }
    if (Sched->Paging == NULL)
    {
        DxgkpFreeSched(Adapter);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = PsCreateSystemThread(&ThreadHandle, THREAD_ALL_ACCESS, NULL, NULL, NULL, DxgkpSchedThread, Sched);
    if (!NT_SUCCESS(Status))
    {
        DxgkpFreeSched(Adapter);
        return Status;
    }
    ObReferenceObjectByHandle(ThreadHandle, THREAD_ALL_ACCESS, NULL, KernelMode, (PVOID *)&Sched->Thread, NULL);
    ZwClose(ThreadHandle);

    if (Sched->Mmu != NULL)
    {
        Status = DxgkMmuStart(Adapter);
        if (!NT_SUCCESS(Status))
        {
            /* The card stays, but can't work for anybody. */
            DXGKRNL_ERR("DxgkSchedStart: no page tables for this card: 0x%08lx\n", Status);
            DxgkSchedStop(Adapter);
            return STATUS_SUCCESS;
        }
        Sched->Paging->VirtualAddress = Sched->Mmu->BufferAddress;
    }

    DXGKRNL_WARN("DxgkSchedStart: %lu node(s), paging on node %u, buffer %lu bytes in segment %u, contexts %s\n",
                 Sched->NodeCount, Sched->PagingNode, Sched->Paging->Size, Sched->Paging->SegmentId,
                 Sched->MultiEngineAware ? "yes" : "no");
    return STATUS_SUCCESS;

Fail:
    if (Sched != NULL)
    {
        if (Sched->Nodes != NULL)
            ExFreePoolWithTag(Sched->Nodes, TAG_DXGK_SCHED);
        if (Sched->Mmu != NULL)
            ExFreePoolWithTag(Sched->Mmu, TAG_DXGK_SCHED);
        ExFreePoolWithTag(Sched, TAG_DXGK_SCHED);
    }
    if (Caps != NULL)
        ExFreePoolWithTag(Caps, TAG_DXGK_SCHED);
    return Status;
}

/* Before the segments and the miniport go. */
VOID
DxgkSchedStop(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_SCHED Sched = Adapter->Sched;

    if (Sched == NULL)
        return;

    if (Sched->DesktopDevice != NULL)
    {
        DxgkDestroyKernelDevice(Sched->DesktopDevice);
        Sched->DesktopDevice = NULL;
        Sched->DesktopContext = NULL;
    }

    DxgkMmuStop(Adapter);

    Sched->Stop = TRUE;
    KeSetEvent(&Sched->Wake, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(Sched->Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Sched->Thread);
    DxgkpFreeSched(Adapter);
}

/* EOF */
