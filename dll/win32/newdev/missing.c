/*
 * PROJECT:     PawOS New Device Wizard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Looking again for drivers for every device that has none
 * COPYRIGHT:   Copyright 2026-2027 The PawOS Project
 */

#include "newdev_private.h"
#include <cfgmgr32.h>

/* How long devices found just now get to be set up by the Plug and Play service */
#define PENDING_TIMEOUT 60000

static BOOL
HasNoDriver(DEVINST Device)
{
    ULONG Status, Problem;

    return CM_Get_DevNode_Status(&Status, &Problem, Device, 0) == CR_SUCCESS &&
           (Status & DN_HAS_PROBLEM) &&
           (Problem == CM_PROB_NOT_CONFIGURED ||
            Problem == CM_PROB_REINSTALL ||
            Problem == CM_PROB_FAILED_INSTALL);
}

/*
 * Looks for new devices, then installs what PawOS has for each device without a driver,
 * also for those where an earlier search found nothing. Opens no windows.
 */
BOOL WINAPI
PawInstallMissingDrivers(HWND hwndParent, PDWORD Found, PDWORD Missing, PBOOL NeedReboot)
{
    SP_DEVINFO_DATA Device = { sizeof(Device) };
    DWORD Index, Type, Size;
    HDEVINFO Set;
    DEVINST Root;
    WCHAR Ids[2];

    *Found = 0;
    *Missing = 0;
    *NeedReboot = FALSE;

    if (CM_Locate_DevNodeW(&Root, NULL, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS ||
        CM_Reenumerate_DevNode(Root, CM_REENUMERATE_SYNCHRONOUS) != CR_SUCCESS)
    {
        SetLastError(ERROR_GEN_FAILURE);
        return FALSE;
    }
    CMP_WaitNoPendingInstallEvents(PENDING_TIMEOUT);

    Set = SetupDiGetClassDevsW(NULL, NULL, hwndParent, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (Set == INVALID_HANDLE_VALUE)
        return FALSE;

    for (Index = 0; SetupDiEnumDeviceInfo(Set, Index, &Device); Index++)
    {
        BOOL Reboot = FALSE;

        if (!HasNoDriver(Device.DevInst))
            continue;

        /* Without a hardware ID nobody can have a driver for it, so it's not missing one */
        if (!SetupDiGetDeviceRegistryPropertyW(Set, &Device, SPDRP_HARDWAREID, &Type, (PBYTE)Ids, sizeof(Ids), &Size) &&
            GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        {
            continue;
        }

        if (DiInstallDevice(hwndParent, Set, &Device, NULL, 0, &Reboot))
            *NeedReboot |= Reboot;
        if (HasNoDriver(Device.DevInst))
            ++*Missing;
        else
            ++*Found;
    }

    SetupDiDestroyDeviceInfoList(Set);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}
