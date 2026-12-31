/*
 * PROJECT:     PawOS network files driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Start, end, and who does what
 */
#include "driver.h"

#define NDEBUG
#include <debug.h>

PDEVICE_OBJECT RdrDevice;
static HANDLE UncProvider;

static NTSTATUS
DeviceControl(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    ULONG Code = Stack->Parameters.DeviceIoControl.IoControlCode;
    PRDR_DEVICE_CCB Ccb;

    if (Code == IOCTL_REDIR_QUERY_PATH)
        return RdrQueryPath(Irp, Stack);
    if (Stack->FileObject->FsContext || !Stack->FileObject->FsContext2)
        return STATUS_INVALID_DEVICE_REQUEST;

    Ccb = Stack->FileObject->FsContext2;
    if (!Ccb->IsService)
    {
        /* It sees the names and contents of everybody's files: only the
         * system itself */
        if (Code != IOCTL_SMB2RDR_GET)
            return STATUS_INVALID_DEVICE_REQUEST;
        if (!SeSinglePrivilegeCheck(RtlConvertLongToLuid(SE_TCB_PRIVILEGE),
                                    Irp->RequestorMode))
            return STATUS_ACCESS_DENIED;
        Ccb->IsService = TRUE;
        RdrServiceUp();
    }
    switch (Code)
    {
        case IOCTL_SMB2RDR_GET:
            return RdrGetRequest(Irp, Stack);
        case IOCTL_SMB2RDR_REPLY:
            return RdrPutReply(Irp, Stack);
        case IOCTL_SMB2RDR_STOP:
            RdrServiceDown();
            return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS NTAPI
Dispatch(
    _In_ PDEVICE_OBJECT Device,
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PFILE_OBJECT File = Stack->FileObject;
    PRDR_CCB Ccb = (File && File->FsContext) ? File->FsContext2 : NULL;
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;
    UCHAR Major = Stack->MajorFunction;     /* the IRP may be gone later */

    UNREFERENCED_PARAMETER(Device);
    Irp->IoStatus.Information = 0;
    /* The service's threads wait in here for work, and have to notice when
     * they're ended */
    if (Major != IRP_MJ_DEVICE_CONTROL)
        FsRtlEnterFileSystem();

    switch (Major)
    {
        case IRP_MJ_CREATE:
            Status = RdrCreate(Irp, Stack);
            break;
        case IRP_MJ_CLEANUP:
            Status = RdrCleanup(Irp, Stack);
            break;
        case IRP_MJ_CLOSE:
            Status = RdrClosed(Irp, Stack);
            break;
        case IRP_MJ_DEVICE_CONTROL:
            Status = DeviceControl(Irp, Stack);
            break;
        default:
            if (!Ccb)
                break;
            if (!Ccb->Handle && !(Ccb->TargetOnly &&
                                  Major == IRP_MJ_QUERY_INFORMATION))
            {
                Status = STATUS_FILE_CLOSED;
                break;
            }
            switch (Major)
            {
                case IRP_MJ_READ:
                    Status = RdrRead2(Irp, Stack);
                    break;
                case IRP_MJ_WRITE:
                    Status = RdrWrite2(Irp, Stack);
                    break;
                case IRP_MJ_FLUSH_BUFFERS:
                    Status = RdrFlushBuffers(Irp, Stack);
                    break;
                case IRP_MJ_LOCK_CONTROL:
                    Status = RdrLockControl(Irp, Stack);
                    break;
                case IRP_MJ_QUERY_INFORMATION:
                    Status = RdrQueryInfo(Irp, Stack);
                    break;
                case IRP_MJ_SET_INFORMATION:
                    Status = RdrSetInfo(Irp, Stack);
                    break;
                case IRP_MJ_QUERY_VOLUME_INFORMATION:
                    Status = RdrQueryVolume(Irp, Stack);
                    break;
                case IRP_MJ_QUERY_SECURITY:
                    Status = RdrQuerySecurity(Irp, Stack);
                    break;
                case IRP_MJ_SET_SECURITY:
                    Status = RdrSetSecurity(Irp, Stack);
                    break;
                case IRP_MJ_DIRECTORY_CONTROL:
                    Status = RdrDirectory(Irp, Stack);
                    break;
                case IRP_MJ_QUERY_EA:
                case IRP_MJ_SET_EA:
                    Status = STATUS_EAS_NOT_SUPPORTED;
                    break;
            }
            break;
    }

    if (Major != IRP_MJ_DEVICE_CONTROL)
        FsRtlExitFileSystem();
    if (Status != STATUS_PENDING)
    {
        Irp->IoStatus.Status = Status;
        if (NT_ERROR(Status))
            Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, NT_SUCCESS(Status) ? IO_NETWORK_INCREMENT
                                                  : IO_NO_INCREMENT);
    }
    return Status;
}

NTSTATUS NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT Driver,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(SMB2RDR_DEVICE_NAME);
    UNICODE_STRING Link = RTL_CONSTANT_STRING(SMB2RDR_LINK_NAME);
    NTSTATUS Status;
    ULONG i;

    UNREFERENCED_PARAMETER(RegistryPath);

    RdrInitQueue();
    Status = RdrInitFcbs();
    if (!NT_SUCCESS(Status))
        return Status;

    Status = IoCreateDevice(Driver, 0, &Name, FILE_DEVICE_NETWORK_FILE_SYSTEM,
                            FILE_REMOTE_DEVICE, FALSE, &RdrDevice);
    if (!NT_SUCCESS(Status))
    {
        RdrExitFcbs();
        return Status;
    }
    RdrDevice->Flags |= DO_DIRECT_IO;
    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
        Driver->MajorFunction[i] = Dispatch;
    /* No unload: files may be open at any time */

    IoCreateSymbolicLink(&Link, &Name);
    RdrDevice->Flags &= ~DO_DEVICE_INITIALIZING;

    Status = FsRtlRegisterUncProvider(&UncProvider, &Name, FALSE);
    if (!NT_SUCCESS(Status))
        DPRINT1("No \\\\server\\share names: %lx\n", Status);
    return STATUS_SUCCESS;
}
