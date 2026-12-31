/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     What a Windows program does with Bluetooth: find a gadget, pair, ask what it can do, talk to it over a
 *              socket, and wait for calls. For the phone of btworld.py ("btworld.py ... phone", then "press phone hello").
 *              x86_64-w64-mingw32-gcc -O2 -o btprog.exe btprog.c -lws2_32 -lbthprops
 */
#define _WIN32_WINNT 0x0A00
#include <winsock2.h>
#include <ws2bth.h>
#include <bluetoothapis.h>
#include <initguid.h>
#include <stdio.h>

DEFINE_GUID(Serial, 0x00001101, 0, 0x1000, 0x80, 0, 0, 0x80, 0x5F, 0x9B, 0x34, 0xFB);
DEFINE_GUID(Ours, 0x11223344, 0x5566, 0x7788, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0);

static int Bad, Bits; /* Bits: say when each piece arrives */
#define CHECK(x, ...) do { int ok_ = !!(x); if (!ok_) Bad++; printf("%s ", ok_ ? "ok  " : "BAD "); printf(__VA_ARGS__); if (!ok_) printf("   [error %lu]", GetLastError()); printf("\n"); fflush(stdout); } while (0)

static BOOL CALLBACK Asked(LPVOID Param, PBLUETOOTH_AUTHENTICATION_CALLBACK_PARAMS p)
{
    BLUETOOTH_AUTHENTICATE_RESPONSE r = { p->deviceInfo.Address, p->authenticationMethod };
    r.numericCompInfo.NumericValue = p->Numeric_Value;
    printf("     asked to pair, kind %d, number %lu\n", p->authenticationMethod, p->Numeric_Value);
    BluetoothSendAuthenticationResponseEx(NULL, &r);
    return TRUE;
}

static int Line(SOCKET s, char *b, int Room) /* up to a line's end */
{
    int n = 0, k;
    while (n < Room - 1 && (k = recv(s, b + n, 1, 0)) == 1) if (b[n++] == '\n') break;
    b[n] = 0;
    return n;
}

static BLUETOOTH_ADDRESS Phone;

static void Gadgets(void)
{
    BLUETOOTH_FIND_RADIO_PARAMS f = { sizeof(f) };
    BLUETOOTH_RADIO_INFO i = { sizeof(i) };
    BLUETOOTH_DEVICE_SEARCH_PARAMS s = { sizeof(s), TRUE, TRUE, TRUE, TRUE, TRUE, 6 };
    BLUETOOTH_DEVICE_INFO d = { sizeof(d) };
    HBLUETOOTH_AUTHENTICATION_REGISTRATION r = NULL;
    HANDLE Radio = NULL, h;
    GUID g[20];
    DWORD n = 20, e;

    h = BluetoothFindFirstRadio(&f, &Radio);
    CHECK(h, "an adapter");
    if (!h) return;
    BluetoothFindRadioClose(h);
    e = BluetoothGetRadioInfo(Radio, &i);
    CHECK(!e && i.address.ullLong, "it is %012llX %ls", i.address.ullLong, i.szName);
    h = BluetoothFindFirstDevice(&s, &d);
    CHECK(h, "looked around");
    if (h) do { printf("     found %012llX class %06lX paired %d %ls\n", d.Address.ullLong, d.ulClassofDevice, d.fAuthenticated, d.szName); if (!wcscmp(d.szName, L"Paw Phone")) Phone = d.Address; d.dwSize = sizeof(d); } while (BluetoothFindNextDevice(h, &d));
    if (h) BluetoothFindDeviceClose(h);
    CHECK(Phone.ullLong, "the phone is there");
    memset(&d, 0, sizeof(d));
    d.dwSize = sizeof(d);
    d.Address = Phone;
    e = BluetoothRegisterForAuthenticationEx(&d, &r, (void *)Asked, NULL);
    CHECK(!e, "asks us when a number has to be compared (%lu)", e);
    e = BluetoothAuthenticateDeviceEx(NULL, Radio, &d, NULL, MITMProtectionNotRequired);
    CHECK(!e, "paired (%lu)", e);
    if (r) BluetoothUnregisterAuthentication(r);
    e = BluetoothGetDeviceInfo(Radio, &d);
    CHECK(!e && d.fAuthenticated, "it says so too: connected %d paired %d", d.fConnected, d.fAuthenticated);
    e = BluetoothEnumerateInstalledServices(Radio, &d, &n, g);
    printf("     services in use: %lu (%lu)\n", n, e);
    CloseHandle(Radio);
}

static ULONG Lookup(DWORD Flags, WCHAR *Where, const GUID *What)
{
    static BYTE b[8192];
    WSAQUERYSETW q = { sizeof(q) }, *a = (WSAQUERYSETW *)b;
    ULONG Port = 0;
    HANDLE h;
    DWORD n;
    q.dwNameSpace = NS_BTH;
    q.lpszContext = Where;
    q.lpServiceClassId = (GUID *)What;
    if (WSALookupServiceBeginW(&q, Flags, &h)) { CHECK(0, "lookup"); return 0; }
    while (n = sizeof(b), !WSALookupServiceNextW(h, LUP_RETURN_NAME | LUP_RETURN_ADDR | LUP_RETURN_TYPE | LUP_RETURN_BLOB, &n, a))
    {
        SOCKADDR_BTH *s = (SOCKADDR_BTH *)a->lpcsaBuffer->RemoteAddr.lpSockaddr;
        printf("     %ls at %012llX port %lu class %08lX blob %lu flags %lX\n", a->lpszServiceInstanceName ? a->lpszServiceInstanceName : L"?", s->btAddr, s->port, a->lpServiceClassId->Data1, a->lpBlob->cbSize, a->dwOutputFlags);
        Port = s->port ? s->port : 1;
    }
    CHECK(WSAGetLastError() == WSA_E_NO_MORE || WSAGetLastError() == WSAENOMORE, "the end of it is said as Windows says it");
    WSALookupServiceEnd(h);
    return Port;
}

static void Talk(void)
{
    SOCKADDR_BTH a = { AF_BTH }, w = { 0 };
    static char b[70000];
    WCHAR t[60];
    DWORD n = 60, Start;
    int i, k, Size = sizeof(w), On = 1;
    unsigned Sum = 0;
    fd_set r;
    struct timeval No = { 0, 300000 };
    u_long Yes = 1;
    SOCKET s;

    a.btAddr = Phone.ullLong;
    k = WSAAddressToStringW((SOCKADDR *)&a, sizeof(a), NULL, t, &n);
    CHECK(!k, "its address in words: %ls", k ? L"" : t);
    k = WSAStringToAddressW(t, AF_BTH, NULL, (SOCKADDR *)&w, &Size);
    CHECK(!k && w.btAddr == a.btAddr, "and back");
    CHECK(Lookup(LUP_CONTAINERS, NULL, NULL), "gadgets by WSALookupService");
    CHECK(Lookup(0, t, &Serial) == 7, "its serial port is on channel 7");

    s = socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM);
    CHECK(s != INVALID_SOCKET, "a socket");
    k = setsockopt(s, SOL_RFCOMM, SO_BTH_AUTHENTICATE, (char *)&On, sizeof(On));
    CHECK(!k, "only paired");
    a.serviceClassId = Serial; /* no channel: found by the service */
    k = connect(s, (SOCKADDR *)&a, sizeof(a));
    CHECK(!k, "connected by service");
    if (k) return;
    Size = sizeof(w);
    k = getpeername(s, (SOCKADDR *)&w, &Size);
    CHECK(!k && w.addressFamily == AF_BTH && w.btAddr == a.btAddr, "with %012llX", w.btAddr);
    send(s, "hello phone\n", 12, 0);
    Line(s, b, 100);
    CHECK(!strcmp(b, "HELLO PHONE\n"), "it answers: %s", b);
    FD_ZERO(&r);
    FD_SET(s, &r);
    CHECK(select(0, &r, NULL, NULL, &No) == 0, "nothing more to read");
    Start = GetTickCount();
    send(s, "big 60000\n", 10, 0);
    for (i = 0; i < 60000 && (k = recv(s, b + i, 60000 - i, 0)) > 0; i += k) if (Bits) printf("%lu:%d ", GetTickCount() - Start, k);
    for (k = 0; k < i && (BYTE)b[k] == (BYTE)k; k++);
    CHECK(i == 60000 && k == i, "60000 bytes in %lu ms, %d arrived, right up to %d", GetTickCount() - Start, i, k);
    for (i = 0; i < 60000; i++) { b[i] = (char)(i * 7); Sum += (BYTE)b[i]; }
    Start = GetTickCount();
    send(s, "sum 60000\n", 10, 0);
    for (i = 0; i < 60000 && (k = send(s, b + i, min(5000, 60000 - i), 0)) > 0; i += k);
    Line(s, b, 100);
    CHECK((unsigned)atoi(b + 4) == Sum, "60000 bytes the other way in %lu ms", GetTickCount() - Start);
    ioctlsocket(s, FIONBIO, &Yes);
    k = recv(s, b, 10, 0);
    CHECK(k == -1 && WSAGetLastError() == WSAEWOULDBLOCK, "doesn't wait when it shouldn't");
    Yes = 0;
    ioctlsocket(s, FIONBIO, &Yes);
    send(s, "bye\n", 4, 0);
    k = recv(s, b, 10, 0);
    CHECK(k == 0, "the phone hung up (%d)", k);
    closesocket(s);

    s = socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM);
    a.port = 9;
    memset(&a.serviceClassId, 0, sizeof(GUID));
    Start = GetTickCount();
    k = connect(s, (SOCKADDR *)&a, sizeof(a));
    CHECK(k, "nobody on channel 9 (%d, %lu ms)", WSAGetLastError(), GetTickCount() - Start);
    closesocket(s);
}

static DWORD WINAPI CloseLater(void *s) { Sleep(700); closesocket((SOCKET)s); return 0; }

static void Wait(void)
{
    SOCKADDR_BTH a = { AF_BTH }, w = { 0 };
    CSADDR_INFO c = { 0 };
    WSAQUERYSETW q = { sizeof(q) };
    int Size = sizeof(w), k;
    char b[100];
    fd_set r;
    struct timeval Long = { 25, 0 };
    SOCKET l = socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM), s;

    a.port = BT_PORT_ANY;
    k = bind(l, (SOCKADDR *)&a, sizeof(a));
    CHECK(!k, "bound");
    k = getsockname(l, (SOCKADDR *)&w, &Size);
    CHECK(!k && w.port > 0 && w.port < 31, "on channel %lu", w.port);
    k = listen(l, 2);
    CHECK(!k, "waits for calls");
    c.LocalAddr.lpSockaddr = (SOCKADDR *)&w;
    c.LocalAddr.iSockaddrLength = sizeof(w);
    c.iSocketType = SOCK_STREAM;
    c.iProtocol = BTHPROTO_RFCOMM;
    q.lpszServiceInstanceName = L"Paw Service";
    q.lpServiceClassId = (GUID *)&Ours;
    q.dwNameSpace = NS_BTH;
    q.dwNumberOfCsAddrs = 1;
    q.lpcsaBuffer = &c;
    k = WSASetServiceW(&q, RNRSERVICE_REGISTER, 0);
    CHECK(!k, "told everybody. CALL NOW");
    FD_ZERO(&r);
    FD_SET(l, &r);
    k = select(0, &r, NULL, NULL, &Long);
    CHECK(k == 1, "somebody calls");
    if (k == 1)
    {
        Size = sizeof(a);
        s = accept(l, (SOCKADDR *)&a, &Size);
        CHECK(s != INVALID_SOCKET && Size == sizeof(a) && a.btAddr == Phone.ullLong, "it is %012llX (%d bytes)", a.btAddr, Size);
        Line(s, b, 100);
        CHECK(!strcmp(b, "hello\n"), "it says %s", b);
        send(s, "hello yourself", 14, 0);
        Sleep(500);
        closesocket(s);
    }
    k = WSASetServiceW(&q, RNRSERVICE_DELETE, 0);
    CHECK(!k, "no longer offered");
    CloseHandle(CreateThread(NULL, 0, CloseLater, (void *)l, 0, NULL));
    s = accept(l, NULL, NULL);
    CHECK(s == INVALID_SOCKET, "closing it ends the wait (%d)", WSAGetLastError());
}

int main(int n, char **v)
{
    WSADATA d;
    WSAStartup(MAKEWORD(2, 2), &d);
    Bits = n > 1;
    Gadgets();
    if (Phone.ullLong) { Talk(); Wait(); }
    printf("%s: %d bad\n", Bad ? "FAILED" : "PASSED", Bad);
    return Bad;
}
