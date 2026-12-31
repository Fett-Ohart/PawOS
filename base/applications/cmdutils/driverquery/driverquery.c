/*
 * PROJECT:     PawOS driverquery
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lists the drivers and whether they run
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winsvc.h>
#include <conutils.h>

enum { FORMAT_TABLE, FORMAT_LIST, FORMAT_CSV };

static const PCWSTR g_Names[] = { L"Module Name", L"Display Name", L"Driver Type", L"State", L"Start Mode", L"Path" };
static const INT g_Widths[] = { 20, 36, 12, 9, 10, 40 };

static VOID
Row(INT Format, const PCWSTR *Cells, INT Count)
{
    INT i;

    for (i = 0; i < Count; ++i)
    {
        if (Format == FORMAT_CSV)
            ConPrintf(StdOut, L"%ls\"%ls\"", i ? L"," : L"", Cells[i]);
        else if (Format == FORMAT_LIST)
            ConPrintf(StdOut, L"%-15ls%ls\n", g_Names[i], Cells[i]);
        else if (i == Count - 1)
            ConPrintf(StdOut, L"%ls", Cells[i]);
        else
            ConPrintf(StdOut, L"%-*.*ls ", g_Widths[i], g_Widths[i], Cells[i]);
    }
    ConPuts(StdOut, L"\n");
}

static PCWSTR
StateText(DWORD State)
{
    switch (State)
    {
        case SERVICE_RUNNING: return L"Running";
        case SERVICE_STOPPED: return L"Stopped";
        case SERVICE_START_PENDING: return L"Starting";
        case SERVICE_STOP_PENDING: return L"Stopping";
        default: return L"Other";
    }
}

static PCWSTR
StartText(DWORD Start)
{
    static const PCWSTR Texts[] = { L"Boot", L"System", L"Auto", L"Manual", L"Disabled" };
    return Start < _countof(Texts) ? Texts[Start] : L"?";
}

int
wmain(int argc, WCHAR *argv[])
{
    static BYTE Config[8192];
    LPQUERY_SERVICE_CONFIGW Service = (LPQUERY_SERVICE_CONFIGW)Config;
    ENUM_SERVICE_STATUS_PROCESSW *List = NULL;
    INT Format = FORMAT_TABLE, a, Columns;
    BOOL Verbose = FALSE, Header = TRUE, Running = FALSE;
    DWORD Size = 0, Needed = 0, Count = 0, Resume = 0, i;
    SC_HANDLE Manager, Handle;

    ConInitStdStreams();
    for (a = 1; a < argc; ++a)
    {
        if (!_wcsicmp(argv[a], L"/v")) Verbose = TRUE;
        else if (!_wcsicmp(argv[a], L"/nh")) Header = FALSE;
        else if (!_wcsicmp(argv[a], L"/running")) Running = TRUE;
        else if (!_wcsicmp(argv[a], L"/fo") && a + 1 < argc)
        {
            ++a;
            Format = !_wcsicmp(argv[a], L"csv") ? FORMAT_CSV : !_wcsicmp(argv[a], L"list") ? FORMAT_LIST : FORMAT_TABLE;
        }
        else
        {
            ConPuts(StdOut, L"Lists the drivers and whether they run.\n\n"
                            L"driverquery [/v] [/running] [/fo table|list|csv] [/nh]\n\n"
                            L"  /v        how it starts and where its file is, too\n"
                            L"  /running  only the ones that run\n"
                            L"  /nh       no line with the names of the columns\n");
            return wcscmp(argv[a], L"/?") ? 1 : 0;
        }
    }

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
    if (!Manager)
    {
        ConPrintf(StdErr, L"The list of drivers can't be read: error %lu\n", GetLastError());
        return 1;
    }
    while (!EnumServicesStatusExW(Manager, SC_ENUM_PROCESS_INFO, SERVICE_DRIVER, Running ? SERVICE_ACTIVE : SERVICE_STATE_ALL,
                                  (LPBYTE)List, Size, &Needed, &Count, &Resume, NULL))
    {
        if (GetLastError() != ERROR_MORE_DATA)
        {
            ConPrintf(StdErr, L"The list of drivers can't be read: error %lu\n", GetLastError());
            return 1;
        }
        free(List);
        Size += Needed + 4096;
        Resume = 0;
        if (!(List = malloc(Size)))
            return 1;
    }

    Columns = Verbose ? 6 : 4;
    if (Header && Format != FORMAT_LIST)
        Row(Format, g_Names, Columns);
    for (i = 0; i < Count; ++i)
    {
        PCWSTR Cells[6] = { List[i].lpServiceName, List[i].lpDisplayName ? List[i].lpDisplayName : L"",
                            List[i].ServiceStatusProcess.dwServiceType & SERVICE_FILE_SYSTEM_DRIVER ? L"File System" : L"Kernel",
                            StateText(List[i].ServiceStatusProcess.dwCurrentState), L"", L"" };

        ZeroMemory(Config, sizeof(Config));
        Handle = Verbose ? OpenServiceW(Manager, List[i].lpServiceName, SERVICE_QUERY_CONFIG) : NULL;
        if (Handle)
        {
            if (QueryServiceConfigW(Handle, Service, sizeof(Config), &Needed))
            {
                Cells[4] = StartText(Service->dwStartType);
                Cells[5] = Service->lpBinaryPathName ? Service->lpBinaryPathName : L"";
            }
            CloseServiceHandle(Handle);
        }
        Row(Format, Cells, Columns);
        if (Format == FORMAT_LIST)
            ConPuts(StdOut, L"\n");
    }
    CloseServiceHandle(Manager);
    return 0;
}
