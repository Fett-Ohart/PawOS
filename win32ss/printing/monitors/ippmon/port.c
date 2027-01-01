/*
 * PROJECT:     PawOS IPP Port Monitor
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The side of the monitor that the spooler sees
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * Every printer on the network gets a port. A document is collected in a file
 * and sent when it's complete, because printers want to know its size, and
 * because it may have to be changed a little for them.
 */

#include "precomp.h"

HINSTANCE hinstIppmon;
CRITICAL_SECTION PortLock;
LIST_ENTRY PortList;

static HKEY hPortsKey;

/** An open port, for one document at a time. */
typedef struct _OPEN_PORT
{
    WCHAR wszName[64];
    HANDLE hFile;
    HANDLE hPrinter;
    DWORD dwJobId;
    WCHAR wszDocument[256];
} OPEN_PORT, *POPEN_PORT;

/* LIST OF PORTS *************************************************************/

/** Expects the lock to be held. */
PIPPMON_PORT
FindIppPort(PCWSTR pwszName)
{
    PIPPMON_PORT pPort;
    PLIST_ENTRY pEntry;

    for (pEntry = PortList.Flink; pEntry != &PortList; pEntry = pEntry->Flink)
    {
        pPort = CONTAINING_RECORD(pEntry, IPPMON_PORT, Entry);
        if (!_wcsicmp(pPort->wszName, pwszName))
            return pPort;
    }
    return NULL;
}

/** Remembers a port, or where it has moved to. */
BOOL
SavePort(PCWSTR pwszName, PCWSTR pwszUuid, const ENDPOINT *pEndpoint)
{
    DWORD dwPort = pEndpoint->wPort, dwTls = pEndpoint->bTls;
    HKEY hKey;
    PIPPMON_PORT pPort;

    EnterCriticalSection(&PortLock);
    pPort = FindIppPort(pwszName);
    if (!pPort)
    {
        pPort = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pPort));
        if (!pPort)
        {
            LeaveCriticalSection(&PortLock);
            return FALSE;
        }
        StringCchCopyW(pPort->wszName, _countof(pPort->wszName), pwszName);
        InsertTailList(&PortList, &pPort->Entry);
    }
    StringCchCopyW(pPort->wszUuid, _countof(pPort->wszUuid), pwszUuid);
    pPort->Endpoint = *pEndpoint;
    pPort->bChecked = TRUE;
    LeaveCriticalSection(&PortLock);

    if (RegCreateKeyExW(hPortsKey, pwszName, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(hKey, L"UUID", 0, REG_SZ, (PBYTE)pwszUuid, (wcslen(pwszUuid) + 1) * sizeof(WCHAR));
        RegSetValueExW(hKey, L"Host", 0, REG_SZ, (PBYTE)pEndpoint->wszHost, (wcslen(pEndpoint->wszHost) + 1) * sizeof(WCHAR));
        RegSetValueExW(hKey, L"Path", 0, REG_SZ, (PBYTE)pEndpoint->wszPath, (wcslen(pEndpoint->wszPath) + 1) * sizeof(WCHAR));
        RegSetValueExW(hKey, L"Driver", 0, REG_SZ, (PBYTE)pEndpoint->wszDriver, (wcslen(pEndpoint->wszDriver) + 1) * sizeof(WCHAR));
        RegSetValueExW(hKey, L"ID", 0, REG_SZ, (PBYTE)pEndpoint->wszId, (wcslen(pEndpoint->wszId) + 1) * sizeof(WCHAR));
        RegSetValueExW(hKey, L"Port", 0, REG_DWORD, (PBYTE)&dwPort, sizeof(dwPort));
        RegSetValueExW(hKey, L"Secure", 0, REG_DWORD, (PBYTE)&dwTls, sizeof(dwTls));
        RegCloseKey(hKey);
    }
    return TRUE;
}

static VOID
ReadString(HKEY hKey, PCWSTR pwszValue, PWSTR pwszOut, DWORD cch)
{
    DWORD cb = (cch - 1) * sizeof(WCHAR), dwType;

    ZeroMemory(pwszOut, cch * sizeof(WCHAR));
    if (RegQueryValueExW(hKey, pwszValue, NULL, &dwType, (PBYTE)pwszOut, &cb) != ERROR_SUCCESS || dwType != REG_SZ)
        pwszOut[0] = 0;
}

static DWORD
ReadDword(HKEY hKey, PCWSTR pwszValue)
{
    DWORD cb = sizeof(DWORD), dw = 0;

    RegQueryValueExW(hKey, pwszValue, NULL, NULL, (PBYTE)&dw, &cb);
    return dw;
}

static VOID
LoadPorts(VOID)
{
    DWORD cch, i;
    HKEY hKey;
    PIPPMON_PORT pPort;
    WCHAR wszName[64];

    for (i = 0; ; i++)
    {
        cch = _countof(wszName);
        if (RegEnumKeyExW(hPortsKey, i, wszName, &cch, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (RegOpenKeyExW(hPortsKey, wszName, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
            continue;

        pPort = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pPort));
        if (pPort)
        {
            StringCchCopyW(pPort->wszName, _countof(pPort->wszName), wszName);
            ReadString(hKey, L"UUID", pPort->wszUuid, _countof(pPort->wszUuid));
            ReadString(hKey, L"Host", pPort->Endpoint.wszHost, _countof(pPort->Endpoint.wszHost));
            ReadString(hKey, L"Path", pPort->Endpoint.wszPath, _countof(pPort->Endpoint.wszPath));
            ReadString(hKey, L"Driver", pPort->Endpoint.wszDriver, _countof(pPort->Endpoint.wszDriver));
            ReadString(hKey, L"ID", pPort->Endpoint.wszId, _countof(pPort->Endpoint.wszId));
            pPort->Endpoint.wPort = (WORD)ReadDword(hKey, L"Port");
            pPort->Endpoint.bTls = ReadDword(hKey, L"Secure") != 0;
            InsertTailList(&PortList, &pPort->Entry);
        }
        RegCloseKey(hKey);
    }
}

/* MONITOR FUNCTIONS *********************************************************/

static BOOL WINAPI
IppEnumPorts(HANDLE hMonitor, LPWSTR pName, DWORD Level, LPBYTE pPorts, DWORD cbBuf, LPDWORD pcbNeeded, LPDWORD pcReturned)
{
    static WCHAR wszMonitor[] = MONITOR_NAME;
    static WCHAR wszDescription[] = L"Network printer";
    DWORD cbStruct = (Level == 1) ? sizeof(PORT_INFO_1W) : sizeof(PORT_INFO_2W);
    PBYTE pjStrings;
    PIPPMON_PORT pPort;
    PLIST_ENTRY pEntry;
    PORT_INFO_2W *pInfo2;
    SIZE_T cb;

    *pcbNeeded = 0;
    *pcReturned = 0;
    if (Level != 1 && Level != 2)
    {
        SetLastError(ERROR_INVALID_LEVEL);
        return FALSE;
    }

    EnterCriticalSection(&PortLock);

    for (pEntry = PortList.Flink; pEntry != &PortList; pEntry = pEntry->Flink)
    {
        pPort = CONTAINING_RECORD(pEntry, IPPMON_PORT, Entry);
        *pcbNeeded += cbStruct + (wcslen(pPort->wszName) + 1) * sizeof(WCHAR);
        if (Level == 2)
            *pcbNeeded += sizeof(wszMonitor) + sizeof(wszDescription);
    }
    /* The one after us in the buffer wants its structures aligned */
    *pcbNeeded = (*pcbNeeded + 7) & ~7;

    if (cbBuf < *pcbNeeded || (!pPorts && *pcbNeeded))
    {
        LeaveCriticalSection(&PortLock);
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }

    pjStrings = pPorts + *pcbNeeded;
    for (pEntry = PortList.Flink; pEntry != &PortList; pEntry = pEntry->Flink)
    {
        pPort = CONTAINING_RECORD(pEntry, IPPMON_PORT, Entry);
        cb = (wcslen(pPort->wszName) + 1) * sizeof(WCHAR);
        pjStrings -= cb;
        CopyMemory(pjStrings, pPort->wszName, cb);
        ((PPORT_INFO_1W)pPorts)->pName = (PWSTR)pjStrings;

        if (Level == 2)
        {
            pInfo2 = (PORT_INFO_2W*)pPorts;
            pjStrings -= sizeof(wszMonitor);
            CopyMemory(pjStrings, wszMonitor, sizeof(wszMonitor));
            pInfo2->pMonitorName = (PWSTR)pjStrings;
            pjStrings -= sizeof(wszDescription);
            CopyMemory(pjStrings, wszDescription, sizeof(wszDescription));
            pInfo2->pDescription = (PWSTR)pjStrings;
            pInfo2->fPortType = PORT_TYPE_WRITE | (wcscmp(pPort->Endpoint.wszHost, L"usb") ? PORT_TYPE_NET_ATTACHED : PORT_TYPE_READ);
            pInfo2->Reserved = 0;
        }

        pPorts += cbStruct;
        (*pcReturned)++;
    }

    LeaveCriticalSection(&PortLock);
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

static BOOL WINAPI
IppOpenPort(HANDLE hMonitor, LPWSTR pName, PHANDLE pHandle)
{
    BOOL bKnown;
    POPEN_PORT pOpen;

    EnterCriticalSection(&PortLock);
    bKnown = FindIppPort(pName) != NULL;
    LeaveCriticalSection(&PortLock);

    if (!bKnown)
    {
        SetLastError(ERROR_UNKNOWN_PORT);
        return FALSE;
    }

    pOpen = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*pOpen));
    if (!pOpen)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    StringCchCopyW(pOpen->wszName, _countof(pOpen->wszName), pName);
    pOpen->hFile = INVALID_HANDLE_VALUE;
    *pHandle = pOpen;
    return TRUE;
}

static VOID
FinishDocument(POPEN_PORT pOpen)
{
    if (pOpen->hFile != INVALID_HANDLE_VALUE)
        CloseHandle(pOpen->hFile);
    if (pOpen->hPrinter)
        ClosePrinter(pOpen->hPrinter);
    pOpen->hFile = INVALID_HANDLE_VALUE;
    pOpen->hPrinter = NULL;
}

static BOOL WINAPI
IppStartDocPort(HANDLE hPort, LPWSTR pPrinterName, DWORD JobId, DWORD Level, LPBYTE pDocInfo)
{
    PDOC_INFO_1W pInfo = (PDOC_INFO_1W)pDocInfo;
    POPEN_PORT pOpen = hPort;

    if (pOpen->hFile != INVALID_HANDLE_VALUE)
    {
        SetLastError(ERROR_BUSY);
        return FALSE;
    }

    if (!OpenPrinterW(pPrinterName, &pOpen->hPrinter, NULL))
    {
        pOpen->hPrinter = NULL;
        return FALSE;
    }

    pOpen->hFile = CreateSpoolTemp();
    if (pOpen->hFile == INVALID_HANDLE_VALUE)
    {
        DWORD dwError = GetLastError();
        ERR("No file for the document, error %lu\n", dwError);
        FinishDocument(pOpen);
        SetLastError(dwError);
        return FALSE;
    }

    pOpen->dwJobId = JobId;
    StringCchCopyW(pOpen->wszDocument, _countof(pOpen->wszDocument),
                   (pInfo && pInfo->pDocName && pInfo->pDocName[0]) ? pInfo->pDocName : L"Document");
    return TRUE;
}

static BOOL WINAPI
IppWritePort(HANDLE hPort, LPBYTE pBuffer, DWORD cbBuf, LPDWORD pcbWritten)
{
    return WriteFile(((POPEN_PORT)hPort)->hFile, pBuffer, cbBuf, pcbWritten, NULL);
}

static BOOL WINAPI
IppReadPort(HANDLE hPort, LPBYTE pBuffer, DWORD cbBuffer, LPDWORD pcbRead)
{
    *pcbRead = 0;
    return TRUE;
}

static BOOL WINAPI
IppEndDocPort(HANDLE hPort)
{
    DWORD dwError = ERROR_UNKNOWN_PORT;
    ENDPOINT Endpoint;
    PIPPMON_PORT pPort;
    POPEN_PORT pOpen = hPort;

    if (pOpen->hFile == INVALID_HANDLE_VALUE)
        return TRUE;

    EnterCriticalSection(&PortLock);
    pPort = FindIppPort(pOpen->wszName);
    if (pPort)
        Endpoint = pPort->Endpoint;
    LeaveCriticalSection(&PortLock);

    if (pPort)
    {
        dwError = (GetFileSize(pOpen->hFile, NULL) == 0) ? ERROR_SUCCESS :
                  PrintFile(&Endpoint, pOpen->hFile, pOpen->hPrinter, pOpen->dwJobId, pOpen->wszDocument);
    }

    if (dwError == ERROR_SUCCESS || dwError == ERROR_CANCELLED)
        SetJobW(pOpen->hPrinter, pOpen->dwJobId, 0, NULL, JOB_CONTROL_SENT_TO_PRINTER);

    FinishDocument(pOpen);
    SetLastError(dwError);
    return (dwError == ERROR_SUCCESS);
}

static BOOL WINAPI
IppClosePort(HANDLE hPort)
{
    FinishDocument((POPEN_PORT)hPort);
    HeapFree(GetProcessHeap(), 0, hPort);
    return TRUE;
}

static BOOL WINAPI
IppAddPortEx(HANDLE hMonitor, LPWSTR pName, DWORD Level, LPBYTE lpBuffer, LPWSTR lpMonitorName)
{
    BOOL bKnown;

    /* Our own ports are in the list before the spooler hears of them */
    EnterCriticalSection(&PortLock);
    bKnown = FindIppPort(((PPORT_INFO_1W)lpBuffer)->pName) != NULL;
    LeaveCriticalSection(&PortLock);

    SetLastError(bKnown ? ERROR_SUCCESS : ERROR_NOT_SUPPORTED);
    return bKnown;
}

static BOOL WINAPI
IppXcvOpenPort(HANDLE hMonitor, LPCWSTR pszObject, ACCESS_MASK GrantedAccess, PHANDLE phXcv)
{
    *phXcv = hMonitor;
    return TRUE;
}

/**
 * Two questions of our own:
 * "PawSearch" looks for printers right now, "PawAddPrinter" adds the one at the given address and answers its name.
 */
static DWORD WINAPI
IppXcvDataPort(HANDLE hXcv, LPCWSTR pszDataName, PBYTE pInputData, DWORD cbInputData, PBYTE pOutputData, DWORD cbOutputData, PDWORD pcbOutputNeeded)
{
    DWORD dwError;
    WCHAR wszAddress[256], wszPrinter[256];

    *pcbOutputNeeded = 0;

    if (!wcscmp(pszDataName, L"PawSearch"))
    {
        SetEvent(hSearchNow);
        return ERROR_SUCCESS;
    }

    if (!wcscmp(pszDataName, L"PawAddPrinter"))
    {
        if (!pInputData || cbInputData < sizeof(WCHAR) || cbInputData >= sizeof(wszAddress))
            return ERROR_INVALID_PARAMETER;

        ZeroMemory(wszAddress, sizeof(wszAddress));
        CopyMemory(wszAddress, pInputData, cbInputData);
        *pcbOutputNeeded = sizeof(wszPrinter);
        if (cbOutputData < sizeof(wszPrinter))
            return ERROR_INSUFFICIENT_BUFFER;

        ZeroMemory(wszPrinter, sizeof(wszPrinter));
        dwError = AddByAddress(wszAddress, wszPrinter, _countof(wszPrinter));
        CopyMemory(pOutputData, wszPrinter, sizeof(wszPrinter));
        return dwError;
    }

    return ERROR_INVALID_PARAMETER;
}

static BOOL WINAPI
IppXcvClosePort(HANDLE hXcv)
{
    return TRUE;
}

static VOID WINAPI
IppShutdown(HANDLE hMonitor)
{
}

static MONITOR2 MonitorFunctions =
{
    sizeof(MONITOR2),
    IppEnumPorts,
    IppOpenPort,
    NULL,               /* pfnOpenPortEx, for language monitors */
    IppStartDocPort,
    IppWritePort,
    IppReadPort,
    IppEndDocPort,
    IppClosePort,
    NULL,               /* pfnAddPort */
    IppAddPortEx,
    NULL,               /* pfnConfigurePort */
    NULL,               /* pfnDeletePort */
    NULL,               /* pfnGetPrinterDataFromPort */
    NULL,               /* pfnSetPortTimeOuts */
    IppXcvOpenPort,
    IppXcvDataPort,
    IppXcvClosePort,
    IppShutdown,
};

LPMONITOR2 WINAPI
InitializePrintMonitor2(PMONITORINIT pMonitorInit, PHANDLE phMonitor)
{
    HANDLE hThread;

    /* The spooler hands out its functions for the registry, but we are always on the same PC */
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Print\\Monitors\\" MONITOR_NAME L"\\Ports",
                        0, NULL, 0, KEY_ALL_ACCESS, NULL, &hPortsKey, NULL) != ERROR_SUCCESS)
    {
        return NULL;
    }

    LoadPorts();

    hSearchNow = CreateEventW(NULL, FALSE, FALSE, NULL);
    hThread = CreateThread(NULL, 0, DiscoveryThread, NULL, 0, NULL);
    if (hThread)
        CloseHandle(hThread);
    hThread = CreateThread(NULL, 0, UsbThread, NULL, 0, NULL);
    if (hThread)
        CloseHandle(hThread);

    *phMonitor = (HANDLE)&PortList;
    return &MonitorFunctions;
}

BOOL WINAPI
DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
    if (fdwReason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(hinstDLL);
        hinstIppmon = hinstDLL;
        InitializeCriticalSection(&PortLock);
        InitializeListHead(&PortList);
    }
    return TRUE;
}
