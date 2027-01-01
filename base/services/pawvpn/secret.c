/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Keeps keys and passwords where only the system can read them
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * They lie in the registry under a key that only SYSTEM may open. Programs can
 * put them there and have them used, but nothing gives them out again.
 */

#include "pawvpn.h"
#include <sddl.h>

#define SECRET_KEY L"SYSTEM\\CurrentControlSet\\Services\\RasMan\\Secrets"

void Wipe(void *Data, SIZE_T Size)
{
    volatile BYTE *p = Data;
    while (Size--)
        *p++ = 0;
}

static DWORD OpenOwner(PCWSTR Owner, HKEY *Key)
{
    SECURITY_ATTRIBUTES Security = { sizeof(Security), NULL, FALSE };
    HKEY Root;
    DWORD Error;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:SYG:SYD:P(A;CI;KA;;;SY)", SDDL_REVISION_1,
                                                              &Security.lpSecurityDescriptor, NULL))
        return GetLastError();
    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, SECRET_KEY, 0, NULL, 0, KEY_ALL_ACCESS, &Security, &Root, NULL);
    if (Error == ERROR_SUCCESS)
    {
        Error = RegCreateKeyExW(Root, Owner, 0, NULL, 0, KEY_ALL_ACCESS, &Security, Key, NULL);
        RegCloseKey(Root);
    }
    LocalFree(Security.lpSecurityDescriptor);
    return Error;
}

DWORD SecretKeep(PCWSTR Owner, PCWSTR Entry, const BYTE *Data, DWORD Size)
{
    HKEY Key;
    DWORD Error = OpenOwner(Owner, &Key);

    if (Error != ERROR_SUCCESS)
        return Error;
    if (Size)
    {
        Error = RegSetValueExW(Key, Entry, 0, REG_BINARY, Data, Size);
    }
    else
    {
        Error = RegDeleteValueW(Key, Entry);
        if (Error == ERROR_FILE_NOT_FOUND)
            Error = ERROR_SUCCESS;
    }
    RegCloseKey(Key);
    return Error;
}

DWORD SecretGet(PCWSTR Owner, PCWSTR Entry, BYTE **Data, DWORD *Size)
{
    HKEY Key;
    DWORD Type, Error = OpenOwner(Owner, &Key);

    *Data = NULL;
    *Size = 0;
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = RegQueryValueExW(Key, Entry, NULL, &Type, NULL, Size);
    if (Error == ERROR_SUCCESS && (Type != REG_BINARY || !*Size || *Size > PAWVPN_MAX_SECRET))
        Error = ERROR_INVALID_DATA;
    if (Error == ERROR_SUCCESS)
    {
        /* One zero more, so that text ends */
        *Data = calloc(1, *Size + 1);
        Error = *Data ? RegQueryValueExW(Key, Entry, NULL, &Type, *Data, Size) : ERROR_OUTOFMEMORY;
        if (Error != ERROR_SUCCESS)
        {
            SecretFree(*Data, *Size);
            *Data = NULL;
        }
    }
    RegCloseKey(Key);
    return Error;
}

DWORD SecretRename(PCWSTR Owner, PCWSTR Entry, PCWSTR NewEntry)
{
    BYTE *Data;
    DWORD Size, Error;

    Error = SecretGet(Owner, Entry, &Data, &Size);
    if (Error == ERROR_FILE_NOT_FOUND)
        return ERROR_SUCCESS;
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = SecretKeep(Owner, NewEntry, Data, Size);
    if (Error == ERROR_SUCCESS && _wcsicmp(Entry, NewEntry))
        Error = SecretKeep(Owner, Entry, NULL, 0);
    SecretFree(Data, Size);
    return Error;
}

void SecretFree(BYTE *Data, DWORD Size)
{
    if (Data)
        Wipe(Data, Size);
    free(Data);
}
