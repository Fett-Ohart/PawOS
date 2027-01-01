/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     The frame for Linux's USB drivers: an ordinary PnP driver on top of PawOS's own USB stack.
 *              Every transfer of Linux's (kernel/families/usb/bridge.c) becomes a request to PawOS's hub driver.
 */

#include <ntifs.h>
#include <stdio.h>
#include <usb.h>
#include <usbioctl.h>
#include <usbdlib.h>
#include <initguid.h>
#include <usbbusif.h>
#include <graft/host_usb.h>
#ifdef GRAFT_BLUETOOTH
#include <graft/host_bt.h> /* the driver has a door for PawOS's Bluetooth service, a device of its own */
#endif
#ifdef GRAFT_USB_DOOR
#include <graft/usb_door.h>
#endif

#define TAG 'bUxL'
#define ENDPOINTS 32 /* 0-15 out, 16-31 in */
#define SLOT(e) (((e) & 15) | ((e) & 0x80 ? 16 : 0))

typedef struct _GADGET
{
    PDEVICE_OBJECT Self, Below, Bus;
    void *Dev;                                  /* what the Linux side calls it */
    KSPIN_LOCK Lock;
    USBD_PIPE_HANDLE Pipe[ENDPOINTS];
    ULONG NextFrame[ENDPOINTS];                 /* where a stream of sound to a gadget goes on */
    USBD_CONFIGURATION_HANDLE Configuration;
    PUSB_CONFIGURATION_DESCRIPTOR Descriptor;
    USBD_INTERFACE_HANDLE Interface[32];
    USB_BUS_INTERFACE_USBDI_V1 Calls;
    BOOLEAN HaveCalls, Gone;
    IO_REMOVE_LOCK Busy;
    PVOID Door;                                 /* for programs, if this driver has one (usb_door.h) */
} GADGET;

typedef struct _SHOT /* one request under way */
{
    LONG References;
    PIRP Irp;
    GADGET *Gadget;
    struct host_usb_transfer *Transfer;
    PIO_WORKITEM Work;
    URB Urb;                                    /* longer for isochronous transfers */
} SHOT;

static void Say(const char *Format, ...)
{
    char Line[200];
    va_list a;
    va_start(a, Format);
    _vsnprintf(Line, sizeof(Line) - 1, Format, a);
    Line[sizeof(Line) - 1] = 0;
    va_end(a);
    host_log(Line);
}

/* ---- Requests that wait ---- */

static NTSTATUS NTAPI Woke(PDEVICE_OBJECT Device, PIRP Irp, PVOID Event)
{
    KeSetEvent(Event, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}
static NTSTATUS SendAndWait(PDEVICE_OBJECT Below, PIRP Irp) /* the current stack location is already the next one's copy */
{
    KEVENT Event;
    NTSTATUS Status;
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoSetCompletionRoutine(Irp, Woke, &Event, TRUE, TRUE, TRUE);
    Status = IoCallDriver(Below, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = Irp->IoStatus.Status;
    }
    return Status;
}
static NTSTATUS Ask(GADGET *g, ULONG Code, PURB Urb)
{
    PIRP Irp = IoAllocateIrp(g->Below->StackSize, FALSE);
    PIO_STACK_LOCATION Next;
    NTSTATUS Status;
    if (!Irp) return STATUS_INSUFFICIENT_RESOURCES;
    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Next = IoGetNextIrpStackLocation(Irp);
    Next->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    Next->Parameters.DeviceIoControl.IoControlCode = Code;
    Next->Parameters.Others.Argument1 = Urb;
    Status = SendAndWait(g->Below, Irp);
    IoFreeIrp(Irp);
    return Status;
}

static int Result(NTSTATUS Status, USBD_STATUS Usb)
{
    if (Usb == USBD_STATUS_SUCCESS && NT_SUCCESS(Status)) return HOST_USB_OK;
    switch (Usb)
    {
        case USBD_STATUS_CANCELED: return HOST_USB_CANCELED;
        case USBD_STATUS_STALL_PID: return HOST_USB_STALL;
        case USBD_STATUS_DEVICE_GONE: return HOST_USB_GONE;
        case USBD_STATUS_BABBLE_DETECTED:
        case USBD_STATUS_DATA_OVERRUN:
        case USBD_STATUS_BUFFER_OVERRUN: return HOST_USB_BABBLE;
        case USBD_STATUS_NOT_ACCESSED:
        case USBD_STATUS_ISO_NOT_ACCESSED_BY_HW:
        case USBD_STATUS_ISO_NOT_ACCESSED_LATE: return HOST_USB_NOT_RUN;
        case USBD_STATUS_INSUFFICIENT_RESOURCES: return HOST_USB_NO_MEMORY;
        case USBD_STATUS_INVALID_PARAMETER:
        case USBD_STATUS_INVALID_PIPE_HANDLE:
        case USBD_STATUS_INVALID_URB_FUNCTION:
        case USBD_STATUS_NOT_SUPPORTED: return HOST_USB_REFUSED;
    }
    switch (Status)
    {
        case STATUS_CANCELLED: return HOST_USB_CANCELED;
        case STATUS_NO_SUCH_DEVICE:
        case STATUS_DEVICE_NOT_CONNECTED:
        case STATUS_DELETE_PENDING:
        case STATUS_DEVICE_REMOVED: return HOST_USB_GONE;
        case STATUS_INSUFFICIENT_RESOURCES: return HOST_USB_NO_MEMORY;
    }
    return HOST_USB_ERROR;
}

/* ---- Transfers ---- */

static void Drop(SHOT *Shot)
{
    if (InterlockedDecrement(&Shot->References)) return;
    if (Shot->Work) IoFreeWorkItem(Shot->Work);
    IoFreeIrp(Shot->Irp);
    ExFreePoolWithTag(Shot, TAG);
}

static void Finish(SHOT *Shot)
{
    struct host_usb_transfer *t = Shot->Transfer;
    GADGET *g = Shot->Gadget;
    Drop(Shot);
    kpi_usb_done(t);
    IoReleaseRemoveLock(&g->Busy, t);
}

/* PawOS stops an endpoint after an error until somebody resets it. Linux's drivers expect to just go on */
static VOID NTAPI AfterError(PDEVICE_OBJECT Device, PVOID Context)
{
    SHOT *Shot = Context;
    GADGET *g = Shot->Gadget;
    USBD_PIPE_HANDLE Pipe = g->Pipe[SLOT(Shot->Transfer->endpoint)];
    URB Urb;
    if (Pipe && !g->Gone)
    {
        RtlZeroMemory(&Urb, sizeof(Urb));
        Urb.UrbHeader.Length = sizeof(struct _URB_PIPE_REQUEST);
        Urb.UrbHeader.Function = URB_FUNCTION_SYNC_RESET_PIPE;
        Urb.UrbPipeRequest.PipeHandle = Pipe;
        Ask(g, IOCTL_INTERNAL_USB_SUBMIT_URB, &Urb);
    }
    Finish(Shot);
}

static NTSTATUS NTAPI Done(PDEVICE_OBJECT Device, PIRP Irp, PVOID Context)
{
    SHOT *Shot = Context;
    struct host_usb_transfer *t = Shot->Transfer;
    GADGET *g = Shot->Gadget;
    KIRQL Irql;
    int i;

    KeAcquireSpinLock(&g->Lock, &Irql);
    *(SHOT **)&t->nt = NULL;
    KeReleaseSpinLock(&g->Lock, Irql);

    t->status = Result(Irp->IoStatus.Status, Shot->Urb.UrbHeader.Status);
    t->actual = 0;
    if (t->type == HOST_USB_ISO)
    {
        struct _URB_ISOCH_TRANSFER *Iso = &Shot->Urb.UrbIsochronousTransfer;
        for (i = 0; i < t->packets; i++)
        {
            t->packet[i].status = Result(STATUS_SUCCESS, Iso->IsoPacket[i].Status);
            t->packet[i].actual = t->endpoint & 0x80 ? Iso->IsoPacket[i].Length : t->packet[i].length;
            if (t->packet[i].status != HOST_USB_OK && t->packet[i].status != HOST_USB_BABBLE) t->packet[i].actual = 0;
            t->actual += t->packet[i].actual;
        }
        t->errors = Iso->ErrorCount;
    }
    else if (t->type == HOST_USB_CONTROL) t->actual = Shot->Urb.UrbControlTransfer.TransferBufferLength;
    else t->actual = Shot->Urb.UrbBulkOrInterruptTransfer.TransferBufferLength;
    if (t->actual > t->length) t->actual = t->length;

    if (Shot->Work && (t->status == HOST_USB_ERROR || t->status == HOST_USB_BABBLE)) IoQueueWorkItem(Shot->Work, AfterError, DelayedWorkQueue, Shot);
    else Finish(Shot);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* A stream to a gadget that got behind. PawOS (like Windows) would throw away the pieces whose moment has passed. Linux's
   drivers count on every piece being sent, just later: a lost piece cuts a packet of theirs in half. So then we name the
   moment ourselves. Only for USB 1 speed, where one piece is one frame, and only where the controller's driver tells the time */
static BOOLEAN StartsLate(GADGET *g, struct host_usb_transfer *t, ULONG *Frame)
{
    ULONG Now = 0, *Next = &g->NextFrame[SLOT(t->endpoint)];
    BOOLEAN Late;
    KIRQL Irql;

    if (t->endpoint & 0x80 || !g->HaveCalls || g->Calls.IsDeviceHighSpeed(g->Calls.BusContext)) return FALSE;
    if (!NT_SUCCESS(g->Calls.QueryBusTime(g->Calls.BusContext, &Now)) || !Now) return FALSE; /* usbport says yes and tells nothing */
    KeAcquireSpinLock(&g->Lock, &Irql);
    Late = (LONG)(*Next - Now) < 2 || (LONG)(*Next - Now) > 1000;
    if (Late) *Next = Now + 5;
    *Frame = *Next;
    *Next += t->packets;
    KeReleaseSpinLock(&g->Lock, Irql);
    return Late;
}

BORDER int host_usb_submit(void *host, struct host_usb_transfer *t)
{
    GADGET *g = host;
    ULONG Size = sizeof(SHOT) + (t->type == HOST_USB_ISO ? GET_ISO_URB_SIZE(t->packets) : 0);
    USBD_PIPE_HANDLE Pipe = NULL;
    PIO_STACK_LOCATION Next;
    ULONG Way = t->endpoint & 0x80 ? USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK : USBD_TRANSFER_DIRECTION_OUT;
    SHOT *Shot;
    KIRQL Irql;
    int i;

    if (g->Gone) return HOST_USB_GONE;
    if (t->type != HOST_USB_CONTROL && !(Pipe = g->Pipe[SLOT(t->endpoint)])) return HOST_USB_REFUSED;
    if (t->type == HOST_USB_ISO && t->packets > 1024) return HOST_USB_REFUSED;
    if (!NT_SUCCESS(IoAcquireRemoveLock(&g->Busy, t))) return HOST_USB_GONE;

    Shot = ExAllocatePoolWithTag(NonPagedPool, Size, TAG);
    if (!Shot) { IoReleaseRemoveLock(&g->Busy, t); return HOST_USB_NO_MEMORY; }
    RtlZeroMemory(Shot, Size);
    Shot->Irp = IoAllocateIrp(g->Below->StackSize, FALSE);
    if (!Shot->Irp) { ExFreePoolWithTag(Shot, TAG); IoReleaseRemoveLock(&g->Busy, t); return HOST_USB_NO_MEMORY; }
    Shot->References = 1;
    Shot->Gadget = g;
    Shot->Transfer = t;

    if (t->type == HOST_USB_CONTROL && t->setup[0] == 0x80 && t->setup[1] == USB_REQUEST_GET_DESCRIPTOR &&
        (t->setup[3] == USB_DEVICE_DESCRIPTOR_TYPE || t->setup[3] == USB_CONFIGURATION_DESCRIPTOR_TYPE))
    {
        /* Asked this way, a piece of a gadget with several functions tells only about itself */
        UsbBuildGetDescriptorRequest(&Shot->Urb, sizeof(struct _URB_CONTROL_DESCRIPTOR_REQUEST), t->setup[3], t->setup[2], 0, t->buffer, NULL, t->length, NULL);
    }
    else if (t->type == HOST_USB_CONTROL)
    {
        struct _URB_CONTROL_TRANSFER *c = &Shot->Urb.UrbControlTransfer;
        c->Hdr.Function = URB_FUNCTION_CONTROL_TRANSFER;
        c->Hdr.Length = sizeof(*c);
        c->TransferFlags = USBD_DEFAULT_PIPE_TRANSFER | (t->setup[0] & 0x80 ? USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK : USBD_TRANSFER_DIRECTION_OUT);
        c->TransferBufferLength = t->length;
        c->TransferBuffer = t->length ? t->buffer : NULL;
        RtlCopyMemory(c->SetupPacket, t->setup, 8);
    }
    else if (t->type == HOST_USB_ISO)
    {
        struct _URB_ISOCH_TRANSFER *c = &Shot->Urb.UrbIsochronousTransfer;
        c->Hdr.Function = URB_FUNCTION_ISOCH_TRANSFER;
        c->Hdr.Length = (USHORT)GET_ISO_URB_SIZE(t->packets);
        c->PipeHandle = Pipe;
        c->TransferFlags = Way | (StartsLate(g, t, &c->StartFrame) ? 0 : USBD_START_ISO_TRANSFER_ASAP);
        c->TransferBufferLength = t->length;
        c->TransferBuffer = t->buffer;
        c->NumberOfPackets = t->packets;
        for (i = 0; i < t->packets; i++)
        {
            c->IsoPacket[i].Offset = t->packet[i].offset;
            c->IsoPacket[i].Length = t->packet[i].length;
        }
    }
    else
    {
        struct _URB_BULK_OR_INTERRUPT_TRANSFER *c = &Shot->Urb.UrbBulkOrInterruptTransfer;
        c->Hdr.Function = URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER;
        c->Hdr.Length = sizeof(*c);
        c->PipeHandle = Pipe;
        c->TransferFlags = Way;
        c->TransferBufferLength = t->length;
        c->TransferBuffer = t->length ? t->buffer : NULL;
    }
    if (t->type == HOST_USB_BULK || t->type == HOST_USB_INT) Shot->Work = IoAllocateWorkItem(g->Self);

    Next = IoGetNextIrpStackLocation(Shot->Irp);
    Next->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    Next->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_URB;
    Next->Parameters.Others.Argument1 = &Shot->Urb;
    Shot->Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    IoSetCompletionRoutine(Shot->Irp, Done, Shot, TRUE, TRUE, TRUE);

    KeAcquireSpinLock(&g->Lock, &Irql);
    *(SHOT **)&t->nt = Shot;
    KeReleaseSpinLock(&g->Lock, Irql);
    IoCallDriver(g->Below, Shot->Irp);
    return HOST_USB_OK;
}

BORDER void host_usb_cancel(void *host, struct host_usb_transfer *t)
{
    GADGET *g = host;
    SHOT *Shot;
    KIRQL Irql;
    KeAcquireSpinLock(&g->Lock, &Irql);
    Shot = *(SHOT **)&t->nt;
    if (Shot) InterlockedIncrement(&Shot->References);
    KeReleaseSpinLock(&g->Lock, Irql);
    if (!Shot) return;
    IoCancelIrp(Shot->Irp);
    Drop(Shot);
}

/* ---- Settings of the gadget ---- */

static void KeepPipes(GADGET *g, PUSBD_INTERFACE_INFORMATION Info)
{
    ULONG i;
    if (Info->InterfaceNumber < RTL_NUMBER_OF(g->Interface)) g->Interface[Info->InterfaceNumber] = Info->InterfaceHandle;
    for (i = 0; i < Info->NumberOfPipes; i++) g->Pipe[SLOT(Info->Pipes[i].EndpointAddress)] = Info->Pipes[i].PipeHandle;
}

BORDER int host_usb_configure(void *host, const void *Descriptor, h_u32 Length)
{
    GADGET *g = host;
    USBD_INTERFACE_LIST_ENTRY List[33];
    PUSB_CONFIGURATION_DESCRIPTOR Copy = NULL;
    NTSTATUS Status;
    USBD_STATUS Usb;
    ULONG i, n = 0;
    PURB Urb;

    RtlZeroMemory(List, sizeof(List));
    if (Descriptor)
    {
        Copy = ExAllocatePoolWithTag(NonPagedPool, Length, TAG);
        if (!Copy) return HOST_USB_NO_MEMORY;
        RtlCopyMemory(Copy, Descriptor, Length);
        for (i = 0; i < 32; i++)
        {
            List[n].InterfaceDescriptor = USBD_ParseConfigurationDescriptorEx(Copy, Copy, i, 0, -1, -1, -1);
            if (List[n].InterfaceDescriptor) n++;
        }
        Urb = USBD_CreateConfigurationRequestEx(Copy, List);
    }
    else
    {
        Urb = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Urb), TAG);
        if (Urb) { RtlZeroMemory(Urb, sizeof(*Urb)); UsbBuildSelectConfigurationRequest(Urb, sizeof(struct _URB_SELECT_CONFIGURATION), NULL); }
    }
    if (!Urb) { if (Copy) ExFreePoolWithTag(Copy, TAG); return HOST_USB_NO_MEMORY; }

    Status = Ask(g, IOCTL_INTERNAL_USB_SUBMIT_URB, Urb);
    Usb = Urb->UrbHeader.Status;
    RtlZeroMemory(g->Pipe, sizeof(g->Pipe));
    RtlZeroMemory(g->Interface, sizeof(g->Interface));
    if (NT_SUCCESS(Status) && Copy)
    {
        g->Configuration = Urb->UrbSelectConfiguration.ConfigurationHandle;
        for (i = 0; i < n; i++) KeepPipes(g, List[i].Interface);
    }
    if (g->Descriptor) ExFreePoolWithTag(g->Descriptor, TAG);
    g->Descriptor = Copy;
    if (Descriptor) ExFreePool(Urb); else ExFreePoolWithTag(Urb, TAG);
    if (!NT_SUCCESS(Status)) Say("graft usb: configuration refused, %x %x\n", Status, Usb);
    return Result(Status, Usb);
}

BORDER int host_usb_interface(void *host, int Number, int Setting)
{
    GADGET *g = host;
    PUSB_INTERFACE_DESCRIPTOR d, Old;
    PUSB_ENDPOINT_DESCRIPTOR e;
    NTSTATUS Status;
    USBD_STATUS Usb;
    USHORT Size;
    PURB Urb;
    ULONG i;

    if (!g->Descriptor || Number >= RTL_NUMBER_OF(g->Interface) || !g->Interface[Number]) return HOST_USB_REFUSED;
    d = USBD_ParseConfigurationDescriptorEx(g->Descriptor, g->Descriptor, Number, Setting, -1, -1, -1);
    if (!d) return HOST_USB_REFUSED;
    Size = GET_SELECT_INTERFACE_REQUEST_SIZE(d->bNumEndpoints);
    Urb = ExAllocatePoolWithTag(NonPagedPool, max(Size, sizeof(*Urb)), TAG);
    if (!Urb) return HOST_USB_NO_MEMORY;
    RtlZeroMemory(Urb, max(Size, sizeof(*Urb)));
    UsbBuildSelectInterfaceRequest(Urb, Size, g->Configuration, (UCHAR)Number, (UCHAR)Setting);
    Urb->UrbSelectInterface.Interface.Length = GET_USBD_INTERFACE_SIZE(d->bNumEndpoints);
    Urb->UrbSelectInterface.Interface.NumberOfPipes = d->bNumEndpoints;
    Urb->UrbSelectInterface.Interface.InterfaceHandle = g->Interface[Number];
    for (i = 0; i < d->bNumEndpoints; i++) Urb->UrbSelectInterface.Interface.Pipes[i].MaximumTransferSize = USBD_DEFAULT_MAXIMUM_TRANSFER_SIZE;

    /* the endpoints of every setting of this interface are gone now */
    for (i = 0; (Old = USBD_ParseConfigurationDescriptorEx(g->Descriptor, g->Descriptor, Number, i, -1, -1, -1)) != NULL; i++)
    {
        PUCHAR At = (PUCHAR)Old + Old->bLength, End = (PUCHAR)g->Descriptor + g->Descriptor->wTotalLength;
        while (At + 2 <= End && At[0] >= 2 && At[1] != USB_INTERFACE_DESCRIPTOR_TYPE)
        {
            e = (PUSB_ENDPOINT_DESCRIPTOR)At;
            if (At[1] == USB_ENDPOINT_DESCRIPTOR_TYPE && At + 7 <= End) g->Pipe[SLOT(e->bEndpointAddress)] = NULL;
            At += At[0];
        }
    }
    Status = Ask(g, IOCTL_INTERNAL_USB_SUBMIT_URB, Urb);
    Usb = Urb->UrbHeader.Status;
    if (NT_SUCCESS(Status)) KeepPipes(g, &Urb->UrbSelectInterface.Interface);
    else Say("graft usb: interface %d setting %d refused, %x %x\n", Number, Setting, Status, Usb);
    ExFreePoolWithTag(Urb, TAG);
    return Result(Status, Usb);
}

BORDER int host_usb_clear_halt(void *host, h_u8 Endpoint)
{
    GADGET *g = host;
    NTSTATUS Status;
    URB Urb;
    if (!(Endpoint & 15)) return HOST_USB_OK;
    if (!g->Pipe[SLOT(Endpoint)]) return HOST_USB_REFUSED;
    RtlZeroMemory(&Urb, sizeof(Urb));
    Urb.UrbHeader.Length = sizeof(struct _URB_PIPE_REQUEST);
    Urb.UrbHeader.Function = URB_FUNCTION_SYNC_RESET_PIPE_AND_CLEAR_STALL;
    Urb.UrbPipeRequest.PipeHandle = g->Pipe[SLOT(Endpoint)];
    Status = Ask(g, IOCTL_INTERNAL_USB_SUBMIT_URB, &Urb);
    return Result(Status, Urb.UrbHeader.Status);
}

BORDER int host_usb_reset(void *host)
{
    GADGET *g = host;
    NTSTATUS Status = Ask(g, IOCTL_INTERNAL_USB_RESET_PORT, NULL);
    if (!NT_SUCCESS(Status)) Say("graft usb: reset refused, %x\n", Status);
    return NT_SUCCESS(Status) ? HOST_USB_OK : HOST_USB_ERROR;
}

BORDER h_u32 host_usb_frame(void *host)
{
    GADGET *g = host;
    ULONG Frame = 0;
    if (g->HaveCalls && !g->Gone) g->Calls.QueryBusTime(g->Calls.BusContext, &Frame);
    return Frame;
}

/* ---- PnP ---- */

static int Speed(GADGET *g)
{
    USB_DEVICE_DESCRIPTOR d;
    IO_STATUS_BLOCK Io = { { 0 } };
    PIO_STACK_LOCATION Next;
    PIRP Irp = IoAllocateIrp(g->Below->StackSize, FALSE);
    URB Urb;

    if (Irp)
    {
        Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
        Next = IoGetNextIrpStackLocation(Irp);
        Next->MajorFunction = IRP_MJ_PNP;
        Next->MinorFunction = IRP_MN_QUERY_INTERFACE;
        Next->Parameters.QueryInterface.InterfaceType = &USB_BUS_INTERFACE_USBDI_GUID;
        Next->Parameters.QueryInterface.Size = sizeof(g->Calls);
        Next->Parameters.QueryInterface.Version = USB_BUSIF_USBDI_VERSION_1;
        Next->Parameters.QueryInterface.Interface = (PINTERFACE)&g->Calls;
        g->HaveCalls = NT_SUCCESS(SendAndWait(g->Below, Irp));
        IoFreeIrp(Irp);
    }
    RtlZeroMemory(&Urb, sizeof(Urb));
    RtlZeroMemory(&d, sizeof(d));
    UsbBuildGetDescriptorRequest(&Urb, sizeof(struct _URB_CONTROL_DESCRIPTOR_REQUEST), USB_DEVICE_DESCRIPTOR_TYPE, 0, 0, &d, NULL, sizeof(d), NULL);
    Io.Status = Ask(g, IOCTL_INTERNAL_USB_SUBMIT_URB, &Urb);
    Say("graft usb: gadget %04x:%04x, USB %x.%x (%x)\n", d.idVendor, d.idProduct, d.bcdUSB >> 8, (d.bcdUSB >> 4) & 15, Io.Status);
    if (NT_SUCCESS(Io.Status) && d.bcdUSB >= 0x300 && d.bMaxPacketSize0 == 9) return HOST_USB_SUPER;
    if (g->HaveCalls && g->Calls.IsDeviceHighSpeed(g->Calls.BusContext)) return HOST_USB_HIGH;
    return HOST_USB_FULL; /* a slow one works as well under this name */
}

static void LetGo(GADGET *g)
{
    g->Gone = TRUE;
#ifdef GRAFT_USB_DOOR
    if (g->Door) UsbDoorShut(g->Door);
#endif
    if (g->Dev) { void *Dev = g->Dev; g->Dev = NULL; kpi_usb_remove(Dev); }
    if (g->HaveCalls) { g->HaveCalls = FALSE; g->Calls.InterfaceDereference(g->Calls.BusContext); }
}

#ifdef GRAFT_USB_NET /* a network card: NDIS has the device, ndis/ndis_glue.c asks */

void *host_usb_open(void *Device, void *Below, int *HowFast)
{
    GADGET *g = ExAllocatePoolWithTag(NonPagedPool, sizeof(*g), TAG);
    C_ASSERT(sizeof(SHOT *) <= sizeof(host_opaque));
    if (!g) return NULL;
    RtlZeroMemory(g, sizeof(*g));
    g->Self = Device;
    g->Below = Below;
    KeInitializeSpinLock(&g->Lock);
    IoInitializeRemoveLock(&g->Busy, TAG, 0, 0);
    *HowFast = Speed(g);
    return g;
}
int host_usb_here(void *host)
{
    GADGET *g = host;
    PIRP Irp = IoAllocateIrp(g->Below->StackSize, FALSE);
    PIO_STACK_LOCATION Next;
    ULONG Port = 0;
    NTSTATUS Status;
    if (!Irp) return 1;
    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Next = IoGetNextIrpStackLocation(Irp);
    Next->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    Next->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_GET_PORT_STATUS;
    Next->Parameters.Others.Argument1 = &Port;
    Status = SendAndWait(g->Below, Irp);
    IoFreeIrp(Irp);
    if (Status == STATUS_NOT_SUPPORTED || Status == STATUS_NOT_IMPLEMENTED) return 1; /* can't tell */
    return NT_SUCCESS(Status) && (Port & USBD_PORT_CONNECTED);
}
void host_usb_close(void *host)
{
    GADGET *g = host;
    LetGo(g);
    if (NT_SUCCESS(IoAcquireRemoveLock(&g->Busy, g))) IoReleaseRemoveLockAndWait(&g->Busy, g);
    if (g->Descriptor) ExFreePoolWithTag(g->Descriptor, TAG);
    ExFreePoolWithTag(g, TAG);
}

#else

static NTSTATUS NTAPI Pnp(PDEVICE_OBJECT Device, PIRP Irp)
{
    GADGET *g = Device->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status = IoAcquireRemoveLock(&g->Busy, Irp);
    int e;

    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }
    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            IoCopyCurrentIrpStackLocationToNext(Irp);
            Status = SendAndWait(g->Below, Irp);
            if (NT_SUCCESS(Status))
            {
                g->Gone = FALSE;
                e = kpi_usb_probe(g, Speed(g), &g->Dev);
                Say("graft usb: %d, %d interfaces have a Linux driver\n", e, e ? 0 : kpi_usb_driven(g->Dev));
                if (e) Status = STATUS_DEVICE_CONFIGURATION_ERROR;
#ifdef GRAFT_USB_DOOR
                if (!e) Status = UsbDoorOpen(g->Door, g->Dev);
                if (!NT_SUCCESS(Status)) LetGo(g);
#endif
            }
            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            IoReleaseRemoveLock(&g->Busy, Irp);
            return Status;
        case IRP_MN_SURPRISE_REMOVAL:
        case IRP_MN_STOP_DEVICE:
            if (g->Dev) kpi_usb_gone(g->Dev);
            LetGo(g);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;
        case IRP_MN_REMOVE_DEVICE:
            LetGo(g);
            IoReleaseRemoveLockAndWait(&g->Busy, Irp);
#ifdef GRAFT_USB_DOOR
            UsbDoorFree(g->Door);
#endif
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(g->Below, Irp);
            IoDetachDevice(g->Below);
            if (g->Descriptor) ExFreePoolWithTag(g->Descriptor, TAG);
            IoDeleteDevice(Device);
            return Status;
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(g->Below, Irp);
    IoReleaseRemoveLock(&g->Busy, Irp);
    return Status;
}

static NTSTATUS NTAPI Power(PDEVICE_OBJECT Device, PIRP Irp)
{
    GADGET *g = Device->DeviceExtension;
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(g->Below, Irp);
}
static NTSTATUS NTAPI PassOn(PDEVICE_OBJECT Device, PIRP Irp)
{
    GADGET *g = Device->DeviceExtension;
#ifdef GRAFT_BLUETOOTH
    int Status;
    if (bt_door_irp(Device, Irp, &Status)) return Status;
#endif
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(g->Below, Irp);
}

#ifdef GRAFT_USB_DOOR
static NTSTATUS NTAPI Door(PDEVICE_OBJECT Device, PIRP Irp)
{
    GADGET *g = Device->DeviceExtension;
    return UsbDoorDispatch(g->Door, Irp);
}
#endif

static NTSTATUS NTAPI AddDevice(PDRIVER_OBJECT Driver, PDEVICE_OBJECT Bus)
{
    PDEVICE_OBJECT Device;
    GADGET *g;
    NTSTATUS Status = IoCreateDevice(Driver, sizeof(GADGET), NULL, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &Device);
    if (!NT_SUCCESS(Status)) return Status;
    g = Device->DeviceExtension;
    RtlZeroMemory(g, sizeof(*g));
    g->Self = Device;
    g->Bus = Bus;
    KeInitializeSpinLock(&g->Lock);
    IoInitializeRemoveLock(&g->Busy, TAG, 0, 0);
#ifdef GRAFT_USB_DOOR
    Status = UsbDoorCreate(Bus, &g->Door);
    if (!NT_SUCCESS(Status)) { IoDeleteDevice(Device); return Status; }
    Device->Flags |= DO_DIRECT_IO;
#endif
    g->Below = IoAttachDeviceToDeviceStack(Device, Bus);
    if (!g->Below)
    {
#ifdef GRAFT_USB_DOOR
        UsbDoorFree(g->Door);
#endif
        IoDeleteDevice(Device);
        return STATUS_NO_SUCH_DEVICE;
    }
    Device->Flags |= DO_POWER_PAGABLE;
    Device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

/* ---- Two strikes ----
 * A driver that freezes the PC with a chip nobody tried before must not do that at every start. The registry value
 * Unfinished counts starts that didn't get through their first 30 seconds; after two of them in a row the driver
 * stays off until somebody deletes the value. */
static UNICODE_STRING OurKey;
static KEVENT Leaving;
static PETHREAD Watcher;

static ULONG Unfinished(ULONG Change, ULONG New)
{
    UCHAR Room[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 16];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PVOID)Room;
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"Unfinished");
    OBJECT_ATTRIBUTES Attributes;
    ULONG Value = 0, Length;
    HANDLE Key;

    InitializeObjectAttributes(&Attributes, &OurKey, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!OurKey.Buffer || !NT_SUCCESS(ZwOpenKey(&Key, KEY_READ | KEY_WRITE, &Attributes))) return 0;
    if (NT_SUCCESS(ZwQueryValueKey(Key, &Name, KeyValuePartialInformation, Info, sizeof(Room), &Length)) && Info->Type == REG_DWORD && Info->DataLength == sizeof(ULONG))
        Value = *(ULONG *)Info->Data;
    if (Change)
    {
        ZwSetValueKey(Key, &Name, 0, REG_DWORD, &New, sizeof(New));
        ZwFlushKey(Key); /* on the disk before anything can go wrong */
    }
    ZwClose(Key);
    return Value;
}

static VOID NTAPI Watch(PVOID Context)
{
    LARGE_INTEGER Wait;
    Wait.QuadPart = -30 * 10000000LL;
    KeWaitForSingleObject(&Leaving, Executive, KernelMode, FALSE, &Wait);
    Unfinished(TRUE, 0);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static BOOLEAN MayStart(PUNICODE_STRING Path)
{
    HANDLE Thread;
    ULONG Strikes;

    OurKey.Buffer = ExAllocatePoolWithTag(NonPagedPool, Path->Length, TAG);
    if (!OurKey.Buffer) return TRUE;
    RtlCopyMemory(OurKey.Buffer, Path->Buffer, Path->Length);
    OurKey.Length = OurKey.MaximumLength = Path->Length;
    Strikes = Unfinished(FALSE, 0);
    if (Strikes >= 2) return FALSE;
    Unfinished(TRUE, Strikes + 1);
    KeInitializeEvent(&Leaving, NotificationEvent, FALSE);
    if (!NT_SUCCESS(PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, Watch, NULL))) { Unfinished(TRUE, 0); return TRUE; }
    ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&Watcher, NULL);
    ZwClose(Thread);
    return TRUE;
}

static VOID EndWatch(VOID)
{
    if (Watcher)
    {
        KeSetEvent(&Leaving, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Watcher, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Watcher);
        Watcher = NULL;
    }
    if (OurKey.Buffer) ExFreePoolWithTag(OurKey.Buffer, TAG);
    OurKey.Buffer = NULL;
}

static VOID NTAPI Unload(PDRIVER_OBJECT Driver)
{
#ifdef GRAFT_BLUETOOTH
    bt_door_end();
#endif
    kpi_usb_end();
    kpi_end();
    Say("graft usb: " GRAFT_DESCRIPTION " has left\n");
    host_log_close();
    EndWatch();
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING Path)
{
    char Options[256];
    ULONG i;
    int e;

    C_ASSERT(sizeof(SHOT *) <= sizeof(host_opaque));
    host_log_open(Path);
    if (!MayStart(Path))
    {
        Say("graft usb: " GRAFT_DESCRIPTION " stays off, the last two starts froze (registry value Unfinished)\n");
        host_log_close();
        EndWatch();
        return STATUS_DRIVER_UNABLE_TO_LOAD;
    }
    if (host_registry_text(Path, L"Options", Options, sizeof(Options))) kpi_options(Options);
    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) Driver->MajorFunction[i] = PassOn;
#ifdef GRAFT_USB_DOOR
    Driver->MajorFunction[IRP_MJ_CREATE] = Driver->MajorFunction[IRP_MJ_CLOSE] = Driver->MajorFunction[IRP_MJ_CLEANUP] = Door;
    Driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = Door;
#endif
    Driver->MajorFunction[IRP_MJ_PNP] = Pnp;
    Driver->MajorFunction[IRP_MJ_POWER] = Power;
    Driver->DriverExtension->AddDevice = AddDevice;
    Driver->DriverUnload = Unload;
    e = kpi_start();
#ifdef GRAFT_BLUETOOTH
    if (!e && bt_door_start(Driver)) Say("graft usb: no door for Bluetooth\n");
#endif
    Say("graft usb: " GRAFT_DESCRIPTION " started (%d)\n", e);
    if (e) EndWatch();
    return e ? STATUS_DRIVER_UNABLE_TO_LOAD : STATUS_SUCCESS;
}

#endif
