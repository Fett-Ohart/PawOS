/*
 * PROJECT:     PawOS Winlogon
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Screens join or leave the desktop when somebody plugs them in or pulls them out
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * The graphics driver tells videoprt, videoprt tells win32k, and win32k sends
 * LN_MONITORS_CHANGED. The rest happens in the name of the user, because the
 * wallpaper and the size of the letters are theirs.
 */

/* INCLUDES *****************************************************************/

#include "winlogon.h"

/* A plug touches more than once on its way in, and a monitor needs a moment to wake up */
#define SETTLE_MSEC 700

static LONG lChanges;

/* FUNCTIONS ****************************************************************/

static
DWORD
WINAPI
MonitorsThread(
    _In_ LPVOID lpParameter)
{
    PWLSESSION Session = lpParameter;
    HANDLE hToken;
    LONG lSeen;

    /* The programs that want to know are on this desktop */
    if (!SetThreadDesktop(Session->ApplicationDesktop))
        WARN("WL: SetThreadDesktop() failed with error %lu\n", GetLastError());

    do
    {
        do
        {
            lSeen = lChanges;
            Sleep(SETTLE_MSEC);
        } while (lSeen != lChanges);

        /* On the live system and before the logon there is no user */
        hToken = Session->UserToken;
        if (hToken && !ImpersonateLoggedOnUser(hToken))
        {
            ERR("WL: ImpersonateLoggedOnUser() failed with error %lu\n", GetLastError());
            hToken = NULL;
        }

        if (ChangeDisplaySettingsExW(NULL, NULL, NULL, CDS_MONITORS_CHANGED, NULL) != DISP_CHANGE_SUCCESSFUL)
            ERR("WL: The screens could not be arranged again\n");

        if (hToken)
            RevertToSelf();

        /* Did something change in the meantime? */
    } while (InterlockedExchangeAdd(&lChanges, -lSeen) != lSeen);

    return 0;
}

VOID
HandleMonitorsChanged(
    _In_ PWLSESSION Session)
{
    HANDLE hThread;

    /* One thread at a time */
    if (InterlockedIncrement(&lChanges) != 1)
        return;

    hThread = CreateThread(NULL, 0, MonitorsThread, Session, 0, NULL);
    if (!hThread)
    {
        ERR("WL: CreateThread() failed with error %lu\n", GetLastError());
        InterlockedExchange(&lChanges, 0);
        return;
    }
    CloseHandle(hThread);
}

/* EOF */
