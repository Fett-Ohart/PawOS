/*
 * PROJECT:     PawOS pretend CD drives
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A bus without wires. Each mounted ISO file is a CD/DVD drive on it.
 *
 * cdrom.sys runs the drive, the mount manager gives it a letter and CDFS or UDFS
 * reads it, all without knowing that there is no drive. Ejecting the disc takes
 * the whole drive away, as on Windows.
 */

#include "pawdisc.h"

#define NDEBUG
#include <debug.h>

/* What an open handle on \\.\PawDisc knows */
typedef struct
{
    FAST_MUTEX Lock;
    HANDLE File;                /* a kernel handle */
    PFILE_OBJECT FileObject;
    ULONGLONG Size;
    WCHAR Path[PAWDISC_MAX_PATH];
} VISITOR;

typedef struct { BOOLEAN IsBus; PDEVICE_OBJECT Pdo, Below; DISC *Disc; } EXTENSION;

DRIVER_INITIALIZE DriverEntry;

static PDRIVER_OBJECT Us;
static PDEVICE_OBJECT Door, Bus;
static LIST_ENTRY Discs;
static FAST_MUTEX ListLock;
static UNICODE_STRING DoorName = RTL_CONSTANT_STRING(L"\\Device\\PawDisc"), DoorLink = RTL_CONSTANT_STRING(L"\\DosDevices\\PawDisc");

static NTSTATUS Done(PIRP Irp, NTSTATUS Status, ULONG_PTR Count)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Count;
    IoCompleteRequest(Irp, NT_SUCCESS(Status) ? IO_CD_ROM_INCREMENT : IO_NO_INCREMENT);
    return Status;
}

static void Release(DISC *d)
{
    if (InterlockedDecrement(&d->References)) return;
    if (d->FileObject) ObDereferenceObject(d->FileObject);
    if (d->File) ZwClose(d->File);
    ExFreePoolWithTag(d, TAG);
}

/* PnP asks the bus again which drives there are */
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

/* Takes the drive out of the list: now its slot is free. Under ListLock */
static void Forget(DISC *d)
{
    if (IsListEmpty(&d->Entry)) return; /* never got in */
    RemoveEntryList(&d->Entry);
    InitializeListHead(&d->Entry);
}

/* The disc comes out, and the drive goes with it */
static void Unplug(DISC *d)
{
    KIRQL Irql;
    BOOLEAN Told;

    ExAcquireFastMutex(&ListLock);
    if (d->Gone) { ExReleaseFastMutex(&ListLock); return; }
    KeAcquireSpinLock(&d->Lock, &Irql);
    d->Gone = TRUE;
    KeReleaseSpinLock(&d->Lock, Irql);
    Told = d->Told;
    if (!Told) Forget(d);
    ExReleaseFastMutex(&ListLock);
    KeReleaseSemaphore(&d->Wake, IO_NO_INCREMENT, 1, FALSE); /* the worker goes home */
    if (Told) LookAgain(); /* PnP takes the device away, DrivePnp then deletes it */
    else { IoDeleteDevice(d->Pdo); Release(d); }
}

/* ---- The worker: one thread for each disc reads its file ---- */

static NTSTATUS SrbResult(PSCSI_REQUEST_BLOCK Srb)
{
    switch (SRB_STATUS(Srb->SrbStatus))
    {
    case SRB_STATUS_SUCCESS:      return STATUS_SUCCESS;
    case SRB_STATUS_DATA_OVERRUN: return STATUS_BUFFER_OVERFLOW;
    case SRB_STATUS_NO_DEVICE:    return STATUS_DEVICE_DOES_NOT_EXIST;
    default:                      return STATUS_IO_DEVICE_ERROR;
    }
}

static NTSTATUS SrbGone(PIRP Irp, PSCSI_REQUEST_BLOCK Srb)
{
    Srb->SrbStatus = SRB_STATUS_NO_DEVICE;
    Srb->DataTransferLength = 0;
    return Done(Irp, STATUS_DEVICE_DOES_NOT_EXIST, 0);
}

static void RunIrp(DISC *d, PIRP Irp, BOOLEAN *Eject)
{
    PSCSI_REQUEST_BLOCK Srb = IoGetCurrentIrpStackLocation(Irp)->Parameters.Scsi.Srb;
    PUCHAR Data = NULL;
    NTSTATUS Status;

    if (Srb->DataTransferLength && Irp->MdlAddress)
    {
        ULONG_PTR Skip = (ULONG_PTR)Srb->DataBuffer - (ULONG_PTR)MmGetMdlVirtualAddress(Irp->MdlAddress);
        ULONG Size = MmGetMdlByteCount(Irp->MdlAddress);
        if (Skip <= Size && Srb->DataTransferLength <= Size - Skip) Data = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, HighPagePriority);
        if (!Data)
        {
            Srb->SrbStatus = SRB_STATUS_ERROR;
            Srb->DataTransferLength = 0;
            Done(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
            return;
        }
        Data += Skip;
    }
    RunSrb(d, Srb, Data, Eject);
    Status = SrbResult(Srb);
    Done(Irp, Status, Srb->DataTransferLength);
}

static VOID NTAPI Worker(PVOID Context)
{
    DISC *d = Context;

    /* A program that runs from the disc waits for this thread */
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    for (;;)
    {
        PIRP Irp = NULL;
        BOOLEAN Gone, Eject = FALSE;
        KIRQL Irql;

        KeWaitForSingleObject(&d->Wake, Executive, KernelMode, FALSE, NULL);
        KeAcquireSpinLock(&d->Lock, &Irql);
        if (!IsListEmpty(&d->Waiting)) Irp = CONTAINING_RECORD(RemoveHeadList(&d->Waiting), IRP, Tail.Overlay.ListEntry);
        Gone = d->Gone;
        KeReleaseSpinLock(&d->Lock, Irql);

        if (Irp && Gone) SrbGone(Irp, IoGetCurrentIrpStackLocation(Irp)->Parameters.Scsi.Srb);
        else if (Irp) RunIrp(d, Irp, &Eject);
        else if (Gone) break; /* nothing can come in any more */
        if (Eject) Unplug(d);
    }
    /* The file is free again at once, even if somebody still holds the drive */
    if (d->FileObject) { ObDereferenceObject(d->FileObject); d->FileObject = NULL; }
    ZwClose(d->File);
    d->File = NULL;
    Release(d);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- The drive as cdrom.sys sees it ---- */

static NTSTATUS DriveScsi(PDEVICE_OBJECT Device, DISC *d, PIRP Irp)
{
    PSCSI_REQUEST_BLOCK Srb = IoGetCurrentIrpStackLocation(Irp)->Parameters.Scsi.Srb;
    KIRQL Irql;
    BOOLEAN Gone;

    if (!Srb) return Done(Irp, STATUS_INVALID_PARAMETER, 0);
    switch (Srb->Function)
    {
    case SRB_FUNCTION_EXECUTE_SCSI:
        if (Srb->DataTransferLength && !Irp->MdlAddress)
        {
            Srb->SrbStatus = SRB_STATUS_INVALID_REQUEST;
            return Done(Irp, STATUS_INVALID_PARAMETER, 0);
        }
        KeAcquireSpinLock(&d->Lock, &Irql);
        Gone = d->Gone;
        if (!Gone)
        {
            Srb->SrbStatus = SRB_STATUS_PENDING;
            IoMarkIrpPending(Irp);
            InsertTailList(&d->Waiting, &Irp->Tail.Overlay.ListEntry);
            /* before the lock is free, or the worker may be gone, and the disc with it */
            KeReleaseSemaphore(&d->Wake, IO_NO_INCREMENT, 1, FALSE);
        }
        KeReleaseSpinLock(&d->Lock, Irql);
        return Gone ? SrbGone(Irp, Srb) : STATUS_PENDING;
    case SRB_FUNCTION_CLAIM_DEVICE:
        if (d->Claimed) { Srb->SrbStatus = SRB_STATUS_BUSY; return Done(Irp, STATUS_DEVICE_BUSY, 0); }
        d->Claimed = TRUE;
        Srb->DataBuffer = Device;
        break;
    case SRB_FUNCTION_RELEASE_DEVICE:
        d->Claimed = FALSE;
        break;
    case SRB_FUNCTION_RELEASE_QUEUE:
    case SRB_FUNCTION_FLUSH_QUEUE:
    case SRB_FUNCTION_LOCK_QUEUE:
    case SRB_FUNCTION_UNLOCK_QUEUE:
    case SRB_FUNCTION_FLUSH:
    case SRB_FUNCTION_SHUTDOWN:
        break;
    default:
        Srb->SrbStatus = SRB_STATUS_INVALID_REQUEST;
        return Done(Irp, STATUS_NOT_SUPPORTED, 0);
    }
    Srb->SrbStatus = SRB_STATUS_SUCCESS;
    return Done(Irp, STATUS_SUCCESS, 0);
}

static NTSTATUS Property(DISC *d, PIRP Irp, PIO_STACK_LOCATION s)
{
    static const CHAR Vendor[] = "PawOS", Product[] = "Virtual DVD-ROM", Revision[] = "1.0";
    PSTORAGE_PROPERTY_QUERY q = Irp->AssociatedIrp.SystemBuffer;
    ULONG Room = s->Parameters.DeviceIoControl.OutputBufferLength, n;
    union
    {
        STORAGE_ADAPTER_DESCRIPTOR Adapter;
        STORAGE_DEVICE_DESCRIPTOR Device;
        UCHAR Bytes[128];
    } a;

    if (s->Parameters.DeviceIoControl.InputBufferLength < FIELD_OFFSET(STORAGE_PROPERTY_QUERY, AdditionalParameters)) return Done(Irp, STATUS_INVALID_PARAMETER, 0);
    if (q->PropertyId != StorageDeviceProperty && q->PropertyId != StorageAdapterProperty) return Done(Irp, STATUS_NOT_SUPPORTED, 0);
    if (q->QueryType == PropertyExistsQuery) return Done(Irp, STATUS_SUCCESS, 0);
    if (q->QueryType != PropertyStandardQuery) return Done(Irp, STATUS_INVALID_PARAMETER, 0);

    RtlZeroMemory(&a, sizeof(a));
    if (q->PropertyId == StorageAdapterProperty)
    {
        n = sizeof(a.Adapter);
        a.Adapter.Version = a.Adapter.Size = n;
        a.Adapter.MaximumTransferLength = MAX_TRANSFER;
        a.Adapter.MaximumPhysicalPages = MAX_PAGES;
        a.Adapter.BusType = BusTypeFileBackedVirtual;
        a.Adapter.BusMajorVersion = 1;
    }
    else
    {
        n = FIELD_OFFSET(STORAGE_DEVICE_DESCRIPTOR, RawDeviceProperties);
        a.Device.Version = sizeof(a.Device);
        a.Device.DeviceType = READ_ONLY_DIRECT_ACCESS_DEVICE;
        a.Device.RemovableMedia = TRUE;
        a.Device.BusType = BusTypeFileBackedVirtual;
        a.Device.VendorIdOffset = n;
        RtlCopyMemory(a.Bytes + n, Vendor, sizeof(Vendor)); n += sizeof(Vendor);
        a.Device.ProductIdOffset = n;
        RtlCopyMemory(a.Bytes + n, Product, sizeof(Product)); n += sizeof(Product);
        a.Device.ProductRevisionOffset = n;
        RtlCopyMemory(a.Bytes + n, Revision, sizeof(Revision)); n += sizeof(Revision);
        a.Device.Size = n;
        a.Device.RawPropertiesLength = n - FIELD_OFFSET(STORAGE_DEVICE_DESCRIPTOR, RawDeviceProperties);
    }
    if (Room < sizeof(STORAGE_DESCRIPTOR_HEADER)) return Done(Irp, STATUS_INFO_LENGTH_MISMATCH, 0);
    n = min(n, Room); /* with little room only the start, it says how long the rest is */
    RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, &a, n);
    return Done(Irp, STATUS_SUCCESS, n);
}

static NTSTATUS DriveCall(PDEVICE_OBJECT Device, DISC *d, PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    PVOID b = Irp->AssociatedIrp.SystemBuffer;
    ULONG Room = s->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS Status;

    switch (s->Parameters.DeviceIoControl.IoControlCode)
    {
    case IOCTL_STORAGE_QUERY_PROPERTY:
        return Property(d, Irp, s);
    case IOCTL_SCSI_PASS_THROUGH:
    case IOCTL_SCSI_PASS_THROUGH_DIRECT:
        /* only through cdrom.sys once it runs the drive, it marks what it lets through */
        if (!s->MinorFunction && d->Claimed) return Done(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
        Irp->IoStatus.Information = 0;
        Status = SptiHandleScsiPassthru(Device, Irp, MAX_TRANSFER, MAX_PAGES);
        return Done(Irp, Status, Irp->IoStatus.Information);
    case IOCTL_SCSI_GET_ADDRESS:
    {
        PSCSI_ADDRESS a = b;
        if (Room < sizeof(*a)) return Done(Irp, STATUS_BUFFER_TOO_SMALL, 0);
        RtlZeroMemory(a, sizeof(*a));
        a->Length = sizeof(*a);
        a->PortNumber = 0xC0; /* no real one has that many */
        a->TargetId = (UCHAR)d->Slot;
        return Done(Irp, STATUS_SUCCESS, sizeof(*a));
    }
    case IOCTL_SCSI_GET_CAPABILITIES:
    {
        PIO_SCSI_CAPABILITIES a = b;
        if (Room < sizeof(*a)) return Done(Irp, STATUS_BUFFER_TOO_SMALL, 0);
        RtlZeroMemory(a, sizeof(*a));
        a->Length = sizeof(*a);
        a->MaximumTransferLength = MAX_TRANSFER;
        a->MaximumPhysicalPages = MAX_PAGES;
        return Done(Irp, STATUS_SUCCESS, sizeof(*a));
    }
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
#define COPY(Irp, s) CopyText(Irp, s, sizeof(s))

static NTSTATUS QueryId(DISC *d, PIRP Irp, BUS_QUERY_ID_TYPE Type)
{
    WCHAR s[40];

    switch (Type)
    {
    case BusQueryDeviceID:
        return COPY(Irp, L"SCSI\\CdRom&Ven_PawOS&Prod_Virtual_DVD-ROM");
    case BusQueryHardwareIDs:
        return COPY(Irp, L"SCSI\\CdRomPawOS___Virtual_DVD-ROM_1.0_\0SCSI\\CdRomPawOS___Virtual_DVD-ROM_\0GenCdRom\0");
    case BusQueryCompatibleIDs:
        return COPY(Irp, L"SCSI\\CdRom\0SCSI\\RAW\0");
    case BusQueryInstanceID:
        /* The mount manager remembers the letter of each name. Drives that were asked
           to have none get other names, or the next disc would have none either. */
        RtlStringCchPrintfW(s, RTL_NUMBER_OF(s), d->Flags & PAWDISC_NO_LETTER ? L"PawDiscHidden%02u" : L"PawDisc%02u", d->Slot);
        return CopyText(Irp, s, (ULONG)(wcslen(s) + 1) * sizeof(WCHAR));
    default:
        return Done(Irp, Irp->IoStatus.Status, Irp->IoStatus.Information);
    }
}

static NTSTATUS DrivePnp(PDEVICE_OBJECT Device, DISC *d, PIRP Irp)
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
        return QueryId(d, Irp, s->Parameters.QueryId.IdType);
    case IRP_MN_QUERY_DEVICE_TEXT:
        if (s->Parameters.QueryDeviceText.DeviceTextType != DeviceTextDescription) break;
        return COPY(Irp, L"PawOS Virtual DVD-ROM");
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
        Delete = d->Gone; /* else it is only switched off, and may be started again */
        d->Claimed = FALSE;
        if (Delete) { ((EXTENSION *)Device->DeviceExtension)->Disc = NULL; Forget(d); }
        ExReleaseFastMutex(&ListLock);
        Done(Irp, STATUS_SUCCESS, 0);
        if (Delete) { IoDeleteDevice(Device); Release(d); }
        return STATUS_SUCCESS;
    }
    }
    return Done(Irp, Irp->IoStatus.Status, Irp->IoStatus.Information);
}

static NTSTATUS ListDrives(PIRP Irp)
{
    PDEVICE_RELATIONS Old = (PDEVICE_RELATIONS)Irp->IoStatus.Information, r;
    PLIST_ENTRY e;
    ULONG n = Old ? Old->Count : 0, i = n;

    ExAcquireFastMutex(&ListLock);
    for (e = Discs.Flink; e != &Discs; e = e->Flink) n++;
    r = ExAllocatePoolWithTag(PagedPool, sizeof(*r) + n * sizeof(PVOID), TAG);
    if (!r) { ExReleaseFastMutex(&ListLock); return STATUS_INSUFFICIENT_RESOURCES; }
    if (Old) RtlCopyMemory(r->Objects, Old->Objects, i * sizeof(PVOID));
    for (e = Discs.Flink; e != &Discs; e = e->Flink)
    {
        DISC *d = CONTAINING_RECORD(e, DISC, Entry);
        if (d->Gone) continue;
        d->Told = TRUE;
        r->Objects[i++] = d->Pdo;
        ObReferenceObject(d->Pdo);
    }
    r->Count = i;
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
        Status = ListDrives(Irp);
        if (!NT_SUCCESS(Status)) return Done(Irp, Status, 0);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        break;
    case IRP_MN_QUERY_REMOVE_DEVICE: /* there would be no way back while discs are in */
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

/* A program hands in an open image. We keep the file open through a handle of our own */
static NTSTATUS SetImage(VISITOR *v, KPROCESSOR_MODE Mode, PAWDISC_OPEN *a, ULONG Size)
{
    PFILE_OBJECT File;
    HANDLE Ours;
    FILE_STANDARD_INFORMATION About;
    IO_STATUS_BLOCK Io;
    DEVICE_TYPE Type;
    NTSTATUS Status;

    if (Size < sizeof(*a)) return STATUS_INVALID_PARAMETER;
    a->Path[PAWDISC_MAX_PATH - 1] = 0;
    Status = ObReferenceObjectByHandle((HANDLE)(ULONG_PTR)a->File, FILE_READ_DATA, *IoFileObjectType, Mode, (PVOID *)&File, NULL);
    if (!NT_SUCCESS(Status)) return Status;
    /* Only real files: a pipe could let the worker wait forever */
    Type = IoGetRelatedDeviceObject(File)->DeviceType;
    if ((Type != FILE_DEVICE_DISK_FILE_SYSTEM && Type != FILE_DEVICE_CD_ROM_FILE_SYSTEM && Type != FILE_DEVICE_NETWORK_FILE_SYSTEM) ||
        (File->Flags & FO_NO_INTERMEDIATE_BUFFERING) || !File->FsContext)
    {
        ObDereferenceObject(File);
        return STATUS_INVALID_PARAMETER;
    }
    Status = ObOpenObjectByPointer(File, OBJ_KERNEL_HANDLE, NULL, FILE_READ_DATA | SYNCHRONIZE, *IoFileObjectType, KernelMode, &Ours);
    if (!NT_SUCCESS(Status)) { ObDereferenceObject(File); return Status; }
    Status = ZwQueryInformationFile(Ours, &Io, &About, sizeof(About), FileStandardInformation);
    if (NT_SUCCESS(Status) && (About.Directory || About.EndOfFile.QuadPart < SECTOR || About.EndOfFile.QuadPart > (LONGLONG)0xFFFFFFFE * SECTOR)) Status = STATUS_FILE_INVALID;
    if (NT_SUCCESS(Status))
    {
        ExAcquireFastMutex(&v->Lock);
        if (v->File) Status = STATUS_DEVICE_ALREADY_ATTACHED;
        else
        {
            RtlCopyMemory(v->Path, a->Path, sizeof(v->Path));
            v->Size = About.EndOfFile.QuadPart;
            v->FileObject = File;
            v->File = Ours;
        }
        ExReleaseFastMutex(&v->Lock);
    }
    if (!NT_SUCCESS(Status)) { ZwClose(Ours); ObDereferenceObject(File); }
    return Status;
}

/* The drive this file is in. Under ListLock */
static DISC *Find(PFILE_OBJECT File)
{
    PLIST_ENTRY e;
    for (e = Discs.Flink; e != &Discs; e = e->Flink)
    {
        DISC *d = CONTAINING_RECORD(e, DISC, Entry);
        /* A file system has one FsContext for each file, however often it is open.
           The worker lets go of FileObject only after Gone is set, under this lock. */
        if (!d->Gone && d->FileObject->FsContext == File->FsContext) return d;
    }
    return NULL;
}

static NTSTATUS Attach(VISITOR *v, PFILE_OBJECT Handle, ULONG Flags)
{
    DISC *d, *Other;
    EXTENSION *x;
    HANDLE Thread;
    ULONG Slot = 0;
    PLIST_ENTRY e;
    NTSTATUS Status;

    if (!v->File) return STATUS_INVALID_DEVICE_STATE;
    if (!Bus) return STATUS_DEVICE_NOT_READY;
    d = ExAllocatePoolWithTag(NonPagedPool, sizeof(*d), TAG);
    if (!d) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(d, sizeof(*d));
    InitializeListHead(&d->Entry);
    InitializeListHead(&d->Waiting);
    KeInitializeSpinLock(&d->Lock);
    KeInitializeSemaphore(&d->Wake, 0, MAXLONG);
    d->References = 1;
    d->Flags = Flags & (PAWDISC_PERMANENT | PAWDISC_NO_LETTER);
    d->Owner = Flags & PAWDISC_PERMANENT ? NULL : Handle;
    d->Size = v->Size;
    d->Sectors = (ULONG)((v->Size + SECTOR - 1) / SECTOR);
    RtlCopyMemory(d->Path, v->Path, sizeof(d->Path));
    d->FileObject = v->FileObject;
    ObReferenceObject(d->FileObject);
    Status = ObOpenObjectByPointer(v->FileObject, OBJ_KERNEL_HANDLE, NULL, FILE_READ_DATA | SYNCHRONIZE, *IoFileObjectType, KernelMode, &d->File);
    if (!NT_SUCCESS(Status)) { d->File = NULL; Release(d); return Status; }
    Status = IoCreateDevice(Us, sizeof(EXTENSION), NULL, FILE_DEVICE_MASS_STORAGE, FILE_AUTOGENERATED_DEVICE_NAME | FILE_DEVICE_SECURE_OPEN | FILE_REMOVABLE_MEDIA, FALSE, &d->Pdo);
    if (!NT_SUCCESS(Status)) { Release(d); return Status; }
    x = d->Pdo->DeviceExtension;
    RtlZeroMemory(x, sizeof(*x));
    x->Disc = d;
    d->Pdo->Flags |= DO_DIRECT_IO | DO_POWER_PAGABLE;

    d->References = 3; /* the device object, the worker and we, for a moment */
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, Worker, d);
    if (!NT_SUCCESS(Status)) { IoDeleteDevice(d->Pdo); d->References = 1; Release(d); return Status; }
    ZwClose(Thread);

    ExAcquireFastMutex(&ListLock);
    Other = Find(v->FileObject);
    if (!Other) for (Slot = 0; Slot < PAWDISC_MAX_DISCS; Slot++)
    {
        for (e = Discs.Flink; e != &Discs && CONTAINING_RECORD(e, DISC, Entry)->Slot != Slot; e = e->Flink);
        if (e == &Discs) break;
    }
    if (!Other && Slot < PAWDISC_MAX_DISCS)
    {
        d->Slot = Slot;
        d->Pdo->Flags &= ~DO_DEVICE_INITIALIZING;
        InsertTailList(&Discs, &d->Entry);
    }
    else Status = Other ? STATUS_SHARING_VIOLATION : STATUS_INSUFFICIENT_RESOURCES;
    ExReleaseFastMutex(&ListLock);

    if (NT_SUCCESS(Status)) LookAgain();
    else Unplug(d);
    Release(d);
    return Status;
}

/* N of \\.\CdRomN. cdrom.sys knows it, once it runs the drive */
static ULONG Number(PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT Top = IoGetAttachedDeviceReference(Pdo);
    STORAGE_DEVICE_NUMBER n = { 0 };
    KEVENT Event;
    IO_STATUS_BLOCK Io;
    PIRP Irp;
    NTSTATUS Status = STATUS_UNSUCCESSFUL;

    if (Top != Pdo)
    {
        KeInitializeEvent(&Event, NotificationEvent, FALSE);
        Irp = IoBuildDeviceIoControlRequest(IOCTL_STORAGE_GET_DEVICE_NUMBER, Top, NULL, 0, &n, sizeof(n), FALSE, &Event, &Io);
        if (Irp)
        {
            Status = IoCallDriver(Top, Irp);
            if (Status == STATUS_PENDING)
            {
                KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
                Status = Io.Status;
            }
        }
    }
    ObDereferenceObject(Top);
    return NT_SUCCESS(Status) ? n.DeviceNumber : PAWDISC_NO_NUMBER;
}

/* Fills in what there is to say about a drive. d has a reference, and so has its device object */
static void Tell(DISC *d, PDEVICE_OBJECT Pdo, PAWDISC_ABOUT *a)
{
    a->Size = d->Size;
    a->Attached = TRUE;
    a->Flags = d->Flags;
    a->Slot = d->Slot;
    a->Number = Number(Pdo);
    RtlCopyMemory(a->Path, d->Path, sizeof(a->Path));
}

static NTSTATUS DoorCall(PIRP Irp, PIO_STACK_LOCATION s)
{
    VISITOR *v = s->FileObject->FsContext;
    ULONG In = s->Parameters.DeviceIoControl.InputBufferLength, Out = s->Parameters.DeviceIoControl.OutputBufferLength, First = 0;
    PVOID b = Irp->AssociatedIrp.SystemBuffer;
    PDEVICE_OBJECT Pdo = NULL;
    DISC *d = NULL;
    PLIST_ENTRY e;

    switch (s->Parameters.DeviceIoControl.IoControlCode)
    {
    case IOCTL_PAWDISC_OPEN:
        return Done(Irp, SetImage(v, Irp->RequestorMode, b, In), 0);

    case IOCTL_PAWDISC_ATTACH:
        if (In < sizeof(ULONG)) return Done(Irp, STATUS_INVALID_PARAMETER, 0);
        return Done(Irp, Attach(v, s->FileObject, *(PULONG)b), 0);

    case IOCTL_PAWDISC_DETACH:
        if (!v->File) return Done(Irp, STATUS_INVALID_DEVICE_STATE, 0);
        ExAcquireFastMutex(&ListLock);
        d = Find(v->FileObject);
        if (d) InterlockedIncrement(&d->References);
        ExReleaseFastMutex(&ListLock);
        if (!d) return Done(Irp, STATUS_NOT_FOUND, 0);
        Unplug(d);
        Release(d);
        return Done(Irp, STATUS_SUCCESS, 0);

    case IOCTL_PAWDISC_NEXT:
        if (In < sizeof(ULONG)) return Done(Irp, STATUS_INVALID_PARAMETER, 0);
        First = *(PULONG)b;
        /* fall through */
    case IOCTL_PAWDISC_QUERY:
    {
        BOOLEAN Next = s->Parameters.DeviceIoControl.IoControlCode == IOCTL_PAWDISC_NEXT;
        PAWDISC_ABOUT *a = b;

        if (Out < sizeof(*a)) return Done(Irp, STATUS_BUFFER_TOO_SMALL, 0);
        if (!Next && !v->File) return Done(Irp, STATUS_INVALID_DEVICE_STATE, 0);
        ExAcquireFastMutex(&ListLock);
        if (!Next) d = Find(v->FileObject);
        else for (e = Discs.Flink; e != &Discs; e = e->Flink)
        {
            DISC *i = CONTAINING_RECORD(e, DISC, Entry);
            if (!i->Gone && i->Slot >= First && (!d || i->Slot < d->Slot)) d = i;
        }
        if (d)
        {
            InterlockedIncrement(&d->References);
            Pdo = d->Pdo;
            ObReferenceObject(Pdo);
        }
        ExReleaseFastMutex(&ListLock);
        RtlZeroMemory(a, sizeof(*a));
        if (d)
        {
            Tell(d, Pdo, a);
            ObDereferenceObject(Pdo);
            Release(d);
        }
        else if (Next) return Done(Irp, STATUS_NO_MORE_ENTRIES, 0);
        else
        {
            a->Size = v->Size;
            a->Number = PAWDISC_NO_NUMBER;
            RtlCopyMemory(a->Path, v->Path, sizeof(a->Path));
        }
        return Done(Irp, STATUS_SUCCESS, sizeof(*a));
    }
    }
    return Done(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
}

static NTSTATUS DoorIrp(PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    VISITOR *v = s->FileObject ? s->FileObject->FsContext : NULL;

    switch (s->MajorFunction)
    {
    case IRP_MJ_CREATE:
        if (s->FileObject->FileName.Length) return Done(Irp, STATUS_OBJECT_NAME_NOT_FOUND, 0);
        v = ExAllocatePoolWithTag(NonPagedPool, sizeof(*v), TAG);
        if (!v) return Done(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
        RtlZeroMemory(v, sizeof(*v));
        ExInitializeFastMutex(&v->Lock);
        s->FileObject->FsContext = v;
        return Done(Irp, STATUS_SUCCESS, 0);

    case IRP_MJ_CLEANUP: /* the last handle is closed: what it attached goes, unless it was to stay */
        for (;;)
        {
            DISC *d = NULL;
            PLIST_ENTRY e;
            ExAcquireFastMutex(&ListLock);
            for (e = Discs.Flink; e != &Discs; e = e->Flink)
            {
                DISC *i = CONTAINING_RECORD(e, DISC, Entry);
                if (!i->Gone && i->Owner == s->FileObject) { d = i; InterlockedIncrement(&d->References); break; }
            }
            ExReleaseFastMutex(&ListLock);
            if (!d) break;
            Unplug(d);
            Release(d);
        }
        return Done(Irp, STATUS_SUCCESS, 0);

    case IRP_MJ_CLOSE:
        if (v)
        {
            if (v->File) { ObDereferenceObject(v->FileObject); ZwClose(v->File); }
            ExFreePoolWithTag(v, TAG);
        }
        return Done(Irp, STATUS_SUCCESS, 0);

    case IRP_MJ_DEVICE_CONTROL:
        return v ? DoorCall(Irp, s) : Done(Irp, STATUS_INVALID_HANDLE, 0);
    }
    return Done(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);
}

/* ---- Sorting ---- */

static NTSTATUS NTAPI Dispatch(PDEVICE_OBJECT Device, PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    EXTENSION *x = Device->DeviceExtension;
    DISC *d;

    if (Device == Door) return DoorIrp(Irp);
    if (x->IsBus)
    {
        if (s->MajorFunction == IRP_MJ_PNP) return BusPnp(Device, x, Irp);
        if (s->MajorFunction == IRP_MJ_CREATE || s->MajorFunction == IRP_MJ_CLEANUP || s->MajorFunction == IRP_MJ_CLOSE) return Done(Irp, STATUS_SUCCESS, 0);
        if (s->MajorFunction == IRP_MJ_POWER) { PoStartNextPowerIrp(Irp); IoSkipCurrentIrpStackLocation(Irp); return PoCallDriver(x->Below, Irp); }
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(x->Below, Irp);
    }
    d = x->Disc;
    switch (s->MajorFunction)
    {
    case IRP_MJ_PNP:
        return d ? DrivePnp(Device, d, Irp) : Done(Irp, STATUS_NO_SUCH_DEVICE, 0);
    case IRP_MJ_POWER:
    {
        NTSTATUS Status = s->MinorFunction == IRP_MN_SET_POWER || s->MinorFunction == IRP_MN_QUERY_POWER ? STATUS_SUCCESS : Irp->IoStatus.Status;
        PoStartNextPowerIrp(Irp);
        return Done(Irp, Status, Irp->IoStatus.Information);
    }
    case IRP_MJ_SCSI:
        if (!d)
        {
            if (s->Parameters.Scsi.Srb) return SrbGone(Irp, s->Parameters.Scsi.Srb);
            return Done(Irp, STATUS_NO_SUCH_DEVICE, 0);
        }
        return DriveScsi(Device, d, Irp);
    case IRP_MJ_DEVICE_CONTROL:
        return d ? DriveCall(Device, d, Irp) : Done(Irp, STATUS_NO_SUCH_DEVICE, 0);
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
    InitializeListHead(&Discs);
    ExInitializeFastMutex(&ListLock);
    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) Driver->MajorFunction[i] = Dispatch;
    Driver->DriverExtension->AddDevice = AddDevice;
    Status = IoCreateDevice(Driver, 0, &DoorName, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &Door);
    if (!NT_SUCCESS(Status)) return Status;
    IoCreateSymbolicLink(&DoorLink, &DoorName);
    Door->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
