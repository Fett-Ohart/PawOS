/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Bluetooth's door for PawOS's own helper, NT's half: \\.\PawBluetooth. Linux's half is
 *              kernel/families/bt/btdoor.c, include/graft/pawbt.h says how to use it.
 */

#include <ntifs.h>
NTKERNELAPI PUCHAR NTAPI PsGetProcessImageFileName(PEPROCESS Process);
#include <graft/host_bt.h>
#include <graft/pawbt.h>

static PDEVICE_OBJECT Door;
static UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\PawBluetooth"), Link = RTL_CONSTANT_STRING(L"\\DosDevices\\PawBluetooth");

static NTSTATUS Ask(PIO_STACK_LOCATION s, void *Linux, struct pawbt_call *c, PULONG_PTR Done)
{
    ULONG In = s->Parameters.DeviceIoControl.InputBufferLength, Out = s->Parameters.DeviceIoControl.OutputBufferLength, Room, Sent;
    PFILE_OBJECT Listener = NULL;
    NTSTATUS Status;

    if (s->Parameters.DeviceIoControl.IoControlCode != IOCTL_PAWBT) return STATUS_INVALID_DEVICE_REQUEST;
    if (In < sizeof(*c) || Out < sizeof(*c)) return STATUS_BUFFER_TOO_SMALL;
    Room = max(In, Out) - sizeof(*c);
    Sent = In - sizeof(*c);
    if (c->size > PAWBT_MAX || c->size > Room) return STATUS_INVALID_PARAMETER;
    if (c->op == PAWBT_SEND || c->op == PAWBT_SETOPT) { if (c->size > Sent) return STATUS_INVALID_PARAMETER; }
    else if (c->size > Out - sizeof(*c)) return STATUS_INVALID_PARAMETER;
    else if (Room > Sent) RtlZeroMemory((PUCHAR)(c + 1) + Sent, Room - Sent); /* what Linux doesn't fill must not show old kernel memory */

    if (c->op == PAWBT_ACCEPT)
    {
        Status = ObReferenceObjectByHandle((HANDLE)(ULONG_PTR)c->handle, FILE_READ_DATA, *IoFileObjectType, UserMode, (PVOID *)&Listener, NULL);
        if (!NT_SUCCESS(Status)) return Status;
        if (Listener->DeviceObject != Door || !Listener->FsContext || Listener == s->FileObject) { ObDereferenceObject(Listener); return STATUS_INVALID_HANDLE; }
    }
    kpi_bt_ask(Linux, c, c + 1, Listener ? Listener->FsContext : NULL, HandleToULong(PsGetCurrentProcessId()),
               (const char *)PsGetProcessImageFileName(PsGetCurrentProcess()));
    if (Listener) ObDereferenceObject(Listener);
    *Done = sizeof(*c);
    if ((c->op == PAWBT_RECEIVE || c->op == PAWBT_GETOPT) && c->result > 0) *Done += min((ULONG)c->result, c->size);
    return STATUS_SUCCESS;
}

/* Whoever holds this handle can pair and listen in on everything: only the system and administrators */
static BOOLEAN Allowed(PACCESS_STATE a)
{
    PACCESS_TOKEN Token = SeQuerySubjectContextToken(&a->SubjectSecurityContext);
    return SeTokenIsAdmin(Token);
}

int bt_door_irp(void *Device, void *Request, int *Result)
{
    PIRP Irp = Request;
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;

    if (rfcomm_irp(Device, Request, Result)) return 1;
    if (!Door || Device != Door) return 0;
    Irp->IoStatus.Information = 0;
    KeEnterCriticalRegion(); /* nobody may freeze this thread while it holds the driver's locks */
    switch (s->MajorFunction)
    {
    case IRP_MJ_CREATE:
        if (Irp->RequestorMode != KernelMode && !Allowed(s->Parameters.Create.SecurityContext->AccessState)) Status = STATUS_ACCESS_DENIED;
        else if (s->FileObject->FileName.Length) Status = STATUS_OBJECT_NAME_NOT_FOUND;
        else Status = kpi_bt_open(&s->FileObject->FsContext) ? STATUS_INSUFFICIENT_RESOURCES : STATUS_SUCCESS;
        break;
    case IRP_MJ_DEVICE_CONTROL:
        Status = Ask(s, s->FileObject->FsContext, Irp->AssociatedIrp.SystemBuffer, &Irp->IoStatus.Information);
        break;
    case IRP_MJ_CLEANUP:
        kpi_bt_wake(s->FileObject->FsContext);
        Status = STATUS_SUCCESS;
        break;
    case IRP_MJ_CLOSE:
        kpi_bt_close(s->FileObject->FsContext);
        Status = STATUS_SUCCESS;
        break;
    }
    KeLeaveCriticalRegion();
    Irp->IoStatus.Status = *Result = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return 1;
}

int bt_door_start(void *Driver)
{
    NTSTATUS Status = IoCreateDevice(Driver, 0, &Name, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &Door);
    if (!NT_SUCCESS(Status)) { Door = NULL; return -1; }
    IoCreateSymbolicLink(&Link, &Name);
    Door->Flags &= ~DO_DEVICE_INITIALIZING;
    rfcomm_start(Driver); /* without it only programs' own sockets are missing */
    return 0;
}

void bt_door_end(void)
{
    rfcomm_end();
    if (!Door) return;
    IoDeleteSymbolicLink(&Link);
    IoDeleteDevice(Door);
    Door = NULL;
}
