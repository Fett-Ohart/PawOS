/*
 * PROJECT:     PawOS
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     DesignWare I2C controllers, as found in AMD and Intel laptops
 *
 * Laptops hang their touchpad on one of these. The driver works without the
 * controller's interrupt: transfers are short, and a wrongly described interrupt
 * line can freeze a whole PC.
 */

#include <ntddk.h>
#include "../pawi2c.h"
#define NDEBUG
#include <debug.h>

#define DW_CON              0x00
#define DW_TAR              0x04
#define DW_DATA_CMD         0x10
#define DW_SS_HCNT          0x14
#define DW_SS_LCNT          0x18
#define DW_FS_HCNT          0x1C
#define DW_FS_LCNT          0x20
#define DW_INTR_MASK        0x30
#define DW_RAW_INTR         0x34
#define DW_RX_TL            0x38
#define DW_TX_TL            0x3C
#define DW_CLR_INTR         0x40
#define DW_CLR_TX_ABRT      0x54
#define DW_CLR_STOP         0x60
#define DW_ENABLE           0x6C
#define DW_STATUS           0x70
#define DW_RXFLR            0x78
#define DW_SDA_HOLD         0x7C
#define DW_TX_ABRT_SOURCE   0x80
#define DW_ENABLE_STATUS    0x9C
#define DW_COMP_PARAM       0xF4
#define DW_COMP_TYPE        0xFC
#define DW_COMP_TYPE_VALUE  0x44570140

#define CON_MASTER          0x001
#define CON_STANDARD        0x002
#define CON_FAST            0x004
#define CON_TENBIT          0x010
#define CON_RESTART         0x020
#define CON_NO_SLAVE        0x040

#define CMD_READ            0x100
#define CMD_STOP            0x200
#define CMD_RESTART         0x400

#define RAW_TX_ABRT         0x040
#define RAW_STOP            0x200

#define STATUS_TX_NOT_FULL  0x02
#define STATUS_MASTER_BUSY  0x20

/* Intel's wrapper around the controller */
#define LPSS_RESETS         0x204
#define LPSS_SIZE           0x208

typedef struct _PAWI2C_EXTENSION
{
    PDEVICE_OBJECT Lower;
    PDEVICE_OBJECT Pdo;
    IO_REMOVE_LOCK RemoveLock;
    KEVENT         BusFree;         /* one transfer at a time */
    PUCHAR         Base;
    ULONG          Size;
    ULONG          ClockMhz;
    ULONG          TxDepth;
    ULONG          RxDepth;
    BOOLEAN        Intel;
    BOOLEAN        Started;
} PAWI2C_EXTENSION, *PPAWI2C_EXTENSION;

static ULONG DwRead(PPAWI2C_EXTENSION Ext, ULONG Register)
{
    return READ_REGISTER_ULONG((PULONG)(Ext->Base + Register));
}

static VOID DwWrite(PPAWI2C_EXTENSION Ext, ULONG Register, ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Ext->Base + Register), Value);
}

static VOID PawSleep(ULONG Microseconds)
{
    LARGE_INTEGER Delay;

    Delay.QuadPart = -10LL * Microseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
}

static BOOLEAN DwEnable(PPAWI2C_EXTENSION Ext, BOOLEAN Enable)
{
    ULONG Try;

    for (Try = 0; Try < 100; Try++)
    {
        DwWrite(Ext, DW_ENABLE, Enable ? 1 : 0);
        if ((DwRead(Ext, DW_ENABLE_STATUS) & 1) == (Enable ? 1u : 0u))
            return TRUE;
        KeStallExecutionProcessor(25);
    }

    return FALSE;
}

static NTSTATUS DwInitialize(PPAWI2C_EXTENSION Ext)
{
    ULONG Type, Param;

    if (Ext->Intel && Ext->Size >= LPSS_SIZE)
    {
        /* Pulse the resets of the controller (two bits) and its DMA engine (one), set means running */
        DwWrite(Ext, LPSS_RESETS, 0);
        KeStallExecutionProcessor(10);
        DwWrite(Ext, LPSS_RESETS, 7);
        KeStallExecutionProcessor(10);
    }

    Type = DwRead(Ext, DW_COMP_TYPE);
    if (Type != DW_COMP_TYPE_VALUE)
    {
        DPRINT1("pawi2c: this is no DesignWare controller, or it has no power (type 0x%08lx)\n", Type);
        return STATUS_NO_SUCH_DEVICE;
    }

    Param = DwRead(Ext, DW_COMP_PARAM);
    Ext->RxDepth = ((Param >> 8) & 0xFF) + 1;
    Ext->TxDepth = ((Param >> 16) & 0xFF) + 1;
    if (Ext->RxDepth < 2 || Ext->TxDepth < 2)
        Ext->RxDepth = Ext->TxDepth = 8;

    DwEnable(Ext, FALSE);
    DwWrite(Ext, DW_INTR_MASK, 0);
    DPRINT1("pawi2c: controller ready, room for %lu bytes, %lu MHz\n", Ext->RxDepth, Ext->ClockMhz);
    return STATUS_SUCCESS;
}

static BOOLEAN DwPrepare(PPAWI2C_EXTENSION Ext, PPAWI2C_TRANSFER Transfer)
{
    BOOLEAN Fast = Transfer->Speed > 100000;
    ULONG Con = CON_MASTER | CON_RESTART | CON_NO_SLAVE;
    ULONG Mhz = Ext->ClockMhz;

    if (!DwEnable(Ext, FALSE))
        return FALSE;

    Con |= Fast ? CON_FAST : CON_STANDARD;
    if (Transfer->TenBit)
        Con |= CON_TENBIT;

    DwWrite(Ext, DW_CON, Con);
    DwWrite(Ext, DW_TAR, Transfer->Address);

    /* 0.9 us high and 1.6 us low at 400 kHz, 4.7 us and 5.3 us at 100 kHz */
    DwWrite(Ext, DW_FS_HCNT, Mhz * 9 / 10);
    DwWrite(Ext, DW_FS_LCNT, Mhz * 16 / 10);
    DwWrite(Ext, DW_SS_HCNT, Mhz * 47 / 10);
    DwWrite(Ext, DW_SS_LCNT, Mhz * 53 / 10);
    DwWrite(Ext, DW_SDA_HOLD, Mhz * 3 / 10);
    DwWrite(Ext, DW_RX_TL, 0);
    DwWrite(Ext, DW_TX_TL, 0);
    DwWrite(Ext, DW_INTR_MASK, 0);

    if (!DwEnable(Ext, TRUE))
        return FALSE;

    DwRead(Ext, DW_CLR_INTR);
    DwWrite(Ext, DW_INTR_MASK, 0);
    return TRUE;
}

/* The bus belongs to the caller */
static NTSTATUS DwTransfer(PPAWI2C_EXTENSION Ext, PPAWI2C_TRANSFER Transfer)
{
    ULONG Total = Transfer->WriteLength + Transfer->ReadLength;
    ULONG Sent = 0, Received = 0, Pending, Command, Raw;
    LONGLONG Deadline;
    NTSTATUS Status = STATUS_SUCCESS;
    KIRQL OldIrql;

    if (!Total)
        return STATUS_INVALID_PARAMETER;

    if (!DwPrepare(Ext, Transfer))
        return STATUS_DEVICE_NOT_READY;

    /* 100 ms, and a generous 100 us for every byte */
    Deadline = (LONGLONG)KeQueryInterruptTime() + 1000000 + 1000LL * Total;

    for (;;)
    {
        /* A controller that runs dry ends the transfer early, so nobody may interrupt the filling */
        KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
        while (Sent < Total && (DwRead(Ext, DW_STATUS) & STATUS_TX_NOT_FULL))
        {
            if (Sent < Transfer->WriteLength)
            {
                Command = Transfer->WriteBuffer[Sent];
            }
            else
            {
                Pending = Sent - Transfer->WriteLength - Received;
                if (Pending >= Ext->RxDepth)
                    break;
                Command = CMD_READ;
                if (Sent == Transfer->WriteLength && Sent)
                    Command |= CMD_RESTART;
            }

            if (Sent == Total - 1)
                Command |= CMD_STOP;
            DwWrite(Ext, DW_DATA_CMD, Command);
            Sent++;
        }

        while (Received < Transfer->ReadLength && DwRead(Ext, DW_RXFLR))
            Transfer->ReadBuffer[Received++] = (UCHAR)DwRead(Ext, DW_DATA_CMD);
        KeLowerIrql(OldIrql);

        Raw = DwRead(Ext, DW_RAW_INTR);
        if (Raw & RAW_TX_ABRT)
        {
            DPRINT("pawi2c: address 0x%x gave up, reason 0x%lx\n",
                   Transfer->Address, DwRead(Ext, DW_TX_ABRT_SOURCE));
            DwRead(Ext, DW_CLR_TX_ABRT);
            Status = STATUS_IO_DEVICE_ERROR;
            break;
        }

        if (Sent == Total && Received == Transfer->ReadLength && (Raw & RAW_STOP))
            break;

        /* It did run dry. The rest would be read from the start again, and make no sense */
        if (Sent < Total && (Raw & RAW_STOP))
        {
            DPRINT("pawi2c: address 0x%x was cut off after %lu of %lu\n", Transfer->Address, Sent, Total);
            Status = STATUS_IO_DEVICE_ERROR;
            break;
        }

        if ((LONGLONG)KeQueryInterruptTime() > Deadline)
        {
            DPRINT1("pawi2c: address 0x%x is silent, %lu of %lu sent, %lu read, state 0x%lx\n",
                    Transfer->Address, Sent, Total, Received, Raw);
            Status = STATUS_IO_TIMEOUT;
            break;
        }

        if ((Transfer->Flags & PAWI2C_RELAXED) && Sent == Total)
            PawSleep(1000);
        else
            KeStallExecutionProcessor(10);
    }

    DwRead(Ext, DW_CLR_INTR);
    DwEnable(Ext, FALSE);
    return Status;
}

static NTSTATUS PawI2cTransfer(PPAWI2C_EXTENSION Ext, PPAWI2C_TRANSFER Transfer)
{
    NTSTATUS Status;

    if (!Transfer || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_PARAMETER;

    KeWaitForSingleObject(&Ext->BusFree, Executive, KernelMode, FALSE, NULL);
    Status = Ext->Started ? DwTransfer(Ext, Transfer) : STATUS_DEVICE_NOT_READY;
    KeSetEvent(&Ext->BusFree, IO_NO_INCREMENT, FALSE);
    return Status;
}

static IO_COMPLETION_ROUTINE PawSignal;
static NTSTATUS NTAPI PawSignal(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS PawForwardAndWait(PDEVICE_OBJECT Lower, PIRP Irp)
{
    KEVENT Event;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, PawSignal, &Event, TRUE, TRUE, TRUE);
    if (IoCallDriver(Lower, Irp) == STATUS_PENDING)
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    return Irp->IoStatus.Status;
}

static REQUEST_POWER_COMPLETE PawPowerDone;
static VOID NTAPI PawPowerDone(PDEVICE_OBJECT DeviceObject, UCHAR MinorFunction, POWER_STATE PowerState,
                               PVOID Context, PIO_STATUS_BLOCK IoStatus)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(MinorFunction);
    UNREFERENCED_PARAMETER(PowerState);
    UNREFERENCED_PARAMETER(IoStatus);

    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
}

static VOID PawPowerOn(PDEVICE_OBJECT DeviceObject)
{
    POWER_STATE State;
    KEVENT Event;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    State.DeviceState = PowerDeviceD0;
    if (PoRequestPowerIrp(DeviceObject, IRP_MN_SET_POWER, State, PawPowerDone, &Event, NULL) == STATUS_PENDING)
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
}

static VOID PawFindClock(PPAWI2C_EXTENSION Ext)
{
    WCHAR Id[256];
    ULONG Length = 0;
    PWCHAR Device;

    /*
     * The fastest clock of each family. Guessing too fast only makes the bus slower,
     * guessing too slow would break it.
     */
    Ext->ClockMhz = 216;
    Ext->Intel = FALSE;

    RtlZeroMemory(Id, sizeof(Id));
    if (!NT_SUCCESS(IoGetDeviceProperty(Ext->Pdo, DevicePropertyHardwareID,
                                        sizeof(Id) - 2 * sizeof(WCHAR), Id, &Length)))
    {
        return;
    }

    _wcsupr(Id);
    Device = wcsstr(Id, L"PCI\\VEN_8086");
    if (Device)
        Ext->Intel = TRUE;
    else if (wcsstr(Id, L"AMD"))
        Ext->ClockMhz = 150;
}

static NTSTATUS PawStart(PDEVICE_OBJECT DeviceObject, PPAWI2C_EXTENSION Ext, PIRP Irp)
{
    PCM_RESOURCE_LIST Resources =
        IoGetCurrentIrpStackLocation(Irp)->Parameters.StartDevice.AllocatedResourcesTranslated;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor;
    PHYSICAL_ADDRESS Address;
    NTSTATUS Status;
    ULONG Index;

    Status = PawForwardAndWait(Ext->Lower, Irp);
    if (!NT_SUCCESS(Status))
        return Status;

    Address.QuadPart = 0;
    for (Index = 0; Resources && Index < Resources->List[0].PartialResourceList.Count; Index++)
    {
        Descriptor = &Resources->List[0].PartialResourceList.PartialDescriptors[Index];
        if (Descriptor->Type == CmResourceTypeMemory && Descriptor->u.Memory.Length >= 0x100)
        {
            Address = Descriptor->u.Memory.Start;
            Ext->Size = Descriptor->u.Memory.Length;
            break;
        }
    }

    if (!Address.QuadPart)
    {
        DPRINT1("pawi2c: the PC names no registers for this controller\n");
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    if (Ext->Base)
        MmUnmapIoSpace(Ext->Base, Ext->Size);
    Ext->Base = MmMapIoSpace(Address, Ext->Size, MmNonCached);
    if (!Ext->Base)
        return STATUS_INSUFFICIENT_RESOURCES;

    PawPowerOn(DeviceObject);
    PawFindClock(Ext);
    Status = DwInitialize(Ext);
    Ext->Started = NT_SUCCESS(Status);
    return Status;
}

static VOID PawStop(PPAWI2C_EXTENSION Ext)
{
    KeWaitForSingleObject(&Ext->BusFree, Executive, KernelMode, FALSE, NULL);
    Ext->Started = FALSE;
    if (Ext->Base)
        MmUnmapIoSpace(Ext->Base, Ext->Size);
    Ext->Base = NULL;
    KeSetEvent(&Ext->BusFree, IO_NO_INCREMENT, FALSE);
}

static NTSTATUS PawComplete(PIRP Irp, NTSTATUS Status)
{
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static DRIVER_DISPATCH PawPnp;
static NTSTATUS NTAPI PawPnp(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PPAWI2C_EXTENSION Ext = DeviceObject->DeviceExtension;
    PDEVICE_OBJECT Lower = Ext->Lower;
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&Ext->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
        return PawComplete(Irp, Status);

    switch (IoGetCurrentIrpStackLocation(Irp)->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            Status = PawStart(DeviceObject, Ext, Irp);
            IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
            return PawComplete(Irp, Status);

        case IRP_MN_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
            PawStop(Ext);
            /* fall through */
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            IoReleaseRemoveLockAndWait(&Ext->RemoveLock, Irp);
            PawStop(Ext);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Lower, Irp);
            IoDetachDevice(Lower);
            IoDeleteDevice(DeviceObject);
            return Status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(Lower, Irp);
    IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
    return Status;
}

static DRIVER_DISPATCH PawPower;
static NTSTATUS NTAPI PawPower(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PPAWI2C_EXTENSION Ext = DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Ext->Lower, Irp);
}

static DRIVER_DISPATCH PawInternalControl;
static NTSTATUS NTAPI PawInternalControl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PPAWI2C_EXTENSION Ext = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    if (Stack->Parameters.DeviceIoControl.IoControlCode != IOCTL_PAWI2C_TRANSFER)
    {
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(Ext->Lower, Irp);
    }

    Status = IoAcquireRemoveLock(&Ext->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
        return PawComplete(Irp, Status);
    Status = PawI2cTransfer(Ext, Stack->Parameters.DeviceIoControl.Type3InputBuffer);
    IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
    return PawComplete(Irp, Status);
}

static DRIVER_DISPATCH PawPassDown;
static NTSTATUS NTAPI PawPassDown(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PPAWI2C_EXTENSION Ext = DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Ext->Lower, Irp);
}

static DRIVER_ADD_DEVICE PawAddDevice;
static NTSTATUS NTAPI PawAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT DeviceObject;
    PPAWI2C_EXTENSION Ext;
    NTSTATUS Status;

    Status = IoCreateDevice(DriverObject, sizeof(*Ext), NULL, FILE_DEVICE_CONTROLLER,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Ext = DeviceObject->DeviceExtension;
    RtlZeroMemory(Ext, sizeof(*Ext));
    Ext->Pdo = Pdo;
    IoInitializeRemoveLock(&Ext->RemoveLock, 'cI2P', 0, 0);
    KeInitializeEvent(&Ext->BusFree, SynchronizationEvent, TRUE);

    Ext->Lower = IoAttachDeviceToDeviceStack(DeviceObject, Pdo);
    if (!Ext->Lower)
    {
        IoDeleteDevice(DeviceObject);
        return STATUS_NO_SUCH_DEVICE;
    }

    DeviceObject->Flags |= DO_POWER_PAGABLE;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static DRIVER_UNLOAD PawUnload;
static VOID NTAPI PawUnload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    ULONG Index;

    UNREFERENCED_PARAMETER(RegistryPath);

    /* Nobody opens this device, so there is no IRP_MJ_CREATE */
    for (Index = IRP_MJ_CLOSE; Index <= IRP_MJ_MAXIMUM_FUNCTION; Index++)
        DriverObject->MajorFunction[Index] = PawPassDown;
    DriverObject->MajorFunction[IRP_MJ_PNP] = PawPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = PawPower;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = PawInternalControl;
    DriverObject->DriverExtension->AddDevice = PawAddDevice;
    DriverObject->DriverUnload = PawUnload;
    return STATUS_SUCCESS;
}
