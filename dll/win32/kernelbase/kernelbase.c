/*
 * PROJECT:     ReactOS KernelBase
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Minimal Win7+/Win8 KernelBase.dll entry points used by Cygwin
 *              and msys2 runtimes that probe KernelBase via LoadLibrary +
 *              GetProcAddress.  Only the entries that those runtimes actually
 *              call (or fatally require be loadable) are provided here.
 */

#define WIN32_NO_STATUS
#define _KERNEL32_
#include <windef.h>
#include <winbase.h>
#include <winerror.h>

#define NTOS_MODE_USER
#include <ndk/kefuncs.h>
#include <ndk/rtlfuncs.h>

NTSYSAPI NTSTATUS WINAPI RtlWow64GetProcessMachines(HANDLE Process,
                                                     USHORT *ProcessMachine,
                                                     USHORT *NativeMachine);

/* Used by wine/locale.c and wine/console.c */
WCHAR system_dir[MAX_PATH];
void init_locale(HMODULE module);

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(hinst);
        GetSystemDirectoryW(system_dir, MAX_PATH);
        init_locale(hinst);
    }
    return TRUE;
}

/*
 * @implemented
 *
 * Returns the system interrupt time in 100-ns units.  ReactOS does not yet
 * track suspend time, so the biased and unbiased values are identical;
 * "Precise" means "do not snap to the most recent timer tick".  Both
 * variants read the shared KSYSTEM_TIME atomically.
 */
BOOL WINAPI QueryInterruptTime(PULONGLONG InterruptTime)
{
    LARGE_INTEGER Time;

    if (InterruptTime == NULL)
    {
        SetLastError(ERROR_NOACCESS);
        return FALSE;
    }

    Time = KiReadSystemTime(&SharedUserData->InterruptTime);
    *InterruptTime = (ULONGLONG)Time.QuadPart;
    return TRUE;
}

BOOL WINAPI QueryInterruptTimePrecise(PULONGLONG InterruptTime)
{
    return QueryInterruptTime(InterruptTime);
}

BOOL WINAPI QueryUnbiasedInterruptTime(PULONGLONG UnbiasedTime)
{
    return QueryInterruptTime(UnbiasedTime);
}

BOOL WINAPI QueryUnbiasedInterruptTimePrecise(PULONGLONG UnbiasedTime)
{
    return QueryInterruptTime(UnbiasedTime);
}

/*
 * @unimplemented
 *
 * Real implementation lives in kernel32 starting at WINVER 0xA00; for our
 * NT 6.x targets the symbol is not exported there, so provide a soft stub
 * that satisfies cygwin's GetProcAddress probe and reports the call as
 * unimplemented.  Cygwin tolerates a non-success HRESULT here (the autoload
 * entry has the notimp flag set).
 */
HRESULT WINAPI SetThreadDescription(HANDLE hThread, PCWSTR lpThreadDescription)
{
    (void)hThread;
    (void)lpThreadDescription;
    return E_NOTIMPL;
}

BOOL WINAPI IsWow64Process2(HANDLE Process, USHORT *ProcessMachine,
                            USHORT *NativeMachine)
{
    NTSTATUS Status;

    Status = RtlWow64GetProcessMachines(Process, ProcessMachine, NativeMachine);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }
    return TRUE;
}

/*
 * @implemented
 *
 * Of the extended parameters, the address requirements (alignment, lowest and
 * highest address) are honored: JavaScriptCore and other garbage collectors
 * reserve blocks that way and stop if one isn't aligned. A wish for a memory
 * node is only a hint. Anything else is refused, so that callers go their
 * other way instead of getting memory that isn't what they asked for.
 */
typedef struct
{
    PVOID Lowest;
    PVOID Highest;      /* the last byte that may be used, NULL: no limit */
    SIZE_T Alignment;   /* 0: the usual 64 KB */
} ADDRESS_REQUIREMENTS;

typedef struct
{
    ULONG64 Type;       /* the low 8 bits: 1 address requirements, 3 node */
    union
    {
        ULONG64 Number;
        PVOID Pointer;
    } u;
} EXTENDED_PARAMETER;

static PVOID AllocateWhere(HANDLE Process, SIZE_T Size, ULONG AllocationType, ULONG PageProtection,
                           const ADDRESS_REQUIREMENTS *Where)
{
    MEMORY_BASIC_INFORMATION Region;
    SYSTEM_INFO System;
    ULONG_PTR Step, Lowest, Highest, Start, At, End;
    PVOID Memory;

    GetSystemInfo(&System);
    Step = System.dwAllocationGranularity;
    if (Where->Alignment)
    {
        if (Where->Alignment < Step || (Where->Alignment & (Where->Alignment - 1)))
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return NULL;
        }
        Step = Where->Alignment;
    }
    Lowest = max((ULONG_PTR)Where->Lowest, (ULONG_PTR)System.lpMinimumApplicationAddress);
    Highest = (ULONG_PTR)System.lpMaximumApplicationAddress;
    if (Where->Highest)
        Highest = min(Highest, (ULONG_PTR)Where->Highest);
    if (!Size || Lowest > Highest || Size - 1 > Highest - Lowest)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }

    for (At = Lowest; At <= Highest; At = End)
    {
        if (VirtualQueryEx(Process, (PVOID)At, &Region, sizeof(Region)) != sizeof(Region))
            break;
        End = (ULONG_PTR)Region.BaseAddress + Region.RegionSize;
        if (End <= At)
            break;
        if (Region.State != MEM_FREE)
            continue;
        Start = (At + Step - 1) & ~(Step - 1);
        if (Start < At || Start >= End || End - Start < Size || Start > Highest || Highest - Start < Size - 1)
            continue;
        /* Another thread may be faster: then simply go on with the next region */
        Memory = VirtualAllocEx(Process, (PVOID)Start, Size, AllocationType, PageProtection);
        if (Memory)
            return Memory;
    }
    SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return NULL;
}

LPVOID WINAPI VirtualAlloc2(HANDLE Process,
                            PVOID BaseAddress,
                            SIZE_T Size,
                            ULONG AllocationType,
                            ULONG PageProtection,
                            PVOID /* MEM_EXTENDED_PARAMETER* */ ExtendedParameters,
                            ULONG ParameterCount)
{
    const EXTENDED_PARAMETER *Parameters = ExtendedParameters;
    const ADDRESS_REQUIREMENTS *Where = NULL;
    ULONG i;

    if (Process == NULL)
        Process = GetCurrentProcess();

    for (i = 0; i < ParameterCount; ++i)
    {
        switch (Parameters[i].Type & 0xFF)
        {
            case 1:
                Where = Parameters[i].u.Pointer;
                break;
            case 3:
                break;
            default:
                SetLastError(ERROR_INVALID_PARAMETER);
                return NULL;
        }
    }

    if (Where && (Where->Alignment || Where->Lowest || Where->Highest))
    {
        /* Either a place or wishes about the place, not both */
        if (BaseAddress)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return NULL;
        }
        return AllocateWhere(Process, Size, AllocationType, PageProtection, Where);
    }
    return VirtualAllocEx(Process, BaseAddress, Size, AllocationType, PageProtection);
}

/*
 * @implemented
 *
 * Win8+ address-based wait primitive.  The Windows API takes a millisecond
 * timeout; RtlWaitOnAddress takes a relative LARGE_INTEGER in 100-ns units
 * (negative).  WakeByAddressSingle/All are pure forwarders (see .spec).
 *
 * Only emit this when the build's DLL_EXPORT_VERSION is Win8+: lower
 * targets don't export RtlWaitOnAddress from ntdll, so the link would
 * fail even though the function isn't exported by kernelbase here either.
 */
#if DLL_EXPORT_VERSION >= 0x602
BOOL WINAPI WaitOnAddress(volatile VOID *Address,
                          PVOID CompareAddress,
                          SIZE_T AddressSize,
                          DWORD dwMilliseconds)
{
    NTSTATUS Status;
    LARGE_INTEGER Timeout;
    PLARGE_INTEGER TimeoutPtr = NULL;

    if (dwMilliseconds != INFINITE)
    {
        Timeout.QuadPart = -(LONGLONG)dwMilliseconds * 10000LL;
        TimeoutPtr = &Timeout;
    }

    Status = RtlWaitOnAddress((PVOID)Address, CompareAddress, AddressSize, TimeoutPtr);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }
    return TRUE;
}
#endif /* DLL_EXPORT_VERSION >= 0x602 */
