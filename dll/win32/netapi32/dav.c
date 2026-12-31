/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Web folders (WebDAV): there are none
 * COPYRIGHT:   Copyright 2026 The PawOS project
 */

#include <windef.h>
#include <winbase.h>
#include <winerror.h>

/* What Windows says when the path doesn't belong to a web folder */
DWORD WINAPI DavGetHTTPFromUNCPath(PCWSTR UncPath, PWSTR Url, PDWORD Size)
{
    return ERROR_INVALID_PARAMETER;
}
