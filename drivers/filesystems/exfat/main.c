/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Start of the driver, passing on of requests, fast I/O
 */

#include "exfat.h"
#define NDEBUG
#include <debug.h>

EXGLOBAL ExGlobal;

FAST_IO_POSSIBLE
ExFastIoState(PFCB Fcb)
{
    if (IS_DIR(Fcb) || Fcb->Vcb->Gone || Fcb->Vcb->Dismounted) return FastIoIsNotPossible;
    return FsRtlAreThereCurrentFileLocks(&Fcb->FileLock) ? FastIoIsQuestionable : FastIoIsPossible;
}

static NTSTATUS
ExLockControl(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack, PBOOLEAN Completed)
{
    PFCB Fcb = Stack->FileObject->FsContext;
    NTSTATUS Status;

    if (!Fcb || Fcb == &Vcb->VolumeFcb || IS_DIR(Fcb)) return STATUS_INVALID_PARAMETER;
    LOCK_SH(Fcb->Main);
    *Completed = TRUE;
    Status = FsRtlProcessFileLock(&Fcb->FileLock, Irp, NULL);
    Fcb->Header.IsFastIoPossible = ExFastIoState(Fcb);
    UNLOCK(Fcb->Main);
    return Status;
}

static NTSTATUS
ExShutdown(VOID)
{
    PLIST_ENTRY e;

    LOCK_SH(ExGlobal.Lock);
    for (e = ExGlobal.Volumes.Flink; e != &ExGlobal.Volumes; e = e->Flink)
    {
        PVCB Vcb = CONTAINING_RECORD(e, VCB, Link);
        LOCK_EX(Vcb->Lock);
        ExFlushVolume(Vcb, TRUE);
        UNLOCK(Vcb->Lock);
    }
    UNLOCK(ExGlobal.Lock);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
ExDispatch(PDEVICE_OBJECT Device, PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PVCB Vcb = Device == ExGlobal.FsDevice ? NULL : Device->DeviceExtension;
    BOOLEAN Completed = FALSE, TopLevel = FALSE, Create = Stack->MajorFunction == IRP_MJ_CREATE;
    NTSTATUS Status;

    FsRtlEnterFileSystem();
    if (!IoGetTopLevelIrp())
    {
        TopLevel = TRUE;
        IoSetTopLevelIrp(Irp);
    }
    if (Stack->MajorFunction != IRP_MJ_CREATE || !Vcb) Irp->IoStatus.Information = 0;

    if (Stack->MajorFunction == IRP_MJ_FILE_SYSTEM_CONTROL) Status = ExFsControl(Device, Irp, Stack);
    else if (Stack->MajorFunction == IRP_MJ_SHUTDOWN) Status = ExShutdown();
    else if (!Vcb)
    {
        /* the file system itself, "\ExFat" */
        if (Create) Irp->IoStatus.Information = FILE_OPENED;
        Status = Create || Stack->MajorFunction == IRP_MJ_CLEANUP || Stack->MajorFunction == IRP_MJ_CLOSE ? STATUS_SUCCESS : STATUS_INVALID_DEVICE_REQUEST;
    }
    else if (Vcb->Deleted) Status = STATUS_VOLUME_DISMOUNTED;
    else switch (Stack->MajorFunction)
    {
        case IRP_MJ_CREATE:
            Status = ExCreate(Vcb, Irp, Stack);
            if (!NT_SUCCESS(Status)) ExCheckDelete(Vcb, 1);
            break;
        case IRP_MJ_CLEANUP:                  Status = ExCleanup(Vcb, Irp, Stack); break;
        case IRP_MJ_CLOSE:                    Status = ExClose(Vcb, Irp, Stack); break;
        case IRP_MJ_READ:
            if (Stack->MinorFunction & IRP_MN_COMPLETE)
            {
                CcMdlReadComplete(Stack->FileObject, Irp->MdlAddress);
                Irp->MdlAddress = NULL;
                Status = STATUS_SUCCESS;
            }
            else Status = ExRead(Vcb, Irp, Stack);
            break;
        case IRP_MJ_WRITE:
            if (Stack->MinorFunction & IRP_MN_COMPLETE)
            {
                CcMdlWriteComplete(Stack->FileObject, &Stack->Parameters.Write.ByteOffset, Irp->MdlAddress);
                Irp->MdlAddress = NULL;
                Status = STATUS_SUCCESS;
            }
            else Status = ExWrite(Vcb, Irp, Stack);
            break;
        case IRP_MJ_FLUSH_BUFFERS:            Status = ExFlush(Vcb, Irp, Stack); break;
        case IRP_MJ_QUERY_INFORMATION:        Status = ExQueryInfo(Vcb, Irp, Stack); break;
        case IRP_MJ_SET_INFORMATION:          Status = ExSetInfo(Vcb, Irp, Stack); break;
        case IRP_MJ_DIRECTORY_CONTROL:        Status = ExDirControl(Vcb, Irp, Stack, &Completed); break;
        case IRP_MJ_QUERY_VOLUME_INFORMATION: Status = ExQueryVolumeInfo(Vcb, Irp, Stack); break;
        case IRP_MJ_SET_VOLUME_INFORMATION:   Status = ExSetVolumeInfo(Vcb, Irp, Stack); break;
        case IRP_MJ_LOCK_CONTROL:             Status = ExLockControl(Vcb, Irp, Stack, &Completed); break;
        case IRP_MJ_PNP:                      Status = ExPnp(Device, Irp, Stack, &Completed); break;
        case IRP_MJ_DEVICE_CONTROL:
            if (Stack->FileObject->FsContext != &Vcb->VolumeFcb) Status = STATUS_INVALID_PARAMETER;
            else
            {
                Completed = TRUE;
                IoSkipCurrentIrpStackLocation(Irp);
                Status = IoCallDriver(Vcb->Target, Irp);
            }
            break;
        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
    }

    if (TopLevel) IoSetTopLevelIrp(NULL);
    if (!Completed)
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, NT_SUCCESS(Status) ? IO_DISK_INCREMENT : IO_NO_INCREMENT);
    }
    FsRtlExitFileSystem();
    return Status;
}

/* Fast I/O: the cache manager without detour */

static BOOLEAN NTAPI
ExFastCheck(PFILE_OBJECT FileObject, PLARGE_INTEGER Offset, ULONG Length, BOOLEAN Wait, ULONG LockKey,
            BOOLEAN Read, PIO_STATUS_BLOCK Iosb, PDEVICE_OBJECT DeviceObject)
{
    PFCB Fcb = FileObject->FsContext;
    LARGE_INTEGER Len;

    if (!Fcb || Fcb->Header.NodeTypeCode != NODE_FILE || IS_DIR(Fcb) || Fcb->Vcb->Gone) return FALSE;
    Len.QuadPart = Length;
    if (Read) return FsRtlFastCheckLockForRead(&Fcb->FileLock, Offset, &Len, LockKey, FileObject, PsGetCurrentProcess());
    if (Fcb->Vcb->Vol.readonly) return FALSE;
    return FsRtlFastCheckLockForWrite(&Fcb->FileLock, Offset, &Len, LockKey, FileObject, PsGetCurrentProcess());
}

static BOOLEAN NTAPI
ExFastWrite(PFILE_OBJECT FileObject, PLARGE_INTEGER Offset, ULONG Length, BOOLEAN Wait, ULONG LockKey,
            PVOID Buffer, PIO_STATUS_BLOCK Iosb, PDEVICE_OBJECT DeviceObject)
{
    PFCB Fcb = FileObject->FsContext;
    BOOLEAN Done = FALSE;

    if (!Fcb || Fcb->Header.NodeTypeCode != NODE_FILE || Fcb->Vcb->Vol.readonly || Fcb->Vcb->Gone || Offset->QuadPart < 0) return FALSE;
    /* FsRtlCopyWrite would make files longer without asking us, so only overwriting goes this way */
    FsRtlEnterFileSystem();
    if (ExAcquireResourceSharedLite(&Fcb->Main, Wait))
    {
        if (Offset->QuadPart + Length <= Fcb->Header.ValidDataLength.QuadPart)
            Done = FsRtlCopyWrite(FileObject, Offset, Length, Wait, LockKey, Buffer, Iosb, DeviceObject);
        UNLOCK(Fcb->Main);
    }
    FsRtlExitFileSystem();
    return Done;
}

static BOOLEAN NTAPI
ExFastQueryBasic(PFILE_OBJECT FileObject, BOOLEAN Wait, PFILE_BASIC_INFORMATION Info, PIO_STATUS_BLOCK Iosb, PDEVICE_OBJECT DeviceObject)
{
    PFCB Fcb = FileObject->FsContext;

    if (!Fcb || Fcb->Header.NodeTypeCode != NODE_FILE) return FALSE;
    FsRtlEnterFileSystem();
    if (!ExAcquireResourceSharedLite(&Fcb->Main, Wait))
    {
        FsRtlExitFileSystem();
        return FALSE;
    }
    Info->CreationTime.QuadPart = Fcb->Node.ctime;
    Info->LastAccessTime.QuadPart = Fcb->Node.atime;
    Info->LastWriteTime.QuadPart = Info->ChangeTime.QuadPart = Fcb->Node.mtime;
    Info->FileAttributes = ExNtAttributes(&Fcb->Node);
    UNLOCK(Fcb->Main);
    Iosb->Status = STATUS_SUCCESS;
    Iosb->Information = sizeof(*Info);
    FsRtlExitFileSystem();
    return TRUE;
}

static BOOLEAN NTAPI
ExFastQueryStandard(PFILE_OBJECT FileObject, BOOLEAN Wait, PFILE_STANDARD_INFORMATION Info, PIO_STATUS_BLOCK Iosb, PDEVICE_OBJECT DeviceObject)
{
    PFCB Fcb = FileObject->FsContext;

    if (!Fcb || Fcb->Header.NodeTypeCode != NODE_FILE) return FALSE;
    FsRtlEnterFileSystem();
    if (!ExAcquireResourceSharedLite(&Fcb->Main, Wait))
    {
        FsRtlExitFileSystem();
        return FALSE;
    }
    Info->AllocationSize.QuadPart = IS_DIR(Fcb) ? 0 : Fcb->Header.AllocationSize.QuadPart;
    Info->EndOfFile.QuadPart = IS_DIR(Fcb) ? 0 : Fcb->Header.FileSize.QuadPart;
    Info->NumberOfLinks = Fcb->DeletePending ? 0 : 1;
    Info->DeletePending = Fcb->DeletePending;
    Info->Directory = IS_DIR(Fcb);
    UNLOCK(Fcb->Main);
    Iosb->Status = STATUS_SUCCESS;
    Iosb->Information = sizeof(*Info);
    FsRtlExitFileSystem();
    return TRUE;
}

/* Which lock the kernel takes before it calls us with paging I/O */

static VOID NTAPI ExAcquireSection(PFILE_OBJECT FileObject)
{
    PFCB Fcb = FileObject->FsContext;
    if (Fcb) LOCK_EX(Fcb->Main);
}

static VOID NTAPI ExReleaseSection(PFILE_OBJECT FileObject)
{
    PFCB Fcb = FileObject->FsContext;
    if (Fcb) UNLOCK(Fcb->Main);
}

static NTSTATUS NTAPI
ExAcquireModWrite(PFILE_OBJECT FileObject, PLARGE_INTEGER End, PERESOURCE *Resource, PDEVICE_OBJECT DeviceObject)
{
    PFCB Fcb = FileObject->FsContext;
    if (!Fcb || !ExAcquireResourceSharedLite(&Fcb->Paging, FALSE)) return STATUS_CANT_WAIT;
    *Resource = &Fcb->Paging;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
ExReleaseModWrite(PFILE_OBJECT FileObject, PERESOURCE Resource, PDEVICE_OBJECT DeviceObject)
{
    ExReleaseResourceLite(Resource);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
ExAcquireCcFlush(PFILE_OBJECT FileObject, PDEVICE_OBJECT DeviceObject)
{
    PFCB Fcb = FileObject->FsContext;
    if (Fcb) LOCK_SH(Fcb->Paging);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
ExReleaseCcFlush(PFILE_OBJECT FileObject, PDEVICE_OBJECT DeviceObject)
{
    PFCB Fcb = FileObject->FsContext;
    if (Fcb) UNLOCK(Fcb->Paging);
    return STATUS_SUCCESS;
}

static BOOLEAN NTAPI ExAcquireLazy(PVOID Context, BOOLEAN Wait)
{
    PFCB Fcb = Context;
    if (!ExAcquireResourceSharedLite(&Fcb->Paging, Wait)) return FALSE;
    IoSetTopLevelIrp((PIRP)FSRTL_CACHE_TOP_LEVEL_IRP);
    return TRUE;
}

static VOID NTAPI ExReleaseLazy(PVOID Context)
{
    PFCB Fcb = Context;
    IoSetTopLevelIrp(NULL);
    UNLOCK(Fcb->Paging);
}

VOID
ExInitFastIo(VOID)
{
    PFAST_IO_DISPATCH f = &ExGlobal.FastIo;

    f->SizeOfFastIoDispatch = sizeof(*f);
    f->FastIoCheckIfPossible = ExFastCheck;
    f->FastIoRead = FsRtlCopyRead;
    f->FastIoWrite = ExFastWrite;
    f->FastIoQueryBasicInfo = ExFastQueryBasic;
    f->FastIoQueryStandardInfo = ExFastQueryStandard;
    f->AcquireFileForNtCreateSection = ExAcquireSection;
    f->ReleaseFileForNtCreateSection = ExReleaseSection;
    f->AcquireForModWrite = ExAcquireModWrite;
    f->ReleaseForModWrite = ExReleaseModWrite;
    f->AcquireForCcFlush = ExAcquireCcFlush;
    f->ReleaseForCcFlush = ExReleaseCcFlush;
    ExGlobal.CacheCallbacks.AcquireForLazyWrite = ExAcquireLazy;
    ExGlobal.CacheCallbacks.ReleaseFromLazyWrite = ExReleaseLazy;
    ExGlobal.CacheCallbacks.AcquireForReadAhead = ExAcquireLazy;
    ExGlobal.CacheCallbacks.ReleaseFromReadAhead = ExReleaseLazy;
}

NTSTATUS NTAPI
DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\ExFat");
    NTSTATUS Status;
    ULONG i;

    ExGlobal.Driver = Driver;
    ExInitializeResourceLite(&ExGlobal.Lock);
    InitializeListHead(&ExGlobal.Volumes);
    ExInitFastIo();
    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) Driver->MajorFunction[i] = ExDispatch;
    Driver->FastIoDispatch = &ExGlobal.FastIo;
    Status = IoCreateDevice(Driver, 0, &Name, FILE_DEVICE_DISK_FILE_SYSTEM, 0, FALSE, &ExGlobal.FsDevice);
    if (!NT_SUCCESS(Status))
    {
        ExDeleteResourceLite(&ExGlobal.Lock);
        return Status;
    }
    IoRegisterShutdownNotification(ExGlobal.FsDevice);
    IoRegisterFileSystem(ExGlobal.FsDevice);
    ObReferenceObject(ExGlobal.FsDevice);
    return STATUS_SUCCESS;
}
