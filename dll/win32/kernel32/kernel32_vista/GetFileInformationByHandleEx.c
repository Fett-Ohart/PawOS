
#include "k32_vista.h"

#include <ndk/rtlfuncs.h>
#include <ndk/iofuncs.h>

#define NDEBUG
#include <debug.h>

#undef FIXME
#define FIXME DPRINT1

/* Taken from Wine kernel32/file.c */

/***********************************************************************
 *	GetFileInformationByHandleEx   (kernelbase.@)
 */
BOOL WINAPI DECLSPEC_HOTPATCH GetFileInformationByHandleEx(HANDLE handle, FILE_INFO_BY_HANDLE_CLASS class,
    LPVOID info, DWORD size)
{
    NTSTATUS status;
    IO_STATUS_BLOCK io;

    switch (class)
    {
    case FileRemoteProtocolInfo:
    case FileStorageInfo:
    case FileDispositionInfoEx:
    case FileRenameInfoEx:
    case FileCaseSensitiveInfo:
    case FileNormalizedNameInfo:
        FIXME("%p, %u, %p, %lu\n", handle, class, info, size);
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return FALSE;

    case FileStreamInfo:
        status = NtQueryInformationFile(handle, &io, info, size, FileStreamInformation);
        break;

    case FileCompressionInfo:
        status = NtQueryInformationFile(handle, &io, info, size, FileCompressionInformation);
        break;

    case FileAlignmentInfo:
        status = NtQueryInformationFile(handle, &io, info, size, FileAlignmentInformation);
        break;

    case FileAttributeTagInfo:
        status = NtQueryInformationFile(handle, &io, info, size, FileAttributeTagInformation);
        break;

    case FileBasicInfo:
        status = NtQueryInformationFile(handle, &io, info, size, FileBasicInformation);
        break;

    case FileStandardInfo:
        status = NtQueryInformationFile(handle, &io, info, size, FileStandardInformation);
        break;

    case FileNameInfo:
        status = NtQueryInformationFile(handle, &io, info, size, FileNameInformation);
        break;

    case FileIdInfo:
        status = NtQueryInformationFile(handle, &io, info, size, FileIdInformation);
        break;

    case FileIdBothDirectoryRestartInfo:
    case FileIdBothDirectoryInfo:
        status = NtQueryDirectoryFile(handle, NULL, NULL, NULL, &io, info, size,
            FileIdBothDirectoryInformation, FALSE, NULL,
            (class == FileIdBothDirectoryRestartInfo));
        break;

    case FileFullDirectoryInfo:
    case FileFullDirectoryRestartInfo:
        status = NtQueryDirectoryFile(handle, NULL, NULL, NULL, &io, info, size,
            FileFullDirectoryInformation, FALSE, NULL,
            (class == FileFullDirectoryRestartInfo));
        break;

    case FileIdExtdDirectoryInfo:
    case FileIdExtdDirectoryRestartInfo:
        status = NtQueryDirectoryFile(handle, NULL, NULL, NULL, &io, info, size,
            FileIdExtdDirectoryInformation, FALSE, NULL,
            (class == FileIdExtdDirectoryRestartInfo));
        break;

    case FileRenameInfo:
    case FileDispositionInfo:
    case FileAllocationInfo:
    case FileIoPriorityHintInfo:
    case FileEndOfFileInfo:
    default:
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

#ifdef __REACTOS__
    if (!NT_SUCCESS(status))
    {
        SetLastError(RtlNtStatusToDosError(status));
        return FALSE;
    }

    return TRUE;
#else
    return set_ntstatus(status);
#endif
}

static NTSTATUS RenameByHandle(HANDLE file, const FILE_RENAME_INFO *info, DWORD size)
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
        rename->ReplaceIfExists = info->ReplaceIfExists;
        rename->RootDirectory = info->RootDirectory;
        rename->FileNameLength = target.Length;
        memcpy(rename->FileName, target.Buffer, target.Length);
        status = NtSetInformationFile(file, &io, rename, length, FileRenameInformation);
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

/***********************************************************************
 *	SetFileInformationByHandle   (kernelbase.@)
 *
 * The newer classes, such as FileDispositionInfoEx and FileRenameInfoEx, fail
 * with ERROR_INVALID_PARAMETER like on a Windows that doesn't know them, and
 * programs then use the older ones.
 */
BOOL WINAPI SetFileInformationByHandle(HANDLE file, FILE_INFO_BY_HANDLE_CLASS class,
    LPVOID info, DWORD size)
{
    NTSTATUS status;
    IO_STATUS_BLOCK io;

    switch (class)
    {
    case FileBasicInfo:
        status = NtSetInformationFile(file, &io, info, size, FileBasicInformation);
        break;

    case FileAllocationInfo:
        status = NtSetInformationFile(file, &io, info, size, FileAllocationInformation);
        break;

    case FileEndOfFileInfo:
        status = NtSetInformationFile(file, &io, info, size, FileEndOfFileInformation);
        break;

    case FileDispositionInfo:
        status = NtSetInformationFile(file, &io, info, size, FileDispositionInformation);
        break;

    case FileRenameInfo:
        status = RenameByHandle(file, info, size);
        break;

    default:
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!NT_SUCCESS(status))
    {
        SetLastError(RtlNtStatusToDosError(status));
        return FALSE;
    }
    return TRUE;
}
