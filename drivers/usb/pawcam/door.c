/*
 * PROJECT:     PawOS camera driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What programs ask of a camera (see <drivers/pawcam.h>)
 *
 * This file and stream.c are the same for every kind of camera. Where the
 * pictures come from is the business of the Source functions: uvc.c and
 * usbstream.c here, Linux's driver in drivers/graft/lxuvc.
 */

#include "pawcam.h"

#define NDEBUG
#include <debug.h>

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

VOID
DoorInitialize(
    _In_ PCAMERA_EXTENSION Camera)
{
    IoInitializeRemoveLock(&Camera->RemoveLock, PAWCAM_TAG, 0, 0);
    KeInitializeMutex(&Camera->StreamMutex, 0);
    KeInitializeSpinLock(&Camera->StreamLock);
    KeInitializeEvent(&Camera->UrbsDone, NotificationEvent, FALSE);
    KeInitializeEvent(&Camera->FrameEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Camera->WatchEvent, SynchronizationEvent, FALSE);
    Camera->WatchChange = 1;
}

/* From here on programs find the camera */
NTSTATUS
DoorOpen(
    _In_ PCAMERA_EXTENSION Camera)
{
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

VOID
DoorShut(
    _In_ PCAMERA_EXTENSION Camera)
{
    if (Camera->IsStarted)
        IoSetDeviceInterfaceState(&Camera->LinkName, FALSE);

    StreamStop(Camera, NULL);
    Camera->IsStarted = FALSE;
}

static
NTSTATUS
DoorCreateClose(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    if (Stack->MajorFunction == IRP_MJ_CREATE && (!Camera->IsStarted || Camera->IsGone))
        return CompleteIrp(Irp, STATUS_DEVICE_NOT_CONNECTED, 0);

    return CompleteIrp(Irp, STATUS_SUCCESS, 0);
}

/* The last handle is gone: whatever the program was doing, the camera goes off */
static
NTSTATUS
DoorCleanup(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PIRP Irp)
{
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
DoorDeviceControl(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PIRP Irp)
{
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
            Status = SourceGetProperty(Camera, &Property);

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

            Status = SourceSetProperty(Camera, Buffer);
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
DoorDispatch(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PIRP Irp)
{
    switch (IoGetCurrentIrpStackLocation(Irp)->MajorFunction)
    {
        case IRP_MJ_CREATE:
        case IRP_MJ_CLOSE:
            return DoorCreateClose(Camera, Irp);
        case IRP_MJ_CLEANUP:
            return DoorCleanup(Camera, Irp);
        case IRP_MJ_DEVICE_CONTROL:
            return DoorDeviceControl(Camera, Irp);
    }

    return CompleteIrp(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
}
