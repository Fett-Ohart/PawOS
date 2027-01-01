/*
 * PROJECT:     PawOS Win32 Base API
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Vista functions that stopped a program when it called them
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * One NUMA node, no error reporting service and no file transactions here, so
 * several of these are the plain function under a longer name.
 */

#include "k32_vista.h"
#include <winreg.h>
#include <psapi.h>

#define FSCTL_PIPE_GET_CONNECTION_ATTRIBUTE_ CTL_CODE(FILE_DEVICE_NAMED_PIPE, 12, METHOD_BUFFERED, FILE_ANY_ACCESS)

static BOOL Refuse(DWORD Error)
{
    SetLastError(Error);
    return FALSE;
}

/* Volumes **********************************************************************/

BOOL
WINAPI
GetVolumeInformationByHandleW(
    _In_ HANDLE hFile,
    _Out_opt_ LPWSTR lpVolumeNameBuffer,
    _In_ DWORD nVolumeNameSize,
    _Out_opt_ LPDWORD lpVolumeSerialNumber,
    _Out_opt_ LPDWORD lpMaximumComponentLength,
    _Out_opt_ LPDWORD lpFileSystemFlags,
    _Out_opt_ LPWSTR lpFileSystemNameBuffer,
    _In_ DWORD nFileSystemNameSize)
{
    union
    {
        FILE_FS_VOLUME_INFORMATION Volume;
        FILE_FS_ATTRIBUTE_INFORMATION Attribute;
        UCHAR Bytes[sizeof(FILE_FS_VOLUME_INFORMATION) + MAX_PATH * sizeof(WCHAR)];
    } Info;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    ULONG Length;

    if (lpVolumeNameBuffer || lpVolumeSerialNumber)
    {
        Status = NtQueryVolumeInformationFile(hFile, &Iosb, &Info, sizeof(Info), FileFsVolumeInformation);
        if (!NT_SUCCESS(Status))
            return Refuse(RtlNtStatusToDosError(Status));
        if (lpVolumeNameBuffer)
        {
            Length = Info.Volume.VolumeLabelLength / sizeof(WCHAR);
            if (Length >= nVolumeNameSize)
                return Refuse(ERROR_BAD_LENGTH);
            RtlCopyMemory(lpVolumeNameBuffer, Info.Volume.VolumeLabel, Length * sizeof(WCHAR));
            lpVolumeNameBuffer[Length] = UNICODE_NULL;
        }
        if (lpVolumeSerialNumber)
            *lpVolumeSerialNumber = Info.Volume.VolumeSerialNumber;
    }

    if (lpMaximumComponentLength || lpFileSystemFlags || lpFileSystemNameBuffer)
    {
        Status = NtQueryVolumeInformationFile(hFile, &Iosb, &Info, sizeof(Info), FileFsAttributeInformation);
        if (!NT_SUCCESS(Status))
            return Refuse(RtlNtStatusToDosError(Status));
        if (lpFileSystemNameBuffer)
        {
            Length = Info.Attribute.FileSystemNameLength / sizeof(WCHAR);
            if (Length >= nFileSystemNameSize)
                return Refuse(ERROR_BAD_LENGTH);
            RtlCopyMemory(lpFileSystemNameBuffer, Info.Attribute.FileSystemName, Length * sizeof(WCHAR));
            lpFileSystemNameBuffer[Length] = UNICODE_NULL;
        }
        if (lpMaximumComponentLength)
            *lpMaximumComponentLength = Info.Attribute.MaximumComponentNameLength;
        if (lpFileSystemFlags)
            *lpFileSystemFlags = Info.Attribute.FileSystemAttributes;
    }
    return TRUE;
}

/* Pipes ************************************************************************/

static BOOL PipeSession(HANDLE Pipe, PCSTR Attribute, ULONG AttributeSize, PULONG Session)
{
    IO_STATUS_BLOCK Iosb;
    ULONG ProcessId = 0;
    DWORD SessionId;
    NTSTATUS Status;

    Status = NtFsControlFile(Pipe, NULL, NULL, NULL, &Iosb, FSCTL_PIPE_GET_CONNECTION_ATTRIBUTE_,
                             (PVOID)Attribute, AttributeSize, &ProcessId, sizeof(ProcessId));
    if (!NT_SUCCESS(Status))
        return Refuse(RtlNtStatusToDosError(Status));
    if (!ProcessIdToSessionId(ProcessId, &SessionId))
        return FALSE;
    *Session = SessionId;
    return TRUE;
}

BOOL WINAPI GetNamedPipeClientSessionId(_In_ HANDLE Pipe, _Out_ PULONG ClientSessionId)
{
    return PipeSession(Pipe, "ClientProcessId", sizeof("ClientProcessId"), ClientSessionId);
}

BOOL WINAPI GetNamedPipeServerSessionId(_In_ HANDLE Pipe, _Out_ PULONG ServerSessionId)
{
    return PipeSession(Pipe, "ServerProcessId", sizeof("ServerProcessId"), ServerSessionId);
}

/* What Windows answers for a client on the same PC */
BOOL WINAPI GetNamedPipeClientComputerNameA(_In_ HANDLE Pipe, _Out_ LPSTR Name, _In_ ULONG Size)
{
    return Refuse(ERROR_PIPE_LOCAL);
}

BOOL WINAPI GetNamedPipeClientComputerNameW(_In_ HANDLE Pipe, _Out_ LPWSTR Name, _In_ ULONG Size)
{
    return Refuse(ERROR_PIPE_LOCAL);
}

BOOL WINAPI GetNamedPipeAttribute(HANDLE Pipe, INT AttributeType, PSTR Name, PVOID Value, PSIZE_T Length)
{
    return Refuse(ERROR_NOT_SUPPORTED);
}

BOOL WINAPI SetNamedPipeAttribute(HANDLE Pipe, INT AttributeType, PSTR Name, PVOID Value, SIZE_T Length)
{
    return Refuse(ERROR_NOT_SUPPORTED);
}

/* Memory and processors ********************************************************/

LPVOID WINAPI VirtualAllocExNuma(_In_ HANDLE Process, _In_opt_ LPVOID Address, _In_ SIZE_T Size,
                                 _In_ DWORD Type, _In_ DWORD Protect, _In_ DWORD Node)
{
    return VirtualAllocEx(Process, Address, Size, Type, Protect);
}

LPVOID WINAPI MapViewOfFileExNuma(_In_ HANDLE Mapping, _In_ DWORD Access, _In_ DWORD OffsetHigh,
                                  _In_ DWORD OffsetLow, _In_ SIZE_T Size, _In_opt_ LPVOID Address, _In_ DWORD Node)
{
    return MapViewOfFileEx(Mapping, Access, OffsetHigh, OffsetLow, Size, Address);
}

HANDLE WINAPI CreateFileMappingNumaA(_In_ HANDLE File, _In_opt_ LPSECURITY_ATTRIBUTES Attributes, _In_ DWORD Protect,
                                     _In_ DWORD SizeHigh, _In_ DWORD SizeLow, _In_opt_ LPCSTR Name, _In_ DWORD Node)
{
    return CreateFileMappingA(File, Attributes, Protect, SizeHigh, SizeLow, Name);
}

HANDLE WINAPI CreateFileMappingNumaW(_In_ HANDLE File, _In_opt_ LPSECURITY_ATTRIBUTES Attributes, _In_ DWORD Protect,
                                     _In_ DWORD SizeHigh, _In_ DWORD SizeLow, _In_opt_ LPCWSTR Name, _In_ DWORD Node)
{
    return CreateFileMappingW(File, Attributes, Protect, SizeHigh, SizeLow, Name);
}

BOOL WINAPI GetNumaProximityNode(_In_ ULONG ProximityId, _Out_ PUCHAR NodeNumber)
{
    if (ProximityId != 0)
        return Refuse(ERROR_INVALID_PARAMETER);
    *NodeNumber = 0;
    return TRUE;
}

BOOL WINAPI QueryIdleProcessorCycleTime(_Inout_ PULONG BufferLength, _Out_opt_ PULONG64 ProcessorIdleCycleTime)
{
    return Refuse(ERROR_NOT_SUPPORTED);
}

BOOL WINAPI SetProcessAffinityUpdateMode(_In_ HANDLE Process, _In_ DWORD Flags)
{
    return Refuse(ERROR_NOT_SUPPORTED);
}

BOOL WINAPI QueryProcessAffinityUpdateMode(_In_ HANDLE Process, _Out_opt_ PDWORD Flags)
{
    if (Flags)
        *Flags = 0;
    return TRUE;
}

BOOL WINAPI RemoveSecureMemoryCacheCallback(_In_ PVOID Callback)
{
    return Refuse(ERROR_NOT_SUPPORTED);
}

/* Only a hint for Windows: the buffers of this range stay locked between requests */
BOOL WINAPI SetFileIoOverlappedRange(_In_ HANDLE File, _In_ PUCHAR RangeStart, _In_ ULONG Length)
{
    return Refuse(ERROR_PRIVILEGE_NOT_HELD);
}

/* Resources: language filter and MUI files are left out, as if none were there **/

BOOL WINAPI EnumResourceTypesExA(HMODULE Module, ENUMRESTYPEPROCA Proc, LONG_PTR Param, DWORD Flags, LANGID Language)
{
    return EnumResourceTypesA(Module, Proc, Param);
}

BOOL WINAPI EnumResourceTypesExW(HMODULE Module, ENUMRESTYPEPROCW Proc, LONG_PTR Param, DWORD Flags, LANGID Language)
{
    return EnumResourceTypesW(Module, Proc, Param);
}

BOOL WINAPI EnumResourceNamesExA(HMODULE Module, LPCSTR Type, ENUMRESNAMEPROCA Proc, LONG_PTR Param, DWORD Flags, LANGID Language)
{
    return EnumResourceNamesA(Module, Type, Proc, Param);
}

BOOL WINAPI EnumResourceNamesExW(HMODULE Module, LPCWSTR Type, ENUMRESNAMEPROCW Proc, LONG_PTR Param, DWORD Flags, LANGID Language)
{
    return EnumResourceNamesW(Module, Type, Proc, Param);
}

BOOL WINAPI EnumResourceLanguagesExA(HMODULE Module, LPCSTR Type, LPCSTR Name, ENUMRESLANGPROCA Proc, LONG_PTR Param, DWORD Flags, LANGID Language)
{
    return EnumResourceLanguagesA(Module, Type, Name, Proc, Param);
}

BOOL WINAPI EnumResourceLanguagesExW(HMODULE Module, LPCWSTR Type, LPCWSTR Name, ENUMRESLANGPROCW Proc, LONG_PTR Param, DWORD Flags, LANGID Language)
{
    return EnumResourceLanguagesW(Module, Type, Name, Proc, Param);
}

/* Manifest settings such as dpiAware *******************************************/

BOOL WINAPI QueryActCtxSettingsW(_In_opt_ DWORD Flags, _In_opt_ HANDLE ActCtx, _In_opt_ PCWSTR Namespace,
                                 _In_ PCWSTR Name, _Out_opt_ PWSTR Buffer, _In_ SIZE_T Size, _Out_opt_ SIZE_T *Needed)
{
    typedef NTSTATUS (NTAPI *PQUERY)(DWORD, HANDLE, PCWSTR, PCWSTR, PWSTR, SIZE_T, SIZE_T *);
    PQUERY Query = (PQUERY)K32VistaGetNtdllProc("RtlQueryActivationContextApplicationSettings");
    NTSTATUS Status;

    if (!Query)
        return Refuse(ERROR_CALL_NOT_IMPLEMENTED);
    Status = Query(Flags, ActCtx, Namespace, Name, Buffer, Size, Needed);
    if (!NT_SUCCESS(Status))
        return Refuse(RtlNtStatusToDosError(Status));
    return TRUE;
}

/* Console **********************************************************************/

BOOL WINAPI SetStdHandleEx(_In_ DWORD StdHandle, _In_ HANDLE Handle, _Out_opt_ PHANDLE Previous)
{
    HANDLE Old = GetStdHandle(StdHandle);

    if (!SetStdHandle(StdHandle, Handle))
        return FALSE;
    if (Previous)
        *Previous = Old;
    return TRUE;
}

BOOL WINAPI SetCurrentConsoleFontEx(_In_ HANDLE Output, _In_ BOOL MaximumWindow, _In_ PVOID Font)
{
    return Refuse(ERROR_NOT_SUPPORTED);
}

/* Error reporting: nothing collects reports, so there is nothing to add to one **/

HRESULT WINAPI UnregisterApplicationRecoveryCallback(VOID)
{
    return S_OK;
}

HRESULT WINAPI WerRegisterFile(_In_ PCWSTR File, _In_ INT Type, _In_ DWORD Flags)
{
    return S_OK;
}

HRESULT WINAPI WerUnregisterFile(_In_ PCWSTR File)
{
    return S_OK;
}

HRESULT WINAPI WerRegisterMemoryBlock(_In_ PVOID Address, _In_ DWORD Size)
{
    return S_OK;
}

HRESULT WINAPI WerUnregisterMemoryBlock(_In_ PVOID Address)
{
    return S_OK;
}

/* Transactions: the plain thing right away, see transact.c **********************/

BOOL WINAPI GetFileAttributesTransactedA(LPCSTR Name, GET_FILEEX_INFO_LEVELS Level, LPVOID Info, HANDLE Transaction)
{
    return GetFileAttributesExA(Name, Level, Info);
}

BOOL WINAPI GetFileAttributesTransactedW(LPCWSTR Name, GET_FILEEX_INFO_LEVELS Level, LPVOID Info, HANDLE Transaction)
{
    return GetFileAttributesExW(Name, Level, Info);
}

BOOL WINAPI SetFileAttributesTransactedA(LPCSTR Name, DWORD Attributes, HANDLE Transaction)
{
    return SetFileAttributesA(Name, Attributes);
}

BOOL WINAPI SetFileAttributesTransactedW(LPCWSTR Name, DWORD Attributes, HANDLE Transaction)
{
    return SetFileAttributesW(Name, Attributes);
}

DWORD WINAPI GetCompressedFileSizeTransactedA(LPCSTR Name, LPDWORD SizeHigh, HANDLE Transaction)
{
    return GetCompressedFileSizeA(Name, SizeHigh);
}

DWORD WINAPI GetCompressedFileSizeTransactedW(LPCWSTR Name, LPDWORD SizeHigh, HANDLE Transaction)
{
    return GetCompressedFileSizeW(Name, SizeHigh);
}

DWORD WINAPI GetFullPathNameTransactedA(LPCSTR Name, DWORD Length, LPSTR Buffer, LPSTR *FilePart, HANDLE Transaction)
{
    return GetFullPathNameA(Name, Length, Buffer, FilePart);
}

DWORD WINAPI GetFullPathNameTransactedW(LPCWSTR Name, DWORD Length, LPWSTR Buffer, LPWSTR *FilePart, HANDLE Transaction)
{
    return GetFullPathNameW(Name, Length, Buffer, FilePart);
}

DWORD WINAPI GetLongPathNameTransactedA(LPCSTR Name, LPSTR Buffer, DWORD Length, HANDLE Transaction)
{
    return GetLongPathNameA(Name, Buffer, Length);
}

DWORD WINAPI GetLongPathNameTransactedW(LPCWSTR Name, LPWSTR Buffer, DWORD Length, HANDLE Transaction)
{
    return GetLongPathNameW(Name, Buffer, Length);
}

HANDLE WINAPI FindFirstFileTransactedA(LPCSTR Name, FINDEX_INFO_LEVELS Level, LPVOID Data, FINDEX_SEARCH_OPS Search,
                                       LPVOID Filter, DWORD Flags, HANDLE Transaction)
{
    return FindFirstFileExA(Name, Level, Data, Search, Filter, Flags);
}

HANDLE WINAPI FindFirstFileTransactedW(LPCWSTR Name, FINDEX_INFO_LEVELS Level, LPVOID Data, FINDEX_SEARCH_OPS Search,
                                       LPVOID Filter, DWORD Flags, HANDLE Transaction)
{
    return FindFirstFileExW(Name, Level, Data, Search, Filter, Flags);
}
