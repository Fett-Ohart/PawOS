/*
 * PROJECT:     PawOS network files driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reading, writing and locking
 *
 * Everything goes straight to the server: other PCs work with the same files,
 * so nothing is kept here that could be old. The service reads ahead a little.
 * Only files that programs map into memory have pages here; those are written
 * back before a normal read and thrown away on a normal write.
 */
#include "driver.h"

#define NDEBUG
#include <debug.h>

/* Makes the caller's buffer usable from the service's thread */
static NTSTATUS
LockBuffer(
    _In_ PIRP Irp,
    _In_ ULONG Length,
    _In_ LOCK_OPERATION Operation,
    _Out_ PVOID *Buffer)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PMDL Mdl;

    if (!Irp->MdlAddress)
    {
        Mdl = IoAllocateMdl(Irp->UserBuffer, Length, FALSE, FALSE, Irp);
        if (!Mdl)
            return STATUS_INSUFFICIENT_RESOURCES;
        _SEH2_TRY
        {
            MmProbeAndLockPages(Mdl, Irp->RequestorMode, Operation);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        if (!NT_SUCCESS(Status))
        {
            IoFreeMdl(Mdl);
            Irp->MdlAddress = NULL;
            return Status;
        }
    }
    *Buffer = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
    return *Buffer ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

static VOID
Progress(_In_ PFILE_OBJECT File, _In_ LONGLONG Offset, _In_ ULONG Done)
{
    if (File->Flags & FO_SYNCHRONOUS_IO)
        File->CurrentByteOffset.QuadPart = Offset + Done;
}

/* Whose handle may do this? Pages of a mapped file come with the file object
 * of whoever mapped it first. */
static ULONG64
PagingHandle(_In_ PRDR_CCB Ccb, _In_ ACCESS_MASK Needed)
{
    PRDR_FCB Fcb = Ccb->Fcb;

    if ((Ccb->Access & Needed) || !Fcb->WriteHandle)
        return Ccb->Handle;
    return Fcb->WriteHandle;
}

NTSTATUS
RdrRead2(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT File = Stack->FileObject;
    PRDR_CCB Ccb = File->FsContext2;
    PRDR_FCB Fcb = Ccb->Fcb;
    LONGLONG Offset = Stack->Parameters.Read.ByteOffset.QuadPart;
    ULONG Length = Stack->Parameters.Read.Length, Total = 0;
    BOOLEAN Paging = !!(Irp->Flags & IRP_PAGING_IO);
    NTSTATUS Status = STATUS_SUCCESS;
    IO_STATUS_BLOCK Iosb;
    PUCHAR Buffer;

    if (Fcb->IsDirectory)
        return STATUS_INVALID_DEVICE_REQUEST;
    if (!Length)
        return STATUS_SUCCESS;
    if (Offset < 0)
        return STATUS_INVALID_PARAMETER;

    if (!Paging && Fcb->Sections.DataSectionObject)
    {
        CcFlushCache(&Fcb->Sections, &Stack->Parameters.Read.ByteOffset, Length,
                     &Iosb);
    }
    Status = LockBuffer(Irp, Length, IoWriteAccess, (PVOID*)&Buffer);
    if (!NT_SUCCESS(Status))
        return Status;

    while (Total < Length)
    {
        RDR_REQUEST Request = { 0 };
        RDR_REPLY Reply;

        Request.Op = RdrRead;
        Request.Handle = Paging ? PagingHandle(Ccb, FILE_READ_DATA |
                                                    FILE_EXECUTE)
                                : Ccb->Handle;
        Request.Offset = Offset + Total;
        Request.Length = min(Length - Total, RDR_MAX_DATA);
        Status = RdrCall(&Request, NULL, Buffer + Total, &Reply);
        if (!NT_SUCCESS(Status))
            break;
        Total += Reply.Done;
        if (Reply.Done < Request.Length)
        {
            Status = STATUS_END_OF_FILE;
            break;
        }
    }

    if (Paging)
    {
        /* Behind the end there are zeros, and that's no error for a page */
        if (Status == STATUS_END_OF_FILE)
        {
            RtlZeroMemory(Buffer + Total, Length - Total);
            Status = STATUS_SUCCESS;
        }
        if (NT_SUCCESS(Status))
            Irp->IoStatus.Information = Length;
        return Status;
    }
    if (Total)
        Status = STATUS_SUCCESS;
    if (NT_SUCCESS(Status))
    {
        Irp->IoStatus.Information = Total;
        Progress(File, Offset, Total);
    }
    return Status;
}

NTSTATUS
RdrWrite2(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT File = Stack->FileObject;
    PRDR_CCB Ccb = File->FsContext2;
    PRDR_FCB Fcb = Ccb->Fcb;
    LARGE_INTEGER Offset = Stack->Parameters.Write.ByteOffset;
    ULONG Length = Stack->Parameters.Write.Length, Total = 0;
    BOOLEAN Paging = !!(Irp->Flags & IRP_PAGING_IO);
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG64 Handle = Ccb->Handle;
    IO_STATUS_BLOCK Iosb;
    PUCHAR Buffer;

    if (Fcb->IsDirectory)
        return STATUS_INVALID_DEVICE_REQUEST;
    if (!Length)
        return STATUS_SUCCESS;

    if (Paging)
    {
        /* A page is written whole, but the file must not grow by that */
        if (Offset.QuadPart >= Fcb->Header.FileSize.QuadPart)
        {
            Irp->IoStatus.Information = Length;
            return STATUS_SUCCESS;
        }
        Irp->IoStatus.Information = Length;
        if (Offset.QuadPart + Length > Fcb->Header.FileSize.QuadPart)
            Length = (ULONG)(Fcb->Header.FileSize.QuadPart - Offset.QuadPart);
        if (!(Ccb->Access & FILE_WRITE_DATA))
        {
            PLIST_ENTRY Entry;

            /* Somebody who may write has it open, else there'd be nothing to
             * save. (Ccbs only go away in RdrClosed, which can't run for a
             * file object while its section is alive.) */
            Handle = Fcb->WriteHandle;
            for (Entry = Fcb->Ccbs.Flink; !Handle && Entry != &Fcb->Ccbs;
                 Entry = Entry->Flink)
            {
                PRDR_CCB Other = CONTAINING_RECORD(Entry, RDR_CCB, Link);
                if (Other->Access & FILE_WRITE_DATA)
                    Handle = Other->Handle;
            }
            if (!Handle)
                Handle = Ccb->Handle;
        }
    }
    else
    {
        if (Offset.LowPart == FILE_WRITE_TO_END_OF_FILE &&
            Offset.HighPart == -1)
        {
            /* Ask the server: another PC may have added something */
            FILE_STANDARD_INFORMATION Info;
            ULONG Done;
            Status = RdrQueryServer(Ccb, 1, FileStandardInformation, 0, &Info,
                                    sizeof(Info), &Done);
            if (!NT_SUCCESS(Status))
                return Status;
            Offset = Info.EndOfFile;
        }
        if (Offset.QuadPart < 0)
            return STATUS_INVALID_PARAMETER;
        if (Fcb->Sections.DataSectionObject)
        {
            CcFlushCache(&Fcb->Sections, &Offset, Length, &Iosb);
            CcPurgeCacheSection(&Fcb->Sections, &Offset, Length, FALSE);
        }
    }

    Status = LockBuffer(Irp, Length, IoReadAccess, (PVOID*)&Buffer);
    if (!NT_SUCCESS(Status))
        return Status;
    while (Total < Length)
    {
        RDR_REQUEST Request = { 0 };
        RDR_REPLY Reply;

        Request.Op = RdrWrite;
        Request.Handle = Handle;
        Request.Offset = Offset.QuadPart + Total;
        Request.Length = min(Length - Total, RDR_MAX_DATA);
        Status = RdrCall(&Request, NULL, Buffer + Total, &Reply);
        Total += min(Reply.Done, Request.Length);
        if (!NT_SUCCESS(Status))
            break;
    }
    if (Paging)
    {
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Lost pages of %wZ at %I64x: %lx\n", &Fcb->Name,
                    Offset.QuadPart, Status);
        }
        return Status;
    }

    if (Total && Offset.QuadPart + Total > Fcb->Header.FileSize.QuadPart)
    {
        Fcb->Header.FileSize.QuadPart = Offset.QuadPart + Total;
        Fcb->Header.ValidDataLength = Fcb->Header.FileSize;
        if (Fcb->Header.AllocationSize.QuadPart <
            Fcb->Header.FileSize.QuadPart)
            Fcb->Header.AllocationSize = Fcb->Header.FileSize;
    }
    /* A full disk half way: the program hears about it now, not later */
    if (NT_SUCCESS(Status))
    {
        Irp->IoStatus.Information = Total;
        Progress(File, Offset.QuadPart, Total);
        if (Stack->Flags & SL_WRITE_THROUGH || File->Flags & FO_WRITE_THROUGH)
        {
            RDR_REQUEST Request = { 0 };
            RDR_REPLY Reply;
            Request.Op = RdrFlush;
            Request.Handle = Handle;
            RdrCall(&Request, NULL, NULL, &Reply);
        }
    }
    return Status;
}

NTSTATUS
RdrFlushBuffers(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PRDR_CCB Ccb = Stack->FileObject->FsContext2;
    PRDR_FCB Fcb = Ccb->Fcb;
    RDR_REQUEST Request = { 0 };
    IO_STATUS_BLOCK Iosb;
    RDR_REPLY Reply;

    UNREFERENCED_PARAMETER(Irp);
    if (Fcb->IsDirectory)
        return STATUS_SUCCESS;
    if (Fcb->Sections.DataSectionObject)
    {
        CcFlushCache(&Fcb->Sections, NULL, 0, &Iosb);
        if (!NT_SUCCESS(Iosb.Status))
            return Iosb.Status;
    }
    Request.Op = RdrFlush;
    Request.Handle = Ccb->Handle;
    return RdrCall(&Request, NULL, NULL, &Reply);
}

NTSTATUS
RdrLockControl(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PRDR_CCB Ccb = Stack->FileObject->FsContext2;
    RDR_REQUEST Request = { 0 };
    LARGE_INTEGER Wait;
    RDR_REPLY Reply;
    NTSTATUS Status;

    Request.Op = RdrLock;
    Request.Handle = Ccb->Handle;
    Request.Offset = Stack->Parameters.LockControl.ByteOffset.QuadPart;
    switch (Stack->MinorFunction)
    {
        case IRP_MN_LOCK:
            Request.Arg[0] = Stack->Flags & SL_EXCLUSIVE_LOCK ? 2 : 1;
            break;
        case IRP_MN_UNLOCK_SINGLE:
            Request.Arg[0] = 4;
            break;
        case IRP_MN_UNLOCK_ALL:
        case IRP_MN_UNLOCK_ALL_BY_KEY:
            return STATUS_SUCCESS;  /* the server does it on closing */
        default:
            return STATUS_INVALID_DEVICE_REQUEST;
    }
    Request.Arg[1] = Stack->Parameters.LockControl.Length->LowPart;
    Request.Arg[2] = Stack->Parameters.LockControl.Length->HighPart;

    Wait.QuadPart = -1000000;       /* ask again after 0.1 s, later 0.5 s */
    for (;;)
    {
        Status = RdrCall(&Request, NULL, NULL, &Reply);
        if (Status != STATUS_LOCK_NOT_GRANTED &&
            Status != STATUS_FILE_LOCK_CONFLICT)
            return Status;
        if (Stack->MinorFunction != IRP_MN_LOCK ||
            (Stack->Flags & SL_FAIL_IMMEDIATELY))
            return STATUS_LOCK_NOT_GRANTED;
        if (Irp->Cancel || PsIsThreadTerminating(PsGetCurrentThread()))
            return STATUS_CANCELLED;
        KeDelayExecutionThread(KernelMode, FALSE, &Wait);
        if (Wait.QuadPart > -5000000)
            Wait.QuadPart -= 1000000;
    }
}
