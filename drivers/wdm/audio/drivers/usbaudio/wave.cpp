/*
 * PROJECT:     PawOS USB sound driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Playing and recording: a ring of sound, and packets that never stop
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *              Filter tables from the HD Audio driver, Copyright 2026 ReactOS Team (MIT)
 */

#include "device.h"

#define NDEBUG
#include <debug.h>

#define WAVE_MIN_SAMPLE_RATE    44100
#define WAVE_MAX_SAMPLE_RATE    48000
#define WAVE_DEFAULT_RATE       48000

#define RING_MS         40      /* what the port fills ahead of us */
#define REQUEST_MS      5       /* sound in one request */
#define REQUESTS        5       /* on their way at any time */
#define MAX_PACKETS     (REQUEST_MS * 8)
#define MAX_ERRORS      10      /* in a row, then the device counts as gone. Each may sit on the stack of the last. */
#define FRAME_BYTES     4       /* ours: 16 bits, stereo */

class CWaveUsb;
class CStreamUsb;

typedef struct _USBA_REQUEST
{
    CStreamUsb *Stream;
    PIRP Irp;
    PURB Urb;
    PUCHAR Buffer;
    BOOLEAN Sync;
} USBA_REQUEST, *PUSBA_REQUEST;

/*****************************************************************************
 * CStreamUsb: one that plays or one that records
 *****************************************************************************
 * The port thinks that this is a sound card with a ring buffer. The packets take
 * sound out of it (or put it in), and how far they are is the position.
 */
class CStreamUsb : public IMiniportWaveCyclicStream,
                   public IDmaChannel,
                   public CUnknown
{
public:
    DECLARE_STD_UNKNOWN();
    DEFINE_STD_CONSTRUCTOR(CStreamUsb);
    ~CStreamUsb();

    STDMETHODIMP_(NTSTATUS) SetFormat(IN PKSDATAFORMAT DataFormat);
    STDMETHODIMP_(ULONG) SetNotificationFreq(IN ULONG Interval, OUT PULONG FrameSize);
    STDMETHODIMP_(NTSTATUS) SetState(IN KSSTATE State);
    STDMETHODIMP_(NTSTATUS) GetPosition(OUT PULONG Position);
    STDMETHODIMP_(NTSTATUS) NormalizePhysicalPosition(IN OUT PLONGLONG PhysicalPosition);
    STDMETHODIMP_(void) Silence(IN PVOID Buffer, IN ULONG ByteCount) { RtlZeroMemory(Buffer, ByteCount); }

    STDMETHODIMP_(NTSTATUS) AllocateBuffer(IN ULONG BufferSize, IN PPHYSICAL_ADDRESS Constraint OPTIONAL)
    {
        UNREFERENCED_PARAMETER(Constraint);
        return BufferSize > m_Allocated ? STATUS_INSUFFICIENT_RESOURCES : STATUS_SUCCESS;
    }
    STDMETHODIMP_(void) FreeBuffer(void) {}
    STDMETHODIMP_(ULONG) TransferCount(void) { return m_RingSize; }
    STDMETHODIMP_(ULONG) MaximumBufferSize(void) { return m_Allocated; }
    STDMETHODIMP_(ULONG) AllocatedBufferSize(void) { return m_Allocated; }
    STDMETHODIMP_(ULONG) BufferSize(void) { return m_RingSize; }
    STDMETHODIMP_(void) SetBufferSize(IN ULONG BufferSize);
    STDMETHODIMP_(PVOID) SystemAddress(void) { return m_Ring; }
#if defined(__cplusplus) && !defined(_MSC_VER)
    STDMETHODIMP_(PHYSICAL_ADDRESS*) PhysicalAddress(PHYSICAL_ADDRESS *Result)
    {
        Result->QuadPart = 0;
        return Result;
    }
#else
    STDMETHODIMP_(PHYSICAL_ADDRESS) PhysicalAddress(void)
    {
        PHYSICAL_ADDRESS Address;
        Address.QuadPart = 0;
        return Address;
    }
#endif
    STDMETHODIMP_(PADAPTER_OBJECT) GetAdapterObject(void) { return NULL; }
    STDMETHODIMP_(void) CopyTo(IN PVOID Destination, IN PVOID Source, IN ULONG ByteCount)
    {
        RtlCopyMemory(Destination, Source, ByteCount);
    }
    STDMETHODIMP_(void) CopyFrom(IN PVOID Destination, IN PVOID Source, IN ULONG ByteCount)
    {
        RtlCopyMemory(Destination, Source, ByteCount);
    }

    NTSTATUS Init(IN CWaveUsb *Miniport, IN BOOLEAN Capture, IN PKSDATAFORMAT DataFormat);

    PSERVICEGROUP m_ServiceGroup;

private:
    static IO_COMPLETION_ROUTINE Completed;
    static KDEFERRED_ROUTINE ClockTick;

    static ULONG ReadFormat(IN PKSDATAFORMAT DataFormat);
    NTSTATUS AddRequest(PUSBA_REQUEST Request, ULONG Packets, ULONG Size);
    void Prepare(PUSBA_REQUEST Request);
    void Send(PUSBA_REQUEST Request);
    void Done(PUSBA_REQUEST Request, NTSTATUS Status);
    ULONG FillPacket(PUCHAR Data);
    void EmptyPacket(const UCHAR *Data, ULONG Length);
    void PutFrame(SHORT Left, SHORT Right);
    void ReadSync(PUSBA_REQUEST Request);
    NTSTATUS Start(void);
    void Stop(void);
    void DeviceGone(void);

    CWaveUsb *m_Miniport;
    CUsbSound *m_Device;
    PPORTWAVECYCLIC m_Port;
    BOOLEAN m_Capture;
    BOOLEAN m_Active;
    KSSTATE m_State;

    PUCHAR m_Ring;
    ULONG m_RingSize;
    ULONG m_Allocated;
    volatile ULONG m_Position;      /* in bytes, always at the start of a frame */

    ULONG m_Rate;                   /* of the ring */
    ULONG m_DeviceRate;
    ULONG m_PacketsPerSecond;
    ULONG m_PacketSize;
    ULONG m_Packets;                /* in a request */
    ULONG m_FrameSize;              /* the device's */
    ULONG m_Nominal, m_PerPacket;   /* frames in a packet, 16.16 */
    ULONG m_Rest;                   /* what's left of a frame from the packet before */
    ULONG m_Phase, m_Step;          /* between two frames, 16.16; ring frames for each device frame or back */
    SHORT m_Last[2];

    USBD_PIPE_HANDLE m_Pipe, m_SyncPipe;
    USBA_REQUEST m_Requests[REQUESTS + 1];  /* the last is for the device's own clock */
    volatile BOOLEAN m_Running;
    volatile LONG m_Pending;
    ULONG m_Errors;
    KEVENT m_AllBack;
    KSPIN_LOCK m_Lock;

    /* keeps the programs going when the device was pulled out */
    KTIMER m_Timer;
    KDPC m_Dpc;
    BOOLEAN m_Ghost;
};

class CWaveUsb : public IMiniportWaveCyclic,
                 public CUnknown
{
public:
    DECLARE_STD_UNKNOWN();
    DEFINE_STD_CONSTRUCTOR(CWaveUsb);
    ~CWaveUsb();

    STDMETHODIMP_(NTSTATUS) GetDescription(OUT PPCFILTER_DESCRIPTOR *Description);
    STDMETHODIMP_(NTSTATUS) DataRangeIntersection(IN ULONG PinId,
                                                  IN PKSDATARANGE DataRange,
                                                  IN PKSDATARANGE MatchingDataRange,
                                                  IN ULONG OutputBufferLength,
                                                  OUT PVOID ResultantFormat OPTIONAL,
                                                  OUT PULONG ResultantFormatLength);
    STDMETHODIMP_(NTSTATUS) Init(IN PUNKNOWN UnknownAdapter,
                                 IN PRESOURCELIST ResourceList,
                                 IN PPORTWAVECYCLIC Port);
    STDMETHODIMP_(NTSTATUS) NewStream(OUT PMINIPORTWAVECYCLICSTREAM *Stream,
                                      IN PUNKNOWN OuterUnknown OPTIONAL,
                                      IN POOL_TYPE PoolType,
                                      IN ULONG Pin,
                                      IN BOOLEAN Capture,
                                      IN PKSDATAFORMAT DataFormat,
                                      OUT PDMACHANNEL *DmaChannel,
                                      OUT PSERVICEGROUP *ServiceGroup);

    PPORTWAVECYCLIC m_Port;
    CUsbSound *m_Device;
    LONG m_StreamActive[2];     /* playing, recording */
};

/*****************************************************************************
 * Filter data ranges
 */
static KSDATARANGE_AUDIO WavePinDataRangePcm =
{
    {
        sizeof(KSDATARANGE_AUDIO),
        0,
        0,
        0,
        {STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO)},
        {STATICGUIDOF(KSDATAFORMAT_SUBTYPE_PCM)},
        {STATICGUIDOF(KSDATAFORMAT_SPECIFIER_WAVEFORMATEX)}
    },
    2,                      /* MaximumChannels */
    16,                     /* MinimumBitsPerSample */
    16,                     /* MaximumBitsPerSample */
    WAVE_MIN_SAMPLE_RATE,   /* MinimumSampleFrequency */
    WAVE_MAX_SAMPLE_RATE    /* MaximumSampleFrequency */
};

static PKSDATARANGE WavePinDataRangePointersPcm[] =
{
    (PKSDATARANGE)&WavePinDataRangePcm
};

static KSDATARANGE WavePinDataRangeBridge =
{
    sizeof(KSDATARANGE),
    0,
    0,
    0,
    {STATICGUIDOF(KSDATAFORMAT_TYPE_AUDIO)},
    {STATICGUIDOF(KSDATAFORMAT_SUBTYPE_ANALOG)},
    {STATICGUIDOF(KSDATAFORMAT_SPECIFIER_NONE)}
};

static PKSDATARANGE WavePinDataRangePointersBridge[] =
{
    &WavePinDataRangeBridge
};

static PCPIN_DESCRIPTOR WavePins[] =
{
    /* WAVE_PIN_RENDER_SINK */
    {
        1, 1, 0,
        NULL,
        {
            0,
            NULL,
            0,
            NULL,
            SIZEOF_ARRAY(WavePinDataRangePointersPcm),
            WavePinDataRangePointersPcm,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_SINK,
            (GUID *)&KSCATEGORY_AUDIO,
            NULL,
            {0}
        }
    },
    /* WAVE_PIN_RENDER_BRIDGE */
    {
        0, 0, 0,
        NULL,
        {
            0,
            NULL,
            0,
            NULL,
            SIZEOF_ARRAY(WavePinDataRangePointersBridge),
            WavePinDataRangePointersBridge,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_NONE,
            (GUID *)&KSCATEGORY_AUDIO,
            NULL,
            {0}
        }
    },
    /* WAVE_PIN_CAPTURE_SINK */
    {
        1, 1, 0,
        NULL,
        {
            0,
            NULL,
            0,
            NULL,
            SIZEOF_ARRAY(WavePinDataRangePointersPcm),
            WavePinDataRangePointersPcm,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_SINK,
            (GUID *)&KSCATEGORY_AUDIO,
            NULL,
            {0}
        }
    },
    /* WAVE_PIN_CAPTURE_BRIDGE */
    {
        0, 0, 0,
        NULL,
        {
            0,
            NULL,
            0,
            NULL,
            SIZEOF_ARRAY(WavePinDataRangePointersBridge),
            WavePinDataRangePointersBridge,
            KSPIN_DATAFLOW_IN,
            KSPIN_COMMUNICATION_NONE,
            (GUID *)&KSCATEGORY_AUDIO,
            NULL,
            {0}
        }
    }
};

static PCNODE_DESCRIPTOR WaveNodes[] =
{
    { 0, NULL, &KSNODETYPE_DAC, NULL },
    { 0, NULL, &KSNODETYPE_ADC, NULL }
};

static PCCONNECTION_DESCRIPTOR WaveConnections[] =
{
    { PCFILTER_NODE, WAVE_PIN_RENDER_SINK, 0, 1 },
    { 0, 0, PCFILTER_NODE, WAVE_PIN_RENDER_BRIDGE },
    { PCFILTER_NODE, WAVE_PIN_CAPTURE_BRIDGE, 1, 1 },
    { 1, 0, PCFILTER_NODE, WAVE_PIN_CAPTURE_SINK }
};

static GUID WaveCategories[] =
{
    {STATICGUIDOF(KSCATEGORY_AUDIO)},
    {STATICGUIDOF(KSCATEGORY_RENDER)},
    {STATICGUIDOF(KSCATEGORY_CAPTURE)}
};

static PCFILTER_DESCRIPTOR WaveFilterDescriptor =
{
    0,                                  /* Version */
    NULL,                               /* AutomationTable */
    sizeof(PCPIN_DESCRIPTOR),
    SIZEOF_ARRAY(WavePins),
    WavePins,
    sizeof(PCNODE_DESCRIPTOR),
    SIZEOF_ARRAY(WaveNodes),
    WaveNodes,
    SIZEOF_ARRAY(WaveConnections),
    WaveConnections,
    SIZEOF_ARRAY(WaveCategories),
    WaveCategories
};

/* a sound box or headphones without a microphone */
static PCFILTER_DESCRIPTOR WaveRenderOnlyDescriptor =
{
    0, NULL,
    sizeof(PCPIN_DESCRIPTOR), 2, WavePins,
    sizeof(PCNODE_DESCRIPTOR), 1, WaveNodes,
    2, WaveConnections,
    2, WaveCategories
};

/* a microphone alone, such as the one in a webcam: pins and node count from 0 again */
static PCCONNECTION_DESCRIPTOR CaptureConnections[] =
{
    { PCFILTER_NODE, 1, 0, 1 },
    { 0, 0, PCFILTER_NODE, 0 }
};

static GUID CaptureCategories[] =
{
    {STATICGUIDOF(KSCATEGORY_AUDIO)},
    {STATICGUIDOF(KSCATEGORY_CAPTURE)}
};

static PCFILTER_DESCRIPTOR WaveCaptureOnlyDescriptor =
{
    0, NULL,
    sizeof(PCPIN_DESCRIPTOR), 2, WavePins + WAVE_PIN_CAPTURE_SINK,
    sizeof(PCNODE_DESCRIPTOR), 1, WaveNodes + 1,
    2, CaptureConnections,
    2, CaptureCategories
};

NTSTATUS
CreateMiniportWaveUsb(
    OUT PUNKNOWN *Unknown,
    IN REFCLSID ClassId,
    IN PUNKNOWN UnknownOuter OPTIONAL,
    IN POOL_TYPE PoolType)
{
    PAGED_CODE();
    UNREFERENCED_PARAMETER(ClassId);
    STD_CREATE_BODY_WITH_TAG_(CWaveUsb, Unknown, UnknownOuter, PoolType, USBA_TAG, PUNKNOWN);
}

CWaveUsb::~CWaveUsb()
{
    PAGED_CODE();

    if (m_Device)
        m_Device->Release();
    if (m_Port)
        m_Port->Release();
}

STDMETHODIMP_(NTSTATUS)
CWaveUsb::NonDelegatingQueryInterface(
    IN REFIID Interface,
    OUT PVOID *Object)
{
    PAGED_CODE();

    if (IsEqualGUIDAligned(Interface, IID_IUnknown) || IsEqualGUIDAligned(Interface, IID_IMiniport) ||
        IsEqualGUIDAligned(Interface, IID_IMiniportWaveCyclic))
    {
        *Object = PVOID(PMINIPORTWAVECYCLIC(this));
        AddRef();
        return STATUS_SUCCESS;
    }
    *Object = NULL;
    return STATUS_INVALID_PARAMETER;
}

STDMETHODIMP_(NTSTATUS)
CWaveUsb::Init(
    IN PUNKNOWN UnknownAdapter,
    IN PRESOURCELIST ResourceList,
    IN PPORTWAVECYCLIC Port)
{
    PHDACODEC Device;
    NTSTATUS Status;

    PAGED_CODE();
    UNREFERENCED_PARAMETER(ResourceList);

    Status = UnknownAdapter->QueryInterface(IID_IHDACodec, (PVOID *)&Device);
    if (!NT_SUCCESS(Status))
        return Status;
    m_Device = static_cast<CUsbSound *>(Device);
    m_Port = Port;
    m_Port->AddRef();
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CWaveUsb::GetDescription(
    OUT PPCFILTER_DESCRIPTOR *Description)
{
    PAGED_CODE();

    *Description = !m_Device->HasCapture() ? &WaveRenderOnlyDescriptor :
                   !m_Device->HasRender() ? &WaveCaptureOnlyDescriptor : &WaveFilterDescriptor;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CWaveUsb::DataRangeIntersection(
    IN ULONG PinId,
    IN PKSDATARANGE DataRange,
    IN PKSDATARANGE MatchingDataRange,
    IN ULONG OutputBufferLength,
    OUT PVOID ResultantFormat OPTIONAL,
    OUT PULONG ResultantFormatLength)
{
    PKSDATARANGE_AUDIO AudioRange;
    PKSDATAFORMAT_WAVEFORMATEX WaveFormat;
    ULONG SampleRate;

    PAGED_CODE();

    UNREFERENCED_PARAMETER(MatchingDataRange);

    /* the sinks are 0 and 2, or only 0 */
    if (PinId & 1)
        return STATUS_NO_MATCH;

    if (!IsEqualGUIDAligned(DataRange->MajorFormat, KSDATAFORMAT_TYPE_AUDIO) &&
        !IsEqualGUIDAligned(DataRange->MajorFormat, KSDATAFORMAT_TYPE_WILDCARD))
    {
        return STATUS_NO_MATCH;
    }

    if (!IsEqualGUIDAligned(DataRange->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) &&
        !IsEqualGUIDAligned(DataRange->SubFormat, KSDATAFORMAT_SUBTYPE_WILDCARD))
    {
        return STATUS_NO_MATCH;
    }

    if (!IsEqualGUIDAligned(DataRange->Specifier, KSDATAFORMAT_SPECIFIER_WAVEFORMATEX) &&
        !IsEqualGUIDAligned(DataRange->Specifier, KSDATAFORMAT_SPECIFIER_WILDCARD))
    {
        return STATUS_NO_MATCH;
    }

    *ResultantFormatLength = sizeof(KSDATAFORMAT_WAVEFORMATEX);

    if (OutputBufferLength == 0)
        return STATUS_BUFFER_OVERFLOW;

    if (OutputBufferLength < sizeof(KSDATAFORMAT_WAVEFORMATEX))
        return STATUS_BUFFER_TOO_SMALL;

    SampleRate = WAVE_DEFAULT_RATE;

    if (DataRange->FormatSize >= sizeof(KSDATARANGE_AUDIO))
    {
        AudioRange = (PKSDATARANGE_AUDIO)DataRange;

        if (AudioRange->MaximumChannels < 2 ||
            AudioRange->MinimumBitsPerSample > 16 ||
            AudioRange->MaximumBitsPerSample < 16 ||
            AudioRange->MinimumSampleFrequency > WAVE_MAX_SAMPLE_RATE ||
            AudioRange->MaximumSampleFrequency < WAVE_MIN_SAMPLE_RATE)
        {
            return STATUS_NO_MATCH;
        }

        if (AudioRange->MaximumSampleFrequency < SampleRate)
            SampleRate = AudioRange->MaximumSampleFrequency;
        if (AudioRange->MinimumSampleFrequency > SampleRate)
            SampleRate = AudioRange->MinimumSampleFrequency;
    }

    WaveFormat = (PKSDATAFORMAT_WAVEFORMATEX)ResultantFormat;
    RtlZeroMemory(WaveFormat, sizeof(KSDATAFORMAT_WAVEFORMATEX));

    WaveFormat->DataFormat.FormatSize = sizeof(KSDATAFORMAT_WAVEFORMATEX);
    WaveFormat->DataFormat.MajorFormat = KSDATAFORMAT_TYPE_AUDIO;
    WaveFormat->DataFormat.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
    WaveFormat->DataFormat.Specifier = KSDATAFORMAT_SPECIFIER_WAVEFORMATEX;
    WaveFormat->DataFormat.SampleSize = 4;

    WaveFormat->WaveFormatEx.wFormatTag = WAVE_FORMAT_PCM;
    WaveFormat->WaveFormatEx.nChannels = 2;
    WaveFormat->WaveFormatEx.nSamplesPerSec = SampleRate;
    WaveFormat->WaveFormatEx.wBitsPerSample = 16;
    WaveFormat->WaveFormatEx.nBlockAlign = 4;
    WaveFormat->WaveFormatEx.nAvgBytesPerSec = SampleRate * 4;
    WaveFormat->WaveFormatEx.cbSize = 0;

    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CWaveUsb::NewStream(
    OUT PMINIPORTWAVECYCLICSTREAM *Stream,
    IN PUNKNOWN OuterUnknown OPTIONAL,
    IN POOL_TYPE PoolType,
    IN ULONG Pin,
    IN BOOLEAN Capture,
    IN PKSDATAFORMAT DataFormat,
    OUT PDMACHANNEL *DmaChannel,
    OUT PSERVICEGROUP *ServiceGroup)
{
    CStreamUsb *NewStream;
    NTSTATUS Status;

    PAGED_CODE();
    UNREFERENCED_PARAMETER(OuterUnknown);
    UNREFERENCED_PARAMETER(Pin);

    if (!(Capture ? m_Device->HasCapture() : m_Device->HasRender()))
        return STATUS_INVALID_PARAMETER;

    NewStream = new(PoolType, USBA_TAG) CStreamUsb(NULL);
    if (!NewStream)
        return STATUS_INSUFFICIENT_RESOURCES;
    NewStream->AddRef();

    Status = NewStream->Init(this, Capture ? TRUE : FALSE, DataFormat);
    if (!NT_SUCCESS(Status))
    {
        NewStream->Release();
        return Status;
    }

    /* the port releases neither the channel nor the group, so they come without a reference */
    *Stream = (PMINIPORTWAVECYCLICSTREAM)NewStream;
    *DmaChannel = (PDMACHANNEL)NewStream;
    *ServiceGroup = NewStream->m_ServiceGroup;
    return STATUS_SUCCESS;
}

/*****************************************************************************
 * Making and ending a stream
 */
CStreamUsb::~CStreamUsb()
{
    ULONG i;

    PAGED_CODE();

    if (m_Pipe)
    {
        Stop();
        m_Device->ClosePipes(m_Capture);
    }

    for (i = 0; i < RTL_NUMBER_OF(m_Requests); i++)
    {
        if (m_Requests[i].Irp)
            IoFreeIrp(m_Requests[i].Irp);
        if (m_Requests[i].Urb)
            ExFreePoolWithTag(m_Requests[i].Urb, USBA_TAG);
        if (m_Requests[i].Buffer)
            ExFreePoolWithTag(m_Requests[i].Buffer, USBA_TAG);
    }
    if (m_Ring)
        ExFreePoolWithTag(m_Ring, USBA_TAG);
    if (m_ServiceGroup)
        m_ServiceGroup->Release();
    if (m_Port)
        m_Port->Release();
    if (m_Device)
        m_Device->Release();
    if (m_Miniport)
    {
        if (m_Active)
            InterlockedExchange(&m_Miniport->m_StreamActive[m_Capture], 0);
        m_Miniport->Release();
    }
}

STDMETHODIMP_(NTSTATUS)
CStreamUsb::NonDelegatingQueryInterface(
    IN REFIID Interface,
    OUT PVOID *Object)
{
    PAGED_CODE();

    if (IsEqualGUIDAligned(Interface, IID_IUnknown) ||
        IsEqualGUIDAligned(Interface, IID_IMiniportWaveCyclicStream))
    {
        *Object = PVOID(PMINIPORTWAVECYCLICSTREAM(this));
    }
    else if (IsEqualGUIDAligned(Interface, IID_IDmaChannel))
    {
        *Object = PVOID(PDMACHANNEL(this));
    }
    else
    {
        *Object = NULL;
        return STATUS_INVALID_PARAMETER;
    }
    AddRef();
    return STATUS_SUCCESS;
}

/* The rate, or 0 if it's nothing for us */
ULONG
CStreamUsb::ReadFormat(
    IN PKSDATAFORMAT DataFormat)
{
    PWAVEFORMATEX Wave = &((PKSDATAFORMAT_WAVEFORMATEX)DataFormat)->WaveFormatEx;

    PAGED_CODE();

    if (DataFormat->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX) ||
        !IsEqualGUIDAligned(DataFormat->MajorFormat, KSDATAFORMAT_TYPE_AUDIO) ||
        !IsEqualGUIDAligned(DataFormat->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) ||
        !IsEqualGUIDAligned(DataFormat->Specifier, KSDATAFORMAT_SPECIFIER_WAVEFORMATEX) ||
        Wave->wFormatTag != WAVE_FORMAT_PCM || Wave->wBitsPerSample != 16 || Wave->nChannels != 2 ||
        Wave->nSamplesPerSec < WAVE_MIN_SAMPLE_RATE || Wave->nSamplesPerSec > WAVE_MAX_SAMPLE_RATE)
    {
        return 0;
    }
    return Wave->nSamplesPerSec;
}

NTSTATUS
CStreamUsb::Init(
    IN CWaveUsb *Miniport,
    IN BOOLEAN Capture,
    IN PKSDATAFORMAT DataFormat)
{
    const USBA_FORMAT *Format;
    ULONG i, Interval;
    NTSTATUS Status;

    PAGED_CODE();

    m_Rate = ReadFormat(DataFormat);
    if (!m_Rate)
        return STATUS_INVALID_PARAMETER;

    m_Capture = Capture;
    if (InterlockedCompareExchange(&Miniport->m_StreamActive[Capture], 1, 0))
        return STATUS_INSUFFICIENT_RESOURCES;

    m_Active = TRUE;
    m_Miniport = Miniport;
    m_Miniport->AddRef();
    m_Device = Miniport->m_Device;
    m_Device->AddRef();
    m_Port = Miniport->m_Port;
    m_Port->AddRef();

    m_State = KSSTATE_STOP;
    KeInitializeSpinLock(&m_Lock);
    KeInitializeEvent(&m_AllBack, NotificationEvent, TRUE);
    KeInitializeTimerEx(&m_Timer, NotificationTimer);
    KeInitializeDpc(&m_Dpc, ClockTick, this);

    Status = PcNewServiceGroup(&m_ServiceGroup, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Format = m_Device->GetFormat(Capture);
    m_DeviceRate = m_Device->PickRate(Capture, m_Rate);
    m_FrameSize = Format->Channels * Format->SampleBytes;
    Interval = min(max(Format->Interval, 1), 4) - 1;
    m_PacketsPerSecond = m_Device->IsHighSpeed() ? 8000 >> Interval : 1000;
    m_PacketSize = Format->MaxPacket;
    m_Packets = m_PacketsPerSecond * REQUEST_MS / 1000;
    if (!m_FrameSize || m_PacketSize < m_FrameSize || !m_Packets)
        return STATUS_DEVICE_DATA_ERROR;

    m_Nominal = m_PerPacket = (ULONG)(((ULONGLONG)m_DeviceRate << 16) / m_PacketsPerSecond);
    /* playing: ring frames for each device frame; recording: device frames for each ring frame */
    m_Step = Capture ? (ULONG)(((ULONGLONG)m_DeviceRate << 16) / m_Rate)
                     : (ULONG)(((ULONGLONG)m_Rate << 16) / m_DeviceRate);

    m_RingSize = m_Allocated = m_Rate * RING_MS / 1000 * FRAME_BYTES;
    m_Ring = (PUCHAR)ExAllocatePoolZero(NonPagedPool, m_Allocated, USBA_TAG);
    if (!m_Ring)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = m_Device->OpenPipes(Capture, m_DeviceRate, &m_Pipe, &m_SyncPipe);
    if (!NT_SUCCESS(Status))
        return Status;

    for (i = 0; i < REQUESTS && NT_SUCCESS(Status); i++)
        Status = AddRequest(&m_Requests[i], m_Packets, m_Packets * m_PacketSize);
    if (NT_SUCCESS(Status) && m_SyncPipe)
    {
        Status = AddRequest(&m_Requests[REQUESTS], 1, Format->SyncMaxPacket);
        m_Requests[REQUESTS].Sync = TRUE;
    }

    DPRINT1("USBAUDIO: %s ready: %lu Hz, the device %lu Hz, %lu packets a second%s: 0x%lx\n",
            Capture ? "recording" : "playing", m_Rate, m_DeviceRate, m_PacketsPerSecond,
            m_SyncPipe ? ", its own clock" : "", Status);
    return Status;
}

NTSTATUS
CStreamUsb::AddRequest(
    PUSBA_REQUEST Request,
    ULONG Packets,
    ULONG Size)
{
    PAGED_CODE();

    Request->Stream = this;
    Request->Irp = IoAllocateIrp(m_Device->LowerDevice()->StackSize, FALSE);
    Request->Urb = (PURB)ExAllocatePoolZero(NonPagedPool, GET_ISO_URB_SIZE(Packets), USBA_TAG);
    Request->Buffer = (PUCHAR)ExAllocatePoolZero(NonPagedPool, max(Size, 4), USBA_TAG);
    return Request->Irp && Request->Urb && Request->Buffer ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

/*****************************************************************************
 * Sound in and out of packets. All of this runs with the lock held.
 */

/* One sample in the device's size, from ours */
static inline PUCHAR
PutSample(
    PUCHAR Data,
    ULONG Bytes,
    LONG Value)
{
    ULONG i;

    for (i = 2; i < Bytes; i++)
        *Data++ = 0;
    *Data++ = (UCHAR)Value;
    *Data++ = (UCHAR)(Value >> 8);
    return Data;
}

ULONG
CStreamUsb::FillPacket(
    PUCHAR Data)
{
    const USBA_FORMAT *Format = m_Device->GetFormat(FALSE);
    BOOLEAN Quiet = m_Device->GetMute(FALSE) || !m_Running;
    ULONG Frames, i, c;

    m_Rest += m_PerPacket;
    Frames = min(m_Rest >> 16, m_PacketSize / m_FrameSize);
    m_Rest &= 0xffff;

    for (i = 0; i < Frames; i++)
    {
        const SHORT *Now = (const SHORT *)(m_Ring + m_Position);
        LONG Left = Now[0], Right = Now[1];

        if (m_Step != 0x10000)
        {
            /* somewhere between the frame before and this one */
            Left = m_Last[0] + (((Left - m_Last[0]) * (LONG)(m_Phase >> 2)) >> 14);
            Right = m_Last[1] + (((Right - m_Last[1]) * (LONG)(m_Phase >> 2)) >> 14);
        }
        if (Quiet)
            Left = Right = 0;

        if (Format->Channels == 1)
        {
            Data = PutSample(Data, Format->SampleBytes, (Left + Right) / 2);
        }
        else
        {
            Data = PutSample(Data, Format->SampleBytes, Left);
            Data = PutSample(Data, Format->SampleBytes, Right);
            for (c = 2; c < Format->Channels; c++)
                Data = PutSample(Data, Format->SampleBytes, 0);
        }

        for (m_Phase += m_Step; m_Phase >= 0x10000; m_Phase -= 0x10000)
        {
            Now = (const SHORT *)(m_Ring + m_Position);
            m_Last[0] = Now[0];
            m_Last[1] = Now[1];
            m_Position = m_Position + FRAME_BYTES >= m_RingSize ? 0 : m_Position + FRAME_BYTES;
        }
    }
    return Frames * m_FrameSize;
}

void
CStreamUsb::PutFrame(
    SHORT Left,
    SHORT Right)
{
    SHORT *Frame = (SHORT *)(m_Ring + m_Position);

    Frame[0] = Left;
    Frame[1] = Right;
    m_Position = m_Position + FRAME_BYTES >= m_RingSize ? 0 : m_Position + FRAME_BYTES;
}

void
CStreamUsb::EmptyPacket(
    const UCHAR *Data,
    ULONG Length)
{
    const USBA_FORMAT *Format = m_Device->GetFormat(TRUE);
    BOOLEAN Quiet = m_Device->GetMute(TRUE);
    ULONG Frames = Length / m_FrameSize, i;

    for (i = 0; i < Frames; i++, Data += m_FrameSize)
    {
        /* the two upper bytes of a sample are ours */
        const UCHAR *Second = Data + (Format->Channels > 1 ? Format->SampleBytes : 0);
        ULONG Skip = Format->SampleBytes - 2;
        SHORT Left = (SHORT)(Data[Skip] | (Data[Skip + 1] << 8));
        SHORT Right = (SHORT)(Second[Skip] | (Second[Skip + 1] << 8));

        if (Quiet)
            Left = Right = 0;

        if (m_Step == 0x10000)
        {
            PutFrame(Left, Right);
            continue;
        }

        for (; m_Phase < 0x10000; m_Phase += m_Step)
        {
            PutFrame((SHORT)(m_Last[0] + (((Left - m_Last[0]) * (LONG)(m_Phase >> 2)) >> 14)),
                     (SHORT)(m_Last[1] + (((Right - m_Last[1]) * (LONG)(m_Phase >> 2)) >> 14)));
        }
        m_Phase -= 0x10000;
        m_Last[0] = Left;
        m_Last[1] = Right;
    }
}

/* The device says how many frames it plays in a (micro)frame: 10.14 or 16.16 */
void
CStreamUsb::ReadSync(
    PUSBA_REQUEST Request)
{
    ULONG Length = Request->Urb->UrbIsochronousTransfer.IsoPacket[0].Length, Value;

    if (Length < 3)
        return;
    Value = Request->Buffer[0] | (Request->Buffer[1] << 8) | (Request->Buffer[2] << 16);
    if (Length >= 4)
        Value |= Request->Buffer[3] << 24;
    if (!m_Device->IsHighSpeed())
        Value = (Value & 0xffffff) << 2;
    else
        Value *= 8000 / m_PacketsPerSecond;

    /* nonsense is ignored */
    if (Value > m_Nominal - m_Nominal / 8 && Value < m_Nominal + m_Nominal / 8)
        m_PerPacket = Value;
}

/*****************************************************************************
 * The packets
 */
void
CStreamUsb::Prepare(
    PUSBA_REQUEST Request)
{
    struct _URB_ISOCH_TRANSFER *Urb = &Request->Urb->UrbIsochronousTransfer;
    BOOLEAN In = m_Capture || Request->Sync;
    ULONG Packets = Request->Sync ? 1 : m_Packets, Offset = 0, i;

    RtlZeroMemory(Urb, GET_ISO_URB_SIZE(Packets));
    Urb->Hdr.Function = URB_FUNCTION_ISOCH_TRANSFER;
    Urb->Hdr.Length = (USHORT)GET_ISO_URB_SIZE(Packets);
    Urb->PipeHandle = Request->Sync ? m_SyncPipe : m_Pipe;
    Urb->TransferFlags = USBD_START_ISO_TRANSFER_ASAP |
                         (In ? USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK : USBD_TRANSFER_DIRECTION_OUT);
    Urb->TransferBuffer = Request->Buffer;
    Urb->NumberOfPackets = Packets;

    for (i = 0; i < Packets; i++)
    {
        Urb->IsoPacket[i].Offset = Offset;
        if (Request->Sync)
            Offset += m_Device->GetFormat(FALSE)->SyncMaxPacket;
        else if (m_Capture)
            Offset += m_PacketSize;
        else
            Offset += FillPacket(Request->Buffer + Offset);
    }
    Urb->TransferBufferLength = Offset;
}

void
CStreamUsb::Send(
    PUSBA_REQUEST Request)
{
    PIO_STACK_LOCATION Stack;

    IoReuseIrp(Request->Irp, STATUS_NOT_SUPPORTED);
    Stack = IoGetNextIrpStackLocation(Request->Irp);
    Stack->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    Stack->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_URB;
    Stack->Parameters.Others.Argument1 = Request->Urb;
    IoSetCompletionRoutine(Request->Irp, Completed, Request, TRUE, TRUE, TRUE);
    IoCallDriver(m_Device->LowerDevice(), Request->Irp);
}

NTSTATUS
NTAPI
CStreamUsb::Completed(
    PDEVICE_OBJECT DeviceObject,
    PIRP Irp,
    PVOID Context)
{
    PUSBA_REQUEST Request = (PUSBA_REQUEST)Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    Request->Stream->Done(Request, Irp->IoStatus.Status);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

void
CStreamUsb::Done(
    PUSBA_REQUEST Request,
    NTSTATUS Status)
{
    struct _URB_ISOCH_TRANSFER *Urb = &Request->Urb->UrbIsochronousTransfer;
    BOOLEAN Again;
    KIRQL OldIrql;
    ULONG i;

    KeAcquireSpinLock(&m_Lock, &OldIrql);
    if (m_Running && NT_SUCCESS(Status))
    {
        m_Errors = 0;
        if (Request->Sync)
        {
            ReadSync(Request);
        }
        else if (m_Capture)
        {
            for (i = 0; i < m_Packets; i++)
            {
                if (USBD_SUCCESS(Urb->IsoPacket[i].Status) &&
                    Urb->IsoPacket[i].Length <= m_PacketSize)
                {
                    EmptyPacket(Request->Buffer + Urb->IsoPacket[i].Offset, Urb->IsoPacket[i].Length);
                }
            }
        }
    }
    else if (m_Running && !Request->Sync && ++m_Errors >= MAX_ERRORS)
    {
        DeviceGone();
    }

    /* a clock that doesn't work isn't asked again, the usual rate has to do */
    Again = m_Running && (NT_SUCCESS(Status) || !Request->Sync);
    if (Again)
        Prepare(Request);
    KeReleaseSpinLock(&m_Lock, OldIrql);

    if (!Again)
    {
        if (!InterlockedDecrement(&m_Pending))
            KeSetEvent(&m_AllBack, IO_SOUND_INCREMENT, FALSE);
        return;
    }

    if (!Request->Sync)
        m_Port->Notify(m_ServiceGroup);
    Send(Request);
}

/* Called with the lock held. The ring goes on turning, or programs would wait for ever. */
void
CStreamUsb::DeviceGone(void)
{
    LARGE_INTEGER Due;

    DPRINT1("USBAUDIO: the device doesn't answer any more\n");
    m_Running = FALSE;
    m_Ghost = TRUE;
    Due.QuadPart = -10000LL * 10;
    KeSetTimerEx(&m_Timer, Due, 10, &m_Dpc);
}

VOID
NTAPI
CStreamUsb::ClockTick(
    PKDPC Dpc,
    PVOID Context,
    PVOID Arg1,
    PVOID Arg2)
{
    CStreamUsb *This = (CStreamUsb *)Context;
    ULONG Bytes = This->m_Rate / 64 * FRAME_BYTES;      /* about as long as a tick */

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    KeAcquireSpinLockAtDpcLevel(&This->m_Lock);
    if (This->m_Capture)
        RtlZeroMemory(This->m_Ring, This->m_RingSize);
    This->m_Position = (This->m_Position + Bytes) % This->m_RingSize;
    KeReleaseSpinLockFromDpcLevel(&This->m_Lock);
    This->m_Port->Notify(This->m_ServiceGroup);
}

NTSTATUS
CStreamUsb::Start(void)
{
    ULONG Count = REQUESTS + (m_SyncPipe ? 1 : 0), i;
    KIRQL OldIrql;

    if (m_Running || m_Ghost)
        return STATUS_SUCCESS;

    KeAcquireSpinLock(&m_Lock, &OldIrql);
    m_Errors = 0;
    m_Rest = 0;
    m_PerPacket = m_Nominal;
    m_Pending = Count;
    KeClearEvent(&m_AllBack);
    /* silence first: the port hasn't put anything in the ring yet */
    if (!m_Capture)
    {
        ULONG Position = m_Position, Phase = m_Phase;

        for (i = 0; i < REQUESTS; i++)
            Prepare(&m_Requests[i]);
        m_Position = Position;
        m_Phase = Phase;
        m_Last[0] = m_Last[1] = 0;
    }
    else
    {
        for (i = 0; i < REQUESTS; i++)
            Prepare(&m_Requests[i]);
    }
    if (m_SyncPipe)
        Prepare(&m_Requests[REQUESTS]);
    m_Running = TRUE;
    KeReleaseSpinLock(&m_Lock, OldIrql);

    for (i = 0; i < Count; i++)
        Send(&m_Requests[i]);
    return STATUS_SUCCESS;
}

void
CStreamUsb::Stop(void)
{
    LARGE_INTEGER Timeout;
    KIRQL OldIrql;
    ULONG i;

    PAGED_CODE();

    KeAcquireSpinLock(&m_Lock, &OldIrql);
    m_Running = FALSE;
    KeReleaseSpinLock(&m_Lock, OldIrql);

    if (m_Ghost)
    {
        KeCancelTimer(&m_Timer);
        KeFlushQueuedDpcs();
        m_Ghost = FALSE;
    }

    /* They come back by themselves within 25 ms. If not, they're called back. */
    Timeout.QuadPart = -10000LL * 100;
    while (KeWaitForSingleObject(&m_AllBack, Executive, KernelMode, FALSE, &Timeout) == STATUS_TIMEOUT)
    {
        m_Device->AbortPipe(m_Pipe);
        if (m_SyncPipe)
            m_Device->AbortPipe(m_SyncPipe);
        for (i = 0; i < RTL_NUMBER_OF(m_Requests); i++)
        {
            if (m_Requests[i].Irp)
                IoCancelIrp(m_Requests[i].Irp);
        }
        Timeout.QuadPart = -10000LL * 1000;
    }
    /* the one who set the event may still be on his way out */
    KeFlushQueuedDpcs();
}

/*****************************************************************************
 * What the port asks for
 */
STDMETHODIMP_(NTSTATUS)
CStreamUsb::SetFormat(
    IN PKSDATAFORMAT DataFormat)
{
    PAGED_CODE();

    /* the port makes a new stream for another rate */
    return ReadFormat(DataFormat) == m_Rate ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

STDMETHODIMP_(ULONG)
CStreamUsb::SetNotificationFreq(
    IN ULONG Interval,
    OUT PULONG FrameSize)
{
    UNREFERENCED_PARAMETER(Interval);

    *FrameSize = m_RingSize / 2;
    return REQUEST_MS;
}

STDMETHODIMP_(void)
CStreamUsb::SetBufferSize(
    IN ULONG BufferSize)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&m_Lock, &OldIrql);
    if (BufferSize >= FRAME_BYTES && BufferSize <= m_Allocated)
    {
        m_RingSize = BufferSize - BufferSize % FRAME_BYTES;
        if (m_Position >= m_RingSize)
            m_Position = 0;
    }
    KeReleaseSpinLock(&m_Lock, OldIrql);
}

STDMETHODIMP_(NTSTATUS)
CStreamUsb::SetState(
    IN KSSTATE State)
{
    if (State == m_State)
        return STATUS_SUCCESS;

    if (State == KSSTATE_RUN)
        Start();
    else if (m_State == KSSTATE_RUN)
        Stop();

    if (State == KSSTATE_STOP)
    {
        m_Position = 0;
        m_Phase = 0;
        m_Last[0] = m_Last[1] = 0;
    }
    m_State = State;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CStreamUsb::GetPosition(
    OUT PULONG Position)
{
    *Position = m_Position;
    return STATUS_SUCCESS;
}

STDMETHODIMP_(NTSTATUS)
CStreamUsb::NormalizePhysicalPosition(
    IN OUT PLONGLONG PhysicalPosition)
{
    *PhysicalPosition = *PhysicalPosition * 10000000LL / (m_Rate * FRAME_BYTES);
    return STATUS_SUCCESS;
}
