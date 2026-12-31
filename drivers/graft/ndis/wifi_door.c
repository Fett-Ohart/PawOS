/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     \\.\PawWifi0, where a program looks for networks and joins one (sdk/include/reactos/pawwifi.h),
 *              and the keeper: a thread that joins known networks by itself, also before anybody has signed in.
 *              The joining itself is kernel/families/wifi/join.c.
 *
 * The first card gets the door. A second Wi-Fi card runs, but nobody can tell it what to join.
 */

#include <ndis.h>
#include <graft/host.h>
#include <reactos/pawwifi.h>
#include "wifi_door.h"
#include "wifi_known.h"

extern NDIS_HANDLE WrapperHandle;   /* ndis_glue.c */

#define DOOR_TAG        'wGrG'
#define MOST_KNOWN      32
#define MOST_HEARD      64
#define TICK_MS         2000
#define PATIENCE_MS     25000   /* for a network that joins by itself, then another one gets its turn */
#define USER_PAUSE_MS   60000   /* after a wrong password: the user is typing it again, don't join something else */

static struct
{
    void *Host;                 /* the card the door belongs to */
    PDEVICE_OBJECT Device;
    NDIS_HANDLE Handle;
    KEVENT Lock;                /* a lock that doesn't raise the IRQL: Linux wants PASSIVE_LEVEL */
    KEVENT Wake;
    PKTHREAD Keeper;
    volatile BOOLEAN Stop;
    volatile LONG Scanning;

    void *Kpi;                  /* the rest is under Lock. NULL: closed */
    BOOLEAN Off;                /* the user said leave */
    BOOLEAN ByUser;             /* the present try is the user's own */
    BOOLEAN Save;               /* remember the password once it has worked */
    BOOLEAN Known;              /* came from memory: note that it was used again */
    WIFI_KNOWN Now;             /* on it, or trying */
    ULONG Reason;
    h_u64 Since, QuietUntil, LastScan;
    ULONG KnownCount;
    WIFI_KNOWN List[MOST_KNOWN];
    h_u64 Failed[MOST_KNOWN];   /* when it last didn't work */
} Door;

static void Enter(void) { KeEnterCriticalRegion(); KeWaitForSingleObject(&Door.Lock, Executive, KernelMode, FALSE, NULL); }
static void Leave(void) { KeSetEvent(&Door.Lock, IO_NO_INCREMENT, FALSE); KeLeaveCriticalRegion(); }

/* ---- What's in the air ---- */

/* Can join.c do it? It wants WPA2 with a password and AES, and no obligatory protection of management frames */
static ULONG Security(const struct kpi_wifi_network *n)
{
    const h_u8 *e = n->elements, *end = e + n->elements_length;

    for (; end - e >= 2 && end - e >= 2 + e[1]; e += 2 + e[1])
    {
        const h_u8 *p = e + 2, *stop = p + e[1];
        int i, aes = 0, password = 0;
        if (e[0] != 48) continue;
        if (stop - p < 8 || p[0] != 1) return PAWWIFI_NOT_YET;
        if (p[2] || p[3] != 0x0F || p[4] != 0xAC || (p[5] != 2 && p[5] != 4)) return PAWWIFI_NOT_YET;
        p += 6;
        i = p[0] | p[1] << 8;
        for (p += 2; i-- > 0; p += 4)
        {
            if (stop - p < 4) return PAWWIFI_NOT_YET;
            if (!p[0] && p[1] == 0x0F && p[2] == 0xAC && p[3] == 4) aes = 1;
        }
        if (stop - p < 2) return PAWWIFI_NOT_YET;
        i = p[0] | p[1] << 8;
        for (p += 2; i-- > 0; p += 4)
        {
            if (stop - p < 4) return PAWWIFI_NOT_YET;
            if (!p[0] && p[1] == 0x0F && p[2] == 0xAC && p[3] == 2) password = 1;
        }
        if (stop - p >= 2 && p[0] & 0x40) return PAWWIFI_NOT_YET;
        return aes && password ? PAWWIFI_WPA2 : PAWWIFI_NOT_YET;
    }
    return n->capability & 0x10 ? PAWWIFI_NOT_YET : PAWWIFI_OPEN; /* privacy without RSN: WEP or the first WPA */
}

struct hearing { ULONG Count; PAWWIFI_NETWORK N[MOST_HEARD]; };

static BOOLEAN Same(const PAWWIFI_NAME *a, const UCHAR *Name, ULONG Length)
{
    return a->Length == Length && RtlCompareMemory(a->Name, Name, Length) == Length;
}
static int KnownIndex(const UCHAR *Name, ULONG Length)
{
    ULONG i;
    for (i = 0; i < Door.KnownCount; i++)
        if (Door.List[i].Length == Length && RtlCompareMemory(Door.List[i].Name, Name, Length) == Length) return i;
    return -1;
}

static int BORDER Hear(void *ctx, const struct kpi_wifi_network *n)
{
    struct hearing *h = ctx;
    PAWWIFI_NETWORK *w;
    LONG dbm = (LONG)(n->signal_mbm / 100);
    ULONG security, i;

    if (!n->name_length || n->name_length > 32 || (n->heard_ms_ago > 40000 && !n->connected)) return 0;
    security = Security(n);
    for (i = 0; i < h->Count; i++)
        if (h->N[i].Security == security && Same(&h->N[i].Name, n->name, n->name_length)) break;
    if (i == MOST_HEARD) return 0;
    w = &h->N[i];
    if (i == h->Count)
    {
        h->Count++;
        w->Name.Length = n->name_length;
        RtlCopyMemory(w->Name.Name, n->name, n->name_length);
        w->Security = security;
        w->Known = KnownIndex(n->name, n->name_length) >= 0;
        w->Signal = -200;
    }
    /* Several access points of one name: the one we're on counts, else the strongest */
    if (n->connected || (!w->Joined && dbm > w->Signal))
    {
        w->Signal = dbm;
        w->Channel = n->channel;
    }
    if (n->connected) w->Joined = TRUE;
    return 0;
}
/* Strongest first, ours at the top. Lock held. The caller frees it. */
static struct hearing *Listen(void)
{
    struct hearing *h = ExAllocatePoolWithTag(NonPagedPool, sizeof(*h), DOOR_TAG);
    ULONG i, j;

    if (!h) return NULL;
    RtlZeroMemory(h, sizeof(*h));
    kpi_wifi_networks(Door.Kpi, Hear, h);
    for (i = 1; i < h->Count; i++)
        for (j = i; j && (h->N[j].Joined ? 1000 : h->N[j].Signal) > (h->N[j - 1].Joined ? 1000 : h->N[j - 1].Signal); j--)
        {
            PAWWIFI_NETWORK t = h->N[j];
            h->N[j] = h->N[j - 1];
            h->N[j - 1] = t;
        }
    return h;
}

static int Scan(void)
{
    int err;
    if (InterlockedExchange(&Door.Scanning, 1)) return 0;
    err = kpi_wifi_scan(Door.Kpi, NULL, 0, 0);
    if (err && err != -16) Door.Scanning = 0; /* -16: join.c is scanning, that's just as good */
    Door.LastScan = host_time_ms();
    return err == -16 ? 0 : err;
}

/* ---- Joining. Lock held ---- */

static ULONG State(void)
{
    struct kpi_wifi_joining j;
    RtlZeroMemory(&j, sizeof(j));
    kpi_wifi_joining(Door.Kpi, &j);
    switch (j.why)
    {
    case KPI_WHY_NOT_FOUND:      Door.Reason = PAWWIFI_NOT_FOUND; break;
    case KPI_WHY_WRONG_PASSWORD: Door.Reason = PAWWIFI_WRONG_PASSWORD; break;
    case KPI_WHY_REFUSED:        Door.Reason = PAWWIFI_REFUSED; break;
    case KPI_WHY_CANT:           Door.Reason = PAWWIFI_CANT; break;
    }
    switch (j.state)
    {
    case KPI_JOIN_SEARCHING: return PAWWIFI_SEARCHING;
    case KPI_JOIN_SIGNING_ON: return PAWWIFI_JOINING;
    case KPI_JOIN_HANDSHAKE: return PAWWIFI_HANDSHAKE;
    case KPI_JOIN_ON:        Door.Reason = PAWWIFI_FINE; return PAWWIFI_ON;
    }
    return Door.Now.Length ? PAWWIFI_SEARCHING : PAWWIFI_IDLE; /* it rests between two tries */
}

static int Join(const WIFI_KNOWN *w)
{
    WIFI_KNOWN n = *w;
    int err;

    Door.Reason = PAWWIFI_FINE;
    Door.Off = FALSE;
    Door.Since = host_time_ms();
    err = kpi_wifi_join(Door.Kpi, n.Name, n.Length, n.Password[0] ? n.Password : NULL);
    if (!err) Door.Now = n;
    RtlSecureZeroMemory(&n, sizeof(n));
    return err;
}
static void GiveUp(void)
{
    kpi_wifi_leave(Door.Kpi);
    Door.ByUser = Door.Save = Door.Known = FALSE;
    RtlSecureZeroMemory(&Door.Now, sizeof(Door.Now));
}

static void Tick(void)
{
    ULONG state = State();
    h_u64 now = host_time_ms();
    struct hearing *h;
    ULONG i;
    int best = -1, k;

    if (state == PAWWIFI_ON)
    {
        if (Door.Save || Door.Known) /* it works: remember it, and that it was the last one */
        {
            WifiKnownSave(&Door.Now);
            Door.KnownCount = WifiKnownRead(Door.List, MOST_KNOWN);
            RtlZeroMemory(Door.Failed, sizeof(Door.Failed));
        }
        Door.Save = Door.Known = Door.ByUser = FALSE;
        Door.Since = now; /* if it breaks off, join.c gets some time to come back */
        return;
    }
    if (Door.Off) return;
    if (state != PAWWIFI_IDLE)
    {
        BOOLEAN wrong = Door.Reason == PAWWIFI_WRONG_PASSWORD || Door.Reason == PAWWIFI_CANT;
        if (!wrong && now - Door.Since < PATIENCE_MS) return;
        if (Door.ByUser)
        {
            Door.QuietUntil = now + (wrong ? USER_PAUSE_MS : 10000);
            GiveUp(); /* Reason stays for the window */
            return;
        }
        k = KnownIndex(Door.Now.Name, Door.Now.Length);
        if (!Door.Now.Length) return; /* named in the registry's Options, not ours */
        if (k >= 0) Door.Failed[k] = now;
        /* On with it, if there's nothing better: join.c keeps trying by itself */
    }
    if (now < Door.QuietUntil || !Door.KnownCount) return;

    h = Listen();
    if (!h) return;
    for (i = 0; i < h->Count && best < 0; i++) /* strongest first */
    {
        if (!h->N[i].Known || h->N[i].Security == PAWWIFI_NOT_YET) continue;
        k = KnownIndex(h->N[i].Name.Name, h->N[i].Name.Length);
        /* An open network with the name of one that has a password is a trap. And the other way round it's of no use. */
        if (k < 0 || (h->N[i].Security == PAWWIFI_WPA2) != !!Door.List[k].Password[0]) continue;
        if (!Door.Failed[k] || now - Door.Failed[k] > 120000) best = k;
    }
    ExFreePoolWithTag(h, DOOR_TAG);
    if (best < 0 && state == PAWWIFI_IDLE)
    {
        /* Nobody known is heard. It may be hidden: call the one that was used last by its name, now and then */
        if (now - Door.LastScan < 15000) return;
        for (k = 0; k < (int)Door.KnownCount; k++)
            if ((!Door.Failed[k] || now - Door.Failed[k] > 60000) &&
                (best < 0 || Door.List[k].Used.QuadPart > Door.List[best].Used.QuadPart)) best = k;
        if (best < 0) { Scan(); return; }
        Door.LastScan = now;
    }
    if (best < 0) return;
    if (state != PAWWIFI_IDLE) GiveUp();
    Door.Known = !Join(&Door.List[best]);
}

static VOID NTAPI KeeperThread(PVOID Context)
{
    LARGE_INTEGER wait;
    UNREFERENCED_PARAMETER(Context);
    wait.QuadPart = -10000LL * TICK_MS;
    while (!Door.Stop)
    {
        KeWaitForSingleObject(&Door.Wake, Executive, KernelMode, FALSE, &wait);
        if (Door.Stop) break;
        Enter();
        if (Door.Kpi) Tick();
        Leave();
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* Linux's event thread. It may hold locks of its own, so ours stays out of this. */
BORDER void host_wifi_event(void *host, const struct host_wifi_event *e)
{
    static const char *const Names[] = { "?", "scanned", "connected", "refused", "left", "bad MIC", "radio" };
    UNREFERENCED_PARAMETER(host);
    DbgPrint("graft: Wi-Fi: %s, status %d, %u MHz\n", Names[e->kind < RTL_NUMBER_OF(Names) ? e->kind : 0], e->status, e->mhz);
    if (e->kind == HOST_WIFI_SCANNED) Door.Scanning = 0;
    if (Door.Keeper) KeSetEvent(&Door.Wake, IO_NO_INCREMENT, FALSE);
}

/* ---- The door ---- */

static NTSTATUS Control(ULONG Code, PVOID Buffer, ULONG In, ULONG Out, PULONG_PTR Done)
{
    switch (Code)
    {
    case IOCTL_PAWWIFI_STATE:
    {
        PAWWIFI_STATE *s = Buffer;
        struct kpi_wifi_link link;
        static struct kpi_wifi_card card;
        if (Out < sizeof(*s)) return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(s, sizeof(*s));
        s->Size = sizeof(*s);
        s->State = State();
        s->Reason = Door.Reason;
        s->Scanning = Door.Scanning;
        s->Name.Length = Door.Now.Length;
        RtlCopyMemory(s->Name.Name, Door.Now.Name, sizeof(s->Name.Name));
        if (s->State == PAWWIFI_ON && !kpi_wifi_link(Door.Kpi, &link))
        {
            s->Signal = link.signal_dbm;
            s->SendKbps = link.send_kbps;
            s->ReceiveKbps = link.receive_kbps;
        }
        if (!card.version) kpi_wifi_card(Door.Kpi, &card);
        RtlCopyMemory(s->Chip, card.chip, sizeof(s->Chip) - 1);
        *Done = sizeof(*s);
        return STATUS_SUCCESS;
    }
    case IOCTL_PAWWIFI_SCAN:
        return Scan() ? STATUS_DEVICE_NOT_READY : STATUS_SUCCESS;

    case IOCTL_PAWWIFI_LIST:
    {
        struct hearing *h = Listen();
        if (!h) return STATUS_INSUFFICIENT_RESOURCES;
        *Done = min(h->Count, Out / sizeof(PAWWIFI_NETWORK)) * sizeof(PAWWIFI_NETWORK);
        RtlCopyMemory(Buffer, h->N, *Done);
        ExFreePoolWithTag(h, DOOR_TAG);
        return STATUS_SUCCESS;
    }
    case IOCTL_PAWWIFI_JOIN:
    {
        PAWWIFI_JOIN *j = Buffer;
        WIFI_KNOWN w;
        ULONG n;
        int k, err;
        if (In < sizeof(*j) || !j->Name.Length || j->Name.Length > 32) return STATUS_INVALID_PARAMETER;
        RtlZeroMemory(&w, sizeof(w));
        if (j->UseKnown)
        {
            k = KnownIndex(j->Name.Name, j->Name.Length);
            if (k < 0) return STATUS_NOT_FOUND;
            w = Door.List[k];
        }
        else
        {
            for (n = 0; n < sizeof(j->Password) && j->Password[n]; n++) ;
            if (n == sizeof(j->Password) || (n && n < 8)) return STATUS_INVALID_PARAMETER;
            w.Length = j->Name.Length;
            RtlCopyMemory(w.Name, j->Name.Name, w.Length);
            RtlCopyMemory(w.Password, j->Password, n);
        }
        GiveUp();
        Door.QuietUntil = 0;
        err = Join(&w);
        Door.ByUser = !err;
        Door.Save = !err && j->Remember && !j->UseKnown;
        Door.Known = !err && j->UseKnown;
        RtlSecureZeroMemory(&w, sizeof(w));
        RtlSecureZeroMemory(j, In);
        return err ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
    }
    case IOCTL_PAWWIFI_LEAVE:
        GiveUp();
        Door.Off = TRUE;
        Door.Reason = PAWWIFI_FINE;
        return STATUS_SUCCESS;

    case IOCTL_PAWWIFI_FORGET:
    {
        PAWWIFI_NAME *n = Buffer;
        if (In < sizeof(*n) || !n->Length || n->Length > 32) return STATUS_INVALID_PARAMETER;
        WifiKnownForget(n->Name, n->Length);
        Door.KnownCount = WifiKnownRead(Door.List, MOST_KNOWN);
        RtlZeroMemory(Door.Failed, sizeof(Door.Failed));
        if (Same(n, Door.Now.Name, Door.Now.Length)) { GiveUp(); Door.QuietUntil = host_time_ms() + 10000; }
        return STATUS_SUCCESS;
    }
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS NTAPI Dispatch(PDEVICE_OBJECT Device, PIRP Irp)
{
    PIO_STACK_LOCATION io = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS s = STATUS_SUCCESS;
    ULONG_PTR done = 0;

    UNREFERENCED_PARAMETER(Device);
    if (io->MajorFunction == IRP_MJ_DEVICE_CONTROL)
    {
        Enter();
        if (!Door.Kpi) s = STATUS_DEVICE_NOT_CONNECTED;
        else s = Control(io->Parameters.DeviceIoControl.IoControlCode, Irp->AssociatedIrp.SystemBuffer,
                         io->Parameters.DeviceIoControl.InputBufferLength, io->Parameters.DeviceIoControl.OutputBufferLength, &done);
        Leave();
        if (io->Parameters.DeviceIoControl.IoControlCode == IOCTL_PAWWIFI_JOIN) KeSetEvent(&Door.Wake, IO_NO_INCREMENT, FALSE);
    }
    Irp->IoStatus.Status = s;
    Irp->IoStatus.Information = done;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return s;
}

void WifiDoorStart(void *Host, void *Kpi)
{
    static NDIS_STRING name = RTL_CONSTANT_STRING(L"\\Device\\PawWifi0"), link = RTL_CONSTANT_STRING(L"\\DosDevices\\PawWifi0");
    PDRIVER_DISPATCH calls[IRP_MJ_MAXIMUM_FUNCTION + 1];
    HANDLE thread;

    if (Door.Keeper || Door.Device) return; /* a second card */
    RtlZeroMemory(&Door, sizeof(Door));
    KeInitializeEvent(&Door.Lock, SynchronizationEvent, TRUE);
    KeInitializeEvent(&Door.Wake, SynchronizationEvent, FALSE);
    Door.Host = Host;
    Door.Kpi = Kpi;
    Door.KnownCount = WifiKnownRead(Door.List, MOST_KNOWN);
    Scan();
    if (!NT_SUCCESS(PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, KeeperThread, NULL))) return;
    ObReferenceObjectByHandle(thread, THREAD_ALL_ACCESS, NULL, KernelMode, (PVOID *)&Door.Keeper, NULL);
    ZwClose(thread);

    RtlZeroMemory(calls, sizeof(calls));
    calls[IRP_MJ_CREATE] = calls[IRP_MJ_CLOSE] = calls[IRP_MJ_CLEANUP] = calls[IRP_MJ_DEVICE_CONTROL] = Dispatch;
    if (NdisMRegisterDevice(WrapperHandle, &name, &link, calls, &Door.Device, &Door.Handle) != NDIS_STATUS_SUCCESS)
    {
        Door.Device = NULL;
        DbgPrint("graft: no \\\\.\\PawWifi0, another card has it\n");
        return;
    }
    Door.Device->Flags |= DO_BUFFERED_IO;
    Door.Device->Flags &= ~DO_DEVICE_INITIALIZING;
}

void WifiDoorStop(void *Host)
{
    if (!Door.Keeper || Door.Host != Host) return;
    if (Door.Device) NdisMDeregisterDevice(Door.Handle);
    Enter();
    Door.Kpi = NULL;
    Leave();
    Door.Stop = TRUE;
    KeSetEvent(&Door.Wake, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(Door.Keeper, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Door.Keeper);
    Door.Keeper = NULL;
    Door.Device = NULL;
}
