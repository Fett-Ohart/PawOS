/*
 * PROJECT:     PawOS camera driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Pictures on their way to programs, and who may have them
 */

#include "pawcam.h"

#define NDEBUG
#include <debug.h>

/* Waiting for a picture */
#define FRAME_TIMEOUT_MS 1000

/* Putting pictures together. All with StreamLock held. ***********************/

VOID
FrameBegin(
    _In_ PCAMERA_EXTENSION Camera)
{
    PCAMERA_FRAME Best = NULL;
    ULONG ix;

    /* A free buffer, or the oldest picture that nobody fetched */
    for (ix = 0; ix < FRAME_COUNT; ix++)
    {
        PCAMERA_FRAME Frame = &Camera->Frames[ix];

        if (Frame->State == FrameFree)
        {
            Best = Frame;
            break;
        }

        if (Frame->State == FrameReady &&
            (!Best || (LONG)(Frame->Header.Sequence - Best->Header.Sequence) < 0))
        {
            Best = Frame;
        }
    }

    Camera->Sequence++;
    Camera->IsFrameBad = FALSE;
    Camera->Filling = Best;

    if (Best)
    {
        Best->State = FrameFilling;
        Best->Header.Size = 0;
        Best->Header.Sequence = Camera->Sequence;
        Best->Header.Time = KeQueryInterruptTime();
    }
}

VOID
FrameEnd(
    _In_ PCAMERA_EXTENSION Camera)
{
    PCAMERA_FRAME Frame = Camera->Filling;
    BOOLEAN IsGood;

    if (!Frame)
        return;

    Camera->Filling = NULL;
    IsGood = !Camera->IsFrameBad;

    /* Half a picture is worse than none */
    if (Camera->Format->Public.BitCount != 0)
        IsGood = IsGood && Frame->Header.Size == Camera->Format->Public.MaxFrameSize;
    else
        IsGood = IsGood && Frame->Header.Size > 4 && Frame->Data[0] == 0xFF && Frame->Data[1] == 0xD8;

    if (!IsGood)
    {
        DPRINT("pawcam: picture %lu lost, %lu bytes\n", Frame->Header.Sequence, Frame->Header.Size);
        Frame->State = FrameFree;
        return;
    }

    Frame->State = FrameReady;
    KeSetEvent(&Camera->FrameEvent, IO_VIDEO_INCREMENT, FALSE);
}

VOID
FrameAppend(
    _In_ PCAMERA_EXTENSION Camera,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PCAMERA_FRAME Frame = Camera->Filling;

    if (!Frame || Length == 0)
        return;

    if (Length > Camera->FrameSize - Frame->Header.Size)
    {
        Camera->IsFrameBad = TRUE;
        return;
    }

    RtlCopyMemory(Frame->Data + Frame->Header.Size, Data, Length);
    Frame->Header.Size += Length;
}

/* Starting and stopping *****************************************************/

static
VOID
StreamFree(
    _In_ PCAMERA_EXTENSION Camera)
{
    ULONG ix;

    SourceFree(Camera);

    for (ix = 0; ix < FRAME_COUNT; ix++)
    {
        if (Camera->Frames[ix].Data)
            ExFreePoolWithTag(Camera->Frames[ix].Data, PAWCAM_TAG);
    }

    RtlZeroMemory(Camera->Frames, sizeof(Camera->Frames));
}

static
NTSTATUS
StreamAllocate(
    _In_ PCAMERA_EXTENSION Camera)
{
    ULONG ix;

    for (ix = 0; ix < FRAME_COUNT; ix++)
    {
        Camera->Frames[ix].Data = ExAllocatePoolWithTag(NonPagedPool, Camera->FrameSize, PAWCAM_TAG);

        if (!Camera->Frames[ix].Data)
            return STATUS_INSUFFICIENT_RESOURCES;
    }

    return STATUS_SUCCESS;
}

static
ULONG
ChooseInterval(
    _In_ const PAWCAM_FORMAT *Format,
    _In_ ULONG Wanted)
{
    ULONG Best = Format->Interval[0], ix, Difference, BestDifference = MAXULONG;

    if (Wanted == 0)
        return Format->DefaultInterval;

    if (Format->IntervalCount == 0)
        return min(max(Wanted, Format->Interval[0]), Format->Interval[1]);

    for (ix = 0; ix < Format->IntervalCount; ix++)
    {
        Difference = Format->Interval[ix] > Wanted ? Format->Interval[ix] - Wanted
                                                   : Wanted - Format->Interval[ix];
        if (Difference < BestDifference)
        {
            Best = Format->Interval[ix];
            BestDifference = Difference;
        }
    }

    return Best;
}

/* With StreamMutex held */
static
VOID
StreamHalt(
    _In_ PCAMERA_EXTENSION Camera)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&Camera->StreamLock, &OldIrql);
    Camera->IsStreaming = FALSE;
    KeReleaseSpinLock(&Camera->StreamLock, OldIrql);

    SourceStop(Camera);
}

/* With StreamMutex held */
static
VOID
StreamTellWatcher(
    _In_ PCAMERA_EXTENSION Camera)
{
    if (++Camera->WatchChange == 0)
        Camera->WatchChange = 1;

    KeSetEvent(&Camera->WatchEvent, IO_NO_INCREMENT, FALSE);
}

/* With StreamMutex held */
static
VOID
StreamLeave(
    _In_ PCAMERA_EXTENSION Camera)
{
    if (Camera->IsStreaming)
    {
        StreamHalt(Camera);
        DPRINT1("pawcam: off after %lu pictures\n", Camera->Sequence);
    }

    Camera->IsAsking = FALSE;
    Camera->Owner = NULL;
    Camera->OwnerId = 0;
    KeSetEvent(&Camera->FrameEvent, IO_NO_INCREMENT, FALSE);
    StreamTellWatcher(Camera);
}

/* Room for one picture. Cameras are often wrong about the size of compressed ones. */
static
ULONG
StreamFrameSize(
    _In_ const PAWCAM_FORMAT *Format)
{
    if (Format->BitCount != 0)
        return Format->MaxFrameSize;

    return min(max(Format->MaxFrameSize, Format->Width * Format->Height * 2), 0x2000000);
}

/* Turns the camera on. With StreamMutex held. */
static
NTSTATUS
StreamBegin(
    _In_ PCAMERA_EXTENSION Camera,
    _Inout_ PPAWCAM_START Start)
{
    PCAMERA_FORMAT Format = &Camera->Formats[Start->Format];
    ULONG Interval = ChooseInterval(&Format->Public, Start->Interval);
    NTSTATUS Status;
    ULONG ix;

    PAGED_CODE();

    /* Readers of an earlier stream may still be copying from its last picture */
    for (ix = 0; ix < FRAME_COUNT; ix++)
    {
        if (Camera->Frames[ix].State == FrameReading)
            return STATUS_DEVICE_BUSY;
    }

    StreamFree(Camera);

    Camera->Format = Format;
    Status = SourcePrepare(Camera, &Interval);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("pawcam: the camera refused %lux%lu, %lx\n",
                Format->Public.Width, Format->Public.Height, Status);
        StreamFree(Camera);
        return Status;
    }

    Camera->FrameSize = StreamFrameSize(&Format->Public);

    Status = StreamAllocate(Camera);
    if (!NT_SUCCESS(Status))
    {
        SourceStop(Camera);
        StreamFree(Camera);
        return Status;
    }

    Camera->Filling = NULL;
    Camera->IsFrameBad = FALSE;
    Camera->Sequence = 0;
    KeClearEvent(&Camera->FrameEvent);
    Camera->IsStreaming = TRUE;

    Status = SourceGo(Camera);
    if (!NT_SUCCESS(Status))
    {
        StreamHalt(Camera);
        StreamFree(Camera);
        return Status;
    }

    Start->Interval = Interval;
    Start->MaxFrameSize = Camera->FrameSize;

    DPRINT1("pawcam: on, %lux%lu %.4s, %lu pictures a second\n",
            Format->Public.Width, Format->Public.Height, (PCSTR)&Format->Public.FourCC,
            Interval ? 10000000 / Interval : 0);
    return STATUS_SUCCESS;
}

NTSTATUS
StreamStart(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PFILE_OBJECT FileObject,
    _Inout_ PPAWCAM_START Start)
{
    NTSTATUS Status;

    PAGED_CODE();

    if (Start->Format >= Camera->FormatCount)
        return STATUS_INVALID_PARAMETER;

    KeWaitForSingleObject(&Camera->StreamMutex, Executive, KernelMode, FALSE, NULL);

    if (!Camera->IsStarted || Camera->IsGone)
    {
        Status = STATUS_DEVICE_NOT_CONNECTED;
        goto Exit;
    }

    if (Camera->Owner)
    {
        Status = (Camera->Owner == FileObject) ? STATUS_INVALID_DEVICE_STATE : STATUS_DEVICE_BUSY;
        goto Exit;
    }

    if (Camera->Watcher && Camera->Watcher != FileObject)
    {
        /* The program doesn't wait here, or its window would freeze while
         * the user reads the question: it just gets no pictures yet. */
        PCAMERA_FORMAT Format = &Camera->Formats[Start->Format];

        Camera->Wanted = *Start;
        Camera->IsAsking = TRUE;
        KeClearEvent(&Camera->FrameEvent);
        Start->Interval = ChooseInterval(&Format->Public, Start->Interval);
        Start->MaxFrameSize = StreamFrameSize(&Format->Public);
        Status = STATUS_SUCCESS;
    }
    else
    {
        Status = StreamBegin(Camera, Start);
    }

    if (NT_SUCCESS(Status))
    {
        Camera->Owner = FileObject;
        Camera->OwnerId = HandleToULong(PsGetCurrentProcessId());
        StreamTellWatcher(Camera);
    }

Exit:
    KeReleaseMutex(&Camera->StreamMutex, FALSE);

    /* The desktop remembers earlier answers: those come at once, and a
     * program that isn't allowed should hear it here. */
    if (NT_SUCCESS(Status) && Camera->IsAsking)
    {
        LARGE_INTEGER Timeout;

        Timeout.QuadPart = -500 * 10000LL;
        KeWaitForSingleObject(&Camera->FrameEvent, UserRequest, UserMode, FALSE, &Timeout);

        if (Camera->Owner != FileObject)
            Status = STATUS_ACCESS_DENIED;
    }

    return Status;
}

/* FileObject NULL: whoever has it */
VOID
StreamStop(
    _In_ PCAMERA_EXTENSION Camera,
    _In_opt_ PFILE_OBJECT FileObject)
{
    PAGED_CODE();

    KeWaitForSingleObject(&Camera->StreamMutex, Executive, KernelMode, FALSE, NULL);

    if (Camera->Owner && (!FileObject || Camera->Owner == FileObject))
        StreamLeave(Camera);

    KeReleaseMutex(&Camera->StreamMutex, FALSE);
}

NTSTATUS
StreamWatch(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PFILE_OBJECT FileObject,
    _Inout_ PPAWCAM_WATCH Watch)
{
    LARGE_INTEGER Timeout;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Seen = Watch->Change;

    PAGED_CODE();

    KeWaitForSingleObject(&Camera->StreamMutex, Executive, KernelMode, FALSE, NULL);

    if (Camera->Watcher && Camera->Watcher != FileObject)
        Status = STATUS_DEVICE_BUSY;
    else
        Camera->Watcher = FileObject;

    KeReleaseMutex(&Camera->StreamMutex, FALSE);

    if (!NT_SUCCESS(Status))
        return Status;

    Timeout.QuadPart = -60 * 10000000LL;

    while (Camera->WatchChange == Seen && !Camera->IsGone)
    {
        Status = KeWaitForSingleObject(&Camera->WatchEvent, UserRequest, UserMode, FALSE, &Timeout);
        if (Status == STATUS_TIMEOUT)
            break;
        if (Status != STATUS_SUCCESS)
            return Status;
    }

    if (Camera->IsGone)
        return STATUS_DEVICE_NOT_CONNECTED;

    KeWaitForSingleObject(&Camera->StreamMutex, Executive, KernelMode, FALSE, NULL);
    Watch->Change = Camera->WatchChange;
    Watch->ProcessId = Camera->OwnerId;
    Watch->State = !Camera->Owner ? PAWCAM_STATE_OFF
                                  : Camera->IsAsking ? PAWCAM_STATE_ASKING : PAWCAM_STATE_ON;
    Watch->Reserved = 0;
    KeReleaseMutex(&Camera->StreamMutex, FALSE);

    return STATUS_SUCCESS;
}

NTSTATUS
StreamAnswer(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PFILE_OBJECT FileObject,
    _In_ PPAWCAM_ANSWER Answer)
{
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    KeWaitForSingleObject(&Camera->StreamMutex, Executive, KernelMode, FALSE, NULL);

    if (Camera->Watcher != FileObject)
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else if (!Camera->Owner || Camera->OwnerId != Answer->ProcessId)
    {
        /* Gone by now, or somebody else's turn */
        Status = STATUS_NOT_FOUND;
    }
    else if (!Answer->IsAllowed)
    {
        StreamLeave(Camera);
    }
    else if (Camera->IsAsking)
    {
        Camera->IsAsking = FALSE;
        Status = StreamBegin(Camera, &Camera->Wanted);
        if (NT_SUCCESS(Status))
        {
            KeSetEvent(&Camera->FrameEvent, IO_NO_INCREMENT, FALSE);
            StreamTellWatcher(Camera);
        }
        else
        {
            StreamLeave(Camera);
        }
    }

    KeReleaseMutex(&Camera->StreamMutex, FALSE);
    return Status;
}

VOID
StreamForgetWatcher(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PFILE_OBJECT FileObject)
{
    PAGED_CODE();

    KeWaitForSingleObject(&Camera->StreamMutex, Executive, KernelMode, FALSE, NULL);

    if (Camera->Watcher == FileObject)
    {
        Camera->Watcher = NULL;

        /* Nobody is left to ask */
        if (Camera->Owner && Camera->IsAsking)
        {
            Camera->IsAsking = FALSE;
            if (!Camera->IsStarted || Camera->IsGone ||
                !NT_SUCCESS(StreamBegin(Camera, &Camera->Wanted)))
            {
                StreamLeave(Camera);
            }
        }
    }

    KeReleaseMutex(&Camera->StreamMutex, FALSE);
}

NTSTATUS
StreamRead(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PFILE_OBJECT FileObject,
    _Out_writes_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length,
    _Out_ PULONG_PTR Written)
{
    LARGE_INTEGER Timeout;
    PCAMERA_FRAME Frame;
    NTSTATUS Status;
    KIRQL OldIrql;
    ULONG ix;

    PAGED_CODE();

    *Written = 0;

    if (Length < sizeof(PAWCAM_FRAME))
        return STATUS_BUFFER_TOO_SMALL;

    Timeout.QuadPart = KeQueryInterruptTime() + FRAME_TIMEOUT_MS * 10000LL;

    for (;;)
    {
        LARGE_INTEGER Left;

        if (Camera->IsGone)
            return STATUS_DEVICE_NOT_CONNECTED;

        if (Camera->Owner != FileObject)
            return STATUS_INVALID_DEVICE_STATE;

        Frame = NULL;
        KeAcquireSpinLock(&Camera->StreamLock, &OldIrql);

        for (ix = 0; ix < FRAME_COUNT; ix++)
        {
            if (Camera->IsStreaming && Camera->Frames[ix].State == FrameReady &&
                (!Frame || (LONG)(Camera->Frames[ix].Header.Sequence - Frame->Header.Sequence) < 0))
            {
                Frame = &Camera->Frames[ix];
            }
        }

        if (Frame)
            Frame->State = FrameReading;

        KeReleaseSpinLock(&Camera->StreamLock, OldIrql);

        if (Frame)
            break;

        Left.QuadPart = (LONGLONG)KeQueryInterruptTime() - Timeout.QuadPart;
        if (Left.QuadPart >= 0)
            return STATUS_IO_TIMEOUT;

        /* UserMode: a program that is closed doesn't have to wait */
        Status = KeWaitForSingleObject(&Camera->FrameEvent, UserRequest, UserMode, FALSE, &Left);
        if (Status != STATUS_SUCCESS && Status != STATUS_TIMEOUT)
            return Status;
    }

    if (Frame->Header.Size > Length - sizeof(PAWCAM_FRAME))
    {
        Status = STATUS_BUFFER_TOO_SMALL;
    }
    else
    {
        RtlCopyMemory(Buffer, &Frame->Header, sizeof(PAWCAM_FRAME));
        RtlCopyMemory(Buffer + sizeof(PAWCAM_FRAME), Frame->Data, Frame->Header.Size);
        *Written = sizeof(PAWCAM_FRAME) + Frame->Header.Size;
        Status = STATUS_SUCCESS;
    }

    KeAcquireSpinLock(&Camera->StreamLock, &OldIrql);
    Frame->State = FrameFree;
    KeReleaseSpinLock(&Camera->StreamLock, OldIrql);

    return Status;
}

VOID
StreamCleanup(
    _In_ PCAMERA_EXTENSION Camera)
{
    StreamStop(Camera, NULL);
    StreamFree(Camera);
}
