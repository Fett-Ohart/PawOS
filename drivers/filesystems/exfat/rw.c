/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Contents of files
 *
 * Header.ValidDataLength: what a program may see, some of it perhaps only in memory.
 * Node.valid: what certainly is on the drive. That goes into the directory entry, so after
 * pulling the stick a half copied file ends in zeros, never in leftovers of deleted files.
 */

#include "exfat.h"
#define NDEBUG
#include <debug.h>

#define ZERO_STEP 65536

/* Fcb->Paging held. Transfers pieces of the file directly. */
static NTSTATUS
ExTransferFile(PFCB Fcb, BOOLEAN Write, ULONGLONG Offset, PMDL Mdl, PVOID Buffer, ULONG Length)
{
    PVCB Vcb = Fcb->Vcb;
    ULONG Done = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    while (Done < Length && NT_SUCCESS(Status))
    {
        u64 Disk, Len;
        int err;
        LOCK_EX(Vcb->Core);
        err = exfat_map(&Fcb->Node, Offset + Done, &Disk, &Len);
        UNLOCK(Vcb->Core);
        if (err) return ExStatus(Vcb, err);
        if (Len > Length - Done) Len = Length - Done;
        if (Mdl) Status = ExReadWriteMdl(Vcb, Write, Disk, Mdl, Done, (ULONG)Len);
        else Status = ExReadWrite(Vcb, Write, Disk, (PUCHAR)Buffer + Done, (ULONG)Len);
        Done += (ULONG)Len;
    }
    return Status;
}

/* Write zeros on the drive. "From" may lie inside a sector, "To" is at a sector border. */
static NTSTATUS
ExZeroOnDisk(PFCB Fcb, ULONGLONG From, ULONGLONG To)
{
    ULONG Sect = Fcb->Vcb->Vol.sect, In = (ULONG)(From & (Sect - 1));
    NTSTATUS Status = STATUS_SUCCESS;
    PUCHAR Buffer;

    if (From >= To) return STATUS_SUCCESS;
    Buffer = ExAllocatePoolWithTag(NonPagedPool, ZERO_STEP, EX_TAG);
    if (!Buffer) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Buffer, ZERO_STEP);
    if (In)
    {
        Status = ExTransferFile(Fcb, FALSE, From - In, NULL, Buffer, Sect);
        RtlZeroMemory(Buffer + In, Sect - In);
        if (NT_SUCCESS(Status)) Status = ExTransferFile(Fcb, TRUE, From - In, NULL, Buffer, Sect);
        From += Sect - In;
        RtlZeroMemory(Buffer, Sect);
    }
    while (From < To && NT_SUCCESS(Status))
    {
        ULONG Now = (ULONG)min(To - From, ZERO_STEP);
        Status = ExTransferFile(Fcb, TRUE, From, NULL, Buffer, Now);
        From += Now;
    }
    ExFreePoolWithTag(Buffer, EX_TAG);
    return Status;
}

/* Up to "End" the drive has the contents now, if it already had everything before "Start" */
static VOID
ExAdvanceValid(PFCB Fcb, ULONGLONG Start, ULONGLONG End)
{
    PVCB Vcb = Fcb->Vcb;
    if (End <= Fcb->Node.valid) return;
    LOCK_EX(Vcb->Core);
    if (End > Fcb->Node.size) End = Fcb->Node.size;
    if (Start <= Fcb->Node.valid && End > Fcb->Node.valid)
    {
        Fcb->Node.valid = End;
        exfat_touch(&Fcb->Node);
        ExArmTimer(Vcb);
    }
    UNLOCK(Vcb->Core);
}

static VOID
ExReportLoss(PVCB Vcb, PFCB Fcb)
{
    if (Vcb->LossReported) return;
    Vcb->LossReported = TRUE;
    DPRINT1("exfat: %wZ was not completely written\n", &Fcb->Name);
    IoRaiseInformationalHardError(STATUS_LOST_WRITEBEHIND_DATA, &Fcb->Name, NULL);
}

/* Read without cache: paging I/O, and programs that asked for it. Paging is held. */
static NTSTATUS
ExReadDirect(PFCB Fcb, PIRP Irp, ULONGLONG Offset, ULONG Length, PULONG Done)
{
    ULONG Sect = Fcb->Vcb->Vol.sect, Read = 0, Good;
    ULONGLONG Valid = Fcb->Header.ValidDataLength.QuadPart;
    NTSTATUS Status;
    PUCHAR Buffer;

    if (Offset >= (ULONGLONG)Fcb->Header.FileSize.QuadPart) return STATUS_END_OF_FILE;
    *Done = (ULONG)min(Length, Fcb->Header.FileSize.QuadPart - Offset);
    Status = ExLockIrpBuffer(Irp, Length, IoWriteAccess);
    if (!NT_SUCCESS(Status)) return Status;
    if (Offset < Valid)
    {
        Read = (ULONG)min(Length, ((Valid - Offset) + Sect - 1) & ~(ULONGLONG)(Sect - 1));
        Status = ExTransferFile(Fcb, FALSE, Offset, Irp->MdlAddress, NULL, Read);
        if (!NT_SUCCESS(Status)) return Status;
        Good = (ULONG)min(Read, Valid - Offset);
    }
    else Good = 0;
    if (Good < Length)
    {
        Buffer = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
        if (!Buffer) return STATUS_INSUFFICIENT_RESOURCES;
        RtlZeroMemory(Buffer + Good, Length - Good);
    }
    return STATUS_SUCCESS;
}

/* Paging is held. The file is large enough already. */
static NTSTATUS
ExWriteDirect(PFCB Fcb, PIRP Irp, ULONGLONG Offset, ULONG Length)
{
    PVCB Vcb = Fcb->Vcb;
    ULONG Sect = Vcb->Vol.sect;
    ULONGLONG Size = Fcb->Header.FileSize.QuadPart, End, Valid;
    BOOLEAN Extend;
    NTSTATUS Status;

    if (Offset >= Size) return STATUS_SUCCESS;
    End = min(Offset + Length, Size);
    Length = (ULONG)min(Length, (Size - Offset + Sect - 1) & ~(ULONGLONG)(Sect - 1));
    Status = ExLockIrpBuffer(Irp, Length, IoReadAccess);
    if (!NT_SUCCESS(Status)) return Status;

    LOCK_EX(Vcb->Core);
    Status = ExStatus(Vcb, exfat_begin(&Vcb->Vol));
    UNLOCK(Vcb->Core);
    if (!NT_SUCCESS(Status)) return Status;

    Extend = End > (ULONGLONG)Fcb->Header.ValidDataLength.QuadPart;
    if (Extend)
    {
        LOCK_EX(Fcb->ExtendLock);
        Valid = Fcb->Header.ValidDataLength.QuadPart;
        if (Offset > Valid)
        {
            Status = ExZeroOnDisk(Fcb, Valid, Offset);
            if (NT_SUCCESS(Status)) ExAdvanceValid(Fcb, Valid, Offset);
        }
    }
    if (NT_SUCCESS(Status)) Status = ExTransferFile(Fcb, TRUE, Offset, Irp->MdlAddress, NULL, Length);
    if (NT_SUCCESS(Status))
    {
        if (Extend && End > (ULONGLONG)Fcb->Header.ValidDataLength.QuadPart) Fcb->Header.ValidDataLength.QuadPart = End;
        ExAdvanceValid(Fcb, Offset, End);
    }
    if (Extend) UNLOCK(Fcb->ExtendLock);
    return Status;
}

static NTSTATUS
ExStartCaching(PFCB Fcb, PFILE_OBJECT FileObject)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (FileObject->PrivateCacheMap) return STATUS_SUCCESS;
    _SEH2_TRY
    {
        CcInitializeCacheMap(FileObject, (PCC_FILE_SIZES)&Fcb->Header.AllocationSize, FALSE, &ExGlobal.CacheCallbacks, Fcb);
        CcSetReadAheadGranularity(FileObject, 65536);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    return Status;
}

/* Main is held exclusive */
static NTSTATUS
ExZeroInCache(PFCB Fcb, PFILE_OBJECT FileObject, ULONGLONG From, ULONGLONG To)
{
    PVOID Zeros;
    NTSTATUS Status = STATUS_SUCCESS;

    if (From >= To) return STATUS_SUCCESS;
    Zeros = ExAllocatePoolWithTag(PagedPool, ZERO_STEP, EX_TAG);
    if (!Zeros) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Zeros, ZERO_STEP);
    while (From < To && NT_SUCCESS(Status))
    {
        LARGE_INTEGER Pos;
        ULONG Now = (ULONG)min(To - From, ZERO_STEP - (From & (ZERO_STEP - 1)));
        Pos.QuadPart = From;
        _SEH2_TRY
        {
            CcCanIWrite(FileObject, Now, TRUE, FALSE);
            if (!CcCopyWrite(FileObject, &Pos, Now, TRUE, Zeros)) Status = STATUS_INSUFFICIENT_RESOURCES;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        From += Now;
    }
    ExFreePoolWithTag(Zeros, EX_TAG);
    return Status;
}

static VOID
ExTellCache(PFCB Fcb, PFILE_OBJECT FileObject)
{
    if (!FileObject || !Fcb->Sop.SharedCacheMap) return;
    _SEH2_TRY
    {
        CcSetFileSizes(FileObject, (PCC_FILE_SIZES)&Fcb->Header.AllocationSize);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        DPRINT1("exfat: CcSetFileSizes: 0x%08lx\n", _SEH2_GetExceptionCode());
    }
    _SEH2_END;
}

/* Main is held exclusive */
NTSTATUS
ExSetAllocation(PFCB Fcb, ULONGLONG Size)
{
    PVCB Vcb = Fcb->Vcb;
    ULONGLONG Clusters = (Size + Vcb->Vol.csize - 1) >> Vcb->Vol.csize_bits;
    int err;

    if (Clusters > Vcb->Vol.nclu) return STATUS_DISK_FULL;
    LOCK_EX(Fcb->Paging);
    LOCK_EX(Vcb->Core);
    if (Clusters < size_to_clu(&Vcb->Vol, Fcb->Node.size)) Clusters = size_to_clu(&Vcb->Vol, Fcb->Node.size);
    err = exfat_resize_alloc(&Fcb->Node, (u32)Clusters);
    UNLOCK(Vcb->Core);
    Fcb->Header.AllocationSize.QuadPart = (ULONGLONG)Fcb->Node.nclu << Vcb->Vol.csize_bits;
    UNLOCK(Fcb->Paging);
    ExArmTimer(Vcb);
    return ExStatus(Vcb, err);
}

/* Main is held exclusive */
NTSTATUS
ExSetSize(PFCB Fcb, PFILE_OBJECT FileObject, ULONGLONG Size)
{
    PVCB Vcb = Fcb->Vcb;
    ULONGLONG Old = Fcb->Header.FileSize.QuadPart, Clusters;
    LARGE_INTEGER New;
    int err = EX_OK;
    NTSTATUS Status;

    if (Size == Old) return STATUS_SUCCESS;
    if (Vcb->Vol.readonly) return STATUS_MEDIA_WRITE_PROTECTED;
    Clusters = (Size + Vcb->Vol.csize - 1) >> Vcb->Vol.csize_bits;
    if (Size > MAXLONGLONG || Clusters > Vcb->Vol.nclu) return STATUS_DISK_FULL;
    New.QuadPart = Size;

    if (Size < Old)
    {
        if (!MmCanFileBeTruncated(&Fcb->Sop, &New)) return STATUS_USER_MAPPED_FILE;
        /* The cache keeps the whole 256 KB view with the new end in it, old contents behind the end
         * included. If the file grows again those have to read as zeros. */
        if (Fcb->Sop.DataSectionObject && Size < (ULONGLONG)Fcb->Header.ValidDataLength.QuadPart &&
            !(Size == 0 && CcPurgeCacheSection(&Fcb->Sop, NULL, 0, FALSE)) && NT_SUCCESS(ExStartCaching(Fcb, FileObject)))
        {
            ULONGLONG ViewEnd = (((ULONGLONG)Clusters << Vcb->Vol.csize_bits) + VACB_MAPPING_GRANULARITY - 1) & ~(ULONGLONG)(VACB_MAPPING_GRANULARITY - 1);
            Status = ExZeroInCache(Fcb, FileObject, Size, min((ULONGLONG)Fcb->Header.ValidDataLength.QuadPart, ViewEnd));
            if (!NT_SUCCESS(Status)) return Status;
        }
        LOCK_EX(Fcb->Paging);
        LOCK_EX(Vcb->Core);
        err = exfat_begin(&Vcb->Vol);
        if (!err)
        {
            Fcb->Node.size = Size;
            if (Fcb->Node.valid > Size) Fcb->Node.valid = Size;
            exfat_touch(&Fcb->Node);
            err = exfat_resize_alloc(&Fcb->Node, (u32)Clusters);
            Fcb->Header.FileSize.QuadPart = Size;
            if ((ULONGLONG)Fcb->Header.ValidDataLength.QuadPart > Size) Fcb->Header.ValidDataLength.QuadPart = Size;
            Fcb->Header.AllocationSize.QuadPart = (ULONGLONG)Fcb->Node.nclu << Vcb->Vol.csize_bits;
        }
        UNLOCK(Vcb->Core);
        UNLOCK(Fcb->Paging);
    }
    else
    {
        LOCK_EX(Fcb->Paging);
        LOCK_EX(Vcb->Core);
        if (Clusters > Fcb->Node.nclu) err = exfat_resize_alloc(&Fcb->Node, (u32)Clusters);
        else err = exfat_begin(&Vcb->Vol);
        if (!err)
        {
            Fcb->Node.size = Size;
            exfat_touch(&Fcb->Node);
            Fcb->Header.AllocationSize.QuadPart = (ULONGLONG)Fcb->Node.nclu << Vcb->Vol.csize_bits;
            Fcb->Header.FileSize.QuadPart = Size;
        }
        UNLOCK(Vcb->Core);
        UNLOCK(Fcb->Paging);
    }
    if (err) return ExStatus(Vcb, err);
    ExTellCache(Fcb, FileObject);
    Fcb->Written = TRUE;
    ExArmTimer(Vcb);
    return STATUS_SUCCESS;
}

NTSTATUS
ExRead(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT FileObject = Stack->FileObject;
    PFCB Fcb = FileObject->FsContext;
    PCCB Ccb = FileObject->FsContext2;
    ULONG Length = Stack->Parameters.Read.Length, Done = 0;
    LARGE_INTEGER Offset = Stack->Parameters.Read.ByteOffset;
    BOOLEAN Paging = !!(Irp->Flags & IRP_PAGING_IO), NoCache = !!(Irp->Flags & IRP_NOCACHE);
    NTSTATUS Status;
    PVOID Buffer;

    if (!Fcb) return STATUS_INVALID_PARAMETER;
    if (!Length) return STATUS_SUCCESS;
    if (Offset.HighPart == -1 && Offset.LowPart == FILE_USE_FILE_POINTER_POSITION) Offset = FileObject->CurrentByteOffset;
    if (Offset.QuadPart < 0) return STATUS_INVALID_PARAMETER;
    if (Vcb->Gone) return STATUS_NO_SUCH_DEVICE;

    if (Fcb == &Vcb->VolumeFcb)
    {
        ULONGLONG Size = Vcb->Vol.vol_bytes;
        if ((Offset.QuadPart | Length) & (Vcb->DevSector - 1)) return STATUS_INVALID_PARAMETER;
        if (!Ccb->AllowExtendedDasd)
        {
            if ((ULONGLONG)Offset.QuadPart >= Size) return STATUS_END_OF_FILE;
            Length = (ULONG)min(Length, Size - Offset.QuadPart);
        }
        Status = ExLockIrpBuffer(Irp, Length, IoWriteAccess);
        if (NT_SUCCESS(Status)) Status = ExReadWriteMdl(Vcb, FALSE, Offset.QuadPart, Irp->MdlAddress, 0, Length);
        if (NT_SUCCESS(Status)) Done = Length;
        goto Out;
    }
    if (IS_DIR(Fcb)) return STATUS_INVALID_DEVICE_REQUEST;
    if (Vcb->Dismounted) return STATUS_VOLUME_DISMOUNTED;

    if (Paging)
    {
        LOCK_SH(Fcb->Paging);
        Status = ExReadDirect(Fcb, Irp, Offset.QuadPart, Length, &Done);
        UNLOCK(Fcb->Paging);
        Irp->IoStatus.Information = NT_SUCCESS(Status) ? Done : 0;
        return Status;
    }

    LOCK_SH(Fcb->Main);
    if (!FsRtlCheckLockForReadAccess(&Fcb->FileLock, Irp)) Status = STATUS_FILE_LOCK_CONFLICT;
    else if (Offset.QuadPart >= Fcb->Header.FileSize.QuadPart) Status = STATUS_END_OF_FILE;
    else if (NoCache)
    {
        if ((Offset.QuadPart | Length) & (Vcb->Vol.sect - 1)) Status = STATUS_INVALID_PARAMETER;
        else
        {
            if (Fcb->Sop.DataSectionObject) CcFlushCache(&Fcb->Sop, &Offset, Length, NULL);
            LOCK_SH(Fcb->Paging);
            Status = ExReadDirect(Fcb, Irp, Offset.QuadPart, Length, &Done);
            UNLOCK(Fcb->Paging);
        }
    }
    else
    {
        Length = (ULONG)min(Length, Fcb->Header.FileSize.QuadPart - Offset.QuadPart);
        Status = ExStartCaching(Fcb, FileObject);
        if (NT_SUCCESS(Status))
        {
            if (Stack->MinorFunction & IRP_MN_MDL)
            {
                _SEH2_TRY
                {
                    CcMdlRead(FileObject, &Offset, Length, &Irp->MdlAddress, &Irp->IoStatus);
                    Status = Irp->IoStatus.Status;
                    Done = (ULONG)Irp->IoStatus.Information;
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    Status = _SEH2_GetExceptionCode();
                }
                _SEH2_END;
            }
            else
            {
                Buffer = ExIrpBuffer(Irp);
                _SEH2_TRY
                {
                    if (!Buffer) Status = STATUS_INSUFFICIENT_RESOURCES;
                    else if (!CcCopyRead(FileObject, &Offset, Length, TRUE, Buffer, &Irp->IoStatus)) Status = STATUS_INSUFFICIENT_RESOURCES;
                    else
                    {
                        Status = Irp->IoStatus.Status;
                        Done = (ULONG)Irp->IoStatus.Information;
                    }
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    Status = _SEH2_GetExceptionCode();
                }
                _SEH2_END;
            }
        }
    }
    UNLOCK(Fcb->Main);
Out:
    if (NT_SUCCESS(Status))
    {
        if (FileObject->Flags & FO_SYNCHRONOUS_IO) FileObject->CurrentByteOffset.QuadPart = Offset.QuadPart + Done;
        FileObject->Flags |= FO_FILE_FAST_IO_READ;
        Irp->IoStatus.Information = Done;
    }
    else Irp->IoStatus.Information = 0;
    return Status;
}

NTSTATUS
ExWrite(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT FileObject = Stack->FileObject;
    PFCB Fcb = FileObject->FsContext;
    PCCB Ccb = FileObject->FsContext2;
    ULONG Length = Stack->Parameters.Write.Length;
    LARGE_INTEGER Offset = Stack->Parameters.Write.ByteOffset;
    BOOLEAN Paging = !!(Irp->Flags & IRP_PAGING_IO), NoCache = !!(Irp->Flags & IRP_NOCACHE), Append;
    ULONGLONG End;
    NTSTATUS Status;
    PVOID Buffer;

    if (!Fcb) return STATUS_INVALID_PARAMETER;
    if (Vcb->Vol.readonly && !Paging && Fcb != &Vcb->VolumeFcb) return Vcb->Dismounted ? STATUS_VOLUME_DISMOUNTED : STATUS_MEDIA_WRITE_PROTECTED;
    if (!Length) return STATUS_SUCCESS;

    if (Paging && Fcb != &Vcb->VolumeFcb)
    {
        if (IS_DIR(Fcb)) return STATUS_INVALID_DEVICE_REQUEST;
        LOCK_SH(Fcb->Paging);
        Status = Vcb->Gone ? STATUS_NO_SUCH_DEVICE : Vcb->Dismounted ? STATUS_SUCCESS : ExWriteDirect(Fcb, Irp, Offset.QuadPart, Length);
        UNLOCK(Fcb->Paging);
        if (!NT_SUCCESS(Status) && Vcb->Gone)
        {
            /* The stick was pulled out. Trying again forever would only fill the memory. */
            if (!Fcb->Node.deleted) ExReportLoss(Vcb, Fcb);
            Status = STATUS_SUCCESS;
        }
        Irp->IoStatus.Information = NT_SUCCESS(Status) ? Length : 0;
        return Status;
    }
    if (Vcb->Gone) return STATUS_NO_SUCH_DEVICE;

    Append = Offset.HighPart == -1 && Offset.LowPart == FILE_WRITE_TO_END_OF_FILE;
    if (Offset.HighPart == -1 && Offset.LowPart == FILE_USE_FILE_POINTER_POSITION) Offset = FileObject->CurrentByteOffset;
    if (!Append && (Offset.QuadPart < 0 || Offset.QuadPart > MAXLONGLONG - Length)) return STATUS_INVALID_PARAMETER;

    if (Fcb == &Vcb->VolumeFcb)
    {
        if (Append || ((Offset.QuadPart | Length) & (Vcb->DevSector - 1))) return STATUS_INVALID_PARAMETER;
        /* Only whoever has the volume for himself may write below the files */
        if (Vcb->LockedBy != FileObject && !Vcb->Dismounted) return STATUS_ACCESS_DENIED;
        if (!Ccb->AllowExtendedDasd && (ULONGLONG)Offset.QuadPart + Length > Vcb->Vol.vol_bytes) return STATUS_INVALID_PARAMETER;
        Status = ExLockIrpBuffer(Irp, Length, IoReadAccess);
        if (NT_SUCCESS(Status)) Status = ExReadWriteMdl(Vcb, TRUE, Offset.QuadPart, Irp->MdlAddress, 0, Length);
        goto Out;
    }
    if (IS_DIR(Fcb)) return STATUS_INVALID_DEVICE_REQUEST;
    if (!NoCache) CcCanIWrite(FileObject, Length, TRUE, FALSE);

    LOCK_SH(Fcb->Main);
    if (Append || NoCache || Offset.QuadPart + Length > Fcb->Header.ValidDataLength.QuadPart)
    {
        UNLOCK(Fcb->Main);
        LOCK_EX(Fcb->Main);
        if (Append) Offset = Fcb->Header.FileSize;
    }
    End = Offset.QuadPart + Length;
    Status = STATUS_SUCCESS;
    if (!FsRtlCheckLockForWriteAccess(&Fcb->FileLock, Irp)) Status = STATUS_FILE_LOCK_CONFLICT;
    else if (NoCache && ((Offset.QuadPart | Length) & (Vcb->Vol.sect - 1))) Status = STATUS_INVALID_PARAMETER;
    else if (Fcb->Node.deleted) Status = STATUS_FILE_DELETED;
    if (NT_SUCCESS(Status) && End > (ULONGLONG)Fcb->Header.FileSize.QuadPart)
    {
        /* Programs that write a long file in small pieces: get room ahead, it stays in one piece that way.
         * What's too much is given back when the file is closed. */
        if (End > (ULONGLONG)Fcb->Header.AllocationSize.QuadPart && Fcb->Header.FileSize.QuadPart)
            ExSetAllocation(Fcb, End + min(End / 4, 16 * 1024 * 1024));
        Status = ExSetSize(Fcb, FileObject, End);
    }
    if (NT_SUCCESS(Status))
    {
        if (NoCache)
        {
            if (Fcb->Sop.DataSectionObject)
            {
                CcFlushCache(&Fcb->Sop, &Offset, Length, NULL);
                CcPurgeCacheSection(&Fcb->Sop, &Offset, Length, FALSE);
            }
            LOCK_SH(Fcb->Paging);
            Status = ExWriteDirect(Fcb, Irp, Offset.QuadPart, Length);
            UNLOCK(Fcb->Paging);
            ExTellCache(Fcb, FileObject);
        }
        else
        {
            Status = ExStartCaching(Fcb, FileObject);
            if (NT_SUCCESS(Status) && Offset.QuadPart > Fcb->Header.ValidDataLength.QuadPart)
            {
                Status = ExZeroInCache(Fcb, FileObject, Fcb->Header.ValidDataLength.QuadPart, Offset.QuadPart);
                if (NT_SUCCESS(Status)) Fcb->Header.ValidDataLength = Offset;
            }
            if (NT_SUCCESS(Status))
            {
                _SEH2_TRY
                {
                    if (Stack->MinorFunction & IRP_MN_MDL)
                    {
                        CcPrepareMdlWrite(FileObject, &Offset, Length, &Irp->MdlAddress, &Irp->IoStatus);
                        Status = Irp->IoStatus.Status;
                    }
                    else
                    {
                        Buffer = ExIrpBuffer(Irp);
                        if (!Buffer || !CcCopyWrite(FileObject, &Offset, Length, TRUE, Buffer)) Status = STATUS_INSUFFICIENT_RESOURCES;
                    }
                }
                _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
                {
                    Status = _SEH2_GetExceptionCode();
                }
                _SEH2_END;
            }
            if (NT_SUCCESS(Status) && End > (ULONGLONG)Fcb->Header.ValidDataLength.QuadPart)
            {
                Fcb->Header.ValidDataLength.QuadPart = End;
                ExTellCache(Fcb, FileObject);
            }
        }
        Fcb->Written = TRUE;
        FileObject->Flags |= FO_FILE_MODIFIED;
    }
    if (NT_SUCCESS(Status) && ((FileObject->Flags & FO_WRITE_THROUGH) || (Stack->Flags & SL_WRITE_THROUGH)))
        Status = ExFlushFile(Vcb, Fcb);
    UNLOCK(Fcb->Main);
Out:
    if (NT_SUCCESS(Status))
    {
        if (FileObject->Flags & FO_SYNCHRONOUS_IO) FileObject->CurrentByteOffset.QuadPart = Offset.QuadPart + Length;
        Irp->IoStatus.Information = Length;
    }
    else Irp->IoStatus.Information = 0;
    return Status;
}

/* Contents to the drive. Main held exclusive. The directory entry follows with the next commit. */
NTSTATUS
ExFlushFile(PVCB Vcb, PFCB Fcb)
{
    IO_STATUS_BLOCK Iosb = { { STATUS_SUCCESS } };

    if (IS_DIR(Fcb) || Vcb->Gone) return STATUS_SUCCESS;
    if (Fcb->Sop.DataSectionObject) CcFlushCache(&Fcb->Sop, NULL, 0, &Iosb);
    if (!NT_SUCCESS(Iosb.Status) || Vcb->Gone) return Iosb.Status;
    if ((ULONGLONG)Fcb->Header.ValidDataLength.QuadPart > Fcb->Node.valid)
    {
        LOCK_EX(Vcb->Core);
        Fcb->Node.valid = min((ULONGLONG)Fcb->Header.ValidDataLength.QuadPart, Fcb->Node.size);
        exfat_touch(&Fcb->Node);
        UNLOCK(Vcb->Core);
        ExArmTimer(Vcb);
    }
    return STATUS_SUCCESS;
}

NTSTATUS
ExFlush(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PFCB Fcb = Stack->FileObject->FsContext;
    NTSTATUS Status;

    if (!Fcb) return STATUS_INVALID_PARAMETER;
    if (Vcb->Gone) return STATUS_NO_SUCH_DEVICE;
    if (Vcb->Vol.readonly) return STATUS_SUCCESS;
    if (Fcb == &Vcb->VolumeFcb || Fcb == Vcb->Root)
    {
        LOCK_EX(Vcb->Lock);
        Status = ExFlushVolume(Vcb, FALSE);
        UNLOCK(Vcb->Lock);
        return Status;
    }
    LOCK_EX(Fcb->Main);
    if (Stack->FileObject->Flags & FO_FILE_MODIFIED)
    {
        LOCK_EX(Vcb->Core);
        Fcb->Node.mtime = os_time();
        exfat_touch(&Fcb->Node);
        UNLOCK(Vcb->Core);
    }
    Status = ExFlushFile(Vcb, Fcb);
    UNLOCK(Fcb->Main);
    if (NT_SUCCESS(Status))
    {
        LOCK_EX(Vcb->Core);
        Status = ExStatus(Vcb, exfat_commit(&Vcb->Vol));
        UNLOCK(Vcb->Core);
    }
    return Status;
}
