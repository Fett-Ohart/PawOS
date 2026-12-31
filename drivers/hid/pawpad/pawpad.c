/*
 * PROJECT:     PawOS Xbox Controller Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Makes wired Xbox 360, Xbox One and Xbox Series controllers ordinary HID joysticks
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The packets these controllers speak are described by Linux's
 * drivers/input/joystick/xpad.c (GPL-2.0-or-later).
 */

/*
 * This is a minidriver below hidclass.sys. hidclass asks for a report, we ask
 * the controller for a packet and translate it. Packets that say nothing about
 * buttons are swallowed and the controller is asked again.
 *
 * Everything sent to the controller goes through PawPad_Send, which never waits.
 */

#define _HIDPI_
#define _HIDPI_NO_FUNCTION_MACROS_
#include <ntddk.h>
#include <hidport.h>
#include <usb.h>
#include <usbioctl.h>
#include <usbdlib.h>
#include <reactos/drivers/pawpad.h>

#define NDEBUG
#include <debug.h>

#define PAWPAD_TAG 'dPwP'
#define PAWPAD_PACKET_BYTES 64
#define PAWPAD_PLAYERS 4
#define PAWPAD_INTERFACES 8 /* real ones have up to four */

/* Vendor specific USB interfaces */
#define XUSB_SUBCLASS   0x5D    /* Xbox 360 */
#define XUSB_PROTOCOL   0x01
#define GIP_SUBCLASS    0x47    /* Xbox One and later */
#define GIP_PROTOCOL    0xD0

/* First byte of a GIP packet */
#define GIP_ACK         0x01
#define GIP_ANNOUNCE    0x02
#define GIP_POWER       0x05
#define GIP_AUTH        0x06
#define GIP_GUIDE       0x07
#define GIP_RUMBLE      0x09
#define GIP_LED         0x0A
#define GIP_INPUT       0x20

static const UCHAR ReportDescriptor[] =
{
    0x05, 0x01,                     /* Usage Page (Generic Desktop) */
    0x09, 0x05,                     /* Usage (Game Pad) */
    0xA1, 0x01,                     /* Collection (Application) */
    0x15, 0x00,                     /*   Logical Minimum (0) */
    0x27, 0xFF, 0xFF, 0x00, 0x00,   /*   Logical Maximum (65535) */
    0x75, 0x10,                     /*   Report Size (16) */
    0x95, 0x01,                     /*   Report Count (1) */
    0x09, 0x01,                     /*   Usage (Pointer) */
    0xA1, 0x00,                     /*   Collection (Physical) */
    0x09, 0x30, 0x81, 0x02,         /*     X, Input (Data, Variable, Absolute) */
    0x09, 0x31, 0x81, 0x02,         /*     Y */
    0xC0,                           /*   End Collection */
    0x09, 0x01,                     /*   Usage (Pointer) */
    0xA1, 0x00,                     /*   Collection (Physical) */
    0x09, 0x33, 0x81, 0x02,         /*     Rx */
    0x09, 0x34, 0x81, 0x02,         /*     Ry */
    0xC0,                           /*   End Collection */
    0x09, 0x32, 0x81, 0x02,         /*   Z, both triggers */
    0x05, 0x09,                     /*   Usage Page (Button) */
    0x19, 0x01, 0x29, 0x0A,         /*   Usage 1 to 10 */
    0x25, 0x01,                     /*   Logical Maximum (1) */
    0x75, 0x01, 0x95, 0x0A,         /*   10 fields of 1 bit */
    0x81, 0x02,                     /*   Input (Data, Variable, Absolute) */
    0x05, 0x01,                     /*   Usage Page (Generic Desktop) */
    0x09, 0x39,                     /*   Usage (Hat Switch) */
    0x15, 0x01, 0x25, 0x08,         /*   Logical 1 to 8 */
    0x35, 0x00, 0x46, 0x3B, 0x01,   /*   Physical 0 to 315 */
    0x65, 0x14,                     /*   Unit (Degrees) */
    0x75, 0x04, 0x95, 0x01,         /*   1 field of 4 bits */
    0x81, 0x42,                     /*   Input (Data, Variable, Absolute, Null State) */
    0x45, 0x00, 0x65, 0x00,         /*   Physical 0, no unit */
    0x06, 0x50, 0xFF,               /*   Usage Page (PAWPAD_USAGE_PAGE) */
    0x09, PAWPAD_USAGE_GUIDE,
    0x15, 0x00, 0x25, 0x01,         /*   Logical 0 to 1 */
    0x75, 0x01, 0x81, 0x02,         /*   1 bit */
    0x81, 0x03,                     /*   1 unused bit */
    0x26, 0xFF, 0x00,               /*   Logical Maximum (255) */
    0x75, 0x08,                     /*   8 bits each */
    0x09, PAWPAD_USAGE_LEFT_TRIGGER, 0x81, 0x02,
    0x09, PAWPAD_USAGE_RIGHT_TRIGGER, 0x81, 0x02,
    0x09, PAWPAD_USAGE_PLAYER, 0x81, 0x02,
    0x09, PAWPAD_USAGE_LEFT_MOTOR, 0x91, 0x02,  /* Output (Data, Variable, Absolute) */
    0x09, PAWPAD_USAGE_RIGHT_MOTOR, 0x91, 0x02,
    0xC0                            /* End Collection */
};

typedef struct _PAWPAD_DEVICE
{
    PDEVICE_OBJECT NextDevice;
    USB_DEVICE_DESCRIPTOR Descriptor;
    USBD_PIPE_HANDLE InPipe;
    USBD_PIPE_HANDLE OutPipe;
    BOOLEAN Configured;
    BOOLEAN IsGip;
    BOOLEAN Gone;
    UCHAR Player;               /* 1 to PAWPAD_PLAYERS, or 0 */
    volatile LONG Sequence;

    /* packets on their way to the controller, plus one until it stops */
    LONG SendCount;
    KEVENT SendsDone;

    KSPIN_LOCK Lock;            /* guards the fields below */
    BOOLEAN Stopped;
    BOOLEAN Woken;              /* the start-up packets went out */
    BOOLEAN RumbleBusy;
    BOOLEAN RumbleWaiting;
    UCHAR Motor[2];             /* left, right */
    PAWPAD_REPORT Report;       /* what we said last */

    /* one read at a time, that's how hidclass asks */
    URB ReadUrb;
    UCHAR ReadPacket[PAWPAD_PACKET_BYTES];
} PAWPAD_DEVICE, *PPAWPAD_DEVICE;

typedef struct _PAWPAD_SEND
{
    PPAWPAD_DEVICE Device;
    PIRP Irp;
    BOOLEAN IsRumble;
    URB Urb;
    UCHAR Packet[PAWPAD_PACKET_BYTES];
} PAWPAD_SEND, *PPAWPAD_SEND;

typedef struct _PAWPAD_START_PACKET
{
    USHORT Vendor, Product;     /* 0 is any */
    UCHAR Length;
    UCHAR Data[13];
} PAWPAD_START_PACKET;

/* What Xbox One and later controllers want to hear before they talk, in this order */
static const PAWPAD_START_PACKET StartPackets[] =
{
    { 0x0E6F, 0x0165, 13, { GIP_ACK, 0x20, 0, 9, 0, 0x04, 0x20, 0x3A, 0, 0, 0, 0x80, 0 } },
    { 0x0F0D, 0x0067, 13, { GIP_ACK, 0x20, 0, 9, 0, 0x04, 0x20, 0x3A, 0, 0, 0, 0x80, 0 } },
    { 0, 0,            5, { GIP_POWER, 0x20, 0, 1, 0 } },
    { 0x045E, 0x02EA,  5, { GIP_POWER, 0x20, 0, 0x0F, 0x06 } },
    { 0x045E, 0x0B00,  5, { GIP_POWER, 0x20, 0, 0x0F, 0x06 } },
    { 0, 0,            7, { GIP_LED, 0x20, 0, 3, 0, 1, 0x14 } },
    { 0, 0,            6, { GIP_AUTH, 0x20, 0, 2, 1, 0 } },
    { 0x24C6, 0x541A, 13, { GIP_RUMBLE, 0, 0, 9, 0, 0x0F, 0, 0, 0x1D, 0x1D, 0xFF, 0, 0 } },
    { 0x24C6, 0x542A, 13, { GIP_RUMBLE, 0, 0, 9, 0, 0x0F, 0, 0, 0x1D, 0x1D, 0xFF, 0, 0 } },
    { 0x24C6, 0x543A, 13, { GIP_RUMBLE, 0, 0, 9, 0, 0x0F, 0, 0, 0x1D, 0x1D, 0xFF, 0, 0 } },
    { 0x24C6, 0x541A, 13, { GIP_RUMBLE, 0, 0, 9, 0, 0x0F, 0, 0, 0, 0, 0, 0, 0 } },
    { 0x24C6, 0x542A, 13, { GIP_RUMBLE, 0, 0, 9, 0, 0x0F, 0, 0, 0, 0, 0, 0, 0 } },
    { 0x24C6, 0x543A, 13, { GIP_RUMBLE, 0, 0, 9, 0, 0x0F, 0, 0, 0, 0, 0, 0, 0 } },
};

static volatile LONG PlayersInUse;

static VOID PawPad_SendRumble(PPAWPAD_DEVICE Device);

static PPAWPAD_DEVICE
PawPad_GetDevice(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    return ((PHID_DEVICE_EXTENSION)DeviceObject->DeviceExtension)->MiniDeviceExtension;
}

/* Sending */

static VOID
PawPad_SendFinished(
    _In_ PPAWPAD_DEVICE Device)
{
    if (InterlockedDecrement(&Device->SendCount) == 0)
        KeSetEvent(&Device->SendsDone, IO_NO_INCREMENT, FALSE);
}

static NTSTATUS
NTAPI
PawPad_SendCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context)
{
    PPAWPAD_SEND Send = Context;
    PPAWPAD_DEVICE Device = Send->Device;
    BOOLEAN Again = FALSE;
    KIRQL OldIrql;

    if (!NT_SUCCESS(Irp->IoStatus.Status))
        DPRINT1("Packet %02x failed with %x\n", Send->Packet[0], Irp->IoStatus.Status);

    if (Send->IsRumble)
    {
        KeAcquireSpinLock(&Device->Lock, &OldIrql);
        Again = Device->RumbleWaiting && NT_SUCCESS(Irp->IoStatus.Status);
        Device->RumbleWaiting = FALSE;
        Device->RumbleBusy = Again;
        KeReleaseSpinLock(&Device->Lock, OldIrql);
    }

    IoFreeIrp(Irp);
    ExFreePoolWithTag(Send, PAWPAD_TAG);

    if (Again)
        PawPad_SendRumble(Device);
    PawPad_SendFinished(Device);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* Puts a packet on its way. At most DISPATCH_LEVEL. Returns FALSE if it was not sent. */
static BOOLEAN
PawPad_Send(
    _In_ PPAWPAD_DEVICE Device,
    _In_ const UCHAR *Packet,
    _In_ ULONG Length,
    _In_ BOOLEAN IsRumble)
{
    PIO_STACK_LOCATION IoStack;
    PPAWPAD_SEND Send;
    BOOLEAN Stopped;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Device->Lock, &OldIrql);
    Stopped = Device->Stopped;
    if (!Stopped)
        InterlockedIncrement(&Device->SendCount);
    KeReleaseSpinLock(&Device->Lock, OldIrql);
    if (Stopped)
        return FALSE;

    Send = Device->OutPipe ? ExAllocatePoolWithTag(NonPagedPool, sizeof(*Send), PAWPAD_TAG) : NULL;
    if (!Send)
        goto Fail;
    RtlZeroMemory(Send, sizeof(*Send));

    Send->Irp = IoAllocateIrp(Device->NextDevice->StackSize, FALSE);
    if (!Send->Irp)
    {
        ExFreePoolWithTag(Send, PAWPAD_TAG);
        goto Fail;
    }

    Send->Device = Device;
    Send->IsRumble = IsRumble;
    RtlCopyMemory(Send->Packet, Packet, Length);
    if (Device->IsGip && !Send->Packet[2])
        Send->Packet[2] = (UCHAR)InterlockedIncrement(&Device->Sequence);

    UsbBuildInterruptOrBulkTransferRequest(&Send->Urb,
                                           sizeof(struct _URB_BULK_OR_INTERRUPT_TRANSFER),
                                           Device->OutPipe,
                                           Send->Packet,
                                           NULL,
                                           Length,
                                           USBD_TRANSFER_DIRECTION_OUT,
                                           NULL);
    IoStack = IoGetNextIrpStackLocation(Send->Irp);
    IoStack->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    IoStack->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_URB;
    IoStack->Parameters.Others.Argument1 = &Send->Urb;
    IoSetCompletionRoutine(Send->Irp, PawPad_SendCompletion, Send, TRUE, TRUE, TRUE);
    IoCallDriver(Device->NextDevice, Send->Irp);
    return TRUE;

Fail:
    PawPad_SendFinished(Device);
    return FALSE;
}

/* Sends the newest motor speeds. The caller has set RumbleBusy. */
static VOID
PawPad_SendRumble(
    _In_ PPAWPAD_DEVICE Device)
{
    UCHAR Left, Right;
    KIRQL OldIrql;
    BOOLEAN Sent;

    KeAcquireSpinLock(&Device->Lock, &OldIrql);
    Left = Device->Motor[0];
    Right = Device->Motor[1];
    KeReleaseSpinLock(&Device->Lock, OldIrql);

    if (Device->IsGip)
    {
        /* all four motors, speeds 0 to 127, for 2.55 seconds, repeated 235 times */
        UCHAR Packet[] = { GIP_RUMBLE, 0, 0, 9, 0, 0x0F, 0, 0, Left / 2, Right / 2, 0xFF, 0, 0xEB };
        Sent = PawPad_Send(Device, Packet, sizeof(Packet), TRUE);
    }
    else
    {
        UCHAR Packet[] = { 0, 8, 0, Left, Right, 0, 0, 0 };
        Sent = PawPad_Send(Device, Packet, sizeof(Packet), TRUE);
    }

    if (!Sent)
    {
        KeAcquireSpinLock(&Device->Lock, &OldIrql);
        Device->RumbleBusy = FALSE;
        KeReleaseSpinLock(&Device->Lock, OldIrql);
    }
}

/* Games may ask a thousand times a second: only the newest wish waits in line */
static VOID
PawPad_SetRumble(
    _In_ PPAWPAD_DEVICE Device,
    _In_ UCHAR Left,
    _In_ UCHAR Right)
{
    BOOLEAN SendNow;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Device->Lock, &OldIrql);
    Device->Motor[0] = Left;
    Device->Motor[1] = Right;
    SendNow = !Device->RumbleBusy;
    Device->RumbleBusy = TRUE;
    Device->RumbleWaiting = !SendNow;
    KeReleaseSpinLock(&Device->Lock, OldIrql);

    if (SendNow)
        PawPad_SendRumble(Device);
}

static VOID
PawPad_Wake(
    _In_ PPAWPAD_DEVICE Device)
{
    ULONG Index;

    if (Device->IsGip)
    {
        for (Index = 0; Index < RTL_NUMBER_OF(StartPackets); Index++)
        {
            if (StartPackets[Index].Vendor &&
                (StartPackets[Index].Vendor != Device->Descriptor.idVendor ||
                 StartPackets[Index].Product != Device->Descriptor.idProduct))
            {
                continue;
            }
            PawPad_Send(Device, StartPackets[Index].Data, StartPackets[Index].Length, FALSE);
        }
    }
    else
    {
        /* light the player's quarter of the ring, or all of it slowly blinking */
        UCHAR Packet[] = { 1, 3, Device->Player ? 5 + Device->Player : 13 };
        PawPad_Send(Device, Packet, sizeof(Packet), FALSE);
    }
}

/* Translating */

static USHORT
PawPad_GetWord(
    _In_ const UCHAR *Data)
{
    return Data[0] | (Data[1] << 8);
}

/* Up, down, left, right in the lowest four bits */
static USHORT
PawPad_GetHat(
    _In_ UCHAR Pad)
{
    static const UCHAR Hat[16] = { 0, 1, 5, 0, 7, 8, 6, 7, 3, 2, 4, 3, 0, 1, 5, 0 };
    return Hat[Pad & 0xF] << PAWPAD_HAT_SHIFT;
}

static VOID
PawPad_SetAxes(
    _Out_ PPAWPAD_REPORT Report,
    _In_ const UCHAR *Sticks)
{
    /* the controller counts from -32768 with up as positive, HID wants down */
    Report->X = PawPad_GetWord(Sticks) ^ 0x8000;
    Report->Y = PawPad_GetWord(Sticks + 2) ^ 0x7FFF;
    Report->Rx = PawPad_GetWord(Sticks + 4) ^ 0x8000;
    Report->Ry = PawPad_GetWord(Sticks + 6) ^ 0x7FFF;
    Report->Z = (USHORT)(0x8000 + (Report->LeftTrigger - Report->RightTrigger) * 128);
}

/* Returns TRUE if the packet changed the report */
static BOOLEAN
PawPad_Translate360(
    _In_ PPAWPAD_DEVICE Device,
    _Inout_ PPAWPAD_REPORT Report,
    _In_ const UCHAR *Data,
    _In_ ULONG Length)
{
    static const USHORT Low[4] = { PAWPAD_BUTTON_START, PAWPAD_BUTTON_BACK, PAWPAD_BUTTON_L3, PAWPAD_BUTTON_R3 };
    static const USHORT High[8] = { PAWPAD_BUTTON_LB, PAWPAD_BUTTON_RB, PAWPAD_BUTTON_GUIDE, 0, PAWPAD_BUTTON_A, PAWPAD_BUTTON_B, PAWPAD_BUTTON_X, PAWPAD_BUTTON_Y };
    USHORT Buttons;
    ULONG Index;

    if (Length < 14 || Data[0] != 0)
        return FALSE;

    Buttons = PawPad_GetHat(Data[2]);
    for (Index = 0; Index < 4; Index++)
        if (Data[2] & (0x10 << Index))
            Buttons |= Low[Index];
    for (Index = 0; Index < 8; Index++)
        if (Data[3] & (1 << Index))
            Buttons |= High[Index];

    Report->Buttons = Buttons;
    Report->LeftTrigger = Data[4];
    Report->RightTrigger = Data[5];
    PawPad_SetAxes(Report, Data + 6);
    return TRUE;
}

static BOOLEAN
PawPad_TranslateGip(
    _In_ PPAWPAD_DEVICE Device,
    _Inout_ PPAWPAD_REPORT Report,
    _In_ const UCHAR *Data,
    _In_ ULONG Length)
{
    static const USHORT Low[8] = { 0, 0, PAWPAD_BUTTON_START, PAWPAD_BUTTON_BACK, PAWPAD_BUTTON_A, PAWPAD_BUTTON_B, PAWPAD_BUTTON_X, PAWPAD_BUTTON_Y };
    static const USHORT High[4] = { PAWPAD_BUTTON_LB, PAWPAD_BUTTON_RB, PAWPAD_BUTTON_L3, PAWPAD_BUTTON_R3 };
    USHORT Buttons;
    ULONG Index;

    if (Length < 4)
        return FALSE;

    switch (Data[0])
    {
        case GIP_ANNOUNCE:
            /* it has only just become ready to listen */
            PawPad_Wake(Device);
            return FALSE;

        case GIP_GUIDE:
            if (Length < 5)
                return FALSE;
            if (Data[1] == 0x30)
            {
                /* it repeats this one until we say thanks, by its number */
                UCHAR Thanks[] = { GIP_ACK, 0x20, Data[2], 9, 0, GIP_GUIDE, 0x20, 2, 0, 0, 0, 0, 0 };
                PawPad_Send(Device, Thanks, sizeof(Thanks), FALSE);
            }
            Report->Buttons &= ~PAWPAD_BUTTON_GUIDE;
            if (Data[4] & 3)
                Report->Buttons |= PAWPAD_BUTTON_GUIDE;
            return TRUE;

        case GIP_INPUT:
            if (Length < 18)
                return FALSE;
            Buttons = (Report->Buttons & PAWPAD_BUTTON_GUIDE) | PawPad_GetHat(Data[5]);
            for (Index = 0; Index < 8; Index++)
                if (Data[4] & (1 << Index))
                    Buttons |= Low[Index];
            for (Index = 0; Index < 4; Index++)
                if (Data[5] & (0x10 << Index))
                    Buttons |= High[Index];

            Report->Buttons = Buttons;
            Report->LeftTrigger = (UCHAR)(min(PawPad_GetWord(Data + 6), 1023) / 4);
            Report->RightTrigger = (UCHAR)(min(PawPad_GetWord(Data + 8), 1023) / 4);
            PawPad_SetAxes(Report, Data + 10);
            return TRUE;
    }
    return FALSE;
}

/* Reading */

static NTSTATUS NTAPI PawPad_ReadCompletion(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context);

static NTSTATUS
PawPad_SubmitRead(
    _In_ PPAWPAD_DEVICE Device,
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION IoStack;

    RtlZeroMemory(&Device->ReadUrb, sizeof(Device->ReadUrb));
    UsbBuildInterruptOrBulkTransferRequest(&Device->ReadUrb,
                                           sizeof(struct _URB_BULK_OR_INTERRUPT_TRANSFER),
                                           Device->InPipe,
                                           Device->ReadPacket,
                                           NULL,
                                           sizeof(Device->ReadPacket),
                                           USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK,
                                           NULL);
    IoStack = IoGetNextIrpStackLocation(Irp);
    IoStack->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    IoStack->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_URB;
    IoStack->Parameters.DeviceIoControl.InputBufferLength = 0;
    IoStack->Parameters.DeviceIoControl.OutputBufferLength = 0;
    IoStack->Parameters.DeviceIoControl.Type3InputBuffer = NULL;
    IoStack->Parameters.Others.Argument1 = &Device->ReadUrb;
    IoSetCompletionRoutine(Irp, PawPad_ReadCompletion, Device, TRUE, TRUE, TRUE);
    return IoCallDriver(Device->NextDevice, Irp);
}

static NTSTATUS
NTAPI
PawPad_ReadCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context)
{
    PPAWPAD_DEVICE Device = Context;
    PAWPAD_REPORT Report;
    BOOLEAN Changed;
    KIRQL OldIrql;
    ULONG Length;

    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);

    if (!NT_SUCCESS(Irp->IoStatus.Status))
    {
        Irp->IoStatus.Information = 0;
        return STATUS_CONTINUE_COMPLETION;
    }

    /* only one read runs at a time, so nobody else changes the report meanwhile */
    Length = min(Device->ReadUrb.UrbBulkOrInterruptTransfer.TransferBufferLength, sizeof(Device->ReadPacket));
    Report = Device->Report;
    Changed = Device->IsGip ? PawPad_TranslateGip(Device, &Report, Device->ReadPacket, Length)
                            : PawPad_Translate360(Device, &Report, Device->ReadPacket, Length);
    if (!Changed)
    {
        if (Irp->Cancel)
        {
            Irp->IoStatus.Status = STATUS_CANCELLED;
            Irp->IoStatus.Information = 0;
            return STATUS_CONTINUE_COMPLETION;
        }
        /* the first call already told hidclass that this read is pending */
        IoMarkIrpPending(Irp);
        PawPad_SubmitRead(Device, Irp);
        return STATUS_MORE_PROCESSING_REQUIRED;
    }

    KeAcquireSpinLock(&Device->Lock, &OldIrql);
    Device->Report = Report;
    KeReleaseSpinLock(&Device->Lock, OldIrql);

    RtlCopyMemory(Irp->UserBuffer, &Report, sizeof(Report));
    Irp->IoStatus.Information = sizeof(Report);
    return STATUS_CONTINUE_COMPLETION;
}

static NTSTATUS
PawPad_Read(
    _In_ PPAWPAD_DEVICE Device,
    _In_ PIRP Irp)
{
    BOOLEAN Wake;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Device->Lock, &OldIrql);
    Wake = !Device->Woken;
    Device->Woken = TRUE;
    KeReleaseSpinLock(&Device->Lock, OldIrql);

    /* always pending, because the read may have to be repeated */
    IoMarkIrpPending(Irp);
    PawPad_SubmitRead(Device, Irp);
    if (Wake)
        PawPad_Wake(Device);
    return STATUS_PENDING;
}

/* Requests from hidclass */

static NTSTATUS
PawPad_Reply(
    _In_ PIRP Irp,
    _In_ const VOID *Data,
    _In_ ULONG Length)
{
    ULONG Room = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength;

    if (!Irp->UserBuffer)
        return STATUS_INVALID_PARAMETER;
    if (Room < Length)
        return STATUS_INVALID_BUFFER_SIZE;
    RtlCopyMemory(Irp->UserBuffer, Data, Length);
    Irp->IoStatus.Information = Length;
    return STATUS_SUCCESS;
}

static NTSTATUS
PawPad_GetString(
    _In_ PPAWPAD_DEVICE Device,
    _In_ PIRP Irp)
{
    static const WCHAR Name360[] = L"Controller (XBOX 360 For Windows)";
    static const WCHAR NameOne[] = L"Controller (Xbox One For Windows)";
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);

    /* games keep lists of controllers by name, these are the names they expect */
    if ((PtrToUlong(IoStack->Parameters.DeviceIoControl.Type3InputBuffer) & 0xFFFF) != HID_STRING_ID_IPRODUCT)
        return STATUS_NOT_FOUND;
    if (Device->IsGip)
        return PawPad_Reply(Irp, NameOne, sizeof(NameOne));
    return PawPad_Reply(Irp, Name360, sizeof(Name360));
}

static NTSTATUS
NTAPI
PawPad_InternalControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PPAWPAD_DEVICE Device = PawPad_GetDevice(DeviceObject);
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    HID_DEVICE_ATTRIBUTES Attributes;
    PHID_XFER_PACKET Packet;
    HID_DESCRIPTOR Descriptor;
    NTSTATUS Status;
    KIRQL OldIrql;

    Irp->IoStatus.Information = 0;
    switch (IoStack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_HID_READ_REPORT:
            if (!Device->Configured || Device->Gone)
            {
                Status = STATUS_DEVICE_NOT_CONNECTED;
                break;
            }
            if (IoStack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(PAWPAD_REPORT) || !Irp->UserBuffer)
            {
                Status = STATUS_INVALID_BUFFER_SIZE;
                break;
            }
            return PawPad_Read(Device, Irp);

        case IOCTL_HID_WRITE_REPORT:
        case IOCTL_HID_SET_OUTPUT_REPORT:
            Packet = Irp->UserBuffer;
            if (!Packet || !Packet->reportBuffer || Packet->reportBufferLen < 2)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            PawPad_SetRumble(Device, Packet->reportBuffer[0], Packet->reportBuffer[1]);
            Irp->IoStatus.Information = Packet->reportBufferLen;
            Status = STATUS_SUCCESS;
            break;

        case IOCTL_HID_GET_INPUT_REPORT:
            Packet = Irp->UserBuffer;
            if (!Packet || !Packet->reportBuffer || Packet->reportBufferLen < sizeof(PAWPAD_REPORT))
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            KeAcquireSpinLock(&Device->Lock, &OldIrql);
            RtlCopyMemory(Packet->reportBuffer, &Device->Report, sizeof(PAWPAD_REPORT));
            KeReleaseSpinLock(&Device->Lock, OldIrql);
            Irp->IoStatus.Information = sizeof(PAWPAD_REPORT);
            Status = STATUS_SUCCESS;
            break;

        case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
            RtlZeroMemory(&Descriptor, sizeof(Descriptor));
            Descriptor.bLength = sizeof(Descriptor);
            Descriptor.bDescriptorType = HID_HID_DESCRIPTOR_TYPE;
            Descriptor.bcdHID = 0x0110;
            Descriptor.bNumDescriptors = 1;
            Descriptor.DescriptorList[0].bReportType = HID_REPORT_DESCRIPTOR_TYPE;
            Descriptor.DescriptorList[0].wReportLength = sizeof(ReportDescriptor);
            Status = PawPad_Reply(Irp, &Descriptor, sizeof(Descriptor));
            break;

        case IOCTL_HID_GET_REPORT_DESCRIPTOR:
            Status = PawPad_Reply(Irp, ReportDescriptor, sizeof(ReportDescriptor));
            break;

        case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
            RtlZeroMemory(&Attributes, sizeof(Attributes));
            Attributes.Size = sizeof(Attributes);
            Attributes.VendorID = Device->Descriptor.idVendor;
            Attributes.ProductID = Device->Descriptor.idProduct;
            Attributes.VersionNumber = Device->Descriptor.bcdDevice;
            Status = PawPad_Reply(Irp, &Attributes, sizeof(Attributes));
            break;

        case IOCTL_HID_GET_STRING:
            Status = PawPad_GetString(Device, Irp);
            break;

        default:
            Status = STATUS_NOT_SUPPORTED;
            break;
    }

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* Starting and stopping, all at PASSIVE_LEVEL */

static NTSTATUS
NTAPI
PawPad_SignalCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context)
{
    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* Hands the IRP down and waits until it comes back. The caller completes it. */
static NTSTATUS
PawPad_ForwardAndWait(
    _In_ PDEVICE_OBJECT NextDevice,
    _In_ PIRP Irp)
{
    KEVENT Event;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, PawPad_SignalCompletion, &Event, TRUE, TRUE, TRUE);
    if (IoCallDriver(NextDevice, Irp) == STATUS_PENDING)
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    return Irp->IoStatus.Status;
}

static NTSTATUS
PawPad_CallUsb(
    _In_ PPAWPAD_DEVICE Device,
    _In_ PURB Urb)
{
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;
    KEVENT Event;
    PIRP Irp;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(IOCTL_INTERNAL_USB_SUBMIT_URB,
                                        Device->NextDevice,
                                        NULL, 0, NULL, 0,
                                        TRUE, &Event, &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    IoGetNextIrpStackLocation(Irp)->Parameters.Others.Argument1 = Urb;
    Status = IoCallDriver(Device->NextDevice, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }
    return Status;
}

static NTSTATUS
PawPad_GetDescriptor(
    _In_ PPAWPAD_DEVICE Device,
    _In_ UCHAR Type,
    _Out_ PVOID Buffer,
    _Inout_ PULONG Length)
{
    struct _URB_CONTROL_DESCRIPTOR_REQUEST Urb;
    NTSTATUS Status;

    RtlZeroMemory(&Urb, sizeof(Urb));
    UsbBuildGetDescriptorRequest((PURB)&Urb, sizeof(Urb), Type, 0, 0, Buffer, NULL, *Length, NULL);
    Status = PawPad_CallUsb(Device, (PURB)&Urb);
    *Length = Urb.TransferBufferLength;
    return Status;
}

static NTSTATUS
PawPad_Configure(
    _In_ PPAWPAD_DEVICE Device)
{
    PUSB_CONFIGURATION_DESCRIPTOR Configuration = NULL;
    USBD_INTERFACE_LIST_ENTRY Interfaces[PAWPAD_INTERFACES + 1];
    PUSBD_INTERFACE_INFORMATION Information;
    PUSB_INTERFACE_DESCRIPTOR Interface, Other;
    PUSB_DEVICE_DESCRIPTOR Descriptor;
    ULONG Length, Index, Number;
    NTSTATUS Status;
    PURB Urb;

    /* the USB stack wants buffers from pool, not from the stack */
    Length = sizeof(*Descriptor);
    Descriptor = ExAllocatePoolWithTag(NonPagedPool, Length, PAWPAD_TAG);
    if (!Descriptor)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = PawPad_GetDescriptor(Device, USB_DEVICE_DESCRIPTOR_TYPE, Descriptor, &Length);
    if (NT_SUCCESS(Status) && Length < sizeof(*Descriptor))
        Status = STATUS_DEVICE_DATA_ERROR;
    if (NT_SUCCESS(Status))
        Device->Descriptor = *Descriptor;
    ExFreePoolWithTag(Descriptor, PAWPAD_TAG);
    if (!NT_SUCCESS(Status))
        return Status;

    /* ask for the short part first, it tells how long the whole thing is */
    Length = sizeof(*Configuration);
    for (Index = 0; Index < 2; Index++)
    {
        Configuration = ExAllocatePoolWithTag(NonPagedPool, Length, PAWPAD_TAG);
        if (!Configuration)
            return STATUS_INSUFFICIENT_RESOURCES;
        Status = PawPad_GetDescriptor(Device, USB_CONFIGURATION_DESCRIPTOR_TYPE, Configuration, &Length);
        if (NT_SUCCESS(Status) &&
            (Length < sizeof(*Configuration) || Configuration->wTotalLength < sizeof(*Configuration)))
        {
            Status = STATUS_DEVICE_DATA_ERROR;
        }
        if (!NT_SUCCESS(Status))
            goto Cleanup;
        if (Index == 0)
        {
            Length = Configuration->wTotalLength;
            ExFreePoolWithTag(Configuration, PAWPAD_TAG);
        }
    }
    if (Length < Configuration->wTotalLength)
    {
        Status = STATUS_DEVICE_DATA_ERROR;
        goto Cleanup;
    }

    Device->IsGip = FALSE;
    Interface = USBD_ParseConfigurationDescriptorEx(Configuration, Configuration, -1, -1,
                                                    USB_DEVICE_CLASS_VENDOR_SPECIFIC,
                                                    XUSB_SUBCLASS, XUSB_PROTOCOL);
    if (!Interface)
    {
        Device->IsGip = TRUE;
        Interface = USBD_ParseConfigurationDescriptorEx(Configuration, Configuration, -1, -1,
                                                        USB_DEVICE_CLASS_VENDOR_SPECIFIC,
                                                        GIP_SUBCLASS, GIP_PROTOCOL);
    }
    if (!Interface)
    {
        DPRINT1("No controller interface on %04x:%04x\n", Device->Descriptor.idVendor, Device->Descriptor.idProduct);
        Status = STATUS_NOT_SUPPORTED;
        goto Cleanup;
    }

    /* the USB stack only switches a device on with all its parts named, headset plug and all */
    RtlZeroMemory(Interfaces, sizeof(Interfaces));
    for (Index = Number = 0; Index < 256 && Number < Configuration->bNumInterfaces && Number < PAWPAD_INTERFACES; Index++)
    {
        Other = (UCHAR)Index == Interface->bInterfaceNumber ? Interface :
                USBD_ParseConfigurationDescriptorEx(Configuration, Configuration, Index, 0, -1, -1, -1);
        if (Other)
            Interfaces[Number++].InterfaceDescriptor = Other;
    }
    Urb = USBD_CreateConfigurationRequestEx(Configuration, Interfaces);
    if (!Urb)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Cleanup;
    }
    Status = PawPad_CallUsb(Device, Urb);
    if (NT_SUCCESS(Status))
    {
        Device->Configured = TRUE;
        Device->InPipe = Device->OutPipe = NULL;
        Information = &Urb->UrbSelectConfiguration.Interface;
        while (Information->InterfaceNumber != Interface->bInterfaceNumber && --Number)
            Information = (PUSBD_INTERFACE_INFORMATION)((PUCHAR)Information + Information->Length);
        for (Index = 0; Index < Information->NumberOfPipes; Index++)
        {
            if (Information->Pipes[Index].PipeType != UsbdPipeTypeInterrupt)
                continue;
            if (USB_ENDPOINT_DIRECTION_IN(Information->Pipes[Index].EndpointAddress))
            {
                if (!Device->InPipe)
                    Device->InPipe = Information->Pipes[Index].PipeHandle;
            }
            else if (!Device->OutPipe)
            {
                Device->OutPipe = Information->Pipes[Index].PipeHandle;
            }
        }
        if (!Device->InPipe)
            Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    ExFreePool(Urb);

Cleanup:
    ExFreePoolWithTag(Configuration, PAWPAD_TAG);
    return Status;
}

static VOID
PawPad_TakePlayer(
    _In_ PPAWPAD_DEVICE Device)
{
    UCHAR Player;

    for (Player = 1; Player <= PAWPAD_PLAYERS; Player++)
    {
        if (!InterlockedBitTestAndSet((PLONG)&PlayersInUse, Player))
        {
            Device->Player = Player;
            break;
        }
    }
}

static NTSTATUS
PawPad_Start(
    _In_ PPAWPAD_DEVICE Device)
{
    NTSTATUS Status;

    Status = PawPad_Configure(Device);
    if (!NT_SUCCESS(Status))
        return Status;

    KeClearEvent(&Device->SendsDone);
    Device->SendCount = 1;
    Device->Stopped = FALSE;
    Device->Woken = FALSE;
    Device->RumbleBusy = Device->RumbleWaiting = FALSE;
    if (!Device->Player)
        PawPad_TakePlayer(Device);

    RtlZeroMemory(&Device->Report, sizeof(Device->Report));
    Device->Report.X = Device->Report.Rx = Device->Report.Z = 0x8000;
    Device->Report.Y = Device->Report.Ry = 0x7FFF;
    Device->Report.Player = Device->Player;

    /* so the lights show at once that it was found; an Xbox One pad is woken again when it reports in */
    PawPad_Wake(Device);
    return STATUS_SUCCESS;
}

static VOID
PawPad_AbortPipe(
    _In_ PPAWPAD_DEVICE Device,
    _In_opt_ USBD_PIPE_HANDLE Pipe)
{
    struct _URB_PIPE_REQUEST Urb;

    if (!Pipe)
        return;
    RtlZeroMemory(&Urb, sizeof(Urb));
    Urb.Hdr.Function = URB_FUNCTION_ABORT_PIPE;
    Urb.Hdr.Length = sizeof(Urb);
    Urb.PipeHandle = Pipe;
    PawPad_CallUsb(Device, (PURB)&Urb);
}

/* hidclass has already stopped reading */
static VOID
PawPad_Stop(
    _In_ PPAWPAD_DEVICE Device)
{
    struct _URB_SELECT_CONFIGURATION Urb;
    BOOLEAN WasStopped;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Device->Lock, &OldIrql);
    WasStopped = Device->Stopped;
    Device->Stopped = TRUE;
    KeReleaseSpinLock(&Device->Lock, OldIrql);

    if (!WasStopped)
    {
        PawPad_SendFinished(Device);
        PawPad_AbortPipe(Device, Device->OutPipe);
        KeWaitForSingleObject(&Device->SendsDone, Executive, KernelMode, FALSE, NULL);
    }

    if (Device->Configured)
    {
        Device->Configured = FALSE;
        Device->InPipe = Device->OutPipe = NULL;
        if (!Device->Gone)
        {
            RtlZeroMemory(&Urb, sizeof(Urb));
            UsbBuildSelectConfigurationRequest((PURB)&Urb, sizeof(Urb), NULL);
            PawPad_CallUsb(Device, (PURB)&Urb);
        }
    }
}

/*
 * Games tell Xbox controllers from others by "IG_" in the name of the HID device,
 * which hidclass makes from the name of the USB device: put it at the end of each.
 */
static NTSTATUS
PawPad_QueryId(
    _In_ PPAWPAD_DEVICE Device,
    _In_ PIRP Irp)
{
    static const WCHAR Tag[] = L"&IG_00";
    const ULONG TagChars = RTL_NUMBER_OF(Tag) - 1;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    BOOLEAN IsList = IoStack->Parameters.QueryId.IdType == BusQueryHardwareIDs;
    PWCHAR Old, New, From, To;
    ULONG Chars = 1, Length;
    NTSTATUS Status;

    Status = PawPad_ForwardAndWait(Device->NextDevice, Irp);
    Old = (PWCHAR)Irp->IoStatus.Information;
    if (NT_SUCCESS(Status) && Old)
    {
        for (From = Old; *From; From += Length + 1)
        {
            Length = (ULONG)wcslen(From);
            Chars += Length + TagChars + 1;
            if (!IsList)
                break;
        }

        New = ExAllocatePoolWithTag(PagedPool, Chars * sizeof(WCHAR), PAWPAD_TAG);
        if (New)
        {
            for (From = Old, To = New; *From; From += Length + 1)
            {
                Length = (ULONG)wcslen(From);
                RtlCopyMemory(To, From, Length * sizeof(WCHAR));
                RtlCopyMemory(To + Length, Tag, sizeof(Tag));
                To += Length + TagChars + 1;
                if (!IsList)
                    break;
            }
            *To = UNICODE_NULL;
            ExFreePool(Old);
            Irp->IoStatus.Information = (ULONG_PTR)New;
        }
    }

    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static NTSTATUS
NTAPI
PawPad_Pnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PPAWPAD_DEVICE Device = PawPad_GetDevice(DeviceObject);
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PDEVICE_CAPABILITIES Capabilities;
    NTSTATUS Status;

    switch (IoStack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            Status = PawPad_ForwardAndWait(Device->NextDevice, Irp);
            if (NT_SUCCESS(Status))
            {
                Status = PawPad_Start(Device);
                if (!NT_SUCCESS(Status))
                    DPRINT1("Could not start the controller: %x\n", Status);
            }
            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;

        case IRP_MN_SURPRISE_REMOVAL:
            Device->Gone = TRUE;
            break;

        case IRP_MN_STOP_DEVICE:
            PawPad_Stop(Device);
            break;

        case IRP_MN_REMOVE_DEVICE:
            PawPad_Stop(Device);
            if (Device->Player)
            {
                InterlockedBitTestAndReset((PLONG)&PlayersInUse, Device->Player);
                Device->Player = 0;
            }
            break;

        case IRP_MN_QUERY_ID:
            /* only for hidclass's own device, the USB one keeps its name */
            if (((PHID_DEVICE_EXTENSION)DeviceObject->DeviceExtension)->PhysicalDeviceObject == DeviceObject &&
                (IoStack->Parameters.QueryId.IdType == BusQueryDeviceID ||
                 IoStack->Parameters.QueryId.IdType == BusQueryHardwareIDs))
            {
                return PawPad_QueryId(Device, Irp);
            }
            break;

        case IRP_MN_QUERY_CAPABILITIES:
            Capabilities = IoStack->Parameters.DeviceCapabilities.Capabilities;
            Status = PawPad_ForwardAndWait(Device->NextDevice, Irp);
            if (NT_SUCCESS(Status) && Capabilities)
                Capabilities->SurpriseRemovalOK = TRUE;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Device->NextDevice, Irp);
}

static NTSTATUS
NTAPI
PawPad_Power(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(PawPad_GetDevice(DeviceObject)->NextDevice, Irp);
}

static NTSTATUS
NTAPI
PawPad_SystemControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(PawPad_GetDevice(DeviceObject)->NextDevice, Irp);
}

static NTSTATUS
NTAPI
PawPad_CreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp)
{
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS
NTAPI
PawPad_AddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT DeviceObject)
{
    PPAWPAD_DEVICE Device = PawPad_GetDevice(DeviceObject);

    RtlZeroMemory(Device, sizeof(*Device));
    Device->NextDevice = ((PHID_DEVICE_EXTENSION)DeviceObject->DeviceExtension)->NextDeviceObject;
    Device->Stopped = TRUE;
    KeInitializeSpinLock(&Device->Lock);
    KeInitializeEvent(&Device->SendsDone, NotificationEvent, FALSE);
    return STATUS_SUCCESS;
}

static VOID
NTAPI
PawPad_Unload(
    _In_ PDRIVER_OBJECT DriverObject)
{
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    HID_MINIDRIVER_REGISTRATION Registration;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = PawPad_CreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = PawPad_CreateClose;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = PawPad_InternalControl;
    DriverObject->MajorFunction[IRP_MJ_POWER] = PawPad_Power;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = PawPad_SystemControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = PawPad_Pnp;
    DriverObject->DriverExtension->AddDevice = PawPad_AddDevice;
    DriverObject->DriverUnload = PawPad_Unload;

    RtlZeroMemory(&Registration, sizeof(Registration));
    Registration.Revision = HID_REVISION;
    Registration.DriverObject = DriverObject;
    Registration.RegistryPath = RegistryPath;
    Registration.DeviceExtensionSize = sizeof(PAWPAD_DEVICE);
    return HidRegisterMinidriver(&Registration);
}
