/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A WireGuard connection: brings the protocol, the card and the network together
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "pawvpn.h"
#include "wgconf.h"

#define ANSWER_TIME     15000   /* how long the other side may take at first, ms */
#define WG_DEFAULT_MTU  1420

typedef struct _WGLINK
{
    WG_TUNNEL Wg;
    PTUN Tun;
    SOCKET Socket;
} WGLINK, *PWGLINK;

/* WHAT THE PROTOCOL ASKS FOR *************************************************/

static void WgSend(void *User, WG_PEER *Peer, const void *Data, size_t Size)
{
    PWGLINK Wl = User;

    sendto(Wl->Socket, Data, (int)Size, 0, (struct sockaddr *)Peer->endpoint, sizeof(struct sockaddr_in));
}

static void WgDeliver(void *User, const void *Data, size_t Size)
{
    PWGLINK Wl = User;

    if (Wl->Tun)
        TunWrite(Wl->Tun, Data, (DWORD)Size);
}

static uint64_t WgNow(void *User)
{
    return GetTickCount64();
}

static void WgStamp(void *User, uint64_t *Seconds, uint32_t *Nanoseconds)
{
    ULARGE_INTEGER Time;
    FILETIME File;

    GetSystemTimeAsFileTime(&File);
    Time.LowPart = File.dwLowDateTime;
    Time.HighPart = File.dwHighDateTime;
    *Seconds = Time.QuadPart / 10000000 - 11644473600ULL;
    *Nanoseconds = (uint32_t)(Time.QuadPart % 10000000) * 100;
}

/* THE CONNECTION *************************************************************/

static DWORD FindServer(const char *Host, unsigned Port, struct sockaddr_in *Address)
{
    struct addrinfo Hints = { 0 }, *Found;

    Hints.ai_family = AF_INET;
    Hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(Host, NULL, &Hints, &Found) != 0)
        return ERROR_HOST_UNREACHABLE;
    *Address = *(struct sockaddr_in *)Found->ai_addr;
    Address->sin_port = htons((u_short)Port);
    freeaddrinfo(Found);
    return ERROR_SUCCESS;
}

static void Receive(PWGLINK Wl)
{
    BYTE Buffer[WG_MAX_PACKET + 256];
    struct sockaddr_in From;
    int Size, FromSize, i;

    for (i = 0; i < 256; i++)
    {
        FromSize = sizeof(From);
        ZeroMemory(&From, sizeof(From));
        Size = recvfrom(Wl->Socket, (char *)Buffer, sizeof(Buffer), 0, (struct sockaddr *)&From, &FromSize);
        if (Size < 0)
        {
            /* A server that isn't there yet shows up as an error of the socket. Go on */
            if (WSAGetLastError() == WSAECONNRESET)
                continue;
            break;
        }
        wg_input(&Wl->Wg, Buffer, Size, &From, sizeof(From));
    }
}

static void SendWaiting(PWGLINK Wl)
{
    const BYTE *Packet;
    DWORD Size;
    int i;

    for (i = 0; i < 256 && (Packet = TunRead(Wl->Tun, &Size)); i++)
    {
        if (Size <= WG_MAX_PACKET)
            wg_output(&Wl->Wg, Packet, Size);
        TunReadDone(Wl->Tun, Packet);
    }
    /* More than that at once: come back right away, the event fires only once */
    if (i == 256)
        SetEvent(TunEvent(Wl->Tun));
}

static void Count(PLINK Link, PWGLINK Wl)
{
    ULONGLONG In = 0, Out = 0, Last = 0;
    DWORD i;

    for (i = 0; i < Wl->Wg.peer_count; i++)
    {
        In += Wl->Wg.peers[i].bytes_in;
        Out += Wl->Wg.peers[i].bytes_out;
        if (Wl->Wg.peers[i].last_received > Last)
            Last = Wl->Wg.peers[i].last_received;
    }
    EnterCriticalSection(&LinkLock);
    Link->Info.BytesIn = In;
    Link->Info.BytesOut = Out;
    Link->Info.SinceContact = Last ? (DWORD)((GetTickCount64() - Last) / 1000) : ~0u;
    LeaveCriticalSection(&LinkLock);
}

static BOOL Answered(PWGLINK Wl)
{
    DWORD i;

    for (i = 0; i < Wl->Wg.peer_count; i++)
        if (Wl->Wg.peers[i].handshake_time)
            return TRUE;
    return FALSE;
}

/* Waits for packets and time. FALSE: it is to end */
static BOOL Turn(PLINK Link, PWGLINK Wl, WSAEVENT Arrived)
{
    HANDLE Wait[3] = { Link->Stop, Arrived, NULL };
    DWORD Count = 2, Which;

    if (Wl->Tun)
        Wait[Count++] = TunEvent(Wl->Tun);
    Which = WaitForMultipleObjects(Count, Wait, FALSE, 100);
    if (Which == WAIT_OBJECT_0)
        return FALSE;
    WSAResetEvent(Arrived);
    Receive(Wl);
    if (Wl->Tun)
        SendWaiting(Wl);
    wg_tick(&Wl->Wg);
    return TRUE;
}

DWORD WireGuardRun(PLINK Link)
{
    WG_CONF *Conf = calloc(1, sizeof(*Conf));
    PWGLINK Wl = calloc(1, sizeof(*Wl));
    struct sockaddr_in Local = { 0 }, Server = { 0 };
    WSAEVENT Arrived = WSACreateEvent();
    DWORD Error = ERROR_OUTOFMEMORY, i, j, Began, Slow = 0;
    int Bad, Room = 1024 * 1024;
    BOOL HaveServer = FALSE;
    TUN_NET Net = { 0 };

    if (!Conf || !Wl || Arrived == WSA_INVALID_EVENT)
        goto end;
    Wl->Socket = INVALID_SOCKET;
    Bad = wg_conf_read(Conf, (const char *)Link->Secret);
    if (Bad)
    {
        Say(L"the WireGuard file isn't right, line %d", Bad);
        Error = ERROR_INVALID_DATA;
        goto end;
    }

    CopyMemory(Wl->Wg.secret, Conf->secret, WG_KEY);
    Wl->Wg.peer_count = Conf->peers;
    Wl->Wg.user = Wl;
    Wl->Wg.send = WgSend;
    Wl->Wg.deliver = WgDeliver;
    Wl->Wg.now = WgNow;
    Wl->Wg.stamp = WgStamp;
    LinkState(Link, RASCS_ConnectDevice);
    for (i = 0; i < Wl->Wg.peer_count; i++)
    {
        WG_PEER *Peer = &Wl->Wg.peers[i];
        struct sockaddr_in Address = { 0 };

        CopyMemory(Peer->key, Conf->peer[i].key, WG_KEY);
        CopyMemory(Peer->shared, Conf->peer[i].shared, WG_KEY);
        Peer->keepalive = Conf->peer[i].keepalive;
        Peer->allowed_count = Conf->peer[i].allowed_count;
        CopyMemory(Peer->allowed, Conf->peer[i].allowed, sizeof(Peer->allowed));
        if (!Conf->peer[i].host[0])
            continue;
        Error = FindServer(Conf->peer[i].host, Conf->peer[i].port, &Address);
        if (Error != ERROR_SUCCESS)
            goto end;
        CopyMemory(Peer->endpoint, &Address, sizeof(Address));
        Peer->has_endpoint = 1;
        if (!HaveServer)
            Server = Address;
        HaveServer = TRUE;
    }

    Wl->Socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (Wl->Socket == INVALID_SOCKET)
    {
        Error = WSAGetLastError();
        goto end;
    }
    setsockopt(Wl->Socket, SOL_SOCKET, SO_RCVBUF, (char *)&Room, sizeof(Room));
    Local.sin_family = AF_INET;
    Local.sin_port = htons((u_short)Conf->port);
    if (bind(Wl->Socket, (struct sockaddr *)&Local, sizeof(Local)) != 0 ||
        WSAEventSelect(Wl->Socket, Arrived, FD_READ) != 0)
    {
        Error = WSAGetLastError();
        goto end;
    }
    Error = ERROR_INVALID_DATA;
    if (!wg_begin(&Wl->Wg))
        goto end;

    /* Find out if somebody is there before anything on this PC changes */
    LinkState(Link, RASCS_Authenticate);
    wg_knock(&Wl->Wg);
    Began = GetTickCount();
    while (HaveServer && !Answered(Wl))
    {
        if (!Turn(Link, Wl, Arrived))
        {
            Error = ERROR_USER_DISCONNECTION;
            goto end;
        }
        if (GetTickCount() - Began > ANSWER_TIME)
        {
            Error = ERROR_NO_ANSWER;
            goto end;
        }
    }
    LinkState(Link, RASCS_Authenticated);

    Net.Address = Conf->address;
    Net.Mask = Conf->mask;
    Net.Mtu = Conf->mtu ? Conf->mtu : WG_DEFAULT_MTU;
    /* The protocol part takes no bigger ones */
    if (Net.Mtu > WG_MAX_PACKET - 64)
        Net.Mtu = WG_MAX_PACKET - 64;
    Net.DnsCount = Conf->dns_count;
    CopyMemory(Net.Dns, Conf->dns, sizeof(Net.Dns));
    Error = TunOpen(&Wl->Tun, Link->Info.Entry, &Link->Info.Adapter, &Net);
    if (Error != ERROR_SUCCESS)
        goto end;
    for (i = 0; i < Wl->Wg.peer_count; i++)
        if (Wl->Wg.peers[i].has_endpoint)
            TunKeepServer(Wl->Tun, ((struct sockaddr_in *)Wl->Wg.peers[i].endpoint)->sin_addr.s_addr);
    for (i = 0; i < Wl->Wg.peer_count; i++)
    {
        for (j = 0; j < Wl->Wg.peers[i].allowed_count; j++)
        {
            Error = TunRoute(Wl->Tun, Wl->Wg.peers[i].allowed[j].address, Wl->Wg.peers[i].allowed[j].mask);
            if (Error != ERROR_SUCCESS)
                Say(L"a route didn't work: %lu", Error);
        }
    }
    TunReady(Wl->Tun);
    LinkUp(Link, Net.Address, Server.sin_addr.s_addr);

    while (Turn(Link, Wl, Arrived))
    {
        if (GetTickCount() - Slow < 1000)
            continue;
        Slow = GetTickCount();
        Count(Link, Wl);
        for (i = 0; i < Wl->Wg.peer_count; i++)
            if (Wl->Wg.peers[i].has_endpoint)
                TunKeepServer(Wl->Tun, ((struct sockaddr_in *)Wl->Wg.peers[i].endpoint)->sin_addr.s_addr);
    }
    Error = ERROR_USER_DISCONNECTION;

end:
    if (Wl)
    {
        wg_end(&Wl->Wg);
        TunClose(Wl->Tun);
        if (Wl->Socket != INVALID_SOCKET)
            closesocket(Wl->Socket);
        Wipe(Wl, sizeof(*Wl));
        free(Wl);
    }
    if (Conf)
        Wipe(Conf, sizeof(*Conf));
    free(Conf);
    if (Arrived != WSA_INVALID_EVENT)
        WSACloseEvent(Arrived);
    return Error;
}

void WireGuardShow(PSTR Text, PCSTR Secret)
{
    wg_conf_redact(Text, Secret);
}
