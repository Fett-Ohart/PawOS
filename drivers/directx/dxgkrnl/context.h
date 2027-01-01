/*
 * PROJECT:     ReactOS DirectX Graphics Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WDDM device/context lifecycle — private declarations
 * COPYRIGHT:   Copyright 2024 ReactOS Team
 */

#pragma once

/*
 * DxgkContextInit
 *
 * Called from DriverEntry.  Seeds the handle obfuscation cookie and
 * registers DxgkProcessCleanup with PsSetCreateProcessNotifyRoutineEx.
 *
 * IRQL: PASSIVE_LEVEL
 */
NTSTATUS
DxgkContextInit(VOID);

/*
 * DxgkContextUninit
 *
 * Called from DriverUnload.  Deregisters the process-exit notification.
 *
 * IRQL: PASSIVE_LEVEL
 */
VOID
DxgkContextUninit(VOID);

/*
 * DxgkProcessCleanup
 *
 * PCREATE_PROCESS_NOTIFY_ROUTINE_EX callback invoked on process create/exit.
 * Destroys any DXGKRNL_DEVICE objects owned by the exiting process.
 * CreateInfo != NULL means process creation (ignored); NULL means process exit.
 *
 * IRQL: PASSIVE_LEVEL
 */
VOID
NTAPI
DxgkProcessCleanup(
    _Inout_  PEPROCESS              Process,
    _In_     HANDLE                 ProcessId,
    _In_opt_ PPS_CREATE_NOTIFY_INFO CreateInfo);

/* A device of this process, held until DxgkReleaseDevice. NULL if there's none. */
PDXGKRNL_DEVICE
DxgkReferenceDevice(
    _In_ D3DKMT_HANDLE Handle);

VOID
DxgkReleaseDevice(
    _In_ PDXGKRNL_DEVICE Device);

/* A context by its handle, held until DxgkReleaseContext. NULL if there's none. */
PDXGKRNL_CONTEXT
DxgkReferenceContext(
    _In_ D3DKMT_HANDLE Handle);

VOID
DxgkReleaseContext(
    _In_ PDXGKRNL_CONTEXT Context);

/* A device and context of our own, for the desktop. They belong to no process. */
NTSTATUS
DxgkCreateKernelDevice(
    _In_  PDXGKRNL_ADAPTER  Adapter,
    _Out_ PDXGKRNL_DEVICE  *OutDevice);

NTSTATUS
DxgkCreateKernelContext(
    _In_  PDXGKRNL_DEVICE   Device,
    _In_  UINT              NodeOrdinal,
    _Out_ PDXGKRNL_CONTEXT *OutContext);

/* The paging process's own, for cards with page tables (gpummu.c). */
NTSTATUS
DxgkCreateSystemDevice(
    _In_  PDXGKRNL_ADAPTER  Adapter,
    _Out_ PDXGKRNL_DEVICE  *OutDevice);

NTSTATUS
DxgkCreateSystemContext(
    _In_  PDXGKRNL_DEVICE   Device,
    _In_  UINT              NodeOrdinal,
    _Out_ PDXGKRNL_CONTEXT *OutContext);

/* D3DKMTCreateContextVirtual */
NTSTATUS
DxgkCreateContextVirtual(
    _Inout_ D3DKMT_CREATECONTEXTVIRTUAL *Create);

VOID
DxgkDestroyKernelDevice(
    _In_ PDXGKRNL_DEVICE Device);
