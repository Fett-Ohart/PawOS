/*
 * PROJECT:     PawOS Remote Access
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What PawOS's connections don't have: phone lines side by side, dialling by itself,
 *              smart cards. These answer the truth, so that programs can go on
 * COPYRIGHT:   Copyright 1998,2001 Marcus Meissner
 *              Copyright 2026 Rune Paw
 */

#include "rasapi32.h"

/* SEVERAL LINES FOR ONE CONNECTION *******************************************/

DWORD WINAPI RasGetSubEntryHandleW(HRASCONN Connection, DWORD SubEntry, LPHRASCONN Handle)
{
    if (!Handle)
        return ERROR_INVALID_PARAMETER;
    if (SubEntry != 1)
        return ERROR_NO_MORE_ITEMS;
    *Handle = Connection;
    return ERROR_SUCCESS;
}

DWORD WINAPI RasGetSubEntryHandleA(HRASCONN Connection, DWORD SubEntry, LPHRASCONN Handle)
{
    return RasGetSubEntryHandleW(Connection, SubEntry, Handle);
}

DWORD WINAPI RasGetSubEntryPropertiesW(LPCWSTR Phonebook, LPCWSTR Entry, DWORD SubEntry, LPRASSUBENTRYW Data,
                                       LPDWORD Size, LPBYTE DeviceConfig, LPDWORD DeviceConfigSize)
{
    return ERROR_CANNOT_FIND_PHONEBOOK_ENTRY;
}

DWORD WINAPI RasGetSubEntryPropertiesA(LPCSTR Phonebook, LPCSTR Entry, DWORD SubEntry, LPRASSUBENTRYA Data,
                                       LPDWORD Size, LPBYTE DeviceConfig, LPDWORD DeviceConfigSize)
{
    return ERROR_CANNOT_FIND_PHONEBOOK_ENTRY;
}

DWORD WINAPI RasSetSubEntryPropertiesW(LPCWSTR Phonebook, LPCWSTR Entry, DWORD SubEntry, LPRASSUBENTRYW Data,
                                       DWORD Size, LPBYTE DeviceConfig, DWORD DeviceConfigSize)
{
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI RasSetSubEntryPropertiesA(LPCSTR Phonebook, LPCSTR Entry, DWORD SubEntry, LPRASSUBENTRYA Data,
                                       DWORD Size, LPBYTE DeviceConfig, DWORD DeviceConfigSize)
{
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI RasDeleteSubEntryW(LPCWSTR Phonebook, LPCWSTR Entry, DWORD SubEntry)
{
    return ERROR_CANNOT_FIND_PHONEBOOK_ENTRY;
}

DWORD WINAPI RasDeleteSubEntryA(LPCSTR Phonebook, LPCSTR Entry, DWORD SubEntry)
{
    return ERROR_CANNOT_FIND_PHONEBOOK_ENTRY;
}

DWORD WINAPI RasClearLinkStatistics(HRASCONN Connection, DWORD SubEntry)
{
    return SubEntry > 1 ? ERROR_INVALID_PARAMETER : RasClearConnectionStatistics(Connection);
}

/* DIALLING BY ITSELF: always off *********************************************/

DWORD WINAPI RasEnumAutodialAddressesW(LPWSTR *Addresses, LPDWORD Bytes, LPDWORD Number)
{
    if (!Bytes || !Number)
        return ERROR_INVALID_PARAMETER;
    *Bytes = *Number = 0;
    return ERROR_SUCCESS;
}

DWORD WINAPI RasEnumAutodialAddressesA(LPSTR *Addresses, LPDWORD Bytes, LPDWORD Number)
{
    return RasEnumAutodialAddressesW(NULL, Bytes, Number);
}

DWORD WINAPI RasGetAutodialAddressW(LPCWSTR Address, LPDWORD Reserved, LPRASAUTODIALENTRYW Entries, LPDWORD Bytes,
                                    LPDWORD Number)
{
    return ERROR_FILE_NOT_FOUND;
}

DWORD WINAPI RasGetAutodialAddressA(LPCSTR Address, LPDWORD Reserved, LPRASAUTODIALENTRYA Entries, LPDWORD Bytes,
                                    LPDWORD Number)
{
    return ERROR_FILE_NOT_FOUND;
}

DWORD WINAPI RasSetAutodialAddressW(LPCWSTR Address, DWORD Reserved, LPRASAUTODIALENTRYW Entries, DWORD Bytes,
                                    DWORD Number)
{
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI RasSetAutodialAddressA(LPCSTR Address, DWORD Reserved, LPRASAUTODIALENTRYA Entries, DWORD Bytes,
                                    DWORD Number)
{
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI RasGetAutodialEnableW(DWORD Location, LPBOOL Enabled)
{
    if (!Enabled)
        return ERROR_INVALID_PARAMETER;
    *Enabled = FALSE;
    return ERROR_SUCCESS;
}

DWORD WINAPI RasGetAutodialEnableA(DWORD Location, LPBOOL Enabled)
{
    return RasGetAutodialEnableW(Location, Enabled);
}

DWORD WINAPI RasSetAutodialEnableW(DWORD Location, BOOL Enabled)
{
    return Enabled ? ERROR_NOT_SUPPORTED : ERROR_SUCCESS;
}

DWORD WINAPI RasSetAutodialEnableA(DWORD Location, BOOL Enabled)
{
    return RasSetAutodialEnableW(Location, Enabled);
}

DWORD WINAPI RasGetAutodialParamW(DWORD Key, LPVOID Value, LPDWORD Size)
{
    if (Key > RASADP_ConnectionQueryTimeout || !Size)
        return ERROR_INVALID_PARAMETER;
    if (!Value || *Size < sizeof(DWORD))
    {
        *Size = sizeof(DWORD);
        return ERROR_BUFFER_TOO_SMALL;
    }
    *Size = sizeof(DWORD);
    /* Don't ask, and not in this session either */
    *(DWORD *)Value = Key <= RASADP_LoginSessionDisable;
    return ERROR_SUCCESS;
}

DWORD WINAPI RasGetAutodialParamA(DWORD Key, LPVOID Value, LPDWORD Size)
{
    return RasGetAutodialParamW(Key, Value, Size);
}

DWORD WINAPI RasSetAutodialParamW(DWORD Key, LPVOID Value, DWORD Size)
{
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI RasSetAutodialParamA(DWORD Key, LPVOID Value, DWORD Size)
{
    return ERROR_NOT_SUPPORTED;
}

/* SMART CARDS AND OTHER WAYS TO SIGN IN (EAP) ********************************/

DWORD WINAPI RasGetCustomAuthDataW(LPCWSTR Phonebook, LPCWSTR Entry, LPBYTE Data, LPDWORD Size)
{
    if (!Size)
        return ERROR_INVALID_PARAMETER;
    *Size = 0;
    return ERROR_SUCCESS;
}

DWORD WINAPI RasGetCustomAuthDataA(LPCSTR Phonebook, LPCSTR Entry, LPBYTE Data, LPDWORD Size)
{
    return RasGetCustomAuthDataW(NULL, NULL, Data, Size);
}

DWORD WINAPI RasSetCustomAuthDataW(LPCWSTR Phonebook, LPCWSTR Entry, LPBYTE Data, DWORD Size)
{
    return ERROR_NOT_SUPPORTED;
}

DWORD WINAPI RasSetCustomAuthDataA(LPCSTR Phonebook, LPCSTR Entry, LPBYTE Data, DWORD Size)
{
    return ERROR_NOT_SUPPORTED;
}

/* "This connection doesn't need that", as Windows says for user names and passwords */
DWORD WINAPI RasGetEapUserIdentityW(LPCWSTR Phonebook, LPCWSTR Entry, DWORD Flags, HWND Parent,
                                    LPRASEAPUSERIDENTITYW *Identity)
{
    return ERROR_INVALID_FUNCTION_FOR_ENTRY;
}

DWORD WINAPI RasGetEapUserIdentityA(LPCSTR Phonebook, LPCSTR Entry, DWORD Flags, HWND Parent,
                                    LPRASEAPUSERIDENTITYA *Identity)
{
    return ERROR_INVALID_FUNCTION_FOR_ENTRY;
}

VOID WINAPI RasFreeEapUserIdentityW(LPRASEAPUSERIDENTITYW Identity)
{
}

VOID WINAPI RasFreeEapUserIdentityA(LPRASEAPUSERIDENTITYA Identity)
{
}

DWORD WINAPI RasInvokeEapUI(HRASCONN Connection, DWORD SubEntry, LPRASDIALEXTENSIONS Extensions, HWND Parent)
{
    return ERROR_INVALID_FUNCTION_FOR_ENTRY;
}

/* COUNTRIES, for phone numbers ***********************************************/

DWORD WINAPI RasGetCountryInfoW(LPRASCTRYINFOW Info, LPDWORD Size)
{
    return ERROR_TAPI_CONFIGURATION;
}

DWORD WINAPI RasGetCountryInfoA(LPRASCTRYINFOA Info, LPDWORD Size)
{
    return ERROR_TAPI_CONFIGURATION;
}
