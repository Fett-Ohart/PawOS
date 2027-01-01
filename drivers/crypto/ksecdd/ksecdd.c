/*
 * PROJECT:     ReactOS Kernel Security Support Provider Interface Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver entry point for ksecdd
 * COPYRIGHT:   Copyright 2014 Timo Kreuzer <timo.kreuzer@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "ksecdd.h"

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

PDEVICE_OBJECT KsecDeviceObject;
PDEVICE_OBJECT KsecCngDeviceObject;


/* FUNCTIONS ******************************************************************/

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING DeviceName = RTL_CONSTANT_STRING(L"\\Device\\KsecDD");
    UNICODE_STRING CngDeviceName = RTL_CONSTANT_STRING(L"\\Device\\CNG");
    NTSTATUS Status;

    /* Create the KsecDD device */
    Status = IoCreateDevice(DriverObject,
                            0,
                            &DeviceName,
                            FILE_DEVICE_KSEC,
                            0x100u,
                            FALSE,
                            &KsecDeviceObject);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to create KsecDD device: 0x%lx\n", Status);
        return Status;
    }

    /* The same driver under the name random numbers come from on newer Windows.
       Sandboxes (Chromium, Firefox, Thunderbird) close every handle to KsecDD
       and leave this one alone. */
    Status = IoCreateDevice(DriverObject,
                            0,
                            &CngDeviceName,
                            FILE_DEVICE_KSEC,
                            0x100u,
                            FALSE,
                            &KsecCngDeviceObject);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to create CNG device: 0x%lx\n", Status);
        IoDeleteDevice(KsecDeviceObject);
        return Status;
    }

    /* Set up dispatch table */
    DriverObject->MajorFunction[IRP_MJ_CREATE] = KsecDdDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = KsecDdDispatch;
    DriverObject->MajorFunction[IRP_MJ_READ] = KsecDdDispatch;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = KsecDdDispatch;
    DriverObject->MajorFunction[IRP_MJ_QUERY_INFORMATION] = KsecDdDispatch;
    DriverObject->MajorFunction[IRP_MJ_QUERY_VOLUME_INFORMATION] = KsecDdDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = KsecDdDispatch;

    /* Everything secret starts with good random numbers, so these come first */
    Status = KsecInitializeRandom();
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Failed to initialize random numbers: 0x%lx\n", Status);
        IoDeleteDevice(KsecCngDeviceObject);
        IoDeleteDevice(KsecDeviceObject);
        return Status;
    }

    /* Initialize */
    KsecInitializeEncryptionSupport();

    return STATUS_SUCCESS;
}
