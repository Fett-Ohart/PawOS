/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WppRecorder.sys, the flight recorder of Windows drivers
 *
 * Drivers built with today's Windows driver kit write their debug messages
 * through this file into a buffer in memory, and can't be loaded without it.
 * We don't keep these messages: every function here is documented, and says
 * that there is no recorder. A driver then goes on without one.
 */

#include <ntddk.h>

NTSTATUS
NTAPI
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllInitialize(_In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(VOID)
{
    return STATUS_SUCCESS;
}

/* The driver's control block stays without a log, so its macros call nothing */
VOID NTAPI WppAutoLogStart(_In_ PVOID WppCb, _In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(WppCb);
    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);
}

VOID NTAPI WppAutoLogStop(_In_ PVOID WppCb, _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(WppCb);
    UNREFERENCED_PARAMETER(DriverObject);
}

NTSTATUS __cdecl
WppAutoLogTrace(_In_ PVOID AutoLogContext, _In_ UCHAR Level, _In_ ULONG Flags,
                _In_ LPCGUID MessageGuid, _In_ USHORT MessageNumber, ...)
{
    UNREFERENCED_PARAMETER(AutoLogContext);
    UNREFERENCED_PARAMETER(Level);
    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(MessageGuid);
    UNREFERENCED_PARAMETER(MessageNumber);
    return STATUS_SUCCESS;
}

VOID NTAPI imp_WppRecorderReplay(_In_ PVOID WppCb, _In_ ULONG64 TraceHandle, _In_ ULONG EnableFlags, _In_ UCHAR Level)
{
    UNREFERENCED_PARAMETER(WppCb);
    UNREFERENCED_PARAMETER(TraceHandle);
    UNREFERENCED_PARAMETER(EnableFlags);
    UNREFERENCED_PARAMETER(Level);
}

VOID NTAPI imp_WppRecorderConfigure(_In_ PVOID WppCb, _In_ PVOID Parameters)
{
    UNREFERENCED_PARAMETER(WppCb);
    UNREFERENCED_PARAMETER(Parameters);
}

BOOLEAN NTAPI imp_WppRecorderIsDefaultLogAvailable(_In_ PVOID WppCb)
{
    UNREFERENCED_PARAMETER(WppCb);
    return FALSE;
}

NTSTATUS NTAPI imp_WppRecorderLinkCounters(_In_ PVOID WppCb, _In_ PVOID Counters)
{
    UNREFERENCED_PARAMETER(WppCb);
    UNREFERENCED_PARAMETER(Counters);
    return STATUS_NOT_SUPPORTED;
}

PVOID NTAPI imp_WppRecorderLogGetDefault(_In_ PVOID WppCb)
{
    UNREFERENCED_PARAMETER(WppCb);
    return NULL;
}

NTSTATUS NTAPI imp_WppRecorderLogCreate(_In_ PVOID WppCb, _In_ PVOID Parameters, _Out_ PVOID *Log)
{
    UNREFERENCED_PARAMETER(WppCb);
    UNREFERENCED_PARAMETER(Parameters);
    *Log = NULL;
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI imp_WppRecorderLogDelete(_In_ PVOID WppCb, _In_ PVOID Log)
{
    UNREFERENCED_PARAMETER(WppCb);
    UNREFERENCED_PARAMETER(Log);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI imp_WppRecorderLogSetIdentifier(_In_ PVOID WppCb, _In_ PVOID Log, _In_ PCSTR Identifier)
{
    UNREFERENCED_PARAMETER(WppCb);
    UNREFERENCED_PARAMETER(Log);
    UNREFERENCED_PARAMETER(Identifier);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI imp_WppRecorderGetTriageInfo(_In_ PVOID WppCb, _In_ PVOID TriageInfo)
{
    UNREFERENCED_PARAMETER(WppCb);
    UNREFERENCED_PARAMETER(TriageInfo);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI imp_WppRecorderLogDumpLiveData(_In_ PVOID WppCb, _In_ PVOID Log)
{
    UNREFERENCED_PARAMETER(WppCb);
    UNREFERENCED_PARAMETER(Log);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI imp_WppRecorderLogDumpLiveDriverData(_In_ PVOID WppCb)
{
    UNREFERENCED_PARAMETER(WppCb);
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI imp_WppRecorderDumpLiveDriverData(VOID)
{
    return STATUS_NOT_SUPPORTED;
}
