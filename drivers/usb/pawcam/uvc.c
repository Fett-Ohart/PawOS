/*
 * PROJECT:     PawOS camera driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     USB Video Class: descriptors and requests
 */

#include "pawcam.h"

#define NDEBUG
#include <debug.h>

#define USB_SS_COMPANION_TYPE 0x30

/* Requests ******************************************************************/

static IO_COMPLETION_ROUTINE UsbSyncCompletion;

static
NTSTATUS
NTAPI
UsbSyncCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context)
{
    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* Sends an URB and waits for it. A camera that doesn't answer is given up. */
NTSTATUS
UsbSubmitUrb(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PURB Urb)
{
    PIO_STACK_LOCATION Stack;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;
    KEVENT Event;
    PIRP Irp;

    PAGED_CODE();

    Irp = IoAllocateIrp(Camera->Lower->StackSize, FALSE);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    Stack->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_URB;
    Stack->Parameters.Others.Argument1 = Urb;
    IoSetCompletionRoutine(Irp, UsbSyncCompletion, &Event, TRUE, TRUE, TRUE);

    IoCallDriver(Camera->Lower, Irp);

    Timeout.QuadPart = -5 * 10000000LL;
    if (KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, &Timeout) == STATUS_TIMEOUT)
    {
        DPRINT1("pawcam: request %x timed out\n", Urb->UrbHeader.Function);
        IoCancelIrp(Irp);
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    }

    Status = Irp->IoStatus.Status;
    IoFreeIrp(Irp);

    if (NT_SUCCESS(Status) && !USBD_SUCCESS(Urb->UrbHeader.Status))
        Status = STATUS_UNSUCCESSFUL;

    return Status;
}

NTSTATUS
UvcRequest(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ UCHAR Request,
    _In_ USHORT Value,
    _In_ USHORT Index,
    _Inout_updates_bytes_(Length) PVOID Data,
    _In_ ULONG Length)
{
    struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST Urb;
    BOOLEAN IsIn = (Request & 0x80) != 0;
    PVOID Buffer;
    NTSTATUS Status;

    PAGED_CODE();

    Buffer = ExAllocatePoolWithTag(NonPagedPool, Length, PAWCAM_TAG);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (IsIn)
        RtlZeroMemory(Buffer, Length);
    else
        RtlCopyMemory(Buffer, Data, Length);

    RtlZeroMemory(&Urb, sizeof(Urb));
    Urb.Hdr.Length = sizeof(Urb);
    Urb.Hdr.Function = URB_FUNCTION_CLASS_INTERFACE;
    Urb.TransferFlags = IsIn ? (USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK) : 0;
    Urb.TransferBufferLength = Length;
    Urb.TransferBuffer = Buffer;
    Urb.Request = Request;
    Urb.Value = Value;
    Urb.Index = Index;

    Status = UsbSubmitUrb(Camera, (PURB)&Urb);

    if (NT_SUCCESS(Status) && IsIn)
    {
        if (Urb.TransferBufferLength == 0)
            Status = STATUS_DEVICE_DATA_ERROR;
        else
            RtlCopyMemory(Data, Buffer, Length);
    }

    ExFreePoolWithTag(Buffer, PAWCAM_TAG);
    return Status;
}

/* A descriptor of the device, on the control pipe */
static
NTSTATUS
UsbGetDescriptor(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ UCHAR Type,
    _In_ UCHAR Index,
    _Out_writes_bytes_(*Length) PVOID Buffer,
    _Inout_ PULONG Length)
{
    struct _URB_CONTROL_DESCRIPTOR_REQUEST Urb;
    NTSTATUS Status;

    /* Not everybody who answers fills in the status */
    RtlZeroMemory(&Urb, sizeof(Urb));
    UsbBuildGetDescriptorRequest((PURB)&Urb,
                                 sizeof(Urb),
                                 Type,
                                 Index,
                                 0,
                                 Buffer,
                                 NULL,
                                 *Length,
                                 NULL);

    Status = UsbSubmitUrb(Camera, (PURB)&Urb);
    *Length = NT_SUCCESS(Status) ? Urb.TransferBufferLength : 0;
    return Status;
}

/* Not with a descriptor request: the driver for devices with several functions
 * answers that one without the head of the string */
static
NTSTATUS
UsbGetString(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ UCHAR Index,
    _In_ USHORT Language,
    _Out_writes_bytes_(255) PUCHAR Buffer)
{
    struct _URB_CONTROL_TRANSFER Urb;
    PUSB_DEFAULT_PIPE_SETUP_PACKET Setup = (PUSB_DEFAULT_PIPE_SETUP_PACKET)Urb.SetupPacket;
    NTSTATUS Status;

    RtlZeroMemory(&Urb, sizeof(Urb));
    Urb.Hdr.Length = sizeof(Urb);
    Urb.Hdr.Function = URB_FUNCTION_CONTROL_TRANSFER;
    Urb.TransferFlags = USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK |
                        USBD_DEFAULT_PIPE_TRANSFER;
    Urb.TransferBuffer = Buffer;
    Urb.TransferBufferLength = 255;
    Setup->bmRequestType.B = 0x80;
    Setup->bRequest = USB_REQUEST_GET_DESCRIPTOR;
    Setup->wValue.W = (USB_STRING_DESCRIPTOR_TYPE << 8) | Index;
    Setup->wIndex.W = Language;
    Setup->wLength = 255;

    RtlZeroMemory(Buffer, 255);
    Status = UsbSubmitUrb(Camera, (PURB)&Urb);

    if (NT_SUCCESS(Status) && (Buffer[0] < 4 || Buffer[1] != USB_STRING_DESCRIPTOR_TYPE))
        Status = STATUS_DEVICE_DATA_ERROR;

    return Status;
}

static
VOID
UvcReadName(
    _In_ PCAMERA_EXTENSION Camera)
{
    static const WCHAR Fallback[] = L"USB Camera";
    PWCHAR Name = Camera->Info.Name;
    PUCHAR Buffer;
    USHORT Language = 0x0409;
    ULONG Length, ix;

    RtlCopyMemory(Name, Fallback, sizeof(Fallback));

    if (Camera->DeviceDescriptor.iProduct == 0)
        return;

    Buffer = ExAllocatePoolWithTag(NonPagedPool, 256, PAWCAM_TAG);
    if (!Buffer)
        return;

    if (NT_SUCCESS(UsbGetString(Camera, 0, 0, Buffer)))
        Language = *(PUSHORT)(Buffer + 2);

    if (NT_SUCCESS(UsbGetString(Camera, Camera->DeviceDescriptor.iProduct, Language, Buffer)))
    {
        Length = min((Buffer[0] - 2u) / sizeof(WCHAR), RTL_NUMBER_OF(Camera->Info.Name) - 1);

        while (Length != 0 && ((PWCHAR)(Buffer + 2))[Length - 1] <= L' ')
            Length--;

        if (Length != 0)
        {
            for (ix = 0; ix < Length; ix++)
                Name[ix] = ((PWCHAR)(Buffer + 2))[ix];

            Name[Length] = UNICODE_NULL;
        }
    }

    ExFreePoolWithTag(Buffer, PAWCAM_TAG);
}

/* Descriptors ***************************************************************/

/* The descriptor behind Current, NULL at the end or when it doesn't fit */
static
PUSB_COMMON_DESCRIPTOR
NextDescriptor(
    _In_ PUSB_CONFIGURATION_DESCRIPTOR Config,
    _In_opt_ PVOID Current)
{
    PUCHAR End = (PUCHAR)Config + Config->wTotalLength;
    PUCHAR Next;
    PUSB_COMMON_DESCRIPTOR Descriptor;

    if (!Current)
        Current = Config;

    Next = (PUCHAR)Current + ((PUSB_COMMON_DESCRIPTOR)Current)->bLength;

    if (Next + sizeof(USB_COMMON_DESCRIPTOR) > End)
        return NULL;

    Descriptor = (PUSB_COMMON_DESCRIPTOR)Next;

    if (Descriptor->bLength < sizeof(USB_COMMON_DESCRIPTOR) || Next + Descriptor->bLength > End)
        return NULL;

    return Descriptor;
}

static ULONG Get16(const UCHAR *p) { return p[0] | (p[1] << 8); }
static ULONG Get32(const UCHAR *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((ULONG)p[3] << 24); }

static
ULONG
GetBitmap(
    _In_ const UCHAR *Bits,
    _In_ ULONG Size)
{
    ULONG Value = 0, ix;

    for (ix = 0; ix < min(Size, 4); ix++)
        Value |= (ULONG)Bits[ix] << (8 * ix);

    return Value;
}

static
VOID
UvcParseControl(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ const UCHAR *d)
{
    switch (d[2])
    {
        case UVC_VC_HEADER:
            if (d[0] >= 12)
                Camera->UvcVersion = (USHORT)Get16(d + 3);
            break;

        case UVC_VC_INPUT_TERMINAL:
            if (d[0] >= 15 && Get16(d + 4) == UVC_ITT_CAMERA &&
                d[0] >= 15 + d[14] && Camera->CameraTerminal == 0)
            {
                Camera->CameraTerminal = d[3];
                Camera->CameraControls = GetBitmap(d + 15, d[14]);
            }
            break;

        case UVC_VC_PROCESSING_UNIT:
            if (d[0] >= 8 && d[0] >= 8 + d[7] && Camera->ProcessingUnit == 0)
            {
                Camera->ProcessingUnit = d[3];
                Camera->ProcessingControls = GetBitmap(d + 8, d[7]);
            }
            break;
    }
}

/* {xxxxxxxx-0000-0010-8000-00AA00389B71}, like all the FourCC types of video */
static const UCHAR FourCCTail[12] =
    { 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 };

/* Walks over the class descriptors of the streaming interface. Counts the
 * formats when Formats is NULL. */
static
ULONG
UvcParseFormats(
    _In_ PCAMERA_EXTENSION Camera,
    _Out_opt_ PCAMERA_FORMAT Formats)
{
    PUSB_COMMON_DESCRIPTOR Descriptor = NULL;
    PUSB_INTERFACE_DESCRIPTOR Interface;
    BOOLEAN IsOurs = FALSE;
    UCHAR FormatIndex = 0;
    ULONG FourCC = 0, BitCount = 0;
    ULONG Count = 0, IntervalCount, ix;
    PCAMERA_FORMAT Format;
    const UCHAR *d;

    while ((Descriptor = NextDescriptor(Camera->Config, Descriptor)) != NULL)
    {
        d = (const UCHAR *)Descriptor;

        if (Descriptor->bDescriptorType == USB_INTERFACE_DESCRIPTOR_TYPE &&
            Descriptor->bLength >= sizeof(USB_INTERFACE_DESCRIPTOR))
        {
            Interface = (PUSB_INTERFACE_DESCRIPTOR)Descriptor;
            IsOurs = Interface->bInterfaceNumber == Camera->StreamInterface;
            FourCC = 0;
            continue;
        }

        if (!IsOurs || Descriptor->bDescriptorType != UVC_CS_INTERFACE || d[0] < 3)
            continue;

        switch (d[2])
        {
            case UVC_VS_FORMAT_MJPEG:
                if (d[0] < 11)
                    break;
                FormatIndex = d[3];
                FourCC = PAWCAM_MJPG;
                BitCount = 0;
                break;

            case UVC_VS_FORMAT_UNCOMPRESSED:
                FourCC = 0;
                if (d[0] < 27)
                    break;
                FormatIndex = d[3];
                BitCount = d[21];

                if (RtlEqualMemory(d + 9, FourCCTail, sizeof(FourCCTail)) && BitCount != 0)
                    FourCC = Get32(d + 5);
                else
                    DPRINT1("pawcam: format %u has an unknown type %08lx\n", d[3], Get32(d + 5));
                break;

            case UVC_VS_FRAME_MJPEG:
            case UVC_VS_FRAME_UNCOMPRESSED:
                if (FourCC == 0 || d[0] < 30 || Get16(d + 5) == 0 || Get16(d + 7) == 0)
                    break;

                /* A continuous range has three values: least, most, step */
                IntervalCount = d[25] ? d[25] : 3;
                IntervalCount = min(IntervalCount, (d[0] - 26u) / 4);

                if (IntervalCount == 0 || (d[25] == 0 && IntervalCount < 3))
                    break;

                if (Formats)
                {
                    Format = &Formats[Count];
                    Format->FormatIndex = FormatIndex;
                    Format->FrameIndex = d[3];
                    Format->Public.FourCC = FourCC;
                    Format->Public.BitCount = BitCount;
                    Format->Public.Width = Get16(d + 5);
                    Format->Public.Height = Get16(d + 7);
                    Format->Public.DefaultInterval = Get32(d + 21);
                    Format->Public.IntervalCount = d[25] ? min(IntervalCount, PAWCAM_MAX_INTERVALS) : 0;

                    for (ix = 0; ix < min(IntervalCount, PAWCAM_MAX_INTERVALS); ix++)
                        Format->Public.Interval[ix] = Get32(d + 26 + 4 * ix);

                    if (BitCount != 0)
                        Format->Public.MaxFrameSize = Format->Public.Width * Format->Public.Height * BitCount / 8;
                    else
                        Format->Public.MaxFrameSize = max(Get32(d + 17), 0x10000);

                    if (Format->Public.DefaultInterval == 0)
                        Format->Public.DefaultInterval = Format->Public.Interval[0];
                }

                Count++;
                break;
        }
    }

    return Count;
}

NTSTATUS
UvcReadDescriptors(
    _In_ PCAMERA_EXTENSION Camera)
{
    PUSB_COMMON_DESCRIPTOR Descriptor = NULL;
    PUSB_INTERFACE_DESCRIPTOR Interface;
    PUSB_CONFIGURATION_DESCRIPTOR Config;
    BOOLEAN IsControl = FALSE, HasControl = FALSE, HasStream = FALSE;
    NTSTATUS Status;
    ULONG Length;

    PAGED_CODE();

    /* Read again after a stop and a start */
    if (Camera->Config)
        return STATUS_SUCCESS;

    /* On the control pipe, so it can't lie on the stack */
    Config = ExAllocatePoolWithTag(NonPagedPool, 256, PAWCAM_TAG);
    if (!Config)
        return STATUS_INSUFFICIENT_RESOURCES;

    Length = sizeof(USB_DEVICE_DESCRIPTOR);
    Status = UsbGetDescriptor(Camera, USB_DEVICE_DESCRIPTOR_TYPE, 0, Config, &Length);
    if (NT_SUCCESS(Status))
    {
        RtlCopyMemory(&Camera->DeviceDescriptor, Config, sizeof(USB_DEVICE_DESCRIPTOR));
        Length = sizeof(USB_CONFIGURATION_DESCRIPTOR);
        Status = UsbGetDescriptor(Camera, USB_CONFIGURATION_DESCRIPTOR_TYPE, 0, Config, &Length);
    }

    Length = Config->wTotalLength;
    ExFreePoolWithTag(Config, PAWCAM_TAG);

    if (!NT_SUCCESS(Status))
        return Status;

    if (Length < sizeof(USB_CONFIGURATION_DESCRIPTOR))
        return STATUS_DEVICE_DATA_ERROR;

    Config = ExAllocatePoolWithTag(NonPagedPool, Length, PAWCAM_TAG);
    if (!Config)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = UsbGetDescriptor(Camera, USB_CONFIGURATION_DESCRIPTOR_TYPE, 0, Config, &Length);
    if (!NT_SUCCESS(Status) || Length < sizeof(USB_CONFIGURATION_DESCRIPTOR))
    {
        ExFreePoolWithTag(Config, PAWCAM_TAG);
        return NT_SUCCESS(Status) ? STATUS_DEVICE_DATA_ERROR : Status;
    }

    Config->wTotalLength = (USHORT)min(Config->wTotalLength, Length);
    Camera->Config = Config;
    Camera->UvcVersion = 0x0100;

    while ((Descriptor = NextDescriptor(Config, Descriptor)) != NULL)
    {
        if (Descriptor->bDescriptorType == USB_INTERFACE_DESCRIPTOR_TYPE &&
            Descriptor->bLength >= sizeof(USB_INTERFACE_DESCRIPTOR))
        {
            Interface = (PUSB_INTERFACE_DESCRIPTOR)Descriptor;
            IsControl = FALSE;

            if (Interface->bInterfaceClass != UVC_CLASS)
                continue;

            if (Interface->bInterfaceSubClass == UVC_SUBCLASS_CONTROL && !HasControl)
            {
                Camera->ControlInterface = Interface->bInterfaceNumber;
                HasControl = IsControl = TRUE;
            }
            else if (Interface->bInterfaceSubClass == UVC_SUBCLASS_STREAMING && !HasStream)
            {
                Camera->StreamInterface = Interface->bInterfaceNumber;
                HasStream = TRUE;
            }
        }
        else if (IsControl && Descriptor->bDescriptorType == UVC_CS_INTERFACE &&
                 Descriptor->bLength >= 3)
        {
            UvcParseControl(Camera, (const UCHAR *)Descriptor);
        }
    }

    if (HasStream)
        Camera->FormatCount = UvcParseFormats(Camera, NULL);

    if (Camera->FormatCount == 0)
    {
        DPRINT1("pawcam: %04x:%04x has no pictures we know\n",
                Camera->DeviceDescriptor.idVendor, Camera->DeviceDescriptor.idProduct);
        ExFreePoolWithTag(Config, PAWCAM_TAG);
        Camera->Config = NULL;
        return STATUS_NOT_SUPPORTED;
    }

    Camera->Formats = ExAllocatePoolWithTag(NonPagedPool,
                                            Camera->FormatCount * sizeof(CAMERA_FORMAT),
                                            PAWCAM_TAG);
    if (!Camera->Formats)
    {
        ExFreePoolWithTag(Config, PAWCAM_TAG);
        Camera->Config = NULL;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(Camera->Formats, Camera->FormatCount * sizeof(CAMERA_FORMAT));
    UvcParseFormats(Camera, Camera->Formats);

    Camera->Info.Version = PAWCAM_VERSION;
    Camera->Info.FormatCount = Camera->FormatCount;
    Camera->Info.VendorId = Camera->DeviceDescriptor.idVendor;
    Camera->Info.ProductId = Camera->DeviceDescriptor.idProduct;
    UvcReadName(Camera);

    DPRINT1("pawcam: %S (%04x:%04x), video class %x.%02x, %lu formats\n",
            Camera->Info.Name, Camera->Info.VendorId, Camera->Info.ProductId,
            Camera->UvcVersion >> 8, Camera->UvcVersion & 0xFF, Camera->FormatCount);

    return STATUS_SUCCESS;
}

NTSTATUS
UvcSelectConfiguration(
    _In_ PCAMERA_EXTENSION Camera)
{
    PUSB_CONFIGURATION_DESCRIPTOR Config = Camera->Config;
    PUSBD_INTERFACE_LIST_ENTRY List;
    PUSB_COMMON_DESCRIPTOR Descriptor = NULL;
    PUSB_INTERFACE_DESCRIPTOR Interface;
    ULONG Count = 0;
    NTSTATUS Status;
    PURB Urb;

    PAGED_CODE();

    List = ExAllocatePoolWithTag(NonPagedPool,
                                 (Config->bNumInterfaces + 1) * sizeof(*List),
                                 PAWCAM_TAG);
    if (!List)
        return STATUS_INSUFFICIENT_RESOURCES;

    while ((Descriptor = NextDescriptor(Config, Descriptor)) != NULL)
    {
        Interface = (PUSB_INTERFACE_DESCRIPTOR)Descriptor;

        if (Descriptor->bDescriptorType == USB_INTERFACE_DESCRIPTOR_TYPE &&
            Descriptor->bLength >= sizeof(USB_INTERFACE_DESCRIPTOR) &&
            Interface->bAlternateSetting == 0 &&
            Count < Config->bNumInterfaces)
        {
            List[Count].InterfaceDescriptor = Interface;
            List[Count].Interface = NULL;
            Count++;
        }
    }

    List[Count].InterfaceDescriptor = NULL;
    List[Count].Interface = NULL;

    Urb = USBD_CreateConfigurationRequestEx(Config, List);
    ExFreePoolWithTag(List, PAWCAM_TAG);

    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = UsbSubmitUrb(Camera, Urb);
    if (NT_SUCCESS(Status))
        Camera->ConfigHandle = Urb->UrbSelectConfiguration.ConfigurationHandle;
    else
        DPRINT1("pawcam: selecting the configuration failed, %lx\n", Status);

    ExFreePool(Urb);
    return Status;
}

/* Streaming *****************************************************************/

static
NTSTATUS
UvcSelectAlternate(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PUSB_INTERFACE_DESCRIPTOR Interface,
    _In_ UCHAR EndpointAddress)
{
    ULONG Size = GET_SELECT_INTERFACE_REQUEST_SIZE(Interface->bNumEndpoints);
    PUSBD_INTERFACE_INFORMATION Info;
    NTSTATUS Status;
    ULONG ix;
    PURB Urb;

    Urb = ExAllocatePoolWithTag(NonPagedPool, Size, PAWCAM_TAG);
    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Urb, Size);
    UsbBuildSelectInterfaceRequest(Urb,
                                   (USHORT)Size,
                                   Camera->ConfigHandle,
                                   Interface->bInterfaceNumber,
                                   Interface->bAlternateSetting);

    Info = &Urb->UrbSelectInterface.Interface;
    Info->Length = GET_USBD_INTERFACE_SIZE(Interface->bNumEndpoints);
    Info->NumberOfPipes = Interface->bNumEndpoints;

    Status = UsbSubmitUrb(Camera, Urb);
    Camera->Pipe = NULL;

    if (NT_SUCCESS(Status) && EndpointAddress != 0)
    {
        for (ix = 0; ix < Info->NumberOfPipes; ix++)
        {
            if (Info->Pipes[ix].EndpointAddress == EndpointAddress)
                Camera->Pipe = Info->Pipes[ix].PipeHandle;
        }

        if (!Camera->Pipe)
            Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    ExFreePoolWithTag(Urb, PAWCAM_TAG);
    return Status;
}

/* Finds the pipe that the pictures come through. A camera has a row of
 * alternate settings with more and more room on the bus: takes the smallest one
 * that is big enough, or the biggest one. */
NTSTATUS
UvcSelectStream(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ ULONG MinimumPayload,
    _Out_ PULONG PacketSize,
    _Out_ PULONG PacketsPerUrb)
{
    PUSB_COMMON_DESCRIPTOR Descriptor = NULL, Companion;
    PUSB_INTERFACE_DESCRIPTOR Interface = NULL, BestInterface = NULL;
    PUSB_ENDPOINT_DESCRIPTOR Endpoint, BestEndpoint = NULL;
    ULONG Size, BestSize = 0, Packets, Shift;
    NTSTATUS Status;

    PAGED_CODE();

    while ((Descriptor = NextDescriptor(Camera->Config, Descriptor)) != NULL)
    {
        if (Descriptor->bDescriptorType == USB_INTERFACE_DESCRIPTOR_TYPE &&
            Descriptor->bLength >= sizeof(USB_INTERFACE_DESCRIPTOR))
        {
            Interface = (PUSB_INTERFACE_DESCRIPTOR)Descriptor;
            continue;
        }

        if (Descriptor->bDescriptorType != USB_ENDPOINT_DESCRIPTOR_TYPE ||
            Descriptor->bLength < sizeof(USB_ENDPOINT_DESCRIPTOR) ||
            !Interface ||
            Interface->bInterfaceNumber != Camera->StreamInterface)
        {
            continue;
        }

        Endpoint = (PUSB_ENDPOINT_DESCRIPTOR)Descriptor;

        if (!USB_ENDPOINT_DIRECTION_IN(Endpoint->bEndpointAddress))
            continue;

        if ((Endpoint->bmAttributes & USB_ENDPOINT_TYPE_MASK) == USB_ENDPOINT_TYPE_BULK)
        {
            /* The other kind of camera: no settings, no reserved room */
            Camera->IsBulk = TRUE;
            BestInterface = Interface;
            BestEndpoint = Endpoint;
            BestSize = 0;
            break;
        }

        if ((Endpoint->bmAttributes & USB_ENDPOINT_TYPE_MASK) != USB_ENDPOINT_TYPE_ISOCHRONOUS)
            continue;

        Companion = NextDescriptor(Camera->Config, Endpoint);

        if (Companion && Companion->bDescriptorType == USB_SS_COMPANION_TYPE && Companion->bLength >= 6)
            Size = Get16((const UCHAR *)Companion + 4);
        else
            Size = (Endpoint->wMaxPacketSize & 0x7FF) * (((Endpoint->wMaxPacketSize >> 11) & 3) + 1);

        if (Size == 0)
            continue;

        if (!BestInterface ||
            (BestSize < MinimumPayload && Size > BestSize) ||
            (BestSize >= MinimumPayload && Size >= MinimumPayload && Size < BestSize))
        {
            Camera->IsBulk = FALSE;
            BestInterface = Interface;
            BestEndpoint = Endpoint;
            BestSize = Size;
        }
    }

    if (!BestInterface)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    /* A bulk pipe is in the setting that is on already, but selecting it again
     * starts it from the beginning */
    Status = UvcSelectAlternate(Camera, BestInterface, BestEndpoint->bEndpointAddress);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("pawcam: setting %u with %lu bytes failed, %lx\n",
                BestInterface->bAlternateSetting, BestSize, Status);
        return Status;
    }

    /* About four milliseconds per request, eight at full speed */
    if (Camera->DeviceDescriptor.bcdUSB >= 0x0200)
    {
        Shift = min(max(BestEndpoint->bInterval, 1), 6) - 1;
        Packets = max(32 >> Shift, 4);
    }
    else
    {
        Packets = 8;
    }

    DPRINT1("pawcam: setting %u, %s, %lu bytes per packet (camera asks for %lu)\n",
            BestInterface->bAlternateSetting, Camera->IsBulk ? "bulk" : "isochronous",
            BestSize, MinimumPayload);

    *PacketSize = BestSize;
    *PacketsPerUrb = Packets;
    return STATUS_SUCCESS;
}

VOID
UvcStopStream(
    _In_ PCAMERA_EXTENSION Camera)
{
    PUSB_INTERFACE_DESCRIPTOR Interface;
    struct _URB_PIPE_REQUEST Urb;

    PAGED_CODE();

    if (Camera->IsGone)
        return;

    if (Camera->IsBulk)
    {
        /* Clearing a stall that isn't there is how the camera learns that
         * nobody listens any more */
        RtlZeroMemory(&Urb, sizeof(Urb));
        Urb.Hdr.Length = sizeof(Urb);
        Urb.Hdr.Function = URB_FUNCTION_RESET_PIPE;
        Urb.PipeHandle = Camera->Pipe;
        UsbSubmitUrb(Camera, (PURB)&Urb);
        return;
    }

    /* Setting 0 has no pipe: the camera goes dark */
    Interface = USBD_ParseConfigurationDescriptorEx(Camera->Config,
                                                    Camera->Config,
                                                    Camera->StreamInterface,
                                                    0, -1, -1, -1);
    if (Interface)
        UvcSelectAlternate(Camera, Interface, 0);
}

/* Agrees with the camera on format, speed and room on the bus */
NTSTATUS
UvcNegotiate(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PCAMERA_FORMAT Format,
    _In_ ULONG Interval,
    _Out_ PUVC_PROBE Result)
{
    ULONG Length = (Camera->UvcVersion >= 0x0150) ? 48 : (Camera->UvcVersion >= 0x0110) ? 34 : 26;
    UVC_PROBE Probe;
    NTSTATUS Status;

    PAGED_CODE();

    /* Whatever the camera fills in for the fields that we don't care about */
    RtlZeroMemory(&Probe, sizeof(Probe));
    UvcRequest(Camera, UVC_GET_DEF, UVC_VS_PROBE << 8, Camera->StreamInterface, &Probe, Length);

    Probe.bmHint = 1; /* keep to the interval */
    Probe.bFormatIndex = Format->FormatIndex;
    Probe.bFrameIndex = Format->FrameIndex;
    Probe.dwFrameInterval = Interval;
    Probe.dwMaxVideoFrameSize = 0;
    Probe.dwMaxPayloadTransferSize = 0;

    Status = UvcRequest(Camera, UVC_SET_CUR, UVC_VS_PROBE << 8, Camera->StreamInterface, &Probe, Length);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = UvcRequest(Camera, UVC_GET_CUR, UVC_VS_PROBE << 8, Camera->StreamInterface, &Probe, Length);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Probe.bFormatIndex != Format->FormatIndex || Probe.bFrameIndex != Format->FrameIndex)
    {
        DPRINT1("pawcam: asked for %u/%u, camera wants %u/%u\n",
                Format->FormatIndex, Format->FrameIndex, Probe.bFormatIndex, Probe.bFrameIndex);
        return STATUS_NOT_SUPPORTED;
    }

    Status = UvcRequest(Camera, UVC_SET_CUR, UVC_VS_COMMIT << 8, Camera->StreamInterface, &Probe, Length);
    if (!NT_SUCCESS(Status))
        return Status;

    *Result = Probe;
    return STATUS_SUCCESS;
}

/* Properties ****************************************************************/

typedef struct _PROPERTY_MAP
{
    ULONG Property;
    BOOLEAN IsTerminal; /* camera terminal, otherwise processing unit */
    UCHAR Selector;
    UCHAR Bit;
    UCHAR Size;
    BOOLEAN IsSigned;
    UCHAR AutoSelector; /* 0: only by hand */
    UCHAR AutoBit;
} PROPERTY_MAP;

#define UVC_CT_AE_MODE 2

static const PROPERTY_MAP PropertyMap[] =
{
    { PAWCAM_BRIGHTNESS,    FALSE, 0x02,  0, 2, TRUE,  0, 0 },
    { PAWCAM_CONTRAST,      FALSE, 0x03,  1, 2, FALSE, 0, 0 },
    { PAWCAM_HUE,           FALSE, 0x06,  2, 2, TRUE,  0x10, 11 },
    { PAWCAM_SATURATION,    FALSE, 0x07,  3, 2, FALSE, 0, 0 },
    { PAWCAM_SHARPNESS,     FALSE, 0x08,  4, 2, FALSE, 0, 0 },
    { PAWCAM_GAMMA,         FALSE, 0x09,  5, 2, FALSE, 0, 0 },
    { PAWCAM_WHITE_BALANCE, FALSE, 0x0A,  6, 2, FALSE, 0x0B, 12 },
    { PAWCAM_BACKLIGHT,     FALSE, 0x01,  8, 2, FALSE, 0, 0 },
    { PAWCAM_GAIN,          FALSE, 0x04,  9, 2, FALSE, 0, 0 },
    { PAWCAM_POWER_LINE,    FALSE, 0x05, 10, 1, FALSE, 0, 0 },
    { PAWCAM_ZOOM,          TRUE,  0x0B,  9, 2, FALSE, 0, 0 },
    { PAWCAM_EXPOSURE,      TRUE,  0x04,  3, 4, FALSE, UVC_CT_AE_MODE, 1 },
    { PAWCAM_FOCUS,         TRUE,  0x06,  5, 2, FALSE, 0x08, 17 },
};

static
const PROPERTY_MAP *
FindProperty(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ ULONG Property,
    _Out_ PUSHORT Index,
    _Out_ PBOOLEAN HasAuto)
{
    ULONG Controls, ix;
    UCHAR Entity;

    for (ix = 0; ix < RTL_NUMBER_OF(PropertyMap); ix++)
    {
        if (PropertyMap[ix].Property != Property)
            continue;

        Entity = PropertyMap[ix].IsTerminal ? Camera->CameraTerminal : Camera->ProcessingUnit;
        Controls = PropertyMap[ix].IsTerminal ? Camera->CameraControls : Camera->ProcessingControls;

        if (Entity == 0 || !(Controls & (1u << PropertyMap[ix].Bit)))
            return NULL;

        *Index = (USHORT)((Entity << 8) | Camera->ControlInterface);
        *HasAuto = PropertyMap[ix].AutoSelector != 0 && (Controls & (1u << PropertyMap[ix].AutoBit));
        return &PropertyMap[ix];
    }

    return NULL;
}

static
NTSTATUS
ReadValue(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ const PROPERTY_MAP *Map,
    _In_ USHORT Index,
    _In_ UCHAR Request,
    _Out_ PLONG Value)
{
    LONG Raw = 0;
    NTSTATUS Status;

    Status = UvcRequest(Camera, Request, Map->Selector << 8, Index, &Raw, Map->Size);
    *Value = (Map->IsSigned && Map->Size == 2) ? (SHORT)Raw : Raw;
    return Status;
}

NTSTATUS
SourceGetProperty(
    _In_ PCAMERA_EXTENSION Camera,
    _Inout_ PPAWCAM_PROPERTY Property)
{
    const PROPERTY_MAP *Map;
    NTSTATUS Status;
    BOOLEAN HasAuto;
    USHORT Index;
    UCHAR Auto = 0;

    PAGED_CODE();

    Map = FindProperty(Camera, Property->Property, &Index, &HasAuto);
    if (!Map)
        return STATUS_NOT_SUPPORTED;

    Status = ReadValue(Camera, Map, Index, UVC_GET_CUR, &Property->Value);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Map->Property == PAWCAM_POWER_LINE)
    {
        /* Many cameras refuse to tell the range of this one */
        Property->Minimum = 0;
        Property->Maximum = 2;
        Property->Step = 1;
        Property->Default = 1;
    }
    else
    {
        if (!NT_SUCCESS(ReadValue(Camera, Map, Index, UVC_GET_MIN, &Property->Minimum)) ||
            !NT_SUCCESS(ReadValue(Camera, Map, Index, UVC_GET_MAX, &Property->Maximum)))
        {
            return STATUS_NOT_SUPPORTED;
        }

        if (!NT_SUCCESS(ReadValue(Camera, Map, Index, UVC_GET_RES, &Property->Step)) || Property->Step <= 0)
            Property->Step = 1;

        if (!NT_SUCCESS(ReadValue(Camera, Map, Index, UVC_GET_DEF, &Property->Default)))
            Property->Default = Property->Value;
    }

    Property->Capabilities = PAWCAM_FLAG_MANUAL | (HasAuto ? PAWCAM_FLAG_AUTO : 0);
    Property->Flags = PAWCAM_FLAG_MANUAL;

    if (HasAuto &&
        NT_SUCCESS(UvcRequest(Camera, UVC_GET_CUR, Map->AutoSelector << 8, Index, &Auto, 1)))
    {
        /* The exposure mode: 1 by hand, 2 automatic, 4 and 8 half and half */
        if (Map->Property == PAWCAM_EXPOSURE ? (Auto == 2 || Auto == 8) : (Auto != 0))
            Property->Flags = PAWCAM_FLAG_AUTO;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
SourceSetProperty(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PPAWCAM_PROPERTY Property)
{
    const PROPERTY_MAP *Map;
    BOOLEAN HasAuto, WantAuto = (Property->Flags & PAWCAM_FLAG_AUTO) != 0;
    NTSTATUS Status;
    USHORT Index;
    UCHAR Auto;
    LONG Value = Property->Value;

    PAGED_CODE();

    Map = FindProperty(Camera, Property->Property, &Index, &HasAuto);
    if (!Map || (WantAuto && !HasAuto))
        return STATUS_NOT_SUPPORTED;

    if (HasAuto)
    {
        if (Map->Property != PAWCAM_EXPOSURE)
        {
            Auto = WantAuto;
            Status = UvcRequest(Camera, UVC_SET_CUR, Map->AutoSelector << 8, Index, &Auto, 1);
        }
        else
        {
            /* Cameras know one of each pair */
            Auto = WantAuto ? 8 : 1;
            Status = UvcRequest(Camera, UVC_SET_CUR, Map->AutoSelector << 8, Index, &Auto, 1);

            if (!NT_SUCCESS(Status))
            {
                Auto = WantAuto ? 2 : 4;
                Status = UvcRequest(Camera, UVC_SET_CUR, Map->AutoSelector << 8, Index, &Auto, 1);
            }
        }

        if (WantAuto || !NT_SUCCESS(Status))
            return Status;
    }

    return UvcRequest(Camera, UVC_SET_CUR, Map->Selector << 8, Index, &Value, Map->Size);
}
