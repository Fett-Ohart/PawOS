/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     An SSTP connection: brings TLS, the protocol and the network card together
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "pawvpn.h"
#define SECURITY_WIN32
#include <security.h>
#include <schannel.h>
#include <wincrypt.h>
#include <symcrypt.h>
#include "sstp.h"
#include "wgcrypto.h"

#ifndef SCH_USE_STRONG_CRYPTO
#define SCH_USE_STRONG_CRYPTO   0x00400000
#endif
#ifndef SECBUFFER_ALERT
#define SECBUFFER_ALERT         17
#endif

#define CONNECT_TIME    20000
#define QUEUE_SIZE      (512 * 1024)

typedef struct _SSTPLINK
{
    SST Sst;
    PTUN Tun;
    SOCKET Socket;
    WSAEVENT Arrived;
    CredHandle Cred;
    CtxtHandle Context;
    BOOL HasCred, HasContext;
    SecPkgContext_StreamSizes Sizes;
    BYTE *In;                   /* what came and isn't decrypted yet */
    DWORD InSize, InRoom;
    BYTE *Out;                  /* what the network didn't take yet */
    DWORD OutSize;
    DWORD Error;                /* TLS or the network failed */
    BOOL Closed;
    char Host[PAWVPN_MAX_NAME + 1];
    u_short Port;
    struct sockaddr_in Server;
    ULONGLONG BytesIn, BytesOut, PacketsIn, PacketsOut;
} SSTPLINK, *PSSTPLINK;

/* WHAT THE PROTOCOL ASKS FOR *************************************************/

void sst_md4(uint8_t out[16], const void *data, size_t size)
{
    SymCryptMd4(data, size, out);
}

void sst_sha1(uint8_t out[20], const void *data, size_t size)
{
    SymCryptSha1(data, size, out);
}

void sst_des(uint8_t out[8], const uint8_t key[8], const uint8_t in[8])
{
    SYMCRYPT_DES_EXPANDED_KEY Key;

    SymCryptDesExpandKey(&Key, key, 8);
    SymCryptDesEncrypt(&Key, in, out);
    SymCryptWipeKnownSize(&Key, sizeof(Key));
}

void sst_hmac256(uint8_t out[32], const void *key, size_t keysize, const void *data, size_t size)
{
    SYMCRYPT_HMAC_SHA256_EXPANDED_KEY Key;

    SymCryptHmacSha256ExpandKey(&Key, key, keysize);
    SymCryptHmacSha256(&Key, data, size, out);
    SymCryptWipeKnownSize(&Key, sizeof(Key));
}

void sst_random(void *out, size_t size)
{
    wg_random(out, size);
}

void sst_wipe(void *data, size_t size)
{
    SymCryptWipe(data, size);
}

static uint64_t SstNow(void *Arg)
{
    return GetTickCount64();
}

/* THE LINE *******************************************************************/

static void Flush(PSSTPLINK Sl)
{
    int Sent;

    while (Sl->OutSize && !Sl->Error)
    {
        Sent = send(Sl->Socket, (char *)Sl->Out, Sl->OutSize, 0);
        if (Sent <= 0)
        {
            if (WSAGetLastError() != WSAEWOULDBLOCK)
                Sl->Error = ERROR_DISCONNECTION;
            return;
        }
        Sl->OutSize -= Sent;
        memmove(Sl->Out, Sl->Out + Sent, Sl->OutSize);
    }
}

static void SstSend(void *Arg, const void *Data, size_t Size)
{
    PSSTPLINK Sl = Arg;
    BYTE *Place = Sl->Out + Sl->OutSize;
    SecBuffer Buffers[4];
    SecBufferDesc Desc = { SECBUFFER_VERSION, 4, Buffers };
    DWORD Whole = Sl->Sizes.cbHeader + (DWORD)Size + Sl->Sizes.cbTrailer;

    if (Sl->Error || !Sl->HasContext)
        return;
    /* As on any network card: if more comes than the line takes, packets get lost, and TCP goes slower */
    if (Size > Sl->Sizes.cbMaximumMessage || Sl->OutSize + Whole > QUEUE_SIZE)
        return;
    CopyMemory(Place + Sl->Sizes.cbHeader, Data, Size);
    Buffers[0].BufferType = SECBUFFER_STREAM_HEADER;
    Buffers[0].cbBuffer = Sl->Sizes.cbHeader;
    Buffers[0].pvBuffer = Place;
    Buffers[1].BufferType = SECBUFFER_DATA;
    Buffers[1].cbBuffer = (DWORD)Size;
    Buffers[1].pvBuffer = Place + Sl->Sizes.cbHeader;
    Buffers[2].BufferType = SECBUFFER_STREAM_TRAILER;
    Buffers[2].cbBuffer = Sl->Sizes.cbTrailer;
    Buffers[2].pvBuffer = Place + Sl->Sizes.cbHeader + Size;
    Buffers[3].BufferType = SECBUFFER_EMPTY;
    Buffers[3].cbBuffer = 0;
    Buffers[3].pvBuffer = NULL;
    if (EncryptMessage(&Sl->Context, 0, &Desc, 0) != SEC_E_OK)
    {
        Sl->Error = ERROR_DISCONNECTION;
        return;
    }
    Sl->OutSize += Buffers[0].cbBuffer + Buffers[1].cbBuffer + Buffers[2].cbBuffer;
    Flush(Sl);
}

static void SstDeliver(void *Arg, const void *Packet, size_t Size)
{
    PSSTPLINK Sl = Arg;

    Sl->BytesIn += Size;
    Sl->PacketsIn++;
    if (Sl->Tun)
        TunWrite(Sl->Tun, Packet, (DWORD)Size);
}

/* FALSE: nothing came */
static BOOL Fetch(PSSTPLINK Sl)
{
    int Size;

    if (Sl->InSize == Sl->InRoom)
        return FALSE;
    Size = recv(Sl->Socket, (char *)Sl->In + Sl->InSize, Sl->InRoom - Sl->InSize, 0);
    if (Size > 0)
    {
        Sl->InSize += Size;
        return TRUE;
    }
    if (Size == 0 || WSAGetLastError() != WSAEWOULDBLOCK)
        Sl->Closed = TRUE;
    return FALSE;
}

static void Decrypt(PSSTPLINK Sl)
{
    while (Sl->InSize && !Sl->Error && Sl->Sst.state != SST_DOWN)
    {
        SecBuffer Buffers[4] = { { Sl->InSize, SECBUFFER_DATA, Sl->In }, { 0, SECBUFFER_EMPTY, NULL },
                                 { 0, SECBUFFER_EMPTY, NULL }, { 0, SECBUFFER_EMPTY, NULL } };
        SecBufferDesc Desc = { SECBUFFER_VERSION, 4, Buffers };
        SECURITY_STATUS Status = DecryptMessage(&Sl->Context, &Desc, 0, NULL);
        DWORD i, Rest = 0;

        if (Status == SEC_E_INCOMPLETE_MESSAGE)
            return;
        if (Status == SEC_I_CONTEXT_EXPIRED)
        {
            Sl->Closed = TRUE;
            return;
        }
        if (Status != SEC_E_OK && Status != SEC_I_RENEGOTIATE)
        {
            Say(L"TLS: %08lx", Status);
            Sl->Error = ERROR_DISCONNECTION;
            return;
        }
        for (i = 0; i < 4; i++)
            if (Buffers[i].BufferType == SECBUFFER_DATA && Buffers[i].cbBuffer)
                sst_input(&Sl->Sst, Buffers[i].pvBuffer, Buffers[i].cbBuffer);
        for (i = 0; i < 4; i++)
            if (Buffers[i].BufferType == SECBUFFER_EXTRA)
                Rest = Buffers[i].cbBuffer;
        memmove(Sl->In, Sl->In + Sl->InSize - Rest, Rest);
        Sl->InSize = Rest;
    }
}

/* Waits for the network. FALSE: somebody wants it to end, or it took too long */
static BOOL WaitLine(PLINK Link, PSSTPLINK Sl, DWORD Began)
{
    HANDLE Wait[2] = { Link->Stop, Sl->Arrived };
    DWORD Which = WaitForMultipleObjects(2, Wait, FALSE, 500);
    WSANETWORKEVENTS Events;

    if (Which == WAIT_OBJECT_0)
    {
        Sl->Error = ERROR_USER_DISCONNECTION;
        return FALSE;
    }
    if (Which == WAIT_OBJECT_0 + 1)
        WSAEnumNetworkEvents(Sl->Socket, Sl->Arrived, &Events);
    if (GetTickCount() - Began > CONNECT_TIME)
    {
        Sl->Error = ERROR_NO_ANSWER;
        return FALSE;
    }
    return TRUE;
}

/* TLS ************************************************************************/

/* Is it the server that it says it is? The password only goes out after that */
static DWORD CheckServer(PSSTPLINK Sl)
{
    PCCERT_CONTEXT Cert = NULL;
    PCCERT_CHAIN_CONTEXT Chain = NULL;
    CERT_CHAIN_ENGINE_CONFIG Config = { sizeof(Config) };
    HCERTCHAINENGINE Engine = NULL;
    CERT_CHAIN_PARA Para = { sizeof(Para) };
    SSL_EXTRA_CERT_CHAIN_POLICY_PARA Ssl = { { sizeof(Ssl) } };
    CERT_CHAIN_POLICY_PARA Policy = { sizeof(Policy) };
    CERT_CHAIN_POLICY_STATUS Result = { sizeof(Result) };
    LPSTR Usage[] = { (LPSTR)szOID_PKIX_KP_SERVER_AUTH };
    WCHAR Host[PAWVPN_MAX_NAME + 1];
    DWORD Error;

    Error = QueryContextAttributesW(&Sl->Context, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &Cert);
    if (Error != SEC_E_OK || !Cert)
        return ERROR_VALIDATING_SERVER_CERT;
    SymCryptSha256(Cert->pbCertEncoded, Cert->cbCertEncoded, Sl->Sst.cert_hash);
    MultiByteToWideChar(CP_UTF8, 0, Sl->Host, -1, Host, _countof(Host));
    Para.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
    Para.RequestedUsage.Usage.cUsageIdentifier = 1;
    Para.RequestedUsage.Usage.rgpszUsageIdentifier = Usage;
    /* An engine of its own reads the trusted certificates afresh: one may just have been installed */
    if (!CertCreateCertificateChainEngine(&Config, &Engine))
        Engine = NULL;
    if (!CertGetCertificateChain(Engine, Cert, NULL, Cert->hCertStore, &Para, 0, NULL, &Chain))
        Error = GetLastError();
    else
    {
        Ssl.dwAuthType = AUTHTYPE_SERVER;
        Ssl.pwszServerName = Host;
        Policy.pvExtraPolicyPara = &Ssl;
        if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, Chain, &Policy, &Result))
            Error = GetLastError();
        else
            Error = Result.dwError;
        CertFreeCertificateChain(Chain);
    }
    CertFreeCertificateContext(Cert);
    if (Engine)
        CertFreeCertificateChainEngine(Engine);
    if (Error != ERROR_SUCCESS)
        Say(L"the server's certificate: %08lx", Error);
    return Error;
}

static DWORD TlsBegin(PLINK Link, PSSTPLINK Sl, DWORD Began)
{
    const DWORD Flags = ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_CONFIDENTIALITY | ISC_REQ_REPLAY_DETECT |
                        ISC_REQ_SEQUENCE_DETECT | ISC_REQ_STREAM | ISC_REQ_MANUAL_CRED_VALIDATION;
    SCHANNEL_CRED Want = { SCHANNEL_CRED_VERSION };
    SECURITY_STATUS Status;
    DWORD Got;
    BOOL First = TRUE;

    Want.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS | SCH_USE_STRONG_CRYPTO;
    Status = AcquireCredentialsHandleA(NULL, (LPSTR)UNISP_NAME_A, SECPKG_CRED_OUTBOUND, NULL, &Want, NULL, NULL,
                                       &Sl->Cred, NULL);
    if (Status != SEC_E_OK)
        return Status;
    Sl->HasCred = TRUE;
    for (;;)
    {
        SecBuffer In[2] = { { Sl->InSize, SECBUFFER_TOKEN, Sl->In }, { 0, SECBUFFER_EMPTY, NULL } };
        SecBuffer Out[2] = { { 0, SECBUFFER_TOKEN, NULL }, { 0, SECBUFFER_ALERT, NULL } };
        SecBufferDesc InDesc = { SECBUFFER_VERSION, 2, In }, OutDesc = { SECBUFFER_VERSION, 2, Out };

        Status = InitializeSecurityContextA(&Sl->Cred, First ? NULL : &Sl->Context, Sl->Host, Flags, 0, 0,
                                            First ? NULL : &InDesc, 0, First ? &Sl->Context : NULL, &OutDesc, &Got,
                                            NULL);
        if (Out[1].pvBuffer)
            FreeContextBuffer(Out[1].pvBuffer);
        if (Status == SEC_E_INCOMPLETE_MESSAGE)
        {
            while (!Fetch(Sl))
                if (Sl->Closed || !WaitLine(Link, Sl, Began))
                    return Sl->Error ? Sl->Error : PAWVPN_ERROR_NO_VPN;
            continue;
        }
        if (Status == SEC_E_OK || Status == SEC_I_CONTINUE_NEEDED)
            Sl->HasContext = TRUE;
        if (Out[0].pvBuffer)
        {
            if (Out[0].cbBuffer <= QUEUE_SIZE - Sl->OutSize)
            {
                CopyMemory(Sl->Out + Sl->OutSize, Out[0].pvBuffer, Out[0].cbBuffer);
                Sl->OutSize += Out[0].cbBuffer;
            }
            FreeContextBuffer(Out[0].pvBuffer);
            Flush(Sl);
        }
        if (Status != SEC_E_OK && Status != SEC_I_CONTINUE_NEEDED)
        {
            Say(L"TLS doesn't start: %08lx", Status);
            return PAWVPN_ERROR_NO_VPN;
        }
        if (!First)
        {
            DWORD Rest = In[1].BufferType == SECBUFFER_EXTRA ? In[1].cbBuffer : 0;

            memmove(Sl->In, Sl->In + Sl->InSize - Rest, Rest);
            Sl->InSize = Rest;
        }
        First = FALSE;
        if (Status == SEC_E_OK)
            break;
        while (!Sl->InSize && !Fetch(Sl))
            if (Sl->Closed || !WaitLine(Link, Sl, Began))
                return Sl->Error ? Sl->Error : PAWVPN_ERROR_NO_VPN;
    }
    Status = QueryContextAttributesW(&Sl->Context, SECPKG_ATTR_STREAM_SIZES, &Sl->Sizes);
    if (Status != SEC_E_OK)
        return Status;
    return CheckServer(Sl);
}

/* THE CONNECTION *************************************************************/

/* vpn.example.com, vpn.example.com:8443 */
static DWORD Connect(PLINK Link, PSSTPLINK Sl, DWORD Began)
{
    struct addrinfo Hints = { 0 }, *Found;
    WSANETWORKEVENTS Events;
    int Yes = 1;
    char *Colon;

    WideCharToMultiByte(CP_UTF8, 0, Link->Info.Server, -1, Sl->Host, sizeof(Sl->Host), NULL, NULL);
    Sl->Port = 443;
    Colon = strchr(Sl->Host, ':');
    if (Colon)
    {
        *Colon = 0;
        Sl->Port = (u_short)atoi(Colon + 1);
    }
    if (!Sl->Host[0] || !Sl->Port)
        return ERROR_BAD_PHONE_NUMBER;
    Hints.ai_family = AF_INET;
    Hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(Sl->Host, NULL, &Hints, &Found) != 0)
        return PAWVPN_ERROR_NAME;
    Sl->Server = *(struct sockaddr_in *)Found->ai_addr;
    Sl->Server.sin_port = htons(Sl->Port);
    freeaddrinfo(Found);

    Sl->Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Sl->Socket == INVALID_SOCKET)
        return WSAGetLastError();
    setsockopt(Sl->Socket, IPPROTO_TCP, TCP_NODELAY, (char *)&Yes, sizeof(Yes));
    if (WSAEventSelect(Sl->Socket, Sl->Arrived, FD_CONNECT | FD_READ | FD_WRITE | FD_CLOSE) != 0)
        return WSAGetLastError();
    if (connect(Sl->Socket, (struct sockaddr *)&Sl->Server, sizeof(Sl->Server)) == 0)
        return ERROR_SUCCESS;
    if (WSAGetLastError() != WSAEWOULDBLOCK)
        return ERROR_NO_ANSWER;
    for (;;)
    {
        HANDLE Wait[2] = { Link->Stop, Sl->Arrived };
        DWORD Which = WaitForMultipleObjects(2, Wait, FALSE, 500);

        if (Which == WAIT_OBJECT_0)
            return ERROR_USER_DISCONNECTION;
        if (Which == WAIT_OBJECT_0 + 1 && WSAEnumNetworkEvents(Sl->Socket, Sl->Arrived, &Events) == 0 &&
            (Events.lNetworkEvents & FD_CONNECT))
            return Events.iErrorCode[FD_CONNECT_BIT] ? ERROR_NO_ANSWER : ERROR_SUCCESS;
        if (GetTickCount() - Began > CONNECT_TIME)
            return ERROR_NO_ANSWER;
    }
}

static DWORD WhyDown(PSSTPLINK Sl)
{
    if (Sl->Sst.state != SST_DOWN)
        return Sl->Error ? Sl->Error : ERROR_DISCONNECTION;
    if (Sl->Sst.error >= 600)
        return Sl->Sst.error;
    switch (Sl->Sst.error)
    {
        case SST_NOT_SSTP: return PAWVPN_ERROR_NO_VPN;
        case SST_NONSENSE: return ERROR_PPP_INVALID_PACKET;
        case SST_REFUSED: return ERROR_PPP_REMOTE_TERMINATED;
        case SST_ENDED: return ERROR_REMOTE_DISCONNECTION;
        case SST_NO_LOGIN: return PAWVPN_ERROR_LOGIN_KIND;
        case SST_FALSE_SERVER: return ERROR_VALIDATING_SERVER_CERT;
        case SST_NO_ADDRESS: return ERROR_PPP_NO_ADDRESS_ASSIGNED;
        case SST_TIMEOUT: return ERROR_PPP_TIMEOUT;
    }
    return ERROR_DISCONNECTION;
}

/* Waits for packets and time. FALSE: it has ended */
static BOOL Turn(PLINK Link, PSSTPLINK Sl)
{
    HANDLE Wait[3] = { Link->Stop, Sl->Arrived, NULL };
    WSANETWORKEVENTS Events;
    const BYTE *Packet;
    DWORD Count = 2, Size, Which, i;

    if (Sl->Tun)
        Wait[Count++] = TunEvent(Sl->Tun);
    Which = WaitForMultipleObjects(Count, Wait, FALSE, 500);
    if (Which == WAIT_OBJECT_0)
    {
        Sl->Error = ERROR_USER_DISCONNECTION;
        return FALSE;
    }
    if (Which == WAIT_OBJECT_0 + 1)
        WSAEnumNetworkEvents(Sl->Socket, Sl->Arrived, &Events);
    for (i = 0; i < 64 && Fetch(Sl); i++)
        Decrypt(Sl);
    if (i == 64)
        WSASetEvent(Sl->Arrived);
    Flush(Sl);
    if (Sl->Tun)
    {
        for (i = 0; i < 256 && (Packet = TunRead(Sl->Tun, &Size)); i++)
        {
            Sl->BytesOut += Size;
            Sl->PacketsOut++;
            if ((Packet[0] >> 4) == 4)
                sst_output(&Sl->Sst, Packet, Size);
            TunReadDone(Sl->Tun, Packet);
        }
        if (i == 256)
            SetEvent(TunEvent(Sl->Tun));
    }
    sst_tick(&Sl->Sst);
    return !Sl->Error && !Sl->Closed && Sl->Sst.state != SST_DOWN;
}

/* What an address belonged to before there were masks. Windows does it the same way */
static DWORD OldMask(DWORD Address)
{
    BYTE First = *(BYTE *)&Address;

    return htonl(First < 128 ? 0xFF000000 : First < 192 ? 0xFFFF0000 : 0xFFFFFF00);
}

DWORD SstpRun(PLINK Link)
{
    PPAWVPN_LOGIN Login = (PPAWVPN_LOGIN)Link->Secret;
    PSSTPLINK Sl = calloc(1, sizeof(*Sl));
    TUN_NET Net = { 0 };
    WCHAR User[2 * PAWVPN_MAX_NAME + 4];
    DWORD Error = ERROR_OUTOFMEMORY, Began = GetTickCount(), Slow = 0, i, Mask;

    if (!Sl)
        return ERROR_OUTOFMEMORY;
    Sl->Socket = INVALID_SOCKET;
    Sl->Arrived = WSACreateEvent();
    Sl->InRoom = 128 * 1024;
    Sl->In = malloc(Sl->InRoom);
    Sl->Out = malloc(QUEUE_SIZE);
    if (!Sl->In || !Sl->Out || Sl->Arrived == WSA_INVALID_EVENT)
        goto end;
    if (Link->SecretSize != sizeof(*Login))
    {
        Error = ERROR_AUTHENTICATION_FAILURE;
        goto end;
    }
    Login->User[PAWVPN_MAX_NAME] = Login->Domain[PAWVPN_MAX_NAME] = Login->Password[PAWVPN_MAX_NAME] = 0;

    LinkState(Link, RASCS_ConnectDevice);
    Error = Connect(Link, Sl, Began);
    if (Error == ERROR_SUCCESS)
        Error = TlsBegin(Link, Sl, Began);
    if (Error != ERROR_SUCCESS)
        goto end;

    LinkState(Link, RASCS_Authenticate);
    _snwprintf(User, _countof(User), L"%ls%ls%ls", Login->Domain, Login->Domain[0] ? L"\\" : L"", Login->User);
    User[_countof(User) - 1] = 0;
    WideCharToMultiByte(CP_UTF8, 0, User, -1, Sl->Sst.user, sizeof(Sl->Sst.user), NULL, NULL);
    sst_password_hash(Sl->Sst.password_hash, (BYTE *)Login->Password, wcslen(Login->Password) * sizeof(WCHAR));
    Sl->Sst.host = Sl->Host;
    Sl->Sst.arg = Sl;
    Sl->Sst.send = SstSend;
    Sl->Sst.deliver = SstDeliver;
    Sl->Sst.now = SstNow;
    sst_begin(&Sl->Sst);
    Decrypt(Sl);                /* TLS may have brought something along already */
    while (Sl->Sst.state != SST_UP)
    {
        if (!Turn(Link, Sl))
        {
            Error = WhyDown(Sl);
            goto end;
        }
    }
    LinkState(Link, RASCS_Authenticated);

    Net.Address = Sl->Sst.address;
    Net.Mask = ~0u;
    Net.Mtu = SST_MTU;
    for (i = 0; i < 2; i++)
        if (Sl->Sst.dns[i])
            Net.Dns[Net.DnsCount++] = Sl->Sst.dns[i];
    Error = TunOpen(&Sl->Tun, Link->Info.Entry, &Link->Info.Adapter, &Net);
    if (Error != ERROR_SUCCESS)
        goto end;
    TunKeepServer(Sl->Tun, Sl->Server.sin_addr.s_addr);
    Mask = (Link->Info.Flags & PAWVPN_ONLY_THERE) ? OldMask(Net.Address) : 0;
    Error = TunRoute(Sl->Tun, Net.Address & Mask, Mask);
    if (Error != ERROR_SUCCESS)
        Say(L"a route didn't work: %lu", Error);
    TunReady(Sl->Tun);
    LinkUp(Link, Net.Address, Sl->Sst.server_address);

    while (Turn(Link, Sl))
    {
        if (GetTickCount() - Slow < 1000)
            continue;
        Slow = GetTickCount();
        EnterCriticalSection(&LinkLock);
        Link->Info.BytesIn = Sl->BytesIn;
        Link->Info.BytesOut = Sl->BytesOut;
        Link->Info.PacketsIn = Sl->PacketsIn;
        Link->Info.PacketsOut = Sl->PacketsOut;
        Link->Info.SinceContact = (DWORD)((GetTickCount64() - Sl->Sst.heard) / 1000);
        LeaveCriticalSection(&LinkLock);
        TunKeepServer(Sl->Tun, Sl->Server.sin_addr.s_addr);
    }
    Error = WhyDown(Sl);

end:
    if (!Sl->Error || Sl->Error == ERROR_USER_DISCONNECTION)
    {
        DWORD Why = Sl->Error;

        Sl->Error = 0;
        sst_end(&Sl->Sst);      /* says good-bye */
        Sl->Error = Why;
    }
    TunClose(Sl->Tun);
    if (Sl->HasContext)
        DeleteSecurityContext(&Sl->Context);
    if (Sl->HasCred)
        FreeCredentialsHandle(&Sl->Cred);
    if (Sl->Socket != INVALID_SOCKET)
        closesocket(Sl->Socket);
    if (Sl->Arrived != WSA_INVALID_EVENT)
        WSACloseEvent(Sl->Arrived);
    free(Sl->In);
    free(Sl->Out);
    Wipe(Sl, sizeof(*Sl));
    free(Sl);
    return Error;
}
