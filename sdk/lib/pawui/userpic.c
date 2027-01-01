/*
 * PROJECT:     PawOS shared look
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The picture somebody chose for their account, where Windows XP keeps it
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <strsafe.h>
#include <reactos/pawui.h>

BOOL
PawUi_UserPicturePath(PCWSTR User, PWSTR Path, INT Count)
{
    WCHAR Data[MAX_PATH] = L"", Full[MAX_PATH];
    DWORD Size = sizeof(Data) - sizeof(WCHAR);
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders",
                      0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(hKey, L"Common AppData", NULL, NULL, (PBYTE)Data, &Size) != ERROR_SUCCESS)
            Data[0] = 0;
        RegCloseKey(hKey);
    }
    /* Winlogon started before anybody's variables were set and only knows this one's other name */
    if (!_wcsnicmp(Data, L"%ProgramData%", 13) && !GetEnvironmentVariableW(L"ProgramData", NULL, 0))
    {
        StringCchCopyW(Full, ARRAYSIZE(Full), Data + 13);
        StringCchPrintfW(Data, ARRAYSIZE(Data), L"%%SystemDrive%%\\ProgramData%s", Full);
    }
    if (!ExpandEnvironmentStringsW(Data[0] ? Data : L"%ALLUSERSPROFILE%\\Application Data", Full, ARRAYSIZE(Full)))
        return FALSE;
    /* Without a name: the folder */
    return SUCCEEDED(StringCchPrintfW(Path, Count, L"%s\\Microsoft\\User Account Pictures%s%s%s", Full,
                                      User ? L"\\" : L"", User ? User : L"", User ? L".bmp" : L""));
}

HBITMAP
PawUi_UserPicture(PCWSTR User)
{
    WCHAR Path[MAX_PATH];

    if (!User || !User[0] || !PawUi_UserPicturePath(User, Path, ARRAYSIZE(Path)))
        return NULL;
    return (HBITMAP)LoadImageW(NULL, Path, IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION);
}
