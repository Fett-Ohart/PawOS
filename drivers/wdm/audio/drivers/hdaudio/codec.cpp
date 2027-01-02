/*
 * PROJECT:     ReactOS HD Audio codec function driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Generic HD Audio codec parser and control
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 *
 * The widget graph parsing loosely follows the model of the Linux kernel
 * generic HDA parser (sound/hda/codecs/generic.c), drastically simplified:
 * every analog output pin that is wired up gets a path to an audio output
 * converter (DAC), all of them play the same stream, and the speakers fall
 * silent while something is plugged into a headphone jack. For recording, the
 * converter (ADC) that reaches the most microphones is used, and a plugged in
 * microphone wins over the built-in one.
 */

#include "driver.h"

#define NDEBUG
#include <debug.h>

class CHDACodec : public IHDACodec,
                  public CUnknown
{
public:
    DECLARE_STD_UNKNOWN();
    DEFINE_STD_CONSTRUCTOR(CHDACodec);
    ~CHDACodec();

    /* IHDACodec */
    STDMETHODIMP_(NTSTATUS) Init(IN PDEVICE_OBJECT DeviceObject);
    STDMETHODIMP_(PHDAUDIO_BUS_INTERFACE) GetBusInterface(void);
    STDMETHODIMP_(UCHAR) GetCodecAddress(void);
    STDMETHODIMP_(NTSTATUS) SetRenderStream(IN UCHAR StreamId, IN USHORT ConverterFormat);
    STDMETHODIMP_(BOOLEAN) HasCapture(void);
    STDMETHODIMP_(NTSTATUS) SetCaptureStream(IN UCHAR StreamId, IN USHORT ConverterFormat);
    STDMETHODIMP_(BOOLEAN) HasVolumeControl(IN BOOLEAN Capture);
    STDMETHODIMP_(void) GetVolumeRange(IN BOOLEAN Capture, OUT PLONG Minimum, OUT PLONG Maximum, OUT PLONG Step);
    STDMETHODIMP_(NTSTATUS) SetVolume(IN BOOLEAN Capture, IN ULONG Channel, IN LONG Level);
    STDMETHODIMP_(LONG) GetVolume(IN BOOLEAN Capture, IN ULONG Channel);
    STDMETHODIMP_(void) SetMute(IN BOOLEAN Capture, IN BOOL Mute);
    STDMETHODIMP_(BOOL) GetMute(IN BOOLEAN Capture);
    STDMETHODIMP_(BOOLEAN) GetOutputJack(IN ULONG Index, OUT PKSJACK_DESCRIPTION Jack);

private:
    NTSTATUS QueryBusInterface(IN PDEVICE_OBJECT DeviceObject);
    NTSTATUS CodecRead(UCHAR Nid, USHORT Verb, USHORT Payload, PULONG Response);
    NTSTATUS CodecWrite(UCHAR Nid, USHORT Verb, USHORT Payload);
    NTSTATUS CodecWrite16(UCHAR Nid, UCHAR Verb, USHORT Payload);
    NTSTATUS CodecRead16(UCHAR Nid, UCHAR Verb, USHORT Payload, PULONG Response);
    ULONG GetParameter(UCHAR Nid, UCHAR Param);
    PHDA_WIDGET GetWidget(UCHAR Nid);
    NTSTATUS ReadConnections(PHDA_WIDGET Widget);
    NTSTATUS ParseCodec(void);
    BOOLEAN FindOutputPathFrom(PHDA_OUTPUT Output, PHDA_WIDGET Widget, BOOLEAN UnusedDacOnly);
    BOOLEAN IsDacUsed(UCHAR Nid);
    BOOLEAN AddOutput(PHDA_WIDGET Pin);
    NTSTATUS FindOutputs(void);
    NTSTATUS EnableOutput(PHDA_OUTPUT Output);
    void SetOutputAmp(PHDA_OUTPUT Output, ULONG Channel);
    void SilenceOutput(PHDA_OUTPUT Output, BOOLEAN Silent);
    ULONG CountInputs(PHDA_WIDGET Widget, ULONG Depth);
    BOOLEAN FindInputPathFrom(PHDA_INPUT Input, PHDA_WIDGET Widget, UCHAR Pin);
    void FindInputs(void);
    void EnableInput(PHDA_INPUT Input);
    void SelectInput(ULONG Index);
    void SetInputAmp(ULONG Channel);
    ULONG GetOutAmpCaps(PHDA_WIDGET Widget);
    ULONG GetInAmpCaps(PHDA_WIDGET Widget);
    NTSTATUS SetConverter(UCHAR Nid, UCHAR StreamId, USHORT ConverterFormat);
    void PowerUp(PHDA_WIDGET Widget);
    void PowerUpGroup(void);

    USHORT ReadCoef(UCHAR Nid, USHORT Index);
    void WriteCoef(UCHAR Nid, USHORT Index, USHORT Value);
    void UpdateCoef(UCHAR Nid, USHORT Index, USHORT Mask, USHORT Bits);
    void PrepareRealtek(void);
    void StartRealtek(void);

    BOOLEAN CanSense(PHDA_WIDGET Pin);
    BOOLEAN IsPlugged(UCHAR Nid);
    void WatchJack(UCHAR Nid);
    void UpdateJacks(BOOLEAN Force);
    NTSTATUS StartWatching(void);
    static VOID NTAPI JackEvent(HDAUDIO_CODEC_RESPONSE Response, PVOID Context);
    static VOID NTAPI JackThread(PVOID Context);

    void Lock(void) { KeWaitForSingleObject(&m_Lock, Executive, KernelMode, FALSE, NULL); }
    void Unlock(void) { KeReleaseMutex(&m_Lock, FALSE); }

    HDAUDIO_BUS_INTERFACE m_BusInterface;
    BOOLEAN m_HaveBusInterface;

    /* One conversation with the codec at a time. Can be taken again by its owner. */
    KMUTEX m_Lock;

    UCHAR m_CodecAddress;
    UCHAR m_AfgNid;
    ULONG m_VendorId;

    PHDA_WIDGET m_Widgets;
    ULONG m_WidgetCount;

    HDA_OUTPUT m_Outputs[HDA_MAX_OUTPUTS];
    ULONG m_OutputCount;
    PHDA_OUTPUT m_VolumeOutput;     /* the one whose range we report */

    HDA_INPUT m_Inputs[HDA_MAX_INPUTS];
    ULONG m_InputCount;
    ULONG m_CurrentInput;
    UCHAR m_AdcNid;
    ULONG m_AdcAmpCaps;

    /* volume state, 16.16 dB per channel */
    LONG m_VolumeLevel[2];
    BOOL m_Muted;
    LONG m_CaptureLevel[2];
    BOOL m_CaptureMuted;

    /* headphone and microphone jacks */
    KEVENT m_JackEvent;
    PETHREAD m_JackThread;
    volatile BOOLEAN m_Stopping;
    BOOLEAN m_HaveEventTag;
    UCHAR m_EventTag;
    BOOLEAN m_AnyJack;
};

/*****************************************************************************
 * NewHDACodec
 */
NTSTATUS
NewHDACodec(
    OUT PUNKNOWN *Unknown,
    IN PUNKNOWN UnknownOuter OPTIONAL,
    IN POOL_TYPE PoolType)
{
    PAGED_CODE();
    STD_CREATE_BODY_WITH_TAG_(CHDACodec, Unknown, UnknownOuter, PoolType,
                              HDA_POOL_TAG, PUNKNOWN);
}

CHDACodec::~CHDACodec()
{
    PAGED_CODE();

    if (m_JackThread)
    {
        m_Stopping = TRUE;
        KeSetEvent(&m_JackEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(m_JackThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(m_JackThread);
        m_JackThread = NULL;
    }

    if (m_HaveEventTag)
    {
        m_BusInterface.UnregisterEventCallback(m_BusInterface.Context, m_EventTag);
        m_HaveEventTag = FALSE;
        /* one may still be on its way to us */
        KeFlushQueuedDpcs();
    }

    if (m_Widgets)
    {
        ExFreePoolWithTag(m_Widgets, HDA_POOL_TAG);
        m_Widgets = NULL;
    }

    if (m_HaveBusInterface && m_BusInterface.InterfaceDereference)
    {
        m_BusInterface.InterfaceDereference(m_BusInterface.Context);
        m_HaveBusInterface = FALSE;
    }
}

STDMETHODIMP_(NTSTATUS)
CHDACodec::NonDelegatingQueryInterface(
    IN REFIID Interface,
    OUT PVOID *Object)
{
    PAGED_CODE();

    if (IsEqualGUIDAligned(Interface, IID_IUnknown))
    {
        *Object = PVOID(PUNKNOWN(PHDACODEC(this)));
    }
    else if (IsEqualGUIDAligned(Interface, IID_IHDACodec))
    {
        *Object = PVOID(PHDACODEC(this));
    }
    else
    {
        *Object = NULL;
        return STATUS_INVALID_PARAMETER;
    }

    PUNKNOWN(*Object)->AddRef();
    return STATUS_SUCCESS;
}

/*****************************************************************************
 * CHDACodec::QueryBusInterface
 *****************************************************************************
 * Sends IRP_MN_QUERY_INTERFACE for GUID_HDAUDIO_BUS_INTERFACE to the lower
 * device stack (the HDAUDIO bus PDO). Must be called at PASSIVE_LEVEL after
 * the lower stack has been started.
 */
NTSTATUS
CHDACodec::QueryBusInterface(
    IN PDEVICE_OBJECT DeviceObject)
{
    PDEVICE_OBJECT LowerDevice;
    PIO_STACK_LOCATION IoStack;
    IO_STATUS_BLOCK IoStatus;
    KEVENT Event;
    PIRP Irp;
    NTSTATUS Status;

    PAGED_CODE();

    LowerDevice = IoGetLowerDeviceObject(DeviceObject);
    if (!LowerDevice)
        return STATUS_NO_SUCH_DEVICE;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_PNP,
                                       LowerDevice,
                                       NULL,
                                       0,
                                       NULL,
                                       &Event,
                                       &IoStatus);
    if (!Irp)
    {
        ObDereferenceObject(LowerDevice);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* PnP IRPs must be initialized to STATUS_NOT_SUPPORTED */
    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;

    IoStack = IoGetNextIrpStackLocation(Irp);
    IoStack->MajorFunction = IRP_MJ_PNP;
    IoStack->MinorFunction = IRP_MN_QUERY_INTERFACE;
    IoStack->Parameters.QueryInterface.InterfaceType = &GUID_HDAUDIO_BUS_INTERFACE;
    IoStack->Parameters.QueryInterface.Size = sizeof(HDAUDIO_BUS_INTERFACE);
    IoStack->Parameters.QueryInterface.Version = 0x0100;
    IoStack->Parameters.QueryInterface.Interface = (PINTERFACE)&m_BusInterface;
    IoStack->Parameters.QueryInterface.InterfaceSpecificData = NULL;

    Status = IoCallDriver(LowerDevice, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }

    ObDereferenceObject(LowerDevice);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("HDAUDIO: failed to query HDAUDIO_BUS_INTERFACE: 0x%lx\n", Status);
        return Status;
    }

    if (!m_BusInterface.TransferCodecVerbs ||
        !m_BusInterface.AllocateRenderDmaEngine ||
        !m_BusInterface.AllocateCaptureDmaEngine ||
        !m_BusInterface.AllocateDmaBuffer ||
        !m_BusInterface.FreeDmaBuffer ||
        !m_BusInterface.FreeDmaEngine ||
        !m_BusInterface.SetDmaEngineState ||
        !m_BusInterface.GetLinkPositionRegister ||
        !m_BusInterface.GetResourceInformation)
    {
        DPRINT1("HDAUDIO: bus interface is incomplete\n");
        return STATUS_NOT_SUPPORTED;
    }

    if (m_BusInterface.InterfaceReference)
        m_BusInterface.InterfaceReference(m_BusInterface.Context);
    m_HaveBusInterface = TRUE;

    return STATUS_SUCCESS;
}

/*****************************************************************************
 * Verb helpers
 */
NTSTATUS
CHDACodec::CodecRead(
    UCHAR Nid,
    USHORT Verb,
    USHORT Payload,
    PULONG Response)
{
    HDAUDIO_CODEC_TRANSFER Transfer;
    NTSTATUS Status;

    RtlZeroMemory(&Transfer, sizeof(Transfer));
    Transfer.Output.Verb8.CodecAddress = m_CodecAddress;
    Transfer.Output.Verb8.Node = Nid;
    Transfer.Output.Verb8.VerbId = Verb;
    Transfer.Output.Verb8.Data = (UCHAR)Payload;

    Lock();
    Status = m_BusInterface.TransferCodecVerbs(m_BusInterface.Context,
                                               1, &Transfer, NULL, NULL);
    Unlock();
    if (!NT_SUCCESS(Status))
        return Status;

    if (!Transfer.Input.IsValid)
        return STATUS_IO_DEVICE_ERROR;

    if (Response)
        *Response = Transfer.Input.Response;

    return STATUS_SUCCESS;
}

NTSTATUS
CHDACodec::CodecWrite(
    UCHAR Nid,
    USHORT Verb,
    USHORT Payload)
{
    return CodecRead(Nid, Verb, Payload, NULL);
}

NTSTATUS
CHDACodec::CodecWrite16(
    UCHAR Nid,
    UCHAR Verb,
    USHORT Payload)
{
    return CodecRead16(Nid, Verb, Payload, NULL);
}

NTSTATUS
CHDACodec::CodecRead16(
    UCHAR Nid,
    UCHAR Verb,
    USHORT Payload,
    PULONG Response)
{
    HDAUDIO_CODEC_TRANSFER Transfer;
    NTSTATUS Status;

    RtlZeroMemory(&Transfer, sizeof(Transfer));
    Transfer.Output.Verb16.CodecAddress = m_CodecAddress;
    Transfer.Output.Verb16.Node = Nid;
    Transfer.Output.Verb16.VerbId = Verb;
    Transfer.Output.Verb16.Data = Payload;

    Lock();
    Status = m_BusInterface.TransferCodecVerbs(m_BusInterface.Context,
                                               1, &Transfer, NULL, NULL);
    Unlock();
    if (!NT_SUCCESS(Status))
        return Status;

    if (!Transfer.Input.IsValid)
        return STATUS_IO_DEVICE_ERROR;

    if (Response)
        *Response = Transfer.Input.Response;

    return STATUS_SUCCESS;
}

ULONG
CHDACodec::GetParameter(
    UCHAR Nid,
    UCHAR Param)
{
    ULONG Response = 0;

    if (!NT_SUCCESS(CodecRead(Nid, HDA_VERB_GET_PARAMETERS, Param, &Response)))
        return 0;

    return Response;
}

PHDA_WIDGET
CHDACodec::GetWidget(
    UCHAR Nid)
{
    ULONG i;

    for (i = 0; i < m_WidgetCount; i++)
    {
        if (m_Widgets[i].Nid == Nid)
            return &m_Widgets[i];
    }

    return NULL;
}

/*****************************************************************************
 * CHDACodec::ReadConnections
 *****************************************************************************
 * Reads the connection list of a widget, expanding range entries.
 * See Intel HDA spec 7.3.3.3 / 7.1.2 (short and long form entries).
 */
NTSTATUS
CHDACodec::ReadConnections(
    PHDA_WIDGET Widget)
{
    ULONG ListLength;
    ULONG EntriesPerResponse;
    ULONG EntryBits, EntryMask, RangeBit;
    ULONG Count, i;
    ULONG PrevNid = 0;

    Widget->ConnCount = 0;

    if (!(Widget->Caps & HDA_WCAP_CONN_LIST))
        return STATUS_SUCCESS;

    ListLength = GetParameter(Widget->Nid, HDA_PAR_CONNLIST_LEN);
    Count = ListLength & HDA_CLIST_LEN_MASK;
    if (Count == 0)
        return STATUS_SUCCESS;

    if (ListLength & HDA_CLIST_LONG)
    {
        EntriesPerResponse = 2;
        EntryBits = 16;
        EntryMask = 0x7fff;
        RangeBit = 0x8000;
    }
    else
    {
        EntriesPerResponse = 4;
        EntryBits = 8;
        EntryMask = 0x7f;
        RangeBit = 0x80;
    }

    for (i = 0; i < Count; i += EntriesPerResponse)
    {
        ULONG Response, j;

        if (!NT_SUCCESS(CodecRead(Widget->Nid, HDA_VERB_GET_CONNECT_LIST,
                                  (USHORT)i, &Response)))
            return STATUS_IO_DEVICE_ERROR;

        for (j = 0; j < EntriesPerResponse && (i + j) < Count; j++)
        {
            ULONG Entry = (Response >> (j * EntryBits)) & (EntryMask | RangeBit);
            ULONG Nid = Entry & EntryMask;

            if (Entry & RangeBit)
            {
                /* range entry: previous entry .. this entry */
                ULONG n;

                if (PrevNid == 0 || Nid < PrevNid)
                    continue;

                for (n = PrevNid + 1; n <= Nid; n++)
                {
                    if (Widget->ConnCount >= HDA_MAX_CONNECTIONS)
                        break;
                    Widget->Connections[Widget->ConnCount++] = (UCHAR)n;
                }
            }
            else if (Nid != 0)
            {
                if (Widget->ConnCount < HDA_MAX_CONNECTIONS)
                    Widget->Connections[Widget->ConnCount++] = (UCHAR)Nid;
            }

            PrevNid = Nid;
        }
    }

    return STATUS_SUCCESS;
}

/*****************************************************************************
 * Pins some makers left out of the codec's own list, from Linux 7.4
 * (sound/hda/codecs/realtek/alc269.c). Codec, PC, pin, what is really there.
 */
static const struct
{
    ULONG VendorId;
    ULONG SubsystemId;
    UCHAR Pin;
    ULONG DefConfig;
} MissingPins[] =
{
    /* the microphone of a headset in the combined jack */
    { 0x10ec0256, 0x104318b1, 0x19, 0x03a11020 },   /* ASUS MJ401TA */
    { 0x10ec0256, 0x104318f1, 0x19, 0x03a11020 },   /* ASUS TUF FX505DT */
    { 0x10ec0235, 0x104318f1, 0x19, 0x03a11020 },   /* the same, as its chip really answers */
    { 0x10ec0256, 0x1d721901, 0x19, 0x03a11020 },   /* RedmiBook 14 */
    { 0x10ec0256, 0x1d721945, 0x19, 0x03a11020 },   /* Redmi G */
};

/*****************************************************************************
 * CHDACodec::ParseCodec
 *****************************************************************************
 * Walks the audio function group and caches all widgets.
 */
NTSTATUS
CHDACodec::ParseCodec(void)
{
    ULONG NodeCount;
    ULONG StartNid, NumNodes;
    ULONG VendorId;
    ULONG SubsystemId = 0;
    ULONG i, j;

    PAGED_CODE();

    m_BusInterface.GetResourceInformation(m_BusInterface.Context,
                                          &m_CodecAddress,
                                          &m_AfgNid);

    VendorId = GetParameter(0, HDA_PAR_VENDOR_ID);
    m_VendorId = VendorId;

    if (m_AfgNid == 0)
    {
        /* fall back: search the root node's children for the AFG */
        ULONG RootNodes = GetParameter(0, HDA_PAR_NODE_COUNT);
        ULONG FgStart = (RootNodes >> 16) & 0xff;
        ULONG FgCount = RootNodes & 0xff;

        for (i = 0; i < FgCount; i++)
        {
            ULONG FuncType = GetParameter((UCHAR)(FgStart + i), HDA_PAR_FUNCTION_TYPE);
            if ((FuncType & 0xff) == HDA_GRP_AUDIO_FUNCTION)
            {
                m_AfgNid = (UCHAR)(FgStart + i);
                break;
            }
        }
    }

    if (m_AfgNid == 0)
    {
        DPRINT1("HDAUDIO: no audio function group found (codec %u, vendor 0x%08lx)\n",
                m_CodecAddress, VendorId);
        return STATUS_NOT_SUPPORTED;
    }

    PowerUpGroup();
    CodecRead(m_AfgNid, HDA_VERB_GET_SUBSYSTEM_ID, 0, &SubsystemId);

    NodeCount = GetParameter(m_AfgNid, HDA_PAR_NODE_COUNT);
    StartNid = (NodeCount >> 16) & 0xff;
    NumNodes = NodeCount & 0xff;

    DPRINT1("HDAUDIO: codec %u vendor 0x%08lx PC 0x%08lx AFG %u, widgets %lu..%lu\n",
            m_CodecAddress, VendorId, SubsystemId, m_AfgNid, StartNid, StartNid + NumNodes - 1);

    if (NumNodes == 0 || NumNodes > HDA_MAX_WIDGETS)
        return STATUS_NOT_SUPPORTED;

    m_Widgets = (PHDA_WIDGET)ExAllocatePoolZero(NonPagedPool,
                                                NumNodes * sizeof(HDA_WIDGET),
                                                HDA_POOL_TAG);
    if (!m_Widgets)
        return STATUS_INSUFFICIENT_RESOURCES;

    m_WidgetCount = NumNodes;

    for (i = 0; i < NumNodes; i++)
    {
        PHDA_WIDGET Widget = &m_Widgets[i];

        Widget->Nid = (UCHAR)(StartNid + i);
        Widget->Caps = GetParameter(Widget->Nid, HDA_PAR_AUDIO_WIDGET_CAP);

        if (HDA_WCAP_TYPE(Widget->Caps) == HDA_WID_PIN)
        {
            Widget->PinCaps = GetParameter(Widget->Nid, HDA_PAR_PIN_CAP);

            if (!NT_SUCCESS(CodecRead(Widget->Nid, HDA_VERB_GET_CONFIG_DEFAULT,
                                      0, &Widget->DefConfig)))
                Widget->DefConfig = 0;

            for (j = 0; j < RTL_NUMBER_OF(MissingPins); j++)
            {
                if (MissingPins[j].VendorId == VendorId &&
                    MissingPins[j].SubsystemId == SubsystemId &&
                    MissingPins[j].Pin == Widget->Nid)
                {
                    Widget->DefConfig = MissingPins[j].DefConfig;
                }
            }
        }

        ReadConnections(Widget);

        DPRINT1("HDAUDIO: widget %u type %lu caps 0x%08lx pincaps 0x%08lx defcfg 0x%08lx conns %u\n",
               Widget->Nid, HDA_WCAP_TYPE(Widget->Caps), Widget->Caps,
               Widget->PinCaps, Widget->DefConfig, Widget->ConnCount);
    }

    return STATUS_SUCCESS;
}

/*****************************************************************************
 * CHDACodec::FindOutputPathFrom
 *****************************************************************************
 * Depth-first search from an output pin (already in Output->Path) towards an
 * audio output converter. Digital widgets are skipped.
 */
BOOLEAN
CHDACodec::FindOutputPathFrom(
    PHDA_OUTPUT Output,
    PHDA_WIDGET Widget,
    BOOLEAN UnusedDacOnly)
{
    USHORT i;

    if (Output->PathLength >= HDA_MAX_PATH_LENGTH)
        return FALSE;

    /* first pass: directly connected DACs */
    for (i = 0; i < Widget->ConnCount; i++)
    {
        PHDA_WIDGET Conn = GetWidget(Widget->Connections[i]);

        if (!Conn || (Conn->Caps & HDA_WCAP_DIGITAL))
            continue;

        if (HDA_WCAP_TYPE(Conn->Caps) == HDA_WID_AUD_OUT &&
            !(UnusedDacOnly && IsDacUsed(Conn->Nid)))
        {
            Output->Path[Output->PathLength++] = Conn->Nid;
            return TRUE;
        }
    }

    /* second pass: recurse through mixers and selectors */
    for (i = 0; i < Widget->ConnCount; i++)
    {
        PHDA_WIDGET Conn = GetWidget(Widget->Connections[i]);
        ULONG Type;

        if (!Conn || (Conn->Caps & HDA_WCAP_DIGITAL))
            continue;

        Type = HDA_WCAP_TYPE(Conn->Caps);
        if (Type != HDA_WID_AUD_MIX && Type != HDA_WID_AUD_SEL)
            continue;

        Output->Path[Output->PathLength++] = Conn->Nid;
        if (FindOutputPathFrom(Output, Conn, UnusedDacOnly))
            return TRUE;
        Output->PathLength--;
    }

    return FALSE;
}

BOOLEAN
CHDACodec::IsDacUsed(
    UCHAR Nid)
{
    ULONG i;

    for (i = 0; i < m_OutputCount; i++)
    {
        if (m_Outputs[i].Dac == Nid)
            return TRUE;
    }
    return FALSE;
}

/*****************************************************************************
 * CHDACodec::AddOutput
 *****************************************************************************
 * Finds a way from a DAC to this pin. One of its own if there's one left, so
 * that its loudness doesn't hang on another pin's.
 */
BOOLEAN
CHDACodec::AddOutput(
    PHDA_WIDGET Pin)
{
    PHDA_OUTPUT Output = &m_Outputs[m_OutputCount];
    ULONG i;

    RtlZeroMemory(Output, sizeof(*Output));
    Output->Path[0] = Pin->Nid;
    Output->PathLength = 1;
    if (!FindOutputPathFrom(Output, Pin, TRUE))
    {
        Output->PathLength = 1;
        if (!FindOutputPathFrom(Output, Pin, FALSE))
            return FALSE;
    }

    Output->Pin = Pin->Nid;
    Output->Dac = Output->Path[Output->PathLength - 1];
    Output->Device = (UCHAR)HDA_DEFCFG_DEVICE(Pin->DefConfig);
    Output->CanSense = CanSense(Pin);

    /* Volume: the finest amplifier on the way. Mute: the one closest to the pin. */
    for (i = 0; i < Output->PathLength; i++)
    {
        PHDA_WIDGET Widget = GetWidget(Output->Path[i]);
        ULONG Caps = GetOutAmpCaps(Widget);

        if (HDA_AMPCAP_NUM_STEPS(Caps) > HDA_AMPCAP_NUM_STEPS(Output->VolumeCaps))
        {
            Output->VolumeNid = Widget->Nid;
            Output->VolumeCaps = Caps;
        }
        if ((Caps & HDA_AMPCAP_MUTE) && !Output->MuteNid)
        {
            Output->MuteNid = Widget->Nid;
            Output->MuteCaps = Caps;
        }
    }

    DPRINT1("HDAUDIO: output %lu: pin 0x%x (%s, %s) <- DAC 0x%x, volume at 0x%x, mute at 0x%x\n",
            m_OutputCount, Output->Pin,
            Output->Device == HDA_JACK_SPEAKER ? "speaker" :
            Output->Device == HDA_JACK_HP_OUT ? "headphones" : "line out",
            Output->CanSense ? "can tell if plugged" : "always there",
            Output->Dac, Output->VolumeNid, Output->MuteNid);

    m_OutputCount++;
    return TRUE;
}

/*****************************************************************************
 * CHDACodec::FindOutputs
 *****************************************************************************
 * Every analog output that's wired up plays the same sound. Speakers get their
 * DAC first, they usually have the least choice.
 */
NTSTATUS
CHDACodec::FindOutputs(void)
{
    static const UCHAR Order[] =
        { HDA_JACK_SPEAKER, HDA_JACK_LINE_OUT, HDA_JACK_HP_OUT };
    BOOLEAN Any = FALSE;
    ULONG p, i;

    PAGED_CODE();

    for (p = 0; p < RTL_NUMBER_OF(Order); p++)
    {
        for (i = 0; i < m_WidgetCount && m_OutputCount < HDA_MAX_OUTPUTS; i++)
        {
            PHDA_WIDGET Widget = &m_Widgets[i];

            if (HDA_WCAP_TYPE(Widget->Caps) == HDA_WID_PIN &&
                !(Widget->Caps & HDA_WCAP_DIGITAL) &&
                (Widget->PinCaps & HDA_PINCAP_OUT) &&
                HDA_DEFCFG_PORT_CONN(Widget->DefConfig) != HDA_PORT_CONN_NONE &&
                HDA_DEFCFG_DEVICE(Widget->DefConfig) == Order[p])
            {
                Any = TRUE;
                AddOutput(Widget);
            }
        }
    }

    if (!Any)
    {
        DPRINT1("HDAUDIO: nothing but digital outputs, like in graphics chips\n");
        return STATUS_NO_MATCH;
    }

    if (!m_OutputCount)
    {
        DPRINT1("HDAUDIO: no analog output path found\n");
        return STATUS_NOT_SUPPORTED;
    }

    for (i = 0; i < m_OutputCount; i++)
    {
        if (m_Outputs[i].VolumeNid)
        {
            m_VolumeOutput = &m_Outputs[i];
            break;
        }
    }
    return STATUS_SUCCESS;
}

/*****************************************************************************
 * Microphones
 */
ULONG
CHDACodec::CountInputs(
    PHDA_WIDGET Widget,
    ULONG Depth)
{
    ULONG Count = 0;
    USHORT i;

    if (Depth >= HDA_MAX_PATH_LENGTH)
        return 0;

    for (i = 0; i < Widget->ConnCount; i++)
    {
        PHDA_WIDGET Conn = GetWidget(Widget->Connections[i]);
        ULONG Type;

        if (!Conn)
            continue;

        Type = HDA_WCAP_TYPE(Conn->Caps);
        if (Type == HDA_WID_PIN)
        {
            if ((Conn->PinCaps & HDA_PINCAP_IN) &&
                HDA_DEFCFG_PORT_CONN(Conn->DefConfig) != HDA_PORT_CONN_NONE &&
                HDA_DEFCFG_DEVICE(Conn->DefConfig) == HDA_JACK_MIC_IN)
            {
                Count++;
            }
        }
        else if (Type == HDA_WID_AUD_MIX || Type == HDA_WID_AUD_SEL)
        {
            Count += CountInputs(Conn, Depth + 1);
        }
    }
    return Count;
}

BOOLEAN
CHDACodec::FindInputPathFrom(
    PHDA_INPUT Input,
    PHDA_WIDGET Widget,
    UCHAR Pin)
{
    USHORT i;

    if (Input->PathLength >= HDA_MAX_PATH_LENGTH)
        return FALSE;

    for (i = 0; i < Widget->ConnCount; i++)
    {
        PHDA_WIDGET Conn = GetWidget(Widget->Connections[i]);
        ULONG Type;

        if (!Conn)
            continue;

        Type = HDA_WCAP_TYPE(Conn->Caps);
        if (Conn->Nid != Pin && Type != HDA_WID_AUD_MIX && Type != HDA_WID_AUD_SEL)
            continue;

        Input->Path[Input->PathLength] = Conn->Nid;
        Input->Index[Input->PathLength - 1] = (UCHAR)i;
        Input->PathLength++;
        if (Conn->Nid == Pin || FindInputPathFrom(Input, Conn, Pin))
            return TRUE;
        Input->PathLength--;
    }
    return FALSE;
}

void
CHDACodec::FindInputs(void)
{
    PHDA_WIDGET Adc = NULL;
    ULONG Best = 0, i;

    PAGED_CODE();

    for (i = 0; i < m_WidgetCount; i++)
    {
        PHDA_WIDGET Widget = &m_Widgets[i];
        ULONG Count;

        if (HDA_WCAP_TYPE(Widget->Caps) != HDA_WID_AUD_IN || (Widget->Caps & HDA_WCAP_DIGITAL))
            continue;

        Count = CountInputs(Widget, 0);
        if (Count > Best)
        {
            Best = Count;
            Adc = Widget;
        }
    }

    if (!Adc)
    {
        DPRINT1("HDAUDIO: no microphone\n");
        return;
    }

    for (i = 0; i < m_WidgetCount && m_InputCount < HDA_MAX_INPUTS; i++)
    {
        PHDA_WIDGET Widget = &m_Widgets[i];
        PHDA_INPUT Input = &m_Inputs[m_InputCount];

        if (HDA_WCAP_TYPE(Widget->Caps) != HDA_WID_PIN ||
            !(Widget->PinCaps & HDA_PINCAP_IN) ||
            HDA_DEFCFG_PORT_CONN(Widget->DefConfig) == HDA_PORT_CONN_NONE ||
            HDA_DEFCFG_DEVICE(Widget->DefConfig) != HDA_JACK_MIC_IN)
        {
            continue;
        }

        RtlZeroMemory(Input, sizeof(*Input));
        Input->Path[0] = Adc->Nid;
        Input->PathLength = 1;
        if (!FindInputPathFrom(Input, Adc, Widget->Nid))
            continue;

        Input->Pin = Widget->Nid;
        Input->CanSense = CanSense(Widget);
        DPRINT1("HDAUDIO: microphone %lu: pin 0x%x (%s) -> ADC 0x%x\n",
                m_InputCount, Input->Pin,
                Input->CanSense ? "can tell if plugged" : "always there", Adc->Nid);
        m_InputCount++;
    }

    if (m_InputCount)
    {
        m_AdcNid = Adc->Nid;
        m_AdcAmpCaps = GetInAmpCaps(Adc);
    }
}

ULONG
CHDACodec::GetOutAmpCaps(
    PHDA_WIDGET Widget)
{
    if (!(Widget->Caps & HDA_WCAP_OUT_AMP))
        return 0;

    if (Widget->Caps & HDA_WCAP_AMP_OVRD)
        return GetParameter(Widget->Nid, HDA_PAR_AMP_OUT_CAP);

    return GetParameter(m_AfgNid, HDA_PAR_AMP_OUT_CAP);
}

ULONG
CHDACodec::GetInAmpCaps(
    PHDA_WIDGET Widget)
{
    if (!(Widget->Caps & HDA_WCAP_IN_AMP))
        return 0;

    if (Widget->Caps & HDA_WCAP_AMP_OVRD)
        return GetParameter(Widget->Nid, HDA_PAR_AMP_IN_CAP);

    return GetParameter(m_AfgNid, HDA_PAR_AMP_IN_CAP);
}

static void
SleepMs(
    ULONG Milliseconds)
{
    LARGE_INTEGER Interval;

    Interval.QuadPart = -10000LL * Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

void
CHDACodec::PowerUp(
    PHDA_WIDGET Widget)
{
    if (Widget->Caps & HDA_WCAP_POWER)
        CodecWrite(Widget->Nid, HDA_VERB_SET_POWER_STATE, HDA_PWRST_D0);
}

/* The rest of the codec only answers properly once the function group is awake */
void
CHDACodec::PowerUpGroup(void)
{
    ULONG State, i;

    for (i = 0; i < 50; i++)
    {
        /* the first command may only wake it up, so ask again */
        if (i % 10 == 0)
            CodecWrite(m_AfgNid, HDA_VERB_SET_POWER_STATE, HDA_PWRST_D0);
        if (NT_SUCCESS(CodecRead(m_AfgNid, HDA_VERB_GET_POWER_STATE, 0, &State)) &&
            ((State >> 4) & 0xf) == HDA_PWRST_D0)
        {
            return;
        }
        SleepMs(10);
    }
    DPRINT1("HDAUDIO: codec %u doesn't say that it's awake\n", m_CodecAddress);
}

/*****************************************************************************
 * Realtek
 *****************************************************************************
 * Their codecs keep settings of their own behind widget 0x20. Without some of
 * these the speaker amplifier stays off or headphones sound thin. The values
 * are those of Linux 7.4, sound/hda/codecs/realtek.
 */
#define REALTEK_COEF_NID    0x20

USHORT
CHDACodec::ReadCoef(
    UCHAR Nid,
    USHORT Index)
{
    ULONG Value = 0;

    CodecWrite16(Nid, HDA_VERB16_SET_COEF_INDEX, Index);
    CodecRead16(Nid, HDA_VERB16_GET_PROC_COEF, 0, &Value);
    return (USHORT)Value;
}

void
CHDACodec::WriteCoef(
    UCHAR Nid,
    USHORT Index,
    USHORT Value)
{
    CodecWrite16(Nid, HDA_VERB16_SET_COEF_INDEX, Index);
    CodecWrite16(Nid, HDA_VERB16_SET_PROC_COEF, Value);
}

void
CHDACodec::UpdateCoef(
    UCHAR Nid,
    USHORT Index,
    USHORT Mask,
    USHORT Bits)
{
    USHORT Old = ReadCoef(Nid, Index);

    /* All ones is what a codec says that doesn't have it */
    if (Old != 0xffff)
        WriteCoef(Nid, Index, (USHORT)((Old & ~Mask) | Bits));
}

/* Before the outputs are switched on: let the pins control the amplifiers */
void
CHDACodec::PrepareRealtek(void)
{
    if ((m_VendorId >> 16) != 0x10ec)
        return;

    switch (m_VendorId & 0xffff)
    {
        case 0x0262:
            UpdateCoef(REALTEK_COEF_NID, 0x07, 0, 1 << 5);
            break;

        case 0x0267:
        case 0x0268:
            UpdateCoef(REALTEK_COEF_NID, 0x07, 0, 1 << 13);
            break;

        case 0x0269:
        {
            USHORT Version = ReadCoef(REALTEK_COEF_NID, 0) & 0xf0;

            if (Version == 0x10)
                UpdateCoef(REALTEK_COEF_NID, 0x0d, 0, 1 << 14);
            else if (Version == 0x20)
                UpdateCoef(REALTEK_COEF_NID, 0x04, 1 << 15, 0);
            else if (Version == 0x30)
                UpdateCoef(REALTEK_COEF_NID, 0x10, 1 << 9, 0);
            break;
        }

        case 0x0280:
        case 0x0284:
        case 0x0290:
        case 0x0292:
            UpdateCoef(REALTEK_COEF_NID, 0x04, 1 << 15, 0);
            break;

        case 0x0225:
        case 0x0295:
        case 0x0299:
            UpdateCoef(REALTEK_COEF_NID, 0x67, 0xf000, 0x3000);
            /* fall through */
        case 0x0215:
        case 0x0236:
        case 0x0245:
        case 0x0256:
        case 0x0257:
        case 0x0285:
        case 0x0289:
            UpdateCoef(REALTEK_COEF_NID, 0x36, 1 << 13, 0);
            /* fall through */
        case 0x0230:
        case 0x0233:
        case 0x0235:
        case 0x0255:
        case 0x0282:
        case 0x0283:
        case 0x0286:
        case 0x0288:
        case 0x0298:
        case 0x0300:
            UpdateCoef(REALTEK_COEF_NID, 0x10, 1 << 9, 0);
            break;

        case 0x0275:
            UpdateCoef(REALTEK_COEF_NID, 0x0e, 0, 1 << 0);
            break;
    }
}

/* After the outputs are switched on */
void
CHDACodec::StartRealtek(void)
{
    if ((m_VendorId >> 16) != 0x10ec)
        return;

    switch (m_VendorId & 0xffff)
    {
        case 0x0230:
        case 0x0236:
        case 0x0256:
            /* full power for the headphone amplifier */
            UpdateCoef(0x57, 0x04, 0x0007, 0x0004);
            UpdateCoef(REALTEK_COEF_NID, 0x46, 3 << 12, 0);
            UpdateCoef(0x53, 0x02, 0x8000, 1 << 15);
            UpdateCoef(0x53, 0x02, 0x8000, 0);
            /* no PC beep into the outputs */
            WriteCoef(REALTEK_COEF_NID, 0x36, 0x5757);
            /*
             * The combined headphone and microphone jack: wired the way nearly
             * every headset is (CTIA). With the wrong wiring, voices in the
             * middle go missing.
             */
            WriteCoef(REALTEK_COEF_NID, 0x45, 0xd489);
            WriteCoef(REALTEK_COEF_NID, 0x1b, 0x0e6b);
            break;

        case 0x0235:
        case 0x0255:
            UpdateCoef(0x57, 0x04, 0x0007, 0x0004);
            UpdateCoef(REALTEK_COEF_NID, 0x46, 3 << 12, 0);
            UpdateCoef(0x53, 0x02, 0x8000, 1 << 15);
            UpdateCoef(0x53, 0x02, 0x8000, 0);
            WriteCoef(REALTEK_COEF_NID, 0x36, 0x5757);
            WriteCoef(REALTEK_COEF_NID, 0x45, 0xd489);
            WriteCoef(REALTEK_COEF_NID, 0x1b, 0x0c2b);
            WriteCoef(0x57, 0x03, 0x8ea6);
            break;
    }
}

/*****************************************************************************
 * CHDACodec::EnableOutput
 *****************************************************************************
 * Powers up, connects and unmutes every widget on the way from DAC to pin.
 */
NTSTATUS
CHDACodec::EnableOutput(
    PHDA_OUTPUT Output)
{
    LONG i;

    PAGED_CODE();

    for (i = (LONG)Output->PathLength - 1; i >= 0; i--)
    {
        PHDA_WIDGET Widget = GetWidget(Output->Path[i]);
        ULONG Type;

        if (!Widget)
            return STATUS_INTERNAL_ERROR;

        Type = HDA_WCAP_TYPE(Widget->Caps);
        PowerUp(Widget);

        /* 0dB for those that are neither for volume nor for mute */
        if ((Widget->Caps & HDA_WCAP_OUT_AMP) &&
            Widget->Nid != Output->VolumeNid && Widget->Nid != Output->MuteNid)
        {
            CodecWrite16(Widget->Nid, HDA_VERB16_SET_AMP_GAIN_MUTE,
                         (USHORT)(HDA_AMP_SET_OUTPUT | HDA_AMP_SET_LEFT | HDA_AMP_SET_RIGHT |
                                  HDA_AMPCAP_OFFSET(GetOutAmpCaps(Widget))));
        }

        /* route the widget to its upstream path member */
        if (i < (LONG)Output->PathLength - 1)
        {
            UCHAR Upstream = Output->Path[i + 1];
            USHORT c;

            for (c = 0; c < Widget->ConnCount; c++)
            {
                if (Widget->Connections[c] == Upstream)
                    break;
            }

            if (c < Widget->ConnCount)
            {
                if ((Type == HDA_WID_PIN || Type == HDA_WID_AUD_SEL) &&
                    Widget->ConnCount > 1)
                {
                    CodecWrite(Widget->Nid, HDA_VERB_SET_CONNECT_SEL, c);
                }

                /* unmute the mixer input feeding from the upstream widget */
                if (Type != HDA_WID_PIN && (Widget->Caps & HDA_WCAP_IN_AMP))
                {
                    CodecWrite16(Widget->Nid, HDA_VERB16_SET_AMP_GAIN_MUTE,
                                 (USHORT)(HDA_AMP_SET_INPUT | HDA_AMP_SET_LEFT |
                                          HDA_AMP_SET_RIGHT |
                                          (c << HDA_AMP_SET_INDEX_SHIFT) |
                                          HDA_AMPCAP_OFFSET(GetInAmpCaps(Widget))));
                }
            }
        }

        /* enable the external amplifier if the pin supports EAPD */
        if (Type == HDA_WID_PIN && (Widget->PinCaps & HDA_PINCAP_EAPD))
            CodecWrite(Widget->Nid, HDA_VERB_SET_EAPD_BTLENABLE, HDA_EAPDBTL_EAPD);
    }

    SilenceOutput(Output, FALSE);
    SetOutputAmp(Output, MAXULONG);
    return STATUS_SUCCESS;
}

/* Sets the amplifiers of an output to the volume and the mute we have now */
void
CHDACodec::SetOutputAmp(
    PHDA_OUTPUT Output,
    ULONG Channel)
{
    ULONG c;

    for (c = 0; c < 2; c++)
    {
        USHORT Side = c ? HDA_AMP_SET_RIGHT : HDA_AMP_SET_LEFT;

        if (Channel != MAXULONG && Channel != c)
            continue;

        if (Output->VolumeNid)
        {
            LONG Step = HDA_AMP_STEP_DB(Output->VolumeCaps);
            LONG Steps = (LONG)HDA_AMPCAP_NUM_STEPS(Output->VolumeCaps);
            LONG Value = (LONG)HDA_AMPCAP_OFFSET(Output->VolumeCaps) * Step + m_VolumeLevel[c];

            Value = Value < 0 ? 0 : (Value + Step / 2) / Step;
            if (Value > Steps)
                Value = Steps;
            /* without a mute of its own, as quiet as it gets */
            if (m_Muted && !Output->MuteNid)
                Value = 0;
            if (m_Muted && (Output->VolumeCaps & HDA_AMPCAP_MUTE))
                Value |= HDA_AMP_MUTE;

            CodecWrite16(Output->VolumeNid, HDA_VERB16_SET_AMP_GAIN_MUTE,
                         (USHORT)(HDA_AMP_SET_OUTPUT | Side | Value));
        }

        if (Output->MuteNid && Output->MuteNid != Output->VolumeNid)
        {
            BOOLEAN Mute = m_Muted || (Output->Silent && Output->MuteNid == Output->Pin);

            CodecWrite16(Output->MuteNid, HDA_VERB16_SET_AMP_GAIN_MUTE,
                         (USHORT)(HDA_AMP_SET_OUTPUT | Side | (Mute ? HDA_AMP_MUTE : 0) |
                                  HDA_AMPCAP_OFFSET(Output->MuteCaps)));
        }
    }
}

/* Switches just this pin off or on. Others may share its DAC. */
void
CHDACodec::SilenceOutput(
    PHDA_OUTPUT Output,
    BOOLEAN Silent)
{
    PHDA_WIDGET Pin = GetWidget(Output->Pin);
    USHORT PinCtl = 0;

    if (!Silent)
    {
        PinCtl = HDA_PINCTL_OUT_EN;
        if (Output->Device == HDA_JACK_HP_OUT && (Pin->PinCaps & HDA_PINCAP_HP_DRV))
            PinCtl |= HDA_PINCTL_HP_EN;
    }

    Output->Silent = Silent;
    CodecWrite(Output->Pin, HDA_VERB_SET_PIN_WIDGET_CONTROL, PinCtl);
    if (Output->MuteNid == Output->Pin)
        SetOutputAmp(Output, MAXULONG);
}

/*****************************************************************************
 * Recording
 */
void
CHDACodec::EnableInput(
    PHDA_INPUT Input)
{
    PHDA_WIDGET Pin = GetWidget(Input->Pin);
    ULONG Vref = (Pin->PinCaps >> 8) & 0xff;
    USHORT PinCtl = HDA_PINCTL_IN_EN;
    ULONG Boost, i;

    PAGED_CODE();

    /* a small voltage for the microphone, if the pin can give one */
    if (Vref & (1 << 4))
        PinCtl |= 4;    /* 80 % */
    else if (Vref & (1 << 1))
        PinCtl |= 1;    /* 50 % */
    else if (Vref & (1 << 5))
        PinCtl |= 5;    /* 100 % */

    for (i = 0; i < Input->PathLength; i++)
        PowerUp(GetWidget(Input->Path[i]));

    CodecWrite(Input->Pin, HDA_VERB_SET_PIN_WIDGET_CONTROL, PinCtl);

    /* one step of boost, microphones are quiet */
    Boost = GetInAmpCaps(Pin);
    if (HDA_AMPCAP_NUM_STEPS(Boost))
    {
        CodecWrite16(Input->Pin, HDA_VERB16_SET_AMP_GAIN_MUTE,
                     (USHORT)(HDA_AMP_SET_INPUT | HDA_AMP_SET_LEFT | HDA_AMP_SET_RIGHT |
                              min(HDA_AMPCAP_OFFSET(Boost) + 1, HDA_AMPCAP_NUM_STEPS(Boost))));
    }
}

/* Connects the converter with this microphone and with no other */
void
CHDACodec::SelectInput(
    ULONG Index)
{
    PHDA_INPUT Input = &m_Inputs[Index];
    ULONG i;
    USHORT c;

    PAGED_CODE();

    for (i = 0; i + 1 < Input->PathLength; i++)
    {
        PHDA_WIDGET Widget = GetWidget(Input->Path[i]);
        USHORT Gain = (USHORT)HDA_AMPCAP_OFFSET(GetInAmpCaps(Widget));

        if (HDA_WCAP_TYPE(Widget->Caps) == HDA_WID_AUD_MIX)
        {
            for (c = 0; c < Widget->ConnCount && (Widget->Caps & HDA_WCAP_IN_AMP); c++)
            {
                CodecWrite16(Widget->Nid, HDA_VERB16_SET_AMP_GAIN_MUTE,
                             (USHORT)(HDA_AMP_SET_INPUT | HDA_AMP_SET_LEFT | HDA_AMP_SET_RIGHT |
                                      (c << HDA_AMP_SET_INDEX_SHIFT) | Gain |
                                      (c == Input->Index[i] ? 0 : HDA_AMP_MUTE)));
            }
        }
        else
        {
            if (Widget->ConnCount > 1)
                CodecWrite(Widget->Nid, HDA_VERB_SET_CONNECT_SEL, Input->Index[i]);
            if (i > 0 && (Widget->Caps & HDA_WCAP_IN_AMP))
            {
                CodecWrite16(Widget->Nid, HDA_VERB16_SET_AMP_GAIN_MUTE,
                             (USHORT)(HDA_AMP_SET_INPUT | HDA_AMP_SET_LEFT | HDA_AMP_SET_RIGHT |
                                      (Input->Index[i] << HDA_AMP_SET_INDEX_SHIFT) | Gain));
            }
        }
    }

    m_CurrentInput = Index;
    SetInputAmp(MAXULONG);
    DPRINT1("HDAUDIO: recording from pin 0x%x\n", Input->Pin);
}

void
CHDACodec::SetInputAmp(
    ULONG Channel)
{
    LONG Step = HDA_AMP_STEP_DB(m_AdcAmpCaps);
    LONG Steps = (LONG)HDA_AMPCAP_NUM_STEPS(m_AdcAmpCaps);
    ULONG c;

    if (!m_AdcAmpCaps)
        return;

    for (c = 0; c < 2; c++)
    {
        LONG Value = (LONG)HDA_AMPCAP_OFFSET(m_AdcAmpCaps) * Step + m_CaptureLevel[c];
        USHORT Payload;

        if (Channel != MAXULONG && Channel != c)
            continue;

        Value = Value < 0 ? 0 : (Value + Step / 2) / Step;
        if (Value > Steps)
            Value = Steps;
        if (m_CaptureMuted)
            Value = (m_AdcAmpCaps & HDA_AMPCAP_MUTE) ? (Value | HDA_AMP_MUTE) : 0;

        Payload = (USHORT)(HDA_AMP_SET_INPUT | (c ? HDA_AMP_SET_RIGHT : HDA_AMP_SET_LEFT) | Value);
        CodecWrite16(m_AdcNid, HDA_VERB16_SET_AMP_GAIN_MUTE, Payload);
        /* some have an amplifier for each of their connections */
        if (m_Inputs[m_CurrentInput].Index[0])
        {
            CodecWrite16(m_AdcNid, HDA_VERB16_SET_AMP_GAIN_MUTE,
                         (USHORT)(Payload | (m_Inputs[m_CurrentInput].Index[0] << HDA_AMP_SET_INDEX_SHIFT)));
        }
    }
}

/*****************************************************************************
 * Jacks
 *****************************************************************************
 * The codec sends a message when something is plugged in or pulled out. The
 * work needs a thread that may wait, so the message only wakes it. It also
 * looks by itself now and then, for codecs or PCs whose messages get lost.
 */
#define JACK_SETTLE_MS  120
#define JACK_LOOK_MS    1500

BOOLEAN
CHDACodec::CanSense(
    PHDA_WIDGET Pin)
{
    return (Pin->PinCaps & HDA_PINCAP_PRES_DETECT) &&
           !(HDA_DEFCFG_MISC(Pin->DefConfig) & HDA_DEFCFG_NO_PRESENCE) &&
           HDA_DEFCFG_PORT_CONN(Pin->DefConfig) != HDA_PORT_CONN_FIXED;
}

BOOLEAN
CHDACodec::IsPlugged(
    UCHAR Nid)
{
    PHDA_WIDGET Pin = GetWidget(Nid);
    ULONG Sense = 0;

    if (Pin->PinCaps & HDA_PINCAP_TRIG_REQ)
    {
        CodecWrite(Nid, HDA_VERB_SET_PIN_SENSE, 0);
        SleepMs(10);
    }

    /* If the codec doesn't answer, what was true before still is */
    if (!NT_SUCCESS(CodecRead(Nid, HDA_VERB_GET_PIN_SENSE, 0, &Sense)))
    {
        ULONG i;

        for (i = 0; i < m_OutputCount; i++)
        {
            if (m_Outputs[i].Pin == Nid)
                return m_Outputs[i].Plugged;
        }
        return FALSE;
    }
    return (Sense & HDA_PINSENSE_PRESENT) != 0;
}

void
CHDACodec::WatchJack(
    UCHAR Nid)
{
    m_AnyJack = TRUE;
    if (m_HaveEventTag && (GetWidget(Nid)->Caps & HDA_WCAP_UNSOL_CAP))
    {
        CodecWrite(Nid, HDA_VERB_SET_UNSOLICITED_ENABLE,
                   (USHORT)(HDA_UNSOL_ENABLED | m_EventTag));
    }
}

void
CHDACodec::UpdateJacks(
    BOOLEAN Force)
{
    BOOLEAN Headphones = FALSE, LineOut = FALSE, Changed = Force;
    ULONG Input = MAXULONG, i;

    PAGED_CODE();

    Lock();

    for (i = 0; i < m_OutputCount; i++)
    {
        PHDA_OUTPUT Output = &m_Outputs[i];
        BOOLEAN Plugged;

        if (!Output->CanSense)
            continue;

        Plugged = IsPlugged(Output->Pin);
        if (Plugged != Output->Plugged || Force)
        {
            DPRINT1("HDAUDIO: %s at pin 0x%x: %s\n",
                    Output->Device == HDA_JACK_HP_OUT ? "headphones" : "line out",
                    Output->Pin, Plugged ? "plugged in" : "not plugged in");
            Changed = TRUE;
        }
        Output->Plugged = Plugged;

        if (Plugged && Output->Device == HDA_JACK_HP_OUT)
            Headphones = TRUE;
        else if (Plugged && Output->Device == HDA_JACK_LINE_OUT)
            LineOut = TRUE;
    }

    for (i = 0; Changed && i < m_OutputCount; i++)
    {
        PHDA_OUTPUT Output = &m_Outputs[i];
        BOOLEAN Silent = FALSE;

        if (Output->Device == HDA_JACK_SPEAKER)
            Silent = Headphones || LineOut;
        else if (Output->Device == HDA_JACK_LINE_OUT)
            Silent = Headphones;

        if (Silent != Output->Silent || Force)
            SilenceOutput(Output, Silent);
    }

    /* A microphone somebody plugged in is the one they want */
    for (i = 0; i < m_InputCount; i++)
    {
        if (m_Inputs[i].CanSense ? IsPlugged(m_Inputs[i].Pin) : Input == MAXULONG)
        {
            Input = i;
            if (m_Inputs[i].CanSense)
                break;
        }
    }
    if (m_InputCount && Input == MAXULONG)
        Input = 0;
    if (m_InputCount && (Input != m_CurrentInput || Force))
        SelectInput(Input);

    Unlock();
}

VOID
NTAPI
CHDACodec::JackEvent(
    HDAUDIO_CODEC_RESPONSE Response,
    PVOID Context)
{
    UNREFERENCED_PARAMETER(Response);

    KeSetEvent(&((CHDACodec *)Context)->m_JackEvent, IO_NO_INCREMENT, FALSE);
}

VOID
NTAPI
CHDACodec::JackThread(
    PVOID Context)
{
    CHDACodec *This = (CHDACodec *)Context;
    LARGE_INTEGER Look;

    Look.QuadPart = -10000LL * JACK_LOOK_MS;

    while (!This->m_Stopping)
    {
        if (KeWaitForSingleObject(&This->m_JackEvent, Executive, KernelMode,
                                  FALSE, &Look) == STATUS_SUCCESS &&
            !This->m_Stopping)
        {
            /* a plug scratches along the contacts on its way in */
            SleepMs(JACK_SETTLE_MS);
            KeClearEvent(&This->m_JackEvent);
        }
        if (!This->m_Stopping)
            This->UpdateJacks(FALSE);
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS
CHDACodec::StartWatching(void)
{
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Thread;
    NTSTATUS Status;
    ULONG i;

    PAGED_CODE();

    if (m_BusInterface.RegisterEventCallback && m_BusInterface.UnregisterEventCallback)
    {
        Status = m_BusInterface.RegisterEventCallback(m_BusInterface.Context,
                                                      JackEvent, this, &m_EventTag);
        m_HaveEventTag = NT_SUCCESS(Status);
    }

    for (i = 0; i < m_OutputCount; i++)
    {
        if (m_Outputs[i].CanSense)
            WatchJack(m_Outputs[i].Pin);
    }
    for (i = 0; i < m_InputCount; i++)
    {
        if (m_Inputs[i].CanSense)
            WatchJack(m_Inputs[i].Pin);
    }

    UpdateJacks(TRUE);

    if (!m_AnyJack)
        return STATUS_SUCCESS;

    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, &Attributes, NULL, NULL,
                                  JackThread, this);
    if (!NT_SUCCESS(Status))
        return Status;

    /* can't fail: the handle is new and grants everything */
    Status = ObReferenceObjectByHandle(Thread, SYNCHRONIZE, NULL, KernelMode,
                                       (PVOID *)&m_JackThread, NULL);
    ASSERT(NT_SUCCESS(Status));
    ZwClose(Thread);
    return Status;
}

/*****************************************************************************
 * IHDACodec methods
 */
STDMETHODIMP_(NTSTATUS)
CHDACodec::Init(
    IN PDEVICE_OBJECT DeviceObject)
{
    NTSTATUS Status;
    ULONG i;

    PAGED_CODE();

    KeInitializeMutex(&m_Lock, 0);
    KeInitializeEvent(&m_JackEvent, NotificationEvent, FALSE);

    Status = QueryBusInterface(DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ParseCodec();
    if (!NT_SUCCESS(Status))
        return Status;

    Status = FindOutputs();
    if (!NT_SUCCESS(Status))
        return Status;
    FindInputs();

    /* Full power into headphones hurts. The volume control starts from here. */
    m_VolumeLevel[0] = m_VolumeLevel[1] = HDA_START_VOLUME_DB;
    m_CaptureLevel[0] = m_CaptureLevel[1] = HDA_START_CAPTURE_DB;

    PrepareRealtek();
    for (i = 0; i < m_OutputCount; i++)
    {
        Status = EnableOutput(&m_Outputs[i]);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    for (i = 0; i < m_InputCount; i++)
        EnableInput(&m_Inputs[i]);
    StartRealtek();

    return StartWatching();
}

STDMETHODIMP_(PHDAUDIO_BUS_INTERFACE)
CHDACodec::GetBusInterface(void)
{
    return m_HaveBusInterface ? &m_BusInterface : NULL;
}

STDMETHODIMP_(UCHAR)
CHDACodec::GetCodecAddress(void)
{
    return m_CodecAddress;
}

STDMETHODIMP_(NTSTATUS)
CHDACodec::SetRenderStream(
    IN UCHAR StreamId,
    IN USHORT ConverterFormat)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG i, j;

    PAGED_CODE();

    Lock();
    for (i = 0; i < m_OutputCount && NT_SUCCESS(Status); i++)
    {
        /* those that share a converter need it only once */
        for (j = 0; j < i; j++)
        {
            if (m_Outputs[j].Dac == m_Outputs[i].Dac)
                break;
        }
        if (j == i)
            Status = SetConverter(m_Outputs[i].Dac, StreamId, ConverterFormat);
    }
    Unlock();
    return Status;
}

NTSTATUS
CHDACodec::SetConverter(
    UCHAR Nid,
    UCHAR StreamId,
    USHORT ConverterFormat)
{
    USHORT Stream = (USHORT)((StreamId & 0xf) << 4);
    ULONG Now;
    NTSTATUS Status = STATUS_SUCCESS;

    /* Only what's new: some chips pop at each of these, and every little system sound comes by here */

    /* stream tag in bits 7:4, channel (lowest of the stream) in bits 3:0 */
    if (!NT_SUCCESS(CodecRead(Nid, HDA_VERB_GET_CHANNEL_STREAMID, 0, &Now)) || (Now & 0xff) != Stream)
        Status = CodecWrite(Nid, HDA_VERB_SET_CHANNEL_STREAMID, Stream);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!NT_SUCCESS(CodecRead(Nid, HDA_VERB_GET_STREAM_FORMAT, 0, &Now)) || (Now & 0xffff) != ConverterFormat)
        Status = CodecWrite16(Nid, HDA_VERB16_SET_STREAM_FORMAT, ConverterFormat);
    return Status;
}

STDMETHODIMP_(BOOLEAN)
CHDACodec::HasCapture(void)
{
    return m_InputCount != 0;
}

STDMETHODIMP_(NTSTATUS)
CHDACodec::SetCaptureStream(
    IN UCHAR StreamId,
    IN USHORT ConverterFormat)
{
    NTSTATUS Status;

    PAGED_CODE();

    if (!m_InputCount)
        return STATUS_NOT_SUPPORTED;

    Lock();
    Status = SetConverter(m_AdcNid, StreamId, ConverterFormat);
    Unlock();
    return Status;
}

/*****************************************************************************
 * Volume
 *****************************************************************************
 * Per HDA spec 7.3.4.10: each amplifier step is (StepSize + 1) * 0.25 dB,
 * step 'Offset' equals 0dB.
 */
STDMETHODIMP_(BOOLEAN)
CHDACodec::HasVolumeControl(
    IN BOOLEAN Capture)
{
    return Capture ? HDA_AMPCAP_NUM_STEPS(m_AdcAmpCaps) != 0 : m_VolumeOutput != NULL;
}

STDMETHODIMP_(void)
CHDACodec::GetVolumeRange(
    IN BOOLEAN Capture,
    OUT PLONG Minimum,
    OUT PLONG Maximum,
    OUT PLONG Step)
{
    ULONG Caps = Capture ? m_AdcAmpCaps : m_VolumeOutput->VolumeCaps;
    LONG Offset = (LONG)HDA_AMPCAP_OFFSET(Caps);

    *Step = HDA_AMP_STEP_DB(Caps);
    *Minimum = -Offset * *Step;
    *Maximum = ((LONG)HDA_AMPCAP_NUM_STEPS(Caps) - Offset) * *Step;
}

STDMETHODIMP_(NTSTATUS)
CHDACodec::SetVolume(
    IN BOOLEAN Capture,
    IN ULONG Channel,
    IN LONG Level)
{
    PLONG Levels = Capture ? m_CaptureLevel : m_VolumeLevel;
    LONG Minimum, Maximum, Step;
    ULONG i;

    PAGED_CODE();

    if (!HasVolumeControl(Capture))
        return STATUS_NOT_SUPPORTED;
    if (Channel > 1 && Channel != MAXULONG)
        return STATUS_INVALID_PARAMETER;

    GetVolumeRange(Capture, &Minimum, &Maximum, &Step);
    if (Level < Minimum)
        Level = Minimum;
    if (Level > Maximum)
        Level = Maximum;

    Lock();
    if (Channel != 1)
        Levels[0] = Level;
    if (Channel != 0)
        Levels[1] = Level;

    if (Capture)
    {
        SetInputAmp(Channel);
    }
    else
    {
        for (i = 0; i < m_OutputCount; i++)
            SetOutputAmp(&m_Outputs[i], Channel);
    }
    Unlock();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(LONG)
CHDACodec::GetVolume(
    IN BOOLEAN Capture,
    IN ULONG Channel)
{
    return (Capture ? m_CaptureLevel : m_VolumeLevel)[Channel == 1];
}

STDMETHODIMP_(void)
CHDACodec::SetMute(
    IN BOOLEAN Capture,
    IN BOOL Mute)
{
    ULONG i;

    PAGED_CODE();

    Lock();
    if (Capture)
    {
        m_CaptureMuted = Mute;
        if (m_InputCount)
            SetInputAmp(MAXULONG);
    }
    else
    {
        m_Muted = Mute;
        for (i = 0; i < m_OutputCount; i++)
            SetOutputAmp(&m_Outputs[i], MAXULONG);
    }
    Unlock();
}

STDMETHODIMP_(BOOL)
CHDACodec::GetMute(
    IN BOOLEAN Capture)
{
    return Capture ? m_CaptureMuted : m_Muted;
}

STDMETHODIMP_(BOOLEAN)
CHDACodec::GetOutputJack(
    IN ULONG Index,
    OUT PKSJACK_DESCRIPTION Jack)
{
    if (Index >= m_OutputCount)
        return FALSE;

    RtlZeroMemory(Jack, sizeof(*Jack));
    Jack->ChannelMapping = KSAUDIO_SPEAKER_STEREO;
    if (m_Outputs[Index].Device == HDA_JACK_SPEAKER)
    {
        Jack->ConnectionType = eConnTypeOtherAnalog;
        Jack->GeoLocation = eGeoLocNotApplicable;
        Jack->GenLocation = eGenLocInternal;
        Jack->PortConnection = ePortConnIntegratedDevice;
        Jack->IsConnected = TRUE;
    }
    else
    {
        Jack->ConnectionType = eConnType3Point5mm;
        Jack->GeoLocation = eGeoLocNotApplicable;
        Jack->GenLocation = eGenLocPrimaryBox;
        Jack->PortConnection = ePortConnJack;
        /* one that can't tell counts as in use */
        Jack->IsConnected = !m_Outputs[Index].CanSense || m_Outputs[Index].Plugged;
    }
    return TRUE;
}
