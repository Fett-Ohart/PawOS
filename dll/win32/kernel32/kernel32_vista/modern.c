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
#include <wincon.h>

#define NDEBUG
#include <debug.h>

/* Not in the headers at the level this folder is built for */
BOOL WINAPI GetLogicalProcessorInformation(PSYSTEM_LOGICAL_PROCESSOR_INFORMATION, PDWORD);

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

/* Programs from an app store ("packages") don't exist in PawOS, so nothing is
 * ever part of one. These are the answers Windows gives for such programs. */
LONG
WINAPI
GetCurrentApplicationUserModelId(
    _Inout_ UINT32 *applicationUserModelIdLength,
    _Out_opt_ PWSTR applicationUserModelId)
{
    UNREFERENCED_PARAMETER(applicationUserModelId);

    if (!applicationUserModelIdLength)
        return ERROR_INVALID_PARAMETER;

    *applicationUserModelIdLength = 0;
    return APPMODEL_ERROR_NO_APPLICATION;
}

LONG
WINAPI
GetPackagePathByFullName(
    _In_ PCWSTR packageFullName,
    _Inout_ UINT32 *pathLength,
    _Out_opt_ PWSTR path)
{
    UNREFERENCED_PARAMETER(path);

    if (!packageFullName || !pathLength)
        return ERROR_INVALID_PARAMETER;

    *pathLength = 0;
    return ERROR_NOT_FOUND;
}

LONG
WINAPI
GetPackagesByPackageFamily(
    _In_ PCWSTR packageFamilyName,
    _Inout_ UINT32 *count,
    _Out_opt_ PWSTR *packageFullNames,
    _Inout_ UINT32 *bufferLength,
    _Out_opt_ WCHAR *buffer)
{
    UNREFERENCED_PARAMETER(packageFullNames);
    UNREFERENCED_PARAMETER(buffer);

    if (!packageFamilyName || !count || !bufferLength)
        return ERROR_INVALID_PARAMETER;

    *count = 0;
    *bufferLength = 0;
    return ERROR_SUCCESS;
}

/* Only what the system really knows gets an answer */
BOOL
WINAPI
GetProcessInformation(
    _In_ HANDLE hProcess,
    _In_ DWORD ProcessInformationClass,
    _Out_writes_bytes_(ProcessInformationSize) LPVOID ProcessInformation,
    _In_ DWORD ProcessInformationSize)
{
    PROCESS_BASIC_INFORMATION Basic;

    if (!ProcessInformation)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!K32pResult(NtQueryInformationProcess(hProcess, ProcessBasicInformation, &Basic, sizeof(Basic), NULL)))
        return FALSE;

    switch (ProcessInformationClass)
    {
        case ProcessMemoryPriority:
            if (ProcessInformationSize != sizeof(ULONG))
                break;
            *(PULONG)ProcessInformation = 5; /* MEMORY_PRIORITY_NORMAL */
            return TRUE;

        case ProcessPowerThrottling:
        {
            /* Version, ControlMask, StateMask: nothing is throttled */
            PULONG State = ProcessInformation;
            if (ProcessInformationSize != 3 * sizeof(ULONG))
                break;
            State[0] = 1;
            State[1] = 0;
            State[2] = 0;
            return TRUE;
        }
    }

    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}

BOOL
WINAPI
IsEnclaveTypeSupported(
    _In_ DWORD flEnclaveType)
{
    UNREFERENCED_PARAMETER(flEnclaveType);
    return FALSE;
}

LPVOID
WINAPI
CreateEnclave(
    _In_ HANDLE hProcess,
    _In_opt_ LPVOID lpAddress,
    _In_ SIZE_T dwSize,
    _In_ SIZE_T dwInitialCommitment,
    _In_ DWORD flEnclaveType,
    _In_ LPCVOID lpEnclaveInformation,
    _In_ DWORD dwInfoLength,
    _Out_opt_ LPDWORD lpEnclaveError)
{
    if (lpEnclaveError)
        *lpEnclaveError = 0;
    SetLastError(ERROR_NOT_SUPPORTED);
    return NULL;
}

BOOL
WINAPI
LoadEnclaveData(
    _In_ HANDLE hProcess,
    _In_ LPVOID lpAddress,
    _In_ LPCVOID lpBuffer,
    _In_ SIZE_T nSize,
    _In_ DWORD flProtect,
    _In_ LPCVOID lpPageInformation,
    _In_ DWORD dwInfoLength,
    _Out_ PSIZE_T lpNumberOfBytesWritten,
    _Out_opt_ LPDWORD lpEnclaveError)
{
    if (lpNumberOfBytesWritten)
        *lpNumberOfBytesWritten = 0;
    if (lpEnclaveError)
        *lpEnclaveError = 0;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL
WINAPI
InitializeEnclave(
    _In_ HANDLE hProcess,
    _In_ LPVOID lpAddress,
    _In_ LPCVOID lpEnclaveInformation,
    _In_ DWORD dwInfoLength,
    _Out_opt_ LPDWORD lpEnclaveError)
{
    if (lpEnclaveError)
        *lpEnclaveError = 0;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

/* One entry per processor. Shared caches aren't looked up: every processor
 * of a node counts as sharing the last one. */
BOOL
WINAPI
GetSystemCpuSetInformation(
    _Out_writes_bytes_to_opt_(BufferLength, *ReturnedLength) PVOID Information,
    _In_ ULONG BufferLength,
    _Out_ PULONG ReturnedLength,
    _In_opt_ HANDLE Process,
    _Reserved_ ULONG Flags)
{
    SYSTEM_LOGICAL_PROCESSOR_INFORMATION Processors[256];
    PUCHAR Entry = Information;
    DWORD Length = sizeof(Processors), Item, Count;
    SYSTEM_INFO System;
    ULONG Index;

    UNREFERENCED_PARAMETER(Process);

    if (!ReturnedLength || Flags)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    GetSystemInfo(&System);
    *ReturnedLength = System.dwNumberOfProcessors * sizeof(SYSTEM_CPU_SET_INFORMATION);
    if (!Information || BufferLength < *ReturnedLength)
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    if (!GetLogicalProcessorInformation(Processors, &Length))
        Length = 0;
    Count = Length / sizeof(Processors[0]);

    for (Index = 0; Index < System.dwNumberOfProcessors; Index++)
    {
        SYSTEM_CPU_SET_INFORMATION Set;

        RtlZeroMemory(&Set, sizeof(Set));
        Set.Size = sizeof(Set);
        Set.Type = CpuSetInformation;
        Set.CpuSet.Id = 0x100 + Index;
        Set.CpuSet.LogicalProcessorIndex = (UCHAR)Index;
        Set.CpuSet.CoreIndex = (UCHAR)Index;

        for (Item = 0; Item < Count; Item++)
        {
            DWORD First;

            if (!(Processors[Item].ProcessorMask & ((ULONG_PTR)1 << Index)))
                continue;

            if (Processors[Item].Relationship == RelationProcessorCore)
            {
                /* A core is known by its first processor */
                for (First = 0; !(Processors[Item].ProcessorMask & ((ULONG_PTR)1 << First)); First++);
                Set.CpuSet.CoreIndex = (UCHAR)First;
            }
            else if (Processors[Item].Relationship == RelationNumaNode)
            {
                Set.CpuSet.NumaNodeIndex = (UCHAR)Processors[Item].NumaNode.NodeNumber;
            }
        }

        RtlCopyMemory(Entry, &Set, sizeof(Set));
        Entry += sizeof(Set);
    }

    return TRUE;
}

/* See WerRegisterRuntimeExceptionModule: none is ever registered */
HRESULT
WINAPI
WerUnregisterRuntimeExceptionModule(
    _In_ PCWSTR pwszOutOfProcessCallbackDll,
    _In_ PVOID pContext)
{
    UNREFERENCED_PARAMETER(pwszOutOfProcessCallbackDll);
    UNREFERENCED_PARAMETER(pContext);
    return E_NOTIMPL;
}

/* Since Windows 7 kernel32 has these too, not only advapi32 */
BOOL
WINAPI
K32pOpenProcessToken(
    _In_ HANDLE ProcessHandle,
    _In_ DWORD DesiredAccess,
    _Out_ PHANDLE TokenHandle)
{
    return K32pResult(NtOpenProcessToken(ProcessHandle, DesiredAccess, TokenHandle));
}

BOOL
WINAPI
K32pOpenThreadToken(
    _In_ HANDLE ThreadHandle,
    _In_ DWORD DesiredAccess,
    _In_ BOOL OpenAsSelf,
    _Out_ PHANDLE TokenHandle)
{
    return K32pResult(NtOpenThreadToken(ThreadHandle, DesiredAccess, (BOOLEAN)!!OpenAsSelf, TokenHandle));
}

/* CreateFileW with its last arguments in a structure */
HANDLE
WINAPI
CreateFile2(
    _In_ LPCWSTR lpFileName,
    _In_ DWORD dwDesiredAccess,
    _In_ DWORD dwShareMode,
    _In_ DWORD dwCreationDisposition,
    _In_opt_ PVOID pCreateExParams)
{
    typedef struct _K32P_CREATEFILE2
    {
        DWORD dwSize;
        DWORD dwFileAttributes;
        DWORD dwFileFlags;
        DWORD dwSecurityQosFlags;
        LPSECURITY_ATTRIBUTES lpSecurityAttributes;
        HANDLE hTemplateFile;
    } K32P_CREATEFILE2;
    const K32P_CREATEFILE2 *Params = pCreateExParams;

    if (!Params)
    {
        return CreateFileW(lpFileName, dwDesiredAccess, dwShareMode, NULL,
                           dwCreationDisposition, FILE_ATTRIBUTE_NORMAL, NULL);
    }

    if (Params->dwSize < sizeof(*Params))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return INVALID_HANDLE_VALUE;
    }

    return CreateFileW(lpFileName, dwDesiredAccess, dwShareMode, Params->lpSecurityAttributes,
                       dwCreationDisposition,
                       Params->dwFileAttributes | Params->dwFileFlags | Params->dwSecurityQosFlags,
                       Params->hTemplateFile);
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

/* PawOS has no pseudo consoles yet: a program that wants to show another one's
 * console inside its own window is told so, and uses ordinary pipes instead. */
HRESULT
WINAPI
CreatePseudoConsole(
    _In_ COORD Size,
    _In_ HANDLE hInput,
    _In_ HANDLE hOutput,
    _In_ DWORD dwFlags,
    _Out_ PVOID *phPC)
{
    if (!phPC || Size.X <= 0 || Size.Y <= 0)
        return E_INVALIDARG;

    *phPC = NULL;
    return HRESULT_FROM_WIN32(ERROR_CALL_NOT_IMPLEMENTED);
}

HRESULT
WINAPI
ResizePseudoConsole(
    _In_ PVOID hPC,
    _In_ COORD Size)
{
    return E_INVALIDARG;
}

VOID
WINAPI
ClosePseudoConsole(
    _In_ PVOID hPC)
{
}

/* There are no app containers, so there is no name for one's objects */
BOOL
WINAPI
GetAppContainerNamedObjectPath(
    _In_opt_ HANDLE Token,
    _In_opt_ PSID AppContainerSid,
    _In_ ULONG ObjectPathLength,
    _Out_writes_opt_(ObjectPathLength) LPWSTR ObjectPath,
    _Out_ PULONG ReturnLength)
{
    if (ReturnLength)
        *ReturnLength = 0;
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

/* Is there a DLL behind a name like "api-ms-win-core-file-l1-1-0"? */
BOOL
WINAPI
IsApiSetImplemented(
    _In_ PCSTR Contract)
{
    HMODULE hModule;

    if (!Contract || (_strnicmp(Contract, "api-", 4) && _strnicmp(Contract, "ext-", 4)))
        return FALSE;

    hModule = LoadLibraryExA(Contract, NULL, 0);
    if (!hModule)
        return FALSE;

    FreeLibrary(hModule);
    return TRUE;
}

/* No process belongs to a package from the Store */
LONG
WINAPI
GetPackageFamilyName(
    _In_ HANDLE hProcess,
    _Inout_ UINT32 *packageFamilyNameLength,
    _Out_opt_ PWSTR packageFamilyName)
{
    UNREFERENCED_PARAMETER(packageFamilyName);

    if (!hProcess || !packageFamilyNameLength)
        return ERROR_INVALID_PARAMETER;

    *packageFamilyNameLength = 0;
    return 15700; /* APPMODEL_ERROR_NO_PACKAGE */
}

/* Is the person's first setup done? It is part of PawOS's Setup, so after that always. */
BOOL
WINAPI
OOBEComplete(
    _Out_ PBOOL IsOOBEComplete)
{
    DWORD InProgress = 0;
    RTL_QUERY_REGISTRY_TABLE Table[2] = { { 0 } };

    if (!IsOOBEComplete)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    Table[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    Table[0].Name = L"SystemSetupInProgress";
    Table[0].EntryContext = &InProgress;
    RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE, L"\\Registry\\Machine\\SYSTEM\\Setup", Table, NULL, NULL);

    *IsOOBEComplete = !InProgress;
    return TRUE;
}

/* There is nothing to wait for any more, callers ask OOBEComplete() first */
BOOL
WINAPI
RegisterWaitUntilOOBECompleted(
    _In_ PVOID OOBECompletedCallback,
    _In_opt_ PVOID CallbackContext,
    _Out_ PVOID *WaitHandle)
{
    if (WaitHandle)
        *WaitHandle = NULL;
    SetLastError((OOBECompletedCallback && WaitHandle) ? ERROR_INVALID_STATE : ERROR_INVALID_PARAMETER);
    return FALSE;
}

BOOL
WINAPI
UnregisterWaitUntilOOBECompleted(
    _In_ PVOID WaitHandle)
{
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}

/* No package from the Store is installed, so none can be found by its name */
LONG
WINAPI
OpenPackageInfoByFullName(
    _In_ PCWSTR packageFullName,
    _Reserved_ UINT32 reserved,
    _Out_ PVOID *packageInfoReference)
{
    if (!packageFullName || reserved || !packageInfoReference)
        return ERROR_INVALID_PARAMETER;

    *packageInfoReference = NULL;
    return ERROR_NOT_FOUND;
}

LONG
WINAPI
GetPackageInfo(
    _In_ PVOID packageInfoReference,
    _In_ UINT32 flags,
    _Inout_ UINT32 *bufferLength,
    _Out_opt_ PBYTE buffer,
    _Out_opt_ UINT32 *count)
{
    return ERROR_INVALID_PARAMETER;
}

LONG
WINAPI
ClosePackageInfo(
    _In_ PVOID packageInfoReference)
{
    return ERROR_INVALID_PARAMETER;
}

LONG
WINAPI
GetStagedPackageOrigin(
    _In_ PCWSTR packageFullName,
    _Out_ INT *origin)
{
    if (!packageFullName || !origin)
        return ERROR_INVALID_PARAMETER;

    *origin = 0; /* PackageOrigin_Unknown */
    return ERROR_NOT_FOUND;
}

LONG
WINAPI
GetPackageFullNameFromToken(
    _In_ HANDLE token,
    _Inout_ UINT32 *packageFullNameLength,
    _Out_opt_ PWSTR packageFullName)
{
    if (!token || !packageFullNameLength)
        return ERROR_INVALID_PARAMETER;

    *packageFullNameLength = 0;
    return 15700; /* APPMODEL_ERROR_NO_PACKAGE */
}

LONG
WINAPI
GetPackageFamilyNameFromToken(
    _In_ HANDLE token,
    _Inout_ UINT32 *packageFamilyNameLength,
    _Out_opt_ PWSTR packageFamilyName)
{
    return GetPackageFullNameFromToken(token, packageFamilyNameLength, packageFamilyName);
}

LONG
WINAPI
GetPackageFullName(
    _In_ HANDLE hProcess,
    _Inout_ UINT32 *packageFullNameLength,
    _Out_opt_ PWSTR packageFullName)
{
    return GetPackageFamilyName(hProcess, packageFullNameLength, packageFullName);
}

LONG
WINAPI
GetPackageId(
    _In_ HANDLE hProcess,
    _Inout_ UINT32 *bufferLength,
    _Out_opt_ BYTE *buffer)
{
    return GetPackageFamilyName(hProcess, bufferLength, (PWSTR)buffer);
}

LONG
WINAPI
GetPackagePath(
    _In_ const void *packageId,
    _In_ UINT32 reserved,
    _Inout_ UINT32 *pathLength,
    _Out_opt_ PWSTR path)
{
    if (!packageId || reserved || !pathLength)
        return ERROR_INVALID_PARAMETER;

    *pathLength = 0;
    return ERROR_NOT_FOUND;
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

#if defined(_M_AMD64) || defined(_M_IX86)

/*
 * Contexts with room for the wide registers. The kernel only hands out the
 * classic ones (x87 and SSE), and that is what we say: .NET and others then
 * leave the wide registers alone while they look at a stopped thread.
 * 32-bit programs have them too: .NET 6 and later does not start without.
 */
#ifdef _M_AMD64
#define CONTEXT_CPU CONTEXT_AMD64
#define CONTEXT_CLASSIC CONTEXT_FLOATING_POINT
#else
#define CONTEXT_CPU CONTEXT_i386
#define CONTEXT_CLASSIC (CONTEXT_FLOATING_POINT | CONTEXT_EXTENDED_REGISTERS)
#endif
#define XSTATE_CLASSIC 3

DWORD64
WINAPI
GetEnabledXStateFeatures(VOID)
{
    return XSTATE_CLASSIC;
}

BOOL
WINAPI
InitializeContext(
    _Out_writes_bytes_opt_(*ContextLength) PVOID Buffer,
    _In_ DWORD ContextFlags,
    _Out_ PCONTEXT *Context,
    _Inout_ PDWORD ContextLength)
{
    const DWORD Needed = sizeof(CONTEXT) + 15;
    PCONTEXT Aligned;

    if (!Buffer || *ContextLength < Needed)
    {
        *ContextLength = Needed;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    if ((ContextFlags & CONTEXT_XSTATE) == CONTEXT_XSTATE)
        ContextFlags &= ~(CONTEXT_XSTATE & ~CONTEXT_CPU);

    Aligned = (PCONTEXT)(((ULONG_PTR)Buffer + 15) & ~(ULONG_PTR)15);
    ZeroMemory(Aligned, sizeof(*Aligned));
    Aligned->ContextFlags = ContextFlags;
    *Context = Aligned;
    return TRUE;
}

BOOL
WINAPI
CopyContext(
    _Inout_ PCONTEXT Destination,
    _In_ DWORD ContextFlags,
    _In_ PCONTEXT Source)
{
    ContextFlags &= ~CONTEXT_CPU;
    if (!(Destination->ContextFlags & CONTEXT_CPU) || !(Source->ContextFlags & CONTEXT_CPU) ||
        (ContextFlags & 0x40))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

#ifdef _M_AMD64
    if (ContextFlags & CONTEXT_CONTROL)
    {
        Destination->SegCs = Source->SegCs;
        Destination->SegSs = Source->SegSs;
        Destination->EFlags = Source->EFlags;
        Destination->Rsp = Source->Rsp;
        Destination->Rip = Source->Rip;
    }
    if (ContextFlags & CONTEXT_INTEGER & ~CONTEXT_CPU)
    {
        Destination->Rax = Source->Rax;
        Destination->Rcx = Source->Rcx;
        Destination->Rdx = Source->Rdx;
        Destination->Rbx = Source->Rbx;
        Destination->Rbp = Source->Rbp;
        Destination->Rsi = Source->Rsi;
        Destination->Rdi = Source->Rdi;
        Destination->R8 = Source->R8;
        Destination->R9 = Source->R9;
        Destination->R10 = Source->R10;
        Destination->R11 = Source->R11;
        Destination->R12 = Source->R12;
        Destination->R13 = Source->R13;
        Destination->R14 = Source->R14;
        Destination->R15 = Source->R15;
    }
    if (ContextFlags & CONTEXT_SEGMENTS & ~CONTEXT_CPU)
    {
        Destination->SegDs = Source->SegDs;
        Destination->SegEs = Source->SegEs;
        Destination->SegFs = Source->SegFs;
        Destination->SegGs = Source->SegGs;
    }
    if (ContextFlags & CONTEXT_FLOATING_POINT & ~CONTEXT_CPU)
    {
        Destination->MxCsr = Source->MxCsr;
        Destination->FltSave = Source->FltSave;
    }
#else
    if (ContextFlags & CONTEXT_CONTROL)
    {
        Destination->SegCs = Source->SegCs;
        Destination->SegSs = Source->SegSs;
        Destination->EFlags = Source->EFlags;
        Destination->Ebp = Source->Ebp;
        Destination->Esp = Source->Esp;
        Destination->Eip = Source->Eip;
    }
    if (ContextFlags & CONTEXT_INTEGER & ~CONTEXT_CPU)
    {
        Destination->Eax = Source->Eax;
        Destination->Ecx = Source->Ecx;
        Destination->Edx = Source->Edx;
        Destination->Ebx = Source->Ebx;
        Destination->Esi = Source->Esi;
        Destination->Edi = Source->Edi;
    }
    if (ContextFlags & CONTEXT_SEGMENTS & ~CONTEXT_CPU)
    {
        Destination->SegDs = Source->SegDs;
        Destination->SegEs = Source->SegEs;
        Destination->SegFs = Source->SegFs;
        Destination->SegGs = Source->SegGs;
    }
    if (ContextFlags & CONTEXT_FLOATING_POINT & ~CONTEXT_CPU)
        Destination->FloatSave = Source->FloatSave;
    if (ContextFlags & CONTEXT_EXTENDED_REGISTERS & ~CONTEXT_CPU)
        CopyMemory(Destination->ExtendedRegisters, Source->ExtendedRegisters, sizeof(Source->ExtendedRegisters));
#endif
    if (ContextFlags & CONTEXT_DEBUG_REGISTERS & ~CONTEXT_CPU)
    {
        Destination->Dr0 = Source->Dr0;
        Destination->Dr1 = Source->Dr1;
        Destination->Dr2 = Source->Dr2;
        Destination->Dr3 = Source->Dr3;
        Destination->Dr6 = Source->Dr6;
        Destination->Dr7 = Source->Dr7;
    }
    Destination->ContextFlags |= CONTEXT_CPU | ContextFlags;
    return TRUE;
}

BOOL
WINAPI
GetXStateFeaturesMask(
    _In_ PCONTEXT Context,
    _Out_ PDWORD64 FeatureMask)
{
    *FeatureMask = (Context->ContextFlags & CONTEXT_CLASSIC & ~CONTEXT_CPU) ? XSTATE_CLASSIC : 0;
    return (Context->ContextFlags & CONTEXT_CPU) != 0;
}

BOOL
WINAPI
SetXStateFeaturesMask(
    _Inout_ PCONTEXT Context,
    _In_ DWORD64 FeatureMask)
{
    if (!(Context->ContextFlags & CONTEXT_CPU) || (FeatureMask & ~(DWORD64)XSTATE_CLASSIC))
        return FALSE;
    if (FeatureMask)
        Context->ContextFlags |= CONTEXT_CLASSIC;
    return TRUE;
}

PVOID
WINAPI
LocateXStateFeature(
    _In_ PCONTEXT Context,
    _In_ DWORD FeatureId,
    _Out_opt_ PDWORD Length)
{
    if (!(Context->ContextFlags & CONTEXT_CPU) || FeatureId > 1)
        return NULL;
#ifdef _M_AMD64
    if (Length)
        *Length = FeatureId ? sizeof(Context->FltSave.XmmRegisters) : FIELD_OFFSET(XMM_SAVE_AREA32, XmmRegisters);
    return FeatureId ? (PVOID)Context->FltSave.XmmRegisters : (PVOID)&Context->FltSave;
#else
    {
        /* The registers of the FXSAVE kind, as the processor stores them */
        XMM_SAVE_AREA32 *Save = (XMM_SAVE_AREA32 *)Context->ExtendedRegisters;

        if (Length)
            *Length = FeatureId ? sizeof(Save->XmmRegisters) : FIELD_OFFSET(XMM_SAVE_AREA32, XmmRegisters);
        return FeatureId ? (PVOID)Save->XmmRegisters : (PVOID)Save;
    }
#endif
}

#endif /* _M_AMD64 || _M_IX86 */

/* PawOS has one group of processors */
BOOL
WINAPI
SetThreadIdealProcessorEx(
    _In_ HANDLE hThread,
    _In_ PPROCESSOR_NUMBER lpIdealProcessor,
    _Out_opt_ PPROCESSOR_NUMBER lpPreviousIdealProcessor)
{
    DWORD Previous;

    if (lpIdealProcessor->Group || lpIdealProcessor->Reserved)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    Previous = SetThreadIdealProcessor(hThread, lpIdealProcessor->Number);
    if (Previous == (DWORD)-1)
        return FALSE;
    if (lpPreviousIdealProcessor)
    {
        ZeroMemory(lpPreviousIdealProcessor, sizeof(*lpPreviousIdealProcessor));
        lpPreviousIdealProcessor->Number = (BYTE)Previous;
    }
    return TRUE;
}

BOOL
WINAPI
GetThreadIdealProcessorEx(
    _In_ HANDLE hThread,
    _Out_ PPROCESSOR_NUMBER lpIdealProcessor)
{
    /* This number changes nothing and only asks */
    DWORD Current = SetThreadIdealProcessor(hThread, MAXIMUM_PROCESSORS);

    if (Current == (DWORD)-1)
        return FALSE;
    ZeroMemory(lpIdealProcessor, sizeof(*lpIdealProcessor));
    lpIdealProcessor->Number = (BYTE)Current;
    return TRUE;
}

/* Not in our headers */
BOOL WINAPI GetNumaProcessorNode(UCHAR Processor, PUCHAR NodeNumber);

BOOL
WINAPI
GetNumaProcessorNodeEx(
    _In_ PPROCESSOR_NUMBER Processor,
    _Out_ PUSHORT NodeNumber)
{
    UCHAR Node;

    if (Processor->Group || Processor->Reserved || !GetNumaProcessorNode(Processor->Number, &Node))
    {
        *NodeNumber = 0xFFFF;
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *NodeNumber = Node;
    return TRUE;
}
