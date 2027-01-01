/*
 * PROJECT:     PawOS DirectX Graphics Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Page tables for graphics cards with their own addresses (WDDM 2, GpuMmu)
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * Written from Microsoft's public WDDM documentation (the display pages of
 * windows-driver-docs, the d3dkmddi pages of windows-driver-docs-ddi) and what
 * Microsoft's open-source sample driver shows (graphics-driver-samples,
 * compute-only-sample, MIT). No other source.
 *
 * How it works
 * ------------
 * Such a card gives every process an address space of its own, like the CPU.
 * A program maps its allocations wherever it likes and hands the card commands
 * that use those addresses; nothing has to be patched any more. Our part is to
 * keep the page tables behind it.
 *
 *   - Ranges: for each process (DXGKRNL_GPUSPACE) a list of what lies where:
 *     reserved addresses and mapped allocations. This list is the truth, the
 *     page tables only repeat it, so they can be written again at any time.
 *   - Tables: a tree from the root to the leaf tables, made when the first
 *     address in them is used. The miniport says how many levels there are, how
 *     big a table is and which memory it must be in.
 *   - Entries: we describe them as DXGK_PTE, the miniport puts them into the
 *     form its hardware wants (UPDATE_PAGE_TABLE). It names one of three ways
 *     to reach a table: by the CPU, by GPU physical or by GPU virtual address.
 *   - The paging process: our own address space on the card. Copying an
 *     allocation in or out means mapping it there through a window, flushing
 *     the card's memory of old entries (FLUSH_TLB), then VIRTUAL_TRANSFER. Its
 *     own tables are first written by the CPU, without a paging buffer.
 *   - An allocation that isn't in place has invalid entries. The memory manager
 *     says when it moves (DxgkMmuShow, DxgkMmuHide).
 *   - The desktop: what we draw ourselves (DxgkSchedPresent) has a process of its
 *     own, too, the GDI process. Its command buffers are mapped there, and every
 *     allocation it ever drew from or to.
 *
 * Two levels: the documentation lets the root table grow. Ours is made in its
 * final size at once, enough for 64 GB of addresses.
 *
 * Everything here runs at PASSIVE_LEVEL under the scheduler's memory mutex.
 * Each operation waits until the card has done its part.
 *
 * Not here: 64 KB and large pages (cards must manage with 4 KB ones), linked
 * adapters, cards that share the CPU's page tables (IoMmu).
 */

#include "dxgkrnl_private.h"
#include "context.h"
#include "vidmm.h"
#include "sched.h"
#include "gpummu.h"

#define TAG_DXGK_MMU            'uMxD'

#define MMU_BATCH               512                     /* entries per UPDATE_PAGE_TABLE */
#define MMU_CHUNK_PAGES         1024                    /* moved at a time: 4 MB */
#define MMU_ALIGNMENT           0x10000ULL              /* of addresses we choose */
#define MMU_RESIZABLE_LIMIT     (64ULL << 30)           /* two levels: what the root covers */

/* Zero is the documented number of system memory; the sample driver also uses
 * the one after the last segment ("implicit system memory segment"). */
#define MMU_IS_SYSTEM(Adapter, Id)  ((Id) == 0 || (Id) > (Adapter)->SegmentCount)

static PVOID
MmupAllocate(_In_ SIZE_T Size)
{
    PVOID Memory = ExAllocatePoolWithTag(NonPagedPool, Size, TAG_DXGK_MMU);

    if (Memory != NULL)
        RtlZeroMemory(Memory, Size);
    return Memory;
}

/* PAGE TABLES ****************************************************************/

static UINT
MmupIndex(_In_ PDXGKRNL_MMU Mmu, _In_ UINT Level, _In_ UINT64 Address)
{
    UINT64 Index = Address >> Mmu->Shift[Level];

    /* The root takes all that's left, whatever size it has. */
    if (Level + 1 < Mmu->Caps.PageTableLevelCount)
        Index &= (1ULL << Mmu->Levels[Level].PageTableIndexBitCount) - 1;
    return (UINT)Index;
}

static VOID
MmupFreeTable(_In_ PDXGKRNL_ADAPTER Adapter, _In_opt_ PDXGKRNL_PAGETABLE Table)
{
    UINT i;

    if (Table == NULL)
        return;

    if (Table->Children != NULL)
    {
        for (i = 0; i < Table->Entries; ++i)
            MmupFreeTable(Adapter, Table->Children[i]);
        ExFreePoolWithTag(Table->Children, TAG_DXGK_MMU);
    }
    if (Adapter->Sched->Mmu->WindowTable == Table)
        Adapter->Sched->Mmu->WindowTable = NULL;
    if (Table->Place != NULL)
    {
        if (Table->Cpu != NULL)
            MmUnmapIoSpace(Table->Cpu, Table->Size);
        DxgkVidMmFreePlace(Adapter, Table->Place);
    }
    else if (Table->Memory != NULL)
    {
        MmFreeContiguousMemorySpecifyCache(Table->Memory, Table->MemorySize, MmWriteCombined);
    }
    ExFreePoolWithTag(Table, TAG_DXGK_MMU);
}

/* Entries, Size: 0 except for a root of variable size. Its content is garbage. */
static NTSTATUS
MmupAllocateTable(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_ BOOLEAN ForPaging,
    _In_ UINT Level,
    _In_ UINT Entries,
    _In_ SIZE_T Size,
    _Out_ PDXGKRNL_PAGETABLE *OutTable)
{
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    const DXGK_PAGE_TABLE_LEVEL_DESC *Desc = &Mmu->Levels[Level];
    UINT SegmentId = ForPaging ? Desc->PagingProcessPageTableSegmentId : Desc->PageTableSegmentId;
    SIZE_T Alignment = max(Desc->PageTableAlignmentInBytes, PAGE_SIZE);
    PHYSICAL_ADDRESS Zero, Physical;
    PDXGKRNL_PAGETABLE Table;
    SIZE_T Skip;

    *OutTable = NULL;
    Table = MmupAllocate(sizeof(*Table));
    if (Table == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Table->Level = Level;
    Table->Entries = Entries != 0 ? Entries : 1u << Desc->PageTableIndexBitCount;
    Table->Size = ROUND_TO_PAGES(Size != 0 ? Size : Desc->PageTableSizeInBytes);

    if (Level != 0)
    {
        Table->Children = MmupAllocate(Table->Entries * sizeof(*Table->Children));
        if (Table->Children == NULL)
            goto Fail;
    }

    if (MMU_IS_SYSTEM(Adapter, SegmentId))
    {
        Zero.QuadPart = 0;
        /* Contiguous memory starts at a page; anything stricter takes some room. */
        Table->MemorySize = Table->Size + (Alignment - PAGE_SIZE);
        Table->Memory = MmAllocateContiguousMemorySpecifyCache(Table->MemorySize, Zero,
                                                              Adapter->Sched->HighestAddress,
                                                              Zero, MmWriteCombined);
        if (Table->Memory == NULL)
            goto Fail;
        Physical = MmGetPhysicalAddress(Table->Memory);
        Skip = (SIZE_T)(ALIGN_UP_BY((ULONG_PTR)Physical.QuadPart, Alignment) - (ULONG_PTR)Physical.QuadPart);
        Table->Cpu = (PUCHAR)Table->Memory + Skip;
        Table->Address.SegmentOffset = Physical.QuadPart + Skip;
    }
    else
    {
        /* The paging process can't throw anything out, it is what does the throwing. */
        Table->Place = DxgkVidMmAllocatePlace(Adapter, SegmentId, Table->Size, Alignment, !ForPaging);
        if (Table->Place == NULL)
            goto Fail;
        Table->Address.SegmentId = SegmentId;
        Table->Address.SegmentOffset = Table->Place->SegmentOffset;
        /* Only the paging process's own tables have to be open to the CPU. */
        if (ForPaging || Mmu->Caps.PageTableUpdateMode == DXGK_PAGETABLEUPDATE_CPU_VIRTUAL)
        {
            if (DxgkVidMmGetCpuPhysical(Table->Place, &Physical))
                Table->Cpu = MmMapIoSpace(Physical, Table->Size, MmWriteCombined);
            if (Table->Cpu == NULL)
            {
                DXGKRNL_ERR("MmupAllocateTable: the CPU can't reach segment %u\n", SegmentId);
                goto Fail;
            }
        }
    }

    *OutTable = Table;
    return STATUS_SUCCESS;

Fail:
    DXGKRNL_ERR("MmupAllocateTable: no room for a page table, level %u, %Iu bytes, segment %u\n",
                Level, Table->Size, SegmentId);
    MmupFreeTable(Adapter, Table);
    return STATUS_GRAPHICS_NO_VIDEO_MEMORY;
}

/* Hands one operation to the miniport: into the paging buffer, or right now. */
static NTSTATUS
MmupOperation(_In_ PDXGKRNL_ADAPTER Adapter, _Inout_ DXGKARG_BUILDPAGINGBUFFER *Args)
{
    if (Adapter->Sched->Mmu->Immediate)
    {
        NTSTATUS Status;

        /* No buffer: the documented sign for "with the CPU, at once". */
        DxgkSchedEnterDdi(Adapter);
        Status = DXGK_CB_FULL(Adapter, DxgkDdiBuildPagingBuffer)(Adapter->MiniportDeviceContext, Args);
        DxgkSchedLeaveDdi(Adapter);
        return Status;
    }
    return DxgkSchedPagingAdd(Adapter, Args);
}

/* The card must forget what it knows of these addresses. End 0: of all. */
static NTSTATUS
MmupFlushTlb(_In_ PDXGKRNL_GPUSPACE Space, _In_ UINT64 Start, _In_ UINT64 End)
{
    DXGKARG_BUILDPAGINGBUFFER Args;

    if (Space->Adapter->Sched->Mmu->Immediate)
        return STATUS_SUCCESS;      /* nothing has run with these tables yet */

    RtlZeroMemory(&Args, sizeof(Args));
    Args.Operation = DXGK_OPERATION_FLUSH_TLB;
    Args.FlushTlb.RootPageTableAddress = Space->Root->Address;
    Args.FlushTlb.hProcess = Space->hKmdProcess;
    Args.FlushTlb.StartVirtualAddress = Start;
    Args.FlushTlb.EndVirtualAddress = End;
    return MmupOperation(Space->Adapter, &Args);
}

typedef struct _MMU_WRITE
{
    PDXGKRNL_PAGETABLE  Table;
    UINT                StartIndex;
    UINT                Count;
    DXGK_PTE           *Entries;
    BOOLEAN             Repeat;             /* Entries is just one, for all of them */
    BOOLEAN             Initial;
    UINT64              FirstAddress;
    PDXGKVMM_ALLOCATION Allocation;
    UINT64              Offset;
    UINT64              DriverProtection;
} MMU_WRITE;

static NTSTATUS MmupShowTable(_In_ PDXGKRNL_ADAPTER Adapter, _In_ PDXGKRNL_PAGETABLE Table);

static NTSTATUS
MmupWrite(_In_ PDXGKRNL_GPUSPACE Space, _In_ const MMU_WRITE *Write)
{
    PDXGKRNL_ADAPTER Adapter = Space->Adapter;
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    PDXGKRNL_PAGETABLE Table = Write->Table;
    DXGKARG_BUILDPAGINGBUFFER Args;
    NTSTATUS Status;

    RtlZeroMemory(&Args, sizeof(Args));
    Args.Operation = DXGK_OPERATION_UPDATE_PAGE_TABLE;
    Args.UpdatePageTable.PageTableLevel = Table->Level;
    Args.UpdatePageTable.UpdateMode = Mmu->Immediate ? DXGK_PAGETABLEUPDATE_CPU_VIRTUAL
                                                     : Mmu->Caps.PageTableUpdateMode;
    switch (Args.UpdatePageTable.UpdateMode)
    {
        case DXGK_PAGETABLEUPDATE_CPU_VIRTUAL:
            Args.UpdatePageTable.PageTableAddress.CpuVirtual = Table->Cpu;
            break;
        case DXGK_PAGETABLEUPDATE_GPU_PHYSICAL:
            Args.UpdatePageTable.PageTableAddress.GpuPhysical = Table->Address;
            break;
        default:
            if (Table->Window == 0)
            {
                Status = MmupShowTable(Adapter, Table);
                if (!NT_SUCCESS(Status))
                    return Status;
            }
            Args.UpdatePageTable.PageTableAddress.GpuVirtual =
                Table->Window != 0 ? Table->Window : Mmu->TableWindow;
            break;
    }
    Args.UpdatePageTable.pPageTableEntries = Write->Entries;
    Args.UpdatePageTable.StartIndex = Write->StartIndex;
    Args.UpdatePageTable.NumPageTableEntries = Write->Count;
    Args.UpdatePageTable.Flags.Repeat = Write->Repeat;
    Args.UpdatePageTable.Flags.InitialUpdate = Write->Initial;
    Args.UpdatePageTable.hProcess = Space->hKmdProcess;
    Args.UpdatePageTable.FirstPteVirtualAddress = Write->FirstAddress;
    if (Write->Allocation != NULL)
    {
        Args.UpdatePageTable.hAllocation = Write->Allocation->MiniportHandle;
        Args.UpdatePageTable.AllocationOffsetInBytes = Write->Offset;
        Args.UpdatePageTable.DriverProtection = Write->DriverProtection;
    }

    return MmupOperation(Adapter, &Args);
}

/* Every entry of a table invalid: new ones, and some miniports want it at the end, too. */
static NTSTATUS
MmupClearTable(
    _In_ PDXGKRNL_GPUSPACE Space,
    _In_ PDXGKRNL_PAGETABLE Table,
    _In_ UINT64 FirstAddress,
    _In_ BOOLEAN Initial)
{
    DXGK_PTE Invalid;
    MMU_WRITE Write;

    RtlZeroMemory(&Invalid, sizeof(Invalid));
    RtlZeroMemory(&Write, sizeof(Write));
    Write.Table = Table;
    Write.Count = Table->Entries;
    Write.Entries = &Invalid;
    Write.Repeat = TRUE;
    Write.Initial = Initial;
    Write.FirstAddress = FirstAddress;
    return MmupWrite(Space, &Write);
}

/* Child NULL: no table there any more. */
static NTSTATUS
MmupWritePointer(
    _In_ PDXGKRNL_GPUSPACE Space,
    _In_ PDXGKRNL_PAGETABLE Parent,
    _In_ UINT Index,
    _In_opt_ PDXGKRNL_PAGETABLE Child,
    _In_ UINT64 FirstAddress)
{
    DXGK_PTE Pointer;
    MMU_WRITE Write;

    RtlZeroMemory(&Pointer, sizeof(Pointer));
    if (Child != NULL)
    {
        Pointer.Valid = 1;
        Pointer.Segment = Child->Address.SegmentId;
        Pointer.PageTableAddress = Child->Address.SegmentOffset;
    }
    RtlZeroMemory(&Write, sizeof(Write));
    Write.Table = Parent;
    Write.StartIndex = Index;
    Write.Count = 1;
    Write.Entries = &Pointer;
    Write.FirstAddress = FirstAddress;
    return MmupWrite(Space, &Write);
}

/* The leaf table for an address. *Leaf is NULL if there is none and Create is FALSE. */
static NTSTATUS
MmupGetLeaf(
    _In_ PDXGKRNL_GPUSPACE Space,
    _In_ UINT64 Address,
    _In_ BOOLEAN Create,
    _Out_ PDXGKRNL_PAGETABLE *Leaf)
{
    PDXGKRNL_ADAPTER Adapter = Space->Adapter;
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    PDXGKRNL_PAGETABLE Table = Space->Root, Child;
    UINT64 First;
    NTSTATUS Status;
    UINT Index;

    *Leaf = NULL;
    while (Table->Level != 0)
    {
        Index = MmupIndex(Mmu, Table->Level, Address);
        if (Index >= Table->Entries)
            return STATUS_INVALID_PARAMETER;
        Child = Table->Children[Index];
        if (Child == NULL)
        {
            if (!Create)
                return STATUS_SUCCESS;

            Status = MmupAllocateTable(Adapter, Space == Mmu->System, Table->Level - 1, 0, 0, &Child);
            if (!NT_SUCCESS(Status))
                return Status;
            /* Empty first, then known to the card. */
            First = Address & ~((1ULL << Mmu->Shift[Table->Level]) - 1);
            Status = MmupClearTable(Space, Child, First, TRUE);
            if (NT_SUCCESS(Status))
                Status = MmupWritePointer(Space, Table, Index, Child, First);
            if (!NT_SUCCESS(Status))
            {
                /* What was written so far may still lie in the paging buffer. */
                DxgkSchedPagingFlush(Adapter);
                MmupWritePointer(Space, Table, Index, NULL, First);
                DxgkSchedPagingFlush(Adapter);
                MmupFreeTable(Adapter, Child);
                return Status;
            }
            Table->Children[Index] = Child;
        }
        Table = Child;
    }
    *Leaf = Table;
    return STATUS_SUCCESS;
}

/* THE PAGING PROCESS'S WINDOWS ***********************************************/

/* Maps pages into a window. SegmentId 0: the system memory at Memory. */
static NTSTATUS
MmupOpenWindow(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_ UINT64 Window,
    _In_ UINT SegmentId,
    _In_ UINT64 SegmentOffset,
    _In_opt_ PVOID Memory,
    _In_ UINT Pages)
{
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    UINT64 Address = Window;
    MMU_WRITE Write;
    NTSTATUS Status;
    UINT Done, i;

    RtlZeroMemory(&Write, sizeof(Write));
    for (Done = 0; Done < Pages; Done += Write.Count)
    {
        Status = MmupGetLeaf(Mmu->System, Address, FALSE, &Write.Table);
        if (!NT_SUCCESS(Status) || Write.Table == NULL)
            return STATUS_INTERNAL_ERROR;

        Write.StartIndex = MmupIndex(Mmu, 0, Address);
        Write.Count = min(min(Pages - Done, MMU_BATCH), Write.Table->Entries - Write.StartIndex);
        Write.Entries = Mmu->WindowEntries;
        Write.FirstAddress = Address;
        for (i = 0; i < Write.Count; ++i)
        {
            DXGK_PTE *Entry = &Mmu->WindowEntries[i];
            UINT64 Offset = (UINT64)(Done + i) << PAGE_SHIFT;

            RtlZeroMemory(Entry, sizeof(*Entry));
            Entry->Valid = 1;
            Entry->Segment = SegmentId;
            if (Memory != NULL)
            {
                Entry->CacheCoherent = Mmu->Caps.CacheCoherentMemorySupported;
                Entry->PageAddress = MmGetPhysicalAddress((PUCHAR)Memory + Offset).QuadPart;
            }
            else
            {
                Entry->PageAddress = SegmentOffset + Offset;
            }
        }
        Status = MmupWrite(Mmu->System, &Write);
        if (!NT_SUCCESS(Status))
            return Status;
        Address += (UINT64)Write.Count << PAGE_SHIFT;
    }
    return MmupFlushTlb(Mmu->System, Window, Address);
}

/* Opens the window for page tables. They are physically contiguous. */
static NTSTATUS
MmupShowTable(_In_ PDXGKRNL_ADAPTER Adapter, _In_ PDXGKRNL_PAGETABLE Table)
{
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    NTSTATUS Status;

    if (Mmu->WindowTable == Table)
        return STATUS_SUCCESS;

    Mmu->WindowTable = NULL;
    /* Segment 0 takes an address here, too: it is the physical one. */
    Status = MmupOpenWindow(Adapter, Mmu->TableWindow, Table->Address.SegmentId,
                            Table->Address.SegmentOffset, NULL,
                            (UINT)(Table->Size >> PAGE_SHIFT));
    if (NT_SUCCESS(Status))
        Mmu->WindowTable = Table;
    return Status;
}

/* Where in the paging process the leaf table for one of its windows lies. */
static UINT64
MmupTableOfWindow(_In_ PDXGKRNL_MMU Mmu, _In_ UINT64 Window)
{
    PDXGKRNL_PAGETABLE Leaf;

    if (!NT_SUCCESS(MmupGetLeaf(Mmu->System, Window, FALSE, &Leaf)) || Leaf == NULL)
        return 0;
    return Leaf->Window;
}

/* MOVING ALLOCATIONS *********************************************************/

NTSTATUS
DxgkMmuTransfer(_In_ PDXGKVMM_ALLOCATION Allocation, _In_ BOOLEAN ToSegment)
{
    PDXGKRNL_ADAPTER Adapter = Allocation->Adapter;
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    UINT64 Pages = BYTES_TO_PAGES(Allocation->Size), Done;
    DXGKARG_BUILDPAGINGBUFFER Args;
    NTSTATUS Status = STATUS_SUCCESS;
    UINT64 Offset;
    UINT Count;

    for (Done = 0; Done < Pages && NT_SUCCESS(Status); Done += Count)
    {
        Count = (UINT)min(Pages - Done, MMU_CHUNK_PAGES);
        Offset = Done << PAGE_SHIFT;

        Status = MmupOpenWindow(Adapter, ToSegment ? Mmu->Destination : Mmu->Source,
                                Allocation->SegmentId, Allocation->SegmentOffset + Offset, NULL, Count);
        if (NT_SUCCESS(Status))
            Status = MmupOpenWindow(Adapter, ToSegment ? Mmu->Source : Mmu->Destination,
                                    0, 0, (PUCHAR)Allocation->SystemMemory + Offset, Count);
        if (!NT_SUCCESS(Status))
            break;

        RtlZeroMemory(&Args, sizeof(Args));
        Args.Operation = DXGK_OPERATION_VIRTUAL_TRANSFER;
        Args.TransferVirtual.hAllocation = Allocation->MiniportHandle;
        Args.TransferVirtual.AllocationOffsetInBytes = Offset;
        Args.TransferVirtual.TransferSizeInBytes = (UINT64)Count << PAGE_SHIFT;
        Args.TransferVirtual.SourceVirtualAddress = Mmu->Source;
        Args.TransferVirtual.DestinationVirtualAddress = Mmu->Destination;
        Args.TransferVirtual.TransferDirection = ToSegment ? DXGK_MEMORY_TRANSFER_SYSTEM_TO_LOCAL
                                                           : DXGK_MEMORY_TRANSFER_LOCAL_TO_SYSTEM;
        Args.TransferVirtual.DestinationPageTable = MmupTableOfWindow(Mmu, Mmu->Destination);
        if (ToSegment || Mmu->Caps.LegacyBehaviors.SourcePageTableVaInTransfer)
            Args.TransferVirtual.SourcePageTable = MmupTableOfWindow(Mmu, Mmu->Source);
        Status = DxgkSchedPagingAdd(Adapter, &Args);
        /* The windows are needed again: it has to be over before the next round. */
        if (NT_SUCCESS(Status))
            Status = DxgkSchedPagingFlush(Adapter);
    }
    return Status;
}

NTSTATUS
DxgkMmuFill(_In_ PDXGKVMM_ALLOCATION Allocation)
{
    PDXGKRNL_ADAPTER Adapter = Allocation->Adapter;
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    UINT64 Pages = BYTES_TO_PAGES(Allocation->Size), Done;
    DXGKARG_BUILDPAGINGBUFFER Args;
    NTSTATUS Status = STATUS_SUCCESS;
    UINT64 Offset;
    UINT Count;

    for (Done = 0; Done < Pages && NT_SUCCESS(Status); Done += Count)
    {
        Count = (UINT)min(Pages - Done, MMU_CHUNK_PAGES);
        Offset = Done << PAGE_SHIFT;
        Status = MmupOpenWindow(Adapter, Mmu->Destination, Allocation->SegmentId,
                                Allocation->SegmentOffset + Offset, NULL, Count);
        if (!NT_SUCCESS(Status))
            break;

        RtlZeroMemory(&Args, sizeof(Args));
        Args.Operation = DXGK_OPERATION_VIRTUAL_FILL;
        Args.FillVirtual.hAllocation = Allocation->MiniportHandle;
        Args.FillVirtual.AllocationOffsetInBytes = Offset;
        Args.FillVirtual.FillSizeInBytes = (UINT64)Count << PAGE_SHIFT;
        Args.FillVirtual.DestinationVirtualAddress = Mmu->Destination;
        Status = DxgkSchedPagingAdd(Adapter, &Args);
        if (NT_SUCCESS(Status))
            Status = DxgkSchedPagingFlush(Adapter);
    }
    return Status;
}

/* RANGES *********************************************************************/

/* Writes the entries for a piece of a process's addresses. Range NULL: nothing there. */
static NTSTATUS
MmupApply(
    _In_ PDXGKRNL_GPUSPACE Space,
    _In_opt_ PDXGKRNL_GPURANGE Range,
    _In_ UINT64 Base,
    _In_ UINT64 Size)
{
    PDXGKRNL_ADAPTER Adapter = Space->Adapter;
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    PDXGKVMM_ALLOCATION Allocation = NULL;
    UINT64 Address = Base, End = Base + Size;
    BOOLEAN Visible = FALSE;
    DXGK_PTE Flags;
    MMU_WRITE Write;
    NTSTATUS Status;
    UINT i;

    if (Range != NULL && Range->Kind == GpuRangeDriver)
        return STATUS_SUCCESS;      /* the miniport looks after these itself */

    RtlZeroMemory(&Flags, sizeof(Flags));
    if (Range != NULL && Range->Kind == GpuRangeZero)
    {
        Flags.Valid = 1;
        Flags.Zero = 1;
    }
    else if (Range != NULL && Range->Kind == GpuRangeSystemPage)
    {
        Flags.Valid = 1;
        Flags.NoExecute = Mmu->Caps.NoExecuteMemorySupported;
        Flags.CacheCoherent = Mmu->Caps.CacheCoherentMemorySupported;
    }
    else if (Range != NULL && Range->Kind == GpuRangeAllocation)
    {
        Allocation = Range->Allocation;
        Visible = Allocation->GpuVisible;
        if (Visible)
        {
            Flags.Valid = 1;
            Flags.ReadOnly = !Range->Protection.Write && Mmu->Caps.ReadOnlyMemorySupported;
            Flags.NoExecute = !Range->Protection.Execute && Mmu->Caps.NoExecuteMemorySupported;
            if (Allocation->InSystem)
                Flags.CacheCoherent = Mmu->Caps.CacheCoherentMemorySupported;
            else
                Flags.Segment = Allocation->SegmentId;
        }
    }

    RtlZeroMemory(&Write, sizeof(Write));
    while (Address < End)
    {
        /* A mapping gets its tables right away, so that showing it later can't fail. */
        Status = MmupGetLeaf(Space, Address, Flags.Valid || (Allocation != NULL && !Mmu->Hiding), &Write.Table);
        if (!NT_SUCCESS(Status))
            return Status;
        if (Write.Table == NULL)
        {
            Address = (Address & ~(Mmu->LeafCover - 1)) + Mmu->LeafCover;
            continue;
        }

        Write.StartIndex = MmupIndex(Mmu, 0, Address);
        Write.Count = (UINT)min((End - Address) >> PAGE_SHIFT, Write.Table->Entries - Write.StartIndex);
        Write.Entries = Mmu->Entries;
        Write.FirstAddress = Address;
        if (Visible)
        {
            Write.Count = min(Write.Count, MMU_BATCH);
            Write.Allocation = Allocation;
            Write.Offset = Range->Offset + (Address - Range->Base);
            Write.DriverProtection = Range->DriverProtection;
            for (i = 0; i < Write.Count; ++i)
            {
                UINT64 Offset = Write.Offset + ((UINT64)i << PAGE_SHIFT);

                Mmu->Entries[i] = Flags;
                Mmu->Entries[i].PageAddress = Allocation->InSystem
                    ? (UINT64)MmGetPhysicalAddress((PUCHAR)Allocation->SystemMemory + Offset).QuadPart
                    : Allocation->SegmentOffset + Offset;
            }
        }
        else if (Range != NULL && Range->Kind == GpuRangeSystemPage)
        {
            Write.Count = min(Write.Count, MMU_BATCH);
            for (i = 0; i < Write.Count; ++i)
            {
                Mmu->Entries[i] = Flags;
                Mmu->Entries[i].PageAddress = Range->Offset + (Address - Range->Base) + ((UINT64)i << PAGE_SHIFT);
            }
        }
        else
        {
            Write.Repeat = TRUE;
            Mmu->Entries[0] = Flags;
        }

        Status = MmupWrite(Space, &Write);
        if (!NT_SUCCESS(Status))
            return Status;
        Address += (UINT64)Write.Count << PAGE_SHIFT;
    }
    return STATUS_SUCCESS;
}

/* Base to Base + Size as the list says it is now, the card's memory of it flushed. */
static NTSTATUS
MmupRefresh(_In_ PDXGKRNL_GPUSPACE Space, _In_ UINT64 Base, _In_ UINT64 Size)
{
    UINT64 Address = Base, End = Base + Size, Stop;
    NTSTATUS Status = STATUS_SUCCESS;
    PLIST_ENTRY Entry;

    for (Entry = Space->Ranges.Flink;
         Entry != &Space->Ranges && Address < End && NT_SUCCESS(Status);
         Entry = Entry->Flink)
    {
        PDXGKRNL_GPURANGE Range = CONTAINING_RECORD(Entry, DXGKRNL_GPURANGE, Entry);

        if (Range->Base + Range->Size <= Address)
            continue;
        if (Range->Base >= End)
            break;
        if (Range->Base > Address)
        {
            Status = MmupApply(Space, NULL, Address, Range->Base - Address);
            Address = Range->Base;
        }
        Stop = min(End, Range->Base + Range->Size);
        if (NT_SUCCESS(Status))
            Status = MmupApply(Space, Range, Address, Stop - Address);
        Address = Stop;
    }
    if (NT_SUCCESS(Status) && Address < End)
        Status = MmupApply(Space, NULL, Address, End - Address);
    if (NT_SUCCESS(Status))
        Status = MmupFlushTlb(Space, Base, End);
    if (NT_SUCCESS(Status))
        Status = DxgkSchedPagingFlush(Space->Adapter);
    return Status;
}

static VOID
MmupFreeRange(_In_ PDXGKRNL_GPURANGE Range)
{
    RemoveEntryList(&Range->Entry);
    if (Range->Allocation != NULL)
        RemoveEntryList(&Range->AllocationEntry);
    ExFreePoolWithTag(Range, TAG_DXGK_MMU);
}

static VOID
MmupInsertRange(_In_ PDXGKRNL_GPUSPACE Space, _In_ PDXGKRNL_GPURANGE Range)
{
    PLIST_ENTRY Entry;

    Range->Space = Space;
    for (Entry = Space->Ranges.Flink; Entry != &Space->Ranges; Entry = Entry->Flink)
    {
        if (CONTAINING_RECORD(Entry, DXGKRNL_GPURANGE, Entry)->Base > Range->Base)
            break;
    }
    InsertTailList(Entry, &Range->Entry);
    if (Range->Allocation != NULL)
        InsertTailList(&Range->Allocation->GpuRanges, &Range->AllocationEntry);
}

/* Takes the addresses out of the list. *Spare is used up if a range falls in two. */
static VOID
MmupCarve(
    _In_ PDXGKRNL_GPUSPACE Space,
    _In_ UINT64 Base,
    _In_ UINT64 End,
    _Inout_ PDXGKRNL_GPURANGE *Spare)
{
    PLIST_ENTRY Entry, Next;

    for (Entry = Space->Ranges.Flink; Entry != &Space->Ranges; Entry = Next)
    {
        PDXGKRNL_GPURANGE Range = CONTAINING_RECORD(Entry, DXGKRNL_GPURANGE, Entry);
        UINT64 RangeEnd = Range->Base + Range->Size;

        Next = Entry->Flink;
        if (RangeEnd <= Base)
            continue;
        if (Range->Base >= End)
            break;

        if (RangeEnd > End && Range->Base < Base)
        {
            PDXGKRNL_GPURANGE Tail = *Spare;

            *Spare = NULL;
            *Tail = *Range;
            Tail->Base = End;
            Tail->Size = RangeEnd - End;
            Tail->Offset = Range->Offset + (End - Range->Base);
            Range->Size = Base - Range->Base;
            MmupInsertRange(Space, Tail);
            break;
        }
        if (Range->Base < Base)
        {
            Range->Size = Base - Range->Base;
        }
        else if (RangeEnd > End)
        {
            Range->Offset += End - Range->Base;
            Range->Size = RangeEnd - End;
            Range->Base = End;
        }
        else
        {
            MmupFreeRange(Range);
        }
    }
}

typedef enum _MMU_OCCUPANCY { MmuFree, MmuTaken, MmuMixed, MmuForbidden } MMU_OCCUPANCY;

static MMU_OCCUPANCY
MmupOccupancy(_In_ PDXGKRNL_GPUSPACE Space, _In_ UINT64 Base, _In_ UINT64 Size)
{
    UINT64 End = Base + Size, Covered = 0;
    PLIST_ENTRY Entry;

    for (Entry = Space->Ranges.Flink; Entry != &Space->Ranges; Entry = Entry->Flink)
    {
        PDXGKRNL_GPURANGE Range = CONTAINING_RECORD(Entry, DXGKRNL_GPURANGE, Entry);

        if (Range->Base + Range->Size <= Base)
            continue;
        if (Range->Base >= End)
            break;
        if ((Range->Kind == GpuRangeDriver && !Range->UserMappable) || Range->Kind == GpuRangeSystemPage)
            return MmuForbidden;
        Covered += min(End, Range->Base + Range->Size) - max(Base, Range->Base);
    }
    return Covered == 0 ? MmuFree : Covered == Size ? MmuTaken : MmuMixed;
}

/* The lowest hole that is big enough. */
static NTSTATUS
MmupFindHole(
    _In_ PDXGKRNL_GPUSPACE Space,
    _In_ UINT64 Minimum,
    _In_ UINT64 Maximum,
    _In_ UINT64 Size,
    _In_ UINT64 Alignment,
    _Out_ UINT64 *Address)
{
    PDXGKRNL_MMU Mmu = Space->Adapter->Sched->Mmu;
    PLIST_ENTRY Entry;
    UINT64 Candidate;

    if (Maximum == 0 || Maximum > Mmu->Limit)
        Maximum = Mmu->Limit;
    if (Minimum > Maximum || Size > Maximum)
        return STATUS_NO_MEMORY;

    /* Nothing of ours starts in the first leaf table, so that NULL plus a bit is a fault. */
    Candidate = ALIGN_UP_BY(max(Minimum, Mmu->LeafCover), Alignment);
    for (Entry = Space->Ranges.Flink; Entry != &Space->Ranges; Entry = Entry->Flink)
    {
        PDXGKRNL_GPURANGE Range = CONTAINING_RECORD(Entry, DXGKRNL_GPURANGE, Entry);

        if (Range->Base >= Candidate && Range->Base - Candidate >= Size)
            break;
        if (Range->Base + Range->Size > Candidate)
            Candidate = ALIGN_UP_BY(Range->Base + Range->Size, Alignment);
    }
    if (Candidate > Maximum - Size)
        return STATUS_NO_MEMORY;
    *Address = Candidate;
    return STATUS_SUCCESS;
}

/*
 * Puts something into the list and into the page tables. Template: what, where
 * and how big; NULL allocation and NoAccess is a plain reservation.
 */
static NTSTATUS
MmupPlace(_In_ PDXGKRNL_GPUSPACE Space, _In_ const DXGKRNL_GPURANGE *Template)
{
    PDXGKRNL_GPURANGE Range = MmupAllocate(sizeof(*Range));
    PDXGKRNL_GPURANGE Spare = MmupAllocate(sizeof(*Spare));
    PDXGKRNL_GPURANGE Second = NULL;
    NTSTATUS Status;

    if (Range == NULL || Spare == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }

    /* Room for page tables must not be made by throwing this very allocation out. */
    if (Template->Allocation != NULL)
        InterlockedIncrement(&Template->Allocation->Pins);

    MmupCarve(Space, Template->Base, Template->Base + Template->Size, &Spare);
    *Range = *Template;
    MmupInsertRange(Space, Range);
    Range = NULL;
    Status = MmupRefresh(Space, Template->Base, Template->Size);
    if (!NT_SUCCESS(Status))
    {
        /* Better nothing than half of it. */
        DXGKRNL_WARN("MmupPlace: 0x%I64x, 0x%I64x bytes: 0x%08lx\n", Template->Base, Template->Size, Status);
        MmupCarve(Space, Template->Base, Template->Base + Template->Size, &Second);
        DxgkSchedPagingFlush(Space->Adapter);
        MmupRefresh(Space, Template->Base, Template->Size);
    }
    if (Template->Allocation != NULL)
        InterlockedDecrement(&Template->Allocation->Pins);

Done:
    if (Range != NULL)
        ExFreePoolWithTag(Range, TAG_DXGK_MMU);
    if (Spare != NULL)
        ExFreePoolWithTag(Spare, TAG_DXGK_MMU);
    return Status;
}

/* PROCESSES ******************************************************************/

static PDXGKRNL_GPUSPACE
MmupFindSpace(_In_ PDXGKRNL_MMU Mmu, _In_opt_ PEPROCESS Process)
{
    PLIST_ENTRY Entry;

    for (Entry = Mmu->Spaces.Flink; Entry != &Mmu->Spaces; Entry = Entry->Flink)
    {
        PDXGKRNL_GPUSPACE Space = CONTAINING_RECORD(Entry, DXGKRNL_GPUSPACE, Entry);

        if (Space->Process == Process)
            return Space;
    }
    return NULL;
}

/* Some miniports keep books about every entry and want each one taken back. */
static VOID
MmupTakeBack(
    _In_ PDXGKRNL_GPUSPACE Space,
    _In_ PDXGKRNL_PAGETABLE Table,
    _In_ UINT64 FirstAddress)
{
    PDXGKRNL_MMU Mmu = Space->Adapter->Sched->Mmu;
    UINT i;

    for (i = 0; Table->Children != NULL && i < Table->Entries; ++i)
    {
        if (Table->Children[i] != NULL)
            MmupTakeBack(Space, Table->Children[i], FirstAddress + ((UINT64)i << Mmu->Shift[Table->Level]));
    }
    MmupClearTable(Space, Table, FirstAddress, FALSE);
}

static VOID
MmupDestroySpace(_In_ PDXGKRNL_GPUSPACE Space)
{
    PDXGKRNL_ADAPTER Adapter = Space->Adapter;
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;

    if (Space->Entry.Flink != NULL)
        RemoveEntryList(&Space->Entry);
    while (!IsListEmpty(&Space->Ranges))
        MmupFreeRange(CONTAINING_RECORD(Space->Ranges.Flink, DXGKRNL_GPURANGE, Entry));

    if (Space->Root != NULL)
    {
        if (Mmu->Caps.ExplicitPageTableInvalidation)
            MmupTakeBack(Space, Space->Root, 0);
        if (Space != Mmu->System)
        {
            MmupFlushTlb(Space, 0, 0);
            DxgkSchedPagingFlush(Adapter);
        }
        MmupFreeTable(Adapter, Space->Root);
    }
    if (Space->HasKmdProcess && DXGK_CB_FULL(Adapter, DxgkDdiDestroyProcess) != NULL)
    {
        DxgkSchedEnterDdi(Adapter);
        DXGK_CB_FULL(Adapter, DxgkDdiDestroyProcess)(Adapter->MiniportDeviceContext, Space->hKmdProcess);
        DxgkSchedLeaveDdi(Adapter);
    }
    ExFreePoolWithTag(Space, TAG_DXGK_MMU);
}

static NTSTATUS
MmupCreateRoot(_In_ PDXGKRNL_GPUSPACE Space)
{
    PDXGKRNL_ADAPTER Adapter = Space->Adapter;
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    UINT Level = Mmu->Caps.PageTableLevelCount - 1;
    DXGKARG_GETROOTPAGETABLESIZE Query;
    UINT Entries = 0;
    SIZE_T Size = 0;
    NTSTATUS Status;

    if (Mmu->Caps.PageTableLevelCount == 2)
    {
        RtlZeroMemory(&Query, sizeof(Query));
        Query.NumberOfPte = (UINT)(Mmu->Limit >> Mmu->Shift[Level]);
        DxgkSchedEnterDdi(Adapter);
        Size = DXGK_CB_FULL(Adapter, DxgkDdiGetRootPageTableSize)(Adapter->MiniportDeviceContext, &Query);
        DxgkSchedLeaveDdi(Adapter);
        Entries = Query.NumberOfPte;
        if (Size == 0 || Entries < (UINT)(Mmu->Limit >> Mmu->Shift[Level]))
        {
            DXGKRNL_ERR("MmupCreateRoot: root table of %u entries in %Iu bytes?\n", Entries, Size);
            return STATUS_GRAPHICS_DRIVER_MISMATCH;
        }
    }

    Status = MmupAllocateTable(Adapter, Space == Mmu->System, Level, Entries, Size, &Space->Root);
    if (!NT_SUCCESS(Status))
        return Status;
    return MmupClearTable(Space, Space->Root, 0, TRUE);
}

/* Mutex held. Process NULL: the paging process or, with Gdi, the one we draw in. */
static NTSTATUS
MmupCreateSpace(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_opt_ PEPROCESS Process,
    _In_ BOOLEAN Gdi,
    _Out_ PDXGKRNL_GPUSPACE *OutSpace)
{
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    DXGKARG_CREATEPROCESS Create;
    BOOLEAN Paging = (Process == NULL && !Gdi);
    PDXGKRNL_GPUSPACE Space;
    NTSTATUS Status;

    *OutSpace = NULL;
    Space = MmupAllocate(sizeof(*Space));
    if (Space == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Space->Adapter = Adapter;
    Space->Process = Process;
    Space->Generation = Adapter->Sched->Generation;
    InitializeListHead(&Space->Ranges);
    if (Paging)
        Mmu->System = Space;

    if (DXGK_CB_FULL(Adapter, DxgkDdiCreateProcess) != NULL)
    {
        RtlZeroMemory(&Create, sizeof(Create));
        Create.hDxgkProcess = Space;
        Create.Flags.SystemProcess = Paging;
        Create.Flags.GdiProcess = Gdi;
        Space->Creating = TRUE;
        DxgkSchedEnterDdi(Adapter);
        Status = DXGK_CB_FULL(Adapter, DxgkDdiCreateProcess)(Adapter->MiniportDeviceContext, &Create);
        DxgkSchedLeaveDdi(Adapter);
        Space->Creating = FALSE;
        if (!NT_SUCCESS(Status))
        {
            DXGKRNL_ERR("MmupCreateSpace: CreateProcess says 0x%08lx\n", Status);
            goto Fail;
        }
        Space->hKmdProcess = Create.hKmdProcess;
        Space->HasKmdProcess = TRUE;
    }

    if (!Paging)
    {
        Status = MmupCreateRoot(Space);
        if (NT_SUCCESS(Status))
            Status = DxgkSchedPagingFlush(Adapter);
        if (!NT_SUCCESS(Status))
            goto Fail;
        InsertTailList(&Mmu->Spaces, &Space->Entry);
    }
    *OutSpace = Space;
    return STATUS_SUCCESS;

Fail:
    if (Paging)
        Mmu->System = NULL;
    MmupDestroySpace(Space);
    return Status;
}

NTSTATUS
APIENTRY
DxgkCbReserveGpuVirtualAddressRange(
    _In_ HANDLE hAdapter,
    _Inout_ DXGKARGCB_RESERVEGPUVIRTUALADDRESSRANGE *Arguments)
{
    PDXGKRNL_GPUSPACE Space = Arguments->hDxgkProcess;
    PDXGKRNL_GPURANGE Range;
    PDXGKRNL_MMU Mmu;
    UINT64 Alignment;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(hAdapter);

    /* Only while DxgkDdiCreateProcess runs, and the handle is from there. */
    if (Space == NULL || !Space->Creating)
        return STATUS_INVALID_PARAMETER;
    Mmu = Space->Adapter->Sched->Mmu;

    Alignment = max(Arguments->Alignment, Mmu->LeafCover);
    if (Arguments->SizeInBytes == 0 || Arguments->SizeInBytes % Mmu->LeafCover != 0 ||
        Arguments->SizeInBytes > Mmu->Limit ||
        (Alignment & (Alignment - 1)) != 0 || Arguments->BaseAddress % Mmu->LeafCover != 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Arguments->BaseAddress != 0)
    {
        if (Arguments->BaseAddress > Mmu->Limit - Arguments->SizeInBytes ||
            MmupOccupancy(Space, Arguments->BaseAddress, Arguments->SizeInBytes) != MmuFree)
        {
            return STATUS_CONFLICTING_ADDRESSES;
        }
        Arguments->StartVirtualAddress = Arguments->BaseAddress;
    }
    else
    {
        Status = MmupFindHole(Space, 0, 0, Arguments->SizeInBytes, Alignment,
                              &Arguments->StartVirtualAddress);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Range = MmupAllocate(sizeof(*Range));
    if (Range == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Range->Base = Arguments->StartVirtualAddress;
    Range->Size = Arguments->SizeInBytes;
    Range->Kind = GpuRangeDriver;
    Range->UserMappable = Arguments->AllowUserModeMapping;
    MmupInsertRange(Space, Range);
    return STATUS_SUCCESS;
}

NTSTATUS
DxgkMmuOpenProcess(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_opt_ PEPROCESS Process,
    _In_ BOOLEAN Gdi,
    _Out_ PHANDLE KmdProcess)
{
    PDXGKRNL_MMU Mmu = Adapter->Sched != NULL ? Adapter->Sched->Mmu : NULL;
    PDXGKRNL_GPUSPACE Space;
    NTSTATUS Status = STATUS_SUCCESS;

    *KmdProcess = NULL;
    if (Mmu == NULL)
        return STATUS_SUCCESS;

    DxgkSchedLockMemory(Adapter);
    Space = Gdi ? Mmu->Gdi : Process == NULL ? Mmu->System : MmupFindSpace(Mmu, Process);
    if (Space == NULL)
    {
        Status = (Process == NULL && !Gdi) ? STATUS_NOT_SUPPORTED : DxgkMmuRepair(Adapter);
        if (NT_SUCCESS(Status))
            Status = MmupCreateSpace(Adapter, Process, Gdi, &Space);
        if (NT_SUCCESS(Status) && Gdi)
            Mmu->Gdi = Space;
    }
    if (NT_SUCCESS(Status))
        *KmdProcess = Space->hKmdProcess;
    DxgkSchedUnlockMemory(Adapter);
    return Status;
}

/* What the miniport calls the current process. NULL: it doesn't know it. */
HANDLE
DxgkMmuQueryProcess(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_GPUSPACE Space;
    HANDLE Handle = NULL;

    if (Adapter->Sched == NULL || Adapter->Sched->Mmu == NULL)
        return NULL;

    DxgkSchedLockMemory(Adapter);
    Space = MmupFindSpace(Adapter->Sched->Mmu, PsGetCurrentProcess());
    if (Space != NULL)
        Handle = Space->hKmdProcess;
    DxgkSchedUnlockMemory(Adapter);
    return Handle;
}

/* The process ended; its devices are gone already. */
VOID
DxgkMmuCloseProcess(_In_ PDXGKRNL_ADAPTER Adapter, _In_ PEPROCESS Process)
{
    PDXGKRNL_GPUSPACE Space;

    if (Adapter->Sched == NULL || Adapter->Sched->Mmu == NULL)
        return;

    DxgkSchedLockMemory(Adapter);
    Space = MmupFindSpace(Adapter->Sched->Mmu, Process);
    if (Space != NULL)
    {
        DxgkMmuRepair(Adapter);
        MmupDestroySpace(Space);
    }
    DxgkSchedUnlockMemory(Adapter);
}

static VOID
MmupSetRoot(_In_ PDXGKRNL_CONTEXT Context, _In_ PDXGKRNL_GPUSPACE Space)
{
    PDXGKRNL_ADAPTER Adapter = Space->Adapter;
    DXGKARG_SETROOTPAGETABLE Set;

    RtlZeroMemory(&Set, sizeof(Set));
    Set.hContext = Context->hMiniportContext;
    Set.Address = Space->Root->Address;
    Set.NumEntries = Space->Root->Entries;
    DxgkSchedEnterDdi(Adapter);
    DXGK_CB_FULL(Adapter, DxgkDdiSetRootPageTable)(Adapter->MiniportDeviceContext, &Set);
    DxgkSchedLeaveDdi(Adapter);
}

NTSTATUS
DxgkMmuAttachContext(_In_ PDXGKRNL_CONTEXT Context)
{
    PDXGKRNL_ADAPTER Adapter = Context->Device->Adapter;
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    PDXGKRNL_GPUSPACE Space;
    NTSTATUS Status;

    DxgkSchedLockMemory(Adapter);
    if (Context->Device->Process != NULL)
        Space = MmupFindSpace(Mmu, Context->Device->Process);
    else
        Space = Context->Device == Mmu->Device ? Mmu->System : Mmu->Gdi;
    Status = Space == NULL ? STATUS_INVALID_PARAMETER : DxgkMmuRepair(Adapter);
    if (NT_SUCCESS(Status))
        MmupSetRoot(Context, Space);
    DxgkSchedUnlockMemory(Adapter);
    return Status;
}

/* WHAT PROGRAMS ASK FOR ******************************************************/

/* The current process's addresses, mutex taken. NULL (and no mutex): it has none. */
static PDXGKRNL_GPUSPACE
MmupEnter(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_GPUSPACE Space;

    DxgkSchedLockMemory(Adapter);
    Space = MmupFindSpace(Adapter->Sched->Mmu, PsGetCurrentProcess());
    if (Space == NULL || !NT_SUCCESS(DxgkMmuRepair(Adapter)))
    {
        DxgkSchedUnlockMemory(Adapter);
        return NULL;
    }
    return Space;
}

static BOOLEAN
MmupIsRange(_In_ PDXGKRNL_MMU Mmu, _In_ UINT64 Base, _In_ UINT64 Size)
{
    return Size != 0 && ((Base | Size) & (PAGE_SIZE - 1)) == 0 &&
           Base >= PAGE_SIZE && Size <= Mmu->Limit && Base <= Mmu->Limit - Size;
}

NTSTATUS
DxgkMmuReserve(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_ UINT64 Base,
    _In_ UINT64 Minimum,
    _In_ UINT64 Maximum,
    _In_ UINT64 Size,
    _In_ UINT ReservationType,
    _Out_ UINT64 *Address)
{
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    PDXGKRNL_GPUSPACE Space;
    DXGKRNL_GPURANGE Range;
    NTSTATUS Status;

    /* "aligned to 64 KB" for each of them */
    if (Size == 0 || Size > Mmu->Limit ||
        ((Base | Minimum | Maximum | Size) & (MMU_ALIGNMENT - 1)) != 0 ||
        ReservationType > D3DDDIGPUVIRTUALADDRESS_RESERVE_ZERO)
    {
        return STATUS_INVALID_PARAMETER;
    }
    if (ReservationType == D3DDDIGPUVIRTUALADDRESS_RESERVE_ZERO && !Mmu->Caps.ZeroInPteSupported)
        return STATUS_NOT_SUPPORTED;

    Space = MmupEnter(Adapter);
    if (Space == NULL)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&Range, sizeof(Range));
    Range.Base = Base;
    Range.Size = Size;
    Range.Kind = ReservationType == D3DDDIGPUVIRTUALADDRESS_RESERVE_ZERO ? GpuRangeZero : GpuRangeNoAccess;
    Status = STATUS_SUCCESS;
    if (Base == 0)
        Status = MmupFindHole(Space, Minimum, Maximum, Size, MMU_ALIGNMENT, &Range.Base);
    else if (!MmupIsRange(Mmu, Base, Size))
        Status = STATUS_INVALID_PARAMETER;
    else if (MmupOccupancy(Space, Base, Size) != MmuFree)
        Status = STATUS_CONFLICTING_ADDRESSES;
    if (NT_SUCCESS(Status))
        Status = MmupPlace(Space, &Range);
    if (NT_SUCCESS(Status))
        *Address = Range.Base;
    DxgkSchedUnlockMemory(Adapter);
    return Status;
}

/* Offset and Size in bytes, whole pages. Allocation NULL: for Zero and NoAccess. */
NTSTATUS
DxgkMmuMap(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_ UINT64 Base,
    _In_ UINT64 Minimum,
    _In_ UINT64 Maximum,
    _In_opt_ PDXGKVMM_ALLOCATION Allocation,
    _In_ UINT64 Offset,
    _In_ UINT64 Size,
    _In_ D3DDDIGPUVIRTUALADDRESS_PROTECTION_TYPE Protection,
    _In_ UINT64 DriverProtection,
    _Out_ UINT64 *Address)
{
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    PDXGKRNL_GPUSPACE Space;
    DXGKRNL_GPURANGE Range;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Protection.SystemUseOnly || (Protection.Zero && Protection.NoAccess) ||
        (Allocation == NULL) != (Protection.Zero || Protection.NoAccess))
    {
        return STATUS_INVALID_PARAMETER;
    }
    if (Protection.Zero && !Mmu->Caps.ZeroInPteSupported)
        return STATUS_NOT_SUPPORTED;

    RtlZeroMemory(&Range, sizeof(Range));
    Range.Kind = Protection.Zero ? GpuRangeZero : GpuRangeNoAccess;
    if (Allocation != NULL)
    {
        UINT64 Whole = ROUND_TO_PAGES(Allocation->Size);

        if (Allocation->Adapter != Adapter || Allocation->MiniportHandle == NULL || Offset >= Whole)
            return STATUS_INVALID_PARAMETER;
        if (Size == 0)
            Size = Whole - Offset;      /* as Microsoft's sample program does */
        if (Size > Whole - Offset)
            return STATUS_INVALID_PARAMETER;
        Range.Kind = GpuRangeAllocation;
        Range.Allocation = Allocation;
        Range.Offset = Offset;
    }
    if (Size == 0 || Size > Mmu->Limit || ((Offset | Size) & (PAGE_SIZE - 1)) != 0)
        return STATUS_INVALID_PARAMETER;
    Range.Base = Base;
    Range.Size = Size;
    Range.Protection = Protection;
    Range.DriverProtection = DriverProtection;

    Space = MmupEnter(Adapter);
    if (Space == NULL)
        return STATUS_INVALID_PARAMETER;

    if (Base == 0)
    {
        Status = MmupFindHole(Space, Minimum, Maximum, Size, MMU_ALIGNMENT, &Range.Base);
    }
    else if (!MmupIsRange(Mmu, Base, Size))
    {
        Status = STATUS_INVALID_PARAMETER;
    }
    else
    {
        MMU_OCCUPANCY Occupancy = MmupOccupancy(Space, Base, Size);

        /* All free, or all reserved or mapped before. */
        if (Occupancy != MmuFree && Occupancy != MmuTaken)
            Status = STATUS_CONFLICTING_ADDRESSES;
    }
    if (NT_SUCCESS(Status))
        Status = MmupPlace(Space, &Range);
    if (NT_SUCCESS(Status))
        *Address = Range.Base;
    DxgkSchedUnlockMemory(Adapter);
    return Status;
}

NTSTATUS
DxgkMmuFree(_In_ PDXGKRNL_ADAPTER Adapter, _In_ UINT64 Base, _In_ UINT64 Size)
{
    PDXGKRNL_GPURANGE Spare;
    PDXGKRNL_GPUSPACE Space;
    NTSTATUS Status;

    if (!MmupIsRange(Adapter->Sched->Mmu, Base, Size))
        return STATUS_INVALID_PARAMETER;
    Spare = MmupAllocate(sizeof(*Spare));
    if (Spare == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* Jobs on their way may still use them. */
    DxgkSchedWaitProcess(Adapter, PsGetCurrentProcess());

    Space = MmupEnter(Adapter);
    if (Space == NULL)
    {
        Status = STATUS_INVALID_PARAMETER;
    }
    else
    {
        MMU_OCCUPANCY Occupancy = MmupOccupancy(Space, Base, Size);

        if (Occupancy == MmuFree || Occupancy == MmuForbidden)
        {
            Status = STATUS_INVALID_PARAMETER;
        }
        else
        {
            MmupCarve(Space, Base, Base + Size, &Spare);
            Status = MmupRefresh(Space, Base, Size);
        }
        DxgkSchedUnlockMemory(Adapter);
    }
    if (Spare != NULL)
        ExFreePoolWithTag(Spare, TAG_DXGK_MMU);
    return Status;
}

NTSTATUS
DxgkMmuMapSystemPage(_In_ PDXGKRNL_ADAPTER Adapter, _In_ PHYSICAL_ADDRESS Page, _Out_ UINT64 *Address)
{
    PDXGKRNL_GPUSPACE Space;
    DXGKRNL_GPURANGE Range;
    NTSTATUS Status;

    *Address = 0;
    Space = MmupEnter(Adapter);
    if (Space == NULL)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&Range, sizeof(Range));
    Range.Size = PAGE_SIZE;
    Range.Kind = GpuRangeSystemPage;
    Range.Offset = Page.QuadPart;
    Status = MmupFindHole(Space, 0, 0, Range.Size, MMU_ALIGNMENT, &Range.Base);
    if (NT_SUCCESS(Status))
        Status = MmupPlace(Space, &Range);
    if (NT_SUCCESS(Status))
        *Address = Range.Base;
    DxgkSchedUnlockMemory(Adapter);
    return Status;
}

VOID
DxgkMmuUnmapSystemPage(_In_ PDXGKRNL_ADAPTER Adapter, _In_ PEPROCESS Process, _In_ UINT64 Address)
{
    PDXGKRNL_GPUSPACE Space;
    PDXGKRNL_GPURANGE Spare = NULL;

    DxgkSchedWaitProcess(Adapter, Process);
    DxgkSchedLockMemory(Adapter);
    Space = MmupFindSpace(Adapter->Sched->Mmu, Process);
    if (Space != NULL)
    {
        DxgkMmuRepair(Adapter);
        /* Exactly one range, so nothing falls in two. */
        MmupCarve(Space, Address, Address + PAGE_SIZE, &Spare);
        if (!NT_SUCCESS(MmupRefresh(Space, Address, PAGE_SIZE)))
            DXGKRNL_WARN("DxgkMmuUnmapSystemPage: 0x%I64x stays in the card's tables\n", Address);
    }
    DxgkSchedUnlockMemory(Adapter);
}

/* FOR OUR OWN DRAWING ********************************************************/

/* Physically contiguous memory of ours, for the jobs of the GDI process. */
NTSTATUS
DxgkMmuMapKernelBuffer(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_ PHYSICAL_ADDRESS Memory,
    _In_ UINT64 Size,
    _Out_ UINT64 *Address)
{
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    DXGKRNL_GPURANGE Range;
    NTSTATUS Status;

    *Address = 0;
    RtlZeroMemory(&Range, sizeof(Range));
    Range.Size = ROUND_TO_PAGES(Size);
    Range.Kind = GpuRangeSystemPage;
    Range.Offset = Memory.QuadPart;

    DxgkSchedLockMemory(Adapter);
    Status = DxgkMmuRepair(Adapter);
    if (NT_SUCCESS(Status))
        Status = MmupFindHole(Mmu->Gdi, 0, 0, Range.Size, MMU_ALIGNMENT, &Range.Base);
    if (NT_SUCCESS(Status))
        Status = MmupPlace(Mmu->Gdi, &Range);
    if (NT_SUCCESS(Status))
        *Address = Range.Base;
    DxgkSchedUnlockMemory(Adapter);
    return Status;
}

/* No job uses it any more. */
VOID
DxgkMmuUnmapKernelBuffer(_In_ PDXGKRNL_ADAPTER Adapter, _In_ UINT64 Address, _In_ UINT64 Size)
{
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    PDXGKRNL_GPURANGE Spare = NULL;

    DxgkSchedLockMemory(Adapter);
    DxgkMmuRepair(Adapter);
    /* Exactly one range, so nothing falls in two. */
    MmupCarve(Mmu->Gdi, Address, Address + ROUND_TO_PAGES(Size), &Spare);
    if (!NT_SUCCESS(MmupRefresh(Mmu->Gdi, Address, ROUND_TO_PAGES(Size))))
        DXGKRNL_WARN("DxgkMmuUnmapKernelBuffer: 0x%I64x stays in the card's tables\n", Address);
    DxgkSchedUnlockMemory(Adapter);
}

/*
 * Where a whole allocation lies in the GDI process. The first time it gets
 * its place, which it keeps until it is destroyed. Whether it is in memory is
 * the memory manager's business, as with every other mapping.
 */
NTSTATUS
DxgkMmuMapForKernel(_In_ PDXGKVMM_ALLOCATION Allocation, _Out_ UINT64 *Address)
{
    PDXGKRNL_ADAPTER Adapter = Allocation->Adapter;
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    DXGKRNL_GPURANGE Range;
    PLIST_ENTRY Entry;
    NTSTATUS Status;

    *Address = 0;
    DxgkSchedLockMemory(Adapter);
    Status = DxgkMmuRepair(Adapter);
    if (!NT_SUCCESS(Status))
        goto Done;

    for (Entry = Allocation->GpuRanges.Flink; Entry != &Allocation->GpuRanges; Entry = Entry->Flink)
    {
        PDXGKRNL_GPURANGE Known = CONTAINING_RECORD(Entry, DXGKRNL_GPURANGE, AllocationEntry);

        /* Nobody else maps allocations in there, so it is the whole of it. */
        if (Known->Space == Mmu->Gdi)
        {
            *Address = Known->Base;
            goto Done;
        }
    }

    RtlZeroMemory(&Range, sizeof(Range));
    Range.Size = ROUND_TO_PAGES(Allocation->Size);
    Range.Kind = GpuRangeAllocation;
    Range.Allocation = Allocation;
    Range.Protection.Write = 1;
    Status = MmupFindHole(Mmu->Gdi, 0, 0, Range.Size, MMU_ALIGNMENT, &Range.Base);
    if (NT_SUCCESS(Status))
        Status = MmupPlace(Mmu->Gdi, &Range);
    if (NT_SUCCESS(Status))
        *Address = Range.Base;

Done:
    DxgkSchedUnlockMemory(Adapter);
    return Status;
}

/* Copies what's mapped at Source to Target, page for page. Both taken, not overlapping. */
static NTSTATUS
MmupCopyRanges(_In_ PDXGKRNL_ADAPTER Adapter, _In_ UINT64 Source, _In_ UINT64 Target, _In_ UINT64 Size)
{
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    UINT64 Address = Source, End = Source + Size;
    PDXGKRNL_GPUSPACE Space;
    DXGKRNL_GPURANGE Piece;
    NTSTATUS Status = STATUS_SUCCESS;
    PLIST_ENTRY Entry;

    if (!MmupIsRange(Mmu, Source, Size) || !MmupIsRange(Mmu, Target, Size) ||
        (Source < Target + Size && Target < Source + Size))
    {
        return STATUS_INVALID_PARAMETER;
    }
    Space = MmupEnter(Adapter);
    if (Space == NULL)
        return STATUS_INVALID_PARAMETER;
    if (MmupOccupancy(Space, Source, Size) != MmuTaken || MmupOccupancy(Space, Target, Size) != MmuTaken)
        Status = STATUS_INVALID_PARAMETER;

    while (Address < End && NT_SUCCESS(Status))
    {
        /* The list changes with every piece, so look it up each time. */
        for (Entry = Space->Ranges.Flink; Entry != &Space->Ranges; Entry = Entry->Flink)
        {
            Piece = *CONTAINING_RECORD(Entry, DXGKRNL_GPURANGE, Entry);
            if (Piece.Base + Piece.Size > Address)
                break;
        }
        if (Entry == &Space->Ranges || Piece.Kind == GpuRangeDriver)
        {
            Status = STATUS_INVALID_PARAMETER;
            break;
        }
        Piece.Offset += Address - Piece.Base;
        Piece.Size = min(End, Piece.Base + Piece.Size) - Address;
        Piece.Base = Target + (Address - Source);
        Address += Piece.Size;
        Status = MmupPlace(Space, &Piece);
    }
    DxgkSchedUnlockMemory(Adapter);
    return Status;
}

NTSTATUS
DxgkMmuUpdate(
    _In_ PDXGKRNL_DEVICE Device,
    _In_ const D3DDDI_UPDATEGPUVIRTUALADDRESS_OPERATION *Operation)
{
    PDXGKRNL_ADAPTER Adapter = Device->Adapter;
    D3DDDIGPUVIRTUALADDRESS_PROTECTION_TYPE Protection;
    UINT64 Driver = 0, Done, Part, Repeat, Address;
    PDXGKVMM_ALLOCATION Allocation;
    NTSTATUS Status = STATUS_SUCCESS;

    switch (Operation->OperationType)
    {
        case D3DDDI_UPDATEGPUVIRTUALADDRESS_MAP:
        case D3DDDI_UPDATEGPUVIRTUALADDRESS_MAP_PROTECT:
            /* The two begin alike. */
            Protection.Value = 0;
            Protection.Write = 1;
            if (Operation->OperationType == D3DDDI_UPDATEGPUVIRTUALADDRESS_MAP_PROTECT)
            {
                Protection = Operation->MapProtect.Protection;
                Driver = Operation->MapProtect.DriverProtection;
            }
            Allocation = DxgkVidMmReferenceAllocation(Operation->Map.hAllocation);
            if (Allocation == NULL)
                return STATUS_INVALID_HANDLE;

            /* A smaller piece of the allocation is laid out again and again. */
            Repeat = Operation->Map.AllocationSizeInBytes;
            if (Repeat == 0)
                Repeat = Operation->Map.SizeInBytes;
            if (Operation->Map.BaseAddress == 0 || Operation->Map.SizeInBytes == 0 ||
                !DxgkVidMmIsOpenTo(Allocation, Device) ||
                Operation->Map.SizeInBytes / Repeat > 0x10000)
            {
                Status = STATUS_INVALID_PARAMETER;
            }
            for (Done = 0; Done < Operation->Map.SizeInBytes && NT_SUCCESS(Status); Done += Part)
            {
                Part = min(Repeat, Operation->Map.SizeInBytes - Done);
                Status = DxgkMmuMap(Adapter, Operation->Map.BaseAddress + Done, 0, 0, Allocation,
                                    Operation->Map.AllocationOffsetInBytes, Part,
                                    Protection, Driver, &Address);
            }
            InterlockedDecrement(&Allocation->Jobs);
            return Status;

        case D3DDDI_UPDATEGPUVIRTUALADDRESS_UNMAP:
            /* Back to reserved. */
            Protection = Operation->Unmap.Protection;
            if (!Protection.Zero)
            {
                Protection.Value = 0;
                Protection.NoAccess = 1;
            }
            if (Operation->Unmap.BaseAddress == 0)
                return STATUS_INVALID_PARAMETER;
            return DxgkMmuMap(Adapter, Operation->Unmap.BaseAddress, 0, 0, NULL, 0,
                              Operation->Unmap.SizeInBytes, Protection, 0, &Address);

        case D3DDDI_UPDATEGPUVIRTUALADDRESS_COPY:
            return MmupCopyRanges(Adapter, Operation->Copy.SourceAddress, Operation->Copy.DestAddress,
                                  Operation->Copy.SizeInBytes);
    }
    return STATUS_INVALID_PARAMETER;
}

/* WHAT THE MEMORY MANAGER TELLS US *******************************************/

static NTSTATUS
MmupRefreshAllocation(_In_ PDXGKVMM_ALLOCATION Allocation)
{
    PLIST_ENTRY Entry;
    NTSTATUS Status = STATUS_SUCCESS, Result;

    for (Entry = Allocation->GpuRanges.Flink; Entry != &Allocation->GpuRanges; Entry = Entry->Flink)
    {
        PDXGKRNL_GPURANGE Range = CONTAINING_RECORD(Entry, DXGKRNL_GPURANGE, AllocationEntry);

        Result = MmupApply(Range->Space, Range, Range->Base, Range->Size);
        if (NT_SUCCESS(Result))
            Result = MmupFlushTlb(Range->Space, Range->Base, Range->Base + Range->Size);
        if (!NT_SUCCESS(Result))
            Status = Result;
    }
    Result = DxgkSchedPagingFlush(Allocation->Adapter);
    return NT_SUCCESS(Status) ? Result : Status;
}

/* It is where the GPU can use it, content and all. */
NTSTATUS
DxgkMmuShow(_In_ PDXGKVMM_ALLOCATION Allocation)
{
    NTSTATUS Status;

    if (Allocation->GpuVisible)
        return STATUS_SUCCESS;
    Allocation->GpuVisible = TRUE;
    InterlockedIncrement(&Allocation->Pins);
    Status = MmupRefreshAllocation(Allocation);
    InterlockedDecrement(&Allocation->Pins);
    if (!NT_SUCCESS(Status))
        DxgkMmuHide(Allocation);
    return Status;
}

/* It is about to leave. */
VOID
DxgkMmuHide(_In_ PDXGKVMM_ALLOCATION Allocation)
{
    PDXGKRNL_MMU Mmu = Allocation->Adapter->Sched->Mmu;

    if (!Allocation->GpuVisible)
        return;
    Allocation->GpuVisible = FALSE;
    Mmu->Hiding = TRUE;
    MmupRefreshAllocation(Allocation);
    Mmu->Hiding = FALSE;
}

/* It is being destroyed: the addresses it had are free again. */
VOID
DxgkMmuForget(_In_ PDXGKVMM_ALLOCATION Allocation)
{
    DxgkMmuHide(Allocation);
    while (!IsListEmpty(&Allocation->GpuRanges))
        MmupFreeRange(CONTAINING_RECORD(Allocation->GpuRanges.Flink, DXGKRNL_GPURANGE, AllocationEntry));
}

/* AFTER A RESET **************************************************************/

/* Writes a table and everything below it again, mapped pages excepted. */
static NTSTATUS
MmupRewriteTable(_In_ PDXGKRNL_GPUSPACE Space, _In_ PDXGKRNL_PAGETABLE Table, _In_ UINT64 FirstAddress)
{
    PDXGKRNL_MMU Mmu = Space->Adapter->Sched->Mmu;
    NTSTATUS Status;
    UINT64 First;
    UINT i;

    Status = MmupClearTable(Space, Table, FirstAddress, TRUE);
    for (i = 0; Table->Children != NULL && i < Table->Entries && NT_SUCCESS(Status); ++i)
    {
        if (Table->Children[i] == NULL)
            continue;
        First = FirstAddress + ((UINT64)i << Mmu->Shift[Table->Level]);
        Status = MmupRewriteTable(Space, Table->Children[i], First);
        if (NT_SUCCESS(Status))
            Status = MmupWritePointer(Space, Table, i, Table->Children[i], First);
    }
    return Status;
}

/* Its tables are new and empty: everything in the list goes in once more. */
static NTSTATUS
MmupReapply(_In_ PDXGKRNL_GPUSPACE Space)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PLIST_ENTRY Entry;

    for (Entry = Space->Ranges.Flink; Entry != &Space->Ranges && NT_SUCCESS(Status); Entry = Entry->Flink)
    {
        PDXGKRNL_GPURANGE Range = CONTAINING_RECORD(Entry, DXGKRNL_GPURANGE, Entry);

        /* What was in video memory stays hidden until it is brought in again. */
        if (Range->Allocation != NULL && !Range->Allocation->InSystem)
            Range->Allocation->GpuVisible = FALSE;
        Status = MmupApply(Space, Range, Range->Base, Range->Size);
    }
    if (NT_SUCCESS(Status))
        Status = MmupFlushTlb(Space, 0, 0);
    if (NT_SUCCESS(Status))
        Status = DxgkSchedPagingFlush(Space->Adapter);
    return Status;
}

static NTSTATUS MmupMapPagingBuffers(_In_ PDXGKRNL_ADAPTER Adapter);

NTSTATUS
DxgkMmuRepair(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_SCHED Sched = Adapter->Sched;
    PDXGKRNL_MMU Mmu = Sched->Mmu;
    LONG Generation = Sched->Generation;
    NTSTATUS Status;
    PLIST_ENTRY Entry;

    if (Mmu->System->Generation == Generation || Mmu->Repairing)
        return STATUS_SUCCESS;

    /* Video memory is gone, and with it the page tables that were in there. */
    DXGKRNL_WARN("DxgkMmuRepair: writing all page tables again\n");
    Mmu->Repairing = TRUE;
    DxgkSchedPagingDiscard(Adapter);

    Mmu->Immediate = TRUE;
    Mmu->WindowTable = NULL;
    Status = MmupRewriteTable(Mmu->System, Mmu->System->Root, 0);
    if (NT_SUCCESS(Status))
        Status = MmupMapPagingBuffers(Adapter);
    Mmu->Immediate = FALSE;
    if (NT_SUCCESS(Status))
    {
        MmupSetRoot(Mmu->Context, Mmu->System);
        Status = MmupFlushTlb(Mmu->System, 0, 0);
    }

    for (Entry = Mmu->Spaces.Flink; Entry != &Mmu->Spaces && NT_SUCCESS(Status); Entry = Entry->Flink)
    {
        PDXGKRNL_GPUSPACE Space = CONTAINING_RECORD(Entry, DXGKRNL_GPUSPACE, Entry);

        Status = MmupRewriteTable(Space, Space->Root, 0);
        if (NT_SUCCESS(Status))
            Status = MmupReapply(Space);
        if (NT_SUCCESS(Status))
            Space->Generation = Generation;
    }
    if (NT_SUCCESS(Status))
        Mmu->System->Generation = Generation;
    else
        DXGKRNL_ERR("DxgkMmuRepair: 0x%08lx\n", Status);
    Mmu->Repairing = FALSE;
    return Status;
}

/* START AND STOP *************************************************************/

static NTSTATUS
MmupQuery(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    DXGK_QUERYPAGETABLELEVELDESCIN LevelIn;
    DXGK_QUERYGPUMMUCAPSIN CapsIn;
    DXGKARG_QUERYADAPTERINFO Query;
    UINT Shift = PAGE_SHIFT, i;
    NTSTATUS Status;

    RtlZeroMemory(&CapsIn, sizeof(CapsIn));
    RtlZeroMemory(&Query, sizeof(Query));
    Query.Type = DXGKQAITYPE_GPUMMUCAPS;
    Query.pInputData = &CapsIn;
    Query.InputDataSize = sizeof(CapsIn);
    Query.pOutputData = &Mmu->Caps;
    Query.OutputDataSize = sizeof(Mmu->Caps);
    Status = DXGK_CB_FULL(Adapter, DxgkDdiQueryAdapterInfo)(Adapter->MiniportDeviceContext, &Query);
    if (!NT_SUCCESS(Status))
    {
        DXGKRNL_ERR("MmupQuery: no GPUMMUCAPS: 0x%08lx\n", Status);
        return Status;
    }
    DXGKRNL_WARN("MmupQuery: caps 0x%x, update mode %d, %u address bits, %u levels\n",
                 Mmu->Caps.Value, Mmu->Caps.PageTableUpdateMode,
                 Mmu->Caps.VirtualAddressBitCount, Mmu->Caps.PageTableLevelCount);
    if (Mmu->Caps.PageTableLevelCount < 2 || Mmu->Caps.PageTableLevelCount > DXGK_MMU_MAX_LEVELS ||
        Mmu->Caps.VirtualAddressBitCount < 24 || Mmu->Caps.VirtualAddressBitCount > 63 ||
        (UINT)Mmu->Caps.PageTableUpdateMode > DXGK_PAGETABLEUPDATE_GPU_PHYSICAL ||
        (Mmu->Caps.PageTableLevelCount == 2 && DXGK_CB_FULL(Adapter, DxgkDdiGetRootPageTableSize) == NULL))
    {
        return STATUS_GRAPHICS_DRIVER_MISMATCH;
    }

    for (i = 0; i < Mmu->Caps.PageTableLevelCount; ++i)
    {
        DXGK_PAGE_TABLE_LEVEL_DESC *Level = &Mmu->Levels[i];
        BOOLEAN ResizableRoot = (Mmu->Caps.PageTableLevelCount == 2 && i == 1);

        RtlZeroMemory(&LevelIn, sizeof(LevelIn));
        LevelIn.LevelIndex = i;
        Query.Type = DXGKQAITYPE_PAGETABLELEVELDESC;
        Query.pInputData = &LevelIn;
        Query.InputDataSize = sizeof(LevelIn);
        Query.pOutputData = Level;
        Query.OutputDataSize = sizeof(*Level);
        Status = DXGK_CB_FULL(Adapter, DxgkDdiQueryAdapterInfo)(Adapter->MiniportDeviceContext, &Query);
        if (!NT_SUCCESS(Status))
        {
            DXGKRNL_ERR("MmupQuery: nothing about level %u: 0x%08lx\n", i, Status);
            return Status;
        }
        DXGKRNL_WARN("MmupQuery: level %u: %u bits, %u bytes, aligned to %u, segment %u (paging %u)\n",
                     i, Level->PageTableIndexBitCount, Level->PageTableSizeInBytes,
                     Level->PageTableAlignmentInBytes, Level->PageTableSegmentId,
                     Level->PagingProcessPageTableSegmentId);
        if (Level->PageTableIndexBitCount > 20 ||
            (Level->PageTableAlignmentInBytes & (Level->PageTableAlignmentInBytes - 1)) != 0 ||
            (!ResizableRoot && (Level->PageTableIndexBitCount == 0 || Level->PageTableSizeInBytes == 0)))
        {
            return STATUS_GRAPHICS_DRIVER_MISMATCH;
        }
        Mmu->Shift[i] = Shift;
        Shift += Level->PageTableIndexBitCount;
        if (Shift > 63)
            return STATUS_GRAPHICS_DRIVER_MISMATCH;
    }

    Mmu->LeafCover = 1ULL << Mmu->Shift[1];
    Mmu->Limit = 1ULL << Mmu->Caps.VirtualAddressBitCount;
    if (Mmu->Caps.PageTableLevelCount == 2)
        Mmu->Limit = min(Mmu->Limit, MMU_RESIZABLE_LIMIT);
    else
        Mmu->Limit = min(Mmu->Limit, 1ULL << Shift);
    return STATUS_SUCCESS;
}

/* The paging buffer, and for updates by GPU address the tables of the windows. */
static NTSTATUS
MmupMapPagingBuffers(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_SCHED Sched = Adapter->Sched;
    PDXGKRNL_MMU Mmu = Sched->Mmu;
    PDXGKRNL_PAGETABLE Leaf;
    UINT64 Window;
    NTSTATUS Status;

    Status = MmupOpenWindow(Adapter, Mmu->BufferAddress, 0, 0, Sched->Paging->Buffer,
                            (UINT)BYTES_TO_PAGES(Sched->Paging->Size));

    for (Window = Mmu->Source & ~(Mmu->LeafCover - 1);
         NT_SUCCESS(Status) && Window < Mmu->TableWindow + ((UINT64)Mmu->TableWindowPages << PAGE_SHIFT);
         Window += Mmu->LeafCover)
    {
        Status = MmupGetLeaf(Mmu->System, Window, FALSE, &Leaf);
        if (NT_SUCCESS(Status) && Leaf->Window != 0)
            Status = MmupOpenWindow(Adapter, Leaf->Window, Leaf->Address.SegmentId,
                                    Leaf->Address.SegmentOffset, NULL, (UINT)(Leaf->Size >> PAGE_SHIFT));
    }
    return Status;
}

/*
 * The paging process's addresses:
 *   Fixed:    the paging buffer, then the leaf tables behind the windows
 *   Windows:  source, destination, page table; in leaf tables of their own
 */
static NTSTATUS
MmupLayOut(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_SCHED Sched = Adapter->Sched;
    PDXGKRNL_MMU Mmu = Sched->Mmu;
    UINT64 Chunk = (UINT64)MMU_CHUNK_PAGES << PAGE_SHIFT;
    UINT64 LeafSize = ROUND_TO_PAGES(Mmu->Levels[0].PageTableSizeInBytes);
    UINT64 Fixed, Windows, TableSize, Base, Address;
    PDXGKRNL_PAGETABLE Leaf;
    PDXGKRNL_GPURANGE Range;
    NTSTATUS Status;
    UINT i;

    /* Room for the biggest table there is. */
    TableSize = Mmu->System->Root->Size;
    for (i = 0; i < Mmu->Caps.PageTableLevelCount; ++i)
        TableSize = max(TableSize, ROUND_TO_PAGES(Mmu->Levels[i].PageTableSizeInBytes));
    Mmu->TableWindowPages = (UINT)(TableSize >> PAGE_SHIFT);

    Windows = ALIGN_UP_BY(2 * Chunk + TableSize, Mmu->LeafCover);
    Fixed = ALIGN_UP_BY(Sched->Paging->Size + (Windows / Mmu->LeafCover) * LeafSize, Mmu->LeafCover);

    Status = MmupFindHole(Mmu->System, 0, 0, Fixed + Windows, Mmu->LeafCover, &Base);
    if (!NT_SUCCESS(Status))
        return Status;
    Range = MmupAllocate(sizeof(*Range));
    if (Range == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Range->Base = Base;
    Range->Size = Fixed + Windows;
    Range->Kind = GpuRangeDriver;
    MmupInsertRange(Mmu->System, Range);

    Mmu->BufferAddress = Base;
    Mmu->Source = Base + Fixed;
    Mmu->Destination = Mmu->Source + Chunk;
    Mmu->TableWindow = Mmu->Destination + Chunk;

    for (Address = Base; Address < Base + Fixed + Windows; Address += Mmu->LeafCover)
    {
        Status = MmupGetLeaf(Mmu->System, Address, TRUE, &Leaf);
        if (!NT_SUCCESS(Status))
            return Status;
        if (Address >= Mmu->Source)
            Leaf->Window = Base + Sched->Paging->Size + ((Address - Mmu->Source) / Mmu->LeafCover) * LeafSize;
    }
    return MmupMapPagingBuffers(Adapter);
}

/* Sched->Mmu is set and zeroed, the paging buffer exists, no job has run yet. */
NTSTATUS
DxgkMmuStart(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;
    PDXGKRNL_GPUSPACE Space;
    NTSTATUS Status;

    InitializeListHead(&Mmu->Spaces);
    if (DXGK_CB_FULL(Adapter, DxgkDdiSubmitCommandVirtual) == NULL ||
        DXGK_CB_FULL(Adapter, DxgkDdiSetRootPageTable) == NULL ||
        DXGK_CB_FULL(Adapter, DxgkDdiBuildPagingBuffer) == NULL)
    {
        return STATUS_GRAPHICS_DRIVER_MISMATCH;
    }

    Mmu->Entries = MmupAllocate(MMU_BATCH * sizeof(DXGK_PTE));
    Mmu->WindowEntries = MmupAllocate(MMU_BATCH * sizeof(DXGK_PTE));
    if (Mmu->Entries == NULL || Mmu->WindowEntries == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = MmupQuery(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    DxgkSchedLockMemory(Adapter);
    Mmu->Immediate = TRUE;

    /* The documented order: process, device, page tables, context. */
    Status = MmupCreateSpace(Adapter, NULL, FALSE, &Space);
    if (NT_SUCCESS(Status))
        Status = DxgkCreateSystemDevice(Adapter, &Mmu->Device);
    if (NT_SUCCESS(Status))
        Status = MmupCreateRoot(Space);
    if (NT_SUCCESS(Status))
        Status = MmupLayOut(Adapter);
    if (NT_SUCCESS(Status))
        Status = DxgkCreateSystemContext(Mmu->Device, Adapter->Sched->PagingNode, &Mmu->Context);

    Mmu->Immediate = FALSE;
    DxgkSchedUnlockMemory(Adapter);

    if (NT_SUCCESS(Status))
    {
        DXGKRNL_WARN("DxgkMmuStart: the card has its own addresses, %I64u MB of them per process, paging at 0x%I64x\n",
                     Mmu->Limit >> 20, Mmu->BufferAddress);
    }
    return Status;
}

/* No process has a device here any more. The scheduler frees the structure itself. */
VOID
DxgkMmuStop(_In_ PDXGKRNL_ADAPTER Adapter)
{
    PDXGKRNL_MMU Mmu = Adapter->Sched->Mmu;

    if (Mmu == NULL)
        return;

    DxgkSchedLockMemory(Adapter);
    while (Mmu->Spaces.Flink != NULL && !IsListEmpty(&Mmu->Spaces))
        MmupDestroySpace(CONTAINING_RECORD(Mmu->Spaces.Flink, DXGKRNL_GPUSPACE, Entry));
    Mmu->Gdi = NULL;
    DxgkSchedUnlockMemory(Adapter);

    if (Mmu->Device != NULL)
        DxgkDestroyKernelDevice(Mmu->Device);
    Mmu->Device = NULL;
    Mmu->Context = NULL;

    DxgkSchedLockMemory(Adapter);
    if (Mmu->System != NULL)
    {
        /* Its last entries go like the first ones came. */
        Mmu->Immediate = TRUE;
        MmupDestroySpace(Mmu->System);
        Mmu->System = NULL;
    }
    DxgkSchedUnlockMemory(Adapter);

    if (Mmu->Entries != NULL)
        ExFreePoolWithTag(Mmu->Entries, TAG_DXGK_MMU);
    if (Mmu->WindowEntries != NULL)
        ExFreePoolWithTag(Mmu->WindowEntries, TAG_DXGK_MMU);
}

/* EOF */
