/*
 * PROJECT:     PawOS system libraries
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Restart and error report settings of a process, SetFileInformationByHandle
 * NOTE:        Written from the public documentation. The settings are kept in
 *              the process itself, nothing restarts programs yet.
 */

#include "k32_vista.h"

#include <ndk/rtlfuncs.h>
#include <ndk/iofuncs.h>

#define NDEBUG
#include <debug.h>

#define RESTART_LINE_CHARS 1024     /* The documented limit, with the terminator */
#define VALID_RESTART_FLAGS  0xF    /* RESTART_NO_CRASH | _HANG | _PATCH | _REBOOT */

static RTL_SRWLOCK SettingsLock = RTL_SRWLOCK_INIT;
static WCHAR RestartCommandLine[RESTART_LINE_CHARS];
static DWORD RestartFlags;
static BOOL RestartRegistered;
static LONG WerFlags;

HRESULT
WINAPI
RegisterApplicationRestart(
    _In_opt_ PCWSTR CommandLine,
    _In_ DWORD Flags)
{
    SIZE_T Length = CommandLine ? wcslen(CommandLine) : 0;

    if (Length >= RESTART_LINE_CHARS || (Flags & ~VALID_RESTART_FLAGS))
        return E_INVALIDARG;

    RtlAcquireSRWLockExclusive(&SettingsLock);
    if (Length) RtlCopyMemory(RestartCommandLine, CommandLine, Length * sizeof(WCHAR));
    RestartCommandLine[Length] = UNICODE_NULL;
    RestartFlags = Flags;
    RestartRegistered = TRUE;
    RtlReleaseSRWLockExclusive(&SettingsLock);
    return S_OK;
}

HRESULT
WINAPI
UnregisterApplicationRestart(VOID)
{
    RtlAcquireSRWLockExclusive(&SettingsLock);
    RestartRegistered = FALSE;
    RtlReleaseSRWLockExclusive(&SettingsLock);
    return S_OK;
}

HRESULT
WINAPI
GetApplicationRestartSettings(
    _In_ HANDLE Process,
    _Out_writes_opt_(*Size) PWSTR CommandLine,
    _Inout_ PDWORD Size,
    _Out_opt_ PDWORD Flags)
{
    HRESULT Result = S_OK;
    DWORD Needed;

    if (!Size)
        return E_INVALIDARG;

    /* The settings of other processes can't be read */
    if (GetProcessId(Process) != GetCurrentProcessId())
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    RtlAcquireSRWLockShared(&SettingsLock);
    if (!RestartRegistered)
    {
        Result = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    else
    {
        Needed = (DWORD)wcslen(RestartCommandLine) + 1;
        if (CommandLine && *Size < Needed)
            Result = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        else if (CommandLine)
            RtlCopyMemory(CommandLine, RestartCommandLine, Needed * sizeof(WCHAR));
        *Size = Needed;
        if (Flags) *Flags = RestartFlags;
    }
    RtlReleaseSRWLockShared(&SettingsLock);
    return Result;
}

HRESULT
WINAPI
WerSetFlags(
    _In_ DWORD Flags)
{
    InterlockedExchange(&WerFlags, Flags);
    return S_OK;
}

HRESULT
WINAPI
WerGetFlags(
    _In_ HANDLE Process,
    _Out_ PDWORD Flags)
{
    if (!Flags)
        return E_INVALIDARG;

    if (GetProcessId(Process) != GetCurrentProcessId())
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    *Flags = WerFlags;
    return S_OK;
}

static NTSTATUS RenameByHandle(HANDLE file, const FILE_RENAME_INFO *info, DWORD size,
                               FILE_INFORMATION_CLASS class)
{
    const ULONG header = FIELD_OFFSET(FILE_RENAME_INFO, FileName);
    FILE_RENAME_INFORMATION *rename;
    UNICODE_STRING target = { 0 };
    IO_STATUS_BLOCK io;
    NTSTATUS status;
    WCHAR *name;
    ULONG length;

    if (size < sizeof(*info) || info->FileNameLength > size - header ||
        info->FileNameLength > UNICODE_STRING_MAX_BYTES - sizeof(WCHAR))
        return STATUS_INVALID_PARAMETER;

    /* The name comes with a length and may have no zero at its end */
    name = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, info->FileNameLength + sizeof(WCHAR));
    if (!name)
        return STATUS_NO_MEMORY;
    memcpy(name, info->FileName, info->FileNameLength);

    /* A name inside an open folder is used as it is, a path has to become an NT path */
    if (info->RootDirectory)
    {
        RtlInitUnicodeString(&target, name);
    }
    else if (!RtlDosPathNameToNtPathName_U(name, &target, NULL, NULL))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, name);
        return STATUS_OBJECT_PATH_SYNTAX_BAD;
    }

    length = max(sizeof(*rename), FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) + target.Length);
    rename = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, length);
    if (rename)
    {
        /* The newer class has flags in the place of ReplaceIfExists */
        if (class == FileRenameInformationEx)
            *(PULONG)rename = *(const ULONG *)info;
        else
            rename->ReplaceIfExists = info->ReplaceIfExists;
        rename->RootDirectory = info->RootDirectory;
        rename->FileNameLength = target.Length;
        memcpy(rename->FileName, target.Buffer, target.Length);
        status = NtSetInformationFile(file, &io, rename, length, class);
        RtlFreeHeap(RtlGetProcessHeap(), 0, rename);
    }
    else
    {
        status = STATUS_NO_MEMORY;
    }

    if (!info->RootDirectory)
        RtlFreeUnicodeString(&target);
    RtlFreeHeap(RtlGetProcessHeap(), 0, name);
    return status;
}

/* Based on Wine's dlls/kernelbase/file.c */
BOOL
WINAPI
SetFileInformationByHandle(
    _In_ HANDLE File,
    _In_ FILE_INFO_BY_HANDLE_CLASS Class,
    _In_reads_bytes_(Size) PVOID Info,
    _In_ DWORD Size)
{
    IO_STATUS_BLOCK IoStatus;
    FILE_INFORMATION_CLASS NtClass;
    NTSTATUS Status;

    switch (Class)
    {
        case FileBasicInfo:          NtClass = FileBasicInformation; break;
        case FileEndOfFileInfo:      NtClass = FileEndOfFileInformation; break;
        case FileAllocationInfo:     NtClass = FileAllocationInformation; break;
        case FileDispositionInfo:    NtClass = FileDispositionInformation; break;
        case FileDispositionInfoEx:  NtClass = FileDispositionInformationEx; break;
        case FileIoPriorityHintInfo: NtClass = FileIoPriorityHintInformation; break;
        case FileRenameInfo:         NtClass = FileRenameInformation; break;
        case FileRenameInfoEx:       NtClass = FileRenameInformationEx; break;
        default:
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
    }

    if (Class == FileRenameInfo || Class == FileRenameInfoEx)
    {
        Status = RenameByHandle(File, Info, Size, NtClass);
    }
    else
    {
        Status = NtSetInformationFile(File, &IoStatus, Info, Size, NtClass);
    }

    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }
    return TRUE;
}
