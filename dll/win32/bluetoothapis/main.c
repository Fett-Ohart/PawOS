/*
 * PROJECT:     PawOS Bluetooth functions for programs
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The adapter and the gadgets, for bluetoothapis.dll and bthprops.cpl. The Bluetooth service does the work,
 *              this asks it over \\.\pipe\PawBluetooth (what it understands: base/services/bthserv/pipe.c).
 *              A radio's handle is a connection to the service, so CloseHandle does what programs expect.
 *              As on Windows only the older ("classic") kind of gadgets is listed here
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <winuser.h>
#include <shellapi.h>

#include "bthsdpdef.h"
#include "bluetoothapis.h"
#include "initguid.h"
#include "bthdef.h"

#define ROOM 32768
#define PIPE_NAME L"\\\\.\\pipe\\PawBluetooth"

/* ---- Talking to the service ---- */

static HANDLE Open(DWORD Flags)
{
    DWORD Mode = PIPE_READMODE_MESSAGE;
    HANDLE h;
    int i;
    for (i = 0; i < 10; i++)
    {
        h = CreateFileW(PIPE_NAME, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, Flags | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        if (h != INVALID_HANDLE_VALUE) { SetNamedPipeHandleState(h, &Mode, NULL, NULL); return h; }
        if (GetLastError() != ERROR_PIPE_BUSY) return NULL;
        WaitNamedPipeW(PIPE_NAME, 500);
    }
    return NULL;
}

/* The answer, for free(). NULL: no service */
static char *Ask(const char *Format, ...)
{
    char Line[300], *b = NULL;
    HANDLE h = Open(0);
    DWORD n;
    va_list a;

    if (!h) return NULL;
    va_start(a, Format);
    _vsnprintf(Line, sizeof(Line) - 1, Format, a);
    va_end(a);
    Line[sizeof(Line) - 1] = 0;
    if (WriteFile(h, Line, (DWORD)strlen(Line), &n, NULL) && (b = malloc(ROOM + 1)))
    {
        if (ReadFile(h, b, ROOM, &n, NULL)) b[n] = 0;
        else { free(b); b = NULL; }
    }
    CloseHandle(h);
    return b;
}

/* For questions that are answered with ok or no */
static DWORD Do(const char *Format, const char *Text, ULONGLONG a)
{
    char Address[20], *b;
    DWORD e = ERROR_GEN_FAILURE;
    sprintf(Address, "%02X:%02X:%02X:%02X:%02X:%02X", (BYTE)(a >> 40), (BYTE)(a >> 32), (BYTE)(a >> 24), (BYTE)(a >> 16), (BYTE)(a >> 8), (BYTE)a);
    b = Ask(Format, Text, Address);
    if (!b) return ERROR_SERVICE_NOT_ACTIVE;
    if (!strncmp(b, "ok", 2)) e = ERROR_SUCCESS;
    free(b);
    return e;
}

static char *Line(char **All) /* the next one */
{
    char *l = *All, *e;
    if (!*l) return NULL;
    e = l + strcspn(l, "\n");
    *All = *e ? e + 1 : e;
    *e = 0;
    return l;
}

static BOOL ToAddress(const char *s, ULONGLONG *a)
{
    unsigned b[6];
    int i;
    if (sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", b, b + 1, b + 2, b + 3, b + 4, b + 5) != 6) return FALSE;
    for (*a = 0, i = 0; i < 6; i++) *a = *a << 8 | b[i];
    return TRUE;
}

/* ---- The adapter ---- */

typedef struct { ULONGLONG Address; int Power, Open; WCHAR Name[BLUETOOTH_MAX_NAME_SIZE]; } RADIO;

static BOOL Radio(RADIO *r)
{
    char *b = Ask("radio"), *p = b;
    int n = 0;
    BOOL ok;
    memset(r, 0, sizeof(*r));
    if (!b) { SetLastError(ERROR_NO_MORE_ITEMS); return FALSE; }
    ok = (p = Line(&p)) && !strncmp(p, "radio ", 6) && ToAddress(p + 6, &r->Address) && sscanf(p + 24, "%d %d %n", &r->Power, &r->Open, &n) == 2;
    if (ok) MultiByteToWideChar(CP_UTF8, 0, p + 24 + n, -1, r->Name, BLUETOOTH_MAX_NAME_SIZE - 1);
    free(b);
    if (!ok) SetLastError(ERROR_NO_MORE_ITEMS);
    return ok;
}

HBLUETOOTH_RADIO_FIND WINAPI BluetoothFindFirstRadio(BLUETOOTH_FIND_RADIO_PARAMS *Params, HANDLE *Out)
{
    HANDLE Find;
    RADIO r;
    if (!Params || !Out) { SetLastError(ERROR_INVALID_PARAMETER); return NULL; }
    if (Params->dwSize != sizeof(*Params)) { SetLastError(ERROR_REVISION_MISMATCH); return NULL; }
    if (!Radio(&r)) return NULL;
    Find = malloc(1);
    *Out = Find ? Open(0) : NULL;
    if (!*Out) { free(Find); SetLastError(ERROR_NO_MORE_ITEMS); return NULL; }
    return Find;
}

/* PawOS uses one adapter at a time */
BOOL WINAPI BluetoothFindNextRadio(HBLUETOOTH_RADIO_FIND Find, HANDLE *Out)
{
    SetLastError(Find ? ERROR_NO_MORE_ITEMS : ERROR_INVALID_HANDLE);
    return FALSE;
}

BOOL WINAPI BluetoothFindRadioClose(HBLUETOOTH_RADIO_FIND Find)
{
    if (!Find) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    free(Find);
    return TRUE;
}

DWORD WINAPI BluetoothGetRadioInfo(HANDLE Handle, PBLUETOOTH_RADIO_INFO Info)
{
    RADIO r;
    if (!Handle || !Info) return ERROR_INVALID_PARAMETER;
    if (Info->dwSize != sizeof(*Info)) return ERROR_REVISION_MISMATCH;
    if (!Radio(&r)) return ERROR_DEVICE_NOT_CONNECTED;
    memset(Info, 0, sizeof(*Info));
    Info->dwSize = sizeof(*Info);
    Info->address.ullLong = r.Address;
    lstrcpynW(Info->szName, r.Name, BLUETOOTH_MAX_NAME_SIZE);
    Info->ulClassofDevice = 0x104; /* a computer, kind not told */
    Info->manufacturer = 0xFFFF;
    return ERROR_SUCCESS;
}

BOOL WINAPI BluetoothIsDiscoverable(HANDLE Handle) { RADIO r; return Radio(&r) && r.Open; }
BOOL WINAPI BluetoothIsConnectable(HANDLE Handle) { RADIO r; return Radio(&r) && r.Power; } /* the service always listens for the gadgets it knows */

/* For 30 seconds. The user's own window is the place for more */
BOOL WINAPI BluetoothEnableDiscovery(HANDLE Handle, BOOL On)
{
    DWORD e = Do("open %s", On ? "on" : "off", 0);
    if (e) SetLastError(e);
    return !e;
}

BOOL WINAPI BluetoothEnableIncomingConnections(HANDLE Handle, BOOL On)
{
    if (On) return BluetoothIsConnectable(Handle);
    SetLastError(ERROR_ACCESS_DENIED); /* one program may not cut off the user's keyboard */
    return FALSE;
}

BOOL WINAPI BluetoothIsVersionAvailable(UCHAR Major, UCHAR Minor) { return Major < 2 || (Major == 2 && Minor <= 1); } /* of Windows' Bluetooth, not Bluetooth's */

/* ---- Gadgets ---- */

typedef struct { char *All, *Next; BLUETOOTH_DEVICE_SEARCH_PARAMS Want; } SEARCH;

static BOOL Parse(char *l, BLUETOOTH_DEVICE_INFO *d)
{
    ULONG Class, Ago;
    int Paired, Connected, n = 0;
    FILETIME f;
    ULARGE_INTEGER t;
    ULONGLONG a;

    if (strncmp(l, "device ", 7) || !ToAddress(l + 7, &a) || sscanf(l + 25, "%lu %d %d %lu %n", &Class, &Paired, &Connected, &Ago, &n) != 4) return FALSE;
    memset(d, 0, sizeof(*d));
    d->dwSize = sizeof(*d);
    d->Address.ullLong = a;
    d->ulClassofDevice = Class;
    d->fConnected = Connected;
    d->fRemembered = d->fAuthenticated = Paired;
    if (Ago != 999999)
    {
        GetSystemTimeAsFileTime(&f);
        t.LowPart = f.dwLowDateTime; t.HighPart = f.dwHighDateTime;
        t.QuadPart -= Ago * 10000000ULL;
        f.dwLowDateTime = t.LowPart; f.dwHighDateTime = t.HighPart;
        FileTimeToSystemTime(&f, &d->stLastSeen);
        d->stLastUsed = d->stLastSeen;
    }
    MultiByteToWideChar(CP_UTF8, 0, l + 25 + n, -1, d->szName, BLUETOOTH_MAX_NAME_SIZE - 1);
    return TRUE;
}

static BOOL Next(SEARCH *s, BLUETOOTH_DEVICE_INFO *Info)
{
    BLUETOOTH_DEVICE_INFO d;
    char *l;
    while ((l = Line(&s->Next)))
    {
        if (!Parse(l, &d)) continue;
        if (!((s->Want.fReturnAuthenticated && d.fAuthenticated) || (s->Want.fReturnRemembered && d.fRemembered) ||
              (s->Want.fReturnConnected && d.fConnected) || (s->Want.fReturnUnknown && !d.fRemembered && !d.fAuthenticated))) continue;
        *Info = d;
        return TRUE;
    }
    SetLastError(ERROR_NO_MORE_ITEMS);
    return FALSE;
}

HBLUETOOTH_DEVICE_FIND WINAPI BluetoothFindFirstDevice(BLUETOOTH_DEVICE_SEARCH_PARAMS *Params, BLUETOOTH_DEVICE_INFO *Info)
{
    SEARCH *s;
    RADIO r;

    if (!Params || !Info) { SetLastError(ERROR_INVALID_PARAMETER); return NULL; }
    if (Params->dwSize != sizeof(*Params) || Info->dwSize != sizeof(*Info)) { SetLastError(ERROR_REVISION_MISMATCH); return NULL; }
    if (Params->fIssueInquiry && Params->cTimeoutMultiplier > 48) { SetLastError(ERROR_INVALID_PARAMETER); return NULL; }
    if (!Radio(&r)) return NULL;
    if (Params->fIssueInquiry && !Do("scan %s", "on", 0)) Sleep(max(Params->cTimeoutMultiplier, 1) * 1280); /* that is how programs count */
    if (!(s = calloc(1, sizeof(*s)))) { SetLastError(ERROR_OUTOFMEMORY); return NULL; }
    s->Want = *Params;
    s->All = s->Next = Ask("list");
    if (s->All && Next(s, Info)) return s;
    free(s->All);
    free(s);
    SetLastError(ERROR_NO_MORE_ITEMS);
    return NULL;
}

BOOL WINAPI BluetoothFindNextDevice(HBLUETOOTH_DEVICE_FIND Find, BLUETOOTH_DEVICE_INFO *Info)
{
    if (!Find) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    if (!Info) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (Info->dwSize != sizeof(*Info)) { SetLastError(ERROR_REVISION_MISMATCH); return FALSE; }
    return Next(Find, Info);
}

BOOL WINAPI BluetoothFindDeviceClose(HBLUETOOTH_DEVICE_FIND Find)
{
    SEARCH *s = Find;
    if (!s) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    free(s->All);
    free(s);
    return TRUE;
}

DWORD WINAPI BluetoothGetDeviceInfo(HANDLE Handle, BLUETOOTH_DEVICE_INFO *Info)
{
    char *b, *p, *l;
    DWORD e = ERROR_NOT_FOUND;
    BLUETOOTH_DEVICE_INFO d;

    if (!Info) return ERROR_INVALID_PARAMETER;
    if (Info->dwSize != sizeof(*Info)) return ERROR_REVISION_MISMATCH;
    if (!(b = p = Ask("list"))) return ERROR_SERVICE_NOT_ACTIVE;
    while (e && (l = Line(&p))) if (Parse(l, &d) && d.Address.ullLong == Info->Address.ullLong) { *Info = d; e = ERROR_SUCCESS; }
    free(b);
    return e;
}

/* The name a program would like to give it. Ours come from the gadgets themselves */
DWORD WINAPI BluetoothUpdateDeviceRecord(BLUETOOTH_DEVICE_INFO *Info)
{
    if (!Info) return ERROR_INVALID_PARAMETER;
    return Info->dwSize == sizeof(*Info) ? ERROR_SUCCESS : ERROR_REVISION_MISMATCH;
}

DWORD WINAPI BluetoothRemoveDevice(BLUETOOTH_ADDRESS *Address)
{
    BLUETOOTH_DEVICE_INFO d = { sizeof(d) };
    if (!Address) return ERROR_INVALID_PARAMETER;
    d.Address = *Address;
    if (BluetoothGetDeviceInfo(NULL, &d) || !d.fRemembered) return ERROR_NOT_FOUND;
    return Do("forget%s %s 0", "", Address->ullLong);
}

DWORD WINAPI BluetoothDisconnectDevice(HANDLE Handle, BLUETOOTH_ADDRESS *Address) { return Address ? Do("disconnect%s %s 0", "", Address->ullLong) : ERROR_INVALID_PARAMETER; }

/* ---- What a gadget offers ---- */

static int Digits(const char *s, BYTE *Out, int Room)
{
    unsigned v;
    int n = 0;
    while (n < Room && sscanf(s + 2 * n, "%2x", &v) == 1) Out[n++] = (BYTE)v;
    return n;
}

static BYTE *Records(ULONGLONG a, const char *Uuid, ULONG *Size)
{
    char *b = Ask("sdp %02X:%02X:%02X:%02X:%02X:%02X 0 %s", (BYTE)(a >> 40), (BYTE)(a >> 32), (BYTE)(a >> 24), (BYTE)(a >> 16), (BYTE)(a >> 8), (BYTE)a, Uuid);
    BYTE *r = NULL;
    if (b && !strncmp(b, "sdp ", 4) && (r = malloc(12000))) *Size = Digits(b + 4, r, 12000);
    free(b);
    return r;
}

static void Widen(const SDP_ELEMENT_DATA *e, GUID *g)
{
    *g = BLUETOOTH_BASE_UUID;
    if (e->specificType == SDP_ST_UUID16) g->Data1 = e->data.uuid16;
    else if (e->specificType == SDP_ST_UUID128) *g = e->data.uuid128;
    else g->Data1 = e->data.uuid32;
}

/* The first class of every service. Windows lists those it has a driver for; we list what there is */
DWORD WINAPI BluetoothEnumerateInstalledServicesEx(HANDLE Handle, BLUETOOTH_DEVICE_INFO *Info, DWORD *Count, GUID *Out, BOOL Browse)
{
    HBLUETOOTH_CONTAINER_ELEMENT Place = NULL;
    SDP_ELEMENT_DATA r, a, u;
    DWORD n = 0, Room;
    ULONG Size = 0;
    BYTE *b;

    if (!Info || !Count || (*Count && !Out)) return ERROR_INVALID_PARAMETER;
    if (Info->dwSize != sizeof(*Info)) return ERROR_REVISION_MISMATCH;
    Room = *Count;
    if (!(b = Records(Info->Address.ullLong, "0000010000001000800000805f9b34fb", &Size))) return ERROR_NOT_FOUND; /* everything built on L2CAP */
    while (Size && !BluetoothSdpGetContainerElementData(b, Size, &Place, &r))
    {
        HBLUETOOTH_CONTAINER_ELEMENT First = NULL;
        GUID g;
        DWORD i;
        if (r.type != SDP_TYPE_SEQUENCE || BluetoothSdpGetAttributeValue(r.data.sequence.value, r.data.sequence.length, 1, &a) || a.type != SDP_TYPE_SEQUENCE) continue;
        if (BluetoothSdpGetContainerElementData(a.data.sequence.value, a.data.sequence.length, &First, &u) || u.type != SDP_TYPE_UUID) continue;
        Widen(&u, &g);
        for (i = 0; i < n && i < Room; i++) if (IsEqualGUID(&Out[i], &g)) break;
        if (i < n && i < Room) continue;
        if (n < Room) Out[n] = g;
        n++;
    }
    free(b);
    *Count = n;
    return n > Room ? ERROR_MORE_DATA : ERROR_SUCCESS;
}

DWORD WINAPI BluetoothEnumerateInstalledServices(HANDLE Handle, BLUETOOTH_DEVICE_INFO *Info, DWORD *Count, GUID *Out) { return BluetoothEnumerateInstalledServicesEx(Handle, Info, Count, Out, FALSE); }

/* PawOS uses whatever a paired gadget can do. "On" means: make sure it is connected */
DWORD WINAPI BluetoothSetServiceState(HANDLE Handle, BLUETOOTH_DEVICE_INFO *Info, const GUID *Service, DWORD Flags)
{
    BLUETOOTH_DEVICE_INFO d;
    DWORD e;
    if (!Info || !Service || Flags & ~1) return ERROR_INVALID_PARAMETER;
    if (Info->dwSize != sizeof(*Info)) return ERROR_REVISION_MISMATCH;
    d = *Info;
    if ((e = BluetoothGetDeviceInfo(Handle, &d))) return e;
    if (!d.fRemembered) return ERROR_NOT_FOUND;
    return Do(Flags ? "connect%s %s 0" : "disconnect%s %s 0", "", d.Address.ullLong);
}

DWORD WINAPI BluetoothSetServiceStateEx(HANDLE Handle, BLUETOOTH_DEVICE_INFO *Info, const GUID *Service, DWORD Flags, DWORD Reserved) { return BluetoothSetServiceState(Handle, Info, Service, Flags); }

DWORD WINAPI BluetoothSdpGetString(BYTE *Stream, ULONG Size, PSDP_STRING_TYPE_DATA Kind, USHORT Offset, WCHAR *Out, ULONG *Count)
{
    SDP_ELEMENT_DATA l, e;
    USHORT Base = 0x100, Mib = 106; /* normal: English in UTF-8 */
    UINT Page = CP_UTF8;
    int n;

    if (!Stream || !Size || !Count) return ERROR_INVALID_PARAMETER;
    if (Kind) { Base = Kind->attributeId; Mib = Kind->mibeNum; }
    else if (!BluetoothSdpGetAttributeValue(Stream, Size, 6, &l) && l.type == SDP_TYPE_SEQUENCE) /* its languages: three numbers for each */
    {
        HBLUETOOTH_CONTAINER_ELEMENT p = NULL;
        USHORT v[3];
        for (n = 0; n < 3 && !BluetoothSdpGetContainerElementData(l.data.sequence.value, l.data.sequence.length, &p, &e); n++) v[n] = e.data.uint16;
        if (n == 3) { Mib = v[1]; Base = v[2]; }
    }
    if (Mib >= 4 && Mib <= 13) Page = 28587 + Mib; /* ISO 8859-1 and on */
    if (BluetoothSdpGetAttributeValue(Stream, Size, Base + Offset, &e)) return ERROR_FILE_NOT_FOUND;
    if (e.type != SDP_TYPE_STRING) return ERROR_INVALID_DATA;
    n = e.data.string.length ? MultiByteToWideChar(Page, 0, (char *)e.data.string.value, e.data.string.length, NULL, 0) : 0;
    if (!Out || *Count < (ULONG)n + 1) { *Count = n + 1; return ERROR_MORE_DATA; }
    if (n) MultiByteToWideChar(Page, 0, (char *)e.data.string.value, e.data.string.length, Out, n);
    Out[n] = 0;
    *Count = n + 1;
    return ERROR_SUCCESS;
}

/* ---- Pairing ---- */

typedef struct { int What; ULONGLONG Address; int Type; char Value[20]; long Number; } QUESTION;  /* What: as in bthserv.h, 1 yes or no, 2 same number, 3 type its number, 4 show */

static void Question(char *b, QUESTION *q)
{
    char *l;
    q->What = 0;
    while ((l = Line(&b)))
    {
        int w, t;
        if (sscanf(l, "number %ld", &q->Number) == 1) continue;
        if (sscanf(l, "question %d", &w) != 1 || !ToAddress(l + strcspn(l + 9, " ") + 10, &q->Address)) continue;
        q->Value[0] = 0;
        sscanf(l + strcspn(l + 9, " ") + 28, "%d %19s", &t, q->Value);
        q->Type = t;
        q->What = w;
    }
}

static void ShowWindow_(HWND Parent) { ShellExecuteW(Parent, NULL, L"control.exe", L"bthprops.cpl", NULL, SW_SHOWNORMAL); }

static DWORD Pair(HWND Parent, BLUETOOTH_DEVICE_INFO *Info, const WCHAR *Code, ULONG Length)
{
    BLUETOOTH_DEVICE_INFO d;
    char Pin[60] = "", *b;
    BOOL Shown = FALSE;
    QUESTION q = { 0 };
    DWORD e, Start = GetTickCount();

    if (!Info) return ERROR_INVALID_PARAMETER;
    if (Info->dwSize != sizeof(*Info)) return ERROR_REVISION_MISMATCH;
    if (Code && Length > BLUETOOTH_MAX_PASSKEY_SIZE) return ERROR_INVALID_PARAMETER;
    if (Code) Pin[WideCharToMultiByte(CP_UTF8, 0, Code, Length, Pin, sizeof(Pin) - 1, NULL, NULL)] = 0;
    d = *Info;
    if (!BluetoothGetDeviceInfo(NULL, &d) && d.fAuthenticated) return ERROR_NO_MORE_ITEMS; /* Windows says this when they are paired already */
    if ((e = Do("pair%s %s 0", "", Info->Address.ullLong))) return e;
    while (GetTickCount() - Start < 90000)
    {
        char Mine[40], *l, *p;
        BOOL Busy = FALSE, Paired = FALSE;
        Sleep(200);
        if (!(b = p = Ask("state"))) return ERROR_SERVICE_NOT_ACTIVE;
        sprintf(Mine, "gadget %02X:%02X:%02X:%02X:%02X:%02X 0 ", (BYTE)(Info->Address.ullLong >> 40), (BYTE)(Info->Address.ullLong >> 32), (BYTE)(Info->Address.ullLong >> 24), (BYTE)(Info->Address.ullLong >> 16), (BYTE)(Info->Address.ullLong >> 8), (BYTE)Info->Address.ullLong);
        if ((l = strstr(p, Mine))) { int c, r, u, w; if (sscanf(l + strlen(Mine), "%d %d %d %d", &w, &c, &r, &u) == 4) { Paired = w; Busy = u; } }
        Question(b, &q);
        free(b);
        if (Paired && !Busy) { BluetoothGetDeviceInfo(NULL, Info); return ERROR_SUCCESS; }
        if (q.What && q.Address == Info->Address.ullLong && !Shown)
        {
            Shown = TRUE;
            if (q.What == 3 && Code) Do("answer yes %s", Pin, 0);
            else ShowWindow_(Parent); /* the user has to look at numbers, and our own window knows how to show them */
        }
        if (!Busy && !q.What && GetTickCount() - Start > 1500) return ERROR_NOT_AUTHENTICATED;
    }
    return WAIT_TIMEOUT;
}

DWORD WINAPI BluetoothAuthenticateDevice(HWND Parent, HANDLE Handle, BLUETOOTH_DEVICE_INFO *Info, WCHAR *Code, ULONG Length) { return Pair(Parent, Info, Code, Length); }
DWORD WINAPI BluetoothAuthenticateDeviceEx(HWND Parent, HANDLE Handle, BLUETOOTH_DEVICE_INFO *Info, void *OutOfBand, BLUETOOTH_AUTHENTICATION_REQUIREMENTS Needs) { return OutOfBand ? ERROR_NOT_SUPPORTED : Pair(Parent, Info, NULL, 0); }

DWORD WINAPI BluetoothAuthenticateMultipleDevices(HWND Parent, HANDLE Handle, DWORD Count, BLUETOOTH_DEVICE_INFO *Info)
{
    DWORD i, e = ERROR_SUCCESS, r;
    for (i = 0; i < Count; i++) if ((r = Pair(Parent, &Info[i], NULL, 0)) && r != ERROR_NO_MORE_ITEMS) e = r;
    return e;
}

/* A program that wants to answer the questions itself */
typedef struct { HANDLE Pipe, End, Thread; DWORD Id; BOOL All, Ex; BLUETOOTH_DEVICE_INFO For; PFN_AUTHENTICATION_CALLBACK Old; PFN_AUTHENTICATION_CALLBACK_EX New; void *Param; LONG Users; } LISTENER;

static void Release(LISTENER *l)
{
    if (InterlockedDecrement(&l->Users)) return;
    CloseHandle(l->Pipe);
    CloseHandle(l->End);
    CloseHandle(l->Thread);
    free(l);
}

static BOOL Exchange(LISTENER *l, OVERLAPPED *o, const char *Line, char *b)
{
    HANDLE w[2] = { l->End, o->hEvent };
    DWORD n = 0;
    BOOL ok;
    if (!WriteFile(l->Pipe, Line, (DWORD)strlen(Line), &n, o) && GetLastError() != ERROR_IO_PENDING) return FALSE;
    if (!GetOverlappedResult(l->Pipe, o, &n, TRUE)) return FALSE;
    ok = ReadFile(l->Pipe, b, ROOM, &n, o);
    if (!ok && GetLastError() != ERROR_IO_PENDING) return FALSE;
    if (!ok && WaitForMultipleObjects(2, w, FALSE, INFINITE) == WAIT_OBJECT_0) CancelIo(l->Pipe);
    if (!GetOverlappedResult(l->Pipe, o, &n, TRUE)) return FALSE;
    b[n] = 0;
    return TRUE;
}

static DWORD WINAPI Listen(void *Param)
{
    LISTENER *l = Param;
    OVERLAPPED o = { 0 };
    char *b = malloc(ROOM + 1), Line[40] = "state";
    QUESTION q = { 0 }, Last = { 0 };

    o.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    while (b && o.hEvent && WaitForSingleObject(l->End, 0) == WAIT_TIMEOUT && Exchange(l, &o, Line, b))
    {
        BLUETOOTH_AUTHENTICATION_CALLBACK_PARAMS p;
        Question(b, &q);
        sprintf(Line, "wait %ld", q.Number);
        if (q.What && q.Type == 0 && (q.What != Last.What || q.Address != Last.Address || strcmp(q.Value, Last.Value)) && (l->All || l->For.Address.ullLong == q.Address))
        {
            static const BYTE How[] = { 0, 3, 3, 1, 4 };
            memset(&p, 0, sizeof(p));
            p.deviceInfo.dwSize = sizeof(p.deviceInfo);
            p.deviceInfo.Address.ullLong = q.Address;
            BluetoothGetDeviceInfo(NULL, &p.deviceInfo);
            p.authenticationMethod = How[min(q.What, 4)];
            p.ioCapability = BLUETOOTH_IO_CAPABILITY_DISPLAYYESNO;
            p.authenticationRequirements = BLUETOOTH_MITM_ProtectionNotRequiredGeneralBonding;
            p.Numeric_Value = strtoul(q.Value, NULL, 10);
            if (l->Ex) l->New(l->Param, &p);
            else l->Old(l->Param, &p.deviceInfo);
        }
        Last = q;
    }
    if (o.hEvent) CloseHandle(o.hEvent);
    free(b);
    Release(l);
    return 0;
}

static DWORD Register(const BLUETOOTH_DEVICE_INFO *Info, HBLUETOOTH_AUTHENTICATION_REGISTRATION *Out, PFN_AUTHENTICATION_CALLBACK Old, PFN_AUTHENTICATION_CALLBACK_EX New, void *Param)
{
    LISTENER *l;
    if (!Out || (!Old && !New)) return ERROR_INVALID_PARAMETER;
    if (Info && Info->dwSize != sizeof(*Info)) return ERROR_REVISION_MISMATCH;
    if (!(l = calloc(1, sizeof(*l)))) return ERROR_OUTOFMEMORY;
    if (!(l->Pipe = Open(FILE_FLAG_OVERLAPPED))) { free(l); return ERROR_SERVICE_NOT_ACTIVE; }
    l->All = !Info || !Info->Address.ullLong;
    if (Info) l->For = *Info;
    l->Ex = New != NULL;
    l->Old = Old;
    l->New = New;
    l->Param = Param;
    l->Users = 2;
    l->End = CreateEventW(NULL, TRUE, FALSE, NULL);
    l->Thread = CreateThread(NULL, 0, Listen, l, CREATE_SUSPENDED, &l->Id);
    if (!l->Thread) { l->Users = 1; Release(l); return ERROR_OUTOFMEMORY; }
    ResumeThread(l->Thread);
    *Out = l;
    return ERROR_SUCCESS;
}

DWORD WINAPI BluetoothRegisterForAuthentication(const BLUETOOTH_DEVICE_INFO *Info, HBLUETOOTH_AUTHENTICATION_REGISTRATION *Out, PFN_AUTHENTICATION_CALLBACK f, void *Param) { return Register(Info, Out, f, NULL, Param); }
DWORD WINAPI BluetoothRegisterForAuthenticationEx(const BLUETOOTH_DEVICE_INFO *Info, HBLUETOOTH_AUTHENTICATION_REGISTRATION *Out, PFN_AUTHENTICATION_CALLBACK_EX f, void *Param) { return Register(Info, Out, NULL, f, Param); }

BOOL WINAPI BluetoothUnregisterAuthentication(HBLUETOOTH_AUTHENTICATION_REGISTRATION Handle)
{
    LISTENER *l = Handle;
    if (!l) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    SetEvent(l->End);
    if (GetCurrentThreadId() != l->Id) WaitForSingleObject(l->Thread, 10000); /* programs unload the callback right after this */
    Release(l);
    return TRUE;
}

DWORD WINAPI BluetoothSendAuthenticationResponse(HANDLE Handle, BLUETOOTH_DEVICE_INFO *Info, WCHAR *Code)
{
    char Pin[60] = "";
    if (!Info) return ERROR_INVALID_PARAMETER;
    if (Code && !WideCharToMultiByte(CP_UTF8, 0, Code, -1, Pin, sizeof(Pin), NULL, NULL)) return ERROR_INVALID_PARAMETER;
    return Do("answer yes %s", Pin, 0);
}

/* BLUETOOTH_AUTHENTICATE_RESPONSE: address, method, then what belongs to the method in 32 bytes, then "no" */
typedef struct { BLUETOOTH_ADDRESS Address; BLUETOOTH_AUTHENTICATION_METHOD Method; union { struct { UCHAR Pin[16]; UCHAR Length; } Pin; ULONG Number; UCHAR All[32]; } u; UCHAR No; } RESPONSE;

DWORD WINAPI BluetoothSendAuthenticationResponseEx(HANDLE Handle, void *Param)
{
    const RESPONSE *r = Param;
    char Pin[20] = "";
    if (!r) return ERROR_INVALID_PARAMETER;
    if (r->No) return Do("answer no%s", "", 0);
    if (r->Method == BLUETOOTH_AUTHENTICATION_METHOD_LEGACY) memcpy(Pin, r->u.Pin.Pin, min(r->u.Pin.Length, 16));
    else if (r->Method == BLUETOOTH_AUTHENTICATION_METHOD_PASSKEY) sprintf(Pin, "%06lu", r->u.Number);
    return Do("answer yes %s", Pin, 0);
}

/* ---- Windows' own dialogs ---- */

BOOL WINAPI BluetoothDisplayDeviceProperties(HWND Parent, BLUETOOTH_DEVICE_INFO *Info) { ShowWindow_(Parent); return TRUE; }

/* Meant for choosing gadgets. The user pairs them in our window; the program gets those that weren't paired before */
BOOL WINAPI BluetoothSelectDevices(BLUETOOTH_SELECT_DEVICE_PARAMS *Params)
{
    BLUETOOTH_DEVICE_SEARCH_PARAMS Want = { sizeof(Want), TRUE, TRUE, FALSE, TRUE };
    BLUETOOTH_DEVICE_INFO d = { sizeof(d) }, *All = NULL, *n;
    SHELLEXECUTEINFOW x = { sizeof(x), SEE_MASK_NOCLOSEPROCESS };
    ULONGLONG Before[64];
    DWORD Known = 0, Count = 0, i;
    HANDLE f;
    MSG m;

    if (!Params) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (Params->dwSize != sizeof(*Params)) { SetLastError(ERROR_REVISION_MISMATCH); return FALSE; }
    if ((f = BluetoothFindFirstDevice(&Want, &d)))
    {
        do Before[Known++] = d.Address.ullLong; while (Known < 64 && BluetoothFindNextDevice(f, &d));
        BluetoothFindDeviceClose(f);
    }
    x.hwnd = Params->hwndParent;
    x.lpFile = L"control.exe";
    x.lpParameters = L"bthprops.cpl";
    x.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&x) || !x.hProcess) return FALSE;
    if (x.hwnd) EnableWindow(x.hwnd, FALSE);
    while (MsgWaitForMultipleObjects(1, &x.hProcess, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
    if (x.hwnd) { EnableWindow(x.hwnd, TRUE); SetForegroundWindow(x.hwnd); }
    CloseHandle(x.hProcess);
    d.dwSize = sizeof(d);
    if ((f = BluetoothFindFirstDevice(&Want, &d)))
    {
        do
        {
            for (i = 0; i < Known && Before[i] != d.Address.ullLong; i++);
            if (i < Known || (Params->cNumDevices && Count >= Params->cNumDevices)) continue;
            if (Params->pfnDeviceCallback && !Params->pfnDeviceCallback(Params->pvParam, &d)) continue;
            if (!(n = realloc(All, (Count + 1) * sizeof(d)))) break;
            All = n;
            All[Count++] = d;
        } while (BluetoothFindNextDevice(f, &d));
        BluetoothFindDeviceClose(f);
    }
    Params->pDevices = All;
    Params->cNumDevices = Count;
    if (!Count) SetLastError(ERROR_CANCELLED);
    return Count != 0;
}

BOOL WINAPI BluetoothSelectDevicesFree(BLUETOOTH_SELECT_DEVICE_PARAMS *Params)
{
    if (!Params) return FALSE;
    free(Params->pDevices);
    Params->pDevices = NULL;
    Params->cNumDevices = 0;
    return TRUE;
}
