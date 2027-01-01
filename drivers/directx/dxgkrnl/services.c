/*
 * PROJECT:     ReactOS WDDM DirectX Graphics Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The small service interfaces behind DxgkCbQueryServices
 *
 * Written from the public documentation of dispmprt.h (DXGK_SERVICES,
 * DXGK_TIMED_OPERATION_INTERFACE, DXGK_DEBUG_REPORT_INTERFACE,
 * DXGK_FIRMWARE_TABLE_INTERFACE, DXGK_FEATURE_INTERFACE).
 */

#include "dxgkrnl_private.h"
#include <ndk/exfuncs.h>

#define TAG_SERVICES 'vSxD'

/* The miniport may be told apart by its adapter, but nothing here is counted:
 * the functions live as long as dxgkrnl, which stays loaded. */
static
VOID
NTAPI
DxgkpServiceReference(_In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
}

/* TIMED OPERATIONS **********************************************************/

/* The documentation says the sign of a relative time is ignored */
static
LONGLONG
DxgkpRelativeTime(_In_ const LARGE_INTEGER *Time)
{
    return (Time->QuadPart < 0) ? -Time->QuadPart : Time->QuadPart;
}

/* What is left of the operation's time, in 100 ns units; 0 when it is over */
static
LONGLONG
DxgkpTimeLeft(_In_ const DXGK_TIMED_OPERATION *Op)
{
    LONGLONG Used = (LONGLONG)KeQueryInterruptTime() - Op->StartTick.QuadPart;

    return (Used >= Op->Timeout.QuadPart) ? 0 : Op->Timeout.QuadPart - Used;
}

static
VOID
DxgkpTimedOperationExpired(_Inout_ DXGK_TIMED_OPERATION *Op)
{
    if (!Op->TimeoutTriggered)
    {
        DPRINT1("DXGKRNL: a timed operation of %I64d ms started at %p ran out%s\n",
                Op->Timeout.QuadPart / 10000, Op->OwnerTag,
                Op->OsHandled ? " (left to the system)" : "");
    }
    Op->TimeoutTriggered = TRUE;
}

static
NTSTATUS
NTAPI
DxgkpTimedOperationStart(
    _Out_ DXGK_TIMED_OPERATION *Op,
    _In_ const LARGE_INTEGER *Timeout,
    _In_ BOOLEAN OsHandled)
{
    if (Op == NULL || Timeout == NULL || Op->Size < sizeof(*Op))
        return STATUS_INVALID_PARAMETER;

    Op->OwnerTag = _ReturnAddress();
    Op->OsHandled = OsHandled;
    Op->TimeoutTriggered = FALSE;
    Op->Timeout.QuadPart = DxgkpRelativeTime(Timeout);
    Op->StartTick.QuadPart = (LONGLONG)KeQueryInterruptTime();
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
DxgkpTimedOperationDelay(
    _Inout_ DXGK_TIMED_OPERATION *Op,
    _In_ KPROCESSOR_MODE WaitMode,
    _In_ BOOLEAN Alertable,
    _In_ const LARGE_INTEGER *Interval)
{
    LARGE_INTEGER Wait;
    LONGLONG Left;
    NTSTATUS Status;

    if (Op == NULL || Interval == NULL)
        return STATUS_INVALID_PARAMETER;

    Left = DxgkpTimeLeft(Op);
    if (Left == 0)
    {
        DxgkpTimedOperationExpired(Op);
        return STATUS_TIMEOUT;
    }

    Wait.QuadPart = -min(DxgkpRelativeTime(Interval), Left);
    Status = KeDelayExecutionThread(WaitMode, Alertable, &Wait);
    if (Status == STATUS_SUCCESS && DxgkpTimeLeft(Op) == 0)
    {
        DxgkpTimedOperationExpired(Op);
        return STATUS_TIMEOUT;
    }
    return Status;
}

static
NTSTATUS
NTAPI
DxgkpTimedOperationWaitForSingleObject(
    _Inout_ DXGK_TIMED_OPERATION *Op,
    _In_ PVOID Object,
    _In_ KWAIT_REASON WaitReason,
    _In_ KPROCESSOR_MODE WaitMode,
    _In_ BOOLEAN Alertable,
    _In_opt_ const LARGE_INTEGER *Timeout)
{
    LARGE_INTEGER Wait;
    LONGLONG Left;
    NTSTATUS Status;

    if (Op == NULL || Object == NULL)
        return STATUS_INVALID_PARAMETER;

    /* With no time left the object still gets its one look */
    Left = DxgkpTimeLeft(Op);
    if (Timeout != NULL)
        Left = min(DxgkpRelativeTime(Timeout), Left);

    Wait.QuadPart = -Left;
    Status = KeWaitForSingleObject(Object, WaitReason, WaitMode, Alertable, &Wait);
    if (Status == STATUS_TIMEOUT && DxgkpTimeLeft(Op) == 0)
        DxgkpTimedOperationExpired(Op);
    return Status;
}

/* DEBUG REPORTS *************************************************************/

/*
 * A report is a line in the debug log and nothing else: PawOS sends nobody
 * reports, and the driver only needs a handle that works.
 */
typedef struct _DXGKP_DEBUG_REPORT
{
    ULONG Code;
    ULONG DataSize;
} DXGKP_DEBUG_REPORT, *PDXGKP_DEBUG_REPORT;

static
DXGK_DEBUG_REPORT_HANDLE
NTAPI
DxgkpDbgReportCreate(
    _In_opt_ HANDLE DeviceHandle,
    _In_ ULONG Code,
    _In_ ULONG_PTR Arg1,
    _In_ ULONG_PTR Arg2,
    _In_ ULONG_PTR Arg3,
    _In_ ULONG_PTR Arg4)
{
    PDXGKP_DEBUG_REPORT Report;

    UNREFERENCED_PARAMETER(DeviceHandle);

    DPRINT1("DXGKRNL: the graphics driver reports trouble 0x%lx (%Ix, %Ix, %Ix, %Ix)\n",
            Code, Arg1, Arg2, Arg3, Arg4);

    Report = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Report), TAG_SERVICES);
    if (Report != NULL)
    {
        Report->Code = Code;
        Report->DataSize = 0;
    }
    return (DXGK_DEBUG_REPORT_HANDLE)Report;
}

static
BOOLEAN
NTAPI
DxgkpDbgReportSecondaryData(
    _Inout_ DXGK_DEBUG_REPORT_HANDLE ReportHandle,
    _In_ PVOID Data,
    _In_ ULONG DataSize)
{
    PDXGKP_DEBUG_REPORT Report = (PDXGKP_DEBUG_REPORT)ReportHandle;

    if (Report == NULL || Data == NULL)
        return FALSE;

    Report->DataSize = DataSize;
    return TRUE;
}

static
VOID
NTAPI
DxgkpDbgReportComplete(_Inout_ DXGK_DEBUG_REPORT_HANDLE ReportHandle)
{
    if (ReportHandle != NULL)
        ExFreePoolWithTag(ReportHandle, TAG_SERVICES);
}

/* FIRMWARE TABLES ***********************************************************/

static
NTSTATUS
DxgkpFirmwareTable(
    _In_ SYSTEM_FIRMWARE_TABLE_ACTION Action,
    _In_ ULONG ProviderSignature,
    _In_ ULONG TableId,
    _In_ ULONG BufferSize,
    _Out_writes_bytes_opt_(BufferSize) PVOID Buffer,
    _Out_ PULONG RequiredSize)
{
    const ULONG Header = FIELD_OFFSET(SYSTEM_FIRMWARE_TABLE_INFORMATION, TableBuffer);
    PSYSTEM_FIRMWARE_TABLE_INFORMATION Info;
    ULONG Length, Returned = 0;
    NTSTATUS Status;

    PAGED_CODE();

    if (RequiredSize == NULL)
        return STATUS_INVALID_PARAMETER;
    *RequiredSize = 0;

    if (Buffer == NULL)
        BufferSize = 0;
    if (BufferSize > MAXULONG - sizeof(*Info))
        return STATUS_INVALID_PARAMETER;

    Length = max(Header + BufferSize, sizeof(*Info));
    Info = ExAllocatePoolWithTag(PagedPool, Length, TAG_SERVICES);
    if (Info == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Info, Length);
    Info->ProviderSignature = ProviderSignature;
    Info->Action = Action;
    Info->TableID = TableId;
    Info->TableBufferLength = BufferSize;

    Status = ZwQuerySystemInformation(SystemFirmwareTableInformation,
                                      Info, Header + BufferSize, &Returned);
    if (NT_SUCCESS(Status) || Status == STATUS_BUFFER_TOO_SMALL)
        *RequiredSize = Info->TableBufferLength;
    if (NT_SUCCESS(Status) && Buffer != NULL)
        RtlCopyMemory(Buffer, Info->TableBuffer, min(BufferSize, Info->TableBufferLength));

    ExFreePoolWithTag(Info, TAG_SERVICES);
    return Status;
}

static
NTSTATUS
NTAPI
DxgkpEnumSystemFirmwareTables(
    _In_ PVOID Context,
    _In_ ULONG ProviderSignature,
    _In_ ULONG TableId,
    _In_ ULONG BufferSize,
    _Out_writes_bytes_opt_(BufferSize) PVOID Buffer,
    _Out_ PULONG RequiredSize)
{
    UNREFERENCED_PARAMETER(Context);
    return DxgkpFirmwareTable(SystemFirmwareTable_Enumerate, ProviderSignature,
                              TableId, BufferSize, Buffer, RequiredSize);
}

static
NTSTATUS
NTAPI
DxgkpReadSystemFirmwareTable(
    _In_ PVOID Context,
    _In_ ULONG ProviderSignature,
    _In_ ULONG TableId,
    _In_ ULONG BufferSize,
    _Out_writes_bytes_opt_(BufferSize) PVOID Buffer,
    _Out_ PULONG RequiredSize)
{
    UNREFERENCED_PARAMETER(Context);
    return DxgkpFirmwareTable(SystemFirmwareTable_Get, ProviderSignature,
                              TableId, BufferSize, Buffer, RequiredSize);
}

/* FEATURES ******************************************************************/

/* Every feature asked for this way is newer than what dxgkrnl does so far */
static
NTSTATUS
NTAPI
DxgkpIsFeatureEnabled2(
    _In_opt_ HANDLE Adapter,
    _Inout_ DXGKARGCB_ISFEATUREENABLED2 *Args)
{
    UNREFERENCED_PARAMETER(Adapter);

    if (Args == NULL)
        return STATUS_INVALID_PARAMETER;

    DXGKRNL_TRACE("IsFeatureEnabled2: feature 0x%x: no\n", Args->FeatureId);
    RtlZeroMemory(&Args->Result, sizeof(Args->Result));
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
DxgkpQueryFeatureInterface(
    _In_opt_ HANDLE Adapter,
    _Inout_ PVOID Args)
{
    UNREFERENCED_PARAMETER(Adapter);
    UNREFERENCED_PARAMETER(Args);
    return STATUS_NOT_SUPPORTED;
}

/* THE DOOR ******************************************************************/

/*
 * DxgkCbQueryServices
 *
 * Fills in the interface a miniport asks for. The miniport sets Size and
 * Version; everything else is ours.
 */
NTSTATUS
APIENTRY
DxgkCbQueryServices(
    _In_ HANDLE DeviceHandle,
    _In_ ULONG ServicesType,
    _Inout_ PVOID Interface)
{
    PINTERFACE Header = Interface;
    ULONG Needed;

    if (Header == NULL)
        return STATUS_INVALID_PARAMETER;

    DXGKRNL_TRACE("DxgkCbQueryServices: handle=%p type=%lu size=%u version=%u\n",
                  DeviceHandle, ServicesType, Header->Size, Header->Version);

    switch (ServicesType)
    {
        case DxgkServicesDebugReport:
            Needed = sizeof(DXGK_DEBUG_REPORT_INTERFACE);
            break;
        case DxgkServicesTimedOperation:
            Needed = sizeof(DXGK_TIMED_OPERATION_INTERFACE);
            break;
        case DxgkServicesFirmwareTable:
            Needed = sizeof(DXGK_FIRMWARE_TABLE_INTERFACE);
            break;
        case DxgkServicesFeature:
            Needed = sizeof(DXGK_FEATURE_INTERFACE);
            break;
        default:
            /* No AGP cards here, no serial buses for graphics yet */
            DPRINT1("DXGKRNL: service %lu is not there\n", ServicesType);
            return STATUS_NOT_SUPPORTED;
    }

    if (Header->Size < Needed)
    {
        DPRINT1("DXGKRNL: service %lu asked for with %u bytes, needs %lu\n",
                ServicesType, Header->Size, Needed);
        return STATUS_BUFFER_TOO_SMALL;
    }

    Header->Context = DeviceHandle;
    Header->InterfaceReference = DxgkpServiceReference;
    Header->InterfaceDereference = DxgkpServiceReference;

    switch (ServicesType)
    {
        case DxgkServicesDebugReport:
        {
            DXGK_DEBUG_REPORT_INTERFACE *Report = Interface;
            Report->DbgReportCreate = DxgkpDbgReportCreate;
            Report->DbgReportSecondaryData = DxgkpDbgReportSecondaryData;
            Report->DbgReportComplete = DxgkpDbgReportComplete;
            break;
        }
        case DxgkServicesTimedOperation:
        {
            DXGK_TIMED_OPERATION_INTERFACE *Timed = Interface;
            Timed->TimedOperationStart = DxgkpTimedOperationStart;
            Timed->TimedOperationDelay = DxgkpTimedOperationDelay;
            Timed->TimedOperationWaitForSingleObject = DxgkpTimedOperationWaitForSingleObject;
            break;
        }
        case DxgkServicesFirmwareTable:
        {
            DXGK_FIRMWARE_TABLE_INTERFACE *Firmware = Interface;
            Firmware->EnumSystemFirmwareTables = DxgkpEnumSystemFirmwareTables;
            Firmware->ReadSystemFirmwareTable = DxgkpReadSystemFirmwareTable;
            break;
        }
        case DxgkServicesFeature:
        {
            DXGK_FEATURE_INTERFACE *Feature = Interface;
            Feature->IsFeatureEnabled = DxgkpIsFeatureEnabled2;
            Feature->QueryFeatureInterface = DxgkpQueryFeatureInterface;
            break;
        }
    }
    return STATUS_SUCCESS;
}
