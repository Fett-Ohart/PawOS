/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tells what is odd about a program's name and place. Also part of guard.cpl.
 */

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winioctl.h>
#include <strsafe.h>
#include <drivers/pawguard/pawguard.h>
#include "odd.h"

BOOL
PgIsOneOf(PCWSTR Name, const PCWSTR *List)
{
    for (; *List; List++)
    {
        if (!_wcsicmp(Name, *List))
            return TRUE;
    }
    return FALSE;
}

static
BOOL
IsHidden(PCWSTR Path)
{
    DWORD dwAttributes = GetFileAttributesW(Path);
    return dwAttributes != INVALID_FILE_ATTRIBUTES && (dwAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM));
}

ULONG
PgWhyOdd(PCWSTR Win32Path)
{
    static const PCWSTR Programs[] = { L".exe", L".scr", L".com", L".pif", L".bat", L".cmd", NULL };
    static const PCWSTR Documents[] =
    {
        L".jpg", L".jpeg", L".png", L".gif", L".bmp", L".webp", L".avif", L".heic", L".pdf", L".txt", L".rtf", L".doc", L".docx",
        L".xls", L".xlsx", L".ppt", L".pptx", L".mp3", L".mp4", L".avi", L".mkv", L".zip", L".htm", L".html", NULL
    };
    static const PCWSTR SystemNames[] =
    {
        L"svchost.exe", L"lsass.exe", L"csrss.exe", L"smss.exe", L"services.exe", L"winlogon.exe",
        L"explorer.exe", L"rundll32.exe", L"userinit.exe", L"spoolsv.exe", L"rpcss.exe", L"pawguard.exe", NULL
    };
    static const PCWSTR TempFolders[] =
    {
        L"\\temp\\", L"\\tmp\\", L"\\temporary internet files\\", L"\\recycler\\", L"\\$recycle.bin\\", NULL
    };
    WCHAR szWork[PAWGUARD_MAX_PATH], szWindows[MAX_PATH];
    PCWSTR Slash = wcsrchr(Win32Path, L'\\'), Name = Slash ? Slash + 1 : Win32Path;
    const PCWSTR *Folder;
    PWSTR Dot;
    UINT cch;

    /* "photo.jpg.exe", also with blanks in between to push the end out of sight */
    StringCchCopyW(szWork, _countof(szWork), Name);
    Dot = wcsrchr(szWork, L'.');
    if (Dot && PgIsOneOf(Dot, Programs))
    {
        do
            *Dot = 0;
        while (Dot > szWork && *--Dot == L' ');
        Dot = wcsrchr(szWork, L'.');
        if (Dot && PgIsOneOf(Dot, Documents))
            return PG_ODD_DISGUISE;
    }

    /* A PawOS name in the wrong folder */
    cch = GetWindowsDirectoryW(szWindows, _countof(szWindows));
    if (PgIsOneOf(Name, SystemNames) && Win32Path[0] && Win32Path[1] == L':' &&
        (_wcsnicmp(Win32Path, szWindows, cch) || Win32Path[cch] != L'\\'))
    {
        return PG_ODD_SYSTEM;
    }

    StringCchCopyW(szWork, _countof(szWork), Win32Path);
    _wcslwr(szWork);
    for (Folder = TempFolders; *Folder; Folder++)
    {
        if (wcsstr(szWork, *Folder))
            return PG_ODD_TEMP;
    }

    /* The file or its folder is hidden */
    if (IsHidden(szWork))
        return PG_ODD_HIDDEN;
    Dot = wcsrchr(szWork, L'\\');
    if (Dot && Dot - szWork > 2)
    {
        *Dot = 0;
        if (IsHidden(szWork))
            return PG_ODD_HIDDEN;
    }
    return PG_ODD_NOT;
}
