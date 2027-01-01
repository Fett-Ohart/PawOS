/*
 * PROJECT:     PawOS system libraries
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NotifyServiceStatusChange: tells a thread when a service starts or stops
 *
 * Every watched handle has one watcher, which looks at the service twice a
 * second in a thread of its own and queues the callback to the thread that
 * asked. A request is answered once. The first answer for a handle may be the
 * state the service is in already, later ones need a change. Closing the
 * service's handle ends the watching, without a callback.
 */

#include <advapi32.h>
#include "winsvc.h"

WINE_DEFAULT_DEBUG_CHANNEL(advapi);

#define WATCH_INTERVAL 500

typedef struct _SERVICE_WATCHER
{
    LIST_ENTRY Entry;
    SC_HANDLE hService;
    HANDLE hWake;               /* New request, or the handle was closed */
    HANDLE hCaller;             /* The thread that asked, NULL if nobody waits */
    PSERVICE_NOTIFY_2W pNotify;
    DWORD dwMask;
    DWORD dwLastState;          /* What the last callback said */
    BOOL bClosed;
} SERVICE_WATCHER, *PSERVICE_WATCHER;

static LIST_ENTRY WatcherList = { &WatcherList, &WatcherList };
static RTL_SRWLOCK WatcherLock = RTL_SRWLOCK_INIT;

static VOID CALLBACK
NotifyApc(ULONG_PTR Parameter)
{
    PSERVICE_NOTIFY_2W pNotify = (PSERVICE_NOTIFY_2W)Parameter;
    pNotify->pfnNotifyCallback(pNotify);
}

static DWORD WINAPI
WatcherThread(LPVOID Parameter)
{
    PSERVICE_WATCHER pWatcher = Parameter;
    SERVICE_STATUS_PROCESS Status;
    DWORD dwNeeded, dwError, dwBit;
    BOOL bWaiting;

    for (;;)
    {
        RtlAcquireSRWLockShared(&WatcherLock);
        bWaiting = pWatcher->hCaller != NULL;
        RtlReleaseSRWLockShared(&WatcherLock);

        dwError = ERROR_SUCCESS;
        if (bWaiting && !QueryServiceStatusEx(pWatcher->hService, SC_STATUS_PROCESS_INFO,
                                              (LPBYTE)&Status, sizeof(Status), &dwNeeded))
        {
            dwError = GetLastError();
        }

        RtlAcquireSRWLockExclusive(&WatcherLock);
        if (pWatcher->bClosed)
        {
            RtlReleaseSRWLockExclusive(&WatcherLock);
            break;
        }

        if (bWaiting && pWatcher->hCaller)
        {
            PSERVICE_NOTIFY_2W pNotify = pWatcher->pNotify;

            dwBit = 0;
            if (dwError == ERROR_SUCCESS && Status.dwCurrentState != pWatcher->dwLastState)
                dwBit = (1 << (Status.dwCurrentState - 1)) & pWatcher->dwMask;

            if (dwError != ERROR_SUCCESS || dwBit)
            {
                pNotify->dwNotificationStatus = dwError;
                if (dwBit)
                {
                    pNotify->ServiceStatus = Status;
                    pWatcher->dwLastState = Status.dwCurrentState;
                }
                if (pNotify->dwVersion >= SERVICE_NOTIFY_STATUS_CHANGE_2)
                {
                    pNotify->dwNotificationTriggered = dwBit;
                    pNotify->pszServiceNames = NULL;
                }
                QueueUserAPC(NotifyApc, pWatcher->hCaller, (ULONG_PTR)pNotify);
                CloseHandle(pWatcher->hCaller);
                pWatcher->hCaller = NULL;
            }
            else if (dwError == ERROR_SUCCESS && !((1 << (Status.dwCurrentState - 1)) & pWatcher->dwMask))
            {
                /* It left the state told last, so coming back to that is news */
                pWatcher->dwLastState = 0;
            }
        }
        bWaiting = pWatcher->hCaller != NULL;
        RtlReleaseSRWLockExclusive(&WatcherLock);

        WaitForSingleObject(pWatcher->hWake, bWaiting ? WATCH_INTERVAL : INFINITE);
    }

    /* CloseServiceHandle took it off the list */
    if (pWatcher->hCaller)
        CloseHandle(pWatcher->hCaller);
    CloseHandle(pWatcher->hWake);
    HeapFree(GetProcessHeap(), 0, pWatcher);
    return 0;
}

/* Called by CloseServiceHandle */
VOID
ScmpStopWatching(SC_HANDLE hService)
{
    PLIST_ENTRY Entry;

    /* Most programs never watch a service */
    if (IsListEmpty(&WatcherList))
        return;

    RtlAcquireSRWLockExclusive(&WatcherLock);
    for (Entry = WatcherList.Flink; Entry != &WatcherList; Entry = Entry->Flink)
    {
        PSERVICE_WATCHER pWatcher = CONTAINING_RECORD(Entry, SERVICE_WATCHER, Entry);
        if (pWatcher->hService == hService)
        {
            RemoveEntryList(&pWatcher->Entry);
            pWatcher->bClosed = TRUE;
            SetEvent(pWatcher->hWake);
            break;
        }
    }
    RtlReleaseSRWLockExclusive(&WatcherLock);
}

/**********************************************************************
 *  NotifyServiceStatusChangeW
 *
 * @implemented
 */
DWORD WINAPI
NotifyServiceStatusChangeW(SC_HANDLE hService,
                           DWORD dwNotifyMask,
                           PSERVICE_NOTIFYW pNotifyBuffer)
{
    SERVICE_STATUS_PROCESS Status;
    PSERVICE_WATCHER pWatcher = NULL;
    PLIST_ENTRY Entry;
    HANDLE hCaller, hThread;
    DWORD dwNeeded, dwError = ERROR_SUCCESS;

    TRACE("NotifyServiceStatusChangeW(%p 0x%lx %p)\n", hService, dwNotifyMask, pNotifyBuffer);

    if (!hService)
        return ERROR_INVALID_HANDLE;
    if (!dwNotifyMask || !pNotifyBuffer || !pNotifyBuffer->pfnNotifyCallback ||
        pNotifyBuffer->dwVersion < SERVICE_NOTIFY_STATUS_CHANGE_1 ||
        pNotifyBuffer->dwVersion > SERVICE_NOTIFY_STATUS_CHANGE_2)
    {
        return ERROR_INVALID_PARAMETER;
    }

    if (dwNotifyMask & (SERVICE_NOTIFY_CREATED | SERVICE_NOTIFY_DELETED))
    {
        FIXME("no news about new and deleted services yet\n");
        return ERROR_CALL_NOT_IMPLEMENTED;
    }

    /* The handle has to be one of a service, and good for asking */
    if (!QueryServiceStatusEx(hService, SC_STATUS_PROCESS_INFO, (LPBYTE)&Status, sizeof(Status), &dwNeeded))
        return GetLastError();

    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &hCaller,
                         THREAD_SET_CONTEXT, FALSE, 0))
    {
        return GetLastError();
    }

    RtlAcquireSRWLockExclusive(&WatcherLock);
    for (Entry = WatcherList.Flink; Entry != &WatcherList; Entry = Entry->Flink)
    {
        pWatcher = CONTAINING_RECORD(Entry, SERVICE_WATCHER, Entry);
        if (pWatcher->hService == hService)
            break;
        pWatcher = NULL;
    }

    if (pWatcher && pWatcher->hCaller)
    {
        dwError = ERROR_ALREADY_REGISTERED;
    }
    else if (pWatcher)
    {
        pWatcher->pNotify = pNotifyBuffer;
        pWatcher->dwMask = dwNotifyMask;
        pWatcher->hCaller = hCaller;
        SetEvent(pWatcher->hWake);
    }
    else
    {
        pWatcher = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pWatcher));
        if (!pWatcher)
        {
            dwError = ERROR_NOT_ENOUGH_MEMORY;
        }
        else
        {
            pWatcher->hService = hService;
            pWatcher->pNotify = pNotifyBuffer;
            pWatcher->dwMask = dwNotifyMask;
            pWatcher->hWake = CreateEventW(NULL, FALSE, FALSE, NULL);
            hThread = NULL;
            if (pWatcher->hWake)
            {
                pWatcher->hCaller = hCaller;
                hThread = CreateThread(NULL, 0, WatcherThread, pWatcher, 0, NULL);
            }
            if (hThread)
            {
                CloseHandle(hThread);
                InsertTailList(&WatcherList, &pWatcher->Entry);
            }
            else
            {
                dwError = GetLastError();
                if (pWatcher->hWake)
                    CloseHandle(pWatcher->hWake);
                HeapFree(GetProcessHeap(), 0, pWatcher);
            }
        }
    }
    RtlReleaseSRWLockExclusive(&WatcherLock);

    if (dwError != ERROR_SUCCESS)
        CloseHandle(hCaller);
    return dwError;
}

/* Only the unused list of names differs, see WatcherThread */
DWORD WINAPI
NotifyServiceStatusChangeA(SC_HANDLE hService,
                           DWORD dwNotifyMask,
                           PSERVICE_NOTIFYA pNotifyBuffer)
{
    return NotifyServiceStatusChangeW(hService, dwNotifyMask, (PSERVICE_NOTIFYW)pNotifyBuffer);
}
