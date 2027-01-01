/*
 * PROJECT:     PawOS DirectX Graphics Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What programs ask of graphics cards with their own addresses (WDDM 2)
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * Written from Microsoft's public documentation of D3DKMTMapGpuVirtualAddress,
 * D3DKMTReserveGpuVirtualAddress, D3DKMTFreeGpuVirtualAddress,
 * D3DKMTUpdateGpuVirtualAddress, D3DKMTMakeResident, D3DKMTEvict and
 * D3DKMTSubmitCommand.
 *
 * All of it is done when the call returns. So there is never a paging fence to
 * wait for (PagingFenceValue 0) and never STATUS_PENDING.
 */

#include "dxgkrnl_private.h"
#include "sched.h"
#include "vidmm.h"
#include "d3dkmt.h"
#include "context.h"
#include "gpummu.h"
#include "sync.h"

#include <pseh/pseh2.h>

/* Ours. Microsoft's pages name none. */
#define MMU_MAX_OPERATIONS      4096
#define MMU_MAX_ALLOCATIONS     4096
#define MMU_FENCE_PATIENCE_MS   10000

/* A copy of a list the program has. */
static NTSTATUS
MmucCapture(
    _In_ const VOID *User,
    _In_ UINT Count,
    _In_ UINT Limit,
    _In_ SIZE_T Each,
    _Out_ PVOID *Copy)
{
    NTSTATUS Status = STATUS_SUCCESS;

    *Copy = NULL;
    if (User == NULL || Count == 0 || Count > Limit)
        return STATUS_INVALID_PARAMETER;
    *Copy = ExAllocatePoolWithTag(PagedPool, Count * Each, TAG_DXGK_ADAPTER);
    if (*Copy == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    _SEH2_TRY
    {
        ProbeForRead(User, Count * Each, sizeof(ULONG));
        RtlCopyMemory(*Copy, User, Count * Each);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(*Copy, TAG_DXGK_ADAPTER);
        *Copy = NULL;
    }
    return Status;
}

static BOOLEAN
MmucHasMmu(_In_opt_ PDXGKRNL_ADAPTER Adapter)
{
    return Adapter != NULL && Adapter->Sched != NULL && Adapter->Sched->Mmu != NULL;
}

/* NULL: not a device of this process, or not on a card of this kind. */
static PDXGKRNL_DEVICE
MmucGetDevice(_In_ D3DKMT_HANDLE Handle)
{
    PDXGKRNL_DEVICE Device = DxgkReferenceDevice(Handle);

    if (Device != NULL && !MmucHasMmu(Device->Adapter))
    {
        DxgkReleaseDevice(Device);
        Device = NULL;
    }
    return Device;
}

static NTSTATUS
MmucMap(
    _In_ PDXGKRNL_DEVICE Device,
    _Inout_ D3DDDI_MAPGPUVIRTUALADDRESS *Map)
{
    PDXGKVMM_ALLOCATION Allocation = NULL;
    NTSTATUS Status = STATUS_SUCCESS;
    HANDLE Handle;

    if (Map->OffsetInPages > MAXLONG || Map->SizeInPages > MAXLONG)
        return STATUS_INVALID_PARAMETER;
    if (Map->hAllocation != 0)
    {
        Allocation = DxgkVidMmReferenceAllocation(Map->hAllocation);
        if (Allocation == NULL)
            return STATUS_INVALID_HANDLE;
        if (!DxgkVidMmIsOpenTo(Allocation, Device))
            Status = STATUS_INVALID_PARAMETER;
        else
            Status = DxgkSchedOpenAllocation(Allocation, Device, &Handle);
    }
    if (NT_SUCCESS(Status))
    {
        Status = DxgkMmuMap(Device->Adapter, Map->BaseAddress, Map->MinimumAddress, Map->MaximumAddress,
                            Allocation, Map->OffsetInPages * PAGE_SIZE, Map->SizeInPages * PAGE_SIZE,
                            Map->Protection, Map->DriverProtection, &Map->VirtualAddress);
    }
    if (Allocation != NULL)
        InterlockedDecrement(&Allocation->Jobs);
    Map->PagingFenceValue = 0;
    return Status;
}

static NTSTATUS
MmucUpdate(
    _In_ PDXGKRNL_DEVICE Device,
    _In_ const D3DKMT_UPDATEGPUVIRTUALADDRESS *Update)
{
    D3DDDI_UPDATEGPUVIRTUALADDRESS_OPERATION *Operations;
    PDXGKRNL_CONTEXT Context;
    UINT64 FenceValue;
    NTSTATUS Status;
    PVOID Copy;
    UINT i;

    Status = MmucCapture(Update->Operations, Update->NumOperations, MMU_MAX_OPERATIONS,
                         sizeof(*Operations), &Copy);
    if (!NT_SUCCESS(Status))
        return Status;
    Operations = Copy;

    /* It comes after what the context was given so far. */
    Context = DxgkReferenceContext(Update->hContext);
    if (Context == NULL)
    {
        Status = STATUS_INVALID_HANDLE;
    }
    else
    {
        if (Context->Device != Device)
            Status = STATUS_INVALID_HANDLE;
        else
            DxgkSchedWaitContext(Context);
        DxgkReleaseContext(Context);
    }
    if (NT_SUCCESS(Status) && !Update->Flags.DoNotWait && Update->hFenceObject != 0)
    {
        FenceValue = Update->FenceValue;
        Status = DxgkSyncCpuWait(Device->Handle, &Update->hFenceObject, &FenceValue, 1, FALSE, NULL,
                                 MMU_FENCE_PATIENCE_MS);
    }

    for (i = 0; i < Update->NumOperations && NT_SUCCESS(Status); ++i)
        Status = DxgkMmuUpdate(Device, &Operations[i]);
    ExFreePoolWithTag(Copy, TAG_DXGK_ADAPTER);

    if (NT_SUCCESS(Status) && Update->hFenceObject != 0)
    {
        FenceValue = Update->FenceValue + 1;
        Status = DxgkSyncCpuSignal(Device->Handle, &Update->hFenceObject, &FenceValue, 1, FALSE);
    }
    return Status;
}

/* *Count: how many of them worked. */
static NTSTATUS
MmucReside(
    _In_ PDXGKRNL_DEVICE Device,
    _In_ const D3DKMT_HANDLE *List,
    _Inout_ UINT *Count,
    _In_ BOOLEAN Resident)
{
    PDXGKVMM_ALLOCATION Allocation;
    D3DKMT_HANDLE *Handles;
    UINT Wanted = *Count, i;
    NTSTATUS Status;
    PVOID Copy;

    *Count = 0;
    if (Wanted == 0)
        return STATUS_SUCCESS;
    Status = MmucCapture(List, Wanted, MMU_MAX_ALLOCATIONS, sizeof(*Handles), &Copy);
    if (!NT_SUCCESS(Status))
        return Status;
    Handles = Copy;

    /* The jobs given so far may still need what goes. */
    if (!Resident)
        DxgkSchedWaitProcess(Device->Adapter, Device->Process);

    for (i = 0; i < Wanted && NT_SUCCESS(Status); ++i)
    {
        Allocation = DxgkVidMmReferenceAllocation(Handles[i]);
        if (Allocation == NULL)
        {
            Status = STATUS_INVALID_HANDLE;
            break;
        }
        if (!DxgkVidMmIsOpenTo(Allocation, Device))
            Status = STATUS_INVALID_PARAMETER;
        else if (Resident)
            Status = DxgkSchedMakeResident(Allocation, Device);
        else
            Status = DxgkSchedEvict(Allocation, Device);
        InterlockedDecrement(&Allocation->Jobs);
    }
    if (NT_SUCCESS(Status))
        *Count = Wanted;
    else if (i != 0)
        *Count = i - 1;
    ExFreePoolWithTag(Copy, TAG_DXGK_ADAPTER);
    return Status;
}

static NTSTATUS
MmucSubmit(_In_ const D3DKMT_SUBMITCOMMAND *Submit)
{
    PDXGKRNL_CONTEXT Context;
    NTSTATUS Status;

    if (Submit->BroadcastContextCount != 1)
        return STATUS_INVALID_PARAMETER;
    Context = DxgkReferenceContext(Submit->BroadcastContext[0]);
    if (Context == NULL)
        return STATUS_INVALID_HANDLE;
    if (Context->Device->Process != PsGetCurrentProcess())
        Status = STATUS_INVALID_HANDLE;
    else
        Status = DxgkSchedSubmitVirtual(Context, Submit);
    DxgkReleaseContext(Context);
    return Status;
}

#define MMUC_ARGUMENTS(Type) \
    if (Length < sizeof(Type) || Buffer == NULL) \
    { \
        *Status = STATUS_BUFFER_TOO_SMALL; \
        return TRUE; \
    }

BOOLEAN
DxgkMmuDispatch(
    _In_ ULONG Code,
    _Inout_opt_ PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG_PTR Information,
    _Out_ PNTSTATUS Status)
{
    PDXGKRNL_ADAPTER Adapter = NULL;
    PDXGKRNL_DEVICE Device;

    *Information = 0;
    *Status = STATUS_SUCCESS;

    switch (Code)
    {
        case IOCTL_D3DKMT_SUBMITCOMMAND:
            MMUC_ARGUMENTS(D3DKMT_SUBMITCOMMAND);
            *Status = MmucSubmit(Buffer);
            return TRUE;

        case IOCTL_D3DKMT_CREATECONTEXTVIRTUAL:
            MMUC_ARGUMENTS(D3DKMT_CREATECONTEXTVIRTUAL);
            *Status = DxgkCreateContextVirtual(Buffer);
            if (NT_SUCCESS(*Status))
                *Information = sizeof(D3DKMT_CREATECONTEXTVIRTUAL);
            return TRUE;

        case IOCTL_D3DKMT_MAPGPUVIRTUALADDRESS:
        {
            D3DDDI_MAPGPUVIRTUALADDRESS *Map = Buffer;

            MMUC_ARGUMENTS(D3DDDI_MAPGPUVIRTUALADDRESS);
            Device = MmucGetDevice(DxgkPagingQueueDevice(Map->hPagingQueue));
            if (Device == NULL)
                return FALSE;
            *Status = MmucMap(Device, Map);
            DxgkReleaseDevice(Device);
            if (NT_SUCCESS(*Status))
                *Information = sizeof(*Map);
            return TRUE;
        }

        case IOCTL_D3DKMT_RESERVEGPUVIRTUALADDRESS:
        {
            D3DDDI_RESERVEGPUVIRTUALADDRESS *Reserve = Buffer;

            MMUC_ARGUMENTS(D3DDDI_RESERVEGPUVIRTUALADDRESS);
            Device = MmucGetDevice(DxgkPagingQueueDevice(Reserve->hPagingQueue));
            if (Device != NULL)
                Adapter = Device->Adapter;
            else
                Adapter = DxgkLookupAdapterByHandle(Reserve->hAdapter);
            if (!MmucHasMmu(Adapter))
                return FALSE;
            *Status = DxgkMmuReserve(Adapter, Reserve->BaseAddress, Reserve->MinimumAddress,
                                     Reserve->MaximumAddress, Reserve->Size, Reserve->ReservationType,
                                     &Reserve->VirtualAddress);
            Reserve->PagingFenceValue = 0;
            if (Device != NULL)
                DxgkReleaseDevice(Device);
            if (NT_SUCCESS(*Status))
                *Information = sizeof(*Reserve);
            return TRUE;
        }

        case IOCTL_D3DKMT_FREEGPUVIRTUALADDRESS:
        {
            D3DKMT_FREEGPUVIRTUALADDRESS *Free = Buffer;

            MMUC_ARGUMENTS(D3DKMT_FREEGPUVIRTUALADDRESS);
            Adapter = DxgkLookupAdapterByHandle(Free->hAdapter);
            if (!MmucHasMmu(Adapter))
                return FALSE;
            *Status = DxgkMmuFree(Adapter, Free->BaseAddress, Free->Size);
            return TRUE;
        }

        case IOCTL_D3DKMT_UPDATEGPUVIRTUALADDRESS:
        {
            D3DKMT_UPDATEGPUVIRTUALADDRESS *Update = Buffer;

            MMUC_ARGUMENTS(D3DKMT_UPDATEGPUVIRTUALADDRESS);
            Device = MmucGetDevice(Update->hDevice);
            if (Device == NULL)
                return FALSE;
            *Status = MmucUpdate(Device, Update);
            DxgkReleaseDevice(Device);
            return TRUE;
        }

        case IOCTL_D3DKMT_MAKERESIDENT:
        {
            D3DDDI_MAKERESIDENT *Make = Buffer;

            MMUC_ARGUMENTS(D3DDDI_MAKERESIDENT);
            Device = MmucGetDevice(DxgkPagingQueueDevice(Make->hPagingQueue));
            if (Device == NULL)
                return FALSE;
            Make->PagingFenceValue = 0;
            Make->NumBytesToTrim = 0;
            *Status = MmucReside(Device, Make->AllocationList, &Make->NumAllocations, TRUE);
            DxgkReleaseDevice(Device);
            if (NT_SUCCESS(*Status))
                *Information = sizeof(*Make);
            return TRUE;
        }

        case IOCTL_D3DKMT_EVICT:
        {
            D3DKMT_EVICT *Evict = Buffer;
            UINT Count;

            MMUC_ARGUMENTS(D3DKMT_EVICT);
            Device = MmucGetDevice(Evict->hDevice);
            if (Device == NULL)
                return FALSE;
            Evict->NumBytesToTrim = 0;
            Count = Evict->NumAllocations;
            *Status = MmucReside(Device, Evict->AllocationList, &Count, FALSE);
            DxgkReleaseDevice(Device);
            if (NT_SUCCESS(*Status))
                *Information = sizeof(*Evict);
            return TRUE;
        }
    }
    return FALSE;
}

/* EOF */
