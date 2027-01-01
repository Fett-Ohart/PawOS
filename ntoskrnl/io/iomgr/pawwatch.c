/*
 * PROJECT:     PawOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lets the file guard see what programs do to files
 */

#include <ntoskrnl.h>
#include <drivers/pawguard/pawwatch.h>
#include <drivers/pawguard/pawseal.h>
#define NDEBUG
#include <debug.h>

/* The Shield seals it once it is set */
DATA_SEG(PAWSEAL_SECTION) static PPAW_FILE_WATCH IopFileWatch = NULL;

NTSTATUS
NTAPI
PawSetFileWatch(
    _In_ PPAW_FILE_WATCH Watch)
{
    /* Looked at first: once it is sealed, even a write that changes nothing would be stopped */
    if (IopFileWatch != NULL ||
        InterlockedCompareExchangePointer((PVOID*)&IopFileWatch, (PVOID)Watch, NULL) != NULL)
        return STATUS_ALREADY_REGISTERED;
    return STATUS_SUCCESS;
}

/* Pipes, drives and devices aren't files */
static
BOOLEAN
IopIsRealFile(
    _In_ PFILE_OBJECT FileObject)
{
    return FileObject->SectionObjectPointer != NULL &&
           !(FileObject->Flags & (FO_NAMED_PIPE | FO_MAILSLOT | FO_DIRECT_DEVICE_OPEN | FO_VOLUME_OPEN));
}

NTSTATUS
NTAPI
IopAskFileWatch(
    _In_ PAW_FILE_ACT Act,
    _In_ PFILE_OBJECT FileObject,
    _In_opt_ const VOID *Data,
    _In_ ULONG Length,
    _In_opt_ PLARGE_INTEGER Offset)
{
    PPAW_FILE_WATCH Watch = IopFileWatch;
    PAW_FILE_EVENT Event;

    PAGED_CODE();

    if (Watch == NULL || !IopIsRealFile(FileObject) || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_SUCCESS;

    Event.Act = Act;
    Event.bOpen = TRUE;
    Event.FileObject = FileObject;
    Event.Data = Data;
    Event.Length = Length;
    Event.Offset.QuadPart = Offset ? Offset->QuadPart : 0;
    if (Act == PawFileWriting && Event.Offset.QuadPart == -2)
        Event.Offset = FileObject->CurrentByteOffset;
    return Watch(&Event);
}

/* What NtSetInformationFile wants to do, as far as the watch cares */
NTSTATUS
NTAPI
IopAskFileWatchSet(
    _In_ PFILE_OBJECT FileObject,
    _In_ FILE_INFORMATION_CLASS Class,
    _In_ PVOID Information,
    _In_ ULONG Length)
{
    LARGE_INTEGER End;
    BOOLEAN bDelete = FALSE;

    PAGED_CODE();

    if (IopFileWatch == NULL)
        return STATUS_SUCCESS;

    _SEH2_TRY
    {
        if (Class == FileDispositionInformation)
            bDelete = ((PFILE_DISPOSITION_INFORMATION)Information)->DeleteFile != FALSE;
#if (NTDDI_VERSION >= NTDDI_WIN10_RS1)
        else if (Class == FileDispositionInformationEx)
            bDelete = (*(volatile ULONG*)Information & FILE_DISPOSITION_DELETE) != 0;
#endif
        else if (Class == FileEndOfFileInformation || Class == FileAllocationInformation)
            End = *(volatile LARGE_INTEGER*)Information;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    switch ((int)Class)
    {
        case FileRenameInformation:
#if (NTDDI_VERSION >= NTDDI_WIN10_RS1)
        case FileRenameInformationEx:
#endif
            return IopAskFileWatch(PawFileRenaming, FileObject, Information, Length, NULL);

        case FileDispositionInformation:
#if (NTDDI_VERSION >= NTDDI_WIN10_RS1)
        case FileDispositionInformationEx:
#endif
            return bDelete ? IopAskFileWatch(PawFileDeleting, FileObject, NULL, 0, NULL) : STATUS_SUCCESS;

        case FileEndOfFileInformation:
        case FileAllocationInformation:
            return IopAskFileWatch(PawFileCutting, FileObject, NULL, 0, &End);
    }
    return STATUS_SUCCESS;
}

/* The file isn't open yet, so nobody knows if it is a real one. The watch finds out. */
NTSTATUS
NTAPI
IopAskFileWatchOpen(
    _In_ PFILE_OBJECT FileObject,
    _In_ ULONG Disposition,
    _In_ ULONG CreateOptions)
{
    PPAW_FILE_WATCH Watch = IopFileWatch;
    PAW_FILE_EVENT Event = { 0 };

    PAGED_CODE();

    if (Watch == NULL || FileObject->FileName.Length == 0)
        return STATUS_SUCCESS;
    if (CreateOptions & FILE_DELETE_ON_CLOSE)
        Event.Act = PawFileDeleting;
    else if (Disposition == FILE_SUPERSEDE || Disposition == FILE_OVERWRITE || Disposition == FILE_OVERWRITE_IF)
        Event.Act = PawFileReplacing;
    else
        return STATUS_SUCCESS;

    Event.FileObject = FileObject;
    return Watch(&Event);
}

static IO_COMPLETION_ROUTINE IopPawReadDone;

static
NTSTATUS
NTAPI
IopPawReadDone(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

NTSTATUS
NTAPI
PawReadFileObject(
    _In_ PFILE_OBJECT FileObject,
    _In_ ULONGLONG Offset,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG Read)
{
    BOOLEAN bLocked = BooleanFlagOn(FileObject->Flags, FO_SYNCHRONOUS_IO);
    PDEVICE_OBJECT DeviceObject = IoGetRelatedDeviceObject(FileObject);
    PIO_STACK_LOCATION Stack;
    LARGE_INTEGER Position;
    NTSTATUS Status;
    KEVENT Event;
    PIRP Irp;
    PMDL Mdl;

    PAGED_CODE();

    *Read = 0;
    Irp = IoAllocateIrp(DeviceObject->StackSize, FALSE);
    if (Irp == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp->Flags = IRP_READ_OPERATION | IRP_SYNCHRONOUS_API;
    Irp->RequestorMode = KernelMode;
    Irp->UserBuffer = Buffer;
    Irp->Tail.Overlay.Thread = PsGetCurrentThread();
    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MajorFunction = IRP_MJ_READ;
    Stack->FileObject = FileObject;
    Stack->Parameters.Read.Length = Length;
    Stack->Parameters.Read.ByteOffset.QuadPart = Offset;
    IoSetCompletionRoutine(Irp, IopPawReadDone, &Event, TRUE, TRUE, TRUE);

    /* Nobody else may use the position while the file system moves it */
    if (bLocked)
        IopLockFileObject(FileObject, KernelMode);
    Position = FileObject->CurrentByteOffset;
    IoCallDriver(DeviceObject, Irp);
    KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    FileObject->CurrentByteOffset = Position;
    if (bLocked)
        IopUnlockFileObject(FileObject);

    Status = Irp->IoStatus.Status;
    if (NT_SUCCESS(Status))
        *Read = (ULONG)Irp->IoStatus.Information;

    /* The file system may have locked our buffer */
    while ((Mdl = Irp->MdlAddress) != NULL)
    {
        Irp->MdlAddress = Mdl->Next;
        if (Mdl->MdlFlags & MDL_PAGES_LOCKED)
            MmUnlockPages(Mdl);
        IoFreeMdl(Mdl);
    }
    IoFreeIrp(Irp);
    return Status;
}
