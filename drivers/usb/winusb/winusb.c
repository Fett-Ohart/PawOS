/*
 * PROJECT:     PawOS USB access for programs
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lets programs talk to a USB device that has no driver of its own kind,
 *              such as phones and cameras. Programs use it through winusb.dll.
 */

#include <ntddk.h>
#include <wdmguid.h>
#include <initguid.h>
#include <usbdi.h>
#include <usbdlib.h>
#include <usbioctl.h>
#include <winusbprv.h>

#define NDEBUG
#include <debug.h>

#define TAG 'bsUW'
#define MAX_INTERFACES 16
#define MAX_PIPES 32

typedef struct
{
    PDEVICE_OBJECT Self, Lower, Pdo;
    IO_REMOVE_LOCK RemoveLock;
    UNICODE_STRING Names[4];
    ULONG NameCount;
    BOOLEAN Started, Removed;
    FAST_MUTEX Lock;                            /* pipes and interfaces */
    USB_DEVICE_DESCRIPTOR Device;
    PUSB_CONFIGURATION_DESCRIPTOR Config;
    USBD_CONFIGURATION_HANDLE ConfigHandle;
    ULONG InterfaceCount;
    PUSBD_INTERFACE_INFORMATION Interfaces[MAX_INTERFACES];
} EXT, *PEXT;

static NTSTATUS NTAPI
WuDone(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS
WuForwardAndWait(PEXT Ext, PIRP Irp)
{
    KEVENT Event;
    NTSTATUS Status;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, WuDone, &Event, TRUE, TRUE, TRUE);
    Status = IoCallDriver(Ext->Lower, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = Irp->IoStatus.Status;
    }
    return Status;
}

/* Send one URB and wait, five seconds at most */
static NTSTATUS
WuUrb(PEXT Ext, PURB Urb)
{
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER Wait;
    NTSTATUS Status;
    KEVENT Event;
    PIRP Irp;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(IOCTL_INTERNAL_USB_SUBMIT_URB, Ext->Lower, NULL, 0, NULL, 0, TRUE, &Event, &Iosb);
    if (!Irp) return STATUS_INSUFFICIENT_RESOURCES;
    IoGetNextIrpStackLocation(Irp)->Parameters.Others.Argument1 = Urb;
    Status = IoCallDriver(Ext->Lower, Irp);
    if (Status == STATUS_PENDING)
    {
        Wait.QuadPart = -5 * 10000000LL;
        /* Kernel APCs have to come through here, they finish the IRP */
        if (KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, &Wait) == STATUS_TIMEOUT)
        {
            /* The IRP may finish at any moment, so it can't be touched. Aborting would need its pipe.
             * The host driver gives up on control requests by itself. */
            DPRINT1("winusb: a request takes long\n");
            KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        }
        Status = Iosb.Status;
    }
    if (NT_SUCCESS(Status) && !USBD_SUCCESS(Urb->UrbHeader.Status)) Status = STATUS_UNSUCCESSFUL;
    return Status;
}

static NTSTATUS
WuDescriptor(PEXT Ext, UCHAR Type, PVOID Buffer, ULONG Length)
{
    struct _URB_CONTROL_DESCRIPTOR_REQUEST Urb;

    RtlZeroMemory(&Urb, sizeof(Urb));
    UsbBuildGetDescriptorRequest((PURB)&Urb, sizeof(Urb), Type, 0, 0, Buffer, NULL, Length, NULL);
    return WuUrb(Ext, (PURB)&Urb);
}

static VOID
WuForget(PEXT Ext)
{
    ULONG i;
    for (i = 0; i < Ext->InterfaceCount; i++) ExFreePoolWithTag(Ext->Interfaces[i], TAG);
    Ext->InterfaceCount = 0;
    if (Ext->Config) ExFreePoolWithTag(Ext->Config, TAG);
    Ext->Config = NULL;
}

static NTSTATUS
WuConfigure(PEXT Ext)
{
    PUSBD_INTERFACE_LIST_ENTRY List;
    USB_CONFIGURATION_DESCRIPTOR Head;
    PUSB_CONFIGURATION_DESCRIPTOR Config;
    NTSTATUS Status;
    ULONG i, j, n = 0;
    PURB Urb;

    Status = WuDescriptor(Ext, USB_DEVICE_DESCRIPTOR_TYPE, &Ext->Device, sizeof(Ext->Device));
    if (NT_SUCCESS(Status)) Status = WuDescriptor(Ext, USB_CONFIGURATION_DESCRIPTOR_TYPE, &Head, sizeof(Head));
    if (!NT_SUCCESS(Status)) return Status;
    if (Head.wTotalLength < sizeof(Head)) return STATUS_DEVICE_DATA_ERROR;
    Config = ExAllocatePoolWithTag(NonPagedPool, Head.wTotalLength, TAG);
    if (!Config) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Config, Head.wTotalLength);
    Status = WuDescriptor(Ext, USB_CONFIGURATION_DESCRIPTOR_TYPE, Config, Head.wTotalLength);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Config, TAG);
        return Status;
    }
    Config->wTotalLength = Head.wTotalLength;
    WuForget(Ext);
    Ext->Config = Config;

    List = ExAllocatePoolWithTag(NonPagedPool, (MAX_INTERFACES + 1) * sizeof(*List), TAG);
    if (!List) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(List, (MAX_INTERFACES + 1) * sizeof(*List));
    for (i = 0; i < 256 && n < MAX_INTERFACES && n < Config->bNumInterfaces; i++)
    {
        List[n].InterfaceDescriptor = USBD_ParseConfigurationDescriptorEx(Config, Config, i, 0, -1, -1, -1);
        if (List[n].InterfaceDescriptor) n++;
    }
    Urb = n ? USBD_CreateConfigurationRequestEx(Config, List) : NULL;
    if (!Urb)
    {
        ExFreePoolWithTag(List, TAG);
        return n ? STATUS_INSUFFICIENT_RESOURCES : STATUS_DEVICE_DATA_ERROR;
    }
    for (i = 0; i < n; i++)
        for (j = 0; j < List[i].Interface->NumberOfPipes; j++) List[i].Interface->Pipes[j].MaximumTransferSize = WU_MAX_TRANSFER;
    Status = WuUrb(Ext, Urb);
    if (NT_SUCCESS(Status))
    {
        Ext->ConfigHandle = Urb->UrbSelectConfiguration.ConfigurationHandle;
        for (i = 0; i < n; i++)
        {
            Ext->Interfaces[i] = ExAllocatePoolWithTag(NonPagedPool, List[i].Interface->Length, TAG);
            if (!Ext->Interfaces[i])
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            RtlCopyMemory(Ext->Interfaces[i], List[i].Interface, List[i].Interface->Length);
            Ext->InterfaceCount++;
        }
    }
    ExFreePool(Urb);
    ExFreePoolWithTag(List, TAG);
    return Status;
}

static NTSTATUS
WuSelectAlternate(PEXT Ext, UCHAR Number, UCHAR Alternate)
{
    PUSB_INTERFACE_DESCRIPTOR Desc = USBD_ParseConfigurationDescriptorEx(Ext->Config, Ext->Config, Number, Alternate, -1, -1, -1);
    PUSBD_INTERFACE_INFORMATION New;
    NTSTATUS Status;
    ULONG i, k;
    USHORT Size;
    PURB Urb;

    for (k = 0; k < Ext->InterfaceCount && Ext->Interfaces[k]->InterfaceNumber != Number; k++);
    if (!Desc || k == Ext->InterfaceCount) return STATUS_NO_MORE_ENTRIES;
    Size = (USHORT)GET_SELECT_INTERFACE_REQUEST_SIZE(Desc->bNumEndpoints);
    Urb = ExAllocatePoolWithTag(NonPagedPool, Size, TAG);
    if (!Urb) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Urb, Size);
    UsbBuildSelectInterfaceRequest(Urb, Size, Ext->ConfigHandle, Number, Alternate);
    Urb->UrbSelectInterface.Interface.Length = (USHORT)GET_USBD_INTERFACE_SIZE(Desc->bNumEndpoints);
    Urb->UrbSelectInterface.Interface.NumberOfPipes = Desc->bNumEndpoints;
    for (i = 0; i < Desc->bNumEndpoints; i++) Urb->UrbSelectInterface.Interface.Pipes[i].MaximumTransferSize = WU_MAX_TRANSFER;
    Status = WuUrb(Ext, Urb);
    if (NT_SUCCESS(Status))
    {
        New = ExAllocatePoolWithTag(NonPagedPool, Urb->UrbSelectInterface.Interface.Length, TAG);
        if (New)
        {
            RtlCopyMemory(New, &Urb->UrbSelectInterface.Interface, Urb->UrbSelectInterface.Interface.Length);
            ExFreePoolWithTag(Ext->Interfaces[k], TAG);
            Ext->Interfaces[k] = New;
        }
        else Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    ExFreePoolWithTag(Urb, TAG);
    return Status;
}

static USBD_PIPE_HANDLE
WuFindPipe(PEXT Ext, UCHAR Address)
{
    USBD_PIPE_HANDLE Pipe = NULL;
    ULONG i, j;

    ExAcquireFastMutex(&Ext->Lock);
    for (i = 0; i < Ext->InterfaceCount; i++)
        for (j = 0; j < Ext->Interfaces[i]->NumberOfPipes; j++)
            if (Ext->Interfaces[i]->Pipes[j].EndpointAddress == Address) Pipe = Ext->Interfaces[i]->Pipes[j].PipeHandle;
    ExReleaseFastMutex(&Ext->Lock);
    return Pipe;
}

typedef struct
{
    PMDL Mdl;                   /* the piece on its way, when there are several */
    ULONG Total, Done;
    URB Urb;
} TRANSFER, *PTRANSFER;

static IO_COMPLETION_ROUTINE WuTransferDone;

static VOID
WuSubmit(PEXT Ext, PIRP Irp, PTRANSFER Transfer)
{
    PIO_STACK_LOCATION Next = IoGetNextIrpStackLocation(Irp);

    RtlZeroMemory(Next, sizeof(*Next));
    Next->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    Next->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_URB;
    Next->Parameters.Others.Argument1 = &Transfer->Urb;
    IoSetCompletionRoutine(Irp, WuTransferDone, Transfer, TRUE, TRUE, TRUE);
    IoCallDriver(Ext->Lower, Irp);
}

static VOID
WuPiece(PIRP Irp, PTRANSFER Transfer)
{
    ULONG Length = min(Transfer->Total - Transfer->Done, WU_MAX_TRANSFER);

    MmPrepareMdlForReuse(Transfer->Mdl);
    IoBuildPartialMdl(Irp->MdlAddress, Transfer->Mdl, (PUCHAR)MmGetMdlVirtualAddress(Irp->MdlAddress) + Transfer->Done, Length);
    Transfer->Urb.UrbBulkOrInterruptTransfer.TransferBufferMDL = Transfer->Mdl;
    Transfer->Urb.UrbBulkOrInterruptTransfer.TransferBufferLength = Length;
}

static NTSTATUS NTAPI
WuTransferDone(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    PTRANSFER Transfer = Context;
    PURB Urb = &Transfer->Urb;
    /* the piece belongs to our own stack location, so DeviceObject is ours */
    PEXT Ext = DeviceObject->DeviceExtension;
    ULONG Length = Urb->UrbHeader.Function == URB_FUNCTION_CONTROL_TRANSFER ?
                   Urb->UrbControlTransfer.TransferBufferLength : Urb->UrbBulkOrInterruptTransfer.TransferBufferLength;

    if (NT_SUCCESS(Irp->IoStatus.Status) && USBD_SUCCESS(Urb->UrbHeader.Status))
    {
        Transfer->Done += Length;
        if (Transfer->Mdl && Length == WU_MAX_TRANSFER && Transfer->Done < Transfer->Total && !Irp->Cancel)
        {
            WuPiece(Irp, Transfer);
            WuSubmit(Ext, Irp, Transfer);
            return STATUS_MORE_PROCESSING_REQUIRED;
        }
        Irp->IoStatus.Information = Transfer->Done;
    }
    else
    {
        DPRINT("winusb: transfer: 0x%08lx, 0x%08lx\n", Irp->IoStatus.Status, Urb->UrbHeader.Status);
        if (Irp->IoStatus.Status == STATUS_CANCELLED || Urb->UrbHeader.Status == USBD_STATUS_CANCELED) Irp->IoStatus.Status = STATUS_CANCELLED;
        else if (Urb->UrbHeader.Status == USBD_STATUS_STALL_PID || Urb->UrbHeader.Status == USBD_STATUS_ENDPOINT_HALTED)
            Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;     /* ERROR_GEN_FAILURE: reset the pipe */
        else if (NT_SUCCESS(Irp->IoStatus.Status)) Irp->IoStatus.Status = STATUS_IO_DEVICE_ERROR;
        Irp->IoStatus.Information = 0;
    }
    /* WuTransfer marked the IRP pending and always answers STATUS_PENDING */
    if (Transfer->Mdl) IoFreeMdl(Transfer->Mdl);
    ExFreePoolWithTag(Transfer, TAG);
    IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
    return STATUS_CONTINUE_COMPLETION;
}

/* The program's own IRP goes down, so cancelling it works without our help */
static NTSTATUS
WuTransfer(PEXT Ext, PIRP Irp, PWU_REQUEST Request, ULONG Length, BOOLEAN In, BOOLEAN Control)
{
    USBD_PIPE_HANDLE Pipe = NULL;
    PTRANSFER Transfer;
    ULONG Flags = In ? USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK : USBD_TRANSFER_DIRECTION_OUT;
    PURB Urb;

    if (Length > (Control ? 0xFFFF : WU_MAX_REQUEST)) return STATUS_INVALID_PARAMETER;
    if (!Control)
    {
        if (!!(Request->Pipe & 0x80) != In) return STATUS_INVALID_PARAMETER;
        Pipe = WuFindPipe(Ext, Request->Pipe);
        if (!Pipe) return STATUS_INVALID_PARAMETER;
    }
    else if (!!(Request->Setup[0] & 0x80) != In && Length) return STATUS_INVALID_PARAMETER;

    Transfer = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Transfer), TAG);
    if (!Transfer) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Transfer, sizeof(*Transfer));
    Transfer->Total = Length;
    Urb = &Transfer->Urb;
    if (Control)
    {
        Urb->UrbHeader.Function = URB_FUNCTION_CONTROL_TRANSFER;
        Urb->UrbHeader.Length = sizeof(struct _URB_CONTROL_TRANSFER);
        Urb->UrbControlTransfer.TransferFlags = Flags | USBD_DEFAULT_PIPE_TRANSFER;
        Urb->UrbControlTransfer.TransferBufferLength = Length;
        Urb->UrbControlTransfer.TransferBufferMDL = Length ? Irp->MdlAddress : NULL;
        RtlCopyMemory(Urb->UrbControlTransfer.SetupPacket, Request->Setup, 8);
        *(PUSHORT)&Urb->UrbControlTransfer.SetupPacket[6] = (USHORT)Length;
    }
    else UsbBuildInterruptOrBulkTransferRequest(Urb, sizeof(struct _URB_BULK_OR_INTERRUPT_TRANSFER), Pipe, NULL,
                                                Length ? Irp->MdlAddress : NULL, Length, Flags, NULL);

    if (Length > WU_MAX_TRANSFER)
    {
        Transfer->Mdl = IoAllocateMdl(MmGetMdlVirtualAddress(Irp->MdlAddress), Length, FALSE, FALSE, NULL);
        if (!Transfer->Mdl)
        {
            ExFreePoolWithTag(Transfer, TAG);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        WuPiece(Irp, Transfer);
    }

    IoMarkIrpPending(Irp);
    WuSubmit(Ext, Irp, Transfer);
    return STATUS_PENDING;
}

static NTSTATUS
WuPipeCommand(PEXT Ext, UCHAR Address, USHORT Function)
{
    struct _URB_PIPE_REQUEST Urb;

    RtlZeroMemory(&Urb, sizeof(Urb));
    Urb.Hdr.Function = Function;
    Urb.Hdr.Length = sizeof(Urb);
    Urb.PipeHandle = WuFindPipe(Ext, Address);
    return Urb.PipeHandle ? WuUrb(Ext, (PURB)&Urb) : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI
WuIoctl(PDEVICE_OBJECT Device, PIRP Irp)
{
    PEXT Ext = Device->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Code = Stack->Parameters.DeviceIoControl.IoControlCode, Out = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PWU_REQUEST Request = Irp->AssociatedIrp.SystemBuffer;
    WU_REQUEST Copy;
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&Ext->RemoveLock, Irp);
    if (NT_SUCCESS(Status) && !Ext->Started)
    {
        IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
        Status = STATUS_DEVICE_NOT_CONNECTED;
    }
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Information = 0;
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    Irp->IoStatus.Information = 0;
    if (Code != IOCTL_WU_DESCRIPTORS && Code != IOCTL_WU_SPEED)
    {
        if (!Request || Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(WU_REQUEST))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Done;
        }
        Copy = *Request;
    }
    switch (Code)
    {
        case IOCTL_WU_DESCRIPTORS:
        {
            ULONG Need = sizeof(Ext->Device) + Ext->Config->wTotalLength, Give = min(Need, Out);
            if (Give < sizeof(Ext->Device))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            RtlCopyMemory(Request, &Ext->Device, sizeof(Ext->Device));
            RtlCopyMemory((PUCHAR)Request + sizeof(Ext->Device), Ext->Config, Give - sizeof(Ext->Device));
            Irp->IoStatus.Information = Give;
            Status = Give < Need ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
            break;
        }
        case IOCTL_WU_CONTROL_IN:
        case IOCTL_WU_CONTROL_OUT:
        case IOCTL_WU_READ:
        case IOCTL_WU_WRITE:
            Status = WuTransfer(Ext, Irp, &Copy, Out, Code == IOCTL_WU_CONTROL_IN || Code == IOCTL_WU_READ,
                                Code == IOCTL_WU_CONTROL_IN || Code == IOCTL_WU_CONTROL_OUT);
            if (Status == STATUS_PENDING) return Status;
            break;
        case IOCTL_WU_RESET_PIPE:
            Status = WuPipeCommand(Ext, Copy.Pipe, URB_FUNCTION_RESET_PIPE);
            break;
        case IOCTL_WU_ABORT_PIPE:
            Status = WuPipeCommand(Ext, Copy.Pipe, URB_FUNCTION_ABORT_PIPE);
            break;
        case IOCTL_WU_SELECT_ALT:
            /* waiting inside a fast mutex isn't possible, so only the swap would need it; nobody
             * sane transfers while switching, and the DLL allows one call at a time */
            Status = WuSelectAlternate(Ext, Copy.Interface, Copy.Alternate);
            break;
        case IOCTL_WU_SPEED:
            if (Out < sizeof(ULONG)) Status = STATUS_BUFFER_TOO_SMALL;
            else
            {
                /* only high speed and above have packets larger than 64 bytes */
                ULONG i, j, Speed = 1;
                for (i = 0; i < Ext->InterfaceCount; i++)
                    for (j = 0; j < Ext->Interfaces[i]->NumberOfPipes; j++)
                        if (Ext->Interfaces[i]->Pipes[j].PipeType == UsbdPipeTypeBulk && Ext->Interfaces[i]->Pipes[j].MaximumPacketSize > 64) Speed = 3;
                *(PULONG)Request = Speed;
                Irp->IoStatus.Information = sizeof(ULONG);
            }
            break;
        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
    }
Done:
    Irp->IoStatus.Status = Status;
    IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

/* The INF says under which GUIDs programs find the device */
static VOID
WuRegister(PEXT Ext)
{
    static const WCHAR *Values[] = { L"DeviceInterfaceGUIDs", L"DeviceInterfaceGUID" };
    UCHAR Data[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 512];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PVOID)Data;
    UNICODE_STRING Name, Text;
    ULONG i, Length;
    HANDLE Key;
    PWCHAR p, End;
    GUID Guid;

    if (Ext->NameCount) return;
    if (!NT_SUCCESS(IoOpenDeviceRegistryKey(Ext->Pdo, PLUGPLAY_REGKEY_DEVICE, KEY_READ, &Key))) return;
    for (i = 0; i < RTL_NUMBER_OF(Values); i++)
    {
        RtlInitUnicodeString(&Name, Values[i]);
        if (!NT_SUCCESS(ZwQueryValueKey(Key, &Name, KeyValuePartialInformation, Info, sizeof(Data) - 2 * sizeof(WCHAR), &Length))) continue;
        p = (PWCHAR)Info->Data;
        End = p + Info->DataLength / sizeof(WCHAR);
        End[0] = End[1] = 0;
        for (; p < End && *p && Ext->NameCount < RTL_NUMBER_OF(Ext->Names); p += Text.Length / sizeof(WCHAR) + 1)
        {
            RtlInitUnicodeString(&Text, p);
            if (NT_SUCCESS(RtlGUIDFromString(&Text, &Guid)) &&
                NT_SUCCESS(IoRegisterDeviceInterface(Ext->Pdo, &Guid, NULL, &Ext->Names[Ext->NameCount]))) Ext->NameCount++;
        }
    }
    ZwClose(Key);
    if (!Ext->NameCount) DPRINT1("winusb: no DeviceInterfaceGUIDs, so no program will find this device\n");
}

static NTSTATUS NTAPI
WuPnp(PDEVICE_OBJECT Device, PIRP Irp)
{
    PEXT Ext = Device->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    UCHAR Minor = Stack->MinorFunction;
    NTSTATUS Status;
    ULONG i;

    Status = IoAcquireRemoveLock(&Ext->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }
    switch (Minor)
    {
        case IRP_MN_START_DEVICE:
            Status = WuForwardAndWait(Ext, Irp);
            if (NT_SUCCESS(Status)) Status = WuConfigure(Ext);
            if (NT_SUCCESS(Status))
            {
                Ext->Started = TRUE;
                WuRegister(Ext);
                for (i = 0; i < Ext->NameCount; i++) IoSetDeviceInterfaceState(&Ext->Names[i], TRUE);
            }
            else DPRINT1("winusb: the device didn't start: 0x%08lx\n", Status);
            Irp->IoStatus.Status = Status;
            IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;

        case IRP_MN_SURPRISE_REMOVAL:
        case IRP_MN_STOP_DEVICE:
        case IRP_MN_REMOVE_DEVICE:
            Ext->Started = FALSE;
            if (Minor != IRP_MN_STOP_DEVICE)
                for (i = 0; i < Ext->NameCount; i++) IoSetDeviceInterfaceState(&Ext->Names[i], FALSE);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            if (Minor != IRP_MN_REMOVE_DEVICE) break;
            IoReleaseRemoveLockAndWait(&Ext->RemoveLock, Irp);
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Ext->Lower, Irp);
            for (i = 0; i < Ext->NameCount; i++) RtlFreeUnicodeString(&Ext->Names[i]);
            WuForget(Ext);
            IoDetachDevice(Ext->Lower);
            IoDeleteDevice(Device);
            return Status;

        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_CAPABILITIES:
            /* phones are simply unplugged, no warning needed */
            Stack->Parameters.DeviceCapabilities.Capabilities->SurpriseRemovalOK = TRUE;
            Status = WuForwardAndWait(Ext, Irp);
            if (NT_SUCCESS(Status)) Stack->Parameters.DeviceCapabilities.Capabilities->SurpriseRemovalOK = TRUE;
            Irp->IoStatus.Status = Status;
            IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(Ext->Lower, Irp);
    IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
    return Status;
}

static NTSTATUS NTAPI
WuPower(PDEVICE_OBJECT Device, PIRP Irp)
{
    PEXT Ext = Device->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Ext->Lower, Irp);
}

static NTSTATUS NTAPI
WuPass(PDEVICE_OBJECT Device, PIRP Irp)
{
    PEXT Ext = Device->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Ext->Lower, Irp);
}

static NTSTATUS NTAPI
WuOpenClose(PDEVICE_OBJECT Device, PIRP Irp)
{
    PEXT Ext = Device->DeviceExtension;
    NTSTATUS Status = STATUS_SUCCESS;

    if (IoGetCurrentIrpStackLocation(Irp)->MajorFunction == IRP_MJ_CREATE && !Ext->Started) Status = STATUS_DEVICE_NOT_CONNECTED;
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static NTSTATUS NTAPI
WuAddDevice(PDRIVER_OBJECT Driver, PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT Device;
    NTSTATUS Status;
    PEXT Ext;

    Status = IoCreateDevice(Driver, sizeof(EXT), NULL, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &Device);
    if (!NT_SUCCESS(Status)) return Status;
    Ext = Device->DeviceExtension;
    RtlZeroMemory(Ext, sizeof(*Ext));
    Ext->Self = Device;
    Ext->Pdo = Pdo;
    ExInitializeFastMutex(&Ext->Lock);
    IoInitializeRemoveLock(&Ext->RemoveLock, TAG, 0, 0);
    Ext->Lower = IoAttachDeviceToDeviceStack(Device, Pdo);
    if (!Ext->Lower)
    {
        IoDeleteDevice(Device);
        return STATUS_NO_SUCH_DEVICE;
    }
    Device->Flags |= DO_POWER_PAGABLE;
    Device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID NTAPI
WuUnload(PDRIVER_OBJECT Driver)
{
}

NTSTATUS NTAPI
DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING RegistryPath)
{
    Driver->DriverUnload = WuUnload;
    Driver->DriverExtension->AddDevice = WuAddDevice;
    Driver->MajorFunction[IRP_MJ_CREATE] = WuOpenClose;
    Driver->MajorFunction[IRP_MJ_CLEANUP] = WuOpenClose;
    Driver->MajorFunction[IRP_MJ_CLOSE] = WuOpenClose;
    Driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = WuIoctl;
    Driver->MajorFunction[IRP_MJ_PNP] = WuPnp;
    Driver->MajorFunction[IRP_MJ_POWER] = WuPower;
    Driver->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = WuPass;
    return STATUS_SUCCESS;
}
