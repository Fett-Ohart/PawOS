/*
 * PROJECT:     PawOS sharing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Start and end, the home networks, and who may talk to us
 *
 * For each network that somebody called their home there's one listening socket
 * on that card's own address, and one door in the firewall that only lets that
 * network in. When the address or the router changes, all of it closes until
 * the new network is known to be home.
 */
#include "pawshare.h"
#include <winioctl.h>
#include <drivers/pawfw/pawfw.h>

#define PORT            445
#define SITES           4       /* home networks at the same time */
#define GUESTS          32      /* connections */
#define GUESTS_EACH     8       /* from one PC */
#define STRANGERS       16      /* connections without a sign-in yet */
#define STRANGERS_EACH  6
#define HELLO_TIME      30000   /* to sign in */
#define WRITE_TIME      60000   /* for a PC that doesn't take our answer */
#define IDLE_TIME       (20 * 60000)    /* others reconnect by themselves */
#define LOOK_TIME       3000    /* looks at the network cards */

BOOLEAN WINAPI SystemFunction036(PVOID buffer, ULONG size);     /* random */

/* Never changes once it's made. Everybody who uses it holds on to it. */
typedef struct _SETTINGS {
    LONG users;
    DWORD count;
    WCHAR user[64];
    BYTE hash[16];
    SHARE shares[PAWSHARE_MAX];
} SETTINGS;

typedef struct _SITE {
    ULONG address, netmask, router;
    WCHAR key[40];
    SOCKET listener;
    HANDLE door;
    DWORD doorerror;
} SITE;

typedef struct _GUEST {
    struct _GUEST *next;
    SOCKET socket;
    ULONG from, here;
    SETTINGS *settings;
    BOOL signedin;
    DWORD since, lastword;
    volatile LONG leave;
} GUEST;

/* Who gave wrong passwords */
typedef struct _GUESSER {
    ULONG address;
    DWORD wrong, when;
} GUESSER;

static SERVICE_STATUS Status;
static SERVICE_STATUS_HANDLE Handle;
static volatile LONG Stop, Reload = 1;

static CRITICAL_SECTION Lock;   /* Guests, Guessers */
static GUEST *Guests;
static GUESSER Guessers[64];

static SETTINGS *Now;           /* only the main thread */
static SITE Sites[SITES];
static ps_config Config;

/* ---- one connection ---- */

/* 1 ready, 0 the connection has to end */
static int
Wait(GUEST *guest, BOOL write, DWORD limit)
{
    DWORD start = GetTickCount();

    while (!guest->leave && !Stop) {
        struct timeval second = { 1, 0 };
        fd_set set;
        int n;

        FD_ZERO(&set);
        FD_SET(guest->socket, &set);
        n = select(0, write ? NULL : &set, write ? &set : NULL, NULL, &second);
        if (n)
            return n > 0;
        if (GetTickCount() - start > limit)
            return 0;
        if (!guest->signedin && GetTickCount() - guest->since > HELLO_TIME)
            return 0;
    }
    return 0;
}

static int
Receive(void *me, void *to, size_t size)
{
    GUEST *guest = me;
    char *p = to;

    while (size) {
        int n = recv(guest->socket, p, (int)min(size, 1 << 20), 0);

        if (n > 0) {
            p += n;
            size -= n;
            if (!guest->signedin &&
                GetTickCount() - guest->since > HELLO_TIME)
                return -1;
        } else if (!n || WSAGetLastError() != WSAEWOULDBLOCK ||
                   !Wait(guest, FALSE, IDLE_TIME)) {
            return -1;
        }
    }
    return guest->leave || Stop ? -1 : 0;
}

static int
Send(void *me, const void *from, size_t size)
{
    GUEST *guest = me;
    const char *p = from;

    while (size) {
        int n = send(guest->socket, p, (int)min(size, 65536), 0);

        if (n > 0) {
            p += n;
            size -= n;
        } else if (WSAGetLastError() != WSAEWOULDBLOCK ||
                   !Wait(guest, TRUE, WRITE_TIME)) {
            return -1;
        }
    }
    return guest->leave || Stop ? -1 : 0;
}

static void
Random(void *me, void *to, size_t size)
{
    UNREFERENCED_PARAMETER(me);
    /* Without good random numbers nothing here is safe */
    if (!SystemFunction036(to, (ULONG)size))
        ExitProcess(1);
}

static uint64_t
Time(void *me)
{
    ULARGE_INTEGER time;
    FILETIME file;

    UNREFERENCED_PARAMETER(me);
    GetSystemTimeAsFileTime(&file);
    time.LowPart = file.dwLowDateTime;
    time.HighPart = file.dwHighDateTime;
    return time.QuadPart;
}

static int
Password(void *me, const uint16_t *user, unsigned length, uint8_t hash[16])
{
    const SETTINGS *settings = ((GUEST *)me)->settings;

    if (!length || length != wcslen(settings->user) ||
        CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, (PCWSTR)user, length,
                       settings->user, length) != CSTR_EQUAL)
        return -1;
    memcpy(hash, settings->hash, 16);
    return 0;
}

/* Three typing mistakes are free. After that every answer takes longer, up to
 * half a minute, however often that PC connects anew. */
static void
SignedIn(void *me, int good)
{
    GUEST *guest = me;
    GUESSER *guesser = &Guessers[0];
    DWORD now = GetTickCount(), wait = 0, i;

    EnterCriticalSection(&Lock);
    for (i = 0; i < 64; i++) {
        if (Guessers[i].address == guest->from) {
            guesser = &Guessers[i];
            break;
        }
        if (now - Guessers[i].when > now - guesser->when ||
            !Guessers[i].address)
            guesser = &Guessers[i];
    }
    if (guesser->address != guest->from ||
        now - guesser->when > 15 * 60000) {
        guesser->address = guest->from;
        guesser->wrong = 0;
    }
    guesser->when = now;
    if (good) {
        guesser->wrong = 0;
        guest->signedin = TRUE;
    } else {
        guesser->wrong++;
        if (guesser->wrong > 3)
            wait = min(30, 1 << min(guesser->wrong - 4, 5));
    }
    LeaveCriticalSection(&Lock);
    for (i = 0; i < wait && !guest->leave && !Stop; i++)
        Sleep(1000);
    if (wait)
        guest->since += wait * 1000;
}

static int
Share(void *me, unsigned n, ps_share *share)
{
    SETTINGS *settings = ((GUEST *)me)->settings;

    if (n >= settings->count)
        return -1;
    memset(share, 0, sizeof(*share));
    memcpy(share->name, settings->shares[n].name, sizeof(share->name));
    memcpy(share->remark, settings->shares[n].remark, sizeof(share->remark));
    share->read_only = settings->shares[n].readonly;
    share->data = &settings->shares[n];
    return 0;
}

static const ps_host Host = {
    Receive, Send, Random, Time, Password, SignedIn, Share, FileOpen, FileClose,
    FileInfo, FileRead, FileWrite, FileFlush, FileSetSize, FileSetBasic,
    FileSetDelete, FileRename, FileLock, FileList, FileSpace
};

static void
Release(SETTINGS *settings)
{
    if (settings && !InterlockedDecrement(&settings->users)) {
        SecureZeroMemory(settings, sizeof(*settings));
        free(settings);
    }
}

static DWORD WINAPI
Talk(LPVOID me)
{
    GUEST *guest = me, **p;

    ps_serve(&Config, guest);
    EnterCriticalSection(&Lock);
    for (p = &Guests; *p != guest; p = &(*p)->next)
        ;
    *p = guest->next;
    LeaveCriticalSection(&Lock);
    closesocket(guest->socket);
    Release(guest->settings);
    free(guest);
    return 0;
}

/* The router says how big the network is, and one that says "half the internet"
 * would make strangers our neighbours */
static BOOL
IsPrivate(ULONG address)
{
    ULONG host = ntohl(address);

    return host >> 24 == 10 || host >> 20 == 0xAC1 || host >> 16 == 0xC0A8 ||
           host >> 16 == 0xA9FE;
}

static void
Welcome(SITE *site)
{
    struct sockaddr_in from;
    int length = sizeof(from), all = 0, each = 0, strangers = 0, same = 0;
    SOCKET s = accept(site->listener, (struct sockaddr *)&from, &length);
    ULONG on = 1, address = from.sin_addr.s_addr;
    GUEST *guest, *other;
    HANDLE thread;

    if (s == INVALID_SOCKET)
        return;
    /* The firewall says the same, but it can be off */
    if ((address ^ site->address) & site->netmask || address == site->router ||
        address == site->address || !IsPrivate(address) || ioctlsocket(s, FIONBIO, &on)) {
        closesocket(s);
        return;
    }
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char *)&on, sizeof(on));

    guest = calloc(1, sizeof(*guest));
    EnterCriticalSection(&Lock);
    for (other = Guests; other; other = other->next) {
        all++;
        each += other->from == address;
        strangers += !other->signedin;
        same += !other->signedin && other->from == address;
    }
    if (!guest || all >= GUESTS || each >= GUESTS_EACH ||
        strangers >= STRANGERS || same >= STRANGERS_EACH) {
        LeaveCriticalSection(&Lock);
        free(guest);
        closesocket(s);
        return;
    }
    guest->socket = s;
    guest->from = address;
    guest->here = site->address;
    guest->since = GetTickCount();
    guest->settings = Now;
    InterlockedIncrement(&Now->users);
    guest->next = Guests;
    Guests = guest;
    LeaveCriticalSection(&Lock);

    thread = CreateThread(NULL, 0, Talk, guest, 0, NULL);
    if (thread) {
        CloseHandle(thread);
    } else {
        guest->leave = 1;
        Talk(guest);
    }
}

/* here 0: everybody */
static void
SendAway(ULONG here)
{
    GUEST *guest;

    EnterCriticalSection(&Lock);
    for (guest = Guests; guest; guest = guest->next)
        if (!here || guest->here == here)
            guest->leave = 1;
    LeaveCriticalSection(&Lock);
}

/* ---- the home networks ---- */

static void
CloseSite(SITE *site)
{
    if (!site->address)
        return;
    SendAway(site->address);
    closesocket(site->listener);
    if (site->door != INVALID_HANDLE_VALUE)
        CloseHandle(site->door);
    ZeroMemory(site, sizeof(*site));
}

/* Asked again at every look. The firewall closes the door when the address goes
 * away, and a renewal takes it away and brings it back in one moment. */
static void
OpenDoor(SITE *site)
{
    PAWFW_HOME_DOOR door = { site->address, site->router, PORT, IPPROTO_TCP };
    DWORD got, error = 0;

    if (site->door == INVALID_HANDLE_VALUE)
        site->door = CreateFileW(PAWFW_WIN32_NAME, GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                 OPEN_EXISTING, 0, NULL);
    if (site->door == INVALID_HANDLE_VALUE ||
        !DeviceIoControl(site->door, IOCTL_PAWFW_OPEN_HOME, &door,
                         sizeof(door), NULL, 0, &got, NULL))
        error = GetLastError();
    if (error && error != site->doorerror)
        DbgPrint("pawshare: the firewall stays shut, %lu\n", error);
    site->doorerror = error;
}

static void
OpenSite(SITE *site, const NETWORK *net)
{
    struct sockaddr_in here;
    ULONG on = 1;

    site->listener = socket(AF_INET, SOCK_STREAM, 0);
    ZeroMemory(&here, sizeof(here));
    here.sin_family = AF_INET;
    here.sin_addr.s_addr = net->address;
    here.sin_port = htons(PORT);
    if (site->listener == INVALID_SOCKET ||
        bind(site->listener, (struct sockaddr *)&here, sizeof(here)) ||
        ioctlsocket(site->listener, FIONBIO, &on) ||
        listen(site->listener, 8)) {
        DbgPrint("pawshare: can't listen, %d\n", WSAGetLastError());
        if (site->listener != INVALID_SOCKET)
            closesocket(site->listener);
        ZeroMemory(site, sizeof(*site));
        return;
    }
    site->address = net->address;
    site->netmask = net->netmask;
    site->router = net->router;
    wcscpy(site->key, net->key);
    site->door = INVALID_HANDLE_VALUE;
    OpenDoor(site);
}

static void
LookAtNetworks(void)
{
    NETWORK nets[8];
    DWORD count = Now->count && Now->user[0] ? NetworksRead(nets, 8) : 0, i, j;

    for (i = 0; i < SITES; i++) {
        SITE *site = &Sites[i];

        if (!site->address)
            continue;
        for (j = 0; j < count; j++) {
            /* A router that is just restarting has no number for a moment */
            if (nets[j].address == site->address &&
                nets[j].netmask == site->netmask &&
                nets[j].router == site->router &&
                (!nets[j].key[0] || (!wcscmp(nets[j].key, site->key) &&
                                     nets[j].home == 1)))
                break;
        }
        if (j == count)
            CloseSite(site);
        else if (nets[j].key[0])
            /* Only where we know for sure that this is home */
            OpenDoor(site);
    }
    for (j = 0; j < count; j++) {
        SITE *space = NULL;

        if (nets[j].home != 1)
            continue;
        for (i = 0; i < SITES; i++) {
            if (Sites[i].address == nets[j].address)
                break;
            if (!Sites[i].address)
                space = &Sites[i];
        }
        if (i == SITES && space)
            OpenSite(space, &nets[j]);
    }
}

static BOOL
ReadSettings(void)
{
    SETTINGS *fresh = calloc(1, sizeof(*fresh));

    if (!fresh)
        return FALSE;
    fresh->users = 1;
    fresh->count = SharesRead(fresh->shares, PAWSHARE_MAX);
    PersonRead(fresh->user);
    if (!PersonHash(fresh->hash))
        fresh->user[0] = 0;
    if (Now) {
        fresh->users = Now->users;
        if (!memcmp(fresh, Now, sizeof(*fresh))) {
            fresh->users = 1;
            Release(fresh);
            return TRUE;
        }
        fresh->users = 1;
    }
    /* Whoever is here was let in by the old rules */
    SendAway(0);
    Release(Now);
    Now = fresh;
    return TRUE;
}

static void
Run(void)
{
    DWORD looked = GetTickCount() - LOOK_TIME, i;

    while (!Stop) {
        struct timeval second = { 1, 0 };
        fd_set set;

        if (InterlockedExchange(&Reload, 0)) {
            if (!ReadSettings())
                return;
            /* Any user may start a service. Nothing shared: nothing to do */
            if (!Now->count)
                return;
            looked = GetTickCount() - LOOK_TIME;
        }
        if (GetTickCount() - looked >= LOOK_TIME) {
            LookAtNetworks();
            looked = GetTickCount();
        }
        FD_ZERO(&set);
        for (i = 0; i < SITES; i++)
            if (Sites[i].address)
                FD_SET(Sites[i].listener, &set);
        if (!set.fd_count) {
            Sleep(500);
            continue;
        }
        if (select(0, &set, NULL, NULL, &second) <= 0)
            continue;
        for (i = 0; i < SITES; i++)
            if (Sites[i].address && FD_ISSET(Sites[i].listener, &set))
                Welcome(&Sites[i]);
    }
}

/* ---- the service ---- */

static VOID
SetState(DWORD state)
{
    Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    Status.dwCurrentState = state;
    Status.dwControlsAccepted = state == SERVICE_RUNNING
        ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    Status.dwWaitHint = state == SERVICE_RUNNING ? 0 : 10000;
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
            Stop = 1;
            return NO_ERROR;
        case PAWSHARE_RELOAD:
            Reload = 1;
            return NO_ERROR;
        case SERVICE_CONTROL_INTERROGATE:
            return NO_ERROR;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

/* This PC's own number for others, always the same one */
static void
ReadGuid(void)
{
    static const WCHAR path[] =
        L"SYSTEM\\CurrentControlSet\\Services\\pawshare\\Parameters";
    DWORD size = sizeof(Config.guid), type;
    HKEY key;

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_READ |
                        KEY_WRITE, NULL, &key, NULL)) {
        Random(NULL, Config.guid, sizeof(Config.guid));
        return;
    }
    if (RegQueryValueExW(key, L"Guid", NULL, &type, Config.guid, &size) ||
        type != REG_BINARY || size != sizeof(Config.guid)) {
        Random(NULL, Config.guid, sizeof(Config.guid));
        RegSetValueExW(key, L"Guid", 0, REG_BINARY, Config.guid,
                       sizeof(Config.guid));
    }
    RegCloseKey(key);
}

static VOID WINAPI
ServiceMain(DWORD argc, LPWSTR *argv)
{
    WCHAR computer[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD length = MAX_COMPUTERNAME_LENGTH + 1, i;
    WSADATA wsa;

    UNREFERENCED_PARAMETER(argc);
    UNREFERENCED_PARAMETER(argv);
    Handle = RegisterServiceCtrlHandlerExW(PAWSHARE_SERVICE, Control, NULL);
    if (!Handle)
        return;
    SetState(SERVICE_START_PENDING);
    WSAStartup(MAKEWORD(2, 2), &wsa);
    InitializeCriticalSection(&Lock);
    if (GetComputerNameW(computer, &length))
        memcpy(Config.computer, computer, min(length, 15) * sizeof(WCHAR));
    ReadGuid();
    Config.host = &Host;
    SetState(SERVICE_RUNNING);

    Run();
    SetState(SERVICE_STOP_PENDING);
    Stop = 1;
    for (i = 0; i < SITES; i++)
        CloseSite(&Sites[i]);
    /* Files get closed properly; nobody takes longer than a second or two */
    for (i = 0; i < 80 && Guests; i++)
        Sleep(100);
    SetState(SERVICE_STOPPED);
}

int
wmain(void)
{
    static const SERVICE_TABLE_ENTRYW table[] = {
        { (LPWSTR)PAWSHARE_SERVICE, ServiceMain },
        { NULL, NULL }
    };

    return !StartServiceCtrlDispatcherW(table);
}
