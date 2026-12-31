/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Error reports: PawOS never sends any
 * COPYRIGHT:   Copyright 2026 The PawOS project
 */

#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winerror.h>

static const WCHAR ExcludedKey[] =
    L"Software\\Microsoft\\Windows\\Windows Error Reporting\\ExcludedApplications";

/* The list isn't used, but a program that puts itself on it can take itself off again */
HRESULT WINAPI WerAddExcludedApplication(PCWSTR ExeName, BOOL AllUsers)
{
    DWORD One = 1;
    LONG Error;
    HKEY Key;

    if (!ExeName || !*ExeName)
        return E_INVALIDARG;

    Error = RegCreateKeyExW(AllUsers ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER, ExcludedKey, 0, NULL, 0,
                            KEY_SET_VALUE, NULL, &Key, NULL);
    if (Error == ERROR_SUCCESS)
    {
        Error = RegSetValueExW(Key, ExeName, 0, REG_DWORD, (const BYTE *)&One, sizeof(One));
        RegCloseKey(Key);
    }
    return HRESULT_FROM_WIN32(Error);
}

HRESULT WINAPI WerRemoveExcludedApplication(PCWSTR ExeName, BOOL AllUsers)
{
    LONG Error;
    HKEY Key;

    if (!ExeName || !*ExeName)
        return E_INVALIDARG;

    Error = RegOpenKeyExW(AllUsers ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER, ExcludedKey, 0, KEY_SET_VALUE, &Key);
    if (Error == ERROR_SUCCESS)
    {
        Error = RegDeleteValueW(Key, ExeName);
        RegCloseKey(Key);
    }
    return HRESULT_FROM_WIN32(Error);
}

HRESULT WINAPI WerReportCreate(PCWSTR EventType, DWORD ReportType, PVOID Information, HANDLE *Report)
{
    if (Report)
        *Report = NULL;
    return E_NOTIMPL;
}

/* No report was ever handed out, so these get none */
HRESULT WINAPI WerReportAddDump(HANDLE Report, HANDLE Process, HANDLE Thread, DWORD DumpType, PVOID Exception,
                                PVOID Options, DWORD Flags)
{
    return E_INVALIDARG;
}

HRESULT WINAPI WerReportAddFile(HANDLE Report, PCWSTR Path, DWORD FileType, DWORD Flags)
{
    return E_INVALIDARG;
}

HRESULT WINAPI WerReportCloseHandle(HANDLE Report)
{
    return E_INVALIDARG;
}

HRESULT WINAPI WerReportSetParameter(HANDLE Report, DWORD Id, PCWSTR Name, PCWSTR Value)
{
    return E_INVALIDARG;
}

HRESULT WINAPI WerReportSetUIOption(HANDLE Report, DWORD Option, PCWSTR Value)
{
    return E_INVALIDARG;
}

HRESULT WINAPI WerReportSubmit(HANDLE Report, DWORD Consent, DWORD Flags, PVOID Result)
{
    return E_INVALIDARG;
}
