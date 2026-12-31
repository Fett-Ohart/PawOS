/*
 * PROJECT:     PawOS Human Interface Device Class Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reading reports once per device and handing a copy to every open handle
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

/*
 * One IRP per device ("the reader") keeps asking the minidriver for the next
 * report, from the first open until the device stops. Each report goes to the
 * collection it belongs to, and there to every open handle: either straight
 * into a waiting read, or into that handle's queue. The oldest report is
 * dropped when a queue is full.
 *
 * Locks: PDO->Lock guards the PDO's handle list, the queues, the waiting reads
 * and PDO->Removed. Nothing is completed while it is held.
 */

#include "precomp.h"

#define NDEBUG
#include <debug.h>

#define READER_RETRY_DELAY_MS 100

/* ReadPhase values */
#define READER_RETURNED     0   /* the minidriver call has returned */
#define READER_SUBMITTING   1   /* inside the minidriver call */
#define READER_COMPLETED    2   /* completed while still inside the call */

static VOID HidClassReader_Run(IN PHIDCLASS_FDO_EXTENSION Fdo);

/* Device use count: keeps the minidriver alive during a request */

BOOLEAN
HidClass_AcquireDevice(
    IN PHIDCLASS_PDO_DEVICE_EXTENSION Pdo)
{
    KIRQL OldIrql;
    BOOLEAN Alive;

    KeAcquireSpinLock(&Pdo->Lock, &OldIrql);
    Alive = !Pdo->Removed;
    if (Alive)
        InterlockedIncrement(&Pdo->FDODeviceExtension->UseCount);
    KeReleaseSpinLock(&Pdo->Lock, OldIrql);

    return Alive;
}

VOID
HidClass_ReleaseDevice(
    IN PHIDCLASS_FDO_EXTENSION Fdo)
{
    if (InterlockedDecrement(&Fdo->UseCount) == 0)
        KeSetEvent(&Fdo->UnusedEvent, IO_NO_INCREMENT, FALSE);
}

/* Queues */

static VOID
HidClass_CancelRead(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PHIDCLASS_PDO_DEVICE_EXTENSION Pdo = DeviceObject->DeviceExtension;
    KIRQL OldIrql;

    IoReleaseCancelSpinLock(Irp->CancelIrql);

    KeAcquireSpinLock(&Pdo->Lock, &OldIrql);
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
    KeReleaseSpinLock(&Pdo->Lock, OldIrql);

    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

/* Takes the next waiting read that is not being cancelled. PDO lock held. */
static PIRP
HidClass_TakeWaitingRead(
    IN PHIDCLASS_FILEOP_CONTEXT Context)
{
    PLIST_ENTRY Entry;
    PIRP Irp;

    while (!IsListEmpty(&Context->WaitingReads))
    {
        Entry = RemoveHeadList(&Context->WaitingReads);
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        if (IoSetCancelRoutine(Irp, NULL) != NULL)
            return Irp;

        /* its cancel routine is about to run and takes it off a list */
        InitializeListHead(Entry);
    }
    return NULL;
}

static VOID
HidClass_FillRead(
    IN PIRP Irp,
    IN PUCHAR Report,
    IN ULONG Length)
{
    PVOID Buffer = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);

    if (Buffer)
    {
        RtlCopyMemory(Buffer, Report, Length);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = Length;
    }
    else
    {
        Irp->IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
        Irp->IoStatus.Information = 0;
    }
}

static VOID
HidClass_CompleteList(
    IN PLIST_ENTRY List)
{
    PLIST_ENTRY Entry;

    while (!IsListEmpty(List))
    {
        Entry = RemoveHeadList(List);
        IoCompleteRequest(CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry), IO_KEYBOARD_INCREMENT);
    }
}

/* Fails the waiting reads of one handle. PDO lock held; complete the list after. */
static VOID
HidClass_FailWaitingReads(
    IN PHIDCLASS_FILEOP_CONTEXT Context,
    IN NTSTATUS Status,
    IN PLIST_ENTRY Done)
{
    PIRP Irp;

    while ((Irp = HidClass_TakeWaitingRead(Context)) != NULL)
    {
        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = 0;
        InsertTailList(Done, &Irp->Tail.Overlay.ListEntry);
    }
}

NTSTATUS
HidClass_CreateQueue(
    IN PHIDCLASS_FILEOP_CONTEXT Context,
    IN ULONG Count)
{
    PHIDCLASS_PDO_DEVICE_EXTENSION Pdo = Context->DeviceExtension;
    PUCHAR NewQueue, OldQueue;
    KIRQL OldIrql;

    if (Count < HIDCLASS_MIN_REPORTS || Count > HIDCLASS_MAX_REPORTS)
        return STATUS_INVALID_PARAMETER;

    /* a collection without input reports has nothing to queue */
    NewQueue = ExAllocatePoolWithTag(NonPagedPool, max(1, Count * Pdo->InputLength), HIDCLASS_TAG);
    if (!NewQueue)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeAcquireSpinLock(&Pdo->Lock, &OldIrql);
    OldQueue = Context->Queue;
    Context->Queue = NewQueue;
    Context->QueueSize = Count;
    Context->QueueHead = 0;
    Context->QueueCount = 0;
    KeReleaseSpinLock(&Pdo->Lock, OldIrql);

    if (OldQueue)
        ExFreePoolWithTag(OldQueue, HIDCLASS_TAG);
    return STATUS_SUCCESS;
}

VOID
HidClass_FlushQueue(
    IN PHIDCLASS_FILEOP_CONTEXT Context)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&Context->DeviceExtension->Lock, &OldIrql);
    Context->QueueHead = 0;
    Context->QueueCount = 0;
    KeReleaseSpinLock(&Context->DeviceExtension->Lock, OldIrql);
}

/* The program let go of its handle: nothing may keep waiting on it */
VOID
HidClass_CancelHandle(
    IN PHIDCLASS_FILEOP_CONTEXT Context)
{
    LIST_ENTRY Done;
    KIRQL OldIrql;

    InitializeListHead(&Done);
    KeAcquireSpinLock(&Context->DeviceExtension->Lock, &OldIrql);
    HidClass_FailWaitingReads(Context, STATUS_CANCELLED, &Done);
    KeReleaseSpinLock(&Context->DeviceExtension->Lock, OldIrql);
    HidClass_CompleteList(&Done);
}

NTSTATUS
NTAPI
HidClass_Read(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PHIDCLASS_PDO_DEVICE_EXTENSION Pdo = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PHIDCLASS_FILEOP_CONTEXT Context;
    NTSTATUS Status;
    KIRQL OldIrql;

    ASSERT(Pdo->Common.IsFDO == FALSE);
    Context = IoStack->FileObject ? IoStack->FileObject->FsContext : NULL;

    Irp->IoStatus.Information = 0;
    if (!Context || !Irp->MdlAddress || !Pdo->InputLength)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Complete;
    }
    if (IoStack->Parameters.Read.Length < Pdo->InputLength)
    {
        Status = STATUS_INVALID_BUFFER_SIZE;
        goto Complete;
    }

    KeAcquireSpinLock(&Pdo->Lock, &OldIrql);

    if (Pdo->Removed)
    {
        KeReleaseSpinLock(&Pdo->Lock, OldIrql);
        Status = STATUS_DEVICE_NOT_CONNECTED;
        goto Complete;
    }

    if (Context->QueueCount)
    {
        HidClass_FillRead(Irp, Context->Queue + Context->QueueHead * Pdo->InputLength, Pdo->InputLength);
        Context->QueueHead = (Context->QueueHead + 1) % Context->QueueSize;
        Context->QueueCount--;
        KeReleaseSpinLock(&Pdo->Lock, OldIrql);

        Status = Irp->IoStatus.Status;
        IoCompleteRequest(Irp, IO_KEYBOARD_INCREMENT);
        return Status;
    }

    IoMarkIrpPending(Irp);
    InsertTailList(&Context->WaitingReads, &Irp->Tail.Overlay.ListEntry);
    IoSetCancelRoutine(Irp, HidClass_CancelRead);
    if (Irp->Cancel && IoSetCancelRoutine(Irp, NULL) != NULL)
    {
        /* cancelled before the routine was set */
        RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
        KeReleaseSpinLock(&Pdo->Lock, OldIrql);
        Irp->IoStatus.Status = STATUS_CANCELLED;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_PENDING;
    }

    KeReleaseSpinLock(&Pdo->Lock, OldIrql);
    return STATUS_PENDING;

Complete:
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* From here on every read fails, and no new request reaches the minidriver */
VOID
HidClass_MarkRemoved(
    IN PHIDCLASS_PDO_DEVICE_EXTENSION Pdo)
{
    LIST_ENTRY Done;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    InitializeListHead(&Done);
    KeAcquireSpinLock(&Pdo->Lock, &OldIrql);
    Pdo->Removed = TRUE;
    for (Entry = Pdo->OpenHandles.Flink; Entry != &Pdo->OpenHandles; Entry = Entry->Flink)
    {
        HidClass_FailWaitingReads(CONTAINING_RECORD(Entry, HIDCLASS_FILEOP_CONTEXT, Link),
                                  STATUS_DEVICE_NOT_CONNECTED,
                                  &Done);
    }
    KeReleaseSpinLock(&Pdo->Lock, OldIrql);
    HidClass_CompleteList(&Done);
}

static VOID
HidClass_DeliverReport(
    IN PHIDCLASS_PDO_DEVICE_EXTENSION Pdo,
    IN PUCHAR Report)
{
    PHIDCLASS_FILEOP_CONTEXT Context;
    LIST_ENTRY Done;
    PLIST_ENTRY Entry;
    ULONG Slot;
    KIRQL OldIrql;
    PIRP Irp;

    InitializeListHead(&Done);
    KeAcquireSpinLock(&Pdo->Lock, &OldIrql);
    if (!Pdo->Removed)
    {
        for (Entry = Pdo->OpenHandles.Flink; Entry != &Pdo->OpenHandles; Entry = Entry->Flink)
        {
            Context = CONTAINING_RECORD(Entry, HIDCLASS_FILEOP_CONTEXT, Link);

            Irp = HidClass_TakeWaitingRead(Context);
            if (Irp)
            {
                HidClass_FillRead(Irp, Report, Pdo->InputLength);
                InsertTailList(&Done, &Irp->Tail.Overlay.ListEntry);
                continue;
            }

            if (Context->QueueCount == Context->QueueSize)
            {
                Context->QueueHead = (Context->QueueHead + 1) % Context->QueueSize;
                Context->QueueCount--;
            }
            Slot = (Context->QueueHead + Context->QueueCount) % Context->QueueSize;
            RtlCopyMemory(Context->Queue + Slot * Pdo->InputLength, Report, Pdo->InputLength);
            Context->QueueCount++;
        }
    }
    KeReleaseSpinLock(&Pdo->Lock, OldIrql);
    HidClass_CompleteList(&Done);
}

/* The reader */

static VOID
HidClassReader_HandleReport(
    IN PHIDCLASS_FDO_EXTENSION Fdo,
    IN ULONG Length)
{
    PHIDP_DEVICE_DESC Description = &Fdo->Common.DeviceDescription;
    PHIDCLASS_PDO_DEVICE_EXTENSION Pdo;
    PHIDP_REPORT_IDS ReportId;
    PUCHAR Report;
    ULONG Index;

    Length = min(Length, Fdo->MaxReportLength);
    if (!Length)
        return;

    /* ReadBuffer has a spare byte in front: handles always see a report number */
    if (Fdo->HasReportIds)
    {
        Report = Fdo->ReadBuffer + 1;
    }
    else
    {
        Report = Fdo->ReadBuffer;
        Report[0] = 0;
        Length++;
    }

    ReportId = HidClassPDO_GetReportDescriptionByReportID(Description, Report[0]);
    if (!ReportId || !Fdo->DeviceRelations)
        return;

    for (Index = 0; Index < Fdo->DeviceRelations->Count; Index++)
    {
        Pdo = Fdo->DeviceRelations->Objects[Index]->DeviceExtension;
        if (Pdo->CollectionNumber != ReportId->CollectionNumber || !Pdo->InputLength)
            continue;

        /* a short report must not show leftovers of an older one */
        if (Length < Pdo->InputLength)
            RtlZeroMemory(Report + Length, Pdo->InputLength - Length);
        HidClass_DeliverReport(Pdo, Report);
        break;
    }
}

/* Looks at a finished read. Returns TRUE if the next one can start right away. */
static BOOLEAN
HidClassReader_Finish(
    IN PHIDCLASS_FDO_EXTENSION Fdo)
{
    LARGE_INTEGER DueTime;
    NTSTATUS Status = Fdo->ReadIrp->IoStatus.Status;

    if (Fdo->ReaderStop)
    {
        KeSetEvent(&Fdo->ReaderIdle, IO_NO_INCREMENT, FALSE);
        return FALSE;
    }

    if (NT_SUCCESS(Status))
    {
        HidClassReader_HandleReport(Fdo, (ULONG)Fdo->ReadIrp->IoStatus.Information);
        return TRUE;
    }

    /* the device may be on its way out, or only had a hiccup: try again in a moment */
    DPRINT("[HIDCLASS] Reading a report failed with %x\n", Status);
    DueTime.QuadPart = -10000LL * READER_RETRY_DELAY_MS;
    KeSetTimer(&Fdo->RetryTimer, DueTime, &Fdo->RetryDpc);
    return FALSE;
}

static NTSTATUS
NTAPI
HidClassReader_Completion(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PVOID Context)
{
    PHIDCLASS_FDO_EXTENSION Fdo = Context;

    /* completed inside the call: the loop in HidClassReader_Run goes on, not we */
    if (InterlockedCompareExchange(&Fdo->ReadPhase, READER_COMPLETED, READER_SUBMITTING) != READER_SUBMITTING)
    {
        if (HidClassReader_Finish(Fdo))
            HidClassReader_Run(Fdo);
    }
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static VOID
HidClassReader_Run(
    IN PHIDCLASS_FDO_EXTENSION Fdo)
{
    PIO_STACK_LOCATION IoStack;
    PIRP Irp = Fdo->ReadIrp;

    do
    {
        if (Fdo->ReaderStop)
        {
            KeSetEvent(&Fdo->ReaderIdle, IO_NO_INCREMENT, FALSE);
            return;
        }

        IoReuseIrp(Irp, STATUS_NOT_SUPPORTED);
        Irp->UserBuffer = Fdo->ReadBuffer + 1;
        IoStack = IoGetNextIrpStackLocation(Irp);
        IoStack->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
        IoStack->Parameters.DeviceIoControl.IoControlCode = IOCTL_HID_READ_REPORT;
        IoStack->Parameters.DeviceIoControl.OutputBufferLength = Fdo->MaxReportLength;
        IoStack->Parameters.DeviceIoControl.InputBufferLength = 0;
        IoStack->Parameters.DeviceIoControl.Type3InputBuffer = NULL;
        IoSetCompletionRoutine(Irp, HidClassReader_Completion, Fdo, TRUE, TRUE, TRUE);

        InterlockedExchange(&Fdo->ReadPhase, READER_SUBMITTING);
        HidClassFDO_DispatchRequest(Fdo->DeviceObject, Irp);

        if (InterlockedCompareExchange(&Fdo->ReadPhase, READER_RETURNED, READER_SUBMITTING) == READER_SUBMITTING)
            return; /* still on its way, the completion routine goes on */

    } while (HidClassReader_Finish(Fdo));
}

static VOID
NTAPI
HidClassReader_Retry(
    IN PKDPC Dpc,
    IN PVOID Context,
    IN PVOID Unused1,
    IN PVOID Unused2)
{
    HidClassReader_Run(Context);
}

VOID
HidClassReader_Init(
    IN PHIDCLASS_FDO_EXTENSION Fdo)
{
    Fdo->ReaderStop = TRUE;
    KeInitializeEvent(&Fdo->ReaderIdle, NotificationEvent, TRUE);
    KeInitializeTimer(&Fdo->RetryTimer);
    KeInitializeDpc(&Fdo->RetryDpc, HidClassReader_Retry, Fdo);
    KeInitializeMutex(&Fdo->ReaderMutex, 0);
}

/* The device has started and its descriptors are known */
NTSTATUS
HidClassReader_Prepare(
    IN PHIDCLASS_FDO_EXTENSION Fdo)
{
    ASSERT(Fdo->ReaderStop);

    if (Fdo->ReadBuffer)
        ExFreePoolWithTag(Fdo->ReadBuffer, HIDCLASS_TAG);
    Fdo->ReadBuffer = ExAllocatePoolWithTag(NonPagedPool, Fdo->MaxReportLength + 2, HIDCLASS_TAG);
    if (!Fdo->ReadBuffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (!Fdo->ReadIrp)
        Fdo->ReadIrp = IoAllocateIrp(Fdo->DeviceObject->StackSize, FALSE);
    if (!Fdo->ReadIrp)
        return STATUS_INSUFFICIENT_RESOURCES;

    Fdo->ReaderAllowed = TRUE;
    return STATUS_SUCCESS;
}

/* Called on every open; only the first one has an effect */
VOID
HidClassReader_Start(
    IN PHIDCLASS_FDO_EXTENSION Fdo)
{
    KeWaitForSingleObject(&Fdo->ReaderMutex, Executive, KernelMode, FALSE, NULL);
    if (Fdo->ReaderAllowed && Fdo->ReaderStop && Fdo->MaxReportLength)
    {
        KeClearEvent(&Fdo->ReaderIdle);
        Fdo->ReaderStop = FALSE;
        HidClassReader_Run(Fdo);
    }
    KeReleaseMutex(&Fdo->ReaderMutex, FALSE);
}

VOID
HidClassReader_Stop(
    IN PHIDCLASS_FDO_EXTENSION Fdo)
{
    LARGE_INTEGER Timeout;

    KeWaitForSingleObject(&Fdo->ReaderMutex, Executive, KernelMode, FALSE, NULL);
    Fdo->ReaderAllowed = FALSE;
    if (!Fdo->ReaderStop)
    {
        Fdo->ReaderStop = TRUE;
        if (KeCancelTimer(&Fdo->RetryTimer))
        {
            /* it was between two tries, no read is under way */
            KeSetEvent(&Fdo->ReaderIdle, IO_NO_INCREMENT, FALSE);
        }

        /* asked again, because a read that was just being started misses the first call */
        Timeout.QuadPart = -10000LL * 50;
        do
        {
            IoCancelIrp(Fdo->ReadIrp);
        } while (KeWaitForSingleObject(&Fdo->ReaderIdle, Executive, KernelMode, FALSE, &Timeout) == STATUS_TIMEOUT);
    }
    KeReleaseMutex(&Fdo->ReaderMutex, FALSE);
    KeFlushQueuedDpcs();
}

VOID
HidClassReader_Free(
    IN PHIDCLASS_FDO_EXTENSION Fdo)
{
    HidClassReader_Stop(Fdo);
    if (Fdo->ReadIrp)
        IoFreeIrp(Fdo->ReadIrp);
    if (Fdo->ReadBuffer)
        ExFreePoolWithTag(Fdo->ReadBuffer, HIDCLASS_TAG);
    Fdo->ReadIrp = NULL;
    Fdo->ReadBuffer = NULL;
}
