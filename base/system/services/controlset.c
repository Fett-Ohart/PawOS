/*
 * PROJECT:     ReactOS Service Control Manager
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        base/system/services/controlset.c
 * PURPOSE:     Control Set Management
 * COPYRIGHT:   Copyright 2012 Eric Kohl
 *
 */

/* INCLUDES *****************************************************************/

#include "services.h"

#include <ndk/cmfuncs.h>

#define NDEBUG
#include <debug.h>

LSTATUS WINAPI RegDeleteTreeW(_In_ HKEY, _In_opt_ LPCWSTR);

/* GLOBALS *******************************************************************/

static BOOL bBootAccepted = FALSE;


/* FUNCTIONS *****************************************************************/

static
DWORD
ScmGetControlSetValues(
    PDWORD pdwCurrentControlSet,
    PDWORD pdwDefaultControlSet,
    PDWORD pdwFailedControlSet,
    PDWORD pdwLastKnownGoodControlSet)
{
    HKEY hSelectKey;
    DWORD dwType;
    DWORD dwSize;
    DWORD dwError;

    DPRINT("ScmGetControlSetValues() called\n");

    dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                            L"System\\Select",
                            0,
                            KEY_READ,
                            &hSelectKey);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    dwSize = sizeof(DWORD);
    dwError = RegQueryValueExW(hSelectKey,
                               L"Current",
                               0,
                               &dwType,
                               (LPBYTE)pdwCurrentControlSet,
                               &dwSize);
    if (dwError != ERROR_SUCCESS)
    {
        *pdwCurrentControlSet = 0;
    }

    dwSize = sizeof(DWORD);
    dwError = RegQueryValueExW(hSelectKey,
                               L"Default",
                               0,
                               &dwType,
                               (LPBYTE)pdwDefaultControlSet,
                               &dwSize);
    if (dwError != ERROR_SUCCESS)
    {
        *pdwDefaultControlSet = 0;
    }

    dwSize = sizeof(DWORD);
    dwError = RegQueryValueExW(hSelectKey,
                               L"Failed",
                               0,
                               &dwType,
                               (LPBYTE)pdwFailedControlSet,
                               &dwSize);
    if (dwError != ERROR_SUCCESS)
    {
        *pdwFailedControlSet = 0;
    }

    dwSize = sizeof(DWORD);
    dwError = RegQueryValueExW(hSelectKey,
                               L"LastKnownGood",
                               0,
                               &dwType,
                               (LPBYTE)pdwLastKnownGoodControlSet,
                               &dwSize);
    if (dwError != ERROR_SUCCESS)
    {
        *pdwLastKnownGoodControlSet = 0;
    }

    RegCloseKey(hSelectKey);

    DPRINT("ControlSets:\n");
    DPRINT("Current: %lu\n", *pdwCurrentControlSet);
    DPRINT("Default: %lu\n", *pdwDefaultControlSet);
    DPRINT("Failed: %lu\n", *pdwFailedControlSet);
    DPRINT("LastKnownGood: %lu\n", *pdwLastKnownGoodControlSet);

    return dwError;
}


static
DWORD
ScmSetSelectValue(
    PCWSTR pszValueName,
    DWORD dwControlSet)
{
    HKEY hSelectKey;
    DWORD dwError;

    dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                            L"System\\Select",
                            0,
                            KEY_WRITE,
                            &hSelectKey);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    dwError = RegSetValueExW(hSelectKey,
                             pszValueName,
                             0,
                             REG_DWORD,
                             (LPBYTE)&dwControlSet,
                             sizeof(dwControlSet));

    RegFlushKey(hSelectKey);
    RegCloseKey(hSelectKey);

    return dwError;
}


static
DWORD
ScmGetSetupInProgress(VOID)
{
    DWORD dwError;
    HKEY hKey;
    DWORD dwType;
    DWORD dwSize;
    DWORD dwSetupInProgress = (DWORD)-1;

    DPRINT("ScmGetSetupInProgress()\n");

    /* Open key */
    dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                            L"SYSTEM\\Setup",
                            0,
                            KEY_QUERY_VALUE,
                            &hKey);
    if (dwError == ERROR_SUCCESS)
    {
        /* Read key */
        dwSize = sizeof(DWORD);
        RegQueryValueExW(hKey,
                         L"SystemSetupInProgress",
                         NULL,
                         &dwType,
                         (LPBYTE)&dwSetupInProgress,
                         &dwSize);
        RegCloseKey(hKey);
    }

    DPRINT("SetupInProgress: %lu\n", dwSetupInProgress);
    return dwSetupInProgress;
}


/*
 * Keys that only describe the running system (started devices, for example)
 * are volatile and must not get into a saved control set: a copy of them that
 * survives a restart makes the kernel find every root device a second time.
 */
static
VOID
ScmGetKeyFlags(
    HKEY hKey,
    PBOOL pbVolatile,
    PBOOL pbLink)
{
    ULONG Flags[3] = {0};
    ULONG Length;
    NTSTATUS Status;

    Status = NtQueryKey(hKey, KeyFlagsInformation, Flags, sizeof(Flags), &Length);
    *pbVolatile = NT_SUCCESS(Status) && (Flags[1] & 0x0001);
    *pbLink = NT_SUCCESS(Status) && (Flags[1] & 0x0002);
}


static
DWORD
ScmCopyKey(
    HKEY hSourceKey,
    HKEY hDestinationKey)
{
    DWORD dwSubKeys, dwMaxSubKey, dwValues, dwMaxName, dwMaxData;
    DWORD dwIndex, dwNameSize, dwDataSize, dwType, dwSize;
    PWSTR pszName;
    PBYTE pData = NULL;
    HKEY hSourceSubKey, hDestinationSubKey;
    BOOL bVolatile, bLink;
    DWORD dwError;

    dwError = RegQueryInfoKeyW(hSourceKey, NULL, NULL, NULL,
                               &dwSubKeys, &dwMaxSubKey, NULL,
                               &dwValues, &dwMaxName, &dwMaxData, NULL, NULL);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    dwSize = max(dwMaxSubKey, dwMaxName) + 1;
    pszName = HeapAlloc(GetProcessHeap(), 0, dwSize * sizeof(WCHAR));
    pData = HeapAlloc(GetProcessHeap(), 0, dwMaxData + sizeof(WCHAR));
    if (pszName == NULL || pData == NULL)
    {
        dwError = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }

    for (dwIndex = 0; dwIndex < dwValues; dwIndex++)
    {
        dwNameSize = dwSize;
        dwDataSize = dwMaxData;
        dwError = RegEnumValueW(hSourceKey, dwIndex, pszName, &dwNameSize,
                                NULL, &dwType, pData, &dwDataSize);
        if (dwError == ERROR_NO_MORE_ITEMS)
            break;
        if (dwError != ERROR_SUCCESS)
            goto done;

        dwError = RegSetValueExW(hDestinationKey, pszName, 0, dwType, pData, dwDataSize);
        if (dwError != ERROR_SUCCESS)
            goto done;
    }

    for (dwIndex = 0; dwIndex < dwSubKeys; dwIndex++)
    {
        dwNameSize = dwSize;
        dwError = RegEnumKeyExW(hSourceKey, dwIndex, pszName, &dwNameSize,
                                NULL, NULL, NULL, NULL);
        if (dwError == ERROR_NO_MORE_ITEMS)
            break;
        if (dwError != ERROR_SUCCESS)
            goto done;

        dwError = RegOpenKeyExW(hSourceKey, pszName, REG_OPTION_OPEN_LINK,
                                KEY_READ, &hSourceSubKey);
        if (dwError == ERROR_FILE_NOT_FOUND)
            continue; /* It went away in the meantime */
        if (dwError != ERROR_SUCCESS)
            goto done;

        ScmGetKeyFlags(hSourceSubKey, &bVolatile, &bLink);
        if (!bVolatile)
        {
            dwError = RegCreateKeyExW(hDestinationKey, pszName, 0, NULL,
                                      bLink ? REG_OPTION_CREATE_LINK : REG_OPTION_NON_VOLATILE,
                                      KEY_READ | KEY_WRITE | (bLink ? KEY_CREATE_LINK : 0),
                                      NULL, &hDestinationSubKey, NULL);
            if (dwError == ERROR_SUCCESS)
            {
                dwError = ScmCopyKey(hSourceSubKey, hDestinationSubKey);
                RegCloseKey(hDestinationSubKey);
            }
        }

        RegCloseKey(hSourceSubKey);
        if (dwError != ERROR_SUCCESS)
            goto done;
    }

    dwError = ERROR_SUCCESS;

done:
    if (pszName != NULL)
        HeapFree(GetProcessHeap(), 0, pszName);
    if (pData != NULL)
        HeapFree(GetProcessHeap(), 0, pData);

    return dwError;
}


static
DWORD
ScmCopyControlSet(
    DWORD dwSourceControlSet,
    DWORD dwDestinationControlSet)
{
    WCHAR szSourceControlSetName[32];
    WCHAR szDestinationControlSetName[32];
    HKEY hSourceControlSetKey = NULL;
    HKEY hDestinationControlSetKey = NULL;
    DWORD dwDisposition;
    DWORD dwError;

    /* Create the source control set name */
    _swprintf(szSourceControlSetName, L"SYSTEM\\ControlSet%03lu", dwSourceControlSet);
    DPRINT("Source control set: %S\n", szSourceControlSetName);

    /* Create the destination control set name */
    _swprintf(szDestinationControlSetName, L"SYSTEM\\ControlSet%03lu", dwDestinationControlSet);
    DPRINT("Destination control set: %S\n", szDestinationControlSetName);

    /* Open the source control set key */
    dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                            szSourceControlSetName,
                            0,
                            KEY_READ,
                            &hSourceControlSetKey);
    if (dwError != ERROR_SUCCESS)
        goto done;

    /* Create the destination control set key */
    dwError = RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                              szDestinationControlSetName,
                              0,
                              NULL,
                              REG_OPTION_NON_VOLATILE,
                              KEY_WRITE,
                              NULL,
                              &hDestinationControlSetKey,
                              &dwDisposition);
    if (dwError != ERROR_SUCCESS)
        goto done;

    /* Copy the source control set to the destination control set */
    dwError = ScmCopyKey(hSourceControlSetKey,
                         hDestinationControlSetKey);
    if (dwError != ERROR_SUCCESS)
        goto done;

    RegFlushKey(hDestinationControlSetKey);

done:
    if (hDestinationControlSetKey != NULL)
        RegCloseKey(hDestinationControlSetKey);

    if (hSourceControlSetKey != NULL)
        RegCloseKey(hSourceControlSetKey);

    return dwError;
}


static
DWORD
ScmDeleteControlSet(
    DWORD dwControlSet)
{
    WCHAR szControlSetName[32];
    HKEY hControlSetKey = NULL;
    DWORD dwError;

    DPRINT("ScmDeleteControSet(%lu)\n", dwControlSet);

    /* Create the control set name */
    _swprintf(szControlSetName, L"SYSTEM\\ControlSet%03lu", dwControlSet);
    DPRINT("Control set: %S\n", szControlSetName);

    /* Open the system key */
    dwError = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                            szControlSetName,
                            0,
                            DELETE | KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE | KEY_SET_VALUE,
                            &hControlSetKey);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    /* Delete the control set */
    dwError = RegDeleteTreeW(hControlSetKey,
                             NULL);

    /* Open the system key */
    RegCloseKey(hControlSetKey);

    return dwError;
}


static
DWORD
ScmSetLastKnownGoodControlSet(
    DWORD dwControlSet)
{
    return ScmSetSelectValue(L"LastKnownGood", dwControlSet);
}


DWORD
ScmCreateLastKnownGoodControlSet(VOID)
{
    DWORD dwCurrentControlSet, dwDefaultControlSet;
    DWORD dwFailedControlSet, dwLastKnownGoodControlSet;
    DWORD dwNewControlSet;
    DWORD dwError;

    /* Get the control set values */
    dwError = ScmGetControlSetValues(&dwCurrentControlSet,
                                     &dwDefaultControlSet,
                                     &dwFailedControlSet,
                                     &dwLastKnownGoodControlSet);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    /*
     * Did the user start the 'Last Known Good' configuration? Then stay with
     * it from now on, and keep the one that didn't work as 'Failed'.
     */
    if ((ScmGetSetupInProgress() == 0) &&
        (dwCurrentControlSet != dwDefaultControlSet) &&
        (dwCurrentControlSet == dwLastKnownGoodControlSet))
    {
        DPRINT1("Going back to control set %lu, control set %lu failed\n",
                dwCurrentControlSet, dwDefaultControlSet);

        /* Only one failed control set is kept */
        if ((dwFailedControlSet != 0) &&
            (dwFailedControlSet != dwCurrentControlSet) &&
            (dwFailedControlSet != dwDefaultControlSet))
        {
            ScmDeleteControlSet(dwFailedControlSet);
        }

        dwError = ScmSetSelectValue(L"Failed", dwDefaultControlSet);
        if (dwError != ERROR_SUCCESS)
            return dwError;
        dwFailedControlSet = dwDefaultControlSet;

        dwError = ScmSetSelectValue(L"Default", dwCurrentControlSet);
        if (dwError != ERROR_SUCCESS)
            return dwError;
        dwDefaultControlSet = dwCurrentControlSet;
    }

    /* First boot after setup? */
    if ((ScmGetSetupInProgress() == 0) &&
        (dwCurrentControlSet == dwLastKnownGoodControlSet))
    {
        DPRINT("First boot after setup\n");

        /* Search for a new control set number */
        for (dwNewControlSet = 1; dwNewControlSet < 1000; dwNewControlSet++)
        {
            if ((dwNewControlSet != dwCurrentControlSet) &&
                (dwNewControlSet != dwDefaultControlSet) &&
                (dwNewControlSet != dwFailedControlSet) &&
                (dwNewControlSet != dwLastKnownGoodControlSet))
                break;
        }

        /* Fail if we did not find an unused control set!*/
        if (dwNewControlSet >= 1000)
        {
            DPRINT1("Too many control sets\n");
            return ERROR_NO_MORE_ITEMS;
        }

        /* Copy the current control set */
        dwError = ScmCopyControlSet(dwCurrentControlSet,
                                    dwNewControlSet);
        if (dwError != ERROR_SUCCESS)
            return dwError;

        /* Set the new 'LastKnownGood' control set */
        dwError = ScmSetLastKnownGoodControlSet(dwNewControlSet);
        if (dwError == ERROR_SUCCESS)
        {
            /*
             * Accept the boot here in order to prevent the creation of
             * another control set when a user is going to get logged on
             */
            bBootAccepted = TRUE;
        }
    }

    return dwError;
}


DWORD
ScmAcceptBoot(VOID)
{
    DWORD dwCurrentControlSet, dwDefaultControlSet;
    DWORD dwFailedControlSet, dwLastKnownGoodControlSet;
    DWORD dwNewControlSet;
    DWORD dwError;

    DPRINT("ScmAcceptBoot()\n");

    if (bBootAccepted)
    {
        DPRINT1("Boot has already been accepted\n");
        return ERROR_BOOT_ALREADY_ACCEPTED;
    }

    /* Get the control set values */
    dwError = ScmGetControlSetValues(&dwCurrentControlSet,
                                     &dwDefaultControlSet,
                                     &dwFailedControlSet,
                                     &dwLastKnownGoodControlSet);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    /* Search for a new control set number */
    for (dwNewControlSet = 1; dwNewControlSet < 1000; dwNewControlSet++)
    {
        if ((dwNewControlSet != dwCurrentControlSet) &&
            (dwNewControlSet != dwDefaultControlSet) &&
            (dwNewControlSet != dwFailedControlSet) &&
            (dwNewControlSet != dwLastKnownGoodControlSet))
            break;
    }

    /* Fail if we did not find an unused control set!*/
    if (dwNewControlSet >= 1000)
    {
        DPRINT1("Too many control sets\n");
        return ERROR_NO_MORE_ITEMS;
    }

    /* Copy the current control set */
    dwError = ScmCopyControlSet(dwCurrentControlSet,
                                dwNewControlSet);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    /* Delete the current last known good contol set, if it is not used anywhere else */
    if ((dwLastKnownGoodControlSet != dwCurrentControlSet) &&
        (dwLastKnownGoodControlSet != dwDefaultControlSet) &&
        (dwLastKnownGoodControlSet != dwFailedControlSet))
    {
        ScmDeleteControlSet(dwLastKnownGoodControlSet);
    }

    /* Set the new 'LastKnownGood' control set */
    dwError = ScmSetLastKnownGoodControlSet(dwNewControlSet);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    bBootAccepted = TRUE;

    return ERROR_SUCCESS;
}


DWORD
ScmRunLastKnownGood(VOID)
{
    DPRINT("ScmRunLastKnownGood()\n");

    if (bBootAccepted)
    {
        DPRINT1("Boot has already been accepted\n");
        return ERROR_BOOT_ALREADY_ACCEPTED;
    }

    /* FIXME */

    return ERROR_SUCCESS;
}

/* EOF */
