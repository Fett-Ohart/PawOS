/*
 * PROJECT:     PawOS tidy folders
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Gives folders in a user's profile a second, tidier place
 *
 * A game that insists on "My Documents\My Games" gets "Saved Games\My Games", and so does every
 * other program that asks for the old name: tools and mod managers find what the game wrote.
 *
 * This driver moves nothing and decides nothing. pawshelf.exe sends the rules and makes sure that
 * there is nothing at the old place. A rule only reaches from one folder in the user's own
 * profile to another one in it, and the file system checks the rights at the new place as always.
 */

#include "private.h"

#define NDEBUG
#include <debug.h>

#define PP_MAX_USERS    64

typedef struct _PP_USER
{
    LIST_ENTRY Link;
    UNICODE_STRING Sid;
    PDEVICE_OBJECT Volume;      /* referenced, only compared */
    UNICODE_STRING Profile;     /* "\Documents and Settings\Name" */
    ULONG Count;
    PAWPATHS_RULE Rules[ANYSIZE_ARRAY];
} PP_USER, *PPP_USER;

static ERESOURCE PpLock;
static LIST_ENTRY PpUsers;

/* THE GATE *******************************************************************/

/* Is Path the folder Folder, or something in it? */
BOOLEAN
PpIsIn(
    _In_ PCUNICODE_STRING Folder,
    _In_ PCUNICODE_STRING Path)
{
    return RtlPrefixUnicodeString(Folder, Path, TRUE) &&
           (Path->Length == Folder->Length ||
            Path->Buffer[Folder->Length / sizeof(WCHAR)] == L'\\');
}

/* Name is the full name. The caller holds the lock. */
static
BOOLEAN
PpFindPlace(
    _In_ PPP_USER User,
    _In_ PCUNICODE_STRING Name,
    _Out_ PUNICODE_STRING NewName)
{
    UNICODE_STRING Rest, From, To;
    ULONG i, Length;

    /* What comes after the profile folder and the backslash */
    if (Name->Length <= User->Profile.Length + sizeof(WCHAR) || !PpIsIn(&User->Profile, Name))
        return FALSE;
    Rest.Buffer = Name->Buffer + User->Profile.Length / sizeof(WCHAR) + 1;
    Rest.Length = Name->Length - User->Profile.Length - sizeof(WCHAR);
    Rest.MaximumLength = Rest.Length;

    for (i = 0; i < User->Count; i++)
    {
        RtlInitUnicodeString(&From, User->Rules[i].From);
        if (!PpIsIn(&From, &Rest))
            continue;

        RtlInitUnicodeString(&To, User->Rules[i].To);
        Length = (ULONG)Name->Length - From.Length + To.Length;
        if (Length > MAXUSHORT - sizeof(WCHAR))
            return FALSE;
        NewName->Buffer = ExAllocatePoolWithTag(PagedPool, Length, PP_TAG);
        if (NewName->Buffer == NULL)
            return FALSE;
        NewName->Length = 0;
        NewName->MaximumLength = (USHORT)Length;

        Rest.Buffer += From.Length / sizeof(WCHAR);
        Rest.Length -= From.Length;
        RtlAppendUnicodeStringToString(NewName, &User->Profile);
        RtlAppendUnicodeToString(NewName, L"\\");
        RtlAppendUnicodeStringToString(NewName, &To);
        RtlAppendUnicodeStringToString(NewName, &Rest);
        return TRUE;
    }
    return FALSE;
}

static
BOOLEAN
NTAPI
PpPathGate(
    _In_ PDEVICE_OBJECT Volume,
    _In_opt_ PCUNICODE_STRING Folder,
    _In_ PCUNICODE_STRING Name,
    _Out_ PUNICODE_STRING NewName)
{
    UNICODE_STRING Full = { 0, 0, NULL };
    BOOLEAN Found = FALSE;
    PLIST_ENTRY Entry;
    PPP_USER User;

    /* Every file that is opened comes by here, so the way out has to be short */
    if (IsListEmpty(&PpUsers))
        return FALSE;

    KeEnterCriticalRegion();
    ExAcquireResourceSharedLite(&PpLock, TRUE);
    for (Entry = PpUsers.Flink; Entry != &PpUsers && !Found; Entry = Entry->Flink)
    {
        User = CONTAINING_RECORD(Entry, PP_USER, Link);
        if (User->Volume != Volume || User->Count == 0)
            continue;

        if (Folder == NULL)
        {
            Found = PpFindPlace(User, Name, NewName);
            continue;
        }

        /* A name that starts from an open folder: only folders on the way to a rule matter */
        if (!PpIsIn(&User->Profile, Folder) && !RtlPrefixUnicodeString(Folder, &User->Profile, TRUE))
            continue;
        if (Full.Buffer == NULL)
        {
            ULONG Length = (ULONG)Folder->Length + sizeof(WCHAR) + Name->Length;
            if (Length > MAXUSHORT - sizeof(WCHAR))
                break;
            Full.Buffer = ExAllocatePoolWithTag(PagedPool, Length, PP_TAG);
            if (Full.Buffer == NULL)
                break;
            Full.MaximumLength = (USHORT)Length;
            RtlCopyUnicodeString(&Full, Folder);
            if (Full.Buffer[Full.Length / sizeof(WCHAR) - 1] != L'\\')
                RtlAppendUnicodeToString(&Full, L"\\");
            RtlAppendUnicodeStringToString(&Full, Name);
        }
        Found = PpFindPlace(User, &Full, NewName);
    }
    ExReleaseResourceLite(&PpLock);
    KeLeaveCriticalRegion();

    if (Full.Buffer != NULL)
        ExFreePoolWithTag(Full.Buffer, PP_TAG);
    return Found;
}

/* THE RULES ******************************************************************/

/* A plain way down: no empty parts, no dots alone, nothing a file system reads differently */
static
BOOLEAN
PpIsPlainPath(
    _In_ PCWSTR Path,
    _Out_ PULONG Length,
    _Out_ PULONG Last,
    _Out_ PULONG Parts)
{
    ULONG i, Start = 0;

    *Parts = 0;
    for (i = 0; i < PAWPATHS_MAX_NAME; i++)
    {
        WCHAR c = Path[i];
        if (c == L'\\' || c == UNICODE_NULL)
        {
            if (i == Start || Path[i - 1] == L'.' || Path[i - 1] == L' ')
                return FALSE;
            ++*Parts;
            if (c == UNICODE_NULL)
            {
                *Length = i;
                *Last = Start;
                return TRUE;
            }
            Start = i + 1;
        }
        else if (c < L' ' || c == L'/' || c == L':' || c == L'*' || c == L'?' ||
                 c == L'"' || c == L'<' || c == L'>' || c == L'|')
        {
            return FALSE;
        }
    }
    return FALSE;       /* no end in sight */
}

static
BOOLEAN
PpCheckRules(
    _In_reads_(Count) PPAWPATHS_RULE Rules,
    _In_ ULONG Count)
{
    ULONG i, j, Length, FromLast, ToLast, Parts;
    UNICODE_STRING From, To, OtherFrom;

    for (i = 0; i < Count; i++)
    {
        /* My Documents itself stays where it is, only folders in it can go */
        if (!PpIsPlainPath(Rules[i].From, &Length, &FromLast, &Parts) || Parts < 2 ||
            !PpIsPlainPath(Rules[i].To, &Length, &ToLast, &Parts) || Parts < 2)
        {
            return FALSE;
        }

        /* A renamed file is given its last part by the file system, so that can't differ */
        RtlInitUnicodeString(&From, Rules[i].From + FromLast);
        RtlInitUnicodeString(&To, Rules[i].To + ToLast);
        if (!RtlEqualUnicodeString(&From, &To, TRUE))
            return FALSE;
    }

    /* A new place inside an old place would be a riddle */
    for (i = 0; i < Count; i++)
    {
        RtlInitUnicodeString(&To, Rules[i].To);
        for (j = 0; j < Count; j++)
        {
            RtlInitUnicodeString(&OtherFrom, Rules[j].From);
            if (PpIsIn(&OtherFrom, &To) || PpIsIn(&To, &OtherFrom))
                return FALSE;
        }
    }
    return TRUE;
}

NTSTATUS
PpGetSid(
    _In_ PEPROCESS Process,
    _Out_ PUNICODE_STRING Sid)
{
    PACCESS_TOKEN Token = PsReferencePrimaryToken(Process);
    PTOKEN_USER User = NULL;
    NTSTATUS Status;

    Status = SeQueryInformationToken(Token, TokenUser, (PVOID*)&User);
    PsDereferencePrimaryToken(Token);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = RtlConvertSidToUnicodeString(Sid, User->User.Sid, TRUE);
    ExFreePool(User);
    return Status;
}

/* The profile folder as Windows notes it down, "%SystemDrive%\Documents and Settings\Name".
   It is read here and not taken from the caller, so nobody can make rules for somebody else. */
static
NTSTATUS
PpOpenProfile(
    _In_ PCUNICODE_STRING Sid,
    _Out_ PFILE_OBJECT *Folder)
{
    static const WCHAR List[] =
        L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\";
    static const UNICODE_STRING Drive = RTL_CONSTANT_STRING(L"%SystemDrive%");
    static const UNICODE_STRING Root = RTL_CONSTANT_STRING(L"%SystemRoot%");
    UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"ProfileImagePath");
    DECLSPEC_ALIGN(8) UCHAR Buffer[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + 260 * sizeof(WCHAR)];
    PKEY_VALUE_PARTIAL_INFORMATION Value = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    PWSTR Names;
    UNICODE_STRING Name, Path;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle;
    ULONG Length;
    NTSTATUS Status;

    Names = ExAllocatePoolWithTag(PagedPool, 1024 * sizeof(WCHAR), PP_TAG);
    if (Names == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlInitEmptyUnicodeString(&Name, Names, 1024 * sizeof(WCHAR));

    RtlAppendUnicodeToString(&Name, List);
    RtlAppendUnicodeStringToString(&Name, Sid);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenKey(&Handle, KEY_QUERY_VALUE, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
        goto Done;
    Status = ZwQueryValueKey(Handle, &ValueName, KeyValuePartialInformation, Value, sizeof(Buffer), &Length);
    ZwClose(Handle);
    if (!NT_SUCCESS(Status))
        goto Done;
    if ((Value->Type != REG_SZ && Value->Type != REG_EXPAND_SZ) || (Value->DataLength & 1))
    {
        Status = STATUS_OBJECT_TYPE_MISMATCH;
        goto Done;
    }

    Path.Buffer = (PWSTR)Value->Data;
    Path.Length = Path.MaximumLength = (USHORT)Value->DataLength;
    while (Path.Length && Path.Buffer[Path.Length / sizeof(WCHAR) - 1] == UNICODE_NULL)
        Path.Length -= sizeof(WCHAR);

    Name.Length = 0;
    RtlAppendUnicodeToString(&Name, L"\\??\\");
    if (RtlPrefixUnicodeString(&Drive, &Path, TRUE))
    {
        UNICODE_STRING Letter;
        Letter.Buffer = (PWSTR)SharedUserData->NtSystemRoot;
        Letter.Length = Letter.MaximumLength = 2 * sizeof(WCHAR);
        RtlAppendUnicodeStringToString(&Name, &Letter);
        Path.Buffer += Drive.Length / sizeof(WCHAR);
        Path.Length -= Drive.Length;
    }
    else if (RtlPrefixUnicodeString(&Root, &Path, TRUE))
    {
        RtlAppendUnicodeToString(&Name, (PCWSTR)SharedUserData->NtSystemRoot);
        Path.Buffer += Root.Length / sizeof(WCHAR);
        Path.Length -= Root.Length;
    }
    RtlAppendUnicodeStringToString(&Name, &Path);

    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenFile(&Handle,
                        FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &ObjectAttributes,
                        &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
        goto Done;
    Status = ObReferenceObjectByHandle(Handle, 0, *IoFileObjectType, KernelMode, (PVOID*)Folder, NULL);
    ZwClose(Handle);

Done:
    ExFreePoolWithTag(Names, PP_TAG);
    return Status;
}

static
VOID
PpFreeUser(
    _In_ PPP_USER User)
{
    if (User->Volume != NULL)
        ObDereferenceObject(User->Volume);
    if (User->Profile.Buffer != NULL)
        ExFreePoolWithTag(User->Profile.Buffer, PP_TAG);
    if (User->Sid.Buffer != NULL)
        RtlFreeUnicodeString(&User->Sid);
    ExFreePoolWithTag(User, PP_TAG);
}

static
NTSTATUS
PpSetRules(
    _In_reads_(Count) PPAWPATHS_RULE Rules,
    _In_ ULONG Count)
{
    PFILE_OBJECT Folder = NULL;
    PPP_USER User, Old = NULL;
    PLIST_ENTRY Entry;
    ULONG Users = 0;
    NTSTATUS Status;

    if (!PpCheckRules(Rules, Count))
        return STATUS_INVALID_PARAMETER;

    User = ExAllocatePoolWithTag(PagedPool, FIELD_OFFSET(PP_USER, Rules[Count]), PP_TAG);
    if (User == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(User, FIELD_OFFSET(PP_USER, Rules));
    User->Count = Count;
    RtlCopyMemory(User->Rules, Rules, Count * sizeof(PAWPATHS_RULE));

    Status = PpGetSid(PsGetCurrentProcess(), &User->Sid);
    if (!NT_SUCCESS(Status))
    {
        User->Sid.Buffer = NULL;
        goto Fail;
    }

    if (Count != 0)
    {
        Status = PpOpenProfile(&User->Sid, &Folder);
        if (!NT_SUCCESS(Status))
            goto Fail;

        /* A profile in the root of a drive would leave nothing to compare */
        if (Folder->FileName.Length <= sizeof(WCHAR) || Folder->FileName.Buffer[0] != L'\\' ||
            Folder->FileName.Buffer[Folder->FileName.Length / sizeof(WCHAR) - 1] == L'\\')
        {
            Status = STATUS_OBJECT_PATH_SYNTAX_BAD;
            goto Fail;
        }
        User->Profile.Buffer = ExAllocatePoolWithTag(PagedPool, Folder->FileName.Length, PP_TAG);
        if (User->Profile.Buffer == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Fail;
        }
        User->Profile.MaximumLength = Folder->FileName.Length;
        RtlCopyUnicodeString(&User->Profile, &Folder->FileName);
        User->Volume = Folder->DeviceObject;
        ObReferenceObject(User->Volume);
        ObDereferenceObject(Folder);
        Folder = NULL;
    }

    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&PpLock, TRUE);
    for (Entry = PpUsers.Flink; Entry != &PpUsers; Entry = Entry->Flink, Users++)
    {
        PPP_USER Other = CONTAINING_RECORD(Entry, PP_USER, Link);
        if (RtlEqualUnicodeString(&Other->Sid, &User->Sid, TRUE))
        {
            Old = Other;
            RemoveEntryList(&Old->Link);
            break;
        }
    }
    if (Count != 0 && (Old != NULL || Users < PP_MAX_USERS))
    {
        InsertTailList(&PpUsers, &User->Link);
        User = NULL;
    }
    else if (Count != 0)
    {
        Status = STATUS_QUOTA_EXCEEDED;
    }
    ExReleaseResourceLite(&PpLock);
    KeLeaveCriticalRegion();

    if (Old != NULL)
        PpFreeUser(Old);
    if (User != NULL)
        PpFreeUser(User);
    return Status;

Fail:
    if (Folder != NULL)
        ObDereferenceObject(Folder);
    PpFreeUser(User);
    return Status;
}

/* START **********************************************************************/

static DRIVER_DISPATCH PpDispatch;

static
NTSTATUS
NTAPI
PpDispatch(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    ULONG Length = IrpSp->Parameters.DeviceIoControl.InputBufferLength;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG_PTR Written = 0;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (IrpSp->MajorFunction == IRP_MJ_CLEANUP)
    {
        PlForget(IrpSp->FileObject);
    }
    else if (IrpSp->MajorFunction == IRP_MJ_DEVICE_CONTROL)
    {
        switch (IrpSp->Parameters.DeviceIoControl.IoControlCode)
        {
            case IOCTL_PAWPATHS_SET_RULES:
                if (Length % sizeof(PAWPATHS_RULE) || Length / sizeof(PAWPATHS_RULE) > PAWPATHS_MAX_RULES)
                    Status = STATUS_INVALID_PARAMETER;
                else
                    Status = PpSetRules(Buffer, Length / sizeof(PAWPATHS_RULE));
                break;

            case IOCTL_PAWPATHS_WAKE:
                if (Length != sizeof(ULONGLONG))
                    Status = STATUS_INVALID_PARAMETER;
                else
                    Status = PlWake(IrpSp->FileObject, (HANDLE)(ULONG_PTR)*(PULONGLONG)Buffer, Irp->RequestorMode);
                break;

            case IOCTL_PAWPATHS_TAKE_PLACED:
                Status = PlTake(Buffer, IrpSp->Parameters.DeviceIoControl.OutputBufferLength, &Written);
                break;

            default:
                Status = STATUS_INVALID_DEVICE_REQUEST;
        }
    }

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Written;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

CODE_SEG("INIT")
NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING DeviceName = RTL_CONSTANT_STRING(PAWPATHS_DEVICE_NAME);
    UNICODE_STRING LinkName = RTL_CONSTANT_STRING(PAWPATHS_LINK_NAME);
    PDEVICE_OBJECT DeviceObject;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(RegistryPath);

    ExInitializeResourceLite(&PpLock);
    InitializeListHead(&PpUsers);
    PlPrepare();

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PpDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PpDispatch;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = PpDispatch;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = PpDispatch;
    /* No DriverUnload: a thread could be asking for the way */

    Status = IoCreateDevice(DriverObject, 0, &DeviceName, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = IoCreateSymbolicLink(&LinkName, &DeviceName);
    if (NT_SUCCESS(Status))
    {
        Status = PawSetPathGate(PpPathGate, PlFileNote);
        if (!NT_SUCCESS(Status))
            IoDeleteSymbolicLink(&LinkName);
    }
    if (!NT_SUCCESS(Status))
    {
        IoDeleteDevice(DeviceObject);
        return Status;
    }

    PlStart();
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
