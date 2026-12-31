/*
 * PROJECT:     PawOS NDIS library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What today's network card drivers need beyond the basics: one
 *              deferred call per interrupt message and processor, processor
 *              numbering, copies of NET_BUFFER_LISTs and small helpers
 */

#include "ndis6_internal.h"

#define NDIS6_MSG_TAG   'gMNn'
#define NDIS6_CLONE_TAG 'lCNn'
#define NDIS6_CTX_TAG   'xCNn'

/* INTERRUPT MESSAGES *********************************************************/

/* One entry for every message on every processor: a deferred call can only be
 * queued once, and message 3 mustn't get lost because message 2 is waiting. */
typedef struct _NDIS6_MSG_DPC
{
    KDPC Dpc;
    PNDIS6_ADAPTER_EXT Ext;
    ULONG MessageId;
    PVOID volatile DpcContext;
} NDIS6_MSG_DPC, *PNDIS6_MSG_DPC;

static VOID NTAPI
Ndis6MessageDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PNDIS6_MSG_DPC Entry = DeferredContext;
    PNDIS6_ADAPTER_EXT Ext = Entry->Ext;
    ULONG_PTR Throttle[4];

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument2);

    /* NDIS_RECEIVE_THROTTLE_PARAMETERS: take as many packets as you like. The
     * driver writes into it, so it can't be NULL. */
    Throttle[0] = MAXULONG;
    Throttle[1] = Throttle[2] = Throttle[3] = 0;

    if (Ext->MsiConnected && Ext->IntChars.MessageInterruptDpcHandler)
    {
        Ext->IntChars.MessageInterruptDpcHandler(Ext->MiniportInterruptContext,
                                                 Entry->MessageId,
                                                 SystemArgument1,
                                                 Throttle,
                                                 NULL);
    }
    else if (Ext->IntChars.InterruptDpcHandler)
    {
        Ext->IntChars.InterruptDpcHandler(Ext->MiniportInterruptContext, SystemArgument1, Throttle, NULL);
    }
}

NDIS_STATUS
Ndis6MessageDpcsCreate(
    _In_ PNDIS6_ADAPTER_EXT Ext,
    _In_ ULONG MessageCount)
{
    ULONG Processors = (ULONG)KeNumberProcessors, m, p;
    PNDIS6_MSG_DPC Table;

    Table = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Table) * MessageCount * Processors, NDIS6_MSG_TAG);
    if (!Table)
        return NDIS_STATUS_RESOURCES;
    RtlZeroMemory(Table, sizeof(*Table) * MessageCount * Processors);

    for (m = 0; m < MessageCount; m++)
    {
        for (p = 0; p < Processors; p++)
        {
            PNDIS6_MSG_DPC Entry = &Table[m * Processors + p];

            Entry->Ext = Ext;
            Entry->MessageId = m;
            KeInitializeDpc(&Entry->Dpc, Ndis6MessageDpc, Entry);
            KeSetTargetProcessorDpc(&Entry->Dpc, (CCHAR)p);
        }
    }
    Ext->MessageDpcCount = MessageCount;
    Ext->MessageDpcProcessors = Processors;
    Ext->MessageDpcs = Table;
    return NDIS_STATUS_SUCCESS;
}

VOID
Ndis6MessageDpcsDelete(
    _In_ PNDIS6_ADAPTER_EXT Ext)
{
    PNDIS6_MSG_DPC Table = Ext->MessageDpcs;
    ULONG i;

    if (!Table)
        return;
    for (i = 0; i < Ext->MessageDpcCount * Ext->MessageDpcProcessors; i++)
        KeRemoveQueueDpc(&Table[i].Dpc);
    /* One that has begun isn't in the queue any more */
    KeFlushQueuedDpcs();
    Ext->MessageDpcs = NULL;
    ExFreePoolWithTag(Table, NDIS6_MSG_TAG);
}

/* Queue the deferred call of a message on the processors of a mask; returns
 * the ones where it wasn't waiting already */
KAFFINITY
Ndis6MessageDpcQueue(
    _In_ PNDIS6_ADAPTER_EXT Ext,
    _In_ ULONG MessageId,
    _In_ KAFFINITY Processors,
    _In_opt_ PVOID DpcContext)
{
    PNDIS6_MSG_DPC Table = Ext->MessageDpcs;
    KAFFINITY Queued = 0;
    ULONG p;

    if (!Table || MessageId >= Ext->MessageDpcCount)
        return 0;
    for (p = 0; p < Ext->MessageDpcProcessors; p++)
    {
        if ((Processors & ((KAFFINITY)1 << p)) &&
            KeInsertQueueDpc(&Table[MessageId * Ext->MessageDpcProcessors + p].Dpc, DpcContext, NULL))
        {
            Queued |= (KAFFINITY)1 << p;
        }
    }
    return Queued;
}

ULONG
NTAPI
NdisMQueueDpc(
    _In_ NDIS_HANDLE NdisInterruptHandle,
    _In_ ULONG MessageId,
    _In_ ULONG TargetProcessors,
    _In_opt_ PVOID MiniportDpcContext)
{
    return (ULONG)Ndis6MessageDpcQueue((PNDIS6_ADAPTER_EXT)NdisInterruptHandle, MessageId,
                                       TargetProcessors, MiniportDpcContext);
}

KAFFINITY
NTAPI
NdisMQueueDpcEx(
    _In_ NDIS_HANDLE NdisInterruptHandle,
    _In_ ULONG MessageId,
    _In_ PGROUP_AFFINITY TargetProcessors,
    _In_opt_ PVOID MiniportDpcContext)
{
    if (TargetProcessors->Group != 0)
        return 0;
    return Ndis6MessageDpcQueue((PNDIS6_ADAPTER_EXT)NdisInterruptHandle, MessageId,
                                TargetProcessors->Mask, MiniportDpcContext);
}

BOOLEAN
NTAPI
NdisMSynchronizeWithInterruptEx(
    _In_ NDIS_HANDLE NdisInterruptHandle,
    _In_ ULONG MessageId,
    _In_ PVOID SynchronizeFunction,
    _In_ PVOID SynchronizeContext)
{
    PNDIS6_ADAPTER_EXT Ext = (PNDIS6_ADAPTER_EXT)NdisInterruptHandle;
    PKINTERRUPT Interrupt = Ext->InterruptObject;

    if (Ext->MsiConnected)
    {
        if (MessageId >= Ext->MsiTable->MessageCount)
            return FALSE;
        Interrupt = Ext->MsiTable->MessageInfo[MessageId].InterruptObject;
    }
    if (!Interrupt)
        return FALSE;
    return KeSynchronizeExecution(Interrupt, (PKSYNCHRONIZE_ROUTINE)SynchronizeFunction, SynchronizeContext);
}

/* PROCESSORS *****************************************************************/

/* One group, group 0, and a processor's index is its number */

ULONG NTAPI NdisSystemActiveProcessorCount(_Out_opt_ PKAFFINITY ActiveProcessors)
{
    KAFFINITY Active = KeQueryActiveProcessors();

    if (ActiveProcessors)
        *ActiveProcessors = Active;
    return (ULONG)KeNumberProcessors;
}

USHORT NTAPI NdisActiveGroupCount(VOID)
{
    return 1;
}

USHORT NTAPI NdisMaxGroupCount(VOID)
{
    return 1;
}

ULONG NTAPI NdisGroupActiveProcessorCount(_In_ USHORT Group)
{
    return (Group == 0 || Group == ALL_PROCESSOR_GROUPS) ? (ULONG)KeNumberProcessors : 0;
}

KAFFINITY NTAPI NdisGroupActiveProcessorMask(_In_ USHORT Group)
{
    return (Group == 0) ? KeQueryActiveProcessors() : 0;
}

ULONG NTAPI NdisGroupMaxProcessorCount(_In_ USHORT Group)
{
    return NdisGroupActiveProcessorCount(Group);
}

ULONG NTAPI NdisProcessorNumberToIndex(_In_ PROCESSOR_NUMBER ProcNum)
{
    if (ProcNum.Group != 0 || ProcNum.Number >= (ULONG)KeNumberProcessors)
        return MAXULONG; /* INVALID_PROCESSOR_INDEX */
    return ProcNum.Number;
}

ULONG NTAPI NdisCurrentProcessorIndex(VOID)
{
    return KeGetCurrentProcessorNumber();
}

NDIS_STATUS NTAPI NdisProcessorIndexToNumber(_In_ ULONG ProcIndex, _Out_ PPROCESSOR_NUMBER ProcNum)
{
    RtlZeroMemory(ProcNum, sizeof(*ProcNum));
    if (ProcIndex >= (ULONG)KeNumberProcessors)
        return NDIS_STATUS_INVALID_PARAMETER;
    ProcNum->Number = (UCHAR)ProcIndex;
    return NDIS_STATUS_SUCCESS;
}

PROCESSOR_NUMBER NTAPI NdisCurrentGroupAndProcessor(VOID)
{
    PROCESSOR_NUMBER Number;

    Number.Group = 0;
    Number.Number = (UCHAR)KeGetCurrentProcessorNumber();
    Number.Reserved = 0;
    return Number;
}

/* NDIS_RSS_PROCESSOR */
typedef struct _NDIS6_RSS_PROCESSOR
{
    PROCESSOR_NUMBER ProcNum;
    USHORT PreferenceIndex;
    USHORT Reserved;
} NDIS6_RSS_PROCESSOR, *PNDIS6_RSS_PROCESSOR;

/* NDIS_RSS_PROCESSOR_INFO, revision 1 */
typedef struct _NDIS6_RSS_PROCESSOR_INFO
{
    NDIS_OBJECT_HEADER Header;
    ULONG Flags;
    PROCESSOR_NUMBER RssBaseProcessor;
    ULONG MaxNumRssProcessors;
    USHORT PreferredNumaNode;
    ULONG RssProcessorArrayOffset;
    ULONG RssProcessorCount;
    ULONG RssProcessorEntrySize;
} NDIS6_RSS_PROCESSOR_INFO, *PNDIS6_RSS_PROCESSOR_INFO;

/*
 * Which processors a card can spread what it receives over. Nobody sets that
 * up in PawOS yet (no protocol asks for it), so it is one processor. Drivers
 * size their queues with this: no answer means no queues at all to some.
 */
NDIS_STATUS NTAPI NdisGetRssProcessorInformation(
    _In_ NDIS_HANDLE NdisHandle, _Out_ PVOID RssProcessorInfo, _Inout_ PSIZE_T Size)
{
    PNDIS6_RSS_PROCESSOR_INFO Info = RssProcessorInfo;
    PNDIS6_RSS_PROCESSOR Processor;
    SIZE_T Needed = sizeof(*Info) + sizeof(*Processor);

    UNREFERENCED_PARAMETER(NdisHandle);

    if (Info == NULL || *Size < Needed)
    {
        *Size = Needed;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }

    RtlZeroMemory(Info, Needed);
    Info->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Info->Header.Revision = 1;
    Info->Header.Size = sizeof(*Info);
    Info->MaxNumRssProcessors = 1;
    Info->RssProcessorArrayOffset = sizeof(*Info);
    Info->RssProcessorCount = 1;
    Info->RssProcessorEntrySize = sizeof(*Processor);

    Processor = (PNDIS6_RSS_PROCESSOR)(Info + 1);
    RtlZeroMemory(Processor, sizeof(*Processor));

    *Size = Needed;
    return NDIS_STATUS_SUCCESS;
}

NDIS_STATUS NTAPI NdisGetHypervisorInfo(_Inout_ PVOID HypervisorInfo)
{
    UNREFERENCED_PARAMETER(HypervisorInfo);
    return NDIS_STATUS_NOT_SUPPORTED;
}

/* DRIVER AND MEMORY **********************************************************/

NDIS_STATUS
NTAPI
NdisSetOptionalHandlers(
    _In_ NDIS_HANDLE NdisHandle,
    _In_ PVOID OptionalHandlers)
{
    PNDIS_OBJECT_HEADER Header = OptionalHandlers;

    if (Header->Type == NDIS_OBJECT_TYPE_MINIPORT_PNP_CHARACTERISTICS)
    {
        PNDIS6_DRIVER_BLOCK Block = NdisHandle;
        PVOID *Handlers = (PVOID *)((PUCHAR)OptionalHandlers + sizeof(PVOID));

        /* NDIS_MINIPORT_PNP_CHARACTERISTICS: the header and four functions */
        if (Header->Size < 5 * sizeof(PVOID))
            return NDIS_STATUS_INVALID_PARAMETER;

        Block->MiniportAddDevice = Handlers[0];
        Block->MiniportRemoveDevice = Handlers[1];
        Block->MiniportFilterResourceRequirements = Handlers[2];
        Block->MiniportStartDevice = Handlers[3];
        return NDIS_STATUS_SUCCESS;
    }

    /* The rest is for extras (direct requests, offload of whole connections,
     * SR-IOV) that PawOS never asks a driver for, so none gets called. */
    DbgPrint("NDIS6: optional handlers of type 0x%x noted, not used\n", Header->Type);
    return NDIS_STATUS_SUCCESS;
}

VOID
NTAPI
NdisFreeMemoryWithTagPriority(
    _In_ NDIS_HANDLE NdisHandle,
    _In_ PVOID VirtualAddress,
    _In_ ULONG Tag)
{
    UNREFERENCED_PARAMETER(NdisHandle);
    ExFreePoolWithTag(VirtualAddress, Tag);
}

NDIS_STATUS
NTAPI
NdisMNetPnPEvent(
    _In_ NDIS_HANDLE MiniportAdapterHandle,
    _In_ PVOID NetPnPEventNotification)
{
    UNREFERENCED_PARAMETER(MiniportAdapterHandle);
    UNREFERENCED_PARAMETER(NetPnPEventNotification);
    return NDIS_STATUS_SUCCESS;
}

/* NET_BUFFER_LISTS ***********************************************************/

NDIS_STATUS
NTAPI
NdisAllocateNetBufferListContext(
    _In_ PNET_BUFFER_LIST NetBufferList,
    _In_ USHORT ContextSize,
    _In_ USHORT ContextBackFill,
    _In_ ULONG PoolTag)
{
    PNET_BUFFER_LIST_CONTEXT Context = NetBufferList->Context;

    /* Room left in front of the newest context? */
    if (Context && Context->Offset >= ContextSize)
    {
        Context->Offset -= ContextSize;
        return NDIS_STATUS_SUCCESS;
    }

    Context = ExAllocatePoolWithTag(NonPagedPool,
                                    FIELD_OFFSET(NET_BUFFER_LIST_CONTEXT, ContextData) + ContextSize + ContextBackFill,
                                    PoolTag ? PoolTag : NDIS6_CTX_TAG);
    if (!Context)
        return NDIS_STATUS_RESOURCES;
    Context->Next = NetBufferList->Context;
    Context->Size = ContextSize + ContextBackFill;
    Context->Offset = ContextBackFill;
    NetBufferList->Context = Context;
    return NDIS_STATUS_SUCCESS;
}

VOID
NTAPI
NdisFreeNetBufferListContext(
    _In_ PNET_BUFFER_LIST NetBufferList,
    _In_ USHORT ContextSize)
{
    PNET_BUFFER_LIST_CONTEXT Context = NetBufferList->Context;

    if (!Context)
        return;
    Context->Offset += ContextSize;
    if (Context->Offset < Context->Size)
        return;

    /* The one that came with the list lives inside its memory */
    if ((PVOID)Context == (PVOID)(NetBufferList + 1))
        return;
    NetBufferList->Context = Context->Next;
    ExFreePool(Context);
}

/* Copies MDLs that describe the packet's bytes from its data start on */
static NDIS_STATUS
Ndis6CloneMdls(
    _In_ PNET_BUFFER Source,
    _Out_ PMDL *Chain)
{
    PMDL Mdl, New, *Link = Chain;
    ULONG Offset = Source->CurrentMdlOffset, Left = Source->DataLength, Length;

    *Chain = NULL;
    for (Mdl = Source->CurrentMdl; Mdl && Left; Mdl = Mdl->Next, Offset = 0)
    {
        if (MmGetMdlByteCount(Mdl) <= Offset)
            continue;
        Length = min(MmGetMdlByteCount(Mdl) - Offset, Left);
        New = IoAllocateMdl((PUCHAR)MmGetMdlVirtualAddress(Mdl) + Offset, Length, FALSE, FALSE, NULL);
        if (!New)
            return NDIS_STATUS_RESOURCES;
        /* A partial MDL is right for pool memory and for locked pages */
        IoBuildPartialMdl(Mdl, New, (PUCHAR)MmGetMdlVirtualAddress(Mdl) + Offset, Length);
        New->Next = NULL;
        *Link = New;
        Link = &New->Next;
        Left -= Length;
    }
    return NDIS_STATUS_SUCCESS;
}

VOID
NTAPI
NdisFreeCloneNetBufferList(
    _In_ PNET_BUFFER_LIST CloneNetBufferList,
    _In_ ULONG FreeCloneFlags)
{
    PNET_BUFFER Nb, NextNb;
    PMDL Mdl, NextMdl;

    for (Nb = CloneNetBufferList->FirstNetBuffer; Nb; Nb = NextNb)
    {
        NextNb = Nb->Next;
        if (!(FreeCloneFlags & 2)) /* NDIS_CLONE_FLAGS_USE_ORIGINAL_MDLS */
        {
            for (Mdl = Nb->MdlChain; Mdl; Mdl = NextMdl)
            {
                NextMdl = Mdl->Next;
                IoFreeMdl(Mdl); /* unmaps a partial MDL first */
            }
        }
        ExFreePoolWithTag(Nb, NDIS6_CLONE_TAG);
    }
    CloneNetBufferList->FirstNetBuffer = NULL;
    if (CloneNetBufferList->NdisPoolHandle)
        NdisFreeNetBufferList(CloneNetBufferList);
    else
        ExFreePoolWithTag(CloneNetBufferList, NDIS6_CLONE_TAG);
}

PNET_BUFFER_LIST
NTAPI
NdisAllocateCloneNetBufferList(
    _In_ PNET_BUFFER_LIST OriginalNetBufferList,
    _In_opt_ NDIS_HANDLE NetBufferListPoolHandle,
    _In_opt_ NDIS_HANDLE NetBufferPoolHandle,
    _In_ ULONG AllocateCloneFlags)
{
    PNET_BUFFER_LIST Clone;
    PNET_BUFFER Source, Nb, *Link;

    UNREFERENCED_PARAMETER(NetBufferPoolHandle);

    if (NetBufferListPoolHandle)
    {
        Clone = NdisAllocateNetBufferList(NetBufferListPoolHandle, 0, 0);
        if (!Clone)
            return NULL;
    }
    else
    {
        Clone = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Clone), NDIS6_CLONE_TAG);
        if (!Clone)
            return NULL;
        RtlZeroMemory(Clone, sizeof(*Clone));
    }

    /* A NET_BUFFER that came with the list isn't used: every one of a copy
     * is freed the same way */
    Clone->FirstNetBuffer = NULL;
    Link = &Clone->FirstNetBuffer;
    for (Source = OriginalNetBufferList->FirstNetBuffer; Source; Source = Source->Next)
    {
        Nb = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Nb), NDIS6_CLONE_TAG);
        if (!Nb)
            goto Fail;
        RtlZeroMemory(Nb, sizeof(*Nb));
        *Link = Nb;
        Link = &Nb->Next;
        Nb->DataLength = Source->DataLength;
        if (AllocateCloneFlags & 2)
        {
            Nb->MdlChain = Source->MdlChain;
            Nb->CurrentMdl = Source->CurrentMdl;
            Nb->CurrentMdlOffset = Source->CurrentMdlOffset;
            Nb->DataOffset = Source->DataOffset;
        }
        else
        {
            if (Ndis6CloneMdls(Source, &Nb->MdlChain) != NDIS_STATUS_SUCCESS)
                goto Fail;
            Nb->CurrentMdl = Nb->MdlChain;
        }
    }
    return Clone;

Fail:
    NdisFreeCloneNetBufferList(Clone, AllocateCloneFlags);
    return NULL;
}

NDIS_HANDLE NTAPI NdisGetPoolFromNetBufferList(_In_ PNET_BUFFER_LIST NetBufferList)
{
    return NetBufferList->NdisPoolHandle;
}

VOID NTAPI NdisCopyReceiveNetBufferListInfo(_In_ PNET_BUFFER_LIST Dest, _In_ PNET_BUFFER_LIST Source)
{
    RtlCopyMemory(Dest->NetBufferListInfo, Source->NetBufferListInfo, sizeof(Dest->NetBufferListInfo));
}

VOID NTAPI NdisCopySendNetBufferListInfo(_In_ PNET_BUFFER_LIST Dest, _In_ PNET_BUFFER_LIST Source)
{
    RtlCopyMemory(Dest->NetBufferListInfo, Source->NetBufferListInfo, sizeof(Dest->NetBufferListInfo));
}

/* VIRTUAL FUNCTIONS **********************************************************/

/* Cards that can split themselves up between virtual machines (SR-IOV). There
 * is no hypervisor to hand the parts to, so the driver is told that it can't.
 * Intel's drivers import these for every card, also those that can't do it. */
NDIS_STATUS NTAPI NdisMEnableVirtualization(_In_ NDIS_HANDLE NdisMiniportHandle, _In_ USHORT NumVFs,
                                            _In_ BOOLEAN EnableVFMigration,
                                            _In_ BOOLEAN EnableMigrationInterrupt,
                                            _In_ BOOLEAN EnableVirtualization)
{
    UNREFERENCED_PARAMETER(NdisMiniportHandle);
    UNREFERENCED_PARAMETER(NumVFs);
    UNREFERENCED_PARAMETER(EnableVFMigration);
    UNREFERENCED_PARAMETER(EnableMigrationInterrupt);
    return EnableVirtualization ? NDIS_STATUS_NOT_SUPPORTED : NDIS_STATUS_SUCCESS;
}

/* Returns the number of bytes read */
ULONG NTAPI NdisMGetVirtualFunctionBusData(_In_ NDIS_HANDLE NdisMiniportHandle, _In_ USHORT VFId,
                                           _Out_ PVOID Buffer, _In_ ULONG Offset, _In_ ULONG Length)
{
    UNREFERENCED_PARAMETER(NdisMiniportHandle);
    UNREFERENCED_PARAMETER(VFId);
    UNREFERENCED_PARAMETER(Offset);
    /* What the bus answers where there is no device */
    RtlFillMemory(Buffer, Length, 0xFF);
    return 0;
}

/* Returns the number of bytes written */
ULONG NTAPI NdisMSetVirtualFunctionBusData(_In_ NDIS_HANDLE NdisMiniportHandle, _In_ USHORT VFId,
                                           _In_ PVOID Buffer, _In_ ULONG Offset, _In_ ULONG Length)
{
    UNREFERENCED_PARAMETER(NdisMiniportHandle);
    UNREFERENCED_PARAMETER(VFId);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Offset);
    UNREFERENCED_PARAMETER(Length);
    return 0;
}

NDIS_STATUS NTAPI NdisMGetVirtualFunctionLocation(_In_ NDIS_HANDLE NdisMiniportHandle, _In_ USHORT VFId,
                                                  _Out_ PUSHORT SegmentNumber, _Out_ PUCHAR BusNumber,
                                                  _Out_ PUCHAR FunctionNumber)
{
    UNREFERENCED_PARAMETER(NdisMiniportHandle);
    UNREFERENCED_PARAMETER(VFId);
    *SegmentNumber = 0;
    *BusNumber = 0;
    *FunctionNumber = 0;
    return NDIS_STATUS_NOT_SUPPORTED;
}

NDIS_STATUS NTAPI NdisMQueryProbedBars(_In_ NDIS_HANDLE NdisMiniportHandle,
                                       _Out_writes_(6) PULONG BaseRegisterValues)
{
    UNREFERENCED_PARAMETER(NdisMiniportHandle);
    RtlZeroMemory(BaseRegisterValues, 6 * sizeof(ULONG));
    return NDIS_STATUS_NOT_SUPPORTED;
}

/* The Vista form of NdisGetProcessorInformationEx. Drivers that get no answer
 * spread their work over the processors without knowing which belong together. */
NDIS_STATUS NTAPI NdisGetProcessorInformation(_Inout_ PVOID SystemProcessorInfo)
{
    UNREFERENCED_PARAMETER(SystemProcessorInfo);
    return NDIS_STATUS_NOT_SUPPORTED;
}

/* PORTS, IDLE, RESET *********************************************************/

/* A card has port 0. More ports only appear for things like virtual Wi-Fi
 * adapters, which nothing of ours would use. */
NDIS_STATUS NTAPI NdisMAllocatePort(_In_ NDIS_HANDLE NdisMiniportHandle, _Inout_ PVOID PortCharacteristics)
{
    UNREFERENCED_PARAMETER(NdisMiniportHandle);
    UNREFERENCED_PARAMETER(PortCharacteristics);
    return NDIS_STATUS_NOT_SUPPORTED;
}

NDIS_STATUS NTAPI NdisMFreePort(_In_ NDIS_HANDLE NdisMiniportHandle, _In_ ULONG PortNumber)
{
    UNREFERENCED_PARAMETER(NdisMiniportHandle);
    UNREFERENCED_PARAMETER(PortNumber);
    return NDIS_STATUS_INVALID_PORT;
}

/* These answer a request to put an unused card to sleep. We never make one,
 * so there is nothing to answer. */
VOID NTAPI NdisMIdleNotificationConfirm(_In_ NDIS_HANDLE MiniportAdapterHandle, _In_ ULONG IdlePowerState)
{
    UNREFERENCED_PARAMETER(MiniportAdapterHandle);
    UNREFERENCED_PARAMETER(IdlePowerState);
}

VOID NTAPI NdisMIdleNotificationComplete(_In_ NDIS_HANDLE MiniportAdapterHandle)
{
    UNREFERENCED_PARAMETER(MiniportAdapterHandle);
}

static VOID NTAPI
Ndis6ResetWorker(_In_ PDEVICE_OBJECT DeviceObject, _In_opt_ PVOID Context)
{
    PIO_WORKITEM WorkItem = Context;
    PLOGICAL_ADAPTER Adapter = DeviceObject->DeviceExtension;

    IoFreeWorkItem(WorkItem);
    MiniReset(Adapter);
}

/* The driver found its card stuck and asks to be reset, from any level */
VOID NTAPI NdisMResetMiniport(_In_ NDIS_HANDLE MiniportAdapterHandle)
{
    PLOGICAL_ADAPTER Adapter = MiniportAdapterHandle;
    PIO_WORKITEM WorkItem;

    WorkItem = IoAllocateWorkItem(Adapter->NdisMiniportBlock.DeviceObject);
    if (WorkItem)
        IoQueueWorkItem(WorkItem, Ndis6ResetWorker, DelayedWorkQueue, WorkItem);
}

/* PROCESSORS *****************************************************************/

/* As documented for NdisGetProcessorInformationEx (NDIS 6.30) */
typedef struct _NDIS6_PROCESSOR_INFO_EX
{
    PROCESSOR_NUMBER ProcNum;
    ULONG SocketId;
    ULONG CoreId;
    ULONG HyperThreadId;
    USHORT NodeId;
    USHORT NodeDistance;
} NDIS6_PROCESSOR_INFO_EX, *PNDIS6_PROCESSOR_INFO_EX;

typedef struct _NDIS6_SYSTEM_PROCESSOR_INFO_EX
{
    NDIS_OBJECT_HEADER Header;
    ULONG Flags;
    ULONG NumSockets;
    ULONG NumCores;
    ULONG NumCoresPerSocket;
    ULONG MaxHyperThreadingProcsPerCore;
    ULONG NumberOfProcessors;
    ULONG ProcessorInfoOffset;
    ULONG ProcessorInfoEntrySize;
} NDIS6_SYSTEM_PROCESSOR_INFO_EX, *PNDIS6_SYSTEM_PROCESSOR_INFO_EX;

/* One socket, every processor a core of its own: right for spreading work,
 * whatever the real chip looks like */
NDIS_STATUS NTAPI
NdisGetProcessorInformationEx(
    _In_opt_ NDIS_HANDLE NdisHandle,
    _Out_writes_bytes_opt_(*Size) PVOID SystemProcessorInfo,
    _Inout_ PSIZE_T Size)
{
    PNDIS6_SYSTEM_PROCESSOR_INFO_EX Info = SystemProcessorInfo;
    PNDIS6_PROCESSOR_INFO_EX Entry;
    ULONG Count = (ULONG)KeNumberProcessors, i;
    SIZE_T Needed = sizeof(*Info) + Count * sizeof(*Entry);

    UNREFERENCED_PARAMETER(NdisHandle);

    if (!Info || *Size < Needed)
    {
        *Size = Needed;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }

    RtlZeroMemory(Info, Needed);
    Info->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Info->Header.Revision = 1;
    Info->Header.Size = sizeof(*Info);
    Info->NumSockets = 1;
    Info->NumCores = Count;
    Info->NumCoresPerSocket = Count;
    Info->MaxHyperThreadingProcsPerCore = 1;
    Info->NumberOfProcessors = Count;
    Info->ProcessorInfoOffset = sizeof(*Info);
    Info->ProcessorInfoEntrySize = sizeof(*Entry);

    Entry = (PNDIS6_PROCESSOR_INFO_EX)(Info + 1);
    for (i = 0; i < Count; i++)
    {
        Entry[i].ProcNum.Number = (UCHAR)i;
        Entry[i].CoreId = i;
    }
    *Size = Needed;
    return NDIS_STATUS_SUCCESS;
}

/* EOF */
