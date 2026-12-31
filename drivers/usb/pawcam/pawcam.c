/*
 * PROJECT:     PawOS camera driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     USB Video Class cameras: the device, and what programs ask of it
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
static DRIVER_DISPATCH PawcamCreateClose;
static DRIVER_DISPATCH PawcamCleanup;
static DRIVER_DISPATCH PawcamDeviceControl;

static
NTSTATUS
CompleteIrp(
    _In_ PIRP Irp,
    _In_ NTSTATUS Status,
    _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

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
    IoInitializeRemoveLock(&Camera->RemoveLock, PAWCAM_TAG, 0, 0);
    KeInitializeMutex(&Camera->StreamMutex, 0);
    KeInitializeSpinLock(&Camera->StreamLock);
    KeInitializeEvent(&Camera->UrbsDone, NotificationEvent, FALSE);
    KeInitializeEvent(&Camera->FrameEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Camera->WatchEvent, SynchronizationEvent, FALSE);
    Camera->WatchChange = 1;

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

    Camera->IsStarted = TRUE;

    /* Programs show this name */
    {
        HANDLE Key;

        if (NT_SUCCESS(IoOpenDeviceInterfaceRegistryKey(&Camera->LinkName, KEY_SET_VALUE, &Key)))
        {
            UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"FriendlyName");

            ZwSetValueKey(Key, &ValueName, 0, REG_SZ, Camera->Info.Name,
                          (ULONG)(wcslen(Camera->Info.Name) + 1) * sizeof(WCHAR));
            ZwClose(Key);
        }
    }

    return IoSetDeviceInterfaceState(&Camera->LinkName, TRUE);
}

static
VOID
PawcamShutDoor(
    _In_ PCAMERA_EXTENSION Camera)
{
    if (Camera->IsStarted)
        IoSetDeviceInterfaceState(&Camera->LinkName, FALSE);

    StreamStop(Camera, NULL);
    Camera->IsStarted = FALSE;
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
            PawcamShutDoor(Camera);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_SURPRISE_REMOVAL:
            Camera->IsGone = TRUE;
            PawcamShutDoor(Camera);
            KeSetEvent(&Camera->WatchEvent, IO_NO_INCREMENT, FALSE);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            PawcamShutDoor(Camera);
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
PawcamCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PCAMERA_EXTENSION Camera = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    if (Stack->MajorFunction == IRP_MJ_CREATE && (!Camera->IsStarted || Camera->IsGone))
        return CompleteIrp(Irp, STATUS_DEVICE_NOT_CONNECTED, 0);

    return CompleteIrp(Irp, STATUS_SUCCESS, 0);
}

/* The last handle is gone: whatever the program was doing, the camera goes off */
static
NTSTATUS
NTAPI
PawcamCleanup(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PCAMERA_EXTENSION Camera = DeviceObject->DeviceExtension;

    if (NT_SUCCESS(IoAcquireRemoveLock(&Camera->RemoveLock, Irp)))
    {
        StreamStop(Camera, IoGetCurrentIrpStackLocation(Irp)->FileObject);
        StreamForgetWatcher(Camera, IoGetCurrentIrpStackLocation(Irp)->FileObject);
        IoReleaseRemoveLock(&Camera->RemoveLock, Irp);
    }

    return CompleteIrp(Irp, STATUS_SUCCESS, 0);
}

static
NTSTATUS
NTAPI
PawcamDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PCAMERA_EXTENSION Camera = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG InLength = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutLength = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG_PTR Information = 0;
    NTSTATUS Status;

    PAGED_CODE();

    Status = IoAcquireRemoveLock(&Camera->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
        return CompleteIrp(Irp, Status, 0);

    if (!Camera->IsStarted || Camera->IsGone)
    {
        Status = STATUS_DEVICE_NOT_CONNECTED;
        goto Exit;
    }

    switch (Stack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_PAWCAM_GET_INFO:
            if (OutLength < sizeof(PAWCAM_INFO))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            RtlCopyMemory(Buffer, &Camera->Info, sizeof(PAWCAM_INFO));
            Information = sizeof(PAWCAM_INFO);
            break;

        case IOCTL_PAWCAM_GET_FORMAT:
        {
            ULONG Index;

            if (InLength < sizeof(ULONG) || OutLength < sizeof(PAWCAM_FORMAT))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            Index = *(PULONG)Buffer;

            if (Index >= Camera->FormatCount)
            {
                Status = STATUS_NO_MORE_ENTRIES;
                break;
            }

            RtlCopyMemory(Buffer, &Camera->Formats[Index].Public, sizeof(PAWCAM_FORMAT));
            Information = sizeof(PAWCAM_FORMAT);
            break;
        }

        case IOCTL_PAWCAM_START:
            if (InLength < sizeof(PAWCAM_START) || OutLength < sizeof(PAWCAM_START))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            Status = StreamStart(Camera, Stack->FileObject, Buffer);
            if (NT_SUCCESS(Status))
                Information = sizeof(PAWCAM_START);
            break;

        case IOCTL_PAWCAM_STOP:
            StreamStop(Camera, Stack->FileObject);
            break;

        case IOCTL_PAWCAM_READ_FRAME:
            Buffer = Irp->MdlAddress ? MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority) : NULL;
            if (!Buffer)
            {
                Status = OutLength ? STATUS_INSUFFICIENT_RESOURCES : STATUS_BUFFER_TOO_SMALL;
                break;
            }

            Status = StreamRead(Camera, Stack->FileObject, Buffer, OutLength, &Information);
            break;

        case IOCTL_PAWCAM_WATCH:
            if (InLength < sizeof(PAWCAM_WATCH) || OutLength < sizeof(PAWCAM_WATCH))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            Status = StreamWatch(Camera, Stack->FileObject, Buffer);
            if (NT_SUCCESS(Status))
                Information = sizeof(PAWCAM_WATCH);
            break;

        case IOCTL_PAWCAM_ANSWER:
            if (InLength < sizeof(PAWCAM_ANSWER))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            Status = StreamAnswer(Camera, Stack->FileObject, Buffer);
            break;

        case IOCTL_PAWCAM_GET_PROPERTY:
        {
            PAWCAM_PROPERTY Property = { 0 };

            if (InLength < sizeof(ULONG) || OutLength < sizeof(PAWCAM_PROPERTY))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            Property.Property = *(PULONG)Buffer;
            Status = UvcGetProperty(Camera, &Property);

            if (NT_SUCCESS(Status))
            {
                RtlCopyMemory(Buffer, &Property, sizeof(Property));
                Information = sizeof(Property);
            }
            break;
        }

        case IOCTL_PAWCAM_SET_PROPERTY:
            if (InLength < sizeof(PAWCAM_PROPERTY))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            Status = UvcSetProperty(Camera, Buffer);
            break;

        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

Exit:
    CompleteIrp(Irp, Status, Information);
    IoReleaseRemoveLock(&Camera->RemoveLock, Irp);
    return Status;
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
    DriverObject->MajorFunction[IRP_MJ_CREATE] = PawcamCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PawcamCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = PawcamCleanup;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = PawcamDeviceControl;
    return STATUS_SUCCESS;
}
