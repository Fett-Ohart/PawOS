/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Holds a program at the door until pawguard.exe has looked at it
 *
 * This driver decides nothing itself. If the checker isn't running or takes too long, programs
 * start as if there were no guard: a broken guard must never lock the user out of the PC.
 */

#include "pg.h"

#define NDEBUG
#include <debug.h>

/* Exported by the kernel, but in no header */
NTSTATUS
NTAPI
ObSetSecurityObjectByPointer(
    _In_ PVOID Object,
    _In_ SECURITY_INFORMATION SecurityInformation,
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor);

NTSYSAPI
NTSTATUS
NTAPI
ZwQueryInformationProcess(
    _In_ HANDLE ProcessHandle,
    _In_ PROCESSINFOCLASS ProcessInformationClass,
    _Out_ PVOID ProcessInformation,
    _In_ ULONG ProcessInformationLength,
    _Out_opt_ PULONG ReturnLength);

#ifndef PROCESS_QUERY_INFORMATION
#define PROCESS_QUERY_INFORMATION   0x0400
#endif

#define PG_ANSWER_SECONDS   20

/* Lives on the stack of the thread that wants to load the file. The lock protects it,
   and the thread takes it off the list before it leaves. */
typedef struct _PG_WAITING
{
    LIST_ENTRY Link;
    ULONGLONG Id;
    PFILE_OBJECT FileObject;
    HANDLE ProcessId;
    BOOLEAN Driver;
    POBJECT_NAME_INFORMATION Name;
    BOOLEAN HandedOut;
    ULONG Verdict;
    NTSTATUS ReadStatus;
    KEVENT Answered;
} PG_WAITING, *PPG_WAITING;

static FAST_MUTEX PgLock;
static LIST_ENTRY PgWaiting;
static KSEMAPHORE PgWork;           /* one for each request that nobody took yet */
static ULONGLONG PgNextId;
static PEPROCESS PgChecker;         /* only compared, never used */
static ULONG PgCheckerHandles;
static PAWGUARD_COUNTS PgCounts;

/* Programs that started, until the guard dog takes them */
#define PG_MAX_STARTS       64
typedef struct _PG_START
{
    LIST_ENTRY Link;
    PAWGUARD_START Start;
} PG_START, *PPG_START;

static LIST_ENTRY PgStarts;
static ULONG PgStartCount;
static ULONG PgDogHandles;
static KSEMAPHORE PgStartWork;

BOOLEAN
PgIsChecker(VOID)
{
    return PsGetCurrentProcess() == PgChecker;
}

/* THE DOOR *******************************************************************/

static
POBJECT_NAME_INFORMATION
PgGetName(
    _In_ PFILE_OBJECT FileObject)
{
    ULONG Length = sizeof(OBJECT_NAME_INFORMATION) + PAWGUARD_MAX_PATH * sizeof(WCHAR);
    POBJECT_NAME_INFORMATION Name;

    Name = ExAllocatePoolWithTag(PagedPool, Length, PG_TAG);
    if (Name == NULL)
        return NULL;
    if (!NT_SUCCESS(ObQueryNameString(FileObject, Name, Length, &Length)))
    {
        ExFreePoolWithTag(Name, PG_TAG);
        return NULL;
    }
    return Name;
}

static
NTSTATUS
NTAPI
PgImageGate(
    _In_ PFILE_OBJECT FileObject,
    _In_ BOOLEAN Driver)
{
    PG_WAITING Waiting;
    LARGE_INTEGER Timeout;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    /* Without a checker there is nobody to ask, and the checker can't ask itself */
    if (PgChecker == NULL || PsGetCurrentProcess() == PgChecker)
        return STATUS_SUCCESS;

    RtlZeroMemory(&Waiting, sizeof(Waiting));
    Waiting.FileObject = FileObject;
    Waiting.ProcessId = PsGetCurrentProcessId();
    Waiting.Driver = Driver;
    Waiting.Name = PgGetName(FileObject);
    KeInitializeEvent(&Waiting.Answered, NotificationEvent, FALSE);

    ExAcquireFastMutex(&PgLock);
    if (PgChecker == NULL)
    {
        ExReleaseFastMutex(&PgLock);
        goto Done;
    }
    Waiting.Id = ++PgNextId;
    InsertTailList(&PgWaiting, &Waiting.Link);
    ExReleaseFastMutex(&PgLock);
    KeReleaseSemaphore(&PgWork, IO_NO_INCREMENT, 1, FALSE);

    /* KernelMode keeps this stack in memory while others look at it */
    Timeout.QuadPart = Int32x32To64(PG_ANSWER_SECONDS, -10000000);
    KeWaitForSingleObject(&Waiting.Answered, Executive, KernelMode, FALSE, &Timeout);

    ExAcquireFastMutex(&PgLock);
    RemoveEntryList(&Waiting.Link);
    if (KeReadStateEvent(&Waiting.Answered) == 0)
    {
        PgCounts.Unchecked++;
        DPRINT1("No answer in time for %wZ\n", Waiting.Name ? &Waiting.Name->Name : NULL);
    }
    else if (Waiting.Verdict == PAWGUARD_VERDICT_BAD)
    {
        PgCounts.Checked++;
        PgCounts.Stopped++;
        Status = STATUS_VIRUS_INFECTED;
    }
    else if (Waiting.Verdict == PAWGUARD_VERDICT_UNKNOWN)
    {
        /* Nobody has allowed this driver */
        PgCounts.Checked++;
        Status = STATUS_DRIVER_BLOCKED;
    }
    else if (Waiting.Verdict == PAWGUARD_VERDICT_LOCKED)
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else if (Waiting.Verdict == PAWGUARD_VERDICT_UNREADABLE)
    {
        PgCounts.Unchecked++;
        DPRINT1("Couldn't look into %wZ, status 0x%08lx\n", Waiting.Name ? &Waiting.Name->Name : NULL, Waiting.ReadStatus);
    }
    else
    {
        PgCounts.Checked++;
    }
    ExReleaseFastMutex(&PgLock);

Done:
    if (Waiting.Name)
        ExFreePoolWithTag(Waiting.Name, PG_TAG);
    return Status;
}

/* THE CHECKER'S SIDE *********************************************************/

/* The first wait on a handle signs the process up as the checker */
static
NTSTATUS
PgSignUp(
    _In_ PFILE_OBJECT Handle)
{
    NTSTATUS Status = STATUS_SUCCESS;

    ExAcquireFastMutex(&PgLock);
    if (PgChecker != NULL && PgChecker != PsGetCurrentProcess())
    {
        Status = STATUS_DEVICE_BUSY;
    }
    else if (Handle->FsContext == NULL)
    {
        Handle->FsContext = PsGetCurrentProcess();
        PgChecker = PsGetCurrentProcess();
        PgCheckerHandles++;
    }
    ExReleaseFastMutex(&PgLock);
    return Status;
}

static
VOID
PgSignOff(
    _In_ PFILE_OBJECT Handle)
{
    PLIST_ENTRY Entry;

    ExAcquireFastMutex(&PgLock);
    if (Handle->FsContext != NULL)
    {
        Handle->FsContext = NULL;
        if (--PgCheckerHandles == 0)
        {
            /* The checker is gone. Nobody may be left standing at the door. */
            PgChecker = NULL;
            for (Entry = PgWaiting.Flink; Entry != &PgWaiting; Entry = Entry->Flink)
            {
                PPG_WAITING Waiting = CONTAINING_RECORD(Entry, PG_WAITING, Link);
                Waiting->HandedOut = TRUE;
                KeSetEvent(&Waiting->Answered, IO_NO_INCREMENT, FALSE);
            }
        }
    }
    ExReleaseFastMutex(&PgLock);
}

static
NTSTATUS
PgWait(
    _In_ PFILE_OBJECT Handle,
    _Out_ PPAWGUARD_REQUEST Request,
    _Out_ PULONG_PTR Information)
{
    BOOLEAN Found = FALSE;
    PPG_WAITING Waiting;
    LARGE_INTEGER Timeout;
    PLIST_ENTRY Entry;
    NTSTATUS Status;

    Status = PgSignUp(Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    Timeout.QuadPart = -10000000;
    Status = KeWaitForSingleObject(&PgWork, UserRequest, UserMode, FALSE, &Timeout);
    if (Status != STATUS_SUCCESS)
        return Status == STATUS_TIMEOUT ? STATUS_SUCCESS : Status;

    RtlZeroMemory(Request, sizeof(*Request));
    ExAcquireFastMutex(&PgLock);
    for (Entry = PgWaiting.Flink; Entry != &PgWaiting; Entry = Entry->Flink)
    {
        Waiting = CONTAINING_RECORD(Entry, PG_WAITING, Link);
        if (Waiting->HandedOut)
            continue;

        Waiting->HandedOut = TRUE;
        Found = TRUE;
        Request->Id = Waiting->Id;
        Request->ProcessId = HandleToUlong(Waiting->ProcessId);
        Request->Driver = Waiting->Driver;
        if (Waiting->Name != NULL && Waiting->Name->Name.Length < sizeof(Request->Path))
            RtlCopyMemory(Request->Path, Waiting->Name->Name.Buffer, Waiting->Name->Name.Length);
        break;
    }
    ExReleaseFastMutex(&PgLock);

    /* It gave up waiting in the meantime */
    if (!Found)
        return STATUS_SUCCESS;

    *Information = sizeof(*Request);
    return STATUS_SUCCESS;
}

static
NTSTATUS
PgAnswer(
    _In_ PPAWGUARD_ANSWER Answer)
{
    NTSTATUS Status = STATUS_NOT_FOUND;
    PLIST_ENTRY Entry;

    ExAcquireFastMutex(&PgLock);
    if (PgChecker != PsGetCurrentProcess())
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else for (Entry = PgWaiting.Flink; Entry != &PgWaiting; Entry = Entry->Flink)
    {
        PPG_WAITING Waiting = CONTAINING_RECORD(Entry, PG_WAITING, Link);
        if (Waiting->Id == Answer->Id && Waiting->HandedOut)
        {
            Waiting->Verdict = Answer->Verdict;
            Waiting->ReadStatus = Answer->Status;
            KeSetEvent(&Waiting->Answered, IO_NO_INCREMENT, FALSE);
            Status = STATUS_SUCCESS;
            break;
        }
    }
    ExReleaseFastMutex(&PgLock);
    return Status;
}

static IO_COMPLETION_ROUTINE PgReadDone;

/* Keeps the request, PgRead takes it apart itself */
static
NTSTATUS
NTAPI
PgReadDone(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* Reads from the very same open file that wants to load. Opening it again by its name could give
   a different file, if someone swaps them at the right moment. A handle for the checker won't do
   either: the file was opened for running, not for reading, and Btrfs minds the difference. */
static
NTSTATUS
PgRead(
    _In_ PPAWGUARD_READ Read,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG_PTR Information)
{
    NTSTATUS Status = STATUS_NOT_FOUND;
    PFILE_OBJECT FileObject = NULL;
    LARGE_INTEGER Offset, Position;
    PDEVICE_OBJECT DeviceObject;
    PIO_STACK_LOCATION Stack;
    PLIST_ENTRY Entry;
    KEVENT Event;
    PIRP Irp;
    PMDL Mdl;

    ExAcquireFastMutex(&PgLock);
    if (PgChecker != PsGetCurrentProcess())
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else for (Entry = PgWaiting.Flink; Entry != &PgWaiting; Entry = Entry->Flink)
    {
        PPG_WAITING Waiting = CONTAINING_RECORD(Entry, PG_WAITING, Link);
        if (Waiting->Id == Read->Id && Waiting->HandedOut)
        {
            FileObject = Waiting->FileObject;
            ObReferenceObject(FileObject);
            break;
        }
    }
    ExReleaseFastMutex(&PgLock);
    if (FileObject == NULL)
        return Status;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Offset.QuadPart = Read->Offset;
    DeviceObject = IoGetRelatedDeviceObject(FileObject);
    Irp = IoAllocateIrp(DeviceObject->StackSize, FALSE);
    if (Irp == NULL)
    {
        ObDereferenceObject(FileObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* IRP_SYNCHRONOUS_API says that we wait. Without it a file system must not wait either, and cdfs then gives up
       as soon as somebody else is busy with the file. */
    Irp->Flags = IRP_READ_OPERATION | IRP_SYNCHRONOUS_API;
    Irp->RequestorMode = KernelMode;
    Irp->UserBuffer = Buffer;
    Irp->Tail.Overlay.Thread = PsGetCurrentThread();
    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MajorFunction = IRP_MJ_READ;
    Stack->FileObject = FileObject;
    Stack->Parameters.Read.Length = Length;
    Stack->Parameters.Read.ByteOffset = Offset;
    IoSetCompletionRoutine(Irp, PgReadDone, &Event, TRUE, TRUE, TRUE);

    /* The program that waits goes on reading where it was */
    Position = FileObject->CurrentByteOffset;
    IoCallDriver(DeviceObject, Irp);
    KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    FileObject->CurrentByteOffset = Position;
    ObDereferenceObject(FileObject);

    Status = Irp->IoStatus.Status;
    if (NT_SUCCESS(Status))
        *Information = Irp->IoStatus.Information;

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

/* THE GUARD DOG'S SIDE *******************************************************/

VOID
PgGetProcessPath(
    _In_ PEPROCESS Process,
    _Out_writes_(PAWGUARD_MAX_PATH) PWCHAR Path)
{
    ULONG Length = sizeof(UNICODE_STRING) + PAWGUARD_MAX_PATH * sizeof(WCHAR);
    PUNICODE_STRING Name;
    HANDLE Handle;

    if (!NT_SUCCESS(ObOpenObjectByPointer(Process, OBJ_KERNEL_HANDLE, NULL, PROCESS_QUERY_INFORMATION,
                                          *PsProcessType, KernelMode, &Handle)))
    {
        return;
    }
    Name = ExAllocatePoolWithTag(PagedPool, Length, PG_TAG);
    if (Name != NULL)
    {
        if (NT_SUCCESS(ZwQueryInformationProcess(Handle, ProcessImageFileName, Name, Length, &Length)) &&
            Name->Length < PAWGUARD_MAX_PATH * sizeof(WCHAR))
        {
            RtlCopyMemory(Path, Name->Buffer, Name->Length);
        }
        ExFreePoolWithTag(Name, PG_TAG);
    }
    ZwClose(Handle);
}

/* Only takes notes. The program that starts doesn't wait for the dog. */
static
VOID
NTAPI
PgProcessNotify(
    _In_ HANDLE ParentId,
    _In_ HANDLE ProcessId,
    _In_ BOOLEAN Create)
{
    PEPROCESS Process;
    BOOLEAN Kept = FALSE;
    PPG_START New;

    if (!Create || PgDogHandles == 0)
        return;

    New = ExAllocatePoolWithTag(PagedPool, sizeof(*New), PG_TAG);
    if (New == NULL)
        return;
    RtlZeroMemory(New, sizeof(*New));
    New->Start.ProcessId = HandleToUlong(ProcessId);
    New->Start.ParentId = HandleToUlong(ParentId);
    if (NT_SUCCESS(PsLookupProcessByProcessId(ProcessId, &Process)))
    {
        New->Start.Time = PsGetProcessCreateTimeQuadPart(Process);
        PgGetProcessPath(Process, New->Start.Path);
        ObDereferenceObject(Process);
    }
    if (NT_SUCCESS(PsLookupProcessByProcessId(ParentId, &Process)))
    {
        PgGetProcessPath(Process, New->Start.Parent);
        ObDereferenceObject(Process);
    }

    ExAcquireFastMutex(&PgLock);
    if (PgDogHandles != 0 && PgStartCount < PG_MAX_STARTS && New->Start.Path[0] != 0)
    {
        InsertTailList(&PgStarts, &New->Link);
        PgStartCount++;
        Kept = TRUE;
    }
    ExReleaseFastMutex(&PgLock);

    if (Kept)
        KeReleaseSemaphore(&PgStartWork, IO_NO_INCREMENT, 1, FALSE);
    else
        ExFreePoolWithTag(New, PG_TAG);
}

static
PPG_START
PgTakeStart(VOID)
{
    PPG_START Start = NULL;

    ExAcquireFastMutex(&PgLock);
    if (!IsListEmpty(&PgStarts))
    {
        Start = CONTAINING_RECORD(RemoveHeadList(&PgStarts), PG_START, Link);
        PgStartCount--;
    }
    ExReleaseFastMutex(&PgLock);
    return Start;
}

/* Taking FsContext2 signs a handle up, and closing it signs it off */
static
NTSTATUS
PgNextStart(
    _In_ PFILE_OBJECT Handle,
    _Out_ PPAWGUARD_START Out,
    _Out_ PULONG_PTR Information)
{
    LARGE_INTEGER Timeout;
    PPG_START Start;
    NTSTATUS Status;

    ExAcquireFastMutex(&PgLock);
    if (Handle->FsContext2 == NULL)
    {
        Handle->FsContext2 = Handle;    /* watch.c puts something else there */
        PgDogHandles++;
    }
    ExReleaseFastMutex(&PgLock);

    Timeout.QuadPart = -10000000;
    Status = KeWaitForSingleObject(&PgStartWork, UserRequest, UserMode, FALSE, &Timeout);
    if (Status != STATUS_SUCCESS)
        return Status == STATUS_TIMEOUT ? STATUS_SUCCESS : Status;

    Start = PgTakeStart();
    if (Start != NULL)
    {
        *Out = Start->Start;
        *Information = sizeof(*Out);
        ExFreePoolWithTag(Start, PG_TAG);
    }
    return STATUS_SUCCESS;
}

static
VOID
PgDogSignOff(
    _In_ PFILE_OBJECT Handle)
{
    BOOLEAN Last = FALSE;
    PPG_START Start;

    ExAcquireFastMutex(&PgLock);
    if (Handle->FsContext2 == Handle)
    {
        Handle->FsContext2 = NULL;
        Last = --PgDogHandles == 0;
    }
    ExReleaseFastMutex(&PgLock);

    /* Nobody listens any more, so don't keep what was heard */
    while (Last && (Start = PgTakeStart()) != NULL)
        ExFreePoolWithTag(Start, PG_TAG);
}

static DRIVER_DISPATCH PgDispatch;

static
NTSTATUS
NTAPI
PgDispatch(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    ULONG InLength = IrpSp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutLength = IrpSp->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG_PTR Information = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(DeviceObject);

    switch (IrpSp->MajorFunction)
    {
        case IRP_MJ_CREATE:
        case IRP_MJ_CLOSE:
            break;

        case IRP_MJ_CLEANUP:
            PgSignOff(IrpSp->FileObject);
            PgDogSignOff(IrpSp->FileObject);
            PwSignOff(IrpSp->FileObject);
            break;

        case IRP_MJ_DEVICE_CONTROL:
            switch (IrpSp->Parameters.DeviceIoControl.IoControlCode)
            {
                case IOCTL_PAWGUARD_WAIT:
                    if (OutLength < sizeof(PAWGUARD_REQUEST))
                        Status = STATUS_BUFFER_TOO_SMALL;
                    else
                        Status = PgWait(IrpSp->FileObject, Buffer, &Information);
                    break;

                case IOCTL_PAWGUARD_ANSWER:
                    if (InLength < sizeof(PAWGUARD_ANSWER))
                        Status = STATUS_INVALID_PARAMETER;
                    else
                        Status = PgAnswer(Buffer);
                    break;

                case IOCTL_PAWGUARD_READ:
                {
                    PVOID Out = Irp->MdlAddress ? MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority) : NULL;

                    if (InLength < sizeof(PAWGUARD_READ) || Out == NULL)
                        Status = STATUS_INVALID_PARAMETER;
                    else
                        Status = PgRead(Buffer, Out, OutLength, &Information);
                    break;
                }

                case IOCTL_PAWGUARD_NEXT_START:
                    if (OutLength < sizeof(PAWGUARD_START))
                        Status = STATUS_BUFFER_TOO_SMALL;
                    else
                        Status = PgNextStart(IrpSp->FileObject, Buffer, &Information);
                    break;

                case IOCTL_PAWGUARD_NEXT_HELD:
                    if (OutLength < sizeof(PAWGUARD_HELD))
                        Status = STATUS_BUFFER_TOO_SMALL;
                    else
                        Status = PwNextHeld(IrpSp->FileObject, Buffer, &Information);
                    break;

                case IOCTL_PAWGUARD_ANSWER_HELD:
                    if (InLength < sizeof(PAWGUARD_ANSWER))
                        Status = STATUS_INVALID_PARAMETER;
                    else
                        Status = PwAnswerHeld(Buffer);
                    break;

                case IOCTL_PAWGUARD_GET_COUNTS:
                    if (OutLength < sizeof(PAWGUARD_COUNTS))
                    {
                        Status = STATUS_BUFFER_TOO_SMALL;
                        break;
                    }
                    ExAcquireFastMutex(&PgLock);
                    *(PPAWGUARD_COUNTS)Buffer = PgCounts;
                    ExReleaseFastMutex(&PgLock);
                    ((PPAWGUARD_COUNTS)Buffer)->Scrambled = PwCount();
                    Information = sizeof(PAWGUARD_COUNTS);
                    break;

                default:
                    Status = STATUS_INVALID_DEVICE_REQUEST;
                    break;
            }
            break;

        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* START **********************************************************************/

/* From now on nobody can change this driver's code or unhook it, not even from inside the kernel.
   Without the Shield that stays a wish. */
static
CODE_SEG("INIT")
VOID
PgAskForSeal(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(PAWSEAL_CALLBACK_NAME);
    OBJECT_ATTRIBUTES ObjectAttributes;
    PCALLBACK_OBJECT Callback;

    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ExCreateCallback(&Callback, &ObjectAttributes, FALSE, TRUE)))
        return;
    ExNotifyCallback(Callback, (PVOID)PgDispatch, (PVOID)PAWSEAL_ME_AND_GATES);
    ObDereferenceObject(Callback);
}

/* Only the system and administrators may open the device */
static
CODE_SEG("INIT")
NTSTATUS
PgProtectDevice(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    ULONG_PTR AclBuffer[32];
    PACL Dacl = (PACL)AclBuffer;
    SECURITY_DESCRIPTOR Absolute;
    PSECURITY_DESCRIPTOR Relative;
    ULONG Length = 0;
    NTSTATUS Status;

    Status = RtlCreateSecurityDescriptor(&Absolute, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlCreateAcl(Dacl, sizeof(AclBuffer), ACL_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, FILE_ALL_ACCESS, SeExports->SeLocalSystemSid);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, FILE_ALL_ACCESS, SeExports->SeAliasAdminsSid);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(&Absolute, TRUE, Dacl, FALSE);
    if (NT_SUCCESS(Status))
        Status = RtlSetOwnerSecurityDescriptor(&Absolute, SeExports->SeAliasAdminsSid, FALSE);
    if (NT_SUCCESS(Status))
        Status = RtlSetGroupSecurityDescriptor(&Absolute, SeExports->SeLocalSystemSid, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlAbsoluteToSelfRelativeSD(&Absolute, NULL, &Length);
    Relative = ExAllocatePoolWithTag(PagedPool, Length, PG_TAG);
    if (Relative == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = RtlAbsoluteToSelfRelativeSD(&Absolute, Relative, &Length);
    if (NT_SUCCESS(Status))
    {
        Status = ObSetSecurityObjectByPointer(DeviceObject,
                                              OWNER_SECURITY_INFORMATION |
                                              GROUP_SECURITY_INFORMATION |
                                              DACL_SECURITY_INFORMATION,
                                              Relative);
    }
    ExFreePoolWithTag(Relative, PG_TAG);
    return Status;
}

CODE_SEG("INIT")
NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING DeviceName = RTL_CONSTANT_STRING(PAWGUARD_DEVICE_NAME);
    UNICODE_STRING LinkName = RTL_CONSTANT_STRING(PAWGUARD_LINK_NAME);
    PDEVICE_OBJECT DeviceObject;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(RegistryPath);

    ExInitializeFastMutex(&PgLock);
    InitializeListHead(&PgWaiting);
    KeInitializeSemaphore(&PgWork, 0, MAXLONG);
    InitializeListHead(&PgStarts);
    KeInitializeSemaphore(&PgStartWork, 0, MAXLONG);

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PgDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = PgDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PgDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = PgDispatch;
    /* No DriverUnload: a thread could be standing at the door */

    Status = IoCreateDevice(DriverObject, 0, &DeviceName, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = PgProtectDevice(DeviceObject);
    if (NT_SUCCESS(Status))
        Status = IoCreateSymbolicLink(&LinkName, &DeviceName);
    if (!NT_SUCCESS(Status))
    {
        IoDeleteDevice(DeviceObject);
        return Status;
    }

    Status = PawSetImageGate(PgImageGate);
    if (!NT_SUCCESS(Status))
    {
        IoDeleteSymbolicLink(&LinkName);
        IoDeleteDevice(DeviceObject);
        return Status;
    }

    /* Without this only the guard dog has nothing to do */
    Status = PsSetCreateProcessNotifyRoutine(PgProcessNotify, FALSE);
    if (!NT_SUCCESS(Status))
        DPRINT1("The guard dog can't hear programs start, status 0x%08lx\n", Status);

    PwInit();
    PgAskForSeal();

    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
