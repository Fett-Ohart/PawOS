/*
 * PROJECT:     PawOS DirectX Graphics Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The GPU's job queue: DMA buffers, submission, completion, timeouts
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * Written from Microsoft's public WDDM documentation (windows-driver-docs and
 * windows-driver-docs-ddi) only. See the top of sched.c for how it works.
 */

#pragma once

/* Jobs the hardware may hold per node: one running, one ready behind it. */
#define DXGK_SCHED_DEPTH            2
/* DMA buffers a context may have on the way; the next Render waits. */
#define DXGK_SCHED_CONTEXT_DMAS     4
/* The same if it's only a record of commands in the program's own memory. */
#define DXGK_SCHED_CONTEXT_RECORDS  64
/* Waits and signals a context may have in its queue. */
#define DXGK_SCHED_CONTEXT_SYNCS    4096

typedef struct _DXGKRNL_DMA
{
    LIST_ENTRY                  Entry;          /* context's free list or queue, node's running list */
    struct _DXGKRNL_CONTEXT    *Context;        /* NULL: the paging buffer */

    PVOID                       Buffer;         /* NULL: the commands are in the program's memory */
    PHYSICAL_ADDRESS            Address;        /* where the GPU finds it */
    D3DGPU_VIRTUAL_ADDRESS      VirtualAddress; /* the same for cards with their own addresses */
    BOOLEAN                     Mapped;         /* ours, mapped there in the GDI process */
    ULONG                       Size;
    UINT                        SegmentId;      /* 0: contiguous system memory */
    PDXGKVMM_ALLOCATION         Backing;        /* its place in an aperture segment */

    PVOID                       PrivateData;
    ULONG                       PrivateSize;
    ULONG                       PrivateUsed;
    ULONG                       UserPrivate;    /* how much of it the program wrote */

    DXGK_ALLOCATIONLIST        *List;           /* what the miniport sees */
    PDXGKVMM_ALLOCATION        *Allocations;    /* the same, as we know them */
    UINT                        Capacity;
    UINT                        Count;

    D3DDDI_PATCHLOCATIONLIST   *Patches;
    UINT                        PatchCapacity;
    UINT                        PatchCount;

    ULONG                       Bytes;          /* written by the miniport */
    DXGK_SUBMITCOMMANDFLAGS     Flags;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID VidPnSourceId;

    ULONG                       Fence;
    UINT                        Node;
    ULONGLONG                   Started;        /* 100 ns, once it's at the head of its node */
    BOOLEAN                     Pinned;
    BOOLEAN                     Sent;           /* counted in the context's Sent */
    NTSTATUS                    Status;
    KEVENT                      Done;           /* paging buffer only */
    struct _DXGKRNL_SYNC_JOB   *Sync;           /* not for the card: a wait or a signal */
    ULONG                       Mark;           /* a signal comes after that many of the context's jobs */
} DXGKRNL_DMA, *PDXGKRNL_DMA;

typedef struct _DXGKRNL_NODE
{
    LIST_ENTRY                  Running;        /* DXGKRNL_DMA, oldest first */
    ULONG                       Depth;
    volatile LONG               Completed;      /* newest fence the GPU reported */
    volatile LONG               Faulted;        /* fence of a job that went wrong, 0: none */
    volatile LONG               FaultStatus;
    BOOLEAN                     NeedsReset;     /* stands still after a page fault */
} DXGKRNL_NODE, *PDXGKRNL_NODE;

typedef struct _DXGKRNL_SCHED
{
    PDXGKRNL_ADAPTER            Adapter;

    PKTHREAD                    Thread;
    KEVENT                      Wake;
    BOOLEAN                     Stop;

    /* Contexts, their queues and the running lists. Taken at DISPATCH_LEVEL. */
    KSPIN_LOCK                  Lock;
    LIST_ENTRY                  Contexts;
    PDXGKRNL_NODE               Nodes;
    ULONG                       NodeCount;

    /* Order: MemoryMutex, SubmitMutex, DdiGate. */
    KMUTEX                      MemoryMutex;    /* where allocations are, the paging buffer */
    KMUTEX                      SubmitMutex;    /* fences reach the miniport in order */
    ERESOURCE                   DdiGate;        /* shared by miniport calls, exclusive for a reset */
    KMUTEX                      OpenMutex;      /* allocations' lists of openings */

    struct _DXGKRNL_MMU        *Mmu;            /* page tables (gpummu.c), NULL: physical addresses */
    volatile LONG               PageFault;      /* the card reported one, for this fence */
    ULONG                       PageFaultFence;
    BOOLEAN                     ForceReset;

    PDXGKRNL_DMA                Paging;
    UINT                        PagingNode;

    BOOLEAN                     MultiEngineAware;
    BOOLEAN                     CancelCommandAware;
    PHYSICAL_ADDRESS            HighestAddress;

    ULONGLONG                   TimeoutDelay;   /* 100 ns, 0: no timeouts */
    volatile LONG               Generation;     /* counts resets */
    volatile LONG               SomethingLost;  /* fences need a look */
    BOOLEAN                     No64BitAtomics;
    ULONG                       Round;          /* of the thread, through waits and signals */
    ULONG                       Hangs;          /* the resets that weren't for a page fault, */
    ULONGLONG                   ResetTimes[5];  /* and when the last of them were */

    PDXGKRNL_DEVICE             DesktopDevice;
    PDXGKRNL_CONTEXT            DesktopContext;
} DXGKRNL_SCHED, *PDXGKRNL_SCHED;

/* What a present copies, fills or flips. */
typedef struct _DXGKRNL_SCHED_PRESENT
{
    PDXGKVMM_ALLOCATION         Source;
    PDXGKVMM_ALLOCATION         Destination;
    RECT                        SrcRect;
    RECT                        DstRect;
    UINT                        SubRectCount;
    const RECT                 *SubRects;
    UINT                        Color;
    DXGK_PRESENTFLAGS           Flags;
    D3DDDI_FLIPINTERVAL_TYPE    FlipInterval;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID VidPnSourceId;
} DXGKRNL_SCHED_PRESENT, *PDXGKRNL_SCHED_PRESENT;

/* An allocation as one device knows it. */
typedef struct _DXGKRNL_OPENING
{
    LIST_ENTRY                  Entry;          /* DXGKVMM_ALLOCATION.Openings */
    PDXGKRNL_DEVICE             Device;
    HANDLE                      Handle;
    ULONG                       Residents;      /* MakeResident minus Evict */
} DXGKRNL_OPENING, *PDXGKRNL_OPENING;

NTSTATUS DxgkSchedStart(_In_ PDXGKRNL_ADAPTER Adapter);
VOID DxgkSchedStop(_In_ PDXGKRNL_ADAPTER Adapter);

/* From the miniport's interrupt (any IRQL) and its DPC. */
VOID DxgkSchedInterrupt(_In_ PDXGKRNL_ADAPTER Adapter, _In_ const DXGKARGCB_NOTIFY_INTERRUPT_DATA *Data);
VOID DxgkSchedDpc(_In_ PDXGKRNL_ADAPTER Adapter);

/* Every miniport call that a GPU reset may not run into sits between these. */
VOID DxgkSchedEnterDdi(_In_ PDXGKRNL_ADAPTER Adapter);
VOID DxgkSchedLeaveDdi(_In_ PDXGKRNL_ADAPTER Adapter);
/* Synchronization level two: nobody else in the miniport, the GPU idle. Not within a memory lock. */
NTSTATUS DxgkSchedStopWork(_In_ PDXGKRNL_ADAPTER Adapter);
VOID DxgkSchedResumeWork(_In_ PDXGKRNL_ADAPTER Adapter);
VOID DxgkSchedLockSubmission(_In_ PDXGKRNL_ADAPTER Adapter);
VOID DxgkSchedUnlockSubmission(_In_ PDXGKRNL_ADAPTER Adapter);
VOID DxgkSchedLockMemory(_In_ PDXGKRNL_ADAPTER Adapter);
VOID DxgkSchedUnlockMemory(_In_ PDXGKRNL_ADAPTER Adapter);

NTSTATUS DxgkSchedAttachContext(_In_ PDXGKRNL_CONTEXT Context, _In_ const DXGK_CONTEXTINFO *Info);
VOID DxgkSchedDetachContext(_In_ PDXGKRNL_CONTEXT Context);
VOID DxgkSchedWaitContext(_In_ PDXGKRNL_CONTEXT Context);
VOID DxgkSchedWaitDevice(_In_ PDXGKRNL_DEVICE Device);
VOID DxgkSchedWaitAllocation(_In_ PDXGKVMM_ALLOCATION Allocation);
VOID DxgkSchedWaitAll(_In_ PDXGKRNL_ADAPTER Adapter);
/* For the jobs a process (NULL: anybody) has given so far. Memory mutex not held. */
VOID DxgkSchedWaitProcess(_In_ PDXGKRNL_ADAPTER Adapter, _In_opt_ PEPROCESS Process);

NTSTATUS DxgkSchedRender(_In_ PDXGKRNL_CONTEXT Context, _Inout_ D3DKMT_RENDER *Render);
NTSTATUS DxgkSchedSubmitVirtual(_In_ PDXGKRNL_CONTEXT Context, _In_ const D3DKMT_SUBMITCOMMAND *Submit);
NTSTATUS DxgkSchedPresent(_In_ PDXGKRNL_CONTEXT Context, _In_ const DXGKRNL_SCHED_PRESENT *Present);
NTSTATUS DxgkSchedDesktopPresent(_In_ PDXGKRNL_ADAPTER Adapter, _In_ const RECT *Rect);
PDXGKRNL_CONTEXT DxgkSchedDesktopContext(_In_ PDXGKRNL_ADAPTER Adapter);

/* One paging operation, start to finish. Arguments: Operation and its union. */
NTSTATUS DxgkSchedPaging(_In_ PDXGKRNL_ADAPTER Adapter, _Inout_ DXGKARG_BUILDPAGINGBUFFER *Arguments);

/* The same in two steps, memory mutex held: collect operations, then run them and wait. */
NTSTATUS DxgkSchedPagingAdd(_In_ PDXGKRNL_ADAPTER Adapter, _Inout_ DXGKARG_BUILDPAGINGBUFFER *Arguments);
NTSTATUS DxgkSchedPagingFlush(_In_ PDXGKRNL_ADAPTER Adapter);
VOID DxgkSchedPagingDiscard(_In_ PDXGKRNL_ADAPTER Adapter);

NTSTATUS DxgkSchedOpenAllocation(_In_ PDXGKVMM_ALLOCATION Allocation, _In_ PDXGKRNL_DEVICE Device, _Out_ PHANDLE Handle);
VOID DxgkSchedCloseAllocation(_In_ PDXGKVMM_ALLOCATION Allocation, _In_opt_ PDXGKRNL_DEVICE Device);

/* The program needs it in place until it says Evict. */
NTSTATUS DxgkSchedMakeResident(_In_ PDXGKVMM_ALLOCATION Allocation, _In_ PDXGKRNL_DEVICE Device);
NTSTATUS DxgkSchedEvict(_In_ PDXGKVMM_ALLOCATION Allocation, _In_ PDXGKRNL_DEVICE Device);

/* Waits and signals between the jobs of contexts; see sync.c. */
NTSTATUS DxgkSchedQueueSync(
    _In_reads_(Count) PDXGKRNL_CONTEXT *Contexts,
    _In_ UINT Count,
    _In_ struct _DXGKRNL_SYNC_JOB *Job);
VOID DxgkSchedKick(_In_ PDXGKRNL_ADAPTER Adapter);

/* EOF */
