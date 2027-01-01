/*
 * PROJECT:     PawOS
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     HID over I2C: the touchpad of a modern laptop
 *
 * Written after Microsoft's published "HID over I2C protocol" 1.0 and its precision
 * touchpad guide. Its interrupt goes through a GPIO controller PawOS has no driver for.
 * On AMD's the level of that line can be read, so the device is asked when it calls.
 * Elsewhere it is asked for news all the time.
 *
 * Touchpads are switched to full reports, and touchpad.c makes a mouse out of them.
 * Any other device (touch screen, keyboard) passes through as it is.
 */

#include <ntifs.h>
#include <hidport.h>
#include <stdio.h>
#include "../pawi2c.h"
#include "touchpad.h"
#define NDEBUG
#include <debug.h>

#define TAG_I2CHID          'HcIP'

#define OPCODE_RESET        1
#define OPCODE_GET_REPORT   2
#define OPCODE_SET_REPORT   3
#define OPCODE_SET_POWER    8
#define REPORT_FEATURE      3

#define INPUT_MODE_TOUCHPAD 3
#define VENDOR_ELAN         0x04F3

#define MAX_DESCRIPTOR      4096
#define MAX_REPORT          1024
#define QUEUE_SIZE          32

#include <pshpack1.h>
typedef struct _I2C_HID_DESCRIPTOR
{
    USHORT Length;
    USHORT Version;
    USHORT ReportDescriptorLength;
    USHORT ReportDescriptorRegister;
    USHORT InputRegister;
    USHORT MaxInputLength;
    USHORT OutputRegister;
    USHORT MaxOutputLength;
    USHORT CommandRegister;
    USHORT DataRegister;
    USHORT VendorId;
    USHORT ProductId;
    USHORT VersionId;
    ULONG  Reserved;
} I2C_HID_DESCRIPTOR;
#include <poppack.h>

/* The mouse touchpad.c speaks through: three buttons, 16 bit movement, a wheel */
static const UCHAR MouseDescriptor[] =
{
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x05, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x02, 0x81, 0x06,
    0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06,
    0xC0, 0xC0
};

#define MOUSE_REPORT_SIZE 6

typedef struct _QUEUED_REPORT
{
    ULONG Length;
    UCHAR Data[MAX_REPORT];
} QUEUED_REPORT;

typedef struct _I2CHID_EXTENSION
{
    PDEVICE_OBJECT      Controller;     /* top of its stack, referenced */
    PAWACPI_I2C_CONNECTION Connection;
    I2C_HID_DESCRIPTOR  Hid;
    PUCHAR              ReportDescriptor;
    ULONG               MaxInput;
    PUCHAR              Input;
    PULONG              Line;           /* register with the level of its line, or NULL */
    ULONG               Logged;
    ULONG               NextCount;

    BOOLEAN             Synthetic;      /* a made-up mouse stands in for the device */
    PAD_STATE           Pad;

    PKTHREAD            Thread;
    KEVENT              Stop;

    KSPIN_LOCK          Lock;           /* the queues */
    LIST_ENTRY          Readers;        /* waiting read IRPs */
    IO_CSQ              Csq;
    ULONG               First, Count;
    QUEUED_REPORT      *Queue;
} I2CHID_EXTENSION, *PI2CHID_EXTENSION;

static PI2CHID_EXTENSION GetExtension(PDEVICE_OBJECT DeviceObject)
{
    return ((PHID_DEVICE_EXTENSION)DeviceObject->DeviceExtension)->MiniDeviceExtension;
}

static PDEVICE_OBJECT GetLower(PDEVICE_OBJECT DeviceObject)
{
    return ((PHID_DEVICE_EXTENSION)DeviceObject->DeviceExtension)->NextDeviceObject;
}

static VOID Sleep(ULONG Milliseconds)
{
    LARGE_INTEGER Delay;

    Delay.QuadPart = -10000LL * Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
}

/* ---- The bus ---- */

static NTSTATUS CallDriver(PDEVICE_OBJECT Target, ULONG Code, PVOID Input, PVOID Output, ULONG OutputLength)
{
    IO_STATUS_BLOCK IoStatus;
    KEVENT Event;
    NTSTATUS Status;
    PIRP Irp;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(Code, Target, Input, 0, Output, OutputLength, TRUE, &Event, &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = IoCallDriver(Target, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }
    return Status;
}

static NTSTATUS Transfer(PI2CHID_EXTENSION Ext, PUCHAR Write, ULONG WriteLength,
                         PUCHAR Read, ULONG ReadLength, ULONG Flags)
{
    PAWI2C_TRANSFER Request;

    Request.Flags = Flags;
    Request.Speed = Ext->Connection.Speed;
    Request.Address = Ext->Connection.Address;
    Request.TenBit = Ext->Connection.TenBit;
    Request.WriteLength = WriteLength;
    Request.WriteBuffer = Write;
    Request.ReadLength = ReadLength;
    Request.ReadBuffer = Read;
    return CallDriver(Ext->Controller, IOCTL_PAWI2C_TRANSFER, &Request, NULL, 0);
}

static NTSTATUS ReadRegister(PI2CHID_EXTENSION Ext, USHORT Register, PVOID Buffer, ULONG Length)
{
    UCHAR Write[2] = { (UCHAR)Register, (UCHAR)(Register >> 8) };

    return Transfer(Ext, Write, sizeof(Write), Buffer, Length, PAWI2C_RELAXED);
}

/* The command register, then the command. Reports above 14 need a third byte */
static ULONG BuildCommand(PI2CHID_EXTENSION Ext, PUCHAR Buffer, UCHAR Opcode, UCHAR Type, UCHAR Id)
{
    ULONG Length = 0;

    Buffer[Length++] = (UCHAR)Ext->Hid.CommandRegister;
    Buffer[Length++] = (UCHAR)(Ext->Hid.CommandRegister >> 8);
    Buffer[Length++] = (UCHAR)(Type << 4 | min(Id, 0x0F));
    Buffer[Length++] = Opcode;
    if (Id >= 0x0F)
        Buffer[Length++] = Id;
    return Length;
}

static NTSTATUS SimpleCommand(PI2CHID_EXTENSION Ext, UCHAR Opcode, UCHAR Value)
{
    UCHAR Buffer[5];
    ULONG Length = BuildCommand(Ext, Buffer, Opcode, 0, Value);

    return Transfer(Ext, Buffer, Length, NULL, 0, PAWI2C_RELAXED);
}

static NTSTATUS GetFeature(PI2CHID_EXTENSION Ext, UCHAR Id, PUCHAR Data, ULONG Length)
{
    UCHAR Command[7];
    ULONG Size = BuildCommand(Ext, Command, OPCODE_GET_REPORT, REPORT_FEATURE, Id);

    Command[Size++] = (UCHAR)Ext->Hid.DataRegister;
    Command[Size++] = (UCHAR)(Ext->Hid.DataRegister >> 8);
    return Transfer(Ext, Command, Size, Data, Length, PAWI2C_RELAXED);
}

/* Data is the report without its number */
static NTSTATUS SetFeature(PI2CHID_EXTENSION Ext, UCHAR Id, const UCHAR *Data, ULONG Length)
{
    UCHAR Command[48];
    ULONG Total = Length + 2 + (Id ? 1 : 0);
    ULONG Size;

    if (Length > 32)
        return STATUS_INVALID_PARAMETER;

    Size = BuildCommand(Ext, Command, OPCODE_SET_REPORT, REPORT_FEATURE, Id);
    Command[Size++] = (UCHAR)Ext->Hid.DataRegister;
    Command[Size++] = (UCHAR)(Ext->Hid.DataRegister >> 8);
    Command[Size++] = (UCHAR)Total;
    Command[Size++] = (UCHAR)(Total >> 8);
    if (Id)
        Command[Size++] = Id;
    RtlCopyMemory(Command + Size, Data, Length);
    return Transfer(Ext, Command, Size + Length, NULL, 0, PAWI2C_RELAXED);
}

/* ---- Reports on their way up ---- */

static VOID NTAPI CsqInsert(PIO_CSQ Csq, PIRP Irp)
{
    PI2CHID_EXTENSION Ext = CONTAINING_RECORD(Csq, I2CHID_EXTENSION, Csq);

    InsertTailList(&Ext->Readers, &Irp->Tail.Overlay.ListEntry);
}

static VOID NTAPI CsqRemove(PIO_CSQ Csq, PIRP Irp)
{
    UNREFERENCED_PARAMETER(Csq);
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
}

static PIRP NTAPI CsqPeek(PIO_CSQ Csq, PIRP Irp, PVOID Context)
{
    PI2CHID_EXTENSION Ext = CONTAINING_RECORD(Csq, I2CHID_EXTENSION, Csq);
    PLIST_ENTRY Next = Irp ? Irp->Tail.Overlay.ListEntry.Flink : Ext->Readers.Flink;

    UNREFERENCED_PARAMETER(Context);
    return Next == &Ext->Readers ? NULL : CONTAINING_RECORD(Next, IRP, Tail.Overlay.ListEntry);
}

static VOID NTAPI CsqLock(PIO_CSQ Csq, PKIRQL Irql)
{
    KeAcquireSpinLock(&CONTAINING_RECORD(Csq, I2CHID_EXTENSION, Csq)->Lock, Irql);
}

static VOID NTAPI CsqUnlock(PIO_CSQ Csq, KIRQL Irql)
{
    KeReleaseSpinLock(&CONTAINING_RECORD(Csq, I2CHID_EXTENSION, Csq)->Lock, Irql);
}

static VOID CompleteReader(PIRP Irp, NTSTATUS Status, ULONG Length)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Length;
    IoCompleteRequest(Irp, NT_SUCCESS(Status) ? IO_MOUSE_INCREMENT : IO_NO_INCREMENT);
}

static VOID NTAPI CsqCancelled(PIO_CSQ Csq, PIRP Irp)
{
    UNREFERENCED_PARAMETER(Csq);
    CompleteReader(Irp, STATUS_CANCELLED, 0);
}

/* Brings waiting readers and waiting reports together */
static VOID Deliver(PI2CHID_EXTENSION Ext)
{
    QUEUED_REPORT *Report;
    ULONG Length, Size;
    KIRQL OldIrql;
    PIRP Irp;

    for (;;)
    {
        KeAcquireSpinLock(&Ext->Lock, &OldIrql);
        Size = Ext->Count;
        KeReleaseSpinLock(&Ext->Lock, OldIrql);
        if (!Size)
            return;

        Irp = IoCsqRemoveNextIrp(&Ext->Csq, NULL);
        if (!Irp)
            return;

        KeAcquireSpinLock(&Ext->Lock, &OldIrql);
        if (!Ext->Count)
        {
            /* Somebody else was faster, the reader goes on waiting */
            KeReleaseSpinLock(&Ext->Lock, OldIrql);
            IoCsqInsertIrp(&Ext->Csq, Irp, NULL);
            continue;
        }

        Report = &Ext->Queue[Ext->First];
        Size = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength;
        Length = min(Report->Length, Size);
        RtlCopyMemory(Irp->UserBuffer, Report->Data, Length);
        Ext->First = (Ext->First + 1) % QUEUE_SIZE;
        Ext->Count--;
        KeReleaseSpinLock(&Ext->Lock, OldIrql);

        CompleteReader(Irp, STATUS_SUCCESS, Length);
    }
}

static VOID Enqueue(PI2CHID_EXTENSION Ext, const UCHAR *Data, ULONG Length)
{
    QUEUED_REPORT *Report;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Ext->Lock, &OldIrql);
    if (Ext->Count == QUEUE_SIZE)
    {
        /* Nobody listens: forget the oldest */
        Ext->First = (Ext->First + 1) % QUEUE_SIZE;
        Ext->Count--;
    }
    Report = &Ext->Queue[(Ext->First + Ext->Count++) % QUEUE_SIZE];
    Report->Length = min(Length, MAX_REPORT);
    RtlCopyMemory(Report->Data, Data, Report->Length);
    KeReleaseSpinLock(&Ext->Lock, OldIrql);

    Deliver(Ext);
}

static VOID MouseSink(PVOID Context, const PAD_MOUSE *Mouse)
{
    LONG X = max(min(Mouse->X, 32767), -32767), Y = max(min(Mouse->Y, 32767), -32767);
    UCHAR Report[MOUSE_REPORT_SIZE];

    Report[0] = Mouse->Buttons;
    Report[1] = (UCHAR)X;
    Report[2] = (UCHAR)(X >> 8);
    Report[3] = (UCHAR)Y;
    Report[4] = (UCHAR)(Y >> 8);
    Report[5] = (UCHAR)max(min(Mouse->Wheel, 127), -127);
    Enqueue(Context, Report, sizeof(Report));
}

/* ---- Asking the device for news ---- */

static ULONGLONG NowMs(VOID)
{
    return KeQueryInterruptTime() / 10000;
}

/* Does the device say it has news? */
static BOOLEAN Calls(PI2CHID_EXTENSION Ext)
{
    BOOLEAN High = (READ_REGISTER_ULONG(Ext->Line) & Ext->Connection.LineMask) != 0;

    return High != Ext->Connection.LineLow;
}

static VOID ForgetLine(PI2CHID_EXTENSION Ext, PCSTR Why)
{
    DPRINT1("i2chid: %s, asking without the line from now on\n", Why);
    MmUnmapIoSpace(Ext->Line, sizeof(ULONG));
    Ext->Line = NULL;
}

/*
 * What a touchpad really says can only be seen on a real one, so leave a sample in the log.
 * Never of another device: a keyboard's would be what somebody types */
static VOID LogReport(PI2CHID_EXTENSION Ext, ULONG Length)
{
    CHAR Text[3 * 24 + 1];
    ULONG Index;

    if (Ext->Logged < 24)
    {
        Ext->Logged++;
        Text[0] = 0;
        for (Index = 0; Index < min(Length, 24); Index++)
            sprintf(Text + 3 * Index, "%02x ", Ext->Input[Index]);
        DPRINT1("i2chid: says %s\n", Text);
    }
    else if (Ext->Pad.Reports >= Ext->NextCount)
    {
        Ext->NextCount = Ext->Pad.Reports * 4;
        DPRINT1("i2chid: %lu reports, %lu broken, %lu without a number of fingers, %lu moments unfinished\n",
                Ext->Pad.Reports, Ext->Pad.Broken, Ext->Pad.Headless, Ext->Pad.Unfinished);
    }
}

/*
 * There is no driver for interrupts from GPIO pins yet, so somebody has to look.
 * Elan's touchpads lose reports and mix them up when they are read while they have
 * nothing to say. So where the level of their line can be seen, look at that first.
 */
static KSTART_ROUTINE PollThread;
static VOID NTAPI PollThread(PVOID Context)
{
    PI2CHID_EXTENSION Ext = Context;
    ULONGLONG LastNews = 0, LastLook = 0, Now;
    ULONG Failures = 0, Length, Round, Unannounced = 0, Empty = 0;
    LARGE_INTEGER Delay;
    BOOLEAN Awake, Called, FineClock = FALSE;
    NTSTATUS Status;

    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);

    for (;;)
    {
        Now = NowMs();
        Awake = LastNews && Now - LastNews < 1000;

        /* The usual clock only ticks every 16 ms, twice as slow as touchpads talk */
        if (Awake != FineClock)
        {
            ExSetTimerResolution(20000, Awake);
            FineClock = Awake;
        }

        /* Fast while a finger is on the pad, otherwise a look every now and then */
        Delay.QuadPart = Failures > 20 ? -10000000LL : !Awake ? -200000LL : Ext->Line ? -40000LL : -80000LL;
        if (KeWaitForSingleObject(&Ext->Stop, Executive, KernelMode, FALSE, &Delay) != STATUS_TIMEOUT)
            break;

        for (Round = 0; Round < 8; Round++)
        {
            Called = Ext->Line && Calls(Ext);
            if (Ext->Line && !Called)
            {
                /* Is the line dead? Look without being called once a second, and only while nobody touches the pad */
                if (Round || (!Unannounced && (Awake || NowMs() - LastLook < 1000)))
                    break;
            }

            LastLook = NowMs();
            Status = Transfer(Ext, NULL, 0, Ext->Input, Ext->MaxInput, Awake ? 0 : PAWI2C_RELAXED);
            if (!NT_SUCCESS(Status))
            {
                if (++Failures == 20)
                    DPRINT1("i2chid: the touchpad stopped answering (0x%08lx), asking once a second now\n", Status);
                break;
            }
            Failures = 0;

            /* Length 0 or nonsense: nothing new */
            Length = Ext->Input[0] | Ext->Input[1] << 8;
            if (Length <= 2 || Length > Ext->MaxInput)
            {
                Unannounced = 0;
                if (Called && ++Empty == 100)
                    ForgetLine(Ext, "the touchpad calls without end");
                break;
            }

            Empty = 0;
            if (Ext->Line)
            {
                Unannounced = Called ? 0 : Unannounced + 1;
                if (Unannounced == 5)
                    ForgetLine(Ext, "the touchpad has news but doesn't call");
            }

            Now = LastNews = NowMs();
            Awake = TRUE;
            if (Ext->Synthetic)
            {
                LogReport(Ext, Length);
                PadReport(&Ext->Pad, Ext->Input + 2, Length - 2, Now);
            }
            else
                Enqueue(Ext, Ext->Input + 2, Length - 2);
        }

        if (Ext->Synthetic)
            PadTick(&Ext->Pad, NowMs());
    }

    if (FineClock)
        ExSetTimerResolution(0, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- Starting and stopping ---- */

static VOID SwitchToTouchpad(PI2CHID_EXTENSION Ext)
{
    static const struct { USHORT Page, Usage; UCHAR Value; } Wishes[] =
    {
        { 0x0D, 0x57, 1 },                          /* report touches */
        { 0x0D, 0x58, 1 },                          /* report the button */
        { 0x0D, 0x52, INPUT_MODE_TOUCHPAD },
    };
    const PAD_FIELD *Field;
    UCHAR Data[32], Report;
    PUCHAR Blob;
    ULONG Index, Bytes, Bit;
    NTSTATUS Status = STATUS_NOT_FOUND;

    /* Some touchpads only wake up fully once somebody has read their certificate */
    Field = PadFind(&Ext->Pad.Layout, 'F', 0, 0xFF00, 0xC5);
    if (Field)
    {
        Bytes = Ext->Pad.Layout.FeatureBits[Field->Report] / 8 + 3;
        Blob = ExAllocatePoolWithTag(NonPagedPool, Bytes, TAG_I2CHID);
        if (Blob)
        {
            GetFeature(Ext, Field->Report, Blob, Bytes);
            ExFreePoolWithTag(Blob, TAG_I2CHID);
        }
    }

    for (Index = 0; Index < RTL_NUMBER_OF(Wishes); Index++)
    {
        Field = PadFind(&Ext->Pad.Layout, 'F', 0, Wishes[Index].Page, Wishes[Index].Usage);
        if (!Field)
            continue;

        /* One report can carry several wishes */
        Report = Field->Report;
        Bytes = (Ext->Pad.Layout.FeatureBits[Report] + 7) / 8;
        if (Bytes > sizeof(Data))
            continue;

        RtlZeroMemory(Data, sizeof(Data));
        for (Bit = 0; Bit < RTL_NUMBER_OF(Wishes); Bit++)
        {
            Field = PadFind(&Ext->Pad.Layout, 'F', 0, Wishes[Bit].Page, Wishes[Bit].Usage);
            if (Field && Field->Report == Report && Field->Offset / 8u < sizeof(Data))
                Data[Field->Offset / 8] |= Wishes[Bit].Value << (Field->Offset % 8);
        }
        Status = SetFeature(Ext, Report, Data, Bytes);
    }

    DPRINT1("i2chid: touchpad, %ld by %ld mm, full reports: 0x%08lx\n",
            Ext->Pad.Width / 100, Ext->Pad.Height / 100, Status);
}

static NTSTATUS BringUp(PI2CHID_EXTENSION Ext)
{
    ULONG Try;
    NTSTATUS Status = STATUS_SUCCESS;

    /* A sleeping chip misses the first call */
    for (Try = 0; Try < 5; Try++)
    {
        Status = ReadRegister(Ext, Ext->Connection.HidDescriptor, &Ext->Hid, sizeof(Ext->Hid));
        if (NT_SUCCESS(Status))
            break;
        Sleep(20);
    }
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("i2chid: nobody answers at address 0x%x (0x%08lx)\n", Ext->Connection.Address, Status);
        return Status;
    }

    if (Ext->Hid.Length < 26 || Ext->Hid.Length > 64 || Ext->Hid.Version != 0x0100 ||
        !Ext->Hid.ReportDescriptorLength || Ext->Hid.ReportDescriptorLength > MAX_DESCRIPTOR ||
        Ext->Hid.MaxInputLength < 3)
    {
        DPRINT1("i2chid: strange HID descriptor, length %u version 0x%x\n", Ext->Hid.Length, Ext->Hid.Version);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    SimpleCommand(Ext, OPCODE_SET_POWER, 0);
    Sleep(60);
    Status = SimpleCommand(Ext, OPCODE_RESET, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The device says "done" with an empty report. Polling, that looks like no news, so give it time */
    Sleep(150);

    Ext->MaxInput = min(Ext->Hid.MaxInputLength, MAX_REPORT);
    Ext->Input = ExAllocatePoolWithTag(NonPagedPool, Ext->MaxInput, TAG_I2CHID);
    Ext->ReportDescriptor = ExAllocatePoolWithTag(NonPagedPool, Ext->Hid.ReportDescriptorLength, TAG_I2CHID);
    Ext->Queue = ExAllocatePoolWithTag(NonPagedPool, QUEUE_SIZE * sizeof(*Ext->Queue), TAG_I2CHID);
    if (!Ext->Input || !Ext->ReportDescriptor || !Ext->Queue)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* Take the "done" off the line */
    Transfer(Ext, NULL, 0, Ext->Input, Ext->MaxInput, PAWI2C_RELAXED);

    /* Elan's chips don't like being woken twice */
    if (Ext->Hid.VendorId != VENDOR_ELAN)
        SimpleCommand(Ext, OPCODE_SET_POWER, 0);

    Status = ReadRegister(Ext, Ext->Hid.ReportDescriptorRegister,
                          Ext->ReportDescriptor, Ext->Hid.ReportDescriptorLength);
    if (!NT_SUCCESS(Status))
        return Status;

    Ext->Synthetic = PadParse(&Ext->Pad.Layout, Ext->ReportDescriptor, Ext->Hid.ReportDescriptorLength) &&
                     PadInitialize(&Ext->Pad, MouseSink, Ext);
    DPRINT1("i2chid: %04x:%04x at 0x%x, %s\n", Ext->Hid.VendorId, Ext->Hid.ProductId, Ext->Connection.Address,
            Ext->Pad.IsPad ? "a precision touchpad" : Ext->Synthetic ? "a mouse" : "something else, passed on as it is");
    if (Ext->Pad.IsPad)
        SwitchToTouchpad(Ext);
    return STATUS_SUCCESS;
}

static VOID TearDown(PI2CHID_EXTENSION Ext)
{
    PIRP Irp;

    if (Ext->Thread)
    {
        KeSetEvent(&Ext->Stop, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Ext->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Ext->Thread);
        Ext->Thread = NULL;
    }

    while (Ext->Csq.CsqInsertIrp && (Irp = IoCsqRemoveNextIrp(&Ext->Csq, NULL)) != NULL)
        CompleteReader(Irp, STATUS_DEVICE_NOT_CONNECTED, 0);

    if (Ext->Line)
        MmUnmapIoSpace(Ext->Line, sizeof(ULONG));
    Ext->Line = NULL;
    if (Ext->Controller)
        ObDereferenceObject(Ext->Controller);
    if (Ext->ReportDescriptor)
        ExFreePoolWithTag(Ext->ReportDescriptor, TAG_I2CHID);
    if (Ext->Input)
        ExFreePoolWithTag(Ext->Input, TAG_I2CHID);
    Ext->Controller = NULL;
    Ext->ReportDescriptor = Ext->Input = NULL;

    /* Deliver may still look at the count */
    Ext->Count = 0;
    if (Ext->Queue)
        ExFreePoolWithTag(Ext->Queue, TAG_I2CHID);
    Ext->Queue = NULL;
}

static VOID NTAPI PowerDone(PDEVICE_OBJECT DeviceObject, UCHAR MinorFunction, POWER_STATE PowerState,
                            PVOID Context, PIO_STATUS_BLOCK IoStatus)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(MinorFunction);
    UNREFERENCED_PARAMETER(PowerState);
    UNREFERENCED_PARAMETER(IoStatus);

    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
}

/* Lets ACPI switch the touchpad on, some laptops start with it off */
static VOID SwitchOn(PDEVICE_OBJECT DeviceObject)
{
    LARGE_INTEGER Limit;
    POWER_STATE State;
    PKEVENT Event;
    NTSTATUS Status;

    Event = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Event), TAG_I2CHID);
    if (!Event)
        return;
    KeInitializeEvent(Event, NotificationEvent, FALSE);
    State.DeviceState = PowerDeviceD0;
    Status = PoRequestPowerIrp(DeviceObject, IRP_MN_SET_POWER, State, PowerDone, Event, NULL);
    if (Status == STATUS_PENDING)
    {
        Limit.QuadPart = -5 * 10000000LL;
        Status = KeWaitForSingleObject(Event, Executive, KernelMode, FALSE, &Limit);
        if (Status == STATUS_TIMEOUT)
        {
            /* The answer may still come and needs the event, so leave it allocated */
            DPRINT1("i2chid: no answer to switching the device on\n");
            return;
        }
    }
    ExFreePoolWithTag(Event, TAG_I2CHID);
}

static NTSTATUS StartDevice(PDEVICE_OBJECT DeviceObject)
{
    PI2CHID_EXTENSION Ext = GetExtension(DeviceObject);
    HANDLE Handle;
    NTSTATUS Status;

    TearDown(Ext);
    RtlZeroMemory(Ext, sizeof(*Ext));
    KeInitializeSpinLock(&Ext->Lock);
    InitializeListHead(&Ext->Readers);
    KeInitializeEvent(&Ext->Stop, NotificationEvent, FALSE);
    IoCsqInitialize(&Ext->Csq, CsqInsert, CsqRemove, CsqPeek, CsqLock, CsqUnlock, CsqCancelled);

    Status = CallDriver(GetLower(DeviceObject), IOCTL_PAWACPI_I2C_CONNECTION, NULL,
                        &Ext->Connection, sizeof(Ext->Connection));
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("i2chid: ACPI doesn't say where the device is (0x%08lx)\n", Status);
        return Status;
    }

    Ext->Controller = IoGetAttachedDeviceReference(Ext->Connection.Controller);
    ObDereferenceObject(Ext->Connection.Controller);
    Ext->Connection.Controller = NULL;
    if (!Ext->Connection.HasHidDescriptor)
    {
        /* By far the most common one */
        DPRINT1("i2chid: no word on the HID descriptor, trying register 1\n");
        Ext->Connection.HidDescriptor = 1;
    }

    SwitchOn(DeviceObject);
    Status = BringUp(Ext);
    if (NT_SUCCESS(Status))
    {
        if (Ext->Connection.LineMask)
        {
            PHYSICAL_ADDRESS Address;

            Address.QuadPart = Ext->Connection.LineRegister;
            Ext->Line = MmMapIoSpace(Address, sizeof(ULONG), MmNonCached);
        }
        Ext->NextCount = 1000;
        DPRINT1("i2chid: %s\n", Ext->Line ? "reading when its line calls" : "reading without a line to call");

        Status = PsCreateSystemThread(&Handle, THREAD_ALL_ACCESS, NULL, NULL, NULL, PollThread, Ext);
        if (NT_SUCCESS(Status))
        {
            Status = ObReferenceObjectByHandle(Handle, THREAD_ALL_ACCESS, *PsThreadType, KernelMode,
                                               (PVOID *)&Ext->Thread, NULL);
            if (!NT_SUCCESS(Status))
            {
                /* It must not outlive what it works with */
                KeSetEvent(&Ext->Stop, IO_NO_INCREMENT, FALSE);
                ZwWaitForSingleObject(Handle, FALSE, NULL);
            }
            ZwClose(Handle);
        }
    }

    if (!NT_SUCCESS(Status))
        TearDown(Ext);
    return Status;
}

/* ---- Requests ---- */

static NTSTATUS Complete(PIRP Irp, NTSTATUS Status, ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static NTSTATUS CompleteWith(PIRP Irp, const VOID *Data, ULONG Length)
{
    ULONG Size = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength;

    if (!Irp->UserBuffer || !Size)
        return Complete(Irp, STATUS_INVALID_BUFFER_SIZE, 0);

    Length = min(Length, Size);
    RtlCopyMemory(Irp->UserBuffer, Data, Length);
    return Complete(Irp, STATUS_SUCCESS, Length);
}

static NTSTATUS NTAPI HidInternalControl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PI2CHID_EXTENSION Ext = GetExtension(DeviceObject);
    HID_DEVICE_ATTRIBUTES Attributes;
    HID_DESCRIPTOR Descriptor;
    USHORT Length = Ext->Synthetic ? sizeof(MouseDescriptor) : Ext->Hid.ReportDescriptorLength;

    switch (IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
            RtlZeroMemory(&Descriptor, sizeof(Descriptor));
            Descriptor.bLength = sizeof(Descriptor);
            Descriptor.bDescriptorType = HID_HID_DESCRIPTOR_TYPE;
            Descriptor.bcdHID = 0x0110;
            Descriptor.bNumDescriptors = 1;
            Descriptor.DescriptorList[0].bReportType = HID_REPORT_DESCRIPTOR_TYPE;
            Descriptor.DescriptorList[0].wReportLength = Length;
            return CompleteWith(Irp, &Descriptor, sizeof(Descriptor));

        case IOCTL_HID_GET_REPORT_DESCRIPTOR:
            if (!Ext->Synthetic && !Ext->ReportDescriptor)
                return Complete(Irp, STATUS_DEVICE_NOT_READY, 0);
            return CompleteWith(Irp, Ext->Synthetic ? MouseDescriptor : Ext->ReportDescriptor, Length);

        case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
            RtlZeroMemory(&Attributes, sizeof(Attributes));
            Attributes.Size = sizeof(Attributes);
            Attributes.VendorID = Ext->Hid.VendorId;
            Attributes.ProductID = Ext->Hid.ProductId;
            Attributes.VersionNumber = Ext->Hid.VersionId;
            return CompleteWith(Irp, &Attributes, sizeof(Attributes));

        case IOCTL_HID_READ_REPORT:
            if (!Ext->Thread)
                return Complete(Irp, STATUS_DEVICE_NOT_CONNECTED, 0);
            IoCsqInsertIrp(&Ext->Csq, Irp, NULL);
            Deliver(Ext);
            return STATUS_PENDING;

        default:
            return Complete(Irp, STATUS_NOT_SUPPORTED, 0);
    }
}

static NTSTATUS NTAPI Signal(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS NTAPI HidPnp(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PDEVICE_OBJECT Lower = GetLower(DeviceObject);
    KEVENT Event;
    NTSTATUS Status;

    switch (IoGetCurrentIrpStackLocation(Irp)->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            KeInitializeEvent(&Event, NotificationEvent, FALSE);
            IoCopyCurrentIrpStackLocationToNext(Irp);
            IoSetCompletionRoutine(Irp, Signal, &Event, TRUE, TRUE, TRUE);
            if (IoCallDriver(Lower, Irp) == STATUS_PENDING)
                KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
            Status = Irp->IoStatus.Status;
            if (NT_SUCCESS(Status))
                Status = StartDevice(DeviceObject);
            return Complete(Irp, Status, 0);

        case IRP_MN_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
        case IRP_MN_REMOVE_DEVICE:
            TearDown(GetExtension(DeviceObject));
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Lower, Irp);
}

static NTSTATUS NTAPI HidPower(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(GetLower(DeviceObject), Irp);
}

static NTSTATUS NTAPI HidSystemControl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(GetLower(DeviceObject), Irp);
}

static NTSTATUS NTAPI HidCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    return Complete(Irp, STATUS_SUCCESS, 0);
}

static NTSTATUS NTAPI HidAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT DeviceObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    RtlZeroMemory(GetExtension(DeviceObject), sizeof(I2CHID_EXTENSION));
    return STATUS_SUCCESS;
}

static VOID NTAPI HidUnload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    HID_MINIDRIVER_REGISTRATION Registration;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = HidCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HidCreateClose;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = HidInternalControl;
    DriverObject->MajorFunction[IRP_MJ_POWER] = HidPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = HidSystemControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = HidPnp;
    DriverObject->DriverExtension->AddDevice = HidAddDevice;
    DriverObject->DriverUnload = HidUnload;

    RtlZeroMemory(&Registration, sizeof(Registration));
    Registration.Revision = HID_REVISION;
    Registration.DriverObject = DriverObject;
    Registration.RegistryPath = RegistryPath;
    Registration.DeviceExtensionSize = sizeof(I2CHID_EXTENSION);
    return HidRegisterMinidriver(&Registration);
}
