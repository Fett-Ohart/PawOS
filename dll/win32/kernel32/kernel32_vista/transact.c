/*
 * PROJECT:     PawOS Win32 Base API
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     File calls that belong to a transaction
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * PawOS has no file transactions: these do the plain thing right away.
 * dll/win32/ktmw32 has the other half and says what that means.
 */

#include "k32_vista.h"

HANDLE
WINAPI
CreateFileTransactedA(
    _In_ LPCSTR lpFileName,
    _In_ DWORD dwDesiredAccess,
    _In_ DWORD dwShareMode,
    _In_opt_ LPSECURITY_ATTRIBUTES lpSecurityAttributes,
    _In_ DWORD dwCreationDisposition,
    _In_ DWORD dwFlagsAndAttributes,
    _In_opt_ HANDLE hTemplateFile,
    _In_ HANDLE hTransaction,
    _In_opt_ PUSHORT pusMiniVersion,
    _Reserved_ PVOID lpExtendedParameter)
{
    return CreateFileA(lpFileName, dwDesiredAccess, dwShareMode, lpSecurityAttributes,
                       dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
}

HANDLE
WINAPI
CreateFileTransactedW(
    _In_ LPCWSTR lpFileName,
    _In_ DWORD dwDesiredAccess,
    _In_ DWORD dwShareMode,
    _In_opt_ LPSECURITY_ATTRIBUTES lpSecurityAttributes,
    _In_ DWORD dwCreationDisposition,
    _In_ DWORD dwFlagsAndAttributes,
    _In_opt_ HANDLE hTemplateFile,
    _In_ HANDLE hTransaction,
    _In_opt_ PUSHORT pusMiniVersion,
    _Reserved_ PVOID lpExtendedParameter)
{
    return CreateFileW(lpFileName, dwDesiredAccess, dwShareMode, lpSecurityAttributes,
                       dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
}

BOOL
WINAPI
CreateDirectoryTransactedA(
    _In_opt_ LPCSTR lpTemplateDirectory,
    _In_ LPCSTR lpNewDirectory,
    _In_opt_ LPSECURITY_ATTRIBUTES lpSecurityAttributes,
    _In_ HANDLE hTransaction)
{
    if (lpTemplateDirectory)
        return CreateDirectoryExA(lpTemplateDirectory, lpNewDirectory, lpSecurityAttributes);

    return CreateDirectoryA(lpNewDirectory, lpSecurityAttributes);
}

BOOL
WINAPI
CreateDirectoryTransactedW(
    _In_opt_ LPCWSTR lpTemplateDirectory,
    _In_ LPCWSTR lpNewDirectory,
    _In_opt_ LPSECURITY_ATTRIBUTES lpSecurityAttributes,
    _In_ HANDLE hTransaction)
{
    if (lpTemplateDirectory)
        return CreateDirectoryExW(lpTemplateDirectory, lpNewDirectory, lpSecurityAttributes);

    return CreateDirectoryW(lpNewDirectory, lpSecurityAttributes);
}

BOOL
WINAPI
DeleteFileTransactedA(
    _In_ LPCSTR lpFileName,
    _In_ HANDLE hTransaction)
{
    return DeleteFileA(lpFileName);
}

BOOL
WINAPI
DeleteFileTransactedW(
    _In_ LPCWSTR lpFileName,
    _In_ HANDLE hTransaction)
{
    return DeleteFileW(lpFileName);
}

BOOL
WINAPI
MoveFileTransactedA(
    _In_ LPCSTR lpExistingFileName,
    _In_opt_ LPCSTR lpNewFileName,
    _In_opt_ LPPROGRESS_ROUTINE lpProgressRoutine,
    _In_opt_ LPVOID lpData,
    _In_ DWORD dwFlags,
    _In_ HANDLE hTransaction)
{
    return MoveFileWithProgressA(lpExistingFileName, lpNewFileName, lpProgressRoutine, lpData, dwFlags);
}

BOOL
WINAPI
MoveFileTransactedW(
    _In_ LPCWSTR lpExistingFileName,
    _In_opt_ LPCWSTR lpNewFileName,
    _In_opt_ LPPROGRESS_ROUTINE lpProgressRoutine,
    _In_opt_ LPVOID lpData,
    _In_ DWORD dwFlags,
    _In_ HANDLE hTransaction)
{
    return MoveFileWithProgressW(lpExistingFileName, lpNewFileName, lpProgressRoutine, lpData, dwFlags);
}

BOOL
WINAPI
RemoveDirectoryTransactedA(
    _In_ LPCSTR lpPathName,
    _In_ HANDLE hTransaction)
{
    return RemoveDirectoryA(lpPathName);
}

BOOL
WINAPI
RemoveDirectoryTransactedW(
    _In_ LPCWSTR lpPathName,
    _In_ HANDLE hTransaction)
{
    return RemoveDirectoryW(lpPathName);
}
