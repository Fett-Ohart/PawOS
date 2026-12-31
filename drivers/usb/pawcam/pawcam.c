/*
 * PROJECT:     PawOS camera driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     USB Video Class cameras: the device
 *
 * Nearly every webcam speaks the USB Video Class. This driver reads its
 * pictures and hands them out as they are (see <drivers/pawcam.h>). Turning
 * them into something to look at is the work of the libraries in the program.
 */

#include "pawcam.h"

#define NDEBUG
#include <debug.h>

DRIVER_INITIALIZE DriverEntry;
static DRIVER_ADD_DEVICE PawcamAddDevice;
static DRIVER_UNLOAD PawcamUnload;
static DRIVER_DISPATCH PawcamPnp;
static DRIVER_DISPATCH PawcamPower;
static DRIVER_DISPATCH PawcamPass;
static DRIVER_DISPATCH PawcamDoor;

static
NTSTATUS
NTAPI
PawcamAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT Pdo)
{
    PCAMERA_EXTENSION Camera;
    PDEVICE_OBJECT Device;
    NTSTATUS Status;

    PAGED_CODE();

    Status = IoCreateDevice(DriverObject,
                            sizeof(CAMERA_EXTENSION),
                            NULL,
                            FILE_DEVICE_VIDEO,
                            FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &Device);
    if (!NT_SUCCESS(Status))
        return Status;

    Camera = Device->DeviceExtension;
    RtlZeroMemory(Camera, sizeof(*Camera));
    Camera->Self = Device;
    Camera->Pdo = Pdo;
    DoorInitialize(Camera);

    Camera->Lower = IoAttachDeviceToDeviceStack(Device, Pdo);
    if (!Camera->Lower)
    {
        IoDeleteDevice(Device);
        return STATUS_NO_SUCH_DEVICE;
    }

    Status = IoRegisterDeviceInterface(Pdo, &GUID_DEVINTERFACE_PAWCAM, NULL, &Camera->LinkName);
    if (!NT_SUCCESS(Status))
    {
        IoDetachDevice(Camera->Lower);
        IoDeleteDevice(Device);
        return Status;
    }

    Device->Flags |= DO_DIRECT_IO | (Camera->Lower->Flags & DO_POWER_PAGABLE);
    Device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
PawcamUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
}

static
NTSTATUS
PawcamStartDevice(
    _In_ PCAMERA_EXTENSION Camera)
{
    NTSTATUS Status;

    Status = UvcReadDescriptors(Camera);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = UvcSelectConfiguration(Camera);
    if (!NT_SUCCESS(Status))
        return Status;

    return DoorOpen(Camera);
}

static
NTSTATUS
NTAPI
PawcamPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PCAMERA_EXTENSION Camera = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    PAGED_CODE();

    Status = IoAcquireRemoveLock(&Camera->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
        return CompleteIrp(Irp, Status, 0);

    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            if (!IoForwardIrpSynchronously(Camera->Lower, Irp))
                Status = STATUS_UNSUCCESSFUL;
            else
                Status = Irp->IoStatus.Status;

            if (NT_SUCCESS(Status))
                Status = PawcamStartDevice(Camera);
            if (!NT_SUCCESS(Status))
                DPRINT1("pawcam: the camera doesn't start, %lx\n", Status);

            CompleteIrp(Irp, Status, Irp->IoStatus.Information);
            IoReleaseRemoveLock(&Camera->RemoveLock, Irp);
            return Status;

        case IRP_MN_STOP_DEVICE:
            DoorShut(Camera);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_SURPRISE_REMOVAL:
            Camera->IsGone = TRUE;
            DoorShut(Camera);
            KeSetEvent(&Camera->WatchEvent, IO_NO_INCREMENT, FALSE);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            DoorShut(Camera);
            Camera->IsGone = TRUE;
            KeSetEvent(&Camera->FrameEvent, IO_NO_INCREMENT, FALSE);
            KeSetEvent(&Camera->WatchEvent, IO_NO_INCREMENT, FALSE);
            IoReleaseRemoveLockAndWait(&Camera->RemoveLock, Irp);
            StreamCleanup(Camera);

            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Camera->Lower, Irp);

            IoDetachDevice(Camera->Lower);
            RtlFreeUnicodeString(&Camera->LinkName);
            if (Camera->Formats)
                ExFreePoolWithTag(Camera->Formats, PAWCAM_TAG);
            if (Camera->Config)
                ExFreePoolWithTag(Camera->Config, PAWCAM_TAG);
            IoDeleteDevice(DeviceObject);
            return Status;

        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(Camera->Lower, Irp);
    IoReleaseRemoveLock(&Camera->RemoveLock, Irp);
    return Status;
}

static
NTSTATUS
NTAPI
PawcamPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PCAMERA_EXTENSION Camera = DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Camera->Lower, Irp);
}

static
NTSTATUS
NTAPI
PawcamPass(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PCAMERA_EXTENSION Camera = DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Camera->Lower, Irp);
}

static
NTSTATUS
NTAPI
PawcamDoor(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    return DoorDispatch(DeviceObject->DeviceExtension, Irp);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    DriverObject->DriverUnload = PawcamUnload;
    DriverObject->DriverExtension->AddDevice = PawcamAddDevice;
    DriverObject->MajorFunction[IRP_MJ_PNP] = PawcamPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = PawcamPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = PawcamPass;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = PawcamDoor;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PawcamDoor;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = PawcamDoor;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = PawcamDoor;
    return STATUS_SUCCESS;
}
