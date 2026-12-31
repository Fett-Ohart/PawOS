/*
 * PROJECT:     PawOS NDIS library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WDI: registration, start and stop, commands, the connection
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * nwifi.sys sees a Native 802.11 card and sends OID_DOT11_* requests. Those
 * that need the card go to a thread of ours, one after the other, and that
 * one speaks with the driver: a command is an OID request whose buffer holds
 * a WDI message, and long work ("tasks") ends with an indication.
 */

#include "ndis6_wdi.h"
#include <ntimage.h>

NTSYSAPI PVOID NTAPI RtlImageDirectoryEntryToData(PVOID BaseAddress, BOOLEAN MappedAsImage, USHORT Directory, PULONG Size);
#ifdef _WIN64
NTSYSAPI PVOID NTAPI RtlPcToFileHeader(PVOID PcValue, PVOID *BaseOfImage);
#endif

extern NDIS_STATUS
Ndis6RegisterMiniportDriverBlock(
    _In_     PDRIVER_OBJECT                          DriverObject,
    _In_opt_ PUNICODE_STRING                         RegistryPath,
    _In_opt_ NDIS_HANDLE                             MiniportDriverContext,
    _In_     PNDIS_MINIPORT_DRIVER_CHARACTERISTICS   MiniportDriverCharacteristics,
    _In_     BOOLEAN                                 HookDriverObject,
    _Out_    PNDIS6_DRIVER_BLOCK                    *DriverBlock);

typedef enum _WDI_WORK_KIND
{
    WdiWorkRequest,         /* from nwifi */
    WdiWorkIndication       /* from the driver */
} WDI_WORK_KIND;

typedef struct _WDI_WORK
{
    LIST_ENTRY        Link;
    WDI_WORK_KIND     Kind;
    PNDIS_OID_REQUEST Request;
    ULONG             Code;
    ULONG             Length;
    UCHAR             Data[1];
} WDI_WORK, *PWDI_WORK;

static const UCHAR WdiBroadcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

BOOLEAN
WdiWaitFor(
    _In_ PKEVENT Event,
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Timeout;

    Timeout.QuadPart = -10000LL * Milliseconds;
    return KeWaitForSingleObject(Event, Executive, KernelMode, FALSE, &Timeout) == STATUS_SUCCESS;
}

static PVOID WdiAllocate(ULONG Size)
{
    PVOID p = ExAllocatePoolWithTag(NonPagedPool, Size, NDIS6_WDI_TAG);

    if (p != NULL)
        RtlZeroMemory(p, Size);
    return p;
}

static VOID WdiFree(PVOID p)
{
    if (p != NULL)
        ExFreePoolWithTag(p, NDIS6_WDI_TAG);
}

/* ==== Commands =========================================================== */

/* The driver has finished one of our requests. FALSE: it isn't ours. */
BOOLEAN
WdiOidRequestComplete(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PNDIS_OID_REQUEST Request,
    _In_ NDIS_STATUS Status)
{
    BOOLEAN Ours = FALSE;
    KIRQL Irql;

    KeAcquireSpinLock(&Wdi->Lock, &Irql);
    if (Wdi->Command != NULL && &Wdi->Command->Request == Request)
    {
        Ours = TRUE;
        Wdi->Command->Status = Status;
        KeSetEvent(&Wdi->Command->Done, IO_NO_INCREMENT, FALSE);
    }
    KeReleaseSpinLock(&Wdi->Lock, Irql);
    return Ours;
}

/* One message to the driver and its answer in the same buffer. CommandLock
 * held. If the driver never answers, the request stays allocated: it may
 * still write into it. */
static
NDIS_STATUS
WdiExchange(
    _In_ PWDI_ADAPTER Wdi,
    _In_ ULONG Id,
    _Inout_ PUCHAR *Buffer,
    _In_ ULONG InLength,
    _In_ ULONG Size,
    _Out_ PULONG OutLength,
    _Out_ PULONG Needed)
{
    PWDI_COMMAND Command;
    NDIS_STATUS Status;
    KIRQL Irql;

    *OutLength = 0;
    *Needed = 0;

    Command = WdiAllocate(sizeof(*Command));
    if (Command == NULL)
        return NDIS_STATUS_RESOURCES;

    KeInitializeEvent(&Command->Done, NotificationEvent, FALSE);
    Command->Status = NDIS_STATUS_PENDING;
    Command->Request.Header.Type = NDIS_OBJECT_TYPE_OID_REQUEST;
    Command->Request.Header.Revision = NDIS_OID_REQUEST_REVISION_1;
    Command->Request.Header.Size = sizeof(NDIS_OID_REQUEST);
    Command->Request.RequestType = NdisRequestMethod;
    Command->Request.PortNumber = NDIS_DEFAULT_PORT_NUMBER;
    Command->Request.Timeout = WDI_TIMEOUT_COMMAND / 1000;
    Command->Request.RequestId = Command;
    Command->Request.RequestHandle = Wdi->Handle;
    Command->Request.DATA.METHOD_INFORMATION.Oid = WDI_DEFINE_OID(Id);
    Command->Request.DATA.METHOD_INFORMATION.InformationBuffer = *Buffer;
    Command->Request.DATA.METHOD_INFORMATION.InputBufferLength = InLength;
    Command->Request.DATA.METHOD_INFORMATION.OutputBufferLength = Size;

    KeAcquireSpinLock(&Wdi->Lock, &Irql);
    Wdi->Command = Command;
    KeReleaseSpinLock(&Wdi->Lock, Irql);

    Status = Wdi->Driver->Maker.OidRequestHandler(Wdi->Maker, &Command->Request);
    if (Status == NDIS_STATUS_PENDING)
    {
        if (!WdiWaitFor(&Command->Done, WDI_TIMEOUT_COMMAND))
        {
            KeAcquireSpinLock(&Wdi->Lock, &Irql);
            Wdi->Command = NULL;
            Status = Command->Status;
            KeReleaseSpinLock(&Wdi->Lock, Irql);
            if (Status == NDIS_STATUS_PENDING)
            {
                DbgPrint("WDI: the driver doesn't answer command %lu\n", Id);
                Wdi->Dead = TRUE;
                *Buffer = NULL;
                return NDIS_STATUS_REQUEST_ABORTED;
            }
        }
        Status = Command->Status;
    }

    KeAcquireSpinLock(&Wdi->Lock, &Irql);
    Wdi->Command = NULL;
    KeReleaseSpinLock(&Wdi->Lock, Irql);

    *OutLength = min(Command->Request.DATA.METHOD_INFORMATION.BytesWritten, Size);
    *Needed = Command->Request.DATA.METHOD_INFORMATION.BytesNeeded;
    WdiFree(Command);

    if (Status == NDIS_STATUS_SUCCESS && *OutLength >= sizeof(WDI_MESSAGE_HEADER))
        Status = ((PWDI_MESSAGE_HEADER)*Buffer)->Status;
    return Status;
}

/* Sends what's in the writer, and frees it. Reply and ReplyLength: the list
 * the driver answered with; free Block afterwards. */
static
NDIS_STATUS
WdiSendCommand(
    _In_ PWDI_ADAPTER Wdi,
    _In_ WDI_PORT_ID Port,
    _In_ ULONG Id,
    _In_ ULONG Transaction,
    _Inout_opt_ PWDI_WRITER Writer,
    _In_ ULONG ReplyRoom,
    _Out_opt_ PUCHAR *Block,
    _Out_opt_ const UCHAR **Reply,
    _Out_opt_ PULONG ReplyLength)
{
    ULONG InLength = (Writer != NULL) ? Writer->Length : sizeof(WDI_MESSAGE_HEADER);
    ULONG Size = max(InLength, sizeof(WDI_MESSAGE_HEADER) + ReplyRoom);
    ULONG OutLength = 0, Needed = 0, Try;
    PWDI_MESSAGE_HEADER Header;
    PUCHAR Buffer = NULL;
    NDIS_STATUS Status = NDIS_STATUS_RESOURCES;

    if (Block != NULL)
    {
        *Block = NULL;
        *Reply = NULL;
        *ReplyLength = 0;
    }
    if (Writer != NULL && Writer->Failed)
    {
        WdiWriterFree(Writer);
        return NDIS_STATUS_RESOURCES;
    }
    if (Wdi->Dead)
    {
        if (Writer != NULL)
            WdiWriterFree(Writer);
        return NDIS_STATUS_ADAPTER_NOT_READY;
    }

    KeWaitForSingleObject(&Wdi->CommandLock, Executive, KernelMode, FALSE, NULL);
    for (Try = 0; Try < 3; Try++)
    {
        Buffer = WdiAllocate(Size);
        if (Buffer == NULL)
        {
            Status = NDIS_STATUS_RESOURCES;
            break;
        }
        if (Writer != NULL)
            RtlCopyMemory(Buffer, Writer->Buffer, InLength);
        Header = (PWDI_MESSAGE_HEADER)Buffer;
        Header->PortId = Port;
        Header->TransactionId = Transaction;

        Status = WdiExchange(Wdi, Id, &Buffer, InLength, Size, &OutLength, &Needed);
        if ((Status == NDIS_STATUS_BUFFER_TOO_SHORT || Status == NDIS_STATUS_INVALID_LENGTH) && Needed > Size)
        {
            WdiFree(Buffer);
            Buffer = NULL;
            Size = Needed;
            continue;
        }
        break;
    }
    KeSetEvent(&Wdi->CommandLock, IO_NO_INCREMENT, FALSE);
    if (Writer != NULL)
        WdiWriterFree(Writer);

    WDI_TRACE("WDI: command %lu -> 0x%08lx, %lu bytes\n", Id, (ULONG)Status, OutLength);
    if (Status != NDIS_STATUS_SUCCESS)
        DbgPrint("WDI: command %lu failed: 0x%08lx\n", Id, (ULONG)Status);

    if (Block != NULL && Status == NDIS_STATUS_SUCCESS && OutLength >= sizeof(WDI_MESSAGE_HEADER))
    {
        *Block = Buffer;
        *Reply = Buffer + sizeof(WDI_MESSAGE_HEADER);
        *ReplyLength = OutLength - sizeof(WDI_MESSAGE_HEADER);
        return Status;
    }
    WdiFree(Buffer);
    return Status;
}

static ULONG WdiNewTransaction(PWDI_ADAPTER Wdi)
{
    ULONG Transaction;

    do
        Transaction = (ULONG)InterlockedIncrement(&Wdi->LastTransaction);
    while (Transaction == WDI_TRANSACTION_ID_UNSOLICIT);
    return Transaction;
}

/* A property: done when the command is */
static
NDIS_STATUS
WdiProperty(
    _In_ PWDI_ADAPTER Wdi,
    _In_ WDI_PORT_ID Port,
    _In_ ULONG Id,
    _Inout_opt_ PWDI_WRITER Writer)
{
    return WdiSendCommand(Wdi, Port, Id, WdiNewTransaction(Wdi), Writer, 0, NULL, NULL, NULL);
}

/* A task: the command starts it, the indication DoneId ends it. Its status is
 * in the indication's header. Block as in WdiSendCommand. */
static
NDIS_STATUS
WdiTask(
    _In_ PWDI_ADAPTER Wdi,
    _In_ WDI_PORT_ID Port,
    _In_ ULONG Id,
    _In_ ULONG DoneId,
    _Inout_opt_ PWDI_WRITER Writer,
    _In_ ULONG Timeout,
    _Out_opt_ PUCHAR *Block,
    _Out_opt_ const UCHAR **Reply,
    _Out_opt_ PULONG ReplyLength)
{
    NDIS_STATUS Status;
    PUCHAR Answer;
    ULONG AnswerLength;
    BOOLEAN Ended;
    KIRQL Irql;

    if (Block != NULL)
    {
        *Block = NULL;
        *Reply = NULL;
        *ReplyLength = 0;
    }

    KeClearEvent(&Wdi->TaskEvent);
    KeAcquireSpinLock(&Wdi->Lock, &Irql);
    Wdi->TaskReply = NULL;
    Wdi->TaskReplyLength = 0;
    Wdi->TaskTransaction = WdiNewTransaction(Wdi);
    Wdi->TaskDone = DoneId;
    KeReleaseSpinLock(&Wdi->Lock, Irql);

    Status = WdiSendCommand(Wdi, Port, Id, Wdi->TaskTransaction, Writer, 0, NULL, NULL, NULL);

    /* The indication may come before the command returns */
    Ended = FALSE;
    if (Status == NDIS_STATUS_SUCCESS)
        Ended = WdiWaitFor(&Wdi->TaskEvent, Timeout);

    KeAcquireSpinLock(&Wdi->Lock, &Irql);
    Wdi->TaskDone = 0;
    Answer = Wdi->TaskReply;
    AnswerLength = Wdi->TaskReplyLength;
    Wdi->TaskReply = NULL;
    KeReleaseSpinLock(&Wdi->Lock, Irql);

    if (Status != NDIS_STATUS_SUCCESS)
    {
        WdiFree(Answer);
        return Status;
    }
    if (Answer == NULL)
    {
        DbgPrint("WDI: task %lu %s\n", Id, Ended ? "ended without an answer" : "doesn't end");
        return Ended ? NDIS_STATUS_RESOURCES : NDIS_STATUS_REQUEST_ABORTED;
    }

    Status = ((PWDI_MESSAGE_HEADER)Answer)->Status;
    if (Status != NDIS_STATUS_SUCCESS)
        DbgPrint("WDI: task %lu failed: 0x%08lx\n", Id, (ULONG)Status);
    if (Block != NULL)
    {
        *Block = Answer;
        *Reply = Answer + sizeof(WDI_MESSAGE_HEADER);
        *ReplyLength = AnswerLength - sizeof(WDI_MESSAGE_HEADER);
    }
    else
    {
        WdiFree(Answer);
    }
    return Status;
}

/* ==== Networks that were heard =========================================== */

static VOID WdiForgetBss(PWDI_BSS Bss)
{
    WdiFree(Bss->Beacon);
    WdiFree(Bss->Probe);
    WdiFree(Bss->Context);
    RtlZeroMemory(Bss, sizeof(*Bss));
}

static
VOID
WdiKeepCopy(
    _Inout_ PUCHAR *Place,
    _Inout_ PULONG PlaceLength,
    _In_ PWDI_TLV Tlv)
{
    PUCHAR Copy;

    if (Tlv->Length == 0)
        return;
    Copy = WdiAllocate(Tlv->Length);
    if (Copy == NULL)
        return;
    RtlCopyMemory(Copy, Tlv->Data, Tlv->Length);
    WdiFree(*Place);
    *Place = Copy;
    *PlaceLength = Tlv->Length;
}

static
VOID
WdiRememberBss(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PWDI_TLV Entry)
{
    WDI_TLV Tlv;
    PWDI_BSS Bss = NULL;
    ULONG i;
    KIRQL Irql;
    UCHAR Bssid[6];

    if (!WdiFindTlv(Entry->Data, Entry->Length, WDI_TLV_BSSID, &Tlv) || Tlv.Length < 6)
        return;
    RtlCopyMemory(Bssid, Tlv.Data, 6);

    KeAcquireSpinLock(&Wdi->Lock, &Irql);
    for (i = 0; i < WDI_MAX_BSS; i++)
    {
        if (Wdi->Bss[i].Valid && RtlEqualMemory(Wdi->Bss[i].Bssid, Bssid, 6))
        {
            Bss = &Wdi->Bss[i];
            break;
        }
    }
    if (Bss == NULL)
    {
        /* A free place, or the one that was silent the longest */
        Bss = &Wdi->Bss[0];
        for (i = 0; i < WDI_MAX_BSS && Bss->Valid; i++)
        {
            if (!Wdi->Bss[i].Valid || Wdi->Bss[i].HostTime < Bss->HostTime)
                Bss = &Wdi->Bss[i];
        }
        WdiForgetBss(Bss);
        RtlCopyMemory(Bss->Bssid, Bssid, 6);
        Bss->Valid = TRUE;
    }

    Bss->HostTime = KeQueryInterruptTime();
    if (WdiFindTlv(Entry->Data, Entry->Length, WDI_TLV_PROBE_RESPONSE_FRAME, &Tlv))
        WdiKeepCopy(&Bss->Probe, &Bss->ProbeLength, &Tlv);
    if (WdiFindTlv(Entry->Data, Entry->Length, WDI_TLV_BEACON_FRAME, &Tlv))
        WdiKeepCopy(&Bss->Beacon, &Bss->BeaconLength, &Tlv);
    if (WdiFindTlv(Entry->Data, Entry->Length, WDI_TLV_BSS_ENTRY_DEVICE_CONTEXT, &Tlv))
        WdiKeepCopy(&Bss->Context, &Bss->ContextLength, &Tlv);
    if (WdiFindTlv(Entry->Data, Entry->Length, WDI_TLV_BSS_ENTRY_SIGNAL_INFO, &Tlv) && Tlv.Length >= 8)
    {
        Bss->Rssi = (LONG)WdiU32(Tlv.Data);
        Bss->Quality = WdiU32(Tlv.Data + 4);
    }
    if (WdiFindTlv(Entry->Data, Entry->Length, WDI_TLV_BSS_ENTRY_CHANNEL_INFO, &Tlv) && Tlv.Length >= 8)
    {
        Bss->Channel = WdiU32(Tlv.Data);
        Bss->Band = WdiU32(Tlv.Data + 4);
    }
    KeReleaseSpinLock(&Wdi->Lock, Irql);
}

static VOID WdiRememberList(PWDI_ADAPTER Wdi, const UCHAR *Data, ULONG Length)
{
    WDI_READER Reader;
    WDI_TLV Tlv;

    WdiReaderInit(&Reader, Data, Length);
    while (WdiNextTlv(&Reader, &Tlv))
    {
        if (Tlv.Type == WDI_TLV_BSS_ENTRY)
            WdiRememberBss(Wdi, &Tlv);
    }
}

/* In MHz */
static ULONG WdiFrequency(ULONG Band, ULONG Channel)
{
    if (Band == 2 || (Band != 1 && Channel > 14))
        return 5000 + 5 * Channel;
    return (Channel == 14) ? 2484 : 2407 + 5 * Channel;
}

/* A beacon and a probe response begin alike: time (8), interval (2),
 * capabilities (2), then the elements */
#define BEACON_FIXED 12

static const UCHAR *WdiBssFrame(PWDI_BSS Bss, PULONG Length)
{
    if (Bss->Probe != NULL && Bss->ProbeLength >= BEACON_FIXED)
    {
        *Length = Bss->ProbeLength;
        return Bss->Probe;
    }
    if (Bss->Beacon != NULL && Bss->BeaconLength >= BEACON_FIXED)
    {
        *Length = Bss->BeaconLength;
        return Bss->Beacon;
    }
    *Length = 0;
    return NULL;
}

static
BOOLEAN
WdiBssHasSsid(
    _In_ PWDI_BSS Bss,
    _In_ PDOT11_SSID Ssid)
{
    ULONG Length, Offset;
    const UCHAR *Frame = WdiBssFrame(Bss, &Length);

    if (Frame == NULL)
        return FALSE;
    for (Offset = BEACON_FIXED; Offset + 2 <= Length; Offset += 2 + Frame[Offset + 1])
    {
        if (Offset + 2 + Frame[Offset + 1] > Length)
            break;
        if (Frame[Offset] == 0)
            return Frame[Offset + 1] == Ssid->uSSIDLength &&
                   RtlEqualMemory(&Frame[Offset + 2], Ssid->ucSSID, Ssid->uSSIDLength);
    }
    return FALSE;
}

/* OID_DOT11_ENUM_BSS_LIST. The strongest first, in case there isn't room. */
static
NDIS_STATUS
WdiGiveBssList(
    _In_ PWDI_ADAPTER Wdi,
    _Out_ PVOID Buffer,
    _In_ ULONG BufferLength,
    _Out_ PULONG Written,
    _Out_ PULONG Needed)
{
    PDOT11_BYTE_ARRAY Array = Buffer;
    ULONG Offset = FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer);
    ULONG Total = 0, Used = 0;
    BOOLEAN Given[WDI_MAX_BSS];
    KIRQL Irql;

    if (BufferLength < sizeof(DOT11_BYTE_ARRAY))
    {
        *Needed = sizeof(DOT11_BYTE_ARRAY);
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }

    RtlZeroMemory(Given, sizeof(Given));
    KeAcquireSpinLock(&Wdi->Lock, &Irql);
    for (;;)
    {
        PWDI_BSS Best = NULL;
        DOT11_BSS_ENTRY Entry;
        const UCHAR *Frame;
        ULONG i, Length, Size;

        for (i = 0; i < WDI_MAX_BSS; i++)
        {
            if (Wdi->Bss[i].Valid && !Given[i] && (Best == NULL || Wdi->Bss[i].Rssi > Best->Rssi))
                Best = &Wdi->Bss[i];
        }
        if (Best == NULL)
            break;
        Given[Best - Wdi->Bss] = TRUE;

        Frame = WdiBssFrame(Best, &Length);
        if (Frame == NULL)
            continue;
        Size = FIELD_OFFSET(DOT11_BSS_ENTRY, ucBuffer) + Length - BEACON_FIXED;
        Total += Size;
        if (Offset + Used + Size > BufferLength)
            continue;

        RtlZeroMemory(&Entry, sizeof(Entry));
        Entry.PhySpecificInfo.uChCenterFrequency = WdiFrequency(Best->Band, Best->Channel) * 1000;
        RtlCopyMemory(Entry.dot11BSSID, Best->Bssid, 6);
        Entry.dot11BSSType = dot11_BSS_type_infrastructure;
        Entry.lRSSI = Best->Rssi;
        Entry.uLinkQuality = Best->Quality;
        Entry.bInRegDomain = TRUE;
        Entry.usBeaconPeriod = WdiU16(Frame + 8);
        RtlCopyMemory(&Entry.ullTimestamp, Frame, 8);
        Entry.ullHostTimestamp = Best->HostTime;
        Entry.usCapabilityInformation = WdiU16(Frame + 10);
        Entry.uBufferLength = Length - BEACON_FIXED;
        RtlCopyMemory(Array->ucBuffer + Used, &Entry, FIELD_OFFSET(DOT11_BSS_ENTRY, ucBuffer));
        RtlCopyMemory(Array->ucBuffer + Used + FIELD_OFFSET(DOT11_BSS_ENTRY, ucBuffer), Frame + BEACON_FIXED, Length - BEACON_FIXED);
        Used += Size;
    }
    KeReleaseSpinLock(&Wdi->Lock, Irql);

    Array->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Array->Header.Revision = DOT11_BSS_ENTRY_BYTE_ARRAY_REVISION_1;
    Array->Header.Size = sizeof(DOT11_BYTE_ARRAY);
    Array->uNumOfBytes = Used;
    Array->uTotalNumOfBytes = Total;
    *Written = Offset + Used;
    *Needed = Offset + Total;
    return NDIS_STATUS_SUCCESS;
}

/* ==== What nwifi hears from us =========================================== */

static
VOID
WdiTellStatus(
    _In_ PWDI_ADAPTER Wdi,
    _In_ NDIS_STATUS Code,
    _In_ PVOID Data,
    _In_ ULONG Length)
{
    NDIS_STATUS_INDICATION Indication;

    RtlZeroMemory(&Indication, sizeof(Indication));
    Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    Indication.Header.Size = sizeof(NDIS_STATUS_INDICATION);
    Indication.SourceHandle = (NDIS_HANDLE)Wdi->Handle;
    Indication.StatusCode = Code;
    Indication.StatusBuffer = Data;
    Indication.StatusBufferSize = Length;
    NdisMIndicateStatusEx((NDIS_HANDLE)Wdi->Handle, &Indication);
}

static VOID WdiTellLink(PWDI_ADAPTER Wdi)
{
    NDIS_LINK_STATE State;
    BOOLEAN Up = (Wdi->Link == WdiLinkUp);

    RtlZeroMemory(&State, sizeof(State));
    State.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    State.Header.Revision = NDIS_LINK_STATE_REVISION_1;
    State.Header.Size = sizeof(State);
    State.MediaConnectState = Up ? MediaConnectStateConnected : MediaConnectStateDisconnected;
    State.MediaDuplexState = MediaDuplexStateFull;
    State.XmitLinkSpeed = Up && Wdi->TxRate != 0 ? Wdi->TxRate * 1000ULL : NDIS_LINK_SPEED_UNKNOWN;
    State.RcvLinkSpeed = Up && Wdi->RxRate != 0 ? Wdi->RxRate * 1000ULL : NDIS_LINK_SPEED_UNKNOWN;
    State.PauseFunctions = NdisPauseFunctionsUnsupported;
    WdiTellStatus(Wdi, NDIS_STATUS_LINK_STATE, &State, sizeof(State));
}

static VOID WdiTellScanDone(PWDI_ADAPTER Wdi, NDIS_STATUS Status)
{
    DOT11_STATUS_INDICATION Confirm;

    RtlZeroMemory(&Confirm, sizeof(Confirm));
    Confirm.uStatusType = DOT11_STATUS_SCAN_CONFIRM;
    Confirm.ndisStatus = Status;
    WdiTellStatus(Wdi, NDIS_STATUS_DOT11_SCAN_CONFIRM, &Confirm, sizeof(Confirm));
}

static VOID WdiTellConnectDone(PWDI_ADAPTER Wdi, DOT11_ASSOC_STATUS Status)
{
    DOT11_CONNECTION_COMPLETION_PARAMETERS Done;

    RtlZeroMemory(&Done, sizeof(Done));
    Done.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Done.Header.Revision = DOT11_CONNECTION_COMPLETION_PARAMETERS_REVISION_1;
    Done.Header.Size = sizeof(Done);
    Done.uStatus = Status;
    WdiTellStatus(Wdi, NDIS_STATUS_DOT11_CONNECTION_COMPLETION, &Done, sizeof(Done));
}

static VOID WdiTellDisassociated(PWDI_ADAPTER Wdi, const UCHAR *Bssid, DOT11_ASSOC_STATUS Reason)
{
    DOT11_DISASSOCIATION_PARAMETERS Gone;

    RtlZeroMemory(&Gone, sizeof(Gone));
    Gone.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Gone.Header.Revision = DOT11_DISASSOCIATION_PARAMETERS_REVISION_1;
    Gone.Header.Size = sizeof(Gone);
    RtlCopyMemory(Gone.MacAddr, Bssid, 6);
    Gone.uReason = Reason;
    WdiTellStatus(Wdi, NDIS_STATUS_DOT11_DISASSOCIATION, &Gone, sizeof(Gone));
}

/* What the driver says about the login, with the request it sent: nwifi needs
 * the security element of that request for the key exchange. */
static
VOID
WdiTellAssociation(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PWDI_TLV Result,
    _Out_ PULONG AssocStatus,
    _Out_writes_bytes_(6) PUCHAR Bssid,
    _Out_ PBOOLEAN Qos)
{
    DOT11_ASSOCIATION_START_PARAMETERS Start;
    PDOT11_ASSOCIATION_COMPLETION_PARAMETERS Done;
    WDI_TLV Address, Parameters, Request, Response, Beacon;
    ULONG Size = sizeof(*Done);
    PUCHAR Tail;

    *AssocStatus = WDI_ASSOC_STATUS_FAILURE;
    *Qos = FALSE;
    RtlZeroMemory(Bssid, 6);
    if (!WdiFindTlv(Result->Data, Result->Length, WDI_TLV_BSSID, &Address) || Address.Length < 6 ||
        !WdiFindTlv(Result->Data, Result->Length, WDI_TLV_ASSOCIATION_RESULT_PARAMETERS, &Parameters) || Parameters.Length < 28)
        return;
    WdiFindTlv(Result->Data, Result->Length, WDI_TLV_ASSOCIATION_REQUEST_FRAME, &Request);
    WdiFindTlv(Result->Data, Result->Length, WDI_TLV_ASSOCIATION_RESPONSE_FRAME, &Response);
    WdiFindTlv(Result->Data, Result->Length, WDI_TLV_BEACON_PROBE_RESPONSE, &Beacon);

    RtlCopyMemory(Bssid, Address.Data, 6);
    *AssocStatus = WdiU32(Parameters.Data);
    *Qos = Parameters.Data[27] != 0;

    RtlZeroMemory(&Start, sizeof(Start));
    Start.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Start.Header.Revision = DOT11_ASSOCIATION_START_PARAMETERS_REVISION_1;
    Start.Header.Size = sizeof(Start);
    RtlCopyMemory(Start.MacAddr, Bssid, 6);
    Start.SSID = Wdi->DesiredSsid;
    WdiTellStatus(Wdi, NDIS_STATUS_DOT11_ASSOCIATION_START, &Start, sizeof(Start));

    Done = WdiAllocate(Size + Request.Length + Response.Length + Beacon.Length);
    if (Done == NULL)
        return;
    Tail = (PUCHAR)(Done + 1);
    Done->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Done->Header.Revision = DOT11_ASSOCIATION_COMPLETION_PARAMETERS_REVISION_1;
    Done->Header.Size = sizeof(*Done);
    RtlCopyMemory(Done->MacAddr, Bssid, 6);
    Done->uStatus = *AssocStatus;
    Done->bReAssocReq = Parameters.Data[8];
    Done->bReAssocResp = Parameters.Data[8];
#define APPEND(Tlv, OffsetField, SizeField) \
    if ((Tlv).Length != 0) \
    { \
        RtlCopyMemory(Tail, (Tlv).Data, (Tlv).Length); \
        Done->OffsetField = (ULONG)(Tail - (PUCHAR)Done); \
        Done->SizeField = (Tlv).Length; \
        Tail += (Tlv).Length; \
    }
    APPEND(Request, uAssocReqOffset, uAssocReqSize)
    APPEND(Response, uAssocRespOffset, uAssocRespSize)
    APPEND(Beacon, uBeaconOffset, uBeaconSize)
#undef APPEND
    if (*AssocStatus == WDI_ASSOC_STATUS_SUCCESS)
    {
        Done->AuthAlgo = (DOT11_AUTH_ALGORITHM)WdiU32(Parameters.Data + 9);
        Done->UnicastCipher = (DOT11_CIPHER_ALGORITHM)WdiU32(Parameters.Data + 13);
        Done->MulticastCipher = (DOT11_CIPHER_ALGORITHM)WdiU32(Parameters.Data + 17);
        Done->bPortAuthorized = Parameters.Data[26];
        Done->DSInfo = DOT11_DS_UNKNOWN;
    }
    WdiTellStatus(Wdi, NDIS_STATUS_DOT11_ASSOCIATION_COMPLETION, Done, (ULONG)(Tail - (PUCHAR)Done));
    WdiFree(Done);
}

/* ==== Scanning, connecting, leaving ====================================== */

static
NDIS_STATUS
WdiScan(
    _In_ PWDI_ADAPTER Wdi,
    _In_opt_ PDOT11_SSID Ssid)
{
    WDI_WRITER Writer;
#include <pshpack1.h>
    struct { UCHAR Repeat; ULONG Type; UCHAR LiveUpdates; ULONG Trigger; } Mode;
    struct { ULONG Active, Passive, Total; } Dwell;
#include <poppack.h>

    Mode.Repeat = 1;
    Mode.Type = WDI_SCAN_TYPE_AUTO;
    Mode.LiveUpdates = 1;
    Mode.Trigger = WDI_SCAN_TRIGGER_MANUAL;
    Dwell.Active = 40;
    Dwell.Passive = 110;
    Dwell.Total = 4000;

    WdiWriterInit(&Writer);
    WdiPut(&Writer, WDI_TLV_BSSID, WdiBroadcast, 6);
    if (Ssid != NULL && Ssid->uSSIDLength != 0 && Ssid->uSSIDLength <= DOT11_SSID_MAX_LENGTH)
        WdiPut(&Writer, WDI_TLV_SSID, Ssid->ucSSID, Ssid->uSSIDLength);
    WdiPut(&Writer, WDI_TLV_SSID, NULL, 0);
    WdiPut(&Writer, WDI_TLV_SCAN_MODE, &Mode, sizeof(Mode));
    WdiPut(&Writer, WDI_TLV_SCAN_DWELL_TIME, &Dwell, sizeof(Dwell));
    return WdiTask(Wdi, Wdi->Port, WDI_TASK_SCAN, WDI_INDICATION_SCAN_COMPLETE, &Writer, WDI_TIMEOUT_SCAN, NULL, NULL, NULL);
}

static
BOOLEAN
WdiWanted(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PWDI_BSS Bss)
{
    if (!Bss->Valid)
        return FALSE;
    if (!RtlEqualMemory(Wdi->DesiredBssid, WdiBroadcast, 6) && !RtlEqualMemory(Wdi->DesiredBssid, Bss->Bssid, 6))
        return FALSE;
    if (Wdi->DesiredSsid.uSSIDLength != 0 && !WdiBssHasSsid(Bss, &Wdi->DesiredSsid))
        return FALSE;
    return TRUE;
}

/* The access points we may use, the best three. Returns how many. */
static
ULONG
WdiPutCandidates(
    _In_ PWDI_ADAPTER Wdi,
    _Inout_ PWDI_WRITER Writer)
{
    ULONG Count, i, Mark;
    BOOLEAN Given[WDI_MAX_BSS];
    KIRQL Irql;
    struct { LONG Rssi; ULONG Quality; } Signal;
    struct { ULONG Channel, Band; } Channel;

    RtlZeroMemory(Given, sizeof(Given));
    KeAcquireSpinLock(&Wdi->Lock, &Irql);
    for (Count = 0; Count < 3; Count++)
    {
        PWDI_BSS Best = NULL;

        for (i = 0; i < WDI_MAX_BSS; i++)
        {
            if (!Given[i] && WdiWanted(Wdi, &Wdi->Bss[i]) && (Best == NULL || Wdi->Bss[i].Rssi > Best->Rssi))
                Best = &Wdi->Bss[i];
        }
        if (Best == NULL)
            break;
        Given[Best - Wdi->Bss] = TRUE;

        Signal.Rssi = Best->Rssi;
        Signal.Quality = Best->Quality;
        Channel.Channel = Best->Channel;
        Channel.Band = Best->Band;
        Mark = WdiOpenTlv(Writer, WDI_TLV_CONNECT_BSS_ENTRY);
        WdiPut(Writer, WDI_TLV_BSSID, Best->Bssid, 6);
        if (Best->ProbeLength != 0)
            WdiPut(Writer, WDI_TLV_PROBE_RESPONSE_FRAME, Best->Probe, Best->ProbeLength);
        if (Best->BeaconLength != 0)
            WdiPut(Writer, WDI_TLV_BEACON_FRAME, Best->Beacon, Best->BeaconLength);
        WdiPut(Writer, WDI_TLV_BSS_ENTRY_SIGNAL_INFO, &Signal, sizeof(Signal));
        WdiPut(Writer, WDI_TLV_BSS_ENTRY_CHANNEL_INFO, &Channel, sizeof(Channel));
        if (Best->ContextLength != 0)
            WdiPut(Writer, WDI_TLV_BSS_ENTRY_DEVICE_CONTEXT, Best->Context, Best->ContextLength);
        WdiCloseTlv(Writer, Mark);
    }
    KeReleaseSpinLock(&Wdi->Lock, Irql);
    return Count;
}

static VOID WdiSetFilter(PWDI_ADAPTER Wdi)
{
    WDI_WRITER Writer;

    WdiWriterInit(&Writer);
    WdiPutU32(&Writer, WDI_TLV_PACKET_FILTER_PARAMETERS,
              WDI_PACKET_FILTER_DIRECTED | WDI_PACKET_FILTER_ALL_MULTICAST |
              WDI_PACKET_FILTER_MULTICAST | WDI_PACKET_FILTER_BROADCAST);
    WdiProperty(Wdi, Wdi->Port, WDI_SET_RECEIVE_PACKET_FILTER, &Writer);
}

static
VOID
WdiConnect(
    _In_ PWDI_ADAPTER Wdi)
{
    WDI_WRITER Writer;
    ULONG Mark, Try, AssocStatus = WDI_ASSOC_STATUS_FAILURE;
    ULONG Auth = Wdi->Auth, Unicast = Wdi->UnicastCipher, Multicast = Wdi->MulticastCipher;
    PUCHAR Saved;
    ULONG SavedLength;
    UCHAR Bssid[6];
    BOOLEAN Qos = FALSE;
    NDIS_STATUS Status;
    KIRQL Irql;
#include <pshpack1.h>
    struct
    {
        UCHAR Roam, Hidden, ExcludeUnencrypted, ProtectManagement, HostFips;
        ULONG RoamReason, RoamTrigger;
        UCHAR BssTransition;
    } Settings;
#include <poppack.h>
    DOT11_CONNECTION_START_PARAMETERS Start;

    RtlZeroMemory(&Start, sizeof(Start));
    Start.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Start.Header.Revision = DOT11_CONNECTION_START_PARAMETERS_REVISION_1;
    Start.Header.Size = sizeof(Start);
    Start.BSSType = dot11_BSS_type_infrastructure;
    WdiTellStatus(Wdi, NDIS_STATUS_DOT11_CONNECTION_START, &Start, sizeof(Start));

    for (Try = 0; ; Try++)
    {
        RtlZeroMemory(&Settings, sizeof(Settings));
        Settings.ExcludeUnencrypted = Wdi->ExcludeUnencrypted;

        WdiWriterInit(&Writer);
        Mark = WdiOpenTlv(&Writer, WDI_TLV_CONNECT_PARAMETERS);
        WdiPut(&Writer, WDI_TLV_CONNECTION_SETTINGS, &Settings, sizeof(Settings));
        WdiPut(&Writer, WDI_TLV_SSID, Wdi->DesiredSsid.ucSSID, Wdi->DesiredSsid.uSSIDLength);
        WdiPut(&Writer, WDI_TLV_AUTH_ALGO_LIST, &Auth, sizeof(Auth));
        WdiPut(&Writer, WDI_TLV_MULTICAST_CIPHER_ALGO_LIST, &Multicast, sizeof(Multicast));
        WdiPut(&Writer, WDI_TLV_UNICAST_CIPHER_ALGO_LIST, &Unicast, sizeof(Unicast));
        WdiCloseTlv(&Writer, Mark);
        if (WdiPutCandidates(Wdi, &Writer) != 0)
            break;

        WdiWriterFree(&Writer);
        if (Try == 1)
        {
            DbgPrint("WDI: the network isn't in reach\n");
            WdiTellConnectDone(Wdi, DOT11_ASSOC_STATUS_CANDIDATE_LIST_EXHAUSTED);
            return;
        }
        WdiScan(Wdi, &Wdi->DesiredSsid);
    }

    WdiSetFilter(Wdi);
    Wdi->Data.TalTxRxSetPortOpModeHandler(Wdi->Tal, Wdi->Port, WDI_OPERATION_MODE_STA);

    KeAcquireSpinLock(&Wdi->Lock, &Irql);
    Saved = Wdi->Association;
    Wdi->Association = NULL;
    KeReleaseSpinLock(&Wdi->Lock, Irql);
    WdiFree(Saved);

    Wdi->Link = WdiLinkConnecting;
    WdiDataHold(Wdi, TRUE);
    Status = WdiTask(Wdi, Wdi->Port, WDI_TASK_CONNECT, WDI_INDICATION_CONNECT_COMPLETE, &Writer, WDI_TIMEOUT_CONNECT, NULL, NULL, NULL);

    KeAcquireSpinLock(&Wdi->Lock, &Irql);
    Saved = Wdi->Association;
    SavedLength = Wdi->AssociationLength;
    Wdi->Association = NULL;
    KeReleaseSpinLock(&Wdi->Lock, Irql);

    /* The driver may have tried several access points: the last one counts */
    if (Saved != NULL)
    {
        WDI_READER Reader;
        WDI_TLV Tlv, Result = { 0 };

        WdiReaderInit(&Reader, Saved, SavedLength);
        while (WdiNextTlv(&Reader, &Tlv))
        {
            if (Tlv.Type == WDI_TLV_ASSOCIATION_RESULT)
                Result = Tlv;
        }
        if (Result.Data != NULL)
        {
            WdiFindTlv(Result.Data, Result.Length, WDI_TLV_ASSOCIATION_RESULT_PARAMETERS, &Tlv);
            if (Tlv.Length >= 28 && WdiU32(Tlv.Data) == WDI_ASSOC_STATUS_SUCCESS && Status == NDIS_STATUS_SUCCESS)
            {
                WDI_TLV Address;

                WdiFindTlv(Result.Data, Result.Length, WDI_TLV_BSSID, &Address);
                if (Address.Length >= 6)
                {
                    RtlCopyMemory(Wdi->Bssid, Address.Data, 6);
                    WdiDataConnected(Wdi, Address.Data, Tlv.Data[27] != 0);
                }
            }
            WdiTellAssociation(Wdi, &Result, &AssocStatus, Bssid, &Qos);
        }
    }
    WdiFree(Saved);

    if (Status != NDIS_STATUS_SUCCESS || AssocStatus != WDI_ASSOC_STATUS_SUCCESS)
    {
        DbgPrint("WDI: no connection: 0x%08lx, reason %lu\n", (ULONG)Status, AssocStatus);
        Wdi->Link = WdiLinkDown;
        WdiDataHold(Wdi, FALSE);
        WdiTellConnectDone(Wdi, AssocStatus != WDI_ASSOC_STATUS_SUCCESS ? AssocStatus : DOT11_ASSOC_STATUS_FAILURE);
        return;
    }

    DbgPrint("WDI: connected to %02x:%02x:%02x:%02x:%02x:%02x%s\n",
             Bssid[0], Bssid[1], Bssid[2], Bssid[3], Bssid[4], Bssid[5], Qos ? ", with traffic classes" : "");
    Wdi->Link = WdiLinkUp;
    WdiTellConnectDone(Wdi, DOT11_ASSOC_STATUS_SUCCESS);
    WdiTellLink(Wdi);
    WdiDataHold(Wdi, FALSE);
}

/* Tell: the driver won't say it by itself any more */
static VOID WdiLinkLost(PWDI_ADAPTER Wdi, DOT11_ASSOC_STATUS Reason)
{
    if (Wdi->Link == WdiLinkDown)
        return;
    Wdi->Link = WdiLinkDown;
    DbgPrint("WDI: disconnected, reason %lu\n", Reason);
    WdiTellDisassociated(Wdi, Wdi->Bssid, Reason);
    WdiTellLink(Wdi);
}

static
VOID
WdiDisconnect(
    _In_ PWDI_ADAPTER Wdi,
    _In_ DOT11_ASSOC_STATUS Reason)
{
    WDI_WRITER Writer;
    UCHAR Parameters[8];

    if (Wdi->Link == WdiLinkDown)
        return;

    RtlCopyMemory(Parameters, Wdi->Bssid, 6);
    Parameters[6] = 3;                          /* leaving the network */
    Parameters[7] = 0;
    WdiWriterInit(&Writer);
    WdiPut(&Writer, WDI_TLV_DISCONNECT_PARAMETERS, Parameters, sizeof(Parameters));
    WdiTask(Wdi, Wdi->Port, WDI_TASK_DISCONNECT, WDI_INDICATION_DISCONNECT_COMPLETE, &Writer, WDI_TIMEOUT_TASK, NULL, NULL, NULL);
    WdiLinkLost(Wdi, Reason);
}

static VOID WdiReset(PWDI_ADAPTER Wdi)
{
    WDI_WRITER Writer;

    WdiDisconnect(Wdi, DOT11_ASSOC_STATUS_FAILURE);
    Wdi->Data.TalTxRxResetPortHandler(Wdi->Tal, Wdi->Port);
    WdiWriterInit(&Writer);
    WdiPutU8(&Writer, WDI_TLV_DOT11_RESET_PARAMETERS, 1);
    WdiTask(Wdi, Wdi->Port, WDI_TASK_DOT11_RESET, WDI_INDICATION_DOT11_RESET_COMPLETE, &Writer, WDI_TIMEOUT_TASK, NULL, NULL, NULL);
}

static
NDIS_STATUS
WdiSetRadio(
    _In_ PWDI_ADAPTER Wdi,
    _In_ BOOLEAN On)
{
    WDI_WRITER Writer;
    NDIS_STATUS Status;

    if (!On)
        WdiDisconnect(Wdi, DOT11_ASSOC_STATUS_RADIO_OFF);
    WdiWriterInit(&Writer);
    WdiPutU8(&Writer, WDI_TLV_RADIO_STATE_PARAMETERS, On);
    Status = WdiTask(Wdi, WDI_PORT_ID_ADAPTER, WDI_TASK_SET_RADIO_STATE, WDI_INDICATION_SET_RADIO_STATE_COMPLETE, &Writer, WDI_TIMEOUT_TASK, NULL, NULL, NULL);
    if (Status == NDIS_STATUS_SUCCESS)
        Wdi->SoftwareRadio = On;
    return Status;
}

/* ==== Keys =============================================================== */

/* Peer NULL: a key for everybody, with a number */
static
NDIS_STATUS
WdiAddKey(
    _In_ PWDI_ADAPTER Wdi,
    _In_opt_ const UCHAR *Peer,
    _In_ ULONG KeyId,
    _In_ ULONG Cipher,
    _In_ BOOLEAN Static,
    _In_ const UCHAR *Key,
    _In_ ULONG KeyLength)
{
    static const UCHAR Zero[6];
    const UCHAR *Counter = Zero;
    WDI_WRITER Writer;
    ULONG Mark, Inner;
#include <pshpack1.h>
    struct { ULONG Cipher, Direction; UCHAR Static; ULONG Type; } Info;
#include <poppack.h>

    Info.Cipher = Cipher;
    Info.Direction = WDI_CIPHER_KEY_DIRECTION_BOTH;
    Info.Static = Static;
    Info.Type = (Peer != NULL) ? WDI_CIPHER_KEY_TYPE_PAIRWISE_KEY : WDI_CIPHER_KEY_TYPE_GROUP_KEY;

    /* Native 802.11 wraps CCMP keys, nwifi gives them bare; take both */
    if (Cipher == WDI_CIPHER_ALGO_CCMP && KeyLength >= FIELD_OFFSET(DOT11_KEY_ALGO_CCMP, ucCCMPKey) + 16)
    {
        const DOT11_KEY_ALGO_CCMP *Wrapped = (const VOID *)Key;

        Counter = Wrapped->ucIV48Counter;
        Key = Wrapped->ucCCMPKey;
        KeyLength = 16;
    }
    if ((Cipher == WDI_CIPHER_ALGO_CCMP && KeyLength != 16) ||
        (Cipher == WDI_CIPHER_ALGO_TKIP && KeyLength != 32))
        return NDIS_STATUS_INVALID_LENGTH;

    WdiWriterInit(&Writer);
    Mark = WdiOpenTlv(&Writer, WDI_TLV_SET_CIPHER_KEY_INFO);
    if (Peer != NULL)
        WdiPut(&Writer, WDI_TLV_PEER_MAC_ADDRESS, Peer, 6);
    else
        WdiPutU32(&Writer, WDI_TLV_CIPHER_KEY_ID, KeyId);
    WdiPut(&Writer, WDI_TLV_CIPHER_KEY_TYPE_INFO, &Info, sizeof(Info));
    WdiPut(&Writer, WDI_TLV_CIPHER_KEY_RECEIVE_SEQUENCE_COUNT, Counter, 6);
    switch (Cipher)
    {
        case WDI_CIPHER_ALGO_CCMP:
            WdiPut(&Writer, WDI_TLV_CIPHER_KEY_CCMP_KEY, Key, KeyLength);
            break;
        case WDI_CIPHER_ALGO_TKIP:
            Inner = WdiOpenTlv(&Writer, WDI_TLV_CIPHER_KEY_TKIP_INFO);
            WdiPut(&Writer, WDI_TLV_CIPHER_KEY_TKIP_KEY, Key, 16);
            WdiPut(&Writer, WDI_TLV_CIPHER_KEY_TKIP_MIC, Key + 16, 16);
            WdiCloseTlv(&Writer, Inner);
            break;
        default:
            WdiWriterFree(&Writer);
            return NDIS_STATUS_NOT_SUPPORTED;
    }
    WdiCloseTlv(&Writer, Mark);
    return WdiProperty(Wdi, Wdi->Port, WDI_SET_ADD_CIPHER_KEYS, &Writer);
}

/* ==== Requests from nwifi, in our thread ================================= */

static
NDIS_STATUS
WdiWorkOnRequest(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PNDIS_OID_REQUEST Request)
{
    PVOID Buffer = Request->DATA.SET_INFORMATION.InformationBuffer;
    ULONG Length = Request->DATA.SET_INFORMATION.InformationBufferLength;

    switch (Request->DATA.SET_INFORMATION.Oid)
    {
        case OID_DOT11_CIPHER_KEY_MAPPING_KEY:
        {
            PDOT11_BYTE_ARRAY Array = Buffer;
            PDOT11_CIPHER_KEY_MAPPING_KEY_VALUE Key;
            ULONG Fixed = FIELD_OFFSET(DOT11_CIPHER_KEY_MAPPING_KEY_VALUE, ucKey);

            if (Length < FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer) + Fixed)
                return NDIS_STATUS_INVALID_LENGTH;
            Key = (PDOT11_CIPHER_KEY_MAPPING_KEY_VALUE)Array->ucBuffer;
            if (Key->bDelete)
                return NDIS_STATUS_SUCCESS;     /* goes with the connection */
            if (Length < FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer) + Fixed + Key->usKeyLength)
                return NDIS_STATUS_INVALID_LENGTH;
            return WdiAddKey(Wdi, Key->PeerMacAddr, 0, Key->AlgorithmId, Key->bStatic, Key->ucKey, Key->usKeyLength);
        }

        case OID_DOT11_CIPHER_DEFAULT_KEY:
        {
            PDOT11_CIPHER_DEFAULT_KEY_VALUE Key = Buffer;
            ULONG Fixed = FIELD_OFFSET(DOT11_CIPHER_DEFAULT_KEY_VALUE, ucKey);

            if (Length < Fixed)
                return NDIS_STATUS_INVALID_LENGTH;
            if (Key->bDelete)
                return NDIS_STATUS_SUCCESS;
            if (Length < Fixed + Key->usKeyLength)
                return NDIS_STATUS_INVALID_LENGTH;
            return WdiAddKey(Wdi, NULL, Key->uKeyIndex, Key->AlgorithmId, Key->bStatic, Key->ucKey, Key->usKeyLength);
        }

        case OID_DOT11_NIC_POWER_STATE:
            if (Length < sizeof(BOOLEAN))
                return NDIS_STATUS_INVALID_LENGTH;
            return WdiSetRadio(Wdi, *(PUCHAR)Buffer != 0);

        case OID_DOT11_DISCONNECT_REQUEST:
            WdiDisconnect(Wdi, WDI_ASSOC_STATUS_DISASSOCIATED_BY_HOST);
            return NDIS_STATUS_SUCCESS;

        case OID_DOT11_RESET_REQUEST:
            WdiReset(Wdi);
            return NDIS_STATUS_SUCCESS;
    }
    return NDIS_STATUS_NOT_SUPPORTED;
}

static
VOID
WdiWorkOnIndication(
    _In_ PWDI_ADAPTER Wdi,
    _In_ ULONG Id,
    _In_ const UCHAR *Data,
    _In_ ULONG Length)
{
    WDI_TLV Tlv;

    switch (Id)
    {
        case WDI_INDICATION_DISASSOCIATION:
            if (WdiFindTlv(Data, Length, WDI_TLV_DISASSOCIATION_INDICATION_PARAMETERS, &Tlv) && Tlv.Length >= 10)
                WdiLinkLost(Wdi, WdiU32(Tlv.Data + 6));
            else
                WdiLinkLost(Wdi, DOT11_ASSOC_STATUS_FAILURE);
            break;

        case WDI_INDICATION_ROAMING_NEEDED:
        {
            /* The driver has lost the access point, or has seen a better one.
             * We don't change over yet; a lost one is given up, and the
             * Wi-Fi service connects again. */
            ULONG Reason = DOT11_ASSOC_STATUS_UNREACHABLE;

            if (WdiFindTlv(Data, Length, WDI_TLV_ROAMING_NEEDED_PARAMETERS, &Tlv) && Tlv.Length >= 4)
                Reason = WdiU32(Tlv.Data);
            DbgPrint("WDI: the driver wants another access point, reason %lu\n", Reason);
            if (Reason != WDI_ASSOC_STATUS_ROAMING_BETTER_AP_FOUND &&
                Reason != WDI_ASSOC_STATUS_ROAMING_LOW_LINK_QUALITY)
                WdiDisconnect(Wdi, Reason);
            break;
        }

        case WDI_INDICATION_LINK_STATE_CHANGE:
            if (WdiFindTlv(Data, Length, WDI_TLV_LINK_STATE_CHANGE_PARAMETERS, &Tlv) && Tlv.Length >= 15)
            {
                Wdi->TxRate = WdiU32(Tlv.Data + 6);
                Wdi->RxRate = WdiU32(Tlv.Data + 10);
                Wdi->LinkQuality = Tlv.Data[14];
                if (Wdi->Link == WdiLinkUp)
                    WdiTellLink(Wdi);
            }
            break;

        case WDI_INDICATION_RADIO_STATUS:
            if (WdiFindTlv(Data, Length, WDI_TLV_RADIO_STATE, &Tlv) && Tlv.Length >= 2)
            {
                Wdi->HardwareRadio = Tlv.Data[0] != 0;
                Wdi->SoftwareRadio = Tlv.Data[1] != 0;
                if (!Wdi->HardwareRadio || !Wdi->SoftwareRadio)
                    WdiLinkLost(Wdi, DOT11_ASSOC_STATUS_RADIO_OFF);
            }
            break;

        case WDI_INDICATION_FIRMWARE_STALLED:
            DbgPrint("WDI: the card's own program hangs\n");
            break;

        default:
            DbgPrint("WDI: indication %lu isn't used\n", Id);
            break;
    }
}

static
VOID
NTAPI
WdiThread(
    _In_ PVOID Parameter)
{
    PWDI_ADAPTER Wdi = Parameter;

    for (;;)
    {
        PWDI_WORK Work = NULL;
        KIRQL Irql;

        KeAcquireSpinLock(&Wdi->Lock, &Irql);
        if (!IsListEmpty(&Wdi->WorkList))
            Work = CONTAINING_RECORD(RemoveHeadList(&Wdi->WorkList), WDI_WORK, Link);
        KeReleaseSpinLock(&Wdi->Lock, Irql);

        if (Work == NULL)
        {
            if (Wdi->Stopping)
                break;
            KeWaitForSingleObject(&Wdi->WorkEvent, Executive, KernelMode, FALSE, NULL);
            continue;
        }

        if (Work->Kind == WdiWorkIndication)
        {
            if (!Wdi->Stopping)
                WdiWorkOnIndication(Wdi, Work->Code, Work->Data, Work->Length);
        }
        else
        {
            PNDIS_OID_REQUEST Request = Work->Request;
            NDIS_OID Oid = Request->DATA.SET_INFORMATION.Oid;

            if (Wdi->Stopping || Wdi->Dead)
            {
                NdisMOidRequestComplete((NDIS_HANDLE)Wdi->Handle, Request, NDIS_STATUS_ADAPTER_NOT_READY);
            }
            else if (Oid == OID_DOT11_SCAN_REQUEST)
            {
                /* The request only starts it: the result comes as a status */
                DOT11_SSID Ssid;
                PDOT11_SCAN_REQUEST_V2 Scan = Request->DATA.SET_INFORMATION.InformationBuffer;
                ULONG Length = Request->DATA.SET_INFORMATION.InformationBufferLength;
                NDIS_STATUS Status;

                RtlZeroMemory(&Ssid, sizeof(Ssid));
                if (Length >= FIELD_OFFSET(DOT11_SCAN_REQUEST_V2, ucBuffer) && Scan->uNumOfdot11SSIDs != 0 &&
                    Scan->udot11SSIDsOffset <= Length && Length - Scan->udot11SSIDsOffset >= sizeof(DOT11_SSID))
                    RtlCopyMemory(&Ssid, (PUCHAR)Scan + Scan->udot11SSIDsOffset, sizeof(Ssid));

                Request->DATA.SET_INFORMATION.BytesRead = Length;
                NdisMOidRequestComplete((NDIS_HANDLE)Wdi->Handle, Request, NDIS_STATUS_SUCCESS);
                Status = WdiScan(Wdi, &Ssid);
                WdiTellScanDone(Wdi, Status);
            }
            else if (Oid == OID_DOT11_CONNECT_REQUEST)
            {
                NdisMOidRequestComplete((NDIS_HANDLE)Wdi->Handle, Request, NDIS_STATUS_SUCCESS);
                WdiDisconnect(Wdi, WDI_ASSOC_STATUS_DISASSOCIATED_BY_HOST);
                WdiConnect(Wdi);
            }
            else
            {
                NDIS_STATUS Status = WdiWorkOnRequest(Wdi, Request);

                Request->DATA.SET_INFORMATION.BytesRead = Request->DATA.SET_INFORMATION.InformationBufferLength;
                NdisMOidRequestComplete((NDIS_HANDLE)Wdi->Handle, Request, Status);
            }
        }
        WdiFree(Work);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
BOOLEAN
WdiQueueWork(
    _In_ PWDI_ADAPTER Wdi,
    _In_ WDI_WORK_KIND Kind,
    _In_opt_ PNDIS_OID_REQUEST Request,
    _In_ ULONG Code,
    _In_opt_ const VOID *Data,
    _In_ ULONG Length)
{
    PWDI_WORK Work = WdiAllocate(FIELD_OFFSET(WDI_WORK, Data) + Length + 1);
    KIRQL Irql;

    if (Work == NULL)
        return FALSE;
    Work->Kind = Kind;
    Work->Request = Request;
    Work->Code = Code;
    Work->Length = Length;
    if (Length != 0)
        RtlCopyMemory(Work->Data, Data, Length);

    KeAcquireSpinLock(&Wdi->Lock, &Irql);
    if (Wdi->Stopping || Wdi->Thread == NULL)
    {
        KeReleaseSpinLock(&Wdi->Lock, Irql);
        WdiFree(Work);
        return FALSE;
    }
    InsertTailList(&Wdi->WorkList, &Work->Link);
    KeReleaseSpinLock(&Wdi->Lock, Irql);
    KeSetEvent(&Wdi->WorkEvent, IO_NO_INCREMENT, FALSE);
    return TRUE;
}

/* ==== What the driver indicates ========================================== */

/* FALSE: an ordinary status, NDIS passes it on */
BOOLEAN
WdiStatusIndication(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PNDIS_STATUS_INDICATION Indication)
{
    PWDI_MESSAGE_HEADER Header = Indication->StatusBuffer;
    ULONG Length = Indication->StatusBufferSize;
    ULONG Id = (ULONG)Indication->StatusCode & 0xFFFF;
    const UCHAR *Data;
    PUCHAR Copy;
    KIRQL Irql;

    if (((ULONG)Indication->StatusCode & 0xFFFF0000) != WDI_INDICATION_PREFIX)
        return FALSE;
    /* The same numbers are used for NDIS's own statuses that have no message */
    if (Header == NULL || Length < sizeof(WDI_MESSAGE_HEADER))
        return FALSE;

    Data = (const UCHAR *)(Header + 1);
    WDI_TRACE("WDI: indication %lu, %lu bytes\n", Id, Length);

    /* The end of the running task? */
    Copy = WdiAllocate(Length);
    KeAcquireSpinLock(&Wdi->Lock, &Irql);
    if (Wdi->TaskDone == Id && Wdi->TaskReply == NULL &&
        (Header->TransactionId == Wdi->TaskTransaction || Header->TransactionId == WDI_TRANSACTION_ID_UNSOLICIT))
    {
        if (Copy != NULL)
        {
            RtlCopyMemory(Copy, Header, Length);
            Wdi->TaskReply = Copy;
            Wdi->TaskReplyLength = Length;
            Copy = NULL;
        }
        KeSetEvent(&Wdi->TaskEvent, IO_NO_INCREMENT, FALSE);
        KeReleaseSpinLock(&Wdi->Lock, Irql);
        WdiFree(Copy);
        return TRUE;
    }
    KeReleaseSpinLock(&Wdi->Lock, Irql);

    switch (Id)
    {
        case WDI_INDICATION_BSS_ENTRY_LIST:
            WdiRememberList(Wdi, Data, Length - sizeof(WDI_MESSAGE_HEADER));
            break;

        case WDI_INDICATION_ASSOCIATION_RESULT:
            if (Copy != NULL)
            {
                PUCHAR Old;

                Length -= sizeof(WDI_MESSAGE_HEADER);
                RtlCopyMemory(Copy, Data, Length);
                KeAcquireSpinLock(&Wdi->Lock, &Irql);
                Old = Wdi->Association;
                Wdi->Association = Copy;
                Wdi->AssociationLength = Length;
                KeReleaseSpinLock(&Wdi->Lock, Irql);
                Copy = Old;
            }
            break;

        default:
            WdiQueueWork(Wdi, WdiWorkIndication, NULL, Id, Data, Length - sizeof(WDI_MESSAGE_HEADER));
            break;
    }
    WdiFree(Copy);
    return TRUE;
}

/* ==== Requests from above ================================================ */

static NDIS_OID WdiSupportedOids[] =
{
    OID_GEN_SUPPORTED_LIST, OID_GEN_HARDWARE_STATUS, OID_GEN_MEDIA_SUPPORTED, OID_GEN_MEDIA_IN_USE,
    OID_GEN_MAXIMUM_FRAME_SIZE, OID_GEN_MAXIMUM_TOTAL_SIZE, OID_GEN_TRANSMIT_BLOCK_SIZE,
    OID_GEN_RECEIVE_BLOCK_SIZE, OID_GEN_TRANSMIT_BUFFER_SPACE, OID_GEN_RECEIVE_BUFFER_SPACE,
    OID_GEN_VENDOR_ID, OID_GEN_VENDOR_DESCRIPTION, OID_GEN_VENDOR_DRIVER_VERSION, OID_GEN_DRIVER_VERSION,
    OID_GEN_PHYSICAL_MEDIUM, OID_GEN_CURRENT_PACKET_FILTER, OID_GEN_CURRENT_LOOKAHEAD,
    OID_GEN_MAXIMUM_LOOKAHEAD, OID_GEN_LINK_SPEED, OID_GEN_MEDIA_CONNECT_STATUS,
    OID_GEN_MAXIMUM_SEND_PACKETS, OID_GEN_MAC_OPTIONS, OID_GEN_XMIT_OK, OID_GEN_RCV_OK,
    OID_GEN_XMIT_ERROR, OID_GEN_RCV_ERROR, OID_GEN_RCV_NO_BUFFER, OID_GEN_STATISTICS,
    OID_DOT11_MPDU_MAX_LENGTH, OID_DOT11_OPERATION_MODE_CAPABILITY, OID_DOT11_CURRENT_OPERATION_MODE,
    OID_DOT11_CURRENT_PACKET_FILTER, OID_DOT11_NIC_POWER_STATE, OID_DOT11_HARDWARE_PHY_STATE,
    OID_DOT11_MAC_ADDRESS, OID_DOT11_PERMANENT_ADDRESS, OID_DOT11_CURRENT_ADDRESS,
    OID_DOT11_SCAN_REQUEST, OID_DOT11_ENUM_BSS_LIST, OID_DOT11_FLUSH_BSS_LIST,
    OID_DOT11_DESIRED_SSID_LIST, OID_DOT11_DESIRED_BSSID_LIST, OID_DOT11_DESIRED_BSS_TYPE,
    OID_DOT11_CONNECT_REQUEST, OID_DOT11_DISCONNECT_REQUEST, OID_DOT11_RESET_REQUEST,
    OID_DOT11_ENABLED_AUTHENTICATION_ALGORITHM, OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM,
    OID_DOT11_ENABLED_MULTICAST_CIPHER_ALGORITHM, OID_DOT11_CIPHER_DEFAULT_KEY,
    OID_DOT11_CIPHER_DEFAULT_KEY_ID, OID_DOT11_CIPHER_KEY_MAPPING_KEY,
};

static
NDIS_STATUS
WdiAnswer(
    _Inout_ PNDIS_OID_REQUEST Request,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    if (Request->DATA.QUERY_INFORMATION.InformationBufferLength < Length)
    {
        Request->DATA.QUERY_INFORMATION.BytesNeeded = Length;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }
    RtlCopyMemory(Request->DATA.QUERY_INFORMATION.InformationBuffer, Data, Length);
    Request->DATA.QUERY_INFORMATION.BytesWritten = Length;
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS WdiAnswerNumber(PNDIS_OID_REQUEST Request, ULONG Value)
{
    return WdiAnswer(Request, &Value, sizeof(Value));
}

/* 64 bits if there's room, else 32 */
static NDIS_STATUS WdiAnswerCounter(PNDIS_OID_REQUEST Request, ULONG64 Value)
{
    if (Request->DATA.QUERY_INFORMATION.InformationBufferLength >= sizeof(Value))
        return WdiAnswer(Request, &Value, sizeof(Value));
    return WdiAnswerNumber(Request, (ULONG)Value);
}

static
NDIS_STATUS
WdiQuery(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PNDIS_OID_REQUEST Request)
{
    ULONG FrameSize = Wdi->Mtu + 32 + 4;

    switch (Request->DATA.QUERY_INFORMATION.Oid)
    {
        case OID_GEN_SUPPORTED_LIST:
            return WdiAnswer(Request, WdiSupportedOids, sizeof(WdiSupportedOids));
        case OID_GEN_HARDWARE_STATUS:
            return WdiAnswerNumber(Request, Wdi->Dead ? NdisHardwareStatusNotReady : NdisHardwareStatusReady);
        case OID_GEN_MEDIA_SUPPORTED:
        case OID_GEN_MEDIA_IN_USE:
            return WdiAnswerNumber(Request, NdisMediumNative802_11);
        case OID_GEN_PHYSICAL_MEDIUM:
            return WdiAnswerNumber(Request, NdisPhysicalMediumNative802_11);
        case OID_GEN_MAXIMUM_FRAME_SIZE:
            return WdiAnswerNumber(Request, Wdi->Mtu);
        case OID_GEN_MAXIMUM_TOTAL_SIZE:
        case OID_GEN_TRANSMIT_BLOCK_SIZE:
        case OID_GEN_RECEIVE_BLOCK_SIZE:
        case OID_GEN_CURRENT_LOOKAHEAD:
        case OID_GEN_MAXIMUM_LOOKAHEAD:
        case OID_DOT11_MPDU_MAX_LENGTH:
            return WdiAnswerNumber(Request, FrameSize);
        case OID_GEN_TRANSMIT_BUFFER_SPACE:
        case OID_GEN_RECEIVE_BUFFER_SPACE:
            return WdiAnswerNumber(Request, FrameSize * WDI_OWN_FRAMES);
        case OID_GEN_VENDOR_ID:
            return WdiAnswerNumber(Request, Wdi->Mac[0] | (Wdi->Mac[1] << 8) | (Wdi->Mac[2] << 16));
        case OID_GEN_VENDOR_DESCRIPTION:
        {
            static const CHAR Description[] = "Wi-Fi";
            return WdiAnswer(Request, Description, sizeof(Description));
        }
        case OID_GEN_VENDOR_DRIVER_VERSION:
            return WdiAnswerNumber(Request, (Wdi->Driver->Maker.MajorDriverVersion << 16) | Wdi->Driver->Maker.MinorDriverVersion);
        case OID_GEN_DRIVER_VERSION:
        {
            USHORT Version = (USHORT)((Wdi->Driver->Maker.MajorNdisVersion << 8) | Wdi->Driver->Maker.MinorNdisVersion);
            return WdiAnswer(Request, &Version, sizeof(Version));
        }
        case OID_GEN_CURRENT_PACKET_FILTER:
        case OID_DOT11_CURRENT_PACKET_FILTER:
            return WdiAnswerNumber(Request, Wdi->PacketFilter);
        case OID_GEN_LINK_SPEED:
            return WdiAnswerNumber(Request, Wdi->Link == WdiLinkUp ? Wdi->TxRate * 10 : 0);
        case OID_GEN_MEDIA_CONNECT_STATUS:
            return WdiAnswerNumber(Request, Wdi->Link == WdiLinkUp ? NdisMediaStateConnected : NdisMediaStateDisconnected);
        case OID_GEN_MAXIMUM_SEND_PACKETS:
            return WdiAnswerNumber(Request, 16);
        case OID_GEN_MAC_OPTIONS:
            return WdiAnswerNumber(Request, NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA | NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | NDIS_MAC_OPTION_NO_LOOPBACK);
        case OID_GEN_XMIT_OK:
            return WdiAnswerCounter(Request, Wdi->TxOk);
        case OID_GEN_RCV_OK:
            return WdiAnswerCounter(Request, Wdi->RxOk);
        case OID_GEN_XMIT_ERROR:
            return WdiAnswerCounter(Request, Wdi->TxErrors);
        case OID_GEN_RCV_ERROR:
        case OID_GEN_RCV_NO_BUFFER:
            return WdiAnswerCounter(Request, Wdi->RxErrors);
        case OID_GEN_STATISTICS:
        {
            NDIS_STATISTICS_INFO Info;

            RtlZeroMemory(&Info, sizeof(Info));
            Info.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
            Info.Header.Revision = NDIS_STATISTICS_INFO_REVISION_1;
            Info.Header.Size = sizeof(Info);
            Info.SupportedStatistics = NDIS_STATISTICS_FLAGS_VALID_BYTES_RCV | NDIS_STATISTICS_FLAGS_VALID_BYTES_XMIT |
                                       NDIS_STATISTICS_FLAGS_VALID_RCV_ERROR | NDIS_STATISTICS_FLAGS_VALID_XMIT_ERROR;
            Info.ifHCInOctets = Wdi->RxBytes;
            Info.ifHCInUcastPkts = Wdi->RxOk;
            Info.ifInErrors = Wdi->RxErrors;
            Info.ifHCOutOctets = Wdi->TxBytes;
            Info.ifHCOutUcastPkts = Wdi->TxOk;
            Info.ifOutErrors = Wdi->TxErrors;
            return WdiAnswer(Request, &Info, sizeof(Info));
        }

        case OID_DOT11_OPERATION_MODE_CAPABILITY:
        {
            DOT11_OPERATION_MODE_CAPABILITY Capability;

            RtlZeroMemory(&Capability, sizeof(Capability));
            Capability.uMajorVersion = 2;
            Capability.uNumOfTXBuffers = WDI_OWN_FRAMES;
            Capability.uNumOfRXBuffers = WDI_OWN_FRAMES;
            Capability.uOpModeCapability = DOT11_OPERATION_MODE_EXTENSIBLE_STATION;
            return WdiAnswer(Request, &Capability, sizeof(Capability));
        }
        case OID_DOT11_CURRENT_OPERATION_MODE:
        {
            DOT11_CURRENT_OPERATION_MODE Mode = { 0, Wdi->OperationMode };
            return WdiAnswer(Request, &Mode, sizeof(Mode));
        }
        case OID_DOT11_NIC_POWER_STATE:
            return WdiAnswerNumber(Request, Wdi->SoftwareRadio);
        case OID_DOT11_HARDWARE_PHY_STATE:
            return WdiAnswerNumber(Request, Wdi->HardwareRadio);
        case OID_DOT11_MAC_ADDRESS:
        case OID_DOT11_CURRENT_ADDRESS:
        case OID_DOT11_PERMANENT_ADDRESS:
            return WdiAnswer(Request, Wdi->Mac, 6);
        case OID_DOT11_DESIRED_BSS_TYPE:
            return WdiAnswerNumber(Request, Wdi->DesiredBssType);
        case OID_DOT11_ENUM_BSS_LIST:
            return WdiGiveBssList(Wdi, Request->DATA.QUERY_INFORMATION.InformationBuffer,
                                  Request->DATA.QUERY_INFORMATION.InformationBufferLength,
                                  (PULONG)&Request->DATA.QUERY_INFORMATION.BytesWritten,
                                  (PULONG)&Request->DATA.QUERY_INFORMATION.BytesNeeded);
    }
    return NDIS_STATUS_NOT_SUPPORTED;
}

static
NDIS_STATUS
WdiSet(
    _In_ PWDI_ADAPTER Wdi,
    _In_ PNDIS_OID_REQUEST Request)
{
    PVOID Buffer = Request->DATA.SET_INFORMATION.InformationBuffer;
    ULONG Length = Request->DATA.SET_INFORMATION.InformationBufferLength;

    switch (Request->DATA.SET_INFORMATION.Oid)
    {
        /* These need the card, and time */
        case OID_DOT11_SCAN_REQUEST:
        case OID_DOT11_CONNECT_REQUEST:
        case OID_DOT11_DISCONNECT_REQUEST:
        case OID_DOT11_RESET_REQUEST:
        case OID_DOT11_NIC_POWER_STATE:
        case OID_DOT11_CIPHER_DEFAULT_KEY:
        case OID_DOT11_CIPHER_KEY_MAPPING_KEY:
            if (!WdiQueueWork(Wdi, WdiWorkRequest, Request, 0, NULL, 0))
                return NDIS_STATUS_RESOURCES;
            return NDIS_STATUS_PENDING;

        case OID_GEN_CURRENT_PACKET_FILTER:
        case OID_DOT11_CURRENT_PACKET_FILTER:
            if (Length < sizeof(ULONG))
                return NDIS_STATUS_INVALID_LENGTH;
            Wdi->PacketFilter = *(PULONG)Buffer;
            break;
        case OID_DOT11_CURRENT_OPERATION_MODE:
            if (Length < sizeof(DOT11_CURRENT_OPERATION_MODE))
                return NDIS_STATUS_INVALID_LENGTH;
            if (((PDOT11_CURRENT_OPERATION_MODE)Buffer)->uCurrentOpMode != DOT11_OPERATION_MODE_EXTENSIBLE_STATION)
                return NDIS_STATUS_NOT_SUPPORTED;
            Wdi->OperationMode = DOT11_OPERATION_MODE_EXTENSIBLE_STATION;
            break;
        case OID_DOT11_DESIRED_BSS_TYPE:
            if (Length < sizeof(ULONG))
                return NDIS_STATUS_INVALID_LENGTH;
            Wdi->DesiredBssType = *(DOT11_BSS_TYPE *)Buffer;
            break;
        case OID_DOT11_DESIRED_SSID_LIST:
        {
            PDOT11_SSID_LIST List = Buffer;

            RtlZeroMemory(&Wdi->DesiredSsid, sizeof(Wdi->DesiredSsid));
            if (Length >= sizeof(DOT11_SSID_LIST) && List->uNumOfEntries != 0 && List->SSIDs[0].uSSIDLength <= DOT11_SSID_MAX_LENGTH)
                Wdi->DesiredSsid = List->SSIDs[0];
            break;
        }
        case OID_DOT11_DESIRED_BSSID_LIST:
        {
            PDOT11_BSSID_LIST List = Buffer;

            RtlFillMemory(Wdi->DesiredBssid, 6, 0xFF);
            if (Length >= FIELD_OFFSET(DOT11_BSSID_LIST, BSSIDs) + 6 && List->uNumOfEntries != 0)
                RtlCopyMemory(Wdi->DesiredBssid, List->BSSIDs[0], 6);
            break;
        }
        case OID_DOT11_ENABLED_AUTHENTICATION_ALGORITHM:
        {
            PDOT11_AUTH_ALGORITHM_LIST List = Buffer;

            if (Length < sizeof(*List) || List->uNumOfEntries == 0)
                return NDIS_STATUS_INVALID_LENGTH;
            Wdi->Auth = List->AlgorithmIds[0];
            break;
        }
        case OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM:
        case OID_DOT11_ENABLED_MULTICAST_CIPHER_ALGORITHM:
        {
            PDOT11_CIPHER_ALGORITHM_LIST List = Buffer;

            if (Length < sizeof(*List) || List->uNumOfEntries == 0)
                return NDIS_STATUS_INVALID_LENGTH;
            if (Request->DATA.SET_INFORMATION.Oid == OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM)
                Wdi->UnicastCipher = List->AlgorithmIds[0];
            else
                Wdi->MulticastCipher = List->AlgorithmIds[0];
            break;
        }
        case OID_DOT11_EXCLUDE_UNENCRYPTED:
            if (Length < sizeof(BOOLEAN))
                return NDIS_STATUS_INVALID_LENGTH;
            Wdi->ExcludeUnencrypted = *(PUCHAR)Buffer != 0;
            break;
        case OID_DOT11_FLUSH_BSS_LIST:
        {
            ULONG i;
            KIRQL Irql;

            KeAcquireSpinLock(&Wdi->Lock, &Irql);
            for (i = 0; i < WDI_MAX_BSS; i++)
                WdiForgetBss(&Wdi->Bss[i]);
            KeReleaseSpinLock(&Wdi->Lock, Irql);
            break;
        }
        /* The key of the connection sends, the numbered ones only receive */
        case OID_DOT11_CIPHER_DEFAULT_KEY_ID:
        case OID_GEN_CURRENT_LOOKAHEAD:
        case OID_PNP_SET_POWER:
            break;

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
    Request->DATA.SET_INFORMATION.BytesRead = Length;
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
NTAPI
WdiMiniportOidRequest(
    _In_ NDIS_HANDLE Context,
    _In_ PNDIS_OID_REQUEST Request)
{
    switch (Request->RequestType)
    {
        case NdisRequestQueryInformation:
        case NdisRequestQueryStatistics:
            return WdiQuery(Context, Request);
        case NdisRequestSetInformation:
            return WdiSet(Context, Request);
        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
}

static VOID NTAPI WdiMiniportCancelOidRequest(NDIS_HANDLE Context, PVOID RequestId)
{
}

static VOID NTAPI WdiMiniportCancelSend(NDIS_HANDLE Context, PVOID CancelId)
{
}

/* ==== Start and stop ===================================================== */

static
VOID
NTAPI
WdiOpenAdapterComplete(
    _In_ NDIS_HANDLE MiniportAdapterHandle,
    _In_ NDIS_STATUS CompletionStatus)
{
    PWDI_ADAPTER Wdi = WdiFromHandle(MiniportAdapterHandle);

    if (Wdi == NULL)
        return;
    Wdi->OpenStatus = CompletionStatus;
    KeSetEvent(&Wdi->OpenEvent, IO_NO_INCREMENT, FALSE);
}

static
VOID
NTAPI
WdiCloseAdapterComplete(
    _In_ NDIS_HANDLE MiniportAdapterHandle,
    _In_ NDIS_STATUS CompletionStatus)
{
    PWDI_ADAPTER Wdi = WdiFromHandle(MiniportAdapterHandle);

    if (Wdi != NULL)
        KeSetEvent(&Wdi->CloseEvent, IO_NO_INCREMENT, FALSE);
}

/* The card never sleeps here yet, so nothing waits for these */
static VOID NTAPI WdiIdleConfirm(NDIS_HANDLE MiniportAdapterHandle, NDIS_DEVICE_POWER_STATE State)
{
}

static VOID NTAPI WdiIdleComplete(NDIS_HANDLE MiniportAdapterHandle)
{
}

static
NDIS_STATUS
WdiAskCapabilities(
    _In_ PWDI_ADAPTER Wdi)
{
    PUCHAR Block;
    const UCHAR *Reply;
    ULONG Length;
    WDI_TLV Outer, Tlv;
    NDIS_STATUS Status;

    Status = WdiSendCommand(Wdi, WDI_PORT_ID_ADAPTER, WDI_GET_ADAPTER_CAPABILITIES, WdiNewTransaction(Wdi),
                            NULL, 4096, &Block, &Reply, &Length);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;
    if (Block == NULL)
        return NDIS_STATUS_FAILURE;

    Wdi->Mtu = 1500;
    Status = NDIS_STATUS_INVALID_DATA;
    if (WdiFindTlv(Reply, Length, WDI_TLV_INTERFACE_ATTRIBUTES, &Outer) &&
        WdiFindTlv(Outer.Data, Outer.Length, WDI_TLV_INTERFACE_CAPABILITIES, &Tlv) && Tlv.Length >= 26)
    {
        Wdi->Mtu = min(max(WdiU32(Tlv.Data), 576), 2304);
        Wdi->MaxMulticast = WdiU32(Tlv.Data + 4);
        Wdi->Backfill = (USHORT)((WdiU16(Tlv.Data + 8) + 7) & ~7);
        RtlCopyMemory(Wdi->Mac, Tlv.Data + 10, 6);
        Wdi->MaxTxRate = WdiU32(Tlv.Data + 16);
        Wdi->MaxRxRate = WdiU32(Tlv.Data + 20);
        Wdi->HardwareRadio = Tlv.Data[24] != 0;
        Wdi->SoftwareRadio = Tlv.Data[25] != 0;
        Status = (Wdi->Backfill <= WDI_MAX_BACKFILL) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_NOT_SUPPORTED;
    }

    Wdi->MaxPeers = 1;
    if (WdiFindTlv(Reply, Length, WDI_TLV_DATAPATH_ATTRIBUTES, &Outer) &&
        WdiFindTlv(Outer.Data, Outer.Length, WDI_TLV_DATAPATH_CAPABILITIES, &Tlv) && Tlv.Length >= 18)
    {
        PWDI_TXRX_CAPABILITIES Data = &Wdi->DataCapabilities;

        Data->InterconnectType = (WDI_INTERCONNECT_TYPE)WdiU32(Tlv.Data);
        Wdi->MaxPeers = Tlv.Data[4];
        Data->TransmitCapabilities.TargetPriorityQueueing = Tlv.Data[5] != 0;
        Data->TransmitCapabilities.MaxScatterGatherElementsPerFrame = WdiU16(Tlv.Data + 6);
        Data->TransmitCapabilities.ExplicitSendCompleteFlagRequired = Tlv.Data[8] != 0;
        Data->TransmitCapabilities.MinEffectiveSize = WdiU16(Tlv.Data + 9);
        Data->TransmitCapabilities.FrameSizeGranularity = WdiU16(Tlv.Data + 11);
        Data->ReceiveCapabilities.RxTxForwarding = Tlv.Data[13] != 0;
        Data->ReceiveCapabilities.MaxThroughput = WdiU32(Tlv.Data + 14);
    }
    else
    {
        Status = NDIS_STATUS_INVALID_DATA;
    }
    WdiFree(Block);

    if (Status != NDIS_STATUS_SUCCESS)
    {
        DbgPrint("WDI: the driver's description of its card isn't usable\n");
        return Status;
    }
    DbgPrint("WDI: card %02x:%02x:%02x:%02x:%02x:%02x, up to %lu Mbit/s, radio %s%s, %s queues, backfill %u\n",
             Wdi->Mac[0], Wdi->Mac[1], Wdi->Mac[2], Wdi->Mac[3], Wdi->Mac[4], Wdi->Mac[5], Wdi->MaxTxRate / 1000,
             Wdi->HardwareRadio ? "" : "switched off ", Wdi->SoftwareRadio ? "on" : "off",
             Wdi->DataCapabilities.TransmitCapabilities.TargetPriorityQueueing ? "its own" : "our", Wdi->Backfill);
    return NDIS_STATUS_SUCCESS;
}

static VOID WdiConfigure(PWDI_ADAPTER Wdi)
{
    static const UCHAR Bars[] = { 0, 9, 0,  10, 29, 1,  30, 49, 2,  50, 69, 3,  70, 84, 4,  85, 100, 5 };
    WDI_WRITER Writer;

    WdiWriterInit(&Writer);
    WdiPut(&Writer, WDI_TLV_LINK_QUALITY_BAR_MAP, Bars, sizeof(Bars));
    WdiPutU8(&Writer, WDI_TLV_PLDR_SUPPORT, 0);
    WdiProperty(Wdi, WDI_PORT_ID_ADAPTER, WDI_SET_ADAPTER_CONFIGURATION, &Writer);
}

static
NDIS_STATUS
WdiCreatePort(
    _In_ PWDI_ADAPTER Wdi)
{
    WDI_WRITER Writer;
    PUCHAR Block;
    const UCHAR *Reply;
    ULONG Length;
    WDI_TLV Tlv;
    NDIS_STATUS Status;
    UCHAR Parameters[6] = { WDI_OPERATION_MODE_STA, 0, 0, 0, 0, 0 };

    WdiWriterInit(&Writer);
    WdiPut(&Writer, WDI_TLV_CREATE_PORT_PARAMETERS, Parameters, sizeof(Parameters));
    Status = WdiTask(Wdi, WDI_PORT_ID_ADAPTER, WDI_TASK_CREATE_PORT, WDI_INDICATION_CREATE_PORT_COMPLETE,
                     &Writer, WDI_TIMEOUT_TASK, &Block, &Reply, &Length);
    if (Status == NDIS_STATUS_SUCCESS)
    {
        if (WdiFindTlv(Reply, Length, WDI_TLV_PORT_ATTRIBUTES, &Tlv) && Tlv.Length >= 8)
        {
            RtlCopyMemory(Wdi->Mac, Tlv.Data, 6);
            Wdi->Port = WdiU16(Tlv.Data + 6);
            Wdi->PortCreated = TRUE;
            Wdi->Data.TalTxRxAddPortHandler(Wdi->Tal, Wdi->Port, WDI_OPERATION_MODE_STA);
        }
        else
        {
            Status = NDIS_STATUS_INVALID_DATA;
        }
    }
    WdiFree(Block);
    return Status;
}

static
NDIS_STATUS
WdiDescribe(
    _In_ PWDI_ADAPTER Wdi)
{
    NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES General;

    RtlZeroMemory(&General, sizeof(General));
    General.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES;
    General.Header.Revision = NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES_REVISION_1;
    General.Header.Size = sizeof(General);
    General.MediaType = NdisMediumNative802_11;
    General.PhysicalMediumType = (NDIS_MEDIUM)NdisPhysicalMediumNative802_11;
    General.MtuSize = Wdi->Mtu;
    General.MaxXmitLinkSpeed = Wdi->MaxTxRate * 1000ULL;
    General.MaxRcvLinkSpeed = Wdi->MaxRxRate * 1000ULL;
    General.XmitLinkSpeed = NDIS_LINK_SPEED_UNKNOWN;
    General.RcvLinkSpeed = NDIS_LINK_SPEED_UNKNOWN;
    General.MediaConnectState = MediaConnectStateDisconnected;
    General.MediaDuplexState = MediaDuplexStateFull;
    General.LookaheadSize = Wdi->Mtu;
    General.MacOptions = NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA | NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | NDIS_MAC_OPTION_NO_LOOPBACK;
    General.SupportedPacketFilters = NDIS_PACKET_TYPE_DIRECTED | NDIS_PACKET_TYPE_MULTICAST |
                                     NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_BROADCAST;
    General.MaxMulticastListSize = max(Wdi->MaxMulticast, 32);
    General.MacAddressLength = 6;
    RtlCopyMemory(General.PermanentMacAddress, Wdi->Mac, 6);
    RtlCopyMemory(General.CurrentMacAddress, Wdi->Mac, 6);
    General.AccessType = NET_IF_ACCESS_BROADCAST;
    General.DirectionType = NET_IF_DIRECTION_SENDRECEIVE;
    General.ConnectionType = NET_IF_CONNECTION_DEDICATED;
    General.IfType = IF_TYPE_IEEE80211;
    General.IfConnectorPresent = TRUE;
    General.SupportedOidList = WdiSupportedOids;
    General.SupportedOidListLength = sizeof(WdiSupportedOids);
    return NdisMSetMiniportAttributes((NDIS_HANDLE)Wdi->Handle, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&General);
}

/* Undoes whatever of the start happened, in the opposite order */
static
VOID
WdiTearDown(
    _In_ PWDI_ADAPTER Wdi)
{
    PWDI_DRIVER Driver = Wdi->Driver;
    ULONG i;
    KIRQL Irql;

    if (Wdi->Thread != NULL)
    {
        KeAcquireSpinLock(&Wdi->Lock, &Irql);
        Wdi->Stopping = TRUE;
        KeReleaseSpinLock(&Wdi->Lock, Irql);
        KeSetEvent(&Wdi->WorkEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Wdi->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Wdi->Thread);
        Wdi->Thread = NULL;
    }
    if (Wdi->Operating)
    {
        Wdi->Operating = FALSE;
        if (Driver->Wdi.StopOperationHandler != NULL)
            Driver->Wdi.StopOperationHandler(Wdi->Maker);
    }
    if (Wdi->PortCreated)
    {
        WDI_WRITER Writer;

        WdiDisconnect(Wdi, WDI_ASSOC_STATUS_DISASSOCIATED_BY_HOST);
        WdiWriterInit(&Writer);
        WdiPut(&Writer, WDI_TLV_DELETE_PORT_PARAMETERS, &Wdi->Port, sizeof(Wdi->Port));
        WdiTask(Wdi, WDI_PORT_ID_ADAPTER, WDI_TASK_DELETE_PORT, WDI_INDICATION_DELETE_PORT_COMPLETE, &Writer, WDI_TIMEOUT_TASK, NULL, NULL, NULL);
        Wdi->PortCreated = FALSE;
        Wdi->Data.TalTxRxDeletePortHandler(Wdi->Tal, Wdi->Port);
    }
    WdiDataStop(Wdi);
    WdiDataUninitialize(Wdi);
    if (Wdi->Opened)
    {
        NDIS_STATUS Status = Driver->Wdi.CloseAdapterHandler(Wdi->Maker);

        Wdi->Opened = FALSE;
        if ((Status == NDIS_STATUS_SUCCESS || Status == NDIS_STATUS_PENDING) &&
            !WdiWaitFor(&Wdi->CloseEvent, WDI_TIMEOUT_OPEN))
            DbgPrint("WDI: the driver doesn't close\n");
    }
    if (Wdi->Maker != NULL)
        Driver->Wdi.FreeAdapterHandler(Wdi->Maker);
    Wdi->Maker = NULL;

    for (i = 0; i < WDI_MAX_BSS; i++)
        WdiForgetBss(&Wdi->Bss[i]);
    WdiFree(Wdi->Association);
    Wdi->Ext->WdiAdapter = NULL;

    /* If the driver still holds something of ours, better leave it */
    if (Wdi->Dead || Wdi->FramesOut > 0)
        return;
    WdiFree(Wdi);
}

static
NDIS_STATUS
NTAPI
WdiMiniportInitialize(
    _In_ NDIS_HANDLE NdisMiniportHandle,
    _In_ NDIS_HANDLE MiniportDriverContext,
    _In_ PNDIS_MINIPORT_INIT_PARAMETERS MiniportInitParameters)
{
    PLOGICAL_ADAPTER Handle = (PLOGICAL_ADAPTER)NdisMiniportHandle;
    PNDIS6_ADAPTER_EXT Ext = NDIS6_EXT(Handle);
    PWDI_DRIVER Driver = Ext->DriverBlock->WdiDriver;
    NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES Registration;
    PNDIS_WDI_INIT_PARAMETERS Init;
    HANDLE ThreadHandle;
    PWDI_ADAPTER Wdi;
    NDIS_STATUS Status;
    const char *Step;

    Wdi = WdiAllocate(sizeof(*Wdi));
    if (Wdi == NULL)
        return NDIS_STATUS_RESOURCES;

    Wdi->Handle = Handle;
    Wdi->Ext = Ext;
    Wdi->Driver = Driver;
    KeInitializeSpinLock(&Wdi->Lock);
    KeInitializeEvent(&Wdi->OpenEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Wdi->CloseEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Wdi->CommandLock, SynchronizationEvent, TRUE);
    KeInitializeEvent(&Wdi->TaskEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Wdi->WorkEvent, SynchronizationEvent, FALSE);
    InitializeListHead(&Wdi->WorkList);
    Wdi->OperationMode = DOT11_OPERATION_MODE_EXTENSIBLE_STATION;
    Wdi->DesiredBssType = dot11_BSS_type_infrastructure;
    RtlFillMemory(Wdi->DesiredBssid, 6, 0xFF);
    Wdi->Auth = DOT11_AUTH_ALGO_80211_OPEN;
    Wdi->UnicastCipher = DOT11_CIPHER_ALGO_NONE;
    Wdi->MulticastCipher = DOT11_CIPHER_ALGO_NONE;
    Ext->WdiAdapter = Wdi;

    Init = &Wdi->InitParameters;
    Init->Header.Type = NDIS_OBJECT_TYPE_WDI_INIT_PARAMETERS;
    Init->Header.Revision = NDIS_OBJECT_TYPE_WDI_INIT_PARAMETERS_REVISION_1;
    Init->Header.Size = NDIS_SIZEOF_WDI_INIT_PARAMETERS_REVISION_1;
    Init->WdiVersion = WDI_OUR_VERSION;
    Init->OpenAdapterCompleteHandler = WdiOpenAdapterComplete;
    Init->CloseAdapterCompleteHandler = WdiCloseAdapterComplete;
    Init->UeIdleNotificationConfirm = WdiIdleConfirm;
    Init->UeIdleNotificationComplete = WdiIdleComplete;

    Step = "allocate";
    RtlZeroMemory(&Registration, sizeof(Registration));
    Registration.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES;
    Registration.Header.Revision = NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    Registration.Header.Size = sizeof(Registration);
    Status = Driver->Wdi.AllocateAdapterHandler(NdisMiniportHandle, MiniportDriverContext, MiniportInitParameters, Init, &Registration);
    if (Status != NDIS_STATUS_SUCCESS)
        goto Fail;
    Wdi->Maker = Registration.MiniportAdapterContext;

    /* NDIS calls us from now on, and we the driver */
    Step = "register";
    Registration.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES;
    Registration.MiniportAdapterContext = Wdi;
    Status = NdisMSetMiniportAttributes(NdisMiniportHandle, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&Registration);
    if (Status != NDIS_STATUS_SUCCESS)
        goto Fail;

    Step = "open";
    Status = Driver->Wdi.OpenAdapterHandler(Wdi->Maker, MiniportInitParameters);
    if (Status == NDIS_STATUS_SUCCESS || Status == NDIS_STATUS_PENDING)
        Status = WdiWaitFor(&Wdi->OpenEvent, WDI_TIMEOUT_OPEN) ? Wdi->OpenStatus : NDIS_STATUS_ADAPTER_NOT_READY;
    if (Status != NDIS_STATUS_SUCCESS)
        goto Fail;
    Wdi->Opened = TRUE;

    Step = "prepare packets";
    Status = WdiDataInitialize(Wdi);
    if (Status != NDIS_STATUS_SUCCESS)
        goto Fail;

    Step = "ask the card";
    Status = WdiAskCapabilities(Wdi);
    if (Status != NDIS_STATUS_SUCCESS)
        goto Fail;
    WdiConfigure(Wdi);
    if (!Wdi->SoftwareRadio)
        WdiSetRadio(Wdi, TRUE);

    Step = "start packets";
    Status = WdiDataStart(Wdi);
    if (Status != NDIS_STATUS_SUCCESS)
        goto Fail;

    Step = "create the port";
    Status = WdiCreatePort(Wdi);
    if (Status != NDIS_STATUS_SUCCESS)
        goto Fail;

    Step = "describe";
    Status = WdiDescribe(Wdi);
    if (Status != NDIS_STATUS_SUCCESS)
        goto Fail;

    Step = "thread";
    Status = PsCreateSystemThread(&ThreadHandle, THREAD_ALL_ACCESS, NULL, NULL, NULL, WdiThread, Wdi);
    if (!NT_SUCCESS(Status))
        goto Fail;
    ObReferenceObjectByHandle(ThreadHandle, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&Wdi->Thread, NULL);
    ZwClose(ThreadHandle);

    Step = "start";
    if (Driver->Wdi.StartOperationHandler != NULL)
    {
        Status = Driver->Wdi.StartOperationHandler(Wdi->Maker);
        if (Status != NDIS_STATUS_SUCCESS)
            goto Fail;
    }
    Wdi->Operating = TRUE;
    DbgPrint("WDI: the Wi-Fi card is ready\n");
    return NDIS_STATUS_SUCCESS;

Fail:
    DbgPrint("WDI: the Wi-Fi card doesn't start (%s): 0x%08lx\n", Step, (ULONG)Status);
    if (Status == NDIS_STATUS_SUCCESS || Status == NDIS_STATUS_PENDING)
        Status = NDIS_STATUS_FAILURE;
    WdiTearDown(Wdi);
    Ext->MiniportAdapterContext = NULL;
    return Status;
}

static
VOID
NTAPI
WdiMiniportHalt(
    _In_ NDIS_HANDLE Context,
    _In_ NDIS_HALT_ACTION HaltAction)
{
    WdiTearDown(Context);
}

static
NDIS_STATUS
NTAPI
WdiMiniportPause(
    _In_ NDIS_HANDLE Context,
    _In_ PNDIS_MINIPORT_PAUSE_PARAMETERS Parameters)
{
    PWDI_ADAPTER Wdi = Context;

    WdiDataPause(Wdi);
    if (Wdi->Driver->Wdi.PostPauseHandler != NULL)
        Wdi->Driver->Wdi.PostPauseHandler(Wdi->Maker, Parameters);
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
NTAPI
WdiMiniportRestart(
    _In_ NDIS_HANDLE Context,
    _In_ PNDIS_MINIPORT_RESTART_PARAMETERS Parameters)
{
    PWDI_ADAPTER Wdi = Context;

    Wdi->Running = TRUE;
    if (Wdi->Driver->Wdi.PostRestartHandler != NULL)
        Wdi->Driver->Wdi.PostRestartHandler(Wdi->Maker, Parameters);
    WdiTellLink(Wdi);
    return NDIS_STATUS_SUCCESS;
}

static
VOID
NTAPI
WdiMiniportPnpEvent(
    _In_ NDIS_HANDLE Context,
    _In_ PNET_DEVICE_PNP_EVENT Event)
{
    PWDI_ADAPTER Wdi = Context;

    if (Wdi->Driver->Maker.DevicePnPEventNotifyHandler != NULL)
        Wdi->Driver->Maker.DevicePnPEventNotifyHandler(Wdi->Maker, Event);
}

static
VOID
NTAPI
WdiMiniportShutdown(
    _In_ NDIS_HANDLE Context,
    _In_ NDIS_SHUTDOWN_ACTION ShutdownAction)
{
    PWDI_ADAPTER Wdi = Context;

    Wdi->Running = FALSE;
    if (Wdi->Driver->Maker.ShutdownHandlerEx != NULL)
        Wdi->Driver->Maker.ShutdownHandlerEx(Wdi->Maker, ShutdownAction);
}

/* ==== Registration ======================================================= */

/* Does this code belong to a driver that imports NdisMRegisterWdiMiniportDriver? */
BOOLEAN
WdiIsDriver(
    _In_ PVOID Code)
{
#ifdef _WIN64
    PIMAGE_IMPORT_DESCRIPTOR Import;
    PUCHAR Base;
    ULONG Size;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !RtlPcToFileHeader(Code, (PVOID *)&Base))
        return FALSE;
    Import = RtlImageDirectoryEntryToData(Base, TRUE, IMAGE_DIRECTORY_ENTRY_IMPORT, &Size);

    /* The table may be thrown away once the driver has started */
    if (Import == NULL || !MmIsAddressValid(Import))
        return FALSE;
    for (; Import->Name != 0; Import++)
    {
        PIMAGE_THUNK_DATA Address = (PIMAGE_THUNK_DATA)(Base + Import->FirstThunk);

        for (; MmIsAddressValid(Address) && Address->u1.Function != 0; Address++)
        {
            if (Address->u1.Function == (ULONG_PTR)NdisMRegisterWdiMiniportDriver)
                return TRUE;
        }
    }
#endif
    return FALSE;
}

NDIS_STATUS
NTAPI
NdisMRegisterWdiMiniportDriver(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath,
    _In_opt_ NDIS_HANDLE MiniportDriverContext,
    _In_ PNDIS_MINIPORT_DRIVER_CHARACTERISTICS MiniportDriverCharacteristics,
    _In_ PNDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS MiniportWdiCharacteristics,
    _Out_ PNDIS_HANDLE NdisMiniportDriverHandle)
{
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS Ours;
    PNDIS6_DRIVER_BLOCK Block;
    PWDI_DRIVER Driver;
    NDIS_STATUS Status;

    if (MiniportDriverCharacteristics == NULL || MiniportWdiCharacteristics == NULL || NdisMiniportDriverHandle == NULL)
        return NDIS_STATUS_INVALID_PARAMETER;
    if (MiniportWdiCharacteristics->Header.Type != NDIS_OBJECT_TYPE_MINIPORT_WDI_CHARACTERISTICS ||
        MiniportWdiCharacteristics->Header.Size < NDIS_SIZEOF_MINIPORT_WDI_CHARACTERISTICS_REVISION_1 ||
        MiniportWdiCharacteristics->AllocateAdapterHandler == NULL ||
        MiniportWdiCharacteristics->FreeAdapterHandler == NULL ||
        MiniportWdiCharacteristics->OpenAdapterHandler == NULL ||
        MiniportWdiCharacteristics->CloseAdapterHandler == NULL ||
        MiniportWdiCharacteristics->TalTxRxInitializeHandler == NULL ||
        MiniportWdiCharacteristics->TalTxRxDeinitializeHandler == NULL ||
        MiniportDriverCharacteristics->OidRequestHandler == NULL)
    {
        DbgPrint("WDI: a driver registers without the functions we need\n");
        return NDIS_STATUS_BAD_CHARACTERISTICS;
    }

    Driver = WdiAllocate(sizeof(*Driver));
    if (Driver == NULL)
        return NDIS_STATUS_RESOURCES;
    RtlCopyMemory(&Driver->Maker, MiniportDriverCharacteristics,
                  min(sizeof(Driver->Maker), MiniportDriverCharacteristics->Header.Size));
    RtlCopyMemory(&Driver->Wdi, MiniportWdiCharacteristics, sizeof(Driver->Wdi));

    /* For NDIS the driver is an ordinary one, with our functions */
    Ours = Driver->Maker;
    Ours.SetOptionsHandler = NULL;
    Ours.InitializeHandlerEx = WdiMiniportInitialize;
    Ours.HaltHandlerEx = WdiMiniportHalt;
    Ours.PauseHandler = WdiMiniportPause;
    Ours.RestartHandler = WdiMiniportRestart;
    Ours.OidRequestHandler = WdiMiniportOidRequest;
    Ours.CancelOidRequestHandler = WdiMiniportCancelOidRequest;
    Ours.SendNetBufferListsHandler = WdiSendNetBufferLists;
    Ours.ReturnNetBufferListsHandler = WdiReturnNetBufferLists;
    Ours.CancelSendHandler = WdiMiniportCancelSend;
    Ours.CheckForHangHandlerEx = NULL;
    Ours.ResetHandlerEx = NULL;
    Ours.DevicePnPEventNotifyHandler = WdiMiniportPnpEvent;
    Ours.ShutdownHandlerEx = WdiMiniportShutdown;
    if (Ours.Header.Revision >= NDIS_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2)
    {
        Ours.DirectOidRequestHandler = NULL;
        Ours.CancelDirectOidRequestHandler = NULL;
    }

    Status = Ndis6RegisterMiniportDriverBlock(DriverObject, RegistryPath, MiniportDriverContext, &Ours, TRUE, &Block);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        WdiFree(Driver);
        return Status;
    }
    Block->WdiDriver = Driver;
    Driver->Block = Block;
    *NdisMiniportDriverHandle = (NDIS_HANDLE)Block;
    DbgPrint("WDI: a Wi-Fi driver for WDI 0x%lx registers\n", MiniportWdiCharacteristics->WdiVersion);

    if (Driver->Maker.SetOptionsHandler != NULL)
    {
        Status = Driver->Maker.SetOptionsHandler((NDIS_HANDLE)Block, MiniportDriverContext);
        if (Status != NDIS_STATUS_SUCCESS)
        {
            NdisMDeregisterWdiMiniportDriver((NDIS_HANDLE)Block);
            *NdisMiniportDriverHandle = NULL;
        }
    }
    return Status;
}

VOID
NTAPI
NdisMDeregisterWdiMiniportDriver(
    _In_ NDIS_HANDLE NdisMiniportDriverHandle)
{
    PNDIS6_DRIVER_BLOCK Block = (PNDIS6_DRIVER_BLOCK)NdisMiniportDriverHandle;
    PWDI_DRIVER Driver;

    if (Block == NULL)
        return;
    Driver = Block->WdiDriver;
    NdisMDeregisterMiniportDriver(NdisMiniportDriverHandle);
    WdiFree(Driver);
}
