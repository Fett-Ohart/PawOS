/*
 * PROJECT:     ReactOS Spooler API
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Functions for printer driver packages (Windows Vista and later)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * There is no store for driver packages here. Programs that bring their own
 * printer (RustDesk) are linked against these; they hear that it isn't supported.
 */

#include "precomp.h"

#define HR_NOT_SUPPORTED HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)

HRESULT WINAPI
InstallPrinterDriverFromPackageA(PCSTR pszServer, PCSTR pszInfPath, PCSTR pszDriverName, PCSTR pszEnvironment, DWORD dwFlags)
{
    return HR_NOT_SUPPORTED;
}

HRESULT WINAPI
InstallPrinterDriverFromPackageW(PCWSTR pszServer, PCWSTR pszInfPath, PCWSTR pszDriverName, PCWSTR pszEnvironment, DWORD dwFlags)
{
    return HR_NOT_SUPPORTED;
}

HRESULT WINAPI
UploadPrinterDriverPackageA(PCSTR pszServer, PCSTR pszInfPath, PCSTR pszEnvironment, DWORD dwFlags, HWND hWnd, PSTR pszDestInfPath, PULONG pcchDestInfPath)
{
    return HR_NOT_SUPPORTED;
}

HRESULT WINAPI
UploadPrinterDriverPackageW(PCWSTR pszServer, PCWSTR pszInfPath, PCWSTR pszEnvironment, DWORD dwFlags, HWND hWnd, PWSTR pszDestInfPath, PULONG pcchDestInfPath)
{
    return HR_NOT_SUPPORTED;
}

HRESULT WINAPI
DeletePrinterDriverPackageA(PCSTR pszServer, PCSTR pszInfPath, PCSTR pszEnvironment)
{
    return HR_NOT_SUPPORTED;
}

HRESULT WINAPI
DeletePrinterDriverPackageW(PCWSTR pszServer, PCWSTR pszInfPath, PCWSTR pszEnvironment)
{
    return HR_NOT_SUPPORTED;
}

HRESULT WINAPI
GetPrinterDriverPackagePathA(PCSTR pszServer, PCSTR pszEnvironment, PCSTR pszLanguage, PCSTR pszPackageID, PSTR pszDriverPackageCab, DWORD cchDriverPackageCab, LPDWORD pcchRequiredSize)
{
    return HR_NOT_SUPPORTED;
}

HRESULT WINAPI
GetPrinterDriverPackagePathW(PCWSTR pszServer, PCWSTR pszEnvironment, PCWSTR pszLanguage, PCWSTR pszPackageID, PWSTR pszDriverPackageCab, DWORD cchDriverPackageCab, LPDWORD pcchRequiredSize)
{
    return HR_NOT_SUPPORTED;
}
