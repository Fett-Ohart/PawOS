/*
 * PROJECT:     PawOS USB printer driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Carries bytes to and from printers on the USB cable (USB printer class 1.1 and IPP over USB)
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#include <wdm.h>
#include <wdmguid.h>
#include <stdio.h>
#include <usb.h>
#include <usbdlib.h>
#include <usbioctl.h>
#include <usbprint.h>
#include <pawusbprint.h>

#define NDEBUG
#include <debug.h>

#define TAG_USBPRINT        'rPsU'
#define MAX_TRANSFER        0x10000

#define PRINTER_CLASS       7
#define MAX_ID              1024
#define MAX_WAIT            10              /* Seconds. A printer that is busy or broken may never answer */

/* What a printer is as a device of its own. Setup programs of printer makers look for it */
typedef struct _CHILD_EXTENSION
{
    BOOLEAN IsChild;
    BOOLEAN Gone;
    struct _DEVICE_EXTENSION *Parent;
    WCHAR Name[32];                     /* CanonTS3300_seriesA06B */
    WCHAR Language[128];                /* 1284_CID_..., if it has one */
    WCHAR Description[256];             /* Canon TS3300 series */
} CHILD_EXTENSION, *PCHILD_EXTENSION;

typedef struct _DEVICE_EXTENSION
{
    BOOLEAN IsChild;                    /* First in both extensions */
    PDEVICE_OBJECT Child;
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT Pdo;
    PDEVICE_OBJECT Lower;
    IO_REMOVE_LOCK RemoveLock;
    UNICODE_STRING InterfaceName;
    BOOLEAN Started;

    PUSB_CONFIGURATION_DESCRIPTOR Configuration;
    USBD_CONFIGURATION_HANDLE ConfigurationHandle;
    UCHAR AlternateSetting;
    UCHAR NumberOfPipes;
    UCHAR IppSetting, IppPipes;         /* The one for IPP */
    UCHAR LanguageSetting, LanguagePipes; /* The one for the printer's own language, if it has both */
    KEVENT SettingLock;
    PFILE_OBJECT Owner;                 /* Who has the printer for itself. Only with IPP printers */
    LONG Transfers;                     /* On their way right now */
    USBD_PIPE_HANDLE PipeIn;
    USBD_PIPE_HANDLE PipeOut;
    PAWUSB_INFO Info;
} DEVICE_EXTENSION, *PDEVICE_EXTENSION;

DRIVER_INITIALIZE DriverEntry;

/* TALKING TO THE BUS ********************************************************/

static NTSTATUS NTAPI
SyncCompletion(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS
ForwardAndWait(PDEVICE_EXTENSION Extension, PIRP Irp)
{
    KEVENT Event;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, SyncCompletion, &Event, TRUE, TRUE, TRUE);
    if (IoCallDriver(Extension->Lower, Irp) == STATUS_PENDING)
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    return Irp->IoStatus.Status;
}

static NTSTATUS
SubmitUrb(PDEVICE_EXTENSION Extension, PURB Urb)
{
    KEVENT Event;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;
    PIO_STACK_LOCATION Next;
    PIRP Irp;

    Irp = IoAllocateIrp(Extension->Lower->StackSize, FALSE);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Next = IoGetNextIrpStackLocation(Irp);
    Next->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    Next->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_URB;
    Next->Parameters.Others.Argument1 = Urb;
    IoSetCompletionRoutine(Irp, SyncCompletion, &Event, TRUE, TRUE, TRUE);

    IoCallDriver(Extension->Lower, Irp);
    Timeout.QuadPart = -10000000LL * MAX_WAIT;
    if (KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, &Timeout) == STATUS_TIMEOUT)
    {
        DPRINT1("The printer doesn't answer\n");
        IoCancelIrp(Irp);
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    }
    Status = Irp->IoStatus.Status;
    IoFreeIrp(Irp);

    if (NT_SUCCESS(Status) && !USBD_SUCCESS(Urb->UrbHeader.Status))
        Status = STATUS_IO_DEVICE_ERROR;
    return Status;
}

static NTSTATUS
GetDescriptor(PDEVICE_EXTENSION Extension, UCHAR Type, PVOID Buffer, ULONG Length)
{
    NTSTATUS Status;
    PURB Urb = ExAllocatePoolWithTag(NonPagedPool, sizeof(struct _URB_CONTROL_DESCRIPTOR_REQUEST), TAG_USBPRINT);

    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    UsbBuildGetDescriptorRequest(Urb, sizeof(struct _URB_CONTROL_DESCRIPTOR_REQUEST), Type, 0, 0, Buffer, NULL, Length, NULL);
    Status = SubmitUrb(Extension, Urb);
    ExFreePoolWithTag(Urb, TAG_USBPRINT);
    return Status;
}

static NTSTATUS
PipeRequest(PDEVICE_EXTENSION Extension, USHORT Function, USBD_PIPE_HANDLE Pipe)
{
    struct _URB_PIPE_REQUEST Urb;

    if (!Pipe)
        return STATUS_SUCCESS;

    RtlZeroMemory(&Urb, sizeof(Urb));
    Urb.Hdr.Length = sizeof(Urb);
    Urb.Hdr.Function = Function;
    Urb.PipeHandle = Pipe;
    return SubmitUrb(Extension, (PURB)&Urb);
}

static VOID
TakePipes(PDEVICE_EXTENSION Extension, PUSBD_INTERFACE_INFORMATION Interface)
{
    ULONG i;

    Extension->PipeIn = Extension->PipeOut = NULL;
    for (i = 0; i < Interface->NumberOfPipes; i++)
    {
        if (Interface->Pipes[i].PipeType != UsbdPipeTypeBulk)
            continue;
        if (USBD_PIPE_DIRECTION_IN(&Interface->Pipes[i]))
        {
            if (!Extension->PipeIn)
                Extension->PipeIn = Interface->Pipes[i].PipeHandle;
        }
        else if (!Extension->PipeOut)
        {
            Extension->PipeOut = Interface->Pipes[i].PipeHandle;
        }
    }
}

static NTSTATUS
SelectSetting(PDEVICE_EXTENSION Extension)
{
    NTSTATUS Status;
    PURB Urb;
    ULONG i;
    USHORT Length = (USHORT)GET_SELECT_INTERFACE_REQUEST_SIZE(max(Extension->NumberOfPipes, 1));

    Urb = ExAllocatePoolWithTag(NonPagedPool, Length, TAG_USBPRINT);
    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Urb, Length);
    Length = (USHORT)GET_SELECT_INTERFACE_REQUEST_SIZE(Extension->NumberOfPipes);
    UsbBuildSelectInterfaceRequest(Urb, Length, Extension->ConfigurationHandle, Extension->Info.bInterface, Extension->AlternateSetting);
    Urb->UrbSelectInterface.Interface.Length = (USHORT)GET_USBD_INTERFACE_SIZE(Extension->NumberOfPipes);
    Urb->UrbSelectInterface.Interface.NumberOfPipes = Extension->NumberOfPipes;
    for (i = 0; i < Extension->NumberOfPipes; i++)
        Urb->UrbSelectInterface.Interface.Pipes[i].MaximumTransferSize = MAX_TRANSFER;

    Status = SubmitUrb(Extension, Urb);
    if (NT_SUCCESS(Status))
        TakePipes(Extension, &Urb->UrbSelectInterface.Interface);
    ExFreePoolWithTag(Urb, TAG_USBPRINT);
    return Status;
}

/* How much we like a way of talking */
static ULONG
Rate(PUSB_INTERFACE_DESCRIPTOR Interface)
{
    if (Interface->bInterfaceClass != PRINTER_CLASS || Interface->bInterfaceSubClass != 1)
        return 0;
    switch (Interface->bInterfaceProtocol)
    {
        case USBPRINT_PROTOCOL_IPP:     return 3;
        case USBPRINT_PROTOCOL_TWO_WAY: return 2;
        case USBPRINT_PROTOCOL_ONE_WAY: return 1;
    }
    return 0;
}

static NTSTATUS
StartPrinter(PDEVICE_EXTENSION Extension)
{
    NTSTATUS Status;
    PUCHAR Position, End;
    PURB Urb;
    PUSB_CONFIGURATION_DESCRIPTOR Configuration;
    PUSB_INTERFACE_DESCRIPTOR Best = NULL, First, Interface, Other = NULL;
    ULONG Length;
    USB_CONFIGURATION_DESCRIPTOR Head;
    USB_DEVICE_DESCRIPTOR Device;
    USBD_INTERFACE_LIST_ENTRY List[2];

    Status = GetDescriptor(Extension, USB_DEVICE_DESCRIPTOR_TYPE, &Device, sizeof(Device));
    if (!NT_SUCCESS(Status))
        return Status;
    Extension->Info.idVendor = Device.idVendor;
    Extension->Info.idProduct = Device.idProduct;

    RtlZeroMemory(&Head, sizeof(Head));
    Status = GetDescriptor(Extension, USB_CONFIGURATION_DESCRIPTOR_TYPE, &Head, sizeof(Head));
    if (!NT_SUCCESS(Status))
        return Status;
    Length = Head.wTotalLength;
    if (Length < sizeof(Head))
        return STATUS_DEVICE_DATA_ERROR;

    Configuration = ExAllocatePoolWithTag(NonPagedPool, Length, TAG_USBPRINT);
    if (!Configuration)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Configuration, Length);
    Status = GetDescriptor(Extension, USB_CONFIGURATION_DESCRIPTOR_TYPE, Configuration, Length);
    if (!NT_SUCCESS(Status))
        goto Failure;
    Configuration->wTotalLength = (USHORT)Length;

    Position = (PUCHAR)Configuration;
    End = Position + Length;
    while (Position + sizeof(USB_COMMON_DESCRIPTOR) <= End && Position[0] >= sizeof(USB_COMMON_DESCRIPTOR) && Position + Position[0] <= End)
    {
        Interface = (PUSB_INTERFACE_DESCRIPTOR)Position;
        if (Interface->bDescriptorType == USB_INTERFACE_DESCRIPTOR_TYPE && Interface->bLength >= sizeof(*Interface) &&
            Rate(Interface) > (Best ? Rate(Best) : 0))
        {
            Best = Interface;
        }
        Position += Position[0];
    }

    if (!Best)
    {
        DPRINT1("No way to talk to this printer was found\n");
        Status = STATUS_NOT_SUPPORTED;
        goto Failure;
    }

    /* The configuration begins with the first setting of the interface, the better one is selected after that */
    First = USBD_ParseConfigurationDescriptorEx(Configuration, Configuration, Best->bInterfaceNumber, 0, -1, -1, -1);
    if (!First)
        First = Best;

    RtlZeroMemory(List, sizeof(List));
    List[0].InterfaceDescriptor = First;
    Urb = USBD_CreateConfigurationRequestEx(Configuration, List);
    if (!Urb)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Failure;
    }

    Status = SubmitUrb(Extension, Urb);
    if (NT_SUCCESS(Status))
    {
        Extension->ConfigurationHandle = Urb->UrbSelectConfiguration.ConfigurationHandle;
        TakePipes(Extension, &Urb->UrbSelectConfiguration.Interface);
    }
    ExFreePool(Urb);
    if (!NT_SUCCESS(Status))
        goto Failure;

    Extension->Info.bInterface = Best->bInterfaceNumber;
    Extension->Info.bProtocol = Best->bInterfaceProtocol;
    Extension->AlternateSetting = Best->bAlternateSetting;
    Extension->NumberOfPipes = Best->bNumEndpoints;
    if (Best != First)
    {
        Status = SelectSetting(Extension);
        if (!NT_SUCCESS(Status))
            goto Failure;
    }

    /* An IPP printer may have a second way for the drivers of its maker */
    if (Best->bInterfaceProtocol == USBPRINT_PROTOCOL_IPP)
    {
        for (Position = (PUCHAR)Configuration;
             Position + sizeof(USB_COMMON_DESCRIPTOR) <= End && Position[0] >= sizeof(USB_COMMON_DESCRIPTOR) && Position + Position[0] <= End;
             Position += Position[0])
        {
            Interface = (PUSB_INTERFACE_DESCRIPTOR)Position;
            if (Interface->bDescriptorType == USB_INTERFACE_DESCRIPTOR_TYPE && Interface->bLength >= sizeof(*Interface) &&
                Interface->bInterfaceNumber == Best->bInterfaceNumber && Interface->bInterfaceProtocol != USBPRINT_PROTOCOL_IPP &&
                Rate(Interface) > (Other ? Rate(Other) : 0))
            {
                Other = Interface;
            }
        }
        Extension->IppSetting = Best->bAlternateSetting;
        Extension->IppPipes = Best->bNumEndpoints;
        if (Other)
        {
            Extension->LanguageSetting = Other->bAlternateSetting;
            Extension->LanguagePipes = Other->bNumEndpoints;
            Extension->Info.bHasLanguage = TRUE;
        }
    }

    Extension->Info.bCanRead = (Extension->PipeIn != NULL);
    if (!Extension->PipeOut)
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Failure;
    }

    Extension->Configuration = Configuration;
    DPRINT1("USB printer %04x:%04x, interface %u, setting %u, protocol %u\n", Device.idVendor, Device.idProduct,
            Best->bInterfaceNumber, Best->bAlternateSetting, Best->bInterfaceProtocol);
    return STATUS_SUCCESS;

Failure:
    DPRINT1("USB printer %04x:%04x does not start, status %lx\n", Device.idVendor, Device.idProduct, Status);
    ExFreePoolWithTag(Configuration, TAG_USBPRINT);
    return Status;
}

/* REQUESTS FROM PROGRAMS ****************************************************/

static NTSTATUS
Complete(PIRP Irp, NTSTATUS Status, ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static NTSTATUS NTAPI
TransferCompletion(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    PDEVICE_EXTENSION Extension = DeviceObject->DeviceExtension;
    PURB Urb = Context;

    Irp->IoStatus.Information = Urb->UrbBulkOrInterruptTransfer.TransferBufferLength;
    if (NT_SUCCESS(Irp->IoStatus.Status) && !USBD_SUCCESS(Urb->UrbHeader.Status))
        Irp->IoStatus.Status = STATUS_IO_DEVICE_ERROR;
    if (!NT_SUCCESS(Irp->IoStatus.Status))
        Irp->IoStatus.Information = 0;

    if (Irp->PendingReturned)
        IoMarkIrpPending(Irp);
    ExFreePoolWithTag(Urb, TAG_USBPRINT);
    InterlockedDecrement(&Extension->Transfers);
    IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
    return STATUS_CONTINUE_COMPLETION;
}

static NTSTATUS NTAPI
DispatchReadWrite(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    BOOLEAN Read = (IoGetCurrentIrpStackLocation(Irp)->MajorFunction == IRP_MJ_READ);
    NTSTATUS Status;
    PDEVICE_EXTENSION Extension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Next;
    PURB Urb;
    ULONG Length;
    USBD_PIPE_HANDLE Pipe;

    if (Extension->IsChild)
        return Complete(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);

    Status = IoAcquireRemoveLock(&Extension->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
        return Complete(Irp, Status, 0);

    /* Counted first, so that whoever takes the printer for itself sees it */
    InterlockedIncrement(&Extension->Transfers);
    if (Extension->Owner && Extension->Owner != IoGetCurrentIrpStackLocation(Irp)->FileObject)
        Status = STATUS_DEVICE_BUSY;

    Length = Irp->MdlAddress ? MmGetMdlByteCount(Irp->MdlAddress) : 0;
    Pipe = Read ? Extension->PipeIn : Extension->PipeOut;
    if (!NT_SUCCESS(Status))
        NOTHING;
    else if (!Extension->Started || !Pipe)
        Status = STATUS_DEVICE_NOT_READY;
    else if (Length > MAX_TRANSFER)
        Status = STATUS_INVALID_PARAMETER;
    if (!NT_SUCCESS(Status) || !Length)
    {
        InterlockedDecrement(&Extension->Transfers);
        IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
        return Complete(Irp, Status, 0);
    }

    Urb = ExAllocatePoolWithTag(NonPagedPool, sizeof(struct _URB_BULK_OR_INTERRUPT_TRANSFER), TAG_USBPRINT);
    if (!Urb)
    {
        InterlockedDecrement(&Extension->Transfers);
        IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
        return Complete(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    }

    UsbBuildInterruptOrBulkTransferRequest(Urb, sizeof(struct _URB_BULK_OR_INTERRUPT_TRANSFER), Pipe, NULL, Irp->MdlAddress, Length,
                                           (Read ? USBD_TRANSFER_DIRECTION_IN : USBD_TRANSFER_DIRECTION_OUT) | USBD_SHORT_TRANSFER_OK, NULL);

    /* The caller's own request goes down, so that canceling it works */
    Next = IoGetNextIrpStackLocation(Irp);
    Next->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    Next->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_URB;
    Next->Parameters.Others.Argument1 = Urb;
    IoSetCompletionRoutineEx(DeviceObject, Irp, TransferCompletion, Urb, TRUE, TRUE, TRUE);
    IoMarkIrpPending(Irp);
    IoCallDriver(Extension->Lower, Irp);
    return STATUS_PENDING;
}

static NTSTATUS
ClassRequest(PDEVICE_EXTENSION Extension, UCHAR Request, USHORT Value, USHORT Index, PVOID Buffer, PULONG Length)
{
    NTSTATUS Status;
    PURB Urb = ExAllocatePoolWithTag(NonPagedPool, sizeof(struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST), TAG_USBPRINT);

    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    UsbBuildVendorRequest(Urb, URB_FUNCTION_CLASS_INTERFACE, sizeof(struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST),
                          *Length ? (USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK) : USBD_TRANSFER_DIRECTION_OUT,
                          0, Request, Value, Index, Buffer, NULL, *Length, NULL);
    Status = SubmitUrb(Extension, Urb);
    *Length = NT_SUCCESS(Status) ? Urb->UrbControlVendorClassRequest.TransferBufferLength : 0;
    ExFreePoolWithTag(Urb, TAG_USBPRINT);
    return Status;
}

/* Two bytes with the length, then the text: MFG:Canon;MDL:TS3300 series;... */
static NTSTATUS
GetPrinterId(PDEVICE_EXTENSION Extension, PUCHAR Id, PULONG Length)
{
    RtlZeroMemory(Id, MAX_ID);
    *Length = MAX_ID;
    return ClassRequest(Extension, 0, 0, (USHORT)((Extension->Info.bInterface << 8) | Extension->AlternateSetting), Id, Length);
}

static NTSTATUS
UseSetting(PDEVICE_EXTENSION Extension, UCHAR Setting, UCHAR Pipes)
{
    Extension->AlternateSetting = Setting;
    Extension->NumberOfPipes = Pipes;
    return SelectSetting(Extension);
}

/* The printer listens to its own language for as long as this file is open */
static NTSTATUS
TakePrinter(PDEVICE_EXTENSION Extension, PFILE_OBJECT File)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Extension->Info.bHasLanguage)
        return STATUS_NOT_SUPPORTED;

    KeWaitForSingleObject(&Extension->SettingLock, Executive, KernelMode, FALSE, NULL);
    if (Extension->Owner && Extension->Owner != File)
    {
        Status = STATUS_DEVICE_BUSY;
    }
    else if (!Extension->Owner)
    {
        InterlockedExchangePointer((PVOID*)&Extension->Owner, File);
        if (Extension->Transfers)
            Status = STATUS_DEVICE_BUSY;
        else
            Status = UseSetting(Extension, Extension->LanguageSetting, Extension->LanguagePipes);
        if (NT_SUCCESS(Status) && !Extension->PipeOut)
            Status = STATUS_NOT_SUPPORTED;
        if (!NT_SUCCESS(Status))
        {
            if (Status != STATUS_DEVICE_BUSY)
                UseSetting(Extension, Extension->IppSetting, Extension->IppPipes);
            InterlockedExchangePointer((PVOID*)&Extension->Owner, NULL);
        }
    }
    KeSetEvent(&Extension->SettingLock, IO_NO_INCREMENT, FALSE);
    return Status;
}

static NTSTATUS NTAPI
DispatchCleanup(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PDEVICE_EXTENSION Extension = DeviceObject->DeviceExtension;

    if (!Extension->IsChild && Extension->Owner && Extension->Owner == IoGetCurrentIrpStackLocation(Irp)->FileObject)
    {
        KeWaitForSingleObject(&Extension->SettingLock, Executive, KernelMode, FALSE, NULL);
        if (Extension->Started && NT_SUCCESS(IoAcquireRemoveLock(&Extension->RemoveLock, Irp)))
        {
            PipeRequest(Extension, URB_FUNCTION_ABORT_PIPE, Extension->PipeIn);
            PipeRequest(Extension, URB_FUNCTION_ABORT_PIPE, Extension->PipeOut);
            UseSetting(Extension, Extension->IppSetting, Extension->IppPipes);
            IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
        }
        InterlockedExchangePointer((PVOID*)&Extension->Owner, NULL);
        KeSetEvent(&Extension->SettingLock, IO_NO_INCREMENT, FALSE);
    }
    return Complete(Irp, STATUS_SUCCESS, 0);
}

static NTSTATUS NTAPI
DispatchDeviceControl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PDEVICE_EXTENSION Extension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;
    PUCHAR Buffer = Irp->AssociatedIrp.SystemBuffer, Id;
    ULONG Length = 0, OutLength = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    ULONG_PTR Information = 0;

    if (Extension->IsChild)
        return Complete(Irp, STATUS_INVALID_DEVICE_REQUEST, 0);

    Status = IoAcquireRemoveLock(&Extension->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
        return Complete(Irp, Status, 0);

    if (!Extension->Started)
    {
        Status = STATUS_DEVICE_NOT_READY;
        goto Done;
    }

    switch (Stack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_PAWUSB_GET_INFO:
            if (OutLength < sizeof(PAWUSB_INFO))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            RtlCopyMemory(Buffer, &Extension->Info, sizeof(PAWUSB_INFO));
            Information = sizeof(PAWUSB_INFO);
            break;

        case IOCTL_PAWUSB_OWN_LANGUAGE:
            Status = TakePrinter(Extension, Stack->FileObject);
            break;

        case IOCTL_PAWUSB_RESET:
            if (Extension->Owner && Extension->Owner != Stack->FileObject)
            {
                Status = STATUS_DEVICE_BUSY;
                break;
            }
            PipeRequest(Extension, URB_FUNCTION_ABORT_PIPE, Extension->PipeIn);
            PipeRequest(Extension, URB_FUNCTION_ABORT_PIPE, Extension->PipeOut);
            PipeRequest(Extension, URB_FUNCTION_SYNC_RESET_PIPE_AND_CLEAR_STALL, Extension->PipeIn);
            Status = PipeRequest(Extension, URB_FUNCTION_SYNC_RESET_PIPE_AND_CLEAR_STALL, Extension->PipeOut);
            break;

        case IOCTL_USBPRINT_SOFT_RESET:
            Status = ClassRequest(Extension, 2, 0, Extension->Info.bInterface, NULL, &Length);
            break;

        case IOCTL_USBPRINT_GET_LPT_STATUS:
            if (OutLength < 1)
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Length = 1;
            Status = ClassRequest(Extension, 1, 0, Extension->Info.bInterface, Buffer, &Length);
            Information = Length;
            break;

        case IOCTL_USBPRINT_GET_1284_ID:
            /* Two bytes with the length (high byte first), then the text. The caller gets it the same way */
            if (OutLength < 3)
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Id = ExAllocatePoolWithTag(NonPagedPool, MAX_ID, TAG_USBPRINT);
            if (!Id)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            Status = GetPrinterId(Extension, Id, &Length);
            if (NT_SUCCESS(Status))
            {
                Length = min(Length, OutLength);
                RtlCopyMemory(Buffer, Id, Length);
                Information = Length;
            }
            ExFreePoolWithTag(Id, TAG_USBPRINT);
            break;

        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
    }

Done:
    IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
    return Complete(Irp, Status, Information);
}

static NTSTATUS NTAPI
DispatchCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PDEVICE_EXTENSION Extension = DeviceObject->DeviceExtension;

    if (IoGetCurrentIrpStackLocation(Irp)->MajorFunction == IRP_MJ_CREATE && !Extension->IsChild && !Extension->Started)
        return Complete(Irp, STATUS_DEVICE_NOT_READY, 0);
    return Complete(Irp, STATUS_SUCCESS, 0);
}

/* THE PRINTER AS A DEVICE ***************************************************/

static BOOLEAN
GetIdField(PCSTR Id, PCSTR Short, PCSTR Long, PSTR Value, SIZE_T Size)
{
    PCSTR p = Id, Name;
    SIZE_T i, Length;

    while (p && *p)
    {
        while (*p == ' ' || *p == ';')
            p++;
        for (i = 0; i < 2; i++)
        {
            Name = i ? Long : Short;
            Length = strlen(Name);
            if (_strnicmp(p, Name, Length) || p[Length] != ':')
                continue;
            for (p += Length + 1; *p == ' '; p++);
            for (i = 0; i + 1 < Size && p[i] && p[i] != ';'; i++)
                Value[i] = p[i];
            while (i && Value[i - 1] == ' ')
                i--;
            Value[i] = 0;
            return i != 0;
        }
        p = strchr(p, ';');
    }
    Value[0] = 0;
    return FALSE;
}

/* Almost the well-known CRC-16. Found by comparing with the published names of 23 printers from Canon and HP */
static USHORT
Checksum(PCSTR Text)
{
    /* Two halves of a byte at a time. The last number of High should be 0x4400. In Windows it isn't, so the names of
       all printers in the world come from the wrong one */
    static const USHORT Low[16] = {
        0x0000, 0xC0C1, 0xC181, 0x0140, 0xC301, 0x03C0, 0x0280, 0xC241, 0xC601, 0x06C0, 0x0780, 0xC741, 0x0500, 0xC5C1, 0xC481, 0x0440 };
    static const USHORT High[16] = {
        0x0000, 0xCC01, 0xD801, 0x1400, 0xF001, 0x3C00, 0x2800, 0xE401, 0xA001, 0x6C00, 0x7800, 0xB401, 0x5000, 0x9C01, 0x8801, 0x4600 };
    UCHAR Byte;
    USHORT Sum = 0;

    for (; *Text; Text++)
    {
        Byte = (UCHAR)(*Text ^ Sum);
        Sum = (Sum >> 8) ^ Low[Byte & 15] ^ High[Byte >> 4];
    }
    return Sum;
}

/* Only letters that are allowed in the name of a device */
static VOID
CopyName(PWSTR Target, PCSTR Text, SIZE_T Count)
{
    for (; Count && *Text; Count--, Text++)
        *Target++ = (*Text <= ' ' || *Text == ',' || *Text == '\\' || *Text >= 0x7F) ? L'_' : *Text;
    *Target = 0;
}

static VOID
CreateChild(PDEVICE_EXTENSION Extension)
{
    static const WCHAR Cid[] = L"1284_CID_";
    BOOLEAN HasLanguage;
    CHAR Maker[64], Model[128], Language[100], Name[192];
    NTSTATUS Status;
    PCHILD_EXTENSION Child;
    PDEVICE_OBJECT DeviceObject;
    PUCHAR Id;
    ULONG i, Length;

    if (Extension->Child)
        return;
    Id = ExAllocatePoolWithTag(NonPagedPool, MAX_ID, TAG_USBPRINT);
    if (!Id)
        return;
    Status = GetPrinterId(Extension, Id, &Length);
    Id[MAX_ID - 1] = 0;
    if (!NT_SUCCESS(Status) || Length < 3 ||
        !GetIdField((PCSTR)Id + 2, "MFG", "MANUFACTURER", Maker, sizeof(Maker)) ||
        !GetIdField((PCSTR)Id + 2, "MDL", "MODEL", Model, sizeof(Model)))
    {
        DPRINT1("The printer doesn't say its name, status %lx\n", Status);
        ExFreePoolWithTag(Id, TAG_USBPRINT);
        return;
    }
    HasLanguage = GetIdField((PCSTR)Id + 2, "CID", "COMPATIBLE ID", Language, sizeof(Language));
    ExFreePoolWithTag(Id, TAG_USBPRINT);

    Status = IoCreateDevice(Extension->Self->DriverObject, sizeof(CHILD_EXTENSION), NULL, FILE_DEVICE_UNKNOWN,
                            FILE_DEVICE_SECURE_OPEN | FILE_AUTOGENERATED_DEVICE_NAME, FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
        return;

    Child = DeviceObject->DeviceExtension;
    RtlZeroMemory(Child, sizeof(*Child));
    Child->IsChild = TRUE;
    Child->Parent = Extension;

    /* The first 20 letters of maker and model, and a checksum of all of them */
    strcpy(Name, Maker);
    strcat(Name, Model);
    CopyName(Child->Name, Name, 20);
    i = (ULONG)wcslen(Child->Name);
    _snwprintf(Child->Name + i, RTL_NUMBER_OF(Child->Name) - 1 - i, L"%04X", Checksum(Name));
    if (HasLanguage)
    {
        wcscpy(Child->Language, Cid);
        CopyName(Child->Language + RTL_NUMBER_OF(Cid) - 1, Language, sizeof(Language));
    }

    /* Some have the maker in the model too */
    Name[0] = 0;
    if (_strnicmp(Model, Maker, strlen(Maker)))
    {
        strcpy(Name, Maker);
        strcat(Name, " ");
    }
    strcat(Name, Model);
    for (i = 0; Name[i]; i++)
        Child->Description[i] = (UCHAR)Name[i];

    DPRINT1("The printer is USBPRINT\\%S\n", Child->Name);
    DeviceObject->Flags |= DO_POWER_PAGABLE;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    Extension->Child = DeviceObject;
}

static NTSTATUS
QueryChildId(PCHILD_EXTENSION Child, PIRP Irp, BUS_QUERY_ID_TYPE Type)
{
    PWSTR Buffer, p;
    ULONG Size = 512 * sizeof(WCHAR);

    if (Type != BusQueryDeviceID && Type != BusQueryHardwareIDs && Type != BusQueryCompatibleIDs && Type != BusQueryInstanceID)
        return Irp->IoStatus.Status;

    p = Buffer = ExAllocatePoolWithTag(PagedPool, Size, TAG_USBPRINT);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Buffer, Size);

    switch (Type)
    {
        case BusQueryDeviceID:
            _snwprintf(p, 200, L"USBPRINT\\%s", Child->Name);
            break;

        case BusQueryHardwareIDs:
            p += _snwprintf(p, 200, L"USBPRINT\\%s", Child->Name) + 1;
            _snwprintf(p, 200, L"%s", Child->Name);
            break;

        case BusQueryCompatibleIDs:
            if (Child->Language[0])
            {
                p += _snwprintf(p, 200, L"USBPRINT\\%s", Child->Language) + 1;
                p += _snwprintf(p, 200, L"%s", Child->Language) + 1;
            }
            /* For our own INF, so that a printer without a maker's driver isn't an unknown device */
            _snwprintf(p, 200, L"USBPRINT\\PawOS_Printer");
            break;

        default:
            _snwprintf(p, 200, L"USB001");     /* There is one for each cable, the system makes it different from others */
            break;
    }
    Irp->IoStatus.Information = (ULONG_PTR)Buffer;
    return STATUS_SUCCESS;
}

static NTSTATUS
ChildPnp(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PCHILD_EXTENSION Child = DeviceObject->DeviceExtension;
    PDEVICE_CAPABILITIES Capabilities;
    PDEVICE_RELATIONS Relations;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PPNP_BUS_INFORMATION Bus;
    PWSTR Text;
    NTSTATUS Status = Irp->IoStatus.Status;

    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
        case IRP_MN_STOP_DEVICE:
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_SURPRISE_REMOVAL:
            Child->Gone = TRUE;
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            if (Child->Gone)
            {
                if (Child->Parent)
                    Child->Parent->Child = NULL;
                Complete(Irp, STATUS_SUCCESS, 0);
                IoDeleteDevice(DeviceObject);
                return STATUS_SUCCESS;
            }
            /* The printer is still there, and may be wanted again */
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_ID:
            Status = QueryChildId(Child, Irp, Stack->Parameters.QueryId.IdType);
            break;

        case IRP_MN_QUERY_DEVICE_TEXT:
            if (Stack->Parameters.QueryDeviceText.DeviceTextType != DeviceTextDescription)
                break;
            Text = ExAllocatePoolWithTag(PagedPool, sizeof(Child->Description), TAG_USBPRINT);
            if (!Text)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            wcscpy(Text, Child->Description);
            Irp->IoStatus.Information = (ULONG_PTR)Text;
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_CAPABILITIES:
            Capabilities = Stack->Parameters.DeviceCapabilities.Capabilities;
            Capabilities->RawDeviceOK = TRUE;
            Capabilities->SilentInstall = TRUE;
            Capabilities->SurpriseRemovalOK = TRUE;
            Capabilities->Removable = TRUE;
            Capabilities->DeviceState[PowerSystemWorking] = PowerDeviceD0;
            Capabilities->DeviceState[PowerSystemSleeping1] = PowerDeviceD3;
            Capabilities->DeviceState[PowerSystemSleeping2] = PowerDeviceD3;
            Capabilities->DeviceState[PowerSystemSleeping3] = PowerDeviceD3;
            Capabilities->DeviceState[PowerSystemHibernate] = PowerDeviceD3;
            Capabilities->DeviceState[PowerSystemShutdown] = PowerDeviceD3;
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_BUS_INFORMATION:
            Bus = ExAllocatePoolWithTag(PagedPool, sizeof(*Bus), TAG_USBPRINT);
            if (!Bus)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            Bus->BusTypeGuid = GUID_BUS_TYPE_USBPRINT;
            Bus->LegacyBusType = PNPBus;
            Bus->BusNumber = 0;
            Irp->IoStatus.Information = (ULONG_PTR)Bus;
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_DEVICE_RELATIONS:
            if (Stack->Parameters.QueryDeviceRelations.Type != TargetDeviceRelation)
                break;
            Relations = ExAllocatePoolWithTag(PagedPool, sizeof(*Relations), TAG_USBPRINT);
            if (!Relations)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            ObReferenceObject(DeviceObject);
            Relations->Count = 1;
            Relations->Objects[0] = DeviceObject;
            Irp->IoStatus.Information = (ULONG_PTR)Relations;
            Status = STATUS_SUCCESS;
            break;
    }
    return Complete(Irp, Status, Irp->IoStatus.Information);
}

/* Adds the child to what the bus and others say */
static NTSTATUS
AddChildRelation(PDEVICE_EXTENSION Extension, PIRP Irp)
{
    PDEVICE_RELATIONS Old = (PDEVICE_RELATIONS)Irp->IoStatus.Information, New;
    ULONG Count = Old ? Old->Count : 0;

    New = ExAllocatePoolWithTag(PagedPool, FIELD_OFFSET(DEVICE_RELATIONS, Objects[Count + 1]), TAG_USBPRINT);
    if (!New)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (Count)
        RtlCopyMemory(New->Objects, Old->Objects, Count * sizeof(PDEVICE_OBJECT));
    New->Count = Count;
    if (Extension->Child)
    {
        ObReferenceObject(Extension->Child);
        New->Objects[New->Count++] = Extension->Child;
    }
    if (Old)
        ExFreePool(Old);
    Irp->IoStatus.Information = (ULONG_PTR)New;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    return STATUS_SUCCESS;
}

/* PLUG AND PLAY *************************************************************/

static VOID
StopPrinter(PDEVICE_EXTENSION Extension)
{
    if (Extension->Started)
    {
        Extension->Started = FALSE;
        IoSetDeviceInterfaceState(&Extension->InterfaceName, FALSE);
    }
}

static NTSTATUS NTAPI
DispatchPnp(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PDEVICE_EXTENSION Extension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    if (Extension->IsChild)
        return ChildPnp(DeviceObject, Irp);

    Status = IoAcquireRemoveLock(&Extension->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
        return Complete(Irp, Status, 0);

    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            Status = ForwardAndWait(Extension, Irp);
            if (NT_SUCCESS(Status))
                Status = StartPrinter(Extension);
            if (NT_SUCCESS(Status))
            {
                CreateChild(Extension);
                Extension->Started = TRUE;
                IoSetDeviceInterfaceState(&Extension->InterfaceName, TRUE);
            }
            IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
            return Complete(Irp, Status, 0);

        case IRP_MN_QUERY_CAPABILITIES:
            /* Pulling the cable is fine at any time */
            Stack->Parameters.DeviceCapabilities.Capabilities->SurpriseRemovalOK = TRUE;
            Status = ForwardAndWait(Extension, Irp);
            Stack->Parameters.DeviceCapabilities.Capabilities->SurpriseRemovalOK = TRUE;
            IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
            return Complete(Irp, Status, Irp->IoStatus.Information);

        case IRP_MN_QUERY_DEVICE_RELATIONS:
            if (Stack->Parameters.QueryDeviceRelations.Type != BusRelations)
                break;
            Status = AddChildRelation(Extension, Irp);
            if (!NT_SUCCESS(Status))
            {
                IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
                return Complete(Irp, Status, Irp->IoStatus.Information);
            }
            break;

        case IRP_MN_SURPRISE_REMOVAL:
            if (Extension->Child)
                ((PCHILD_EXTENSION)Extension->Child->DeviceExtension)->Gone = TRUE;
            /* Fall through */
        case IRP_MN_STOP_DEVICE:
            StopPrinter(Extension);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            StopPrinter(Extension);
            IoReleaseRemoveLockAndWait(&Extension->RemoveLock, Irp);
            /* The system has removed the child before */
            if (Extension->Child)
            {
                ((PCHILD_EXTENSION)Extension->Child->DeviceExtension)->Parent = NULL;
                IoDeleteDevice(Extension->Child);
                Extension->Child = NULL;
            }
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Extension->Lower, Irp);
            IoDetachDevice(Extension->Lower);
            RtlFreeUnicodeString(&Extension->InterfaceName);
            if (Extension->Configuration)
                ExFreePoolWithTag(Extension->Configuration, TAG_USBPRINT);
            IoDeleteDevice(DeviceObject);
            return Status;

        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(Extension->Lower, Irp);
    IoReleaseRemoveLock(&Extension->RemoveLock, Irp);
    return Status;
}

static NTSTATUS NTAPI
DispatchPower(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PDEVICE_EXTENSION Extension = DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    if (Extension->IsChild)
    {
        UCHAR Minor = IoGetCurrentIrpStackLocation(Irp)->MinorFunction;

        return Complete(Irp, (Minor == IRP_MN_SET_POWER || Minor == IRP_MN_QUERY_POWER) ? STATUS_SUCCESS : Irp->IoStatus.Status, 0);
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Extension->Lower, Irp);
}

static NTSTATUS NTAPI
DispatchForward(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PDEVICE_EXTENSION Extension = DeviceObject->DeviceExtension;

    if (Extension->IsChild)
        return Complete(Irp, Irp->IoStatus.Status, Irp->IoStatus.Information);
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Extension->Lower, Irp);
}

static NTSTATUS NTAPI
AddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT Pdo)
{
    NTSTATUS Status;
    PDEVICE_EXTENSION Extension;
    PDEVICE_OBJECT DeviceObject;

    Status = IoCreateDevice(DriverObject, sizeof(DEVICE_EXTENSION), NULL, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Extension = DeviceObject->DeviceExtension;
    RtlZeroMemory(Extension, sizeof(*Extension));
    Extension->Self = DeviceObject;
    Extension->Pdo = Pdo;
    IoInitializeRemoveLock(&Extension->RemoveLock, TAG_USBPRINT, 0, 0);
    KeInitializeEvent(&Extension->SettingLock, SynchronizationEvent, TRUE);

    Status = IoRegisterDeviceInterface(Pdo, &GUID_DEVINTERFACE_USBPRINT, NULL, &Extension->InterfaceName);
    if (!NT_SUCCESS(Status))
    {
        IoDeleteDevice(DeviceObject);
        return Status;
    }

    Extension->Lower = IoAttachDeviceToDeviceStack(DeviceObject, Pdo);
    if (!Extension->Lower)
    {
        RtlFreeUnicodeString(&Extension->InterfaceName);
        IoDeleteDevice(DeviceObject);
        return STATUS_NO_SUCH_DEVICE;
    }

    DeviceObject->Flags |= DO_DIRECT_IO | DO_POWER_PAGABLE;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID NTAPI
Unload(PDRIVER_OBJECT DriverObject)
{
}

NTSTATUS NTAPI
DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    DriverObject->DriverUnload = Unload;
    DriverObject->DriverExtension->AddDevice = AddDevice;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = DispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = DispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = DispatchCleanup;
    DriverObject->MajorFunction[IRP_MJ_READ] = DispatchReadWrite;
    DriverObject->MajorFunction[IRP_MJ_WRITE] = DispatchReadWrite;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DispatchDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = DispatchPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = DispatchPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = DispatchForward;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = DispatchForward;
    return STATUS_SUCCESS;
}
