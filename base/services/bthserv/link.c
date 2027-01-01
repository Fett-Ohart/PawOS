/*
 * PROJECT:     PawOS Bluetooth service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The door to the driver: Linux's sockets
 */
#include "bthserv.h"

BOOL HidDo(HANDLE h, DWORD Code, const void *In, DWORD Size, void *Out, DWORD Room, DWORD *Got)
{
    OVERLAPPED o = { 0 };
    DWORD n = 0, e;
    BOOL ok;

    o.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!o.hEvent) return FALSE;
    ok = DeviceIoControl(h, Code, (void *)In, Size, Out, Room, &n, &o);
    if (!ok && GetLastError() == ERROR_IO_PENDING) ok = GetOverlappedResult(h, &o, &n, TRUE);
    e = GetLastError();
    CloseHandle(o.hEvent);
    if (Got) *Got = n;
    SetLastError(e);
    return ok;
}

/* In, Name and Out are optional. Whatever comes back in the call is in c */
static int Call(HANDLE h, struct pawbt_call *c, const void *In, int Size, void *Out, int Room)
{
    BYTE Small[2048], *b = Small;
    int All = sizeof(*c) + max(Size, Room), r;

    if (All > (int)sizeof(Small) && !(b = malloc(All))) return -12;
    c->size = max(Size, Room);
    memcpy(b, c, sizeof(*c));
    if (Size) memcpy(b + sizeof(*c), In, Size);
    if (HidDo(h, IOCTL_PAWBT, b, sizeof(*c) + Size, b, sizeof(*c) + Room, NULL))
    {
        memcpy(c, b, sizeof(*c));
        r = c->result;
        if (Room && r > 0) memcpy(Out, b + sizeof(*c), min(r, Room));
    }
    else r = GONE;
    if (b != Small) free(b);
    return r;
}

HANDLE BtNew(int Kind, int Protocol)
{
    struct pawbt_call c = { PAWBT_NEW };
    HANDLE h = CreateFileW(PAWBT_DEVICE, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    c.a = Kind;
    c.b = Protocol;
    if (Call(h, &c, NULL, 0, NULL, 0) < 0) { CloseHandle(h); return NULL; }
    return h;
}

int BtBind(HANDLE h, const void *Name, int Size)
{
    struct pawbt_call c = { PAWBT_BIND };
    memcpy(c.name, Name, Size);
    c.name_size = Size;
    return Call(h, &c, NULL, 0, NULL, 0);
}

int BtConnect(HANDLE h, const WHO *w, WORD Psm, WORD Cid, int Ms)
{
    struct pawbt_call c = { PAWBT_CONNECT };
    struct pawbt_l2cap *a = (void *)c.name;
    a->family = PAWBT_FAMILY;
    a->psm = Psm;
    a->cid = Cid;
    a->type = w->Type;
    memcpy(a->address, w->Address, 6);
    c.name_size = sizeof(*a);
    c.ms = Ms;
    return Call(h, &c, NULL, 0, NULL, 0);
}

int BtListen(HANDLE h, int n) { struct pawbt_call c = { PAWBT_LISTEN }; c.a = n; return Call(h, &c, NULL, 0, NULL, 0); }

HANDLE BtAccept(HANDLE Listener, int Kind, int Protocol, WHO *From)
{
    struct pawbt_call c = { PAWBT_ACCEPT };
    struct pawbt_l2cap *a = (void *)c.name;
    HANDLE h = CreateFileW(PAWBT_DEVICE, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    c.handle = (ULONG_PTR)Listener;
    c.ms = -1;
    if (Call(h, &c, NULL, 0, NULL, 0) < 0) { CloseHandle(h); return NULL; }
    if (From) { From->Type = Protocol == PAWBT_L2CAP ? a->type : 0; memcpy(From->Address, Protocol == PAWBT_L2CAP ? a->address : ((struct pawbt_rfcomm *)a)->address, 6); }
    return h;
}

int BtSend(HANDLE h, const void *Data, int Size) { struct pawbt_call c = { PAWBT_SEND }; c.ms = 10000; return Call(h, &c, Data, Size, NULL, 0); }
int BtReceive(HANDLE h, void *Data, int Room, int Ms) { struct pawbt_call c = { PAWBT_RECEIVE }; c.ms = Ms; return Call(h, &c, NULL, 0, Data, Room); }
int BtSet(HANDLE h, int Level, int Option, const void *Data, int Size) { struct pawbt_call c = { PAWBT_SETOPT }; c.a = Level; c.b = Option; return Call(h, &c, Data, Size, NULL, 0); }
int BtGet(HANDLE h, int Level, int Option, void *Data, int Room) { struct pawbt_call c = { PAWBT_GETOPT }; c.a = Level; c.b = Option; return Call(h, &c, NULL, 0, Data, Room); }
int BtSecurity(HANDLE h, int Level) { BYTE s[2] = { (BYTE)Level, 0 }; return BtSet(h, 274, 4, s, 2); } /* SOL_BLUETOOTH, BT_SECURITY */

void BtShut(HANDLE h)
{
    struct pawbt_call c = { PAWBT_SHUTDOWN };
    c.a = 2;
    if (h) HidDo(h, IOCTL_PAWBT, &c, sizeof(c), &c, sizeof(c), NULL);
}

static HANDLE Finish(HANDLE h, struct pawbt_call *c, int Ms, int *Error)
{
    int e;
    c->op = PAWBT_CONNECT;
    c->ms = Ms;
    e = h ? Call(h, c, NULL, 0, NULL, 0) : GONE;
    if (Error) *Error = e;
    if (h && e < 0) { CloseHandle(h); h = NULL; }
    return h;
}

HANDLE BtRfcomm(const WHO *w, BYTE Channel, int Level, int Ms, int *Error)
{
    struct pawbt_call c = { 0 };
    struct pawbt_rfcomm *a = (void *)c.name;
    HANDLE h = BtNew(PAWBT_STREAM, PAWBT_RFCOMM);
    a->family = PAWBT_FAMILY;
    a->channel = Channel;
    memcpy(a->address, w->Address, 6);
    c.name_size = sizeof(*a);
    if (h) BtSecurity(h, Level);
    return Finish(h, &c, Ms, Error);
}

HANDLE BtVoice(const WHO *w, BOOL Wide, int Ms, int *Error)
{
    struct pawbt_call c = { 0 };
    struct pawbt_rfcomm *a = (void *)c.name; /* the same without a channel */
    HANDLE h = BtNew(PAWBT_SEQPACKET, PAWBT_SCO);
    WORD How = Wide ? 0x0003 : 0x0060;
    a->family = PAWBT_FAMILY;
    memcpy(a->address, w->Address, 6);
    c.name_size = 8;
    if (h) BtSet(h, 274, 11, &How, 2); /* BT_VOICE */
    return Finish(h, &c, Ms, Error);
}

HANDLE BtL2cap(const WHO *w, WORD Psm, WORD Cid, int Level, int Ms, int *Error)
{
    HANDLE h = BtNew(PAWBT_SEQPACKET, PAWBT_L2CAP);
    int e = GONE;
    if (!h) { if (Error) *Error = e; return NULL; }
    if (Cid) /* Linux wants to hear about Low Energy before it connects */
    {
        struct pawbt_l2cap a = { PAWBT_FAMILY };
        a.cid = Cid;
        a.type = 1;
        BtBind(h, &a, sizeof(a));
    }
    if (Level) BtSecurity(h, Level);
    e = BtConnect(h, w, Psm, Cid, Ms);
    if (Error) *Error = e;
    if (e < 0) { CloseHandle(h); return NULL; }
    return h;
}
