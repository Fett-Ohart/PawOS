/*
 * PROJECT:     ReactOS Display Driver Model
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     D3DKMT dxgkrnl callbacks
 * COPYRIGHT:   Copyright 2023 Justin Miller <justin.miller@reactos.org>
 */

#include <win32k.h>
#include "drivers/wddm/wddm_bridge.h"
#include <reactos/rddm/rxgkinterface.h>
#include <debug.h>

/*
 * The calls of programs, whose structures may point anywhere and change while
 * we look at them. Each system call copies its structure into the kernel (see
 * the end of this file), checks and uses the copy, and copies the answers back.
 * Pointers inside the structure must lead to the program's own memory; whoever
 * follows them does so guarded against addresses that aren't there.
 */
static BOOLEAN
D3dkmtIsUserPointer(
    _In_opt_ const VOID *Pointer)
{
    return Pointer != NULL && (ULONG_PTR)Pointer < (ULONG_PTR)MmUserProbeAddress;
}

static NTSTATUS
D3dkmtCaptureArgument(
    _Out_writes_bytes_(Size) PVOID Captured,
    _In_reads_bytes_(Size) const VOID *Argument,
    _In_ SIZE_T Size)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (Argument == NULL)
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        ProbeForRead(Argument, Size, 1);
        RtlCopyMemory(Captured, Argument, Size);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

static NTSTATUS
D3dkmtReturnArgument(
    _Out_writes_bytes_(Size) PVOID Argument,
    _In_reads_bytes_(Size) const VOID *Captured,
    _In_ SIZE_T Size)
{
    NTSTATUS Status = STATUS_SUCCESS;

    _SEH2_TRY
    {
        ProbeForWrite(Argument, Size, 1);
        RtlCopyMemory(Argument, Captured, Size);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

#define RETURN_STATUS_IF_NULL(Argument)            \
    do                                             \
    {                                              \
        if ((Argument) == NULL)                    \
            return STATUS_INVALID_PARAMETER;       \
    } while (0)

#define D3DKMT_CALL_CALLBACK(CallbackField, Argument)                    \
    do                                                                   \
    {                                                                    \
        NTSTATUS Status = D3dkmtValidateWddmThunk(Argument);             \
        if (!NT_SUCCESS(Status))                                         \
            return Status;                                               \
        if (DxgAdapterCallbacks.CallbackField == NULL)                   \
            return STATUS_PROCEDURE_NOT_FOUND;                           \
        return DxgAdapterCallbacks.CallbackField(Argument);              \
    } while (0)

#define D3DKMT_CALL_HANDLE_CALLBACK(CallbackField, HandleArgument)        \
    do                                                                   \
    {                                                                    \
        NTSTATUS Status = D3dkmtValidateWddmHandleThunk(HandleArgument);  \
        if (!NT_SUCCESS(Status))                                         \
            return Status;                                               \
        if (DxgAdapterCallbacks.CallbackField == NULL)                   \
            return STATUS_PROCEDURE_NOT_FOUND;                           \
        return DxgAdapterCallbacks.CallbackField(HandleArgument);         \
    } while (0)

#define D3DKMT_REQUIRE_HANDLE(Handle)                                    \
    do                                                                   \
    {                                                                    \
        NTSTATUS Status = D3dkmtValidateHandle(Handle);                  \
        if (!NT_SUCCESS(Status))                                         \
            return Status;                                               \
    } while (0)

#define D3DKMT_REQUIRE_POINTER_OR_EMPTY(Pointer, Count)                   \
    do                                                                   \
    {                                                                    \
        if ((Count) != 0 && !D3dkmtIsUserPointer(Pointer))               \
            return STATUS_INVALID_PARAMETER;                             \
    } while (0)

/* For optional ones, and those whose size only dxgkrnl knows. */
#define D3DKMT_REQUIRE_USER_POINTER(Pointer)                             \
    do                                                                   \
    {                                                                    \
        if ((Pointer) != NULL && !D3dkmtIsUserPointer(Pointer))          \
            return STATUS_INVALID_PARAMETER;                             \
    } while (0)

#define D3DKMT_REQUIRE_SYNC_COUNT(Count, Limit)                           \
    do                                                                   \
    {                                                                    \
        if ((Count) == 0 || (Count) > (Limit))                           \
            return STATUS_INVALID_PARAMETER;                             \
    } while (0)

NTSTATUS
APIENTRY
D3DKMTOpenAdapterFromDeviceName(
    _Inout_ D3DKMT_OPENADAPTERFROMDEVICENAME *pData);

NTSTATUS
APIENTRY
D3DKMTOpenAdapterFromGdiDisplayName(
    _Inout_ D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME *pData);

NTSTATUS
APIENTRY
D3DKMTOpenAdapterFromHdc(
    _Inout_ D3DKMT_OPENADAPTERFROMHDC *pData);

/* WDDM 1.2 direct stubs (bypass callback table, like OpenAdapterFrom*) */
NTSTATUS
APIENTRY
D3DKMTEnumAdapters(
    _Inout_ D3DKMT_ENUMADAPTERS *pData);

NTSTATUS
APIENTRY
D3DKMTEnumAdapters2(
    _Inout_ D3DKMT_ENUMADAPTERS2 *pData);

NTSTATUS
APIENTRY
D3DKMTOpenAdapterFromLuid(
    _Inout_ D3DKMT_OPENADAPTERFROMLUID *pData);

NTSTATUS
APIENTRY
D3DKMTCheckVidPnExclusiveOwnership(
    _In_ CONST D3DKMT_CHECKVIDPNEXCLUSIVEOWNERSHIP *pData);

VOID
WddmBridgeInitCallbacks(
    _Out_ PREACTOS_WIN32K_DXGKRNL_INTERFACE Interface);

/*
 * It looks like Windows saves all the function pointers globally inside win32k.
 * Instead, we're going to keep it static to this file and keep it organized in struct
 * we obtained with the IOCTL.
 */
static REACTOS_WIN32K_DXGKRNL_INTERFACE DxgAdapterCallbacks = {0};

static NTSTATUS
D3dkmtValidateWddmThunk(
    _In_opt_ const VOID *Argument)
{
    if (Argument == NULL)
        return STATUS_INVALID_PARAMETER;

    return WddmBridgeRequireReady();
}

static NTSTATUS
D3dkmtValidateWddmHandleThunk(
    _In_opt_ HANDLE Handle)
{
    if (Handle == NULL)
        return STATUS_INVALID_HANDLE;

    return WddmBridgeRequireReady();
}

static NTSTATUS
D3dkmtValidateHandle(
    _In_ D3DKMT_HANDLE Handle)
{
    return (Handle != 0) ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

static NTSTATUS
D3dkmtValidateHandleList(
    _In_reads_(Count) const D3DKMT_HANDLE *Handles,
    _In_ UINT Count,
    _In_ UINT Limit)
{
    UINT Index;

    if (Count == 0 || Count > Limit || Handles == NULL)
        return STATUS_INVALID_PARAMETER;

    for (Index = 0; Index < Count; ++Index)
    {
        if (Handles[Index] == 0)
            return STATUS_INVALID_HANDLE;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
D3dkmtValidateAllocationListChoice(
    _In_opt_ const VOID *Resources,
    _In_opt_ const VOID *Allocations,
    _In_ UINT Count)
{
    if (Count == 0)
        return STATUS_INVALID_PARAMETER;

    if ((Resources == NULL) == (Allocations == NULL))
        return STATUS_INVALID_PARAMETER;

    if (!D3dkmtIsUserPointer(Resources != NULL ? Resources : Allocations))
        return STATUS_INVALID_PARAMETER;

    return STATUS_SUCCESS;
}

/*
 * This looks like it's done inside DxDdStartupDxGraphics, but I'd rather keep this organized.
 * Dxg gets start inevitably anyway it seems at least on vista.
 */
VOID
APIENTRY
DxStartupDxgkInt(VOID)
{
    NTSTATUS Status;

    DPRINT("DxStartupDxgkInt: Entry\n");

    Status = WddmBridgeInit();
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("DxStartupDxgkInt: WddmBridgeInit failed with 0x%08lx\n",
                Status);
        RtlZeroMemory(&DxgAdapterCallbacks, sizeof(DxgAdapterCallbacks));
        return;
    }

    WddmBridgeInitCallbacks(&DxgAdapterCallbacks);
}

BOOLEAN
APIENTRY
NtGdiDdDDICheckExclusiveOwnership(VOID)
{
    // We don't support DWM at this time, excusive ownership is always false.
    return FALSE;
}

NTSTATUS
APIENTRY
NtGdiDdDDIGetProcessSchedulingPriorityClass(_In_  HANDLE unnamedParam1,
                                            _Out_ D3DKMT_SCHEDULINGPRIORITYCLASS *unnamedParam2)
{
    UNREFERENCED_PARAMETER(unnamedParam1);
    RETURN_STATUS_IF_NULL(unnamedParam2);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDISetProcessSchedulingPriorityClass(_In_ HANDLE unnamedParam1,
                                            _In_ D3DKMT_SCHEDULINGPRIORITYCLASS unnamedParam2)
{
    UNREFERENCED_PARAMETER(unnamedParam1);
    UNREFERENCED_PARAMETER(unnamedParam2);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS
CapturedDdDDISharedPrimaryLockNotification(_In_ const D3DKMT_SHAREDPRIMARYLOCKNOTIFICATION* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS
CapturedDdDDISharedPrimaryUnLockNotification(_In_ const D3DKMT_SHAREDPRIMARYUNLOCKNOTIFICATION* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS
CapturedDdDDIOpenAdapterFromGdiDisplayName(_Inout_ D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME* unnamedParam1)
{
    NTSTATUS Status = D3dkmtValidateWddmThunk(unnamedParam1);
    if (!NT_SUCCESS(Status))
        return Status;

    return D3DKMTOpenAdapterFromGdiDisplayName(unnamedParam1);
}

static NTSTATUS
CapturedDdDDIOpenAdapterFromHdc(_Inout_ D3DKMT_OPENADAPTERFROMHDC* unnamedParam1)
{
    NTSTATUS Status = D3dkmtValidateWddmThunk(unnamedParam1);
    if (!NT_SUCCESS(Status))
        return Status;
    if (unnamedParam1->hDc == NULL)
        return STATUS_INVALID_HANDLE;

    return D3DKMTOpenAdapterFromHdc(unnamedParam1);
}


static NTSTATUS
CapturedDdDDIOpenAdapterFromDeviceName(_Inout_ D3DKMT_OPENADAPTERFROMDEVICENAME* unnamedParam1)
{
    NTSTATUS Status = D3dkmtValidateWddmThunk(unnamedParam1);
    if (!NT_SUCCESS(Status))
        return Status;
    if (unnamedParam1->pDeviceName == NULL)
        return STATUS_INVALID_PARAMETER;

    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->pDeviceName);
    return D3DKMTOpenAdapterFromDeviceName(unnamedParam1);
}


/*
 * The following APIs all have the same idea.
 * Most of the parameters are stuffed in custom typedefs with a bunch of types inside them.
 * The idea here is this:
 * D3DKMT calls are routed only after the win32k<->dxgkrnl bridge is ready.
 * Missing dxgkrnl returns the bridge status; a missing callback returns
 * STATUS_PROCEDURE_NOT_FOUND.
 *
 * This essentially means the Dxgkrnl interface was never made as Win32k doesn't do any handling for these routines.
 */

static NTSTATUS
CapturedDdDDICreateAllocation(_Inout_ D3DKMT_CREATEALLOCATION* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pAllocationInfo,
                                    unnamedParam1->NumAllocations);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pPrivateDriverData,
                                    unnamedParam1->PrivateDriverDataSize);
    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->pPrivateRuntimeData);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnCreateAllocation, unnamedParam1);
}

static NTSTATUS
CapturedDdDDICheckMonitorPowerState(_In_ const D3DKMT_CHECKMONITORPOWERSTATE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnCheckMonitorPowerState, unnamedParam1);
}

static NTSTATUS
CapturedDdDDICheckOcclusion(_In_ const D3DKMT_CHECKOCCLUSION* unnamedParam1)
{
    BOOL bEntered;
    PWND pWnd;

    RETURN_STATUS_IF_NULL(unnamedParam1);
    if (unnamedParam1->hWindow == NULL)
        return STATUS_INVALID_HANDLE;

    /*
     * Validate the window handle before forwarding: a bogus HWND must be
     * refused (the miniport cannot validate a user handle). Take the shared
     * USER lock around the lookup, then release it before the bridge call.
     */
    bEntered = UserIsEntered();
    if (!bEntered)
        UserEnterShared();
    pWnd = ValidateHwndNoErr(unnamedParam1->hWindow);
    if (!bEntered)
        UserLeave();
    if (pWnd == NULL)
        return STATUS_INVALID_HANDLE;

    D3DKMT_CALL_CALLBACK(RxgkIntPfnCheckOcclusion, unnamedParam1);
}


static NTSTATUS
CapturedDdDDICloseAdapter(_In_ const D3DKMT_CLOSEADAPTER* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnCloseAdapter, unnamedParam1);
}

static NTSTATUS
CapturedDdDDICreateContext(_Inout_ D3DKMT_CREATECONTEXT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pPrivateDriverData,
                                    unnamedParam1->PrivateDriverDataSize);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnCreateContext, unnamedParam1);
}

static NTSTATUS
CapturedDdDDICreateDevice(_Inout_ D3DKMT_CREATEDEVICE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnCreateDevice, unnamedParam1);
}

static NTSTATUS
CapturedDdDDICreateOverlay(_Inout_ D3DKMT_CREATEOVERLAY* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnCreateOverlay, unnamedParam1);
}

static NTSTATUS
CapturedDdDDICreateSynchronizationObject(_Inout_ D3DKMT_CREATESYNCHRONIZATIONOBJECT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    if (unnamedParam1->Info.Type <= 0 ||
        unnamedParam1->Info.Type >= D3DDDI_SYNCHRONIZATION_TYPE_LIMIT)
    {
        return STATUS_INVALID_PARAMETER;
    }

    D3DKMT_CALL_CALLBACK(RxgkIntPfnCreateSynchronizationObject, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIDestroyAllocation(_In_ const D3DKMT_DESTROYALLOCATION* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->phAllocationList,
                                    unnamedParam1->AllocationCount);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnDestroyAllocation, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIDestroyContext(_In_ const D3DKMT_DESTROYCONTEXT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hContext);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnDestroyContext, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIDestroyDevice(_In_ const D3DKMT_DESTROYDEVICE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnDestroyDevice, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIDestroyOverlay(_In_ const D3DKMT_DESTROYOVERLAY* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hOverlay);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnDestroyOverlay, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIDestroySynchronizationObject(_In_ const D3DKMT_DESTROYSYNCHRONIZATIONOBJECT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hSyncObject);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnDestroySynchronizationObject, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIEscape(_In_ const D3DKMT_ESCAPE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    if (unnamedParam1->hDevice != 0)
        D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    if (unnamedParam1->hContext != 0)
        D3DKMT_REQUIRE_HANDLE(unnamedParam1->hContext);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pPrivateDriverData,
                                    unnamedParam1->PrivateDriverDataSize);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnEscape, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIFlipOverlay(_In_ const D3DKMT_FLIPOVERLAY* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hOverlay);
    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->pPrivateDriverData);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnFlipOverlay, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIGetContextSchedulingPriority(_Inout_ D3DKMT_GETCONTEXTSCHEDULINGPRIORITY* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hContext);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnGetContextSchedulingPriority, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIGetDeviceState(_Inout_ D3DKMT_GETDEVICESTATE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnGetDeviceState, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIGetDisplayModeList(_Inout_ D3DKMT_GETDISPLAYMODELIST* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pModeList,
                                    unnamedParam1->ModeCount);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnGetDisplayModeList, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIGetMultisampleMethodList(_Inout_ D3DKMT_GETMULTISAMPLEMETHODLIST* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pMethodList,
                                    unnamedParam1->MethodCount);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnGetMultisampleMethodList, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIGetPresentHistory(_Inout_ D3DKMT_GETPRESENTHISTORY* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pTokens,
                                    unnamedParam1->ProvidedSize);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnGetPresentHistory, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIGetRuntimeData(_In_ const D3DKMT_GETRUNTIMEDATA* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hGlobalShare);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pRuntimeData,
                                    unnamedParam1->RuntimeDataSize);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnGetRuntimeData, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIGetScanLine(_In_ D3DKMT_GETSCANLINE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnGetScanLine, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIGetSharedPrimaryHandle(_Inout_ D3DKMT_GETSHAREDPRIMARYHANDLE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnGetSharedPrimaryHandle, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIInvalidateActiveVidPn(_In_ const D3DKMT_INVALIDATEACTIVEVIDPN* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pPrivateDriverData,
                                    unnamedParam1->PrivateDriverDataSize);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnInvalidateActiveVidPn, unnamedParam1);
}

static NTSTATUS
CapturedDdDDILock(_Inout_ D3DKMT_LOCK* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAllocation);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pPages,
                                    unnamedParam1->NumPages);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnLock, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIOpenResource(_Inout_ D3DKMT_OPENRESOURCE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hGlobalShare);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pOpenAllocationInfo,
                                    unnamedParam1->NumAllocations);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pPrivateRuntimeData,
                                    unnamedParam1->PrivateRuntimeDataSize);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pResourcePrivateDriverData,
                                    unnamedParam1->ResourcePrivateDriverDataSize);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pTotalPrivateDriverDataBuffer,
                                    unnamedParam1->TotalPrivateDriverDataBufferSize);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnOpenResource, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIPollDisplayChildren(_In_ const D3DKMT_POLLDISPLAYCHILDREN* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    if (!unnamedParam1->PollAllAdapters)
        D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnPollDisplayChildren, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIPresent(_In_ D3DKMT_PRESENT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    if (unnamedParam1->BroadcastContextCount > D3DDDI_MAX_BROADCAST_CONTEXT)
        return STATUS_INVALID_PARAMETER;
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pSrcSubRects,
                                    unnamedParam1->SubRectCnt);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnPresent, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIQueryAdapterInfo(_Inout_ const D3DKMT_QUERYADAPTERINFO* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pPrivateDriverData,
                                    unnamedParam1->PrivateDriverDataSize);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnQueryAdapterInfo, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIQueryAllocationResidency(_In_ const D3DKMT_QUERYALLOCATIONRESIDENCY* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->phAllocationList,
                                    unnamedParam1->AllocationCount);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pResidencyStatus,
                                    unnamedParam1->AllocationCount);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnQueryAllocationResidency, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIQueryResourceInfo(_Inout_ D3DKMT_QUERYRESOURCEINFO* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hGlobalShare);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pPrivateRuntimeData,
                                    unnamedParam1->PrivateRuntimeDataSize);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnQueryResourceInfo, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIQueryStatistics(_Inout_ const D3DKMT_QUERYSTATISTICS* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnQueryStatistics, unnamedParam1);
}

NTSTATUS
APIENTRY
NtGdiDdDDIReleaseProcessVidPnSourceOwners(_In_ HANDLE unnamedParam1)
{
    D3DKMT_CALL_HANDLE_CALLBACK(RxgkIntPfnReleaseProcessVidPnSourceOwners, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIRender(_In_ D3DKMT_RENDER* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    if (unnamedParam1->BroadcastContextCount > D3DDDI_MAX_BROADCAST_CONTEXT)
        return STATUS_INVALID_PARAMETER;
    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->pNewCommandBuffer);
    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->pNewAllocationList);
    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->pNewPatchLocationList);
    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->pPrivateDriverData);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnRender, unnamedParam1);
}

static NTSTATUS
CapturedDdDDISetAllocationPriority(_In_ const D3DKMT_SETALLOCATIONPRIORITY* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->phAllocationList,
                                    unnamedParam1->AllocationCount);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pPriorities,
                                    unnamedParam1->AllocationCount);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnSetAllocationPriority, unnamedParam1);
}

static NTSTATUS
CapturedDdDDISetContextSchedulingPriority(_In_ const D3DKMT_SETCONTEXTSCHEDULINGPRIORITY* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hContext);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnSetContextSchedulingPriority, unnamedParam1);
}

static NTSTATUS
CapturedDdDDISetDisplayMode(_In_ const D3DKMT_SETDISPLAYMODE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnSetDisplayMode, unnamedParam1);
}

static NTSTATUS
CapturedDdDDISetDisplayPrivateDriverFormat(_In_ const D3DKMT_SETDISPLAYPRIVATEDRIVERFORMAT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnSetDisplayPrivateDriverFormat, unnamedParam1);
}

static NTSTATUS
CapturedDdDDISetGammaRamp(_In_ const D3DKMT_SETGAMMARAMP* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->pGammaRampRgb256x3x16);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnSetGammaRamp, unnamedParam1);
}


static NTSTATUS
CapturedDdDDISetQueuedLimit(_Inout_ const D3DKMT_SETQUEUEDLIMIT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnSetQueuedLimit, unnamedParam1);
}

static NTSTATUS
CapturedDdDDISetVidPnSourceOwner(_In_ const D3DKMT_SETVIDPNSOURCEOWNER* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pType,
                                    unnamedParam1->VidPnSourceCount);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pVidPnSourceId,
                                    unnamedParam1->VidPnSourceCount);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnSetVidPnSourceOwner, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIUnlock(_In_ const D3DKMT_UNLOCK* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->phAllocations,
                                    unnamedParam1->NumAllocations);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnUnlock, unnamedParam1);
}

/* Win7 WDDM 1.1 additions */

static NTSTATUS
CapturedDdDDICheckVidPnExclusiveOwnership(_In_ const D3DKMT_CHECKVIDPNEXCLUSIVEOWNERSHIP* unnamedParam1)
{
    NTSTATUS Status;

    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);

    Status = WddmBridgeRequireReady();
    if (!NT_SUCCESS(Status))
        return Status;

    return D3DKMTCheckVidPnExclusiveOwnership(unnamedParam1);
}

static NTSTATUS
CapturedDdDDICreateAllocation2(_Inout_ D3DKMT_CREATEALLOCATION* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pAllocationInfo,
                                    unnamedParam1->NumAllocations);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pPrivateDriverData,
                                    unnamedParam1->PrivateDriverDataSize);
    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->pPrivateRuntimeData);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnCreateAllocation, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIOpenResource2(_Inout_ D3DKMT_OPENRESOURCE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hGlobalShare);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pOpenAllocationInfo,
                                    unnamedParam1->NumAllocations);
    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->pPrivateRuntimeData);
    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->pResourcePrivateDriverData);
    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->pTotalPrivateDriverDataBuffer);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnOpenResource, unnamedParam1);
}

static NTSTATUS
CapturedDdDDICreateSynchronizationObject2(_Inout_ D3DKMT_CREATESYNCHRONIZATIONOBJECT2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    /* There are newer kinds than our headers' limit. dxgkrnl knows which it can do. */
    if (unnamedParam1->Info.Type <= 0)
        return STATUS_INVALID_PARAMETER;

    D3DKMT_CALL_CALLBACK(RxgkIntPfnCreateSynchronizationObject2, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIOpenSynchronizationObject(_Inout_ D3DKMT_OPENSYNCHRONIZATIONOBJECT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    unnamedParam1->hSyncObject = 0;
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS
CapturedDdDDIWaitForSynchronizationObject2(_In_ const D3DKMT_WAITFORSYNCHRONIZATIONOBJECT2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hContext);
    D3DKMT_REQUIRE_SYNC_COUNT(unnamedParam1->ObjectCount,
                              D3DDDI_MAX_OBJECT_WAITED_ON);
    {
        NTSTATUS Status = D3dkmtValidateHandleList(unnamedParam1->ObjectHandleArray,
                                                   unnamedParam1->ObjectCount,
                                                   D3DDDI_MAX_OBJECT_WAITED_ON);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    D3DKMT_CALL_CALLBACK(RxgkIntPfnWaitForSynchronizationObject2, unnamedParam1);
}

static NTSTATUS
CapturedDdDDISignalSynchronizationObject2(_In_ const D3DKMT_SIGNALSYNCHRONIZATIONOBJECT2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hContext);
    D3DKMT_REQUIRE_SYNC_COUNT(unnamedParam1->ObjectCount,
                              D3DDDI_MAX_OBJECT_SIGNALED);
    if (unnamedParam1->BroadcastContextCount > D3DDDI_MAX_BROADCAST_CONTEXT)
        return STATUS_INVALID_PARAMETER;
    {
        NTSTATUS Status = D3dkmtValidateHandleList(unnamedParam1->ObjectHandleArray,
                                                   unnamedParam1->ObjectCount,
                                                   D3DDDI_MAX_OBJECT_SIGNALED);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    D3DKMT_CALL_CALLBACK(RxgkIntPfnSignalSynchronizationObject2, unnamedParam1);
}

static NTSTATUS
CapturedDdDDICreateKeyedMutex(_Inout_ D3DKMT_CREATEKEYEDMUTEX* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS
CapturedDdDDIOpenKeyedMutex(_Inout_ D3DKMT_OPENKEYEDMUTEX* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS
CapturedDdDDIDestroyKeyedMutex(_In_ const D3DKMT_DESTROYKEYEDMUTEX* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS
CapturedDdDDIAcquireKeyedMutex(_Inout_ D3DKMT_ACQUIREKEYEDMUTEX* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS
CapturedDdDDIReleaseKeyedMutex(_Inout_ D3DKMT_RELEASEKEYEDMUTEX* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS
CapturedDdDDIGetOverlayState(_Inout_ D3DKMT_GETOVERLAYSTATE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    unnamedParam1->OverlayEnabled = FALSE;
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS
CapturedDdDDICheckSharedResourceAccess(_In_ const D3DKMT_CHECKSHAREDRESOURCEACCESS* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS
CapturedDdDDIConfigureSharedResource(_In_ const D3DKMT_CONFIGURESHAREDRESOURCE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIGetPresentQueueEvent(_In_ D3DKMT_HANDLE hAdapter,
                               _Inout_ HANDLE* unnamedParam2)
{
    if (!unnamedParam2)
        return STATUS_INVALID_PARAMETER;
    D3DKMT_REQUIRE_HANDLE(hAdapter);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS
CapturedDdDDIUpdateOverlay(_In_ const D3DKMT_UPDATEOVERLAY* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hOverlay);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnUpdateOverlay, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIWaitForIdle(_In_ const D3DKMT_WAITFORIDLE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnWaitForIdle, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIWaitForSynchronizationObject(_In_ const D3DKMT_WAITFORSYNCHRONIZATIONOBJECT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hContext);
    D3DKMT_REQUIRE_SYNC_COUNT(unnamedParam1->ObjectCount,
                              D3DDDI_MAX_OBJECT_WAITED_ON);
    {
        NTSTATUS Status = D3dkmtValidateHandleList(unnamedParam1->ObjectHandleArray,
                                                   unnamedParam1->ObjectCount,
                                                   D3DDDI_MAX_OBJECT_WAITED_ON);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    D3DKMT_CALL_CALLBACK(RxgkIntPfnWaitForSynchronizationObject, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIWaitForVerticalBlankEvent(_In_ const D3DKMT_WAITFORVERTICALBLANKEVENT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnWaitForVerticalBlankEvent, unnamedParam1);
}

static NTSTATUS
CapturedDdDDISignalSynchronizationObject(_In_ const D3DKMT_SIGNALSYNCHRONIZATIONOBJECT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hContext);
    D3DKMT_REQUIRE_SYNC_COUNT(unnamedParam1->ObjectCount,
                              D3DDDI_MAX_OBJECT_SIGNALED);
    {
        NTSTATUS Status = D3dkmtValidateHandleList(unnamedParam1->ObjectHandleArray,
                                                   unnamedParam1->ObjectCount,
                                                   D3DDDI_MAX_OBJECT_SIGNALED);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    D3DKMT_CALL_CALLBACK(RxgkIntPfnSignalSynchronizationObject, unnamedParam1);
}

/* ---- WDDM 1.2 additions ------------------------------------------------ */

static NTSTATUS
CapturedDdDDIEnumAdapters(_Inout_ D3DKMT_ENUMADAPTERS* unnamedParam1)
{
    NTSTATUS Status = D3dkmtValidateWddmThunk(unnamedParam1);
    if (!NT_SUCCESS(Status))
        return Status;

    return D3DKMTEnumAdapters(unnamedParam1);
}

static NTSTATUS
CapturedDdDDIEnumAdapters2(_Inout_ D3DKMT_ENUMADAPTERS2* unnamedParam1)
{
    NTSTATUS Status = D3dkmtValidateWddmThunk(unnamedParam1);
    if (!NT_SUCCESS(Status))
        return Status;

    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->pAdapters);
    return D3DKMTEnumAdapters2(unnamedParam1);
}

static NTSTATUS
CapturedDdDDIOpenAdapterFromLuid(_Inout_ D3DKMT_OPENADAPTERFROMLUID* unnamedParam1)
{
    NTSTATUS Status = D3dkmtValidateWddmThunk(unnamedParam1);
    if (!NT_SUCCESS(Status))
        return Status;

    return D3DKMTOpenAdapterFromLuid(unnamedParam1);
}

static NTSTATUS
CapturedDdDDIOfferAllocations(_In_ const D3DKMT_OFFERALLOCATIONS* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    {
        NTSTATUS Status = D3dkmtValidateAllocationListChoice(unnamedParam1->pResources,
                                                             unnamedParam1->HandleList,
                                                             unnamedParam1->NumAllocations);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    D3DKMT_CALL_CALLBACK(RxgkIntPfnOfferAllocations, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIReclaimAllocations(_Inout_ D3DKMT_RECLAIMALLOCATIONS* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    {
        NTSTATUS Status = D3dkmtValidateAllocationListChoice(unnamedParam1->pResources,
                                                             unnamedParam1->HandleList,
                                                             unnamedParam1->NumAllocations);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->pDiscarded);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnReclaimAllocations, unnamedParam1);
}

static NTSTATUS
CapturedDdDDISetVidPnSourceOwner1(_In_ const D3DKMT_SETVIDPNSOURCEOWNER1* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->Version0.hDevice);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->Version0.pType,
                                    unnamedParam1->Version0.VidPnSourceCount);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->Version0.pVidPnSourceId,
                                    unnamedParam1->Version0.VidPnSourceCount);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnSetVidPnSourceOwner1, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIWaitForVerticalBlankEvent2(_In_ const D3DKMT_WAITFORVERTICALBLANKEVENT2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    if (unnamedParam1->NumObjects > D3DKMT_MAX_WAITFORVERTICALBLANK_OBJECTS)
        return STATUS_INVALID_PARAMETER;
    D3DKMT_CALL_CALLBACK(RxgkIntPfnWaitForVerticalBlankEvent2, unnamedParam1);
}

/* ---- WDDM 2.0 additions ------------------------------------------------ */

static NTSTATUS
CapturedDdDDIMakeResident(_Inout_ D3DDDI_MAKERESIDENT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hPagingQueue);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->AllocationList,
                                    unnamedParam1->NumAllocations);
    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->PriorityList);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnMakeResident, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIEvict(_Inout_ D3DKMT_EVICT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->AllocationList,
                                    unnamedParam1->NumAllocations);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnEvict, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIQueryVideoMemoryInfo(_Inout_ D3DKMT_QUERYVIDEOMEMORYINFO* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnQueryVideoMemoryInfo, unnamedParam1);
}

static NTSTATUS
CapturedDdDDICreatePagingQueue(_Inout_ D3DKMT_CREATEPAGINGQUEUE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnCreatePagingQueue, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIDestroyPagingQueue(_Inout_ D3DDDI_DESTROYPAGINGQUEUE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hPagingQueue);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnDestroyPagingQueue, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIReserveGpuVirtualAddress(_Inout_ D3DDDI_RESERVEGPUVIRTUALADDRESS* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    /* hAdapter / hPagingQueue alias the same union; both forms require it set. */
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnReserveGpuVirtualAddress, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIMapGpuVirtualAddress(_Inout_ D3DDDI_MAPGPUVIRTUALADDRESS* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hPagingQueue);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnMapGpuVirtualAddress, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIFreeGpuVirtualAddress(_In_ const D3DKMT_FREEGPUVIRTUALADDRESS* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hAdapter);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnFreeGpuVirtualAddress, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIUpdateGpuVirtualAddress(_In_ const D3DKMT_UPDATEGPUVIRTUALADDRESS* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_USER_POINTER(unnamedParam1->Operations);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnUpdateGpuVirtualAddress, unnamedParam1);
}

static NTSTATUS
CapturedDdDDIWaitForSynchronizationObjectFromCpu(_In_ const D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMCPU* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_SYNC_COUNT(unnamedParam1->ObjectCount, D3DDDI_MAX_OBJECT_WAITED_ON);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->ObjectHandleArray,
                                    unnamedParam1->ObjectCount);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->FenceValueArray,
                                    unnamedParam1->ObjectCount);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnWaitForSynchronizationObjectFromCpu, unnamedParam1);
}

static NTSTATUS
CapturedDdDDISignalSynchronizationObjectFromCpu(_In_ const D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMCPU* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_SYNC_COUNT(unnamedParam1->ObjectCount, D3DDDI_MAX_OBJECT_SIGNALED);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->ObjectHandleArray,
                                    unnamedParam1->ObjectCount);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->FenceValueArray,
                                    unnamedParam1->ObjectCount);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnSignalSynchronizationObjectFromCpu, unnamedParam1);
}

/* The values are checked in dxgkrnl, who knows which kind of fence it is. */
static NTSTATUS
CapturedDdDDIWaitForSynchronizationObjectFromGpu(_In_ const D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMGPU* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hContext);
    D3DKMT_REQUIRE_SYNC_COUNT(unnamedParam1->ObjectCount, D3DDDI_MAX_OBJECT_WAITED_ON);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->ObjectHandleArray,
                                    unnamedParam1->ObjectCount);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnWaitForSynchronizationObjectFromGpu, unnamedParam1);
}

static NTSTATUS
CapturedDdDDISignalSynchronizationObjectFromGpu(_In_ const D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMGPU* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hContext);
    D3DKMT_REQUIRE_SYNC_COUNT(unnamedParam1->ObjectCount, D3DDDI_MAX_OBJECT_SIGNALED);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->ObjectHandleArray,
                                    unnamedParam1->ObjectCount);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnSignalSynchronizationObjectFromGpu, unnamedParam1);
}

static NTSTATUS
CapturedDdDDISignalSynchronizationObjectFromGpu2(_In_ const D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMGPU2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_SYNC_COUNT(unnamedParam1->BroadcastContextCount, D3DDDI_MAX_BROADCAST_CONTEXT);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->BroadcastContextArray,
                                    unnamedParam1->BroadcastContextCount);
    if (unnamedParam1->ObjectCount > D3DDDI_MAX_OBJECT_SIGNALED)
        return STATUS_INVALID_PARAMETER;
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->ObjectHandleArray,
                                    unnamedParam1->ObjectCount);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnSignalSynchronizationObjectFromGpu2, unnamedParam1);
}

/* ---- WDDM 2.x contract stubs (validate NULL; full impl pending dxgkrnl) ---- */

NTSTATUS
APIENTRY
NtGdiDdDDIDestroyAllocation2(_In_ const struct _D3DKMT_DESTROYALLOCATION2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDILock2(_Inout_ struct _D3DKMT_LOCK2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIUnlock2(_In_ const struct _D3DKMT_UNLOCK2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDICreateHwQueue(_Inout_ struct _D3DKMT_CREATEHWQUEUE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIDestroyHwQueue(_In_ const struct _D3DKMT_DESTROYHWQUEUE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDISubmitCommandToHwQueue(_In_ const struct _D3DKMT_SUBMITCOMMANDTOHWQUEUE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS
CapturedDdDDISubmitCommand(_In_ const D3DKMT_SUBMITCOMMAND* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_SYNC_COUNT(unnamedParam1->BroadcastContextCount, D3DDDI_MAX_BROADCAST_CONTEXT);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->BroadcastContext[0]);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pPrivateDriverData,
                                    unnamedParam1->PrivateDriverDataSize);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->HistoryBufferArray,
                                    unnamedParam1->NumHistoryBuffers);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnSubmitCommand, unnamedParam1);
}

NTSTATUS
APIENTRY
NtGdiDdDDIGetAllocationPriority(_In_ const struct _D3DKMT_GETALLOCATIONPRIORITY* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIUpdateAllocationProperty(_Inout_ struct D3DDDI_UPDATEALLOCPROPERTY* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIChangeVideoMemoryReservation(_In_ const struct _D3DKMT_CHANGEVIDEOMMEMORYRESERVATION* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDISetStablePowerState(_In_ const struct _D3DKMT_SETSTABLEPOWERSTATE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIQueryClockCalibration(_Inout_ struct _D3DKMT_QUERYCLOCKCALIBRATION* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDISetContextInProcessSchedulingPriority(_In_ const struct _D3DKMT_SETCONTEXTINPROCESSSCHEDULINGPRIORITY* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIGetContextInProcessSchedulingPriority(_Inout_ struct _D3DKMT_GETCONTEXTINPROCESSSCHEDULINGPRIORITY* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIRegisterTrimNotification(_Inout_ struct _D3DKMT_REGISTERTRIMNOTIFICATION* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIUnregisterTrimNotification(_Inout_ struct _D3DKMT_UNREGISTERTRIMNOTIFICATION* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIRegisterBudgetChangeNotification(_Inout_ struct _D3DKMT_REGISTERBUDGETCHANGENOTIFICATION* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIUnregisterBudgetChangeNotification(_Inout_ struct _D3DKMT_UNREGISTERBUDGETCHANGENOTIFICATION* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIInvalidateCache(_In_ const struct _D3DKMT_INVALIDATECACHE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIGetSharedResourceAdapterLuid(_Inout_ struct _D3DKMT_GETSHAREDRESOURCEADAPTERLUID* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIOpenResourceFromNtHandle(_Inout_ struct _D3DKMT_OPENRESOURCEFROMNTHANDLE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIQueryResourceInfoFromNtHandle(_Inout_ struct _D3DKMT_QUERYRESOURCEINFOFROMNTHANDLE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIOpenSyncObjectFromNtHandle(_Inout_ struct _D3DKMT_OPENSYNCOBJECTFROMNTHANDLE* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIOpenSyncObjectFromNtHandle2(_Inout_ struct _D3DKMT_OPENSYNCOBJECTFROMNTHANDLE2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIOpenSyncObjectNtHandleFromName(_Inout_ struct _D3DKMT_OPENSYNCOBJECTNTHANDLEFROMNAME* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIOpenNtHandleFromName(_Inout_ struct _D3DKMT_OPENNTHANDLEFROMNAME* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDICreateOutputDupl(_In_ const struct _D3DKMT_CREATE_OUTPUTDUPL* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIDestroyOutputDupl(_In_ const struct _D3DKMT_DESTROY_OUTPUTDUPL* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIOutputDuplGetFrameInfo(_Inout_ struct _D3DKMT_OUTPUTDUPL_GET_FRAMEINFO* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIOutputDuplGetMetaData(_Inout_ struct _D3DKMT_OUTPUTDUPL_METADATA* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIOutputDuplGetPointerShapeData(_Inout_ struct _D3DKMT_OUTPUTDUPL_GET_POINTER_SHAPE_DATA* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIOutputDuplPresent(_In_ const struct _D3DKMT_OUTPUTDUPLPRESENT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIOutputDuplReleaseFrame(_In_ const struct _D3DKMT_OUTPUTDUPL_RELEASE_FRAME* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIPresentMultiPlaneOverlay(_In_ const struct _D3DKMT_PRESENT_MULTIPLANE_OVERLAY* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDICheckMultiPlaneOverlaySupport(_Inout_ struct _D3DKMT_CHECKMULTIPLANEOVERLAYSUPPORT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

/* ---- WDDM 2.x extended contract stubs (v2 keyed mutex / MPO / misc) ---- */

NTSTATUS
APIENTRY
NtGdiDdDDIEnumAdapters3(_Inout_ struct _D3DKMT_ENUMADAPTERS3* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIAcquireKeyedMutex2(_Inout_ struct _D3DKMT_ACQUIREKEYEDMUTEX2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDICreateKeyedMutex2(_Inout_ struct _D3DKMT_CREATEKEYEDMUTEX2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIOpenKeyedMutex2(_Inout_ struct _D3DKMT_OPENKEYEDMUTEX2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIReleaseKeyedMutex2(_Inout_ struct _D3DKMT_RELEASEKEYEDMUTEX2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDICancelPresents(_In_ const struct _D3DKMT_CANCEL_PRESENTS* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS
CapturedDdDDICreateContextVirtual(_Inout_ D3DKMT_CREATECONTEXTVIRTUAL* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    D3DKMT_REQUIRE_HANDLE(unnamedParam1->hDevice);
    D3DKMT_REQUIRE_POINTER_OR_EMPTY(unnamedParam1->pPrivateDriverData,
                                    unnamedParam1->PrivateDriverDataSize);
    D3DKMT_CALL_CALLBACK(RxgkIntPfnCreateContextVirtual, unnamedParam1);
}

NTSTATUS
APIENTRY
NtGdiDdDDIGetDWMVerticalBlankEvent(_In_ const struct _D3DKMT_GETVERTICALBLANKEVENT* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIGetMultiPlaneOverlayCaps(_Inout_ struct _D3DKMT_GET_MULTIPLANE_OVERLAY_CAPS* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIQueryVidPnExclusiveOwnership(_Inout_ struct _D3DKMT_QUERYVIDPNEXCLUSIVEOWNERSHIP* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDISetSyncRefreshCountWaitTarget(_In_ const struct _D3DKMT_SETSYNCREFRESHCOUNTWAITTARGET* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDISetVidPnSourceOwner2(_In_ const struct _D3DKMT_SETVIDPNSOURCEOWNER2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDICheckMultiPlaneOverlaySupport2(_Inout_ struct _D3DKMT_CHECKMULTIPLANEOVERLAYSUPPORT2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDICheckMultiPlaneOverlaySupport3(_Inout_ struct _D3DKMT_CHECKMULTIPLANEOVERLAYSUPPORT3* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIPresentMultiPlaneOverlay2(_In_ const struct _D3DKMT_PRESENT_MULTIPLANE_OVERLAY2* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
APIENTRY
NtGdiDdDDIPresentMultiPlaneOverlay3(_In_ const struct _D3DKMT_PRESENT_MULTIPLANE_OVERLAY3* unnamedParam1)
{
    RETURN_STATUS_IF_NULL(unnamedParam1);
    return STATUS_NOT_IMPLEMENTED;
}

/*
 * D3DKMTShareObjects — multi-argument NT-handle sharing entry point.
 * Validate the documented argument contract (cObjects in [1,N], non-NULL
 * object list and output handle), then report the operation as unimplemented.
 */
NTSTATUS
APIENTRY
NtGdiDdDDIShareObjects(_In_ UINT cObjects,
                       _In_reads_(cObjects) const D3DKMT_HANDLE* hObjects,
                       _In_ PVOID pObjectAttributes,
                       _In_ DWORD dwDesiredAccess,
                       _Out_ HANDLE* phSharedNtHandle)
{
    UNREFERENCED_PARAMETER(pObjectAttributes);
    UNREFERENCED_PARAMETER(dwDesiredAccess);

    if (cObjects == 0 || hObjects == NULL || phSharedNtHandle == NULL)
        return STATUS_INVALID_PARAMETER;

    return STATUS_NOT_IMPLEMENTED;
}

/* THE SYSTEM CALLS ***********************************************************/

/* The program only passes something in. */
#define D3DKMT_SYSCALL_IN(Name, Type)                                    \
NTSTATUS                                                                 \
APIENTRY                                                                 \
NtGdi##Name(_In_ const Type *Argument)                                   \
{                                                                        \
    Type Captured;                                                       \
    NTSTATUS Status;                                                     \
                                                                         \
    Status = D3dkmtCaptureArgument(&Captured, Argument, sizeof(Captured)); \
    if (NT_SUCCESS(Status))                                              \
        Status = Captured##Name(&Captured);                              \
    return Status;                                                       \
}

/* The structure also carries the answers. */
#define D3DKMT_SYSCALL_INOUT(Name, Type)                                 \
NTSTATUS                                                                 \
APIENTRY                                                                 \
NtGdi##Name(_Inout_ Type *Argument)                                      \
{                                                                        \
    Type Captured;                                                       \
    NTSTATUS Status, ReturnStatus;                                       \
                                                                         \
    Status = D3dkmtCaptureArgument(&Captured, Argument, sizeof(Captured)); \
    if (!NT_SUCCESS(Status))                                             \
        return Status;                                                   \
    Status = Captured##Name(&Captured);                                  \
    ReturnStatus = D3dkmtReturnArgument(Argument, &Captured, sizeof(Captured)); \
    return NT_SUCCESS(Status) ? ReturnStatus : Status;                   \
}

D3DKMT_SYSCALL_IN(DdDDISharedPrimaryLockNotification, D3DKMT_SHAREDPRIMARYLOCKNOTIFICATION)
D3DKMT_SYSCALL_IN(DdDDISharedPrimaryUnLockNotification, D3DKMT_SHAREDPRIMARYUNLOCKNOTIFICATION)
D3DKMT_SYSCALL_INOUT(DdDDIOpenAdapterFromGdiDisplayName, D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME)
D3DKMT_SYSCALL_INOUT(DdDDIOpenAdapterFromHdc, D3DKMT_OPENADAPTERFROMHDC)
D3DKMT_SYSCALL_INOUT(DdDDIOpenAdapterFromDeviceName, D3DKMT_OPENADAPTERFROMDEVICENAME)
D3DKMT_SYSCALL_INOUT(DdDDICreateAllocation, D3DKMT_CREATEALLOCATION)
D3DKMT_SYSCALL_IN(DdDDICheckMonitorPowerState, D3DKMT_CHECKMONITORPOWERSTATE)
D3DKMT_SYSCALL_IN(DdDDICheckOcclusion, D3DKMT_CHECKOCCLUSION)
D3DKMT_SYSCALL_IN(DdDDICloseAdapter, D3DKMT_CLOSEADAPTER)
D3DKMT_SYSCALL_INOUT(DdDDICreateContext, D3DKMT_CREATECONTEXT)
D3DKMT_SYSCALL_INOUT(DdDDICreateDevice, D3DKMT_CREATEDEVICE)
D3DKMT_SYSCALL_INOUT(DdDDICreateOverlay, D3DKMT_CREATEOVERLAY)
D3DKMT_SYSCALL_INOUT(DdDDICreateSynchronizationObject, D3DKMT_CREATESYNCHRONIZATIONOBJECT)
D3DKMT_SYSCALL_IN(DdDDIDestroyAllocation, D3DKMT_DESTROYALLOCATION)
D3DKMT_SYSCALL_IN(DdDDIDestroyContext, D3DKMT_DESTROYCONTEXT)
D3DKMT_SYSCALL_IN(DdDDIDestroyDevice, D3DKMT_DESTROYDEVICE)
D3DKMT_SYSCALL_IN(DdDDIDestroyOverlay, D3DKMT_DESTROYOVERLAY)
D3DKMT_SYSCALL_IN(DdDDIDestroySynchronizationObject, D3DKMT_DESTROYSYNCHRONIZATIONOBJECT)
D3DKMT_SYSCALL_IN(DdDDIEscape, D3DKMT_ESCAPE)
D3DKMT_SYSCALL_IN(DdDDIFlipOverlay, D3DKMT_FLIPOVERLAY)
D3DKMT_SYSCALL_INOUT(DdDDIGetContextSchedulingPriority, D3DKMT_GETCONTEXTSCHEDULINGPRIORITY)
D3DKMT_SYSCALL_INOUT(DdDDIGetDeviceState, D3DKMT_GETDEVICESTATE)
D3DKMT_SYSCALL_INOUT(DdDDIGetDisplayModeList, D3DKMT_GETDISPLAYMODELIST)
D3DKMT_SYSCALL_INOUT(DdDDIGetMultisampleMethodList, D3DKMT_GETMULTISAMPLEMETHODLIST)
D3DKMT_SYSCALL_INOUT(DdDDIGetPresentHistory, D3DKMT_GETPRESENTHISTORY)
D3DKMT_SYSCALL_IN(DdDDIGetRuntimeData, D3DKMT_GETRUNTIMEDATA)
D3DKMT_SYSCALL_INOUT(DdDDIGetScanLine, D3DKMT_GETSCANLINE)
D3DKMT_SYSCALL_INOUT(DdDDIGetSharedPrimaryHandle, D3DKMT_GETSHAREDPRIMARYHANDLE)
D3DKMT_SYSCALL_IN(DdDDIInvalidateActiveVidPn, D3DKMT_INVALIDATEACTIVEVIDPN)
D3DKMT_SYSCALL_INOUT(DdDDILock, D3DKMT_LOCK)
D3DKMT_SYSCALL_IN(DdDDIUnlock, D3DKMT_UNLOCK)
D3DKMT_SYSCALL_INOUT(DdDDIOpenResource, D3DKMT_OPENRESOURCE)
D3DKMT_SYSCALL_IN(DdDDIPollDisplayChildren, D3DKMT_POLLDISPLAYCHILDREN)
D3DKMT_SYSCALL_INOUT(DdDDIPresent, D3DKMT_PRESENT)
D3DKMT_SYSCALL_IN(DdDDIQueryAdapterInfo, D3DKMT_QUERYADAPTERINFO)
D3DKMT_SYSCALL_IN(DdDDIQueryAllocationResidency, D3DKMT_QUERYALLOCATIONRESIDENCY)
D3DKMT_SYSCALL_INOUT(DdDDIQueryResourceInfo, D3DKMT_QUERYRESOURCEINFO)
D3DKMT_SYSCALL_IN(DdDDIQueryStatistics, D3DKMT_QUERYSTATISTICS)
D3DKMT_SYSCALL_INOUT(DdDDIRender, D3DKMT_RENDER)
D3DKMT_SYSCALL_IN(DdDDISetAllocationPriority, D3DKMT_SETALLOCATIONPRIORITY)
D3DKMT_SYSCALL_IN(DdDDISetContextSchedulingPriority, D3DKMT_SETCONTEXTSCHEDULINGPRIORITY)
D3DKMT_SYSCALL_IN(DdDDISetDisplayMode, D3DKMT_SETDISPLAYMODE)
D3DKMT_SYSCALL_IN(DdDDISetDisplayPrivateDriverFormat, D3DKMT_SETDISPLAYPRIVATEDRIVERFORMAT)
D3DKMT_SYSCALL_IN(DdDDISetGammaRamp, D3DKMT_SETGAMMARAMP)
D3DKMT_SYSCALL_IN(DdDDISetQueuedLimit, D3DKMT_SETQUEUEDLIMIT)
D3DKMT_SYSCALL_IN(DdDDISetVidPnSourceOwner, D3DKMT_SETVIDPNSOURCEOWNER)
D3DKMT_SYSCALL_IN(DdDDICheckVidPnExclusiveOwnership, D3DKMT_CHECKVIDPNEXCLUSIVEOWNERSHIP)
D3DKMT_SYSCALL_INOUT(DdDDICreateAllocation2, D3DKMT_CREATEALLOCATION)
D3DKMT_SYSCALL_INOUT(DdDDIOpenResource2, D3DKMT_OPENRESOURCE)
D3DKMT_SYSCALL_INOUT(DdDDICreateSynchronizationObject2, D3DKMT_CREATESYNCHRONIZATIONOBJECT2)
D3DKMT_SYSCALL_INOUT(DdDDIOpenSynchronizationObject, D3DKMT_OPENSYNCHRONIZATIONOBJECT)
D3DKMT_SYSCALL_IN(DdDDIWaitForSynchronizationObject2, D3DKMT_WAITFORSYNCHRONIZATIONOBJECT2)
D3DKMT_SYSCALL_IN(DdDDISignalSynchronizationObject2, D3DKMT_SIGNALSYNCHRONIZATIONOBJECT2)
D3DKMT_SYSCALL_INOUT(DdDDICreateKeyedMutex, D3DKMT_CREATEKEYEDMUTEX)
D3DKMT_SYSCALL_INOUT(DdDDIOpenKeyedMutex, D3DKMT_OPENKEYEDMUTEX)
D3DKMT_SYSCALL_IN(DdDDIDestroyKeyedMutex, D3DKMT_DESTROYKEYEDMUTEX)
D3DKMT_SYSCALL_INOUT(DdDDIAcquireKeyedMutex, D3DKMT_ACQUIREKEYEDMUTEX)
D3DKMT_SYSCALL_INOUT(DdDDIReleaseKeyedMutex, D3DKMT_RELEASEKEYEDMUTEX)
D3DKMT_SYSCALL_INOUT(DdDDIGetOverlayState, D3DKMT_GETOVERLAYSTATE)
D3DKMT_SYSCALL_IN(DdDDICheckSharedResourceAccess, D3DKMT_CHECKSHAREDRESOURCEACCESS)
D3DKMT_SYSCALL_IN(DdDDIConfigureSharedResource, D3DKMT_CONFIGURESHAREDRESOURCE)
D3DKMT_SYSCALL_IN(DdDDIUpdateOverlay, D3DKMT_UPDATEOVERLAY)
D3DKMT_SYSCALL_IN(DdDDIWaitForIdle, D3DKMT_WAITFORIDLE)
D3DKMT_SYSCALL_IN(DdDDIWaitForSynchronizationObject, D3DKMT_WAITFORSYNCHRONIZATIONOBJECT)
D3DKMT_SYSCALL_IN(DdDDIWaitForVerticalBlankEvent, D3DKMT_WAITFORVERTICALBLANKEVENT)
D3DKMT_SYSCALL_IN(DdDDISignalSynchronizationObject, D3DKMT_SIGNALSYNCHRONIZATIONOBJECT)
D3DKMT_SYSCALL_INOUT(DdDDIEnumAdapters, D3DKMT_ENUMADAPTERS)
D3DKMT_SYSCALL_INOUT(DdDDIEnumAdapters2, D3DKMT_ENUMADAPTERS2)
D3DKMT_SYSCALL_INOUT(DdDDIOpenAdapterFromLuid, D3DKMT_OPENADAPTERFROMLUID)
D3DKMT_SYSCALL_IN(DdDDIOfferAllocations, D3DKMT_OFFERALLOCATIONS)
D3DKMT_SYSCALL_INOUT(DdDDIReclaimAllocations, D3DKMT_RECLAIMALLOCATIONS)
D3DKMT_SYSCALL_IN(DdDDISetVidPnSourceOwner1, D3DKMT_SETVIDPNSOURCEOWNER1)
D3DKMT_SYSCALL_IN(DdDDIWaitForVerticalBlankEvent2, D3DKMT_WAITFORVERTICALBLANKEVENT2)
D3DKMT_SYSCALL_INOUT(DdDDIMakeResident, D3DDDI_MAKERESIDENT)
D3DKMT_SYSCALL_INOUT(DdDDIEvict, D3DKMT_EVICT)
D3DKMT_SYSCALL_INOUT(DdDDIQueryVideoMemoryInfo, D3DKMT_QUERYVIDEOMEMORYINFO)
D3DKMT_SYSCALL_INOUT(DdDDICreatePagingQueue, D3DKMT_CREATEPAGINGQUEUE)
D3DKMT_SYSCALL_INOUT(DdDDIDestroyPagingQueue, D3DDDI_DESTROYPAGINGQUEUE)
D3DKMT_SYSCALL_INOUT(DdDDIReserveGpuVirtualAddress, D3DDDI_RESERVEGPUVIRTUALADDRESS)
D3DKMT_SYSCALL_INOUT(DdDDIMapGpuVirtualAddress, D3DDDI_MAPGPUVIRTUALADDRESS)
D3DKMT_SYSCALL_IN(DdDDIFreeGpuVirtualAddress, D3DKMT_FREEGPUVIRTUALADDRESS)
D3DKMT_SYSCALL_IN(DdDDIUpdateGpuVirtualAddress, D3DKMT_UPDATEGPUVIRTUALADDRESS)
D3DKMT_SYSCALL_IN(DdDDISubmitCommand, D3DKMT_SUBMITCOMMAND)
D3DKMT_SYSCALL_INOUT(DdDDICreateContextVirtual, D3DKMT_CREATECONTEXTVIRTUAL)
D3DKMT_SYSCALL_IN(DdDDIWaitForSynchronizationObjectFromCpu, D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMCPU)
D3DKMT_SYSCALL_IN(DdDDISignalSynchronizationObjectFromCpu, D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMCPU)
D3DKMT_SYSCALL_IN(DdDDIWaitForSynchronizationObjectFromGpu, D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMGPU)
D3DKMT_SYSCALL_IN(DdDDISignalSynchronizationObjectFromGpu, D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMGPU)
D3DKMT_SYSCALL_IN(DdDDISignalSynchronizationObjectFromGpu2, D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMGPU2)
