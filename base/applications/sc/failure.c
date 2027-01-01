/*
 * PROJECT:     ReactOS Services
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        base/applications/sc/failure.c
 * PURPOSE:     Query/Set the service failure actions
 * COPYRIGHT:   Copyright 2016 Eric Kohl
 */

#include "sc.h"

BOOL QueryFailure(LPCTSTR ServiceName)
{
    SC_HANDLE hManager = NULL;
    SC_HANDLE hService = NULL;
    BOOL bResult = TRUE;
    DWORD cbBytesNeeded = 0;
    LPSERVICE_FAILURE_ACTIONS pServiceFailure = NULL;
    INT i;

#ifdef SCDBG
    _tprintf(_T("service to show failure action - %s\n\n"), ServiceName);
#endif

    hManager = OpenSCManager(NULL,
                             NULL,
                             SC_MANAGER_CONNECT);
    if (hManager == NULL)
    {
        bResult = FALSE;
        goto done;
    }

    hService = OpenService(hManager, ServiceName, SERVICE_QUERY_CONFIG);
    if (hService == NULL)
    {
        bResult = FALSE;
        goto done;
    }

    if (!QueryServiceConfig2(hService,
                             SERVICE_CONFIG_FAILURE_ACTIONS,
                             NULL,
                             0,
                             &cbBytesNeeded))
    {
        if (cbBytesNeeded == 0)
        {
            bResult = FALSE;
            goto done;
        }
    }

    pServiceFailure = HeapAlloc(GetProcessHeap(), 0, cbBytesNeeded);
    if (pServiceFailure == NULL)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        bResult = FALSE;
        goto done;
    }

    if (!QueryServiceConfig2(hService,
                             SERVICE_CONFIG_FAILURE_ACTIONS,
                             (LPBYTE)pServiceFailure,
                             cbBytesNeeded,
                             &cbBytesNeeded))
    {
        bResult = FALSE;
        goto done;
    }

    _tprintf(_T("SERVICE_NAME: %s\n"), ServiceName);
    _tprintf(_T("        RESET_PERIOD       : %lu seconds\n"), pServiceFailure->dwResetPeriod);
    _tprintf(_T("        REBOOT_MESSAGE     : %s\n"), (pServiceFailure->lpRebootMsg) ? pServiceFailure->lpRebootMsg : _T(""));
    _tprintf(_T("        COMMAND_LINE       : %s\n"), (pServiceFailure->lpCommand) ? pServiceFailure->lpCommand : _T(""));
    _tprintf(_T("        FAILURE_ACTIONS    : "));
    for (i = 0; i < pServiceFailure->cActions; i++)
    {
        if (i != 0)
            _tprintf(_T("                             "));
        switch (pServiceFailure->lpsaActions[i].Type)
        {
            case SC_ACTION_NONE:
                continue;

            case SC_ACTION_RESTART:
                _tprintf(_T("RESTART -- Delay = %lu milliseconds.\n"), pServiceFailure->lpsaActions[i].Delay);
                break;

            case SC_ACTION_REBOOT:
                _tprintf(_T("REBOOT -- Delay = %lu milliseconds.\n"), pServiceFailure->lpsaActions[i].Delay);
                break;

            case SC_ACTION_RUN_COMMAND:
                _tprintf(_T("RUN_COMMAND -- Delay = %lu milliseconds.\n"), pServiceFailure->lpsaActions[i].Delay);
                break;

            default:
                _tprintf(_T("\n"));
                break;
        }
    }

done:
    if (bResult == FALSE)
        ReportLastError();

    if (pServiceFailure != NULL)
        HeapFree(GetProcessHeap(), 0, pServiceFailure);

    if (hService)
        CloseServiceHandle(hService);

    if (hManager)
        CloseServiceHandle(hManager);

    return bResult;
}

BOOL
SetFailure(
    LPCTSTR *ServiceArgs,
    INT ArgCount)
{
    SC_HANDLE hManager = NULL;
    SC_HANDLE hService = NULL;
    BOOL bResult = TRUE;
    SERVICE_FAILURE_ACTIONS FailureActions;
    LPCTSTR lpServiceName = NULL;
    BOOLEAN Old = FALSE;

    ZeroMemory(&FailureActions, sizeof(SERVICE_FAILURE_ACTIONS));

    if (!ParseFailureArguments(ServiceArgs, ArgCount, &lpServiceName, &FailureActions))
    {
        SetFailureUsage();
        return FALSE;
    }

    hManager = OpenSCManager(NULL,
                             NULL,
                             SC_MANAGER_CONNECT);
    if (hManager == NULL)
    {
        _tprintf(_T("[SC] OpenSCManager FAILED %lu:\n\n"), GetLastError());
        bResult = FALSE;
        goto done;
    }

    hService = OpenService(hManager,
                           lpServiceName,
                           SERVICE_CHANGE_CONFIG | SERVICE_START);
    if (hService == NULL)
    {
        _tprintf(_T("[SC] OpenService FAILED %lu:\n\n"), GetLastError());
        bResult = FALSE;
        goto done;
    }

    RtlAdjustPrivilege(SE_SHUTDOWN_PRIVILEGE, TRUE, FALSE, &Old);

    if (!ChangeServiceConfig2(hService,
                              SERVICE_CONFIG_FAILURE_ACTIONS,
                              (LPBYTE)&FailureActions))
    {
        _tprintf(_T("[SC] ChangeServiceConfig2 FAILED %lu:\n\n"), GetLastError());
        bResult = FALSE;
        goto done;
    }

    _tprintf(_T("[SC] ChangeServiceConfig2 SUCCESS\n\n"));

done:
    RtlAdjustPrivilege(SE_SHUTDOWN_PRIVILEGE, Old, FALSE, &Old);

    if (bResult == FALSE)
        ReportLastError();

    if (FailureActions.lpsaActions != NULL)
        HeapFree(GetProcessHeap(), 0, FailureActions.lpsaActions);

    if (hService)
        CloseServiceHandle(hService);

    if (hManager)
        CloseServiceHandle(hManager);

    return bResult;
}

/* The settings of a service that are a single number */
static BOOL
SmallConfig(
    LPCTSTR ServiceName,
    DWORD dwInfoLevel,
    BOOL bSet,
    PDWORD pdwValue)
{
    SC_HANDLE hManager, hService = NULL;
    DWORD dwNeeded, dwError;
    BOOL bResult = FALSE;

    hManager = OpenSCManager(NULL, NULL, SC_MANAGER_CONNECT);
    if (hManager == NULL)
    {
        dwError = GetLastError();
        _tprintf(_T("[SC] OpenSCManager FAILED %lu:\n\n"), dwError);
        goto done;
    }

    hService = OpenService(hManager, ServiceName, bSet ? SERVICE_CHANGE_CONFIG : SERVICE_QUERY_CONFIG);
    if (hService == NULL)
    {
        dwError = GetLastError();
        _tprintf(_T("[SC] OpenService FAILED %lu:\n\n"), dwError);
        goto done;
    }

    if (bSet)
        bResult = ChangeServiceConfig2(hService, dwInfoLevel, pdwValue);
    else
        bResult = QueryServiceConfig2(hService, dwInfoLevel, (LPBYTE)pdwValue, sizeof(*pdwValue), &dwNeeded);
    dwError = GetLastError();

    if (!bResult)
        _tprintf(_T("[SC] %s FAILED %lu:\n\n"), bSet ? _T("ChangeServiceConfig2") : _T("QueryServiceConfig2"), dwError);
    else
        _tprintf(_T("[SC] %s SUCCESS\n\n"), bSet ? _T("ChangeServiceConfig2") : _T("QueryServiceConfig2"));

done:
    if (!bResult)
    {
        SetLastError(dwError);
        ReportLastError();
    }
    if (hService)
        CloseServiceHandle(hService);
    if (hManager)
        CloseServiceHandle(hManager);
    SetLastError(bResult ? ERROR_SUCCESS : dwError);
    return bResult;
}

BOOL
FailureFlag(
    LPCTSTR ServiceName,
    LPCTSTR Value)
{
    DWORD dwFlag;

    if (Value != NULL)
    {
        if ((Value[0] != _T('0') && Value[0] != _T('1')) || Value[1] != 0)
        {
            FailureFlagUsage();
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        dwFlag = Value[0] - _T('0');
        return SmallConfig(ServiceName, SERVICE_CONFIG_FAILURE_ACTIONS_FLAG, TRUE, &dwFlag);
    }

    if (!SmallConfig(ServiceName, SERVICE_CONFIG_FAILURE_ACTIONS_FLAG, FALSE, &dwFlag))
        return FALSE;

    _tprintf(_T("SERVICE_NAME: %s\n"), ServiceName);
    _tprintf(_T("        FAILURE_ACTIONS_ON_NONCRASH_FAILURES: %s\n"), dwFlag ? _T("TRUE") : _T("FALSE"));
    return TRUE;
}

BOOL
SidType(
    LPCTSTR ServiceName,
    LPCTSTR Value)
{
    static const struct { DWORD dwType; LPCTSTR Name; } Types[] =
    {
        { SERVICE_SID_TYPE_NONE, _T("NONE") },
        { SERVICE_SID_TYPE_UNRESTRICTED, _T("UNRESTRICTED") },
        { SERVICE_SID_TYPE_RESTRICTED, _T("RESTRICTED") },
    };
    DWORD dwType, i;

    if (Value != NULL)
    {
        for (i = 0; i < ARRAYSIZE(Types); i++)
        {
            if (!lstrcmpi(Value, Types[i].Name))
            {
                dwType = Types[i].dwType;
                return SmallConfig(ServiceName, SERVICE_CONFIG_SERVICE_SID_INFO, TRUE, &dwType);
            }
        }
        SidTypeUsage();
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!SmallConfig(ServiceName, SERVICE_CONFIG_SERVICE_SID_INFO, FALSE, &dwType))
        return FALSE;

    _tprintf(_T("SERVICE_NAME: %s\n"), ServiceName);
    for (i = 0; i < ARRAYSIZE(Types); i++)
    {
        if (dwType == Types[i].dwType)
            _tprintf(_T("        SERVICE_SID_TYPE: %s\n"), Types[i].Name);
    }
    return TRUE;
}
