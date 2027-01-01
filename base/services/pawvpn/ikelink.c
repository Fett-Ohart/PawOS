/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     An IKEv2 connection: brings the network, the protocol and the network card together
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "pawvpn.h"
#include <wincrypt.h>
#include "ikev2.h"
#include "ikesystem.h"

#define AUTOMATIC_TIME  4000    /* no answer for so long: try something else */
#define MAX_ROUTES      64

typedef struct _IKELINK
{
    IKE Ike;
    PTUN Tun;
    SOCKET Socket;
    WSAEVENT Arrived;
    struct sockaddr_in Server;
    char Host[PAWVPN_MAX_NAME + 1];
    BOOL Stopped, Refused;
    ULONGLONG BytesIn, BytesOut, PacketsIn, PacketsOut;
    BYTE Buffer[65536];
} IKELINK, *PIKELINK;

/* WHAT THE PROTOCOL ASKS FOR *************************************************/

static uint64_t IkeNow(void *Arg)
{
    return GetTickCount64();
}

static void IkeSend(void *Arg, int Port, const void *Data, size_t Size)
{
    PIKELINK Il = Arg;
    struct sockaddr_in To = Il->Server;

    To.sin_port = htons((u_short)Port);
    sendto(Il->Socket, Data, (int)Size, 0, (struct sockaddr *)&To, sizeof(To));
}

static void IkeDeliver(void *Arg, const void *Packet, size_t Size)
{
    PIKELINK Il = Arg;

    Il->BytesIn += Size;
    Il->PacketsIn++;
    if (Il->Tun)
        TunWrite(Il->Tun, Packet, (DWORD)Size);
}

/* The name and the password only go out after that */
static int IkeCheck(void *Arg, const uint8_t *const *Certs, const size_t *Sizes, int Count, int Kind, int Hash,
                    const void *Data, size_t Size, const void *Signature, size_t SignatureSize)
{
    PIKELINK Il = Arg;
    HCERTSTORE Store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, NULL);
    PCCERT_CONTEXT Cert = NULL;
    DWORD Error;
    int i;

    if (!Store)
        return ERROR_OUTOFMEMORY;
    /* The first one is the server's, the others lead to somebody whom we know */
    for (i = 0; i < Count; i++)
        if (!CertAddEncodedCertificateToStore(Store, X509_ASN_ENCODING, Certs[i], (DWORD)Sizes[i], CERT_STORE_ADD_ALWAYS,
                                              i ? NULL : &Cert) && !i)
            break;
    if (!Cert)
        Error = ERROR_VALIDATING_SERVER_CERT;
    else
    {
        Error = CertIsServer(Cert, Il->Host);
        if (Error == ERROR_SUCCESS && !CheckSignature(Cert, Kind, Hash, Data, Size, Signature, SignatureSize))
        {
            Say(L"the server's signature is wrong, kind %d, hash %d", Kind, Hash);
            Error = ERROR_VALIDATING_SERVER_CERT;
        }
        CertFreeCertificateContext(Cert);
    }
    CertCloseStore(Store, 0);
    return Error;
}

/* THE CONNECTION *************************************************************/

/* This PC's address on the way to the server. Only a name for this PC, it needn't be right */
static DWORD OwnAddress(const struct sockaddr_in *Server)
{
    struct sockaddr_in Mine = { 0 };
    int Size = sizeof(Mine);
    SOCKET Socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);

    if (Socket != INVALID_SOCKET)
    {
        if (connect(Socket, (struct sockaddr *)Server, sizeof(*Server)) != 0 ||
            getsockname(Socket, (struct sockaddr *)&Mine, &Size) != 0)
            Mine.sin_addr.s_addr = 0;
        closesocket(Socket);
    }
    return Mine.sin_addr.s_addr ? Mine.sin_addr.s_addr : htonl(0x0A000001);
}

static DWORD Connect(PLINK Link, PIKELINK Il)
{
    struct addrinfo Hints = { 0 }, *Found;
    struct sockaddr_in Local = { 0 };
    int Room = 1024 * 1024;

    WideCharToMultiByte(CP_UTF8, 0, Link->Info.Server, -1, Il->Host, sizeof(Il->Host), NULL, NULL);
    if (strchr(Il->Host, ':'))
        *strchr(Il->Host, ':') = 0;
    if (!Il->Host[0])
        return ERROR_BAD_PHONE_NUMBER;
    Hints.ai_family = AF_INET;
    Hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(Il->Host, NULL, &Hints, &Found) != 0)
        return PAWVPN_ERROR_NAME;
    Il->Server = *(struct sockaddr_in *)Found->ai_addr;
    Il->Server.sin_port = htons(500);
    freeaddrinfo(Found);

    Il->Socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (Il->Socket == INVALID_SOCKET)
        return WSAGetLastError();
    setsockopt(Il->Socket, SOL_SOCKET, SO_RCVBUF, (char *)&Room, sizeof(Room));
    Local.sin_family = AF_INET;
    if (bind(Il->Socket, (struct sockaddr *)&Local, sizeof(Local)) != 0 ||
        WSAEventSelect(Il->Socket, Il->Arrived, FD_READ) != 0)
        return WSAGetLastError();
    return ERROR_SUCCESS;
}

static void Receive(PIKELINK Il)
{
    struct sockaddr_in From;
    int Size, FromSize, i;

    for (i = 0; i < 256; i++)
    {
        FromSize = sizeof(From);
        ZeroMemory(&From, sizeof(From));
        Size = recvfrom(Il->Socket, (char *)Il->Buffer, sizeof(Il->Buffer), 0, (struct sockaddr *)&From, &FromSize);
        if (Size < 0)
        {
            if (WSAGetLastError() != WSAECONNRESET)
                return;
            Il->Refused = TRUE;         /* the PC is there, but nothing listens on this port */
            continue;
        }
        if (From.sin_addr.s_addr == Il->Server.sin_addr.s_addr)
            ike_input(&Il->Ike, ntohs(From.sin_port), Il->Buffer, Size);
    }
    WSASetEvent(Il->Arrived);
}

/* Waits for packets and time. FALSE: it has ended */
static BOOL Turn(PLINK Link, PIKELINK Il)
{
    HANDLE Wait[3] = { Link->Stop, Il->Arrived, NULL };
    const BYTE *Packet;
    DWORD Count = 2, Size, i;

    if (Il->Tun)
        Wait[Count++] = TunEvent(Il->Tun);
    if (WaitForMultipleObjects(Count, Wait, FALSE, 250) == WAIT_OBJECT_0)
    {
        Il->Stopped = TRUE;
        return FALSE;
    }
    WSAResetEvent(Il->Arrived);
    Receive(Il);
    if (Il->Tun)
    {
        for (i = 0; i < 256 && (Packet = TunRead(Il->Tun, &Size)); i++)
        {
            Il->BytesOut += Size;
            Il->PacketsOut++;
            if ((Packet[0] >> 4) == 4)
                ike_output(&Il->Ike, Packet, Size);
            TunReadDone(Il->Tun, Packet);
        }
        if (i == 256)
            SetEvent(TunEvent(Il->Tun));
    }
    ike_tick(&Il->Ike);
    return Il->Ike.state != IKE_DOWN;
}

static DWORD WhyDown(PIKELINK Il)
{
    if (Il->Stopped)
        return ERROR_USER_DISCONNECTION;
    if (Il->Ike.error >= 600)
        return Il->Ike.error;
    switch (Il->Ike.error)
    {
        case IKE_NO_ANSWER: return ERROR_NO_ANSWER;
        case IKE_NO_COMMON: return PAWVPN_ERROR_NO_COMMON;
        case IKE_NONSENSE: return ERROR_PPP_INVALID_PACKET;
        case IKE_BAD_CERT: return Il->Ike.cert_error;
        case IKE_FALSE_SERVER: return ERROR_VALIDATING_SERVER_CERT;
        case IKE_NO_LOGIN: return PAWVPN_ERROR_LOGIN_KIND;
        case IKE_REFUSED: return ERROR_PPP_REMOTE_TERMINATED;
        case IKE_NO_ADDRESS: return ERROR_PPP_NO_ADDRESS_ASSIGNED;
        case IKE_ENDED: return ERROR_REMOTE_DISCONNECTION;
    }
    return ERROR_DISCONNECTION;
}

/* The server says from where to where its network goes. Routes only know powers of two */
static void AddRoutes(PLINK Link, PIKELINK Il)
{
    DWORD Error = ERROR_SUCCESS, Mask, Routes = 0;
    int i;

    for (i = 0; i < Il->Ike.ranges; i++)
    {
        ULONGLONG First = Il->Ike.range[i].first, Last = Il->Ike.range[i].last, Size;

        if (!First && Last == 0xFFFFFFFF)
        {
            Mask = (Link->Info.Flags & PAWVPN_ONLY_THERE) ? TunOldMask(Il->Ike.address) : 0;
            Error = TunRoute(Il->Tun, Il->Ike.address & Mask, Mask);
            continue;
        }
        while (First <= Last && Routes++ < MAX_ROUTES)
        {
            for (Size = 1; !(First & Size) && First + 2 * Size - 1 <= Last; Size *= 2)
                ;
            Error = TunRoute(Il->Tun, htonl((DWORD)First), htonl((DWORD)(0 - Size)));
            First += Size;
        }
    }
    if (Error != ERROR_SUCCESS)
        Say(L"a route didn't work: %lu", Error);
}

DWORD Ikev2Run(PLINK Link, BOOL Automatic)
{
    PPAWVPN_LOGIN Login = (PPAWVPN_LOGIN)Link->Secret;
    PIKELINK Il = calloc(1, sizeof(*Il));
    TUN_NET Net = { 0 };
    WCHAR User[2 * PAWVPN_MAX_NAME + 4];
    DWORD Error = ERROR_OUTOFMEMORY, Began = GetTickCount(), Slow = 0, i;

    if (!Il)
        return ERROR_OUTOFMEMORY;
    Il->Socket = INVALID_SOCKET;
    Il->Arrived = WSACreateEvent();
    if (Il->Arrived == WSA_INVALID_EVENT)
        goto end;
    if (Link->SecretSize != sizeof(*Login))
    {
        Error = ERROR_AUTHENTICATION_FAILURE;
        goto end;
    }
    Login->User[PAWVPN_MAX_NAME] = Login->Domain[PAWVPN_MAX_NAME] = Login->Password[PAWVPN_MAX_NAME] = 0;

    LinkState(Link, RASCS_ConnectDevice);
    Error = Connect(Link, Il);
    if (Error != ERROR_SUCCESS)
        goto end;
    _snwprintf(User, _countof(User), L"%ls%ls%ls", Login->Domain, Login->Domain[0] ? L"\\" : L"", Login->User);
    User[_countof(User) - 1] = 0;
    if (!WideCharToMultiByte(CP_UTF8, 0, User, -1, Il->Ike.user, sizeof(Il->Ike.user), NULL, NULL))
    {
        Error = ERROR_AUTHENTICATION_FAILURE;
        goto end;
    }
    mschap_hash(Il->Ike.password_hash, (BYTE *)Login->Password, wcslen(Login->Password) * sizeof(WCHAR));
    Il->Ike.local = OwnAddress(&Il->Server);
    Il->Ike.arg = Il;
    Il->Ike.send = IkeSend;
    Il->Ike.deliver = IkeDeliver;
    Il->Ike.now = IkeNow;
    Il->Ike.check = IkeCheck;
    ike_begin(&Il->Ike);
    while (Il->Ike.state != IKE_UP)
    {
        int Was = Il->Ike.state;

        if (!Turn(Link, Il))
        {
            Error = WhyDown(Il);
            goto end;
        }
        if (Was == IKE_HELLO && Il->Ike.state == IKE_LOGIN)
            LinkState(Link, RASCS_Authenticate);
        if (Il->Ike.state == IKE_HELLO &&
            Automatic && (Il->Refused || GetTickCount() - Began > AUTOMATIC_TIME))
        {
            Error = ERROR_NO_ANSWER;
            goto end;
        }
    }
    LinkState(Link, RASCS_Authenticated);

    Net.Address = Il->Ike.address;
    Net.Mask = ~0u;
    Net.Mtu = IKE_MTU;
    for (i = 0; i < 2; i++)
        if (Il->Ike.dns[i])
            Net.Dns[Net.DnsCount++] = Il->Ike.dns[i];
    Error = TunOpen(&Il->Tun, Link->Info.Entry, &Link->Info.Adapter, &Net);
    if (Error != ERROR_SUCCESS)
        goto end;
    TunKeepServer(Il->Tun, Il->Server.sin_addr.s_addr);
    AddRoutes(Link, Il);
    TunReady(Il->Tun);
    LinkUp(Link, Net.Address, Il->Server.sin_addr.s_addr);

    while (Turn(Link, Il))
    {
        if (GetTickCount() - Slow < 1000)
            continue;
        Slow = GetTickCount();
        EnterCriticalSection(&LinkLock);
        Link->Info.BytesIn = Il->BytesIn;
        Link->Info.BytesOut = Il->BytesOut;
        Link->Info.PacketsIn = Il->PacketsIn;
        Link->Info.PacketsOut = Il->PacketsOut;
        Link->Info.SinceContact = (DWORD)((GetTickCount64() - Il->Ike.heard) / 1000);
        LeaveCriticalSection(&LinkLock);
        TunKeepServer(Il->Tun, Il->Server.sin_addr.s_addr);
    }
    Error = WhyDown(Il);

end:
    if (Il->Ike.now)
        ike_end(&Il->Ike);      /* says good-bye */
    TunClose(Il->Tun);
    if (Il->Socket != INVALID_SOCKET)
        closesocket(Il->Socket);
    if (Il->Arrived != WSA_INVALID_EVENT)
        WSACloseEvent(Il->Arrived);
    Wipe(Il, sizeof(*Il));
    free(Il);
    return Error;
}
