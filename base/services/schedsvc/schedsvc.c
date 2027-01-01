/*
 * PROJECT:     PawOS task service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The service itself: start, stop, pause
 * COPYRIGHT:   Copyright 2015 Eric Kohl <eric.kohl@reactos.org>
 *              Copyright 2026 Rune Paw
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(schedsvc);

static WCHAR ServiceName[] = L"Schedule";

static SERVICE_STATUS_HANDLE ServiceStatusHandle;
static SERVICE_STATUS ServiceStatus;

CRITICAL_SECTION g_Lock;
LIST_ENTRY g_Runs;
HANDLE g_Wake;
BOOL g_Paused;
static HANDLE g_Stop;

static VOID
UpdateServiceStatus(DWORD dwState)
{
    ServiceStatus.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
    ServiceStatus.dwCurrentState = dwState;

    if (dwState == SERVICE_PAUSED || dwState == SERVICE_RUNNING)
        ServiceStatus.dwControlsAccepted = SERVICE_ACCEPT_STOP |
                                           SERVICE_ACCEPT_SHUTDOWN |
                                           SERVICE_ACCEPT_PAUSE_CONTINUE;
    else
        ServiceStatus.dwControlsAccepted = 0;

    ServiceStatus.dwWin32ExitCode = 0;
    ServiceStatus.dwServiceSpecificExitCode = 0;
    ServiceStatus.dwCheckPoint = 0;

    if (dwState == SERVICE_START_PENDING || dwState == SERVICE_STOP_PENDING)
        ServiceStatus.dwWaitHint = 10000;
    else
        ServiceStatus.dwWaitHint = 0;

    SetServiceStatus(ServiceStatusHandle, &ServiceStatus);
}

static DWORD WINAPI
ServiceControlHandler(DWORD dwControl, DWORD dwEventType, LPVOID lpEventData, LPVOID lpContext)
{
    TRACE("Control %lu\n", dwControl);

    switch (dwControl)
    {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            UpdateServiceStatus(SERVICE_STOP_PENDING);
            SetEvent(g_Stop);
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_PAUSE:
        case SERVICE_CONTROL_CONTINUE:
            g_Paused = dwControl == SERVICE_CONTROL_PAUSE;
            UpdateServiceStatus(g_Paused ? SERVICE_PAUSED : SERVICE_RUNNING);
            SetEvent(g_Wake);
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_INTERROGATE:
            SetServiceStatus(ServiceStatusHandle, &ServiceStatus);
            return ERROR_SUCCESS;

        /* Winlogon says that somebody logged on, through wlnotify.dll */
        case 128:
            NoteLogon();
            return ERROR_SUCCESS;

        case 129:
            return ERROR_SUCCESS;

        default:
            return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

VOID WINAPI
SchedServiceMain(DWORD argc, LPTSTR *argv)
{
    HANDLE Handles[2], hThread;
    DWORD Sleep;
    BOOL First;
    HRESULT hr;

    UNREFERENCED_PARAMETER(argc);
    UNREFERENCED_PARAMETER(argv);

    InitializeCriticalSection(&g_Lock);
    InitializeListHead(&g_Tasks);
    InitializeListHead(&g_Runs);
    g_Paused = FALSE;
    g_Stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_Wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!g_Stop || !g_Wake)
        return;

    ServiceStatusHandle = RegisterServiceCtrlHandlerExW(ServiceName, ServiceControlHandler, NULL);
    if (!ServiceStatusHandle)
    {
        ERR("RegisterServiceCtrlHandlerExW() failed! (Error %lu)\n", GetLastError());
        return;
    }
    UpdateServiceStatus(SERVICE_START_PENDING);

    EnterCriticalSection(&g_Lock);
    First = IsFirstStartSinceBoot();
    hr = LoadTasks();
    if (SUCCEEDED(hr))
    {
        CheckLogons(!First);
        if (First)
            FireAll(TaskWhenBoot, NULL, 0);
    }
    LeaveCriticalSection(&g_Lock);
    hThread = SUCCEEDED(hr) ? CreateThread(NULL, 0, RpcThreadRoutine, NULL, 0, NULL) : NULL;
    if (!hThread)
    {
        ERR("Service stopped (0x%lx)\n", hr);
        UpdateServiceStatus(SERVICE_STOPPED);
        return;
    }
    UpdateServiceStatus(SERVICE_RUNNING);

    Handles[0] = g_Stop;
    Handles[1] = g_Wake;
    for (;;)
    {
        EnterCriticalSection(&g_Lock);
        Sleep = RunEngine();
        LeaveCriticalSection(&g_Lock);
        if (WaitForMultipleObjects(2, Handles, FALSE, Sleep) == WAIT_OBJECT_0)
            break;
    }

    /* The programs that tasks started go on, as in Windows */
    RpcServerUnregisterIf(pawtask_v1_0_s_ifspec, NULL, TRUE);
    RpcServerUnregisterIf(atsvc_v1_0_s_ifspec, NULL, TRUE);
    CloseHandle(hThread);
    UpdateServiceStatus(SERVICE_STOPPED);
}

BOOL WINAPI
DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
    if (fdwReason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(hinstDLL);
    return TRUE;
}
