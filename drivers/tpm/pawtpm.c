/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     TPM 2.0 driver: the Windows side
 */

#include "pawtpm.h"
#define NDEBUG
#include <debug.h>

static const WCHAR DeviceName[] = L"\\Device\\PawTpm";
static const WCHAR LinkName[] = L"\\DosDevices\\PawTpm";

static VOID Take(PTPM_EXTENSION Ext)
{
    KeWaitForSingleObject(&Ext->Free, Executive, KernelMode, FALSE, NULL);
}

static VOID Leave(PTPM_EXTENSION Ext)
{
    KeSetEvent(&Ext->Free, IO_NO_INCREMENT, FALSE);
}

NTSTATUS TpmAskFirmware(PTPM_EXTENSION Ext, ULONG Code, PVOID Out, ULONG OutLength, PULONG Returned)
{
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;
    KEVENT Event;
    PIRP Irp;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(Code, Ext->Lower, NULL, 0, Out, OutLength, TRUE, &Event, &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = IoCallDriver(Ext->Lower, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }
    if (Returned)
        *Returned = NT_SUCCESS(Status) ? (ULONG)IoStatus.Information : 0;
    return Status;
}

static NTSTATUS Complete(PIRP Irp, NTSTATUS Status, ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* Programs **************************************************************/

static DRIVER_DISPATCH TpmCreate;
static NTSTATUS NTAPI TpmCreate(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PTPM_EXTENSION Ext = DeviceObject->DeviceExtension;
    PFILE_OBJECT File = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    SECURITY_SUBJECT_CONTEXT Subject;
    PTPM_SPACE Space;

    if (!Ext->Started)
        return Complete(Irp, STATUS_DEVICE_NOT_READY, 0);
    if (!File || File->FileName.Length)
        return Complete(Irp, STATUS_OBJECT_NAME_NOT_FOUND, 0);

    Space = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Space), TAG_TPM);
    if (!Space)
        return Complete(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    RtlZeroMemory(Space, sizeof(*Space));

    SeCaptureSubjectContext(&Subject);
    SeLockSubjectContext(&Subject);
    Space->Admin = SeTokenIsAdmin(SeQuerySubjectContextToken(&Subject));
    SeUnlockSubjectContext(&Subject);
    SeReleaseSubjectContext(&Subject);

    File->FsContext = Space;
    return Complete(Irp, STATUS_SUCCESS, FILE_OPENED);
}

static DRIVER_DISPATCH TpmClose;
static NTSTATUS NTAPI TpmClose(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PTPM_EXTENSION Ext = DeviceObject->DeviceExtension;
    PTPM_SPACE Space = IoGetCurrentIrpStackLocation(Irp)->FileObject->FsContext;

    if (Space)
    {
        Take(Ext);
        SpaceEmpty(Ext, Space);
        Leave(Ext);
        ExFreePoolWithTag(Space, TAG_TPM);
    }
    return Complete(Irp, STATUS_SUCCESS, 0);
}

static DRIVER_DISPATCH TpmDone;
static NTSTATUS NTAPI TpmDone(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    return Complete(Irp, STATUS_SUCCESS, 0);
}

static NTSTATUS Submit(PTPM_EXTENSION Ext, PTPM_SPACE Space, PUCHAR Shared, ULONG InLength, ULONG OutLength, PULONG_PTR Information)
{
    PUCHAR Buffer;
    NTSTATUS Status;
    ULONG Length = 0;

    if (InLength > PAWTPM_MAX_COMMAND)
        return STATUS_INVALID_BUFFER_SIZE;

    Buffer = ExAllocatePoolWithTag(NonPagedPool, PAWTPM_MAX_COMMAND, TAG_TPM);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(Buffer, Shared, InLength);

    Take(Ext);
    if (!Ext->Started)
        Status = STATUS_DEVICE_NOT_READY;
    else
    {
        /* "Cancel" means what is running, not what comes later */
        InterlockedExchange(&Space->Cancel, 0);
        Status = SpaceCommand(Ext, Space, Buffer, InLength, &Length);
        RtlSecureZeroMemory(Ext->Scratch, 2 * PAWTPM_MAX_COMMAND);
    }
    Leave(Ext);

    if (NT_SUCCESS(Status))
    {
        if (Length > OutLength)
            Status = STATUS_BUFFER_TOO_SMALL;
        else
        {
            RtlCopyMemory(Shared, Buffer, Length);
            *Information = Length;
        }
    }

    /* There may have been a password in it, or a key */
    RtlSecureZeroMemory(Buffer, PAWTPM_MAX_COMMAND);
    ExFreePoolWithTag(Buffer, TAG_TPM);
    return Status;
}

static DRIVER_DISPATCH TpmControl;
static NTSTATUS NTAPI TpmControl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PTPM_EXTENSION Ext = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG OutLength = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PTPM_SPACE Space = Stack->FileObject ? Stack->FileObject->FsContext : NULL;
    ULONG_PTR Information = 0;
    NTSTATUS Status;

    if (!Space)
    {
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(Ext->Lower, Irp);
    }

    Status = IoAcquireRemoveLock(&Ext->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
        return Complete(Irp, Status, 0);

    switch (Stack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_PAWTPM_INFO:
            if (OutLength < sizeof(PAWTPM_INFO))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            *(PPAWTPM_INFO)Irp->AssociatedIrp.SystemBuffer = Ext->Info;
            Information = sizeof(PAWTPM_INFO);
            break;

        case IOCTL_PAWTPM_SUBMIT:
            Status = Submit(Ext, Space, Irp->AssociatedIrp.SystemBuffer,
                            Stack->Parameters.DeviceIoControl.InputBufferLength, OutLength, &Information);
            break;

        case IOCTL_PAWTPM_CANCEL:
            InterlockedExchange(&Space->Cancel, 1);
            break;

        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
    }

    IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
    return Complete(Irp, Status, Information);
}

/* The PC ****************************************************************/

static VOID Stop(PTPM_EXTENSION Ext)
{
    Take(Ext);
    if (Ext->Started)
        TpmGoodbye(Ext);
    Ext->Started = FALSE;
    Leave(Ext);
}

static DRIVER_DISPATCH TpmShutdown;
static NTSTATUS NTAPI TpmShutdown(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    Stop(DeviceObject->DeviceExtension);
    return Complete(Irp, STATUS_SUCCESS, 0);
}

static IO_COMPLETION_ROUTINE Signal;
static NTSTATUS NTAPI Signal(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS Start(PTPM_EXTENSION Ext, PIRP Irp)
{
    UNICODE_STRING Name, Link;
    NTSTATUS Status;
    KEVENT Event;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, Signal, &Event, TRUE, TRUE, TRUE);
    if (IoCallDriver(Ext->Lower, Irp) == STATUS_PENDING)
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    Status = Irp->IoStatus.Status;
    if (!NT_SUCCESS(Status))
        return Status;

    Take(Ext);
    Ext->Resources = IoGetCurrentIrpStackLocation(Irp)->Parameters.StartDevice.AllocatedResourcesTranslated;
    Status = ChipOpen(Ext);
    Ext->Resources = NULL;
    if (NT_SUCCESS(Status))
        Status = TpmWake(Ext);
    if (!NT_SUCCESS(Status))
        ChipClose(Ext);
    Ext->Started = NT_SUCCESS(Status);
    Leave(Ext);

    if (!Ext->Started)
    {
        DPRINT1("pawtpm: no luck with this TPM, start method %lu, 0x%lx\n", Ext->Method, Status);
        return Status;
    }

    DPRINT1("pawtpm: TPM 2.0 by \"%s\", start method %lu, %lu commands\n", Ext->Info.Maker, Ext->Method, Ext->CommandCount);
    if (!Ext->Linked)
    {
        RtlInitUnicodeString(&Name, DeviceName);
        RtlInitUnicodeString(&Link, LinkName);
        Ext->Linked = NT_SUCCESS(IoCreateSymbolicLink(&Link, &Name));
        IoRegisterShutdownNotification(Ext->Self);
    }
    return STATUS_SUCCESS;
}

static DRIVER_DISPATCH TpmPnp;
static NTSTATUS NTAPI TpmPnp(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PTPM_EXTENSION Ext = DeviceObject->DeviceExtension;
    PDEVICE_OBJECT Lower = Ext->Lower;
    UNICODE_STRING Link;
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&Ext->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
        return Complete(Irp, Status, 0);

    switch (IoGetCurrentIrpStackLocation(Irp)->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            Status = Start(Ext, Irp);
            IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
            return Complete(Irp, Status, 0);

        case IRP_MN_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
            Stop(Ext);
            ChipClose(Ext);
            /* fall through */
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            IoReleaseRemoveLockAndWait(&Ext->RemoveLock, Irp);
            Stop(Ext);
            ChipClose(Ext);
            if (Ext->Linked)
            {
                IoUnregisterShutdownNotification(DeviceObject);
                RtlInitUnicodeString(&Link, LinkName);
                IoDeleteSymbolicLink(&Link);
            }
            if (Ext->Scratch)
                ExFreePoolWithTag(Ext->Scratch, TAG_TPM);
            if (Ext->Commands)
                ExFreePoolWithTag(Ext->Commands, TAG_TPM);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Lower, Irp);
            IoDetachDevice(Lower);
            IoDeleteDevice(DeviceObject);
            return Status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(Lower, Irp);
    IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
    return Status;
}

static DRIVER_DISPATCH TpmPower;
static NTSTATUS NTAPI TpmPower(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PTPM_EXTENSION Ext = DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Ext->Lower, Irp);
}

static DRIVER_DISPATCH TpmPassDown;
static NTSTATUS NTAPI TpmPassDown(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PTPM_EXTENSION Ext = DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Ext->Lower, Irp);
}

static DRIVER_ADD_DEVICE TpmAddDevice;
static NTSTATUS NTAPI TpmAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT DeviceObject;
    UNICODE_STRING Name;
    PTPM_EXTENSION Ext;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, DeviceName);
    Status = IoCreateDevice(DriverObject, sizeof(*Ext), &Name, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Ext = DeviceObject->DeviceExtension;
    RtlZeroMemory(Ext, sizeof(*Ext));
    Ext->Self = DeviceObject;
    IoInitializeRemoveLock(&Ext->RemoveLock, TAG_TPM, 0, 0);
    KeInitializeEvent(&Ext->Free, SynchronizationEvent, TRUE);

    Ext->Lower = IoAttachDeviceToDeviceStack(DeviceObject, Pdo);
    if (!Ext->Lower)
    {
        IoDeleteDevice(DeviceObject);
        return STATUS_NO_SUCH_DEVICE;
    }

    DeviceObject->Flags |= DO_POWER_PAGABLE;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static DRIVER_UNLOAD TpmUnload;
static VOID NTAPI TpmUnload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    ULONG Index;

    UNREFERENCED_PARAMETER(RegistryPath);

    for (Index = 0; Index <= IRP_MJ_MAXIMUM_FUNCTION; Index++)
        DriverObject->MajorFunction[Index] = TpmPassDown;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = TpmCreate;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = TpmDone;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = TpmClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = TpmControl;
    DriverObject->MajorFunction[IRP_MJ_SHUTDOWN] = TpmShutdown;
    DriverObject->MajorFunction[IRP_MJ_PNP] = TpmPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = TpmPower;
    DriverObject->DriverExtension->AddDevice = TpmAddDevice;
    DriverObject->DriverUnload = TpmUnload;
    return STATUS_SUCCESS;
}
