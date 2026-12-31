/*
 * PROJECT:     PawOS tidy folders
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Notes which files and folders an installer makes
 *
 * An installer is a program that was started from somewhere else than Windows, Program Files, a
 * Steam library or AppData\Local (Temp counts as somewhere else), or it is msiexec. Everything it starts counts as part of it, apart from the
 * programs it has just installed. Nothing else is noted.
 *
 * For a folder the installer made itself one line is enough, whatever is in it. So the notes stay
 * short. They wait in memory until all parts of the installer are closed. pawshelf.exe then
 * fetches them, keeps those that belong to an entry in "Add or Remove Programs" and drops the
 * rest. A user only gets the notes about their own installers.
 */

#include "private.h"

#define NDEBUG
#include <debug.h>

#define PL_MAX_INSTALLERS   64
#define PL_MAX_NOTES        2048
#define PL_MAX_TEXT         (256 * 1024)    /* bytes, for the names of one installer */

typedef struct _PL_NOTE
{
    LIST_ENTRY Link;
    PDEVICE_OBJECT Volume;      /* referenced */
    BOOLEAN IsFolder;
    USHORT Maker;
    UNICODE_STRING Path;
    WCHAR Buffer[ANYSIZE_ARRAY];
} PL_NOTE, *PPL_NOTE;

typedef struct _PL_INSTALLER
{
    LIST_ENTRY Link;
    LIST_ENTRY Notes;
    UNICODE_STRING Sid;
    ULONG Running;              /* programs that belong to it */
    USHORT LastNumber;
    ULONG Count;
    ULONG Text;
    BOOLEAN NotAll;
} PL_INSTALLER, *PPL_INSTALLER;

typedef struct _PL_PROGRAM
{
    LIST_ENTRY Link;
    HANDLE Id;
    USHORT Number;              /* tells the parts of one installer apart, never 0 */
    PPL_INSTALLER Installer;
} PL_PROGRAM, *PPL_PROGRAM;

typedef struct _PL_LISTENER
{
    LIST_ENTRY Link;
    PKEVENT Event;
    UNICODE_STRING Sid;
} PL_LISTENER, *PPL_LISTENER;

static ERESOURCE PlLock;
static LIST_ENTRY PlInstallers;     /* the oldest first */
static LIST_ENTRY PlPrograms;
static LIST_ENTRY PlListeners;
static ULONG PlInstallerCount;

static
VOID
PlEnter(
    _In_ BOOLEAN Exclusive)
{
    KeEnterCriticalRegion();
    if (Exclusive)
        ExAcquireResourceExclusiveLite(&PlLock, TRUE);
    else
        ExAcquireResourceSharedLite(&PlLock, TRUE);
}

static
VOID
PlLeave(VOID)
{
    ExReleaseResourceLite(&PlLock);
    KeLeaveCriticalRegion();
}

/* It is in no list any more */
static
VOID
PlFree(
    _In_ PPL_INSTALLER Installer)
{
    while (!IsListEmpty(&Installer->Notes))
    {
        PPL_NOTE Note = CONTAINING_RECORD(RemoveHeadList(&Installer->Notes), PL_NOTE, Link);
        ObDereferenceObject(Note->Volume);
        ExFreePoolWithTag(Note, PP_TAG);
    }
    RtlFreeUnicodeString(&Installer->Sid);
    ExFreePoolWithTag(Installer, PP_TAG);
}

/* PROGRAMS THAT START AND END ************************************************/

/* "\Device\HarddiskVolume1\Program Files\x.exe" -> "\Program Files\x.exe" */
static
BOOLEAN
PlSkipDevice(
    _In_ PCUNICODE_STRING Image,
    _Out_ PUNICODE_STRING Path)
{
    static const UNICODE_STRING Device = RTL_CONSTANT_STRING(L"\\Device\\");
    USHORT i;

    if (!RtlPrefixUnicodeString(&Device, Image, TRUE))
        return FALSE;
    for (i = Device.Length / sizeof(WCHAR); i < Image->Length / sizeof(WCHAR); i++)
    {
        if (Image->Buffer[i] == L'\\')
        {
            Path->Buffer = Image->Buffer + i;
            Path->Length = Path->MaximumLength = Image->Length - i * sizeof(WCHAR);
            return TRUE;
        }
    }
    return FALSE;
}

static
BOOLEAN
PlContains(
    _In_ PCUNICODE_STRING Text,
    _In_ PCUNICODE_STRING Part)
{
    UNICODE_STRING Rest = *Text;

    for (; Rest.Length >= Part->Length; Rest.Buffer++, Rest.Length -= sizeof(WCHAR))
    {
        if (RtlPrefixUnicodeString(Part, &Rest, TRUE))
            return TRUE;
    }
    return FALSE;
}

typedef enum _PL_KIND
{
    PlInstalled,    /* lives where installed programs live */
    PlHelper,       /* a part of Windows: what it does, it does for the program that started it */
    PlStranger
} PL_KIND;

static
PL_KIND
PlKindOf(
    _In_opt_ PCUNICODE_STRING Image)
{
    static const UNICODE_STRING Programs = RTL_CONSTANT_STRING(L"\\Program Files\\");
    static const UNICODE_STRING Programs32 = RTL_CONSTANT_STRING(L"\\Program Files (x86)\\");
    static const UNICODE_STRING Steam = RTL_CONSTANT_STRING(L"\\steamapps\\");
    static const UNICODE_STRING Local = RTL_CONSTANT_STRING(L"\\AppData\\Local\\");
    static const UNICODE_STRING Temp = RTL_CONSTANT_STRING(L"\\AppData\\Local\\Temp\\");
    static const UNICODE_STRING Installer = RTL_CONSTANT_STRING(L"\\msiexec.exe");
    UNICODE_STRING Path, Root, End;

    if (Image == NULL || !PlSkipDevice(Image, &Path))
        return PlHelper;
    if (RtlPrefixUnicodeString(&Programs, &Path, TRUE) || RtlPrefixUnicodeString(&Programs32, &Path, TRUE) ||
        PlContains(&Path, &Steam) || (PlContains(&Path, &Local) && !PlContains(&Path, &Temp)))
    {
        return PlInstalled;
    }

    RtlInitUnicodeString(&Root, (PCWSTR)SharedUserData->NtSystemRoot + 2);
    if (!PpIsIn(&Root, &Path))
        return PlStranger;
    End.Length = End.MaximumLength = Installer.Length;
    if (Path.Length < End.Length)
        return PlHelper;
    End.Buffer = Path.Buffer + (Path.Length - End.Length) / sizeof(WCHAR);
    return RtlEqualUnicodeString(&End, &Installer, TRUE) ? PlStranger : PlHelper;
}

static
PPL_PROGRAM
PlFind(
    _In_ HANDLE Id)
{
    PLIST_ENTRY Entry;

    for (Entry = PlPrograms.Flink; Entry != &PlPrograms; Entry = Entry->Flink)
    {
        PPL_PROGRAM Program = CONTAINING_RECORD(Entry, PL_PROGRAM, Link);
        if (Program->Id == Id)
            return Program;
    }
    return NULL;
}

/* Notes nobody fetched make room for new ones */
static
BOOLEAN
PlMakeRoom(VOID)
{
    PLIST_ENTRY Entry;

    if (PlInstallerCount < PL_MAX_INSTALLERS)
        return TRUE;
    for (Entry = PlInstallers.Flink; Entry != &PlInstallers; Entry = Entry->Flink)
    {
        PPL_INSTALLER Installer = CONTAINING_RECORD(Entry, PL_INSTALLER, Link);
        if (Installer->Running == 0)
        {
            RemoveEntryList(&Installer->Link);
            PlInstallerCount--;
            PlFree(Installer);
            return TRUE;
        }
    }
    return FALSE;
}

static
VOID
PlProgramStarts(
    _In_ PEPROCESS Process,
    _In_ HANDLE Id,
    _In_ PPS_CREATE_NOTIFY_INFO Info)
{
    PL_KIND Kind = PlKindOf(Info->ImageFileName);
    PPL_INSTALLER Installer = NULL;
    PPL_PROGRAM Program, Parent;

    if (Kind == PlInstalled || (Kind == PlHelper && IsListEmpty(&PlPrograms)))
        return;

    Program = ExAllocatePoolWithTag(PagedPool, sizeof(*Program), PP_TAG);
    if (Program == NULL)
        return;
    Program->Id = Id;

    PlEnter(TRUE);
    Parent = PlFind(Info->ParentProcessId);
    if (Parent != NULL)
    {
        Installer = Parent->Installer;
    }
    else if (Kind == PlStranger && PlMakeRoom())
    {
        Installer = ExAllocatePoolWithTag(PagedPool, sizeof(*Installer), PP_TAG);
        if (Installer != NULL)
        {
            RtlZeroMemory(Installer, sizeof(*Installer));
            InitializeListHead(&Installer->Notes);
            if (NT_SUCCESS(PpGetSid(Process, &Installer->Sid)))
            {
                InsertTailList(&PlInstallers, &Installer->Link);
                PlInstallerCount++;
            }
            else
            {
                ExFreePoolWithTag(Installer, PP_TAG);
                Installer = NULL;
            }
        }
    }
    if (Installer != NULL)
    {
        Installer->Running++;
        Program->Installer = Installer;
        if (Installer->LastNumber < MAXUSHORT)
            Installer->LastNumber++;
        Program->Number = Installer->LastNumber;
        InsertTailList(&PlPrograms, &Program->Link);
        Program = NULL;
    }
    PlLeave();

    if (Program != NULL)
        ExFreePoolWithTag(Program, PP_TAG);
}

static
VOID
PlProgramEnds(
    _In_ HANDLE Id)
{
    PPL_INSTALLER Installer, Empty = NULL;
    PPL_PROGRAM Program;
    PLIST_ENTRY Entry;

    if (IsListEmpty(&PlPrograms))
        return;

    PlEnter(TRUE);
    Program = PlFind(Id);
    if (Program != NULL)
    {
        RemoveEntryList(&Program->Link);
        Installer = Program->Installer;
        if (--Installer->Running == 0)
        {
            if (Installer->Count == 0)
            {
                RemoveEntryList(&Installer->Link);
                PlInstallerCount--;
                Empty = Installer;
            }
            else
            {
                for (Entry = PlListeners.Flink; Entry != &PlListeners; Entry = Entry->Flink)
                {
                    PPL_LISTENER Listener = CONTAINING_RECORD(Entry, PL_LISTENER, Link);
                    if (RtlEqualUnicodeString(&Listener->Sid, &Installer->Sid, TRUE))
                        KeSetEvent(Listener->Event, IO_NO_INCREMENT, FALSE);
                }
            }
        }
    }
    PlLeave();

    if (Program != NULL)
        ExFreePoolWithTag(Program, PP_TAG);
    if (Empty != NULL)
        PlFree(Empty);
}

static
VOID
NTAPI
PlProcessNotify(
    _Inout_ PEPROCESS Process,
    _In_ HANDLE ProcessId,
    _Inout_opt_ PPS_CREATE_NOTIFY_INFO CreateInfo)
{
    if (CreateInfo != NULL)
        PlProgramStarts(Process, ProcessId, CreateInfo);
    else
        PlProgramEnds(ProcessId);
}

/* THE NOTES ******************************************************************/

VOID
NTAPI
PlFileNote(
    _In_ PDEVICE_OBJECT Volume,
    _In_opt_ PCUNICODE_STRING Folder,
    _In_ PCUNICODE_STRING Name,
    _In_ BOOLEAN IsFolder)
{
    PPL_INSTALLER Installer;
    PPL_PROGRAM Program;
    PLIST_ENTRY Entry;
    PPL_NOTE Note;
    ULONG Length, i;

    if (IsListEmpty(&PlPrograms))
        return;
    PlEnter(FALSE);
    Program = PlFind(PsGetCurrentProcessId());
    PlLeave();
    /* The program is the one that is running here, so it can't end in the meantime */
    if (Program == NULL)
        return;
    Installer = Program->Installer;

    Length = (Folder ? Folder->Length + sizeof(WCHAR) : 0) + Name->Length;
    if (Length > MAXUSHORT - sizeof(WCHAR))
        return;
    Note = ExAllocatePoolWithTag(PagedPool, FIELD_OFFSET(PL_NOTE, Buffer) + Length, PP_TAG);
    if (Note == NULL)
        return;
    RtlInitEmptyUnicodeString(&Note->Path, Note->Buffer, (USHORT)Length);
    if (Folder != NULL)
    {
        RtlCopyUnicodeString(&Note->Path, Folder);
        if (Folder->Buffer[Folder->Length / sizeof(WCHAR) - 1] != L'\\')
            RtlAppendUnicodeToString(&Note->Path, L"\\");
    }
    RtlAppendUnicodeStringToString(&Note->Path, Name);
    while (Note->Path.Length > sizeof(WCHAR) && Note->Buffer[Note->Path.Length / sizeof(WCHAR) - 1] == L'\\')
        Note->Path.Length -= sizeof(WCHAR);
    Note->Volume = Volume;
    Note->Maker = Program->Number;
    Note->IsFolder = IsFolder;

    /* The second stream of a file isn't a file of its own */
    for (i = 0; i < Note->Path.Length / sizeof(WCHAR); i++)
    {
        if (Note->Buffer[i] == L':')
            goto Done;
    }

    PlEnter(TRUE);
    for (Entry = Installer->Notes.Flink; Entry != &Installer->Notes; Entry = Entry->Flink)
    {
        PPL_NOTE Other = CONTAINING_RECORD(Entry, PL_NOTE, Link);
        if (Other->Volume == Volume &&
            (Other->IsFolder ? PpIsIn(&Other->Path, &Note->Path)
                             : RtlEqualUnicodeString(&Other->Path, &Note->Path, TRUE)))
        {
            break;
        }
    }
    if (Entry == &Installer->Notes)
    {
        if (Installer->Count < PL_MAX_NOTES && Installer->Text + Note->Path.Length <= PL_MAX_TEXT)
        {
            ObReferenceObject(Volume);
            InsertTailList(&Installer->Notes, &Note->Link);
            Installer->Count++;
            Installer->Text += Note->Path.Length;
            Note = NULL;
        }
        else
        {
            Installer->NotAll = TRUE;
        }
    }
    PlLeave();

Done:
    if (Note != NULL)
        ExFreePoolWithTag(Note, PP_TAG);
}

/* FOR PAWSHELF ***************************************************************/

NTSTATUS
PlWake(
    _In_ PFILE_OBJECT FileObject,
    _In_ HANDLE EventHandle,
    _In_ KPROCESSOR_MODE Mode)
{
    PPL_LISTENER Listener;
    PLIST_ENTRY Entry;
    NTSTATUS Status;

    Listener = ExAllocatePoolWithTag(PagedPool, sizeof(*Listener), PP_TAG);
    if (Listener == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = PpGetSid(PsGetCurrentProcess(), &Listener->Sid);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Listener, PP_TAG);
        return Status;
    }
    Status = ObReferenceObjectByHandle(EventHandle, EVENT_MODIFY_STATE, *ExEventObjectType, Mode, (PVOID*)&Listener->Event, NULL);
    if (!NT_SUCCESS(Status))
    {
        RtlFreeUnicodeString(&Listener->Sid);
        ExFreePoolWithTag(Listener, PP_TAG);
        return Status;
    }

    PlEnter(TRUE);
    if (FileObject->FsContext != NULL)
    {
        Status = STATUS_ALREADY_REGISTERED;
    }
    else
    {
        FileObject->FsContext = Listener;
        InsertTailList(&PlListeners, &Listener->Link);
        /* Something may be waiting already */
        for (Entry = PlInstallers.Flink; Entry != &PlInstallers; Entry = Entry->Flink)
        {
            PPL_INSTALLER Installer = CONTAINING_RECORD(Entry, PL_INSTALLER, Link);
            if (Installer->Running == 0 && RtlEqualUnicodeString(&Listener->Sid, &Installer->Sid, TRUE))
                KeSetEvent(Listener->Event, IO_NO_INCREMENT, FALSE);
        }
        Listener = NULL;
    }
    PlLeave();

    if (Listener != NULL)
    {
        ObDereferenceObject(Listener->Event);
        RtlFreeUnicodeString(&Listener->Sid);
        ExFreePoolWithTag(Listener, PP_TAG);
    }
    return Status;
}

VOID
PlForget(
    _In_ PFILE_OBJECT FileObject)
{
    PPL_LISTENER Listener;

    PlEnter(TRUE);
    Listener = FileObject->FsContext;
    FileObject->FsContext = NULL;
    if (Listener != NULL)
        RemoveEntryList(&Listener->Link);
    PlLeave();

    if (Listener != NULL)
    {
        ObDereferenceObject(Listener->Event);
        RtlFreeUnicodeString(&Listener->Sid);
        ExFreePoolWithTag(Listener, PP_TAG);
    }
}

NTSTATUS
PlTake(
    _Out_writes_bytes_to_(Length, *Written) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG_PTR Written)
{
    PPAWPATHS_PLACED Placed = Buffer;
    PPL_INSTALLER Installer = NULL;
    PDEVICE_OBJECT Volume = NULL;
    UNICODE_STRING Sid, Drive = { 0, 0, NULL };
    PLIST_ENTRY Entry;
    ULONG Room, At = 0;
    NTSTATUS Status;

    /* Big enough for all there can be: every name also gets its maker, its drive, a mark and a zero */
    *Written = 0;
    if (Length < PAWPATHS_PLACED_SIZE)
        return STATUS_BUFFER_TOO_SMALL;
    Status = PpGetSid(PsGetCurrentProcess(), &Sid);
    if (!NT_SUCCESS(Status))
        return Status;

    PlEnter(TRUE);
    for (Entry = PlInstallers.Flink; Entry != &PlInstallers; Entry = Entry->Flink)
    {
        PPL_INSTALLER Other = CONTAINING_RECORD(Entry, PL_INSTALLER, Link);
        if (Other->Running == 0 && RtlEqualUnicodeString(&Other->Sid, &Sid, TRUE))
        {
            Installer = Other;
            RemoveEntryList(&Installer->Link);
            PlInstallerCount--;
            break;
        }
    }
    PlLeave();
    RtlFreeUnicodeString(&Sid);
    if (Installer == NULL)
        return STATUS_NO_MORE_ENTRIES;

    /* It is ours alone now, so the drives can be asked for their letters without the lock */
    Placed->NotAll = Installer->NotAll;
    Room = (Length - FIELD_OFFSET(PAWPATHS_PLACED, Names)) / sizeof(WCHAR) - 1;
    for (Entry = Installer->Notes.Flink; Entry != &Installer->Notes; Entry = Entry->Flink)
    {
        PPL_NOTE Note = CONTAINING_RECORD(Entry, PL_NOTE, Link);
        ULONG DriveLength, PathLength = Note->Path.Length / sizeof(WCHAR);

        if (Note->Volume != Volume)
        {
            if (Drive.Buffer != NULL)
                ExFreePool(Drive.Buffer);
            Volume = Note->Volume;
            if (!NT_SUCCESS(IoVolumeDeviceToDosName(Volume, &Drive)))
                RtlZeroMemory(&Drive, sizeof(Drive));
        }
        DriveLength = Drive.Length / sizeof(WCHAR);
        if (DriveLength == 0)
            continue;       /* pulled out, or it never had a letter */
        if (At + DriveLength + PathLength + 3 > Room)
        {
            Placed->NotAll = TRUE;
            break;
        }
        Placed->Names[At++] = Note->Maker;
        RtlCopyMemory(&Placed->Names[At], Drive.Buffer, Drive.Length);
        At += DriveLength;
        RtlCopyMemory(&Placed->Names[At], Note->Buffer, Note->Path.Length);
        At += PathLength;
        if (Note->IsFolder && Placed->Names[At - 1] != L'\\')
            Placed->Names[At++] = L'\\';
        Placed->Names[At++] = UNICODE_NULL;
    }
    if (Drive.Buffer != NULL)
        ExFreePool(Drive.Buffer);
    Placed->Names[At++] = UNICODE_NULL;
    *Written = FIELD_OFFSET(PAWPATHS_PLACED, Names[At]);
    PlFree(Installer);
    return STATUS_SUCCESS;
}

CODE_SEG("INIT")
VOID
PlPrepare(VOID)
{
    ExInitializeResourceLite(&PlLock);
    InitializeListHead(&PlInstallers);
    InitializeListHead(&PlPrograms);
    InitializeListHead(&PlListeners);
}

CODE_SEG("INIT")
VOID
PlStart(VOID)
{
    NTSTATUS Status;

    /* Without it there are no notes, the rest works all the same */
    Status = PsSetCreateProcessNotifyRoutineEx(PlProcessNotify, FALSE);
    if (!NT_SUCCESS(Status))
        DPRINT1("Can't follow installers: 0x%08lx\n", Status);
}
