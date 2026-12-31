/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Makes a grafted Linux network driver look like an ordinary NT one (NDIS 5)
 */

#include <ndis.h>
#include <graft/host.h>
#ifdef GRAFT_KERNEL
#include "../core/message_irq.h"
#include <graft/guard.h>
#endif
#ifdef GRAFT_WIFI
#include "wifi_door.h"
#endif
#ifdef GRAFT_USB_NET
#include <graft/host_usb.h>
#endif

#define GLUE_TAG        'dGrG'
#define ETH_HEADER_LEN  14
#define RX_PACKETS      64      /* the frame is copied before the indication returns */

#ifndef GRAFT_DESCRIPTION
#define GRAFT_DESCRIPTION "Grafted Linux network driver"
#endif

typedef struct _ADAPTER
{
    NDIS_HANDLE Handle;
    void *Kpi;                  /* the Linux side's device, once its probe worked */

    ULONG IrqLevel, IrqVector;
    BOOLEAN IrqShared, IrqFound, IrqConnected;
    NDIS_INTERRUPT_MODE IrqMode;
    NDIS_MINIPORT_INTERRUPT Interrupt;
#ifdef GRAFT_KERNEL
    MESSAGE_IRQ Message;        /* used instead of all that when card and PawOS can */
#endif
#ifdef GRAFT_USB_NET
    void *Usb;                  /* no interrupts at all: usb/usb_glue.c moves everything */
#endif

    volatile BOOLEAN Ready;     /* MiniportInitialize is done */
    volatile BOOLEAN Gone;      /* MiniportHalt has begun */
    volatile LONG Inside;       /* calls from NDIS that are using the card now, see Enter */
    struct _ADAPTER *NextGone;
    ULONG Filter;
    UCHAR Multicast[64][6];
    ULONG MulticastCount;

    /* One packet to show received frames with */
    NDIS_SPIN_LOCK RxLock;
    NDIS_HANDLE RxPacketPool, RxBufferPool;

    /* Sent packets go back to NDIS from a DPC: it may hold its own lock while it sends */
    NDIS_SPIN_LOCK DoneLock;
    PNDIS_PACKET DoneHead, DoneTail;
    host_opaque DoneDpc;

    int Link, LinkShown;
    host_opaque LinkDpc;
} ADAPTER, *PADAPTER;

typedef struct _SEND_NOTE
{
    PNDIS_PACKET Next;
} SEND_NOTE;
#define NOTE(Packet) ((SEND_NOTE *)(Packet)->MiniportReservedEx)

static PADAPTER GoneAdapters; /* stopped, their memory is given back by Unload */
NDIS_HANDLE WrapperHandle; /* wifi_door.c needs it too */

/* ---- What the Linux side asks for ---- */

int host_pci_config(void *host, int offset, void *buffer, int size, int write)
{
    PADAPTER a = host;
    return write ? NdisWritePciSlotInformation(a->Handle, 0, offset, buffer, size)
                 : NdisReadPciSlotInformation(a->Handle, 0, offset, buffer, size);
}

#ifdef GRAFT_KERNEL
static BOOLEAN NTAPI MessageIsr(PKINTERRUPT Interrupt, PVOID Context)
{
    PADAPTER a = Context;
    UNREFERENCED_PARAMETER(Interrupt);
    return a->Kpi && kpi_irq(a->Kpi);
}
#endif

void host_net_early(void *host, void *kpi) { ((PADAPTER)host)->Kpi = kpi; }

int host_irq_connect(void *host)
{
    PADAPTER a = host;
    NDIS_STATUS s;

#ifdef GRAFT_KERNEL
    if (a->Message.At) return 0;
#endif
    if (!a->IrqFound || a->IrqConnected) return -1;
    a->IrqConnected = TRUE;
    s = NdisMRegisterInterrupt(&a->Interrupt, a->Handle, a->IrqVector, a->IrqLevel,
                               TRUE, a->IrqShared, a->IrqMode);
    if (s != NDIS_STATUS_SUCCESS)
    {
        DbgPrint("graft: no interrupt: 0x%x\n", s);
        a->IrqConnected = FALSE;
        return -1;
    }
    return 0;
}

void host_irq_disconnect(void *host)
{
    PADAPTER a = host;
#ifdef GRAFT_KERNEL
    if (a->Message.At) return; /* stays until FreeAdapter */
#endif
    if (!a->IrqConnected) return;
    NdisMDeregisterInterrupt(&a->Interrupt);
    a->IrqConnected = FALSE;
}

void host_net_receive(void *host, const void *frame, h_u32 length)
{
    PADAPTER a = host;
    PNDIS_PACKET packet;
    PNDIS_BUFFER buffer;
    NDIS_STATUS s;

    /* No filter means nobody has opened the card yet */
    if (!a->Ready || !a->Filter) return;

    NdisDprAcquireSpinLock(&a->RxLock);
    NdisDprAllocatePacket(&s, &packet, a->RxPacketPool);
    if (s == NDIS_STATUS_SUCCESS)
    {
        NdisAllocateBuffer(&s, &buffer, a->RxBufferPool, (PVOID)frame, length);
        if (s == NDIS_STATUS_SUCCESS)
        {
            NdisChainBufferAtFront(packet, buffer);
            NDIS_SET_PACKET_HEADER_SIZE(packet, ETH_HEADER_LEN);
            /* "Resources": copy it now, the buffer goes straight back to the card */
            NDIS_SET_PACKET_STATUS(packet, NDIS_STATUS_RESOURCES);
            NdisDprReleaseSpinLock(&a->RxLock);
            NdisMIndicateReceivePacket(a->Handle, &packet, 1);
            NdisDprAcquireSpinLock(&a->RxLock);
            NdisUnchainBufferAtFront(packet, &buffer);
            NdisFreeBuffer(buffer);
        }
        NdisDprFreePacket(packet);
    }
    NdisDprReleaseSpinLock(&a->RxLock);
}

static void LinkRun(void *arg)
{
    PADAPTER a = arg;
    int up = a->Link;

    if (!a->Ready || up == a->LinkShown) return;
    a->LinkShown = up;
    NdisMIndicateStatus(a->Handle, up ? NDIS_STATUS_MEDIA_CONNECT : NDIS_STATUS_MEDIA_DISCONNECT, NULL, 0);
    NdisMIndicateStatusComplete(a->Handle);
}

void host_net_link(void *host, int up)
{
    PADAPTER a = host;
    a->Link = up;
    host_dpc_queue(&a->LinkDpc);
}

/* PawOS may ask a card something, or send with it, while it stops and even after (tcpip did, a second later). So
 * these calls knock first, MiniportHalt waits for them, and what they look at stays in memory until the driver goes. */
static BOOLEAN Enter(PADAPTER a)
{
    InterlockedIncrement(&a->Inside);
    if (!a->Gone && a->Kpi) return TRUE;
    InterlockedDecrement(&a->Inside);
    return FALSE;
}

static void Leave(PADAPTER a)
{
    InterlockedDecrement(&a->Inside);
}

/* ---- Interrupts. The Linux handler runs right here, its poll function in a DPC. ---- */

static VOID NTAPI MiniportISR(PBOOLEAN Recognized, PBOOLEAN QueueDpc, NDIS_HANDLE Context)
{
    PADAPTER a = Context;
    *Recognized = a->Kpi && kpi_irq(a->Kpi);
    *QueueDpc = FALSE;
}

static VOID NTAPI MiniportHandleInterrupt(NDIS_HANDLE Context)
{
    UNREFERENCED_PARAMETER(Context);
}

/* ---- Sending ---- */

static void DoneRun(void *arg)
{
    PADAPTER a = arg;
    PNDIS_PACKET p;

    for (;;)
    {
        NdisDprAcquireSpinLock(&a->DoneLock);
        if ((p = a->DoneHead))
        {
            a->DoneHead = NOTE(p)->Next;
            if (!a->DoneHead) a->DoneTail = NULL;
        }
        NdisDprReleaseSpinLock(&a->DoneLock);
        if (!p) break;
        NdisMSendComplete(a->Handle, p, NDIS_GET_PACKET_STATUS(p));
    }
}

static void CopyPacket(void *ctx, void *to)
{
    PNDIS_BUFFER b;
    PUCHAR out = to;

    NdisQueryPacket((PNDIS_PACKET)ctx, NULL, NULL, &b, NULL);
    while (b)
    {
        PVOID va;
        UINT len;
        NdisQueryBufferSafe(b, &va, &len, NormalPagePriority);
        if (!va) break;
        NdisMoveMemory(out, va, len);
        out += len;
        NdisGetNextBuffer(b, &b);
    }
}

static VOID NTAPI MiniportSendPackets(NDIS_HANDLE Context, PPNDIS_PACKET Packets, UINT Count)
{
    PADAPTER a = Context;
    BOOLEAN here = Enter(a);
    UINT i;

    for (i = 0; i < Count; i++)
    {
        UINT length;
        int err;

        NdisQueryPacket(Packets[i], NULL, NULL, NULL, &length);
        err = here ? kpi_net_send(a->Kpi, length, CopyPacket, Packets[i]) : -1;
        NDIS_SET_PACKET_STATUS(Packets[i], err ? NDIS_STATUS_FAILURE : NDIS_STATUS_SUCCESS);
        NOTE(Packets[i])->Next = NULL;

        NdisAcquireSpinLock(&a->DoneLock);
        if (a->DoneTail) NOTE(a->DoneTail)->Next = Packets[i];
        else a->DoneHead = Packets[i];
        a->DoneTail = Packets[i];
        NdisReleaseSpinLock(&a->DoneLock);
    }
    host_dpc_queue(&a->DoneDpc);
    if (here) Leave(a);
}

static VOID NTAPI MiniportReturnPacket(NDIS_HANDLE Context, PNDIS_PACKET Packet)
{
    /* Never happens: every packet is indicated with NDIS_STATUS_RESOURCES */
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Packet);
}

/* ---- Questions and settings ---- */

static const NDIS_OID Oids[] =
{
    OID_GEN_SUPPORTED_LIST, OID_GEN_HARDWARE_STATUS, OID_GEN_MEDIA_SUPPORTED, OID_GEN_MEDIA_IN_USE,
    OID_GEN_MAXIMUM_LOOKAHEAD, OID_GEN_MAXIMUM_FRAME_SIZE, OID_GEN_LINK_SPEED,
    OID_GEN_TRANSMIT_BUFFER_SPACE, OID_GEN_RECEIVE_BUFFER_SPACE, OID_GEN_TRANSMIT_BLOCK_SIZE,
    OID_GEN_RECEIVE_BLOCK_SIZE, OID_GEN_VENDOR_ID, OID_GEN_VENDOR_DESCRIPTION,
    OID_GEN_VENDOR_DRIVER_VERSION, OID_GEN_CURRENT_PACKET_FILTER, OID_GEN_CURRENT_LOOKAHEAD,
    OID_GEN_DRIVER_VERSION, OID_GEN_MAXIMUM_TOTAL_SIZE, OID_GEN_MAC_OPTIONS,
    OID_GEN_MEDIA_CONNECT_STATUS, OID_GEN_MAXIMUM_SEND_PACKETS, OID_GEN_PHYSICAL_MEDIUM,
    OID_GEN_XMIT_OK, OID_GEN_RCV_OK, OID_GEN_XMIT_ERROR, OID_GEN_RCV_ERROR, OID_GEN_RCV_NO_BUFFER,
    OID_802_3_PERMANENT_ADDRESS, OID_802_3_CURRENT_ADDRESS, OID_802_3_MULTICAST_LIST,
    OID_802_3_MAXIMUM_LIST_SIZE
};

static NDIS_STATUS NTAPI MiniportQueryInformation(NDIS_HANDLE Context, NDIS_OID Oid, PVOID Buffer,
                                                  ULONG Length, PULONG Written, PULONG Needed)
{
    static const char Description[] = GRAFT_DESCRIPTION;
    PADAPTER a = Context;
    struct kpi_net_state st;
    const void *from;
    ULONG size = sizeof(ULONG), v = 0;
    ULONG64 v64;
    USHORT v16;

    *Written = *Needed = 0;
    if (!Enter(a)) return NDIS_STATUS_ADAPTER_NOT_READY;
    kpi_net_state(a->Kpi, &st);
    Leave(a);
    from = &v;

    switch (Oid)
    {
    case OID_GEN_SUPPORTED_LIST:         from = Oids; size = sizeof(Oids); break;
    case OID_GEN_HARDWARE_STATUS:        v = NdisHardwareStatusReady; break;
    case OID_GEN_MEDIA_SUPPORTED:
    case OID_GEN_MEDIA_IN_USE:           v = NdisMedium802_3; break;
    case OID_GEN_PHYSICAL_MEDIUM:        v = NdisPhysicalMediumUnspecified; break;
    case OID_GEN_MAXIMUM_LOOKAHEAD:
    case OID_GEN_CURRENT_LOOKAHEAD:
    case OID_GEN_MAXIMUM_FRAME_SIZE:     v = st.mtu; break;
    case OID_GEN_MAXIMUM_TOTAL_SIZE:
    case OID_GEN_TRANSMIT_BLOCK_SIZE:
    case OID_GEN_RECEIVE_BLOCK_SIZE:     v = st.mtu + ETH_HEADER_LEN; break;
    case OID_GEN_TRANSMIT_BUFFER_SPACE:
    case OID_GEN_RECEIVE_BUFFER_SPACE:   v = (st.mtu + ETH_HEADER_LEN) * 64; break;
    case OID_GEN_LINK_SPEED:             v = (st.speed_mbps ? st.speed_mbps : 10) * 10000; break;
    case OID_GEN_VENDOR_ID:              v = st.mac[0] << 16 | st.mac[1] << 8 | st.mac[2]; break;
    case OID_GEN_VENDOR_DESCRIPTION:     from = Description; size = sizeof(Description); break;
    case OID_GEN_VENDOR_DRIVER_VERSION:  v = 1; break;
    case OID_GEN_CURRENT_PACKET_FILTER:  v = a->Filter; break;
    case OID_GEN_DRIVER_VERSION:         v16 = 0x0500; from = &v16; size = sizeof(v16); break;
    case OID_GEN_MAC_OPTIONS:
        v = NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA | NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | NDIS_MAC_OPTION_NO_LOOPBACK;
        break;
    case OID_GEN_MEDIA_CONNECT_STATUS:   v = st.link ? NdisMediaStateConnected : NdisMediaStateDisconnected; break;
    case OID_GEN_MAXIMUM_SEND_PACKETS:   v = 16; break;
    case OID_802_3_PERMANENT_ADDRESS:
    case OID_802_3_CURRENT_ADDRESS:      from = st.mac; size = 6; break;
    case OID_802_3_MULTICAST_LIST:       from = a->Multicast; size = a->MulticastCount * 6; break;
    case OID_802_3_MAXIMUM_LIST_SIZE:    v = RTL_NUMBER_OF(a->Multicast); break;

    case OID_GEN_XMIT_OK:                v64 = st.tx_ok; goto Counter;
    case OID_GEN_RCV_OK:                 v64 = st.rx_ok; goto Counter;
    case OID_GEN_XMIT_ERROR:             v64 = st.tx_err; goto Counter;
    case OID_GEN_RCV_ERROR:              v64 = st.rx_err; goto Counter;
    case OID_GEN_RCV_NO_BUFFER:          v64 = st.rx_nobuf;
    Counter:
        /* Asked with 4 or with 8 bytes, both are fine */
        from = &v64;
        size = Length >= sizeof(v64) ? sizeof(v64) : sizeof(ULONG);
        break;

    default:
        return NDIS_STATUS_NOT_SUPPORTED;
    }

    *Needed = size;
    if (size > Length) return NDIS_STATUS_BUFFER_TOO_SHORT;
    NdisMoveMemory(Buffer, from, size);
    *Written = size;
    return NDIS_STATUS_SUCCESS;
}

static void ApplyFilter(PADAPTER a)
{
    int flags = 0;
    if (!Enter(a)) return;
    if (a->Filter & NDIS_PACKET_TYPE_PROMISCUOUS) flags |= KPI_RX_PROMISC;
    if (a->Filter & NDIS_PACKET_TYPE_ALL_MULTICAST) flags |= KPI_RX_ALLMULTI;
    kpi_net_rx_mode(a->Kpi, flags, (const h_u8 (*)[6])a->Multicast, a->MulticastCount);
    Leave(a);
}

static NDIS_STATUS NTAPI MiniportSetInformation(NDIS_HANDLE Context, NDIS_OID Oid, PVOID Buffer,
                                                ULONG Length, PULONG Read, PULONG Needed)
{
    PADAPTER a = Context;

    *Read = *Needed = 0;
    switch (Oid)
    {
    case OID_GEN_CURRENT_PACKET_FILTER:
    {
        ULONG filter;
        if (Length < sizeof(ULONG)) { *Needed = sizeof(ULONG); return NDIS_STATUS_INVALID_LENGTH; }
        NdisMoveMemory(&filter, Buffer, sizeof(ULONG));
        if (filter & ~(NDIS_PACKET_TYPE_DIRECTED | NDIS_PACKET_TYPE_MULTICAST | NDIS_PACKET_TYPE_ALL_MULTICAST |
                       NDIS_PACKET_TYPE_BROADCAST | NDIS_PACKET_TYPE_PROMISCUOUS))
            return NDIS_STATUS_NOT_SUPPORTED;
        a->Filter = filter;
        ApplyFilter(a);
        *Read = sizeof(ULONG);
        return NDIS_STATUS_SUCCESS;
    }
    case OID_802_3_MULTICAST_LIST:
        if (Length % 6) return NDIS_STATUS_INVALID_LENGTH;
        if (Length > sizeof(a->Multicast)) { *Needed = sizeof(a->Multicast); return NDIS_STATUS_MULTICAST_FULL; }
        NdisMoveMemory(a->Multicast, Buffer, Length);
        a->MulticastCount = Length / 6;
        ApplyFilter(a);
        *Read = Length;
        return NDIS_STATUS_SUCCESS;

    case OID_GEN_CURRENT_LOOKAHEAD:
        *Read = sizeof(ULONG);
        return NDIS_STATUS_SUCCESS;

    default:
        return NDIS_STATUS_NOT_SUPPORTED;
    }
}

/* ---- Start and stop ---- */

#if defined(GRAFT_KERNEL) && !defined(GRAFT_WIFI)
static BOOLEAN NTAPI LookAnyway(PVOID Context)
{
    PADAPTER a = Context;
    return a->Kpi && kpi_irq(a->Kpi);
}
#endif

static BOOLEAN NTAPI MiniportCheckForHang(NDIS_HANDLE Context)
{
    PADAPTER a = Context;
    if (!Enter(a)) return FALSE;
    kpi_net_check(a->Kpi);
#if defined(GRAFT_KERNEL) && !defined(GRAFT_WIFI)
    /* Cheap cards sometimes lose an interrupt, and then wait for ever. So every few seconds the driver looks by itself. */
    if (a->Message.At) KeSynchronizeExecution(a->Message.Interrupt, LookAnyway, a);
    else if (a->IrqConnected) NdisMSynchronizeWithInterrupt(&a->Interrupt, LookAnyway, a);
#endif
    Leave(a);
    return FALSE;
}

static NDIS_STATUS NTAPI MiniportReset(PBOOLEAN AddressingReset, NDIS_HANDLE Context)
{
    /* The Linux driver restarts its card by itself, see MiniportCheckForHang */
    UNREFERENCED_PARAMETER(Context);
    *AddressingReset = FALSE;
    return NDIS_STATUS_SUCCESS;
}

static void StopAdapter(PADAPTER a)
{
#ifdef GRAFT_KERNEL
    MessageIrqStop(&a->Message);
#endif
#ifdef GRAFT_USB_NET
    if (a->Usb) host_usb_close(a->Usb);
#endif
    host_dpc_flush();
    if (a->RxBufferPool) NdisFreeBufferPool(a->RxBufferPool);
    if (a->RxPacketPool) NdisFreePacketPool(a->RxPacketPool);
    NdisFreeSpinLock(&a->RxLock);
}

static void FreeAdapter(PADAPTER a)
{
    StopAdapter(a);
    NdisFreeSpinLock(&a->DoneLock);
    ExFreePoolWithTag(a, GLUE_TAG);
}

static VOID NTAPI MiniportHalt(NDIS_HANDLE Context)
{
    PADAPTER a = Context;
    void *kpi = a->Kpi;

    host_log("graft: stopping " GRAFT_DESCRIPTION "\n");
    a->Ready = FALSE;
#ifdef GRAFT_KERNEL
    NdisMDeregisterAdapterShutdownHandler(a->Handle);
#endif
#ifdef GRAFT_WIFI
    WifiDoorStop(a);
#endif
    a->Gone = TRUE;
    MemoryBarrier();
    while (a->Inside > 0) NdisMSleep(1000);
#ifdef GRAFT_USB_NET
    if (!host_usb_here(a->Usb)) kpi_net_unplugged(kpi);
#endif
    kpi_net_stop(kpi);
    a->Kpi = NULL;
    kpi_remove(kpi);
    StopAdapter(a);
    do a->NextGone = GoneAdapters;
    while (InterlockedCompareExchangePointer((PVOID *)&GoneAdapters, a, a->NextGone) != a->NextGone);
}

#ifndef GRAFT_USB_NET
/* Reads the card's own address registers and looks up how long each region is */
static NDIS_STATUS ReadResources(PADAPTER a, NDIS_HANDLE ConfigContext, struct kpi_pci_info *info)
{
    PNDIS_RESOURCE_LIST list;
    UINT size = 0, i;
    ULONG bars[KPI_BARS];
    NDIS_STATUS s;
    int b;

    NdisReadPciSlotInformation(a->Handle, 0, FIELD_OFFSET(PCI_COMMON_CONFIG, u.type0.BaseAddresses), bars, sizeof(bars));

    NdisMQueryAdapterResources(&s, ConfigContext, NULL, &size);
    if (!size) return NDIS_STATUS_FAILURE;
    list = ExAllocatePoolWithTag(NonPagedPool, size, GLUE_TAG);
    if (!list) return NDIS_STATUS_RESOURCES;
    NdisMQueryAdapterResources(&s, ConfigContext, list, &size);
    if (s != NDIS_STATUS_SUCCESS) goto Done;

    for (i = 0; i < list->Count; i++)
    {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = &list->PartialDescriptors[i];
        if (d->Type == CmResourceTypeInterrupt)
        {
            a->IrqLevel = d->u.Interrupt.Level;
            a->IrqVector = d->u.Interrupt.Vector;
            a->IrqShared = d->ShareDisposition == CmResourceShareShared;
            a->IrqMode = d->Flags & CM_RESOURCE_INTERRUPT_LATCHED ? NdisInterruptLatched : NdisInterruptLevelSensitive;
            a->IrqFound = TRUE;
            info->irq = a->IrqVector;
        }
        else if (d->Type == CmResourceTypePort || d->Type == CmResourceTypeMemory)
        {
            for (b = 0; b < KPI_BARS; b++)
            {
                ULONG64 at;
                int io = bars[b] & 1;
                if (!bars[b]) continue;
                at = io ? bars[b] & ~3u : bars[b] & ~15u;
                if (!io && (bars[b] & 6) == 4 && b + 1 < KPI_BARS) at |= (ULONG64)bars[b + 1] << 32;
                if (at == (ULONG64)d->u.Generic.Start.QuadPart && io == (d->Type == CmResourceTypePort))
                {
                    info->bar[b].start = at;
                    info->bar[b].length = d->u.Generic.Length;
                    info->bar[b].is_io = io;
                    break;
                }
                if (!io && (bars[b] & 6) == 4) b++;
            }
        }
    }
Done:
    ExFreePoolWithTag(list, GLUE_TAG);
    return s;
}
#endif

#ifdef GRAFT_KERNEL
static VOID NTAPI MiniportShutdown(NDIS_HANDLE Context);
#endif
static NDIS_STATUS NTAPI MiniportInitialize(PNDIS_STATUS OpenErrorStatus, PUINT Selected, PNDIS_MEDIUM Media,
                                            UINT MediaCount, NDIS_HANDLE Handle, NDIS_HANDLE ConfigContext)
{
    PADAPTER a;
#ifdef GRAFT_USB_NET
    PDEVICE_OBJECT Pdo, Fdo, Next;
    int Speed;
#else
    struct kpi_pci_info info;
    ULONG id[4];
#ifdef GRAFT_KERNEL
    PDEVICE_OBJECT Pdo;
#endif
#endif
    NDIS_STATUS s;
    UINT i;
    int err;

    UNREFERENCED_PARAMETER(OpenErrorStatus);
    for (i = 0; i < MediaCount && Media[i] != NdisMedium802_3; i++) ;
    if (i == MediaCount) return NDIS_STATUS_UNSUPPORTED_MEDIA;
    *Selected = i;

    a = ExAllocatePoolWithTag(NonPagedPool, sizeof(*a), GLUE_TAG);
    if (!a) return NDIS_STATUS_RESOURCES;
    RtlZeroMemory(a, sizeof(*a));
    a->Handle = Handle;
    NdisAllocateSpinLock(&a->RxLock);
    NdisAllocateSpinLock(&a->DoneLock);
    host_dpc_init(&a->DoneDpc, DoneRun, a);
    host_dpc_init(&a->LinkDpc, LinkRun, a);

#ifdef GRAFT_USB_NET
    NdisMSetAttributesEx(Handle, a, 0, NDIS_ATTRIBUTE_DESERIALIZE | NDIS_ATTRIBUTE_SURPRISE_REMOVE_OK, NdisInterfaceInternal);
#else
    NdisMSetAttributesEx(Handle, a, 0, NDIS_ATTRIBUTE_DESERIALIZE | NDIS_ATTRIBUTE_BUS_MASTER, NdisInterfacePci);
#endif

    NdisAllocatePacketPool(&s, &a->RxPacketPool, RX_PACKETS, PROTOCOL_RESERVED_SIZE_IN_PACKET);
    if (s == NDIS_STATUS_SUCCESS) NdisAllocateBufferPool(&s, &a->RxBufferPool, RX_PACKETS);
    if (s != NDIS_STATUS_SUCCESS) goto Fail;

#ifdef GRAFT_USB_NET
    s = NDIS_STATUS_FAILURE;
    NdisMGetDeviceProperty(Handle, &Pdo, &Fdo, &Next, NULL, NULL);
    a->Usb = host_usb_open(Fdo, Next, &Speed);
    if (!a->Usb) goto Fail;
    a->Kpi = kpi_net_probe_usb(a->Usb, Speed, a);
#else
    RtlZeroMemory(&info, sizeof(info));
    NdisReadPciSlotInformation(Handle, 0, 0, id, sizeof(id));
    info.vendor = (USHORT)id[0];
    info.device = (USHORT)(id[0] >> 16);
    info.class_rev = id[2];
    NdisReadPciSlotInformation(Handle, 0, FIELD_OFFSET(PCI_COMMON_CONFIG, u.type0.SubVendorID), id, sizeof(ULONG));
    info.subvendor = (USHORT)id[0];
    info.subdevice = (USHORT)(id[0] >> 16);
#ifdef GRAFT_KERNEL
    {
        /* Where on the bus: Linux's own files read and write the card's settings themselves */
        ULONG at, got;
        NdisMGetDeviceProperty(Handle, &Pdo, NULL, NULL, NULL, NULL);
        s = NDIS_STATUS_FAILURE;
        if (!NT_SUCCESS(IoGetDeviceProperty(Pdo, DevicePropertyBusNumber, sizeof(info.bus), &info.bus, &got)) ||
            !NT_SUCCESS(IoGetDeviceProperty(Pdo, DevicePropertyAddress, sizeof(at), &at, &got))) goto Fail;
        info.devfn = (at >> 16 & 31) << 3 | (at & 7);
    }
#endif
    s = ReadResources(a, ConfigContext, &info);
    if (s != NDIS_STATUS_SUCCESS) goto Fail;
#ifdef GRAFT_KERNEL
    if (MessageIrqStart(&a->Message, Pdo, info.bus, info.devfn, MessageIsr, a))
    {
        info.msi = 1;
        if (!info.irq) info.irq = 200;
    }
#endif

    s = NDIS_STATUS_FAILURE;
#ifdef GRAFT_SELFTEST
    /* Start and stop the Linux driver over and over, before NDIS gets to see the card */
    for (i = 1; i <= 10; i++)
    {
        void *kpi = a->Kpi = kpi_probe(&info, a);
        if (!kpi) goto Fail;
        err = kpi_net_open(kpi);
        host_msleep(300);
        if (i == 1 && !err) kpi_net_selftest(kpi);
        kpi_net_stop(kpi);
        if (!err) err = kpi_net_open(kpi);
        kpi_net_stop(kpi);
        a->Kpi = NULL;
        kpi_remove(kpi);
        if (err) goto Fail;
    }
    host_log("graft: started and stopped 20 times\n");
#endif
    a->Kpi = kpi_probe(&info, a);
#endif
    if (!a->Kpi) goto Fail;
    err = kpi_net_open(a->Kpi);
    if (err)
    {
        void *kpi = a->Kpi;
        DbgPrint("graft: the Linux driver couldn't start the card: %d\n", err);
        a->Kpi = NULL;
        kpi_remove(kpi);
        goto Fail;
    }

    a->LinkShown = a->Link;
    a->Ready = TRUE;
#ifdef GRAFT_KERNEL
    NdisMRegisterAdapterShutdownHandler(Handle, a, MiniportShutdown);
#endif
#ifdef GRAFT_WIFI
    WifiDoorStart(a, a->Kpi);
#endif
    host_log("graft: " GRAFT_DESCRIPTION " is running\n");
    return NDIS_STATUS_SUCCESS;

Fail:
    FreeAdapter(a);
    return s;
}

static VOID NTAPI Unload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
#ifdef GRAFT_USB_NET
    kpi_usb_end();
#endif
    host_dpc_flush();
    while (GoneAdapters)
    {
        PADAPTER a = GoneAdapters;
        GoneAdapters = a->NextGone;
        NdisFreeSpinLock(&a->DoneLock);
        ExFreePoolWithTag(a, GLUE_TAG);
    }
    kpi_exit();
#ifdef GRAFT_KERNEL
    host_guard_close();
    host_threads_wait();
    host_log_close();
#endif
}

#ifdef GRAFT_CAREFUL
#define NEVER_MET_A_CHIP 1
#else
#define NEVER_MET_A_CHIP 0
#endif
#ifdef GRAFT_KERNEL
static VOID NTAPI MiniportShutdown(NDIS_HANDLE Context)
{
    UNREFERENCED_PARAMETER(Context);
    host_guard_shutdown();
}
static NDIS_STATUS NTAPI GuardedInitialize(PNDIS_STATUS OpenErrorStatus, PUINT Selected, PNDIS_MEDIUM Media,
                                           UINT MediaCount, NDIS_HANDLE Handle, NDIS_HANDLE ConfigContext)
{
    NDIS_STATUS s;
    host_guard_busy(1);
    s = MiniportInitialize(OpenErrorStatus, Selected, Media, MediaCount, Handle, ConfigContext);
    host_guard_busy(0);
    return s;
}
#endif

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    NDIS_MINIPORT_CHARACTERISTICS c;
    NDIS_STATUS s;

#ifdef GRAFT_KERNEL
    if (!host_guard_open(RegistryPath, NEVER_MET_A_CHIP)) return STATUS_UNSUCCESSFUL;
#endif
    NdisMInitializeWrapper(&WrapperHandle, DriverObject, RegistryPath, NULL);
    if (!WrapperHandle)
    {
#ifdef GRAFT_KERNEL
        host_guard_close();
#endif
        return STATUS_UNSUCCESSFUL;
    }

#ifdef GRAFT_KERNEL
    {
#ifndef GRAFT_OPTIONS
#define GRAFT_OPTIONS ""
#endif
        char options[256] = GRAFT_OPTIONS;
        const ULONG ours = sizeof(GRAFT_OPTIONS) - 1;
        host_log_open(RegistryPath);
        if (!host_registry_text(RegistryPath, L"Options", options + ours, sizeof(options) - ours)) options[ours] = 0;
        kpi_options(options);
    }
#endif
    if (kpi_init())
    {
#ifdef GRAFT_KERNEL
        host_guard_close();
#endif
        NdisTerminateWrapper(WrapperHandle, NULL);
        return STATUS_UNSUCCESSFUL;
    }

    RtlZeroMemory(&c, sizeof(c));
    c.MajorNdisVersion = 5;
    c.MinorNdisVersion = 0;
#ifdef GRAFT_KERNEL
    c.InitializeHandler = GuardedInitialize;
#else
    c.InitializeHandler = MiniportInitialize;
#endif
    c.HaltHandler = MiniportHalt;
    c.ISRHandler = MiniportISR;
    c.HandleInterruptHandler = MiniportHandleInterrupt;
    c.CheckForHangHandler = MiniportCheckForHang;
    c.ResetHandler = MiniportReset;
    c.QueryInformationHandler = MiniportQueryInformation;
    c.SetInformationHandler = MiniportSetInformation;
    c.SendPacketsHandler = MiniportSendPackets;
    c.ReturnPacketHandler = MiniportReturnPacket;

    s = NdisMRegisterMiniport(WrapperHandle, &c, sizeof(c));
    if (s != NDIS_STATUS_SUCCESS)
    {
        kpi_exit();
#ifdef GRAFT_KERNEL
        host_guard_close();
#endif
        NdisTerminateWrapper(WrapperHandle, NULL);
        return STATUS_UNSUCCESSFUL;
    }
    NdisMRegisterUnloadHandler(WrapperHandle, Unload);
    return STATUS_SUCCESS;
}
