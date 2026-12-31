/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reading from and writing to the drive
 */

#include "exfat.h"
#define NDEBUG
#include <debug.h>

#define MAX_TRANSFER (1024 * 1024)

static NTSTATUS NTAPI
ExIoDone(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static BOOLEAN
ExIsGoneStatus(NTSTATUS Status)
{
    switch (Status)
    {
        case STATUS_NO_SUCH_DEVICE:
        case STATUS_DEVICE_DOES_NOT_EXIST:
        case STATUS_DEVICE_NOT_CONNECTED:
        case STATUS_DEVICE_REMOVED:
        case STATUS_DELETE_PENDING:
        case STATUS_NO_MEDIA_IN_DEVICE:
        case STATUS_WRONG_VOLUME:
            return TRUE;
    }
    return FALSE;
}

static NTSTATUS
ExOneTransfer(PVCB Vcb, UCHAR Major, ULONGLONG Offset, PMDL Mdl, ULONG Length, BOOLEAN NoVerify)
{
    PIRP Irp;
    PIO_STACK_LOCATION Stack;
    KEVENT Event;
    NTSTATUS Status;

    Irp = IoAllocateIrp(Vcb->Target->StackSize, FALSE);
    if (!Irp) return STATUS_INSUFFICIENT_RESOURCES;
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp->Flags = Major == IRP_MJ_FLUSH_BUFFERS ? 0 : IRP_NOCACHE | IRP_SYNCHRONOUS_PAGING_IO | IRP_PAGING_IO;
    Irp->RequestorMode = KernelMode;
    Irp->Tail.Overlay.Thread = PsGetCurrentThread();
    Irp->MdlAddress = Mdl;
    Irp->UserBuffer = Mdl ? MmGetMdlVirtualAddress(Mdl) : NULL;
    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MajorFunction = Major;
    if (NoVerify) Stack->Flags |= SL_OVERRIDE_VERIFY_VOLUME;
    if (Major == IRP_MJ_READ)
    {
        Stack->Parameters.Read.Length = Length;
        Stack->Parameters.Read.ByteOffset.QuadPart = Offset;
    }
    else if (Major == IRP_MJ_WRITE)
    {
        Stack->Parameters.Write.Length = Length;
        Stack->Parameters.Write.ByteOffset.QuadPart = Offset;
    }
    IoSetCompletionRoutine(Irp, ExIoDone, &Event, TRUE, TRUE, TRUE);
    Status = IoCallDriver(Vcb->Target, Irp);
    if (Status == STATUS_PENDING) KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    Status = Irp->IoStatus.Status;
    if (NT_SUCCESS(Status) && Major != IRP_MJ_FLUSH_BUFFERS && Irp->IoStatus.Information < Length)
        Status = STATUS_UNEXPECTED_IO_ERROR;
    IoFreeIrp(Irp);
    return Status;
}

/* Is it still the medium this volume was mounted from? Ignores the "verify" mark. */
NTSTATUS
ExCheckMedium(PVCB Vcb)
{
    ULONG Size = Vcb->DevSector;
    EXBOOT *Boot = ExAllocatePoolWithTag(NonPagedPool, Size, EX_TAG);
    PMDL Mdl;
    NTSTATUS Status;

    if (!Boot) return STATUS_INSUFFICIENT_RESOURCES;
    Mdl = IoAllocateMdl(Boot, Size, FALSE, FALSE, NULL);
    if (!Mdl)
    {
        ExFreePoolWithTag(Boot, EX_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    MmBuildMdlForNonPagedPool(Mdl);
    Status = ExOneTransfer(Vcb, IRP_MJ_READ, 0, Mdl, Size, TRUE);
    if (NT_SUCCESS(Status))
    {
        if (exfat_check_boot((const u8 *)Boot, 0) || Boot->serial != Vcb->Vol.serial || Boot->clu_count != Vcb->Vol.nclu ||
            (Boot->vol_length << Boot->sect_bits) != Vcb->Vol.vol_bytes)
        {
            DPRINT1("exfat: this is another medium\n");
            Vcb->Gone = TRUE;
            Status = STATUS_WRONG_VOLUME;
        }
        else Vcb->Target->Flags &= ~DO_VERIFY_VOLUME;
    }
    else if (ExIsGoneStatus(Status)) Vcb->Gone = TRUE;
    IoFreeMdl(Mdl);
    ExFreePoolWithTag(Boot, EX_TAG);
    return Status;
}

static NTSTATUS
ExTransfer(PVCB Vcb, UCHAR Major, ULONGLONG Offset, PMDL Mdl, ULONG Length)
{
    NTSTATUS Status;

    if (Vcb->Gone) return STATUS_NO_SUCH_DEVICE;
    Status = ExOneTransfer(Vcb, Major, Offset, Mdl, Length, Vcb->Verifying);
    if (Status == STATUS_VERIFY_REQUIRED && !Vcb->Verifying)
    {
        /* The card in the reader may be another one now. Never write ours onto it. */
        Status = ExCheckMedium(Vcb);
        if (NT_SUCCESS(Status)) Status = ExOneTransfer(Vcb, Major, Offset, Mdl, Length, TRUE);
    }
    if (!NT_SUCCESS(Status))
    {
        if (Major != IRP_MJ_FLUSH_BUFFERS)
            DPRINT1("exfat: %s of 0x%lx bytes at 0x%I64x failed: 0x%08lx\n", Major == IRP_MJ_READ ? "reading" : "writing", Length, Offset, Status);
        if (ExIsGoneStatus(Status)) Vcb->Gone = TRUE;
        Vcb->LastError = Status;
    }
    return Status;
}

/* A piece of an MDL whose pages are locked, or belong to paging I/O */
NTSTATUS
ExReadWriteMdl(PVCB Vcb, BOOLEAN Write, ULONGLONG Offset, PMDL Mdl, ULONG MdlOffset, ULONG Length)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PMDL Part;

    Part = IoAllocateMdl((PUCHAR)MmGetMdlVirtualAddress(Mdl) + MdlOffset, min(Length, MAX_TRANSFER) + PAGE_SIZE, FALSE, FALSE, NULL);
    if (!Part) return STATUS_INSUFFICIENT_RESOURCES;
    while (Length && NT_SUCCESS(Status))
    {
        ULONG Now = min(Length, MAX_TRANSFER);
        IoBuildPartialMdl(Mdl, Part, (PUCHAR)MmGetMdlVirtualAddress(Mdl) + MdlOffset, Now);
        Status = ExTransfer(Vcb, Write ? IRP_MJ_WRITE : IRP_MJ_READ, Offset, Part, Now);
        MmPrepareMdlForReuse(Part);
        Offset += Now;
        MdlOffset += Now;
        Length -= Now;
    }
    IoFreeMdl(Part);
    return Status;
}

/* Buffer: nonpaged */
NTSTATUS
ExReadWrite(PVCB Vcb, BOOLEAN Write, ULONGLONG Offset, PVOID Buffer, ULONG Length)
{
    NTSTATUS Status;
    PMDL Mdl = IoAllocateMdl(Buffer, Length, FALSE, FALSE, NULL);

    if (!Mdl) return STATUS_INSUFFICIENT_RESOURCES;
    MmBuildMdlForNonPagedPool(Mdl);
    Status = ExTransfer(Vcb, Write ? IRP_MJ_WRITE : IRP_MJ_READ, Offset, Mdl, Length);
    IoFreeMdl(Mdl);
    return Status;
}

NTSTATUS
ExIoctl(PDEVICE_OBJECT Device, ULONG Code, PVOID In, ULONG InLen, PVOID Out, ULONG OutLen)
{
    KEVENT Event;
    IO_STATUS_BLOCK Iosb;
    PIRP Irp;
    NTSTATUS Status;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(Code, Device, In, InLen, Out, OutLen, FALSE, &Event, &Iosb);
    if (!Irp) return STATUS_INSUFFICIENT_RESOURCES;
    IoGetNextIrpStackLocation(Irp)->Flags |= SL_OVERRIDE_VERIFY_VOLUME;
    Status = IoCallDriver(Device, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = Iosb.Status;
    }
    return Status;
}

/* What core/ needs */

void *os_alloc(size_t bytes) { return ExAllocatePoolWithTag(NonPagedPool, bytes, EX_TAG); }
void os_free(void *p) { ExFreePoolWithTag(p, EX_TAG); }

int os_read(EXVOL *vol, u64 off, void *buf, u32 len)
{
    return NT_SUCCESS(ExReadWrite((PVCB)vol, FALSE, off, buf, len)) ? EX_OK : EX_IO;
}

int os_write(EXVOL *vol, u64 off, const void *buf, u32 len)
{
    return NT_SUCCESS(ExReadWrite((PVCB)vol, TRUE, off, (PVOID)buf, len)) ? EX_OK : EX_IO;
}

int os_flush(EXVOL *vol)
{
    PVCB Vcb = (PVCB)vol;
    NTSTATUS Status;

    if (Vcb->Gone) return EX_IO;
    if (Vcb->NoFlush) return EX_OK;
    Status = ExTransfer(Vcb, IRP_MJ_FLUSH_BUFFERS, 0, NULL, 0);
    if (NT_SUCCESS(Status)) return EX_OK;
    if (Vcb->Gone) return EX_IO;
    /* Many sticks have no cache and refuse the command. Then there is nothing to flush. */
    DPRINT1("exfat: the device can't flush (0x%08lx)\n", Status);
    Vcb->NoFlush = TRUE;
    return EX_OK;
}

void os_trim(EXVOL *vol, u64 off, u64 len)
{
    UNREFERENCED_PARAMETER(vol);
    UNREFERENCED_PARAMETER(off);
    UNREFERENCED_PARAMETER(len);
}

void os_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vDbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, fmt, ap);
    va_end(ap);
}

u64 os_time(void)
{
    LARGE_INTEGER t;
    KeQuerySystemTime(&t);
    return t.QuadPart;
}

VOID
ExUpdateTimeZone(PVCB Vcb)
{
    LARGE_INTEGER Utc, Local;
    LONGLONG Diff;

    KeQuerySystemTime(&Utc);
    ExSystemTimeToLocalTime(&Utc, &Local);
    Diff = (Local.QuadPart - Utc.QuadPart) / (900 * 10000000LL);
    if (Diff >= -64 && Diff <= 63) Vcb->Vol.tz = (signed char)Diff;
}

NTSTATUS
ExStatus(PVCB Vcb, int Result)
{
    switch (Result)
    {
        case EX_OK:       return STATUS_SUCCESS;
        case EX_IO:       return NT_SUCCESS(Vcb->LastError) ? STATUS_UNEXPECTED_IO_ERROR : Vcb->LastError;
        case EX_NOMEM:    return STATUS_INSUFFICIENT_RESOURCES;
        case EX_NOTFOUND: return STATUS_OBJECT_NAME_NOT_FOUND;
        case EX_NOSPACE:  return STATUS_DISK_FULL;
        case EX_CORRUPT:  return STATUS_FILE_CORRUPT_ERROR;
        case EX_NOTEXFAT: return STATUS_UNRECOGNIZED_VOLUME;
        case EX_EXISTS:   return STATUS_OBJECT_NAME_COLLISION;
        case EX_NAME:     return STATUS_OBJECT_NAME_INVALID;
        case EX_READONLY: return STATUS_MEDIA_WRITE_PROTECTED;
        case EX_NOTEMPTY: return STATUS_DIRECTORY_NOT_EMPTY;
        case EX_END:      return STATUS_END_OF_FILE;
        default:          return STATUS_UNSUCCESSFUL;
    }
}

PVOID
ExIrpBuffer(PIRP Irp)
{
    if (Irp->MdlAddress) return MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
    return Irp->UserBuffer;
}

NTSTATUS
ExLockIrpBuffer(PIRP Irp, ULONG Length, LOCK_OPERATION Operation)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (Irp->MdlAddress || !Length) return STATUS_SUCCESS;
    if (!IoAllocateMdl(Irp->UserBuffer, Length, FALSE, FALSE, Irp)) return STATUS_INSUFFICIENT_RESOURCES;
    _SEH2_TRY
    {
        MmProbeAndLockPages(Irp->MdlAddress, Irp->RequestorMode, Operation);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        IoFreeMdl(Irp->MdlAddress);
        Irp->MdlAddress = NULL;
    }
    _SEH2_END;
    return Status;
}
