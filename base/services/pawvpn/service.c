/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The service: keeps the connections and answers programs
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "pawvpn.h"
#include <sddl.h>
#include <symcrypt.h>
#include <objbase.h>

static WCHAR ServiceName[] = PAWVPN_SERVICE;
static SERVICE_STATUS_HANDLE hStatus;
static SERVICE_STATUS ServiceStatus;
static HANDLE hStopEvent;
static BOOL Console;

CRITICAL_SECTION LinkLock;
static LINK Links[PAWVPN_MAX_LINKS];
static DWORD LastId;

/* Who is at the other end of the pipe */
typedef struct _CALLER
{
    WCHAR Sid[128];
    BOOL Admin;
} CALLER;

void Say(PCWSTR Format, ...)
{
    WCHAR Text[400] = L"PawVPN: ";
    va_list Args;

    va_start(Args, Format);
    _vsnwprintf(Text + 8, _countof(Text) - 10, Format, Args);
    va_end(Args);
    lstrcatW(Text, L"\n");
    OutputDebugStringW(Text);
    if (Console)
        wprintf(L"%ls", Text);
}

/* LINKS **********************************************************************/

void LinkState(PLINK Link, DWORD State)
{
    EnterCriticalSection(&LinkLock);
    Link->Info.State = State;
    LeaveCriticalSection(&LinkLock);
    Say(L"connection %lu: state %lu", Link->Info.Id, State);
}

static ULONGLONG UpSince[PAWVPN_MAX_LINKS];

void LinkUp(PLINK Link, DWORD Address, DWORD ServerAddress)
{
    EnterCriticalSection(&LinkLock);
    Link->Info.Address = Address;
    Link->Info.ServerAddress = ServerAddress;
    UpSince[Link - Links] = GetTickCount64();
    LeaveCriticalSection(&LinkLock);
    LinkState(Link, RASCS_Connected);
}

static void SetKind(PLINK Link, DWORD Kind)
{
    EnterCriticalSection(&LinkLock);
    Link->Info.Kind = Kind;
    LeaveCriticalSection(&LinkLock);
}

/* The server knows the way and the user, and says no */
static BOOL Denied(DWORD Error)
{
    switch (Error)
    {
        case ERROR_RESTRICTED_LOGON_HOURS:
        case ERROR_ACCT_DISABLED:
        case ERROR_PASSWD_EXPIRED:
        case ERROR_NO_DIALIN_PERMISSION:
        case ERROR_AUTHENTICATION_FAILURE:
        case ERROR_ACCT_EXPIRED:
            return TRUE;
    }
    return FALSE;
}

/* The same name, user and password fit IKEv2 and SSTP. IKEv2 is faster, SSTP gets through everywhere */
static DWORD Automatic(PLINK Link)
{
    DWORD First = ERROR_NO_ANSWER, Error;

    if (!wcschr(Link->Info.Server, L':'))       /* only SSTP has a port that can be chosen */
    {
        SetKind(Link, PAWVPN_IKEV2);
        First = Ikev2Run(Link, TRUE);
        /* It was up, somebody ended it, or the password is wrong: no reason to try again */
        if (Link->Info.Address || First == ERROR_USER_DISCONNECTION || First == PAWVPN_ERROR_NAME ||
            Denied(First))
            return First;
        Say(L"no IKEv2 (%lu), now SSTP", First);
    }
    SetKind(Link, PAWVPN_SSTP);
    Error = SstpRun(Link);
    /* No SSTP there at all: then what went wrong before says more */
    if (!Link->Info.Address && First != ERROR_NO_ANSWER &&
        (Error == ERROR_NO_ANSWER || Error == PAWVPN_ERROR_NO_VPN))
        return First;
    return Error;
}

static DWORD WINAPI LinkThread(PVOID Parameter)
{
    PLINK Link = Parameter;
    DWORD Error;

    switch (Link->Info.Kind)
    {
        case PAWVPN_WIREGUARD:
            Error = WireGuardRun(Link);
            break;
        case PAWVPN_SSTP:
            Error = SstpRun(Link);
            break;
        case PAWVPN_IKEV2:
            Error = Ikev2Run(Link, FALSE);
            break;
        case PAWVPN_AUTOMATIC:
            Error = Automatic(Link);
            break;
        default:
            Error = ERROR_NOT_SUPPORTED;
            break;
    }
    EnterCriticalSection(&LinkLock);
    SecretFree(Link->Secret, Link->SecretSize);
    Link->Secret = NULL;
    Link->Info.Error = Error;
    LeaveCriticalSection(&LinkLock);
    LinkState(Link, RASCS_Disconnected);
    Say(L"connection %lu ended: %lu", Link->Info.Id, Error);
    return 0;
}

/* The same connection always gets the same network card, so that PawOS remembers it.
   Made from the names with FNV, which is enough here: a clash only means a shared card. */
static void MakeCardId(GUID *Id, PCWSTR Owner, PCWSTR Entry)
{
    ULONGLONG Hash[2] = { 0xcbf29ce484222325ULL, 0x9ae16a3b2f90404fULL };
    PCWSTR Part[2] = { Owner, Entry }, p;
    int h, i;

    for (h = 0; h < 2; h++)
        for (i = 0; i < 2; i++)
            for (p = Part[i]; ; p++)
            {
                Hash[h] = (Hash[h] ^ towlower(*p)) * 0x100000001b3ULL;
                if (!*p)
                    break;
            }
    CopyMemory(Id, Hash, sizeof(*Id));
    Id->Data3 = (Id->Data3 & 0x0FFF) | 0x8000;
    Id->Data4[0] = (Id->Data4[0] & 0x3F) | 0x80;
}

/* Frees the place of a connection that has ended. LinkLock is held */
static void Clear(PLINK Link)
{
    CloseHandle(Link->Thread);
    CloseHandle(Link->Stop);
    ZeroMemory(Link, sizeof(*Link));
}

static BOOL Ended(PLINK Link)
{
    return Link->Info.State == RASCS_Disconnected && WaitForSingleObject(Link->Thread, 0) == WAIT_OBJECT_0;
}

static DWORD Dial(const CALLER *Caller, PPAWVPN_REQUEST Request, DWORD *Id)
{
    PCWSTR Owner = (Request->Flags & PAWVPN_EVERYONE) ? L"Everyone" : Caller->Sid;
    PLINK Link = NULL;
    DWORD Error, i;
    BYTE *Secret;
    DWORD Size;

    if (!Request->Entry[0])
        return ERROR_INVALID_PARAMETER;
    if (Request->SecretSize)
    {
        Size = Request->SecretSize;
        Secret = calloc(1, Size + 1);
        if (!Secret)
            return ERROR_OUTOFMEMORY;
        CopyMemory(Secret, Request->Secret, Size);
    }
    else
    {
        Error = SecretGet(Owner, Request->Entry, &Secret, &Size);
        if (Error != ERROR_SUCCESS)
            return Error == ERROR_FILE_NOT_FOUND ? ERROR_AUTHENTICATION_FAILURE : Error;
    }

    EnterCriticalSection(&LinkLock);
    Error = ERROR_SUCCESS;
    for (i = 0; i < PAWVPN_MAX_LINKS; i++)
    {
        if (Links[i].Used && Links[i].Info.State != RASCS_Disconnected && !lstrcmpiW(Links[i].Info.Entry, Request->Entry))
            Error = ERROR_ALREADY_EXISTS;
        if (!Link && (!Links[i].Used || Ended(&Links[i])))
            Link = &Links[i];
    }
    if (!Link && Error == ERROR_SUCCESS)
        Error = ERROR_NO_MORE_ITEMS;
    if (Error == ERROR_SUCCESS)
    {
        if (Link->Used)
            Clear(Link);
        Link->Info.Id = ++LastId;
        Link->Info.Kind = Request->Kind;
        Link->Info.Flags = Request->Flags;
        Link->Info.State = RASCS_OpenPort;
        Link->Info.SinceContact = ~0u;
        lstrcpynW(Link->Info.Entry, Request->Entry, _countof(Link->Info.Entry));
        lstrcpynW(Link->Info.Phonebook, Request->Phonebook, _countof(Link->Info.Phonebook));
        lstrcpynW(Link->Info.Server, Request->Server, _countof(Link->Info.Server));
        lstrcpynW(Link->Owner, Caller->Sid, _countof(Link->Owner));
        MakeCardId(&Link->Info.Adapter, Owner, Request->Entry);
        Link->Secret = Secret;
        Link->SecretSize = Size;
        Link->Stop = CreateEventW(NULL, TRUE, FALSE, NULL);
        Link->Thread = CreateThread(NULL, 0, LinkThread, Link, CREATE_SUSPENDED, NULL);
        if (Link->Stop && Link->Thread)
        {
            Link->Used = TRUE;
            *Id = Link->Info.Id;
            Secret = NULL;
            ResumeThread(Link->Thread);
        }
        else
        {
            if (Link->Thread)
                TerminateThread(Link->Thread, 0);
            Clear(Link);
            Error = ERROR_OUTOFMEMORY;
        }
    }
    LeaveCriticalSection(&LinkLock);
    SecretFree(Secret, Size);
    return Error;
}

static DWORD HangUp(const CALLER *Caller, DWORD Id)
{
    HANDLE Thread = NULL;
    DWORD Error = ERROR_INVALID_HANDLE, i;

    EnterCriticalSection(&LinkLock);
    for (i = 0; i < PAWVPN_MAX_LINKS; i++)
    {
        if (!Links[i].Used || Links[i].Info.Id != Id)
            continue;
        if (!Caller->Admin && lstrcmpiW(Caller->Sid, Links[i].Owner))
        {
            Error = ERROR_ACCESS_DENIED;
            break;
        }
        SetEvent(Links[i].Stop);
        DuplicateHandle(GetCurrentProcess(), Links[i].Thread, GetCurrentProcess(), &Thread, 0, FALSE,
                        DUPLICATE_SAME_ACCESS);
        Error = ERROR_SUCCESS;
    }
    LeaveCriticalSection(&LinkLock);
    /* Whoever hangs up may count on the network being the old one again */
    if (Thread)
    {
        WaitForSingleObject(Thread, 10000);
        CloseHandle(Thread);
    }
    return Error;
}

static void HangUpAll(void)
{
    CALLER System = { L"", TRUE };
    DWORD i;

    for (i = 0; i < PAWVPN_MAX_LINKS; i++)
        if (Links[i].Used)
            HangUp(&System, Links[i].Info.Id);
}

static void List(const CALLER *Caller, PPAWVPN_ANSWER Answer)
{
    PPAWVPN_LINK Out;
    DWORD i;

    EnterCriticalSection(&LinkLock);
    for (i = 0; i < PAWVPN_MAX_LINKS; i++)
    {
        if (!Links[i].Used)
            continue;
        Out = &Answer->Links[Answer->Count++];
        *Out = Links[i].Info;
        Out->Mine = !lstrcmpiW(Links[i].Owner, Caller->Sid);
        if (Out->State == RASCS_Connected)
            Out->Seconds = (DWORD)((GetTickCount64() - UpSince[i]) / 1000);
    }
    LeaveCriticalSection(&LinkLock);
}

/* THE PIPE *******************************************************************/

static BOOL WhoIs(HANDLE Pipe, CALLER *Caller)
{
    SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    BYTE Buffer[256];
    DWORD Size;
    HANDLE Token = NULL;
    PSID Admins = NULL;
    PWSTR Text = NULL;
    BOOL Ok = FALSE;

    if (!ImpersonateNamedPipeClient(Pipe))
        return FALSE;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token) &&
        GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Size) &&
        ConvertSidToStringSidW(((TOKEN_USER *)Buffer)->User.Sid, &Text) &&
        AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0,
                                 &Admins) &&
        CheckTokenMembership(Token, Admins, &Caller->Admin))
    {
        lstrcpynW(Caller->Sid, Text, _countof(Caller->Sid));
        Ok = TRUE;
    }
    if (!RevertToSelf())
        ExitProcess(1);
    if (Text)
        LocalFree(Text);
    if (Admins)
        FreeSid(Admins);
    if (Token)
        CloseHandle(Token);
    return Ok;
}

static void Answer(const CALLER *Caller, PPAWVPN_REQUEST Request, PPAWVPN_ANSWER Answer)
{
    BOOL Everyone = (Request->Flags & PAWVPN_EVERYONE) != 0;
    PCWSTR Owner = Everyone ? L"Everyone" : Caller->Sid;
    BYTE *Secret;
    DWORD Size;

    /* Nothing that came in is trusted to have an end */
    Request->Entry[PAWVPN_MAX_NAME] = 0;
    Request->Phonebook[MAX_PATH] = 0;
    Request->Server[PAWVPN_MAX_NAME] = 0;
    if (Request->SecretSize >= PAWVPN_MAX_SECRET)
    {
        Answer->Error = ERROR_INVALID_PARAMETER;
        return;
    }

    switch (Request->Command)
    {
        case PAWVPN_DIAL:
            Answer->Error = Dial(Caller, Request, &Answer->Id);
            break;

        case PAWVPN_HANGUP:
            Answer->Error = HangUp(Caller, Request->Id);
            break;

        case PAWVPN_LIST:
            List(Caller, Answer);
            break;

        case PAWVPN_KEEP:
        case PAWVPN_RENAME:
            if (Everyone && !Caller->Admin)
                Answer->Error = ERROR_ACCESS_DENIED;
            else if (!Request->Entry[0] || (Request->Command == PAWVPN_RENAME && !Request->Server[0]))
                Answer->Error = ERROR_INVALID_PARAMETER;
            else if (Request->Command == PAWVPN_KEEP)
                Answer->Error = SecretKeep(Owner, Request->Entry, Request->Secret, Request->SecretSize);
            else
                Answer->Error = SecretRename(Owner, Request->Entry, Request->Server);
            break;

        case PAWVPN_SHOW:
            Answer->Error = SecretGet(Owner, Request->Entry, &Secret, &Size);
            if (Answer->Error == ERROR_SUCCESS)
            {
                if (Request->Kind == PAWVPN_WIREGUARD)
                    WireGuardShow(Answer->Text, (PCSTR)Secret);
                else if (Size == sizeof(PAWVPN_LOGIN))
                {
                    Wipe(((PPAWVPN_LOGIN)Secret)->Password, sizeof(((PPAWVPN_LOGIN)Secret)->Password));
                    CopyMemory(Answer->Text, Secret, Size);
                }
                SecretFree(Secret, Size);
            }
            break;

        default:
            Answer->Error = ERROR_INVALID_FUNCTION;
            break;
    }
}

static DWORD WINAPI ClientThread(PVOID Parameter)
{
    HANDLE Pipe = Parameter;
    PPAWVPN_REQUEST Request = calloc(1, sizeof(*Request));
    PPAWVPN_ANSWER Reply = calloc(1, sizeof(*Reply));
    CALLER Caller = { L"" };
    DWORD Size;

    /* Who asks can only be told after the first message has been read */
    if (Request && Reply && ReadFile(Pipe, Request, sizeof(*Request), &Size, NULL) &&
        Size == sizeof(*Request) && Request->Size == sizeof(*Request) && WhoIs(Pipe, &Caller))
    {
        Reply->Size = sizeof(*Reply);
        Answer(&Caller, Request, Reply);
        if (WriteFile(Pipe, Reply, sizeof(*Reply), &Size, NULL))
            FlushFileBuffers(Pipe);
    }
    if (Request)
        Wipe(Request, sizeof(*Request));
    free(Request);
    free(Reply);
    DisconnectNamedPipe(Pipe);
    CloseHandle(Pipe);
    return 0;
}

static HANDLE NewPipe(BOOL First)
{
    /* SYSTEM and administrators everything, whoever sits at the PC may talk, nobody over the network */
    SECURITY_ATTRIBUTES Security = { sizeof(Security), NULL, FALSE };
    HANDLE Pipe;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(D;;FA;;;NU)(A;;FA;;;SY)(A;;FA;;;BA)(A;;0x12019b;;;IU)", SDDL_REVISION_1,
            &Security.lpSecurityDescriptor, NULL))
        return INVALID_HANDLE_VALUE;
    Pipe = CreateNamedPipeW(PAWVPN_PIPE,
                            PIPE_ACCESS_DUPLEX | (First ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
                            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES,
                            sizeof(PAWVPN_ANSWER), sizeof(PAWVPN_REQUEST), 0, &Security);
    LocalFree(Security.lpSecurityDescriptor);
    return Pipe;
}

static void Serve(HANDLE Pipe)
{
    HANDLE Thread;

    while (Pipe != INVALID_HANDLE_VALUE)
    {
        if (!ConnectNamedPipe(Pipe, NULL) && GetLastError() != ERROR_PIPE_CONNECTED)
            Sleep(50);
        if (WaitForSingleObject(hStopEvent, 0) == WAIT_OBJECT_0)
        {
            CloseHandle(Pipe);
            break;
        }
        Thread = CreateThread(NULL, 0, ClientThread, Pipe, 0, NULL);
        if (Thread)
            CloseHandle(Thread);
        else
            CloseHandle(Pipe);
        Pipe = NewPipe(FALSE);
    }
}

/* Serve waits for a visitor, so be one */
static void StopServing(void)
{
    HANDLE Pipe;

    SetEvent(hStopEvent);
    Pipe = CreateFileW(PAWVPN_PIPE, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (Pipe != INVALID_HANDLE_VALUE)
        CloseHandle(Pipe);
}

/* THE SERVICE ****************************************************************/

static void SetStatus(DWORD State, DWORD Error)
{
    ServiceStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    ServiceStatus.dwCurrentState = State;
    ServiceStatus.dwControlsAccepted = State == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    ServiceStatus.dwWin32ExitCode = Error;
    ServiceStatus.dwWaitHint = State == SERVICE_STOP_PENDING || State == SERVICE_START_PENDING ? 15000 : 0;
    if (hStatus)
        SetServiceStatus(hStatus, &ServiceStatus);
}

static DWORD WINAPI Control(DWORD Code, DWORD Event, PVOID Data, PVOID Context)
{
    switch (Code)
    {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            SetStatus(SERVICE_STOP_PENDING, NO_ERROR);
            StopServing();
            return NO_ERROR;
        case SERVICE_CONTROL_INTERROGATE:
            SetStatus(ServiceStatus.dwCurrentState, NO_ERROR);
            return NO_ERROR;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

static DWORD Run(void)
{
    WSADATA Wsa;
    HANDLE Pipe;

    InitializeCriticalSection(&LinkLock);
    hStopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    SymCryptInit();
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (!hStopEvent || WSAStartup(MAKEWORD(2, 2), &Wsa) != 0)
        return ERROR_NOT_ENOUGH_MEMORY;
    TunCleanUp();
    /* Fails when some program has taken the name already: rather no VPN than keys for a stranger */
    Pipe = NewPipe(TRUE);
    if (Pipe == INVALID_HANDLE_VALUE)
        return GetLastError();
    SetStatus(SERVICE_RUNNING, NO_ERROR);
    Serve(Pipe);
    HangUpAll();
    return NO_ERROR;
}

static VOID WINAPI ServiceMain(DWORD Count, PWSTR *Args)
{
    hStatus = RegisterServiceCtrlHandlerExW(ServiceName, Control, NULL);
    if (!hStatus)
        return;
    SetStatus(SERVICE_START_PENDING, NO_ERROR);
    SetStatus(SERVICE_STOPPED, Run());
}

int wmain(int Count, WCHAR **Args)
{
    SERVICE_TABLE_ENTRYW Table[] = { { ServiceName, ServiceMain }, { NULL, NULL } };

    /* "pawvpn console" runs without the service manager, to look for faults */
    if (Count > 1 && !lstrcmpiW(Args[1], L"console"))
    {
        Console = TRUE;
        return Run();
    }
    return StartServiceCtrlDispatcherW(Table) ? 0 : GetLastError();
}
