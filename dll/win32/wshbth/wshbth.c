/*
 * PROJECT:     PawOS Bluetooth for Winsock
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Two things in one file, as on Windows. For sockets: tells msafd.dll how AF_BTH sockets work, the
 *              connections themselves are \Device\RfComm (drivers/graft/bt/rfcomm_nt.c). For WSALookupServiceBegin and
 *              WSASetService: finds gadgets and their services (NS_BTH), and offers services of this PC to others.
 *              The Bluetooth service does that work, see base/services/bthserv/pipe.c.
 */

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <winioctl.h>
#include <winsock2.h>
#include <ws2spi.h>
#include <wsahelp.h>
#include <initguid.h>
#include <bthsdpdef.h>
#include <bluetoothapis.h>
#include <ws2bth.h>
#include <graft/rfcomm_tdi.h>

/* ---- Sockets ---- */

typedef struct { DWORD Authenticate, Encrypt, MtuMax, MtuMin; } CONTEXT_; /* what setsockopt said before there was anything to tell it to */

INT WINAPI WSHOpenSocket(PINT Family, PINT Type, PINT Protocol, PUNICODE_STRING Device, PVOID Context, PDWORD Events)
{
    static WCHAR Name[] = RFCOMM_DEVICE;
    CONTEXT_ *c;

    if (*Family != AF_BTH) return WSAEAFNOSUPPORT;
    if (*Type != SOCK_STREAM) return WSAESOCKTNOSUPPORT;
    if (*Protocol && *Protocol != BTHPROTO_RFCOMM) return WSAEPROTONOSUPPORT;
    if (!(c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*c)))) return WSAENOBUFS;
    c->MtuMax = RFCOMM_MAX_MTU;
    c->MtuMin = RFCOMM_MIN_MTU;
    *Protocol = BTHPROTO_RFCOMM;
    Device->Buffer = Name;
    Device->Length = sizeof(Name) - sizeof(WCHAR);
    Device->MaximumLength = sizeof(Name);
    *(CONTEXT_ **)Context = c;
    *Events = WSH_NOTIFY_BIND | WSH_NOTIFY_CLOSE;
    return NO_ERROR;
}

static INT Secure(HANDLE Address)
{
    DWORD n;
    return DeviceIoControl(Address, IOCTL_RFCOMM_SECURE, NULL, 0, NULL, 0, &n, NULL) ? NO_ERROR : WSAEACCES;
}

INT WINAPI WSHNotify(PVOID Context, SOCKET s, HANDLE Address, HANDLE Connection, DWORD Event)
{
    CONTEXT_ *c = Context;
    if (Event == WSH_NOTIFY_CLOSE) HeapFree(GetProcessHeap(), 0, c);
    else if (Event == WSH_NOTIFY_BIND && (c->Authenticate || c->Encrypt)) return Secure(Address);
    return NO_ERROR;
}

INT WINAPI WSHGetSockaddrType(PSOCKADDR Address, DWORD Length, PSOCKADDR_INFO Info)
{
    const SOCKADDR_BTH *a = (SOCKADDR_BTH *)Address;
    Info->AddressInfo = SockaddrAddressInfoNormal;
    Info->EndpointInfo = SockaddrEndpointInfoNormal;
    if (Length < sizeof(*a)) return WSAEFAULT;
    if (a->addressFamily != AF_BTH) return WSAEAFNOSUPPORT;
    if (!a->btAddr) Info->AddressInfo = SockaddrAddressInfoWildcard;
    if (!a->port || a->port == BT_PORT_ANY) Info->EndpointInfo = SockaddrEndpointInfoWildcard;
    return NO_ERROR;
}

INT WINAPI WSHGetWildcardSockaddr(PVOID Context, PSOCKADDR Address, PINT Length)
{
    if (*Length < (INT)sizeof(SOCKADDR_BTH)) return WSAEFAULT;
    ZeroMemory(Address, sizeof(SOCKADDR_BTH));
    Address->sa_family = AF_BTH;
    *Length = sizeof(SOCKADDR_BTH);
    return NO_ERROR;
}

static DWORD *Option(CONTEXT_ *c, INT Level, INT Name)
{
    if (Level != SOL_RFCOMM) return NULL;
    switch ((DWORD)Name)
    {
    case SO_BTH_AUTHENTICATE: return &c->Authenticate;
    case SO_BTH_ENCRYPT: return &c->Encrypt;
    case SO_BTH_MTU: case SO_BTH_MTU_MAX: return &c->MtuMax;
    case SO_BTH_MTU_MIN: return &c->MtuMin;
    }
    return NULL;
}

INT WINAPI WSHGetSocketInformation(PVOID Context, SOCKET s, HANDLE Address, HANDLE Connection, INT Level, INT Name, PCHAR Value, PINT Length)
{
    DWORD *o = Option(Context, Level, Name);
    if (!o) return WSAENOPROTOOPT;
    if (*Length < (INT)sizeof(*o)) return WSAEFAULT;
    CopyMemory(Value, o, sizeof(*o));
    *Length = sizeof(*o);
    return NO_ERROR;
}

INT WINAPI WSHSetSocketInformation(PVOID Context, SOCKET s, HANDLE Address, HANDLE Connection, INT Level, INT Name, PCHAR Value, INT Length)
{
    DWORD *o = Option(Context, Level, Name), v;
    if (!o) return Level == SOL_SOCKET ? NO_ERROR : WSAENOPROTOOPT; /* SO_KEEPALIVE and such: Bluetooth looks after itself */
    if (Length < (INT)sizeof(v)) return WSAEFAULT;
    CopyMemory(&v, Value, sizeof(v));
    if ((o == &((CONTEXT_ *)Context)->MtuMax || o == &((CONTEXT_ *)Context)->MtuMin) && (v < RFCOMM_MIN_MTU || v > RFCOMM_MAX_MTU)) return WSAEINVAL;
    *o = v; /* the sizes are only remembered, Linux chooses well by itself */
    if (v && Address && Address != INVALID_HANDLE_VALUE && (o == &((CONTEXT_ *)Context)->Authenticate || o == &((CONTEXT_ *)Context)->Encrypt)) return Secure(Address);
    return NO_ERROR;
}

INT WINAPI WSHIoctl(PVOID Context, SOCKET s, HANDLE Address, HANDLE Connection, DWORD Code, LPVOID In, DWORD InLength, LPVOID Out, DWORD OutLength,
                    LPDWORD Returned, LPWSAOVERLAPPED Overlapped, LPWSAOVERLAPPED_COMPLETION_ROUTINE Routine, LPBOOL NeedsCompletion)
{
    return WSAEOPNOTSUPP;
}

DWORD WINAPI WSHGetWinsockMapping(PWINSOCK_MAPPING Mapping, DWORD Length)
{
    static const DWORD Ours[] = { 2, 3, AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM, AF_BTH, SOCK_STREAM, 0 };
    if (Length >= sizeof(Ours)) CopyMemory(Mapping, Ours, sizeof(Ours));
    return sizeof(Ours);
}

DEFINE_GUID(MSAFD, 0xE70F1AA0, 0xAB8B, 0x11CF, 0x8C, 0xA3, 0x00, 0x80, 0x5F, 0x48, 0xA1, 0x92); /* PawOS's msafd.dll, as in nettcpip.inf */

INT WINAPI WSHGetProviderGuid(LPWSTR Name, LPGUID Guid)
{
    if (!Name || !Guid) return WSAEFAULT;
    *Guid = MSAFD;
    return NO_ERROR;
}

INT WINAPI WSHGetWSAProtocolInfo(LPWSTR Name, LPWSAPROTOCOL_INFOW *Info, LPDWORD Entries)
{
    static WSAPROTOCOL_INFOW i;
    if (!Name || !Info || !Entries) return WSAEFAULT;
    i.dwServiceFlags1 = XP1_GUARANTEED_DELIVERY | XP1_GUARANTEED_ORDER | XP1_GRACEFUL_CLOSE | XP1_IFS_HANDLES;
    i.dwProviderFlags = PFL_MATCHES_PROTOCOL_ZERO;
    i.ProviderId = MSAFD;
    i.iVersion = 2;
    i.iAddressFamily = AF_BTH;
    i.iMaxSockAddr = i.iMinSockAddr = sizeof(SOCKADDR_BTH);
    i.iSocketType = SOCK_STREAM;
    i.iProtocol = BTHPROTO_RFCOMM;
    lstrcpyW(i.szProtocol, L"MSAFD RfComm [Bluetooth]");
    *Info = &i;
    *Entries = 1;
    return NO_ERROR;
}

/* For EnumProtocols of Winsock 1, which never knew Bluetooth. Winsock 2 reads the catalog instead */
INT WINAPI WSHEnumProtocols(LPINT Protocols, LPWSTR Key, LPVOID Buffer, LPDWORD Length)
{
    *Length = 0;
    return 0;
}

/* ---- Finding gadgets and services ---- */

#define ROOM 32768
#define PIPE_NAME L"\\\\.\\pipe\\PawBluetooth"

typedef struct { const BYTE *p; int n; } PART;

typedef struct FOUND
{
    struct FOUND *Next;
    WCHAR Name[BLUETOOTH_MAX_NAME_SIZE];
    SOCKADDR_BTH Where;
    GUID Service;
    DWORD Flags;
    int Protocol, BlobSize;
    BYTE Blob[1];
} FOUND;

typedef struct { FOUND *First; DWORD Control; } LOOKUP;

/* Bluetooth's short names for services stand for long ones */
static const BYTE Base[] = { 0, 0, 0x10, 0, 0x80, 0, 0, 0x80, 0x5F, 0x9B, 0x34, 0xFB };

static void ToNet(const GUID *g, BYTE *b)
{
    b[0] = g->Data1 >> 24; b[1] = g->Data1 >> 16; b[2] = g->Data1 >> 8; b[3] = (BYTE)g->Data1;
    b[4] = g->Data2 >> 8; b[5] = (BYTE)g->Data2;
    b[6] = g->Data3 >> 8; b[7] = (BYTE)g->Data3;
    CopyMemory(b + 8, g->Data4, 8);
}

static BOOL Next(PART *From, int *Type, PART *Out)
{
    const BYTE *p = From->p;
    int n = From->n, Head = 1, Size, k;
    if (n < 1) return FALSE;
    k = *p & 7;
    *Type = *p >> 3;
    if (k < 5) Size = *Type ? 1 << k : 0;
    else
    {
        Head += 1 << (k - 5);
        if (n < Head) return FALSE;
        Size = k == 5 ? p[1] : k == 6 ? p[1] << 8 | p[2] : p[1] ? -1 : p[2] << 16 | p[3] << 8 | p[4];
    }
    if (Size < 0 || Size > n - Head) return FALSE;
    Out->p = p + Head;
    Out->n = Size;
    From->p += Head + Size;
    From->n -= Head + Size;
    return TRUE;
}

static DWORD Number(PART p) { DWORD r = 0; int i; for (i = 0; i < p.n && i < 4; i++) r = r << 8 | p.p[i]; return r; }

static BOOL Attribute(PART Record, DWORD Id, PART *Out)
{
    PART a;
    int t;
    while (Next(&Record, &t, &a))
    {
        BOOL Hit = t == 1 && a.n == 2 && Number(a) == Id;
        if (!Next(&Record, &t, &a)) return FALSE;
        if (Hit) { *Out = a; return TRUE; }
    }
    return FALSE;
}

/* The way to a service: L2CAP and its number, then maybe RFCOMM and its channel */
static void Way(PART r, FOUND *f)
{
    PART All, One, a;
    int t;
    if (!Attribute(r, 4, &All)) return;
    while (Next(&All, &t, &One) && t == 6)
    {
        DWORD Kind;
        if (!Next(&One, &t, &a) || t != 3) return;
        Kind = Number(a);
        if (Kind != 0x100 && Kind != 3) continue;
        f->Protocol = Kind == 3 ? BTHPROTO_RFCOMM : BTHPROTO_L2CAP;
        if (Next(&One, &t, &a) && t == 1) f->Where.port = Number(a);
    }
}

static FOUND *NewFound(int BlobSize, const void *Blob)
{
    FOUND *f = calloc(1, sizeof(*f) + BlobSize);
    if (!f) return NULL;
    f->Where.addressFamily = AF_BTH;
    f->BlobSize = BlobSize;
    CopyMemory(f->Blob, Blob, BlobSize);
    return f;
}

static INT Gadgets(LOOKUP *l, const WSAQUERYSETW *q)
{
    BLUETOOTH_DEVICE_SEARCH_PARAMS s = { sizeof(s), TRUE, TRUE, TRUE, TRUE };
    BLUETOOTH_DEVICE_INFO d = { sizeof(d) };
    FOUND **End = &l->First, *f;
    HBLUETOOTH_DEVICE_FIND h;

    s.fIssueInquiry = !!(l->Control & LUP_FLUSHCACHE);
    s.cTimeoutMultiplier = SDP_DEFAULT_INQUIRY_SECONDS;
    if (q->lpBlob && q->lpBlob->pBlobData && q->lpBlob->cbSize >= sizeof(BTH_QUERY_DEVICE))
    {
        UCHAR Seconds = ((BTH_QUERY_DEVICE *)q->lpBlob->pBlobData)->length;
        if (Seconds) s.cTimeoutMultiplier = min(Seconds, 48);
    }
    h = BluetoothFindFirstDevice(&s, &d);
    if (!h) return WSASERVICE_NOT_FOUND;
    do
    {
        BTH_DEVICE_INFO i = { 0 };
        i.flags = BDIF_ADDRESS | BDIF_COD | (d.szName[0] ? BDIF_NAME : 0) | (d.fRemembered ? BDIF_PERSONAL : 0) | (d.fAuthenticated ? BDIF_PAIRED : 0) | (d.fConnected ? BDIF_CONNECTED : 0);
        i.address = d.Address.ullLong;
        i.classOfDevice = d.ulClassofDevice;
        WideCharToMultiByte(CP_UTF8, 0, d.szName, -1, i.name, sizeof(i.name), NULL, NULL);
        i.name[sizeof(i.name) - 1] = 0;
        if (!(f = NewFound(sizeof(i), &i))) break;
        lstrcpynW(f->Name, d.szName, RTL_NUMBER_OF(f->Name));
        f->Where.btAddr = d.Address.ullLong;
        f->Service.Data1 = d.ulClassofDevice; /* that is what Windows puts there */
        f->Protocol = BTHPROTO_RFCOMM;
        f->Flags = (d.fConnected ? BTHNS_RESULT_DEVICE_CONNECTED : 0) | (d.fRemembered ? BTHNS_RESULT_DEVICE_REMEMBERED : 0) | (d.fAuthenticated ? BTHNS_RESULT_DEVICE_AUTHENTICATED : 0);
        *End = f;
        End = &f->Next;
        ZeroMemory(&d, sizeof(d));
        d.dwSize = sizeof(d);
    } while (BluetoothFindNextDevice(h, &d));
    BluetoothFindDeviceClose(h);
    return NO_ERROR;
}

static BOOL FromHex(char *s, BYTE *b, int *n)
{
    int i;
#define DIGIT(c) ((c) >= 'a' ? (c) - 'a' + 10 : (c) - '0')
    for (i = 0; s[2 * i] >= '0' && s[2 * i + 1] >= '0'; i++) b[i] = (BYTE)(DIGIT(s[2 * i]) << 4 | DIGIT(s[2 * i + 1]));
    *n = i;
    return i > 0;
}

static INT Services(LOOKUP *l, const WSAQUERYSETW *q)
{
    SOCKADDR_BTH a = { 0 };
    INT Size = sizeof(a), e;
    FOUND **End = &l->First, *f;
    char Line[100], *b, *x;
    BYTE Uuid[16];
    PART All, r, v, u;
    DWORD n;
    int i, t;

    if (!q->lpszContext || WSAStringToAddressW(q->lpszContext, AF_BTH, NULL, (LPSOCKADDR)&a, &Size)) return WSAEINVAL;
    if (!q->lpServiceClassId) return WSAEINVAL;
    ToNet(q->lpServiceClassId, Uuid);
    x = Line + sprintf(Line, "sdp %02X:%02X:%02X:%02X:%02X:%02X 0 ", (BYTE)(a.btAddr >> 40), (BYTE)(a.btAddr >> 32), (BYTE)(a.btAddr >> 24), (BYTE)(a.btAddr >> 16), (BYTE)(a.btAddr >> 8), (BYTE)a.btAddr);
    for (i = 0; i < 16; i++) x += sprintf(x, "%02x", Uuid[i]);
    if (!(b = malloc(ROOM + 1))) return WSA_NOT_ENOUGH_MEMORY;
    if (!CallNamedPipeW(PIPE_NAME, Line, (DWORD)strlen(Line), b, ROOM, &n, 5000)) { free(b); return WSASERVICE_NOT_FOUND; }
    b[n] = 0;
    e = !strncmp(b, "no 11", 5) ? WSAETIMEDOUT : WSASERVICE_NOT_FOUND;
    if (!strncmp(b, "sdp ", 4) && FromHex(b + 4, (BYTE *)b, &All.n)) /* in the same place: the bytes are shorter than their digits */
    {
        All.p = (BYTE *)b;
        e = NO_ERROR;
        if (Next(&All, &t, &r) && t == 6) for (All = r; Next(&All, &t, &r) && t == 6;)
        {
            const BYTE *Head = r.p - (r.n < 256 ? 2 : 3); /* the record with its own head, as programs expect */
            if (!(f = NewFound((int)(r.p + r.n - Head), Head))) break;
            f->Where.btAddr = a.btAddr;
            Way(r, f);
            if (Attribute(r, 0x100, &v)) f->Name[MultiByteToWideChar(CP_UTF8, 0, (char *)v.p, v.n, f->Name, RTL_NUMBER_OF(f->Name) - 1)] = 0;
            f->Service = *q->lpServiceClassId;
            if (Attribute(r, 1, &v) && Next(&v, &t, &u) && t == 3) /* what it says it is */
            {
                const BYTE *g = u.n == 16 ? u.p + 4 : Base;
                f->Service.Data1 = Number(u);
                f->Service.Data2 = g[0] << 8 | g[1];
                f->Service.Data3 = g[2] << 8 | g[3];
                CopyMemory(f->Service.Data4, g + 4, 8);
            }
            f->Where.serviceClassId = f->Service;
            *End = f;
            End = &f->Next;
        }
    }
    free(b);
    return e;
}

static INT WSAAPI End(HANDLE h)
{
    LOOKUP *l = h;
    FOUND *f;
    while ((f = l->First)) { l->First = f->Next; free(f); }
    free(l);
    return NO_ERROR;
}

static INT WSAAPI Begin(LPGUID Provider, LPWSAQUERYSETW q, LPWSASERVICECLASSINFOW Class, DWORD Control, LPHANDLE Lookup)
{
    LOOKUP *l;
    INT e;
    if (q->dwNameSpace != NS_BTH) { WSASetLastError(WSASERVICE_NOT_FOUND); return SOCKET_ERROR; } /* the internet's names aren't for us */
    if (!(l = calloc(1, sizeof(*l)))) { WSASetLastError(WSA_NOT_ENOUGH_MEMORY); return SOCKET_ERROR; }
    l->Control = Control;
    e = Control & LUP_CONTAINERS ? Gadgets(l, q) : Services(l, q);
    if (e) { End(l); WSASetLastError(e); return SOCKET_ERROR; }
    *Lookup = l;
    return NO_ERROR;
}

static INT WSAAPI NextOne(HANDLE h, DWORD Control, LPDWORD Length, LPWSAQUERYSETW q)
{
    LOOKUP *l = h;
    FOUND *f = l->First;
    BYTE *p = (BYTE *)(q + 1);
    DWORD Want = l->Control | Control, Need = sizeof(*q);
    int Name;

    if (!f) { WSASetLastError(WSA_E_NO_MORE); return SOCKET_ERROR; }
    Name = Want & LUP_RETURN_NAME && f->Name[0] ? (lstrlenW(f->Name) + 1) * sizeof(WCHAR) : 0;
#define UP(x) (((x) + 7) & ~7)
    if (Want & LUP_RETURN_ADDR) Need += UP(sizeof(CSADDR_INFO)) + 2 * UP(sizeof(SOCKADDR_BTH));
    if (Want & LUP_RETURN_TYPE) Need += UP(sizeof(GUID));
    if (Want & LUP_RETURN_BLOB) Need += UP(sizeof(BLOB)) + UP(f->BlobSize);
    Need += UP(Name);
    if (*Length < Need) { *Length = Need; WSASetLastError(WSAEFAULT); return SOCKET_ERROR; }
    ZeroMemory(q, sizeof(*q));
    q->dwSize = sizeof(*q);
    q->dwNameSpace = NS_BTH;
    q->dwOutputFlags = f->Flags;
    if (Want & LUP_RETURN_ADDR)
    {
        CSADDR_INFO *c = (CSADDR_INFO *)p;
        SOCKADDR_BTH *Here = (SOCKADDR_BTH *)(p += UP(sizeof(*c))), *There = (SOCKADDR_BTH *)(p += UP(sizeof(*Here)));
        p += UP(sizeof(*There));
        ZeroMemory(Here, sizeof(*Here));
        Here->addressFamily = AF_BTH;
        *There = f->Where;
        c->LocalAddr.lpSockaddr = (LPSOCKADDR)Here;
        c->RemoteAddr.lpSockaddr = (LPSOCKADDR)There;
        c->LocalAddr.iSockaddrLength = c->RemoteAddr.iSockaddrLength = sizeof(SOCKADDR_BTH);
        c->iSocketType = SOCK_STREAM;
        c->iProtocol = f->Protocol;
        q->dwNumberOfCsAddrs = 1;
        q->lpcsaBuffer = c;
    }
    if (Want & LUP_RETURN_TYPE) { q->lpServiceClassId = (LPGUID)p; *q->lpServiceClassId = f->Service; p += UP(sizeof(GUID)); }
    if (Want & LUP_RETURN_BLOB)
    {
        q->lpBlob = (LPBLOB)p;
        p += UP(sizeof(BLOB));
        q->lpBlob->cbSize = f->BlobSize;
        q->lpBlob->pBlobData = p;
        CopyMemory(p, f->Blob, f->BlobSize);
        p += UP(f->BlobSize);
    }
    if (Name) { q->lpszServiceInstanceName = (LPWSTR)p; CopyMemory(p, f->Name, Name); }
    l->First = f->Next;
    free(f);
    return NO_ERROR;
}

/* ---- Offering services: each one keeps a pipe open, so it is gone when the program is ---- */

typedef struct OFFER { struct OFFER *Next; HANDLE Pipe, Handle; GUID Service; ULONG Port; } OFFER;
static OFFER *Offers;
static CRITICAL_SECTION Lock;

static BYTE *Sequence(BYTE *p, int n) { *p++ = 0x35; *p++ = (BYTE)n; return p; }
static BYTE *Id(BYTE *p, int n) { *p++ = 9; *p++ = (BYTE)(n >> 8); *p++ = (BYTE)n; return p; }
static BYTE *Text(BYTE *p, int n, LPCWSTR s)
{
    int k = WideCharToMultiByte(CP_UTF8, 0, s, -1, (char *)p + 5, 200, NULL, NULL);
    if (k <= 1) return p;
    p = Id(p, n);
    *p++ = 0x25;
    *p++ = (BYTE)--k;
    return p + k;
}

/* The record of a service that waits on an RFCOMM channel */
static int Describe(const WSAQUERYSETW *q, const SOCKADDR_BTH *a, BYTE *b)
{
    BYTE *p = b + 3;
    p = Sequence(Id(p, 1), 17); *p++ = 0x1C; ToNet(q->lpServiceClassId, p); p += 16;
    p = Sequence(Id(p, 4), 12);
    p = Sequence(p, 3); *p++ = 0x19; *p++ = 1; *p++ = 0;
    p = Sequence(p, 5); *p++ = 0x19; *p++ = 0; *p++ = 3; *p++ = 8; *p++ = (BYTE)a->port;
    p = Sequence(Id(p, 5), 3); *p++ = 0x19; *p++ = 0x10; *p++ = 2;
    p = Sequence(Id(p, 6), 9); p = Id(p, 0x656E); p = Id(p, 106); p = Id(p, 0x100); /* English, UTF-8: the names below */
    if (q->lpszServiceInstanceName) p = Text(p, 0x100, q->lpszServiceInstanceName);
    if (q->lpszComment) p = Text(p, 0x101, q->lpszComment);
    b[0] = 0x36; b[1] = (BYTE)((p - b - 3) >> 8); b[2] = (BYTE)(p - b - 3);
    return (int)(p - b);
}

static INT WSAAPI PutService(LPGUID Provider, LPWSASERVICECLASSINFOW Class, LPWSAQUERYSETW q, WSAESETSERVICEOP Op, DWORD Control)
{
    BTH_SET_SERVICE *Raw = q->lpBlob && q->lpBlob->cbSize >= sizeof(*Raw) ? (BTH_SET_SERVICE *)q->lpBlob->pBlobData : NULL;
    const SOCKADDR_BTH *a = q->lpcsaBuffer && q->dwNumberOfCsAddrs ? (SOCKADDR_BTH *)q->lpcsaBuffer->LocalAddr.lpSockaddr : NULL;
    DWORD Mode = PIPE_READMODE_MESSAGE, n, h;
    BYTE Small[600], *Record = Small;
    OFFER *o, **p;
    char *Line, *x;
    int i, Size;

#define SORRY(e) do { WSASetLastError(e); return SOCKET_ERROR; } while (0)
    if (q->dwNameSpace != NS_BTH) SORRY(WSAEINVAL);
    if (a && (q->lpcsaBuffer->LocalAddr.iSockaddrLength < (INT)sizeof(*a) || a->addressFamily != AF_BTH)) SORRY(WSAEINVAL);
    if (Op != RNRSERVICE_REGISTER)
    {
        EnterCriticalSection(&Lock);
        for (p = &Offers; (o = *p); p = &o->Next)
            if (Raw && Raw->pRecordHandle ? o->Handle == *Raw->pRecordHandle : q->lpServiceClassId && IsEqualGUID(&o->Service, q->lpServiceClassId) && (!a || a->port == o->Port)) break;
        if (o) *p = o->Next;
        LeaveCriticalSection(&Lock);
        if (!o) SORRY(WSASERVICE_NOT_FOUND);
        CloseHandle(o->Pipe);
        free(o);
        return NO_ERROR;
    }
    if (Raw)
    {
        Record = Raw->pRecord;
        Size = Raw->ulRecordLength;
        if (Size < 3 || Size > 4000 || Raw->ulRecordLength > q->lpBlob->cbSize - FIELD_OFFSET(BTH_SET_SERVICE, pRecord)) SORRY(WSAEINVAL);
    }
    else
    {
        if (!q->lpServiceClassId || !a || a->port < 1 || a->port > 30) SORRY(WSAEINVAL);
        Size = Describe(q, a, Small);
    }
    Line = malloc(2 * Size + 10);
    o = calloc(1, sizeof(*o));
    if (!Line || !o) { free(Line); free(o); SORRY(WSA_NOT_ENOUGH_MEMORY); }
    x = Line + sprintf(Line, "offer ");
    for (i = 0; i < Size; i++) x += sprintf(x, "%02x", Record[i]);
    WaitNamedPipeW(PIPE_NAME, 5000);
    o->Pipe = CreateFileW(PIPE_NAME, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
    if (o->Pipe == INVALID_HANDLE_VALUE) { free(Line); free(o); SORRY(WSAENETDOWN); }
    SetNamedPipeHandleState(o->Pipe, &Mode, NULL, NULL);
    i = WriteFile(o->Pipe, Line, (DWORD)(x - Line), &n, NULL) && ReadFile(o->Pipe, Small, sizeof(Small) - 1, &n, NULL);
    free(Line);
    if (i) Small[n] = 0;
    if (!i || sscanf((char *)Small, "offered %lu", &h) != 1) { CloseHandle(o->Pipe); free(o); SORRY(WSAEINVAL); }
    o->Handle = UlongToHandle(h);
    if (q->lpServiceClassId) o->Service = *q->lpServiceClassId;
    if (a) o->Port = a->port;
    if (Raw && Raw->pRecordHandle) *Raw->pRecordHandle = o->Handle;
    EnterCriticalSection(&Lock);
    o->Next = Offers;
    Offers = o;
    LeaveCriticalSection(&Lock);
    return NO_ERROR;
}

static INT WSAAPI Cleanup(LPGUID Provider) { return NO_ERROR; }
static INT WSAAPI InstallClass(LPGUID Provider, LPWSASERVICECLASSINFOW Class) { SORRY(WSAEOPNOTSUPP); }
static INT WSAAPI RemoveClass(LPGUID Provider, LPGUID Class) { SORRY(WSAEOPNOTSUPP); }
static INT WSAAPI ClassInfo(LPGUID Provider, LPDWORD Size, LPWSASERVICECLASSINFOW Class) { SORRY(WSAEOPNOTSUPP); }

INT WSAAPI NSPStartup(LPGUID Provider, LPNSP_ROUTINE r)
{
    if (!r || r->cbSize < FIELD_OFFSET(NSP_ROUTINE, NSPIoctl)) SORRY(WSAEINVAL);
    r->dwMajorVersion = 1;
    r->dwMinorVersion = 1;
    r->NSPCleanup = Cleanup;
    r->NSPLookupServiceBegin = Begin;
    r->NSPLookupServiceNext = NextOne;
    r->NSPLookupServiceEnd = End;
    r->NSPSetService = PutService;
    r->NSPInstallServiceClass = InstallClass;
    r->NSPRemoveServiceClass = RemoveClass;
    r->NSPGetServiceClassInfo = ClassInfo;
    if (r->cbSize >= sizeof(*r)) r->NSPIoctl = NULL;
    return NO_ERROR;
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH) { DisableThreadLibraryCalls(Instance); InitializeCriticalSection(&Lock); }
    return TRUE;
}
