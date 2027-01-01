/*
 * PROJECT:     PawOS IPP Port Monitor
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Printers that show up by themselves
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#include "precomp.h"
#include "../../include/pawdevmode.h"

HANDLE hSearchNow;

/** The printer that uses a port, with PawOS's own driver. FALSE if there is none. */
static BOOL
FindPrinterByPort(PCWSTR pwszPort, PWSTR pwszPrinter, DWORD cchPrinter)
{
    BOOL bFound = FALSE;
    DWORD c = 0, cb = 0, i;
    PPRINTER_INFO_2W pi2;

    EnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 2, NULL, 0, &cb, &c);
    if (!cb)
        return FALSE;

    pi2 = HeapAlloc(GetProcessHeap(), 0, cb + 1024);
    if (!pi2)
        return FALSE;

    if (EnumPrintersW(PRINTER_ENUM_LOCAL, NULL, 2, (PBYTE)pi2, cb + 1024, &cb, &c))
    {
        for (i = 0; i < c && !bFound; i++)
        {
            /* What a maker's driver told about the printer isn't ours to change */
            if (!_wcsicmp(pi2[i].pPortName, pwszPort) && !_wcsicmp(pi2[i].pDriverName, PAWPRINT_DRIVER_NAME))
            {
                StringCchCopyW(pwszPrinter, cchPrinter, pi2[i].pPrinterName);
                bFound = TRUE;
            }
        }
    }

    HeapFree(GetProcessHeap(), 0, pi2);
    return bFound;
}

static VOID
StoreCaps(HANDLE hPrinter, const PRINTER_INFO *pInfo)
{
    SetPrinterDataExW(hPrinter, L"PrinterDriverData", PAWPRINT_CAPS_VALUE, REG_BINARY, (PBYTE)pInfo->pCaps, pInfo->cbCaps);
}

/** A name that Windows programs can cope with. */
static VOID
CleanName(PWSTR pwszName)
{
    PWSTR p;

    for (p = pwszName; *p; p++)
    {
        if (*p == L'\\' || *p == L'/')
            *p = L'-';
        else if (*p == L',' || *p == L'!' || *p < L' ')
            *p = L' ';
    }
    while (p > pwszName && p[-1] == L' ')
        *--p = 0;
}

/** Printers on the cable are at USB001, USB002 and so on. That is where programs of printer makers look for them. */
static VOID
NameCablePort(PCWSTR pwszUuid, PWSTR pwszPort, DWORD cchPort)
{
    DWORD i;
    PIPPMON_PORT pPort;
    PLIST_ENTRY pEntry;

    EnterCriticalSection(&PortLock);
    for (pEntry = PortList.Flink; pEntry != &PortList; pEntry = pEntry->Flink)
    {
        pPort = CONTAINING_RECORD(pEntry, IPPMON_PORT, Entry);
        if (!_wcsicmp(pPort->wszUuid, pwszUuid))
        {
            /* It had one before */
            StringCchCopyW(pwszPort, cchPort, pPort->wszName);
            LeaveCriticalSection(&PortLock);
            return;
        }
    }
    i = 1;
    do
    {
        StringCchPrintfW(pwszPort, cchPort, L"USB%03lu", i++);
    }
    while (FindIppPort(pwszPort));
    LeaveCriticalSection(&PortLock);
}

/** The port is named after something that stays the same when the address changes. */
static VOID
NamePort(const ENDPOINT *pEndpoint, PCWSTR pwszUuid, PWSTR pwszPort, DWORD cchPort)
{
    PBYTE pj;
    ULONG ulHash = 0x811C9DC5;
    WCHAR wszIdentity[320];

    if (pwszUuid[0] && !wcscmp(pEndpoint->wszHost, L"usb"))
    {
        NameCablePort(pwszUuid, pwszPort, cchPort);
        return;
    }

    if (pwszUuid[0])
        StringCchCopyW(wszIdentity, _countof(wszIdentity), pwszUuid);
    else
        StringCchPrintfW(wszIdentity, _countof(wszIdentity), L"%s:%u%s", pEndpoint->wszHost, pEndpoint->wPort, pEndpoint->wszPath);
    _wcslwr(wszIdentity);
    for (pj = (PBYTE)wszIdentity; pj < (PBYTE)(wszIdentity + wcslen(wszIdentity)); pj++)
        ulHash = (ulHash ^ *pj) * 0x01000193;
    StringCchPrintfW(pwszPort, cchPort, L"NET_%08lX:", ulHash);
}

static DWORD
AddNewPrinter(const ENDPOINT *pEndpoint, PPRINTER_INFO pInfo, PCWSTR pwszWanted, PCWSTR pwszUuid, PWSTR pwszPrinter, DWORD cchPrinter)
{
    DWORD dwError, i;
    HANDLE hPrinter = NULL;
    PDEVMODEW pDevMode;
    PORT_INFO_1W Port;
    PRINTER_INFO_2W Printer;
    WCHAR wszBase[100], wszLocation[64], wszName[110], wszPort[32];

    NamePort(pEndpoint, pwszUuid, wszPort, _countof(wszPort));

    /* Somebody may add a printer again that they had removed */
    if (FindPrinterByPort(wszPort, pwszPrinter, cchPrinter))
    {
        SavePort(wszPort, pwszUuid, pEndpoint);
        return ERROR_PRINTER_ALREADY_EXISTS;
    }

    StringCchCopyW(wszBase, _countof(wszBase), (pwszWanted && pwszWanted[0]) ? pwszWanted :
                   pInfo->wszName[0] ? pInfo->wszName : pInfo->wszModel[0] ? pInfo->wszModel : L"Printer");
    CleanName(wszBase);
    if (!wszBase[0])
        StringCchCopyW(wszBase, _countof(wszBase), L"Printer");

    Port.pName = wszPort;
    SavePort(wszPort, pwszUuid, pEndpoint);
    AddPortExW(NULL, 1, (PBYTE)&Port, MONITOR_NAME);

    pDevMode = HeapAlloc(GetProcessHeap(), 0, DEVMODE_SIZE);
    if (!pDevMode)
        return ERROR_NOT_ENOUGH_MEMORY;

    if (!wcscmp(pEndpoint->wszHost, L"127.0.0.1") || pEndpoint->wszDriver[0])
        StringCchCopyW(wszLocation, _countof(wszLocation), L"USB cable");
    else
        StringCchPrintfW(wszLocation, _countof(wszLocation), L"Network, %s", pEndpoint->wszHost);

    dwError = ERROR_PRINTER_ALREADY_EXISTS;
    for (i = 1; i < 100 && dwError == ERROR_PRINTER_ALREADY_EXISTS; i++)
    {
        if (i == 1)
            StringCchCopyW(wszName, _countof(wszName), wszBase);
        else
            StringCchPrintfW(wszName, _countof(wszName), L"%s (%lu)", wszBase, i);

        InitDevmode(pDevMode, pInfo->pCaps, wszName);
        ZeroMemory(&Printer, sizeof(Printer));
        Printer.pPrinterName = wszName;
        Printer.pPortName = wszPort;
        Printer.pDriverName = PAWPRINT_DRIVER_NAME;
        Printer.pComment = pInfo->wszModel;
        Printer.pLocation = wszLocation;
        Printer.pPrintProcessor = L"winprint";
        Printer.pDatatype = L"RAW";
        Printer.pDevMode = pDevMode;
        Printer.Attributes = PRINTER_ATTRIBUTE_LOCAL | PRINTER_ATTRIBUTE_DO_COMPLETE_FIRST;

        hPrinter = AddPrinterW(NULL, 2, (PBYTE)&Printer);
        dwError = hPrinter ? ERROR_SUCCESS : GetLastError();
    }

    HeapFree(GetProcessHeap(), 0, pDevMode);

    if (!hPrinter)
    {
        ERR("AddPrinterW failed for %S with error %lu\n", wszBase, dwError);
        return dwError;
    }

    StoreCaps(hPrinter, pInfo);
    ClosePrinter(hPrinter);
    StringCchCopyW(pwszPrinter, cchPrinter, wszName);
    ERR("New printer: %S at %S\n", wszName, pEndpoint->wszHost);
    return ERROR_SUCCESS;
}

/** Another look at a printer we know: it may have moved or learned something. */
static VOID
RefreshPrinter(PFOUND_PRINTER pFound, PCWSTR pwszPort)
{
    HANDLE hPrinter;
    PRINTER_INFO Info;
    WCHAR wszPrinter[256];

    if (!FindPrinterByPort(pwszPort, wszPrinter, _countof(wszPrinter)))
        return;

    if (QueryPrinter(&pFound->Endpoint, &Info) != ERROR_SUCCESS)
        return;

    if (OpenPrinterW(wszPrinter, &hPrinter, NULL))
    {
        StoreCaps(hPrinter, &Info);
        ClosePrinter(hPrinter);
    }
    FreePrinterInfo(&Info);
}

/** If the driver of its maker is installed already, a new printer gets that one. It is told by a program of its own. */
static VOID
AskForMakerDriver(PCWSTR pwszPort)
{
    PROCESS_INFORMATION Process;
    STARTUPINFOW Startup;
    WCHAR wszCommand[MAX_PATH + 100], wszSystem[MAX_PATH];

    GetSystemDirectoryW(wszSystem, _countof(wszSystem));
    StringCchPrintfW(wszCommand, _countof(wszCommand), L"\"%s\\makerprn.exe\" attach %s", wszSystem, pwszPort);
    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    if (!CreateProcessW(NULL, wszCommand, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, wszSystem, &Startup, &Process))
    {
        ERR("Starting %S failed with error %lu\n", wszCommand, GetLastError());
        return;
    }
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
}

VOID
HandleFound(PFOUND_PRINTER pFound)
{
    BOOL bKnown = FALSE, bRefresh = FALSE;
    DWORD dwError;
    PIPPMON_PORT pPort;
    PLIST_ENTRY pEntry;
    PRINTER_INFO Info;
    PORT_INFO_1W Port;
    WCHAR wszName[256], wszPort[64];

    EnterCriticalSection(&PortLock);
    for (pEntry = PortList.Flink; pEntry != &PortList; pEntry = pEntry->Flink)
    {
        pPort = CONTAINING_RECORD(pEntry, IPPMON_PORT, Entry);
        if (pFound->wszUuid[0] ? !_wcsicmp(pPort->wszUuid, pFound->wszUuid) :
            (!_wcsicmp(pPort->Endpoint.wszHost, pFound->Endpoint.wszHost) && pPort->Endpoint.wPort == pFound->Endpoint.wPort &&
             !wcscmp(pPort->Endpoint.wszPath, pFound->Endpoint.wszPath)))
        {
            /* There is a driver for it now: from here on it is like a new one */
            if (!wcscmp(pPort->Endpoint.wszDriver, NO_DRIVER) && wcscmp(pFound->Endpoint.wszDriver, NO_DRIVER))
                break;

            bKnown = TRUE;
            bRefresh = !pPort->bChecked || memcmp(&pPort->Endpoint, &pFound->Endpoint, sizeof(ENDPOINT));
            StringCchCopyW(wszPort, _countof(wszPort), pPort->wszName);
            break;
        }
    }
    LeaveCriticalSection(&PortLock);

    if (bKnown)
    {
        /* The cable and the network may both lead to the same printer. Whoever finds it last wins, both work */
        if (bRefresh)
        {
            /* If its printer was removed on purpose, it stays that way */
            SavePort(wszPort, pFound->wszUuid, &pFound->Endpoint);
            RefreshPrinter(pFound, wszPort);
        }
        /* Seen before, but useless without the driver of its maker. That may have been installed since then */
        if (!wcscmp(pFound->Endpoint.wszDriver, NO_DRIVER))
            AskForMakerDriver(wszPort);
        return;
    }

    if (!wcscmp(pFound->Endpoint.wszDriver, NO_DRIVER))
    {
        /* Only its maker's own driver can print on it. That needs a port to talk to, the user installs the rest */
        NamePort(&pFound->Endpoint, pFound->wszUuid, wszPort, _countof(wszPort));
        SavePort(wszPort, pFound->wszUuid, &pFound->Endpoint);
        Port.pName = wszPort;
        AddPortExW(NULL, 1, (PBYTE)&Port, MONITOR_NAME);
        AskForMakerDriver(wszPort);
        return;
    }

    dwError = QueryPrinter(&pFound->Endpoint, &Info);
    if (dwError != ERROR_SUCCESS)
    {
        WARN("%S at %S can't be used, error %lu\n", pFound->wszName, pFound->Endpoint.wszHost, dwError);
        return;
    }

    AddNewPrinter(&pFound->Endpoint, &Info, pFound->wszName, pFound->wszUuid, wszName, _countof(wszName));
    FreePrinterInfo(&Info);
    if (pFound->Endpoint.wszDriver[0])
    {
        NamePort(&pFound->Endpoint, pFound->wszUuid, wszPort, _countof(wszPort));
        AskForMakerDriver(wszPort);
    }
}

DWORD WINAPI
DiscoveryThread(PVOID pParameter)
{
    DWORD cRounds = 0;
    HANDLE hServer;
    LIST_ENTRY Found;
    PFOUND_PRINTER pFound;
    WSADATA Data;

    WSAStartup(MAKEWORD(2, 2), &Data);

    /* The spooler loads us before it is ready itself */
    do
    {
        Sleep(1000);
    }
    while (!OpenPrinterW(NULL, &hServer, NULL));
    ClosePrinter(hServer);

    for (;;)
    {
        BrowsePrinters(&Found, 3000);
        while (!IsListEmpty(&Found))
        {
            pFound = CONTAINING_RECORD(RemoveHeadList(&Found), FOUND_PRINTER, Entry);
            HandleFound(pFound);
            HeapFree(GetProcessHeap(), 0, pFound);
        }

        /* Often in the beginning, while the network is coming up, then every now and then */
        WaitForSingleObject(hSearchNow, ++cRounds < 12 ? 7000 : 120000);
    }
}

DWORD
AddByAddress(PCWSTR pwszAddress, PWSTR pwszPrinter, DWORD cchPrinter)
{
    static const PCWSTR apwszPaths[] = { L"/ipp/print", L"/ipp", L"/ipp/printer", L"/" };
    DWORD dwError = ERROR_INVALID_NAME, i;
    ENDPOINT Endpoint;
    PRINTER_INFO Info;
    PWSTR p, pwszPort;

    ZeroMemory(&Endpoint, sizeof(Endpoint));
    Endpoint.wPort = 631;

    while (*pwszAddress == L' ')
        pwszAddress++;

    if (!_wcsnicmp(pwszAddress, L"ipp://", 6))
        pwszAddress += 6;
    else if (!_wcsnicmp(pwszAddress, L"ipps://", 7))
    {
        pwszAddress += 7;
        Endpoint.bTls = TRUE;
    }
    else if (!_wcsnicmp(pwszAddress, L"http://", 7))
    {
        pwszAddress += 7;
        Endpoint.wPort = 80;
    }
    else if (!_wcsnicmp(pwszAddress, L"https://", 8))
    {
        pwszAddress += 8;
        Endpoint.wPort = 443;
        Endpoint.bTls = TRUE;
    }

    StringCchCopyW(Endpoint.wszHost, _countof(Endpoint.wszHost), pwszAddress);
    p = wcschr(Endpoint.wszHost, L'/');
    if (p)
    {
        if (p[1])
            StringCchCopyW(Endpoint.wszPath, _countof(Endpoint.wszPath), p);
        *p = 0;
    }
    pwszPort = wcschr(Endpoint.wszHost, L':');
    if (pwszPort)
    {
        *pwszPort = 0;
        Endpoint.wPort = (WORD)_wtoi(pwszPort + 1);
    }
    for (p = Endpoint.wszHost + wcslen(Endpoint.wszHost); p > Endpoint.wszHost && p[-1] == L' '; )
        *--p = 0;
    if (!Endpoint.wszHost[0] || !Endpoint.wPort)
        return ERROR_INVALID_NAME;

    if (Endpoint.wszPath[0])
    {
        dwError = QueryPrinter(&Endpoint, &Info);
    }
    else
    {
        for (i = 0; i < _countof(apwszPaths); i++)
        {
            StringCchCopyW(Endpoint.wszPath, _countof(Endpoint.wszPath), apwszPaths[i]);
            dwError = QueryPrinter(&Endpoint, &Info);
            /* Another path only helps if there was an answer */
            if (dwError != ERROR_PATH_NOT_FOUND && dwError != ERROR_BAD_NET_RESP)
                break;
        }
    }
    if (dwError != ERROR_SUCCESS)
        return dwError;

    dwError = AddNewPrinter(&Endpoint, &Info, NULL, Info.wszUuid, pwszPrinter, cchPrinter);
    FreePrinterInfo(&Info);
    return dwError;
}
