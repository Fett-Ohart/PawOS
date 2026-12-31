/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     HTTP server sessions: there is no http.sys, so say so
 * COPYRIGHT:   Copyright 2026 The PawOS project
 */

#include <windef.h>
#include <winbase.h>
#include <winerror.h>

/* Programs that offer a small web page of their own (LibreOffice) check these results */

ULONG WINAPI HttpCreateServerSession(ULONG Version, PULONGLONG SessionId, ULONG Reserved)
{
    return ERROR_NOT_SUPPORTED;
}

ULONG WINAPI HttpCloseServerSession(ULONGLONG SessionId)
{
    return ERROR_INVALID_PARAMETER;
}

ULONG WINAPI HttpCreateUrlGroup(ULONGLONG SessionId, PULONGLONG UrlGroupId, ULONG Reserved)
{
    return ERROR_NOT_SUPPORTED;
}

ULONG WINAPI HttpCloseUrlGroup(ULONGLONG UrlGroupId)
{
    return ERROR_INVALID_PARAMETER;
}

ULONG WINAPI HttpSetUrlGroupProperty(ULONGLONG UrlGroupId, ULONG Property, PVOID Information, ULONG Length)
{
    return ERROR_INVALID_PARAMETER;
}

ULONG WINAPI HttpCreateRequestQueue(ULONG Version, PCWSTR Name, PSECURITY_ATTRIBUTES Attributes,
                                    ULONG Flags, PHANDLE Queue)
{
    return ERROR_NOT_SUPPORTED;
}

ULONG WINAPI HttpShutdownRequestQueue(HANDLE Queue)
{
    return ERROR_INVALID_PARAMETER;
}

ULONG WINAPI HttpCloseRequestQueue(HANDLE Queue)
{
    return ERROR_INVALID_PARAMETER;
}
