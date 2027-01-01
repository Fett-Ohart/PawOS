/*
 * PROJECT:     PawOS camera driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     USB Video Class: from USB packets to pictures
 */

#include "pawcam.h"

#define NDEBUG
#include <debug.h>

/* Putting pictures together. All with StreamLock held. ***********************/

/* Every payload has a small header. Its first bit changes with each picture,
 * its second one is set in the last payload of a picture. Returns the flags. */
static
UCHAR
PayloadBegin(
    _In_ PCAMERA_EXTENSION Camera,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    UCHAR Flags, Fid;

    if (Length < 2 || Data[0] < 2 || Data[0] > Length)
        return 0;

    Flags = Data[1];
    Fid = Flags & UVC_HEADER_FID;

    /* The camera is at the next picture and the end of this one was missed */
    if (Camera->Filling && Camera->HasFid && Fid != Camera->Fid && Camera->Filling->Header.Size != 0)
        FrameEnd(Camera);

    if (!Camera->Filling)
    {
        if (Camera->HasFid && Fid == Camera->Fid && !Camera->IgnoreFid)
        {
            /* Left over from the picture that has ended. But a second end
             * without a change means that this camera never changes the bit. */
            if ((Flags & UVC_HEADER_EOF) && Data[0] < Length)
            {
                DPRINT1("pawcam: this camera doesn't mark new pictures\n");
                Camera->IgnoreFid = TRUE;
            }

            return 0;
        }

        FrameBegin(Camera);
    }

    Camera->Fid = Fid;
    Camera->HasFid = TRUE;

    if (Flags & UVC_HEADER_ERR)
        Camera->IsFrameBad = TRUE;

    FrameAppend(Camera, Data + Data[0], Length - Data[0]);
    return Flags;
}

static
VOID
DecodeIsochronous(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PCAMERA_URB Entry)
{
    struct _URB_ISOCH_TRANSFER *Urb = &Entry->Urb->UrbIsochronousTransfer;
    ULONG ix;

    for (ix = 0; ix < Urb->NumberOfPackets; ix++)
    {
        if (!USBD_SUCCESS(Urb->IsoPacket[ix].Status))
        {
            Camera->IsFrameBad = TRUE;
            continue;
        }

        if (PayloadBegin(Camera,
                         Entry->Buffer + Urb->IsoPacket[ix].Offset,
                         Urb->IsoPacket[ix].Length) & UVC_HEADER_EOF)
        {
            FrameEnd(Camera);
        }
    }
}

/* A payload can be longer than a request, and only its start has a header */
static
VOID
DecodeBulk(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PCAMERA_URB Entry)
{
    struct _URB_BULK_OR_INTERRUPT_TRANSFER *Urb = &Entry->Urb->UrbBulkOrInterruptTransfer;
    ULONG Length = Urb->TransferBufferLength;

    if (Camera->BulkBytes == 0)
        Camera->BulkFlags = Length ? PayloadBegin(Camera, Entry->Buffer, Length) : 0;
    else
        FrameAppend(Camera, Entry->Buffer, Length);

    Camera->BulkBytes += Length;

    if (Length < Camera->UrbSize || Camera->BulkBytes >= Camera->PayloadSize)
    {
        if (Camera->BulkFlags & UVC_HEADER_EOF)
            FrameEnd(Camera);

        Camera->BulkBytes = 0;
    }
}

/* Requests ******************************************************************/

static IO_COMPLETION_ROUTINE StreamUrbCompletion;

static
VOID
StreamSendUrb(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PCAMERA_URB Entry)
{
    PIO_STACK_LOCATION Stack;
    ULONG ix;

    if (Camera->IsBulk)
    {
        UsbBuildInterruptOrBulkTransferRequest(Entry->Urb,
                                               sizeof(struct _URB_BULK_OR_INTERRUPT_TRANSFER),
                                               Camera->Pipe,
                                               Entry->Buffer,
                                               NULL,
                                               Camera->UrbSize,
                                               USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK,
                                               NULL);
    }
    else
    {
        struct _URB_ISOCH_TRANSFER *Urb = &Entry->Urb->UrbIsochronousTransfer;

        RtlZeroMemory(Urb, GET_ISO_URB_SIZE(Camera->PacketsPerUrb));
        Urb->Hdr.Length = (USHORT)GET_ISO_URB_SIZE(Camera->PacketsPerUrb);
        Urb->Hdr.Function = URB_FUNCTION_ISOCH_TRANSFER;
        Urb->PipeHandle = Camera->Pipe;
        Urb->TransferFlags = USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK |
                             USBD_START_ISO_TRANSFER_ASAP;
        Urb->TransferBuffer = Entry->Buffer;
        Urb->TransferBufferLength = Camera->UrbSize;
        Urb->NumberOfPackets = Camera->PacketsPerUrb;

        for (ix = 0; ix < Camera->PacketsPerUrb; ix++)
            Urb->IsoPacket[ix].Offset = ix * Camera->PacketSize;
    }

    IoReuseIrp(Entry->Irp, STATUS_SUCCESS);
    Stack = IoGetNextIrpStackLocation(Entry->Irp);
    Stack->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    Stack->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_URB;
    Stack->Parameters.Others.Argument1 = Entry->Urb;
    IoSetCompletionRoutine(Entry->Irp, StreamUrbCompletion, Entry, TRUE, TRUE, TRUE);

    /* The completion routine deals with whatever comes back */
    IoCallDriver(Camera->Lower, Entry->Irp);
}

static
VOID
StreamUrbDone(
    _In_ PCAMERA_EXTENSION Camera)
{
    if (InterlockedDecrement(&Camera->UrbsOut) == 0)
        KeSetEvent(&Camera->UrbsDone, IO_NO_INCREMENT, FALSE);
}

static
NTSTATUS
NTAPI
StreamUrbCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context)
{
    PCAMERA_URB Entry = Context;
    PCAMERA_EXTENSION Camera = Entry->Camera;
    BOOLEAN SendAgain;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Camera->StreamLock, &OldIrql);

    if (Camera->IsStreaming)
    {
        if (NT_SUCCESS(Irp->IoStatus.Status))
        {
            Camera->ErrorsInRow = 0;

            if (Camera->IsBulk)
                DecodeBulk(Camera, Entry);
            else
                DecodeIsochronous(Camera, Entry);
        }
        else
        {
            Camera->IsFrameBad = TRUE;
            Camera->BulkBytes = 0;
            Camera->ErrorsInRow++;

            if (Camera->ErrorsInRow <= 3)
            {
                DPRINT1("pawcam: request failed, %lx, USB status %lx\n",
                        Irp->IoStatus.Status, Entry->Urb->UrbHeader.Status);
            }

            /* Unplugged, or broken for good. Readers get a timeout. */
            if (Irp->IoStatus.Status == STATUS_CANCELLED || Camera->ErrorsInRow > 4 * URB_COUNT)
                Camera->IsStreaming = FALSE;
        }
    }

    SendAgain = Camera->IsStreaming;
    KeReleaseSpinLock(&Camera->StreamLock, OldIrql);

    if (SendAgain)
        StreamSendUrb(Camera, Entry);
    else
        StreamUrbDone(Camera);

    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* What stream.c wants *******************************************************/

VOID
SourceFree(
    _In_ PCAMERA_EXTENSION Camera)
{
    ULONG ix;

    for (ix = 0; ix < URB_COUNT; ix++)
    {
        PCAMERA_URB Entry = &Camera->Urbs[ix];

        if (Entry->Irp)
            IoFreeIrp(Entry->Irp);
        if (Entry->Urb)
            ExFreePoolWithTag(Entry->Urb, PAWCAM_TAG);
        if (Entry->Buffer)
            ExFreePoolWithTag(Entry->Buffer, PAWCAM_TAG);
    }

    RtlZeroMemory(Camera->Urbs, sizeof(Camera->Urbs));
}

NTSTATUS
SourcePrepare(
    _In_ PCAMERA_EXTENSION Camera,
    _Inout_ PULONG Interval)
{
    ULONG UrbLength, ix;
    UVC_PROBE Probe;
    NTSTATUS Status;

    PAGED_CODE();

    Status = UvcNegotiate(Camera, Camera->Format, *Interval, &Probe);
    if (!NT_SUCCESS(Status))
        return Status;

    *Interval = Probe.dwFrameInterval;

    Camera->PayloadSize = Probe.dwMaxPayloadTransferSize;
    Status = UvcSelectStream(Camera, Camera->PayloadSize, &Camera->PacketSize, &Camera->PacketsPerUrb);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Camera->IsBulk)
    {
        if (Camera->PayloadSize == 0)
            Camera->PayloadSize = 0x10000;

        Camera->UrbSize = min(Camera->PayloadSize, 0x10000);
        UrbLength = sizeof(struct _URB_BULK_OR_INTERRUPT_TRANSFER);
    }
    else
    {
        Camera->UrbSize = Camera->PacketSize * Camera->PacketsPerUrb;
        UrbLength = GET_ISO_URB_SIZE(Camera->PacketsPerUrb);
    }

    for (ix = 0; ix < URB_COUNT; ix++)
    {
        PCAMERA_URB Entry = &Camera->Urbs[ix];

        Entry->Camera = Camera;
        Entry->Irp = IoAllocateIrp(Camera->Lower->StackSize, FALSE);
        Entry->Urb = ExAllocatePoolWithTag(NonPagedPool, UrbLength, PAWCAM_TAG);
        Entry->Buffer = ExAllocatePoolWithTag(NonPagedPool, Camera->UrbSize, PAWCAM_TAG);

        if (!Entry->Irp || !Entry->Urb || !Entry->Buffer)
        {
            UvcStopStream(Camera);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    return STATUS_SUCCESS;
}

NTSTATUS
SourceGo(
    _In_ PCAMERA_EXTENSION Camera)
{
    ULONG ix;

    Camera->HasFid = FALSE;
    Camera->IgnoreFid = FALSE;
    Camera->BulkBytes = 0;
    Camera->ErrorsInRow = 0;
    KeClearEvent(&Camera->UrbsDone);
    Camera->UrbsOut = URB_COUNT + 1;

    for (ix = 0; ix < URB_COUNT; ix++)
        StreamSendUrb(Camera, &Camera->Urbs[ix]);

    return STATUS_SUCCESS;
}

/* After SourcePrepare. IsStreaming is off, so no request is sent again. */
VOID
SourceStop(
    _In_ PCAMERA_EXTENSION Camera)
{
    ULONG ix;

    if (Camera->UrbsOut)
    {
        StreamUrbDone(Camera);

        for (ix = 0; ix < URB_COUNT; ix++)
            IoCancelIrp(Camera->Urbs[ix].Irp);

        KeWaitForSingleObject(&Camera->UrbsDone, Executive, KernelMode, FALSE, NULL);
    }

    UvcStopStream(Camera);
}
