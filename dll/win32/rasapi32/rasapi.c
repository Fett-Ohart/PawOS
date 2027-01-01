/*
 * PROJECT:     PawOS Remote Access
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The functions that programs call: connections, phonebook entries, sign-ins
 * COPYRIGHT:   Copyright 1998,2001 Marcus Meissner
 *              Copyright 2026 Rune Paw
 *
 * The structures grew from one Windows version to the next, and programs say with dwSize which
 * one they know. So everything is made in the form this file was built with, and as much of it
 * is handed over as the program's own size has room for.
 */

#include "rasapi32.h"
#include <rasdlg.h>

WINE_DEFAULT_DEBUG_CHANNEL(ras);

/* What a password looks like when a program asks for it. Given back, it means the kept one */
#define KEPT_PASSWORD L"****************"

static HMODULE Self;

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        Self = Instance;
        DisableThreadLibraryCalls(Instance);
    }
    return TRUE;
}

/* HELPERS ********************************************************************/

/* ANSI text to newly allocated Unicode; NULL stays NULL */
static LPWSTR Wide(LPCSTR Text)
{
    int Size;
    LPWSTR Result;

    if (!Text)
        return NULL;
    Size = MultiByteToWideChar(CP_ACP, 0, Text, -1, NULL, 0);
    Result = malloc(Size * sizeof(WCHAR));
    if (Result)
        MultiByteToWideChar(CP_ACP, 0, Text, -1, Result, Size);
    return Result;
}

static void ToAnsi(LPCWSTR From, LPSTR To, int Size)
{
    if (!WideCharToMultiByte(CP_ACP, 0, From, -1, To, Size, NULL, NULL))
        To[Size - 1] = 0;
}

static void ToWide(LPCSTR From, LPWSTR To, int Size)
{
    if (!MultiByteToWideChar(CP_ACP, 0, From, -1, To, Size))
        To[Size - 1] = 0;
}

#define A(Field) ToAnsi(From->Field, To->Field, _countof(To->Field))
#define W(Field) ToWide(From->Field, To->Field, _countof(To->Field))

/* Every known form of a structure is at least as long as Windows NT 4's and no monster */
#define SIZE_OK(Size, Type, LastOldField) \
    ((Size) >= FIELD_OFFSET(Type, LastOldField) && (Size) <= sizeof(Type) + 4096)

/* Copies as much as the program has room for, its dwSize stays */
static void Give(void *To, const void *From, DWORD Known)
{
    DWORD Size = *(DWORD *)To;

    CopyMemory((BYTE *)To + 4, (const BYTE *)From + 4, min(Size, Known) - 4);
    if (Size > Known)
        ZeroMemory((BYTE *)To + Known, Size - Known);
}

/* Lists: the size of one element is the first one's dwSize */
static DWORD GiveList(void *To, DWORD *Bytes, DWORD *Number, const void *From, DWORD Count, DWORD Known, DWORD OldSize)
{
    DWORD Size, Needed, i;

    if (!Bytes || !Number)
        return ERROR_INVALID_PARAMETER;
    *Number = Count;
    Size = To ? *(DWORD *)To : Known;
    if (Size < OldSize || Size > Known + 4096)
        return ERROR_INVALID_SIZE;
    Needed = Count * Size;
    if (*Bytes < Needed || (!To && Needed))
    {
        *Bytes = Needed;
        return ERROR_BUFFER_TOO_SMALL;
    }
    *Bytes = Needed;
    for (i = 0; i < Count; i++)
    {
        BYTE *One = (BYTE *)To + i * Size;

        *(DWORD *)One = Size;
        Give(One, (const BYTE *)From + i * Known, Known);
    }
    return ERROR_SUCCESS;
}

static LPCWSTR DeviceName(DWORD Kind)
{
    switch (Kind)
    {
        case PAWVPN_WIREGUARD: return DEVICE_WIREGUARD;
        case PAWVPN_SSTP: return DEVICE_SSTP;
        case PAWVPN_IKEV2:
        case PAWVPN_AUTOMATIC: return DEVICE_IKEV2;
    }
    return L"";
}

/* CONNECTIONS ****************************************************************/

DWORD WINAPI RasEnumConnectionsW(LPRASCONNW Connections, LPDWORD Bytes, LPDWORD Number)
{
    PPAWVPN_LINK Links;
    RASCONNW *All;
    ENTRY Entry;
    RASENTRYW *Data;
    DWORD Count, i, n = 0, Error;

    Error = GetLinks(&Links, &Count);
    if (Error != ERROR_SUCCESS)
        return Error;
    All = calloc(Count + 1, sizeof(*All));
    Data = malloc(sizeof(*Data));
    if (!All || !Data)
    {
        free(All);
        free(Data);
        free(Links);
        return ERROR_OUTOFMEMORY;
    }
    for (i = 0; i < Count; i++)
    {
        if (Links[i].State == RASCS_Disconnected)
            continue;
        All[n].dwSize = sizeof(*All);
        All[n].hrasconn = (HRASCONN)(ULONG_PTR)Links[i].Id;
        lstrcpynW(All[n].szEntryName, Links[i].Entry, _countof(All[n].szEntryName));
        lstrcpyW(All[n].szDeviceType, L"vpn");
        lstrcpyW(All[n].szDeviceName, DeviceName(Links[i].Kind));
        lstrcpynW(All[n].szPhonebook, Links[i].Phonebook, _countof(All[n].szPhonebook));
        All[n].dwSubEntry = 1;
        All[n].dwFlags = (Links[i].Flags & PAWVPN_EVERYONE) ? RASCF_AllUsers : 0;
        if (FindEntry(Links[i].Phonebook, Links[i].Entry, &Entry) == ERROR_SUCCESS &&
            ReadEntry(&Entry, Data) == ERROR_SUCCESS)
            All[n].guidEntry = Data->guidId;
        n++;
    }
    Error = GiveList(Connections, Bytes, Number, All, n, sizeof(*All), FIELD_OFFSET(RASCONNW, szDeviceType));
    free(Data);
    free(All);
    free(Links);
    return Error;
}

DWORD WINAPI RasEnumConnectionsA(LPRASCONNA Connections, LPDWORD Bytes, LPDWORD Number)
{
    RASCONNW *All, *From;
    RASCONNA *Ansi, *To;
    DWORD Size = PAWVPN_MAX_LINKS * sizeof(*All), Count, i, Error;

    All = calloc(1, Size);
    Ansi = calloc(PAWVPN_MAX_LINKS, sizeof(*Ansi));
    Error = ERROR_OUTOFMEMORY;
    if (All && Ansi)
    {
        All->dwSize = sizeof(*All);
        Error = RasEnumConnectionsW(All, &Size, &Count);
    }
    if (Error == ERROR_SUCCESS)
    {
        for (i = 0; i < Count; i++)
        {
            From = &All[i];
            To = &Ansi[i];
            To->hrasconn = From->hrasconn;
            A(szEntryName); A(szDeviceType); A(szDeviceName); A(szPhonebook);
            To->dwSubEntry = From->dwSubEntry;
            To->guidEntry = From->guidEntry;
            To->dwSessionId = From->dwSessionId;
            To->dwFlags = From->dwFlags;
            To->luid = From->luid;
        }
        Error = GiveList(Connections, Bytes, Number, Ansi, Count, sizeof(*Ansi),
                         FIELD_OFFSET(RASCONNA, szDeviceType));
    }
    free(All);
    free(Ansi);
    return Error;
}

DWORD WINAPI RasGetConnectStatusW(HRASCONN Connection, LPRASCONNSTATUSW Status)
{
    RASCONNSTATUSW Now = { sizeof(Now) };
    PPAWVPN_LINK Link;
    DWORD Error;

    if (!Status || !SIZE_OK(Status->dwSize, RASCONNSTATUSW, szPhoneNumber))
        return Status ? ERROR_INVALID_SIZE : ERROR_INVALID_PARAMETER;
    Link = malloc(sizeof(*Link));
    if (!Link)
        return ERROR_OUTOFMEMORY;
    Error = GetLink(Connection, Link);
    if (Error == ERROR_SUCCESS)
    {
        Now.rasconnstate = Link->State;
        Now.dwError = Link->Error;
        lstrcpyW(Now.szDeviceType, L"vpn");
        lstrcpyW(Now.szDeviceName, DeviceName(Link->Kind));
        lstrcpynW(Now.szPhoneNumber, Link->Server, _countof(Now.szPhoneNumber));
        Give(Status, &Now, sizeof(Now));
    }
    free(Link);
    return Error;
}

DWORD WINAPI RasGetConnectStatusA(HRASCONN Connection, LPRASCONNSTATUSA Status)
{
    RASCONNSTATUSW Now = { sizeof(Now) }, *From = &Now;
    RASCONNSTATUSA Ansi = { sizeof(Ansi) }, *To = &Ansi;
    DWORD Error;

    if (!Status || !SIZE_OK(Status->dwSize, RASCONNSTATUSA, szPhoneNumber))
        return Status ? ERROR_INVALID_SIZE : ERROR_INVALID_PARAMETER;
    Error = RasGetConnectStatusW(Connection, &Now);
    if (Error == ERROR_SUCCESS)
    {
        Ansi.rasconnstate = Now.rasconnstate;
        Ansi.dwError = Now.dwError;
        A(szDeviceType); A(szDeviceName); A(szPhoneNumber);
        Give(Status, &Ansi, sizeof(Ansi));
    }
    return Error;
}

DWORD WINAPI RasHangUpW(HRASCONN Connection)
{
    return HangUp(Connection);
}

DWORD WINAPI RasHangUpA(HRASCONN Connection)
{
    return HangUp(Connection);
}

/* Counters begin at zero again for the program that asks for it */
static struct { DWORD Id; ULONGLONG In, Out, PacketsIn, PacketsOut; } Cleared[PAWVPN_MAX_LINKS];

static int WhichCleared(DWORD Id)
{
    int i;

    for (i = 0; i < PAWVPN_MAX_LINKS; i++)
        if (Cleared[i].Id == Id)
            return i;
    return -1;
}

DWORD WINAPI RasGetConnectionStatistics(HRASCONN Connection, RAS_STATS *Stats)
{
    PPAWVPN_LINK Link;
    DWORD Error;
    int i;

    if (!Stats)
        return ERROR_INVALID_PARAMETER;
    if (Stats->dwSize < sizeof(*Stats))
        return ERROR_INVALID_SIZE;
    Link = malloc(sizeof(*Link));
    if (!Link)
        return ERROR_OUTOFMEMORY;
    Error = GetLink(Connection, Link);
    if (Error == ERROR_SUCCESS)
    {
        i = WhichCleared(Link->Id);
        if (i >= 0)
        {
            Link->BytesIn -= Cleared[i].In;
            Link->BytesOut -= Cleared[i].Out;
            Link->PacketsIn -= Cleared[i].PacketsIn;
            Link->PacketsOut -= Cleared[i].PacketsOut;
        }
        ZeroMemory((BYTE *)Stats + 4, Stats->dwSize > 4096 ? sizeof(*Stats) - 4 : Stats->dwSize - 4);
        /* These counters have 32 bits and start again from zero, in Windows too */
        Stats->dwBytesXmited = (DWORD)Link->BytesOut;
        Stats->dwBytesRcved = (DWORD)Link->BytesIn;
        Stats->dwFramesXmited = (DWORD)Link->PacketsOut;
        Stats->dwFramesRcved = (DWORD)Link->PacketsIn;
        Stats->dwBps = 100000000;
        Stats->dwConnectDuration = Link->Seconds * 1000;
    }
    free(Link);
    return Error;
}

DWORD WINAPI RasGetLinkStatistics(HRASCONN Connection, DWORD SubEntry, RAS_STATS *Stats)
{
    return SubEntry > 1 ? ERROR_INVALID_PARAMETER : RasGetConnectionStatistics(Connection, Stats);
}

DWORD WINAPI RasClearConnectionStatistics(HRASCONN Connection)
{
    static int Next;
    PPAWVPN_LINK Link = malloc(sizeof(*Link));
    DWORD Error;
    int i;

    if (!Link)
        return ERROR_OUTOFMEMORY;
    Error = GetLink(Connection, Link);
    if (Error == ERROR_SUCCESS)
    {
        i = WhichCleared(Link->Id);
        if (i < 0)
            i = Next++ % PAWVPN_MAX_LINKS;
        Cleared[i].In = Link->BytesIn;
        Cleared[i].Out = Link->BytesOut;
        Cleared[i].PacketsIn = Link->PacketsIn;
        Cleared[i].PacketsOut = Link->PacketsOut;
        Cleared[i].Id = Link->Id;
    }
    free(Link);
    return Error;
}

static void AddressText(DWORD Address, LPWSTR Text)
{
    BYTE *b = (BYTE *)&Address;

    wsprintfW(Text, L"%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

DWORD WINAPI RasGetProjectionInfoW(HRASCONN Connection, RASPROJECTION Projection, LPVOID Info, LPDWORD Size)
{
    RASPPPIPW Ip = { sizeof(Ip) };
    PPAWVPN_LINK Link;
    DWORD Error;

    if (!Size)
        return ERROR_INVALID_PARAMETER;
    if (Projection != RASP_PppIp)
        return ERROR_PROTOCOL_NOT_CONFIGURED;
    if (!Info || *Size < FIELD_OFFSET(RASPPPIPW, szServerIpAddress))
    {
        *Size = sizeof(Ip);
        return ERROR_BUFFER_TOO_SMALL;
    }
    if (!SIZE_OK(*(DWORD *)Info, RASPPPIPW, szServerIpAddress) || *(DWORD *)Info > *Size)
        return ERROR_INVALID_SIZE;
    Link = malloc(sizeof(*Link));
    if (!Link)
        return ERROR_OUTOFMEMORY;
    Error = GetLink(Connection, Link);
    if (Error == ERROR_SUCCESS && Link->State != RASCS_Connected)
        Error = ERROR_PROJECTION_NOT_COMPLETE;
    if (Error == ERROR_SUCCESS)
    {
        AddressText(Link->Address, Ip.szIpAddress);
        AddressText(Link->ServerAddress, Ip.szServerIpAddress);
        Give(Info, &Ip, sizeof(Ip));
        *Size = *(DWORD *)Info;
    }
    free(Link);
    return Error;
}

DWORD WINAPI RasGetProjectionInfoA(HRASCONN Connection, RASPROJECTION Projection, LPVOID Info, LPDWORD Size)
{
    RASPPPIPW Ip = { sizeof(Ip) }, *From = &Ip;
    RASPPPIPA Ansi = { sizeof(Ansi) }, *To = &Ansi;
    DWORD Bytes = sizeof(Ip), Error;

    if (!Size)
        return ERROR_INVALID_PARAMETER;
    if (Projection != RASP_PppIp)
        return ERROR_PROTOCOL_NOT_CONFIGURED;
    if (!Info || *Size < FIELD_OFFSET(RASPPPIPA, szServerIpAddress))
    {
        *Size = sizeof(Ansi);
        return ERROR_BUFFER_TOO_SMALL;
    }
    if (!SIZE_OK(*(DWORD *)Info, RASPPPIPA, szServerIpAddress) || *(DWORD *)Info > *Size)
        return ERROR_INVALID_SIZE;
    Error = RasGetProjectionInfoW(Connection, Projection, &Ip, &Bytes);
    if (Error == ERROR_SUCCESS)
    {
        A(szIpAddress); A(szServerIpAddress);
        Give(Info, &Ansi, sizeof(Ansi));
        *Size = *(DWORD *)Info;
    }
    return Error;
}

/* TELLING PROGRAMS ABOUT CHANGES *********************************************/

typedef struct _WATCH
{
    struct _WATCH *Next;
    HRASCONN Connection;        /* INVALID_HANDLE_VALUE: any */
    HANDLE Event;
    DWORD Flags;
} WATCH, *PWATCH;

static PWATCH Watches;
static CRITICAL_SECTION WatchLock;
static LONG WatchState;

/* Looks once a second. Asking a service that doesn't run costs nothing, and starts nothing */
static DWORD WINAPI WatchThread(LPVOID Parameter)
{
    PPAWVPN_LINK Links;
    DWORD Before[PAWVPN_MAX_LINKS] = { 0 }, Now[PAWVPN_MAX_LINKS], Count, i, j;
    PWATCH Watch;
    BOOL First = TRUE;

    for (;; Sleep(1000))
    {
        if (GetLinks(&Links, &Count) != ERROR_SUCCESS)
            continue;
        ZeroMemory(Now, sizeof(Now));
        for (i = 0; i < Count && i < PAWVPN_MAX_LINKS; i++)
            if (Links[i].State == RASCS_Connected)
                Now[i] = Links[i].Id;
        free(Links);
        EnterCriticalSection(&WatchLock);
        for (i = 0; i < 2 * PAWVPN_MAX_LINKS && !First; i++)
        {
            BOOL New = i >= PAWVPN_MAX_LINKS;
            DWORD Id = New ? Now[i - PAWVPN_MAX_LINKS] : Before[i], *Other = New ? Before : Now;

            for (j = 0; j < PAWVPN_MAX_LINKS && Id; j++)
                if (Other[j] == Id)
                    Id = 0;
            for (Watch = Watches; Watch && Id; Watch = Watch->Next)
                if ((Watch->Flags & (New ? RASCN_Connection : RASCN_Disconnection)) &&
                    (Watch->Connection == INVALID_HANDLE_VALUE || (DWORD)(ULONG_PTR)Watch->Connection == Id))
                    SetEvent(Watch->Event);
        }
        LeaveCriticalSection(&WatchLock);
        CopyMemory(Before, Now, sizeof(Now));
        First = FALSE;
    }
    return 0;
}

DWORD WINAPI RasConnectionNotificationW(HRASCONN Connection, HANDLE Event, DWORD Flags)
{
    HMODULE Module;
    HANDLE Thread;
    PWATCH Watch;

    if (!Connection || !Event)
        return ERROR_INVALID_PARAMETER;
    if (InterlockedCompareExchange(&WatchState, 1, 0) == 0)
    {
        InitializeCriticalSection(&WatchLock);
        /* The thread stays, so this DLL has to as well */
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           (LPCWSTR)WatchThread, &Module);
        Thread = CreateThread(NULL, 0, WatchThread, NULL, 0, NULL);
        if (Thread)
            CloseHandle(Thread);
        InterlockedExchange(&WatchState, 2);
    }
    while (InterlockedCompareExchange(&WatchState, 2, 2) != 2)
        Sleep(1);
    Watch = calloc(1, sizeof(*Watch));
    if (!Watch)
        return ERROR_OUTOFMEMORY;
    Watch->Connection = Connection;
    Watch->Event = Event;
    Watch->Flags = Flags;
    EnterCriticalSection(&WatchLock);
    Watch->Next = Watches;
    Watches = Watch;
    LeaveCriticalSection(&WatchLock);
    return ERROR_SUCCESS;
}

DWORD WINAPI RasConnectionNotificationA(HRASCONN Connection, HANDLE Event, DWORD Flags)
{
    return RasConnectionNotificationW(Connection, Event, Flags);
}

/* DIALLING *******************************************************************/

typedef VOID (WINAPI *DIALFUNC)(UINT, RASCONNSTATE, DWORD);
typedef VOID (WINAPI *DIALFUNC1)(HRASCONN, UINT, RASCONNSTATE, DWORD, DWORD);
typedef DWORD (WINAPI *DIALFUNC2)(ULONG_PTR, DWORD, HRASCONN, UINT, RASCONNSTATE, DWORD, DWORD);

typedef struct _DIALING
{
    HRASCONN Connection;
    DWORD Type;
    LPVOID Notifier;
    UINT Message;
    ULONG_PTR CallbackId;
    BOOL Quiet;                 /* the program doesn't want to hear more */
} DIALING, *PDIALING;

static void Tell(PDIALING Dialing, DWORD State, DWORD Error)
{
    if (!Dialing->Notifier || Dialing->Quiet)
        return;
    switch (Dialing->Type)
    {
        case 0:
            ((DIALFUNC)Dialing->Notifier)(Dialing->Message, State, Error);
            break;
        case 1:
            ((DIALFUNC1)Dialing->Notifier)(Dialing->Connection, Dialing->Message, State, Error, 0);
            break;
        case 2:
            if (!((DIALFUNC2)Dialing->Notifier)(Dialing->CallbackId, 1, Dialing->Connection, Dialing->Message,
                                                State, Error, 0))
                Dialing->Quiet = TRUE;
            break;
        case 0xFFFFFFFF:
            SendMessageW((HWND)Dialing->Notifier, Dialing->Message, State, Error);
            break;
    }
}

/* Until the connection is up or has failed */
static DWORD Follow(PDIALING Dialing)
{
    PPAWVPN_LINK Link = malloc(sizeof(*Link));
    DWORD State = ~0u, Last = RASCS_OpenPort, Error;

    if (!Link)
        return ERROR_OUTOFMEMORY;
    for (;; Sleep(50))
    {
        Error = GetLink(Dialing->Connection, Link);
        if (Error == ERROR_SERVICE_NOT_ACTIVE || Error == ERROR_INVALID_HANDLE)
        {
            /* Hung up, or the service is gone */
            Error = ERROR_USER_DISCONNECTION;
            Tell(Dialing, RASCS_Disconnected, Error);
            break;
        }
        if (Error != ERROR_SUCCESS)
            continue;
        if (Link->State == RASCS_Disconnected)
        {
            Error = Link->Error ? Link->Error : ERROR_DISCONNECTION;
            Tell(Dialing, Error == ERROR_USER_DISCONNECTION ? RASCS_Disconnected : Last, Error);
            break;
        }
        if (Link->State != State)
        {
            State = Last = Link->State;
            Tell(Dialing, State, 0);
        }
        if (State == RASCS_Connected)
            break;
    }
    free(Link);
    return Error;
}

static DWORD WINAPI DialThread(LPVOID Parameter)
{
    Follow(Parameter);
    free(Parameter);
    FreeLibraryAndExitThread(Self, 0);
    return 0;
}

static BOOL SamePassword(LPCWSTR Text)
{
    return !lstrcmpW(Text, KEPT_PASSWORD);
}

DWORD WINAPI RasDialW(LPRASDIALEXTENSIONS Extensions, LPCWSTR Phonebook, LPRASDIALPARAMSW Params,
                      DWORD NotifierType, LPVOID Notifier, LPHRASCONN Connection)
{
    PPAWVPN_REQUEST Request;
    PPAWVPN_ANSWER Answer;
    PDIALING Dialing;
    PPAWVPN_LOGIN Login;
    ENTRY Entry;
    HMODULE Module;
    HANDLE Thread;
    DWORD Error;

    TRACE("(%p,%s,%p,%lx,%p,%p)\n", Extensions, debugstr_w(Phonebook), Params, NotifierType, Notifier, Connection);

    if (!Params || !Connection)
        return ERROR_INVALID_PARAMETER;
    if (!SIZE_OK(Params->dwSize, RASDIALPARAMSW, dwSubEntry))
        return ERROR_INVALID_SIZE;
    if (Notifier && NotifierType > 2 && NotifierType != 0xFFFFFFFF)
        return ERROR_INVALID_PARAMETER;
    if (!Params->szEntryName[0])
        return ERROR_CANNOT_FIND_PHONEBOOK_ENTRY;
    Error = FindEntry(Phonebook, Params->szEntryName, &Entry);
    if (Error != ERROR_SUCCESS)
        return Error;

    Request = calloc(1, sizeof(*Request));
    Answer = calloc(1, sizeof(*Answer));
    Dialing = calloc(1, sizeof(*Dialing));
    if (!Request || !Answer || !Dialing)
    {
        Error = ERROR_OUTOFMEMORY;
        goto end;
    }
    Request->Command = PAWVPN_DIAL;
    Request->Kind = EntryKind(&Entry);
    if (!Request->Kind)
    {
        Error = ERROR_DEVICETYPE_DOES_NOT_EXIST;
        goto end;
    }
    if (Entry.Everyone)
        Request->Flags |= PAWVPN_EVERYONE;
    if (!GetNumber(&Entry, L"IpPrioritizeRemote", 1))
        Request->Flags |= PAWVPN_ONLY_THERE;
    lstrcpynW(Request->Entry, Entry.Name, _countof(Request->Entry));
    lstrcpynW(Request->Phonebook, Entry.Phonebook, _countof(Request->Phonebook));
    if (Params->szPhoneNumber[0])
        lstrcpynW(Request->Server, Params->szPhoneNumber, _countof(Request->Server));
    else
        GetText(&Entry, L"PhoneNumber", Request->Server, _countof(Request->Server));
    if (Request->Kind != PAWVPN_WIREGUARD && Params->szUserName[0] && !SamePassword(Params->szPassword))
    {
        Login = (PPAWVPN_LOGIN)Request->Secret;
        lstrcpynW(Login->User, Params->szUserName, _countof(Login->User));
        lstrcpynW(Login->Password, Params->szPassword, _countof(Login->Password));
        lstrcpynW(Login->Domain, Params->szDomain, _countof(Login->Domain));
        Request->SecretSize = sizeof(*Login);
    }

    Error = AskService(Request, Answer, TRUE);
    if (Error == ERROR_ALREADY_EXISTS)
        Error = ERROR_DIAL_ALREADY_IN_PROGRESS;
    if (Error != ERROR_SUCCESS)
        goto end;
    *Connection = (HRASCONN)(ULONG_PTR)Answer->Id;
    Dialing->Connection = *Connection;
    Dialing->Type = NotifierType;
    Dialing->Notifier = Notifier;
    Dialing->Message = WM_RASDIALEVENT;
    if (NotifierType == 0xFFFFFFFF && Notifier)
    {
        UINT Registered = RegisterWindowMessageA(RASDIALEVENT);
        if (Registered)
            Dialing->Message = Registered;
    }
    if (Params->dwSize >= FIELD_OFFSET(RASDIALPARAMSW, dwCallbackId) + sizeof(Params->dwCallbackId))
        Dialing->CallbackId = Params->dwCallbackId;

    if (!Notifier)
    {
        Error = Follow(Dialing);
        goto end;
    }
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)DialThread, &Module))
    {
        Error = GetLastError();
        goto end;
    }
    Thread = CreateThread(NULL, 0, DialThread, Dialing, 0, NULL);
    if (Thread)
    {
        CloseHandle(Thread);
        Dialing = NULL;
    }
    else
    {
        Error = GetLastError();
        FreeLibrary(Module);
        HangUp(*Connection);
    }

end:
    if (Request)
        SecureZeroMemory(Request, sizeof(*Request));
    free(Request);
    free(Answer);
    free(Dialing);
    return Error;
}

static void DialParamsToW(const RASDIALPARAMSA *From, RASDIALPARAMSW *To)
{
    ZeroMemory(To, sizeof(*To));
    To->dwSize = sizeof(*To);
    W(szEntryName); W(szPhoneNumber); W(szCallbackNumber); W(szUserName); W(szPassword); W(szDomain);
    if (From->dwSize >= sizeof(*From))
    {
        To->dwSubEntry = From->dwSubEntry;
        To->dwCallbackId = From->dwCallbackId;
    }
}

DWORD WINAPI RasDialA(LPRASDIALEXTENSIONS Extensions, LPCSTR Phonebook, LPRASDIALPARAMSA Params,
                      DWORD NotifierType, LPVOID Notifier, LPHRASCONN Connection)
{
    RASDIALPARAMSW *ParamsW;
    LPWSTR PhonebookW;
    DWORD Error;

    if (!Params)
        return ERROR_INVALID_PARAMETER;
    if (!SIZE_OK(Params->dwSize, RASDIALPARAMSA, dwSubEntry))
        return ERROR_INVALID_SIZE;
    ParamsW = malloc(sizeof(*ParamsW));
    if (!ParamsW)
        return ERROR_OUTOFMEMORY;
    DialParamsToW(Params, ParamsW);
    PhonebookW = Wide(Phonebook);
    Error = RasDialW(Extensions, PhonebookW, ParamsW, NotifierType, Notifier, Connection);
    SecureZeroMemory(ParamsW, sizeof(*ParamsW));
    free(ParamsW);
    free(PhonebookW);
    return Error;
}

/* SIGN-INS *******************************************************************/

/* The kept one without its password */
static BOOL KeptLogin(const ENTRY *Entry, PPAWVPN_LOGIN Login)
{
    PPAWVPN_REQUEST Request = calloc(1, sizeof(*Request));
    PPAWVPN_ANSWER Answer = calloc(1, sizeof(*Answer));
    BOOL Ok = FALSE;

    ZeroMemory(Login, sizeof(*Login));
    if (Request && Answer)
    {
        Request->Command = PAWVPN_SHOW;
        Request->Kind = EntryKind(Entry);
        Request->Flags = Entry->Everyone ? PAWVPN_EVERYONE : 0;
        lstrcpynW(Request->Entry, Entry->Name, _countof(Request->Entry));
        Ok = Request->Kind != PAWVPN_WIREGUARD && AskService(Request, Answer, TRUE) == ERROR_SUCCESS;
        if (Ok)
            CopyMemory(Login, Answer->Text, sizeof(*Login));
    }
    free(Request);
    free(Answer);
    return Ok;
}

DWORD WINAPI RasGetEntryDialParamsW(LPCWSTR Phonebook, LPRASDIALPARAMSW Params, LPBOOL HasPassword)
{
    PAWVPN_LOGIN Login;
    ENTRY Entry;
    DWORD Error;

    if (!Params || !HasPassword)
        return ERROR_INVALID_PARAMETER;
    if (!SIZE_OK(Params->dwSize, RASDIALPARAMSW, dwSubEntry))
        return ERROR_INVALID_SIZE;
    Error = FindEntry(Phonebook, Params->szEntryName, &Entry);
    if (Error != ERROR_SUCCESS)
        return Error;
    Params->szPhoneNumber[0] = Params->szCallbackNumber[0] = Params->szPassword[0] = 0;
    *HasPassword = KeptLogin(&Entry, &Login);
    if (*HasPassword)
    {
        lstrcpynW(Params->szUserName, Login.User, _countof(Params->szUserName));
        lstrcpynW(Params->szDomain, Login.Domain, _countof(Params->szDomain));
        lstrcpyW(Params->szPassword, KEPT_PASSWORD);
    }
    else
    {
        GetText(&Entry, L"PawUser", Params->szUserName, _countof(Params->szUserName));
        GetText(&Entry, L"PawDomain", Params->szDomain, _countof(Params->szDomain));
    }
    return ERROR_SUCCESS;
}

DWORD WINAPI RasGetEntryDialParamsA(LPCSTR Phonebook, LPRASDIALPARAMSA Params, LPBOOL HasPassword)
{
    RASDIALPARAMSW *From;
    RASDIALPARAMSA *To = Params;
    LPWSTR PhonebookW;
    DWORD Error;

    if (!Params || !HasPassword)
        return ERROR_INVALID_PARAMETER;
    if (!SIZE_OK(Params->dwSize, RASDIALPARAMSA, dwSubEntry))
        return ERROR_INVALID_SIZE;
    From = calloc(1, sizeof(*From));
    if (!From)
        return ERROR_OUTOFMEMORY;
    From->dwSize = sizeof(*From);
    ToWide(Params->szEntryName, From->szEntryName, _countof(From->szEntryName));
    PhonebookW = Wide(Phonebook);
    Error = RasGetEntryDialParamsW(PhonebookW, From, HasPassword);
    if (Error == ERROR_SUCCESS)
    {
        A(szPhoneNumber); A(szCallbackNumber); A(szUserName); A(szPassword); A(szDomain);
    }
    free(PhonebookW);
    free(From);
    return Error;
}

static DWORD StoreLogin(const ENTRY *Entry, LPCWSTR User, LPCWSTR Password, LPCWSTR Domain, BOOL Remove)
{
    PAWVPN_LOGIN Login;
    DWORD Error;

    if (EntryKind(Entry) == PAWVPN_WIREGUARD)
        return ERROR_SUCCESS;   /* has a file instead, which must not be lost */
    if (User)
        SetText(Entry, L"PawUser", User);
    if (Domain)
        SetText(Entry, L"PawDomain", Domain);
    if (Remove)
        return KeepSecret(Entry->Name, Entry->Everyone, NULL, 0);
    if (!Password || SamePassword(Password))
        return ERROR_SUCCESS;
    ZeroMemory(&Login, sizeof(Login));
    if (User)
        lstrcpynW(Login.User, User, _countof(Login.User));
    else
        GetText(Entry, L"PawUser", Login.User, _countof(Login.User));
    if (Domain)
        lstrcpynW(Login.Domain, Domain, _countof(Login.Domain));
    else
        GetText(Entry, L"PawDomain", Login.Domain, _countof(Login.Domain));
    lstrcpynW(Login.Password, Password, _countof(Login.Password));
    Error = KeepSecret(Entry->Name, Entry->Everyone, &Login, sizeof(Login));
    SecureZeroMemory(&Login, sizeof(Login));
    return Error;
}

DWORD WINAPI RasSetEntryDialParamsW(LPCWSTR Phonebook, LPRASDIALPARAMSW Params, BOOL RemovePassword)
{
    ENTRY Entry;
    DWORD Error;

    if (!Params)
        return ERROR_INVALID_PARAMETER;
    if (!SIZE_OK(Params->dwSize, RASDIALPARAMSW, dwSubEntry))
        return ERROR_INVALID_SIZE;
    Error = FindEntry(Phonebook, Params->szEntryName, &Entry);
    if (Error != ERROR_SUCCESS)
        return Error;
    return StoreLogin(&Entry, Params->szUserName, Params->szPassword, Params->szDomain, RemovePassword);
}

DWORD WINAPI RasSetEntryDialParamsA(LPCSTR Phonebook, LPRASDIALPARAMSA Params, BOOL RemovePassword)
{
    RASDIALPARAMSW *ParamsW;
    LPWSTR PhonebookW;
    DWORD Error;

    if (!Params)
        return ERROR_INVALID_PARAMETER;
    if (!SIZE_OK(Params->dwSize, RASDIALPARAMSA, dwSubEntry))
        return ERROR_INVALID_SIZE;
    ParamsW = malloc(sizeof(*ParamsW));
    if (!ParamsW)
        return ERROR_OUTOFMEMORY;
    DialParamsToW(Params, ParamsW);
    PhonebookW = Wide(Phonebook);
    Error = RasSetEntryDialParamsW(PhonebookW, ParamsW, RemovePassword);
    SecureZeroMemory(ParamsW, sizeof(*ParamsW));
    free(ParamsW);
    free(PhonebookW);
    return Error;
}

DWORD WINAPI RasGetCredentialsW(LPCWSTR Phonebook, LPCWSTR Name, LPRASCREDENTIALSW Credentials)
{
    PAWVPN_LOGIN Login;
    ENTRY Entry;
    DWORD Error, Mask;

    if (!Credentials)
        return ERROR_INVALID_PARAMETER;
    if (Credentials->dwSize < sizeof(*Credentials))
        return ERROR_INVALID_SIZE;
    Error = FindEntry(Phonebook, Name, &Entry);
    if (Error != ERROR_SUCCESS)
        return Error;
    Mask = Credentials->dwMask;
    Credentials->dwMask = 0;
    if (KeptLogin(&Entry, &Login))
        Credentials->dwMask = RASCM_Password;
    else
    {
        GetText(&Entry, L"PawUser", Login.User, _countof(Login.User));
        GetText(&Entry, L"PawDomain", Login.Domain, _countof(Login.Domain));
    }
    lstrcpynW(Credentials->szUserName, Login.User, _countof(Credentials->szUserName));
    lstrcpynW(Credentials->szDomain, Login.Domain, _countof(Credentials->szDomain));
    lstrcpyW(Credentials->szPassword, Credentials->dwMask ? KEPT_PASSWORD : L"");
    if (Login.User[0])
        Credentials->dwMask |= RASCM_UserName;
    if (Login.Domain[0])
        Credentials->dwMask |= RASCM_Domain;
    Credentials->dwMask &= Mask;
    return ERROR_SUCCESS;
}

DWORD WINAPI RasGetCredentialsA(LPCSTR Phonebook, LPCSTR Name, LPRASCREDENTIALSA Credentials)
{
    RASCREDENTIALSW Wanted = { sizeof(Wanted) }, *From = &Wanted;
    RASCREDENTIALSA *To = Credentials;
    LPWSTR PhonebookW, NameW;
    DWORD Error;

    if (!Credentials)
        return ERROR_INVALID_PARAMETER;
    if (Credentials->dwSize < sizeof(*Credentials))
        return ERROR_INVALID_SIZE;
    Wanted.dwMask = Credentials->dwMask;
    PhonebookW = Wide(Phonebook);
    NameW = Wide(Name);
    Error = RasGetCredentialsW(PhonebookW, NameW, &Wanted);
    if (Error == ERROR_SUCCESS)
    {
        To->dwMask = From->dwMask;
        A(szUserName); A(szPassword); A(szDomain);
    }
    free(PhonebookW);
    free(NameW);
    return Error;
}

DWORD WINAPI RasSetCredentialsW(LPCWSTR Phonebook, LPCWSTR Name, LPRASCREDENTIALSW Credentials, BOOL Clear)
{
    ENTRY Entry;
    DWORD Error, Mask;

    if (!Credentials)
        return ERROR_INVALID_PARAMETER;
    if (Credentials->dwSize < sizeof(*Credentials))
        return ERROR_INVALID_SIZE;
    Error = FindEntry(Phonebook, Name, &Entry);
    if (Error != ERROR_SUCCESS)
        return Error;
    Mask = Credentials->dwMask;
    if (Clear)
        return StoreLogin(&Entry, (Mask & RASCM_UserName) ? L"" : NULL, NULL, (Mask & RASCM_Domain) ? L"" : NULL,
                          (Mask & RASCM_Password) != 0);
    return StoreLogin(&Entry, (Mask & RASCM_UserName) ? Credentials->szUserName : NULL,
                      (Mask & RASCM_Password) ? Credentials->szPassword : NULL,
                      (Mask & RASCM_Domain) ? Credentials->szDomain : NULL, FALSE);
}

DWORD WINAPI RasSetCredentialsA(LPCSTR Phonebook, LPCSTR Name, LPRASCREDENTIALSA Credentials, BOOL Clear)
{
    RASCREDENTIALSW Wanted = { sizeof(Wanted) }, *To = &Wanted;
    RASCREDENTIALSA *From = Credentials;
    LPWSTR PhonebookW, NameW;
    DWORD Error;

    if (!Credentials)
        return ERROR_INVALID_PARAMETER;
    if (Credentials->dwSize < sizeof(*Credentials))
        return ERROR_INVALID_SIZE;
    Wanted.dwMask = Credentials->dwMask;
    W(szUserName); W(szPassword); W(szDomain);
    PhonebookW = Wide(Phonebook);
    NameW = Wide(Name);
    Error = RasSetCredentialsW(PhonebookW, NameW, &Wanted, Clear);
    SecureZeroMemory(&Wanted, sizeof(Wanted));
    free(PhonebookW);
    free(NameW);
    return Error;
}

/* PHONEBOOK ENTRIES **********************************************************/

DWORD WINAPI RasEnumEntriesW(LPCWSTR Reserved, LPCWSTR Phonebook, LPRASENTRYNAMEW Names, LPDWORD Bytes,
                             LPDWORD Number)
{
    RASENTRYNAMEW *All;
    PENTRY Entries;
    DWORD Count, i, Error;

    Error = ListEntries(Phonebook, &Entries, &Count);
    if (Error != ERROR_SUCCESS)
        return Error;
    All = calloc(Count + 1, sizeof(*All));
    if (!All)
    {
        free(Entries);
        return ERROR_OUTOFMEMORY;
    }
    for (i = 0; i < Count; i++)
    {
        lstrcpyW(All[i].szEntryName, Entries[i].Name);
        lstrcpyW(All[i].szPhonebookPath, Entries[i].Phonebook);
        All[i].dwFlags = Entries[i].Everyone ? REN_AllUsers : REN_User;
    }
    Error = GiveList(Names, Bytes, Number, All, Count, sizeof(*All), FIELD_OFFSET(RASENTRYNAMEW, dwFlags));
    free(All);
    free(Entries);
    return Error;
}

DWORD WINAPI RasEnumEntriesA(LPCSTR Reserved, LPCSTR Phonebook, LPRASENTRYNAMEA Names, LPDWORD Bytes,
                             LPDWORD Number)
{
    LPWSTR PhonebookW = Wide(Phonebook);
    RASENTRYNAMEA *All;
    PENTRY Entries;
    DWORD Count, i, Error;

    Error = ListEntries(PhonebookW, &Entries, &Count);
    free(PhonebookW);
    if (Error != ERROR_SUCCESS)
        return Error;
    All = calloc(Count + 1, sizeof(*All));
    if (!All)
    {
        free(Entries);
        return ERROR_OUTOFMEMORY;
    }
    for (i = 0; i < Count; i++)
    {
        ToAnsi(Entries[i].Name, All[i].szEntryName, _countof(All[i].szEntryName));
        ToAnsi(Entries[i].Phonebook, All[i].szPhonebookPath, _countof(All[i].szPhonebookPath));
        All[i].dwFlags = Entries[i].Everyone ? REN_AllUsers : REN_User;
    }
    Error = GiveList(Names, Bytes, Number, All, Count, sizeof(*All), FIELD_OFFSET(RASENTRYNAMEA, dwFlags));
    free(All);
    free(Entries);
    return Error;
}

DWORD WINAPI RasValidateEntryNameW(LPCWSTR Phonebook, LPCWSTR Name)
{
    ENTRY Entry;
    DWORD Error = CheckName(Name);

    if (Error != ERROR_SUCCESS)
        return Error;
    return FindEntry(Phonebook, Name, &Entry) == ERROR_SUCCESS ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS;
}

DWORD WINAPI RasValidateEntryNameA(LPCSTR Phonebook, LPCSTR Name)
{
    LPWSTR PhonebookW = Wide(Phonebook), NameW = Wide(Name);
    DWORD Error = RasValidateEntryNameW(PhonebookW, NameW);

    free(PhonebookW);
    free(NameW);
    return Error;
}

DWORD WINAPI RasGetEntryPropertiesW(LPCWSTR Phonebook, LPCWSTR Name, LPRASENTRYW Data, LPDWORD Size,
                                    LPBYTE DeviceInfo, LPDWORD DeviceInfoSize)
{
    RASENTRYW *Now;
    ENTRY Entry;
    DWORD Error;

    if (!Size)
        return ERROR_INVALID_PARAMETER;
    if (DeviceInfoSize)
        *DeviceInfoSize = 0;
    if (!Data || *Size < FIELD_OFFSET(RASENTRYW, dwSubEntries))
    {
        *Size = sizeof(RASENTRYW);
        return ERROR_BUFFER_TOO_SMALL;
    }
    if (!SIZE_OK(Data->dwSize, RASENTRYW, dwSubEntries) || Data->dwSize > *Size)
        return ERROR_INVALID_SIZE;
    Now = calloc(1, sizeof(*Now));
    if (!Now)
        return ERROR_OUTOFMEMORY;
    Error = ERROR_SUCCESS;
    if (!Name || !*Name)
    {
        /* What a new entry starts with */
        Now->dwSize = sizeof(*Now);
        Now->dwfOptions = RASEO_RemoteDefaultGateway | RASEO_IpHeaderCompression | RASEO_ModemLights |
                          RASEO_PreviewUserPw | RASEO_ShowDialingProgress | RASEO_RequireEncryptedPw |
                          RASEO_RequireMsEncryptedPw | RASEO_RequireDataEncryption;
        Now->dwfNetProtocols = RASNP_Ip;
        Now->dwFramingProtocol = RASFP_Ppp;
        Now->dwType = RASET_Vpn;
        Now->dwEncryptionType = ET_Require;
        Now->dwVpnStrategy = VS_Default;
        lstrcpyW(Now->szDeviceType, L"vpn");
        lstrcpyW(Now->szDeviceName, DEVICE_IKEV2);
    }
    else
    {
        Error = FindEntry(Phonebook, Name, &Entry);
        if (Error == ERROR_SUCCESS)
            Error = ReadEntry(&Entry, Now);
    }
    if (Error == ERROR_SUCCESS)
    {
        Give(Data, Now, sizeof(*Now));
        *Size = Data->dwSize;
    }
    free(Now);
    return Error;
}

DWORD WINAPI RasGetEntryPropertiesA(LPCSTR Phonebook, LPCSTR Name, LPRASENTRYA Data, LPDWORD Size,
                                    LPBYTE DeviceInfo, LPDWORD DeviceInfoSize)
{
    LPWSTR PhonebookW, NameW;
    RASENTRYW *From;
    RASENTRYA *To;
    DWORD Bytes = sizeof(*From), Error;

    if (!Size)
        return ERROR_INVALID_PARAMETER;
    if (DeviceInfoSize)
        *DeviceInfoSize = 0;
    if (!Data || *Size < FIELD_OFFSET(RASENTRYA, dwSubEntries))
    {
        *Size = sizeof(RASENTRYA);
        return ERROR_BUFFER_TOO_SMALL;
    }
    if (!SIZE_OK(Data->dwSize, RASENTRYA, dwSubEntries) || Data->dwSize > *Size)
        return ERROR_INVALID_SIZE;
    From = calloc(1, sizeof(*From));
    To = calloc(1, sizeof(*To));
    PhonebookW = Wide(Phonebook);
    NameW = Wide(Name);
    Error = ERROR_OUTOFMEMORY;
    if (From && To)
    {
        From->dwSize = sizeof(*From);
        Error = RasGetEntryPropertiesW(PhonebookW, NameW, From, &Bytes, NULL, NULL);
    }
    if (Error == ERROR_SUCCESS)
    {
        /* Two stretches of numbers between the texts, laid out alike in both */
        To->dwSize = sizeof(*To);
        To->dwfOptions = From->dwfOptions;
        To->dwCountryID = From->dwCountryID;
        To->dwCountryCode = From->dwCountryCode;
        A(szAreaCode); A(szLocalPhoneNumber);
        To->ipaddr = From->ipaddr;
        To->ipaddrDns = From->ipaddrDns;
        To->ipaddrDnsAlt = From->ipaddrDnsAlt;
        To->ipaddrWins = From->ipaddrWins;
        To->ipaddrWinsAlt = From->ipaddrWinsAlt;
        To->dwfNetProtocols = From->dwfNetProtocols;
        To->dwFramingProtocol = From->dwFramingProtocol;
        A(szDeviceType); A(szDeviceName);
        To->dwDialMode = From->dwDialMode;
        To->dwIdleDisconnectSeconds = From->dwIdleDisconnectSeconds;
        To->dwType = From->dwType;
        To->dwEncryptionType = From->dwEncryptionType;
        To->dwCustomAuthKey = From->dwCustomAuthKey;
        To->guidId = From->guidId;
        To->dwVpnStrategy = From->dwVpnStrategy;
        To->dwfOptions2 = From->dwfOptions2;
        A(szDnsSuffix);
        To->dwRedialCount = From->dwRedialCount;
        To->dwRedialPause = From->dwRedialPause;
        Give(Data, To, sizeof(*To));
        *Size = Data->dwSize;
    }
    free(From);
    free(To);
    free(PhonebookW);
    free(NameW);
    return Error;
}

DWORD WINAPI RasSetEntryPropertiesW(LPCWSTR Phonebook, LPCWSTR Name, LPRASENTRYW Data, DWORD Size,
                                    LPBYTE DeviceInfo, DWORD DeviceInfoSize)
{
    RASENTRYW *New;
    ENTRY Entry;
    DWORD Error;

    if (!Data)
        return ERROR_INVALID_PARAMETER;
    if (!SIZE_OK(Data->dwSize, RASENTRYW, dwSubEntries))
        return ERROR_INVALID_SIZE;
    Error = CheckName(Name);
    if (Error != ERROR_SUCCESS)
        return Error;
    New = calloc(1, sizeof(*New));
    if (!New)
        return ERROR_OUTOFMEMORY;
    Error = FindEntry(Phonebook, Name, &Entry);
    if (Error == ERROR_SUCCESS)
        ReadEntry(&Entry, New);     /* what an older program doesn't know stays */
    else
        Error = NewEntry(Phonebook, Name, &Entry);
    if (Error == ERROR_SUCCESS)
    {
        CopyMemory(New, Data, min(Data->dwSize, sizeof(*New)));
        New->dwSize = sizeof(*New);
        Error = WriteEntry(&Entry, New);
    }
    free(New);
    return Error;
}

DWORD WINAPI RasSetEntryPropertiesA(LPCSTR Phonebook, LPCSTR Name, LPRASENTRYA Data, DWORD Size,
                                    LPBYTE DeviceInfo, DWORD DeviceInfoSize)
{
    LPWSTR PhonebookW, NameW;
    RASENTRYA *From;
    RASENTRYW *To;
    DWORD Error;

    if (!Data)
        return ERROR_INVALID_PARAMETER;
    if (!SIZE_OK(Data->dwSize, RASENTRYA, dwSubEntries))
        return ERROR_INVALID_SIZE;
    From = calloc(1, sizeof(*From));
    To = calloc(1, sizeof(*To));
    PhonebookW = Wide(Phonebook);
    NameW = Wide(Name);
    Error = ERROR_OUTOFMEMORY;
    if (From && To)
    {
        CopyMemory(From, Data, min(Data->dwSize, sizeof(*From)));
        To->dwSize = sizeof(*To);
        To->dwfOptions = From->dwfOptions;
        To->dwCountryID = From->dwCountryID;
        To->dwCountryCode = From->dwCountryCode;
        W(szAreaCode); W(szLocalPhoneNumber);
        To->ipaddr = From->ipaddr;
        To->ipaddrDns = From->ipaddrDns;
        To->ipaddrDnsAlt = From->ipaddrDnsAlt;
        To->ipaddrWins = From->ipaddrWins;
        To->ipaddrWinsAlt = From->ipaddrWinsAlt;
        To->dwfNetProtocols = From->dwfNetProtocols;
        To->dwFramingProtocol = From->dwFramingProtocol;
        W(szDeviceType); W(szDeviceName);
        To->dwDialMode = From->dwDialMode;
        To->dwIdleDisconnectSeconds = From->dwIdleDisconnectSeconds;
        To->dwType = From->dwType;
        To->dwEncryptionType = From->dwEncryptionType;
        To->dwCustomAuthKey = From->dwCustomAuthKey;
        To->guidId = From->guidId;
        To->dwVpnStrategy = From->dwVpnStrategy;
        To->dwfOptions2 = From->dwfOptions2;
        W(szDnsSuffix);
        To->dwRedialCount = From->dwRedialCount;
        To->dwRedialPause = From->dwRedialPause;
        Error = RasSetEntryPropertiesW(PhonebookW, NameW, To, sizeof(*To), NULL, 0);
    }
    free(From);
    free(To);
    free(PhonebookW);
    free(NameW);
    return Error;
}

DWORD WINAPI RasDeleteEntryW(LPCWSTR Phonebook, LPCWSTR Name)
{
    ENTRY Entry;
    DWORD Error = FindEntry(Phonebook, Name, &Entry);

    return Error == ERROR_SUCCESS ? RemoveEntry(&Entry) : Error;
}

DWORD WINAPI RasDeleteEntryA(LPCSTR Phonebook, LPCSTR Name)
{
    LPWSTR PhonebookW = Wide(Phonebook), NameW = Wide(Name);
    DWORD Error = RasDeleteEntryW(PhonebookW, NameW);

    free(PhonebookW);
    free(NameW);
    return Error;
}

DWORD WINAPI RasRenameEntryW(LPCWSTR Phonebook, LPCWSTR Name, LPCWSTR NewName)
{
    ENTRY Entry, Other;
    DWORD Error = FindEntry(Phonebook, Name, &Entry);

    if (Error != ERROR_SUCCESS)
        return Error;
    Error = CheckName(NewName);
    if (Error != ERROR_SUCCESS)
        return Error;
    if (lstrcmpiW(Name, NewName) && FindEntry(Entry.Phonebook, NewName, &Other) == ERROR_SUCCESS)
        return ERROR_ALREADY_EXISTS;
    return RenameEntry(&Entry, NewName);
}

DWORD WINAPI RasRenameEntryA(LPCSTR Phonebook, LPCSTR Name, LPCSTR NewName)
{
    LPWSTR PhonebookW = Wide(Phonebook), NameW = Wide(Name), NewNameW = Wide(NewName);
    DWORD Error = RasRenameEntryW(PhonebookW, NameW, NewNameW);

    free(PhonebookW);
    free(NameW);
    free(NewNameW);
    return Error;
}

DWORD WINAPI RasEnumDevicesW(LPRASDEVINFOW Devices, LPDWORD Bytes, LPDWORD Number)
{
    static const LPCWSTR Names[] = { DEVICE_WIREGUARD, DEVICE_IKEV2, DEVICE_SSTP };
    RASDEVINFOW All[_countof(Names)];
    DWORD i;

    ZeroMemory(All, sizeof(All));
    for (i = 0; i < _countof(Names); i++)
    {
        lstrcpyW(All[i].szDeviceType, L"vpn");
        lstrcpyW(All[i].szDeviceName, Names[i]);
    }
    return GiveList(Devices, Bytes, Number, All, _countof(Names), sizeof(All[0]), sizeof(All[0]));
}

DWORD WINAPI RasEnumDevicesA(LPRASDEVINFOA Devices, LPDWORD Bytes, LPDWORD Number)
{
    RASDEVINFOW All[4], *From;
    RASDEVINFOA Ansi[4], *To;
    DWORD Size = sizeof(All), Count, i, Error;

    ZeroMemory(Ansi, sizeof(Ansi));
    All[0].dwSize = sizeof(All[0]);
    Error = RasEnumDevicesW(All, &Size, &Count);
    if (Error != ERROR_SUCCESS)
        return Error;
    for (i = 0; i < Count; i++)
    {
        From = &All[i];
        To = &Ansi[i];
        A(szDeviceType); A(szDeviceName);
    }
    return GiveList(Devices, Bytes, Number, Ansi, Count, sizeof(Ansi[0]), sizeof(Ansi[0]));
}

/* ERRORS *********************************************************************/

DWORD WINAPI RasGetErrorStringW(UINT Error, LPWSTR Text, DWORD Size)
{
    LPCWSTR Known = ErrorText(Error);
    WCHAR Unknown[80];

    if (!Text || (!Known && (Error < RASBASE || Error > RASBASE + 300)))
        return ERROR_INVALID_PARAMETER;
    if (!Known)
    {
        wsprintfW(Unknown, L"The connection failed (error %u).", Error);
        Known = Unknown;
    }
    if ((DWORD)lstrlenW(Known) >= Size)
        return ERROR_INSUFFICIENT_BUFFER;
    lstrcpyW(Text, Known);
    return ERROR_SUCCESS;
}

DWORD WINAPI RasGetErrorStringA(UINT Error, LPSTR Text, DWORD Size)
{
    WCHAR TextW[300];
    DWORD Result = RasGetErrorStringW(Error, TextW, _countof(TextW));

    if (Result != ERROR_SUCCESS)
        return Result;
    if (!WideCharToMultiByte(CP_ACP, 0, TextW, -1, Text, Size, NULL, NULL))
        return ERROR_INSUFFICIENT_BUFFER;
    return ERROR_SUCCESS;
}

/* WINDOWS ********************************************************************/

/* rasdlg has the windows. It isn't linked, because it uses this DLL itself */
typedef BOOL (WINAPI *ENTRYDLG)(LPWSTR, LPWSTR, LPRASENTRYDLGW);

static DWORD EntryWindow(HWND Parent, LPCWSTR Phonebook, LPCWSTR Name, DWORD Flags)
{
    RASENTRYDLGW Info;
    HMODULE Module = LoadLibraryW(L"rasdlg.dll");
    ENTRYDLG Window = Module ? (ENTRYDLG)GetProcAddress(Module, "RasEntryDlgW") : NULL;
    DWORD Error = ERROR_CALL_NOT_IMPLEMENTED;

    if (Window)
    {
        ZeroMemory(&Info, sizeof(Info));
        Info.dwSize = sizeof(Info);
        Info.hwndOwner = Parent;
        Info.dwFlags = Flags;
        if (Window((LPWSTR)Phonebook, (LPWSTR)Name, &Info))
            Error = ERROR_SUCCESS;
        else
            Error = Info.dwError ? Info.dwError : ERROR_CANCELLED;
    }
    if (Module)
        FreeLibrary(Module);
    return Error;
}

DWORD WINAPI RasCreatePhonebookEntryW(HWND Parent, LPCWSTR Phonebook)
{
    return EntryWindow(Parent, Phonebook, NULL, RASEDFLAG_NewEntry);
}

DWORD WINAPI RasCreatePhonebookEntryA(HWND Parent, LPCSTR Phonebook)
{
    LPWSTR PhonebookW = Wide(Phonebook);
    DWORD Error = RasCreatePhonebookEntryW(Parent, PhonebookW);

    free(PhonebookW);
    return Error;
}

DWORD WINAPI RasEditPhonebookEntryW(HWND Parent, LPCWSTR Phonebook, LPCWSTR Name)
{
    return EntryWindow(Parent, Phonebook, Name, 0);
}

DWORD WINAPI RasEditPhonebookEntryA(HWND Parent, LPCSTR Phonebook, LPCSTR Name)
{
    LPWSTR PhonebookW = Wide(Phonebook), NameW = Wide(Name);
    DWORD Error = RasEditPhonebookEntryW(Parent, PhonebookW, NameW);

    free(PhonebookW);
    free(NameW);
    return Error;
}

/* FOR PAWOS'S OWN WINDOWS ****************************************************/

/* The first server in a WireGuard file, only to show it */
static void FindServerName(LPCSTR File, LPWSTR Server, DWORD Size)
{
    LPCSTR Line = File, End;
    CHAR Text[RAS_MaxPhoneNumber + 1];
    DWORD Length;

    Server[0] = 0;
    while (*Line)
    {
        Line += strspn(Line, " \t\r\n");
        if (!_strnicmp(Line, "Endpoint", 8))
        {
            Line += 8;
            Line += strspn(Line, " \t");
            if (*Line == '=')
            {
                Line++;
                Line += strspn(Line, " \t");
                Length = strcspn(Line, " \t\r\n#");
                if (Length < sizeof(Text))
                {
                    CopyMemory(Text, Line, Length);
                    Text[Length] = 0;
                    MultiByteToWideChar(CP_UTF8, 0, Text, -1, Server, Size);
                    return;
                }
            }
        }
        End = strchr(Line, '\n');
        if (!End)
            return;
        Line = End + 1;
    }
}

DWORD WINAPI PawRasSetWireGuard(LPCWSTR Phonebook, LPCWSTR Name, LPCSTR File, DWORD Size)
{
    RASENTRYW *Data;
    ENTRY Entry;
    LPSTR Copy;
    DWORD Error, i;
    BOOL New;

    if (!File || !Size || Size >= PAWVPN_MAX_SECRET)
        return ERROR_INVALID_PARAMETER;
    Error = CheckName(Name);
    if (Error != ERROR_SUCCESS)
        return Error;
    Data = calloc(1, sizeof(*Data));
    Copy = calloc(1, Size + 1);
    Error = ERROR_OUTOFMEMORY;
    if (Data && Copy)
    {
        CopyMemory(Copy, File, Size);
        New = FindEntry(Phonebook, Name, &Entry) != ERROR_SUCCESS;
        Error = New ? NewEntry(Phonebook, Name, &Entry) : ReadEntry(&Entry, Data);
        if (Error == ERROR_SUCCESS)
        {
            Data->dwfOptions |= RASEO_RemoteDefaultGateway | RASEO_ModemLights | RASEO_ShowDialingProgress;
            Data->dwfOptions &= ~(RASEO_PreviewUserPw | RASEO_PreviewDomain);
            Data->dwType = RASET_Vpn;
            lstrcpyW(Data->szDeviceType, L"vpn");
            lstrcpyW(Data->szDeviceName, DEVICE_WIREGUARD);
            FindServerName(Copy, Data->szLocalPhoneNumber, _countof(Data->szLocalPhoneNumber));
            Error = KeepSecret(Entry.Name, Entry.Everyone, File, Size);
            if (Error == ERROR_SUCCESS)
                Error = WriteEntry(&Entry, Data);
            if (Error != ERROR_SUCCESS && New)
                RemoveEntry(&Entry);
        }
        for (i = 0; i < Size; i++)
            ((volatile CHAR *)Copy)[i] = 0;
    }
    free(Data);
    free(Copy);
    return Error;
}

DWORD WINAPI PawRasGetKind(LPCWSTR Phonebook, LPCWSTR Name)
{
    ENTRY Entry;

    return FindEntry(Phonebook, Name, &Entry) == ERROR_SUCCESS ? EntryKind(&Entry) : 0;
}

DWORD WINAPI PawRasShow(LPCWSTR Phonebook, LPCWSTR Name, LPSTR Text, DWORD Size)
{
    PPAWVPN_REQUEST Request;
    PPAWVPN_ANSWER Answer;
    ENTRY Entry;
    DWORD Error = FindEntry(Phonebook, Name, &Entry);

    if (Error != ERROR_SUCCESS)
        return Error;
    if (EntryKind(&Entry) != PAWVPN_WIREGUARD || !Text || !Size)
        return ERROR_INVALID_PARAMETER;
    Request = calloc(1, sizeof(*Request));
    Answer = calloc(1, sizeof(*Answer));
    Error = ERROR_OUTOFMEMORY;
    if (Request && Answer)
    {
        Request->Command = PAWVPN_SHOW;
        Request->Kind = PAWVPN_WIREGUARD;
        Request->Flags = Entry.Everyone ? PAWVPN_EVERYONE : 0;
        lstrcpynW(Request->Entry, Entry.Name, _countof(Request->Entry));
        Error = AskService(Request, Answer, TRUE);
        if (Error == ERROR_SUCCESS)
        {
            Answer->Text[PAWVPN_MAX_SECRET - 1] = 0;
            lstrcpynA(Text, Answer->Text, Size);
        }
    }
    free(Request);
    free(Answer);
    return Error;
}

DWORD WINAPI PawRasGetLink(HRASCONN Connection, PPAWVPN_LINK Link)
{
    return Link ? GetLink(Connection, Link) : ERROR_INVALID_PARAMETER;
}
