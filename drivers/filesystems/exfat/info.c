/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Asking about files and changing them: size, dates, names, deleting
 */

#include "exfat.h"
#define NDEBUG
#include <debug.h>

static LONGLONG
ExFileId(PFCB Fcb)
{
    if (!Fcb->Parent) return 0;
    return ((LONGLONG)Fcb->Parent->Node.first << 32) | Fcb->Node.entry;
}

static VOID
ExFillBasic(PFCB Fcb, PFILE_BASIC_INFORMATION Info)
{
    Info->CreationTime.QuadPart = Fcb->Node.ctime;
    Info->LastAccessTime.QuadPart = Fcb->Node.atime;
    Info->LastWriteTime.QuadPart = Fcb->Node.mtime;
    Info->ChangeTime.QuadPart = Fcb->Node.mtime;
    Info->FileAttributes = ExNtAttributes(&Fcb->Node);
}

static VOID
ExFillStandard(PFCB Fcb, PFILE_STANDARD_INFORMATION Info)
{
    Info->AllocationSize.QuadPart = IS_DIR(Fcb) ? 0 : Fcb->Header.AllocationSize.QuadPart;
    Info->EndOfFile.QuadPart = IS_DIR(Fcb) ? 0 : Fcb->Header.FileSize.QuadPart;
    Info->NumberOfLinks = Fcb->DeletePending ? 0 : 1;
    Info->DeletePending = Fcb->DeletePending;
    Info->Directory = IS_DIR(Fcb);
}

static NTSTATUS
ExFillName(PFCB Fcb, PFILE_NAME_INFORMATION Info, ULONG Length, PULONG Used)
{
    UNICODE_STRING Path;
    ULONG Copy, Room = Length - FIELD_OFFSET(FILE_NAME_INFORMATION, FileName);
    NTSTATUS Status = ExBuildPath(Fcb, &Path);

    if (!NT_SUCCESS(Status)) return Status;
    Copy = min(Room, Path.Length);
    Info->FileNameLength = Path.Length;
    RtlCopyMemory(Info->FileName, Path.Buffer, Copy);
    *Used = FIELD_OFFSET(FILE_NAME_INFORMATION, FileName) + Copy;
    Status = Copy < Path.Length ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
    ExFreePoolWithTag(Path.Buffer, EX_TAG);
    return Status;
}

NTSTATUS
ExQueryInfo(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT FileObject = Stack->FileObject;
    PFCB Fcb = FileObject->FsContext;
    ULONG Length = Stack->Parameters.QueryFile.Length, Used = 0;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN Names;

    if (!Fcb || Fcb == &Vcb->VolumeFcb) return STATUS_INVALID_PARAMETER;
    Names = Stack->Parameters.QueryFile.FileInformationClass == FileNameInformation ||
            Stack->Parameters.QueryFile.FileInformationClass == FileAllInformation;
    if (Names) LOCK_SH(Vcb->Lock);
    LOCK_SH(Fcb->Main);
#define NEED(t) if (Length < sizeof(t)) { Status = STATUS_INFO_LENGTH_MISMATCH; break; } Used = sizeof(t); RtlZeroMemory(Buffer, sizeof(t))
    switch (Stack->Parameters.QueryFile.FileInformationClass)
    {
        case FileBasicInformation:
            NEED(FILE_BASIC_INFORMATION);
            ExFillBasic(Fcb, Buffer);
            break;
        case FileStandardInformation:
            NEED(FILE_STANDARD_INFORMATION);
            ExFillStandard(Fcb, Buffer);
            break;
        case FileInternalInformation:
            NEED(FILE_INTERNAL_INFORMATION);
            ((PFILE_INTERNAL_INFORMATION)Buffer)->IndexNumber.QuadPart = ExFileId(Fcb);
            break;
        case FileEaInformation:
            NEED(FILE_EA_INFORMATION);
            break;
        case FilePositionInformation:
            NEED(FILE_POSITION_INFORMATION);
            ((PFILE_POSITION_INFORMATION)Buffer)->CurrentByteOffset = FileObject->CurrentByteOffset;
            break;
        case FileNameInformation:
            if (Length < sizeof(FILE_NAME_INFORMATION)) Status = STATUS_INFO_LENGTH_MISMATCH;
            else Status = ExFillName(Fcb, Buffer, Length, &Used);
            break;
        case FileNetworkOpenInformation:
        {
            PFILE_NETWORK_OPEN_INFORMATION Info = Buffer;
            NEED(FILE_NETWORK_OPEN_INFORMATION);
            Info->CreationTime.QuadPart = Fcb->Node.ctime;
            Info->LastAccessTime.QuadPart = Fcb->Node.atime;
            Info->LastWriteTime.QuadPart = Info->ChangeTime.QuadPart = Fcb->Node.mtime;
            if (!IS_DIR(Fcb))
            {
                Info->AllocationSize = Fcb->Header.AllocationSize;
                Info->EndOfFile = Fcb->Header.FileSize;
            }
            Info->FileAttributes = ExNtAttributes(&Fcb->Node);
            break;
        }
        case FileAttributeTagInformation:
            NEED(FILE_ATTRIBUTE_TAG_INFORMATION);
            ((PFILE_ATTRIBUTE_TAG_INFORMATION)Buffer)->FileAttributes = ExNtAttributes(&Fcb->Node);
            break;
        case FileStreamInformation:
        {
            static const WCHAR Main[] = L"::$DATA";
            PFILE_STREAM_INFORMATION Info = Buffer;
            ULONG Size = FIELD_OFFSET(FILE_STREAM_INFORMATION, StreamName) + sizeof(Main) - sizeof(WCHAR);
            if (IS_DIR(Fcb)) break;
            if (Length < Size)
            {
                Status = STATUS_BUFFER_OVERFLOW;
                break;
            }
            Info->NextEntryOffset = 0;
            Info->StreamNameLength = sizeof(Main) - sizeof(WCHAR);
            Info->StreamSize = Fcb->Header.FileSize;
            Info->StreamAllocationSize = Fcb->Header.AllocationSize;
            RtlCopyMemory(Info->StreamName, Main, Info->StreamNameLength);
            Used = Size;
            break;
        }
        case FileAllInformation:
        {
            PFILE_ALL_INFORMATION Info = Buffer;
            ULONG Name = 0;
            NEED(FILE_ALL_INFORMATION);
            /* the kernel fills in access, mode and alignment */
            ExFillBasic(Fcb, &Info->BasicInformation);
            ExFillStandard(Fcb, &Info->StandardInformation);
            Info->InternalInformation.IndexNumber.QuadPart = ExFileId(Fcb);
            Info->PositionInformation.CurrentByteOffset = FileObject->CurrentByteOffset;
            Status = ExFillName(Fcb, &Info->NameInformation, Length - FIELD_OFFSET(FILE_ALL_INFORMATION, NameInformation), &Name);
            Used = FIELD_OFFSET(FILE_ALL_INFORMATION, NameInformation) + Name;
            break;
        }
        default:
            Status = STATUS_INVALID_PARAMETER;
    }
#undef NEED
    UNLOCK(Fcb->Main);
    if (Names) UNLOCK(Vcb->Lock);
    Irp->IoStatus.Information = NT_ERROR(Status) ? 0 : Used;
    return Status;
}

static NTSTATUS
ExSetBasic(PVCB Vcb, PFCB Fcb, PCCB Ccb, PFILE_BASIC_INFORMATION Info)
{
    ULONG Filter = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Info->FileAttributes)
    {
        if (IS_DIR(Fcb) && (Info->FileAttributes & FILE_ATTRIBUTE_TEMPORARY)) return STATUS_INVALID_PARAMETER;
        if (!IS_DIR(Fcb) && (Info->FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return STATUS_INVALID_PARAMETER;
    }
    if (!Fcb->Parent) return STATUS_SUCCESS;
    LOCK_EX(Vcb->Core);
    Status = ExStatus(Vcb, exfat_begin(&Vcb->Vol));
    if (NT_SUCCESS(Status))
    {
        ExUpdateTimeZone(Vcb);
        if (Info->FileAttributes)
        {
            Fcb->Node.attr = (u16)(Info->FileAttributes & (EXATTR_READONLY | EXATTR_HIDDEN | EXATTR_SYSTEM | EXATTR_ARCHIVE)) |
                             (Fcb->Node.attr & EXATTR_DIR);
            Filter |= FILE_NOTIFY_CHANGE_ATTRIBUTES;
        }
        /* -1 means "don't touch it for as long as this handle is open" */
        if (Info->CreationTime.QuadPart > 0) Fcb->Node.ctime = Info->CreationTime.QuadPart, Filter |= FILE_NOTIFY_CHANGE_CREATION;
        if (Info->LastAccessTime.QuadPart > 0) Fcb->Node.atime = Info->LastAccessTime.QuadPart, Filter |= FILE_NOTIFY_CHANGE_LAST_ACCESS;
        if (Info->LastWriteTime.QuadPart > 0) Fcb->Node.mtime = Info->LastWriteTime.QuadPart, Filter |= FILE_NOTIFY_CHANGE_LAST_WRITE;
        if (Info->LastWriteTime.QuadPart) Ccb->UserTimeM = TRUE;
        exfat_touch(&Fcb->Node);
    }
    UNLOCK(Vcb->Core);
    if (Filter)
    {
        ExArmTimer(Vcb);
        ExNotify(Fcb, Filter, FILE_ACTION_MODIFIED);
    }
    return Status;
}

static BOOLEAN
ExBusyBelow(PFCB Dir)
{
    PLIST_ENTRY e;
    for (e = Dir->Children.Flink; e != &Dir->Children; e = e->Flink)
    {
        PFCB Fcb = CONTAINING_RECORD(e, FCB, Link);
        if (Fcb->Handles || ExBusyBelow(Fcb)) return TRUE;
    }
    return FALSE;
}

static NTSTATUS
ExSetDisposition(PVCB Vcb, PFCB Fcb, BOOLEAN Delete)
{
    int err;

    if (!Delete)
    {
        Fcb->DeletePending = FALSE;
        return STATUS_SUCCESS;
    }
    if (Vcb->Vol.readonly) return STATUS_MEDIA_WRITE_PROTECTED;
    if (!Fcb->Parent || (Fcb->Node.attr & EXATTR_READONLY)) return STATUS_CANNOT_DELETE;
    if (IS_DIR(Fcb))
    {
        LOCK_EX(Vcb->Core);
        err = exfat_dir_empty(&Fcb->Node);
        UNLOCK(Vcb->Core);
        if (err) return ExStatus(Vcb, err);
    }
    else if (!MmFlushImageSection(&Fcb->Sop, MmFlushForDelete)) return STATUS_CANNOT_DELETE;
    Fcb->DeletePending = TRUE;
    return STATUS_SUCCESS;
}

/* Vcb->Lock is held exclusive */
static NTSTATUS
ExRename(PVCB Vcb, PIO_STACK_LOCATION Stack, PFCB Fcb, PFILE_RENAME_INFORMATION Info)
{
    PFILE_OBJECT Target = Stack->Parameters.SetFile.FileObject;
    PFCB Dir = Fcb->Parent, Old = Fcb->Parent, Over = NULL, f;
    UNICODE_STRING Name;
    EXINFO *Found = NULL;
    BOOLEAN Replace = Stack->Parameters.SetFile.ReplaceIfExists, IsDir = IS_DIR(Fcb), SameDir;
    ULONG Filter = IsDir ? FILE_NOTIFY_CHANGE_DIR_NAME : FILE_NOTIFY_CHANGE_FILE_NAME, Chars;
    NTSTATUS Status;
    int err;

    if (Vcb->Vol.readonly) return STATUS_MEDIA_WRITE_PROTECTED;
    if (!Fcb->Parent) return STATUS_INVALID_PARAMETER;
    if (Fcb->Node.deleted || Fcb->DeletePending) return STATUS_DELETE_PENDING;
    if (Target)
    {
        Dir = Target->FsContext;
        Name = Target->FileName;
        if (!Dir || Dir->Vcb != Vcb || !IS_DIR(Dir)) return STATUS_NOT_SAME_DEVICE;
    }
    else
    {
        Name.Buffer = Info->FileName;
        Name.Length = Name.MaximumLength = (USHORT)Info->FileNameLength;
        while (Name.Length)
        {
            /* only the last part counts */
            ULONG i, n = Name.Length / sizeof(WCHAR);
            for (i = n; i > 0 && Name.Buffer[i - 1] != L'\\'; i--);
            Name.Buffer += i;
            Name.Length -= (USHORT)(i * sizeof(WCHAR));
            break;
        }
    }
    Chars = Name.Length / sizeof(WCHAR);
    if (!exfat_name_ok((const u16 *)Name.Buffer, Chars)) return STATUS_OBJECT_NAME_INVALID;
    if (Dir->DeletePending) return STATUS_DELETE_PENDING;
    if (IsDir)
    {
        for (f = Dir; f; f = f->Parent) if (f == Fcb) return STATUS_INVALID_PARAMETER;
        if (ExBusyBelow(Fcb)) return STATUS_ACCESS_DENIED;
    }

    Found = ExAllocatePoolWithTag(PagedPool, sizeof(EXINFO), EX_TAG);
    if (!Found) return STATUS_INSUFFICIENT_RESOURCES;
    LOCK_EX(Vcb->Core);
    err = exfat_find(&Dir->Node, (const u16 *)Name.Buffer, Chars, Found);
    UNLOCK(Vcb->Core);
    if (err && err != EX_NOTFOUND)
    {
        Status = ExStatus(Vcb, err);
        goto Out;
    }
    if (!err && !(Dir == Old && Found->entry == Fcb->Node.entry))
    {
        if (!Replace)
        {
            Status = STATUS_OBJECT_NAME_COLLISION;
            goto Out;
        }
        if (IsDir || (Found->attr & (EXATTR_DIR | EXATTR_READONLY)))
        {
            Status = STATUS_ACCESS_DENIED;
            goto Out;
        }
        Over = ExFindChild(Dir, Found->entry);
        if (!Over) Over = ExNewChild(Dir, Found);
        if (!Over)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Out;
        }
        Over->Refs++;
        if (Over->Handles || !MmFlushImageSection(&Over->Sop, MmFlushForDelete))
        {
            Status = STATUS_ACCESS_DENIED;
            goto Out;
        }
        LOCK_EX(Over->Main);
        LOCK_EX(Over->Paging);
    }

    /* Programs save by writing a new file and renaming it over the old one: contents first. */
    LOCK_EX(Fcb->Main);
    if (!IsDir) ExFlushFile(Vcb, Fcb);
    SameDir = Dir == Old;
    ExNotify(Fcb, Filter, SameDir ? FILE_ACTION_RENAMED_OLD_NAME : FILE_ACTION_REMOVED);
    LOCK_EX(Vcb->Core);
    ExUpdateTimeZone(Vcb);
    err = exfat_rename(&Fcb->Node, &Dir->Node, (const u16 *)Name.Buffer, Chars, Over ? &Over->Node : NULL);
    if (Dir->Parent)
    {
        Dir->Node.mtime = os_time();
        exfat_touch(&Dir->Node);
    }
    if (!SameDir && Old->Parent)
    {
        Old->Node.mtime = os_time();
        exfat_touch(&Old->Node);
    }
    UNLOCK(Vcb->Core);
    if (Over)
    {
        if (Over->Node.deleted)
        {
            Over->Header.FileSize.QuadPart = Over->Header.ValidDataLength.QuadPart = Over->Header.AllocationSize.QuadPart = 0;
            Over->DeletePending = TRUE;
        }
        UNLOCK(Over->Paging);
        UNLOCK(Over->Main);
    }
    if (Fcb->Node.parent == &Dir->Node && !SameDir)
    {
        RemoveEntryList(&Fcb->Link);
        InsertTailList(&Dir->Children, &Fcb->Link);
        Dir->Refs++;
        Fcb->Parent = Dir;
        ExDerefFcb(Old);
    }
    Status = ExStatus(Vcb, err);
    if (!err)
    {
        ExSetFcbName(Fcb, Name.Buffer, Chars);
        ExNotify(Fcb, Filter, SameDir ? FILE_ACTION_RENAMED_NEW_NAME : FILE_ACTION_ADDED);
    }
    UNLOCK(Fcb->Main);
    ExArmTimer(Vcb);
Out:
    if (Over) ExDerefFcb(Over);
    ExFreePoolWithTag(Found, EX_TAG);
    return Status;
}

NTSTATUS
ExSetInfo(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT FileObject = Stack->FileObject;
    PFCB Fcb = FileObject->FsContext;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG Length = Stack->Parameters.SetFile.Length;
    FILE_INFORMATION_CLASS Class = Stack->Parameters.SetFile.FileInformationClass;
    BOOLEAN VcbLock;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Fcb || Fcb == &Vcb->VolumeFcb) return STATUS_INVALID_PARAMETER;
    if (Class == FilePositionInformation)
    {
        if (Length < sizeof(FILE_POSITION_INFORMATION)) return STATUS_INFO_LENGTH_MISMATCH;
        FileObject->CurrentByteOffset = ((PFILE_POSITION_INFORMATION)Buffer)->CurrentByteOffset;
        return STATUS_SUCCESS;
    }
    if (Vcb->Gone) return STATUS_NO_SUCH_DEVICE;
    if (Vcb->Dismounted) return STATUS_VOLUME_DISMOUNTED;
    /* The lazy writer tells how far it got. We know that already. */
    if (Class == FileEndOfFileInformation && Stack->Parameters.SetFile.AdvanceOnly) return STATUS_SUCCESS;

    VcbLock = Class == FileRenameInformation || Class == FileDispositionInformation || Class == FileBasicInformation;
    if (VcbLock) LOCK_EX(Vcb->Lock);
    switch (Class)
    {
        case FileBasicInformation:
            if (Length < sizeof(FILE_BASIC_INFORMATION)) Status = STATUS_INFO_LENGTH_MISMATCH;
            else Status = ExSetBasic(Vcb, Fcb, FileObject->FsContext2, Buffer);
            break;
        case FileDispositionInformation:
            if (Length < sizeof(FILE_DISPOSITION_INFORMATION)) Status = STATUS_INFO_LENGTH_MISMATCH;
            else Status = ExSetDisposition(Vcb, Fcb, ((PFILE_DISPOSITION_INFORMATION)Buffer)->DeleteFile);
            break;
        case FileRenameInformation:
            if (Length < FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName)) Status = STATUS_INFO_LENGTH_MISMATCH;
            else Status = ExRename(Vcb, Stack, Fcb, Buffer);
            break;
        case FileEndOfFileInformation:
        case FileAllocationInformation:
        {
            LONGLONG Size;
            if (Length < sizeof(LARGE_INTEGER))
            {
                Status = STATUS_INFO_LENGTH_MISMATCH;
                break;
            }
            Size = ((PLARGE_INTEGER)Buffer)->QuadPart;
            if (IS_DIR(Fcb)) Status = STATUS_INVALID_DEVICE_REQUEST;
            else if (Size < 0) Status = STATUS_INVALID_PARAMETER;
            else
            {
                LOCK_EX(Fcb->Main);
                if (Class == FileEndOfFileInformation) Status = ExSetSize(Fcb, FileObject, Size);
                else
                {
                    if (Size < Fcb->Header.FileSize.QuadPart) Status = ExSetSize(Fcb, FileObject, Size);
                    if (NT_SUCCESS(Status)) Status = ExSetAllocation(Fcb, Size);
                }
                if (NT_SUCCESS(Status)) FileObject->Flags |= FO_FILE_MODIFIED | FO_FILE_SIZE_CHANGED;
                UNLOCK(Fcb->Main);
            }
            break;
        }
        case FileValidDataLengthInformation:
            /* would show leftovers of deleted files */
            Status = STATUS_NOT_SUPPORTED;
            break;
        default:
            Status = STATUS_INVALID_PARAMETER;
    }
    if (VcbLock) UNLOCK(Vcb->Lock);
    return Status;
}
