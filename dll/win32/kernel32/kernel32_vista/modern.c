/*
 * PROJECT:     PawOS Win32 Base API
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows 7 and later calls that Chromium and Steam load by name
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Where PawOS lacks the feature behind a call, the comment says what the
 * caller gets instead.
 */

#include "k32_vista.h"
#include <fileapi.h>

#define NDEBUG
#include <debug.h>

#define FSCTL_PIPE_GET_PIPE_ATTRIBUTE CTL_CODE(FILE_DEVICE_NAMED_PIPE, 10, METHOD_BUFFERED, FILE_ANY_ACCESS)

static
BOOL
K32pResult(
    _In_ NTSTATUS Status)
{
    if (NT_SUCCESS(Status))
        return TRUE;

    SetLastError(RtlNtStatusToDosError(Status));
    return FALSE;
}

/* The attributes (group affinity, preferred processor) only say where the
 * thread would like to run. They are not followed. */
HANDLE
WINAPI
CreateRemoteThreadEx(
    _In_ HANDLE hProcess,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _In_ SIZE_T dwStackSize,
    _In_ LPTHREAD_START_ROUTINE lpStartAddress,
    _In_opt_ LPVOID lpParameter,
    _In_ DWORD dwCreationFlags,
    _In_opt_ PVOID lpAttributeList,
    _Out_opt_ LPDWORD lpThreadId)
{
    if (lpAttributeList)
        DPRINT1("CreateRemoteThreadEx: attributes are not followed\n");

    return CreateRemoteThread(hProcess, lpThreadAttributes, dwStackSize, lpStartAddress,
                              lpParameter, dwCreationFlags, lpThreadId);
}

/* The pages stay, only their content may go */
DWORD
WINAPI
DiscardVirtualMemory(
    _In_ PVOID VirtualAddress,
    _In_ SIZE_T Size)
{
    if (((ULONG_PTR)VirtualAddress | Size) & (PAGE_SIZE - 1) || !Size)
        return ERROR_INVALID_PARAMETER;

    if (!VirtualAlloc(VirtualAddress, Size, MEM_RESET, PAGE_NOACCESS))
        return GetLastError();

    return ERROR_SUCCESS;
}

/* Changing the protection of a present page makes every processor that runs
 * this process stop for a moment, and that empties its write buffer */
VOID
WINAPI
FlushProcessWriteBuffers(VOID)
{
    static RTL_SRWLOCK Lock = RTL_SRWLOCK_INIT;
    static volatile LONG *Page;
    DWORD Old;

    RtlAcquireSRWLockExclusive(&Lock);
    if (!Page)
        Page = VirtualAlloc(NULL, PAGE_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (Page)
    {
        VirtualProtect((PVOID)Page, PAGE_SIZE, PAGE_READWRITE, &Old);
        InterlockedIncrement(Page);
        VirtualProtect((PVOID)Page, PAGE_SIZE, PAGE_READONLY, &Old);
    }
    RtlReleaseSRWLockExclusive(&Lock);
}

BOOL
WINAPI
GetNamedPipeServerProcessId(
    _In_ HANDLE Pipe,
    _Out_ PULONG ServerProcessId)
{
    IO_STATUS_BLOCK Iosb;

    return K32pResult(NtFsControlFile(Pipe, NULL, NULL, NULL, &Iosb,
                                      FSCTL_PIPE_GET_PIPE_ATTRIBUTE,
                                      (PVOID)"ServerProcessId", sizeof("ServerProcessId"),
                                      ServerProcessId, sizeof(*ServerProcessId)));
}

/* The kernel counts time, not cycles: this gives user plus kernel time in
 * steps of 100 ns. It only ever grows, which is what callers compare. */
BOOL
WINAPI
QueryThreadCycleTime(
    _In_ HANDLE ThreadHandle,
    _Out_ PULONG64 CycleTime)
{
    KERNEL_USER_TIMES Times;

    if (!K32pResult(NtQueryInformationThread(ThreadHandle, ThreadTimes, &Times, sizeof(Times), NULL)))
        return FALSE;

    *CycleTime = Times.UserTime.QuadPart + Times.KernelTime.QuadPart;
    return TRUE;
}

BOOL
WINAPI
QueryProcessCycleTime(
    _In_ HANDLE ProcessHandle,
    _Out_ PULONG64 CycleTime)
{
    KERNEL_USER_TIMES Times;

    if (!K32pResult(NtQueryInformationProcess(ProcessHandle, ProcessTimes, &Times, sizeof(Times), NULL)))
        return FALSE;

    *CycleTime = Times.UserTime.QuadPart + Times.KernelTime.QuadPart;
    return TRUE;
}

/* Memory priority, power throttling and the like are wishes, not promises.
 * They are taken and not followed. */
BOOL
WINAPI
SetThreadInformation(
    _In_ HANDLE hThread,
    _In_ DWORD ThreadInformationClass,
    _In_reads_bytes_(ThreadInformationSize) LPVOID ThreadInformation,
    _In_ DWORD ThreadInformationSize)
{
    if (!ThreadInformation || !ThreadInformationSize)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    DPRINT("SetThreadInformation(%p, %lu): not followed\n", hThread, ThreadInformationClass);
    return TRUE;
}

BOOL
WINAPI
SetProcessInformation(
    _In_ HANDLE hProcess,
    _In_ DWORD ProcessInformationClass,
    _In_reads_bytes_(ProcessInformationSize) LPVOID ProcessInformation,
    _In_ DWORD ProcessInformationSize)
{
    if (!ProcessInformation || !ProcessInformationSize)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    DPRINT("SetProcessInformation(%p, %lu): not followed\n", hProcess, ProcessInformationClass);
    return TRUE;
}

/* PawOS can't enforce these protections yet. Chromium stops itself when it is
 * told so, therefore the call succeeds, but reading the policy back says
 * truthfully that nothing is switched on. */
BOOL
WINAPI
SetProcessMitigationPolicy(
    _In_ DWORD MitigationPolicy,
    _In_reads_bytes_(dwLength) PVOID lpBuffer,
    _In_ SIZE_T dwLength)
{
    if (!lpBuffer || !dwLength)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    DPRINT1("Mitigation policy %lu was asked for and is NOT enforced\n", MitigationPolicy);
    return TRUE;
}

BOOL
WINAPI
GetProcessMitigationPolicy(
    _In_ HANDLE hProcess,
    _In_ DWORD MitigationPolicy,
    _Out_writes_bytes_(dwLength) PVOID lpBuffer,
    _In_ SIZE_T dwLength)
{
    UNREFERENCED_PARAMETER(hProcess);
    UNREFERENCED_PARAMETER(MitigationPolicy);

    if (!lpBuffer || !dwLength)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    RtlZeroMemory(lpBuffer, dwLength);
    return TRUE;
}

/* A request is an object that the caller closes with CloseHandle. Nothing in
 * PawOS goes to sleep by itself yet, so there is nothing to hold back. */
HANDLE
WINAPI
PowerCreateRequest(
    _In_ PVOID Context)
{
    HANDLE Request;

    if (!Context)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return INVALID_HANDLE_VALUE;
    }

    Request = CreateEventW(NULL, TRUE, FALSE, NULL);
    return Request ? Request : INVALID_HANDLE_VALUE;
}

BOOL
WINAPI
PowerSetRequest(
    _In_ HANDLE PowerRequest,
    _In_ DWORD RequestType)
{
    UNREFERENCED_PARAMETER(RequestType);
    return SetEvent(PowerRequest);
}

BOOL
WINAPI
PowerClearRequest(
    _In_ HANDLE PowerRequest,
    _In_ DWORD RequestType)
{
    UNREFERENCED_PARAMETER(RequestType);
    return ResetEvent(PowerRequest);
}

/* PawOS's crash reports don't load helpers from programs */
HRESULT
WINAPI
WerRegisterRuntimeExceptionModule(
    _In_ PCWSTR pwszOutOfProcessCallbackDll,
    _In_ PVOID pContext)
{
    UNREFERENCED_PARAMETER(pwszOutOfProcessCallbackDll);
    UNREFERENCED_PARAMETER(pContext);
    return E_NOTIMPL;
}

BOOL
WINAPI
CompareObjectHandles(
    _In_ HANDLE hFirstObjectHandle,
    _In_ HANDLE hSecondObjectHandle)
{
    return K32pResult(NtCompareObjects(hFirstObjectHandle, hSecondObjectHandle));
}

/* The kernel can't reach into another thread's waiting call. Callers are
 * told so and wait for the call to end by itself. */
BOOL
WINAPI
CancelSynchronousIo(
    _In_ HANDLE hThread)
{
    UNREFERENCED_PARAMETER(hThread);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

/* Newer Microsoft compilers' own file functions call this, so programs that
 * carry them inside don't start without it (OpenTTD 16 was the first) */
HANDLE
WINAPI
CreateFile2(
    _In_ LPCWSTR lpFileName,
    _In_ DWORD dwDesiredAccess,
    _In_ DWORD dwShareMode,
    _In_ DWORD dwCreationDisposition,
    _In_opt_ LPCREATEFILE2_EXTENDED_PARAMETERS pCreateExParams)
{
    LPSECURITY_ATTRIBUTES SecurityAttributes = NULL;
    HANDLE TemplateFile = NULL;
    DWORD Flags = 0;

    if (pCreateExParams)
    {
        if (pCreateExParams->dwSize < sizeof(*pCreateExParams))
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return INVALID_HANDLE_VALUE;
        }

        Flags = pCreateExParams->dwFileAttributes |
                pCreateExParams->dwFileFlags |
                pCreateExParams->dwSecurityQosFlags;
        SecurityAttributes = pCreateExParams->lpSecurityAttributes;
        TemplateFile = pCreateExParams->hTemplateFile;
    }

    return CreateFileW(lpFileName, dwDesiredAccess, dwShareMode, SecurityAttributes,
                       dwCreationDisposition, Flags, TemplateFile);
}

/* Windows sends SYSTEM's services to a folder of their own here.
 * PawOS has none, so everybody gets the usual one. */
DWORD
WINAPI
GetTempPath2W(
    _In_ DWORD BufferLength,
    _Out_ LPWSTR Buffer)
{
    return GetTempPathW(BufferLength, Buffer);
}

DWORD
WINAPI
GetTempPath2A(
    _In_ DWORD BufferLength,
    _Out_ LPSTR Buffer)
{
    return GetTempPathA(BufferLength, Buffer);
}

BOOL
WINAPI
SetThreadIdealProcessorEx(
    _In_ HANDLE hThread,
    _In_ PPROCESSOR_NUMBER lpIdealProcessor,
    _Out_opt_ PPROCESSOR_NUMBER lpPreviousIdealProcessor)
{
    PROCESSOR_NUMBER Previous, New = *lpIdealProcessor;

    if (lpPreviousIdealProcessor &&
        !K32pResult(NtQueryInformationThread(hThread, ThreadIdealProcessorEx,
                                             &Previous, sizeof(Previous), NULL)))
    {
        return FALSE;
    }

    if (!K32pResult(NtSetInformationThread(hThread, ThreadIdealProcessorEx,
                                           &New, sizeof(New))))
    {
        return FALSE;
    }

    if (lpPreviousIdealProcessor)
        *lpPreviousIdealProcessor = Previous;
    return TRUE;
}

/* No program in PawOS comes from a store package */
LONG
WINAPI
GetPackageFamilyName(
    _In_ HANDLE hProcess,
    _Inout_ UINT32 *packageFamilyNameLength,
    _Out_opt_ PWSTR packageFamilyName)
{
    if (!packageFamilyNameLength || (*packageFamilyNameLength && !packageFamilyName))
        return ERROR_INVALID_PARAMETER;

    return APPMODEL_ERROR_NO_PACKAGE;
}

LONG
WINAPI
GetApplicationUserModelId(
    _In_ HANDLE hProcess,
    _Inout_ UINT32 *applicationUserModelIdLength,
    _Out_opt_ PWSTR applicationUserModelId)
{
    if (!applicationUserModelIdLength || (*applicationUserModelIdLength && !applicationUserModelId))
        return ERROR_INVALID_PARAMETER;

    return APPMODEL_ERROR_NO_APPLICATION;
}
