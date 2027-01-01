/*
 * PROJECT:     PawOS NT Layer DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Event tracing for programs that offer events (Vista and later)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * PawOS has no event tracing sessions yet, so nobody can ever switch a
 * provider on. That is a normal state on Windows too: programs may register,
 * are never told to start, and what they write goes nowhere.
 */

#include <ntdll.h>

#include <ndk/sefuncs.h>
#include <evntprov.h>

static LONG EtwpLastRegistration;

ULONG
NTAPI
EtwEventRegister(
    _In_ LPCGUID ProviderId,
    _In_opt_ PENABLECALLBACK EnableCallback,
    _In_opt_ PVOID CallbackContext,
    _Out_ PREGHANDLE RegHandle)
{
    UNREFERENCED_PARAMETER(EnableCallback);
    UNREFERENCED_PARAMETER(CallbackContext);

    if (!ProviderId || !RegHandle)
        return ERROR_INVALID_PARAMETER;

    /* Each one gets a number of its own that is never 0 */
    *RegHandle = (ULONG)InterlockedIncrement(&EtwpLastRegistration);
    return ERROR_SUCCESS;
}

ULONG
NTAPI
EtwEventUnregister(
    _In_ REGHANDLE RegHandle)
{
    return RegHandle ? ERROR_SUCCESS : ERROR_INVALID_HANDLE;
}

BOOLEAN
NTAPI
EtwEventEnabled(
    _In_ REGHANDLE RegHandle,
    _In_ PCEVENT_DESCRIPTOR EventDescriptor)
{
    UNREFERENCED_PARAMETER(RegHandle);
    UNREFERENCED_PARAMETER(EventDescriptor);
    return FALSE;
}

BOOLEAN
NTAPI
EtwEventProviderEnabled(
    _In_ REGHANDLE RegHandle,
    _In_ UCHAR Level,
    _In_ ULONGLONG Keyword)
{
    UNREFERENCED_PARAMETER(RegHandle);
    UNREFERENCED_PARAMETER(Level);
    UNREFERENCED_PARAMETER(Keyword);
    return FALSE;
}

ULONG
NTAPI
EtwEventWrite(
    _In_ REGHANDLE RegHandle,
    _In_ PCEVENT_DESCRIPTOR EventDescriptor,
    _In_ ULONG UserDataCount,
    _In_reads_opt_(UserDataCount) PEVENT_DATA_DESCRIPTOR UserData)
{
    UNREFERENCED_PARAMETER(EventDescriptor);
    UNREFERENCED_PARAMETER(UserDataCount);
    UNREFERENCED_PARAMETER(UserData);
    return RegHandle ? ERROR_SUCCESS : ERROR_INVALID_HANDLE;
}

ULONG
NTAPI
EtwEventWriteTransfer(
    _In_ REGHANDLE RegHandle,
    _In_ PCEVENT_DESCRIPTOR EventDescriptor,
    _In_opt_ LPCGUID ActivityId,
    _In_opt_ LPCGUID RelatedActivityId,
    _In_ ULONG UserDataCount,
    _In_reads_opt_(UserDataCount) PEVENT_DATA_DESCRIPTOR UserData)
{
    UNREFERENCED_PARAMETER(ActivityId);
    UNREFERENCED_PARAMETER(RelatedActivityId);
    return EtwEventWrite(RegHandle, EventDescriptor, UserDataCount, UserData);
}

ULONG
NTAPI
EtwEventWriteString(
    _In_ REGHANDLE RegHandle,
    _In_ UCHAR Level,
    _In_ ULONGLONG Keyword,
    _In_ PCWSTR String)
{
    UNREFERENCED_PARAMETER(Level);
    UNREFERENCED_PARAMETER(Keyword);
    UNREFERENCED_PARAMETER(String);
    return RegHandle ? ERROR_SUCCESS : ERROR_INVALID_HANDLE;
}

ULONG
NTAPI
EtwEventSetInformation(
    _In_ REGHANDLE RegHandle,
    _In_ ULONG InformationClass,
    _In_reads_bytes_(InformationLength) PVOID Information,
    _In_ ULONG InformationLength)
{
    UNREFERENCED_PARAMETER(InformationClass);
    UNREFERENCED_PARAMETER(Information);
    UNREFERENCED_PARAMETER(InformationLength);
    return RegHandle ? ERROR_SUCCESS : ERROR_INVALID_HANDLE;
}

ULONG
NTAPI
EtwEventWriteEx(
    _In_ REGHANDLE RegHandle,
    _In_ PCEVENT_DESCRIPTOR EventDescriptor,
    _In_ ULONG64 Filter,
    _In_ ULONG Flags,
    _In_opt_ LPCGUID ActivityId,
    _In_opt_ LPCGUID RelatedActivityId,
    _In_ ULONG UserDataCount,
    _In_reads_opt_(UserDataCount) PEVENT_DATA_DESCRIPTOR UserData)
{
    UNREFERENCED_PARAMETER(Filter);
    UNREFERENCED_PARAMETER(Flags);
    return EtwEventWriteTransfer(RegHandle, EventDescriptor, ActivityId, RelatedActivityId, UserDataCount, UserData);
}

/* Each thread carries the ID of the activity it works for */
ULONG
NTAPI
EtwEventActivityIdControl(
    _In_ ULONG ControlCode,
    _Inout_ LPGUID ActivityId)
{
    LPGUID Current = (LPGUID)&NtCurrentTeb()->ActivityId;
    GUID Old = *Current;
    GUID New;

    if (!ActivityId)
        return ERROR_INVALID_PARAMETER;

    switch (ControlCode)
    {
        case 1: /* EVENT_ACTIVITY_CTRL_GET_ID */
            *ActivityId = Old;
            return ERROR_SUCCESS;

        case 2: /* EVENT_ACTIVITY_CTRL_SET_ID */
            *Current = *ActivityId;
            return ERROR_SUCCESS;

        case 4: /* EVENT_ACTIVITY_CTRL_GET_SET_ID */
            *Current = *ActivityId;
            *ActivityId = Old;
            return ERROR_SUCCESS;

        case 3: /* EVENT_ACTIVITY_CTRL_CREATE_ID */
        case 5: /* EVENT_ACTIVITY_CTRL_CREATE_SET_ID */
        {
            LARGE_INTEGER Time;
            LUID Luid;
            NTSTATUS Status = NtAllocateLocallyUniqueId(&Luid);

            if (!NT_SUCCESS(Status))
                return RtlNtStatusToDosError(Status);
            NtQuerySystemTime(&Time);
            RtlCopyMemory(&New, &Luid, sizeof(Luid));
            RtlCopyMemory(New.Data4, &Time, sizeof(Time));
            if (ControlCode == 5)
            {
                *Current = New;
                *ActivityId = Old;
            }
            else
            {
                *ActivityId = New;
            }
            return ERROR_SUCCESS;
        }
    }

    return ERROR_INVALID_PARAMETER;
}
