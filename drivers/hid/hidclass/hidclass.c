/*
 * PROJECT:     ReactOS Universal Serial Bus Human Interface Device Driver
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        drivers/hid/hidclass/hidclass.c
 * PURPOSE:     HID Class Driver
 * PROGRAMMERS:
 *              Michael Martin (michael.martin@reactos.org)
 *              Johannes Anderwald (johannes.anderwald@reactos.org)
 */

#include "precomp.h"

#define NDEBUG
#include <debug.h>

static LPWSTR ClientIdentificationAddress = L"HIDCLASS";
static ULONG HidClassDeviceNumber = 0;

NTSTATUS
NTAPI
DllInitialize(
    IN PUNICODE_STRING RegistryPath)
{
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
DllUnload(VOID)
{
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
HidClassAddDevice(
    IN PDRIVER_OBJECT DriverObject,
    IN PDEVICE_OBJECT PhysicalDeviceObject)
{
    WCHAR CharDeviceName[64];
    NTSTATUS Status;
    UNICODE_STRING DeviceName;
    PDEVICE_OBJECT NewDeviceObject;
    PHIDCLASS_FDO_EXTENSION FDODeviceExtension;
    ULONG DeviceExtensionSize;
    PHIDCLASS_DRIVER_EXTENSION DriverExtension;

    /* increment device number */
    InterlockedIncrement((PLONG)&HidClassDeviceNumber);

    /* construct device name */
    _swprintf(CharDeviceName, L"\\Device\\_HID%08x", HidClassDeviceNumber);

    /* initialize device name */
    RtlInitUnicodeString(&DeviceName, CharDeviceName);

    /* get driver object extension */
    DriverExtension = IoGetDriverObjectExtension(DriverObject, ClientIdentificationAddress);
    if (!DriverExtension)
    {
        /* device removed */
        ASSERT(FALSE);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    /* calculate device extension size */
    DeviceExtensionSize = sizeof(HIDCLASS_FDO_EXTENSION) + DriverExtension->DeviceExtensionSize;

    /* now create the device */
    Status = IoCreateDevice(DriverObject, DeviceExtensionSize, &DeviceName, FILE_DEVICE_UNKNOWN, 0, FALSE, &NewDeviceObject);
    if (!NT_SUCCESS(Status))
    {
        /* failed to create device object */
        ASSERT(FALSE);
        return Status;
    }

    /* get device extension */
    FDODeviceExtension = NewDeviceObject->DeviceExtension;

    /* zero device extension */
    RtlZeroMemory(FDODeviceExtension, sizeof(HIDCLASS_FDO_EXTENSION));
    FDODeviceExtension->DeviceObject = NewDeviceObject;
    FDODeviceExtension->UseCount = 1;
    KeInitializeEvent(&FDODeviceExtension->UnusedEvent, NotificationEvent, FALSE);
    HidClassReader_Init(FDODeviceExtension);

    /* initialize device extension */
    FDODeviceExtension->Common.IsFDO = TRUE;
    FDODeviceExtension->Common.DriverExtension = DriverExtension;
    FDODeviceExtension->Common.HidDeviceExtension.PhysicalDeviceObject = PhysicalDeviceObject;
    FDODeviceExtension->Common.HidDeviceExtension.MiniDeviceExtension = (PVOID)((ULONG_PTR)FDODeviceExtension + sizeof(HIDCLASS_FDO_EXTENSION));
    FDODeviceExtension->Common.HidDeviceExtension.NextDeviceObject = IoAttachDeviceToDeviceStack(NewDeviceObject, PhysicalDeviceObject);
    if (FDODeviceExtension->Common.HidDeviceExtension.NextDeviceObject == NULL)
    {
        /* no PDO */
        IoDeleteDevice(NewDeviceObject);
        DPRINT1("[HIDCLASS] failed to attach to device stack\n");
        return STATUS_DEVICE_REMOVED;
    }

    /* sanity check */
    ASSERT(FDODeviceExtension->Common.HidDeviceExtension.NextDeviceObject);

    /* increment stack size */
    NewDeviceObject->StackSize++;

    /* init device object */
    NewDeviceObject->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    NewDeviceObject->Flags  &= ~DO_DEVICE_INITIALIZING;

    /* now call driver provided add device routine */
    ASSERT(DriverExtension->AddDevice != 0);
    Status = DriverExtension->AddDevice(DriverObject, NewDeviceObject);
    if (!NT_SUCCESS(Status))
    {
        /* failed */
        DPRINT1("HIDCLASS: AddDevice failed with %x\n", Status);
        IoDetachDevice(FDODeviceExtension->Common.HidDeviceExtension.NextDeviceObject);
        IoDeleteDevice(NewDeviceObject);
        return Status;
    }

    /* succeeded */
    return Status;
}

VOID
NTAPI
HidClassDriverUnload(
    IN PDRIVER_OBJECT DriverObject)
{
    PHIDCLASS_DRIVER_EXTENSION DriverExtension;

    DriverExtension = IoGetDriverObjectExtension(DriverObject, ClientIdentificationAddress);
    if (DriverExtension && DriverExtension->DriverUnload)
        DriverExtension->DriverUnload(DriverObject);
}

NTSTATUS
NTAPI
HidClass_Create(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PHIDCLASS_COMMON_DEVICE_EXTENSION CommonDeviceExtension = DeviceObject->DeviceExtension;
    PHIDCLASS_PDO_DEVICE_EXTENSION Pdo = DeviceObject->DeviceExtension;
    PHIDCLASS_FILEOP_CONTEXT Context = NULL;
    NTSTATUS Status;
    KIRQL OldIrql;

    /* only collections can be opened */
    if (CommonDeviceExtension->IsFDO || !IoStack->FileObject)
    {
        Status = STATUS_UNSUCCESSFUL;
        goto Complete;
    }

    Context = ExAllocatePoolWithTag(NonPagedPool, sizeof(HIDCLASS_FILEOP_CONTEXT), HIDCLASS_TAG);
    if (!Context)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Complete;
    }

    RtlZeroMemory(Context, sizeof(HIDCLASS_FILEOP_CONTEXT));
    Context->DeviceExtension = Pdo;
    InitializeListHead(&Context->WaitingReads);
    /* what the kernel has already checked and granted is no longer among the desired ones */
    Context->DesiredAccess = IoStack->Parameters.Create.SecurityContext->DesiredAccess |
                             IoStack->Parameters.Create.SecurityContext->AccessState->PreviouslyGrantedAccess;
    Context->ShareAccess = IoStack->Parameters.Create.ShareAccess;

    /* a handle that can neither read nor write only asks questions, and is always welcome */
    Context->Counted = (Context->DesiredAccess & (FILE_READ_DATA | FILE_WRITE_DATA |
                                                  GENERIC_READ | GENERIC_WRITE | GENERIC_ALL)) != 0;

    Status = HidClass_CreateQueue(Context, HIDCLASS_DEFAULT_REPORTS);
    if (!NT_SUCCESS(Status))
        goto Complete;

    if (!HidClass_AcquireDevice(Pdo))
    {
        Status = STATUS_DEVICE_NOT_CONNECTED;
        goto Complete;
    }

    KeAcquireSpinLock(&Pdo->Lock, &OldIrql);
    if (Context->Counted &&
        (Pdo->BlockOpenCount ||
         (Pdo->OpenCount && Context->ShareAccess == 0) ||
         (Pdo->BlockReadCount && (Context->DesiredAccess & FILE_READ_DATA)) ||
         (Pdo->BlockWriteCount && (Context->DesiredAccess & FILE_WRITE_DATA)) ||
         (Pdo->OpenReadCount && !(Context->ShareAccess & FILE_SHARE_READ)) ||
         (Pdo->OpenWriteCount && !(Context->ShareAccess & FILE_SHARE_WRITE))))
    {
        KeReleaseSpinLock(&Pdo->Lock, OldIrql);
        HidClass_ReleaseDevice(Pdo->FDODeviceExtension);
        DPRINT("[HIDCLASS] Failing opening due to sharing violation\n");
        Status = STATUS_SHARING_VIOLATION;
        goto Complete;
    }

    if (Context->Counted)
    {
        Pdo->OpenCount++;
        if (Context->ShareAccess == 0)
            Pdo->BlockOpenCount++;
        if (!(Context->ShareAccess & FILE_SHARE_READ))
            Pdo->BlockReadCount++;
        if (!(Context->ShareAccess & FILE_SHARE_WRITE))
            Pdo->BlockWriteCount++;
        if (Context->DesiredAccess & FILE_READ_DATA)
            Pdo->OpenReadCount++;
        if (Context->DesiredAccess & FILE_WRITE_DATA)
            Pdo->OpenWriteCount++;
    }
    InsertTailList(&Pdo->OpenHandles, &Context->Link);
    IoStack->FileObject->FsContext = Context;
    KeReleaseSpinLock(&Pdo->Lock, OldIrql);

    if (Context->Counted)
        HidClassReader_Start(Pdo->FDODeviceExtension);
    HidClass_ReleaseDevice(Pdo->FDODeviceExtension);
    Context = NULL;

Complete:
    if (Context)
    {
        if (Context->Queue)
            ExFreePoolWithTag(Context->Queue, HIDCLASS_TAG);
        ExFreePoolWithTag(Context, HIDCLASS_TAG);
    }
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

NTSTATUS
NTAPI
HidClass_Cleanup(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PHIDCLASS_COMMON_DEVICE_EXTENSION CommonDeviceExtension = DeviceObject->DeviceExtension;

    if (!CommonDeviceExtension->IsFDO && IoStack->FileObject && IoStack->FileObject->FsContext)
        HidClass_CancelHandle(IoStack->FileObject->FsContext);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
HidClass_Close(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PHIDCLASS_COMMON_DEVICE_EXTENSION CommonDeviceExtension = DeviceObject->DeviceExtension;
    PHIDCLASS_PDO_DEVICE_EXTENSION Pdo = DeviceObject->DeviceExtension;
    PHIDCLASS_FILEOP_CONTEXT Context;
    KIRQL OldIrql;

    if (!CommonDeviceExtension->IsFDO && IoStack->FileObject && IoStack->FileObject->FsContext)
    {
        Context = IoStack->FileObject->FsContext;
        HidClass_CancelHandle(Context);

        KeAcquireSpinLock(&Pdo->Lock, &OldIrql);
        IoStack->FileObject->FsContext = NULL;
        RemoveEntryList(&Context->Link);
        if (Context->Counted)
        {
            Pdo->OpenCount--;
            if (Context->ShareAccess == 0)
                Pdo->BlockOpenCount--;
            if (!(Context->ShareAccess & FILE_SHARE_READ))
                Pdo->BlockReadCount--;
            if (!(Context->ShareAccess & FILE_SHARE_WRITE))
                Pdo->BlockWriteCount--;
            if (Context->DesiredAccess & FILE_READ_DATA)
                Pdo->OpenReadCount--;
            if (Context->DesiredAccess & FILE_WRITE_DATA)
                Pdo->OpenWriteCount--;
        }
        KeReleaseSpinLock(&Pdo->Lock, OldIrql);

        ExFreePoolWithTag(Context->Queue, HIDCLASS_TAG);
        ExFreePoolWithTag(Context, HIDCLASS_TAG);
    }

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

/*
 * Sends one request to the minidriver and waits for the answer.
 * Buffer and OutputLength mean what the request says they mean, see hidport.h.
 */
static NTSTATUS
HidClass_AskMinidriver(
    IN PHIDCLASS_PDO_DEVICE_EXTENSION Pdo,
    IN ULONG IoControlCode,
    IN PVOID Buffer,
    IN ULONG InputLength,
    IN ULONG OutputLength,
    IN PVOID Type3Input,
    OUT PULONG_PTR Information)
{
    PHIDCLASS_FDO_EXTENSION Fdo;
    PIO_STACK_LOCATION IoStack;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;
    KEVENT Event;
    PIRP Irp;

    *Information = 0;
    if (!HidClass_AcquireDevice(Pdo))
        return STATUS_DEVICE_NOT_CONNECTED;
    Fdo = Pdo->FDODeviceExtension;

    Irp = IoAllocateIrp(Fdo->DeviceObject->StackSize, FALSE);
    if (!Irp)
    {
        HidClass_ReleaseDevice(Fdo);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Irp->UserBuffer = Buffer;
    IoStack = IoGetNextIrpStackLocation(Irp);
    IoStack->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    IoStack->Parameters.DeviceIoControl.IoControlCode = IoControlCode;
    IoStack->Parameters.DeviceIoControl.InputBufferLength = InputLength;
    IoStack->Parameters.DeviceIoControl.OutputBufferLength = OutputLength;
    IoStack->Parameters.DeviceIoControl.Type3InputBuffer = Type3Input;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoSetCompletionRoutine(Irp, HidClassFDO_DispatchRequestSynchronousCompletion, &Event, TRUE, TRUE, TRUE);
    HidClassFDO_DispatchRequest(Fdo->DeviceObject, Irp);

    /* a device that doesn't answer must not take the program down with it */
    Timeout.QuadPart = -10000000LL * HIDCLASS_REQUEST_SECONDS;
    if (KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, &Timeout) == STATUS_TIMEOUT)
    {
        IoCancelIrp(Irp);
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    }
    Status = Irp->IoStatus.Status;
    *Information = Irp->IoStatus.Information;

    IoFreeIrp(Irp);
    HidClass_ReleaseDevice(Fdo);
    return Status;
}

/*
 * Sends or asks for one whole report. Report[0] is the report number, or 0 for a
 * device that doesn't number its reports; that 0 is ours and never goes to the device.
 */
static NTSTATUS
HidClass_TransferReport(
    IN PHIDCLASS_PDO_DEVICE_EXTENSION Pdo,
    IN ULONG IoControlCode,
    IN HIDP_REPORT_TYPE Type,
    IN UCHAR ReportId,
    IN OUT PUCHAR Report,
    IN ULONG Length,
    OUT PULONG_PTR Information)
{
    PHIDP_REPORT_IDS Description;
    PHID_XFER_PACKET Packet;
    ULONG ReportLength, Skip;
    NTSTATUS Status;
    BOOLEAN Input = (IoControlCode == IOCTL_HID_GET_FEATURE || IoControlCode == IOCTL_HID_GET_INPUT_REPORT);

    *Information = 0;
    if (!Report)
        return STATUS_INSUFFICIENT_RESOURCES;

    Description = HidClassPDO_GetReportDescriptionByReportID(&Pdo->Common.DeviceDescription, ReportId);
    if (!Description || Description->CollectionNumber != Pdo->CollectionNumber)
        return STATUS_INVALID_PARAMETER;

    ReportLength = Type == HidP_Input ? Description->InputLength :
                   Type == HidP_Output ? Description->OutputLength : Description->FeatureLength;
    Skip = ReportId ? 0 : 1;
    if (!ReportLength || Length < ReportLength + Skip)
        return STATUS_INVALID_PARAMETER;

    /* the minidriver gets a buffer of ours, it may hand it on to the hardware */
    Packet = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Packet) + ReportLength, HIDCLASS_TAG);
    if (!Packet)
        return STATUS_INSUFFICIENT_RESOURCES;

    Packet->reportBuffer = (PUCHAR)(Packet + 1);
    if (Input)
    {
        RtlZeroMemory(Packet->reportBuffer, ReportLength);
        Packet->reportBuffer[0] = ReportId;
    }
    else
    {
        RtlCopyMemory(Packet->reportBuffer, Report + Skip, ReportLength);
    }
    Packet->reportBufferLen = ReportLength;
    Packet->reportId = ReportId;

    Status = HidClass_AskMinidriver(Pdo,
                                    IoControlCode,
                                    Packet,
                                    Input ? 0 : sizeof(*Packet),
                                    Input ? sizeof(*Packet) : 0,
                                    NULL,
                                    Information);
    if (NT_SUCCESS(Status) && Input)
    {
        *Information = min(*Information, ReportLength);
        Report[0] = ReportId;
        RtlCopyMemory(Report + Skip, Packet->reportBuffer, *Information);
        *Information += Skip;
    }
    else
    {
        *Information = NT_SUCCESS(Status) ? Length : 0;
    }

    ExFreePoolWithTag(Packet, HIDCLASS_TAG);
    return Status;
}

NTSTATUS
NTAPI
HidClass_Write(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PUCHAR Report = NULL;
    ULONG_PTR Information = 0;
    NTSTATUS Status;

    /*
     * This waits until the report is out, also for an overlapped write. It takes a
     * few milliseconds at most, and keeps reports in order.
     */
    if (IoStack->Parameters.Write.Length && Irp->MdlAddress)
        Report = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);

    if (!Report)
        Status = STATUS_INVALID_PARAMETER;
    else
        Status = HidClass_TransferReport(DeviceObject->DeviceExtension,
                                         IOCTL_HID_WRITE_REPORT,
                                         HidP_Output,
                                         Report[0],
                                         Report,
                                         IoStack->Parameters.Write.Length,
                                         &Information);

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static NTSTATUS
HidClass_GetString(
    IN PHIDCLASS_PDO_DEVICE_EXTENSION Pdo,
    IN ULONG IoControlCode,
    IN ULONG StringId,
    IN PIRP Irp,
    IN ULONG Length,
    OUT PULONG_PTR Information)
{
    PWCHAR Target, String;
    NTSTATUS Status;

    *Information = 0;
    if (!Length || !Irp->MdlAddress)
        return STATUS_INVALID_PARAMETER;
    Target = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
    if (!Target)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* USB strings have at most 126 characters; a buffer of our own is never too small for the minidriver */
    String = ExAllocatePoolWithTag(NonPagedPool, HIDCLASS_STRING_BYTES, HIDCLASS_TAG);
    if (!String)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(String, HIDCLASS_STRING_BYTES);

    Status = HidClass_AskMinidriver(Pdo,
                                    IoControlCode,
                                    String,
                                    sizeof(ULONG),
                                    HIDCLASS_STRING_BYTES - sizeof(WCHAR),
                                    ULongToPtr(StringId | (0x0409 << 16)),
                                    Information);
    if (NT_SUCCESS(Status))
    {
        *Information = (wcslen(String) + 1) * sizeof(WCHAR);
        if (*Information > Length)
        {
            Status = STATUS_INVALID_BUFFER_SIZE;
            *Information = 0;
        }
        else
        {
            RtlCopyMemory(Target, String, *Information);
        }
    }

    ExFreePoolWithTag(String, HIDCLASS_TAG);
    return Status;
}

NTSTATUS
NTAPI
HidClass_DeviceControl(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PHIDCLASS_COMMON_DEVICE_EXTENSION CommonDeviceExtension = DeviceObject->DeviceExtension;
    PHIDCLASS_PDO_DEVICE_EXTENSION Pdo = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    ULONG InputLength = IoStack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputLength = IoStack->Parameters.DeviceIoControl.OutputBufferLength;
    ULONG IoControlCode = IoStack->Parameters.DeviceIoControl.IoControlCode;
    PVOID SystemBuffer = Irp->AssociatedIrp.SystemBuffer;
    PHIDCLASS_FILEOP_CONTEXT Context = IoStack->FileObject ? IoStack->FileObject->FsContext : NULL;
    PHID_COLLECTION_INFORMATION CollectionInformation;
    PHIDP_COLLECTION_DESC CollectionDescription;
    ULONG_PTR Information = 0;
    PUCHAR Report;
    NTSTATUS Status;

    if (CommonDeviceExtension->IsFDO)
    {
        DPRINT1("[HIDCLASS] DeviceControl Irp for FDO arrived\n");
        Status = STATUS_INVALID_PARAMETER_1;
        goto Complete;
    }

    CollectionDescription = HidClassPDO_GetCollectionDescription(&CommonDeviceExtension->DeviceDescription,
                                                                 Pdo->CollectionNumber);
    ASSERT(CollectionDescription);

    switch (IoControlCode)
    {
        case IOCTL_HID_GET_COLLECTION_INFORMATION:
        {
            if (OutputLength < sizeof(HID_COLLECTION_INFORMATION))
            {
                Status = STATUS_INVALID_BUFFER_SIZE;
                break;
            }

            CollectionInformation = SystemBuffer;
            RtlZeroMemory(CollectionInformation, sizeof(HID_COLLECTION_INFORMATION));
            CollectionInformation->DescriptorSize = CollectionDescription->PreparsedDataLength;
            CollectionInformation->Polled = CommonDeviceExtension->DriverExtension->DevicesArePolled;
            CollectionInformation->VendorID = CommonDeviceExtension->Attributes.VendorID;
            CollectionInformation->ProductID = CommonDeviceExtension->Attributes.ProductID;
            CollectionInformation->VersionNumber = CommonDeviceExtension->Attributes.VersionNumber;
            Information = sizeof(HID_COLLECTION_INFORMATION);
            Status = STATUS_SUCCESS;
            break;
        }
        case IOCTL_HID_GET_COLLECTION_DESCRIPTOR:
        {
            if (OutputLength < CollectionDescription->PreparsedDataLength)
            {
                Status = STATUS_INVALID_BUFFER_SIZE;
                break;
            }

            /* METHOD_NEITHER: this is the caller's own pointer */
            Status = STATUS_SUCCESS;
            _SEH2_TRY
            {
                if (Irp->RequestorMode != KernelMode)
                    ProbeForWrite(Irp->UserBuffer, CollectionDescription->PreparsedDataLength, 1);
                RtlCopyMemory(Irp->UserBuffer,
                              CollectionDescription->PreparsedData,
                              CollectionDescription->PreparsedDataLength);
                Information = CollectionDescription->PreparsedDataLength;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;
            break;
        }
        case IOCTL_HID_FLUSH_QUEUE:
        {
            if (Context)
                HidClass_FlushQueue(Context);
            Status = Context ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
            break;
        }
        case IOCTL_GET_NUM_DEVICE_INPUT_BUFFERS:
        {
            if (!Context || OutputLength < sizeof(ULONG))
            {
                Status = STATUS_INVALID_BUFFER_SIZE;
                break;
            }
            *(PULONG)SystemBuffer = Context->QueueSize;
            Information = sizeof(ULONG);
            Status = STATUS_SUCCESS;
            break;
        }
        case IOCTL_SET_NUM_DEVICE_INPUT_BUFFERS:
        {
            if (!Context || InputLength < sizeof(ULONG))
                Status = STATUS_INVALID_BUFFER_SIZE;
            else
                Status = HidClass_CreateQueue(Context, *(PULONG)SystemBuffer);
            break;
        }
        case IOCTL_HID_GET_FEATURE:
        case IOCTL_HID_GET_INPUT_REPORT:
        {
            if (!OutputLength || !Irp->MdlAddress)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            Report = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);

            /* the report number comes first in the buffer; some callers only pass it one way */
            Status = HidClass_TransferReport(Pdo,
                                             IoControlCode,
                                             IoControlCode == IOCTL_HID_GET_FEATURE ? HidP_Feature : HidP_Input,
                                             InputLength ? *(PUCHAR)SystemBuffer : (Report ? Report[0] : 0),
                                             Report,
                                             OutputLength,
                                             &Information);
            break;
        }
        case IOCTL_HID_SET_FEATURE:
        case IOCTL_HID_SET_OUTPUT_REPORT:
        {
            if (!InputLength)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            Report = SystemBuffer;
            Status = HidClass_TransferReport(Pdo,
                                             IoControlCode,
                                             IoControlCode == IOCTL_HID_SET_FEATURE ? HidP_Feature : HidP_Output,
                                             Report[0],
                                             Report,
                                             InputLength,
                                             &Information);
            Information = 0;
            break;
        }
        case IOCTL_HID_GET_MANUFACTURER_STRING:
            Status = HidClass_GetString(Pdo, IOCTL_HID_GET_STRING, HID_STRING_ID_IMANUFACTURER, Irp, OutputLength, &Information);
            break;
        case IOCTL_HID_GET_PRODUCT_STRING:
            Status = HidClass_GetString(Pdo, IOCTL_HID_GET_STRING, HID_STRING_ID_IPRODUCT, Irp, OutputLength, &Information);
            break;
        case IOCTL_HID_GET_SERIALNUMBER_STRING:
            Status = HidClass_GetString(Pdo, IOCTL_HID_GET_STRING, HID_STRING_ID_ISERIALNUMBER, Irp, OutputLength, &Information);
            break;
        case IOCTL_HID_GET_INDEXED_STRING:
        {
            if (InputLength < sizeof(ULONG))
                Status = STATUS_INVALID_BUFFER_SIZE;
            else
                Status = HidClass_GetString(Pdo, IOCTL_HID_GET_INDEXED_STRING, *(PULONG)SystemBuffer & 0xFF, Irp, OutputLength, &Information);
            break;
        }
        default:
        {
            DPRINT1("[HIDCLASS] DeviceControl IoControlCode 0x%x not implemented\n", IoControlCode);
            Status = STATUS_NOT_SUPPORTED;
            break;
        }
    }

Complete:
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

NTSTATUS
NTAPI
HidClass_InternalDeviceControl(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    DPRINT1("[HIDCLASS] InternalDeviceControl IoControlCode 0x%x not implemented\n",
            IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode);
    Irp->IoStatus.Status = STATUS_NOT_IMPLEMENTED;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
HidClass_Power(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PHIDCLASS_COMMON_DEVICE_EXTENSION CommonDeviceExtension;
    CommonDeviceExtension = DeviceObject->DeviceExtension;

    if (CommonDeviceExtension->IsFDO)
    {
        IoCopyCurrentIrpStackLocationToNext(Irp);
        return HidClassFDO_DispatchRequest(DeviceObject, Irp);
    }
    else
    {
        Irp->IoStatus.Status = STATUS_SUCCESS;
        PoStartNextPowerIrp(Irp);
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
}

NTSTATUS
NTAPI
HidClass_PnP(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PHIDCLASS_COMMON_DEVICE_EXTENSION CommonDeviceExtension;

    //
    // get common device extension
    //
    CommonDeviceExtension = DeviceObject->DeviceExtension;

    //
    // check type of device object
    //
    if (CommonDeviceExtension->IsFDO)
    {
        //
        // handle request
        //
        return HidClassFDO_PnP(DeviceObject, Irp);
    }
    else
    {
        //
        // handle request
        //
        return HidClassPDO_PnP(DeviceObject, Irp);
    }
}

NTSTATUS
NTAPI
HidClass_DispatchDefault(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PHIDCLASS_COMMON_DEVICE_EXTENSION CommonDeviceExtension;

    //
    // get common device extension
    //
    CommonDeviceExtension = DeviceObject->DeviceExtension;

    if (!CommonDeviceExtension->IsFDO)
    {
        /* nothing below a collection to ask */
        NTSTATUS Status = Irp->IoStatus.Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    //
    // skip current irp stack location
    //
    IoSkipCurrentIrpStackLocation(Irp);

    //
    // dispatch to lower device object
    //
    return IoCallDriver(CommonDeviceExtension->HidDeviceExtension.NextDeviceObject, Irp);
}

NTSTATUS
NTAPI
HidClassDispatch(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PIO_STACK_LOCATION IoStack;

    //
    // get current stack location
    //
    IoStack = IoGetCurrentIrpStackLocation(Irp);
    DPRINT("[HIDCLASS] Dispatch Major %x Minor %x\n", IoStack->MajorFunction, IoStack->MinorFunction);

    //
    // dispatch request based on major function
    //
    switch (IoStack->MajorFunction)
    {
        case IRP_MJ_CREATE:
            return HidClass_Create(DeviceObject, Irp);
        case IRP_MJ_CLOSE:
            return HidClass_Close(DeviceObject, Irp);
        case IRP_MJ_CLEANUP:
            return HidClass_Cleanup(DeviceObject, Irp);
        case IRP_MJ_READ:
            return HidClass_Read(DeviceObject, Irp);
        case IRP_MJ_WRITE:
            return HidClass_Write(DeviceObject, Irp);
        case IRP_MJ_DEVICE_CONTROL:
            return HidClass_DeviceControl(DeviceObject, Irp);
        case IRP_MJ_INTERNAL_DEVICE_CONTROL:
           return HidClass_InternalDeviceControl(DeviceObject, Irp);
        case IRP_MJ_POWER:
            return HidClass_Power(DeviceObject, Irp);
        case IRP_MJ_PNP:
            return HidClass_PnP(DeviceObject, Irp);
        default:
            return HidClass_DispatchDefault(DeviceObject, Irp);
    }
}

NTSTATUS
NTAPI
HidRegisterMinidriver(
    IN PHID_MINIDRIVER_REGISTRATION MinidriverRegistration)
{
    NTSTATUS Status;
    PHIDCLASS_DRIVER_EXTENSION DriverExtension;

    /* check if the version matches */
    if (MinidriverRegistration->Revision > HID_REVISION)
    {
        /* revision mismatch */
        ASSERT(FALSE);
        return STATUS_REVISION_MISMATCH;
    }

    /* now allocate the driver object extension */
    Status = IoAllocateDriverObjectExtension(MinidriverRegistration->DriverObject,
                                             ClientIdentificationAddress,
                                             sizeof(HIDCLASS_DRIVER_EXTENSION),
                                             (PVOID *)&DriverExtension);
    if (!NT_SUCCESS(Status))
    {
        /* failed to allocate driver extension */
        ASSERT(FALSE);
        return Status;
    }

    /* zero driver extension */
    RtlZeroMemory(DriverExtension, sizeof(HIDCLASS_DRIVER_EXTENSION));

    /* init driver extension */
    DriverExtension->DriverObject = MinidriverRegistration->DriverObject;
    DriverExtension->DeviceExtensionSize = MinidriverRegistration->DeviceExtensionSize;
    DriverExtension->DevicesArePolled = MinidriverRegistration->DevicesArePolled;
    DriverExtension->AddDevice = MinidriverRegistration->DriverObject->DriverExtension->AddDevice;
    DriverExtension->DriverUnload = MinidriverRegistration->DriverObject->DriverUnload;

    /* copy driver dispatch routines */
    RtlCopyMemory(DriverExtension->MajorFunction,
                  MinidriverRegistration->DriverObject->MajorFunction,
                  sizeof(PDRIVER_DISPATCH) * (IRP_MJ_MAXIMUM_FUNCTION + 1));

    /* initialize lock */
    KeInitializeSpinLock(&DriverExtension->Lock);

    /* now replace dispatch routines */
    DriverExtension->DriverObject->DriverExtension->AddDevice = HidClassAddDevice;
    DriverExtension->DriverObject->DriverUnload = HidClassDriverUnload;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_CREATE] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_CLOSE] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_CLEANUP] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_READ] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_WRITE] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_POWER] = HidClassDispatch;
    DriverExtension->DriverObject->MajorFunction[IRP_MJ_PNP] = HidClassDispatch;

    /* done */
    return STATUS_SUCCESS;
}
