/*
 * PROJECT:     PawOS gadgets that a program feeds
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A bus without wires. Each open handle on \\.\PawHid can be one gadget on it (see pawhid.h)
 */

#include <ntifs.h>
#include <ntddk.h>
#include <hidport.h>
#include <hidclass.h>
#include <ntstrsafe.h>
#include <drivers/pawhid.h>

#ifdef PAWHID_DEBUGCON /* a virtual PC's -debugcon */
#include <stdio.h>
static void Say(const char *f, ...) { char s[200]; int i; va_list a; va_start(a, f); _vsnprintf(s, 199, f, a); va_end(a); s[199] = 0; for (i = 0; s[i]; i++) WRITE_PORT_UCHAR((PUCHAR)0xE9, s[i]); }
#else
#define Say(...)
#endif

#define TAG 'diHP'
#define MAX_WAITING 256 /* reports kept while nobody reads */

typedef struct { LIST_ENTRY Entry; ULONG Size; UCHAR Bytes[1]; } REPORT;

typedef struct
{
    LONG References;        /* the handle has one, the device object another */
    BOOLEAN Gone;           /* the handle is closed: unplugged. Under Lock and ListLock */
    BOOLEAN Told;           /* PnP knows the device object. ListLock */
    PDEVICE_OBJECT Pdo;
    KSPIN_LOCK Lock;
    LIST_ENTRY Reports;     /* from the gadget, not read yet */
    ULONG Waiting;
    IO_CSQ Reads, Nexts, Wishes, Asked;
    LIST_ENTRY ReadList;    /* hidclass wants a report */
    LIST_ENTRY NextList;    /* the program wants to know what PawOS wants */
    LIST_ENTRY WishList;    /* what PawOS wants, not told yet */
    LIST_ENTRY AskedList;   /* told, waits for the answer */
    ULONG LastId;
    LIST_ENTRY Entry;       /* in Gadgets */
    PUCHAR Descriptor;
    PAWHID_GADGET About;
} GADGET;

typedef struct { BOOLEAN IsBus; PDEVICE_OBJECT Pdo, Below; GADGET *Gadget; } EXTENSION;

DRIVER_INITIALIZE DriverEntry;

static PDRIVER_OBJECT Us;
static PDEVICE_OBJECT Door, Bus;
static LIST_ENTRY Gadgets;
static FAST_MUTEX ListLock;
static UNICODE_STRING DoorName = RTL_CONSTANT_STRING(L"\\Device\\PawHid"), DoorLink = RTL_CONSTANT_STRING(L"\\DosDevices\\PawHid");

static NTSTATUS Done(PIRP Irp, NTSTATUS Status, ULONG_PTR Count)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Count;
    IoCompleteRequest(Irp, NT_SUCCESS(Status) ? IO_KEYBOARD_INCREMENT : IO_NO_INCREMENT);
    return Status;
}

static void Release(GADGET *g)
{
    if (InterlockedDecrement(&g->References)) return;
    while (!IsListEmpty(&g->Reports)) ExFreePoolWithTag(CONTAINING_RECORD(RemoveHeadList(&g->Reports), REPORT, Entry), TAG);
    if (g->Descriptor) ExFreePoolWithTag(g->Descriptor, TAG);
    ExFreePoolWithTag(g, TAG);
}

/* ---- Queues of requests that can be cancelled at any time ---- */

#define QUEUE(NAME, CSQ, LIST) \
static NTSTATUS NTAPI NAME##Insert(PIO_CSQ q, PIRP Irp, PVOID Always) \
{ \
    GADGET *g = CONTAINING_RECORD(q, GADGET, CSQ); \
    if (g->Gone) return STATUS_DEVICE_NOT_CONNECTED; \
    InsertTailList(&g->LIST, &Irp->Tail.Overlay.ListEntry); \
    return STATUS_SUCCESS; \
} \
static VOID NTAPI NAME##Remove(PIO_CSQ q, PIRP Irp) { RemoveEntryList(&Irp->Tail.Overlay.ListEntry); } \
static PIRP NTAPI NAME##Peek(PIO_CSQ q, PIRP Irp, PVOID Want) \
{ \
    GADGET *g = CONTAINING_RECORD(q, GADGET, CSQ); \
    PLIST_ENTRY e = Irp ? Irp->Tail.Overlay.ListEntry.Flink : g->LIST.Flink; \
    for (; e != &g->LIST; e = e->Flink) \
    { \
        PIRP i = CONTAINING_RECORD(e, IRP, Tail.Overlay.ListEntry); \
        if (!Want || i->Tail.Overlay.DriverContext[0] == Want) return i; \
    } \
    return NULL; \
} \
static VOID NTAPI NAME##Lock_(PIO_CSQ q, PKIRQL Irql) { KeAcquireSpinLock(&CONTAINING_RECORD(q, GADGET, CSQ)->Lock, Irql); } \
static VOID NTAPI NAME##Unlock_(PIO_CSQ q, KIRQL Irql) { KeReleaseSpinLock(&CONTAINING_RECORD(q, GADGET, CSQ)->Lock, Irql); } \
static VOID NTAPI NAME##Cancelled(PIO_CSQ q, PIRP Irp) { Done(Irp, STATUS_CANCELLED, 0); }

QUEUE(Read, Reads, ReadList)
QUEUE(Next, Nexts, NextList)
QUEUE(Wish, Wishes, WishList)
QUEUE(Asked, Asked, AskedList)

/* ---- Reports from the gadget ---- */

static NTSTATUS GiveReport(PIRP Irp, REPORT *r)
{
    ULONG Room = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength, n = min(Room, r->Size);
    RtlCopyMemory(Irp->UserBuffer, r->Bytes, n);
    ExFreePoolWithTag(r, TAG);
    return Done(Irp, STATUS_SUCCESS, n);
}

/* Brings reports and readers together. Whoever adds one of them calls this */
static void Match(GADGET *g)
{
    for (;;)
    {
        KIRQL Irql;
        REPORT *r = NULL;
        PIRP Irp = IoCsqRemoveNextIrp(&g->Reads, NULL);
        if (!Irp) return;
        KeAcquireSpinLock(&g->Lock, &Irql);
        if (!IsListEmpty(&g->Reports)) { r = CONTAINING_RECORD(RemoveHeadList(&g->Reports), REPORT, Entry); g->Waiting--; }
        KeReleaseSpinLock(&g->Lock, Irql);
        if (r) { GiveReport(Irp, r); continue; }
        if (!NT_SUCCESS(IoCsqInsertIrpEx(&g->Reads, Irp, NULL, NULL))) { Done(Irp, STATUS_DEVICE_NOT_CONNECTED, 0); return; }
        /* One may have come in between, and seen no reader */
        KeAcquireSpinLock(&g->Lock, &Irql);
        r = IsListEmpty(&g->Reports) ? NULL : (REPORT *)1;
        KeReleaseSpinLock(&g->Lock, Irql);
        if (!r) return;
    }
}

static NTSTATUS Input(GADGET *g, const void *Bytes, ULONG Size)
{
    KIRQL Irql;
    REPORT *r, *Old = NULL;

    if (!Size || Size > PAWHID_MAX_REPORT) return STATUS_INVALID_PARAMETER;
    r = ExAllocatePoolWithTag(NonPagedPool, sizeof(*r) + Size, TAG);
    if (!r) return STATUS_INSUFFICIENT_RESOURCES;
    r->Size = Size;
    RtlCopyMemory(r->Bytes, Bytes, Size);
    KeAcquireSpinLock(&g->Lock, &Irql);
    InsertTailList(&g->Reports, &r->Entry);
    if (++g->Waiting > MAX_WAITING) { Old = CONTAINING_RECORD(RemoveHeadList(&g->Reports), REPORT, Entry); g->Waiting--; }
    KeReleaseSpinLock(&g->Lock, Irql);
    if (Old) ExFreePoolWithTag(Old, TAG);
    Match(g);
    return STATUS_SUCCESS;
}

/* ---- What PawOS wants from the gadget. DriverContext[0] = id, [1] = what ---- */

static ULONG CopyWish(PIRP Irp, PAWHID_WISH *w)
{
    PHID_XFER_PACKET p = Irp->UserBuffer;
    BOOLEAN Get;
    w->Id = PtrToUlong(Irp->Tail.Overlay.DriverContext[0]);
    w->What = PtrToUlong(Irp->Tail.Overlay.DriverContext[1]);
    w->Status = 0;
    w->Report = p->reportId;
    w->Size = p->reportBufferLen;
    Get = w->What == PAWHID_GET_FEATURE || w->What == PAWHID_GET_INPUT;
    if (!Get) RtlCopyMemory(w->Data, p->reportBuffer, w->Size);
    return FIELD_OFFSET(PAWHID_WISH, Data) + (Get ? 0 : w->Size);
}

static void Tell(GADGET *g)
{
    for (;;)
    {
        PIRP Next = IoCsqRemoveNextIrp(&g->Nexts, NULL), Wish;
        ULONG n;
        BOOLEAN More;
        KIRQL Irql;

        if (!Next) return;
        Wish = IoCsqRemoveNextIrp(&g->Wishes, NULL);
        if (Wish)
        {
            n = CopyWish(Wish, Next->AssociatedIrp.SystemBuffer);
            if (Wish->Tail.Overlay.DriverContext[1] == (PVOID)PAWHID_OUTPUT) Done(Wish, STATUS_SUCCESS, 0);
            else if (!NT_SUCCESS(IoCsqInsertIrpEx(&g->Asked, Wish, NULL, NULL))) Done(Wish, STATUS_DEVICE_NOT_CONNECTED, 0);
            Done(Next, STATUS_SUCCESS, n);
            continue;
        }
        if (!NT_SUCCESS(IoCsqInsertIrpEx(&g->Nexts, Next, NULL, NULL))) { Done(Next, STATUS_DEVICE_NOT_CONNECTED, 0); return; }
        KeAcquireSpinLock(&g->Lock, &Irql);
        More = !IsListEmpty(&g->WishList);
        KeReleaseSpinLock(&g->Lock, Irql);
        if (!More) return;
    }
}

static NTSTATUS AddWish(GADGET *g, PIRP Irp, ULONG What)
{
    PHID_XFER_PACKET p = Irp->UserBuffer;
    ULONG Id;

    if (!p || !p->reportBuffer || p->reportBufferLen > PAWHID_MAX_REPORT) return Done(Irp, STATUS_INVALID_PARAMETER, 0);
    do Id = InterlockedIncrement((PLONG)&g->LastId); while (!Id);
    Irp->Tail.Overlay.DriverContext[0] = UlongToPtr(Id);
    Irp->Tail.Overlay.DriverContext[1] = UlongToPtr(What);
    IoMarkIrpPending(Irp);
    if (!NT_SUCCESS(IoCsqInsertIrpEx(&g->Wishes, Irp, NULL, NULL))) { Done(Irp, STATUS_DEVICE_NOT_CONNECTED, 0); return STATUS_PENDING; }
    Tell(g);
    return STATUS_PENDING;
}

static NTSTATUS Answer(GADGET *g, PAWHID_WISH *w, ULONG Size)
{
    PIRP Irp;
    PHID_XFER_PACKET p;
    ULONG n = 0;

    if (Size < FIELD_OFFSET(PAWHID_WISH, Data) || w->Size > Size - FIELD_OFFSET(PAWHID_WISH, Data) || !w->Id) return STATUS_INVALID_PARAMETER;
    Irp = IoCsqRemoveNextIrp(&g->Asked, UlongToPtr(w->Id));
    if (!Irp) return STATUS_NOT_FOUND;
    p = Irp->UserBuffer;
    if (!w->Status && (Irp->Tail.Overlay.DriverContext[1] == (PVOID)PAWHID_GET_FEATURE || Irp->Tail.Overlay.DriverContext[1] == (PVOID)PAWHID_GET_INPUT))
    {
        n = min(w->Size, p->reportBufferLen);
        RtlCopyMemory(p->reportBuffer, w->Data, n);
    }
    Done(Irp, w->Status ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS, n);
    return STATUS_SUCCESS;
}

/* ---- The gadget as hidclass sees it ---- */

static NTSTATUS Text(PIRP Irp, const WCHAR *s)
{
    ULONG Room = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength, n = (ULONG)(wcslen(s) + 1) * sizeof(WCHAR);
    PVOID To = Irp->MdlAddress ? MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority) : Irp->UserBuffer;
    if (!To) return Done(Irp, STATUS_INVALID_USER_BUFFER, 0);
    if (n > Room) return Done(Irp, STATUS_BUFFER_TOO_SMALL, 0);
    RtlCopyMemory(To, s, n);
    return Done(Irp, STATUS_SUCCESS, n);
}

static NTSTATUS HidCall(GADGET *g, PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    ULONG Room = s->Parameters.DeviceIoControl.OutputBufferLength;

    switch (s->Parameters.DeviceIoControl.IoControlCode)
    {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
    {
        PHID_DESCRIPTOR d = Irp->UserBuffer;
        if (Room < sizeof(*d)) return Done(Irp, STATUS_BUFFER_TOO_SMALL, 0);
        RtlZeroMemory(d, sizeof(*d));
        d->bLength = sizeof(*d);
        d->bDescriptorType = HID_HID_DESCRIPTOR_TYPE;
        d->bcdHID = 0x111;
        d->bNumDescriptors = 1;
        d->DescriptorList[0].bReportType = HID_REPORT_DESCRIPTOR_TYPE;
        d->DescriptorList[0].wReportLength = g->About.DescriptorSize;
        return Done(Irp, STATUS_SUCCESS, sizeof(*d));
    }
    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        Room = min(Room, g->About.DescriptorSize);
        RtlCopyMemory(Irp->UserBuffer, g->Descriptor, Room);
        return Done(Irp, STATUS_SUCCESS, Room);
    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
    {
        PHID_DEVICE_ATTRIBUTES a = Irp->UserBuffer;
        if (Room < sizeof(*a)) return Done(Irp, STATUS_BUFFER_TOO_SMALL, 0);
        RtlZeroMemory(a, sizeof(*a));
        a->Size = sizeof(*a);
        a->VendorID = g->About.Vendor;
        a->ProductID = g->About.Product;
        a->VersionNumber = g->About.Version;
        return Done(Irp, STATUS_SUCCESS, sizeof(*a));
    }
    case IOCTL_HID_READ_REPORT:
        IoMarkIrpPending(Irp);
        if (!NT_SUCCESS(IoCsqInsertIrpEx(&g->Reads, Irp, NULL, NULL))) Done(Irp, STATUS_DEVICE_NOT_CONNECTED, 0);
        else Match(g);
        return STATUS_PENDING;
    case IOCTL_HID_WRITE_REPORT:     return AddWish(g, Irp, PAWHID_OUTPUT);
    case IOCTL_HID_SET_OUTPUT_REPORT: return AddWish(g, Irp, PAWHID_SET_OUTPUT);
    case IOCTL_HID_SET_FEATURE:      return AddWish(g, Irp, PAWHID_SET_FEATURE);
    case IOCTL_HID_GET_FEATURE:      return AddWish(g, Irp, PAWHID_GET_FEATURE);
    case IOCTL_HID_GET_INPUT_REPORT: return AddWish(g, Irp, PAWHID_GET_INPUT);
    case IOCTL_HID_GET_STRING:
        switch ((ULONG_PTR)s->Parameters.DeviceIoControl.Type3InputBuffer & 0xFFFF)
        {
        case HID_STRING_ID_IMANUFACTURER: return Text(Irp, g->About.Maker);
        case HID_STRING_ID_IPRODUCT:      return Text(Irp, g->About.Name);
        case HID_STRING_ID_ISERIALNUMBER: return Text(Irp, g->About.Serial);
        }
        return Done(Irp, STATUS_INVALID_PARAMETER, 0);
    case IOCTL_HID_ACTIVATE_DEVICE:
    case IOCTL_HID_DEACTIVATE_DEVICE:
        return Done(Irp, STATUS_SUCCESS, 0);
    }
    return Done(Irp, STATUS_NOT_SUPPORTED, 0);
}

/* ---- Plug and play ---- */

static NTSTATUS CopyText(PIRP Irp, const WCHAR *s, ULONG Bytes)
{
    PVOID p = ExAllocatePoolWithTag(PagedPool, Bytes, TAG);
    if (!p) return Done(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    RtlCopyMemory(p, s, Bytes);
    return Done(Irp, STATUS_SUCCESS, (ULONG_PTR)p);
}

static NTSTATUS QueryId(GADGET *g, PIRP Irp, BUS_QUERY_ID_TYPE Type)
{
    WCHAR s[100] = L"";

    switch (Type)
    {
    case BusQueryDeviceID:
        RtlStringCchPrintfW(s, 99, L"PAWHID\\VID_%04X&PID_%04X", g->About.Vendor, g->About.Product);
        return CopyText(Irp, s, (ULONG)(wcslen(s) + 1) * sizeof(WCHAR));
    case BusQueryHardwareIDs: /* one text and an empty one. hidclass makes HID\VID_... out of it, so there must be a backslash */
        RtlStringCchPrintfW(s, 98, L"PAWHID\\VID_%04X&PID_%04X", g->About.Vendor, g->About.Product);
        return CopyText(Irp, s, (ULONG)(wcslen(s) + 2) * sizeof(WCHAR));
    case BusQueryCompatibleIDs:
        return CopyText(Irp, L"PAWHID\\DEVICE\0", sizeof(L"PAWHID\\DEVICE\0"));
    case BusQueryInstanceID:
        return CopyText(Irp, g->About.Serial, (ULONG)(wcslen(g->About.Serial) + 1) * sizeof(WCHAR));
    default:
        return Done(Irp, Irp->IoStatus.Status, Irp->IoStatus.Information);
    }
}

static NTSTATUS GadgetPnp(PDEVICE_OBJECT Device, GADGET *g, PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);

    switch (s->MinorFunction)
    {
    case IRP_MN_START_DEVICE:
    case IRP_MN_STOP_DEVICE:
    case IRP_MN_QUERY_STOP_DEVICE:
    case IRP_MN_CANCEL_STOP_DEVICE:
    case IRP_MN_QUERY_REMOVE_DEVICE:
    case IRP_MN_CANCEL_REMOVE_DEVICE:
    case IRP_MN_SURPRISE_REMOVAL:
        return Done(Irp, STATUS_SUCCESS, 0);
    case IRP_MN_QUERY_ID:
        return QueryId(g, Irp, s->Parameters.QueryId.IdType);
    case IRP_MN_QUERY_DEVICE_TEXT:
        if (s->Parameters.QueryDeviceText.DeviceTextType != DeviceTextDescription) break;
        return CopyText(Irp, g->About.Name, (ULONG)(wcslen(g->About.Name) + 1) * sizeof(WCHAR));
    case IRP_MN_QUERY_CAPABILITIES:
    {
        PDEVICE_CAPABILITIES c = s->Parameters.DeviceCapabilities.Capabilities;
        int i;
        c->Removable = c->UniqueID = c->SurpriseRemovalOK = c->SilentInstall = TRUE;
        c->DeviceState[PowerSystemWorking] = PowerDeviceD0;
        for (i = PowerSystemSleeping1; i < PowerSystemMaximum; i++) c->DeviceState[i] = PowerDeviceD3;
        return Done(Irp, STATUS_SUCCESS, 0);
    }
    case IRP_MN_QUERY_DEVICE_RELATIONS:
        if (s->Parameters.QueryDeviceRelations.Type == TargetDeviceRelation)
        {
            PDEVICE_RELATIONS r = ExAllocatePoolWithTag(PagedPool, sizeof(*r), TAG);
            if (!r) return Done(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
            r->Count = 1;
            r->Objects[0] = Device;
            ObReferenceObject(Device);
            return Done(Irp, STATUS_SUCCESS, (ULONG_PTR)r);
        }
        break;
    case IRP_MN_REMOVE_DEVICE:
    {
        BOOLEAN Delete;
        ExAcquireFastMutex(&ListLock);
        Delete = g->Gone;
        if (Delete) ((EXTENSION *)Device->DeviceExtension)->Gadget = NULL;
        ExReleaseFastMutex(&ListLock);
        Done(Irp, STATUS_SUCCESS, 0);
        if (Delete) { IoDeleteDevice(Device); Release(g); }
        return STATUS_SUCCESS;
    }
    }
    return Done(Irp, Irp->IoStatus.Status, Irp->IoStatus.Information);
}

static NTSTATUS BusRelations_(PIRP Irp)
{
    PDEVICE_RELATIONS Old = (PDEVICE_RELATIONS)Irp->IoStatus.Information, r;
    PLIST_ENTRY e;
    ULONG n = Old ? Old->Count : 0, i = n;

    ExAcquireFastMutex(&ListLock);
    for (e = Gadgets.Flink; e != &Gadgets; e = e->Flink) n++;
    r = ExAllocatePoolWithTag(PagedPool, sizeof(*r) + n * sizeof(PVOID), TAG);
    if (!r) { ExReleaseFastMutex(&ListLock); return STATUS_INSUFFICIENT_RESOURCES; }
    if (Old) RtlCopyMemory(r->Objects, Old->Objects, i * sizeof(PVOID));
    for (e = Gadgets.Flink; e != &Gadgets; e = e->Flink)
    {
        GADGET *g = CONTAINING_RECORD(e, GADGET, Entry);
        g->Told = TRUE;
        r->Objects[i++] = g->Pdo;
        ObReferenceObject(g->Pdo);
    }
    r->Count = n;
    ExReleaseFastMutex(&ListLock);
    if (Old) ExFreePool(Old);
    Irp->IoStatus.Information = (ULONG_PTR)r;
    return STATUS_SUCCESS;
}

static NTSTATUS BusPnp(PDEVICE_OBJECT Device, EXTENSION *x, PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    switch (s->MinorFunction)
    {
    case IRP_MN_START_DEVICE:
        if (!IoForwardIrpSynchronously(x->Below, Irp)) return Done(Irp, STATUS_UNSUCCESSFUL, 0);
        return Done(Irp, Irp->IoStatus.Status, 0);
    case IRP_MN_QUERY_DEVICE_RELATIONS:
        if (s->Parameters.QueryDeviceRelations.Type != BusRelations) break;
        Status = BusRelations_(Irp);
        if (!NT_SUCCESS(Status)) return Done(Irp, Status, 0);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        break;
    case IRP_MN_QUERY_REMOVE_DEVICE: /* there would be no way back while programs hold gadgets */
    case IRP_MN_QUERY_STOP_DEVICE:
        return Done(Irp, STATUS_DEVICE_BUSY, 0);
    case IRP_MN_CANCEL_REMOVE_DEVICE:
    case IRP_MN_CANCEL_STOP_DEVICE:
    case IRP_MN_SURPRISE_REMOVAL:
        Irp->IoStatus.Status = STATUS_SUCCESS;
        break;
    case IRP_MN_REMOVE_DEVICE:
        ExAcquireFastMutex(&ListLock);
        Bus = NULL;
        ExReleaseFastMutex(&ListLock);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        Status = IoCallDriver(x->Below, Irp);
        IoDetachDevice(x->Below);
        IoDeleteDevice(Device);
        return Status;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(x->Below, Irp);
}

static NTSTATUS NTAPI AddDevice(PDRIVER_OBJECT Driver, PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT Device;
    EXTENSION *x;
    NTSTATUS Status;

    if (Bus) return STATUS_UNSUCCESSFUL; /* one is enough */
    Status = IoCreateDevice(Driver, sizeof(EXTENSION), NULL, FILE_DEVICE_BUS_EXTENDER, FILE_DEVICE_SECURE_OPEN, FALSE, &Device);
    if (!NT_SUCCESS(Status)) return Status;
    x = Device->DeviceExtension;
    RtlZeroMemory(x, sizeof(*x));
    x->IsBus = TRUE;
    x->Pdo = Pdo;
    x->Below = IoAttachDeviceToDeviceStack(Device, Pdo);
    if (!x->Below) { IoDeleteDevice(Device); return STATUS_NO_SUCH_DEVICE; }
    Device->Flags |= DO_POWER_PAGABLE;
    Device->Flags &= ~DO_DEVICE_INITIALIZING;
    ExAcquireFastMutex(&ListLock);
    Bus = Device;
    ExReleaseFastMutex(&ListLock);
    return STATUS_SUCCESS;
}

/* ---- The door for programs ---- */

static void LookAgain(void)
{
    PDEVICE_OBJECT Pdo = NULL;
    ExAcquireFastMutex(&ListLock);
    if (Bus) { Pdo = ((EXTENSION *)Bus->DeviceExtension)->Pdo; ObReferenceObject(Pdo); }
    ExReleaseFastMutex(&ListLock);
    if (!Pdo) return;
    IoInvalidateDeviceRelations(Pdo, BusRelations);
    ObDereferenceObject(Pdo);
}

static NTSTATUS Create(PFILE_OBJECT File, PAWHID_GADGET *a, ULONG Size)
{
    GADGET *g;
    EXTENSION *x;
    NTSTATUS Status;
    int i;

    if (File->FsContext) return STATUS_DEVICE_ALREADY_ATTACHED;
    if (!Bus) return STATUS_DEVICE_NOT_READY;
    if (Size < sizeof(*a) || !a->DescriptorSize || a->DescriptorSize > Size - sizeof(*a)) return STATUS_INVALID_PARAMETER;
    a->Name[RTL_NUMBER_OF(a->Name) - 1] = a->Maker[RTL_NUMBER_OF(a->Maker) - 1] = a->Serial[RTL_NUMBER_OF(a->Serial) - 1] = 0;
    if (!a->Serial[0]) return STATUS_INVALID_PARAMETER;
    for (i = 0; a->Serial[i]; i++) if (a->Serial[i] <= ' ' || a->Serial[i] > '~' || a->Serial[i] == '\\' || a->Serial[i] == ',') return STATUS_INVALID_PARAMETER;

    g = ExAllocatePoolWithTag(NonPagedPool, sizeof(*g), TAG);
    if (!g) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(g, sizeof(*g));
    g->About = *a;
    g->References = 1;
    KeInitializeSpinLock(&g->Lock);
    InitializeListHead(&g->Reports);
    InitializeListHead(&g->ReadList);
    InitializeListHead(&g->NextList);
    InitializeListHead(&g->WishList);
    InitializeListHead(&g->AskedList);
    IoCsqInitializeEx(&g->Reads, ReadInsert, ReadRemove, ReadPeek, ReadLock_, ReadUnlock_, ReadCancelled);
    IoCsqInitializeEx(&g->Nexts, NextInsert, NextRemove, NextPeek, NextLock_, NextUnlock_, NextCancelled);
    IoCsqInitializeEx(&g->Wishes, WishInsert, WishRemove, WishPeek, WishLock_, WishUnlock_, WishCancelled);
    IoCsqInitializeEx(&g->Asked, AskedInsert, AskedRemove, AskedPeek, AskedLock_, AskedUnlock_, AskedCancelled);
    g->Descriptor = ExAllocatePoolWithTag(NonPagedPool, a->DescriptorSize, TAG);
    if (!g->Descriptor) { Release(g); return STATUS_INSUFFICIENT_RESOURCES; }
    RtlCopyMemory(g->Descriptor, a + 1, a->DescriptorSize);

    ExAcquireFastMutex(&ListLock);
    {
        PLIST_ENTRY e; /* two devices with one name would stop the PC */
        for (e = Gadgets.Flink; e != &Gadgets; e = e->Flink)
            if (!_wcsicmp(CONTAINING_RECORD(e, GADGET, Entry)->About.Serial, a->Serial)) { ExReleaseFastMutex(&ListLock); Release(g); return STATUS_OBJECT_NAME_COLLISION; }
        ExReleaseFastMutex(&ListLock);
    }
    Status = IoCreateDevice(Us, sizeof(EXTENSION), NULL, FILE_DEVICE_UNKNOWN, FILE_AUTOGENERATED_DEVICE_NAME | FILE_DEVICE_SECURE_OPEN, FALSE, &g->Pdo);
    if (!NT_SUCCESS(Status)) { Release(g); return Status; }
    x = g->Pdo->DeviceExtension;
    RtlZeroMemory(x, sizeof(*x));
    x->Gadget = g;
    g->References = 2;
    g->Pdo->Flags |= DO_POWER_PAGABLE;
    g->Pdo->Flags &= ~DO_DEVICE_INITIALIZING;
    if (InterlockedCompareExchangePointer(&File->FsContext, g, NULL)) /* two threads at once */
    {
        IoDeleteDevice(g->Pdo);
        Release(g);
        Release(g);
        return STATUS_DEVICE_ALREADY_ATTACHED;
    }
    ExAcquireFastMutex(&ListLock);
    InsertTailList(&Gadgets, &g->Entry);
    ExReleaseFastMutex(&ListLock);
    LookAgain();
    return STATUS_SUCCESS;
}

/* The handle is closed: the gadget is unplugged */
static void Unplug(GADGET *g)
{
    KIRQL Irql;
    PIRP Irp;
    BOOLEAN Told;

    ExAcquireFastMutex(&ListLock);
    if (g->Gone) { ExReleaseFastMutex(&ListLock); return; }
    KeAcquireSpinLock(&g->Lock, &Irql);
    g->Gone = TRUE;
    KeReleaseSpinLock(&g->Lock, Irql);
    RemoveEntryList(&g->Entry);
    Told = g->Told;
    ExReleaseFastMutex(&ListLock);
    while ((Irp = IoCsqRemoveNextIrp(&g->Reads, NULL))) Done(Irp, STATUS_DEVICE_NOT_CONNECTED, 0);
    while ((Irp = IoCsqRemoveNextIrp(&g->Wishes, NULL))) Done(Irp, STATUS_DEVICE_NOT_CONNECTED, 0);
    while ((Irp = IoCsqRemoveNextIrp(&g->Asked, NULL))) Done(Irp, STATUS_DEVICE_NOT_CONNECTED, 0);
    while ((Irp = IoCsqRemoveNextIrp(&g->Nexts, NULL))) Done(Irp, STATUS_DEVICE_NOT_CONNECTED, 0);
    if (Told) LookAgain(); /* PnP takes the device away, GadgetPnp then deletes it */
    else { IoDeleteDevice(g->Pdo); Release(g); }
}

static NTSTATUS DoorCall(PIRP Irp, PIO_STACK_LOCATION s)
{
    GADGET *g = s->FileObject->FsContext;
    ULONG In = s->Parameters.DeviceIoControl.InputBufferLength;

    if (s->Parameters.DeviceIoControl.IoControlCode == IOCTL_PAWHID_CREATE) return Done(Irp, Create(s->FileObject, Irp->AssociatedIrp.SystemBuffer, In), 0);
    if (!g) return Done(Irp, STATUS_INVALID_DEVICE_STATE, 0);
    switch (s->Parameters.DeviceIoControl.IoControlCode)
    {
    case IOCTL_PAWHID_INPUT:
        return Done(Irp, Input(g, Irp->AssociatedIrp.SystemBuffer, In), 0);
    case IOCTL_PAWHID_ANSWER:
        return Done(Irp, Answer(g, Irp->AssociatedIrp.SystemBuffer, In), 0);
    case IOCTL_PAWHID_NEXT:
        if (s->Parameters.DeviceIoControl.OutputBufferLength < sizeof(PAWHID_WISH)) return Done(Irp, STATUS_BUFFER_TOO_SMALL, 0);
        IoMarkIrpPending(Irp);
        if (!NT_SUCCESS(IoCsqInsertIrpEx(&g->Nexts, Irp, NULL, NULL))) Done(Irp, STATUS_DEVICE_NOT_CONNECTED, 0);
        else Tell(g);
        return STATUS_PENDING;
    }
    return Done(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
}

static BOOLEAN Allowed(PACCESS_STATE a) /* a made-up keyboard can type anything: only the system and administrators */
{
    return SeTokenIsAdmin(SeQuerySubjectContextToken(&a->SubjectSecurityContext));
}

static NTSTATUS DoorIrp(PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    GADGET *g = s->FileObject ? s->FileObject->FsContext : NULL;

    switch (s->MajorFunction)
    {
    case IRP_MJ_CREATE:
        if (Irp->RequestorMode != KernelMode && !Allowed(s->Parameters.Create.SecurityContext->AccessState)) return Done(Irp, STATUS_ACCESS_DENIED, 0);
        return Done(Irp, s->FileObject->FileName.Length ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_SUCCESS, 0);
    case IRP_MJ_CLEANUP:
        if (g) Unplug(g);
        return Done(Irp, STATUS_SUCCESS, 0);
    case IRP_MJ_CLOSE:
        if (g) { Unplug(g); Release(g); }
        return Done(Irp, STATUS_SUCCESS, 0);
    case IRP_MJ_DEVICE_CONTROL:
        return DoorCall(Irp, s);
    }
    return Done(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
}

/* ---- Sorting ---- */

static NTSTATUS NTAPI Dispatch(PDEVICE_OBJECT Device, PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    EXTENSION *x = Device->DeviceExtension;
    GADGET *g;
    NTSTATUS Status;

    if (Device == Door) return DoorIrp(Irp);
    if (s->MajorFunction == IRP_MJ_PNP) Say("pawhid: %s pnp %x type %x\n", x->IsBus ? "bus" : "gadget", s->MinorFunction, s->Parameters.QueryId.IdType);
    if (s->MajorFunction == IRP_MJ_INTERNAL_DEVICE_CONTROL) Say("pawhid: call %x\n", s->Parameters.DeviceIoControl.IoControlCode);
    if (x->IsBus)
    {
        if (s->MajorFunction == IRP_MJ_PNP) return BusPnp(Device, x, Irp);
        if (s->MajorFunction == IRP_MJ_CREATE || s->MajorFunction == IRP_MJ_CLEANUP || s->MajorFunction == IRP_MJ_CLOSE) return Done(Irp, STATUS_SUCCESS, 0);
        if (s->MajorFunction == IRP_MJ_POWER) { PoStartNextPowerIrp(Irp); IoSkipCurrentIrpStackLocation(Irp); return PoCallDriver(x->Below, Irp); }
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(x->Below, Irp);
    }
    g = x->Gadget;
    switch (s->MajorFunction)
    {
    case IRP_MJ_PNP:
        return g ? GadgetPnp(Device, g, Irp) : Done(Irp, STATUS_NO_SUCH_DEVICE, 0);
    case IRP_MJ_POWER:
        PoStartNextPowerIrp(Irp);
        Status = s->MinorFunction == IRP_MN_SET_POWER || s->MinorFunction == IRP_MN_QUERY_POWER ? STATUS_SUCCESS : Irp->IoStatus.Status;
        return Done(Irp, Status, Irp->IoStatus.Information);
    case IRP_MJ_INTERNAL_DEVICE_CONTROL:
        return g ? HidCall(g, Irp) : Done(Irp, STATUS_NO_SUCH_DEVICE, 0);
    case IRP_MJ_CREATE:
    case IRP_MJ_CLEANUP:
    case IRP_MJ_CLOSE:
        return Done(Irp, STATUS_SUCCESS, 0);
    case IRP_MJ_SYSTEM_CONTROL:
        return Done(Irp, Irp->IoStatus.Status, Irp->IoStatus.Information);
    }
    return Done(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING Path)
{
    NTSTATUS Status;
    int i;

    Us = Driver;
    InitializeListHead(&Gadgets);
    ExInitializeFastMutex(&ListLock);
    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) Driver->MajorFunction[i] = Dispatch;
    Driver->DriverExtension->AddDevice = AddDevice;
    Status = IoCreateDevice(Driver, 0, &DoorName, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &Door);
    if (!NT_SUCCESS(Status)) return Status;
    IoCreateSymbolicLink(&DoorLink, &DoorName);
    Door->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
