/*
 * PROJECT:     PawOS rasdial
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Connects and disconnects VPNs from the command line
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <stdio.h>
#include <windows.h>
#include <ras.h>
#include <raserror.h>

static int Help(void)
{
    wprintf(L"Shows, makes and ends connections such as VPNs.\n\n"
            L"RASDIAL\n"
            L"RASDIAL connection [user name [password | *]] [/DOMAIN:domain]\n"
            L"        [/PHONE:server] [/PHONEBOOK:file]\n"
            L"RASDIAL [connection] /DISCONNECT\n\n"
            L"  *            asks for the password\n"
            L"  /DOMAIN      the domain that the user belongs to\n"
            L"  /PHONE       another server than the connection has\n"
            L"  /PHONEBOOK   another file with connections\n"
            L"  /DISCONNECT  ends the connection, or all of them\n");
    return 1;
}

static int Failed(DWORD Error)
{
    WCHAR Text[512] = L"";

    if (RasGetErrorStringW(Error, Text, _countof(Text)) != ERROR_SUCCESS)
        FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, Error, 0, Text,
                       _countof(Text), NULL);
    wprintf(L"\nRemote Access error %lu - %ls\n", Error, Text);
    return Error;
}

static RASCONNW *Connections(DWORD *Count)
{
    DWORD Size = 0, Error;
    RASCONNW *All = NULL;

    *Count = 0;
    do
    {
        free(All);
        Size += 4 * sizeof(*All);
        All = calloc(1, Size);
        if (!All)
            return NULL;
        All->dwSize = sizeof(*All);
        Error = RasEnumConnectionsW(All, &Size, Count);
    } while (Error == ERROR_BUFFER_TOO_SMALL);
    if (Error != ERROR_SUCCESS)
        *Count = 0;
    return All;
}

static int Show(void)
{
    DWORD Count, i;
    RASCONNW *All = Connections(&Count);
    RASPPPIPW Ip;
    DWORD Size;

    if (!Count)
        wprintf(L"No connections\n");
    else
        wprintf(L"Connected to\n");
    for (i = 0; i < Count; i++)
    {
        Size = Ip.dwSize = sizeof(Ip);
        if (RasGetProjectionInfoW(All[i].hrasconn, RASP_PppIp, &Ip, &Size) == ERROR_SUCCESS)
            wprintf(L"%ls  (%ls, this PC is %ls)\n", All[i].szEntryName, All[i].szDeviceName, Ip.szIpAddress);
        else
            wprintf(L"%ls  (still connecting)\n", All[i].szEntryName);
    }
    free(All);
    return 0;
}

static int Disconnect(LPCWSTR Name)
{
    DWORD Count, i, Error, Done = 0;
    RASCONNW *All = Connections(&Count);

    for (i = 0; i < Count; i++)
    {
        if (Name && lstrcmpiW(Name, All[i].szEntryName))
            continue;
        Error = RasHangUpW(All[i].hrasconn);
        if (Error != ERROR_SUCCESS)
        {
            free(All);
            return Failed(Error);
        }
        Done++;
    }
    free(All);
    if (Name && !Done)
        wprintf(L"You aren't connected to %ls.\n", Name);
    else
        wprintf(Done ? L"Disconnected.\n" : L"No connections\n");
    return 0;
}

static void AskPassword(LPWSTR Password, DWORD Size)
{
    HANDLE In = GetStdHandle(STD_INPUT_HANDLE);
    DWORD Mode, Got = 0;

    wprintf(L"Password: ");
    if (GetConsoleMode(In, &Mode))
    {
        SetConsoleMode(In, Mode & ~ENABLE_ECHO_INPUT);
        ReadConsoleW(In, Password, Size - 1, &Got, NULL);
        SetConsoleMode(In, Mode);
    }
    while (Got && (Password[Got - 1] == L'\r' || Password[Got - 1] == L'\n'))
        Got--;
    Password[Got] = 0;
    wprintf(L"\n");
}

static VOID WINAPI Progress(HRASCONN Connection, UINT Message, RASCONNSTATE State, DWORD Error, DWORD Extended)
{
    static HANDLE Done;

    /* The first call only brings the event */
    if (!Message)
    {
        Done = (HANDLE)Connection;
        return;
    }
    if (Error)
    {
        SetLastError(Error);
        SetEvent(Done);
        return;
    }
    switch ((DWORD)State)
    {
        case RASCS_ConnectDevice:
            wprintf(L"Looking for the server...\n");
            break;
        case RASCS_Authenticate:
            wprintf(L"Signing in...\n");
            break;
        case RASCS_Authenticated:
            wprintf(L"Setting up the network...\n");
            break;
        case RASCS_Connected:
            SetEvent(Done);
            break;
    }
}

int wmain(int argc, WCHAR **argv)
{
    static RASDIALPARAMSW Params = { sizeof(Params) };
    LPCWSTR Phonebook = NULL, Plain[3] = { NULL };
    BOOL Hang = FALSE, HasPassword;
    RASCONNSTATUSW Status = { sizeof(Status) };
    HRASCONN Connection = NULL;
    RASCONNW *All;
    DWORD Count;
    DWORD Error;
    HANDLE Done;
    int i, n = 0;

    if (argc == 1)
        return Show();
    for (i = 1; i < argc; i++)
    {
        if (argv[i][0] != L'/')
        {
            if (n == 3)
                return Help();
            Plain[n++] = argv[i];
        }
        else if (!_wcsnicmp(argv[i], L"/DOMAIN:", 8))
            lstrcpynW(Params.szDomain, argv[i] + 8, _countof(Params.szDomain));
        else if (!_wcsnicmp(argv[i], L"/PHONE:", 7))
            lstrcpynW(Params.szPhoneNumber, argv[i] + 7, _countof(Params.szPhoneNumber));
        else if (!_wcsnicmp(argv[i], L"/PHONEBOOK:", 11))
            Phonebook = argv[i] + 11;
        else if (!_wcsicmp(argv[i], L"/DISCONNECT") || !_wcsicmp(argv[i], L"/D"))
            Hang = TRUE;
        else
            return Help();
    }
    if (Hang)
        return Disconnect(Plain[0]);
    if (!Plain[0])
        return Help();

    lstrcpynW(Params.szEntryName, Plain[0], _countof(Params.szEntryName));
    if (Plain[1])
    {
        lstrcpynW(Params.szUserName, Plain[1], _countof(Params.szUserName));
        if (Plain[2] && !lstrcmpW(Plain[2], L"*"))
            AskPassword(Params.szPassword, _countof(Params.szPassword));
        else if (Plain[2])
            lstrcpynW(Params.szPassword, Plain[2], _countof(Params.szPassword));
    }
    else
    {
        WCHAR Server[_countof(Params.szPhoneNumber)];

        lstrcpyW(Server, Params.szPhoneNumber);
        Error = RasGetEntryDialParamsW(Phonebook, &Params, &HasPassword);
        if (Error != ERROR_SUCCESS)
            return Failed(Error);
        lstrcpyW(Params.szPhoneNumber, Server);
    }

    All = Connections(&Count);
    for (i = 0; i < (int)Count; i++)
    {
        if (!lstrcmpiW(All[i].szEntryName, Params.szEntryName))
        {
            wprintf(L"You are already connected to %ls.\n", All[i].szEntryName);
            free(All);
            SecureZeroMemory(Params.szPassword, sizeof(Params.szPassword));
            return 0;
        }
    }
    free(All);

    wprintf(L"Connecting to %ls...\n", Params.szEntryName);
    Done = CreateEventW(NULL, TRUE, FALSE, NULL);
    Progress((HRASCONN)Done, 0, 0, 0, 0);
    Error = RasDialW(NULL, Phonebook, &Params, 1, Progress, &Connection);
    SecureZeroMemory(Params.szPassword, sizeof(Params.szPassword));
    if (Error == ERROR_SUCCESS)
    {
        WaitForSingleObject(Done, INFINITE);
        Error = RasGetConnectStatusW(Connection, &Status);
        if (Error == ERROR_SUCCESS)
            Error = Status.dwError;
    }
    if (Error != ERROR_SUCCESS)
    {
        if (Connection)
            RasHangUpW(Connection);
        return Failed(Error);
    }
    wprintf(L"Successfully connected to %ls.\n", Params.szEntryName);
    return 0;
}
