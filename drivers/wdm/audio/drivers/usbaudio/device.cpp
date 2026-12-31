/*
 * PROJECT:     PawOS USB sound driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the device can do, its volume, and switching its streams on
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#include "device.h"

#define NDEBUG
#include <debug.h>

/* USB Device Class Definition for Audio Devices 1.0 */
#define AC_INTERFACE        0x24
#define AC_ENDPOINT         0x25
#define SUBCLASS_CONTROL    1
#define SUBCLASS_STREAMING  2

#define UNIT_INPUT_TERMINAL     2
#define UNIT_OUTPUT_TERMINAL    3
#define UNIT_MIXER              4
#define UNIT_SELECTOR           5
#define UNIT_FEATURE            6

#define TERMINAL_USB_STREAM 0x0101

#define SET_CUR     0x01
#define GET_CUR     0x81
#define GET_MIN     0x82
#define GET_MAX     0x83
#define GET_RES     0x84

#define FEATURE_MUTE        1
#define FEATURE_VOLUME      2

#define USBA_START_VOLUME_DB    (-20 * 0x10000)
#define ENDPOINT_RATE       1

#define WORD(p)     ((USHORT)((p)[0] | ((p)[1] << 8)))

NTSTATUS
NewUsbSound(
    OUT PUNKNOWN *Unknown,
    IN PUNKNOWN UnknownOuter OPTIONAL,
    IN POOL_TYPE PoolType)
{
    PAGED_CODE();
    STD_CREATE_BODY_WITH_TAG_(CUsbSound, Unknown, UnknownOuter, PoolType, USBA_TAG, PUNKNOWN);
}

CUsbSound::~CUsbSound()
{
    PAGED_CODE();

    if (m_Config)
        ExFreePoolWithTag(m_Config, USBA_TAG);
    if (m_LowerDevice)
        ObDereferenceObject(m_LowerDevice);
}

STDMETHODIMP_(NTSTATUS)
CUsbSound::NonDelegatingQueryInterface(
    IN REFIID Interface,
    OUT PVOID *Object)
{
    PAGED_CODE();

    if (IsEqualGUIDAligned(Interface, IID_IUnknown) || IsEqualGUIDAligned(Interface, IID_IHDACodec))
    {
        *Object = PVOID(PHDACODEC(this));
        AddRef();
        return STATUS_SUCCESS;
    }
    *Object = NULL;
    return STATUS_INVALID_PARAMETER;
}

/*****************************************************************************
 * Talking to the device
 */
NTSTATUS
CUsbSound::SubmitUrb(
    PURB Urb)
{
    IO_STATUS_BLOCK IoStatus;
    KEVENT Event;
    NTSTATUS Status;
    PIRP Irp;

    PAGED_CODE();

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(IOCTL_INTERNAL_USB_SUBMIT_URB, m_LowerDevice,
                                        NULL, 0, NULL, 0, TRUE, &Event, &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    IoGetNextIrpStackLocation(Irp)->Parameters.Others.Argument1 = Urb;
    Status = IoCallDriver(m_LowerDevice, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }
    if (NT_SUCCESS(Status) && !USBD_SUCCESS(Urb->UrbHeader.Status))
        Status = STATUS_IO_DEVICE_ERROR;
    return Status;
}

NTSTATUS
CUsbSound::GetDescriptor(
    UCHAR Type,
    PVOID Buffer,
    ULONG Length)
{
    struct _URB_CONTROL_DESCRIPTOR_REQUEST Urb;

    PAGED_CODE();

    RtlZeroMemory(&Urb, sizeof(Urb));
    UsbBuildGetDescriptorRequest((PURB)&Urb, sizeof(Urb), Type, 0, 0, Buffer, NULL, Length, NULL);
    return SubmitUrb((PURB)&Urb);
}

NTSTATUS
CUsbSound::ClassRequest(
    USHORT Function,
    BOOLEAN In,
    UCHAR Request,
    USHORT Value,
    USHORT Index,
    PVOID Data,
    ULONG Length)
{
    struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST *Urb;
    PUCHAR Buffer;
    NTSTATUS Status;

    PAGED_CODE();

    /* not from the stack, some host controllers want to read it themselves */
    Urb = (struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST *)
        ExAllocatePoolZero(NonPagedPool, sizeof(*Urb) + 8, USBA_TAG);
    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;
    Buffer = (PUCHAR)(Urb + 1);
    ASSERT(Length <= 8);
    if (!In)
        RtlCopyMemory(Buffer, Data, Length);

    UsbBuildVendorRequest((PURB)Urb, Function, sizeof(*Urb),
                          In ? USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK : USBD_TRANSFER_DIRECTION_OUT,
                          0, Request, Value, Index, Buffer, NULL, Length, NULL);
    Status = SubmitUrb((PURB)Urb);
    if (NT_SUCCESS(Status) && In)
    {
        if (Urb->TransferBufferLength < Length)
            Status = STATUS_DEVICE_DATA_ERROR;
        else
            RtlCopyMemory(Data, Buffer, Length);
    }
    ExFreePoolWithTag(Urb, USBA_TAG);
    return Status;
}

/* High speed has eight packets where full speed has one */
void
CUsbSound::AskSpeed(void)
{
    USB_BUS_INTERFACE_USBDI_V1 Bus;
    IO_STATUS_BLOCK IoStatus;
    PIO_STACK_LOCATION Stack;
    KEVENT Event;
    NTSTATUS Status;
    PIRP Irp;

    PAGED_CODE();

    RtlZeroMemory(&Bus, sizeof(Bus));
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_PNP, m_LowerDevice, NULL, 0, NULL, &Event, &IoStatus);
    if (!Irp)
        return;

    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MinorFunction = IRP_MN_QUERY_INTERFACE;
    Stack->Parameters.QueryInterface.InterfaceType = &USB_BUS_INTERFACE_USBDI_GUID;
    Stack->Parameters.QueryInterface.Size = sizeof(Bus);
    Stack->Parameters.QueryInterface.Version = USB_BUSIF_USBDI_VERSION_1;
    Stack->Parameters.QueryInterface.Interface = (PINTERFACE)&Bus;

    Status = IoCallDriver(m_LowerDevice, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }
    if (NT_SUCCESS(Status) && Bus.IsDeviceHighSpeed)
    {
        m_HighSpeed = Bus.IsDeviceHighSpeed(Bus.BusContext);
        if (Bus.InterfaceDereference)
            Bus.InterfaceDereference(Bus.BusContext);
        return;
    }

    /* Can't tell? The device's own version is a good guess: 2.0 is nearly always high speed. */
    DPRINT1("USBAUDIO: no answer about the speed (0x%lx)\n", Status);
}

/*****************************************************************************
 * Reading the description
 */

/* The descriptor after this one, or NULL. Every length is checked, devices lie. */
PUCHAR
CUsbSound::Next(
    PUCHAR Descriptor)
{
    PUCHAR End = (PUCHAR)m_Config + m_Config->wTotalLength;

    Descriptor += Descriptor[0];
    if (Descriptor + 2 > End || Descriptor[0] < 2 || Descriptor + Descriptor[0] > End)
        return NULL;
    return Descriptor;
}

static ULONG
RateScore(
    const USBA_FORMAT *Format,
    ULONG Wanted)
{
    ULONG Best = 0, i;

    if (!Format->RateCount)
        return Wanted >= Format->Rates[0] && Wanted <= Format->Rates[1] ? 3 : 1;
    for (i = 0; i < Format->RateCount; i++)
    {
        if (Format->Rates[i] == Wanted)
            return 3;
        if (Format->Rates[i] > Best)
            Best = Format->Rates[i];
    }
    return Best >= 32000 ? 2 : 1;
}

/* Our sound is stereo with 16 bits at 48000: the closer, the better */
static ULONG
FormatScore(
    const USBA_FORMAT *Format,
    BOOLEAN Capture)
{
    ULONG Score = RateScore(Format, 48000) * 100;

    if (Format->Channels == 2)
        Score += 30;
    else if (Format->Channels == 1)
        Score += Capture ? 20 : 10;
    if (Format->SampleBytes == 2)
        Score += 3;
    else if (Format->SampleBytes == 3)
        Score += 2;
    else if (Format->SampleBytes == 4)
        Score += 1;
    return Score;
}

void
CUsbSound::ParseFormats(void)
{
    ULONG BestScore[2] = { 0, 0 };
    PUCHAR d = (PUCHAR)m_Config;
    USBA_FORMAT Format;
    BOOLEAN InStream = FALSE, Pcm = FALSE, HaveFormat = FALSE;
    UCHAR Attributes = 0;
    ULONG i;

    PAGED_CODE();

    RtlZeroMemory(&Format, sizeof(Format));
    for (;;)
    {
        d = Next(d);

        /* a setting ends where the next one starts */
        if ((!d || d[1] == USB_INTERFACE_DESCRIPTOR_TYPE) && InStream && Pcm && HaveFormat && Format.Endpoint)
        {
            BOOLEAN Capture = (Format.Endpoint & 0x80) != 0;
            ULONG Score = FormatScore(&Format, Capture);

            DPRINT1("USBAUDIO: %s %u.%u: %u channels, %u bytes, %lu to %lu Hz (%lu), endpoint 0x%x, "
                    "packet %u, sync 0x%x, terminal %u\n",
                    Capture ? "records" : "plays", Format.Interface, Format.Alternate,
                    Format.Channels, Format.SampleBytes, Format.Rates[0],
                    Format.Rates[Format.RateCount ? Format.RateCount - 1 : 1], Format.RateCount,
                    Format.Endpoint, Format.MaxPacket, Format.SyncEndpoint, Format.Terminal);
            if (Score > BestScore[Capture])
            {
                BestScore[Capture] = Score;
                m_Format[Capture] = Format;
                m_HasFormat[Capture] = TRUE;
            }
        }
        if (!d)
            break;

        if (d[1] == USB_INTERFACE_DESCRIPTOR_TYPE && d[0] >= 9)
        {
            RtlZeroMemory(&Format, sizeof(Format));
            Format.Interface = d[2];
            Format.Alternate = d[3];
            Pcm = HaveFormat = FALSE;
            /* protocol 0x20 is version 2 of the class, that one describes itself differently */
            InStream = d[5] == USB_DEVICE_CLASS_AUDIO && d[6] == SUBCLASS_STREAMING && d[7] == 0;
            if (d[5] == USB_DEVICE_CLASS_AUDIO && d[6] == SUBCLASS_CONTROL)
                m_ControlInterface = d[2];
        }
        else if (InStream && d[1] == AC_INTERFACE && d[0] >= 7 && d[2] == 1)
        {
            Format.Terminal = d[3];
            Pcm = WORD(d + 5) == 1;
        }
        else if (InStream && d[1] == AC_INTERFACE && d[0] >= 8 && d[2] == 2 && d[3] == 1)
        {
            Format.Channels = d[4];
            Format.SampleBytes = d[5];
            Format.RateCount = min(d[7], RTL_NUMBER_OF(Format.Rates));
            HaveFormat = Format.Channels >= 1 && Format.Channels <= USBA_MAX_CHANNELS &&
                         Format.SampleBytes >= 2 && Format.SampleBytes <= 4 &&
                         d[0] >= 8 + 3 * (d[7] ? d[7] : 2);
            for (i = 0; HaveFormat && i < (Format.RateCount ? Format.RateCount : 2); i++)
            {
                Format.Rates[i] = d[8 + i * 3] | (d[9 + i * 3] << 8) | (d[10 + i * 3] << 16);
                if (Format.Rates[i] < 4000 || Format.Rates[i] > 768000)
                    HaveFormat = FALSE;
            }
        }
        else if (InStream && d[1] == USB_ENDPOINT_DESCRIPTOR_TYPE && d[0] >= 7 && (d[3] & 3) == 1)
        {
            if (!Format.Endpoint)
            {
                Format.Endpoint = d[2];
                Format.MaxPacket = (USHORT)((WORD(d + 4) & 0x7ff) * (1 + ((WORD(d + 4) >> 11) & 3)));
                Format.Interval = d[6];
                Attributes = d[3];
            }
            else if (!(Format.Endpoint & 0x80) && (d[2] & 0x80) && (Attributes & 0xc) == 4)
            {
                Format.SyncEndpoint = d[2];
                Format.SyncMaxPacket = WORD(d + 4) & 0x7ff;
                Format.SyncInterval = d[6];
            }
        }
        else if (InStream && d[1] == AC_ENDPOINT && d[0] >= 4 && d[2] == 1)
        {
            Format.CanSetRate = d[3] & 1;
        }
    }
}

PUCHAR
CUsbSound::FindUnit(
    UCHAR Id)
{
    PUCHAR d = (PUCHAR)m_Config;
    BOOLEAN Control = FALSE;

    while ((d = Next(d)) != NULL)
    {
        if (d[1] == USB_INTERFACE_DESCRIPTOR_TYPE && d[0] >= 9)
            Control = d[5] == USB_DEVICE_CLASS_AUDIO && d[6] == SUBCLASS_CONTROL;
        else if (Control && d[1] == AC_INTERFACE && d[0] >= 6 && d[2] >= UNIT_INPUT_TERMINAL && d[3] == Id)
            return d;
    }
    return NULL;
}

/*
 * Walks from unit Id back to where the sound comes from: terminal Terminal, or any
 * that isn't the PC if that is 0. Notes the volume and mute it passes on the way.
 */
BOOLEAN
CUsbSound::FindVolume(
    UCHAR Id,
    UCHAR Terminal,
    PUSBA_VOLUME Volume,
    ULONG Depth)
{
    PUCHAR d = FindUnit(Id);
    ULONG i;

    if (!d || Depth > 12)
        return FALSE;

    switch (d[2])
    {
        case UNIT_INPUT_TERMINAL:
            return Terminal ? d[3] == Terminal : WORD(d + 4) != TERMINAL_USB_STREAM;

        case UNIT_MIXER:
        case UNIT_SELECTOR:
            for (i = 0; i < d[4] && 5 + i < d[0]; i++)
            {
                if (FindVolume(d[5 + i], Terminal, Volume, Depth + 1))
                    return TRUE;
            }
            return FALSE;

        case UNIT_FEATURE:
        {
            ULONG Size = d[5], Channels;

            if (!FindVolume(d[4], Terminal, Volume, Depth + 1))
                return FALSE;
            if (!Size || d[0] < 7 + Size)
                return TRUE;

            Channels = (d[0] - 7) / Size;       /* the first is for all of them */
            if (!Volume->HasMute && (d[6] & 1))
            {
                Volume->HasMute = TRUE;
                Volume->MuteUnit = d[3];
            }
            if (!Volume->ChannelCount)
            {
                Volume->Unit = d[3];
                if (d[6] & 2)
                {
                    Volume->ChannelCount = 1;
                    Volume->Channel[0] = 0;
                }
                else
                {
                    for (i = 1; i < Channels && Volume->ChannelCount < 2; i++)
                    {
                        if (d[6 + i * Size] & 2)
                            Volume->Channel[Volume->ChannelCount++] = (UCHAR)i;
                    }
                }
            }
            return TRUE;
        }

        default:
            /* processing and extension units: number of inputs and the inputs, a bit further back */
            for (i = 0; d[0] >= 8 && i < d[6] && 7 + i < d[0]; i++)
            {
                if (FindVolume(d[7 + i], Terminal, Volume, Depth + 1))
                    return TRUE;
            }
            return FALSE;
    }
}

void
CUsbSound::ReadVolume(
    PUSBA_VOLUME Volume,
    BOOLEAN Capture)
{
    USHORT Index = (USHORT)((Volume->Unit << 8) | m_ControlInterface);
    SHORT Value[4] = { 0, 0, 0, 0 };
    static const UCHAR Request[] = { GET_MIN, GET_MAX, GET_RES };
    UCHAR Muted = 0;
    ULONG c, i;

    PAGED_CODE();

    if (Volume->ChannelCount)
    {
        for (i = 0; i < RTL_NUMBER_OF(Request); i++)
        {
            if (!NT_SUCCESS(ClassRequest(URB_FUNCTION_CLASS_INTERFACE, TRUE, Request[i],
                                         (USHORT)((FEATURE_VOLUME << 8) | Volume->Channel[0]),
                                         Index, &Value[i], sizeof(SHORT))) && i < 2)
            {
                Volume->ChannelCount = 0;
                break;
            }
        }
    }
    if (Volume->ChannelCount && Value[1] > Value[0])
    {
        /* 1/256 dB there, 1/65536 dB here */
        Volume->Minimum = Value[0] == -32768 ? -32767 * 256 : Value[0] * 256;
        Volume->Maximum = Value[1] * 256;
        Volume->Step = max(Value[2], 1) * 256;
        for (c = 0; c < Volume->ChannelCount; c++)
        {
            Value[3] = Value[1];
            ClassRequest(URB_FUNCTION_CLASS_INTERFACE, TRUE, GET_CUR,
                         (USHORT)((FEATURE_VOLUME << 8) | Volume->Channel[c]),
                         Index, &Value[3], sizeof(SHORT));
            Volume->Level[c] = Value[3] * 256;
        }
        if (Volume->ChannelCount == 1)
            Volume->Level[1] = Volume->Level[0];
        DPRINT1("USBAUDIO: volume in unit %u, %lu channels, %d to %d dB, now %d\n",
                Volume->Unit, Volume->ChannelCount, Value[0] / 256, Value[1] / 256, Volume->Level[0] / 65536);
    }
    else
    {
        Volume->ChannelCount = 0;
    }

    /* A headset remembers what the last PC told it, such as muted at full volume.
       Begin at a friendly level, and only then let it be heard. */
    if (Volume->ChannelCount && !Capture)
        SetVolume(FALSE, MAXULONG, USBA_START_VOLUME_DB);

    if (Volume->HasMute)
    {
        ClassRequest(URB_FUNCTION_CLASS_INTERFACE, FALSE, SET_CUR, FEATURE_MUTE << 8,
                     (USHORT)((Volume->MuteUnit << 8) | m_ControlInterface), &Muted, 1);
    }
}

void
CUsbSound::ParseVolumes(void)
{
    PUCHAR d = (PUCHAR)m_Config;
    BOOLEAN Control = FALSE;

    PAGED_CODE();

    while ((d = Next(d)) != NULL)
    {
        USHORT Type;

        if (d[1] == USB_INTERFACE_DESCRIPTOR_TYPE && d[0] >= 9)
            Control = d[5] == USB_DEVICE_CLASS_AUDIO && d[6] == SUBCLASS_CONTROL;
        if (!Control || d[1] != AC_INTERFACE || d[0] < 9 || d[2] != UNIT_OUTPUT_TERMINAL)
            continue;

        Type = WORD(d + 4);
        if (Type != TERMINAL_USB_STREAM && m_HasFormat[0])
        {
            USBA_VOLUME Volume;

            RtlZeroMemory(&Volume, sizeof(Volume));
            if (FindVolume(d[7], m_Format[0].Terminal, &Volume, 0) && !m_Volume[0].Unit)
            {
                m_Volume[0] = Volume;
                /*
                 * 0x0302 headphones, 0x04xx headsets; the rest of 0x03xx are speakers. But many
                 * headsets, such as Razer's, say speaker, too: the microphone gives them away.
                 */
                m_IsSpeaker = (Type >> 8) == 3 && Type != 0x0302 && Type != 0x0303 && !m_HasFormat[1];
            }
        }
        else if (Type == TERMINAL_USB_STREAM && m_HasFormat[1] && d[3] == m_Format[1].Terminal)
        {
            FindVolume(d[7], 0, &m_Volume[1], 0);
        }
    }
    ReadVolume(&m_Volume[0], FALSE);
    ReadVolume(&m_Volume[1], TRUE);
}

NTSTATUS
CUsbSound::SelectConfiguration(void)
{
    USBD_INTERFACE_LIST_ENTRY *List;
    PUCHAR d = (PUCHAR)m_Config;
    ULONG Count = 0;
    NTSTATUS Status;
    PURB Urb;

    PAGED_CODE();

    List = (USBD_INTERFACE_LIST_ENTRY *)ExAllocatePoolZero(NonPagedPool,
                                                           (USBA_MAX_ALTS + 1) * sizeof(*List), USBA_TAG);
    if (!List)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* setting 0 of each: the quiet one, without a stream */
    while ((d = Next(d)) != NULL && Count < USBA_MAX_ALTS)
    {
        if (d[1] == USB_INTERFACE_DESCRIPTOR_TYPE && d[0] >= 9 && d[3] == 0)
            List[Count++].InterfaceDescriptor = (PUSB_INTERFACE_DESCRIPTOR)d;
    }

    Urb = USBD_CreateConfigurationRequestEx(m_Config, List);
    if (!Urb)
    {
        ExFreePoolWithTag(List, USBA_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Status = SubmitUrb(Urb);
    m_ConfigHandle = Urb->UrbSelectConfiguration.ConfigurationHandle;
    ExFreePool(Urb);
    ExFreePoolWithTag(List, USBA_TAG);
    return Status;
}

STDMETHODIMP_(NTSTATUS)
CUsbSound::Init(
    IN PDEVICE_OBJECT DeviceObject)
{
    USB_CONFIGURATION_DESCRIPTOR Config;
    USB_DEVICE_DESCRIPTOR Device;
    NTSTATUS Status;

    PAGED_CODE();

    m_LowerDevice = IoGetLowerDeviceObject(DeviceObject);
    if (!m_LowerDevice)
        return STATUS_NO_SUCH_DEVICE;

    RtlZeroMemory(&Device, sizeof(Device));
    GetDescriptor(USB_DEVICE_DESCRIPTOR_TYPE, &Device, sizeof(Device));

    RtlZeroMemory(&Config, sizeof(Config));
    Status = GetDescriptor(USB_CONFIGURATION_DESCRIPTOR_TYPE, &Config, sizeof(Config));
    if (!NT_SUCCESS(Status))
        return Status;
    if (Config.wTotalLength < sizeof(Config))
        return STATUS_DEVICE_DATA_ERROR;

    m_Config = (PUSB_CONFIGURATION_DESCRIPTOR)ExAllocatePoolZero(NonPagedPool, Config.wTotalLength, USBA_TAG);
    if (!m_Config)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = GetDescriptor(USB_CONFIGURATION_DESCRIPTOR_TYPE, m_Config, Config.wTotalLength);
    if (!NT_SUCCESS(Status))
        return Status;
    /* it may not have grown in between */
    if (m_Config->wTotalLength > Config.wTotalLength || m_Config->bLength < 2)
        m_Config->wTotalLength = Config.wTotalLength, m_Config->bLength = sizeof(Config);

    AskSpeed();
    ParseFormats();
    DPRINT1("USBAUDIO: device %04x:%04x, %s speed, plays: %u, records: %u\n",
            Device.idVendor, Device.idProduct, m_HighSpeed ? "high" : "full", m_HasFormat[0], m_HasFormat[1]);
    if (!m_HasFormat[0] && !m_HasFormat[1])
        return STATUS_NOT_SUPPORTED;

    Status = SelectConfiguration();
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("USBAUDIO: the device can't be switched on: 0x%lx\n", Status);
        return Status;
    }
    ParseVolumes();
    return STATUS_SUCCESS;
}

/*****************************************************************************
 * Streams
 */

/* The rate the device will run at for a sound with this rate */
ULONG
CUsbSound::PickRate(
    BOOLEAN Capture,
    ULONG Rate)
{
    const USBA_FORMAT *Format = &m_Format[Capture];
    ULONG Best, i;

    if (!Format->RateCount)
        return min(max(Rate, Format->Rates[0]), Format->Rates[1]);

    /* itself, else the next higher one, else the highest */
    Best = Format->Rates[0];
    for (i = 1; i < Format->RateCount; i++)
    {
        ULONG This = Format->Rates[i];

        if (Best >= Rate ? (This >= Rate && This < Best) : This > Best)
            Best = This;
    }
    return Best;
}

NTSTATUS
CUsbSound::OpenPipes(
    BOOLEAN Capture,
    ULONG Rate,
    USBD_PIPE_HANDLE *Pipe,
    USBD_PIPE_HANDLE *SyncPipe)
{
    const USBA_FORMAT *Format = &m_Format[Capture];
    ULONG Size = GET_SELECT_INTERFACE_REQUEST_SIZE(4), i;
    UCHAR Bytes[3] = { (UCHAR)Rate, (UCHAR)(Rate >> 8), (UCHAR)(Rate >> 16) };
    PUSB_INTERFACE_DESCRIPTOR Interface;
    NTSTATUS Status;
    PURB Urb;

    PAGED_CODE();

    *Pipe = *SyncPipe = NULL;
    Interface = USBD_ParseConfigurationDescriptorEx(m_Config, m_Config, Format->Interface,
                                                    Format->Alternate, -1, -1, -1);
    if (!Interface || Interface->bNumEndpoints > 4)
        return STATUS_DEVICE_DATA_ERROR;

    Urb = (PURB)ExAllocatePoolZero(NonPagedPool, Size, USBA_TAG);
    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    UsbBuildSelectInterfaceRequest(Urb, (USHORT)GET_SELECT_INTERFACE_REQUEST_SIZE(Interface->bNumEndpoints),
                                   m_ConfigHandle, Format->Interface, Format->Alternate);
    Urb->UrbSelectInterface.Interface.Length = GET_USBD_INTERFACE_SIZE(Interface->bNumEndpoints);
    Urb->UrbSelectInterface.Interface.NumberOfPipes = Interface->bNumEndpoints;
    for (i = 0; i < Interface->bNumEndpoints; i++)
        Urb->UrbSelectInterface.Interface.Pipes[i].MaximumTransferSize = USBD_DEFAULT_MAXIMUM_TRANSFER_SIZE;

    Status = SubmitUrb(Urb);
    if (NT_SUCCESS(Status))
    {
        for (i = 0; i < Interface->bNumEndpoints; i++)
        {
            USBD_PIPE_INFORMATION *Info = &Urb->UrbSelectInterface.Interface.Pipes[i];

            if (Info->EndpointAddress == Format->Endpoint)
                *Pipe = Info->PipeHandle;
            else if (Format->SyncEndpoint && Info->EndpointAddress == Format->SyncEndpoint)
                *SyncPipe = Info->PipeHandle;
        }
        if (!*Pipe)
            Status = STATUS_DEVICE_DATA_ERROR;
    }
    ExFreePoolWithTag(Urb, USBA_TAG);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("USBAUDIO: interface %u.%u can't be switched on: 0x%lx\n",
                Format->Interface, Format->Alternate, Status);
        return Status;
    }

    /* Some refuse although they said they can, and then play at the right rate anyway */
    if (Format->CanSetRate)
    {
        Status = ClassRequest(URB_FUNCTION_CLASS_ENDPOINT, FALSE, SET_CUR, ENDPOINT_RATE << 8,
                              Format->Endpoint, Bytes, sizeof(Bytes));
        if (!NT_SUCCESS(Status))
            DPRINT1("USBAUDIO: the device doesn't take the rate %lu: 0x%lx\n", Rate, Status);
    }
    return STATUS_SUCCESS;
}

void
CUsbSound::ClosePipes(
    BOOLEAN Capture)
{
    ULONG Size = GET_SELECT_INTERFACE_REQUEST_SIZE(4);
    PURB Urb;

    PAGED_CODE();

    Urb = (PURB)ExAllocatePoolZero(NonPagedPool, Size, USBA_TAG);
    if (!Urb)
        return;
    UsbBuildSelectInterfaceRequest(Urb, (USHORT)GET_SELECT_INTERFACE_REQUEST_SIZE(0), m_ConfigHandle,
                                   m_Format[Capture].Interface, 0);
    Urb->UrbSelectInterface.Interface.Length = GET_USBD_INTERFACE_SIZE(0);
    SubmitUrb(Urb);
    ExFreePoolWithTag(Urb, USBA_TAG);
}

void
CUsbSound::AbortPipe(
    USBD_PIPE_HANDLE Pipe)
{
    struct _URB_PIPE_REQUEST Urb;

    PAGED_CODE();

    RtlZeroMemory(&Urb, sizeof(Urb));
    Urb.Hdr.Function = URB_FUNCTION_ABORT_PIPE;
    Urb.Hdr.Length = sizeof(Urb);
    Urb.PipeHandle = Pipe;
    SubmitUrb((PURB)&Urb);
}

/*****************************************************************************
 * Volume
 */
STDMETHODIMP_(BOOLEAN)
CUsbSound::HasVolumeControl(
    IN BOOLEAN Capture)
{
    return m_Volume[Capture].ChannelCount != 0;
}

STDMETHODIMP_(void)
CUsbSound::GetVolumeRange(
    IN BOOLEAN Capture,
    OUT PLONG Minimum,
    OUT PLONG Maximum,
    OUT PLONG Step)
{
    *Minimum = m_Volume[Capture].Minimum;
    *Maximum = m_Volume[Capture].Maximum;
    *Step = m_Volume[Capture].Step;
}

STDMETHODIMP_(NTSTATUS)
CUsbSound::SetVolume(
    IN BOOLEAN Capture,
    IN ULONG Channel,
    IN LONG Level)
{
    PUSBA_VOLUME Volume = &m_Volume[Capture];
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG c;

    PAGED_CODE();

    Level = min(max(Level, Volume->Minimum), Volume->Maximum);
    for (c = 0; c < 2; c++)
    {
        if (Channel == c || Channel == MAXULONG)
            Volume->Level[c] = Level;
    }
    for (c = 0; c < Volume->ChannelCount; c++)
    {
        /* one for both follows the louder side */
        LONG New = Volume->ChannelCount == 1 ? max(Volume->Level[0], Volume->Level[1]) : Volume->Level[c];
        SHORT Value = (SHORT)(New / 256);

        Status = ClassRequest(URB_FUNCTION_CLASS_INTERFACE, FALSE, SET_CUR,
                              (USHORT)((FEATURE_VOLUME << 8) | Volume->Channel[c]),
                              (USHORT)((Volume->Unit << 8) | m_ControlInterface), &Value, sizeof(Value));
    }
    return Status;
}

STDMETHODIMP_(LONG)
CUsbSound::GetVolume(
    IN BOOLEAN Capture,
    IN ULONG Channel)
{
    return m_Volume[Capture].Level[Channel == 1];
}

STDMETHODIMP_(void)
CUsbSound::SetMute(
    IN BOOLEAN Capture,
    IN BOOL Mute)
{
    PUSBA_VOLUME Volume = &m_Volume[Capture];
    UCHAR Value = Mute ? 1 : 0;

    PAGED_CODE();

    Volume->Muted = Mute ? TRUE : FALSE;
    if (Volume->HasMute)
    {
        ClassRequest(URB_FUNCTION_CLASS_INTERFACE, FALSE, SET_CUR, FEATURE_MUTE << 8,
                     (USHORT)((Volume->MuteUnit << 8) | m_ControlInterface), &Value, sizeof(Value));
    }
}

/* Without a mute in the device, the stream plays silence when this says so */
STDMETHODIMP_(BOOL)
CUsbSound::GetMute(
    IN BOOLEAN Capture)
{
    return m_Volume[Capture].Muted;
}

STDMETHODIMP_(BOOLEAN)
CUsbSound::GetOutputJack(
    IN ULONG Index,
    OUT PKSJACK_DESCRIPTION Jack)
{
    if (Index || !m_HasFormat[0])
        return FALSE;

    RtlZeroMemory(Jack, sizeof(*Jack));
    Jack->ChannelMapping = KSAUDIO_SPEAKER_STEREO;
    /* the surround mix is for headphones, and speakers built in are what it looks for */
    Jack->PortConnection = m_IsSpeaker ? ePortConnIntegratedDevice : ePortConnJack;
    Jack->IsConnected = TRUE;
    return TRUE;
}
