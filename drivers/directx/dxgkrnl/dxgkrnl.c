/*
 * PROJECT:     ReactOS WDDM DirectX Graphics Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Module entry point and global state
 * COPYRIGHT:   Copyright 2024 ReactOS WDDM Team
 *
 * DriverEntry
 * -----------
 * dxgkrnl.sys is a port driver that miniport drivers call into via
 * DxgkInitialize() during their own DriverEntry.  dxgkrnl's own
 * DriverEntry only:
 *
 *   1. Creates the control device object (\Device\DxgKrnl) for IOCTL-
 *      based communication with DXGI / D3D user-mode stubs.
 *   2. Installs the IRP_MJ_DEVICE_CONTROL and IRP_MJ_CREATE/CLOSE
 *      dispatch routines on that object.
 *   3. Initialises the global adapter list lock.
 *   4. Seeds the D3DKMT handle obfuscation cookie.
 *
 * DxgkInitialize / DxgkInitializeEx are called later by each miniport
 * and hook the miniport's own DriverObject.  Those functions live in
 * adapter.c.
 */

/* The PCH already defines NDEBUG and includes <debug.h> + "debug.h". */
#include "dxgkrnl_private.h"

#include "context.h"

/* ========================================================================
 * Global state
 * ====================================================================== */

/*
 * DxgkAdapterGlobalListLock / DxgkAdapterGlobalListHead
 *
 * System-wide list of all active DXGKRNL_ADAPTER instances.
 * Declared extern in dxgkrnl_private.h; defined here (single translation
 * unit owns the definition).
 */
KSPIN_LOCK   DxgkAdapterGlobalListLock;
LIST_ENTRY   DxgkAdapterGlobalListHead;

/*
 * GDxgControlDeviceObject
 *
 * The \\Device\\DxgKrnl device object used to service D3DKMT IOCTLs.
 */
PDEVICE_OBJECT GDxgControlDeviceObject = NULL;

/* ========================================================================
 * DriverEntry
 * ====================================================================== */

/*
 * DriverEntry
 *
 * Called once by the I/O manager when dxgkrnl.sys is first loaded.
 *
 * Parameters:
 *   DriverObject  — the DRIVER_OBJECT for dxgkrnl.sys itself.
 *   RegistryPath  — service registry key path (not currently used).
 *
 * Returns STATUS_SUCCESS or an NTSTATUS error code.
 */
NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT  DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS        Status;
    UNICODE_STRING  DeviceName;

    UNREFERENCED_PARAMETER(RegistryPath);

    DXGKRNL_TRACE("DriverEntry: dxgkrnl.sys loading\n");

    /* --- Initialise global adapter list --------------------------------- */

    KeInitializeSpinLock(&DxgkAdapterGlobalListLock);
    InitializeListHead(&DxgkAdapterGlobalListHead);

    /* --- Initialise debug helpers --------------------------------------- */

    DxgkDebugInit();

    /* --- Seed D3DKMT handle cookie (context.c) ------------------------- */

    DxgkSyncInitialize();
    Status = DxgkContextInit();
    if (!NT_SUCCESS(Status))
    {
        DXGKRNL_ERR("DriverEntry: DxgkContextInit failed 0x%08lX\n", Status);
        return Status;
    }

    /* --- Create the control device object ------------------------------- */

    RtlInitUnicodeString(&DeviceName, L"\\Device\\DxgKrnl");

    Status = IoCreateDevice(DriverObject,
                            0,              /* no device extension needed */
                            &DeviceName,
                            FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &GDxgControlDeviceObject);
    if (Status == STATUS_OBJECT_NAME_COLLISION)
    {
        /* Already loaded as boot driver — device exists from first load.
         * This is normal when dxgkrnl is Start=0 and gets re-entered. */
        DXGKRNL_TRACE("DriverEntry: \\Device\\DxgKrnl already exists (boot driver re-entry)\n");
        return STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(Status))
    {
        DXGKRNL_ERR("DriverEntry: IoCreateDevice failed 0x%08lX\n", Status);
        DxgkContextUninit();
        return Status;
    }

    {
        UNICODE_STRING SymlinkName, TargetName;
        NTSTATUS SymStatus;

        RtlInitUnicodeString(&SymlinkName, L"\\DosDevices\\DxgKrnl");
        RtlInitUnicodeString(&TargetName, L"\\Device\\DxgKrnl");
        SymStatus = IoCreateSymbolicLink(&SymlinkName, &TargetName);
        if (!NT_SUCCESS(SymStatus) &&
            SymStatus != STATUS_OBJECT_NAME_COLLISION)
        {
            DXGKRNL_WARN("DriverEntry: IoCreateSymbolicLink(DxgKrnl) "
                         "failed 0x%08lX\n", SymStatus);
        }
    }

    /* --- Install dispatch routines on the control device ---------------- */

    DriverObject->MajorFunction[IRP_MJ_CREATE]                  = DxgkDispatchCreate;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]                   = DxgkDispatchClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL]          = DxgkDispatchDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = DxgkDispatchDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP]                     = DxgkDispatchPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER]                   = DxgkDispatchPower;

    GDxgControlDeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    DXGKRNL_TRACE("DriverEntry: success — control device at %p\n",
                  GDxgControlDeviceObject);
    return STATUS_SUCCESS;
}
