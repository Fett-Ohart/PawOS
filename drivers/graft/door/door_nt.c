/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     The door for programs, NT's half: \\.\PawCard0 and so on. Linux's half is kernel/door.c,
 *              include/graft/pawdoor.h says how a program uses it.
 */

#include <ntifs.h>
/* PawOS has these, its headers for drivers leave them out */
NTKERNELAPI PUCHAR NTAPI PsGetProcessImageFileName(PEPROCESS Process);
NTKERNELAPI NTSTATUS NTAPI IoCreateDriver(PUNICODE_STRING Name, PDRIVER_INITIALIZE Entry);
#include <pseh/pseh2.h>
#include <stdio.h>
#include <graft/host.h>
#include <graft/pawdoor.h>

#define DOOR_TAG 'dGrG'
#define MAX_DOORS 4

typedef struct { int Card; UNICODE_STRING Link; WCHAR LinkText[40]; } DOOR; /* a card's device extension */
/* An open handle, and what it shows to a program */
typedef struct { LIST_ENTRY All, Views; void *Linux; BOOLEAN Closing; } OPENED;
typedef struct { LIST_ENTRY Entry; PEPROCESS Process; PVOID Address; PMDL Mdl; struct kpi_map Map; } VIEW;

static PDEVICE_OBJECT Doors[MAX_DOORS];
static ULONG DoorCount;
static LIST_ENTRY AllOpened;
static ERESOURCE Lock;          /* guards AllOpened and every list of views */
static BOOLEAN Watching;

/* ---- What the Linux side asks for ---- */

size_t host_copy_user(void *to, const void *from, size_t n, int to_user)
{
    size_t left = n;
    if (KeGetCurrentIrql() > APC_LEVEL) return n;
    _SEH2_TRY
    {
        if (to_user) ProbeForWrite(to, n, 1); else ProbeForRead(from, n, 1);
        RtlCopyMemory(to, from, n);
        left = 0;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { left = n; }
    _SEH2_END;
    return left;
}

int host_thread_dying(void) { return PsIsThreadTerminating(PsGetCurrentThread()); }

/* ---- Memory that a program sees ---- */

static const MEMORY_CACHING_TYPE Kinds[] = { MmCached, MmNonCached, MmWriteCombined };

static void ViewHide(VIEW *v)
{
    KAPC_STATE Apc;
    BOOLEAN Other = v->Process != PsGetCurrentProcess();
    if (Other) KeStackAttachProcess(v->Process, &Apc);
    MmUnmapLockedPages(v->Address, v->Mdl);
    if (Other) KeUnstackDetachProcess(&Apc);
}
static void ViewFree(VIEW *v)
{
    if (v->Address) ViewHide(v);
    if (v->Mdl) ExFreePoolWithTag(v->Mdl, DOOR_TAG);
    kpi_door_unmap(&v->Map);
    ObDereferenceObject(v->Process);
    ExFreePoolWithTag(v, DOOR_TAG);
}

/* NT keeps its own note for each page of memory, "ordinary", and prefers that to what we ask for. So say it again */
static void SetKind(VIEW *v)
{
    PVOID List[64];
    ULONG i, n;
    for (i = 0; i < v->Map.count; i += n)
    {
        for (n = 0; n < RTL_NUMBER_OF(List) && i + n < v->Map.count; n++) List[n] = (PCHAR)v->Address + (SIZE_T)(i + n) * PAGE_SIZE;
        host_set_cache(List, n, v->Map.cache);
    }
}

static NTSTATUS Map(OPENED *o, struct pawdoor_map *m, HANDLE Pid, const char *Name)
{
    VIEW *v = ExAllocatePoolWithTag(NonPagedPool, sizeof(*v), DOOR_TAG);
    PPFN_NUMBER List;
    ULONG i;

    if (!v) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(v, sizeof(*v));
    m->address = 0;
    m->result = kpi_door_map(o->Linux, m->offset, m->size, HandleToULong(Pid), Name, &v->Map);
    if (m->result) { ExFreePoolWithTag(v, DOOR_TAG); return STATUS_SUCCESS; }
    v->Process = PsGetCurrentProcess();
    ObReferenceObject(v->Process);

    v->Mdl = ExAllocatePoolWithTag(NonPagedPool, sizeof(MDL) + v->Map.count * sizeof(PFN_NUMBER), DOOR_TAG);
    if (!v->Mdl) { ViewFree(v); return STATUS_INSUFFICIENT_RESOURCES; }
    MmInitializeMdl(v->Mdl, NULL, (SIZE_T)v->Map.count * PAGE_SIZE);
    v->Mdl->MdlFlags |= MDL_PAGES_LOCKED | (v->Map.is_io ? MDL_IO_SPACE : 0);
    List = MmGetMdlPfnArray(v->Mdl);
    for (i = 0; i < v->Map.count; i++) List[i] = (PFN_NUMBER)v->Map.pfns[i];

    _SEH2_TRY { v->Address = MmMapLockedPagesSpecifyCache(v->Mdl, UserMode, Kinds[v->Map.cache], NULL, FALSE, NormalPagePriority); }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { v->Address = NULL; }
    _SEH2_END;
    if (!v->Address) { ViewFree(v); return STATUS_NO_MEMORY; }
    if (v->Map.cache && !v->Map.is_io) SetKind(v);

    ExAcquireResourceExclusiveLite(&Lock, TRUE);
    if (o->Closing)
    {
        ExReleaseResourceLite(&Lock);
        ViewFree(v);
        return STATUS_INVALID_HANDLE;
    }
    InsertTailList(&o->Views, &v->Entry);
    m->address = (ULONG_PTR)v->Address;
    ExReleaseResourceLite(&Lock);
    return STATUS_SUCCESS;
}

/* Takes views off the list, then lets go of them without the lock. Address NULL: all. Process NULL: anybody's */
static ULONG Drop(OPENED *o, PEPROCESS Process, PVOID Address, BOOLEAN Closing)
{
    LIST_ENTRY Gone, *e, *Next;
    ULONG n = 0;

    InitializeListHead(&Gone);
    ExAcquireResourceExclusiveLite(&Lock, TRUE);
    if (Closing) o->Closing = TRUE;
    for (e = o->Views.Flink; e != &o->Views; e = Next)
    {
        VIEW *v = CONTAINING_RECORD(e, VIEW, Entry);
        Next = e->Flink;
        if ((Process && v->Process != Process) || (Address && v->Address != Address)) continue;
        RemoveEntryList(e);
        InsertTailList(&Gone, e);
        n++;
    }
    ExReleaseResourceLite(&Lock);
    while (!IsListEmpty(&Gone)) ViewFree(CONTAINING_RECORD(RemoveHeadList(&Gone), VIEW, Entry));
    return n;
}

/*
 * A program may end while another one still has its handle (it can be passed on). Its memory goes away then, so
 * our views in it have to go first. NT calls this in the last thread of the dying program.
 */
static VOID NTAPI ProcessEnds(HANDLE Parent, HANDLE Id, BOOLEAN Create)
{
    PEPROCESS Me = PsGetCurrentProcess();
    LIST_ENTRY Gone, *f, *e, *Next;

    if (Create || Id != PsGetCurrentProcessId()) return;
    InitializeListHead(&Gone);
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&Lock, TRUE);
    for (f = AllOpened.Flink; f != &AllOpened; f = f->Flink)
    {
        OPENED *o = CONTAINING_RECORD(f, OPENED, All);
        for (e = o->Views.Flink; e != &o->Views; e = Next)
        {
            Next = e->Flink;
            if (CONTAINING_RECORD(e, VIEW, Entry)->Process != Me) continue;
            RemoveEntryList(e);
            InsertTailList(&Gone, e);
        }
    }
    ExReleaseResourceLite(&Lock);
    while (!IsListEmpty(&Gone)) ViewFree(CONTAINING_RECORD(RemoveHeadList(&Gone), VIEW, Entry));
    KeLeaveCriticalRegion();
}

/* ---- Open, ask, close ---- */

static NTSTATUS Open(DOOR *Door, PFILE_OBJECT File)
{
    static const UNICODE_STRING CardNode = RTL_CONSTANT_STRING(L"\\card");
    OPENED *o;
    BOOLEAN Card = FALSE;
    int e;

    if (File->FileName.Length)
    {
        if (!RtlEqualUnicodeString(&File->FileName, &CardNode, TRUE)) return STATUS_OBJECT_NAME_NOT_FOUND;
        Card = TRUE;
    }
    o = ExAllocatePoolWithTag(NonPagedPool, sizeof(*o), DOOR_TAG);
    if (!o) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(o, sizeof(*o));
    InitializeListHead(&o->Views);
    e = kpi_door_open(Door->Card, Card, HandleToULong(PsGetCurrentProcessId()), (const char *)PsGetProcessImageFileName(PsGetCurrentProcess()), &o->Linux);
    if (e)
    {
        ExFreePoolWithTag(o, DOOR_TAG);
        return e == -19 ? STATUS_OBJECT_NAME_NOT_FOUND : e == -12 ? STATUS_INSUFFICIENT_RESOURCES : STATUS_UNSUCCESSFUL;
    }
    File->FsContext = o;
    ExAcquireResourceExclusiveLite(&Lock, TRUE);
    InsertTailList(&AllOpened, &o->All);
    ExReleaseResourceLite(&Lock);
    return STATUS_SUCCESS;
}

static NTSTATUS Ask(DOOR *Door, OPENED *o, PIO_STACK_LOCATION s, PVOID Buffer, PULONG_PTR Done)
{
    ULONG In = s->Parameters.DeviceIoControl.InputBufferLength, Out = s->Parameters.DeviceIoControl.OutputBufferLength;
    HANDLE Pid = PsGetCurrentProcessId();
    const char *Name = (const char *)PsGetProcessImageFileName(PsGetCurrentProcess());
    NTSTATUS Status;

    switch (s->Parameters.DeviceIoControl.IoControlCode)
    {
    case IOCTL_PAWDOOR_IOCTL:
    {
        struct pawdoor_ioctl *c = Buffer;
        if (In < sizeof(*c) || Out < sizeof(*c)) return STATUS_BUFFER_TOO_SMALL;
        c->result = (int)kpi_door_ioctl(o->Linux, c->request, c->argument, HandleToULong(Pid), Name);
        *Done = sizeof(*c);
        return STATUS_SUCCESS;
    }
    case IOCTL_PAWDOOR_MAP:
        if (In < sizeof(struct pawdoor_map) || Out < sizeof(struct pawdoor_map)) return STATUS_BUFFER_TOO_SMALL;
        Status = Map(o, Buffer, Pid, Name);
        if (NT_SUCCESS(Status)) *Done = sizeof(struct pawdoor_map);
        return Status;
    case IOCTL_PAWDOOR_UNMAP:
    {
        struct pawdoor_map *m = Buffer;
        if (In < sizeof(*m) || Out < sizeof(*m)) return STATUS_BUFFER_TOO_SMALL;
        m->result = m->address && Drop(o, PsGetCurrentProcess(), (PVOID)(ULONG_PTR)m->address, FALSE) ? 0 : -22;
        *Done = sizeof(*m);
        return STATUS_SUCCESS;
    }
    case IOCTL_PAWDOOR_INFO:
        if (Out < sizeof(struct pawdoor_info)) return STATUS_BUFFER_TOO_SMALL;
        if (kpi_door_info(Door->Card, Buffer)) return STATUS_NO_SUCH_DEVICE;
        *Done = sizeof(struct pawdoor_info);
        return STATUS_SUCCESS;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS NTAPI Dispatch(PDEVICE_OBJECT Device, PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    DOOR *Door = Device->DeviceExtension;
    OPENED *o = s->FileObject ? s->FileObject->FsContext : NULL;
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;

    Irp->IoStatus.Information = 0;
    if (Door)
    {
        KeEnterCriticalRegion(); /* nobody may freeze this thread while it holds the driver's locks */
        switch (s->MajorFunction)
        {
        case IRP_MJ_CREATE:
            Status = IoIs32bitProcess(Irp) ? STATUS_NOT_SUPPORTED : Open(Door, s->FileObject);
            break;
        case IRP_MJ_DEVICE_CONTROL:
            Status = IoIs32bitProcess(Irp) ? STATUS_NOT_SUPPORTED : Ask(Door, o, s, Irp->AssociatedIrp.SystemBuffer, &Irp->IoStatus.Information);
            break;
        case IRP_MJ_CLEANUP: /* the last handle is gone */
            Drop(o, NULL, NULL, TRUE);
            Status = STATUS_SUCCESS;
            break;
        case IRP_MJ_CLOSE:   /* and the last call is over */
            ExAcquireResourceExclusiveLite(&Lock, TRUE);
            RemoveEntryList(&o->All);
            ExReleaseResourceLite(&Lock);
            kpi_door_close(o->Linux);
            ExFreePoolWithTag(o, DOOR_TAG);
            Status = STATUS_SUCCESS;
            break;
        }
        KeLeaveCriticalRegion();
    }
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* ---- Start and stop ---- */

static void Hang(PDRIVER_OBJECT Driver)
{
    struct pawdoor_info Info;
    PDEVICE_OBJECT Device;
    WCHAR Text[40];
    UNICODE_STRING Name;
    DOOR *Door;
    char Line[100];
    ULONG n;

    Driver->MajorFunction[IRP_MJ_CREATE] = Driver->MajorFunction[IRP_MJ_CLEANUP] = Driver->MajorFunction[IRP_MJ_CLOSE] =
        Driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = Dispatch;
    while (DoorCount < MAX_DOORS && !kpi_door_info(DoorCount, &Info))
    {
        NTSTATUS Status = STATUS_OBJECT_NAME_COLLISION;
        for (n = 0; n < 16 && Status == STATUS_OBJECT_NAME_COLLISION; n++) /* another graft may have the first ones */
        {
            _snwprintf(Text, RTL_NUMBER_OF(Text), L"\\Device\\PawCard%u", n);
            RtlInitUnicodeString(&Name, Text);
            Status = IoCreateDevice(Driver, sizeof(DOOR), &Name, FILE_DEVICE_VIDEO, FILE_DEVICE_SECURE_OPEN, FALSE, &Device);
        }
        if (!NT_SUCCESS(Status)) return;
        Door = Device->DeviceExtension;
        Door->Card = DoorCount;
        _snwprintf(Door->LinkText, RTL_NUMBER_OF(Door->LinkText), L"\\DosDevices\\PawCard%u", n - 1);
        RtlInitUnicodeString(&Door->Link, Door->LinkText);
        IoCreateSymbolicLink(&Door->Link, &Name);
        Doors[DoorCount++] = Device;
        Device->Flags &= ~DO_DEVICE_INITIALIZING;
        _snprintf(Line, sizeof(Line) - 1, "graft: programs find %s at \\\\.\\PawCard%u\n", Info.driver, n - 1);
        Line[sizeof(Line) - 1] = 0;
        host_log(Line);
    }
}

static NTSTATUS NTAPI OwnEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING Path) { Hang(Driver); return STATUS_SUCCESS; }

int door_start(void *Driver)
{
    InitializeListHead(&AllOpened);
    ExInitializeResourceLite(&Lock);
    if (!NT_SUCCESS(PsSetCreateProcessNotifyRoutine(ProcessEnds, FALSE)))
    {
        ExDeleteResourceLite(&Lock);
        host_log("graft: no door for programs, NT can't tell when one ends\n");
        return -1;
    }
    Watching = TRUE;
    if (Driver) Hang(Driver); else IoCreateDriver(NULL, OwnEntry);
    return DoorCount ? 0 : -1;
}

/* NT only comes here when nobody has a handle any more */
void door_end(void)
{
    if (!Watching) return;
    Watching = FALSE;
    while (DoorCount)
    {
        PDEVICE_OBJECT Device = Doors[--DoorCount];
        IoDeleteSymbolicLink(&((DOOR *)Device->DeviceExtension)->Link);
        IoDeleteDevice(Device);
    }
    PsSetCreateProcessNotifyRoutine(ProcessEnds, TRUE);
    ExDeleteResourceLite(&Lock);
}
