/*
 * PROJECT:     PawOS network files driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Hands work to the service and waits for the result
 */
#include "driver.h"

#define NDEBUG
#include <debug.h>

static KSPIN_LOCK QueueLock;
static LIST_ENTRY Queue;            /* items the service hasn't taken yet */
static LIST_ENTRY Busy;             /* items it works on */
static KSEMAPHORE QueueCount;
static KEVENT StopEvent;            /* set: no service */
static ULONG64 NextId;

VOID
RdrInitQueue(VOID)
{
    KeInitializeSpinLock(&QueueLock);
    InitializeListHead(&Queue);
    InitializeListHead(&Busy);
    KeInitializeSemaphore(&QueueCount, 0, MAXLONG);
    KeInitializeEvent(&StopEvent, NotificationEvent, TRUE);
}

VOID
RdrServiceUp(VOID)
{
    KeClearEvent(&StopEvent);
}

static VOID
ReleaseItem(_In_ PRDR_ITEM Item)
{
    if (InterlockedDecrement(&Item->Refs) == 0)
    {
        if (Item->Name)
            ExFreePoolWithTag(Item->Name, TAG_RDR);
        ExFreePoolWithTag(Item, TAG_RDR);
    }
}

static VOID
FinishAll(_In_ PLIST_ENTRY List)
{
    PLIST_ENTRY Entry, Next;

    for (Entry = List->Flink; Entry != List; Entry = Next)
    {
        PRDR_ITEM Item = CONTAINING_RECORD(Entry, RDR_ITEM, Link);

        Next = Entry->Flink;
        /* One that is just being copied is finished by whoever copies */
        if (Item->State == ItemTaking || Item->State == ItemFilling)
            continue;
        RemoveEntryList(&Item->Link);
        Item->Linked = FALSE;
        Item->State = ItemDone;
        Item->Reply.Status = STATUS_REDIRECTOR_NOT_STARTED;
        KeSetEvent(&Item->Done, IO_NO_INCREMENT, FALSE);
    }
}

VOID
RdrServiceDown(VOID)
{
    KIRQL Irql;

    KeSetEvent(&StopEvent, IO_NO_INCREMENT, FALSE);
    KeAcquireSpinLock(&QueueLock, &Irql);
    FinishAll(&Queue);
    FinishAll(&Busy);
    KeReleaseSpinLock(&QueueLock, Irql);
}

/* The one who asked goes away (its thread was ended). Afterwards nobody
 * touches its data any more. */
static NTSTATUS
Abandon(_In_ PRDR_ITEM Item)
{
    LARGE_INTEGER Short;
    KIRQL Irql;

    Short.QuadPart = -10000;
    for (;;)
    {
        KeAcquireSpinLock(&QueueLock, &Irql);
        if (Item->State != ItemTaking && Item->State != ItemFilling)
            break;
        KeReleaseSpinLock(&QueueLock, Irql);
        KeDelayExecutionThread(KernelMode, FALSE, &Short);
    }
    if (Item->State == ItemDone)
    {
        KeReleaseSpinLock(&QueueLock, Irql);
        return STATUS_SUCCESS;
    }
    Item->Abandoned = TRUE;
    RemoveEntryList(&Item->Link);
    Item->Linked = FALSE;
    KeReleaseSpinLock(&QueueLock, Irql);
    return STATUS_CANCELLED;
}

NTSTATUS
RdrCall(
    _In_ PRDR_REQUEST Request,
    _In_opt_ PCUNICODE_STRING Name,
    _Inout_opt_ PVOID Data,
    _Out_ PRDR_REPLY Reply)
{
    PRDR_ITEM Item;
    LARGE_INTEGER Wait;
    NTSTATUS Status;
    KIRQL Irql;

    RtlZeroMemory(Reply, sizeof(*Reply));
    if (KeReadStateEvent(&StopEvent))
        return Reply->Status = STATUS_REDIRECTOR_NOT_STARTED;

    Item = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Item), TAG_RDR);
    if (!Item)
        return Reply->Status = STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Item, sizeof(*Item));
    Item->Refs = 1;
    Item->State = ItemQueued;
    KeInitializeEvent(&Item->Done, NotificationEvent, FALSE);
    Item->Request = *Request;
    Item->Data = Data;
    if (Name && Name->Length)
    {
        Item->Name = ExAllocatePoolWithTag(NonPagedPool, Name->Length, TAG_RDR);
        if (!Item->Name)
        {
            ReleaseItem(Item);
            return Reply->Status = STATUS_INSUFFICIENT_RESOURCES;
        }
        RtlCopyMemory(Item->Name, Name->Buffer, Name->Length);
        Item->Request.NameLength = Name->Length;
    }

    KeAcquireSpinLock(&QueueLock, &Irql);
    if (KeReadStateEvent(&StopEvent))
    {
        KeReleaseSpinLock(&QueueLock, Irql);
        ReleaseItem(Item);
        return Reply->Status = STATUS_REDIRECTOR_NOT_STARTED;
    }
    Item->Request.Id = ++NextId;
    Item->Linked = TRUE;
    InsertTailList(&Queue, &Item->Link);
    KeReleaseSpinLock(&QueueLock, Irql);
    KeReleaseSemaphore(&QueueCount, IO_NETWORK_INCREMENT, 1, FALSE);

    /* The service gives up on a silent server by itself. Look now and then
     * whether somebody is trying to end this thread, so that a program can
     * always be closed. */
    Wait.QuadPart = -5000000;
    for (;;)
    {
        Status = KeWaitForSingleObject(&Item->Done, Executive, KernelMode,
                                       FALSE, &Wait);
        if (Status != STATUS_TIMEOUT)
            break;
        /* Closing has to get through even then */
        if (Request->Op != RdrClose &&
            PsIsThreadTerminating(PsGetCurrentThread()) &&
            Abandon(Item) == STATUS_CANCELLED)
        {
            Item->Reply.Status = STATUS_CANCELLED;
            break;
        }
    }
    *Reply = Item->Reply;
    Status = Reply->Status;
    ReleaseItem(Item);
    return Status;
}

VOID
RdrCloseHandle(_In_ ULONG64 Handle)
{
    RDR_REQUEST Request = { 0 };
    RDR_REPLY Reply;

    if (!Handle)
        return;
    Request.Op = RdrClose;
    Request.Handle = Handle;
    RdrCall(&Request, NULL, NULL, &Reply);
}

static BOOLEAN
SendsData(_In_ ULONG Op)
{
    return Op == RdrWrite || Op == RdrSet;
}

static BOOLEAN
ReceivesData(_In_ ULONG Op)
{
    return Op == RdrRead || Op == RdrList || Op == RdrQuery;
}

NTSTATUS
RdrGetRequest(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    ULONG Room = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID Objects[2] = { &StopEvent, &QueueCount };
    PRDR_REQUEST Out;
    PRDR_ITEM Item;
    NTSTATUS Status;
    KIRQL Irql;

    if (Room < RDR_BUFFER_SIZE || !Irp->MdlAddress)
        return STATUS_BUFFER_TOO_SMALL;
    Out = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
    if (!Out)
        return STATUS_INSUFFICIENT_RESOURCES;

    for (;;)
    {
        Status = KeWaitForMultipleObjects(2, Objects, WaitAny, UserRequest,
                                          UserMode, TRUE, NULL, NULL);
        if (Status == STATUS_WAIT_0)
            return STATUS_REDIRECTOR_NOT_STARTED;
        if (Status != STATUS_WAIT_1)
            return STATUS_CANCELLED;    /* the thread is wanted elsewhere */

        KeAcquireSpinLock(&QueueLock, &Irql);
        if (!IsListEmpty(&Queue))
            break;
        KeReleaseSpinLock(&QueueLock, Irql);    /* it was abandoned */
    }
    Item = CONTAINING_RECORD(RemoveHeadList(&Queue), RDR_ITEM, Link);
    InsertTailList(&Busy, &Item->Link);
    Item->State = ItemTaking;
    InterlockedIncrement(&Item->Refs);
    KeReleaseSpinLock(&QueueLock, Irql);

    *Out = Item->Request;
    if (Item->Request.NameLength)
        RtlCopyMemory(Out + 1, Item->Name, Item->Request.NameLength);
    Out->DataOffset = ALIGN_UP_BY(sizeof(*Out) + Item->Request.NameLength + 2,
                                  16);
    if (SendsData(Item->Request.Op) && Item->Request.Length)
    {
        ASSERT(Item->Request.Length <= RDR_MAX_DATA);
        RtlCopyMemory((PUCHAR)Out + Out->DataOffset, Item->Data,
                      Item->Request.Length);
    }

    KeAcquireSpinLock(&QueueLock, &Irql);
    Item->State = ItemWaiting;
    if (KeReadStateEvent(&StopEvent))
        FinishAll(&Busy);
    KeReleaseSpinLock(&QueueLock, Irql);
    ReleaseItem(Item);
    Irp->IoStatus.Information = RDR_BUFFER_SIZE;
    return STATUS_SUCCESS;
}

NTSTATUS
RdrPutReply(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack)
{
    PRDR_REPLY Reply = Irp->AssociatedIrp.SystemBuffer;
    ULONG Length = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PRDR_ITEM Item = NULL;
    PLIST_ENTRY Entry;
    PVOID From = NULL;
    KIRQL Irql;

    if (Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(*Reply))
        return STATUS_INVALID_PARAMETER;
    if (Length && Irp->MdlAddress)
    {
        From = MmGetSystemAddressForMdlSafe(Irp->MdlAddress,
                                            NormalPagePriority);
    }

    KeAcquireSpinLock(&QueueLock, &Irql);
    for (Entry = Busy.Flink; Entry != &Busy; Entry = Entry->Flink)
    {
        Item = CONTAINING_RECORD(Entry, RDR_ITEM, Link);
        if (Item->Request.Id == Reply->Id && Item->State == ItemWaiting)
            break;
        Item = NULL;
    }
    if (!Item)
    {
        KeReleaseSpinLock(&QueueLock, Irql);
        return STATUS_CANCELLED;
    }
    Item->State = ItemFilling;
    InterlockedIncrement(&Item->Refs);
    KeReleaseSpinLock(&QueueLock, Irql);

    Item->Reply = *Reply;
    if (ReceivesData(Item->Request.Op) && Reply->Done)
    {
        if (Reply->Done > Item->Request.Length || Reply->Done > Length ||
            !From)
        {
            Item->Reply.Status = STATUS_INVALID_NETWORK_RESPONSE;
            Item->Reply.Done = 0;
        }
        else
        {
            RtlCopyMemory(Item->Data, From, Reply->Done);
        }
    }

    KeAcquireSpinLock(&QueueLock, &Irql);
    RemoveEntryList(&Item->Link);
    Item->Linked = FALSE;
    Item->State = ItemDone;
    KeSetEvent(&Item->Done, IO_NETWORK_INCREMENT, FALSE);
    KeReleaseSpinLock(&QueueLock, Irql);
    ReleaseItem(Item);
    return STATUS_SUCCESS;
}
