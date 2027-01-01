/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Listing directories and telling programs about changes in them
 */

#include "exfat.h"
#define NDEBUG
#include <debug.h>

static ULONG
ExHeadSize(FILE_INFORMATION_CLASS Class)
{
    switch (Class)
    {
        case FileDirectoryInformation:       return FIELD_OFFSET(FILE_DIRECTORY_INFORMATION, FileName);
        case FileFullDirectoryInformation:   return FIELD_OFFSET(FILE_FULL_DIR_INFORMATION, FileName);
        case FileBothDirectoryInformation:   return FIELD_OFFSET(FILE_BOTH_DIR_INFORMATION, FileName);
        case FileNamesInformation:           return FIELD_OFFSET(FILE_NAMES_INFORMATION, FileName);
        case FileIdBothDirectoryInformation: return FIELD_OFFSET(FILE_ID_BOTH_DIR_INFORMATION, FileName);
        case FileIdFullDirectoryInformation: return FIELD_OFFSET(FILE_ID_FULL_DIR_INFORMATION, FileName);
        default:                             return 0;
    }
}

/* All classes but "names" begin like FILE_DIRECTORY_INFORMATION */
static VOID
ExFillEntry(PVCB Vcb, FILE_INFORMATION_CLASS Class, PVOID Out, const EXINFO *Info, ULONG Index, LONGLONG Id)
{
    PFILE_DIRECTORY_INFORMATION d = Out;
    ULONG Name = Info->name_len * sizeof(WCHAR);

    RtlZeroMemory(Out, ExHeadSize(Class));
    if (Class == FileNamesInformation)
    {
        ((PFILE_NAMES_INFORMATION)Out)->FileNameLength = Name;
        ((PFILE_NAMES_INFORMATION)Out)->FileIndex = Index;
        return;
    }
    d->FileIndex = Index;
    d->CreationTime.QuadPart = Info->ctime;
    d->LastAccessTime.QuadPart = Info->atime;
    d->LastWriteTime.QuadPart = d->ChangeTime.QuadPart = Info->mtime;
    d->FileAttributes = (Info->attr & EXATTR_MASK) ? (Info->attr & EXATTR_MASK) : FILE_ATTRIBUTE_NORMAL;
    if (!(Info->attr & EXATTR_DIR))
    {
        d->EndOfFile.QuadPart = Info->size;
        d->AllocationSize.QuadPart = (Info->size + Vcb->Vol.csize - 1) & ~(LONGLONG)(Vcb->Vol.csize - 1);
    }
    d->FileNameLength = Name;
    if (Class == FileIdBothDirectoryInformation) ((PFILE_ID_BOTH_DIR_INFORMATION)Out)->FileId.QuadPart = Id;
    if (Class == FileIdFullDirectoryInformation) ((PFILE_ID_FULL_DIR_INFORMATION)Out)->FileId.QuadPart = Id;
}

static NTSTATUS
ExQueryDirectory(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PFCB Dir = Stack->FileObject->FsContext;
    PCCB Ccb = Stack->FileObject->FsContext2;
    ULONG Length = Stack->Parameters.QueryDirectory.Length, Used = 0, Last = 0, Head;
    FILE_INFORMATION_CLASS Class = Stack->Parameters.QueryDirectory.FileInformationClass;
    PUNICODE_STRING Pattern = (PUNICODE_STRING)Stack->Parameters.QueryDirectory.FileName;
    BOOLEAN First = FALSE, Any = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;
    EXINFO *Info;
    PUCHAR Buffer;
    int err;

    if (!Dir || !IS_DIR(Dir) || Dir == &Vcb->VolumeFcb) return STATUS_INVALID_PARAMETER;
    Head = ExHeadSize(Class);
    if (!Head) return STATUS_INVALID_INFO_CLASS;
    if (Length < Head + sizeof(WCHAR)) return STATUS_INFO_LENGTH_MISMATCH;
    Status = ExLockIrpBuffer(Irp, Length, IoWriteAccess);
    if (!NT_SUCCESS(Status)) return Status;
    Buffer = ExIrpBuffer(Irp);
    Info = ExAllocatePoolWithTag(PagedPool, sizeof(EXINFO), EX_TAG);
    if (!Buffer || !Info)
    {
        if (Info) ExFreePoolWithTag(Info, EX_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    LOCK_SH(Vcb->Lock);
    LOCK_EX(Dir->Main);
    if (Dir->Node.deleted)
    {
        Status = STATUS_DELETE_PENDING;
        goto Out;
    }
    if (!Ccb->PatternSet)
    {
        First = TRUE;
        Ccb->PatternSet = TRUE;
        Ccb->MatchAll = !Pattern || !Pattern->Length || (Pattern->Length == 2 && Pattern->Buffer[0] == L'*');
        if (!Ccb->MatchAll)
        {
            Ccb->Pattern.Buffer = ExAllocatePoolWithTag(PagedPool, Pattern->Length, EX_TAG);
            if (!Ccb->Pattern.Buffer)
            {
                Ccb->PatternSet = FALSE;
                Status = STATUS_INSUFFICIENT_RESOURCES;
                goto Out;
            }
            Ccb->Pattern.Length = Ccb->Pattern.MaximumLength = Pattern->Length;
            RtlUpcaseUnicodeString(&Ccb->Pattern, Pattern, FALSE);
        }
    }
    if (Stack->Flags & SL_RESTART_SCAN) Ccb->Index = 0;
    if (Stack->Flags & SL_INDEX_SPECIFIED) Ccb->Index = Stack->Parameters.QueryDirectory.FileIndex + 1;

    LOCK_EX(Vcb->Core);
    /* the listing shows what the open files look like right now */
    while (Vcb->Vol.dirty_nodes && !node_write_entry(Vcb->Vol.dirty_nodes));
    for (;;)
    {
        ULONG Index = Ccb->Index, Next, Name, Start;
        UNICODE_STRING Str;

        if (Index < 2)
        {
            EXNODE *n = Index && Dir->Parent ? &Dir->Parent->Node : &Dir->Node;
            Next = Index + 1;
            if (!Dir->Parent)
            {
                Ccb->Index = Next;
                continue;
            }
            RtlZeroMemory(Info, FIELD_OFFSET(EXINFO, name));
            Info->attr = EXATTR_DIR;
            Info->ctime = n->ctime;
            Info->mtime = n->mtime;
            Info->atime = n->atime;
            Info->name_len = (u8)(Index + 1);
            Info->name[0] = Info->name[1] = '.';
            err = 0;
        }
        else
        {
            u32 e = Index - 2;
            err = exfat_next(&Dir->Node, &e, Info);
            Next = e + 2;
            Index = Info->entry + 2;
        }
        if (err == EX_END) break;
        if (err)
        {
            Status = ExStatus(Vcb, err);
            break;
        }
        Str.Buffer = (PWCH)Info->name;
        Str.Length = Str.MaximumLength = Name = Info->name_len * sizeof(WCHAR);
        if (!Ccb->MatchAll && !FsRtlIsNameInExpression(&Ccb->Pattern, &Str, TRUE, NULL))
        {
            Ccb->Index = Next;
            continue;
        }
        Start = (Used + 7) & ~7u;
        if (Start + Head + Name > Length)
        {
            if (!Any)
            {
                /* not even one fits: give as much of it as possible */
                ULONG Room = (Length - Head) & ~1u;
                ExFillEntry(Vcb, Class, Buffer, Info, Index, ((LONGLONG)Dir->Node.first << 32) | Info->entry);
                RtlCopyMemory(Buffer + Head, Info->name, min(Room, Name));
                Used = Head + min(Room, Name);
                Status = STATUS_BUFFER_OVERFLOW;
            }
            break;
        }
        ExFillEntry(Vcb, Class, Buffer + Start, Info, Index, ((LONGLONG)Dir->Node.first << 32) | Info->entry);
        RtlCopyMemory(Buffer + Start + Head, Info->name, Name);
        if (Any) *(PULONG)(Buffer + Last) = Start - Last;
        Last = Start;
        Used = Start + Head + Name;
        Any = TRUE;
        Ccb->Index = Next;
        if (Stack->Flags & SL_RETURN_SINGLE_ENTRY) break;
    }
    UNLOCK(Vcb->Core);
    if (!Any && NT_SUCCESS(Status)) Status = First ? STATUS_NO_SUCH_FILE : STATUS_NO_MORE_FILES;
    if (Any) Status = STATUS_SUCCESS;
Out:
    UNLOCK(Dir->Main);
    UNLOCK(Vcb->Lock);
    ExFreePoolWithTag(Info, EX_TAG);
    Irp->IoStatus.Information = NT_ERROR(Status) || Status == STATUS_NO_MORE_FILES ? 0 : Used;
    return Status;
}

NTSTATUS
ExDirControl(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack, PBOOLEAN Completed)
{
    PFCB Dir = Stack->FileObject->FsContext;
    PCCB Ccb = Stack->FileObject->FsContext2;
    UNICODE_STRING Path;
    NTSTATUS Status;

    if (Vcb->Gone) return STATUS_NO_SUCH_DEVICE;
    if (Vcb->Dismounted) return STATUS_VOLUME_DISMOUNTED;
    if (Stack->MinorFunction == IRP_MN_QUERY_DIRECTORY) return ExQueryDirectory(Vcb, Irp, Stack);
    if (Stack->MinorFunction != IRP_MN_NOTIFY_CHANGE_DIRECTORY) return STATUS_INVALID_DEVICE_REQUEST;

    if (!Dir || Dir == &Vcb->VolumeFcb || !IS_DIR(Dir)) return STATUS_INVALID_PARAMETER;
    LOCK_EX(Vcb->Lock);
    if (Ccb->CleanedUp || Dir->DeletePending) Status = STATUS_DELETE_PENDING;
    else if (NT_SUCCESS(Status = ExBuildPath(Dir, &Path)))
    {
        /* FsRtl remembers the pointer, so the name has to live as long as the handle */
        if (Ccb->NotifyPath.Buffer) ExFreePoolWithTag(Path.Buffer, EX_TAG);
        else Ccb->NotifyPath = Path;
        FsRtlNotifyFullChangeDirectory(Vcb->NotifySync, &Vcb->NotifyList, Ccb, (PSTRING)&Ccb->NotifyPath,
                                       !!(Stack->Flags & SL_WATCH_TREE), FALSE, Stack->Parameters.NotifyDirectory.CompletionFilter,
                                       Irp, NULL, NULL);
        *Completed = TRUE;
        Status = STATUS_PENDING;
    }
    UNLOCK(Vcb->Lock);
    return Status;
}
