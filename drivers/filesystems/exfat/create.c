/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Opening and creating, closing
 */

#include "exfat.h"
#define NDEBUG
#include <debug.h>

#define WRITE_RIGHTS (FILE_WRITE_DATA | FILE_APPEND_DATA)

static VOID
ExAttach(PFILE_OBJECT FileObject, PFCB Fcb, PCCB Ccb)
{
    PVCB Vcb = Fcb->Vcb;

    FileObject->FsContext = Fcb;
    FileObject->FsContext2 = Ccb;
    FileObject->SectionObjectPointer = &Fcb->Sop;
    FileObject->Vpb = Vcb->Vpb;
    Fcb->Refs++;
    Fcb->Handles++;
    Vcb->FileCount++;
    Vcb->Handles++;
}

static NTSTATUS
ExOpenVolumeHandle(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack, PCCB Ccb)
{
    PFILE_OBJECT FileObject = Stack->FileObject;
    ACCESS_MASK Access = Stack->Parameters.Create.SecurityContext->DesiredAccess;
    ULONG Disposition = Stack->Parameters.Create.Options >> 24;
    NTSTATUS Status;

    if (Disposition != FILE_OPEN && Disposition != FILE_OPEN_IF) return STATUS_ACCESS_DENIED;
    if (Stack->Parameters.Create.Options & FILE_DIRECTORY_FILE) return STATUS_NOT_A_DIRECTORY;
    if (Vcb->VolumeFcb.Handles)
    {
        Status = IoCheckShareAccess(Access, Stack->Parameters.Create.ShareAccess, FileObject, &Vcb->VolumeFcb.Share, TRUE);
        if (!NT_SUCCESS(Status)) return Status;
    }
    else IoSetShareAccess(Access, Stack->Parameters.Create.ShareAccess, FileObject, &Vcb->VolumeFcb.Share);

    /* Whoever looks at the raw drive wants to see the newest state */
    if (!Vcb->Gone) ExFlushVolume(Vcb, FALSE);
    FileObject->Flags |= FO_NO_INTERMEDIATE_BUFFERING;
    ExAttach(FileObject, &Vcb->VolumeFcb, Ccb);
    Irp->IoStatus.Information = FILE_OPENED;
    return STATUS_SUCCESS;
}

/* Get the file for a directory entry, from memory if somebody has it open already */
static NTSTATUS
ExOpenEntry(PFCB Dir, const EXINFO *Info, PFCB *Fcb)
{
    *Fcb = ExFindChild(Dir, Info->entry);
    if (!*Fcb) *Fcb = ExNewChild(Dir, Info);
    return *Fcb ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

static NTSTATUS
ExOverwrite(PFCB Fcb, PFILE_OBJECT FileObject, ULONG Attributes, BOOLEAN Supersede)
{
    PVCB Vcb = Fcb->Vcb;
    NTSTATUS Status;

    if (!MmFlushImageSection(&Fcb->Sop, MmFlushForWrite)) return STATUS_SHARING_VIOLATION;
    /* The cache manager looks at the file object, so it has to belong to the file already */
    FileObject->FsContext = Fcb;
    FileObject->SectionObjectPointer = &Fcb->Sop;
    LOCK_EX(Fcb->Main);
    Status = ExSetSize(Fcb, FileObject, 0);
    if (NT_SUCCESS(Status)) Status = ExSetAllocation(Fcb, 0);
    if (NT_SUCCESS(Status))
    {
        LOCK_EX(Vcb->Core);
        if (Supersede) Fcb->Node.attr = 0;
        Fcb->Node.attr |= (u16)(Attributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) | EXATTR_ARCHIVE;
        Fcb->Node.mtime = os_time();
        if (Supersede) Fcb->Node.ctime = Fcb->Node.mtime;
        exfat_touch(&Fcb->Node);
        UNLOCK(Vcb->Core);
        Fcb->Written = TRUE;
        ExArmTimer(Vcb);
    }
    UNLOCK(Fcb->Main);
    if (!NT_SUCCESS(Status))
    {
        CcUninitializeCacheMap(FileObject, NULL, NULL);
        FileObject->FsContext = NULL;
        FileObject->SectionObjectPointer = NULL;
    }
    return Status;
}

NTSTATUS
ExCreate(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT FileObject = Stack->FileObject, Related = FileObject->RelatedFileObject;
    ACCESS_MASK Access = Stack->Parameters.Create.SecurityContext->DesiredAccess;
    ULONG Options = Stack->Parameters.Create.Options & 0xFFFFFF;
    ULONG Disposition = Stack->Parameters.Create.Options >> 24;
    ULONG Attributes = Stack->Parameters.Create.FileAttributes & FILE_ATTRIBUTE_VALID_FLAGS;
    BOOLEAN TargetDir = !!(Stack->Flags & SL_OPEN_TARGET_DIRECTORY);
    BOOLEAN MustBeDir, Created = FALSE, Exists = TRUE;
    UNICODE_STRING Path = FileObject->FileName, Last = { 0 };
    PFCB Fcb, Next;
    PCCB Ccb;
    EXINFO *Info = NULL;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Info2;
    int err;

    if (Vcb->Target->Flags & DO_VERIFY_VOLUME && !Vcb->Gone && !Vcb->Dismounted)
    {
        Status = IoVerifyVolume(Vcb->Target, FALSE);
        if (Status == STATUS_WRONG_VOLUME && !Related)
        {
            /* Another card. The kernel tries again with the newly mounted one. */
            Irp->IoStatus.Information = IO_REMOUNT;
            return STATUS_REPARSE;
        }
        if (!NT_SUCCESS(Status)) return Status;
    }

    LOCK_EX(Vcb->Lock);
    if (Vcb->Dismounted || Vcb->Gone)
    {
        UNLOCK(Vcb->Lock);
        return Vcb->Gone ? STATUS_NO_SUCH_DEVICE : STATUS_VOLUME_DISMOUNTED;
    }
    if (Vcb->LockedBy)
    {
        UNLOCK(Vcb->Lock);
        return STATUS_ACCESS_DENIED;
    }

    Ccb = ExAllocatePoolWithTag(NonPagedPool, sizeof(CCB), EX_TAG);
    Info = ExAllocatePoolWithTag(PagedPool, sizeof(EXINFO), EX_TAG);
    if (!Ccb || !Info)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }
    RtlZeroMemory(Ccb, sizeof(*Ccb));

    if (!Path.Length && (!Related || Related->FsContext == &Vcb->VolumeFcb))
    {
        Status = ExOpenVolumeHandle(Vcb, Irp, Stack, Ccb);
        if (!NT_SUCCESS(Status)) goto Fail;
        goto Done;
    }
    if (Options & FILE_OPEN_BY_FILE_ID)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Fail;
    }

    Fcb = Vcb->Root;
    if (Related)
    {
        Fcb = Related->FsContext;
        if (!Fcb || Fcb == &Vcb->VolumeFcb || (Path.Length && Path.Buffer[0] == L'\\'))
        {
            Status = STATUS_OBJECT_NAME_INVALID;
            goto Fail;
        }
    }
    else if (Path.Length >= 2 * sizeof(WCHAR) && Path.Buffer[1] == L'\\')
    {
        Path.Buffer++;      /* old programs send two of them */
        Path.Length -= sizeof(WCHAR);
    }
    MustBeDir = !!(Options & FILE_DIRECTORY_FILE);
    if (Path.Length > sizeof(WCHAR) && Path.Buffer[Path.Length / sizeof(WCHAR) - 1] == L'\\')
    {
        Path.Length -= sizeof(WCHAR);
        MustBeDir = TRUE;
    }

    Fcb->Refs++;            /* walking holds on to where it is */
    for (;;)
    {
        UNICODE_STRING Rest;
        while (Path.Length && Path.Buffer[0] == L'\\')
        {
            Path.Buffer++;
            Path.Length -= sizeof(WCHAR);
        }
        if (!Path.Length) break;
        FsRtlDissectName(Path, &Last, &Rest);
        if (!IS_DIR(Fcb))
        {
            Status = STATUS_OBJECT_PATH_NOT_FOUND;
            break;
        }
        if (Fcb->DeletePending)
        {
            Status = STATUS_DELETE_PENDING;
            break;
        }
        if (Rest.Length && !Last.Length)
        {
            Status = STATUS_OBJECT_NAME_INVALID;
            break;
        }
        LOCK_EX(Vcb->Core);
        err = exfat_name_ok((const u16 *)Last.Buffer, Last.Length / sizeof(WCHAR)) ?
              exfat_find(&Fcb->Node, (const u16 *)Last.Buffer, Last.Length / sizeof(WCHAR), Info) : EX_NAME;
        UNLOCK(Vcb->Core);
        if (err == EX_NOTFOUND)
        {
            if (Rest.Length) Status = STATUS_OBJECT_PATH_NOT_FOUND;
            else Exists = FALSE;
            break;
        }
        if (err)
        {
            Status = ExStatus(Vcb, err);
            break;
        }
        if (!Rest.Length && TargetDir) break;
        Status = ExOpenEntry(Fcb, Info, &Next);
        if (!NT_SUCCESS(Status)) break;
        Next->Refs++;
        ExDerefFcb(Fcb);
        Fcb = Next;
        Path = Rest;
    }
    if (!NT_SUCCESS(Status)) goto FailDeref;

    if (TargetDir)
    {
        /* A rename wants the directory, and the last name on its own */
        if (!Last.Length)
        {
            Status = STATUS_OBJECT_NAME_INVALID;
            goto FailDeref;
        }
        RtlMoveMemory(FileObject->FileName.Buffer, Last.Buffer, Last.Length);
        FileObject->FileName.Length = Last.Length;
        Info2 = Exists ? FILE_EXISTS : FILE_DOES_NOT_EXIST;
    }
    else if (!Exists)
    {
        PFCB Dir = Fcb;
        if (Disposition == FILE_OPEN || Disposition == FILE_OVERWRITE)
        {
            Status = STATUS_OBJECT_NAME_NOT_FOUND;
            goto FailDeref;
        }
        if (Vcb->Vol.readonly)
        {
            Status = STATUS_MEDIA_WRITE_PROTECTED;
            goto FailDeref;
        }
        if (MustBeDir && !(Options & FILE_DIRECTORY_FILE))
        {
            Status = STATUS_OBJECT_NAME_INVALID;
            goto FailDeref;
        }
        if ((Options & FILE_DELETE_ON_CLOSE) && (Attributes & FILE_ATTRIBUTE_READONLY))
        {
            Status = STATUS_CANNOT_DELETE;
            goto FailDeref;
        }
        LOCK_EX(Vcb->Core);
        ExUpdateTimeZone(Vcb);
        err = exfat_create(&Dir->Node, (const u16 *)Last.Buffer, Last.Length / sizeof(WCHAR),
                           (u16)((Attributes & (EXATTR_READONLY | EXATTR_HIDDEN | EXATTR_SYSTEM)) |
                                 ((Options & FILE_DIRECTORY_FILE) ? EXATTR_DIR : EXATTR_ARCHIVE)), Info);
        if (!err && Dir->Parent)
        {
            Dir->Node.mtime = os_time();
            exfat_touch(&Dir->Node);
        }
        UNLOCK(Vcb->Core);
        ExSizesFromNode(Dir);
        if (err)
        {
            Status = ExStatus(Vcb, err);
            goto FailDeref;
        }
        ExArmTimer(Vcb);
        Status = ExOpenEntry(Dir, Info, &Fcb);
        if (!NT_SUCCESS(Status))
        {
            Fcb = Dir;
            goto FailDeref;
        }
        Fcb->Refs++;
        ExDerefFcb(Dir);
        Created = TRUE;
        Info2 = FILE_CREATED;
    }
    else
    {
        Info2 = FILE_OPENED;
        if (Disposition == FILE_CREATE)
        {
            Status = STATUS_OBJECT_NAME_COLLISION;
            goto FailDeref;
        }
        if (Fcb->DeletePending)
        {
            Status = STATUS_DELETE_PENDING;
            goto FailDeref;
        }
        if (MustBeDir && !IS_DIR(Fcb))
        {
            Status = STATUS_NOT_A_DIRECTORY;
            goto FailDeref;
        }
        if (IS_DIR(Fcb))
        {
            if (Options & FILE_NON_DIRECTORY_FILE)
            {
                Status = STATUS_FILE_IS_A_DIRECTORY;
                goto FailDeref;
            }
            if (Disposition != FILE_OPEN && Disposition != FILE_OPEN_IF)
            {
                Status = STATUS_OBJECT_NAME_COLLISION;
                goto FailDeref;
            }
            if ((Options & FILE_DELETE_ON_CLOSE) && !Fcb->Parent)
            {
                Status = STATUS_CANNOT_DELETE;
                goto FailDeref;
            }
        }
        else
        {
            BOOLEAN Replaces = Disposition == FILE_SUPERSEDE || Disposition == FILE_OVERWRITE || Disposition == FILE_OVERWRITE_IF;
            ULONG Hide = Fcb->Node.attr & (EXATTR_HIDDEN | EXATTR_SYSTEM);
            if ((Fcb->Node.attr & EXATTR_READONLY) && ((Access & WRITE_RIGHTS) || Replaces))
            {
                Status = STATUS_ACCESS_DENIED;
                goto FailDeref;
            }
            if (Replaces && (Hide & ~Attributes) && Disposition != FILE_SUPERSEDE)
            {
                Status = STATUS_ACCESS_DENIED;
                goto FailDeref;
            }
            if (Replaces) Access |= FILE_WRITE_DATA;
        }
        if ((Options & FILE_DELETE_ON_CLOSE) && (Fcb->Node.attr & EXATTR_READONLY))
        {
            Status = STATUS_CANNOT_DELETE;
            goto FailDeref;
        }
        if (Vcb->Vol.readonly && ((Access & (WRITE_RIGHTS | DELETE | FILE_DELETE_CHILD | FILE_WRITE_EA)) || (Options & FILE_DELETE_ON_CLOSE)))
        {
            Status = STATUS_MEDIA_WRITE_PROTECTED;
            goto FailDeref;
        }
    }

    if (Fcb->Handles)
    {
        Status = IoCheckShareAccess(Access, Stack->Parameters.Create.ShareAccess, FileObject, &Fcb->Share, FALSE);
        if (!NT_SUCCESS(Status)) goto FailDeref;
    }
    if (!TargetDir && !IS_DIR(Fcb) && (Access & FILE_WRITE_DATA) && !Created && !MmFlushImageSection(&Fcb->Sop, MmFlushForWrite))
    {
        Status = STATUS_SHARING_VIOLATION;      /* a program that is running */
        goto FailDeref;
    }
    if (!TargetDir && Exists && !IS_DIR(Fcb) && Disposition != FILE_OPEN && Disposition != FILE_OPEN_IF)
    {
        Status = ExOverwrite(Fcb, FileObject, Attributes, Disposition == FILE_SUPERSEDE);
        if (!NT_SUCCESS(Status)) goto FailDeref;
        Info2 = Disposition == FILE_SUPERSEDE ? FILE_SUPERSEDED : FILE_OVERWRITTEN;
        ExNotify(Fcb, FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE, FILE_ACTION_MODIFIED);
    }
    if (Fcb->Handles) IoUpdateShareAccess(FileObject, &Fcb->Share);
    else IoSetShareAccess(Access, Stack->Parameters.Create.ShareAccess, FileObject, &Fcb->Share);

    if (Options & FILE_DELETE_ON_CLOSE) Ccb->DeleteOnClose = TRUE;
    ExAttach(FileObject, Fcb, Ccb);
    Fcb->Refs--;            /* the one from walking; the file object has its own now */
    if (Created)
    {
        LONGLONG Size = Irp->Overlay.AllocationSize.QuadPart;
        if (Size > 0 && !IS_DIR(Fcb))
        {
            /* only a hint, the program finds out itself if there's no room */
            LOCK_EX(Fcb->Main);
            ExSetAllocation(Fcb, Size);
            UNLOCK(Fcb->Main);
        }
        ExNotify(Fcb, IS_DIR(Fcb) ? FILE_NOTIFY_CHANGE_DIR_NAME : FILE_NOTIFY_CHANGE_FILE_NAME, FILE_ACTION_ADDED);
    }
    if (!IS_DIR(Fcb))
    {
        if (!(Options & FILE_NO_INTERMEDIATE_BUFFERING)) FileObject->Flags |= FO_CACHE_SUPPORTED;
    }
    Irp->IoStatus.Information = Info2;
    Status = STATUS_SUCCESS;
    goto Done;

FailDeref:
    ExDerefFcb(Fcb);
Fail:
    if (Ccb) ExFreePoolWithTag(Ccb, EX_TAG);
Done:
    if (Info) ExFreePoolWithTag(Info, EX_TAG);
    UNLOCK(Vcb->Lock);
    return Status;
}

/* The last program is done with the file */
static VOID
ExLastHandle(PVCB Vcb, PFCB Fcb, PFILE_OBJECT FileObject)
{
    int err;

    if (Fcb->DeletePending && Fcb->Parent && !Fcb->Node.deleted)
    {
        if (IS_DIR(Fcb)) FsRtlNotifyFullChangeDirectory(Vcb->NotifySync, &Vcb->NotifyList, FileObject->FsContext, NULL, FALSE, FALSE, 0, NULL, NULL, NULL);
        LOCK_EX(Fcb->Main);
        LOCK_EX(Fcb->Paging);
        LOCK_EX(Vcb->Core);
        ExUpdateTimeZone(Vcb);
        err = exfat_delete(&Fcb->Node);
        if (!err && Fcb->Parent->Parent)
        {
            Fcb->Parent->Node.mtime = os_time();
            exfat_touch(&Fcb->Parent->Node);
        }
        UNLOCK(Vcb->Core);
        if (!err)
        {
            /* from now on paging I/O for it goes nowhere */
            Fcb->Header.FileSize.QuadPart = 0;
            Fcb->Header.ValidDataLength.QuadPart = 0;
            Fcb->Header.AllocationSize.QuadPart = 0;
        }
        UNLOCK(Fcb->Paging);
        UNLOCK(Fcb->Main);
        if (!err)
        {
            ExNotify(Fcb, IS_DIR(Fcb) ? FILE_NOTIFY_CHANGE_DIR_NAME : FILE_NOTIFY_CHANGE_FILE_NAME, FILE_ACTION_REMOVED);
            ExArmTimer(Vcb);
        }
        else
        {
            DPRINT1("exfat: deleting %wZ failed: %d\n", &Fcb->Name, err);
            Fcb->DeletePending = FALSE;
        }
        return;
    }
    if (IS_DIR(Fcb) || Vcb->Gone || Vcb->Vol.readonly) return;

    LOCK_EX(Fcb->Main);
    if (!(FileObject->Flags & FO_TEMPORARY_FILE) || !CcIsFileCached(FileObject)) ExFlushFile(Vcb, Fcb);
    /* What was set aside for more contents that never came */
    LOCK_EX(Fcb->Paging);
    LOCK_EX(Vcb->Core);
    if (Fcb->Node.nclu > size_to_clu(&Vcb->Vol, Fcb->Node.size))
    {
        exfat_resize_alloc(&Fcb->Node, size_to_clu(&Vcb->Vol, Fcb->Node.size));
        Fcb->Header.AllocationSize.QuadPart = (ULONGLONG)Fcb->Node.nclu << Vcb->Vol.csize_bits;
        ExArmTimer(Vcb);
    }
    UNLOCK(Vcb->Core);
    UNLOCK(Fcb->Paging);
    UNLOCK(Fcb->Main);
}

NTSTATUS
ExCleanup(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT FileObject = Stack->FileObject;
    PFCB Fcb = FileObject->FsContext;
    PCCB Ccb = FileObject->FsContext2;
    LARGE_INTEGER Zero = { { 0 } };

    if (!Fcb || !Ccb) return STATUS_SUCCESS;
    LOCK_EX(Vcb->Lock);
    Ccb->CleanedUp = TRUE;
    if (Fcb == &Vcb->VolumeFcb)
    {
        if (Vcb->LockedBy == FileObject)
        {
            Vcb->LockedBy = NULL;
            Vcb->Vpb->Flags &= ~VPB_LOCKED;
        }
    }
    else
    {
        if (IS_DIR(Fcb)) FsRtlNotifyCleanup(Vcb->NotifySync, &Vcb->NotifyList, Ccb);
        else
        {
            FsRtlFastUnlockAll(&Fcb->FileLock, FileObject, IoGetRequestorProcess(Irp), NULL);
            LOCK_EX(Fcb->Main);
            Fcb->Header.IsFastIoPossible = ExFastIoState(Fcb);
            UNLOCK(Fcb->Main);
        }
        if (Ccb->DeleteOnClose) Fcb->DeletePending = TRUE;
        if (FileObject->Flags & FO_FILE_MODIFIED && !Fcb->Node.deleted && !IS_DIR(Fcb))
        {
            LOCK_EX(Vcb->Core);
            ExUpdateTimeZone(Vcb);
            if (!Ccb->UserTimeM) Fcb->Node.mtime = os_time();
            Fcb->Node.attr |= EXATTR_ARCHIVE;
            exfat_touch(&Fcb->Node);
            UNLOCK(Vcb->Core);
            Fcb->Written = TRUE;
            ExArmTimer(Vcb);
            ExNotify(Fcb, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE, FILE_ACTION_MODIFIED);
        }
        if (Fcb->Handles == 1) ExLastHandle(Vcb, Fcb, FileObject);
    }
    IoRemoveShareAccess(FileObject, &Fcb->Share);
    Fcb->Handles--;
    Vcb->Handles--;
    if (Fcb != &Vcb->VolumeFcb && !IS_DIR(Fcb))
        CcUninitializeCacheMap(FileObject, Fcb->Node.deleted ? &Zero : NULL, NULL);
    FileObject->Flags |= FO_CLEANUP_COMPLETE;
    UNLOCK(Vcb->Lock);
    return STATUS_SUCCESS;
}

static VOID
ExCloseNow(PVCB Vcb, PFCB Fcb)
{
    /* Vcb->Lock is held, and gone afterwards */
    Vcb->FileCount--;
    if (Fcb == &Vcb->VolumeFcb) Fcb->Refs--;
    else ExDerefFcb(Fcb);
    UNLOCK(Vcb->Lock);
    ExCheckDelete(Vcb, 0);
}

typedef struct
{
    PIO_WORKITEM Item;
    PFCB Fcb;
} LATE_CLOSE;

VOID NTAPI
ExDelayedClose(PDEVICE_OBJECT DeviceObject, PVOID Context)
{
    LATE_CLOSE *Late = Context;
    PFCB Fcb = Late->Fcb;

    IoFreeWorkItem(Late->Item);
    ExFreePoolWithTag(Late, EX_TAG);
    FsRtlEnterFileSystem();
    LOCK_EX(Fcb->Vcb->Lock);
    ExCloseNow(Fcb->Vcb, Fcb);
    FsRtlExitFileSystem();
}

NTSTATUS
ExClose(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT FileObject = Stack->FileObject;
    PFCB Fcb = FileObject->FsContext;
    PCCB Ccb = FileObject->FsContext2;
    LATE_CLOSE *Late;

    if (!Fcb) return STATUS_SUCCESS;
    if (Ccb)
    {
        if (Ccb->Pattern.Buffer) ExFreePoolWithTag(Ccb->Pattern.Buffer, EX_TAG);
        if (Ccb->NotifyPath.Buffer) ExFreePoolWithTag(Ccb->NotifyPath.Buffer, EX_TAG);
        ExFreePoolWithTag(Ccb, EX_TAG);
    }
    FileObject->FsContext = NULL;
    FileObject->FsContext2 = NULL;
    /* The memory manager closes files at moments when it holds locks of its own.
     * Then waiting here could end in a deadlock, so somebody else does it later. */
    if (!ExAcquireResourceExclusiveLite(&Vcb->Lock, FALSE))
    {
        Late = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Late), EX_TAG);
        if (Late)
        {
            Late->Fcb = Fcb;
            Late->Item = IoAllocateWorkItem(ExGlobal.FsDevice);
            if (Late->Item)
            {
                IoQueueWorkItem(Late->Item, ExDelayedClose, DelayedWorkQueue, Late);
                return STATUS_SUCCESS;
            }
            ExFreePoolWithTag(Late, EX_TAG);
        }
        LOCK_EX(Vcb->Lock);
    }
    ExCloseNow(Vcb, Fcb);
    return STATUS_SUCCESS;
}
