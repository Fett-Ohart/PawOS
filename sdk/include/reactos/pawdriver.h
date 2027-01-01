/*
 * PROJECT:     PawOS
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Whose driver a device uses: the maker's or PawOS's own
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * Shared by setupapi (which puts the drivers in order), newdev (which lets
 * PawOS's own driver step in) and the Device Manager. Kept in the device's key
 * "Device Parameters":
 *
 *   PawDriverChoice  REG_SZ        "ours" or "theirs", what the user picked. Missing: the
 *                                  maker's driver goes first, ours fills the gap.
 *   PawDriverFailed  REG_MULTI_SZ  maker's drivers that didn't start with this device. They
 *                                  come last. A newer version has another name here, so it
 *                                  gets its chance.
 *
 * An .inf is ours if it came with PawOS, or has "PawOS = 1" under [Version] (our
 * drivers that are handed out by themselves, where it becomes oemN.inf).
 */
#ifndef _PAWDRIVER_H_
#define _PAWDRIVER_H_

#include <wchar.h>
#include <setupapi.h>

#define PAW_CHOICE      L"PawDriverChoice"
#define PAW_FAILED      L"PawDriverFailed"
#define PAW_ID_LENGTH   600
#define PAW_MAX_FAILED  (8 * PAW_ID_LENGTH)

typedef enum _PAW_CHOICE_KIND
{
    PawAutomatic,
    PawOurs,
    PawTheirs
} PAW_CHOICE_KIND;

/* exported by newdev: what PawDriverState answers */
#define PAW_STATE_IS_OURS       1   /* the device uses PawOS's own driver now */
#define PAW_STATE_IS_THEIRS     2   /* the device uses a maker's driver now */
#define PAW_STATE_HAVE_OURS     4   /* there is one of ours for it */
#define PAW_STATE_HAVE_THEIRS   8   /* there is a maker's for it */

static __inline BOOL
PawIsOurInf(PCWSTR Inf)
{
    WCHAR Path[MAX_PATH], Windows[MAX_PATH];
    PCWSTR Name = wcsrchr(Inf, L'\\');
    SIZE_T Length;

    Name = Name ? Name + 1 : Inf;
    if (!*Name || wcslen(Inf) >= MAX_PATH)
        return FALSE;

    Length = GetSystemWindowsDirectoryW(Windows, MAX_PATH - 5);
    if (!Length || Length >= MAX_PATH - 5)
        return FALSE;
    if (Windows[Length - 1] == L'\\')
        Windows[Length - 1] = UNICODE_NULL;
    wcscat(Windows, L"\\inf");
    Length = wcslen(Windows);

    if (Name == Inf)
    {
        if (Length + 1 + wcslen(Name) >= MAX_PATH)
            return FALSE;
        wcscpy(Path, Windows);
        wcscat(Path, L"\\");
        wcscat(Path, Name);
    }
    else
    {
        wcscpy(Path, Inf);
    }

    if (_wcsnicmp(Path, Windows, Length) == 0 && Path + Length == wcsrchr(Path, L'\\') &&
        !(_wcsnicmp(Name, L"oem", 3) == 0 && Name[3] >= L'0' && Name[3] <= L'9'))
    {
        return TRUE;
    }

    return GetPrivateProfileIntW(L"Version", L"PawOS", 0, Path) != 0;
}

/* One name for a driver in one version, the same from a driver list and from the registry */
static __inline VOID
PawMakeId(PWSTR Id, PCWSTR Provider, PCWSTR Version, PCWSTR Description)
{
    _snwprintf(Id, PAW_ID_LENGTH, L"%.199s|%.63s|%.299s", Provider, Version, Description);
    Id[PAW_ID_LENGTH - 1] = UNICODE_NULL;
}

static __inline VOID
PawMakeIdFromInfo(PWSTR Id, PCWSTR Provider, DWORDLONG Version, PCWSTR Description)
{
    WCHAR Text[64];

    _snwprintf(Text, 64, L"%u.%u.%u.%u",
               (UINT)(Version >> 48) & 0xffff, (UINT)(Version >> 32) & 0xffff,
               (UINT)(Version >> 16) & 0xffff, (UINT)Version & 0xffff);
    PawMakeId(Id, Provider, Text, Description);
}

static __inline HKEY
PawOpenParameters(HDEVINFO Set, PSP_DEVINFO_DATA Device, BOOL Write)
{
    HKEY hKey = SetupDiOpenDevRegKey(Set, Device, DICS_FLAG_GLOBAL, 0, DIREG_DEV,
                                     Write ? KEY_QUERY_VALUE | KEY_SET_VALUE : KEY_QUERY_VALUE);

    if (hKey == (HKEY)INVALID_HANDLE_VALUE && Write)
        hKey = SetupDiCreateDevRegKeyW(Set, Device, DICS_FLAG_GLOBAL, 0, DIREG_DEV, NULL, NULL);
    return hKey;
}

static __inline PAW_CHOICE_KIND
PawReadChoice(HKEY hKey)
{
    WCHAR Text[16];
    DWORD Size = sizeof(Text) - sizeof(WCHAR), Type;

    ZeroMemory(Text, sizeof(Text));
    if (RegQueryValueExW(hKey, PAW_CHOICE, NULL, &Type, (PBYTE)Text, &Size) != ERROR_SUCCESS || Type != REG_SZ)
        return PawAutomatic;
    if (_wcsicmp(Text, L"ours") == 0)
        return PawOurs;
    return _wcsicmp(Text, L"theirs") == 0 ? PawTheirs : PawAutomatic;
}

/* List holds PAW_MAX_FAILED characters and always ends with an empty text */
static __inline VOID
PawReadFailed(HKEY hKey, PWSTR List)
{
    DWORD Size = (PAW_MAX_FAILED - 2) * sizeof(WCHAR), Type;

    ZeroMemory(List, PAW_MAX_FAILED * sizeof(WCHAR));
    if (RegQueryValueExW(hKey, PAW_FAILED, NULL, &Type, (PBYTE)List, &Size) != ERROR_SUCCESS || Type != REG_MULTI_SZ)
        ZeroMemory(List, PAW_MAX_FAILED * sizeof(WCHAR));
}

static __inline BOOL
PawHasFailed(PCWSTR List, PCWSTR Id)
{
    for (; *List; List += wcslen(List) + 1)
    {
        if (_wcsicmp(List, Id) == 0)
            return TRUE;
    }
    return FALSE;
}

#endif /* _PAWDRIVER_H_ */
