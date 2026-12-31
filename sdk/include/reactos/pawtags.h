/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Color tags of files: where they are kept, for shell32 and the search box
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

/* One value for each file: its name is the path, its data a DWORD with one bit for each color */
#define PAWTAG_KEY          L"Software\\Rune Paw\\PawOS\\Tags"
/* The user's own names, values "0" to "6". Without one: string IDS_PAWTAG_RED + n of shell32.dll */
#define PAWTAG_NAMES_KEY    L"Software\\Rune Paw\\PawOS\\TagNames"
#define PAWTAG_COUNT        7
#define PAWTAG_MAX_NAME     32
#define PAWTAG_FIRST_STRING 0x4182

static __inline void PawTag_Name(UINT Tag, LPWSTR Name)
{
    WCHAR Value[2];
    DWORD cb = (PAWTAG_MAX_NAME - 1) * sizeof(WCHAR), Type = 0;
    HKEY hKey;
    LSTATUS Error = ERROR_FILE_NOT_FOUND;
    Value[0] = (WCHAR)(L'0' + Tag);
    Value[1] = 0;
    ZeroMemory(Name, PAWTAG_MAX_NAME * sizeof(WCHAR));
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, PAWTAG_NAMES_KEY, 0, KEY_READ, &hKey))
    {
        Error = RegQueryValueExW(hKey, Value, NULL, &Type, (LPBYTE)Name, &cb);
        RegCloseKey(hKey);
    }
    if (Error || Type != REG_SZ || !Name[0])
        LoadStringW(GetModuleHandleW(L"shell32.dll"), PAWTAG_FIRST_STRING + Tag, Name, PAWTAG_MAX_NAME);
}
