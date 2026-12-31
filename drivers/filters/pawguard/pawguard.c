/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Holds a program at the door until pawguard.exe has looked at it
 *
 * This driver decides nothing itself. If the checker isn't running or takes too long, programs
 * start as if there were no guard: a broken guard must never lock the user out of the PC.
 */

#include <ntifs.h>
#include <drivers/pawguard/pawgate.h>
#include <drivers/pawguard/pawguard.h>

#define NDEBUG
#include <debug.h>

/* Exported by the kernel, but in no header */
NTSTATUS
NTAPI
ObSetSecurityObjectByPointer(
    _In_ PVOID Object,
    _In_ SECURITY_INFORMATION SecurityInformation,
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor);

#define PG_TAG              'drGP'
#define PG_ANSWER_SECONDS   20

/* Lives on the stack of the thread that wants to load the file. The lock protects it,
   and the thread takes it off the list before it leaves. */
typedef struct _PG_WAITING
{
    LIST_ENTRY Link;
    ULONGLONG Id;
    PFILE_OBJECT FileObject;
    HANDLE ProcessId;
    POBJECT_NAME_INFORMATION Name;
    BOOLEAN HandedOut;
    ULONG Verdict;
    KEVENT Answered;
} PG_WAITING, *PPG_WAITING;

static FAST_MUTEX PgLock;
static LIST_ENTRY PgWaiting;
static KSEMAPHORE PgWork;           /* one for each request that nobody took yet */
static ULONGLONG PgNextId;
static PEPROCESS PgChecker;         /* only compared, never used */
static ULONG PgCheckerHandles;
static PAWGUARD_COUNTS PgCounts;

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
    _In_ PFILE_OBJECT FileObject)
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
    else if (Waiting.Verdict == PAWGUARD_VERDICT_LOCKED)
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else if (Waiting.Verdict == PAWGUARD_VERDICT_UNREADABLE)
    {
        PgCounts.Unchecked++;
        DPRINT1("Couldn't look into %wZ\n", Waiting.Name ? &Waiting.Name->Name : NULL);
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
    PFILE_OBJECT FileObject = NULL;
    PPG_WAITING Waiting;
    LARGE_INTEGER Timeout;
    PLIST_ENTRY Entry;
    HANDLE File;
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
        FileObject = Waiting->FileObject;
        ObReferenceObject(FileObject);
        Request->Id = Waiting->Id;
        Request->ProcessId = HandleToUlong(Waiting->ProcessId);
        if (Waiting->Name != NULL && Waiting->Name->Name.Length < sizeof(Request->Path))
            RtlCopyMemory(Request->Path, Waiting->Name->Name.Buffer, Waiting->Name->Name.Length);
        break;
    }
    ExReleaseFastMutex(&PgLock);

    /* It gave up waiting in the meantime */
    if (FileObject == NULL)
        return STATUS_SUCCESS;

    /* A second handle to the very same open file. Opening it again by its name could give
       a different file, if someone swaps them at the right moment. */
    Status = ObOpenObjectByPointer(FileObject,
                                   0,
                                   NULL,
                                   FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                                   *IoFileObjectType,
                                   KernelMode,
                                   &File);
    ObDereferenceObject(FileObject);

    /* The checker answers "unreadable" if there is no handle */
    Request->File = NT_SUCCESS(Status) ? (ULONG_PTR)File : 0;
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
            KeSetEvent(&Waiting->Answered, IO_NO_INCREMENT, FALSE);
            Status = STATUS_SUCCESS;
            break;
        }
    }
    ExReleaseFastMutex(&PgLock);
    return Status;
}

static
NTSTATUS
PgRead(
    _In_ PPAWGUARD_READ Read,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG_PTR Information)
{
    HANDLE File = (HANDLE)(ULONG_PTR)Read->File, Event;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER Offset;
    PVOID FileObject;
    NTSTATUS Status;

    if (PgChecker != PsGetCurrentProcess())
        return STATUS_ACCESS_DENIED;

    /* The read below asks for no rights, so ask here. This also keeps out kernel handles. */
    Status = ObReferenceObjectByHandle(File, FILE_READ_DATA, *IoFileObjectType, UserMode, &FileObject, NULL);
    if (!NT_SUCCESS(Status))
        return Status;
    ObDereferenceObject(FileObject);

    InitializeObjectAttributes(&ObjectAttributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateEvent(&Event, EVENT_ALL_ACCESS, &ObjectAttributes, NotificationEvent, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;

    Offset.QuadPart = Read->Offset;
    Status = ZwReadFile(File, Event, NULL, NULL, &Iosb, Buffer, Length, &Offset, NULL);
    if (Status == STATUS_PENDING)
    {
        ZwWaitForSingleObject(Event, FALSE, NULL);
        Status = Iosb.Status;
    }
    ZwClose(Event);
    if (NT_SUCCESS(Status))
        *Information = Iosb.Information;
    return Status;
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

                case IOCTL_PAWGUARD_GET_COUNTS:
                    if (OutLength < sizeof(PAWGUARD_COUNTS))
                    {
                        Status = STATUS_BUFFER_TOO_SMALL;
                        break;
                    }
                    ExAcquireFastMutex(&PgLock);
                    *(PPAWGUARD_COUNTS)Buffer = PgCounts;
                    ExReleaseFastMutex(&PgLock);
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

    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
