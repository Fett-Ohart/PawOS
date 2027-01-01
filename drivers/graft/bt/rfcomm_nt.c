/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Bluetooth's serial connections (RFCOMM) for Windows programs: \Device\RfComm speaks TDI, so AFD can make
 *              Winsock sockets of it (AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM). The other half in user mode is dll/win32/wshbth.
 *              Every connection has two threads, one that receives and one that sends, because Linux's calls wait.
 *              A request belongs to whoever takes its cancel routine away. AFD frees its buffers as soon as it has cancelled
 *              a request, so the threads work with memory of their own and touch a request only while they own it.
 */

#include <ntifs.h>
#include <tdikrnl.h>
#include <graft/host_bt.h>
#include <graft/pawbt.h>
#include <graft/rfcomm_tdi.h>

#define TAG 'fRrG'
#define CHUNK 16384             /* what AFD buffers for each direction */
#define SYSTEM_PROCESS 4

/* Winsock's SOCKADDR_BTH behind its family */
#pragma pack(push, 1)
typedef struct { ULONGLONG Address; GUID Service; ULONG Port; } PLACE;
typedef struct { LONG Count; USHORT Length, Type; PLACE Place; } TA_PLACE; /* TRANSPORT_ADDRESS */
#pragma pack(pop)
#define AF_BTH_ 32

typedef struct { void *Listener; PLACE Place; BOOLEAN Listening, Secure; } ADDRESS;

typedef struct CONNECTION CONNECTION;
typedef struct { CONNECTION *Of; LIST_ENTRY List; KEVENT Something; PIRP Current; UCHAR Kind; void *Listener; BOOLEAN Running; } LANE; /* Kind and Listener: of the current one */
struct CONNECTION
{
    LONG Users;
    KSPIN_LOCK Lock;
    LANE In, Out;
    BOOLEAN End, Connected;
    void *Linux;
    PFILE_OBJECT AddressFile;
    PLACE Remote;
};

/* What a request needs once it waits in a lane. In Tail.Overlay.DriverContext[1] */
typedef struct { UCHAR Kind; ULONG Size; void *Listener; PFILE_OBJECT AddressFile; PLACE Place; UCHAR Data[1]; } WORK;

static PDEVICE_OBJECT Device;
static UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\RfComm");
static LONG Threads;

/* ---- Linux ---- */

static int Ask(void *Door, int Op, int a, int b, int Ms, void *Name_, ULONG NameSize, void *Data, ULONG Size, void *Listener)
{
    struct pawbt_call c = { 0 };
    c.op = Op; c.a = a; c.b = b; c.ms = Ms; c.size = Size;
    if (NameSize) { RtlCopyMemory(c.name, Name_, NameSize); c.name_size = NameSize; }
    kpi_bt_ask(Door, &c, Data, Listener, SYSTEM_PROCESS, "rfcomm");
    if (Op == PAWBT_ACCEPT && Name_ && c.result >= 0) RtlCopyMemory(Name_, c.name, sizeof(struct pawbt_rfcomm));
    return c.result;
}

static NTSTATUS Error(int e)
{
    switch (-e)
    {
    case 0: return STATUS_SUCCESS;
    case PAWBT_EINTR: return STATUS_CANCELLED;
    case 1: case PAWBT_EACCES: return STATUS_ACCESS_DENIED;
    case 12: return STATUS_INSUFFICIENT_RESOURCES;
    case PAWBT_ENODEV: case 101: case 113: return STATUS_NETWORK_UNREACHABLE;
    case 98: return STATUS_ADDRESS_ALREADY_EXISTS;
    case 32: case PAWBT_ECONNRESET: case PAWBT_ENOTCONN: case 77: case 103: return STATUS_CONNECTION_RESET;
    case PAWBT_ETIMEDOUT: case PAWBT_EHOSTDOWN: return STATUS_IO_TIMEOUT;
    case PAWBT_ECONNREFUSED: return STATUS_CONNECTION_REFUSED;
    }
    return STATUS_UNSUCCESSFUL;
}

static void ToBytes(ULONGLONG a, UCHAR *b) { int i; for (i = 0; i < 6; i++) b[i] = (UCHAR)(a >> 8 * i); }
static ULONGLONG FromBytes(const UCHAR *b) { ULONGLONG a = 0; int i; for (i = 5; i >= 0; i--) a = a << 8 | b[i]; return a; }

/* The channel of a service, from the gadget's phone book (SDP). Below zero: Linux's error number */
static int Channel(CONNECTION *c, const PLACE *p)
{
    struct pawbt_l2cap To = { PAWBT_FAMILY, 1 };
    UCHAR *b, *q, *g = (UCHAR *)&p->Service, More[17] = { 0 };
    int e, i, n, Turn, Have = 0;
    void *Door;
    static const UCHAR Short[] = { 0x19, 0, 3, 8 }, Long[] = { 0x1C, 0, 0, 0, 3, 0, 0, 0x10, 0, 0x80, 0, 0, 0x80, 0x5F, 0x9B, 0x34, 0xFB, 8 };

    if (!(b = ExAllocatePoolWithTag(NonPagedPool, 1024 + 8192, TAG))) return -12;
    if (kpi_bt_open(&Door)) { ExFreePoolWithTag(b, TAG); return -12; }
    ToBytes(p->Address, To.address);
    e = Ask(Door, PAWBT_NEW, PAWBT_SEQPACKET, PAWBT_L2CAP, 0, NULL, 0, NULL, 0, NULL);
    if (e >= 0) e = Ask(Door, PAWBT_CONNECT, 0, 0, 20000, &To, sizeof(To), NULL, 0, NULL);
    for (Turn = 1; e >= 0 && Turn < 30 && !c->End; Turn++)
    {
        static const UCHAR Head[] = { 0x35, 17, 0x1C }, Tail[] = { 2, 0, 0x35, 3, 9, 0, 4 }; /* the service; 512 bytes at a time; its attribute 4, the way to it */
        q = b;
        *q++ = 6; *q++ = 0; *q++ = (UCHAR)Turn; q += 2;
        RtlCopyMemory(q, Head, 3); q += 3;
        *q++ = g[3]; *q++ = g[2]; *q++ = g[1]; *q++ = g[0]; *q++ = g[5]; *q++ = g[4]; *q++ = g[7]; *q++ = g[6];
        RtlCopyMemory(q, g + 8, 8); q += 8;
        RtlCopyMemory(q, Tail, 7); q += 7;
        RtlCopyMemory(q, More, More[0] + 1); q += More[0] + 1;
        b[3] = 0; b[4] = (UCHAR)(q - b - 5);
        e = Ask(Door, PAWBT_SEND, 0, 0, 5000, NULL, 0, b, (ULONG)(q - b), NULL);
        if (e < 0) break;
        e = Ask(Door, PAWBT_RECEIVE, 0, 0, 10000, NULL, 0, b, 1024, NULL);
        if (e < 0) break;
        n = e >= 8 ? b[5] << 8 | b[6] : 0;
        if (e < 8 || b[0] != 7 || n > e - 8 || Have + n > 8192) { e = -71; break; }
        RtlCopyMemory(b + 1024 + Have, b + 7, n);
        Have += n;
        i = b[7 + n];
        if (!i) break;
        if (i > 16 || 8 + n + i > e) { e = -71; break; }
        RtlCopyMemory(More, b + 7 + n, i + 1);
    }
    if (e >= 0)
    {
        e = -PAWBT_ECONNREFUSED; /* there is no such service */
        for (q = b + 1024, i = 0; i < Have; i++)
        {
            if (i + (int)sizeof(Short) < Have && RtlCompareMemory(q + i, Short, sizeof(Short)) == sizeof(Short)) { e = q[i + sizeof(Short)]; break; }
            if (i + (int)sizeof(Long) < Have && RtlCompareMemory(q + i, Long, sizeof(Long)) == sizeof(Long)) { e = q[i + sizeof(Long)]; break; }
        }
    }
    kpi_bt_close(Door);
    ExFreePoolWithTag(b, TAG);
    return e;
}

/* ---- Lanes ---- */

static void Drop(CONNECTION *c)
{
    if (InterlockedDecrement(&c->Users)) return;
    kpi_bt_close(c->Linux);
    if (c->AddressFile) ObDereferenceObject(c->AddressFile);
    ExFreePoolWithTag(c, TAG);
}

static void FreeWork(WORK *w)
{
    if (!w) return;
    if (w->AddressFile) ObDereferenceObject(w->AddressFile);
    ExFreePoolWithTag(w, TAG);
}

static void Complete(PIRP Irp, NTSTATUS Status, ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NETWORK_INCREMENT);
}

static VOID NTAPI Cancel(PDEVICE_OBJECT Nothing, PIRP Irp)
{
    LANE *l = Irp->Tail.Overlay.DriverContext[0];
    CONNECTION *c = l->Of;
    WORK *w = NULL;
    KIRQL Old;

    InterlockedIncrement(&c->Users);
    IoReleaseCancelSpinLock(Irp->CancelIrql);
    KeAcquireSpinLock(&c->Lock, &Old);
    if (Irp->Tail.Overlay.DriverContext[2]) /* still waits in the lane */
    {
        RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
        w = Irp->Tail.Overlay.DriverContext[1];
    }
    else if (l->Current == Irp) /* the thread is at it: call it back. It sees that the request is no longer its own */
    {
        l->Current = NULL;
        if (l->Kind == TDI_LISTEN) kpi_bt_wake(l->Listener); /* AFD only does this when the whole socket goes */
        else if (l->Kind != TDI_DISCONNECT) kpi_bt_wake(c->Linux);
    }
    KeReleaseSpinLock(&c->Lock, Old);
    FreeWork(w);
    Complete(Irp, STATUS_CANCELLED, 0);
    Drop(c);
}

/* TRUE: the request is ours again, and c->Lock is held so that its buffers may be used. Then Finish */
static BOOLEAN Mine(LANE *l, PIRP Irp, PKIRQL Old)
{
    KeAcquireSpinLock(&l->Of->Lock, Old);
    if (l->Current == Irp && IoSetCancelRoutine(Irp, NULL)) return TRUE;
    KeReleaseSpinLock(&l->Of->Lock, *Old);
    return FALSE;
}

static void Finish(LANE *l, PIRP Irp, KIRQL Old, NTSTATUS Status, ULONG_PTR Information)
{
    l->Current = NULL;
    KeReleaseSpinLock(&l->Of->Lock, Old);
    Complete(Irp, Status, Information);
}

static void Put(PTDI_CONNECTION_INFORMATION i, const PLACE *p)
{
    TA_PLACE *a;
    if (!i || !i->RemoteAddress || i->RemoteAddressLength < (LONG)sizeof(*a)) return;
    a = i->RemoteAddress;
    a->Count = 1;
    a->Length = sizeof(PLACE);
    a->Type = AF_BTH_;
    a->Place = *p;
}

static void Do(LANE *l, PIRP Irp, WORK *w, UCHAR *Room)
{
    CONNECTION *c = l->Of;
    ADDRESS *a = w->AddressFile ? w->AddressFile->FsContext : NULL;
    struct pawbt_rfcomm r = { PAWBT_FAMILY };
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG_PTR Information = 0;
    KIRQL Old;
    int e = 0;

    switch (w->Kind)
    {
    case TDI_CONNECT:
        if (!w->Place.Port || w->Place.Port == MAXULONG) e = Channel(c, &w->Place);
        else e = w->Place.Port;
        if (e > 30) e = -22;
        if (e >= 0)
        {
            w->Place.Port = e;
            r.channel = (UCHAR)e;
            ToBytes(w->Place.Address, r.address);
            e = Ask(c->Linux, PAWBT_NEW, PAWBT_STREAM, PAWBT_RFCOMM, 0, NULL, 0, NULL, 0, NULL);
        }
        if (e >= 0 && a && a->Secure) { UCHAR s[2] = { 2, 0 }; e = Ask(c->Linux, PAWBT_SETOPT, 274, 4, 0, NULL, 0, s, 2, NULL); } /* BT_SECURITY, medium: paired and encrypted */
        if (e >= 0) e = Ask(c->Linux, PAWBT_CONNECT, 0, 0, 30000, &r, sizeof(r), NULL, 0, NULL);
        if (e >= 0) { c->Remote = w->Place; c->Connected = TRUE; }
        Status = Error(min(e, 0));
        break;

    case TDI_LISTEN:
        if (!a->Listening) { e = Ask(a->Listener, PAWBT_LISTEN, 10, 0, 0, NULL, 0, NULL, 0, NULL); a->Listening = e >= 0; }
        if (e >= 0) e = Ask(c->Linux, PAWBT_ACCEPT, 0, 0, -1, &r, 0, NULL, 0, a->Listener);
        if (e >= 0)
        {
            RtlZeroMemory(&c->Remote, sizeof(c->Remote));
            c->Remote.Address = FromBytes(r.address);
            c->Remote.Port = r.channel;
            c->Connected = TRUE;
        }
        Status = Error(min(e, 0));
        break;

    case TDI_SEND:
        e = w->Size ? Ask(c->Linux, PAWBT_SEND, 0, 0, -1, NULL, 0, w->Data, w->Size, NULL) : 0;
        Status = Error(min(e, 0));
        Information = max(e, 0);
        break;

    case TDI_RECEIVE:
        e = Ask(c->Linux, PAWBT_RECEIVE, 0, 0, -1, NULL, 0, Room, min(w->Size, CHUNK), NULL);
        Status = Error(min(e, 0));
        if (e == -PAWBT_EINTR && c->End) Status = STATUS_CONNECTION_RESET;
        if (e == -PAWBT_ECONNRESET) Status = STATUS_SUCCESS; /* Linux says this when the other side hangs up politely. For programs that is the end of the stream */
        Information = max(e, 0);
        break;

    case TDI_DISCONNECT:
        Ask(c->Linux, PAWBT_SHUTDOWN, 2, 0, 0, NULL, 0, NULL, 0, NULL); /* Linux still sends what it has */
        break;
    }
    if (!Mine(l, Irp, &Old)) return;
    if (NT_SUCCESS(Status) && w->Kind == TDI_LISTEN) Put(((PTDI_REQUEST_KERNEL)&IoGetCurrentIrpStackLocation(Irp)->Parameters)->ReturnConnectionInformation, &c->Remote);
    if (w->Kind == TDI_RECEIVE && Information)
    {
        void *To = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority);
        if (To) RtlCopyMemory(To, Room, Information);
        else { Status = STATUS_INSUFFICIENT_RESOURCES; Information = 0; }
    }
    Finish(l, Irp, Old, Status, Information);
}

static VOID NTAPI Lane(PVOID Param)
{
    LANE *l = Param;
    CONNECTION *c = l->Of;
    UCHAR *Room = l == &c->In ? ExAllocatePoolWithTag(NonPagedPool, CHUNK, TAG) : NULL;
    KIRQL Old;

    for (;;)
    {
        PIRP Irp = NULL;
        WORK *w = NULL;
        BOOLEAN End;
        KeWaitForSingleObject(&l->Something, Executive, KernelMode, FALSE, NULL);
        KeAcquireSpinLock(&c->Lock, &Old);
        End = c->End;
        if (!IsListEmpty(&l->List))
        {
            /* a request whose cancel routine is on its way takes itself off the list. Until then it only looks like work */
            Irp = CONTAINING_RECORD(l->List.Flink, IRP, Tail.Overlay.ListEntry);
            if (Irp->Cancel) { Irp = NULL; KeSetEvent(&l->Something, 0, FALSE); }
            else
            {
                RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
                Irp->Tail.Overlay.DriverContext[2] = NULL;
                l->Current = Irp;
                w = Irp->Tail.Overlay.DriverContext[1];
                l->Kind = w->Kind;
                l->Listener = w->Listener;
                if (!IsListEmpty(&l->List)) KeSetEvent(&l->Something, 0, FALSE);
            }
        }
        KeReleaseSpinLock(&c->Lock, Old);
        if (Irp)
        {
            if (w->Kind == TDI_RECEIVE && !Room) { if (Mine(l, Irp, &Old)) Finish(l, Irp, Old, STATUS_INSUFFICIENT_RESOURCES, 0); }
            else Do(l, Irp, w, Room);
            FreeWork(w);
            if (End) KeSetEvent(&l->Something, 0, FALSE);
        }
        else if (End && IsListEmpty(&l->List)) break;
        else { LARGE_INTEGER t; t.QuadPart = -10000; KeDelayExecutionThread(KernelMode, FALSE, &t); }
    }
    if (Room) ExFreePoolWithTag(Room, TAG);
    Drop(c);
    InterlockedDecrement(&Threads);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* Takes w. The request is answered later, by the lane's thread */
static NTSTATUS Queue(CONNECTION *c, LANE *l, PIRP Irp, WORK *w)
{
    NTSTATUS Status = STATUS_PENDING;
    BOOLEAN Start = FALSE;
    KIRQL Old, Old2;
    HANDLE h;

    IoAcquireCancelSpinLock(&Old);
    KeAcquireSpinLock(&c->Lock, &Old2);
    if (Irp->Cancel) Status = STATUS_CANCELLED;
    else if (c->End) Status = STATUS_CONNECTION_INVALID;
    else
    {
        if (!l->Running) { l->Running = Start = TRUE; InterlockedIncrement(&c->Users); InterlockedIncrement(&Threads); }
        IoMarkIrpPending(Irp);
        Irp->Tail.Overlay.DriverContext[0] = l;
        Irp->Tail.Overlay.DriverContext[1] = w;
        Irp->Tail.Overlay.DriverContext[2] = l;
        IoSetCancelRoutine(Irp, Cancel);
        InsertTailList(&l->List, &Irp->Tail.Overlay.ListEntry);
        KeSetEvent(&l->Something, 0, FALSE);
    }
    KeReleaseSpinLock(&c->Lock, Old2);
    IoReleaseCancelSpinLock(Old);
    if (Status != STATUS_PENDING) { FreeWork(w); return Status; }
    if (Start)
    {
        if (NT_SUCCESS(PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, Lane, l))) ZwClose(h);
        else
        {
            KeAcquireSpinLock(&c->Lock, &Old);
            l->Running = FALSE;
            KeReleaseSpinLock(&c->Lock, Old);
            InterlockedDecrement(&Threads);
            Drop(c);
            IoCancelIrp(Irp);
        }
    }
    return STATUS_PENDING;
}

static WORK *NewWork(UCHAR Kind, ULONG Size)
{
    WORK *w = ExAllocatePoolWithTag(NonPagedPool, FIELD_OFFSET(WORK, Data) + Size, TAG);
    if (!w) return NULL;
    RtlZeroMemory(w, FIELD_OFFSET(WORK, Data));
    w->Kind = Kind;
    w->Size = Size;
    return w;
}

/* ---- Requests ---- */

static BOOLEAN Get(PTDI_CONNECTION_INFORMATION i, PLACE *p)
{
    TA_PLACE *a;
    if (!i || !i->RemoteAddress) return FALSE;
    a = i->RemoteAddress; /* AFD doesn't always fill in the length around it */
    if (a->Count < 1 || a->Type != AF_BTH_ || a->Length < sizeof(PLACE)) return FALSE;
    *p = a->Place;
    return TRUE;
}

static NTSTATUS Query(PIRP Irp, PTDI_REQUEST_KERNEL_QUERY_INFORMATION q, ADDRESS *a, CONNECTION *c, PULONG_PTR Done)
{
    union { TDI_MAX_DATAGRAM_INFO Max; struct { ULONG Activity; TA_PLACE a; } Address; TDI_CONNECTION_INFO Connection; TDI_PROVIDER_INFO Provider; } u;
    ULONG Size, Room = Irp->MdlAddress ? MmGetMdlByteCount(Irp->MdlAddress) : 0;
    void *To;

    RtlZeroMemory(&u, sizeof(u));
    switch (q->QueryType)
    {
    case TDI_QUERY_MAX_DATAGRAM_INFO: u.Max.MaxDatagramSize = CHUNK; Size = sizeof(u.Max); break; /* AFD makes its buffers this big */
    case TDI_QUERY_ADDRESS_INFO:
        if (c && c->AddressFile) a = c->AddressFile->FsContext;
        u.Address.a.Count = 1;
        u.Address.a.Length = sizeof(PLACE);
        u.Address.a.Type = AF_BTH_;
        if (a) u.Address.a.Place = a->Place;
        Size = sizeof(u.Address);
        break;
    case TDI_QUERY_CONNECTION_INFO: u.Connection.State = c && c->Connected; Size = sizeof(u.Connection); break;
    case TDI_QUERY_PROVIDER_INFO:
        u.Provider.Version = 0x200;
        u.Provider.MaxSendSize = MAXULONG;
        u.Provider.ServiceFlags = TDI_SERVICE_CONNECTION_MODE | TDI_SERVICE_ERROR_FREE_DELIVERY | TDI_SERVICE_DELAYED_ACCEPTANCE;
        Size = sizeof(u.Provider);
        break;
    default: return STATUS_NOT_SUPPORTED;
    }
    if (!Room || !(To = MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority))) return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(To, &u, min(Size, Room));
    *Done = min(Size, Room);
    return Size > Room ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

static NTSTATUS Transport(PIRP Irp, PIO_STACK_LOCATION s, PULONG_PTR Done)
{
    ULONG_PTR Kind = (ULONG_PTR)s->FileObject->FsContext2;
    ADDRESS *a = Kind == TDI_TRANSPORT_ADDRESS_FILE ? s->FileObject->FsContext : NULL;
    CONNECTION *c = Kind == TDI_CONNECTION_FILE ? s->FileObject->FsContext : NULL;
    PTDI_REQUEST_KERNEL k = (PTDI_REQUEST_KERNEL)&s->Parameters;
    PFILE_OBJECT f;
    NTSTATUS Status;
    WORK *w;
    PLACE p;
    KIRQL Old;

    if (Irp->RequestorMode != KernelMode) return STATUS_ACCESS_DENIED;
    if (s->MinorFunction == TDI_QUERY_INFORMATION) return Query(Irp, (void *)k, a, c, Done);
    if (!c) return STATUS_INVALID_DEVICE_REQUEST;
    switch (s->MinorFunction)
    {
    case TDI_ASSOCIATE_ADDRESS:
        Status = ObReferenceObjectByHandle(((PTDI_REQUEST_KERNEL_ASSOCIATE)k)->AddressHandle, 0, *IoFileObjectType, KernelMode, (PVOID *)&f, NULL);
        if (!NT_SUCCESS(Status)) return Status;
        if (f->DeviceObject != Device || (ULONG_PTR)f->FsContext2 != TDI_TRANSPORT_ADDRESS_FILE) Status = STATUS_INVALID_HANDLE;
        KeAcquireSpinLock(&c->Lock, &Old);
        if (NT_SUCCESS(Status) && c->AddressFile) Status = STATUS_ADDRESS_ALREADY_ASSOCIATED;
        if (NT_SUCCESS(Status)) c->AddressFile = f;
        KeReleaseSpinLock(&c->Lock, Old);
        if (!NT_SUCCESS(Status)) ObDereferenceObject(f);
        return Status;
    case TDI_DISASSOCIATE_ADDRESS:
        KeAcquireSpinLock(&c->Lock, &Old);
        f = c->AddressFile;
        c->AddressFile = NULL;
        KeReleaseSpinLock(&c->Lock, Old);
        if (f) ObDereferenceObject(f);
        return f ? STATUS_SUCCESS : STATUS_ADDRESS_NOT_ASSOCIATED;
    case TDI_CONNECT: case TDI_LISTEN:
        if (s->MinorFunction == TDI_CONNECT && !Get(k->RequestConnectionInformation, &p)) return STATUS_INVALID_ADDRESS_COMPONENT;
        if (c->Connected) return STATUS_CONNECTION_ACTIVE;
        if (!(w = NewWork(s->MinorFunction, 0))) return STATUS_INSUFFICIENT_RESOURCES;
        if (s->MinorFunction == TDI_CONNECT) w->Place = p;
        KeAcquireSpinLock(&c->Lock, &Old);
        if ((w->AddressFile = c->AddressFile)) { ObReferenceObject(w->AddressFile); w->Listener = ((ADDRESS *)w->AddressFile->FsContext)->Listener; }
        KeReleaseSpinLock(&c->Lock, Old);
        if (!w->AddressFile) { FreeWork(w); return STATUS_ADDRESS_NOT_ASSOCIATED; }
        if (w->Kind == TDI_LISTEN && !w->Listener) { FreeWork(w); return STATUS_INVALID_PARAMETER; } /* bound to nothing anybody could call */
        return Queue(c, &c->In, Irp, w);
    case TDI_ACCEPT: return STATUS_SUCCESS; /* the listen did it all */
    case TDI_SEND:
    {
        PTDI_REQUEST_KERNEL_SEND q = (void *)k;
        void *From = q->SendLength ? Irp->MdlAddress ? MmGetSystemAddressForMdlSafe(Irp->MdlAddress, NormalPagePriority) : NULL : c;
        if (!c->Connected) return STATUS_CONNECTION_INVALID;
        if (!From || q->SendLength > 0x100000 || !(w = NewWork(TDI_SEND, q->SendLength))) return STATUS_INSUFFICIENT_RESOURCES;
        if (q->SendLength) RtlCopyMemory(w->Data, From, q->SendLength);
        return Queue(c, &c->Out, Irp, w);
    }
    case TDI_RECEIVE:
        if (!c->Connected) return STATUS_CONNECTION_INVALID;
        if (!Irp->MdlAddress) return STATUS_INVALID_PARAMETER;
        if (!(w = NewWork(TDI_RECEIVE, 0))) return STATUS_INSUFFICIENT_RESOURCES;
        w->Size = min(((PTDI_REQUEST_KERNEL_RECEIVE)k)->ReceiveLength, MmGetMdlByteCount(Irp->MdlAddress));
        return Queue(c, &c->In, Irp, w);
    case TDI_DISCONNECT:
        if (!c->Connected) return STATUS_CONNECTION_INVALID;
        if (!(w = NewWork(TDI_DISCONNECT, 0))) return STATUS_INSUFFICIENT_RESOURCES;
        return Queue(c, &c->Out, Irp, w);
    }
    return STATUS_NOT_SUPPORTED;
}

/* ---- Opening and closing ---- */

static NTSTATUS OpenAddress(PIO_STACK_LOCATION s, const TA_PLACE *t, ULONG Size)
{
    struct pawbt_rfcomm r = { PAWBT_FAMILY };
    ADDRESS *a;
    ULONG i, From, To;
    int e;

    if (Size < sizeof(*t) || t->Count < 1 || t->Type != AF_BTH_ || t->Length < sizeof(PLACE)) return STATUS_INVALID_ADDRESS_COMPONENT;
    if (t->Place.Port > 30 && t->Place.Port != MAXULONG) return STATUS_INVALID_ADDRESS_COMPONENT;
    if (!(a = ExAllocatePoolWithTag(NonPagedPool, sizeof(*a), TAG))) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(a, sizeof(*a));
    a->Place = t->Place;
    if (a->Place.Port) /* somebody may call: MAXULONG is "any channel" */
    {
        e = kpi_bt_open(&a->Listener);
        if (e) { ExFreePoolWithTag(a, TAG); return STATUS_INSUFFICIENT_RESOURCES; }
        e = Ask(a->Listener, PAWBT_NEW, PAWBT_STREAM, PAWBT_RFCOMM, 0, NULL, 0, NULL, 0, NULL);
        From = To = a->Place.Port;
        if (From == MAXULONG) { From = 3; To = 30; }
        if (e >= 0) for (e = -98, i = From; i <= To && e == -98; i++)
        {
            r.channel = (UCHAR)i;
            ToBytes(a->Place.Address, r.address);
            e = Ask(a->Listener, PAWBT_BIND, 0, 0, 0, &r, sizeof(r), NULL, 0, NULL);
            if (e >= 0) a->Place.Port = i;
        }
        if (e < 0) { kpi_bt_close(a->Listener); ExFreePoolWithTag(a, TAG); return Error(e); }
    }
    s->FileObject->FsContext = a;
    s->FileObject->FsContext2 = (PVOID)(ULONG_PTR)TDI_TRANSPORT_ADDRESS_FILE;
    return STATUS_SUCCESS;
}

static NTSTATUS OpenConnection(PIO_STACK_LOCATION s)
{
    CONNECTION *c = ExAllocatePoolWithTag(NonPagedPool, sizeof(*c), TAG);
    if (!c) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(c, sizeof(*c));
    c->Users = 1;
    KeInitializeSpinLock(&c->Lock);
    c->In.Of = c->Out.Of = c;
    InitializeListHead(&c->In.List);
    InitializeListHead(&c->Out.List);
    KeInitializeEvent(&c->In.Something, SynchronizationEvent, FALSE);
    KeInitializeEvent(&c->Out.Something, SynchronizationEvent, FALSE);
    if (kpi_bt_open(&c->Linux)) { ExFreePoolWithTag(c, TAG); return STATUS_INSUFFICIENT_RESOURCES; }
    s->FileObject->FsContext = c;
    s->FileObject->FsContext2 = (PVOID)(ULONG_PTR)TDI_CONNECTION_FILE;
    return STATUS_SUCCESS;
}

static NTSTATUS Create(PIRP Irp, PIO_STACK_LOCATION s)
{
    PFILE_FULL_EA_INFORMATION e = Irp->AssociatedIrp.SystemBuffer;
    ULONG Length = s->Parameters.Create.EaLength, Head;

    s->FileObject->FsContext = NULL;
    s->FileObject->FsContext2 = (PVOID)(ULONG_PTR)TDI_CONTROL_CHANNEL_FILE;
    if (Irp->RequestorMode != KernelMode) return STATUS_ACCESS_DENIED; /* programs come through AFD */
    if (!e) return STATUS_SUCCESS;
    Head = FIELD_OFFSET(FILE_FULL_EA_INFORMATION, EaName) + e->EaNameLength + 1;
    if (Length < sizeof(*e) || Head > Length) return STATUS_INVALID_PARAMETER;
    /* AFD always writes the length of an IP address, so what counts is the length of the whole */
    if (e->EaNameLength == TDI_TRANSPORT_ADDRESS_LENGTH && RtlCompareMemory(e->EaName, TdiTransportAddress, TDI_TRANSPORT_ADDRESS_LENGTH) == TDI_TRANSPORT_ADDRESS_LENGTH)
        return OpenAddress(s, (const TA_PLACE *)((PUCHAR)e + Head), Length - Head);
    if (e->EaNameLength == TDI_CONNECTION_CONTEXT_LENGTH && RtlCompareMemory(e->EaName, TdiConnectionContext, TDI_CONNECTION_CONTEXT_LENGTH) == TDI_CONNECTION_CONTEXT_LENGTH)
        return OpenConnection(s);
    return STATUS_INVALID_PARAMETER;
}

static void Close(PIO_STACK_LOCATION s)
{
    ULONG_PTR Kind = (ULONG_PTR)s->FileObject->FsContext2;
    if (!s->FileObject->FsContext) return;
    if (Kind == TDI_TRANSPORT_ADDRESS_FILE)
    {
        ADDRESS *a = s->FileObject->FsContext;
        if (a->Listener) kpi_bt_close(a->Listener);
        ExFreePoolWithTag(a, TAG);
    }
    else if (Kind == TDI_CONNECTION_FILE)
    {
        CONNECTION *c = s->FileObject->FsContext;
        LANE *l[2] = { &c->In, &c->Out };
        KIRQL Old;
        int i;
        for (i = 0; i < 2; i++) for (;;) /* normally AFD has cancelled everything already */
        {
            PIRP Irp = NULL;
            WORK *w = NULL;
            KeAcquireSpinLock(&c->Lock, &Old);
            c->End = TRUE;
            if (!IsListEmpty(&l[i]->List))
            {
                Irp = CONTAINING_RECORD(l[i]->List.Flink, IRP, Tail.Overlay.ListEntry);
                if (!IoSetCancelRoutine(Irp, NULL)) Irp = NULL; /* its cancel routine is on its way */
                else { RemoveEntryList(&Irp->Tail.Overlay.ListEntry); w = Irp->Tail.Overlay.DriverContext[1]; }
            }
            KeReleaseSpinLock(&c->Lock, Old);
            if (!Irp) break;
            FreeWork(w);
            Complete(Irp, STATUS_CANCELLED, 0);
        }
        kpi_bt_wake(c->Linux);
        KeSetEvent(&c->In.Something, 0, FALSE);
        KeSetEvent(&c->Out.Something, 0, FALSE);
        Drop(c);
    }
}

int rfcomm_irp(void *Of, void *Request, int *Result)
{
    PIRP Irp = Request;
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR Done = 0;

    if (!Device || Of != Device) return 0;
    KeEnterCriticalRegion();
    switch (s->MajorFunction)
    {
    case IRP_MJ_CREATE: Status = Create(Irp, s); break;
    case IRP_MJ_CLEANUP: Status = STATUS_SUCCESS; break;
    case IRP_MJ_CLOSE: Close(s); Status = STATUS_SUCCESS; break;
    case IRP_MJ_INTERNAL_DEVICE_CONTROL: Status = Transport(Irp, s, &Done); break;
    case IRP_MJ_DEVICE_CONTROL: /* from wshbth.dll, through the handle AFD gives it */
        if (s->Parameters.DeviceIoControl.IoControlCode == IOCTL_RFCOMM_SECURE && (ULONG_PTR)s->FileObject->FsContext2 == TDI_TRANSPORT_ADDRESS_FILE)
        {
            ADDRESS *a = s->FileObject->FsContext;
            a->Secure = TRUE;
            Status = STATUS_SUCCESS;
            if (a->Listener) { UCHAR l[2] = { 2, 0 }; Status = Error(min(Ask(a->Listener, PAWBT_SETOPT, 274, 4, 0, NULL, 0, l, 2, NULL), 0)); }
        }
        break;
    }
    KeLeaveCriticalRegion();
    *Result = Status;
    if (Status == STATUS_PENDING) return 1;
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Done;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return 1;
}

int rfcomm_start(void *Driver)
{
    PDRIVER_OBJECT d = Driver;
    NTSTATUS Status = IoCreateDevice(d, 0, &Name, FILE_DEVICE_NETWORK, FILE_DEVICE_SECURE_OPEN, FALSE, &Device);
    if (!NT_SUCCESS(Status)) { Device = NULL; return -1; }
    Device->Flags |= DO_DIRECT_IO;
    Device->Flags &= ~DO_DEVICE_INITIALIZING;
    return 0;
}

/* The driver only goes when nobody has the device open. Threads of closed connections may need a moment more */
void rfcomm_end(void)
{
    LARGE_INTEGER t;
    t.QuadPart = -100000;
    if (Device) IoDeleteDevice(Device);
    Device = NULL;
    while (Threads) KeDelayExecutionThread(KernelMode, FALSE, &t);
    KeDelayExecutionThread(KernelMode, FALSE, &t); /* and to get out of our code */
}
