/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     A network driver that takes PawOS down steps aside by itself
 *
 * Before a card is touched, a note goes onto the disk: system32\drivers\NAME.starting. After a quiet
 * minute, an orderly failure or a proper shutdown it is taken away again. Whoever finds it at the start knows that the PC
 * stopped halfway: the driver counts a strike and stays off this time, so that every second start works whatever happens.
 * After three strikes in a row it stays off until somebody asks: delete "Strikes" in its registry key, or tests/start-wifi.c.
 * A stick forgets its registry, so there the strikes are a file too: system32\drivers\NAME.strikes. Delete it to try again.
 * On a disc nothing can be written and nothing is guarded.
 *
 * The value Careful comes from a person or from start-wifi and beats all of it: 0 = always start, 1 = start once (then it is 2), 2 = stay off.
 */

#include <ntifs.h>
#include <graft/host.h>
#include <graft/guard.h>

#define QUIET_SECONDS 60
#define MOST_STRIKES  3

static WCHAR PathRoom[200];
static UNICODE_STRING Path = { 0, sizeof(PathRoom), PathRoom };
static BOOLEAN On, Noted, Stick;
static LONG Busy;
static LONG Left;
static KMUTEX Turn;
static KEVENT Stop;
static PETHREAD Watcher;

static HANDLE OpenKey(void)
{
    OBJECT_ATTRIBUTES oa;
    HANDLE Key;
    InitializeObjectAttributes(&oa, &Path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    return NT_SUCCESS(ZwOpenKey(&Key, KEY_READ | KEY_WRITE, &oa)) ? Key : NULL;
}
static ULONG Get(HANDLE Key, PCWSTR Name, ULONG Else)
{
    ULONG_PTR Room[8];
    PKEY_VALUE_PARTIAL_INFORMATION v = (PVOID)Room;
    UNICODE_STRING s;
    ULONG n;
    RtlInitUnicodeString(&s, Name);
    if (!NT_SUCCESS(ZwQueryValueKey(Key, &s, KeyValuePartialInformation, v, sizeof(Room), &n)) || v->Type != REG_DWORD) return Else;
    return *(PULONG)v->Data;
}
static void Set(HANDLE Key, PCWSTR Name, ULONG Value) /* 0: take it away */
{
    UNICODE_STRING s;
    RtlInitUnicodeString(&s, Name);
    if (Value) ZwSetValueKey(Key, &s, 0, REG_DWORD, &Value, sizeof(Value));
    else ZwDeleteValueKey(Key, &s);
}
/* The note is a small file: at a normal start drivers come before PawOS may write its registry onto the disk */
static HANDLE OpenNote(PCWSTR End, ULONG Disposition, ACCESS_MASK Access, ULONG Options)
{
    static WCHAR Room[260];                 /* only with Turn, or in DriverEntry */
    UNICODE_STRING Name = { 0, sizeof(Room), Room }, Service = Path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    HANDLE File;
    USHORT i;
    for (i = Path.Length / sizeof(WCHAR); i && Path.Buffer[i - 1] != L'\\'; i--) ;
    Service.Buffer += i;
    Service.Length -= i * sizeof(WCHAR);
    RtlAppendUnicodeToString(&Name, L"\\SystemRoot\\System32\\drivers\\");
    RtlAppendUnicodeStringToString(&Name, &Service);
    RtlAppendUnicodeToString(&Name, End);
    InitializeObjectAttributes(&oa, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    return NT_SUCCESS(ZwCreateFile(&File, Access | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, Disposition,
                                   Options | FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0)) ? File : NULL;
}
#define STARTING L".starting"
#define STRIKES  L".strikes"   /* only on a stick, which forgets its registry: one digit */
#define SATOUT   L".satout"    /* "it stayed off because of a note", for whoever wants to tell the person. Goes away after a good start */
static BOOLEAN NoteThere(void)
{
    HANDLE File = OpenNote(STARTING, FILE_OPEN, FILE_READ_ATTRIBUTES, 0);
    if (File) ZwClose(File);
    return File != NULL;
}
static void NoteAway(PCWSTR End)
{
    HANDLE File = OpenNote(End, FILE_OPEN, DELETE, FILE_DELETE_ON_CLOSE);
    if (File) ZwClose(File);
}
static ULONG ReadStrikes(void)
{
    HANDLE File = OpenNote(STRIKES, FILE_OPEN, GENERIC_READ, 0);
    IO_STATUS_BLOCK io;
    LARGE_INTEGER Start = { { 0 } };
    CHAR c = '0';
    if (!File) return 0;
    if (!NT_SUCCESS(ZwReadFile(File, NULL, NULL, NULL, &io, &c, 1, &Start, NULL)) || c < '0' || c > '9') c = '0';
    ZwClose(File);
    return c - '0';
}
static BOOLEAN WriteNote(PCWSTR End, PCSTR Text) /* all the way onto the disk */
{
    HANDLE Handle = OpenNote(End, FILE_OVERWRITE_IF, GENERIC_WRITE, FILE_WRITE_THROUGH);
    IO_STATUS_BLOCK io;
    PFILE_OBJECT File;
    if (!Handle) { DbgPrint("graft: couldn't leave the note for the next start\n"); return FALSE; }
    ZwWriteFile(Handle, NULL, NULL, NULL, &io, (PVOID)Text, (ULONG)strlen(Text), NULL, NULL);
    /* PawOS's kernel doesn't offer ZwFlushBuffersFile to drivers, so ask the file system itself */
    if (NT_SUCCESS(ObReferenceObjectByHandle(Handle, 0, *IoFileObjectType, KernelMode, (PVOID *)&File, NULL)))
    {
        PDEVICE_OBJECT Device = IoGetRelatedDeviceObject(File);
        KEVENT Event;
        PIRP Irp;
        KeInitializeEvent(&Event, NotificationEvent, FALSE);
        Irp = IoBuildSynchronousFsdRequest(IRP_MJ_FLUSH_BUFFERS, Device, NULL, 0, NULL, &Event, &io);
        if (Irp)
        {
            IoGetNextIrpStackLocation(Irp)->FileObject = File;
            if (IoCallDriver(Device, Irp) == STATUS_PENDING) KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        }
        ObDereferenceObject(File);
    }
    ZwClose(Handle);
    return TRUE;
}
/* Is that word among the start menu's options? */
static BOOLEAN Said(PCWSTR Word)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control"), Value = RTL_CONSTANT_STRING(L"SystemStartOptions");
    OBJECT_ATTRIBUTES oa;
    PKEY_VALUE_PARTIAL_INFORMATION v;
    BOOLEAN Is = FALSE;
    HANDLE Key;
    ULONG n;
    InitializeObjectAttributes(&oa, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&Key, KEY_READ, &oa))) return FALSE;
    v = ExAllocatePoolWithTag(PagedPool, 2048, 'drGG');
    if (v)
    {
        RtlZeroMemory(v, 2048);
        if (NT_SUCCESS(ZwQueryValueKey(Key, &Value, KeyValuePartialInformation, v, 2046, &n))) Is = wcsstr((PWSTR)v->Data, Word) != NULL;
        ExFreePoolWithTag(v, 'drGG');
    }
    ZwClose(Key);
    return Is;
}

/* All with Turn */
static void Note(BOOLEAN Starting)
{
    HANDLE Key;
    if (Noted == Starting) return;
    if (Starting) WriteNote(STARTING, "PawOS puts this file here while a driver starts and takes it away when all went well.\r\n");
    else
    {
        NoteAway(STARTING);
        NoteAway(SATOUT);
        if (Stick) NoteAway(STRIKES);
        else if ((Key = OpenKey())) { Set(Key, L"Strikes", 0); ZwClose(Key); }
    }
    Noted = Starting;
}

static VOID NTAPI Watch(PVOID Unused)
{
    LARGE_INTEGER Second;
    Second.QuadPart = -10000000LL;
    while (KeWaitForSingleObject(&Stop, Executive, KernelMode, FALSE, &Second) == STATUS_TIMEOUT)
    {
        KeWaitForSingleObject(&Turn, Executive, KernelMode, FALSE, NULL);
        if (Noted && !Busy && --Left <= 0) Note(FALSE);
        KeReleaseMutex(&Turn, FALSE);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* In DriverEntry. FALSE: don't start */
int host_guard_open(void *RegistryPath, int NeverMetAChip)
{
    ULONG Careful, Strikes;
    HANDLE Key, Thread;
    int May = 1;

    if (((PUNICODE_STRING)RegistryPath)->Length > sizeof(PathRoom)) return !NeverMetAChip;
    RtlCopyUnicodeString(&Path, RegistryPath);
    On = Noted = FALSE;
    Busy = 0;
    KeInitializeMutex(&Turn, 0);
    KeInitializeEvent(&Stop, NotificationEvent, FALSE);
    if (Said(L"NOGRAFT"))
    {
        DbgPrint("graft: NOGRAFT was said at the start, so this driver stays off\n");
        return 0;
    }
    if (!(Key = OpenKey())) return !NeverMetAChip;
    Careful = Get(Key, L"Careful", 99);
    Stick = Said(L"MININT"); /* a stick or disc keeps the registry in memory only */
    Strikes = Stick ? ReadStrikes() : Get(Key, L"Strikes", 0);
    if (Careful == 1 && !NoteThere())
    {
        Set(Key, L"Careful", 2);
        ZwFlushKey(Key);
        On = TRUE;
    }
    else if (Careful <= 2)
    {
        May = !Careful;
        if (Careful) Set(Key, L"Careful", 2);
        if (Strikes) Set(Key, L"Strikes", 0);
        NoteAway(STARTING);
    }
    else if (Stick && NeverMetAChip) May = 0;
    else if (NoteThere())
    {
        static CHAR Digit[] = "0";
        Strikes++;
        Digit[0] = (CHAR)('0' + min(Strikes, 9));
        if (Stick) WriteNote(STRIKES, Digit);
        else Set(Key, L"Strikes", Strikes); /* PawOS saves this by itself a little later: this start will work */
        WriteNote(SATOUT, Digit);
        NoteAway(STARTING);
        DbgPrint("graft: the PC stopped while this driver was starting. It stays off this time (strike %lu)\n", Strikes);
        May = 0;
    }
    else if (Strikes >= MOST_STRIKES) May = 0;
    else On = TRUE;
    ZwClose(Key);
    if (On)
    {
        if (NT_SUCCESS(PsCreateSystemThread(&Thread, SYNCHRONIZE, NULL, NULL, NULL, Watch, NULL)))
        {
            ObReferenceObjectByHandle(Thread, SYNCHRONIZE, NULL, KernelMode, (PVOID *)&Watcher, NULL);
            ZwClose(Thread);
        }
        else On = FALSE;
    }
    return May;
}

/* Around everything that may touch a card for the first time. PASSIVE_LEVEL */
void host_guard_busy(int Now)
{
    if (!On) return;
    KeWaitForSingleObject(&Turn, Executive, KernelMode, FALSE, NULL);
    Busy += Now ? 1 : -1;
    if (Now) Note(TRUE);
    Left = QUIET_SECONDS;
    KeReleaseMutex(&Turn, FALSE);
}
/* A proper shutdown. Also called when NT has crashed: then the note must stay */
void host_guard_shutdown(void)
{
    if (!On || KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    KeWaitForSingleObject(&Turn, Executive, KernelMode, FALSE, NULL);
    if (!Busy) Note(FALSE);
    KeReleaseMutex(&Turn, FALSE);
}
/* Before the driver leaves */
void host_guard_close(void)
{
    if (!On) return;
    On = FALSE;
    KeSetEvent(&Stop, IO_NO_INCREMENT, FALSE);
    if (Watcher) { KeWaitForSingleObject(Watcher, Executive, KernelMode, FALSE, NULL); ObDereferenceObject(Watcher); Watcher = NULL; }
    Note(FALSE);
}
