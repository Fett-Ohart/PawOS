#ifndef _HIDCLASS_PCH_
#define _HIDCLASS_PCH_

#define _HIDPI_NO_FUNCTION_MACROS_
#include <wdm.h>
#include <hidpddi.h>
#include <stdio.h>
#include <hidport.h>
#include <pseh/pseh2.h>

#define HIDCLASS_TAG 'CdiH'

typedef struct
{
    PDRIVER_OBJECT DriverObject;
    ULONG DeviceExtensionSize;
    BOOLEAN DevicesArePolled;
    PDRIVER_DISPATCH MajorFunction[IRP_MJ_MAXIMUM_FUNCTION + 1];
    PDRIVER_ADD_DEVICE AddDevice;
    PDRIVER_UNLOAD DriverUnload;
    KSPIN_LOCK Lock;

} HIDCLASS_DRIVER_EXTENSION, *PHIDCLASS_DRIVER_EXTENSION;

typedef struct
{
    //
    // hid device extension
    //
    HID_DEVICE_EXTENSION HidDeviceExtension;

    //
    // if it is a pdo
    //
    BOOLEAN IsFDO;

    //
    // driver extension
    //
    PHIDCLASS_DRIVER_EXTENSION DriverExtension;

    //
    // device description
    //
    HIDP_DEVICE_DESC DeviceDescription;

    //
    // hid attributes
    //
    HID_DEVICE_ATTRIBUTES Attributes;

} HIDCLASS_COMMON_DEVICE_EXTENSION, *PHIDCLASS_COMMON_DEVICE_EXTENSION;

typedef struct
{
    //
    // parts shared by fdo and pdo
    //
    HIDCLASS_COMMON_DEVICE_EXTENSION Common;

    //
    // device capabilities
    //
    DEVICE_CAPABILITIES Capabilities;

    //
    // hid descriptor
    //
    HID_DESCRIPTOR HidDescriptor;

    //
    // report descriptor
    //
    PUCHAR ReportDescriptor;

    //
    // maximum report length (in any collection)
    //
    ULONG MaxReportLength;

    //
    // device relations
    //
    PDEVICE_RELATIONS DeviceRelations;

    //
    // the FDO itself
    //
    PDEVICE_OBJECT DeviceObject;

    //
    // does the device number its reports
    //
    BOOLEAN HasReportIds;

    //
    // requests inside the minidriver, plus one until the device goes away
    //
    LONG UseCount;
    KEVENT UnusedEvent;

    //
    // the reader, see report.c
    //
    KMUTEX ReaderMutex;
    BOOLEAN ReaderAllowed;
    volatile BOOLEAN ReaderStop;
    LONG ReadPhase;
    KEVENT ReaderIdle;
    KTIMER RetryTimer;
    KDPC RetryDpc;
    PIRP ReadIrp;
    PUCHAR ReadBuffer;

} HIDCLASS_FDO_EXTENSION, *PHIDCLASS_FDO_EXTENSION;

typedef struct
{
    //
    // parts shared by fdo and pdo
    //
    HIDCLASS_COMMON_DEVICE_EXTENSION Common;

    //
    // device capabilities
    //
    DEVICE_CAPABILITIES Capabilities;

    //
    // collection index
    //
    ULONG CollectionNumber;

    //
    // instance id (0-based)
    //
    ULONG InstanceID;

    //
    // is it keyboard/mouse, or a more 'exotic' device?
    //
    BOOLEAN IsKeyboardOrMouse;

    //
    // device interface
    //
    UNICODE_STRING DeviceInterface;

    //
    // FDO device object
    //
    PDEVICE_OBJECT FDODeviceObject;

    //
    // fdo device extension
    //
    PHIDCLASS_FDO_EXTENSION FDODeviceExtension;

    //
    // opening counters
    //
    ULONG OpenCount, OpenReadCount, OpenWriteCount;
    ULONG BlockOpenCount, BlockReadCount, BlockWriteCount;

    //
    // length of an input report as programs see it, report number included
    //
    ULONG InputLength;

    //
    // guards everything below, the counters above and all queues
    //
    KSPIN_LOCK Lock;
    LIST_ENTRY OpenHandles;
    BOOLEAN Removed;
} HIDCLASS_PDO_DEVICE_EXTENSION, *PHIDCLASS_PDO_DEVICE_EXTENSION;

typedef struct __HIDCLASS_FILEOP_CONTEXT__
{
    //
    // device extension
    //
    PHIDCLASS_PDO_DEVICE_EXTENSION DeviceExtension;

    //
    // link in the PDO's OpenHandles
    //
    LIST_ENTRY Link;

    //
    // reads waiting for a report
    //
    LIST_ENTRY WaitingReads;

    //
    // reports waiting for a read
    //
    PUCHAR Queue;
    ULONG QueueSize, QueueHead, QueueCount;

    //
    // open access rights
    //
    ULONG DesiredAccess;
    ULONG ShareAccess;

    //
    // can it read or write, and so take part in sharing
    //
    BOOLEAN Counted;

} HIDCLASS_FILEOP_CONTEXT, *PHIDCLASS_FILEOP_CONTEXT;

#define HIDCLASS_MIN_REPORTS        2
#define HIDCLASS_DEFAULT_REPORTS    32
#define HIDCLASS_MAX_REPORTS        512
#define HIDCLASS_STRING_BYTES       512
#define HIDCLASS_REQUEST_SECONDS    5

/* report.c */
BOOLEAN
HidClass_AcquireDevice(
    IN PHIDCLASS_PDO_DEVICE_EXTENSION Pdo);

VOID
HidClass_ReleaseDevice(
    IN PHIDCLASS_FDO_EXTENSION Fdo);

NTSTATUS
HidClass_CreateQueue(
    IN PHIDCLASS_FILEOP_CONTEXT Context,
    IN ULONG Count);

VOID
HidClass_FlushQueue(
    IN PHIDCLASS_FILEOP_CONTEXT Context);

VOID
HidClass_CancelHandle(
    IN PHIDCLASS_FILEOP_CONTEXT Context);

VOID
HidClass_MarkRemoved(
    IN PHIDCLASS_PDO_DEVICE_EXTENSION Pdo);

NTSTATUS
NTAPI
HidClass_Read(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp);

VOID
HidClassReader_Init(
    IN PHIDCLASS_FDO_EXTENSION Fdo);

NTSTATUS
HidClassReader_Prepare(
    IN PHIDCLASS_FDO_EXTENSION Fdo);

VOID
HidClassReader_Start(
    IN PHIDCLASS_FDO_EXTENSION Fdo);

VOID
HidClassReader_Stop(
    IN PHIDCLASS_FDO_EXTENSION Fdo);

VOID
HidClassReader_Free(
    IN PHIDCLASS_FDO_EXTENSION Fdo);

/* fdo.c */
NTSTATUS
HidClassFDO_PnP(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp);

NTSTATUS
HidClassFDO_DispatchRequest(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp);

NTSTATUS
HidClassFDO_DispatchRequestSynchronous(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp);

NTSTATUS
NTAPI
HidClassFDO_DispatchRequestSynchronousCompletion(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PVOID Context);

/* pdo.c */
NTSTATUS
HidClassPDO_CreatePDO(
    IN PDEVICE_OBJECT DeviceObject,
    OUT PDEVICE_RELATIONS *OutDeviceRelations);

NTSTATUS
HidClassPDO_PnP(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp);

PHIDP_COLLECTION_DESC
HidClassPDO_GetCollectionDescription(
    PHIDP_DEVICE_DESC DeviceDescription,
    ULONG CollectionNumber);

PHIDP_REPORT_IDS
HidClassPDO_GetReportDescription(
    PHIDP_DEVICE_DESC DeviceDescription,
    ULONG CollectionNumber);

PHIDP_REPORT_IDS
HidClassPDO_GetReportDescriptionByReportID(
    PHIDP_DEVICE_DESC DeviceDescription,
    UCHAR ReportID);

#endif /* _HIDCLASS_PCH_ */
