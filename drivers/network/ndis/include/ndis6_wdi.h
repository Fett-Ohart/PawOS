/*
 * PROJECT:     PawOS NDIS library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WDI, the way Wi-Fi drivers for Windows 10 talk to the system
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * A WDI driver only knows its card. The part of Windows that turns it into a
 * network card is what these files are: seen from above it's a Native 802.11
 * miniport, the kind nwifi.sys works with, and downwards it speaks WDI.
 *
 *   60wdi.c       registration, start and stop, commands, requests from above
 *   60wdi_tlv.c   the messages: writing and reading type-length-value lists
 *   60wdi_data.c  the packets
 */

#ifndef _NDIS6_WDI_H_
#define _NDIS6_WDI_H_

#include "ndis6_internal.h"
#include <dot11wdi.h>

/* 1: every message in the debug log */
#define WDI_VERBOSE 0
#if WDI_VERBOSE
#define WDI_TRACE(...) DbgPrint(__VA_ARGS__)
#else
#define WDI_TRACE(...) ((void)0)
#endif

#define NDIS6_WDI_TAG               'idWN'

/* What we say we speak: Windows 10, version 1607. Later versions add the
 * things we don't have (WPA3, 6 GHz). */
#define WDI_OUR_VERSION             WDI_VERSION_1_0_21

#define WDI_TIMEOUT_OPEN            30000
#define WDI_TIMEOUT_COMMAND         10000
#define WDI_TIMEOUT_TASK            10000
#define WDI_TIMEOUT_SCAN            20000
#define WDI_TIMEOUT_CONNECT         20000
#define WDI_TIMEOUT_DRAIN           3000

#define WDI_MAX_BSS                 96
#define WDI_MAX_BACKFILL            512
#define WDI_MAX_FRAME               2400
#define WDI_OWN_FRAMES              512
#define WDI_INJECTED_FRAMES         128
#define WDI_FRAME_COUNT             (WDI_OWN_FRAMES + WDI_INJECTED_FRAMES)
#define WDI_MAX_PEERS               33      /* the last one: frames without a peer */
#define WDI_NO_PEER                 (WDI_MAX_PEERS - 1)
#define WDI_MAX_TIDS                32
#define WDI_MAX_HELD                64

/* ---- Messages (60wdi_tlv.c) ---- */

typedef struct _WDI_WRITER
{
    PUCHAR  Buffer;             /* starts with room for a WDI_MESSAGE_HEADER */
    ULONG   Length;
    ULONG   Size;
    BOOLEAN Failed;
} WDI_WRITER, *PWDI_WRITER;

VOID WdiWriterInit(_Out_ PWDI_WRITER Writer);
VOID WdiWriterFree(_Inout_ PWDI_WRITER Writer);
VOID WdiPut(_Inout_ PWDI_WRITER Writer, _In_ USHORT Type, _In_reads_bytes_(Length) const VOID *Data, _In_ ULONG Length);
VOID WdiPutU8(_Inout_ PWDI_WRITER Writer, _In_ USHORT Type, _In_ UCHAR Value);
VOID WdiPutU32(_Inout_ PWDI_WRITER Writer, _In_ USHORT Type, _In_ ULONG Value);
ULONG WdiOpenTlv(_Inout_ PWDI_WRITER Writer, _In_ USHORT Type);
VOID WdiCloseTlv(_Inout_ PWDI_WRITER Writer, _In_ ULONG Mark);

typedef struct _WDI_READER
{
    const UCHAR *Cursor;
    const UCHAR *End;
} WDI_READER, *PWDI_READER;

typedef struct _WDI_TLV
{
    USHORT       Type;
    ULONG        Length;
    const UCHAR *Data;
} WDI_TLV, *PWDI_TLV;

VOID WdiReaderInit(_Out_ PWDI_READER Reader, _In_opt_ const VOID *Data, _In_ ULONG Length);
BOOLEAN WdiNextTlv(_Inout_ PWDI_READER Reader, _Out_ PWDI_TLV Tlv);
BOOLEAN WdiFindTlv(_In_opt_ const VOID *Data, _In_ ULONG Length, _In_ USHORT Type, _Out_ PWDI_TLV Tlv);

FORCEINLINE USHORT WdiU16(const UCHAR *p) { return (USHORT)(p[0] | (p[1] << 8)); }
FORCEINLINE ULONG WdiU32(const UCHAR *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((ULONG)p[3] << 24); }

/* ---- One network that was heard ---- */

typedef struct _WDI_BSS
{
    BOOLEAN   Valid;
    UCHAR     Bssid[6];
    LONG      Rssi;
    ULONG     Quality;
    ULONG     Channel;
    ULONG     Band;
    ULONGLONG HostTime;
    PUCHAR    Beacon;           /* without the 802.11 header */
    ULONG     BeaconLength;
    PUCHAR    Probe;
    ULONG     ProbeLength;
    PUCHAR    Context;          /* the driver's own notes, for connecting */
    ULONG     ContextLength;
} WDI_BSS, *PWDI_BSS;

/* ---- One frame on its way out ---- */

typedef enum _WDI_FRAME_STATE
{
    WdiFrameFree = 0,
    WdiFrameIntake,             /* waits for the driver's descriptor */
    WdiFrameQueued,
    WdiFrameWithDriver,
    WdiFrameDone
} WDI_FRAME_STATE;

typedef struct _WDI_FRAME
{
    LIST_ENTRY          Link;       /* free list, intake, queue or done list */
    WDI_FRAME_STATE     State;
    BOOLEAN             Injected;   /* the driver's own frame */
    BOOLEAN             HasDescriptor;
    BOOLEAN             TransferDone;
    BOOLEAN             SendDone;
    BOOLEAN             NeedSendDone;
    WDI_TX_FRAME_STATUS Status;
    UCHAR               Peer;       /* index into Peers */
    UCHAR               Tid;
    ULONG               Length;
    PNET_BUFFER_LIST    Nbl;
    PNET_BUFFER_LIST    Original;   /* from nwifi */
    PWDI_FRAME_METADATA MetaData;
    PUCHAR              Buffer;
    PMDL                Mdl;
} WDI_FRAME, *PWDI_FRAME;

typedef struct _WDI_QUEUE
{
    LIST_ENTRY Frames;
    ULONG      Count;
    ULONG      Paused;          /* WDI_TX_PAUSE_REASON bits */
} WDI_QUEUE, *PWDI_QUEUE;

typedef struct _WDI_PEER
{
    BOOLEAN     Valid;
    BOOLEAN     Leaving;
    BOOLEAN     Qos;
    WDI_PORT_ID PortId;
    WDI_PEER_ID PeerId;
    UCHAR       Address[6];
    ULONG       Backlogged;     /* bit per TID with frames in its queue */
    LONG        WithDriver;
    WDI_QUEUE   Queue[WDI_MAX_TIDS];
} WDI_PEER, *PWDI_PEER;

/* ---- The driver and the card ---- */

typedef struct _WDI_DRIVER
{
    PNDIS6_DRIVER_BLOCK                      Block;
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS     Maker;
    NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS Wdi;
} WDI_DRIVER, *PWDI_DRIVER;

typedef struct _WDI_COMMAND
{
    NDIS_OID_REQUEST Request;
    KEVENT           Done;
    NDIS_STATUS      Status;
} WDI_COMMAND, *PWDI_COMMAND;

typedef enum _WDI_LINK
{
    WdiLinkDown = 0,
    WdiLinkConnecting,
    WdiLinkUp
} WDI_LINK;

typedef struct _WDI_ADAPTER
{
    PLOGICAL_ADAPTER                Handle;
    PNDIS6_ADAPTER_EXT              Ext;
    PWDI_DRIVER                     Driver;
    NDIS_HANDLE                     Maker;      /* the driver's own context */
    NDIS_WDI_INIT_PARAMETERS        InitParameters;

    /* Start and stop */
    KEVENT                          OpenEvent;
    NDIS_STATUS                     OpenStatus;
    KEVENT                          CloseEvent;
    BOOLEAN                         Opened;
    BOOLEAN                         Operating;
    BOOLEAN                         Dead;       /* the driver stopped answering */

    /* Commands, one after the other */
    KEVENT                          CommandLock;
    KSPIN_LOCK                      Lock;
    PWDI_COMMAND                    Command;
    LONG                            LastTransaction;

    /* The task that's running */
    ULONG                           TaskDone;       /* indication that ends it, 0 = none */
    ULONG                           TaskTransaction;
    KEVENT                          TaskEvent;
    PUCHAR                          TaskReply;      /* with its WDI_MESSAGE_HEADER */
    ULONG                           TaskReplyLength;

    /* Our own thread */
    PKTHREAD                        Thread;
    KEVENT                          WorkEvent;
    LIST_ENTRY                      WorkList;
    BOOLEAN                         Stopping;

    /* What the card is */
    UCHAR                           Mac[6];
    ULONG                           Mtu;
    ULONG                           MaxMulticast;
    USHORT                          Backfill;
    ULONG                           MaxTxRate;      /* kbit/s */
    ULONG                           MaxRxRate;
    BOOLEAN                         HardwareRadio;
    BOOLEAN                         SoftwareRadio;
    ULONG                           MaxPeers;
    WDI_TXRX_CAPABILITIES           DataCapabilities;
    WDI_PORT_ID                     Port;
    BOOLEAN                         PortCreated;

    /* What nwifi asked for */
    ULONG                           OperationMode;
    ULONG                           PacketFilter;
    DOT11_BSS_TYPE                  DesiredBssType;
    DOT11_SSID                      DesiredSsid;
    UCHAR                           DesiredBssid[6];
    DOT11_AUTH_ALGORITHM            Auth;
    DOT11_CIPHER_ALGORITHM          UnicastCipher;
    DOT11_CIPHER_ALGORITHM          MulticastCipher;
    BOOLEAN                         ExcludeUnencrypted;

    /* The connection */
    WDI_LINK                        Link;
    UCHAR                           Bssid[6];
    ULONG                           TxRate;         /* kbit/s */
    ULONG                           RxRate;
    ULONG                           LinkQuality;
    PUCHAR                          Association;    /* last ASSOCIATION_RESULT */
    ULONG                           AssociationLength;

    WDI_BSS                         Bss[WDI_MAX_BSS];

    /* Packets */
    TAL_TXRX_HANDLE                 Tal;
    BOOLEAN                         TalReady;
    BOOLEAN                         TalStarted;
    NDIS_WDI_DATA_API               DataApi;
    NDIS_MINIPORT_WDI_DATA_HANDLERS Data;
    ULONG                           MetaDataSize;
    TAL_TXRX_PARAMETERS             TalParameters;
    BOOLEAN                         Running;        /* not paused */
    BOOLEAN                         HoldReceives;   /* until nwifi knows it's connected */
    PNET_BUFFER_LIST                Held;
    PNET_BUFFER_LIST                HeldLast;
    ULONG                           HeldCount;

    NDIS_HANDLE                     NblPool;
    KSPIN_LOCK                      TxLock;
    KDPC                            TxDpc;
    LONG                            TxRequests;
    LIST_ENTRY                      FreeFrames;
    LIST_ENTRY                      FreeInjected;
    LIST_ENTRY                      Intake;
    LIST_ENTRY                      Done;
    ULONG                           ActiveFrames;   /* in all queues */
    LONG                            FramesOut;      /* not in a free list */
    ULONG                           Transfers;      /* frames the card is fetching */
    PWDI_QUEUE                      Current;        /* the queue the driver may take from */
    UCHAR                           CurrentPeer;
    UCHAR                           CurrentTid;
    KEVENT                          AbortEvent;
    WDI_FRAME                       Frames[WDI_FRAME_COUNT];
    WDI_PEER                        Peers[WDI_MAX_PEERS];

    ULONG64                         TxOk, TxBytes, TxErrors;
    ULONG64                         RxOk, RxBytes, RxErrors;
} WDI_ADAPTER, *PWDI_ADAPTER;

/* ---- 60wdi.c ---- */

FORCEINLINE PWDI_ADAPTER WdiFromHandle(NDIS_HANDLE Handle)
{
    PLOGICAL_ADAPTER Adapter = (PLOGICAL_ADAPTER)Handle;
    return NDIS6_EXT(Adapter)->WdiAdapter;
}

BOOLEAN WdiOidRequestComplete(_In_ PWDI_ADAPTER Wdi, _In_ PNDIS_OID_REQUEST Request, _In_ NDIS_STATUS Status);
BOOLEAN WdiStatusIndication(_In_ PWDI_ADAPTER Wdi, _In_ PNDIS_STATUS_INDICATION Indication);
BOOLEAN WdiWaitFor(_In_ PKEVENT Event, _In_ ULONG Milliseconds);

/* ---- 60wdi_data.c ---- */

NDIS_STATUS WdiDataInitialize(_In_ PWDI_ADAPTER Wdi);
NDIS_STATUS WdiDataStart(_In_ PWDI_ADAPTER Wdi);
VOID WdiDataStop(_In_ PWDI_ADAPTER Wdi);
VOID WdiDataUninitialize(_In_ PWDI_ADAPTER Wdi);
VOID WdiDataPause(_In_ PWDI_ADAPTER Wdi);
VOID WdiDataConnected(_In_ PWDI_ADAPTER Wdi, _In_ const UCHAR *Bssid, _In_ BOOLEAN Qos);
VOID WdiDataHold(_In_ PWDI_ADAPTER Wdi, _In_ BOOLEAN Hold);
VOID NTAPI WdiSendNetBufferLists(_In_ NDIS_HANDLE Context, _In_ PNET_BUFFER_LIST NetBufferLists, _In_ NDIS_PORT_NUMBER PortNumber, _In_ ULONG SendFlags);
VOID NTAPI WdiReturnNetBufferLists(_In_ NDIS_HANDLE Context, _In_ PNET_BUFFER_LIST NetBufferLists, _In_ ULONG ReturnFlags);

#endif /* _NDIS6_WDI_H_ */
