/*
 * PROJECT:     PawOS network files service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Start and end
 */
#include "smb2d.h"
#include <reactos/pawshares.h>
#include "netfind.h"

static SERVICE_STATUS Status;
static SERVICE_STATUS_HANDLE Handle;
static HANDLE StopEvent;

static VOID
SetState(DWORD state)
{
    Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    Status.dwCurrentState = state;
    Status.dwControlsAccepted = state == SERVICE_RUNNING
        ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    Status.dwWaitHint = state == SERVICE_RUNNING ? 0 : 5000;
    SetServiceStatus(Handle, &Status);
}

static DWORD WINAPI
Control(DWORD control, DWORD type, LPVOID data, LPVOID context)
{
    UNREFERENCED_PARAMETER(type);
    UNREFERENCED_PARAMETER(data);
    UNREFERENCED_PARAMETER(context);
    switch (control) {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            SetState(SERVICE_STOP_PENDING);
            SetEvent(StopEvent);
            return NO_ERROR;
        case SERVICE_CONTROL_INTERROGATE:
            return NO_ERROR;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

static VOID WINAPI
ServiceMain(DWORD argc, LPWSTR *argv)
{
    static const smbfs_host host = { LoginsGet, net_find_server };
    WSADATA wsa;

    UNREFERENCED_PARAMETER(argc);
    UNREFERENCED_PARAMETER(argv);
    StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    Handle = RegisterServiceCtrlHandlerExW(PAWSHARES_SERVICE, Control, NULL);
    if (!Handle)
        return;
    SetState(SERVICE_START_PENDING);
    /* Programs save their files while the PC shuts down, on network drives
     * too. So this one stops after all of them. */
    SetProcessShutdownParameters(0x90, SHUTDOWN_NORETRY);
    WSAStartup(MAKEWORD(2, 2), &wsa);
    LoginsInit();
    net_init();
    smbfs_init(&host);
    if (!WorkStart()) {
        Status.dwWin32ExitCode = GetLastError();
        SetState(SERVICE_STOPPED);
        return;
    }
    PipeStart();
    SetState(SERVICE_RUNNING);

    WaitForSingleObject(StopEvent, INFINITE);
    smbfs_stop();
    PipeStop();
    WorkStop();
    SetState(SERVICE_STOPPED);
}

int
wmain(void)
{
    static const SERVICE_TABLE_ENTRYW table[] = {
        { (LPWSTR)PAWSHARES_SERVICE, ServiceMain },
        { NULL, NULL }
    };

    return !StartServiceCtrlDispatcherW(table);
}
