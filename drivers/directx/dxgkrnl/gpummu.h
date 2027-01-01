/*
 * PROJECT:     PawOS DirectX Graphics Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Page tables for graphics cards with their own addresses (WDDM 2, GpuMmu)
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * See the top of gpummu.c for how it works and where it comes from.
 */

#pragma once

/* Our own limit; cards with more levels than that are refused. */
#define DXGK_MMU_MAX_LEVELS     8

/* One page table. Nobody but us and the miniport knows it exists. */
typedef struct _DXGKRNL_PAGETABLE
{
    UINT                            Level;          /* 0: the leaf tables */
    UINT                            Entries;
    SIZE_T                          Size;
    D3DGPU_PHYSICAL_ADDRESS         Address;        /* where the GPU finds it */
    PVOID                           Cpu;            /* where the CPU does; may be NULL */
    PVOID                           Memory;         /* system memory: what to free, */
    SIZE_T                          MemorySize;     /* and how much */
    PDXGKVMM_ALLOCATION             Place;          /* in a segment: its place there */
    D3DGPU_VIRTUAL_ADDRESS          Window;         /* mapped for good in the paging process */
    struct _DXGKRNL_PAGETABLE     **Children;       /* Level > 0: one for each entry */
} DXGKRNL_PAGETABLE, *PDXGKRNL_PAGETABLE;

typedef enum _DXGKRNL_GPURANGE_KIND
{
    GpuRangeNoAccess,       /* reserved, touching it is a fault */
    GpuRangeZero,           /* reserved, reads as zero */
    GpuRangeAllocation,     /* an allocation is mapped here */
    GpuRangeDriver,         /* the miniport reserved it for itself */
    GpuRangeSystemPage,     /* memory of ours, in one piece, its physical address is Offset */
} DXGKRNL_GPURANGE_KIND;

typedef struct _DXGKRNL_GPURANGE
{
    LIST_ENTRY                      Entry;          /* space's list, by address */
    struct _DXGKRNL_GPUSPACE       *Space;
    UINT64                          Base;
    UINT64                          Size;
    DXGKRNL_GPURANGE_KIND           Kind;
    BOOLEAN                         UserMappable;   /* GpuRangeDriver: programs may map into it */

    PDXGKVMM_ALLOCATION             Allocation;     /* GpuRangeAllocation */
    LIST_ENTRY                      AllocationEntry;
    UINT64                          Offset;
    D3DDDIGPUVIRTUALADDRESS_PROTECTION_TYPE Protection;
    UINT64                          DriverProtection;
} DXGKRNL_GPURANGE, *PDXGKRNL_GPURANGE;

/* The addresses of one process on one graphics card. */
typedef struct _DXGKRNL_GPUSPACE
{
    LIST_ENTRY                      Entry;
    PDXGKRNL_ADAPTER                Adapter;
    PEPROCESS                       Process;        /* compared, never followed; NULL: ours */
    HANDLE                          hKmdProcess;
    BOOLEAN                         HasKmdProcess;
    BOOLEAN                         Creating;       /* the miniport may reserve addresses */
    LIST_ENTRY                      Ranges;
    PDXGKRNL_PAGETABLE              Root;
    LONG                            Generation;     /* resets of the GPU its tables have seen */
} DXGKRNL_GPUSPACE, *PDXGKRNL_GPUSPACE;

typedef struct _DXGKRNL_MMU
{
    DXGK_GPUMMUCAPS                 Caps;
    DXGK_PAGE_TABLE_LEVEL_DESC      Levels[DXGK_MMU_MAX_LEVELS];
    UINT                            Shift[DXGK_MMU_MAX_LEVELS];     /* address bits below an entry */
    UINT64                          LeafCover;      /* bytes one leaf table describes */
    UINT64                          Limit;          /* first address there is no table for */

    LIST_ENTRY                      Spaces;

    PDXGKRNL_GPUSPACE               Gdi;            /* the one we draw the desktop in; also in Spaces */

    /* The paging process: the one who moves memory and writes page tables. */
    PDXGKRNL_GPUSPACE               System;
    PDXGKRNL_DEVICE                 Device;
    PDXGKRNL_CONTEXT                Context;
    BOOLEAN                         Immediate;      /* page tables are written by the CPU, now */
    BOOLEAN                         Repairing;
    BOOLEAN                         Hiding;         /* no new tables just to say "nothing here" */
    D3DGPU_VIRTUAL_ADDRESS          BufferAddress;  /* of the paging buffer */
    D3DGPU_VIRTUAL_ADDRESS          Source;         /* windows onto what is being moved */
    D3DGPU_VIRTUAL_ADDRESS          Destination;
    D3DGPU_VIRTUAL_ADDRESS          TableWindow;    /* onto the page table being written */
    PDXGKRNL_PAGETABLE              WindowTable;    /* which one it shows */
    UINT                            TableWindowPages;
    DXGK_PTE                       *Entries;        /* one batch of entries */
    DXGK_PTE                       *WindowEntries;  /* and one for the windows */
} DXGKRNL_MMU, *PDXGKRNL_MMU;

/* From the scheduler's start and stop. Caps: the card's own. */
NTSTATUS DxgkMmuStart(_In_ PDXGKRNL_ADAPTER Adapter);
VOID DxgkMmuStop(_In_ PDXGKRNL_ADAPTER Adapter);

/* Before a miniport's device is made. Gdi: ours for drawing. *KmdProcess: what it calls this process. */
NTSTATUS DxgkMmuOpenProcess(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_opt_ PEPROCESS Process, _In_ BOOLEAN Gdi,
    _Out_ PHANDLE KmdProcess);
HANDLE DxgkMmuQueryProcess(_In_ PDXGKRNL_ADAPTER Adapter);
VOID DxgkMmuCloseProcess(_In_ PDXGKRNL_ADAPTER Adapter, _In_ PEPROCESS Process);

/* Tells the miniport where the page tables of a new context are. */
NTSTATUS DxgkMmuAttachContext(_In_ PDXGKRNL_CONTEXT Context);

/* For the current process. */
NTSTATUS DxgkMmuReserve(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_ UINT64 Base, _In_ UINT64 Minimum, _In_ UINT64 Maximum, _In_ UINT64 Size,
    _In_ UINT ReservationType,
    _Out_ UINT64 *Address);
NTSTATUS DxgkMmuMap(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_ UINT64 Base, _In_ UINT64 Minimum, _In_ UINT64 Maximum,
    _In_opt_ PDXGKVMM_ALLOCATION Allocation, _In_ UINT64 Offset, _In_ UINT64 Size,
    _In_ D3DDDIGPUVIRTUALADDRESS_PROTECTION_TYPE Protection, _In_ UINT64 DriverProtection,
    _Out_ UINT64 *Address);
NTSTATUS DxgkMmuFree(_In_ PDXGKRNL_ADAPTER Adapter, _In_ UINT64 Base, _In_ UINT64 Size);
NTSTATUS DxgkMmuUpdate(_In_ PDXGKRNL_DEVICE Device, _In_ const D3DDDI_UPDATEGPUVIRTUALADDRESS_OPERATION *Operation);

/* A page of ours that stays where it is, for the current process's jobs to read and write. */
NTSTATUS DxgkMmuMapSystemPage(_In_ PDXGKRNL_ADAPTER Adapter, _In_ PHYSICAL_ADDRESS Page, _Out_ UINT64 *Address);
/* Once the process's jobs are done. */
VOID DxgkMmuUnmapSystemPage(_In_ PDXGKRNL_ADAPTER Adapter, _In_ PEPROCESS Process, _In_ UINT64 Address);

/* What the jobs of the desktop context use: they run in the GDI process. */
NTSTATUS DxgkMmuMapKernelBuffer(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_ PHYSICAL_ADDRESS Memory, _In_ UINT64 Size,
    _Out_ UINT64 *Address);
VOID DxgkMmuUnmapKernelBuffer(_In_ PDXGKRNL_ADAPTER Adapter, _In_ UINT64 Address, _In_ UINT64 Size);
NTSTATUS DxgkMmuMapForKernel(_In_ PDXGKVMM_ALLOCATION Allocation, _Out_ UINT64 *Address);

/* From the memory manager, memory mutex held. */
NTSTATUS DxgkMmuTransfer(_In_ PDXGKVMM_ALLOCATION Allocation, _In_ BOOLEAN ToSegment);
NTSTATUS DxgkMmuFill(_In_ PDXGKVMM_ALLOCATION Allocation);
NTSTATUS DxgkMmuShow(_In_ PDXGKVMM_ALLOCATION Allocation);
VOID DxgkMmuHide(_In_ PDXGKVMM_ALLOCATION Allocation);
VOID DxgkMmuForget(_In_ PDXGKVMM_ALLOCATION Allocation);

/* After a reset of the GPU: writes every page table again. Memory mutex held. */
NTSTATUS DxgkMmuRepair(_In_ PDXGKRNL_ADAPTER Adapter);

/* DXGKCB_RESERVEGPUVIRTUALADDRESSRANGE */
NTSTATUS APIENTRY DxgkCbReserveGpuVirtualAddressRange(
    _In_ HANDLE hAdapter,
    _Inout_ DXGKARGCB_RESERVEGPUVIRTUALADDRESSRANGE *Arguments);

/*
 * The calls of programs (gpucalls.c). FALSE: not for a card with page tables, and
 * nothing was done.
 */
BOOLEAN DxgkMmuDispatch(
    _In_ ULONG Code,
    _Inout_opt_ PVOID Buffer, _In_ ULONG Length,
    _Out_ PULONG_PTR Information,
    _Out_ PNTSTATUS Status);

/* EOF */
