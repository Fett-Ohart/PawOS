/*
 * PROJECT:     ReactOS Win32 Base API
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WaitOnAddress and QueryUnbiasedInterruptTime
 * COPYRIGHT:   Copyright 2026 The PawOS project
 */

#include "k32_vista.h"

NTSYSAPI
NTSTATUS
NTAPI
RtlWaitOnAddress(
    _In_ const volatile VOID *Address,
    _In_ PVOID CompareAddress,
    _In_ SIZE_T AddressSize,
    _In_opt_ PLARGE_INTEGER Timeout);

/* WakeByAddressSingle and WakeByAddressAll go straight to ntdll (see the spec) */
BOOL
WINAPI
WaitOnAddress(
    _In_ volatile VOID *Address,
    _In_ PVOID CompareAddress,
    _In_ SIZE_T AddressSize,
    _In_opt_ DWORD dwMilliseconds)
{
    LARGE_INTEGER Time;
    PLARGE_INTEGER Timeout = NULL;
    NTSTATUS Status;

    if (dwMilliseconds != INFINITE)
    {
        Time.QuadPart = (LONGLONG)dwMilliseconds * -10000;
        Timeout = &Time;
    }

    Status = RtlWaitOnAddress(Address, CompareAddress, AddressSize, Timeout);
    if (Status != STATUS_SUCCESS)
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }
    return TRUE;
}

BOOL
WINAPI
QueryUnbiasedInterruptTime(
    _Out_ PULONGLONG UnbiasedTime)
{
    LARGE_INTEGER Time;

    if (UnbiasedTime == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* Our kernel doesn't add the time spent asleep, so there's no bias to take off */
    Time = KiReadSystemTime(&SharedUserData->InterruptTime);
    *UnbiasedTime = Time.QuadPart;
    return TRUE;
}
