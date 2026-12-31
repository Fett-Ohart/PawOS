/*
 * PROJECT:     PawOS network files driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lists, properties, names and permissions
 *
 * SMB 2 uses Windows' own structures and numbers for nearly all of this, so
 * most of it is passed on as it is.
 */
#include "driver.h"

#define NDEBUG
#include <debug.h>

#define TYPE_FILE       1
#define TYPE_VOLUME     2
#define TYPE_SECURITY   3
#define MAX_INFO        65536

NTSTATUS
RdrQueryServer(
    _In_ PRDR_CCB Ccb,
    _In_ ULONG Type,
    _In_ ULONG Class,
    _In_ ULONG Extra,
    _Out_ PVOID Buffer,             /* resident */
    _In_ ULONG Length,
    _Out_ PULONG Done)
{
    RDR_REQUEST Request = { 0 };
    RDR_REPLY Reply;
    NTSTATUS Status;

    Request.Op = RdrQuery;
    Request.Handle = Ccb->Handle;
    Request.Length = min(Length, MAX_INFO);
    Request.Arg[0] = Type;
    Request.Arg[1] = Class;
    Request.Arg[2] = Extra;
    Status = RdrCall(&Request, NULL, Buffer, &Reply);
    *Done = Reply.Done;
    return Status;
}

static NTSTATUS
SetServer(
    _In_ PRDR_CCB Ccb,
    _In_ ULONG Type,
    _In_ ULONG Class,
    _In_ ULONG Extra,
    _In_ PVOID Buffer,
    _In_ ULONG Length)
{
    RDR_REQUEST Request = { 0 };
    RDR_REPLY Reply;

    if (Length > MAX_INFO)
        return STATUS_INVALID_PARAMETER;
    Request.Op = RdrSet;
    Request.Handle = Ccb->Handle;
    Request.Length = Length;
    Request.Arg[0] = Type;
    Request.Arg[1] = Class;
    Request.Arg[2] = Extra;
    return RdrCall(&Request, NULL, Buffer, &Reply);
}

/* \server\share\path */
static NTSTATUS
PutName(
    _In_ PRDR_FCB Fcb,
    _Out_ PFILE_NAME_INFORMATION Info,
    _In_ ULONG Room,
    _Out_ PULONG Used)
{
    ULONG Header = FIELD_OFFSET(FILE_NAME_INFORMATION, FileName), Part, Full;

    if (Room < Header)
        return STATUS_INFO_LENGTH_MISMATCH;
    /* The share itself ends with a backslash like any other root: that's how
     * GetVolumeInformation tells */
    Full = Fcb->Name.Length;
    if (Full <= Fcb->ShareLength)
        Full += sizeof(WCHAR);
    Info->FileNameLength = Full;
    Part = min(Fcb->Name.Length, Room - Header);
    RtlCopyMemory(Info->FileName, Fcb->Name.Buffer, Part);
    if (Full > Fcb->Name.Length && Room - Header >= Full)
    {
        Info->FileName[Part / sizeof(WCHAR)] = L'\\';
        Part = Full;
    }
    *Used = Header + Part;
    return Part < Full ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

NTSTATUS
RdrQueryInfo(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT File = Stack->FileObject;
    PRDR_CCB Ccb = File->FsContext2;
    PRDR_FCB Fcb = Ccb->Fcb;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG Length = Stack->Parameters.QueryFile.Length, Done = 0;
    FILE_INFORMATION_CLASS Class =
        Stack->Parameters.QueryFile.FileInformationClass;
    NTSTATUS Status;

    if (Class == FileNameInformation)
    {
        Status = PutName(Fcb, Buffer, Length, &Done);
        Irp->IoStatus.Information = Done;
        return Status;
    }
    if (Ccb->TargetOnly)
        return STATUS_INVALID_DEVICE_REQUEST;

    switch (Class)
    {
        case FilePositionInformation:
            if (Length < sizeof(FILE_POSITION_INFORMATION))
                return STATUS_BUFFER_TOO_SMALL;
            ((PFILE_POSITION_INFORMATION)Buffer)->CurrentByteOffset =
                File->CurrentByteOffset;
            Irp->IoStatus.Information = sizeof(FILE_POSITION_INFORMATION);
            return STATUS_SUCCESS;

        case FileAllInformation:
        {
            PFILE_ALL_INFORMATION All = Buffer;
            ULONG Fixed = FIELD_OFFSET(FILE_ALL_INFORMATION, NameInformation);

            if (Length < sizeof(*All))
                return STATUS_INFO_LENGTH_MISMATCH;
            RtlZeroMemory(All, sizeof(*All));
            Status = RdrQueryServer(Ccb, TYPE_FILE, FileBasicInformation, 0,
                                    &All->BasicInformation,
                                    sizeof(All->BasicInformation), &Done);
            if (NT_SUCCESS(Status))
                Status = RdrQueryServer(Ccb, TYPE_FILE, FileStandardInformation,
                                        0, &All->StandardInformation,
                                        sizeof(All->StandardInformation),
                                        &Done);
            if (NT_SUCCESS(Status))
                Status = RdrQueryServer(Ccb, TYPE_FILE, FileInternalInformation,
                                        0, &All->InternalInformation,
                                        sizeof(All->InternalInformation),
                                        &Done);
            if (!NT_SUCCESS(Status))
                return Status;
            All->PositionInformation.CurrentByteOffset =
                File->CurrentByteOffset;
            Status = PutName(Fcb, &All->NameInformation, Length - Fixed, &Done);
            Irp->IoStatus.Information = Fixed + Done;
            return Status;
        }

        case FileBasicInformation:
        case FileStandardInformation:
        case FileInternalInformation:
        case FileEaInformation:
        case FileAlternateNameInformation:
        case FileStreamInformation:
        case FileCompressionInformation:
        case FileNetworkOpenInformation:
        case FileAttributeTagInformation:
            break;

        default:
            return STATUS_INVALID_PARAMETER;
    }

    Status = RdrQueryServer(Ccb, TYPE_FILE, Class, 0, Buffer, Length, &Done);
    Irp->IoStatus.Information = Done;
    if (NT_SUCCESS(Status) && Class == FileStandardInformation &&
        Done >= FIELD_OFFSET(FILE_STANDARD_INFORMATION, NumberOfLinks) &&
        !Fcb->IsDirectory)
    {
        PFILE_STANDARD_INFORMATION Info = Buffer;
        Fcb->Header.AllocationSize = Info->AllocationSize;
        Fcb->Header.FileSize = Info->EndOfFile;
        Fcb->Header.ValidDataLength = Info->EndOfFile;
    }
    return Status;
}

/* ---- changing ---- */

static NTSTATUS
Rename(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack,
    _In_ PRDR_CCB Ccb)
{
    PFILE_RENAME_INFORMATION Info = Irp->AssociatedIrp.SystemBuffer;
    PFILE_OBJECT Target = Stack->Parameters.SetFile.FileObject;
    PRDR_FCB Fcb = Ccb->Fcb;
    UNICODE_STRING New, Path, Old;
    RDR_REQUEST Request = { 0 };
    ULONG Prefix, i, Filter;
    RDR_REPLY Reply;
    NTSTATUS Status;

    if (Fcb->Name.Length <= Fcb->ShareLength)
        return STATUS_ACCESS_DENIED;        /* the share itself */
    New.Buffer = ExAllocatePoolWithTag(NonPagedPool, 0xFFFE, TAG_RDR);
    if (!New.Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    New.Length = 0;
    New.MaximumLength = 0xFFFE;

    if (Target && Target->FsContext)
    {
        PRDR_FCB Other = ((PRDR_CCB)Target->FsContext2)->Fcb;
        UNICODE_STRING A = Fcb->Name, B = Other->Name;

        A.Length = (USHORT)Fcb->ShareLength;
        B.Length = (USHORT)Other->ShareLength;
        if (!RtlEqualUnicodeString(&A, &B, TRUE))
        {
            Status = STATUS_NOT_SAME_DEVICE;    /* copy it instead */
            goto Out;
        }
        RtlCopyUnicodeString(&New, &Other->Name);
        /* c.txt to C.TXT: both lead to the same FCB, with the old letters.
         * What the caller wrote counts. */
        for (i = Info->FileNameLength / sizeof(WCHAR), Prefix = 0;
             i > 0 && Info->FileName[i - 1] != L'\\'; i--)
            Prefix += sizeof(WCHAR);
        if (Prefix && Prefix <= New.Length &&
            New.Buffer[(New.Length - Prefix) / sizeof(WCHAR) - 1] == L'\\')
            RtlCopyMemory((PUCHAR)New.Buffer + New.Length - Prefix,
                          &Info->FileName[i], Prefix);
    }
    else
    {
        /* Only a new name, in the same folder */
        for (Prefix = Fcb->Name.Length / sizeof(WCHAR); Prefix > 0; Prefix--)
        {
            if (Fcb->Name.Buffer[Prefix - 1] == L'\\')
                break;
        }
        for (i = 0; i < Info->FileNameLength / sizeof(WCHAR); i++)
        {
            if (Info->FileName[i] == L'\\')
            {
                Status = STATUS_OBJECT_NAME_INVALID;
                goto Out;
            }
        }
        if (Info->FileNameLength == 0 ||
            Info->FileNameLength + Prefix * sizeof(WCHAR) > 0xFFF0)
        {
            Status = STATUS_OBJECT_NAME_INVALID;
            goto Out;
        }
        New.Length = (USHORT)(Prefix * sizeof(WCHAR));
        RtlCopyMemory(New.Buffer, Fcb->Name.Buffer, New.Length);
        RtlCopyMemory(New.Buffer + Prefix, Info->FileName,
                      Info->FileNameLength);
        New.Length += (USHORT)Info->FileNameLength;
    }
    if (New.Length <= Fcb->ShareLength + sizeof(WCHAR))
    {
        Status = STATUS_OBJECT_NAME_INVALID;
        goto Out;
    }

    Path.Buffer = New.Buffer + Fcb->ShareLength / sizeof(WCHAR) + 1;
    Path.Length = New.Length - (USHORT)Fcb->ShareLength - sizeof(WCHAR);
    Path.MaximumLength = Path.Length;
    Request.Op = RdrRename;
    Request.Handle = Ccb->Handle;
    Request.Arg[0] = !!Info->ReplaceIfExists;
    Status = RdrCall(&Request, &Path, NULL, &Reply);
    if (!NT_SUCCESS(Status))
        goto Out;

    Filter = Fcb->IsDirectory ? FILE_NOTIFY_CHANGE_DIR_NAME
                              : FILE_NOTIFY_CHANGE_FILE_NAME;
    Old = Fcb->Name;
    RdrNotify(&Old, Filter, FILE_ACTION_RENAMED_OLD_NAME);
    RdrNotify(&New, Filter, FILE_ACTION_RENAMED_NEW_NAME);
    RdrSetFcbName(Fcb, &New);
Out:
    ExFreePoolWithTag(New.Buffer, TAG_RDR);
    return Status;
}

NTSTATUS
RdrSetInfo(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT File = Stack->FileObject;
    PRDR_CCB Ccb = File->FsContext2;
    PRDR_FCB Fcb = Ccb->Fcb;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG Length = Stack->Parameters.SetFile.Length;
    FILE_INFORMATION_CLASS Class =
        Stack->Parameters.SetFile.FileInformationClass;
    NTSTATUS Status;

    switch (Class)
    {
        case FilePositionInformation:
            File->CurrentByteOffset =
                ((PFILE_POSITION_INFORMATION)Buffer)->CurrentByteOffset;
            return STATUS_SUCCESS;

        case FileRenameInformation:
            return Rename(Irp, Stack, Ccb);

        case FileBasicInformation:
            Status = SetServer(Ccb, TYPE_FILE, Class, 0, Buffer,
                               sizeof(FILE_BASIC_INFORMATION));
            if (NT_SUCCESS(Status))
                RdrNotify(&Fcb->Name, FILE_NOTIFY_CHANGE_ATTRIBUTES |
                                      FILE_NOTIFY_CHANGE_LAST_WRITE,
                          FILE_ACTION_MODIFIED);
            return Status;

        case FileDispositionInformation:
        {
            BOOLEAN Delete =
                ((PFILE_DISPOSITION_INFORMATION)Buffer)->DeleteFile;

            if (Delete && Fcb->Name.Length <= Fcb->ShareLength)
                return STATUS_CANNOT_DELETE;
            if (Delete && Fcb->Sections.ImageSectionObject &&
                !MmFlushImageSection(&Fcb->Sections, MmFlushForDelete))
                return STATUS_CANNOT_DELETE;
            Status = SetServer(Ccb, TYPE_FILE, Class, 0, Buffer, 1);
            if (NT_SUCCESS(Status))
                Ccb->DeleteOnClose = Delete;
            return Status;
        }

        case FileEndOfFileInformation:
        case FileAllocationInformation:
        {
            LARGE_INTEGER New = *(PLARGE_INTEGER)Buffer;
            IO_STATUS_BLOCK Iosb;

            if (Fcb->IsDirectory)
                return STATUS_INVALID_PARAMETER;
            if (Stack->Parameters.SetFile.AdvanceOnly)
                return STATUS_SUCCESS;
            if (New.QuadPart < 0)
                return STATUS_INVALID_PARAMETER;
            if (New.QuadPart < Fcb->Header.FileSize.QuadPart &&
                Fcb->Sections.DataSectionObject)
            {
                if (!MmCanFileBeTruncated(&Fcb->Sections, &New))
                    return STATUS_USER_MAPPED_FILE;
                CcFlushCache(&Fcb->Sections, NULL, 0, &Iosb);
                CcPurgeCacheSection(&Fcb->Sections, NULL, 0, FALSE);
            }
            Status = SetServer(Ccb, TYPE_FILE, Class, 0, Buffer, 8);
            if (!NT_SUCCESS(Status))
                return Status;
            if (Class == FileEndOfFileInformation ||
                New.QuadPart < Fcb->Header.FileSize.QuadPart)
            {
                Fcb->Header.FileSize = New;
                Fcb->Header.ValidDataLength = New;
            }
            if (Class == FileAllocationInformation ||
                New.QuadPart > Fcb->Header.AllocationSize.QuadPart)
                Fcb->Header.AllocationSize = New;
            RdrNotify(&Fcb->Name, FILE_NOTIFY_CHANGE_SIZE,
                      FILE_ACTION_MODIFIED);
            return STATUS_SUCCESS;
        }

        case FileValidDataLengthInformation:
            return SetServer(Ccb, TYPE_FILE, Class, 0, Buffer, Length);

        case FileLinkInformation:
            return STATUS_NOT_SUPPORTED;

        default:
            return STATUS_INVALID_PARAMETER;
    }
}

NTSTATUS
RdrQueryVolume(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PRDR_CCB Ccb = Stack->FileObject->FsContext2;
    PRDR_FCB Fcb = Ccb->Fcb;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG Length = Stack->Parameters.QueryVolume.Length, Done = 0;
    NTSTATUS Status;

    switch (Stack->Parameters.QueryVolume.FsInformationClass)
    {
        case FileFsDeviceInformation:
        {
            PFILE_FS_DEVICE_INFORMATION Info = Buffer;
            if (Length < sizeof(*Info))
                return STATUS_BUFFER_TOO_SMALL;
            Info->DeviceType = FILE_DEVICE_DISK;
            Info->Characteristics = FILE_REMOTE_DEVICE | FILE_DEVICE_IS_MOUNTED;
            Irp->IoStatus.Information = sizeof(*Info);
            return STATUS_SUCCESS;
        }

        case FileFsVolumeInformation:
        {
            PFILE_FS_VOLUME_INFORMATION Info = Buffer;
            ULONG Header = FIELD_OFFSET(FILE_FS_VOLUME_INFORMATION,
                                        VolumeLabel), Start, Part;

            if (Length < Header)
                return STATUS_INFO_LENGTH_MISMATCH;
            Status = RdrQueryServer(Ccb, TYPE_VOLUME, FileFsVolumeInformation,
                                    0, Buffer, Length, &Done);
            if (NT_SUCCESS(Status) || Status == STATUS_BUFFER_OVERFLOW)
            {
                Irp->IoStatus.Information = Done;
                return Status;
            }
            /* It won't tell: the share's name does as well */
            RtlZeroMemory(Info, Header);
            for (Start = Fcb->ShareLength / sizeof(WCHAR); Start > 0; Start--)
            {
                if (Fcb->Name.Buffer[Start - 1] == L'\\')
                    break;
            }
            Info->VolumeLabelLength = Fcb->ShareLength - Start * sizeof(WCHAR);
            Part = min(Info->VolumeLabelLength, Length - Header);
            RtlCopyMemory(Info->VolumeLabel, Fcb->Name.Buffer + Start, Part);
            Irp->IoStatus.Information = Header + Part;
            return Part < Info->VolumeLabelLength ? STATUS_BUFFER_OVERFLOW
                                                  : STATUS_SUCCESS;
        }

        case FileFsSizeInformation:
        case FileFsFullSizeInformation:
        case FileFsAttributeInformation:
            Status = RdrQueryServer(Ccb, TYPE_VOLUME,
                                    Stack->Parameters.QueryVolume.
                                    FsInformationClass, 0, Buffer, Length,
                                    &Done);
            Irp->IoStatus.Information = Done;
            return Status;

        default:
            return STATUS_INVALID_PARAMETER;
    }
}

/* ---- who may do what ---- */

NTSTATUS
RdrQuerySecurity(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PRDR_CCB Ccb = Stack->FileObject->FsContext2;
    ULONG Length = Stack->Parameters.QuerySecurity.Length, Done;
    PVOID Copy;
    NTSTATUS Status;

    Copy = ExAllocatePoolWithTag(NonPagedPool, MAX_INFO, TAG_RDR);
    if (!Copy)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = RdrQueryServer(Ccb, TYPE_SECURITY, 0,
                            Stack->Parameters.QuerySecurity.SecurityInformation
                            & 0xFF, Copy, MAX_INFO, &Done);
    if (NT_SUCCESS(Status))
    {
        if (Done > Length)
        {
            Status = STATUS_BUFFER_OVERFLOW;
        }
        else
        {
            _SEH2_TRY
            {
                RtlCopyMemory(Irp->UserBuffer, Copy, Done);
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;
        }
        Irp->IoStatus.Information = Done;
    }
    ExFreePoolWithTag(Copy, TAG_RDR);
    return Status;
}

NTSTATUS
RdrSetSecurity(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PRDR_CCB Ccb = Stack->FileObject->FsContext2;
    PSECURITY_DESCRIPTOR Given =
        Stack->Parameters.SetSecurity.SecurityDescriptor, Copy;
    ULONG Length = 0;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Irp);
    Status = RtlAbsoluteToSelfRelativeSD(Given, NULL, &Length);
    if (Status == STATUS_BAD_DESCRIPTOR_FORMAT)     /* it is already */
        Length = RtlLengthSecurityDescriptor(Given);
    if (!Length || Length > MAX_INFO)
        return STATUS_INVALID_SECURITY_DESCR;
    Copy = ExAllocatePoolWithTag(NonPagedPool, Length, TAG_RDR);
    if (!Copy)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (Status == STATUS_BAD_DESCRIPTOR_FORMAT)
    {
        RtlCopyMemory(Copy, Given, Length);
        Status = STATUS_SUCCESS;
    }
    else
    {
        Status = RtlAbsoluteToSelfRelativeSD(Given, Copy, &Length);
    }
    if (NT_SUCCESS(Status))
        Status = SetServer(Ccb, TYPE_SECURITY, 0,
                           Stack->Parameters.SetSecurity.SecurityInformation &
                           0xFF, Copy, Length);
    ExFreePoolWithTag(Copy, TAG_RDR);
    return Status;
}

/* ---- lists ---- */

static NTSTATUS
QueryDirectory(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack,
    _In_ PRDR_CCB Ccb)
{
    PIO_STACK_LOCATION Ext = (PIO_STACK_LOCATION)Stack;
    PUNICODE_STRING Pattern =
        (PUNICODE_STRING)Ext->Parameters.QueryDirectory.FileName;
    ULONG Length = min(Ext->Parameters.QueryDirectory.Length, MAX_INFO);
    RDR_REQUEST Request = { 0 };
    BOOLEAN First = !Ccb->Listed;
    PVOID Copy, To;
    RDR_REPLY Reply;
    NTSTATUS Status;

    switch (Ext->Parameters.QueryDirectory.FileInformationClass)
    {
        case FileDirectoryInformation:
        case FileFullDirectoryInformation:
        case FileBothDirectoryInformation:
        case FileNamesInformation:
        case FileIdBothDirectoryInformation:
        case FileIdFullDirectoryInformation:
            break;
        default:
            return STATUS_INVALID_INFO_CLASS;
    }
    if (!Ccb->Fcb->IsDirectory)
        return STATUS_INVALID_PARAMETER;

    /* The first call decides what to look for, for good */
    if (First && Pattern && Pattern->Length && !Ccb->Pattern.Buffer)
    {
        Ccb->Pattern.Buffer = ExAllocatePoolWithTag(NonPagedPool,
                                                    Pattern->Length, TAG_RDR);
        if (!Ccb->Pattern.Buffer)
            return STATUS_INSUFFICIENT_RESOURCES;
        Ccb->Pattern.MaximumLength = Pattern->Length;
        RtlCopyUnicodeString(&Ccb->Pattern, Pattern);
    }
    Copy = ExAllocatePoolWithTag(NonPagedPool, Length, TAG_RDR);
    if (!Copy)
        return STATUS_INSUFFICIENT_RESOURCES;

    Request.Op = RdrList;
    Request.Handle = Ccb->Handle;
    Request.Length = Length;
    Request.Arg[0] = Ext->Parameters.QueryDirectory.FileInformationClass;
    if (First || (Stack->Flags & SL_RESTART_SCAN))
        Request.Arg[1] |= 1;
    if (Stack->Flags & SL_RETURN_SINGLE_ENTRY)
        Request.Arg[1] |= 2;
    Status = RdrCall(&Request, &Ccb->Pattern, Copy, &Reply);

    if (Status == STATUS_NO_MORE_FILES && First)
        Status = STATUS_NO_SUCH_FILE;
    if (NT_SUCCESS(Status) || Status == STATUS_BUFFER_OVERFLOW)
    {
        Ccb->Listed = TRUE;
        To = Irp->MdlAddress
             ? MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority)
             : Irp->UserBuffer;
        _SEH2_TRY
        {
            RtlCopyMemory(To, Copy, Reply.Done);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        Irp->IoStatus.Information = Reply.Done;
    }
    ExFreePoolWithTag(Copy, TAG_RDR);
    return Status;
}

NTSTATUS
RdrDirectory(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PIO_STACK_LOCATION Ext = (PIO_STACK_LOCATION)Stack;
    PRDR_CCB Ccb = Stack->FileObject->FsContext2;

    if (Stack->MinorFunction == IRP_MN_QUERY_DIRECTORY)
        return QueryDirectory(Irp, Stack, Ccb);
    if (Stack->MinorFunction != IRP_MN_NOTIFY_CHANGE_DIRECTORY)
        return STATUS_INVALID_DEVICE_REQUEST;
    if (!Ccb->Fcb->IsDirectory)
        return STATUS_INVALID_PARAMETER;

    /* Only changes made from this PC. The name has to stay where it is while
     * somebody waits, so it is kept with the open folder. */
    if (!Ccb->NotifyName.Buffer)
    {
        USHORT Length = Ccb->Fcb->Name.Length;
        PWCHAR Name = ExAllocatePoolWithTag(NonPagedPool, Length, TAG_RDR);
        if (!Name)
            return STATUS_INSUFFICIENT_RESOURCES;
        Ccb->NotifyName.Buffer = Name;
        Ccb->NotifyName.Length = Ccb->NotifyName.MaximumLength = Length;
        RtlUpcaseUnicodeString(&Ccb->NotifyName, &Ccb->Fcb->Name, FALSE);
    }
    FsRtlNotifyFullChangeDirectory(RdrNotifySync, &RdrNotifyList, Ccb,
                                   (PSTRING)&Ccb->NotifyName,
                                   !!(Stack->Flags & SL_WATCH_TREE), FALSE,
                                   Ext->Parameters.NotifyDirectory.
                                   CompletionFilter, Irp, NULL, NULL);
    return STATUS_PENDING;
}
