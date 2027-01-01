/*
 * PROJECT:     PawOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Documented Vista to Windows 10 kernel functions that hardware
 *              makers' drivers import. A driver with a single missing import
 *              isn't loaded at all, so each of these can decide about a
 *              whole device.
 *
 * What a function can't do here is said in its comment and in its return
 * value: nothing in this file claims a success that didn't happen.
 */

/* INCLUDES ******************************************************************/

/* The headers already announce these, with types we keep to ourselves here */
#define ExAllocateTimer HeaderExAllocateTimer
#define ExSetTimer HeaderExSetTimer
#define ExCancelTimer HeaderExCancelTimer
#define ExDeleteTimer HeaderExDeleteTimer
#define KeQueryDpcWatchdogInformation HeaderKeQueryDpcWatchdogInformation
#define KeRegisterProcessorChangeCallback HeaderKeRegisterProcessorChangeCallback
#define ObRegisterCallbacks HeaderObRegisterCallbacks
#define PoCreatePowerRequest HeaderPoCreatePowerRequest
#define PoSetPowerRequest HeaderPoSetPowerRequest
#define PoClearPowerRequest HeaderPoClearPowerRequest
#include <ntoskrnl.h>
#undef ExAllocateTimer
#undef RtlIsNtDdiVersionAvailable /* the headers send this one to a library */
#undef RtlIsServicePackVersionInstalled
#undef ExSetTimer
#undef ExCancelTimer
#undef ExDeleteTimer
#undef KeQueryDpcWatchdogInformation
#undef KeRegisterProcessorChangeCallback
#undef ObRegisterCallbacks
#undef PoCreatePowerRequest
#undef PoSetPowerRequest
#undef PoClearPowerRequest
#include <stdarg.h>
#define NDEBUG
#include <debug.h>

#define TAG_DRVAPI 'IvrD'

/* EXECUTIVE: LOOKASIDE LISTS ************************************************/

/* The Ex lists have the layout of GENERAL_LOOKASIDE_POOL, whose first part is
 * GENERAL_LOOKASIDE. Drivers allocate from them through inline code. */

#define LOOKASIDE_EX_RAISE_ON_FAIL 0x1
#define LOOKASIDE_EX_FAIL_NO_RAISE 0x2

static PVOID NTAPI
ExpLookasideAllocateEx(POOL_TYPE Type, SIZE_T Size, ULONG Tag, PLOOKASIDE_LIST_EX Lookaside)
{
    UNREFERENCED_PARAMETER(Lookaside);
    if ((Type & POOL_RAISE_IF_ALLOCATION_FAILURE) || (Type & POOL_QUOTA_FAIL_INSTEAD_OF_RAISE))
        return ExAllocatePoolWithQuotaTag(Type, Size, Tag);
    return ExAllocatePoolWithTag(Type, Size, Tag);
}

static VOID NTAPI
ExpLookasideFreeEx(PVOID Buffer, PLOOKASIDE_LIST_EX Lookaside)
{
    UNREFERENCED_PARAMETER(Lookaside);
    ExFreePool(Buffer);
}

NTSTATUS
NTAPI
ExInitializeLookasideListEx(
    _Out_ PLOOKASIDE_LIST_EX Lookaside,
    _In_opt_ PALLOCATE_FUNCTION_EX Allocate,
    _In_opt_ PFREE_FUNCTION_EX Free,
    _In_ POOL_TYPE PoolType,
    _In_ ULONG Flags,
    _In_ SIZE_T Size,
    _In_ ULONG Tag,
    _In_ USHORT Depth)
{
    PGENERAL_LOOKASIDE List = (PGENERAL_LOOKASIDE)Lookaside;

    UNREFERENCED_PARAMETER(Depth);

    if (Flags & ~(LOOKASIDE_EX_RAISE_ON_FAIL | LOOKASIDE_EX_FAIL_NO_RAISE))
        return STATUS_INVALID_PARAMETER_5;
    if (Flags == (LOOKASIDE_EX_RAISE_ON_FAIL | LOOKASIDE_EX_FAIL_NO_RAISE))
        return STATUS_INVALID_PARAMETER_5;
    if (Size > MAXULONG)
        return STATUS_INVALID_PARAMETER_6;

    /* A free entry holds the link to the next one */
    if (Size < sizeof(SLIST_ENTRY))
        Size = sizeof(SLIST_ENTRY);

    if (Flags & LOOKASIDE_EX_RAISE_ON_FAIL)
        PoolType |= POOL_RAISE_IF_ALLOCATION_FAILURE;
    if (Flags & LOOKASIDE_EX_FAIL_NO_RAISE)
        PoolType |= POOL_QUOTA_FAIL_INSTEAD_OF_RAISE;

    /* Not sizeof(GENERAL_LOOKASIDE): that one is rounded up to a cache line,
     * the driver's isn't */
    RtlZeroMemory(List, sizeof(GENERAL_LOOKASIDE_POOL));
    InitializeSListHead(&List->ListHead);
    List->Depth = 32;
    List->MaximumDepth = 256;
    List->Type = PoolType;
    List->Tag = Tag;
    List->Size = (ULONG)Size;
    List->Allocate = (PVOID)(Allocate ? Allocate : ExpLookasideAllocateEx);
    List->Free = (PVOID)(Free ? Free : ExpLookasideFreeEx);

    /* These lists aren't on the balancer's list of lists: their depth stays
     * as it is, and there is nothing to unlink when they go. */
    InitializeListHead(&List->ListEntry);
    return STATUS_SUCCESS;
}

VOID
NTAPI
ExFlushLookasideListEx(_Inout_ PLOOKASIDE_LIST_EX Lookaside)
{
    PGENERAL_LOOKASIDE List = (PGENERAL_LOOKASIDE)Lookaside;
    PSLIST_ENTRY Entry, Next;

    for (Entry = InterlockedFlushSList(&List->ListHead); Entry; Entry = Next)
    {
        Next = Entry->Next;
        ((PFREE_FUNCTION_EX)(PVOID)List->Free)(Entry, Lookaside);
    }
}

VOID
NTAPI
ExDeleteLookasideListEx(_Inout_ PLOOKASIDE_LIST_EX Lookaside)
{
    PGENERAL_LOOKASIDE List = (PGENERAL_LOOKASIDE)Lookaside;

    List->Depth = 0;
    ExFlushLookasideListEx(Lookaside);
}

/* EXECUTIVE: PUSH LOCKS WITH FLAGS ******************************************/

/* Flag 1 asks for no automatic "delay normal APCs" */
#define EX_PUSH_LOCK_NO_REGION 0x1

VOID
NTAPI
ExpDrvInitializePushLock(_Out_ PEX_PUSH_LOCK PushLock)
{
    PushLock->Value = 0;
}

VOID
NTAPI
ExAcquirePushLockExclusiveEx(_Inout_ PEX_PUSH_LOCK PushLock, _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(Flags);
    ExfAcquirePushLockExclusive(PushLock);
}

VOID
NTAPI
ExAcquirePushLockSharedEx(_Inout_ PEX_PUSH_LOCK PushLock, _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(Flags);
    ExfAcquirePushLockShared(PushLock);
}

VOID
NTAPI
ExReleasePushLockExclusiveEx(_Inout_ PEX_PUSH_LOCK PushLock, _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(Flags);
    ExfReleasePushLockExclusive(PushLock);
}

VOID
NTAPI
ExReleasePushLockSharedEx(_Inout_ PEX_PUSH_LOCK PushLock, _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(Flags);
    ExfReleasePushLockShared(PushLock);
}

VOID
NTAPI
ExReleasePushLockEx(_Inout_ PEX_PUSH_LOCK PushLock, _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(Flags);
    ExfReleasePushLock(PushLock);
}

/* EXECUTIVE: TIMERS *********************************************************/

/* EX_TIMER is opaque to drivers. The kernel's own timer resolution is used
 * for high resolution timers too. */

typedef VOID (NTAPI *PDRV_TIMER_CALLBACK)(PVOID Timer, PVOID Context);
typedef VOID (NTAPI *PDRV_TIMER_DELETE)(PVOID Context);

typedef struct _DRV_EX_TIMER
{
    KTIMER Timer;           /* first: drivers may wait on the EX_TIMER */
    KDPC Dpc;
    PDRV_TIMER_CALLBACK Callback;
    PVOID Context;
    PDRV_TIMER_DELETE DeleteCallback;
    PVOID DeleteContext;
    WORK_QUEUE_ITEM DeleteWork;
} DRV_EX_TIMER, *PDRV_EX_TIMER;

typedef struct _DRV_EXT_DELETE_PARAMETERS
{
    ULONG Version;
    ULONG Reserved;
    PDRV_TIMER_DELETE DeleteCallback;
    PVOID DeleteContext;
} DRV_EXT_DELETE_PARAMETERS, *PDRV_EXT_DELETE_PARAMETERS;

#define DRV_EX_TIMER_NOTIFICATION (1UL << 31)

static VOID NTAPI
ExpDrvTimerDpc(PKDPC Dpc, PVOID Context, PVOID Argument1, PVOID Argument2)
{
    PDRV_EX_TIMER Timer = Context;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    Timer->Callback(Timer, Timer->Context);
}

PVOID
NTAPI
ExAllocateTimer(
    _In_opt_ PDRV_TIMER_CALLBACK Callback,
    _In_opt_ PVOID CallbackContext,
    _In_ ULONG Attributes)
{
    PDRV_EX_TIMER Timer;

    Timer = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Timer), TAG_DRVAPI);
    if (!Timer)
        return NULL;
    RtlZeroMemory(Timer, sizeof(*Timer));
    KeInitializeTimerEx(&Timer->Timer,
                        (Attributes & DRV_EX_TIMER_NOTIFICATION) ? NotificationTimer
                                                                 : SynchronizationTimer);
    KeInitializeDpc(&Timer->Dpc, ExpDrvTimerDpc, Timer);
    Timer->Callback = Callback;
    Timer->Context = CallbackContext;
    return Timer;
}

BOOLEAN
NTAPI
ExSetTimer(
    _In_ PVOID ExTimer,
    _In_ LONGLONG DueTime,
    _In_ LONGLONG Period,
    _In_opt_ PVOID Parameters)
{
    PDRV_EX_TIMER Timer = ExTimer;
    LARGE_INTEGER Due;
    LONGLONG PeriodMs;

    UNREFERENCED_PARAMETER(Parameters);

    /* 100 ns units in, milliseconds out, never rounded down to "no period" */
    Due.QuadPart = DueTime;
    PeriodMs = (Period + 9999) / 10000;
    if (PeriodMs > MAXLONG)
        PeriodMs = MAXLONG;
    return KeSetTimerEx(&Timer->Timer, Due, (LONG)PeriodMs, Timer->Callback ? &Timer->Dpc : NULL);
}

BOOLEAN
NTAPI
ExCancelTimer(_Inout_ PVOID ExTimer, _In_opt_ PVOID Parameters)
{
    PDRV_EX_TIMER Timer = ExTimer;

    UNREFERENCED_PARAMETER(Parameters);
    return KeCancelTimer(&Timer->Timer);
}

static VOID
ExpDrvTimerFinish(PDRV_EX_TIMER Timer)
{
    /* After this no callback is running on any processor */
    KeRemoveQueueDpc(&Timer->Dpc);
    KeFlushQueuedDpcs();
    if (Timer->DeleteCallback)
        Timer->DeleteCallback(Timer->DeleteContext);
    ExFreePoolWithTag(Timer, TAG_DRVAPI);
}

static VOID NTAPI
ExpDrvTimerDeleteWorker(PVOID Context)
{
    ExpDrvTimerFinish(Context);
}

BOOLEAN
NTAPI
ExDeleteTimer(
    _In_ PVOID ExTimer,
    _In_ BOOLEAN Cancel,
    _In_ BOOLEAN Wait,
    _In_opt_ PDRV_EXT_DELETE_PARAMETERS Parameters)
{
    PDRV_EX_TIMER Timer = ExTimer;
    BOOLEAN Canceled;

    if (Parameters)
    {
        Timer->DeleteCallback = Parameters->DeleteCallback;
        Timer->DeleteContext = Parameters->DeleteContext;
    }

    /* Without Cancel a one-shot timer may still fire. We never leave a freed
     * timer in the kernel's queue, so it is taken out in both cases. */
    Canceled = KeCancelTimer(&Timer->Timer);
    if (Wait)
    {
        ExpDrvTimerFinish(Timer);
    }
    else
    {
        ExInitializeWorkItem(&Timer->DeleteWork, ExpDrvTimerDeleteWorker, Timer);
        ExQueueWorkItem(&Timer->DeleteWork, DelayedWorkQueue);
    }
    return Cancel ? Canceled : FALSE;
}

/* EXECUTIVE: FIRMWARE *******************************************************/

NTSTATUS
NTAPI
ExGetFirmwareEnvironmentVariable(
    _In_ PUNICODE_STRING VariableName,
    _In_ LPGUID VendorGuid,
    _Out_opt_ PVOID Value,
    _Inout_ PULONG ValueLength,
    _Out_opt_ PULONG Attributes)
{
    /* The kernel can't read UEFI variables yet. This is the answer a PC with
     * an old BIOS gives, so every driver has to be ready for it. */
    UNREFERENCED_PARAMETER(VariableName);
    UNREFERENCED_PARAMETER(VendorGuid);
    UNREFERENCED_PARAMETER(Value);
    UNREFERENCED_PARAMETER(ValueLength);
    UNREFERENCED_PARAMETER(Attributes);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
ExSetFirmwareEnvironmentVariable(
    _In_ PUNICODE_STRING VariableName,
    _In_ LPGUID VendorGuid,
    _In_opt_ PVOID Value,
    _In_ ULONG ValueLength,
    _In_ ULONG Attributes)
{
    UNREFERENCED_PARAMETER(VariableName);
    UNREFERENCED_PARAMETER(VendorGuid);
    UNREFERENCED_PARAMETER(Value);
    UNREFERENCED_PARAMETER(ValueLength);
    UNREFERENCED_PARAMETER(Attributes);
    return STATUS_NOT_IMPLEMENTED;
}

/* KERNEL ********************************************************************/

ULONGLONG
NTAPI
KeQueryUnbiasedInterruptTime(VOID)
{
    /* PawOS doesn't sleep yet, so there is no time asleep to take off */
    return KeQueryInterruptTime();
}

ULONGLONG
NTAPI
KeQueryInterruptTimePrecise(_Out_ PULONG64 QpcTimeStamp)
{
    *QpcTimeStamp = KeQueryPerformanceCounter(NULL).QuadPart;
    return KeQueryInterruptTime();
}

ULONGLONG
NTAPI
KeQueryUnbiasedInterruptTimePrecise(_Out_ PULONG64 QpcTimeStamp)
{
    return KeQueryInterruptTimePrecise(QpcTimeStamp);
}

/* One memory node, node 0, with every processor in it */

VOID
NTAPI
KeQueryNodeActiveAffinity(
    _In_ USHORT NodeNumber,
    _Out_opt_ PGROUP_AFFINITY Affinity,
    _Out_opt_ PUSHORT Count)
{
    if (Affinity)
    {
        RtlZeroMemory(Affinity, sizeof(*Affinity));
        Affinity->Mask = (NodeNumber == 0) ? KeActiveProcessors : 0;
    }
    if (Count)
        *Count = (NodeNumber == 0) ? (USHORT)KeNumberProcessors : 0;
}

USHORT
NTAPI
KeQueryNodeMaximumProcessorCount(_In_ USHORT NodeNumber)
{
    return (NodeNumber == 0) ? (USHORT)KeQueryMaximumProcessorCount() : 0;
}

NTSTATUS
NTAPI
KeQueryDpcWatchdogInformation(_Out_ PVOID WatchdogInformation)
{
    /* Five ULONGs: limits and counts. All zero means there is no watchdog. */
    RtlZeroMemory(WatchdogInformation, 5 * sizeof(ULONG));
    return STATUS_SUCCESS;
}

LOGICAL
NTAPI
KeShouldYieldProcessor(VOID)
{
    return FALSE;
}

/* Processors aren't added while PawOS runs: a driver that wants to hear about
 * the ones that are there already is told right away. */

typedef struct _DRV_PROCESSOR_CHANGE
{
    ULONG State;            /* 0 = add starts, 1 = add done */
    ULONG NtNumber;
    NTSTATUS Status;
    PROCESSOR_NUMBER ProcNumber;
} DRV_PROCESSOR_CHANGE, *PDRV_PROCESSOR_CHANGE;

typedef VOID (NTAPI *PDRV_PROCESSOR_CALLBACK)(PVOID, PDRV_PROCESSOR_CHANGE, PNTSTATUS);

PVOID
NTAPI
KeRegisterProcessorChangeCallback(
    _In_ PDRV_PROCESSOR_CALLBACK Callback,
    _In_opt_ PVOID Context,
    _In_ ULONG Flags)
{
    DRV_PROCESSOR_CHANGE Change;
    NTSTATUS Status = STATUS_SUCCESS;
    PVOID Handle;
    ULONG i, State;

    Handle = ExAllocatePoolWithTag(NonPagedPool, sizeof(PVOID), TAG_DRVAPI);
    if (!Handle)
        return NULL;

    if (Flags & 1)
    {
        for (State = 0; State < 2; State++)
        {
            for (i = 0; i < (ULONG)KeNumberProcessors; i++)
            {
                RtlZeroMemory(&Change, sizeof(Change));
                Change.State = State;
                Change.NtNumber = i;
                Change.ProcNumber.Number = (UCHAR)i;
                Callback(Context, &Change, &Status);
                if (!NT_SUCCESS(Status))
                {
                    /* Tell those already started that it is off (state 2) */
                    while (i-- > 0)
                    {
                        Change.State = 2;
                        Change.NtNumber = i;
                        Change.ProcNumber.Number = (UCHAR)i;
                        Change.Status = Status;
                        Callback(Context, &Change, &Status);
                    }
                    ExFreePoolWithTag(Handle, TAG_DRVAPI);
                    return NULL;
                }
            }
        }
    }
    return Handle;
}

VOID
NTAPI
KeDeregisterProcessorChangeCallback(_In_ PVOID CallbackHandle)
{
    ExFreePoolWithTag(CallbackHandle, TAG_DRVAPI);
}

#ifdef _M_AMD64
NTSTATUS
NTAPI
KeSaveExtendedProcessorState(_In_ ULONG64 Mask, _Out_ PXSTATE_SAVE XStateSave)
{
    PUCHAR Raw;
    PVOID Area;

    /* SSE and x87 state is kept by the kernel's own rules on x64 */
    Mask &= ~(ULONG64)XSTATE_MASK_LEGACY;
    RtlZeroMemory(XStateSave, sizeof(*XStateSave));
    if (Mask == 0)
        return STATUS_SUCCESS;
    if (!(KeFeatureBits & KF_XSTATE) || (Mask & ~SharedUserData->XState.EnabledFeatures))
        return STATUS_NOT_SUPPORTED;

    Raw = ExAllocatePoolWithTag(NonPagedPool, KeXStateLength + 64, TAG_DRVAPI);
    if (!Raw)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Raw, KeXStateLength + 64);
    Area = ALIGN_UP_POINTER_BY(Raw, 64);

    /* XSAVE, not XSAVEOPT: that one may skip what it believes unchanged */
    _xsave64(Area, Mask);

    XStateSave->Thread = KeGetCurrentThread();
    XStateSave->Level = KeGetCurrentIrql();
    XStateSave->XStateContext.Mask = Mask;
    XStateSave->XStateContext.Length = (ULONG)KeXStateLength;
    XStateSave->XStateContext.Area = Area;
    XStateSave->XStateContext.Buffer = Raw;
    return STATUS_SUCCESS;
}

VOID
NTAPI
KeRestoreExtendedProcessorState(_In_ PXSTATE_SAVE XStateSave)
{
    if (!XStateSave->XStateContext.Buffer)
        return;
    ASSERT(XStateSave->Thread == KeGetCurrentThread());
    _xrstor64(XStateSave->XStateContext.Area, XStateSave->XStateContext.Mask);
    ExFreePoolWithTag(XStateSave->XStateContext.Buffer, TAG_DRVAPI);
    XStateSave->XStateContext.Buffer = NULL;
}
#endif

/* MEMORY ********************************************************************/

static MEMORY_CACHING_TYPE
MmpDrvCacheFromProtect(ULONG Protect)
{
    if (Protect & PAGE_WRITECOMBINE)
        return MmWriteCombined;
    if (Protect & PAGE_NOCACHE)
        return MmNonCached;
    return MmCached;
}

PVOID
NTAPI
MmMapIoSpaceEx(
    _In_ PHYSICAL_ADDRESS PhysicalAddress,
    _In_ SIZE_T NumberOfBytes,
    _In_ ULONG Protect)
{
    ULONG Access = Protect & ~(PAGE_NOCACHE | PAGE_WRITECOMBINE);

    if (Access != PAGE_READONLY && Access != PAGE_READWRITE &&
        Access != PAGE_EXECUTE && Access != PAGE_EXECUTE_READ && Access != PAGE_EXECUTE_READWRITE)
    {
        return NULL;
    }
    if ((Protect & PAGE_NOCACHE) && (Protect & PAGE_WRITECOMBINE))
        return NULL;
    return MmMapIoSpace(PhysicalAddress, NumberOfBytes, MmpDrvCacheFromProtect(Protect));
}

PVOID
NTAPI
MmAllocateContiguousMemorySpecifyCacheNode(
    _In_ SIZE_T NumberOfBytes,
    _In_ PHYSICAL_ADDRESS LowestAcceptableAddress,
    _In_ PHYSICAL_ADDRESS HighestAcceptableAddress,
    _In_opt_ PHYSICAL_ADDRESS BoundaryAddressMultiple,
    _In_ MEMORY_CACHING_TYPE CacheType,
    _In_ ULONG PreferredNode)
{
    UNREFERENCED_PARAMETER(PreferredNode);
    return MmAllocateContiguousMemorySpecifyCache(NumberOfBytes,
                                                  LowestAcceptableAddress,
                                                  HighestAcceptableAddress,
                                                  BoundaryAddressMultiple,
                                                  CacheType);
}

PVOID
NTAPI
MmAllocateContiguousNodeMemory(
    _In_ SIZE_T NumberOfBytes,
    _In_ PHYSICAL_ADDRESS LowestAcceptableAddress,
    _In_ PHYSICAL_ADDRESS HighestAcceptableAddress,
    _In_opt_ PHYSICAL_ADDRESS BoundaryAddressMultiple,
    _In_ ULONG Protect,
    _In_ ULONG PreferredNode)
{
    UNREFERENCED_PARAMETER(PreferredNode);
    return MmAllocateContiguousMemorySpecifyCache(NumberOfBytes,
                                                  LowestAcceptableAddress,
                                                  HighestAcceptableAddress,
                                                  BoundaryAddressMultiple,
                                                  MmpDrvCacheFromProtect(Protect));
}

PMDL
NTAPI
MmAllocateNodePagesForMdlEx(
    _In_ PHYSICAL_ADDRESS LowAddress,
    _In_ PHYSICAL_ADDRESS HighAddress,
    _In_ PHYSICAL_ADDRESS SkipBytes,
    _In_ SIZE_T TotalBytes,
    _In_ MEMORY_CACHING_TYPE CacheType,
    _In_ ULONG IdealNode,
    _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(IdealNode);
    return MmAllocatePagesForMdlEx(LowAddress, HighAddress, SkipBytes, TotalBytes, CacheType, Flags);
}

LOGICAL
NTAPI
MmIsDriverVerifyingByAddress(_In_ PVOID AddressWithinSection)
{
    UNREFERENCED_PARAMETER(AddressWithinSection);
    return FALSE;
}

/* OBJECTS *******************************************************************/

/* The tag is for finding lost references with a debugger. It isn't kept. */

NTSTATUS
NTAPI
ObReferenceObjectByHandleWithTag(
    _In_ HANDLE Handle,
    _In_ ACCESS_MASK DesiredAccess,
    _In_opt_ POBJECT_TYPE ObjectType,
    _In_ KPROCESSOR_MODE AccessMode,
    _In_ ULONG Tag,
    _Out_ PVOID *Object,
    _Out_opt_ POBJECT_HANDLE_INFORMATION HandleInformation)
{
    UNREFERENCED_PARAMETER(Tag);
    return ObReferenceObjectByHandle(Handle, DesiredAccess, ObjectType, AccessMode, Object, HandleInformation);
}

NTSTATUS
NTAPI
ObReferenceObjectByPointerWithTag(
    _In_ PVOID Object,
    _In_ ACCESS_MASK DesiredAccess,
    _In_opt_ POBJECT_TYPE ObjectType,
    _In_ KPROCESSOR_MODE AccessMode,
    _In_ ULONG Tag)
{
    UNREFERENCED_PARAMETER(Tag);
    return ObReferenceObjectByPointer(Object, DesiredAccess, ObjectType, AccessMode);
}

LONG_PTR
FASTCALL
ObfReferenceObjectWithTag(_In_ PVOID Object, _In_ ULONG Tag)
{
    UNREFERENCED_PARAMETER(Tag);
    return ObfReferenceObject(Object);
}

LONG_PTR
FASTCALL
ObfDereferenceObjectWithTag(_In_ PVOID Object, _In_ ULONG Tag)
{
    UNREFERENCED_PARAMETER(Tag);
    return ObfDereferenceObject(Object);
}

VOID
NTAPI
ObDereferenceObjectDeferDeleteWithTag(_In_ PVOID Object, _In_ ULONG Tag)
{
    UNREFERENCED_PARAMETER(Tag);
    ObDereferenceObjectDeferDelete(Object);
}

NTSTATUS
NTAPI
ObOpenObjectByPointerWithTag(
    _In_ PVOID Object,
    _In_ ULONG HandleAttributes,
    _In_opt_ PACCESS_STATE PassedAccessState,
    _In_ ACCESS_MASK DesiredAccess,
    _In_opt_ POBJECT_TYPE ObjectType,
    _In_ KPROCESSOR_MODE AccessMode,
    _In_ ULONG Tag,
    _Out_ PHANDLE Handle)
{
    UNREFERENCED_PARAMETER(Tag);
    return ObOpenObjectByPointer(Object, HandleAttributes, PassedAccessState, DesiredAccess,
                                 ObjectType, AccessMode, Handle);
}

/* Watching other programs' handles isn't there. Security programs that ask
 * for it hear so, instead of believing they are watching. */

NTSTATUS
NTAPI
ObRegisterCallbacks(_In_ PVOID CallbackRegistration, _Outptr_ PVOID *RegistrationHandle)
{
    UNREFERENCED_PARAMETER(CallbackRegistration);
    *RegistrationHandle = NULL;
    return STATUS_NOT_IMPLEMENTED;
}

VOID
NTAPI
ObUnRegisterCallbacks(_In_ PVOID RegistrationHandle)
{
    UNREFERENCED_PARAMETER(RegistrationHandle);
}

USHORT
NTAPI
ObGetFilterVersion(VOID)
{
    return 0x100;
}

/* I/O ***********************************************************************/

ULONG
NTAPI
IoSizeofWorkItem(VOID)
{
    return sizeof(IO_WORKITEM);
}

extern VOID NTAPI IopWorkItemCallback(IN PVOID Parameter);

VOID
NTAPI
IoInitializeWorkItem(_In_ PVOID IoObject, _Out_ PIO_WORKITEM IoWorkItem)
{
    RtlZeroMemory(IoWorkItem, sizeof(*IoWorkItem));
    IoWorkItem->DeviceObject = IoObject;
    ExInitializeWorkItem(&IoWorkItem->Item, IopWorkItemCallback, IoWorkItem);
}

VOID
NTAPI
IoUninitializeWorkItem(_Inout_ PIO_WORKITEM IoWorkItem)
{
    UNREFERENCED_PARAMETER(IoWorkItem);
}

NTSTATUS
NTAPI
IoGetDeviceNumaNode(_In_ PDEVICE_OBJECT Pdo, _Out_ PUSHORT NodeNumber)
{
    UNREFERENCED_PARAMETER(Pdo);
    *NodeNumber = 0;
    return STATUS_SUCCESS;
}

LOGICAL
NTAPI
IoWithinStackLimits(_In_ ULONG_PTR RegionStart, _In_ SIZE_T RegionSize)
{
    ULONG_PTR Low, High;

    IoGetStackLimits(&Low, &High);
    return RegionStart >= Low && RegionStart < High && RegionSize <= High - RegionStart;
}

NTSTATUS
NTAPI
IoUnregisterPlugPlayNotificationEx(_In_ PVOID NotificationEntry)
{
    return IoUnregisterPlugPlayNotification(NotificationEntry);
}

NTSTATUS
NTAPI
IoSynchronousCallDriver(_In_ PDEVICE_OBJECT DeviceObject, _In_ PIRP Irp)
{
    return IoForwardIrpSynchronously(DeviceObject, Irp) ? Irp->IoStatus.Status : STATUS_UNSUCCESSFUL;
}

NTSTATUS
NTAPI
IoCreateSystemThread(
    _Inout_ PVOID IoObject,
    _Out_ PHANDLE ThreadHandle,
    _In_ ULONG DesiredAccess,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_opt_ HANDLE ProcessHandle,
    _Out_opt_ PCLIENT_ID ClientId,
    _In_ PKSTART_ROUTINE StartRoutine,
    _In_opt_ PVOID StartContext)
{
    /* The driver isn't kept loaded for the thread: it has to wait for the
     * thread itself, as with PsCreateSystemThread. */
    UNREFERENCED_PARAMETER(IoObject);
    return PsCreateSystemThread(ThreadHandle, DesiredAccess, ObjectAttributes, ProcessHandle,
                                ClientId, StartRoutine, StartContext);
}

/* Activity IDs only label entries in a trace */

NTSTATUS
NTAPI
IoGetActivityIdIrp(_In_ PIRP Irp, _Out_ LPGUID Guid)
{
    UNREFERENCED_PARAMETER(Irp);
    RtlZeroMemory(Guid, sizeof(*Guid));
    return STATUS_NOT_FOUND;
}

NTSTATUS
NTAPI
IoSetActivityIdIrp(_Inout_ PIRP Irp, _In_opt_ PVOID Guid)
{
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(Guid);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
EtwActivityIdControl(_In_ ULONG ControlCode, _Inout_ LPGUID ActivityId)
{
    enum { GetId = 1, SetId, CreateId, GetSetId, CreateSetId };

    /* A thread keeps no ID of its own: it always has the empty one */
    switch (ControlCode)
    {
        case GetId:
        case GetSetId:
            RtlZeroMemory(ActivityId, sizeof(*ActivityId));
            return STATUS_SUCCESS;
        case CreateId:
            return ExUuidCreate(ActivityId);
        case CreateSetId:
            RtlZeroMemory(ActivityId, sizeof(*ActivityId));
            return STATUS_SUCCESS;
        case SetId:
            return STATUS_SUCCESS;
        default:
            return STATUS_INVALID_PARAMETER;
    }
}

/* POWER *********************************************************************/

/* "Keep the screen or the PC awake". Nothing falls asleep on its own yet, so
 * the wish is counted and is always fulfilled. */

typedef struct _DRV_POWER_REQUEST
{
    LONG Count[4];
} DRV_POWER_REQUEST, *PDRV_POWER_REQUEST;

NTSTATUS
NTAPI
PoCreatePowerRequest(_Outptr_ PVOID *PowerRequest, _In_ PDEVICE_OBJECT DeviceObject, _In_opt_ PVOID Context)
{
    PDRV_POWER_REQUEST Request;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Context);

    *PowerRequest = NULL;
    Request = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Request), TAG_DRVAPI);
    if (!Request)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Request, sizeof(*Request));
    *PowerRequest = Request;
    return STATUS_SUCCESS;
}

VOID
NTAPI
PoDeletePowerRequest(_Inout_ PVOID PowerRequest)
{
    ExFreePoolWithTag(PowerRequest, TAG_DRVAPI);
}

NTSTATUS
NTAPI
PoSetPowerRequest(_Inout_ PVOID PowerRequest, _In_ ULONG Type)
{
    PDRV_POWER_REQUEST Request = PowerRequest;

    if (Type >= RTL_NUMBER_OF(Request->Count))
        return STATUS_INVALID_PARAMETER;
    InterlockedIncrement(&Request->Count[Type]);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
PoClearPowerRequest(_Inout_ PVOID PowerRequest, _In_ ULONG Type)
{
    PDRV_POWER_REQUEST Request = PowerRequest;

    if (Type >= RTL_NUMBER_OF(Request->Count))
        return STATUS_INVALID_PARAMETER;
    if (InterlockedDecrement(&Request->Count[Type]) < 0)
    {
        InterlockedIncrement(&Request->Count[Type]);
        return STATUS_UNSUCCESSFUL;
    }
    return STATUS_SUCCESS;
}

/*
 * Thermal requests ask another device to slow down or its fan to start. No
 * driver in PawOS offers that, and a driver learns so from these answers.
 */
NTSTATUS
NTAPI
PoCreateThermalRequest(
    _Outptr_ PVOID *ThermalRequest,
    _In_ PDEVICE_OBJECT TargetDeviceObject,
    _In_ PDEVICE_OBJECT PolicyDeviceObject,
    _In_ PVOID Context,
    _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(TargetDeviceObject);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Flags);

    return PoCreatePowerRequest(ThermalRequest, PolicyDeviceObject, NULL);
}

VOID
NTAPI
PoDeleteThermalRequest(_Inout_ PVOID ThermalRequest)
{
    PoDeletePowerRequest(ThermalRequest);
}

BOOLEAN
NTAPI
PoGetThermalRequestSupport(_In_ PVOID ThermalRequest, _In_ ULONG Type)
{
    UNREFERENCED_PARAMETER(ThermalRequest);
    UNREFERENCED_PARAMETER(Type);
    return FALSE;
}

NTSTATUS
NTAPI
PoSetThermalPassiveCooling(_Inout_ PVOID ThermalRequest, _In_ UCHAR Throttle)
{
    UNREFERENCED_PARAMETER(ThermalRequest);
    UNREFERENCED_PARAMETER(Throttle);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
PoSetThermalActiveCooling(_Inout_ PVOID ThermalRequest, _In_ BOOLEAN Engaged)
{
    UNREFERENCED_PARAMETER(ThermalRequest);
    UNREFERENCED_PARAMETER(Engaged);
    return STATUS_NOT_SUPPORTED;
}

VOID
NTAPI
PoSetDeviceBusyEx(_Inout_ PULONG IdlePointer)
{
    *IdlePointer = 0;
}

VOID
NTAPI
PoStartDeviceBusy(_Inout_ PULONG IdlePointer)
{
    *IdlePointer = 0;
}

VOID
NTAPI
PoEndDeviceBusy(_Inout_ PULONG IdlePointer)
{
    *IdlePointer = 0;
}

/* REGISTRY ******************************************************************/

NTSTATUS
NTAPI
CmRegisterCallbackEx(
    _In_ PEX_CALLBACK_FUNCTION Function,
    _In_ PCUNICODE_STRING Altitude,
    _In_ PVOID Driver,
    _In_opt_ PVOID Context,
    _Out_ PLARGE_INTEGER Cookie,
    _Reserved_ PVOID Reserved)
{
    /* Callbacks run in the order they came, not by altitude */
    UNREFERENCED_PARAMETER(Altitude);
    UNREFERENCED_PARAMETER(Driver);
    UNREFERENCED_PARAMETER(Reserved);
    return CmRegisterCallback(Function, Context, Cookie);
}

VOID
NTAPI
CmGetCallbackVersion(_Out_opt_ PULONG Major, _Out_opt_ PULONG Minor)
{
    if (Major)
        *Major = 1;
    if (Minor)
        *Minor = 0;
}

/* RUN ONCE ******************************************************************/

/* The low two bits of the pointer: 0 = never ran, 1 = one thread is at it,
 * 2 = done (the rest is the context), 3 = several may be at it (async) */

#define DRV_ONCE_BUSY  1
#define DRV_ONCE_DONE  2
#define DRV_ONCE_ASYNC 3
#define DRV_ONCE_MASK  3

#define DRV_ONCE_CHECK_ONLY  1
#define DRV_ONCE_ASYNC_FLAG  2
#define DRV_ONCE_INIT_FAILED 4

VOID
NTAPI
ExpDrvRunOnceInitialize(_Out_ PVOID *RunOnce)
{
    *RunOnce = NULL;
}

NTSTATUS
NTAPI
ExpDrvRunOnceBeginInitialize(_Inout_ PVOID volatile *RunOnce, _In_ ULONG Flags, _Out_opt_ PVOID *Context)
{
    LARGE_INTEGER Wait;
    ULONG_PTR Value;

    if ((Flags & ~(DRV_ONCE_CHECK_ONLY | DRV_ONCE_ASYNC_FLAG)) ||
        Flags == (DRV_ONCE_CHECK_ONLY | DRV_ONCE_ASYNC_FLAG))
    {
        return STATUS_INVALID_PARAMETER_2;
    }

    for (;;)
    {
        Value = (ULONG_PTR)*RunOnce;
        KeMemoryBarrier();
        switch (Value & DRV_ONCE_MASK)
        {
            case DRV_ONCE_DONE:
                if (Context)
                    *Context = (PVOID)(Value & ~(ULONG_PTR)DRV_ONCE_MASK);
                return STATUS_SUCCESS;

            case 0:
                if (Flags & DRV_ONCE_CHECK_ONLY)
                    return STATUS_UNSUCCESSFUL;
                if (InterlockedCompareExchangePointer(RunOnce,
                        (PVOID)(ULONG_PTR)((Flags & DRV_ONCE_ASYNC_FLAG) ? DRV_ONCE_ASYNC : DRV_ONCE_BUSY),
                        NULL) == NULL)
                {
                    return STATUS_PENDING;
                }
                break;

            case DRV_ONCE_BUSY:
                if (Flags & DRV_ONCE_CHECK_ONLY)
                    return STATUS_UNSUCCESSFUL;
                if (Flags & DRV_ONCE_ASYNC_FLAG)
                    return STATUS_INVALID_PARAMETER;
                Wait.QuadPart = -10000; /* 1 ms */
                KeDelayExecutionThread(KernelMode, FALSE, &Wait);
                break;

            case DRV_ONCE_ASYNC:
                if (Flags & DRV_ONCE_CHECK_ONLY)
                    return STATUS_UNSUCCESSFUL;
                return (Flags & DRV_ONCE_ASYNC_FLAG) ? STATUS_PENDING : STATUS_INVALID_PARAMETER;
        }
    }
}

NTSTATUS
NTAPI
ExpDrvRunOnceComplete(_Inout_ PVOID volatile *RunOnce, _In_ ULONG Flags, _In_opt_ PVOID Context)
{
    ULONG_PTR Value = (ULONG_PTR)*RunOnce, New;

    if ((ULONG_PTR)Context & DRV_ONCE_MASK)
        return STATUS_INVALID_PARAMETER_3;
    if (Flags & DRV_ONCE_INIT_FAILED)
    {
        if (Context || (Flags & DRV_ONCE_ASYNC_FLAG))
            return STATUS_INVALID_PARAMETER;
        New = 0;
    }
    else
    {
        New = (ULONG_PTR)Context | DRV_ONCE_DONE;
    }

    if ((Value & DRV_ONCE_MASK) != ((Flags & DRV_ONCE_ASYNC_FLAG) ? DRV_ONCE_ASYNC : DRV_ONCE_BUSY))
        return STATUS_UNSUCCESSFUL;
    if (InterlockedCompareExchangePointer(RunOnce, (PVOID)New, (PVOID)Value) != (PVOID)Value)
        return STATUS_UNSUCCESSFUL;
    return STATUS_SUCCESS;
}

typedef ULONG (NTAPI *PDRV_ONCE_FUNCTION)(PVOID RunOnce, PVOID Parameter, PVOID *Context);

NTSTATUS
NTAPI
ExpDrvRunOnceExecuteOnce(
    _Inout_ PVOID volatile *RunOnce,
    _In_ PDRV_ONCE_FUNCTION Function,
    _In_opt_ PVOID Parameter,
    _Out_opt_ PVOID *Context)
{
    PVOID Result = NULL;
    NTSTATUS Status;

    Status = ExpDrvRunOnceBeginInitialize(RunOnce, 0, Context);
    if (Status != STATUS_PENDING)
        return Status;

    if (!Function((PVOID)RunOnce, Parameter, &Result))
    {
        ExpDrvRunOnceComplete(RunOnce, DRV_ONCE_INIT_FAILED, NULL);
        return STATUS_UNSUCCESSFUL;
    }
    Status = ExpDrvRunOnceComplete(RunOnce, 0, Result);
    if (NT_SUCCESS(Status) && Context)
        *Context = Result;
    return Status;
}

/* RUNTIME *******************************************************************/

BOOLEAN
NTAPI
RtlIsNtDdiVersionAvailable(_In_ ULONG Version)
{
    RTL_OSVERSIONINFOW Info;
    ULONG Ours;

    Info.dwOSVersionInfoSize = sizeof(Info);
    if (!NT_SUCCESS(RtlGetVersion(&Info)))
        return FALSE;
    Ours = (Info.dwMajorVersion << 24) | (Info.dwMinorVersion << 16);
    return (Version & 0xFFFF0000) <= Ours;
}

ULONG64
NTAPI
RtlGetEnabledExtendedFeatures(_In_ ULONG64 FeatureMask)
{
    return SharedUserData->XState.EnabledFeatures & FeatureMask;
}

/* C LIBRARY, THE CHECKED FUNCTIONS ******************************************/

/* The kernel has no "invalid parameter" handler: these return the error and
 * leave an empty string, as documented. */

typedef int drv_errno_t;
#define DRV_EINVAL 22
#define DRV_ERANGE 34
#define DRV_TRUNCATE ((size_t)-1)

int __cdecl
drv_vsnprintf_s(char *Buffer, size_t Size, size_t Count, const char *Format, va_list Args)
{
    size_t Room;
    int Result;

    if (!Format || !Buffer || Size == 0)
        return -1;
    Room = (Count == DRV_TRUNCATE || Count >= Size) ? Size - 1 : Count;
    Result = _vsnprintf(Buffer, Room, Format, Args);
    if (Result >= 0 && (size_t)Result <= Room)
    {
        Buffer[Result] = 0;
        return Result;
    }
    if (Count == DRV_TRUNCATE || Count < Size)
        Buffer[Room] = 0;
    else
        Buffer[0] = 0;
    return -1;
}

int __cdecl
drv_vsnwprintf_s(wchar_t *Buffer, size_t Size, size_t Count, const wchar_t *Format, va_list Args)
{
    size_t Room;
    int Result;

    if (!Format || !Buffer || Size == 0)
        return -1;
    Room = (Count == DRV_TRUNCATE || Count >= Size) ? Size - 1 : Count;
    Result = _vsnwprintf(Buffer, Room, Format, Args);
    if (Result >= 0 && (size_t)Result <= Room)
    {
        Buffer[Result] = 0;
        return Result;
    }
    if (Count == DRV_TRUNCATE || Count < Size)
        Buffer[Room] = 0;
    else
        Buffer[0] = 0;
    return -1;
}

int __cdecl
drv_vsprintf_s(char *Buffer, size_t Size, const char *Format, va_list Args)
{
    return drv_vsnprintf_s(Buffer, Size, Size, Format, Args);
}

int __cdecl
drv_vswprintf_s(wchar_t *Buffer, size_t Size, const wchar_t *Format, va_list Args)
{
    return drv_vsnwprintf_s(Buffer, Size, Size, Format, Args);
}

int __cdecl
drv_sprintf_s(char *Buffer, size_t Size, const char *Format, ...)
{
    va_list Args;
    int Result;

    va_start(Args, Format);
    Result = drv_vsnprintf_s(Buffer, Size, Size, Format, Args);
    va_end(Args);
    return Result;
}

int __cdecl
drv_swprintf_s(wchar_t *Buffer, size_t Size, const wchar_t *Format, ...)
{
    va_list Args;
    int Result;

    va_start(Args, Format);
    Result = drv_vsnwprintf_s(Buffer, Size, Size, Format, Args);
    va_end(Args);
    return Result;
}

int __cdecl
drv_snprintf_s(char *Buffer, size_t Size, size_t Count, const char *Format, ...)
{
    va_list Args;
    int Result;

    va_start(Args, Format);
    Result = drv_vsnprintf_s(Buffer, Size, Count, Format, Args);
    va_end(Args);
    return Result;
}

int __cdecl
drv_snwprintf_s(wchar_t *Buffer, size_t Size, size_t Count, const wchar_t *Format, ...)
{
    va_list Args;
    int Result;

    va_start(Args, Format);
    Result = drv_vsnwprintf_s(Buffer, Size, Count, Format, Args);
    va_end(Args);
    return Result;
}

/* One body for the narrow and the wide string functions */
#define DRV_STRING_FUNCTIONS(Char, NameNLen, NameNCopy, NameNCat, NameCopy, NameCat)       \
size_t __cdecl NameNLen(const Char *String, size_t Max)                                    \
{                                                                                          \
    size_t n = 0;                                                                          \
    if (!String) return 0;                                                                 \
    while (n < Max && String[n]) n++;                                                      \
    return n;                                                                              \
}                                                                                          \
static drv_errno_t NameNCopy##_at(Char *Dest, size_t Size, size_t At, const Char *Source,  \
                                  size_t Count)                                            \
{                                                                                          \
    size_t i;                                                                              \
    for (i = 0; At + i < Size; i++)                                                        \
    {                                                                                      \
        if ((Count != DRV_TRUNCATE && i == Count) || !Source[i])                           \
        {                                                                                  \
            Dest[At + i] = 0;                                                              \
            return 0;                                                                      \
        }                                                                                  \
        Dest[At + i] = Source[i];                                                          \
    }                                                                                      \
    if (Count == DRV_TRUNCATE)                                                             \
    {                                                                                      \
        Dest[Size - 1] = 0;                                                                \
        return 80; /* STRUNCATE */                                                         \
    }                                                                                      \
    Dest[0] = 0;                                                                           \
    return DRV_ERANGE;                                                                     \
}                                                                                          \
drv_errno_t __cdecl NameNCopy(Char *Dest, size_t Size, const Char *Source, size_t Count)   \
{                                                                                          \
    if (!Dest || !Size) return DRV_EINVAL;                                                 \
    if (!Source) { Dest[0] = 0; return Count ? DRV_EINVAL : 0; }                           \
    return NameNCopy##_at(Dest, Size, 0, Source, Count);                                   \
}                                                                                          \
drv_errno_t __cdecl NameNCat(Char *Dest, size_t Size, const Char *Source, size_t Count)    \
{                                                                                          \
    size_t At;                                                                             \
    if (!Dest || !Size) return DRV_EINVAL;                                                 \
    At = NameNLen(Dest, Size);                                                             \
    if (At == Size || !Source) { Dest[0] = 0; return DRV_EINVAL; }                         \
    return NameNCopy##_at(Dest, Size, At, Source, Count);                                  \
}                                                                                          \
drv_errno_t __cdecl NameCopy(Char *Dest, size_t Size, const Char *Source)                  \
{                                                                                          \
    return NameNCopy(Dest, Size, Source, Size);                                            \
}                                                                                          \
drv_errno_t __cdecl NameCat(Char *Dest, size_t Size, const Char *Source)                   \
{                                                                                          \
    return NameNCat(Dest, Size, Source, Size);                                             \
}

DRV_STRING_FUNCTIONS(char, drv_strnlen, drv_strncpy_s, drv_strncat_s, drv_strcpy_s, drv_strcat_s)
DRV_STRING_FUNCTIONS(wchar_t, drv_wcsnlen, drv_wcsncpy_s, drv_wcsncat_s, drv_wcscpy_s, drv_wcscat_s)

drv_errno_t __cdecl
drv_memmove_s(void *Dest, size_t Size, const void *Source, size_t Count)
{
    if (Count == 0)
        return 0;
    if (!Dest || !Source)
        return DRV_EINVAL;
    if (Size < Count)
        return DRV_ERANGE;
    memmove(Dest, Source, Count);
    return 0;
}

drv_errno_t __cdecl
drv_memcpy_s(void *Dest, size_t Size, const void *Source, size_t Count)
{
    if (Count == 0)
        return 0;
    if (!Dest)
        return DRV_EINVAL;
    if (!Source || Size < Count)
    {
        memset(Dest, 0, Size);
        return Source ? DRV_ERANGE : DRV_EINVAL;
    }
    memcpy(Dest, Source, Count);
    return 0;
}

drv_errno_t __cdecl
drv_itoa_s(int Value, char *Dest, size_t Size, int Radix)
{
    char Digits[33];
    ULONG Number = (ULONG)Value, Count = 0;
    BOOLEAN Minus = FALSE;

    if (!Dest || !Size)
        return DRV_EINVAL;
    Dest[0] = 0;
    if (Radix < 2 || Radix > 36)
        return DRV_EINVAL;

    if (Radix == 10 && Value < 0)
    {
        Minus = TRUE;
        Number = 0 - Number;
    }
    do
    {
        Digits[Count++] = "0123456789abcdefghijklmnopqrstuvwxyz"[Number % Radix];
        Number /= Radix;
    } while (Number);

    if (Size < (size_t)Count + Minus + 1)
        return DRV_ERANGE;
    if (Minus)
        *Dest++ = '-';
    while (Count)
        *Dest++ = Digits[--Count];
    *Dest = 0;
    return 0;
}

char * __cdecl
drv_strtok_s(char *String, const char *Delimiters, char **Next)
{
    char *Start;

    if (!Delimiters || !Next || (!String && !*Next))
        return NULL;

    Start = String ? String : *Next;
    while (*Start && strchr(Delimiters, *Start))
        Start++;
    String = Start;
    while (*String && !strchr(Delimiters, *String))
        String++;
    if (*String)
        *String++ = 0;
    *Next = String;
    return *Start ? Start : NULL;
}

/* Version is an NTDDI number, e.g. 0x0A000000: same Windows, this service pack or a later one */
BOOLEAN
NTAPI
RtlIsServicePackVersionInstalled(_In_ ULONG Version)
{
    RTL_OSVERSIONINFOEXW Info;

    RtlZeroMemory(&Info, sizeof(Info));
    Info.dwOSVersionInfoSize = sizeof(Info);
    if (!NT_SUCCESS(RtlGetVersion((PRTL_OSVERSIONINFOW)&Info)))
        return FALSE;

    return (Version >> 16) == ((Info.dwMajorVersion << 8) | Info.dwMinorVersion) &&
           ((Version >> 8) & 0xFF) <= Info.wServicePackMajor;
}

/* DRIVER PATH, RESOURCES, CLOCK *********************************************/

/*
 * @implemented
 *
 * The whole path of a driver's file. The caller frees the buffer.
 */
NTSTATUS
NTAPI
IoQueryFullDriverPath(_In_ PDRIVER_OBJECT DriverObject, _Out_ PUNICODE_STRING FullPath)
{
    PLDR_DATA_TABLE_ENTRY LdrEntry = DriverObject->DriverSection;
    PWSTR Buffer;

    PAGED_CODE();

    RtlInitEmptyUnicodeString(FullPath, NULL, 0);
    if (!LdrEntry || !LdrEntry->FullDllName.Length)
        return STATUS_NOT_FOUND;

    Buffer = ExAllocatePoolWithTag(PagedPool, LdrEntry->FullDllName.Length + sizeof(WCHAR), TAG_DRVAPI);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlInitEmptyUnicodeString(FullPath, Buffer, LdrEntry->FullDllName.Length + sizeof(WCHAR));
    RtlCopyUnicodeString(FullPath, &LdrEntry->FullDllName);
    return STATUS_SUCCESS;
}

/*
 * @implemented
 *
 * The flag only says that the pointer is a thread, which makes no difference
 * to our resources: they never boost an owner through this pointer.
 */
VOID
NTAPI
ExSetResourceOwnerPointerEx(_Inout_ PERESOURCE Resource, _In_ PVOID OwnerPointer, _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(Flags);
    ExSetResourceOwnerPointer(Resource, OwnerPointer);
}

/*
 * @implemented
 */
VOID
NTAPI
ExQueryTimerResolution(_Out_ PULONG MaximumTime, _Out_ PULONG MinimumTime, _Out_ PULONG CurrentTime)
{
    *MaximumTime = KeMaximumIncrement;
    *MinimumTime = KeMinimumIncrement;
    *CurrentTime = KeTimeIncrement;
}

/*
 * @implemented
 *
 * A macro that does nothing on this processor, whose caches stay in step with
 * the devices. Drivers built for Windows 8 and up import a function instead.
 */
#undef KeFlushIoBuffers
VOID
NTAPI
KeFlushIoBuffers(_In_ PMDL Mdl, _In_ BOOLEAN ReadOperation, _In_ BOOLEAN DmaOperation)
{
    UNREFERENCED_PARAMETER(Mdl);
    UNREFERENCED_PARAMETER(ReadOperation);
    UNREFERENCED_PARAMETER(DmaOperation);
}

/* EOF */

/*
 * @implemented
 *
 * Network cards with a clock of their own use the processor's always running
 * timer to compare it with the performance counter. Without firmware support
 * for that, Windows answers the same.
 */
NTSTATUS
NTAPI
KeConvertAuxiliaryCounterToPerformanceCounter(
    _In_ ULONG64 AuxiliaryCounterValue,
    _Out_ PULONG64 PerformanceCounterValue,
    _Out_opt_ PULONG64 ConversionError)
{
    UNREFERENCED_PARAMETER(AuxiliaryCounterValue);
    UNREFERENCED_PARAMETER(PerformanceCounterValue);
    UNREFERENCED_PARAMETER(ConversionError);
    return STATUS_NOT_SUPPORTED;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
KeConvertPerformanceCounterToAuxiliaryCounter(
    _In_ ULONG64 PerformanceCounterValue,
    _Out_ PULONG64 AuxiliaryCounterValue,
    _Out_opt_ PULONG64 ConversionError)
{
    UNREFERENCED_PARAMETER(PerformanceCounterValue);
    UNREFERENCED_PARAMETER(AuxiliaryCounterValue);
    UNREFERENCED_PARAMETER(ConversionError);
    return STATUS_NOT_SUPPORTED;
}
