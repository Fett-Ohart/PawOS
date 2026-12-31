/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Linux's Bluetooth with an adapter behind a serial port. In a virtual PC that port leads to a pretend
 *              Bluetooth world (tests/btworld.py). For tests, not on the disc. Start and stop it like a service.
 *              Registry value "Port" next to ImagePath: which serial port, normally \Device\Serial0
 */

#include <ntifs.h>
#include <ntddser.h>
#include <stdio.h>
#include <graft/host_bt.h>

typedef struct { LIST_ENTRY Entry; ULONG Count; UCHAR Bytes[1]; } PACKET;

static HANDLE Port;
static PKTHREAD Threads[2];
static LIST_ENTRY Out;
static KSPIN_LOCK OutLock;
static KSEMAPHORE OutCount;
static KEVENT Stop;
static void *Adapter;
static LARGE_INTEGER Zero; /* a serial port has no places, but NT wants one named */

static void Say(const char *Format, ...)
{
    char Line[200];
    va_list a;
    va_start(a, Format);
    _vsnprintf(Line, sizeof(Line) - 1, Format, a);
    Line[sizeof(Line) - 1] = 0;
    va_end(a);
    host_log(Line);
}

void host_bt_wire_send(void *host, const void *packet, h_u32 count)
{
    PACKET *p = ExAllocatePoolWithTag(NonPagedPool, sizeof(*p) + count, 'tBrG');
    if (!p) return;
    p->Count = count;
    RtlCopyMemory(p->Bytes, packet, count);
    ExInterlockedInsertTailList(&Out, &p->Entry, &OutLock);
    KeReleaseSemaphore(&OutCount, 0, 1, FALSE);
}

static VOID NTAPI Writer(PVOID Nothing)
{
    PVOID Wait[2] = { &Stop, &OutCount };
    HANDLE Event;
    IO_STATUS_BLOCK Io;
    PLIST_ENTRY e;

    ZwCreateEvent(&Event, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE);
    while (KeWaitForMultipleObjects(2, Wait, WaitAny, Executive, KernelMode, FALSE, NULL, NULL) == STATUS_WAIT_1)
    {
        PACKET *p;
        NTSTATUS Status;
        e = ExInterlockedRemoveHeadList(&Out, &OutLock);
        if (!e) continue;
        p = CONTAINING_RECORD(e, PACKET, Entry);
        Status = ZwWriteFile(Port, Event, NULL, NULL, &Io, p->Bytes, p->Count, &Zero, NULL);
        if (Status == STATUS_PENDING) { ZwWaitForSingleObject(Event, FALSE, NULL); Status = Io.Status; }
        if (!NT_SUCCESS(Status)) Say("bluetooth: the serial port doesn't take a packet (%x)\n", Status);
        ExFreePoolWithTag(p, 'tBrG');
    }
    ZwClose(Event);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID NTAPI Reader(PVOID Nothing)
{
    static UCHAR Bytes[4096];
    HANDLE Event;
    IO_STATUS_BLOCK Io;

    ZwCreateEvent(&Event, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE);
    while (!KeReadStateEvent(&Stop))
    {
        /* the time-outs below: comes back with whatever is there, or after half a second with nothing */
        NTSTATUS Status = ZwReadFile(Port, Event, NULL, NULL, &Io, Bytes, sizeof(Bytes), &Zero, NULL);
        if (Status == STATUS_PENDING) { ZwWaitForSingleObject(Event, FALSE, NULL); Status = Io.Status; }
        if (Io.Information && (NT_SUCCESS(Status) || Status == STATUS_TIMEOUT)) kpi_bt_wire_received(Adapter, Bytes, (h_u32)Io.Information);
        else if (!NT_SUCCESS(Status)) { LARGE_INTEGER t; t.QuadPart = -5000000; KeWaitForSingleObject(&Stop, Executive, KernelMode, FALSE, &t); }
    }
    ZwClose(Event);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS Tell(ULONG Code, PVOID In, ULONG Size)
{
    IO_STATUS_BLOCK Io;
    HANDLE Event;
    NTSTATUS Status;
    ZwCreateEvent(&Event, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE);
    Status = ZwDeviceIoControlFile(Port, Event, NULL, NULL, &Io, Code, In, Size, NULL, 0);
    if (Status == STATUS_PENDING) { ZwWaitForSingleObject(Event, FALSE, NULL); Status = Io.Status; }
    ZwClose(Event);
    return Status;
}

static NTSTATUS OpenPort(PUNICODE_STRING Path)
{
    char Text[60];
    WCHAR Wide[60] = L"\\Device\\Serial0";
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES a;
    IO_STATUS_BLOCK Io;
    SERIAL_BAUD_RATE Baud = { 115200 };
    SERIAL_LINE_CONTROL Line = { STOP_BIT_1, NO_PARITY, 8 };
    SERIAL_HANDFLOW Flow = { SERIAL_DTR_CONTROL, SERIAL_RTS_CONTROL, 0, 0 };
    SERIAL_TIMEOUTS Times = { MAXULONG, MAXULONG, 500, 0, 0 };
    SERIAL_QUEUE_SIZE Queue = { 65536, 65536 };
    NTSTATUS Status;

    if (host_registry_text(Path, L"Port", Text, sizeof(Text))) _snwprintf(Wide, RTL_NUMBER_OF(Wide) - 1, L"%hs", Text);
    RtlInitUnicodeString(&Name, Wide);
    InitializeObjectAttributes(&a, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateFile(&Port, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &a, &Io, NULL, 0, 0, FILE_OPEN, 0, NULL, 0);
    if (!NT_SUCCESS(Status)) { Say("bluetooth: no port %ws (%x)\n", Wide, Status); return Status; }
    Tell(IOCTL_SERIAL_SET_QUEUE_SIZE, &Queue, sizeof(Queue));
    Status = Tell(IOCTL_SERIAL_SET_BAUD_RATE, &Baud, sizeof(Baud));
    if (NT_SUCCESS(Status)) Status = Tell(IOCTL_SERIAL_SET_LINE_CONTROL, &Line, sizeof(Line));
    if (NT_SUCCESS(Status)) Status = Tell(IOCTL_SERIAL_SET_HANDFLOW, &Flow, sizeof(Flow));
    if (NT_SUCCESS(Status)) Status = Tell(IOCTL_SERIAL_SET_TIMEOUTS, &Times, sizeof(Times));
    if (!NT_SUCCESS(Status)) { Say("bluetooth: port %ws can't be set up (%x)\n", Wide, Status); ZwClose(Port); }
    return Status;
}

static PKTHREAD Thread(PKSTART_ROUTINE Routine)
{
    HANDLE h;
    PKTHREAD t = NULL;
    if (!NT_SUCCESS(PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, Routine, NULL))) return NULL;
    ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&t, NULL);
    ZwClose(h);
    return t;
}

static void End(void)
{
    int i;
    if (Adapter) kpi_bt_wire_remove(Adapter);
    KeSetEvent(&Stop, 0, FALSE);
    for (i = 0; i < 2; i++) if (Threads[i])
    {
        KeWaitForSingleObject(Threads[i], Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Threads[i]);
    }
    while (!IsListEmpty(&Out)) ExFreePoolWithTag(CONTAINING_RECORD(RemoveHeadList(&Out), PACKET, Entry), 'tBrG');
    kpi_end();
    ZwClose(Port);
    host_log_close();
}

static VOID NTAPI Unload(PDRIVER_OBJECT Driver)
{
    bt_door_end();
    End();
}

static NTSTATUS NTAPI Dispatch(PDEVICE_OBJECT Device, PIRP Irp)
{
    int Status = STATUS_INVALID_DEVICE_REQUEST;
    bt_door_irp(Device, Irp, &Status);
    return Status;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING Path)
{
    NTSTATUS Status;
    int e;

    InitializeListHead(&Out);
    KeInitializeSpinLock(&OutLock);
    KeInitializeSemaphore(&OutCount, 0, MAXLONG);
    KeInitializeEvent(&Stop, NotificationEvent, FALSE);
    host_log_open(Path);
    Say("bluetooth: starts, with a pretend adapter\n");
    Status = OpenPort(Path);
    if (!NT_SUCCESS(Status)) { host_log_close(); return Status; }
    if (kpi_start()) { ZwClose(Port); host_log_close(); return STATUS_INSUFFICIENT_RESOURCES; }

    Threads[0] = Thread(Writer); /* Linux asks the adapter its first questions while it is being added */
    e = kpi_bt_wire_add(NULL, &Adapter);
    if (!e) Threads[1] = Thread(Reader);
    Say("bluetooth: adapter added (%d)\n", e);
    if (e || bt_door_start(Driver)) { End(); return STATUS_UNSUCCESSFUL; }
    Driver->MajorFunction[IRP_MJ_CREATE] = Driver->MajorFunction[IRP_MJ_CLEANUP] = Driver->MajorFunction[IRP_MJ_CLOSE] =
        Driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = Driver->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = Dispatch;
    Driver->DriverUnload = Unload;
    return STATUS_SUCCESS;
}
