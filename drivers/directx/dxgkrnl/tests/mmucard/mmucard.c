/*
 * PROJECT:     PawOS DirectX Graphics Kernel, tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A pretend graphics card with its own page tables (WDDM 2, GpuMmu)
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * Written from Microsoft's public documentation of the miniport's side
 * (windows-driver-docs, windows-driver-docs-ddi). It sits on QEMU's "edu"
 * device, which does nothing but raise interrupts when told to. The rest is
 * software: a piece of the PC's memory is the card's memory, a thread is its
 * engine. The engine knows nothing but addresses it has to look up in page
 * tables, in a format of its own, and it remembers what it looked up, like a
 * real one. So a missing FLUSH_TLB, a wrong entry or a table in the wrong
 * place shows.
 *
 * The slot the card sits in says what kind of card it is, see Configs:
 * "-device edu,addr=0x10" is the first one.
 *
 * Without outputs: a compute card, the desktop stays where it is.
 */

#include <ntddk.h>
#include <dispmprt.h>
#include <d3dkmddi.h>
#include "mmucard.h"

#define NDEBUG
#include <debug.h>

#define TAG_CARD            'uMtP'

/* QEMU's docs/specs/edu.rst */
#define EDU_STATUS          0x24
#define EDU_RAISE           0x60
#define EDU_ACK             0x64

/* Our page table entry. */
#define HW_VALID            0x001ULL
#define HW_WRITE            0x002ULL
#define HW_SYSTEM           0x004ULL        /* in the PC's memory, not the card's */
#define HW_ZERO             0x008ULL
#define HW_ADDRESS          0x000FFFFFFFFFF000ULL

#define QUEUE_SIZE          16
#define TLB_SIZE            512
#define MAP_SIZE            256

typedef struct _CARD_CONFIG
{
    DXGK_PAGETABLEUPDATEMODE Mode;
    UCHAR   Levels;
    UCHAR   Bits[4];            /* per level, leaf first */
    UCHAR   TableSegment;       /* 0: the PC's memory, 1: the card's */
    UCHAR   PagingSegment;      /* the same for the paging process */
    BOOLEAN Hidden;             /* the CPU can't see the card's memory */
    BOOLEAN ResetEngine;
    BOOLEAN TakeBack;           /* wants every entry invalidated at the end */
    UCHAR   MegaBytes;
    USHORT  PagingBuffer;       /* KB */
} CARD_CONFIG;

static const CARD_CONFIG Configs[] =
{
    /* slot 0x10 */
    { DXGK_PAGETABLEUPDATE_CPU_VIRTUAL,  3, { 10, 9, 9 },   0, 0, FALSE, TRUE,  FALSE, 24, 64 },
    { DXGK_PAGETABLEUPDATE_CPU_VIRTUAL,  2, { 9 },          1, 1, FALSE, TRUE,  FALSE, 24, 16 },
    { DXGK_PAGETABLEUPDATE_GPU_VIRTUAL,  3, { 9, 9, 9 },    1, 1, FALSE, TRUE,  FALSE, 24, 64 },
    { DXGK_PAGETABLEUPDATE_GPU_PHYSICAL, 4, { 9, 9, 9, 9 }, 1, 0, TRUE,  TRUE,  FALSE, 24, 4 },
    /* slot 0x14 */
    { DXGK_PAGETABLEUPDATE_GPU_VIRTUAL,  2, { 10 },         0, 0, FALSE, FALSE, FALSE, 24, 16 },
    { DXGK_PAGETABLEUPDATE_GPU_VIRTUAL,  4, { 9, 9, 9, 9 }, 1, 0, TRUE,  TRUE,  TRUE,  12, 64 },
};

#define FIRST_SLOT          0x10

typedef struct _CARD_PROCESS
{
    HANDLE              hDxgkProcess;
    BOOLEAN             System;
} CARD_PROCESS, *PCARD_PROCESS;

typedef struct _CARD_DEVICE
{
    struct _CARD       *Card;
    PCARD_PROCESS       Process;
} CARD_DEVICE, *PCARD_DEVICE;

typedef struct _CARD_CONTEXT
{
    PCARD_DEVICE            Device;
    BOOLEAN                 System;
    D3DGPU_PHYSICAL_ADDRESS Root;
    UINT                    RootEntries;
} CARD_CONTEXT, *PCARD_CONTEXT;

typedef struct _CARD_JOB
{
    PCARD_CONTEXT       Context;
    UINT64              Address;
    UINT                Size;
    UINT                Fence;
} CARD_JOB;

typedef struct _CARD_TLB
{
    BOOLEAN             Used;
    D3DGPU_PHYSICAL_ADDRESS Root;
    UINT64              Page;
    UINT64              Entry;
} CARD_TLB;

typedef struct _CARD
{
    PDEVICE_OBJECT      Pdo;
    DXGKRNL_INTERFACE   Dxgk;
    const CARD_CONFIG  *Config;
    PUCHAR              Registers;
    PUCHAR              Video;
    PHYSICAL_ADDRESS    VideoPhysical;
    SIZE_T              VideoSize;

    KSPIN_LOCK          Lock;
    CARD_JOB            Queue[QUEUE_SIZE];
    ULONG               Head, Tail;
    BOOLEAN             Busy;
    volatile BOOLEAN    Abort;
    volatile BOOLEAN    Halted;         /* after a page fault */
    volatile BOOLEAN    Stop;
    KEVENT              Work;
    PKTHREAD            Thread;
    ULONG               LastTaken;

    volatile LONG       Completed;
    LONG                Reported;
    volatile LONG       FaultPending;
    ULONG               FaultFence;

    CARD_TLB            Tlb[TLB_SIZE];
    struct { UINT64 Page; PVOID Address; } Map[MAP_SIZE];
    CARD_COMMAND        Command;
    UINT64              Entries[512];
    UCHAR               Bounce[PAGE_SIZE];
    CARD_DIARY          Diary;
} CARD, *PCARD;

#define BAD_CALL(Card, ...) \
    do { InterlockedIncrement((PLONG)&(Card)->Diary.BadCalls); DbgPrint("MMUCARD: " __VA_ARGS__); } while (0)

/* THE CARD *******************************************************************/

/* A page of the PC's memory. Stays mapped until its place is needed. */
static PVOID
CardMapPage(_In_ PCARD Card, _In_ UINT64 Address)
{
    ULONG Slot = (ULONG)(Address >> PAGE_SHIFT) % MAP_SIZE;
    PHYSICAL_ADDRESS Physical;

    Address &= ~(UINT64)(PAGE_SIZE - 1);
    if (Card->Map[Slot].Address != NULL && Card->Map[Slot].Page == Address)
        return Card->Map[Slot].Address;
    if (Card->Map[Slot].Address != NULL)
        MmUnmapIoSpace(Card->Map[Slot].Address, PAGE_SIZE);
    Physical.QuadPart = Address;
    Card->Map[Slot].Page = Address;
    Card->Map[Slot].Address = MmMapIoSpace(Physical, PAGE_SIZE, MmCached);
    return Card->Map[Slot].Address;
}

/* NULL: there is no such memory. Good until the end of the page. */
static PVOID
CardPhysical(_In_ PCARD Card, _In_ BOOLEAN System, _In_ UINT64 Address)
{
    PUCHAR Page;

    if (!System)
    {
        if (Address >= Card->VideoSize)
        {
            Card->Diary.BadMemory++;
            DbgPrint("MMUCARD: card memory at 0x%I64x?\n", Address);
            return NULL;
        }
        return Card->Video + Address;
    }
    if (Address == 0 || Address >= (1ULL << 40))
    {
        Card->Diary.BadMemory++;
        DbgPrint("MMUCARD: system memory at 0x%I64x?\n", Address);
        return NULL;
    }
    Page = CardMapPage(Card, Address);
    return Page == NULL ? NULL : Page + (Address & (PAGE_SIZE - 1));
}

static UINT64
CardWalk(_In_ PCARD Card, _In_ PCARD_CONTEXT Context, _In_ UINT64 Address)
{
    const CARD_CONFIG *Config = Card->Config;
    UINT64 Table = Context->Root.SegmentOffset, Entry = 0, Index;
    BOOLEAN System = (Context->Root.SegmentId == 0);
    PUINT64 Pointer;
    UINT Shift = PAGE_SHIFT;
    INT Level;

    for (Level = 0; Level < Config->Levels - 1; ++Level)
        Shift += Config->Bits[Level];
    for (Level = Config->Levels - 1; Level >= 0; --Level)
    {
        Index = Address >> Shift;
        if (Level == Config->Levels - 1)
        {
            if (Index >= Context->RootEntries)
                return 0;
        }
        else
        {
            Index &= (1ULL << Config->Bits[Level]) - 1;
        }
        Pointer = CardPhysical(Card, System, Table + Index * sizeof(UINT64));
        if (Pointer == NULL)
            return 0;
        Entry = *(volatile UINT64 *)Pointer;
        if (!(Entry & HW_VALID))
            return 0;
        Table = Entry & HW_ADDRESS;
        System = (Entry & HW_SYSTEM) != 0;
        if (Level != 0)
            Shift -= Config->Bits[Level - 1];
    }
    return Entry;
}

/* *Memory NULL: reads as zero. FALSE: a page fault. */
static BOOLEAN
CardTranslate(
    _In_ PCARD Card,
    _In_ PCARD_CONTEXT Context,
    _In_ UINT64 Address,
    _In_ BOOLEAN Write,
    _Out_ PVOID *Memory)
{
    UINT64 Page = Address >> PAGE_SHIFT, Entry, Now;
    CARD_TLB *Tlb = &Card->Tlb[(Page ^ (Context->Root.SegmentOffset >> PAGE_SHIFT)) % TLB_SIZE];

    Now = CardWalk(Card, Context, Address);
    if (Tlb->Used && Tlb->Page == Page &&
        Tlb->Root.SegmentId == Context->Root.SegmentId &&
        Tlb->Root.SegmentOffset == Context->Root.SegmentOffset)
    {
        /* A real card wouldn't look again. We do, to tell on the one who forgot to flush. */
        Entry = Tlb->Entry;
        if (Entry != Now)
        {
            Card->Diary.Stale++;
            DbgPrint("MMUCARD: 0x%I64x: remembered 0x%I64x, but the table says 0x%I64x (%s)\n",
                     Address, Entry, Now, Context->System ? "paging" : "program");
        }
    }
    else
    {
        Entry = Now;
        Tlb->Used = TRUE;
        Tlb->Root = Context->Root;
        Tlb->Page = Page;
        Tlb->Entry = Entry;
    }

    *Memory = NULL;
    if (!(Entry & HW_VALID) || (Write && !(Entry & HW_WRITE)))
    {
        DbgPrint("MMUCARD: page fault, %s at 0x%I64x, entry 0x%I64x (%s)\n",
                 Write ? "write" : "read", Address, Entry, Context->System ? "paging" : "program");
        return FALSE;
    }
    if (Entry & HW_ZERO)
        return TRUE;
    *Memory = CardPhysical(Card, (Entry & HW_SYSTEM) != 0, (Entry & HW_ADDRESS) + (Address & (PAGE_SIZE - 1)));
    return *Memory != NULL;
}

/* Between the card's addresses and our own buffer. */
static BOOLEAN
CardAccess(
    _In_ PCARD Card,
    _In_ PCARD_CONTEXT Context,
    _In_ UINT64 Address,
    _Inout_ PVOID Buffer,
    _In_ SIZE_T Size,
    _In_ BOOLEAN Write)
{
    PUCHAR Ours = Buffer;
    PVOID Memory;
    SIZE_T Part;

    while (Size != 0)
    {
        Part = min(Size, PAGE_SIZE - (SIZE_T)(Address & (PAGE_SIZE - 1)));
        if (!CardTranslate(Card, Context, Address, Write, &Memory))
            return FALSE;
        if (Write && Memory != NULL)
            RtlCopyMemory(Memory, Ours, Part);
        else if (!Write && Memory != NULL)
            RtlCopyMemory(Ours, Memory, Part);
        else if (!Write)
            RtlZeroMemory(Ours, Part);
        Address += Part;
        Ours += Part;
        Size -= Part;
    }
    return TRUE;
}

static BOOLEAN
CardWriteEntries(_In_ PCARD Card, _In_ PCARD_CONTEXT Context, _In_ UINT64 Commands)
{
    const CARD_COMMAND *Command = &Card->Command;
    BOOLEAN Repeat = (Command->Op == CMD_REPEAT);
    UINT64 Target = Command->A + Command->C * sizeof(UINT64);
    UINT64 Left = Command->D;
    PUINT64 Pointer;
    ULONG Count, i;

    if (Left == 0 || (!Repeat && Left > RTL_NUMBER_OF(Card->Entries)))
        return FALSE;
    if (!CardAccess(Card, Context, Commands + sizeof(*Command), Card->Entries,
                    (Repeat ? 1 : (SIZE_T)Left) * sizeof(UINT64), FALSE))
    {
        return FALSE;
    }
    for (i = 1; Repeat && i < RTL_NUMBER_OF(Card->Entries); ++i)
        Card->Entries[i] = Card->Entries[0];

    while (Left != 0)
    {
        Count = (ULONG)min(Left, (PAGE_SIZE - (Target & (PAGE_SIZE - 1))) / sizeof(UINT64));
        if (Command->B == BY_ADDRESS)
        {
            if (!CardAccess(Card, Context, Target, Card->Entries + (Repeat ? 0 : Command->D - Left),
                            Count * sizeof(UINT64), TRUE))
            {
                return FALSE;
            }
        }
        else
        {
            Pointer = CardPhysical(Card, Command->B == 0, Target);
            if (Pointer == NULL)
                return FALSE;
            RtlCopyMemory(Pointer, Card->Entries + (Repeat ? 0 : Command->D - Left), Count * sizeof(UINT64));
        }
        Target += Count * sizeof(UINT64);
        Left -= Count;
    }
    return TRUE;
}

static VOID
CardForget(_In_ PCARD Card, _In_opt_ const CARD_COMMAND *Command)
{
    ULONG i;

    for (i = 0; i < TLB_SIZE; ++i)
    {
        CARD_TLB *Tlb = &Card->Tlb[i];

        if (Command != NULL &&
            (Tlb->Root.SegmentOffset != Command->C || Tlb->Root.SegmentId != Command->D ||
             (Command->B != 0 && ((Tlb->Page << PAGE_SHIFT) < Command->A || (Tlb->Page << PAGE_SHIFT) >= Command->B))))
        {
            continue;
        }
        Tlb->Used = FALSE;
    }
}

/* FALSE: it touched what it shouldn't have. */
static BOOLEAN
CardRun(_In_ PCARD Card, _In_ const CARD_JOB *Job)
{
    PCARD_CONTEXT Context = Job->Context;
    const CARD_COMMAND *Command = &Card->Command;
    UINT64 Address = Job->Address, End = Job->Address + Job->Size, Done;
    LARGE_INTEGER Nap;
    SIZE_T Part;
    ULONG i;

    while (Address < End && !Card->Abort)
    {
        if (End - Address < sizeof(*Command) ||
            !CardAccess(Card, Context, Address, &Card->Command, sizeof(*Command), FALSE) ||
            Command->Size < sizeof(*Command) || Command->Size > End - Address)
        {
            DbgPrint("MMUCARD: no command at 0x%I64x\n", Address);
            return FALSE;
        }
        if (Command->Op >= CMD_SETPTE && !Context->System)
            return FALSE;

        switch (Command->Op)
        {
            case CMD_NOP:
                break;

            case CMD_FILL:
                for (i = 0; i < PAGE_SIZE / sizeof(UINT64); ++i)
                    ((PUINT64)Card->Bounce)[i] = Command->C;
                for (Done = 0; Done < Command->B && !Card->Abort; Done += Part)
                {
                    Part = (SIZE_T)min(PAGE_SIZE, Command->B - Done);
                    if (!CardAccess(Card, Context, Command->A + Done, Card->Bounce, Part, TRUE))
                        return FALSE;
                }
                break;

            case CMD_COPY:
                for (Done = 0; Done < Command->C && !Card->Abort; Done += Part)
                {
                    Part = (SIZE_T)min(PAGE_SIZE, Command->C - Done);
                    if (!CardAccess(Card, Context, Command->B + Done, Card->Bounce, Part, FALSE) ||
                        !CardAccess(Card, Context, Command->A + Done, Card->Bounce, Part, TRUE))
                    {
                        return FALSE;
                    }
                }
                break;

            case CMD_SLEEP:
            case CMD_HANG:
                Nap.QuadPart = -10000LL;
                for (Done = 0; !Card->Abort && !Card->Stop && (Command->Op == CMD_HANG || Done < Command->A); Done += 10)
                {
                    Nap.QuadPart = -100000LL;
                    KeDelayExecutionThread(KernelMode, FALSE, &Nap);
                }
                break;

            case CMD_SETPTE:
            case CMD_REPEAT:
                if (!CardWriteEntries(Card, Context, Address))
                    return FALSE;
                break;

            case CMD_FLUSH:
                CardForget(Card, Command);
                Card->Diary.Flushes++;
                break;

            default:
                return FALSE;
        }
        Address += Command->Size;
    }
    return TRUE;
}

static VOID NTAPI
CardThread(_In_ PVOID Argument)
{
    PCARD Card = Argument;
    BOOLEAN Good, Have;
    CARD_JOB Job;
    KIRQL OldIrql;

    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    while (!Card->Stop)
    {
        KeWaitForSingleObject(&Card->Work, Executive, KernelMode, FALSE, NULL);
        for (;;)
        {
            KeAcquireSpinLock(&Card->Lock, &OldIrql);
            Have = !Card->Stop && !Card->Halted && !Card->Abort && Card->Head != Card->Tail;
            if (Have)
            {
                Job = Card->Queue[Card->Head++ % QUEUE_SIZE];
                Card->LastTaken = Job.Fence;
                Card->Busy = TRUE;
            }
            KeReleaseSpinLock(&Card->Lock, OldIrql);
            if (!Have)
                break;

            Good = CardRun(Card, &Job);

            KeAcquireSpinLock(&Card->Lock, &OldIrql);
            if (!Card->Abort)
            {
                if (Job.Context->System)
                    Card->Diary.PagingJobs++;
                else
                    Card->Diary.Jobs++;
                if (Good)
                {
                    InterlockedExchange(&Card->Completed, (LONG)Job.Fence);
                }
                else
                {
                    Card->Diary.Faults++;
                    if (Job.Context->System)
                        Card->Diary.PagingFaults++;
                    Card->Halted = TRUE;
                    Card->FaultFence = Job.Fence;
                    InterlockedExchange(&Card->FaultPending, 1);
                }
                WRITE_REGISTER_ULONG((PULONG)(Card->Registers + EDU_RAISE), 1);
            }
            Card->Busy = FALSE;
            KeReleaseSpinLock(&Card->Lock, OldIrql);
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* Stops whatever it does and empties the queue. */
static VOID
CardAbort(_In_ PCARD Card)
{
    LARGE_INTEGER Nap;
    KIRQL OldIrql;
    BOOLEAN Busy;

    Nap.QuadPart = -10000LL;
    Card->Abort = TRUE;
    do
    {
        KeAcquireSpinLock(&Card->Lock, &OldIrql);
        Busy = Card->Busy;
        if (!Busy)
            Card->Head = Card->Tail;
        KeReleaseSpinLock(&Card->Lock, OldIrql);
        if (Busy)
            KeDelayExecutionThread(KernelMode, FALSE, &Nap);
    } while (Busy);
    CardForget(Card, NULL);
    Card->FaultPending = 0;
    Card->Halted = FALSE;
}

/* START AND STOP *************************************************************/

static NTSTATUS APIENTRY
MmuCardAddDevice(_In_ CONST PDEVICE_OBJECT PhysicalDeviceObject, _Outptr_ PVOID *MiniportDeviceContext)
{
    PCARD Card = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Card), TAG_CARD);

    if (Card == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Card, sizeof(*Card));
    Card->Pdo = PhysicalDeviceObject;
    KeInitializeSpinLock(&Card->Lock);
    KeInitializeEvent(&Card->Work, SynchronizationEvent, FALSE);
    *MiniportDeviceContext = Card;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardStopDevice(_In_ PVOID MiniportDeviceContext)
{
    PCARD Card = MiniportDeviceContext;
    ULONG i;

    if (Card->Thread != NULL)
    {
        Card->Stop = TRUE;
        KeSetEvent(&Card->Work, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Card->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Card->Thread);
        Card->Thread = NULL;
    }
    for (i = 0; i < MAP_SIZE; ++i)
    {
        if (Card->Map[i].Address != NULL)
            MmUnmapIoSpace(Card->Map[i].Address, PAGE_SIZE);
        Card->Map[i].Address = NULL;
    }
    if (Card->Registers != NULL)
        Card->Dxgk.DxgkCbUnmapMemory(Card->Dxgk.DeviceHandle, Card->Registers);
    Card->Registers = NULL;
    if (Card->Video != NULL)
        MmFreeContiguousMemorySpecifyCache(Card->Video, Card->VideoSize, MmCached);
    Card->Video = NULL;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardStartDevice(
    _In_ PVOID MiniportDeviceContext,
    _In_ PDXGK_START_INFO DxgkStartInfo,
    _In_ PDXGK_INTERFACE DxgkInterface,
    _Out_ PULONG NumberOfVideoPresentSources,
    _Out_ PULONG NumberOfChildren)
{
    PCARD Card = MiniportDeviceContext;
    PCM_PARTIAL_RESOURCE_LIST List;
    PHYSICAL_ADDRESS Zero, Highest;
    DXGK_DEVICE_INFO Info;
    HANDLE ThreadHandle;
    ULONG Address, Size, i;
    NTSTATUS Status;

    Card->Dxgk = *DxgkInterface;
    *NumberOfVideoPresentSources = 0;
    *NumberOfChildren = 0;

    Status = IoGetDeviceProperty(Card->Pdo, DevicePropertyAddress, sizeof(Address), &Address, &Size);
    if (!NT_SUCCESS(Status))
        return Status;
    i = (Address >> 16) - FIRST_SLOT;
    if (i >= RTL_NUMBER_OF(Configs))
        i = 0;
    Card->Config = &Configs[i];
    Card->Diary.Config = i;
    Card->Diary.UpdateMode = Card->Config->Mode;
    Card->Diary.Levels = Card->Config->Levels;

    Status = Card->Dxgk.DxgkCbGetDeviceInformation(Card->Dxgk.DeviceHandle, &Info);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Info.TranslatedResourceList == NULL || Info.TranslatedResourceList->Count == 0)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    List = &Info.TranslatedResourceList->List[0].PartialResourceList;
    for (i = 0; i < List->Count && Card->Registers == NULL; ++i)
    {
        if (List->PartialDescriptors[i].Type == CmResourceTypeMemory)
        {
            Card->Dxgk.DxgkCbMapMemory(Card->Dxgk.DeviceHandle, List->PartialDescriptors[i].u.Memory.Start,
                                       PAGE_SIZE, FALSE, FALSE, MmNonCached, (PVOID *)&Card->Registers);
        }
    }

    Zero.QuadPart = 0;
    Highest.QuadPart = MAXULONG;
    Card->VideoSize = (SIZE_T)Card->Config->MegaBytes << 20;
    Card->Video = MmAllocateContiguousMemorySpecifyCache(Card->VideoSize, Zero, Highest, Zero, MmCached);
    if (Card->Registers == NULL || Card->Video == NULL)
    {
        DbgPrint("MMUCARD: registers %p, memory %p\n", Card->Registers, Card->Video);
        MmuCardStopDevice(Card);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Card->VideoPhysical = MmGetPhysicalAddress(Card->Video);
    Card->Diary.VideoMemory = Card->VideoSize;
    RtlFillMemory(Card->Video, Card->VideoSize, 0xDD);

    Card->Stop = FALSE;
    Status = PsCreateSystemThread(&ThreadHandle, THREAD_ALL_ACCESS, NULL, NULL, NULL, CardThread, Card);
    if (!NT_SUCCESS(Status))
    {
        MmuCardStopDevice(Card);
        return Status;
    }
    ObReferenceObjectByHandle(ThreadHandle, THREAD_ALL_ACCESS, NULL, KernelMode, (PVOID *)&Card->Thread, NULL);
    ZwClose(ThreadHandle);
    DbgPrint("MMUCARD: kind %lu: %u levels, tables written by %s, %lu MB\n", Card->Diary.Config, Card->Config->Levels,
             Card->Config->Mode == DXGK_PAGETABLEUPDATE_CPU_VIRTUAL ? "the CPU" :
             Card->Config->Mode == DXGK_PAGETABLEUPDATE_GPU_VIRTUAL ? "GPU address" : "physical address",
             (ULONG)(Card->VideoSize >> 20));
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardRemoveDevice(_In_ PVOID MiniportDeviceContext)
{
    ExFreePoolWithTag(MiniportDeviceContext, TAG_CARD);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardDispatchIoRequest(
    _In_ PVOID MiniportDeviceContext,
    _In_ ULONG VidPnSourceId,
    _In_ PVIDEO_REQUEST_PACKET VideoRequestPacket)
{
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY
MmuCardSetPowerState(
    _In_ PVOID MiniportDeviceContext,
    _In_ ULONG DeviceUid,
    _In_ DEVICE_POWER_STATE DevicePowerState,
    _In_ POWER_ACTION ActionType)
{
    return STATUS_SUCCESS;
}

static VOID APIENTRY
MmuCardResetDevice(_In_ PVOID MiniportDeviceContext)
{
}

static VOID APIENTRY
MmuCardUnload(VOID)
{
}

static BOOLEAN APIENTRY
MmuCardInterrupt(_In_ PVOID MiniportDeviceContext, _In_ ULONG MessageNumber)
{
    PCARD Card = MiniportDeviceContext;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA Data;
    ULONG Reason;
    LONG Completed;

    if (Card->Registers == NULL)
        return FALSE;
    Reason = READ_REGISTER_ULONG((PULONG)(Card->Registers + EDU_STATUS));
    if (Reason == 0)
        return FALSE;
    WRITE_REGISTER_ULONG((PULONG)(Card->Registers + EDU_ACK), Reason);

    Completed = Card->Completed;
    if (Completed != Card->Reported)
    {
        Card->Reported = Completed;
        RtlZeroMemory(&Data, sizeof(Data));
        Data.InterruptType = DXGK_INTERRUPT_DMA_COMPLETED;
        Data.DmaCompleted.SubmissionFenceId = (UINT)Completed;
        Card->Dxgk.DxgkCbNotifyInterrupt(Card->Dxgk.DeviceHandle, &Data);
    }
    if (InterlockedExchange(&Card->FaultPending, 0))
    {
        RtlZeroMemory(&Data, sizeof(Data));
        Data.InterruptType = DXGK_INTERRUPT_DMA_PAGE_FAULTED;
        Data.DmaPageFaulted.FaultedFenceId = Card->FaultFence;
        Card->Dxgk.DxgkCbNotifyInterrupt(Card->Dxgk.DeviceHandle, &Data);
    }
    Card->Dxgk.DxgkCbQueueDpc(Card->Dxgk.DeviceHandle);
    return TRUE;
}

static VOID APIENTRY
MmuCardDpc(_In_ PVOID MiniportDeviceContext)
{
    PCARD Card = MiniportDeviceContext;

    Card->Dxgk.DxgkCbNotifyDpc(Card->Dxgk.DeviceHandle);
}

/* WHAT KIND OF CARD **********************************************************/

static VOID
MmuCardDescribeSegment(_In_ PCARD Card, _Out_ DXGK_SEGMENTDESCRIPTOR4 *Segment)
{
    RtlZeroMemory(Segment, sizeof(*Segment));
    Segment->Size = Card->VideoSize;
    Segment->CommitLimit = Card->VideoSize;
    if (!Card->Config->Hidden)
    {
        Segment->Flags.CpuVisible = 1;
        Segment->CpuTranslatedAddress = Card->VideoPhysical;
    }
}

static NTSTATUS APIENTRY
MmuCardQueryAdapterInfo(_In_ PVOID MiniportDeviceContext, _In_ CONST DXGKARG_QUERYADAPTERINFO *Query)
{
    PCARD Card = MiniportDeviceContext;
    const CARD_CONFIG *Config = Card->Config;

    switch (Query->Type)
    {
        case DXGKQAITYPE_DRIVERCAPS:
        {
            DXGK_DRIVERCAPS *Caps = Query->pOutputData;

            if (Query->OutputDataSize < sizeof(*Caps))
                return STATUS_BUFFER_TOO_SMALL;
            RtlZeroMemory(Caps, sizeof(*Caps));
            Caps->HighestAcceptableAddress.QuadPart = (1ULL << 40) - 1;
            Caps->SchedulingCaps.MultiEngineAware = 1;
            Caps->MemoryManagementCaps.VirtualAddressingSupported = 1;
            Caps->MemoryManagementCaps.GpuMmuSupported = 1;
            Caps->GpuEngineTopology.NbAsymetricProcessingNodes = 1;
            Caps->WDDMVersion = DXGKDDI_WDDMv2_0;
            Caps->SupportNonVGA = TRUE;
            Caps->MiscCaps.ComputeOnly = 1;
            return STATUS_SUCCESS;
        }

        case DXGKQAITYPE_QUERYSEGMENT4:
        {
            DXGK_QUERYSEGMENTOUT4 *Out = Query->pOutputData;

            if (Query->OutputDataSize < sizeof(*Out))
                return STATUS_BUFFER_TOO_SMALL;
            Out->NbSegment = 1;
            Out->PagingBufferSegmentId = 0;
            Out->PagingBufferSize = (SIZE_T)Config->PagingBuffer << 10;
            Out->PagingBufferPrivateDataSize = sizeof(CARD_JOB_DATA);
            if (Out->pSegmentDescriptor != NULL)
                MmuCardDescribeSegment(Card, (DXGK_SEGMENTDESCRIPTOR4 *)Out->pSegmentDescriptor);
            return STATUS_SUCCESS;
        }

        case DXGKQAITYPE_GPUMMUCAPS:
        {
            DXGK_GPUMMUCAPS *Caps = Query->pOutputData;

            if (Query->OutputDataSize < sizeof(*Caps))
                return STATUS_BUFFER_TOO_SMALL;
            RtlZeroMemory(Caps, sizeof(*Caps));
            Caps->ReadOnlyMemorySupported = 1;
            Caps->ZeroInPteSupported = 1;
            Caps->ExplicitPageTableInvalidation = Config->TakeBack;
            Caps->PageTableUpdateMode = Config->Mode;
            Caps->VirtualAddressBitCount = Config->Levels == 4 ? 48 : 40;
            Caps->PageTableLevelCount = Config->Levels;
            return STATUS_SUCCESS;
        }

        case DXGKQAITYPE_PAGETABLELEVELDESC:
        {
            const DXGK_QUERYPAGETABLELEVELDESCIN *In = Query->pInputData;
            DXGK_PAGE_TABLE_LEVEL_DESC *Level = Query->pOutputData;

            if (Query->OutputDataSize < sizeof(*Level) || Query->InputDataSize < sizeof(*In))
                return STATUS_BUFFER_TOO_SMALL;
            if (In->LevelIndex >= Config->Levels)
                return STATUS_INVALID_PARAMETER;
            RtlZeroMemory(Level, sizeof(*Level));
            Level->PageTableSegmentId = Config->TableSegment;
            Level->PagingProcessPageTableSegmentId = Config->PagingSegment;
            if (Config->Bits[In->LevelIndex] != 0)
            {
                Level->PageTableIndexBitCount = Config->Bits[In->LevelIndex];
                Level->PageTableSizeInBytes = sizeof(UINT64) << Config->Bits[In->LevelIndex];
                Level->PageTableAlignmentInBytes = Level->PageTableSizeInBytes;
            }
            return STATUS_SUCCESS;
        }

        default:
            return STATUS_NOT_SUPPORTED;
    }
}

static SIZE_T APIENTRY
MmuCardGetRootPageTableSize(_In_ HANDLE hAdapter, _Inout_ DXGKARG_GETROOTPAGETABLESIZE *Arguments)
{
    return Arguments->NumberOfPte * sizeof(UINT64);
}

/* PROCESSES, DEVICES, CONTEXTS, ALLOCATIONS **********************************/

static NTSTATUS APIENTRY
MmuCardCreateProcess(_In_ HANDLE hAdapter, _Inout_ DXGKARG_CREATEPROCESS *Arguments)
{
    NTSTATUS (APIENTRY *Reserve)(HANDLE, DXGKARGCB_RESERVEGPUVIRTUALADDRESSRANGE *);
    DXGKARGCB_RESERVEGPUVIRTUALADDRESSRANGE Range;
    PCARD Card = hAdapter;
    PCARD_PROCESS Process;
    NTSTATUS Status;

    Process = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Process), TAG_CARD);
    if (Process == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Process->hDxgkProcess = Arguments->hDxgkProcess;
    Process->System = Arguments->Flags.SystemProcess;

    /* Some addresses for ourselves, one leaf table's worth. */
    *(PVOID *)&Reserve = Card->Dxgk.DxgkCbReserveGpuVirtualAddressRange;
    RtlZeroMemory(&Range, sizeof(Range));
    Range.hDxgkProcess = Arguments->hDxgkProcess;
    Range.SizeInBytes = (UINT64)PAGE_SIZE << Card->Config->Bits[0];
    Status = Reserve(Card->Dxgk.DeviceHandle, &Range);
    if (!NT_SUCCESS(Status) || Range.StartVirtualAddress == 0)
        BAD_CALL(Card, "no addresses for the driver: 0x%08lx\n", Status);
    if (!Process->System)
    {
        Card->Diary.DriverRange = Range.StartVirtualAddress;
        Card->Diary.DriverRangeSize = Range.SizeInBytes;
    }

    InterlockedIncrement((PLONG)&Card->Diary.Processes);
    Arguments->hKmdProcess = Process;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardDestroyProcess(_In_ HANDLE hAdapter, _In_ HANDLE hKmdProcess)
{
    PCARD Card = hAdapter;

    InterlockedDecrement((PLONG)&Card->Diary.Processes);
    ExFreePoolWithTag(hKmdProcess, TAG_CARD);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardCreateDevice(_In_ PVOID MiniportDeviceContext, _Inout_ PDXGKARG_CREATEDEVICE Arguments)
{
    PCARD Card = MiniportDeviceContext;
    PCARD_DEVICE Device;

    if (Arguments->hKmdProcess == NULL)
    {
        BAD_CALL(Card, "a device without a process\n");
        return STATUS_INVALID_PARAMETER;
    }
    Device = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Device), TAG_CARD);
    if (Device == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Device->Card = Card;
    Device->Process = Arguments->hKmdProcess;
    if (Device->Process->System != Arguments->Flags.SystemDevice)
        BAD_CALL(Card, "system device and process don't match\n");
    Arguments->hDevice = Device;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardDestroyDevice(_In_ PVOID hDevice)
{
    ExFreePoolWithTag(hDevice, TAG_CARD);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardCreateContext(_In_ PVOID hDevice, _Inout_ PDXGKARG_CREATECONTEXT Arguments)
{
    PCARD_DEVICE Device = hDevice;
    PCARD_CONTEXT Context;

    if (!Arguments->Flags.VirtualAddressing)
    {
        BAD_CALL(Device->Card, "a context without addresses\n");
        return STATUS_INVALID_PARAMETER;
    }
    Context = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Context), TAG_CARD);
    if (Context == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Context, sizeof(*Context));
    Context->Device = Device;
    Context->System = Arguments->Flags.SystemContext;
    Arguments->hContext = Context;
    RtlZeroMemory(&Arguments->ContextInfo, sizeof(Arguments->ContextInfo));
    Arguments->ContextInfo.DmaBufferPrivateDataSize = sizeof(CARD_JOB_DATA);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardDestroyContext(_In_ PVOID hContext)
{
    ExFreePoolWithTag(hContext, TAG_CARD);
    return STATUS_SUCCESS;
}

static VOID APIENTRY
MmuCardSetRootPageTable(_In_ HANDLE hAdapter, _In_ CONST DXGKARG_SETROOTPAGETABLE *Arguments)
{
    PCARD_CONTEXT Context = Arguments->hContext;

    Context->Root = Arguments->Address;
    Context->RootEntries = Arguments->NumEntries;
}

static NTSTATUS APIENTRY
MmuCardCreateAllocation(_In_ PVOID MiniportDeviceContext, _Inout_ PDXGKARG_CREATEALLOCATION Arguments)
{
    PCARD Card = MiniportDeviceContext;
    UINT i;

    for (i = 0; i < Arguments->NumAllocations; ++i)
    {
        DXGK_ALLOCATIONINFO *Info = &Arguments->pAllocationInfo[i];
        const CARD_ALLOC_DATA *Data = Info->pPrivateDriverData;
        PULONG Handle;

        if (Data == NULL || Info->PrivateDriverDataSize < sizeof(*Data) || Data->Size == 0 ||
            Data->Size > (1ULL << 30))
        {
            return STATUS_INVALID_PARAMETER;
        }
        Handle = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Handle), TAG_CARD);
        if (Handle == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;
        *Handle = TAG_CARD;
        Info->hAllocation = Handle;
        Info->Size = (SIZE_T)Data->Size;
        Info->Alignment = PAGE_SIZE;
        Info->Flags.Value = 0;
        Info->Flags.CpuVisible = (Data->Flags & ALLOC_VISIBLE) != 0;
        /* Bit 0 is segment 1, the card's memory; the bit after the last one is the PC's. */
        Info->SupportedReadSegmentSet = (Data->Flags & ALLOC_SYSTEM) ? 2 : 1;
        Info->SupportedWriteSegmentSet = Info->SupportedReadSegmentSet;
        Info->PreferredSegment.Value = 0;
        Info->HintedBank.Value = 0;
        Info->EvictionSegmentSet = 0;
    }
    UNREFERENCED_PARAMETER(Card);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardDestroyAllocation(_In_ PVOID MiniportDeviceContext, _In_ CONST DXGKARG_DESTROYALLOCATION *Arguments)
{
    UINT i;

    for (i = 0; i < Arguments->NumAllocations; ++i)
        ExFreePoolWithTag(Arguments->pAllocationList[i], TAG_CARD);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardOpenAllocation(_In_ PVOID hDevice, _In_ CONST DXGKARG_OPENALLOCATION *Arguments)
{
    UINT i;

    for (i = 0; i < Arguments->NumAllocations; ++i)
        Arguments->pOpenAllocation[i].hDeviceSpecificAllocation = hDevice;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardCloseAllocation(_In_ PVOID hDevice, _In_ CONST DXGKARG_CLOSEALLOCATION *Arguments)
{
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardEscape(_In_ PVOID MiniportDeviceContext, _In_ CONST DXGKARG_ESCAPE *Escape)
{
    PCARD Card = MiniportDeviceContext;
    CARD_DIARY *Diary = Escape->pPrivateDriverData;

    if (Diary == NULL || Escape->PrivateDriverDataSize < sizeof(*Diary) || Diary->Magic != ESCAPE_MAGIC)
        return STATUS_INVALID_PARAMETER;
    *Diary = Card->Diary;
    Diary->Magic = ESCAPE_MAGIC;
    return STATUS_SUCCESS;
}

/* PAGING *********************************************************************/

static UINT64
MmuCardEntry(_In_ PCARD Card, _In_ UINT Level, _In_ const DXGK_PTE *Entry)
{
    UINT64 Hw = HW_VALID;

    if (!Entry->Valid)
        return 0;
    if (Entry->LargePage || Entry->Segment > 1 || (Level != 0 && Entry->Zero) ||
        (Entry->PageAddress & ~HW_ADDRESS) != 0 ||
        (Entry->Segment == 1 && Entry->PageAddress >= Card->VideoSize))
    {
        Card->Diary.BadEntries++;
        DbgPrint("MMUCARD: entry 0x%I64x 0x%I64x for level %u?\n", Entry->Flags, Entry->PageAddress, Level);
        return 0;
    }
    if (Entry->Zero)
        return Hw | HW_ZERO | HW_WRITE;
    if (!Entry->ReadOnly)
        Hw |= HW_WRITE;
    if (Entry->Segment == 0)
        Hw |= HW_SYSTEM;
    return Hw | Entry->PageAddress;
}

/* NULL: the buffer is full. */
static CARD_COMMAND *
MmuCardPut(_Inout_ PDXGKARG_BUILDPAGINGBUFFER Arguments, _In_ UINT32 Op, _In_ UINT Extra)
{
    CARD_COMMAND *Command = Arguments->pDmaBuffer;
    UINT Size = sizeof(*Command) + Extra;

    if (Arguments->DmaSize < Size)
        return NULL;
    Command->Op = Op;
    Command->Size = Size;
    Arguments->pDmaBuffer = (PUCHAR)Command + Size;
    Arguments->DmaSize -= Size;
    return Command;
}

static NTSTATUS
MmuCardUpdatePageTable(_In_ PCARD Card, _Inout_ PDXGKARG_BUILDPAGINGBUFFER Arguments)
{
    const DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE *Update = &Arguments->UpdatePageTable;
    UINT Level = Update->PageTableLevel, Count, i;
    BOOLEAN Repeat = Update->Flags.Repeat;
    CARD_COMMAND *Command;
    PUINT64 Table;

    if (Level >= Card->Config->Levels || Update->NumPageTableEntries == 0 ||
        (Level < Card->Config->Levels - 1u &&
         Update->StartIndex + Update->NumPageTableEntries > (1u << Card->Config->Bits[Level])))
    {
        BAD_CALL(Card, "level %u, entries %u + %u\n", Level, Update->StartIndex, Update->NumPageTableEntries);
        return STATUS_INVALID_PARAMETER;
    }
    if (Arguments->pDmaBuffer != NULL && Update->UpdateMode != Card->Config->Mode)
        BAD_CALL(Card, "update mode %d isn't ours\n", Update->UpdateMode);
    if (Arguments->pDmaBuffer == NULL && Update->UpdateMode != DXGK_PAGETABLEUPDATE_CPU_VIRTUAL)
    {
        BAD_CALL(Card, "no buffer, but the card has to do it\n");
        return STATUS_INVALID_PARAMETER;
    }

    if (Update->UpdateMode == DXGK_PAGETABLEUPDATE_CPU_VIRTUAL)
    {
        Table = Update->PageTableAddress.CpuVirtual;
        if (Table == NULL)
        {
            BAD_CALL(Card, "no CPU address for a table\n");
            return STATUS_INVALID_PARAMETER;
        }
        for (i = 0; i < Update->NumPageTableEntries; ++i)
            Table[Update->StartIndex + i] = MmuCardEntry(Card, Level, &Update->pPageTableEntries[Repeat ? 0 : i]);
        Card->Diary.EntriesWritten += Update->NumPageTableEntries;
        return STATUS_SUCCESS;
    }

    while (Arguments->MultipassOffset < Update->NumPageTableEntries)
    {
        Count = Update->NumPageTableEntries - Arguments->MultipassOffset;
        if (!Repeat)
        {
            /* As many as fit. */
            if (Arguments->DmaSize < sizeof(*Command) + sizeof(UINT64))
                return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
            Count = min(Count, (Arguments->DmaSize - sizeof(*Command)) / sizeof(UINT64));
            Count = min(Count, 512);
        }
        Command = MmuCardPut(Arguments, Repeat ? CMD_REPEAT : CMD_SETPTE, (Repeat ? 1 : Count) * sizeof(UINT64));
        if (Command == NULL)
            return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
        if (Update->UpdateMode == DXGK_PAGETABLEUPDATE_GPU_VIRTUAL)
        {
            Command->A = Update->PageTableAddress.GpuVirtual;
            Command->B = BY_ADDRESS;
        }
        else
        {
            Command->A = Update->PageTableAddress.GpuPhysical.SegmentOffset;
            Command->B = Update->PageTableAddress.GpuPhysical.SegmentId;
        }
        Command->C = Update->StartIndex + Arguments->MultipassOffset;
        Command->D = Count;
        for (i = 0; i < (Repeat ? 1 : Count); ++i)
            ((PUINT64)(Command + 1))[i] = MmuCardEntry(Card, Level, &Update->pPageTableEntries[Arguments->MultipassOffset * !Repeat + i]);
        Card->Diary.EntriesWritten += Count;
        Arguments->MultipassOffset += Count;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardBuildPagingBuffer(_In_ PVOID MiniportDeviceContext, _Inout_ PDXGKARG_BUILDPAGINGBUFFER Arguments)
{
    PCARD Card = MiniportDeviceContext;
    CARD_COMMAND *Command;

    if (Arguments->Operation == DXGK_OPERATION_UPDATE_PAGE_TABLE)
        return MmuCardUpdatePageTable(Card, Arguments);

    if (Arguments->pDmaBuffer == NULL)
    {
        BAD_CALL(Card, "operation %d without a buffer\n", Arguments->Operation);
        return STATUS_INVALID_PARAMETER;
    }
    switch (Arguments->Operation)
    {
        case DXGK_OPERATION_VIRTUAL_TRANSFER:
            Command = MmuCardPut(Arguments, CMD_COPY, 0);
            if (Command == NULL)
                return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
            Command->A = Arguments->TransferVirtual.DestinationVirtualAddress;
            Command->B = Arguments->TransferVirtual.SourceVirtualAddress;
            Command->C = Arguments->TransferVirtual.TransferSizeInBytes;
            return STATUS_SUCCESS;

        case DXGK_OPERATION_VIRTUAL_FILL:
            Command = MmuCardPut(Arguments, CMD_FILL, 0);
            if (Command == NULL)
                return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
            Command->A = Arguments->FillVirtual.DestinationVirtualAddress;
            Command->B = Arguments->FillVirtual.FillSizeInBytes;
            Command->C = Arguments->FillVirtual.FillPattern * 0x100000001ULL;
            return STATUS_SUCCESS;

        case DXGK_OPERATION_FLUSH_TLB:
            Command = MmuCardPut(Arguments, CMD_FLUSH, 0);
            if (Command == NULL)
                return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
            Command->A = Arguments->FlushTlb.StartVirtualAddress;
            Command->B = Arguments->FlushTlb.EndVirtualAddress;
            Command->C = Arguments->FlushTlb.RootPageTableAddress.SegmentOffset;
            Command->D = Arguments->FlushTlb.RootPageTableAddress.SegmentId;
            return STATUS_SUCCESS;

        default:
            BAD_CALL(Card, "paging operation %d\n", Arguments->Operation);
            return STATUS_SUCCESS;
    }
}

/* JOBS ***********************************************************************/

static NTSTATUS APIENTRY
MmuCardSubmitCommandVirtual(_In_ HANDLE hAdapter, _In_ CONST DXGKARG_SUBMITCOMMANDVIRTUAL *Arguments)
{
    const CARD_JOB_DATA *Data = Arguments->pDmaBufferPrivateData;
    PCARD_CONTEXT Context = Arguments->hContext;
    PCARD Card = hAdapter;
    CARD_JOB *Job;
    KIRQL OldIrql;

    if (Context == NULL || Context->System != Arguments->Flags.Paging)
    {
        BAD_CALL(Card, "job %u of context %p\n", Arguments->SubmissionFenceId, Context);
        return STATUS_INVALID_PARAMETER;
    }
    /* Checked before it runs: a program's own data. */
    if (!Context->System &&
        (Arguments->DmaBufferUmdPrivateDataSize < sizeof(*Data) || Data->Magic != JOB_MAGIC))
    {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&Card->Lock, &OldIrql);
    if (Card->Tail - Card->Head >= QUEUE_SIZE)
    {
        KeReleaseSpinLock(&Card->Lock, OldIrql);
        BAD_CALL(Card, "too many jobs at once\n");
        return STATUS_INVALID_PARAMETER;
    }
    Job = &Card->Queue[Card->Tail++ % QUEUE_SIZE];
    Job->Context = Context;
    Job->Address = Arguments->DmaBufferVirtualAddress;
    Job->Size = Arguments->DmaBufferSize;
    Job->Fence = Arguments->SubmissionFenceId;
    KeReleaseSpinLock(&Card->Lock, OldIrql);
    KeSetEvent(&Card->Work, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardPreemptCommand(_In_ PVOID MiniportDeviceContext, _In_ CONST DXGKARG_PREEMPTCOMMAND *Arguments)
{
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY
MmuCardQueryCurrentFence(_In_ PVOID MiniportDeviceContext, _Inout_ PDXGKARG_QUERYCURRENTFENCE Arguments)
{
    Arguments->CurrentFence = (UINT)((PCARD)MiniportDeviceContext)->Completed;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardResetEngine(_In_ HANDLE hAdapter, _Inout_ DXGKARG_RESETENGINE *Arguments)
{
    PCARD Card = hAdapter;

    CardAbort(Card);
    Card->Diary.EngineResets++;
    Arguments->LastAbortedFenceId = Card->LastTaken;
    Card->Abort = FALSE;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardResetFromTimeout(_In_ PVOID MiniportDeviceContext)
{
    PCARD Card = MiniportDeviceContext;

    /* Like a real one: what was in its memory is gone. */
    CardAbort(Card);
    Card->Diary.CardResets++;
    RtlFillMemory(Card->Video, Card->VideoSize, 0xDD);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY
MmuCardRestartFromTimeout(_In_ PVOID MiniportDeviceContext)
{
    ((PCARD)MiniportDeviceContext)->Abort = FALSE;
    return STATUS_SUCCESS;
}

/* The one with the slot that says "no engine reset" answers that it can't. */
static NTSTATUS APIENTRY
MmuCardResetEngineMaybe(_In_ HANDLE hAdapter, _Inout_ DXGKARG_RESETENGINE *Arguments)
{
    if (!((PCARD)hAdapter)->Config->ResetEngine)
        return STATUS_NOT_SUPPORTED;
    return MmuCardResetEngine(hAdapter, Arguments);
}

NTSTATUS NTAPI
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    static DRIVER_INITIALIZATION_DATA Data;

    Data.Version = DXGKDDI_INTERFACE_VERSION;
    Data.DxgkDdiAddDevice = (PVOID)MmuCardAddDevice;
    Data.DxgkDdiStartDevice = (PVOID)MmuCardStartDevice;
    Data.DxgkDdiStopDevice = (PVOID)MmuCardStopDevice;
    Data.DxgkDdiRemoveDevice = (PVOID)MmuCardRemoveDevice;
    Data.DxgkDdiDispatchIoRequest = (PVOID)MmuCardDispatchIoRequest;
    Data.DxgkDdiInterruptRoutine = MmuCardInterrupt;
    Data.DxgkDdiDpcRoutine = MmuCardDpc;
    Data.DxgkDdiSetPowerState = (PVOID)MmuCardSetPowerState;
    Data.DxgkDdiResetDevice = MmuCardResetDevice;
    Data.DxgkDdiUnload = MmuCardUnload;
    Data.DxgkDdiQueryAdapterInfo = MmuCardQueryAdapterInfo;
    Data.DxgkDdiCreateDevice = MmuCardCreateDevice;
    Data.DxgkDdiDestroyDevice = MmuCardDestroyDevice;
    Data.DxgkDdiCreateAllocation = MmuCardCreateAllocation;
    Data.DxgkDdiDestroyAllocation = MmuCardDestroyAllocation;
    Data.DxgkDdiOpenAllocation = MmuCardOpenAllocation;
    Data.DxgkDdiCloseAllocation = MmuCardCloseAllocation;
    Data.DxgkDdiBuildPagingBuffer = MmuCardBuildPagingBuffer;
    Data.DxgkDdiPreemptCommand = MmuCardPreemptCommand;
    Data.DxgkDdiQueryCurrentFence = MmuCardQueryCurrentFence;
    Data.DxgkDdiResetFromTimeout = MmuCardResetFromTimeout;
    Data.DxgkDdiRestartFromTimeout = MmuCardRestartFromTimeout;
    Data.DxgkDdiEscape = MmuCardEscape;
    Data.DxgkDdiCreateContext = MmuCardCreateContext;
    Data.DxgkDdiDestroyContext = MmuCardDestroyContext;
    Data.DxgkDdiResetEngine = (PVOID)MmuCardResetEngineMaybe;
    Data.DxgkDdiSubmitCommandVirtual = (PVOID)MmuCardSubmitCommandVirtual;
    Data.DxgkDdiSetRootPageTable = (PVOID)MmuCardSetRootPageTable;
    Data.DxgkDdiGetRootPageTableSize = (PVOID)MmuCardGetRootPageTableSize;
    Data.DxgkDdiCreateProcess = (PVOID)MmuCardCreateProcess;
    Data.DxgkDdiDestroyProcess = (PVOID)MmuCardDestroyProcess;
    return DxgkInitialize(DriverObject, RegistryPath, &Data);
}

/* EOF */
