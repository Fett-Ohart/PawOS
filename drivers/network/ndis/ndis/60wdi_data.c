/*
 * PROJECT:     PawOS NDIS library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WDI: the packets
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * Going out, a frame from nwifi.sys is copied into one of our own, gets its
 * notes for the driver (WDI_FRAME_METADATA) and the driver's descriptor, and
 * waits in a queue: one per receiver and traffic class, or a single one if
 * the card sorts by itself. The driver is told about a queue and takes as many
 * frames as it can carry. It tells us twice about each: when the card has
 * fetched it, and when it has been sent.
 *
 * The driver's functions are never called with a lock held, and those that
 * hand frames over or back only from WdiTxWork, which never runs twice at the
 * same time. So the driver may call us from under its own locks.
 *
 * Coming in, the driver says there's something, and we take it and pass it on.
 */

#include "ndis6_wdi.h"

#define ETHERTYPE_EAPOL             0x888E
#define ETHERTYPE_ARP               0x0806

#define DOT11_HEADER                24
#define DOT11_QOS_HEADER            26
#define DOT11_FC0_DATA_MASK         0xFC    /* type and subtype */
#define DOT11_FC0_DATA              0x08
#define DOT11_FC0_QOS               0x80
#define SNAP_HEADER                 8

#define WDI_TX_ROUNDS               32

static VOID WdiTxKick(_In_ PWDI_ADAPTER Wdi)
{
    KeInsertQueueDpc(&Wdi->TxDpc, NULL, NULL);
}

/* ==== Frames ============================================================= */

static
PWDI_FRAME
WdiTakeFrame(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PLIST_ENTRY List)
{
    PWDI_FRAME Frame = NULL;
    KIRQL Irql;

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    if (!IsListEmpty(List))
    {
        Frame = CONTAINING_RECORD(RemoveHeadList(List), WDI_FRAME, Link);
        Wdi->FramesOut++;
    }
    KeReleaseSpinLock(&Wdi->TxLock, Irql);

    if (Frame != NULL)
    {
        Frame->HasDescriptor = FALSE;
        Frame->TransferDone = FALSE;
        Frame->SendDone = FALSE;
        Frame->Status = WDI_TxFrameStatus_Ok;
        Frame->Original = NULL;
    }
    return Frame;
}

static
VOID
WdiGiveFrame(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PWDI_FRAME Frame)
{
    KIRQL Irql;

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    Frame->State = WdiFrameFree;
    if (Frame->Injected)
    {
        Frame->Nbl = NULL;
        Frame->MetaData = NULL;
        InsertTailList(&Wdi->FreeInjected, &Frame->Link);
    }
    else
    {
        InsertTailList(&Wdi->FreeFrames, &Frame->Link);
    }
    Wdi->FramesOut--;
    KeReleaseSpinLock(&Wdi->TxLock, Irql);
}

static
VOID
WdiCompleteUp(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PNET_BUFFER_LIST Nbl,
    _In_ NDIS_STATUS Status)
{
    ULONG Flags = 0;

    if (KeGetCurrentIrql() == DISPATCH_LEVEL)
        Flags = NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL;

    NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;
    NET_BUFFER_LIST_STATUS(Nbl) = Status;
    NdisMSendNetBufferListsComplete((NDIS_HANDLE)Wdi->Handle, Nbl, Flags);
}

/* The frame's way ends here: back to its owner */
static
VOID
WdiFinishFrame(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PWDI_FRAME Frame)
{
    PNET_BUFFER_LIST Original = Frame->Original;
    PNET_BUFFER_LIST Nbl = Frame->Nbl;
    WDI_TX_FRAME_STATUS Status = Frame->Status;
    BOOLEAN Injected = Frame->Injected;

    if (Frame->HasDescriptor)
    {
        Wdi->Data.TxTargetDescDeInitHandler(Wdi->Tal, Nbl);
        Frame->HasDescriptor = FALSE;
    }

    if (Status == WDI_TxFrameStatus_Ok)
    {
        Wdi->TxOk++;
        Wdi->TxBytes += Frame->Length;
    }
    else
    {
        Wdi->TxErrors++;
    }

    WdiGiveFrame(Wdi, Frame);

    if (Injected)
        Wdi->Data.TxTalSendCompleteHandler(Wdi->Tal, Nbl, Status);
    else if (Original != NULL)
        WdiCompleteUp(Wdi, Original, Status == WDI_TxFrameStatus_Ok ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE);
}

/* TxLock held */
static
VOID
WdiEnqueue(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PWDI_FRAME Frame,
    _In_ BOOLEAN First)
{
    PWDI_PEER Peer = &Wdi->Peers[Frame->Peer];
    PWDI_QUEUE Queue = &Peer->Queue[Frame->Tid];

    if (First)
        InsertHeadList(&Queue->Frames, &Frame->Link);
    else
        InsertTailList(&Queue->Frames, &Frame->Link);
    Frame->State = WdiFrameQueued;
    Queue->Count++;
    Peer->Backlogged |= 1u << Frame->Tid;
    Wdi->ActiveFrames++;
}

/* TxLock held */
static
PWDI_FRAME
WdiDequeue(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PWDI_PEER Peer,
    _In_ ULONG Tid)
{
    PWDI_QUEUE Queue = &Peer->Queue[Tid];
    PWDI_FRAME Frame;

    if (IsListEmpty(&Queue->Frames))
        return NULL;

    Frame = CONTAINING_RECORD(RemoveHeadList(&Queue->Frames), WDI_FRAME, Link);
    if (--Queue->Count == 0)
        Peer->Backlogged &= ~(1u << Tid);
    Wdi->ActiveFrames--;
    return Frame;
}

/* TxLock held: hands frames of one queue to the driver, within its limits */
static
PNET_BUFFER_LIST
WdiHandOver(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PWDI_PEER Peer,
    _In_ ULONG Tid,
    _In_ ULONG Quantum,
    _In_ ULONG MaxFrames,
    _In_ ULONG Credit,
    _Inout_ PNET_BUFFER_LIST **Tail)
{
    PNET_BUFFER_LIST First = NULL;
    PWDI_QUEUE Queue = &Peer->Queue[Tid];
    ULONG Bytes = 0, Count = 0, Cost = 0;

    while (!IsListEmpty(&Queue->Frames))
    {
        PWDI_FRAME Frame = CONTAINING_RECORD(Queue->Frames.Flink, WDI_FRAME, Link);
        ULONG Length = NET_BUFFER_DATA_LENGTH(NET_BUFFER_LIST_FIRST_NB(Frame->Nbl));

        if (Count >= MaxFrames)
            break;
        if (Cost + Frame->MetaData->u.txMetaData.TxCost > Credit)
            break;
        if (Count != 0 && Bytes + Length > Quantum)
            break;
        if (Wdi->TalParameters.MaxOutstandingTransfers != 0 &&
            Wdi->Transfers >= Wdi->TalParameters.MaxOutstandingTransfers)
            break;

        WdiDequeue(Wdi, Peer, Tid);
        Frame->State = WdiFrameWithDriver;
        InitializeListHead(&Frame->Link);
        Frame->TransferDone = FALSE;
        Frame->SendDone = FALSE;
        Wdi->Transfers++;
        InterlockedIncrement(&Peer->WithDriver);

        NET_BUFFER_LIST_NEXT_NBL(Frame->Nbl) = NULL;
        if (First == NULL)
            First = Frame->Nbl;
        **Tail = Frame->Nbl;
        *Tail = &NET_BUFFER_LIST_NEXT_NBL(Frame->Nbl);

        Count++;
        Bytes += Length;
        Cost += Frame->MetaData->u.txMetaData.TxCost;
    }
    return First;
}

/* ==== The work on the way out ============================================ */

static
VOID
WdiTxFinishDone(
    _In_ PWDI_ADAPTER Wdi)
{
    KIRQL Irql;

    for (;;)
    {
        PWDI_FRAME Frame = NULL;

        KeAcquireSpinLock(&Wdi->TxLock, &Irql);
        if (!IsListEmpty(&Wdi->Done))
            Frame = CONTAINING_RECORD(RemoveHeadList(&Wdi->Done), WDI_FRAME, Link);
        KeReleaseSpinLock(&Wdi->TxLock, Irql);

        if (Frame == NULL)
            break;
        WdiFinishFrame(Wdi, Frame);
    }
}

/* Gets the driver's descriptor for new frames and puts them into their queues */
static
VOID
WdiTxTakeIn(
    _In_ PWDI_ADAPTER Wdi)
{
    KIRQL Irql;

    for (;;)
    {
        PWDI_FRAME Frame = NULL;
        NDIS_STATUS Status = NDIS_STATUS_SUCCESS;

        KeAcquireSpinLock(&Wdi->TxLock, &Irql);
        if (!IsListEmpty(&Wdi->Intake))
            Frame = CONTAINING_RECORD(RemoveHeadList(&Wdi->Intake), WDI_FRAME, Link);
        KeReleaseSpinLock(&Wdi->TxLock, Irql);

        if (Frame == NULL)
            break;

        Wdi->Data.TxTargetDescInitHandler(Wdi->Tal, Frame->Nbl, &Status);
        if (Status == NDIS_STATUS_RESOURCES && Wdi->FramesOut > 1)
        {
            /* The driver is out of descriptors: again when a frame is done */
            KeAcquireSpinLock(&Wdi->TxLock, &Irql);
            InsertHeadList(&Wdi->Intake, &Frame->Link);
            KeReleaseSpinLock(&Wdi->TxLock, Irql);
            break;
        }
        if (Status != NDIS_STATUS_SUCCESS)
        {
            Frame->Status = WDI_TxFrameStatus_Discard;
            WdiFinishFrame(Wdi, Frame);
            continue;
        }
        Frame->HasDescriptor = TRUE;

        KeAcquireSpinLock(&Wdi->TxLock, &Irql);
        if (!Wdi->Peers[Frame->Peer].Valid || Wdi->Peers[Frame->Peer].Leaving)
        {
            Frame->Status = WDI_TxFrameStatus_Discard;
            InsertTailList(&Wdi->Done, &Frame->Link);
            Frame->State = WdiFrameDone;
        }
        else
        {
            WdiEnqueue(Wdi, Frame, FALSE);
        }
        KeReleaseSpinLock(&Wdi->TxLock, Irql);
    }
}

/* Offers each queue to the driver once. Returns if anything moved. */
static
BOOLEAN
WdiTxOffer(
    _In_ PWDI_ADAPTER Wdi)
{
    ULONG Index, Tid;
    BOOLEAN Moved = FALSE;
    KIRQL Irql;

    for (Index = 0; Index < WDI_MAX_PEERS; Index++)
    {
        PWDI_PEER Peer = &Wdi->Peers[Index];

        /* From the highest class to the lowest */
        for (Tid = WDI_MAX_TIDS; Peer->Backlogged != 0 && Tid-- != 0; )
        {
            PWDI_QUEUE Queue = &Peer->Queue[Tid];
            WDI_PORT_ID PortId;
            WDI_PEER_ID PeerId;
            WDI_EXTENDED_TID ExTid;
            ULONG Count, Active;

            KeAcquireSpinLock(&Wdi->TxLock, &Irql);
            Count = Queue->Count;
            Active = Wdi->ActiveFrames;
            if (Count == 0 || Queue->Paused != 0 || !Peer->Valid ||
                (Wdi->TalParameters.MaxOutstandingTransfers != 0 &&
                 Wdi->Transfers >= Wdi->TalParameters.MaxOutstandingTransfers))
            {
                KeReleaseSpinLock(&Wdi->TxLock, Irql);
                continue;
            }
            Wdi->Current = Queue;
            Wdi->CurrentPeer = (UCHAR)Index;
            Wdi->CurrentTid = (UCHAR)Tid;
            PortId = Peer->PortId;
            PeerId = Peer->PeerId;
            ExTid = (WDI_EXTENDED_TID)Tid;
            KeReleaseSpinLock(&Wdi->TxLock, Irql);

            if (Tid >= 17 && Tid <= 24)
                Wdi->Data.TxTalSendHandler(Wdi->Tal, PortId, PeerId, ExTid, (UINT16)min(Count, MAXUSHORT), Active, FALSE);
            else
                Wdi->Data.TxDataSendHandler(Wdi->Tal, PortId, PeerId, ExTid, (UINT16)min(Count, MAXUSHORT), Active, FALSE);

            KeAcquireSpinLock(&Wdi->TxLock, &Irql);
            Wdi->Current = NULL;
            if (Queue->Count < Count)
                Moved = TRUE;
            KeReleaseSpinLock(&Wdi->TxLock, Irql);
        }
    }
    return Moved;
}

/* Whoever comes first does the work, for everybody who comes meanwhile too */
static
VOID
WdiTxWork(
    _In_ PWDI_ADAPTER Wdi)
{
    LONG Requests;
    ULONG Round;

    if (InterlockedIncrement(&Wdi->TxRequests) != 1)
        return;

    do
    {
        Requests = InterlockedCompareExchange(&Wdi->TxRequests, 0, 0);

        WdiTxFinishDone(Wdi);
        WdiTxTakeIn(Wdi);
        for (Round = 0; Round < WDI_TX_ROUNDS; Round++)
        {
            if (!WdiTxOffer(Wdi))
                break;
        }
        if (Round == WDI_TX_ROUNDS)
            WdiTxKick(Wdi);
        WdiTxFinishDone(Wdi);
    } while (InterlockedCompareExchange(&Wdi->TxRequests, 0, Requests) != Requests);
}

static
VOID
NTAPI
WdiTxDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    WdiTxWork((PWDI_ADAPTER)Context);
}

/* ==== What the driver calls, on the way out ============================== */

static
VOID
NTAPI
WdiApiTxDequeue(
    _In_ NDIS_HANDLE Path,
    _In_ UINT32 Quantum,
    _In_ UINT8 MaxNumFrames,
    _In_ UINT16 Credit,
    _Out_ PNET_BUFFER_LIST *Nbl)
{
    PWDI_ADAPTER Wdi = Path;
    PNET_BUFFER_LIST *Tail = Nbl;
    KIRQL Irql;

    *Nbl = NULL;
    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    if (Wdi->Current != NULL)
    {
        WdiHandOver(Wdi, &Wdi->Peers[Wdi->CurrentPeer], Wdi->CurrentTid,
                    Quantum,
                    MaxNumFrames == WDI_TX_MAX_FRAME_COUNT_INVALID ? MAXULONG : MaxNumFrames,
                    Credit == WDI_TX_CREDIT_INVALID ? MAXULONG : Credit,
                    &Tail);
    }
    KeReleaseSpinLock(&Wdi->TxLock, Irql);
}

static
VOID
NTAPI
WdiApiTxReleaseFrames(
    _In_ NDIS_HANDLE Path,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ UINT32 ExTidBitmask,
    _In_ UINT8 MaxNumFrames,
    _In_ UINT16 Credit,
    _Out_ PNET_BUFFER_LIST *Nbl)
{
    PWDI_ADAPTER Wdi = Path;
    PNET_BUFFER_LIST *Tail = Nbl;
    ULONG Index, Tid;
    KIRQL Irql;

    *Nbl = NULL;
    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    for (Index = 0; Index < WDI_MAX_PEERS; Index++)
    {
        PWDI_PEER Peer = &Wdi->Peers[Index];

        if (!Peer->Valid || Peer->PeerId != PeerId || Peer->PortId != PortId)
            continue;
        for (Tid = 0; Tid < WDI_MAX_TIDS; Tid++)
        {
            if ((ExTidBitmask & (1u << Tid)) != 0 && Peer->Queue[Tid].Count != 0)
            {
                WdiHandOver(Wdi, Peer, Tid, MAXULONG,
                            MaxNumFrames == WDI_TX_MAX_FRAME_COUNT_INVALID ? MAXULONG : MaxNumFrames,
                            Credit == WDI_TX_CREDIT_INVALID ? MAXULONG : Credit,
                            &Tail);
                goto Out;
            }
        }
    }
Out:
    KeReleaseSpinLock(&Wdi->TxLock, Irql);
}

/* TxLock held: both messages about the frame have come */
static
VOID
WdiFrameIsDone(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PWDI_FRAME Frame)
{
    if (Frame->State != WdiFrameWithDriver)
        return;

    InterlockedDecrement(&Wdi->Peers[Frame->Peer].WithDriver);

    if (Frame->Status == WDI_TxFrameStatus_SendPostponed &&
        Wdi->Running && Wdi->Peers[Frame->Peer].Valid && !Wdi->Peers[Frame->Peer].Leaving)
    {
        /* The receiver is asleep: the frame goes back to the front */
        Frame->Status = WDI_TxFrameStatus_Ok;
        WdiEnqueue(Wdi, Frame, TRUE);
        return;
    }
    Frame->State = WdiFrameDone;
    InsertTailList(&Wdi->Done, &Frame->Link);
}

static
PWDI_FRAME
WdiFrameFromNbl(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PNET_BUFFER_LIST Nbl)
{
    PWDI_FRAME_METADATA MetaData = Nbl->MiniportReserved[0];
    PWDI_FRAME Frame;

    if (MetaData == NULL || MetaData->FrameID == 0 || MetaData->FrameID > WDI_FRAME_COUNT)
        return NULL;
    Frame = &Wdi->Frames[MetaData->FrameID - 1];
    return (Frame->Nbl == Nbl) ? Frame : NULL;
}

static
VOID
NTAPI
WdiApiTxTransferComplete(
    _In_ NDIS_HANDLE Path,
    _In_ WDI_TX_FRAME_STATUS TxFrameStatus,
    _In_ PNET_BUFFER_LIST Nbl)
{
    PWDI_ADAPTER Wdi = Path;
    PNET_BUFFER_LIST Next;
    KIRQL Irql;

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    for (; Nbl != NULL; Nbl = Next)
    {
        PWDI_FRAME Frame = WdiFrameFromNbl(Wdi, Nbl);

        Next = NET_BUFFER_LIST_NEXT_NBL(Nbl);
        if (Frame == NULL || Frame->State != WdiFrameWithDriver || Frame->TransferDone)
        {
            DbgPrint("WDI: the driver completes a frame it doesn't have\n");
            continue;
        }
        Frame->TransferDone = TRUE;
        if (Wdi->Transfers != 0)
            Wdi->Transfers--;
        if (TxFrameStatus != WDI_TxFrameStatus_Ok)
            Frame->Status = TxFrameStatus;
        if (TxFrameStatus != WDI_TxFrameStatus_Ok || Frame->SendDone || !Frame->NeedSendDone)
            WdiFrameIsDone(Wdi, Frame);
    }
    KeReleaseSpinLock(&Wdi->TxLock, Irql);
    WdiTxKick(Wdi);
}

static
VOID
NTAPI
WdiApiTxSendComplete(
    _In_ NDIS_HANDLE Path,
    _In_ WDI_TX_FRAME_STATUS TxFrameStatus,
    _In_ UINT16 NumCompletedSends,
    _In_ WDI_FRAME_ID *FrameIdList,
    _In_opt_ WDI_TX_COMPLETE_DATA *CompleteList)
{
    PWDI_ADAPTER Wdi = Path;
    ULONG i;
    KIRQL Irql;

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    for (i = 0; i < NumCompletedSends; i++)
    {
        PWDI_FRAME Frame;

        if (FrameIdList[i] == 0 || FrameIdList[i] > WDI_FRAME_COUNT)
            continue;
        Frame = &Wdi->Frames[FrameIdList[i] - 1];
        if (Frame->State != WdiFrameWithDriver || Frame->SendDone)
            continue;

        Frame->SendDone = TRUE;
        Frame->Status = TxFrameStatus;
        if (CompleteList != NULL && TxFrameStatus == WDI_TxFrameStatus_SendPostponed)
        {
            PWDI_TX_METADATA Tx = &Frame->MetaData->u.txMetaData;

            Tx->SeqCtl = CompleteList[i].SeqCtl;
            Tx->PnLength = CompleteList[i].PnLength;
            Tx->MpduPn = CompleteList[i].MpduPN;
            Tx->ReplayIHVReserved0 = CompleteList[i].ReplayIHVReserved0;
            Tx->ReplayIHVReserved1 = CompleteList[i].ReplayIHVReserved1;
        }
        if (Frame->TransferDone)
            WdiFrameIsDone(Wdi, Frame);
    }
    KeReleaseSpinLock(&Wdi->TxLock, Irql);
    WdiTxKick(Wdi);
}

static
VOID
NTAPI
WdiApiTxQueryRaTidState(
    _In_ NDIS_HANDLE Path,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ WDI_EXTENDED_TID ExTid,
    _Out_ NDIS_STATUS *Status,
    _Out_ PUINT16 QueueLength)
{
    PWDI_ADAPTER Wdi = Path;
    ULONG Index;
    KIRQL Irql;

    *Status = NDIS_STATUS_FAILURE;
    *QueueLength = 0;
    if (ExTid >= WDI_MAX_TIDS)
        return;

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    for (Index = 0; Index < WDI_MAX_PEERS; Index++)
    {
        PWDI_PEER Peer = &Wdi->Peers[Index];

        if (Peer->Valid && Peer->PeerId == PeerId && Peer->PortId == PortId)
        {
            *QueueLength = (UINT16)Peer->Queue[ExTid].Count;
            *Status = NDIS_STATUS_SUCCESS;
            break;
        }
    }
    KeReleaseSpinLock(&Wdi->TxLock, Irql);
}

/* Sets or takes back reasons to wait. The peer without a number keeps what was
 * said to all of them, for those who come later. */
static
VOID
WdiChangePause(
    _In_ PWDI_ADAPTER Wdi,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ UINT32 ExTidBitmask,
    _In_ ULONG Set,
    _In_ ULONG Clear)
{
    ULONG Index, Tid;
    KIRQL Irql;

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    for (Index = 0; Index < WDI_MAX_PEERS; Index++)
    {
        PWDI_PEER Peer = &Wdi->Peers[Index];

        if (!Peer->Valid)
            continue;
        if (PeerId != WDI_PEER_ANY && Peer->PeerId != PeerId)
            continue;
        if (PortId != WDI_PORT_ANY && Peer->PortId != PortId)
            continue;
        for (Tid = 0; Tid < WDI_MAX_TIDS; Tid++)
        {
            if ((ExTidBitmask & (1u << Tid)) != 0 || Wdi->DataCapabilities.TransmitCapabilities.TargetPriorityQueueing)
                Peer->Queue[Tid].Paused = (Peer->Queue[Tid].Paused | Set) & ~Clear;
        }
    }
    KeReleaseSpinLock(&Wdi->TxLock, Irql);
}

static
VOID
NTAPI
WdiApiTxSendPause(
    _In_ NDIS_HANDLE Path,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ UINT32 ExTidBitmask,
    _In_ WDI_TX_PAUSE_REASON Reason)
{
    WdiChangePause(Path, PortId, PeerId, ExTidBitmask, Reason, 0);
}

static
VOID
NTAPI
WdiApiTxSendRestart(
    _In_ NDIS_HANDLE Path,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ UINT32 ExTidBitmask,
    _In_ WDI_TX_PAUSE_REASON Reason)
{
    WdiChangePause(Path, PortId, PeerId, ExTidBitmask, 0, Reason);
    WdiTxKick(Path);
}

/* TxLock held */
static
ULONG
WdiFindPeer(
    _In_ PWDI_ADAPTER Wdi,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId)
{
    ULONG Index;

    if (PeerId != WDI_PEER_ANY)
    {
        for (Index = 0; Index < WDI_NO_PEER; Index++)
        {
            if (Wdi->Peers[Index].Valid && Wdi->Peers[Index].PeerId == PeerId &&
                Wdi->Peers[Index].PortId == PortId)
                return Index;
        }
    }
    return WDI_NO_PEER;
}

static
VOID
WdiFillMetaData(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PWDI_FRAME Frame,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ BOOLEAN IsUnicast,
    _In_ BOOLEAN LegacyRates,
    _In_ UINT16 Ethertype,
    _In_ WDI_EXEMPTION_ACTION_TYPE Exemption)
{
    PWDI_FRAME_METADATA MetaData = Frame->MetaData;
    PWDI_TX_METADATA Tx = &MetaData->u.txMetaData;

    RtlZeroMemory(MetaData, Wdi->MetaDataSize);
    MetaData->pNBL = Frame->Nbl;
    MetaData->FrameID = (WDI_FRAME_ID)(Frame - Wdi->Frames + 1);
    Tx->PortID = PortId;
    Tx->PeerID = PeerId;
    Tx->ExTID = Frame->Tid;
    Tx->IsUnicast = IsUnicast;
    Tx->bAllowLegacyRates = LegacyRates;
    Tx->Ethertype = Ethertype;
    Tx->ExemptionAction = Exemption;
    Tx->TxCost = 1;

    Frame->NeedSendDone = !Wdi->DataCapabilities.TransmitCapabilities.ExplicitSendCompleteFlagRequired ||
                          Tx->bTxCompleteRequired;
}

/* Frames the driver makes itself, to log in to a network for example */
static
VOID
NTAPI
WdiApiTxInjectFrame(
    _In_ NDIS_HANDLE Path,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ WDI_EXTENDED_TID ExTid,
    _In_ PNET_BUFFER_LIST Nbl,
    _In_ BOOLEAN bIsUnicast,
    _In_ BOOLEAN bUseLegacyRates,
    _In_ UINT16 Ethertype,
    _In_ WDI_EXEMPTION_ACTION_TYPE ExemptionAction)
{
    PWDI_ADAPTER Wdi = Path;
    PNET_BUFFER_LIST Next;
    KIRQL Irql;

    for (; Nbl != NULL; Nbl = Next)
    {
        PWDI_FRAME Frame = WdiTakeFrame(Wdi, &Wdi->FreeInjected);

        Next = NET_BUFFER_LIST_NEXT_NBL(Nbl);
        NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;

        if (Frame == NULL || Nbl->MiniportReserved[0] == NULL)
        {
            DbgPrint("WDI: no room for a frame of the driver\n");
            if (Frame != NULL)
                WdiGiveFrame(Wdi, Frame);
            Wdi->Data.TxTalSendCompleteHandler(Wdi->Tal, Nbl, WDI_TxFrameStatus_Discard);
            continue;
        }

        Frame->Nbl = Nbl;
        Frame->MetaData = Nbl->MiniportReserved[0];
        Frame->Tid = (UCHAR)(ExTid < WDI_MAX_TIDS ? ExTid : WDI_EXT_TID_NON_QOS);
        Frame->Length = NET_BUFFER_DATA_LENGTH(NET_BUFFER_LIST_FIRST_NB(Nbl));
        WdiFillMetaData(Wdi, Frame, PortId, PeerId, bIsUnicast, bUseLegacyRates, Ethertype, ExemptionAction);

        KeAcquireSpinLock(&Wdi->TxLock, &Irql);
        Frame->Peer = (UCHAR)WdiFindPeer(Wdi, PortId, PeerId);
        Frame->State = WdiFrameIntake;
        InsertTailList(&Wdi->Intake, &Frame->Link);
        KeReleaseSpinLock(&Wdi->TxLock, Irql);
    }
    WdiTxKick(Wdi);
}

static
VOID
NTAPI
WdiApiTxAbortConfirm(
    _In_ NDIS_HANDLE Path)
{
    KeSetEvent(&((PWDI_ADAPTER)Path)->AbortEvent, IO_NO_INCREMENT, FALSE);
}

static
VOID
NTAPI
WdiApiRxStopConfirm(
    _In_ NDIS_HANDLE Path)
{
}

static
VOID
NTAPI
WdiApiRxFlushConfirm(
    _In_ NDIS_HANDLE Path)
{
}

static
PWDI_FRAME_METADATA
NTAPI
WdiApiAllocateMetaData(
    _In_ NDIS_HANDLE Path)
{
    PWDI_ADAPTER Wdi = Path;
    PWDI_FRAME_METADATA MetaData;

    MetaData = ExAllocatePoolWithTag(NonPagedPool, Wdi->MetaDataSize, NDIS6_WDI_TAG);
    if (MetaData != NULL)
        RtlZeroMemory(MetaData, Wdi->MetaDataSize);
    return MetaData;
}

static
VOID
NTAPI
WdiApiFreeMetaData(
    _In_ NDIS_HANDLE Path,
    _In_ PWDI_FRAME_METADATA MetaData)
{
    if (MetaData != NULL)
        ExFreePoolWithTag(MetaData, NDIS6_WDI_TAG);
}

static
VOID
NTAPI
WdiApiQuerySuspectFrame(
    _In_ NDIS_HANDLE Path,
    _In_ UINT64 SuspectFrameContext,
    _In_ PNET_BUFFER_LIST Nbl,
    _Out_ BOOLEAN *TransferCompleteNeeded,
    _Out_ BOOLEAN *SendCompleteNeeded,
    _Out_ NDIS_STATUS *Status)
{
    PWDI_ADAPTER Wdi = Path;
    PWDI_FRAME Frame;
    KIRQL Irql;

    *TransferCompleteNeeded = FALSE;
    *SendCompleteNeeded = FALSE;
    *Status = NDIS_STATUS_INVALID_PARAMETER;

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    Frame = WdiFrameFromNbl(Wdi, Nbl);
    if (Frame != NULL && Frame->State == WdiFrameWithDriver)
    {
        *TransferCompleteNeeded = !Frame->TransferDone;
        *SendCompleteNeeded = Frame->NeedSendDone && !Frame->SendDone;
        *Status = NDIS_STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&Wdi->TxLock, Irql);
}

/* ==== Peers ============================================================== */

static
VOID
NTAPI
WdiApiPeerCreate(
    _In_ NDIS_HANDLE Path,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _In_ WDI_MAC_ADDRESS PeerAddr)
{
    PWDI_ADAPTER Wdi = Path;
    ULONG Index, Tid, Slot = WDI_NO_PEER;
    BOOLEAN PortQueues = Wdi->DataCapabilities.TransmitCapabilities.TargetPriorityQueueing;
    KIRQL Irql;

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    for (Index = 0; Index < WDI_NO_PEER; Index++)
    {
        if (Wdi->Peers[Index].Valid && Wdi->Peers[Index].PeerId == PeerId && Wdi->Peers[Index].PortId == PortId)
        {
            Slot = Index;
            break;
        }
        if (!Wdi->Peers[Index].Valid && Slot == WDI_NO_PEER)
            Slot = Index;
    }
    if (Slot != WDI_NO_PEER)
    {
        PWDI_PEER Peer = &Wdi->Peers[Slot];

        Peer->PortId = PortId;
        Peer->PeerId = PeerId;
        Peer->Leaving = FALSE;
        Peer->Qos = FALSE;
        RtlCopyMemory(Peer->Address, PeerAddr.Address, 6);
        for (Tid = 0; Tid < WDI_MAX_TIDS; Tid++)
        {
            Peer->Queue[Tid].Paused = Wdi->Peers[WDI_NO_PEER].Queue[Tid].Paused;
            if (!PortQueues)
                Peer->Queue[Tid].Paused |= WDI_TX_PAUSE_REASON_PEER_CREATE;
        }
        Peer->Valid = TRUE;
    }
    KeReleaseSpinLock(&Wdi->TxLock, Irql);

    DbgPrint("WDI: peer %u is %02x:%02x:%02x:%02x:%02x:%02x\n", PeerId,
             PeerAddr.Address[0], PeerAddr.Address[1], PeerAddr.Address[2],
             PeerAddr.Address[3], PeerAddr.Address[4], PeerAddr.Address[5]);
}

typedef struct _WDI_PEER_DELETE
{
    WORK_QUEUE_ITEM Item;
    PWDI_ADAPTER    Wdi;
    ULONG           Index;
    WDI_PORT_ID     PortId;
    WDI_PEER_ID     PeerId;
} WDI_PEER_DELETE, *PWDI_PEER_DELETE;

/* Frames that wait for this peer (or for all) won't be sent any more */
static
VOID
WdiDropQueued(
    _In_ PWDI_ADAPTER Wdi,
    _In_ ULONG Index)
{
    ULONG Tid;
    PWDI_FRAME Frame;
    KIRQL Irql;

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    for (Tid = 0; Tid < WDI_MAX_TIDS; Tid++)
    {
        while ((Frame = WdiDequeue(Wdi, &Wdi->Peers[Index], Tid)) != NULL)
        {
            Frame->Status = WDI_TxFrameStatus_Discard;
            Frame->State = WdiFrameDone;
            InsertTailList(&Wdi->Done, &Frame->Link);
        }
    }
    KeReleaseSpinLock(&Wdi->TxLock, Irql);
    WdiTxKick(Wdi);
}

static
VOID
WdiAbort(
    _In_ PWDI_ADAPTER Wdi,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId)
{
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;

    KeClearEvent(&Wdi->AbortEvent);
    Wdi->Data.TxAbortHandler(Wdi->Tal, PortId, PeerId, &Status);
    if (Status == NDIS_STATUS_PENDING && !WdiWaitFor(&Wdi->AbortEvent, WDI_TIMEOUT_DRAIN))
        DbgPrint("WDI: the driver doesn't confirm that it stopped sending\n");
}

static
VOID
WdiSleep(
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;

    Interval.QuadPart = -10000LL * Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static
VOID
NTAPI
WdiPeerDeleteWorker(
    _In_ PVOID Parameter)
{
    PWDI_PEER_DELETE Delete = Parameter;
    PWDI_ADAPTER Wdi = Delete->Wdi;
    PWDI_PEER Peer = &Wdi->Peers[Delete->Index];
    ULONG Waited;
    KIRQL Irql;

    WdiDropQueued(Wdi, Delete->Index);
    if (!Wdi->DataCapabilities.TransmitCapabilities.TargetPriorityQueueing)
        WdiAbort(Wdi, Delete->PortId, Delete->PeerId);

    for (Waited = 0; Peer->WithDriver > 0 && Waited < WDI_TIMEOUT_DRAIN; Waited += 10)
        WdiSleep(10);

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    Peer->Valid = FALSE;
    Peer->Leaving = FALSE;
    Peer->WithDriver = 0;
    KeReleaseSpinLock(&Wdi->TxLock, Irql);

    Wdi->Data.TalTxRxPeerDeleteConfirmHandler(Wdi->Tal, Delete->PortId, Delete->PeerId);
    InterlockedDecrement(&Wdi->FramesOut);
    ExFreePoolWithTag(Delete, NDIS6_WDI_TAG);
}

static
VOID
NTAPI
WdiApiPeerDelete(
    _In_ NDIS_HANDLE Path,
    _In_ WDI_PORT_ID PortId,
    _In_ WDI_PEER_ID PeerId,
    _Out_ NDIS_STATUS *Status)
{
    PWDI_ADAPTER Wdi = Path;
    PWDI_PEER_DELETE Delete;
    ULONG Index;
    KIRQL Irql;

    *Status = NDIS_STATUS_SUCCESS;
    Delete = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Delete), NDIS6_WDI_TAG);

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    Index = WdiFindPeer(Wdi, PortId, PeerId);
    if (Index == WDI_NO_PEER || Wdi->Peers[Index].Leaving)
    {
        KeReleaseSpinLock(&Wdi->TxLock, Irql);
        if (Delete != NULL)
            ExFreePoolWithTag(Delete, NDIS6_WDI_TAG);
        return;
    }
    Wdi->Peers[Index].Leaving = TRUE;
    if (Delete == NULL)
    {
        Wdi->Peers[Index].Valid = FALSE;
        KeReleaseSpinLock(&Wdi->TxLock, Irql);
        return;
    }
    Wdi->FramesOut++;               /* the stop waits for it as for a frame */
    KeReleaseSpinLock(&Wdi->TxLock, Irql);

    Delete->Wdi = Wdi;
    Delete->Index = Index;
    Delete->PortId = PortId;
    Delete->PeerId = PeerId;
    *Status = NDIS_STATUS_PENDING;
    ExInitializeWorkItem(&Delete->Item, WdiPeerDeleteWorker, Delete);
    ExQueueWorkItem(&Delete->Item, DelayedWorkQueue);
}

/* Logged in to a network: the driver hears what its peer can do */
VOID
WdiDataConnected(
    _In_ PWDI_ADAPTER Wdi,
    _In_ const UCHAR *Bssid,
    _In_ BOOLEAN Qos)
{
    ULONG Index;
    WDI_PEER_ID PeerId = WDI_PEER_ANY;
    WDI_TXRX_PEER_CFG Config;
    KIRQL Irql;

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    for (Index = 0; Index < WDI_NO_PEER; Index++)
    {
        PWDI_PEER Peer = &Wdi->Peers[Index];

        if (Peer->Valid && !Peer->Leaving && Peer->PortId == Wdi->Port &&
            RtlEqualMemory(Peer->Address, Bssid, 6))
        {
            Peer->Qos = Qos;
            PeerId = Peer->PeerId;
            break;
        }
    }
    KeReleaseSpinLock(&Wdi->TxLock, Irql);

    if (Index == WDI_NO_PEER)
    {
        if (!Wdi->DataCapabilities.TransmitCapabilities.TargetPriorityQueueing)
            DbgPrint("WDI: connected, but the driver never named its peer\n");
        Wdi->Peers[WDI_NO_PEER].Qos = Qos;
        return;
    }
    Config.PeerQoSConfig = Qos ? WDI_TXRX_PeerCfgQosCapable : WDI_TXRX_PeerCfgQosNone;
    Wdi->Data.TalTxRxPeerConfigHandler(Wdi->Tal, Wdi->Port, PeerId, &Config);
}

/* ==== Frames from nwifi ================================================== */

static
ULONG
WdiCopyFrame(
    _In_ PNET_BUFFER NetBuffer,
    _Out_ PUCHAR Target,
    _In_ ULONG Length)
{
    PMDL Mdl = NET_BUFFER_CURRENT_MDL(NetBuffer);
    ULONG Offset = NET_BUFFER_CURRENT_MDL_OFFSET(NetBuffer);
    ULONG Copied = 0;

    while (Mdl != NULL && Copied < Length)
    {
        ULONG Part = MmGetMdlByteCount(Mdl) - Offset;
        PUCHAR Source = MmGetSystemAddressForMdlSafe(Mdl, NormalPagePriority);

        if (Source == NULL)
            break;
        Part = min(Part, Length - Copied);
        RtlCopyMemory(Target + Copied, Source + Offset, Part);
        Copied += Part;
        Offset = 0;
        Mdl = Mdl->Next;
    }
    return Copied;
}

static
NDIS_STATUS
WdiSendOne(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PNET_BUFFER_LIST Original)
{
    PNET_BUFFER Source = NET_BUFFER_LIST_FIRST_NB(Original);
    PDOT11_EXTSTA_SEND_CONTEXT Send = NET_BUFFER_LIST_INFO(Original, MediaSpecificInformation);
    WDI_EXEMPTION_ACTION_TYPE Exemption = WDI_EXEMPT_NO_EXEMPTION;
    BOOLEAN PortQueues = Wdi->DataCapabilities.TransmitCapabilities.TargetPriorityQueueing;
    PWDI_FRAME Frame;
    PNET_BUFFER NetBuffer;
    PUCHAR Header;
    ULONG Length, Index;
    USHORT Ethertype = 0;
    WDI_PEER_ID PeerId;
    BOOLEAN Qos, Small;
    KIRQL Irql;

    if (Source == NULL || NET_BUFFER_NEXT_NB(Source) != NULL)
        return NDIS_STATUS_INVALID_DATA;
    Length = NET_BUFFER_DATA_LENGTH(Source);
    if (Length < DOT11_HEADER || Length > WDI_MAX_FRAME - (DOT11_QOS_HEADER - DOT11_HEADER))
        return NDIS_STATUS_INVALID_LENGTH;

    Frame = WdiTakeFrame(Wdi, &Wdi->FreeFrames);
    if (Frame == NULL)
        return NDIS_STATUS_RESOURCES;

    Header = Frame->Buffer + Wdi->Backfill;
    if (WdiCopyFrame(Source, Header, Length) != Length)
    {
        WdiGiveFrame(Wdi, Frame);
        return NDIS_STATUS_RESOURCES;
    }

    if (Length >= DOT11_HEADER + SNAP_HEADER)
        Ethertype = (USHORT)((Header[DOT11_HEADER + 6] << 8) | Header[DOT11_HEADER + 7]);
    if (Send != NULL)
        Exemption = (WDI_EXEMPTION_ACTION_TYPE)Send->usExemptionActionType;

    /* Who gets it: the first address, that's the router */
    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    for (Index = 0; Index < WDI_NO_PEER; Index++)
    {
        PWDI_PEER Peer = &Wdi->Peers[Index];

        if (Peer->Valid && !Peer->Leaving && Peer->PortId == Wdi->Port && RtlEqualMemory(Peer->Address, Header + 4, 6))
            break;
    }
    PeerId = (Index == WDI_NO_PEER) ? WDI_PEER_ANY : Wdi->Peers[Index].PeerId;
    Qos = Wdi->Peers[Index].Qos;
    KeReleaseSpinLock(&Wdi->TxLock, Irql);

    if (!PortQueues && Index == WDI_NO_PEER)
    {
        WdiGiveFrame(Wdi, Frame);
        return NDIS_STATUS_MEDIA_DISCONNECTED;
    }

    /* A router that knows traffic classes gets them: without them the card
     * can't bundle frames, and that's most of the speed. */
    if (Qos && (Header[0] & DOT11_FC0_DATA_MASK) == DOT11_FC0_DATA)
    {
        RtlMoveMemory(Header + DOT11_QOS_HEADER, Header + DOT11_HEADER, Length - DOT11_HEADER);
        Header[0] |= DOT11_FC0_QOS;
        Header[DOT11_HEADER] = 0;
        Header[DOT11_HEADER + 1] = 0;
        Length += DOT11_QOS_HEADER - DOT11_HEADER;
        Frame->Tid = 0;
    }
    else
    {
        Frame->Tid = WDI_EXT_TID_NON_QOS;
    }

    NetBuffer = NET_BUFFER_LIST_FIRST_NB(Frame->Nbl);
    NET_BUFFER_FIRST_MDL(NetBuffer) = Frame->Mdl;
    NET_BUFFER_CURRENT_MDL(NetBuffer) = Frame->Mdl;
    NET_BUFFER_DATA_OFFSET(NetBuffer) = Wdi->Backfill;
    NET_BUFFER_CURRENT_MDL_OFFSET(NetBuffer) = Wdi->Backfill;
    NET_BUFFER_DATA_LENGTH(NetBuffer) = Length;
    NET_BUFFER_NEXT_NB(NetBuffer) = NULL;
    NET_BUFFER_LIST_NEXT_NBL(Frame->Nbl) = NULL;
    NET_BUFFER_LIST_INFO(Frame->Nbl, MediaSpecificInformation) = NET_BUFFER_LIST_INFO(Original, MediaSpecificInformation);
    Frame->Nbl->MiniportReserved[0] = Frame->MetaData;
    Frame->Nbl->MiniportReserved[1] = NULL;

    Frame->Length = Length;
    Frame->Original = Original;
    Small = (Ethertype == ETHERTYPE_EAPOL || Ethertype == ETHERTYPE_ARP);
    WdiFillMetaData(Wdi, Frame, Wdi->Port, PortQueues ? WDI_PEER_ANY : PeerId,
                    (Header[4] & 1) == 0, Small, Ethertype, Exemption);

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    Frame->Peer = (UCHAR)(PortQueues ? WDI_NO_PEER : Index);
    if (PortQueues)
        Frame->Tid = WDI_EXT_TID_UNKNOWN;
    Frame->State = WdiFrameIntake;
    InsertTailList(&Wdi->Intake, &Frame->Link);
    KeReleaseSpinLock(&Wdi->TxLock, Irql);
    return NDIS_STATUS_PENDING;
}

VOID
NTAPI
WdiSendNetBufferLists(
    _In_ NDIS_HANDLE Context,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG SendFlags)
{
    PWDI_ADAPTER Wdi = Context;
    PNET_BUFFER_LIST Nbl, Next;
    NDIS_STATUS Status;
    BOOLEAN Any = FALSE;

    for (Nbl = NetBufferLists; Nbl != NULL; Nbl = Next)
    {
        Next = NET_BUFFER_LIST_NEXT_NBL(Nbl);
        NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;

        if (!Wdi->Running)
            Status = NDIS_STATUS_PAUSED;
        else if (Wdi->Link == WdiLinkDown || !Wdi->TalStarted)
            Status = NDIS_STATUS_MEDIA_DISCONNECTED;
        else
            Status = WdiSendOne(Wdi, Nbl);

        if (Status == NDIS_STATUS_PENDING)
        {
            Any = TRUE;
            continue;
        }
        Wdi->TxErrors++;
        WdiCompleteUp(Wdi, Nbl, Status);
    }
    if (Any)
        WdiTxKick(Wdi);
}

/* ==== The way in ========================================================= */

static
VOID
WdiReturnToDriver(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PNET_BUFFER_LIST Nbl)
{
    Wdi->Data.RxReturnFramesHandler(Wdi->Tal, Nbl);
}

VOID
NTAPI
WdiReturnNetBufferLists(
    _In_ NDIS_HANDLE Context,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ ULONG ReturnFlags)
{
    WdiReturnToDriver(Context, NetBufferLists);
}

static
VOID
WdiIndicateUp(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PNET_BUFFER_LIST Nbl)
{
    PNET_BUFFER_LIST Walk;
    ULONG Count = 0, Flags = 0;

    for (Walk = Nbl; Walk != NULL; Walk = NET_BUFFER_LIST_NEXT_NBL(Walk))
    {
        PNET_BUFFER NetBuffer;

        for (NetBuffer = NET_BUFFER_LIST_FIRST_NB(Walk); NetBuffer != NULL; NetBuffer = NET_BUFFER_NEXT_NB(NetBuffer))
        {
            Wdi->RxOk++;
            Wdi->RxBytes += NET_BUFFER_DATA_LENGTH(NetBuffer);
        }
        Walk->SourceHandle = (NDIS_HANDLE)Wdi->Handle;
        NET_BUFFER_LIST_STATUS(Walk) = NDIS_STATUS_SUCCESS;
        Count++;
    }
    if (KeGetCurrentIrql() == DISPATCH_LEVEL)
        Flags = NDIS_RECEIVE_FLAGS_DISPATCH_LEVEL;

    /* They come back through WdiReturnNetBufferLists */
    NdisMIndicateReceiveNetBufferLists((NDIS_HANDLE)Wdi->Handle, Nbl, NDIS_DEFAULT_PORT_NUMBER, Count, Flags);
}

static
VOID
NTAPI
WdiApiRxInorderData(
    _In_ NDIS_HANDLE Path,
    _In_ WDI_RX_INDICATION_LEVEL Level,
    _In_ WDI_PEER_ID PeerId,
    _In_ WDI_EXTENDED_TID ExTid,
    _In_opt_ PNDIS_RECEIVE_THROTTLE_PARAMETERS Throttle,
    _Out_ NDIS_STATUS *Status)
{
    PWDI_ADAPTER Wdi = Path;
    PNET_BUFFER_LIST Nbl = NULL;
    KIRQL Irql;

    *Status = NDIS_STATUS_SUCCESS;
    Wdi->Data.RxGetMpdusHandler(Wdi->Tal, PeerId, ExTid, &Nbl);
    if (Nbl == NULL)
        return;

    /* Right after logging in the router starts with the keys, possibly before
     * nwifi has heard that it's connected. Keep that for a moment. */
    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    if (Wdi->HoldReceives && Wdi->HeldCount < WDI_MAX_HELD)
    {
        if (Wdi->Held == NULL)
            Wdi->Held = Nbl;
        else
            NET_BUFFER_LIST_NEXT_NBL(Wdi->HeldLast) = Nbl;
        for (; Nbl != NULL; Nbl = NET_BUFFER_LIST_NEXT_NBL(Nbl))
        {
            Wdi->HeldLast = Nbl;
            Wdi->HeldCount++;
        }
        KeReleaseSpinLock(&Wdi->TxLock, Irql);
        return;
    }
    KeReleaseSpinLock(&Wdi->TxLock, Irql);

    if (!Wdi->Running || Wdi->Link == WdiLinkDown)
        WdiReturnToDriver(Wdi, Nbl);
    else
        WdiIndicateUp(Wdi, Nbl);
}

VOID
WdiDataHold(
    _In_ PWDI_ADAPTER Wdi,
    _In_ BOOLEAN Hold)
{
    PNET_BUFFER_LIST Nbl;
    KIRQL Irql;

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    Nbl = Wdi->Held;
    Wdi->Held = NULL;
    Wdi->HeldLast = NULL;
    Wdi->HeldCount = 0;
    Wdi->HoldReceives = Hold;
    KeReleaseSpinLock(&Wdi->TxLock, Irql);

    if (Nbl == NULL)
        return;
    if (!Hold && Wdi->Running && Wdi->Link == WdiLinkUp)
        WdiIndicateUp(Wdi, Nbl);
    else
        WdiReturnToDriver(Wdi, Nbl);
}

/* ==== Start and stop ===================================================== */

/* Before the card is asked what it can do */
NDIS_STATUS
WdiDataInitialize(
    _In_ PWDI_ADAPTER Wdi)
{
    PNDIS_WDI_DATA_API Api = &Wdi->DataApi;
    UINT32 Extra = 0;
    ULONG Index, Tid;
    NDIS_STATUS Status;

    KeInitializeSpinLock(&Wdi->TxLock);
    KeInitializeDpc(&Wdi->TxDpc, WdiTxDpc, Wdi);
    KeInitializeEvent(&Wdi->AbortEvent, NotificationEvent, FALSE);
    InitializeListHead(&Wdi->FreeFrames);
    InitializeListHead(&Wdi->FreeInjected);
    InitializeListHead(&Wdi->Intake);
    InitializeListHead(&Wdi->Done);
    for (Index = 0; Index < WDI_MAX_PEERS; Index++)
    {
        for (Tid = 0; Tid < WDI_MAX_TIDS; Tid++)
            InitializeListHead(&Wdi->Peers[Index].Queue[Tid].Frames);
    }

    Api->Header.Type = NDIS_OBJECT_TYPE_WDI_DATA_API;
    Api->Header.Revision = NDIS_OBJECT_TYPE_WDI_DATA_API_REVISION_2;
    Api->Header.Size = NDIS_SIZEOF_WDI_DATA_API_REVISION_2;
    Api->TxDequeueIndication = WdiApiTxDequeue;
    Api->TxTransferCompleteIndication = WdiApiTxTransferComplete;
    Api->TxSendCompleteIndication = WdiApiTxSendComplete;
    Api->TxQueryRATIDState = WdiApiTxQueryRaTidState;
    Api->TxSendPauseIndication = WdiApiTxSendPause;
    Api->TxSendRestartIndication = WdiApiTxSendRestart;
    Api->TxReleaseFrameIndication = WdiApiTxReleaseFrames;
    Api->TxInjectFrameIndication = WdiApiTxInjectFrame;
    Api->TxAbortConfirm = WdiApiTxAbortConfirm;
    Api->RxInorderDataIndication = WdiApiRxInorderData;
    Api->RxStopConfirm = WdiApiRxStopConfirm;
    Api->RxFlushConfirm = WdiApiRxFlushConfirm;
    Api->PeerCreateIndication = WdiApiPeerCreate;
    Api->PeerDeleteIndication = WdiApiPeerDelete;
    Api->AllocateWiFiFrameMetaData = WdiApiAllocateMetaData;
    Api->FreeWiFiFrameMetaData = WdiApiFreeMetaData;
    Api->TxQuerySuspectFrameCompleteStatus = WdiApiQuerySuspectFrame;

    Wdi->Data.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_WDI_DATA_HANDLERS;
    Wdi->Data.Header.Revision = NDIS_OBJECT_TYPE_MINIPORT_WDI_DATA_HANDLERS_REVISION_2;
    Wdi->Data.Header.Size = NDIS_SIZEOF_MINIPORT_WDI_DATA_HANDLERS_REVISION_2;

    Wdi->MetaDataSize = sizeof(WDI_FRAME_METADATA);
    Status = Wdi->Driver->Wdi.TalTxRxInitializeHandler(Wdi->Maker, Wdi, Api, &Wdi->Tal, &Wdi->Data, &Extra);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        DbgPrint("WDI: the driver's packet part doesn't start: 0x%08lx\n", (ULONG)Status);
        return Status;
    }
    if (Wdi->Data.TxAbortHandler == NULL || Wdi->Data.TxTargetDescInitHandler == NULL ||
        Wdi->Data.TxTargetDescDeInitHandler == NULL || Wdi->Data.TxDataSendHandler == NULL ||
        Wdi->Data.TxTalSendHandler == NULL || Wdi->Data.TxTalSendCompleteHandler == NULL ||
        Wdi->Data.RxGetMpdusHandler == NULL || Wdi->Data.RxReturnFramesHandler == NULL ||
        Wdi->Data.TalTxRxStartHandler == NULL || Wdi->Data.TalTxRxStopHandler == NULL ||
        Wdi->Data.TalTxRxAddPortHandler == NULL || Wdi->Data.TalTxRxDeletePortHandler == NULL ||
        Wdi->Data.TalTxRxSetPortOpModeHandler == NULL || Wdi->Data.TalTxRxResetPortHandler == NULL ||
        Wdi->Data.TalTxRxPeerConfigHandler == NULL || Wdi->Data.TalTxRxPeerDeleteConfirmHandler == NULL)
    {
        DbgPrint("WDI: the driver leaves out functions for packets\n");
        Wdi->Driver->Wdi.TalTxRxDeinitializeHandler(Wdi->Tal);
        return NDIS_STATUS_BAD_CHARACTERISTICS;
    }
    Wdi->MetaDataSize += Extra;
    Wdi->TalReady = TRUE;
    return NDIS_STATUS_SUCCESS;
}

/* Now we know the card: make the frames and start */
NDIS_STATUS
WdiDataStart(
    _In_ PWDI_ADAPTER Wdi)
{
    NET_BUFFER_LIST_POOL_PARAMETERS Pool;
    WDI_TXRX_TARGET_CONFIGURATION Configuration;
    ULONG BufferSize = Wdi->Backfill + WDI_MAX_FRAME;
    ULONG i;
    PWDI_PEER NoPeer = &Wdi->Peers[WDI_NO_PEER];
    NDIS_STATUS Status;

    RtlZeroMemory(&Pool, sizeof(Pool));
    Pool.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Pool.Header.Revision = NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1;
    Pool.Header.Size = sizeof(Pool);
    Pool.fAllocateNetBuffer = TRUE;
    Pool.PoolTag = NDIS6_WDI_TAG;
    Wdi->NblPool = NdisAllocateNetBufferListPool((NDIS_HANDLE)Wdi->Handle, &Pool);
    if (Wdi->NblPool == NULL)
        return NDIS_STATUS_RESOURCES;

    for (i = 0; i < WDI_FRAME_COUNT; i++)
    {
        PWDI_FRAME Frame = &Wdi->Frames[i];

        if (i >= WDI_OWN_FRAMES)
        {
            Frame->Injected = TRUE;
            InsertTailList(&Wdi->FreeInjected, &Frame->Link);
            continue;
        }
        Frame->Buffer = ExAllocatePoolWithTag(NonPagedPool, BufferSize, NDIS6_WDI_TAG);
        Frame->MetaData = ExAllocatePoolWithTag(NonPagedPool, Wdi->MetaDataSize, NDIS6_WDI_TAG);
        if (Frame->Buffer == NULL || Frame->MetaData == NULL)
            return NDIS_STATUS_RESOURCES;
        Frame->Mdl = IoAllocateMdl(Frame->Buffer, BufferSize, FALSE, FALSE, NULL);
        if (Frame->Mdl == NULL)
            return NDIS_STATUS_RESOURCES;
        MmBuildMdlForNonPagedPool(Frame->Mdl);
        Frame->Nbl = NdisAllocateNetBufferAndNetBufferList(Wdi->NblPool, 0, 0, Frame->Mdl, Wdi->Backfill, 0);
        if (Frame->Nbl == NULL)
            return NDIS_STATUS_RESOURCES;
        Frame->Nbl->SourceHandle = (NDIS_HANDLE)Wdi->Handle;
        InsertTailList(&Wdi->FreeFrames, &Frame->Link);
    }

    /* Where frames wait that aren't for a peer we know, or all of them */
    NoPeer->PortId = WDI_PORT_ANY;
    NoPeer->PeerId = WDI_PEER_ANY;
    NoPeer->Valid = TRUE;

    RtlZeroMemory(&Configuration, sizeof(Configuration));
    Configuration.TxRxParams.TxRxCapabilities = Wdi->DataCapabilities;
    Configuration.MaxNumPorts = 1;
    Configuration.MaxNumPeers = (UINT8)min(Wdi->MaxPeers, WDI_NO_PEER);
    Status = Wdi->Data.TalTxRxStartHandler(Wdi->Tal, &Configuration, &Wdi->TalParameters);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        DbgPrint("WDI: packets don't start: 0x%08lx\n", (ULONG)Status);
        return Status;
    }
    Wdi->TalStarted = TRUE;
    return NDIS_STATUS_SUCCESS;
}

/* Nothing goes out any more, and what is out comes back */
VOID
WdiDataPause(
    _In_ PWDI_ADAPTER Wdi)
{
    ULONG Index, Waited;
    PWDI_FRAME Frame;
    KIRQL Irql;

    Wdi->Running = FALSE;
    if (!Wdi->TalStarted)
        return;

    WdiDataHold(Wdi, FALSE);

    KeAcquireSpinLock(&Wdi->TxLock, &Irql);
    while (!IsListEmpty(&Wdi->Intake))
    {
        Frame = CONTAINING_RECORD(RemoveHeadList(&Wdi->Intake), WDI_FRAME, Link);
        Frame->Status = WDI_TxFrameStatus_Discard;
        Frame->State = WdiFrameDone;
        InsertTailList(&Wdi->Done, &Frame->Link);
    }
    KeReleaseSpinLock(&Wdi->TxLock, Irql);

    for (Index = 0; Index < WDI_MAX_PEERS; Index++)
        WdiDropQueued(Wdi, Index);
    WdiAbort(Wdi, WDI_PORT_ANY, WDI_PEER_ANY);

    for (Waited = 0; Wdi->FramesOut > 0 && Waited < WDI_TIMEOUT_DRAIN; Waited += 10)
    {
        WdiTxKick(Wdi);
        WdiSleep(10);
    }
    if (Wdi->FramesOut > 0)
        DbgPrint("WDI: the driver keeps %ld frames\n", Wdi->FramesOut);
}

VOID
WdiDataStop(
    _In_ PWDI_ADAPTER Wdi)
{
    if (!Wdi->TalStarted)
        return;
    WdiDataPause(Wdi);
    Wdi->TalStarted = FALSE;
    Wdi->Data.TalTxRxStopHandler(Wdi->Tal);
}

VOID
WdiDataUninitialize(
    _In_ PWDI_ADAPTER Wdi)
{
    ULONG i;

    if (Wdi->TalReady)
    {
        Wdi->TalReady = FALSE;
        KeRemoveQueueDpc(&Wdi->TxDpc);
        KeFlushQueuedDpcs();
        Wdi->Driver->Wdi.TalTxRxDeinitializeHandler(Wdi->Tal);
    }

    /* Frames the driver never gave back stay where they are */
    if (Wdi->FramesOut > 0)
        return;
    for (i = 0; i < WDI_OWN_FRAMES; i++)
    {
        PWDI_FRAME Frame = &Wdi->Frames[i];

        if (Frame->Nbl != NULL)
            NdisFreeNetBufferList(Frame->Nbl);
        if (Frame->Mdl != NULL)
            IoFreeMdl(Frame->Mdl);
        if (Frame->MetaData != NULL)
            ExFreePoolWithTag(Frame->MetaData, NDIS6_WDI_TAG);
        if (Frame->Buffer != NULL)
            ExFreePoolWithTag(Frame->Buffer, NDIS6_WDI_TAG);
    }
    if (Wdi->NblPool != NULL)
        NdisFreeNetBufferListPool(Wdi->NblPool);
    Wdi->NblPool = NULL;
}
