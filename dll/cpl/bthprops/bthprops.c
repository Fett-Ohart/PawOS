/*
 * PROJECT:     ReactOS Bluetooth Control Panel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Control Panel entry point of bthprops.cpl
 * COPYRIGHT:   Copyright 2026 The ReactOS Project
 */

#include <stdarg.h>

#define WIN32_NO_STATUS

#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <cpl.h>


#include "resource.h"

static HINSTANCE hApplet = NULL;

VOID ShowBluetoothWindow(HINSTANCE hInstance, HWND hwndParent); /* window.c */

/*********************************************************************
 * CPlApplet (bthprops.cpl.@)
 *
 * Control Panel entry point.
 */
LONG CALLBACK
CPlApplet(
    HWND hwndCpl,
    UINT uMsg,
    LPARAM lParam1,
    LPARAM lParam2)
{
    UNREFERENCED_PARAMETER(lParam1);

    switch (uMsg)
    {
        case CPL_INIT:
            return TRUE;

        case CPL_GETCOUNT:
            /* Also without an adapter: the window says what to do then */
            return 1;

        case CPL_INQUIRE:
        {
            CPLINFO *pCplInfo = (CPLINFO *)lParam2;

            pCplInfo->lData = 0;
            pCplInfo->idIcon = IDI_CPLICON;
            pCplInfo->idName = IDS_CPLNAME;
            pCplInfo->idInfo = IDS_CPLDESCRIPTION;
            return 0;
        }

        case CPL_DBLCLK:
            ShowBluetoothWindow(hApplet, hwndCpl);
            break;

        case CPL_STOP:
        case CPL_EXIT:
            break;
    }

    return FALSE;
}

BOOL WINAPI
DllMain(
    HINSTANCE hinstDLL,
    DWORD dwReason,
    LPVOID lpvReserved)
{
    UNREFERENCED_PARAMETER(lpvReserved);

    switch (dwReason)
    {
        case DLL_PROCESS_ATTACH:
            hApplet = hinstDLL;
            DisableThreadLibraryCalls(hinstDLL);
            break;
    }

    return TRUE;
}
