/*
 * PROJECT:     PawOS Remote Access
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Talks to the VPN service
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "rasapi32.h"

WINE_DEFAULT_DEBUG_CHANNEL(ras);

static DWORD StartRasMan(void)
{
    SERVICE_STATUS Status;
    SC_HANDLE Manager, Service;
    DWORD Error = ERROR_SUCCESS, Tries;

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!Manager)
        return GetLastError();
    Service = OpenServiceW(Manager, PAWVPN_SERVICE, SERVICE_START | SERVICE_QUERY_STATUS);
    if (!Service)
    {
        Error = GetLastError();
        CloseServiceHandle(Manager);
        return Error;
    }
    if (!StartServiceW(Service, 0, NULL) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
        Error = GetLastError();
    for (Tries = 0; Error == ERROR_SUCCESS; Tries++)
    {
        if (!QueryServiceStatus(Service, &Status))
            Error = GetLastError();
        else if (Status.dwCurrentState == SERVICE_RUNNING)
            break;
        else if (Status.dwCurrentState == SERVICE_STOPPED || Tries == 200)
            Error = ERROR_SERVICE_REQUEST_TIMEOUT;
        else
            Sleep(100);
    }
    CloseServiceHandle(Service);
    CloseServiceHandle(Manager);
    return Error;
}

DWORD AskService(PPAWVPN_REQUEST Request, PPAWVPN_ANSWER Answer, BOOL Start)
{
    DWORD Mode = PIPE_READMODE_MESSAGE, Size, Error, Tries;
    BOOL Started = FALSE;
    HANDLE Pipe;

    for (Tries = 0; ; Tries++)
    {
        /* The service needs to know who asks, but shall not be able to act as them */
        Pipe = CreateFileW(PAWVPN_PIPE, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                           SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        if (Pipe != INVALID_HANDLE_VALUE)
            break;
        Error = GetLastError();
        if (Error == ERROR_PIPE_BUSY && Tries < 100)
        {
            WaitNamedPipeW(PAWVPN_PIPE, 100);
        }
        else if (Error == ERROR_FILE_NOT_FOUND && !Start)
        {
            return ERROR_SERVICE_NOT_ACTIVE;
        }
        else if (Error == ERROR_FILE_NOT_FOUND && !Started)
        {
            Started = TRUE;
            Error = StartRasMan();
            if (Error != ERROR_SUCCESS)
            {
                WARN("RasMan doesn't start: %lu\n", Error);
                return ERROR_RASMAN_CANNOT_INITIALIZE;
            }
        }
        else if (Error == ERROR_FILE_NOT_FOUND && Tries < 50)
        {
            Sleep(50);
        }
        else
        {
            return Error;
        }
    }

    Request->Size = sizeof(*Request);
    Error = ERROR_SUCCESS;
    if (!SetNamedPipeHandleState(Pipe, &Mode, NULL, NULL) ||
        !WriteFile(Pipe, Request, sizeof(*Request), &Size, NULL) ||
        !ReadFile(Pipe, Answer, sizeof(*Answer), &Size, NULL))
        Error = GetLastError();
    else if (Size != sizeof(*Answer) || Answer->Size != sizeof(*Answer) || Answer->Count > PAWVPN_MAX_LINKS)
        Error = ERROR_INVALID_DATA;
    else
        Error = Answer->Error;
    CloseHandle(Pipe);
    return Error;
}

DWORD GetLinks(PPAWVPN_LINK *Links, DWORD *Count)
{
    PPAWVPN_REQUEST Request = calloc(1, sizeof(*Request));
    PPAWVPN_ANSWER Answer = calloc(1, sizeof(*Answer));
    DWORD Error = ERROR_OUTOFMEMORY;

    *Links = NULL;
    *Count = 0;
    if (Request && Answer)
    {
        Request->Command = PAWVPN_LIST;
        Error = AskService(Request, Answer, FALSE);
        if (Error == ERROR_SERVICE_NOT_ACTIVE)
        {
            Error = ERROR_SUCCESS;
        }
        else if (Error == ERROR_SUCCESS && Answer->Count)
        {
            *Links = malloc(Answer->Count * sizeof(**Links));
            if (*Links)
            {
                CopyMemory(*Links, Answer->Links, Answer->Count * sizeof(**Links));
                *Count = Answer->Count;
            }
            else
                Error = ERROR_OUTOFMEMORY;
        }
    }
    free(Request);
    free(Answer);
    return Error;
}

DWORD GetLink(HRASCONN Connection, PPAWVPN_LINK Link)
{
    PPAWVPN_LINK Links;
    DWORD Count, i, Error;

    Error = GetLinks(&Links, &Count);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = ERROR_INVALID_HANDLE;
    for (i = 0; i < Count; i++)
    {
        if (Links[i].Id == (DWORD)(ULONG_PTR)Connection)
        {
            *Link = Links[i];
            Error = ERROR_SUCCESS;
        }
    }
    free(Links);
    return Error;
}

static DWORD Simple(DWORD Command, DWORD Id, LPCWSTR Entry, BOOL Everyone, const void *Data, DWORD Size)
{
    PPAWVPN_REQUEST Request;
    PPAWVPN_ANSWER Answer;
    DWORD Error = ERROR_OUTOFMEMORY;

    if (Size >= PAWVPN_MAX_SECRET)
        return ERROR_INVALID_PARAMETER;
    Request = calloc(1, sizeof(*Request));
    Answer = calloc(1, sizeof(*Answer));
    if (Request && Answer)
    {
        Request->Command = Command;
        Request->Id = Id;
        Request->Flags = Everyone ? PAWVPN_EVERYONE : 0;
        if (Entry)
            lstrcpynW(Request->Entry, Entry, _countof(Request->Entry));
        if (Size)
            CopyMemory(Request->Secret, Data, Size);
        Request->SecretSize = Size;
        Error = AskService(Request, Answer, Command != PAWVPN_HANGUP);
        SecureZeroMemory(Request, sizeof(*Request));
    }
    free(Request);
    free(Answer);
    return Error;
}

DWORD KeepSecret(LPCWSTR Entry, BOOL Everyone, const void *Data, DWORD Size)
{
    return Simple(PAWVPN_KEEP, 0, Entry, Everyone, Data, Size);
}

DWORD HangUp(HRASCONN Connection)
{
    DWORD Error = Simple(PAWVPN_HANGUP, (DWORD)(ULONG_PTR)Connection, NULL, FALSE, NULL, 0);

    return Error == ERROR_SERVICE_NOT_ACTIVE ? ERROR_INVALID_HANDLE : Error;
}
