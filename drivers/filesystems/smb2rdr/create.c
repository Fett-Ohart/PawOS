/*
 * PROJECT:     PawOS network files driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Opening and closing files on other computers
 */
#include "driver.h"

#define NDEBUG
#include <debug.h>

#define OPTIONS_FOR_SERVER (FILE_DIRECTORY_FILE | FILE_WRITE_THROUGH | \
    FILE_SEQUENTIAL_ONLY | FILE_NON_DIRECTORY_FILE | FILE_NO_EA_KNOWLEDGE | \
    FILE_RANDOM_ACCESS | FILE_DELETE_ON_CLOSE | FILE_OPEN_FOR_BACKUP_INTENT | \
    FILE_OPEN_REPARSE_POINT)

static LIST_ENTRY FcbList;
static FAST_MUTEX FcbLock;          /* the list, names and Refs */
static KEVENT SweepStop, SweepNow;
static PETHREAD SweepThread;

PNOTIFY_SYNC RdrNotifySync;
LIST_ENTRY RdrNotifyList;

/* ---- names ---- */

/* Finds server, share and path in what the I/O manager hands over:
 * [\;Z:something]\server\share[\path] */
static NTSTATUS
SplitName(
    _In_ PCUNICODE_STRING Full,
    _Out_ PUNICODE_STRING Name,     /* \server\share\path */
    _Out_ PULONG ShareLength)       /* bytes of \server\share */
{
    ULONG Length = Full->Length / sizeof(WCHAR), i = 0, Slashes = 0, Start;
    PWCHAR p = Full->Buffer;

    if (Length > 1 && p[0] == L'\\' && p[1] == L';')
    {
        for (i = 1; i < Length && p[i] != L'\\'; i++)
            ;
    }
    while (i + 1 < Length && p[i] == L'\\' && p[i + 1] == L'\\')
        i++;
    Start = i;
    if (i >= Length || p[i] != L'\\')
        return STATUS_OBJECT_NAME_INVALID;
    Name->Buffer = p + Start;
    Name->Length = Name->MaximumLength = (USHORT)((Length - Start) *
                                                  sizeof(WCHAR));
    *ShareLength = Name->Length;
    for (; i < Length; i++)
    {
        if (p[i] == L'\\' && ++Slashes == 3)
        {
            *ShareLength = (i - Start) * sizeof(WCHAR);
            break;
        }
    }
    if (Slashes < 2 || *ShareLength < 4 * sizeof(WCHAR))
        return STATUS_BAD_NETWORK_PATH;
    return STATUS_SUCCESS;
}

static BOOLEAN
HasShare(_In_ PCUNICODE_STRING Name, _In_ ULONG ShareLength)
{
    UNICODE_STRING Share = *Name;
    static const UNICODE_STRING Pipe = RTL_CONSTANT_STRING(L"pipe");
    static const UNICODE_STRING Ipc = RTL_CONSTANT_STRING(L"IPC$");
    static const UNICODE_STRING Mailslot = RTL_CONSTANT_STRING(L"mailslot");
    ULONG i;

    for (i = 1; i < ShareLength / sizeof(WCHAR); i++)
    {
        if (Name->Buffer[i] == L'\\')
            break;
    }
    if (i + 1 >= ShareLength / sizeof(WCHAR))
        return FALSE;
    Share.Buffer += i + 1;
    Share.Length = Share.MaximumLength = (USHORT)(ShareLength -
                                                  (i + 1) * sizeof(WCHAR));
    return !RtlEqualUnicodeString(&Share, &Pipe, TRUE) &&
           !RtlEqualUnicodeString(&Share, &Ipc, TRUE) &&
           !RtlEqualUnicodeString(&Share, &Mailslot, TRUE);
}

static ULONG64
GetOwner(_In_opt_ PIO_SECURITY_CONTEXT Security)
{
    SECURITY_SUBJECT_CONTEXT Subject;
    PSECURITY_SUBJECT_CONTEXT Context = &Subject;
    LUID Id = { 0, 0 };

    if (Security && Security->AccessState)
        Context = &Security->AccessState->SubjectSecurityContext;
    else
        SeCaptureSubjectContext(&Subject);
    SeQueryAuthenticationIdToken(SeQuerySubjectContextToken(Context), &Id);
    if (Context == &Subject)
        SeReleaseSubjectContext(&Subject);
    return ((ULONG64)(ULONG)Id.HighPart << 32) | Id.LowPart;
}

/* ---- files we know ---- */

static VOID
FreeFcb(_In_ PRDR_FCB Fcb)
{
    RdrCloseHandle(Fcb->WriteHandle);
    ExDeleteResourceLite(&Fcb->MainResource);
    ExDeleteResourceLite(&Fcb->PagingIoResource);
    ExFreePoolWithTag(Fcb->Name.Buffer, TAG_RDR);
    ExFreePoolWithTag(Fcb, TAG_RDR);
}

static VOID
PutFcb(_In_ PRDR_FCB Fcb)
{
    BOOLEAN Last;

    ExAcquireFastMutex(&FcbLock);
    Last = --Fcb->Refs == 0;
    if (Last)
        RemoveEntryList(&Fcb->Link);
    ExReleaseFastMutex(&FcbLock);
    if (Last)
        FreeFcb(Fcb);
}

static PRDR_FCB
GetFcb(
    _In_ ULONG64 Owner,
    _In_ PCUNICODE_STRING Name,
    _In_ ULONG ShareLength)
{
    PRDR_FCB Fcb, New;
    PLIST_ENTRY Entry;

    New = ExAllocatePoolWithTag(NonPagedPool, sizeof(*New), TAG_RDR);
    if (!New)
        return NULL;
    RtlZeroMemory(New, sizeof(*New));
    New->Name.Buffer = ExAllocatePoolWithTag(NonPagedPool,
                                             Name->Length + sizeof(WCHAR),
                                             TAG_RDR);
    if (!New->Name.Buffer)
    {
        ExFreePoolWithTag(New, TAG_RDR);
        return NULL;
    }
    RtlCopyMemory(New->Name.Buffer, Name->Buffer, Name->Length);
    New->Name.Length = Name->Length;
    New->Name.MaximumLength = Name->Length + sizeof(WCHAR);
    New->ShareLength = ShareLength;
    New->Owner = Owner;
    New->Refs = 1;
    New->Handles = 1;
    InitializeListHead(&New->Ccbs);
    ExInitializeResourceLite(&New->MainResource);
    ExInitializeResourceLite(&New->PagingIoResource);
    New->Header.NodeTypeCode = 0x5057;
    New->Header.NodeByteSize = sizeof(*New);
    New->Header.IsFastIoPossible = FastIoIsNotPossible;
    New->Header.Resource = &New->MainResource;
    New->Header.PagingIoResource = &New->PagingIoResource;

    ExAcquireFastMutex(&FcbLock);
    for (Entry = FcbList.Flink; Entry != &FcbList; Entry = Entry->Flink)
    {
        Fcb = CONTAINING_RECORD(Entry, RDR_FCB, Link);
        if (Fcb->Owner == Owner && RtlEqualUnicodeString(&Fcb->Name, Name, TRUE))
        {
            Fcb->Refs++;
            Fcb->Handles++;
            ExReleaseFastMutex(&FcbLock);
            FreeFcb(New);
            return Fcb;
        }
    }
    InsertHeadList(&FcbList, &New->Link);
    ExReleaseFastMutex(&FcbLock);
    return New;
}

/* A file was renamed */
NTSTATUS
RdrSetFcbName(
    _In_ PRDR_FCB Fcb,
    _In_ PCUNICODE_STRING Name)
{
    PWCHAR New, Old;

    New = ExAllocatePoolWithTag(NonPagedPool, Name->Length + sizeof(WCHAR),
                                TAG_RDR);
    if (!New)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(New, Name->Buffer, Name->Length);
    ExAcquireFastMutex(&FcbLock);
    Old = Fcb->Name.Buffer;
    Fcb->Name.Buffer = New;
    Fcb->Name.Length = Name->Length;
    Fcb->Name.MaximumLength = Name->Length + sizeof(WCHAR);
    ExReleaseFastMutex(&FcbLock);
    ExFreePoolWithTag(Old, TAG_RDR);
    return STATUS_SUCCESS;
}

/* Programs keep a closed file's pages as long as they're of use, and with
 * them the file on the server, where others may be waiting for it. Let go
 * once nothing here uses it any more. */
static VOID
LetGo(_In_ PRDR_FCB Fcb)
{
    IO_STATUS_BLOCK Iosb;

    if (Fcb->Sections.DataSectionObject)
        CcFlushCache(&Fcb->Sections, NULL, 0, &Iosb);
    if (Fcb->Sections.DataSectionObject || Fcb->Sections.ImageSectionObject)
        MmForceSectionClosed(&Fcb->Sections, TRUE);
}

static VOID NTAPI
Sweeper(_In_ PVOID Context)
{
    PVOID Objects[2] = { &SweepStop, &SweepNow };
    LARGE_INTEGER Wait;
    PLIST_ENTRY Entry;
    PRDR_FCB Fcb, Last;

    UNREFERENCED_PARAMETER(Context);
    Wait.QuadPart = -10000000LL * SWEEP_SECONDS;
    while (KeWaitForMultipleObjects(2, Objects, WaitAny, Executive, KernelMode,
                                    FALSE, &Wait, NULL) != STATUS_WAIT_0)
    {
        Last = NULL;
        ExAcquireFastMutex(&FcbLock);
        for (Entry = FcbList.Flink; Entry != &FcbList; Entry = Entry->Flink)
        {
            Fcb = CONTAINING_RECORD(Entry, RDR_FCB, Link);
            if (Fcb->Handles)
                continue;
            Fcb->Refs++;
            ExReleaseFastMutex(&FcbLock);
            LetGo(Fcb);
            if (Last)
                PutFcb(Last);
            Last = Fcb;             /* keeps our place in the list */
            ExAcquireFastMutex(&FcbLock);
        }
        ExReleaseFastMutex(&FcbLock);
        if (Last)
            PutFcb(Last);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS
RdrInitFcbs(VOID)
{
    HANDLE Thread;
    NTSTATUS Status;

    InitializeListHead(&FcbList);
    ExInitializeFastMutex(&FcbLock);
    InitializeListHead(&RdrNotifyList);
    FsRtlNotifyInitializeSync(&RdrNotifySync);
    KeInitializeEvent(&SweepStop, NotificationEvent, FALSE);
    KeInitializeEvent(&SweepNow, SynchronizationEvent, FALSE);
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                  Sweeper, NULL);
    if (!NT_SUCCESS(Status))
        return Status;
    ObReferenceObjectByHandle(Thread, THREAD_ALL_ACCESS, *PsThreadType,
                              KernelMode, (PVOID*)&SweepThread, NULL);
    ZwClose(Thread);
    return STATUS_SUCCESS;
}

VOID
RdrExitFcbs(VOID)
{
    KeSetEvent(&SweepStop, IO_NO_INCREMENT, FALSE);
    if (SweepThread)
    {
        KeWaitForSingleObject(SweepThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(SweepThread);
    }
    FsRtlNotifyUninitializeSync(&RdrNotifySync);
}

/* Tells programs that watch a folder what was changed from this PC */
VOID
RdrNotify(
    _In_ PCUNICODE_STRING Name,
    _In_ ULONG Filter,
    _In_ ULONG Action)
{
    UNICODE_STRING Copy;
    USHORT Leaf;

    if (IsListEmpty(&RdrNotifyList))
        return;
    Copy.Buffer = ExAllocatePoolWithTag(PagedPool, Name->Length, TAG_RDR);
    if (!Copy.Buffer)
        return;
    Copy.Length = Copy.MaximumLength = Name->Length;
    for (Leaf = Name->Length / sizeof(WCHAR); Leaf > 0; Leaf--)
    {
        if (Name->Buffer[Leaf - 1] == L'\\')
            break;
    }
    /* Folders are compared letter by letter, so they are in upper case */
    RtlUpcaseUnicodeString(&Copy, Name, FALSE);
    RtlCopyMemory(Copy.Buffer + Leaf, Name->Buffer + Leaf,
                  Name->Length - Leaf * sizeof(WCHAR));
    FsRtlNotifyFullReportChange(RdrNotifySync, &RdrNotifyList, (PSTRING)&Copy,
                                Leaf * sizeof(WCHAR), NULL, NULL, Filter,
                                Action, NULL);
    ExFreePoolWithTag(Copy.Buffer, TAG_RDR);
}

/* ---- opening ---- */

static NTSTATUS
OpenDevice(_In_ PIRP Irp, _In_ PIO_STACK_LOCATION Stack)
{
    PRDR_DEVICE_CCB Ccb = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Ccb),
                                                TAG_RDR);
    if (!Ccb)
        return STATUS_INSUFFICIENT_RESOURCES;
    Ccb->IsService = FALSE;
    Stack->FileObject->FsContext = NULL;
    Stack->FileObject->FsContext2 = Ccb;
    Irp->IoStatus.Information = FILE_OPENED;
    return STATUS_SUCCESS;
}

NTSTATUS
RdrCreate(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT File = Stack->FileObject, Related = File->RelatedFileObject;
    PIO_SECURITY_CONTEXT Security = Stack->Parameters.Create.SecurityContext;
    ULONG Options = Stack->Parameters.Create.Options & 0x00FFFFFF;
    ULONG Disposition = Stack->Parameters.Create.Options >> 24;
    ACCESS_MASK Access = Security->DesiredAccess;
    UNICODE_STRING Full = { 0 }, Name, ToServer;
    PRDR_CCB Ccb = NULL, RelatedCcb = NULL;
    BOOLEAN WantsFolder = FALSE;
    RDR_REQUEST Request = { 0 };
    RDR_REPLY Reply;
    ULONG ShareLength;
    PRDR_FCB Fcb;
    NTSTATUS Status;

    if (Related)
        RelatedCcb = Related->FsContext ? Related->FsContext2 : NULL;
    if (File->FileName.Length == 0 && !RelatedCcb)
        return OpenDevice(Irp, Stack);
    if (Options & FILE_OPEN_BY_FILE_ID)
        return STATUS_NOT_SUPPORTED;
    if (Stack->Parameters.Create.EaLength)
        return STATUS_EAS_NOT_SUPPORTED;

    /* The whole name */
    if (RelatedCcb)
    {
        PRDR_FCB Parent = RelatedCcb->Fcb;
        ULONG Length = Parent->Name.Length + sizeof(WCHAR) +
                       File->FileName.Length;
        if (Length > 0xFFF0)
            return STATUS_NAME_TOO_LONG;
        Full.Buffer = ExAllocatePoolWithTag(PagedPool, Length, TAG_RDR);
        if (!Full.Buffer)
            return STATUS_INSUFFICIENT_RESOURCES;
        Full.MaximumLength = (USHORT)Length;
        RtlCopyUnicodeString(&Full, &Parent->Name);
        if (File->FileName.Length)
        {
            if (File->FileName.Buffer[0] == L'\\')
            {
                Status = STATUS_OBJECT_NAME_INVALID;
                goto Out;
            }
            if (File->FileName.Buffer[0] != L':')
                RtlAppendUnicodeToString(&Full, L"\\");
            RtlAppendUnicodeStringToString(&Full, &File->FileName);
        }
        Status = SplitName(&Full, &Name, &ShareLength);
    }
    else
    {
        Status = SplitName(&File->FileName, &Name, &ShareLength);
    }
    if (!NT_SUCCESS(Status))
        goto Out;
    if (!HasShare(&Name, ShareLength))
    {
        Status = STATUS_BAD_NETWORK_NAME;
        goto Out;
    }
    while (Name.Length > ShareLength &&
           Name.Buffer[Name.Length / sizeof(WCHAR) - 1] == L'\\')
    {
        Name.Length -= sizeof(WCHAR);
        WantsFolder = Name.Length > ShareLength;
    }
    if (WantsFolder)
    {
        if (Options & FILE_NON_DIRECTORY_FILE)
        {
            Status = STATUS_OBJECT_NAME_INVALID;
            goto Out;
        }
        if (!(Stack->Flags & SL_OPEN_TARGET_DIRECTORY))
            Options |= FILE_DIRECTORY_FILE;
    }

    Ccb = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Ccb), TAG_RDR);
    if (!Ccb)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Out;
    }
    RtlZeroMemory(Ccb, sizeof(*Ccb));
    Fcb = GetFcb(GetOwner(Security), &Name, ShareLength);
    if (!Fcb)
    {
        ExFreePoolWithTag(Ccb, TAG_RDR);
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Out;
    }
    Ccb->Fcb = Fcb;

    if (Stack->Flags & SL_OPEN_TARGET_DIRECTORY)
    {
        /* The I/O manager only wants to know where a file is to be moved.
         * The server finds out by itself whether that works. */
        Ccb->TargetOnly = TRUE;
        Irp->IoStatus.Information = FILE_DOES_NOT_EXIST;
        goto Opened;
    }

    /* A program that isn't running any more may still be in memory */
    if (Fcb->Sections.ImageSectionObject &&
        ((Access & (FILE_WRITE_DATA | FILE_APPEND_DATA)) ||
         Disposition == FILE_OVERWRITE || Disposition == FILE_OVERWRITE_IF ||
         Disposition == FILE_SUPERSEDE) &&
        !MmFlushImageSection(&Fcb->Sections, MmFlushForWrite))
    {
        Status = STATUS_SHARING_VIOLATION;
        goto Failed;
    }
    if ((Options & FILE_DELETE_ON_CLOSE) && Fcb->Sections.ImageSectionObject &&
        !MmFlushImageSection(&Fcb->Sections, MmFlushForDelete))
    {
        Status = STATUS_CANNOT_DELETE;
        goto Failed;
    }

    Request.Op = RdrOpen;
    Request.Owner = Fcb->Owner;
    Request.Arg[0] = Access;
    Request.Arg[1] = Stack->Parameters.Create.FileAttributes &
                     FILE_ATTRIBUTE_VALID_SET_FLAGS;
    Request.Arg[2] = Stack->Parameters.Create.ShareAccess;
    Request.Arg[3] = Disposition;
    Request.Arg[4] = Options & OPTIONS_FOR_SERVER;
    ToServer = Name;
    ToServer.Buffer++;                  /* server\share\path */
    ToServer.Length -= sizeof(WCHAR);
    Status = RdrCall(&Request, &ToServer, NULL, &Reply);
    if (Status != STATUS_SUCCESS)
    {
        /* A warning would look like success to nobody and like failure to
         * others */
        if (NT_SUCCESS(Status) || NT_WARNING(Status))
            Status = STATUS_OBJECT_NAME_NOT_FOUND;
        goto Failed;
    }

    /* Pages from an earlier visit are worth nothing if somebody changed the
     * file since */
    if (Fcb->Sections.DataSectionObject &&
        (Fcb->Written != Reply.Written ||
         Fcb->Header.FileSize.QuadPart != (LONGLONG)Reply.Size))
    {
        CcPurgeCacheSection(&Fcb->Sections, NULL, 0, FALSE);
    }
    Fcb->Written = Reply.Written;
    Fcb->Header.AllocationSize.QuadPart = Reply.Allocation;
    Fcb->Header.FileSize.QuadPart = Reply.Size;
    Fcb->Header.ValidDataLength.QuadPart = Reply.Size;
    Fcb->IsDirectory = !!(Reply.Attributes & FILE_ATTRIBUTE_DIRECTORY);

    Ccb->Handle = Reply.Handle;
    Ccb->Access = Access;
    Ccb->DeleteOnClose = !!(Options & FILE_DELETE_ON_CLOSE);
    if (Access & MAXIMUM_ALLOWED)
        Ccb->Access |= FILE_READ_DATA;
    Irp->IoStatus.Information = Reply.Action;

    File->ReadAccess = !!(Access & (FILE_READ_DATA | FILE_EXECUTE));
    File->WriteAccess = !!(Access & (FILE_WRITE_DATA | FILE_APPEND_DATA));
    File->DeleteAccess = !!(Access & DELETE);
    File->SharedRead = !!(Stack->Parameters.Create.ShareAccess &
                          FILE_SHARE_READ);
    File->SharedWrite = !!(Stack->Parameters.Create.ShareAccess &
                           FILE_SHARE_WRITE);
    File->SharedDelete = !!(Stack->Parameters.Create.ShareAccess &
                            FILE_SHARE_DELETE);
    if (Options & FILE_WRITE_THROUGH)
        File->Flags |= FO_WRITE_THROUGH;
    if (!Fcb->IsDirectory)
        File->SectionObjectPointer = &Fcb->Sections;

    if (Reply.Action == FILE_CREATED)
    {
        RdrNotify(&Fcb->Name, Fcb->IsDirectory ? FILE_NOTIFY_CHANGE_DIR_NAME
                                               : FILE_NOTIFY_CHANGE_FILE_NAME,
                  FILE_ACTION_ADDED);
    }
Opened:
    ExAcquireFastMutex(&FcbLock);
    InsertTailList(&Fcb->Ccbs, &Ccb->Link);
    ExReleaseFastMutex(&FcbLock);
    File->FsContext = &Fcb->Header;
    File->FsContext2 = Ccb;
    Status = STATUS_SUCCESS;
    goto Out;

Failed:
    ExFreePoolWithTag(Ccb, TAG_RDR);
    ExAcquireFastMutex(&FcbLock);
    Fcb->Handles--;
    ExReleaseFastMutex(&FcbLock);
    PutFcb(Fcb);
Out:
    if (Full.Buffer)
        ExFreePoolWithTag(Full.Buffer, TAG_RDR);
    return Status;
}

/* ---- closing ---- */

NTSTATUS
RdrCleanup(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT File = Stack->FileObject;
    PRDR_CCB Ccb = File->FsContext2;
    PRDR_FCB Fcb;
    IO_STATUS_BLOCK Iosb;
    ULONG64 Handle = 0;
    BOOLEAN Unused, Deletes;

    UNREFERENCED_PARAMETER(Irp);
    if (!File->FsContext)
    {
        PRDR_DEVICE_CCB Device = File->FsContext2;
        if (Device && Device->IsService)
            RdrServiceDown();
        return STATUS_SUCCESS;
    }
    Fcb = Ccb->Fcb;
    FsRtlNotifyCleanup(RdrNotifySync, &RdrNotifyList, Ccb);

    /* What a program wrote into a mapped file has to be there when it's
     * closed: the next PC may open it right away */
    if (Fcb->Sections.DataSectionObject)
        CcFlushCache(&Fcb->Sections, NULL, 0, &Iosb);

    ExAcquireFastMutex(&FcbLock);
    Unused = --Fcb->Handles == 0;
    ExReleaseFastMutex(&FcbLock);
    if (Unused)
        LetGo(Fcb);

    ExAcquireFastMutex(&FcbLock);
    Ccb->CleanedUp = TRUE;
    Deletes = Ccb->DeleteOnClose && Ccb->Handle;
    if (!Fcb->Sections.DataSectionObject && !Fcb->Sections.ImageSectionObject)
    {
        Handle = Ccb->Handle;
        Ccb->Handle = 0;
    }
    ExReleaseFastMutex(&FcbLock);
    RdrCloseHandle(Handle);
    if (Deletes)
    {
        RdrNotify(&Fcb->Name, Fcb->IsDirectory ? FILE_NOTIFY_CHANGE_DIR_NAME
                                               : FILE_NOTIFY_CHANGE_FILE_NAME,
                  FILE_ACTION_REMOVED);
    }
    File->Flags |= FO_CLEANUP_COMPLETE;
    return STATUS_SUCCESS;
}

NTSTATUS
RdrClosed(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT File = Stack->FileObject;
    PRDR_CCB Ccb = File->FsContext2;
    ULONG64 Handle;
    PRDR_FCB Fcb;

    UNREFERENCED_PARAMETER(Irp);
    if (!File->FsContext)
    {
        if (File->FsContext2)
            ExFreePoolWithTag(File->FsContext2, TAG_RDR);
        File->FsContext2 = NULL;
        return STATUS_SUCCESS;
    }
    Fcb = Ccb->Fcb;
    ExAcquireFastMutex(&FcbLock);
    RemoveEntryList(&Ccb->Link);
    Handle = Ccb->Handle;
    if (Handle && Fcb->Sections.DataSectionObject && !Fcb->WriteHandle &&
        (Ccb->Access & FILE_WRITE_DATA))
    {
        /* The pages of a mapped file belong to whoever mapped it first, and
         * that may be somebody who may only read. Keep this for saving. */
        Fcb->WriteHandle = Handle;
        Handle = 0;
    }
    ExReleaseFastMutex(&FcbLock);
    RdrCloseHandle(Handle);
    if (Ccb->Pattern.Buffer)
        ExFreePoolWithTag(Ccb->Pattern.Buffer, TAG_RDR);
    if (Ccb->NotifyName.Buffer)
        ExFreePoolWithTag(Ccb->NotifyName.Buffer, TAG_RDR);
    ExFreePoolWithTag(Ccb, TAG_RDR);
    File->FsContext = NULL;
    File->FsContext2 = NULL;
    PutFcb(Fcb);
    return STATUS_SUCCESS;
}

/* ---- the one who hands out \\server\share ---- */

NTSTATUS
RdrQueryPath(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PQUERY_PATH_REQUEST Ask = Stack->Parameters.DeviceIoControl.Type3InputBuffer;
    PQUERY_PATH_RESPONSE Answer = Irp->UserBuffer;
    RDR_REQUEST Request = { 0 };
    UNICODE_STRING Full, Name;
    RDR_REPLY Reply;
    ULONG ShareLength;
    NTSTATUS Status;

    if (Irp->RequestorMode != KernelMode)
        return STATUS_ACCESS_DENIED;
    if (!Ask || !Answer || Ask->PathNameLength > 0xFFF0)
        return STATUS_INVALID_PARAMETER;
    Full.Buffer = Ask->FilePathName;
    Full.Length = Full.MaximumLength = (USHORT)Ask->PathNameLength;
    Status = SplitName(&Full, &Name, &ShareLength);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!HasShare(&Name, ShareLength))
        return STATUS_BAD_NETWORK_NAME;

    Request.Op = RdrCheck;
    Request.Owner = GetOwner(Ask->SecurityContext);
    Name.Buffer++;
    Name.Length = (USHORT)(ShareLength - sizeof(WCHAR));
    Status = RdrCall(&Request, &Name, NULL, &Reply);
    /* The server is there but doesn't let us in, or has no such share? Then
     * it's still ours, and the program hears the real reason. */
    if (Status == STATUS_BAD_NETWORK_PATH || Status == STATUS_CANCELLED ||
        Status == STATUS_REDIRECTOR_NOT_STARTED ||
        Status == STATUS_CONNECTION_DISCONNECTED ||
        Status == STATUS_INSUFFICIENT_RESOURCES)
        return Status;
    Answer->LengthAccepted = (ULONG)((PUCHAR)(Name.Buffer - 1) -
                                     (PUCHAR)Full.Buffer) + ShareLength;
    Irp->IoStatus.Information = sizeof(*Answer);
    return STATUS_SUCCESS;
}
