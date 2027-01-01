/*
 * PROJECT:     PawOS Winlogon
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the power button, the sleep button and the lid do
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * The kernel hears the button, win32k sends LN_POWER. What happens is the
 * choice of the user at the PC, made in Power Options, and nobody but Winlogon
 * knows who that is.
 */

/* INCLUDES *****************************************************************/

#include "winlogon.h"

#include <ndk/setypes.h>
#include <ndk/pofuncs.h>
#include <powrprof.h>
#include <shlobj.h>
#include <undocshell.h>

/* From the moment the PC is sent to sleep until it is awake, nothing else is done */
static BOOL bSleeping;

/* FUNCTIONS ****************************************************************/

static
BOOL
ReadPowerPolicy(
    _In_ PWLSESSION Session,
    _Out_ PGLOBAL_USER_POWER_POLICY Policy)
{
    HKEY hUser = NULL, hKey;
    DWORD Type, Size = sizeof(*Policy);
    LONG rc = ERROR_FILE_NOT_FOUND;

    ZeroMemory(Policy, sizeof(*Policy));

    /* On the live system and before the logon there is no user: then it's the PC's own choice */
    if (Session->UserToken && ImpersonateLoggedOnUser(Session->UserToken))
    {
        if (RegOpenCurrentUser(KEY_READ, &hUser) != ERROR_SUCCESS)
            hUser = NULL;
        RevertToSelf();
    }

    if (RegOpenKeyExW(hUser ? hUser : HKEY_CURRENT_USER,
                      L"Control Panel\\PowerCfg\\GlobalPowerPolicy",
                      0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        rc = RegQueryValueExW(hKey, L"Policies", NULL, &Type, (LPBYTE)Policy, &Size);
        RegCloseKey(hKey);
        if ((rc == ERROR_SUCCESS) && ((Type != REG_BINARY) || (Size != sizeof(*Policy))))
            rc = ERROR_INVALID_DATA;
    }

    if (hUser)
        RegCloseKey(hUser);
    return (rc == ERROR_SUCCESS);
}

static
BOOL
IsOnBattery(VOID)
{
    SYSTEM_POWER_STATUS Status;

    return GetSystemPowerStatus(&Status) && (Status.ACLineStatus == AC_LINE_OFFLINE);
}

VOID
GoToSleep(
    _In_ PWLSESSION Session)
{
    NTSTATUS Status;
    BOOLEAN Old;

    UNREFERENCED_PARAMETER(Session);

    if (bSleeping)
        return;
    bSleeping = TRUE;

    /* This returns at once. LN_POWER_SLEEPING comes next. */
    RtlAdjustPrivilege(SE_SHUTDOWN_PRIVILEGE, TRUE, FALSE, &Old);
    Status = NtInitiatePowerAction(PowerActionSleep, PowerSystemSleeping1, 0, TRUE);
    RtlAdjustPrivilege(SE_SHUTDOWN_PRIVILEGE, Old, FALSE, &Old);

    if (!NT_SUCCESS(Status))
    {
        ERR("WL: The PC can't sleep, Status 0x%08lx\n", Status);
        bSleeping = FALSE;
    }
}

static
VOID
ShutDownPc(
    _In_ PWLSESSION Session)
{
    /* The same way as from the Start menu: programs may ask to save first */
    PostMessageW(Session->SASWindow, WM_LOGONNOTIFY, LN_LOGOFF, EWX_SHUTDOWN | EWX_POWEROFF);
}

/* The Shut Down window belongs to the shell, and that is on another desktop */
static
DWORD
WINAPI
AskThread(
    _In_ LPVOID lpParameter)
{
    PWLSESSION Session = lpParameter;
    HWND hTray = NULL;

    if (SetThreadDesktop(Session->ApplicationDesktop))
        hTray = FindWindowW(L"Shell_TrayWnd", NULL);

    if (!hTray || !PostMessageW(hTray, TWM_DOEXITWINDOWS, 0, 0))
        ShutDownPc(Session);
    return 0;
}

static
VOID
AskWhatToDo(
    _In_ PWLSESSION Session)
{
    HANDLE hThread = NULL;

    /* A locked PC asks nobody. The live system has a desktop, but no user. */
    if ((Session->LogonState == STATE_LOGGED_ON) || !Session->UserToken)
        hThread = CreateThread(NULL, 0, AskThread, Session, 0, NULL);

    if (hThread)
        CloseHandle(hThread);
    else
        ShutDownPc(Session);
}

/*
 * Somebody without a password would only have to click the lock away. Asking
 * the logon is the one sure way to know.
 */
static
BOOL
UserHasPassword(
    _In_ PWLSESSION Session)
{
    HANDLE hToken;

    if (!Session->UserName)
        return FALSE;

    if (LogonUserW(Session->UserName, Session->Domain, L"",
                   LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &hToken))
    {
        CloseHandle(hToken);
        return FALSE;
    }

    /* This one means: right, but not allowed without a password */
    return (GetLastError() != ERROR_ACCOUNT_RESTRICTION);
}

VOID
HandlePower(
    _In_ PWLSESSION Session,
    _In_ LPARAM lParam)
{
    GLOBAL_USER_POWER_POLICY Policy;
    PPOWER_ACTION_POLICY Choice;
    BOOL HavePolicy, OnBattery;

    if (lParam == LN_POWER_AWAKE)
    {
        bSleeping = FALSE;
        return;
    }

    HavePolicy = ReadPowerPolicy(Session, &Policy);

    if (lParam == LN_POWER_SLEEPING)
    {
        bSleeping = TRUE;
        if (HavePolicy && (Policy.GlobalFlags & EnablePasswordLogon) &&
            (Session->LogonState == STATE_LOGGED_ON) && Session->UserToken &&
            UserHasPassword(Session))
        {
            SendMessageW(Session->SASWindow, WM_LOGONNOTIFY, LN_LOCK_WORKSTATION, 0);
        }
        return;
    }

    /* Pressed twice, or the button and the lid together */
    if (bSleeping)
        return;

    OnBattery = IsOnBattery();
    switch (lParam)
    {
        case LN_POWER_BUTTON:
            Choice = OnBattery ? &Policy.PowerButtonDc : &Policy.PowerButtonAc;
            if (!HavePolicy)
                Choice->EventCode = POWER_USER_NOTIFY_SHUTDOWN;
            break;

        case LN_POWER_SLEEP_BUTTON:
            Choice = OnBattery ? &Policy.SleepButtonDc : &Policy.SleepButtonAc;
            if (!HavePolicy)
                Choice->Action = PowerActionSleep;
            break;

        case LN_POWER_LID_CLOSED:
            Choice = OnBattery ? &Policy.LidCloseDc : &Policy.LidCloseAc;
            if (!HavePolicy)
                Choice->Action = PowerActionSleep;
            break;

        default:
            ERR("WL: LN_POWER %Id is unknown\n", lParam);
            return;
    }

    TRACE("WL: LN_POWER %Id: action %d, event 0x%lx\n", lParam, Choice->Action, Choice->EventCode);

    switch (Choice->Action)
    {
        case PowerActionSleep:
        case PowerActionHibernate: /* Doesn't exist yet, this is the closest */
            GoToSleep(Session);
            break;

        case PowerActionShutdown:
        case PowerActionShutdownOff:
            ShutDownPc(Session);
            break;

        case PowerActionNone:
            if (Choice->EventCode == POWER_USER_NOTIFY_BUTTON)
                AskWhatToDo(Session);
            else if (Choice->EventCode == POWER_USER_NOTIFY_SHUTDOWN)
                ShutDownPc(Session);
            break;

        default:
            break;
    }
}

/* EOF */
