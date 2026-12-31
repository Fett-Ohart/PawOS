/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS system libraries
 * FILE:            lib/advapi32/misc/dllmain.c
 * PURPOSE:         Library main function
 * PROGRAMMER:      ???
 * UPDATE HISTORY:
 *                  Created ???
 */

#include <advapi32.h>

extern BOOL RegInitialize(VOID);
extern BOOL RegCleanup(VOID);
extern VOID UnloadNtMarta(VOID);
extern NTSTATUS KsecOpenDevice(VOID);
extern VOID CloseKsecDdHandle(VOID);
extern VOID CloseWmiDevice(VOID);

BOOL
WINAPI
DllMain(
    HINSTANCE hinstDll,
    DWORD dwReason,
    LPVOID reserved)
{
    switch (dwReason)
    {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(hinstDll);
            RegInitialize();
            /*
             * Browsers and mail programs lock their helper processes down once
             * they run. The device can't be opened after that, so do it now, or
             * RtlGenRandom would fail there. It's no problem if it fails here:
             * the first call tries again.
             */
            KsecOpenDevice();
            break;

        case DLL_PROCESS_DETACH:
            CloseLogonLsaHandle();
            RegCleanup();
            UnloadNtMarta();
            CloseKsecDdHandle();
            CloseWmiDevice();
            break;
    }

    return TRUE;
}

/* EOF */
