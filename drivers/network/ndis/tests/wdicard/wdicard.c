/*
 * PROJECT:     PawOS tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A pretend Wi-Fi card, to test the WDI part of ndis.sys
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * It hears one open network, "PawNet-WDI", and plays the router itself: it
 * gives out an address (DHCP), answers ARP and pings at 10.0.77.1. The driver
 * attaches to QEMU's "edu" device and leaves that alone.
 * It is strict where a real card would be: whatever is out of order in what
 * the system does ends up in the debug log as "WDICARD: WRONG".
 */

#include <ndis.h>
#include <dot11wdi.h>
#include <ntstrsafe.h>

#define TAG             'draC'
#define PORT            7
#define PEER            3
#define BACKFILL        40
#define NAME            "PawNet-WDI"
#define NOTE            "wdicard's own note"
#define RATE            866700

#define SAY(...)        DbgPrint("WDICARD: " __VA_ARGS__)
#define WRONG(...)      DbgPrint("WDICARD: WRONG: " __VA_ARGS__)

static const UCHAR Me[6] = { 0x02, 0x50, 0x61, 0x77, 0x00, 0x01 };
static const UCHAR Ap[6] = { 0x02, 0x50, 0x61, 0x77, 0x00, 0xFE };
static const UCHAR MyIp[4] = { 10, 0, 77, 50 };
static const UCHAR ApIp[4] = { 10, 0, 77, 1 };

typedef struct _PACKET
{
    LIST_ENTRY Link;
    ULONG      Length;
    UCHAR      Data[2400];
} PACKET, *PPACKET;

typedef struct _CARD
{
    NDIS_HANDLE               Handle;
    NDIS_WDI_INIT_PARAMETERS  Init;
    NDIS_HANDLE               Path;
    NDIS_WDI_DATA_API         Api;
    NDIS_HANDLE               NblPool;
    KSPIN_LOCK                Lock;
    KEVENT                    Wake;
    KEVENT                    PeerGone;
    PKTHREAD                  Thread;
    BOOLEAN                   Stop;
    PNDIS_OID_REQUEST         Request;      /* waits for the thread */
    LIST_ENTRY                Sent;         /* frames for the router */
    PNET_BUFFER_LIST          Received;     /* for RxGetMpdus */
    BOOLEAN                   Connected;
    BOOLEAN                   PeerThere;
    LONG                      DescriptorsOut;
    LONG                      ReceivesOut;
    ULONG                     FramesSent;
    ULONG                     FramesReceived;
} CARD, *PCARD;

static NDIS_HANDLE g_Driver;

static PVOID Take(ULONG Size)
{
    PVOID p = ExAllocatePoolWithTag(NonPagedPool, Size, TAG);

    if (p != NULL)
        RtlZeroMemory(p, Size);
    return p;
}

/* ==== Messages =========================================================== */

typedef struct _MESSAGE
{
    ULONG Length;
    UCHAR Data[1200];
} MESSAGE, *PMESSAGE;

static VOID Begin(PMESSAGE m, NDIS_STATUS Status, WDI_PORT_ID Port, ULONG Transaction)
{
    PWDI_MESSAGE_HEADER Header = (PWDI_MESSAGE_HEADER)m->Data;

    RtlZeroMemory(m, sizeof(*m));
    Header->PortId = Port;
    Header->Status = Status;
    Header->TransactionId = Transaction;
    m->Length = sizeof(*Header);
}

static VOID Put(PMESSAGE m, USHORT Type, const VOID *Data, ULONG Length)
{
    NT_ASSERT(m->Length + 4 + Length <= sizeof(m->Data));
    m->Data[m->Length++] = (UCHAR)Type;
    m->Data[m->Length++] = (UCHAR)(Type >> 8);
    m->Data[m->Length++] = (UCHAR)Length;
    m->Data[m->Length++] = (UCHAR)(Length >> 8);
    if (Length != 0)
        RtlCopyMemory(m->Data + m->Length, Data, Length);
    m->Length += Length;
}

static ULONG Open(PMESSAGE m, USHORT Type)
{
    Put(m, Type, NULL, 0);
    return m->Length;
}

static VOID Close(PMESSAGE m, ULONG Start)
{
    ULONG Length = m->Length - Start;

    m->Data[Start - 2] = (UCHAR)Length;
    m->Data[Start - 1] = (UCHAR)(Length >> 8);
}

static const UCHAR *Find(const UCHAR *p, ULONG Length, USHORT Type, PULONG Size)
{
    while (Length >= 4)
    {
        USHORT This = (USHORT)(p[0] | (p[1] << 8));
        ULONG Bytes = p[2] | (p[3] << 8);

        if (Bytes > Length - 4)
        {
            WRONG("an element is longer than its list\n");
            break;
        }
        if (This == Type)
        {
            *Size = Bytes;
            return p + 4;
        }
        p += 4 + Bytes;
        Length -= 4 + Bytes;
    }
    if (Length != 0 && Length < 4)
        WRONG("%lu loose bytes behind the last element\n", Length);
    *Size = 0;
    return NULL;
}

static VOID Tell(PCARD Card, ULONG Id, PMESSAGE m)
{
    NDIS_STATUS_INDICATION Indication;

    RtlZeroMemory(&Indication, sizeof(Indication));
    Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    Indication.Header.Size = sizeof(Indication);
    Indication.SourceHandle = Card->Handle;
    Indication.StatusCode = WDI_DEFINE_INDICATION(Id);
    Indication.StatusBuffer = m->Data;
    Indication.StatusBufferSize = m->Length;
    NdisMIndicateStatusEx(Card->Handle, &Indication);
}

static VOID PutU32(PUCHAR p, ULONG v)
{
    p[0] = (UCHAR)v; p[1] = (UCHAR)(v >> 8); p[2] = (UCHAR)(v >> 16); p[3] = (UCHAR)(v >> 24);
}

/* ==== Commands =========================================================== */

/* Without the 802.11 header: time, interval, capabilities, elements */
static ULONG Beacon(PUCHAR b)
{
    static const UCHAR Rates[] = { 1, 8, 0x82, 0x84, 0x8B, 0x96, 0x24, 0x30, 0x48, 0x6C };
    static const UCHAR Channel[] = { 3, 1, 6 };
    static const UCHAR Wmm[] = { 221, 24, 0x00, 0x50, 0xF2, 2, 1, 1, 0, 0,
                                 0x03, 0xA4, 0, 0, 0x27, 0xA4, 0, 0, 0x42, 0x43, 0x5E, 0, 0x62, 0x32, 0x2F, 0 };
    PUCHAR p = b;

    RtlZeroMemory(p, 12);
    p[8] = 100;
    p[10] = 0x01;                       /* a router; no encryption */
    p[11] = 0x04;
    p += 12;
    *p++ = 0;
    *p++ = sizeof(NAME) - 1;
    RtlCopyMemory(p, NAME, sizeof(NAME) - 1); p += sizeof(NAME) - 1;
    RtlCopyMemory(p, Rates, sizeof(Rates)); p += sizeof(Rates);
    RtlCopyMemory(p, Channel, sizeof(Channel)); p += sizeof(Channel);
    RtlCopyMemory(p, Wmm, sizeof(Wmm)); p += sizeof(Wmm);
    return (ULONG)(p - b);
}

static VOID GiveCapabilities(PMESSAGE m)
{
    UCHAR Card[60], Data[24];
    ULONG Mark;

    RtlZeroMemory(Card, sizeof(Card));
    PutU32(Card, 1500);
    PutU32(Card + 4, 32);
    Card[8] = BACKFILL;
    RtlCopyMemory(Card + 10, Me, 6);
    PutU32(Card + 16, RATE);
    PutU32(Card + 20, RATE);
    Card[24] = 1;
    Card[25] = 1;
    Mark = Open(m, WDI_TLV_INTERFACE_ATTRIBUTES);
    Put(m, WDI_TLV_INTERFACE_CAPABILITIES, Card, sizeof(Card));
    Close(m, Mark);

    RtlZeroMemory(Data, sizeof(Data));
    PutU32(Data, WDI_INTERCONNECT_MEMORY_MAPPED);
    Data[4] = 4;                        /* peers */
    Data[5] = FALSE;                    /* the system queues */
    Data[6] = 8;                        /* pieces per frame */
    Data[8] = TRUE;                     /* says which frames it wants reported */
    Data[9] = 1;
    Data[11] = 1;
    PutU32(Data + 14, RATE / 1000);
    Mark = Open(m, WDI_TLV_DATAPATH_ATTRIBUTES);
    Put(m, WDI_TLV_DATAPATH_CAPABILITIES, Data, 18);
    Close(m, Mark);
}

static VOID Scan(PCARD Card, ULONG Transaction)
{
    MESSAGE m;
    UCHAR Frame[256], Signal[8], Channel[8];
    ULONG Mark;

    Begin(&m, NDIS_STATUS_SUCCESS, PORT, WDI_TRANSACTION_ID_UNSOLICIT);
    Mark = Open(&m, WDI_TLV_BSS_ENTRY);
    Put(&m, WDI_TLV_BSSID, Ap, 6);
    Put(&m, WDI_TLV_BEACON_FRAME, Frame, Beacon(Frame));
    PutU32(Signal, (ULONG)-42);
    PutU32(Signal + 4, 95);
    Put(&m, WDI_TLV_BSS_ENTRY_SIGNAL_INFO, Signal, 8);
    PutU32(Channel, 6);
    PutU32(Channel + 4, 1);
    Put(&m, WDI_TLV_BSS_ENTRY_CHANNEL_INFO, Channel, 8);
    Put(&m, WDI_TLV_BSS_ENTRY_DEVICE_CONTEXT, NOTE, sizeof(NOTE));
    Close(&m, Mark);
    Tell(Card, WDI_INDICATION_BSS_ENTRY_LIST, &m);

    Begin(&m, NDIS_STATUS_SUCCESS, PORT, Transaction);
    Tell(Card, WDI_INDICATION_SCAN_COMPLETE, &m);
}

static VOID PeerLeave(PCARD Card)
{
    NDIS_STATUS Status;
    LARGE_INTEGER Limit;

    Card->Connected = FALSE;
    if (!Card->PeerThere)
        return;
    KeClearEvent(&Card->PeerGone);
    Card->Api.PeerDeleteIndication(Card->Path, PORT, PEER, &Status);
    if (Status == NDIS_STATUS_PENDING)
    {
        Limit.QuadPart = -50000000LL;
        if (KeWaitForSingleObject(&Card->PeerGone, Executive, KernelMode, FALSE, &Limit) != STATUS_SUCCESS)
            WRONG("the peer's end was never confirmed\n");
    }
    Card->PeerThere = FALSE;
}

static VOID Connect(PCARD Card, const UCHAR *Data, ULONG Length, ULONG Transaction)
{
    /* What went over the air: capabilities, interval, name */
    static const UCHAR Request[] = { 0x01, 0x04, 10, 0, 0, 10, 'P', 'a', 'w', 'N', 'e', 't', '-', 'W', 'D', 'I' };
    static const UCHAR Response[] = { 0x01, 0x04, 0, 0, 1, 0xC0, 1, 2, 0x8C, 0x12 };
    MESSAGE m;
    UCHAR Frame[256], Result[40], Link[16];
    const UCHAR *Parameters, *Entry, *p;
    ULONG Size, EntrySize, Bytes, Mark;
    WDI_MAC_ADDRESS Address;
    BOOLEAN Good = TRUE;

    Parameters = Find(Data, Length, WDI_TLV_CONNECT_PARAMETERS, &Size);
    Entry = Find(Data, Length, WDI_TLV_CONNECT_BSS_ENTRY, &EntrySize);
    if (Parameters == NULL || Entry == NULL)
    {
        WRONG("connecting without %s\n", Entry == NULL ? "an access point" : "parameters");
        Good = FALSE;
    }
    else
    {
        p = Find(Parameters, Size, WDI_TLV_SSID, &Bytes);
        if (p == NULL || Bytes != sizeof(NAME) - 1 || !RtlEqualMemory(p, NAME, Bytes))
        {
            WRONG("connecting to another network\n");
            Good = FALSE;
        }
        p = Find(Parameters, Size, WDI_TLV_AUTH_ALGO_LIST, &Bytes);
        if (p == NULL || Bytes != 4 || p[0] != WDI_AUTH_ALGO_80211_OPEN)
            WRONG("the kind of login isn't open\n");
        if (Find(Parameters, Size, WDI_TLV_CONNECTION_SETTINGS, &Bytes) == NULL || Bytes != 14)
            WRONG("connection settings of %lu bytes\n", Bytes);
        p = Find(Entry, EntrySize, WDI_TLV_BSSID, &Bytes);
        if (p == NULL || !RtlEqualMemory(p, Ap, 6))
            WRONG("another access point\n");
        p = Find(Entry, EntrySize, WDI_TLV_BSS_ENTRY_DEVICE_CONTEXT, &Bytes);
        if (p == NULL || Bytes != sizeof(NOTE) || !RtlEqualMemory(p, NOTE, Bytes))
            WRONG("my note about the access point got lost\n");
    }

    if (Good)
    {
        RtlCopyMemory(Address.Address, Ap, 6);
        Card->Api.PeerCreateIndication(Card->Path, PORT, PEER, Address);
        Card->PeerThere = TRUE;

        RtlZeroMemory(Result, sizeof(Result));
        PutU32(Result, WDI_ASSOC_STATUS_SUCCESS);
        PutU32(Result + 9, WDI_AUTH_ALGO_80211_OPEN);
        Result[26] = 1;                 /* no keys needed */
        Result[27] = 1;                 /* traffic classes */
        Begin(&m, NDIS_STATUS_SUCCESS, PORT, WDI_TRANSACTION_ID_UNSOLICIT);
        Mark = Open(&m, WDI_TLV_ASSOCIATION_RESULT);
        Put(&m, WDI_TLV_BSSID, Ap, 6);
        Put(&m, WDI_TLV_ASSOCIATION_RESULT_PARAMETERS, Result, sizeof(Result));
        Put(&m, WDI_TLV_ASSOCIATION_REQUEST_FRAME, Request, sizeof(Request));
        Put(&m, WDI_TLV_ASSOCIATION_RESPONSE_FRAME, Response, sizeof(Response));
        Put(&m, WDI_TLV_BEACON_PROBE_RESPONSE, Frame, Beacon(Frame));
        Close(&m, Mark);
        Tell(Card, WDI_INDICATION_ASSOCIATION_RESULT, &m);

        Card->Connected = TRUE;
        Card->Api.TxSendRestartIndication(Card->Path, PORT, PEER, 0xFFFFFFFF, WDI_TX_PAUSE_REASON_PEER_CREATE);

        RtlZeroMemory(Link, sizeof(Link));
        RtlCopyMemory(Link, Ap, 6);
        PutU32(Link + 6, RATE);
        PutU32(Link + 10, RATE);
        Link[14] = 95;
        Begin(&m, NDIS_STATUS_SUCCESS, PORT, WDI_TRANSACTION_ID_UNSOLICIT);
        Put(&m, WDI_TLV_LINK_STATE_CHANGE_PARAMETERS, Link, 15);
        Tell(Card, WDI_INDICATION_LINK_STATE_CHANGE, &m);
    }
    Begin(&m, Good ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE, PORT, Transaction);
    Tell(Card, WDI_INDICATION_CONNECT_COMPLETE, &m);
}

static VOID Finish(PCARD Card, PNDIS_OID_REQUEST Request, PMESSAGE m)
{
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;

    if (Request->DATA.METHOD_INFORMATION.OutputBufferLength < m->Length)
    {
        Request->DATA.METHOD_INFORMATION.BytesNeeded = m->Length;
        Status = NDIS_STATUS_BUFFER_TOO_SHORT;
    }
    else
    {
        RtlCopyMemory(Request->DATA.METHOD_INFORMATION.InformationBuffer, m->Data, m->Length);
        Request->DATA.METHOD_INFORMATION.BytesRead = Request->DATA.METHOD_INFORMATION.InputBufferLength;
        Request->DATA.METHOD_INFORMATION.BytesWritten = m->Length;
    }
    NdisMOidRequestComplete(Card->Handle, Request, Status);
}

static VOID Work(PCARD Card, PNDIS_OID_REQUEST Request)
{
    ULONG Id = Request->DATA.METHOD_INFORMATION.Oid & 0xFFFF;
    ULONG Length = Request->DATA.METHOD_INFORMATION.InputBufferLength;
    PWDI_MESSAGE_HEADER Header = Request->DATA.METHOD_INFORMATION.InformationBuffer;
    WDI_PORT_ID Port = Header->PortId;
    ULONG Transaction = Header->TransactionId, Size;
    PUCHAR Data;
    const UCHAR *p;
    MESSAGE m;

    SAY("command %lu, port %u, %lu bytes\n", Id, Port, Length);
    Length -= sizeof(*Header);
    Data = Take(Length + 1);
    if (Data == NULL)
    {
        NdisMOidRequestComplete(Card->Handle, Request, NDIS_STATUS_RESOURCES);
        return;
    }
    RtlCopyMemory(Data, Header + 1, Length);

    Begin(&m, NDIS_STATUS_SUCCESS, Port, Transaction);
    if (Id == WDI_GET_ADAPTER_CAPABILITIES)
        GiveCapabilities(&m);
    Finish(Card, Request, &m);

    /* A task: the request is done, the work begins */
    Begin(&m, NDIS_STATUS_SUCCESS, Port, Transaction);
    switch (Id)
    {
        case WDI_TASK_CREATE_PORT:
        {
            UCHAR Attributes[8];

            p = Find(Data, Length, WDI_TLV_CREATE_PORT_PARAMETERS, &Size);
            if (p == NULL || p[0] != WDI_OPERATION_MODE_STA)
                WRONG("a port of an unknown kind\n");
            RtlCopyMemory(Attributes, Me, 6);
            Attributes[6] = PORT;
            Attributes[7] = 0;
            Put(&m, WDI_TLV_PORT_ATTRIBUTES, Attributes, 8);
            Tell(Card, WDI_INDICATION_CREATE_PORT_COMPLETE, &m);
            break;
        }
        case WDI_TASK_DELETE_PORT:
            Tell(Card, WDI_INDICATION_DELETE_PORT_COMPLETE, &m);
            break;
        case WDI_TASK_SCAN:
            if (Find(Data, Length, WDI_TLV_SCAN_MODE, &Size) == NULL || Size != 10)
                WRONG("scan mode of %lu bytes\n", Size);
            if (Find(Data, Length, WDI_TLV_SCAN_DWELL_TIME, &Size) == NULL || Size != 12)
                WRONG("dwell time of %lu bytes\n", Size);
            Scan(Card, Transaction);
            break;
        case WDI_TASK_CONNECT:
            Connect(Card, Data, Length, Transaction);
            break;
        case WDI_TASK_DISCONNECT:
            p = Find(Data, Length, WDI_TLV_DISCONNECT_PARAMETERS, &Size);
            if (p == NULL || Size != 8 || !RtlEqualMemory(p, Ap, 6))
                WRONG("leaving another access point\n");
            PeerLeave(Card);
            Tell(Card, WDI_INDICATION_DISCONNECT_COMPLETE, &m);
            break;
        case WDI_TASK_DOT11_RESET:
            PeerLeave(Card);
            Tell(Card, WDI_INDICATION_DOT11_RESET_COMPLETE, &m);
            break;
        case WDI_TASK_SET_RADIO_STATE:
            Tell(Card, WDI_INDICATION_SET_RADIO_STATE_COMPLETE, &m);
            break;
    }
    ExFreePoolWithTag(Data, TAG);
}

/* ==== The router ========================================================= */

static USHORT Sum(const UCHAR *p, ULONG Length)
{
    ULONG s = 0;

    for (; Length > 1; Length -= 2, p += 2)
        s += (p[0] << 8) | p[1];
    if (Length != 0)
        s += p[0] << 8;
    while (s >> 16)
        s = (s & 0xFFFF) + (s >> 16);
    return (USHORT)~s;
}

/* To the PC: a frame as it comes from the air, 802.11 with traffic class */
static VOID FromRouter(PCARD Card, const UCHAR *To, USHORT Ethertype, const UCHAR *Data, ULONG Length)
{
    static const UCHAR Snap[6] = { 0xAA, 0xAA, 3, 0, 0, 0 };
    ULONG Total = 26 + 8 + Length;
    PUCHAR f = Take(Total);
    PMDL Mdl;
    PNET_BUFFER_LIST Nbl;
    PWDI_FRAME_METADATA MetaData;
    NDIS_STATUS Status;
    KIRQL Irql;

    if (f == NULL)
        return;
    f[0] = 0x88;
    f[1] = 0x02;                        /* from the router */
    RtlCopyMemory(f + 4, To, 6);
    RtlCopyMemory(f + 10, Ap, 6);
    RtlCopyMemory(f + 16, Ap, 6);
    RtlCopyMemory(f + 26, Snap, 6);
    f[32] = (UCHAR)(Ethertype >> 8);
    f[33] = (UCHAR)Ethertype;
    RtlCopyMemory(f + 34, Data, Length);

    Mdl = IoAllocateMdl(f, Total, FALSE, FALSE, NULL);
    if (Mdl == NULL)
    {
        ExFreePoolWithTag(f, TAG);
        return;
    }
    MmBuildMdlForNonPagedPool(Mdl);
    Nbl = NdisAllocateNetBufferAndNetBufferList(Card->NblPool, 0, 0, Mdl, 0, Total);
    MetaData = Card->Api.AllocateWiFiFrameMetaData(Card->Path);
    if (Nbl == NULL || MetaData == NULL)
    {
        WRONG("no memory for a received frame\n");
        if (Nbl != NULL)
            NdisFreeNetBufferList(Nbl);
        if (MetaData != NULL)
            Card->Api.FreeWiFiFrameMetaData(Card->Path, MetaData);
        IoFreeMdl(Mdl);
        ExFreePoolWithTag(f, TAG);
        return;
    }
    MetaData->pNBL = Nbl;
    MetaData->u.rxMetaData.PayloadType = WDI_FRAME_MSDU;
    Nbl->MiniportReserved[0] = MetaData;
    Nbl->SourceHandle = Card->Handle;
    InterlockedIncrement(&Card->ReceivesOut);
    Card->FramesReceived++;

    KeAcquireSpinLock(&Card->Lock, &Irql);
    if (Card->Received != NULL)
        WRONG("the last received frame was never fetched\n");
    Card->Received = Nbl;
    KeReleaseSpinLock(&Card->Lock, Irql);

    KeRaiseIrql(DISPATCH_LEVEL, &Irql);
    Card->Api.RxInorderDataIndication(Card->Path, WDI_RX_INDICATION_DISPATCH_GENERAL, PEER, 0, NULL, &Status);
    KeLowerIrql(Irql);
}

static VOID SendIp(PCARD Card, const UCHAR *To, UCHAR Protocol, PUCHAR Packet, ULONG Length)
{
    USHORT s;

    RtlZeroMemory(Packet, 20);
    Packet[0] = 0x45;
    Packet[2] = (UCHAR)(Length >> 8);
    Packet[3] = (UCHAR)Length;
    Packet[8] = 64;
    Packet[9] = Protocol;
    RtlCopyMemory(Packet + 12, ApIp, 4);
    RtlCopyMemory(Packet + 16, To, 4);
    s = Sum(Packet, 20);
    Packet[10] = (UCHAR)(s >> 8);
    Packet[11] = (UCHAR)s;
    FromRouter(Card, Me, 0x0800, Packet, Length);
}

static VOID Dhcp(PCARD Card, const UCHAR *q, ULONG Length)
{
    static const UCHAR All[4] = { 255, 255, 255, 255 };
    static const UCHAR Options[] = { 54, 4, 10, 0, 77, 1,  1, 4, 255, 255, 255, 0,  3, 4, 10, 0, 77, 1,
                                     6, 4, 10, 0, 77, 1,  51, 4, 0, 0, 14, 16,  255 };
    UCHAR p[400], Kind = 0;
    ULONG i;

    if (Length < 240)
        return;
    for (i = 240; i + 2 < Length && q[i] != 255; i += (q[i] == 0) ? 1 : 2 + q[i + 1])
    {
        if (q[i] == 53)
            Kind = q[i + 2];
    }
    SAY("DHCP message %u\n", Kind);
    if (Kind != 1 && Kind != 3)
        return;

    RtlZeroMemory(p, sizeof(p));
    p[21] = 67;
    p[23] = 68;
    p[24] = (UCHAR)((sizeof(p) - 20) >> 8);
    p[25] = (UCHAR)(sizeof(p) - 20);
    RtlCopyMemory(p + 28, q, 44);       /* its number, its address */
    p[28] = 2;
    RtlCopyMemory(p + 28 + 16, MyIp, 4);
    RtlCopyMemory(p + 28 + 28, Me, 6);
    p[28 + 236] = 99; p[28 + 237] = 130; p[28 + 238] = 83; p[28 + 239] = 99;
    p[28 + 240] = 53; p[28 + 241] = 1; p[28 + 242] = (Kind == 1) ? 2 : 5;
    RtlCopyMemory(p + 28 + 243, Options, sizeof(Options));
    SendIp(Card, All, 17, p, sizeof(p));
}

/* The ping's own sum covers all pieces, so change it as little as the first
 * piece changes: request (8) becomes answer (0) */
static VOID Piece(PCARD Card, PUCHAR d, ULONG Length)
{
    UCHAR Swap[4];

    if (!RtlEqualMemory(d + 16, ApIp, 4))
        return;
    SAY("a piece of a ping, %lu bytes\n", Length);
    if (((d[6] & 0x1F) | d[7]) == 0)
    {
        ULONG s = (((ULONG)d[22] << 8) | d[23]) + 0x0800;

        if (d[20] != 8)
            return;
        s = (s & 0xFFFF) + (s >> 16);
        d[20] = 0;
        d[22] = (UCHAR)(s >> 8);
        d[23] = (UCHAR)s;
    }
    RtlCopyMemory(Swap, d + 12, 4);
    RtlCopyMemory(d + 12, ApIp, 4);
    RtlCopyMemory(d + 16, Swap, 4);     /* the header's sum stays right */
    FromRouter(Card, Me, 0x0800, d, Length);
}

static VOID Router(PCARD Card, PPACKET Packet)
{
    PUCHAR f = Packet->Data;
    ULONG Header = 24, Length = Packet->Length;
    USHORT Ethertype;
    PUCHAR d;

    if (Length < 34 || (f[0] & 0x0C) != 0x08 || (f[1] & 0x03) != 0x01)
    {
        WRONG("a frame that isn't data for the router: %02x %02x, %lu bytes\n", f[0], f[1], Length);
        return;
    }
    if (f[0] & 0x80)
        Header = 26;
    else
        WRONG("a data frame without traffic class\n");
    if (!RtlEqualMemory(f + 4, Ap, 6) || !RtlEqualMemory(f + 10, Me, 6))
        WRONG("a frame with other addresses\n");
    d = f + Header;
    if (d[0] != 0xAA || d[1] != 0xAA || d[2] != 3)
    {
        WRONG("a frame without SNAP\n");
        return;
    }
    Ethertype = (USHORT)((d[6] << 8) | d[7]);
    d += 8;
    Length -= Header + 8;

    if (Ethertype == 0x0806 && Length >= 28 && d[7] == 1 && RtlEqualMemory(d + 24, ApIp, 4))
    {
        UCHAR a[28];

        RtlCopyMemory(a, d, 8);
        a[7] = 2;
        RtlCopyMemory(a + 8, Ap, 6);
        RtlCopyMemory(a + 14, ApIp, 4);
        RtlCopyMemory(a + 18, d + 8, 10);
        FromRouter(Card, Me, 0x0806, a, 28);
        return;
    }
    if (Ethertype != 0x0800 || Length < 28)
        return;
    if (Length >= ((d[2] << 8) | d[3]))
        Length = (d[2] << 8) | d[3];
    if (Sum(d, 20) != 0)
        WRONG("an IP packet with a wrong sum\n");

    if (d[9] == 1 && ((d[6] & 0x3F) | d[7]) != 0)
    {
        /* A piece of a big ping: back as it is, only the addresses change */
        Piece(Card, d, Length);
    }
    else if (d[9] == 17 && d[22] == 0 && d[23] == 67)
    {
        Dhcp(Card, d + 28, Length - 28);
    }
    else if (d[9] == 1 && d[20] == 8 && RtlEqualMemory(d + 16, ApIp, 4))
    {
        USHORT s;
        UCHAR From[4];

        if (Sum(d + 20, Length - 20) != 0)
            WRONG("a ping with a wrong sum\n");
        RtlCopyMemory(From, d + 12, 4);
        if (Length > 1000 || Card->FramesSent < 40)
            SAY("a ping of %lu bytes\n", Length);
        d[20] = 0;
        d[22] = d[23] = 0;
        s = Sum(d + 20, Length - 20);
        d[22] = (UCHAR)(s >> 8);
        d[23] = (UCHAR)s;
        SendIp(Card, From, 1, d, Length);
    }
}

static VOID NTAPI CardThread(PVOID Parameter)
{
    PCARD Card = Parameter;
    LARGE_INTEGER Moment;

    for (;;)
    {
        PNDIS_OID_REQUEST Request;
        PPACKET Packet = NULL;
        KIRQL Irql;

        KeAcquireSpinLock(&Card->Lock, &Irql);
        Request = Card->Request;
        Card->Request = NULL;
        if (Request == NULL && !IsListEmpty(&Card->Sent))
            Packet = CONTAINING_RECORD(RemoveHeadList(&Card->Sent), PACKET, Link);
        KeReleaseSpinLock(&Card->Lock, Irql);

        if (Request != NULL)
        {
            Moment.QuadPart = -50000;           /* no card answers at once */
            KeDelayExecutionThread(KernelMode, FALSE, &Moment);
            Work(Card, Request);
        }
        else if (Packet != NULL)
        {
            if (Card->Connected)
                Router(Card, Packet);
            ExFreePoolWithTag(Packet, TAG);
        }
        else if (Card->Stop)
        {
            break;
        }
        else
        {
            KeWaitForSingleObject(&Card->Wake, Executive, KernelMode, FALSE, NULL);
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ==== Packets ============================================================ */

static VOID NTAPI TxAbort(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, WDI_PEER_ID PeerId, NDIS_STATUS *Status)
{
    *Status = NDIS_STATUS_SUCCESS;      /* never holds any */
}

static VOID NTAPI TxDescInit(TAL_TXRX_HANDLE Tal, PNET_BUFFER_LIST Nbl, NDIS_STATUS *Status)
{
    PCARD Card = Tal;
    PWDI_FRAME_METADATA MetaData = Nbl->MiniportReserved[0];

    *Status = NDIS_STATUS_SUCCESS;
    InterlockedIncrement(&Card->DescriptorsOut);
    if (MetaData == NULL || MetaData->pNBL != Nbl || MetaData->u.txMetaData.PortID != PORT)
        WRONG("a frame without a description\n");
    Nbl->MiniportReserved[1] = (PVOID)(ULONG_PTR)0xD0D0;
}

static VOID NTAPI TxDescDeinit(TAL_TXRX_HANDLE Tal, PNET_BUFFER_LIST Nbl)
{
    PCARD Card = Tal;

    InterlockedDecrement(&Card->DescriptorsOut);
    if (Nbl->MiniportReserved[1] != (PVOID)(ULONG_PTR)0xD0D0)
        WRONG("my own mark on a frame is gone\n");
}

static VOID NTAPI TxSend(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, WDI_PEER_ID PeerId, WDI_EXTENDED_TID ExTid,
                         UINT16 NumQueueFrames, UINT32 NumActiveFrames, BOOLEAN bRobustnessFlag)
{
    PCARD Card = Tal;
    PNET_BUFFER_LIST Nbl, Next;

    if (PortId != PORT || PeerId != PEER || ExTid > WDI_EXT_TID_NON_QOS)
        WRONG("frames for port %u, peer %u, class %u\n", PortId, PeerId, ExTid);
    Card->Api.TxDequeueIndication(Card->Path, WDI_QUANTUM_INVALID, 16, WDI_TX_CREDIT_INVALID, &Nbl);
    if (Nbl == NULL)
        WRONG("called for frames, but there are none\n");

    for (; Nbl != NULL; Nbl = Next)
    {
        PWDI_FRAME_METADATA MetaData = Nbl->MiniportReserved[0];
        PNET_BUFFER NetBuffer = NET_BUFFER_LIST_FIRST_NB(Nbl);
        ULONG Length = NET_BUFFER_DATA_LENGTH(NetBuffer);
        PUCHAR Source = MmGetSystemAddressForMdlSafe(NET_BUFFER_CURRENT_MDL(NetBuffer), NormalPagePriority);
        PPACKET Packet = Take(sizeof(*Packet));
        BOOLEAN Report = MetaData->u.txMetaData.bTxCompleteRequired;
        WDI_FRAME_ID Id = MetaData->FrameID;

        Next = NET_BUFFER_LIST_NEXT_NBL(Nbl);
        NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;
        Card->FramesSent++;

        if (NET_BUFFER_DATA_OFFSET(NetBuffer) < BACKFILL)
        {
            WRONG("no room for my descriptor in front of a frame\n");
        }
        else if (Packet != NULL && Length <= sizeof(Packet->Data))
        {
            Source += NET_BUFFER_CURRENT_MDL_OFFSET(NetBuffer);
            RtlFillMemory(Source - BACKFILL, BACKFILL, 0xEE);
            Packet->Length = Length;
            RtlCopyMemory(Packet->Data, Source, Length);
            KeAcquireSpinLockAtDpcLevel(&Card->Lock);
            InsertTailList(&Card->Sent, &Packet->Link);
            KeReleaseSpinLockFromDpcLevel(&Card->Lock);
            Packet = NULL;
        }
        if (Packet != NULL)
            ExFreePoolWithTag(Packet, TAG);

        Card->Api.TxTransferCompleteIndication(Card->Path, WDI_TxFrameStatus_Ok, Nbl);
        if (Report)
            Card->Api.TxSendCompleteIndication(Card->Path, WDI_TxFrameStatus_Ok, 1, &Id, NULL);
    }
    KeSetEvent(&Card->Wake, IO_NO_INCREMENT, FALSE);
}

static VOID NTAPI TxSendComplete(TAL_TXRX_HANDLE Tal, PNET_BUFFER_LIST Nbl, WDI_TX_FRAME_STATUS TxFrameStatus)
{
    WRONG("a frame of mine is done, but I never sent one\n");
}

static VOID NTAPI TxQueueInOrder(TAL_TXRX_HANDLE Tal, WDI_PEER_ID PeerId, UINT32 ExTidBitmask) { }
static VOID NTAPI TxBacklog(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, WDI_PEER_ID PeerId, BOOLEAN bBacklogged) { }
static VOID NTAPI RxStop(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, NDIS_STATUS *Status) { *Status = NDIS_STATUS_SUCCESS; }
static VOID NTAPI RxPort(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId) { }
static VOID NTAPI RxResume(TAL_TXRX_HANDLE Tal) { }
static VOID NTAPI RxThrottle(TAL_TXRX_HANDLE Tal, WDI_RX_THROTTLE_LEVEL RxThrottleLevel) { }
static VOID NTAPI RxRssi(TAL_TXRX_HANDLE Tal, PNET_BUFFER_LIST Nbl, UINT8 *Rssi) { *Rssi = 95; }

static VOID NTAPI RxGet(TAL_TXRX_HANDLE Tal, WDI_PEER_ID PeerId, WDI_EXTENDED_TID ExTid, PNET_BUFFER_LIST *Nbl)
{
    PCARD Card = Tal;
    KIRQL Irql;

    if (PeerId != PEER || ExTid != 0)
        WRONG("asked for frames of peer %u, class %u\n", PeerId, ExTid);
    KeAcquireSpinLock(&Card->Lock, &Irql);
    *Nbl = Card->Received;
    Card->Received = NULL;
    KeReleaseSpinLock(&Card->Lock, Irql);
}

static VOID NTAPI RxReturn(TAL_TXRX_HANDLE Tal, PNET_BUFFER_LIST Nbl)
{
    PCARD Card = Tal;
    PNET_BUFFER_LIST Next;

    for (; Nbl != NULL; Nbl = Next)
    {
        PMDL Mdl = NET_BUFFER_FIRST_MDL(NET_BUFFER_LIST_FIRST_NB(Nbl));

        Next = NET_BUFFER_LIST_NEXT_NBL(Nbl);
        NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;
        Card->Api.FreeWiFiFrameMetaData(Card->Path, Nbl->MiniportReserved[0]);
        ExFreePoolWithTag(MmGetMdlVirtualAddress(Mdl), TAG);
        IoFreeMdl(Mdl);
        NdisFreeNetBufferList(Nbl);
        InterlockedDecrement(&Card->ReceivesOut);
    }
}

static NDIS_STATUS NTAPI TalStart(TAL_TXRX_HANDLE Tal, PWDI_TXRX_TARGET_CONFIGURATION Configuration, PTAL_TXRX_PARAMETERS Parameters)
{
    if (Configuration->MaxNumPeers != 4 || !Configuration->TxRxParams.TxRxCapabilities.TransmitCapabilities.ExplicitSendCompleteFlagRequired)
        WRONG("my abilities came back different\n");
    Parameters->MaxOutstandingTransfers = 64;
    return NDIS_STATUS_SUCCESS;
}

static VOID NTAPI TalStop(TAL_TXRX_HANDLE Tal)
{
    PCARD Card = Tal;

    if (Card->DescriptorsOut != 0)
        WRONG("%ld frames never came to an end\n", Card->DescriptorsOut);
}

static VOID NTAPI TalAddPort(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, WDI_OPERATION_MODE OpMode) { }
static VOID NTAPI TalDeletePort(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId) { }
static VOID NTAPI TalPeerConfig(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, WDI_PEER_ID PeerId, PWDI_TXRX_PEER_CFG PeerCfg)
{
    if (PeerId != PEER || PeerCfg->PeerQoSConfig != WDI_TXRX_PeerCfgQosCapable)
        WRONG("the peer is described wrongly\n");
}

static VOID NTAPI TalPeerDeleted(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, WDI_PEER_ID PeerId)
{
    KeSetEvent(&((PCARD)Tal)->PeerGone, IO_NO_INCREMENT, FALSE);
}

static NDIS_STATUS NTAPI TalInitialize(NDIS_HANDLE Context, NDIS_HANDLE Path, PNDIS_WDI_DATA_API Api, PTAL_TXRX_HANDLE Tal,
                                       PNDIS_MINIPORT_WDI_DATA_HANDLERS h, UINT32 *FrameMetadataExtraSpace)
{
    PCARD Card = Context;

    Card->Path = Path;
    Card->Api = *Api;
    *Tal = Card;
    *FrameMetadataExtraSpace = 32;
    h->TxAbortHandler = TxAbort;
    h->TxTargetDescInitHandler = TxDescInit;
    h->TxTargetDescDeInitHandler = TxDescDeinit;
    h->TxDataSendHandler = TxSend;
    h->TxTalSendHandler = TxSend;
    h->TxTalSendCompleteHandler = TxSendComplete;
    h->TxTalQueueInOrderHandler = TxQueueInOrder;
    h->TxPeerBacklogHandler = TxBacklog;
    h->RxStopHandler = RxStop;
    h->RxFlushHandler = RxPort;
    h->RxRestartHandler = RxPort;
    h->RxGetMpdusHandler = RxGet;
    h->RxReturnFramesHandler = RxReturn;
    h->RxResumeHandler = RxResume;
    h->RxThrottleHandler = RxThrottle;
    h->RxPpduRssiHandler = RxRssi;
    h->TalTxRxStartHandler = TalStart;
    h->TalTxRxStopHandler = TalStop;
    h->TalTxRxAddPortHandler = TalAddPort;
    h->TalTxRxDeletePortHandler = TalDeletePort;
    h->TalTxRxSetPortOpModeHandler = TalAddPort;
    h->TalTxRxResetPortHandler = TalDeletePort;
    h->TalTxRxPeerConfigHandler = TalPeerConfig;
    h->TalTxRxPeerDeleteConfirmHandler = TalPeerDeleted;
    return NDIS_STATUS_SUCCESS;
}

static VOID NTAPI TalDeinitialize(TAL_TXRX_HANDLE Tal) { }

/* ==== Start and stop ===================================================== */

static NDIS_STATUS NTAPI AllocateAdapter(NDIS_HANDLE Handle, NDIS_HANDLE DriverContext, PNDIS_MINIPORT_INIT_PARAMETERS InitParameters,
                                         PNDIS_WDI_INIT_PARAMETERS WdiParameters, PNDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES Attributes)
{
    NET_BUFFER_LIST_POOL_PARAMETERS Pool;
    PCARD Card = Take(sizeof(*Card));

    if (Card == NULL)
        return NDIS_STATUS_RESOURCES;
    Card->Handle = Handle;
    Card->Init = *WdiParameters;
    KeInitializeSpinLock(&Card->Lock);
    KeInitializeEvent(&Card->Wake, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Card->PeerGone, NotificationEvent, FALSE);
    InitializeListHead(&Card->Sent);

    RtlZeroMemory(&Pool, sizeof(Pool));
    Pool.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Pool.Header.Revision = NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1;
    Pool.Header.Size = sizeof(Pool);
    Pool.fAllocateNetBuffer = TRUE;
    Pool.PoolTag = TAG;
    Card->NblPool = NdisAllocateNetBufferListPool(Handle, &Pool);

    Attributes->MiniportAdapterContext = Card;
    Attributes->AttributeFlags = NDIS_MINIPORT_ATTRIBUTES_HARDWARE_DEVICE | NDIS_MINIPORT_ATTRIBUTES_BUS_MASTER;
    Attributes->InterfaceType = NdisInterfacePci;
    SAY("the system speaks WDI 0x%lx\n", WdiParameters->WdiVersion);
    return Card->NblPool != NULL ? NDIS_STATUS_SUCCESS : NDIS_STATUS_RESOURCES;
}

static VOID NTAPI FreeAdapter(NDIS_HANDLE Context)
{
    PCARD Card = Context;

    SAY("freed, %lu frames sent, %lu received\n", Card->FramesSent, Card->FramesReceived);
    if (Card->ReceivesOut != 0)
        WRONG("%ld received frames never came back\n", Card->ReceivesOut);
    if (Card->NblPool != NULL)
        NdisFreeNetBufferListPool(Card->NblPool);
    ExFreePoolWithTag(Card, TAG);
}

static NDIS_STATUS NTAPI OpenAdapter(NDIS_HANDLE Context, PNDIS_MINIPORT_INIT_PARAMETERS InitParameters)
{
    PCARD Card = Context;
    HANDLE Thread;

    if (!NT_SUCCESS(PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, CardThread, Card)))
        return NDIS_STATUS_RESOURCES;
    ObReferenceObjectByHandle(Thread, THREAD_ALL_ACCESS, NULL, KernelMode, (PVOID *)&Card->Thread, NULL);
    ZwClose(Thread);
    Card->Init.OpenAdapterCompleteHandler(Card->Handle, NDIS_STATUS_SUCCESS);
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS NTAPI CloseAdapter(NDIS_HANDLE Context)
{
    PCARD Card = Context;

    Card->Stop = TRUE;
    KeSetEvent(&Card->Wake, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(Card->Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Card->Thread);
    Card->Init.CloseAdapterCompleteHandler(Card->Handle, NDIS_STATUS_SUCCESS);
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS NTAPI StartOperation(NDIS_HANDLE Context) { return NDIS_STATUS_SUCCESS; }
static VOID NTAPI StopOperation(NDIS_HANDLE Context) { }

static NDIS_STATUS NTAPI OidRequest(NDIS_HANDLE Context, PNDIS_OID_REQUEST Request)
{
    PCARD Card = Context;
    KIRQL Irql;

    if (Request->RequestType != NdisRequestMethod || (Request->DATA.METHOD_INFORMATION.Oid & 0xFFFF0000) != WDI_OID_PREFIX ||
        Request->DATA.METHOD_INFORMATION.InputBufferLength < sizeof(WDI_MESSAGE_HEADER))
    {
        WRONG("a request that isn't WDI: 0x%lx\n", Request->DATA.METHOD_INFORMATION.Oid);
        return NDIS_STATUS_NOT_SUPPORTED;
    }
    KeAcquireSpinLock(&Card->Lock, &Irql);
    if (Card->Request != NULL)
        WRONG("two commands at once\n");
    Card->Request = Request;
    KeReleaseSpinLock(&Card->Lock, Irql);
    KeSetEvent(&Card->Wake, IO_NO_INCREMENT, FALSE);
    return NDIS_STATUS_PENDING;
}

static VOID NTAPI CancelOid(NDIS_HANDLE Context, PVOID RequestId) { }
static VOID NTAPI PnpEvent(NDIS_HANDLE Context, PNET_DEVICE_PNP_EVENT Event) { }
static VOID NTAPI Shutdown(NDIS_HANDLE Context, NDIS_SHUTDOWN_ACTION Action) { }

static VOID NTAPI Unload(PDRIVER_OBJECT DriverObject)
{
    NdisMDeregisterWdiMiniportDriver(g_Driver);
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS c;
    NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS w;

    RtlZeroMemory(&c, sizeof(c));
    c.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_DRIVER_CHARACTERISTICS;
    c.Header.Revision = NDIS_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
    c.Header.Size = sizeof(c);
    c.MajorNdisVersion = 6;
    c.MinorNdisVersion = 20;
    c.MajorDriverVersion = 1;
    c.OidRequestHandler = OidRequest;
    c.CancelOidRequestHandler = CancelOid;
    c.DevicePnPEventNotifyHandler = PnpEvent;
    c.ShutdownHandlerEx = Shutdown;
    c.UnloadHandler = Unload;

    RtlZeroMemory(&w, sizeof(w));
    w.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_WDI_CHARACTERISTICS;
    w.Header.Revision = NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS_REVISION_1;
    w.Header.Size = NDIS_SIZEOF_MINIPORT_WDI_CHARACTERISTICS_REVISION_1;
    w.WdiVersion = WDI_VERSION_1_0_21;
    w.AllocateAdapterHandler = AllocateAdapter;
    w.FreeAdapterHandler = FreeAdapter;
    w.OpenAdapterHandler = OpenAdapter;
    w.CloseAdapterHandler = CloseAdapter;
    w.StartOperationHandler = StartOperation;
    w.StopOperationHandler = StopOperation;
    w.TalTxRxInitializeHandler = TalInitialize;
    w.TalTxRxDeinitializeHandler = TalDeinitialize;
    return NdisMRegisterWdiMiniportDriver(DriverObject, RegistryPath, NULL, &c, &w, &g_Driver);
}
