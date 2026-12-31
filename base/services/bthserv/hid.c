/*
 * PROJECT:     PawOS Bluetooth service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Keyboards, mice and pads. The older kind speaks HIDP over two L2CAP connections, the newer kind GATT. Both end up
 *              in pawhidbus.sys, where PawOS sees them like ones on a USB cable
 */
#include "bthserv.h"

enum { IN_ = 1, OUT_, FEATURE };
typedef struct { WORD Handle; BYTE Id, Kind, Can; WORD Notify; } REPORT;    /* Low Energy */
typedef struct                                                              /* kept in the registry: it never changes, and waking up is faster */
{
    WORD Form, Vendor, Product, Version, Size, Reports;
    WORD Battery, BatteryNotify;
    REPORT Report[32];
    BYTE Descriptor[4096];
} ABOUT;
#define FORM 1

typedef struct HID
{
    GADGET *Of;
    WHO Who;
    HANDLE Control, Interrupt, Pad;
    GATT *Gatt;
    ABOUT a;
    volatile BOOL End;
    HANDLE Thread[3];
    HANDLE Came;                /* an answer on the control connection */
    int Size;
    BYTE Data[1100];
} HID;

/* ---- Common ---- */

static BOOL Plug(HID *h)
{
    struct { PAWHID_GADGET g; BYTE d[4096]; } *c = calloc(1, sizeof(*c));
    const BYTE *b = h->Who.Address;
    int i;
    BOOL ok = FALSE;

    if (!c) return FALSE;
    c->g.Vendor = h->a.Vendor;
    c->g.Product = h->a.Product;
    c->g.Version = h->a.Version;
    c->g.DescriptorSize = h->a.Size;
    memcpy(c->d, h->a.Descriptor, h->a.Size);
    EnterCriticalSection(&Lock);
    if (!MultiByteToWideChar(CP_UTF8, 0, h->Of->Name, -1, c->g.Name, RTL_NUMBER_OF(c->g.Name)) || !c->g.Name[0]) wcscpy(c->g.Name, L"Bluetooth gadget");
    LeaveCriticalSection(&Lock);
    wcscpy(c->g.Maker, L"Bluetooth");
    _snwprintf(c->g.Serial, RTL_NUMBER_OF(c->g.Serial) - 1, L"%02X%02X%02X%02X%02X%02X", b[5], b[4], b[3], b[2], b[1], b[0]);
    for (i = 0; i < 40 && !h->End; i++) /* the last one of that name may still be on its way out */
    {
        h->Pad = CreateFileW(PAWHID_DEVICE, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        if (h->Pad == INVALID_HANDLE_VALUE) { h->Pad = NULL; Log("no pawhidbus: %lu", GetLastError()); break; }
        ok = HidDo(h->Pad, IOCTL_PAWHID_CREATE, c, sizeof(c->g) + h->a.Size, NULL, 0, NULL);
        if (ok) break;
        Log("plugging in: %lu", GetLastError());
        CloseHandle(h->Pad);
        h->Pad = NULL;
        Sleep(250);
    }
    free(c);
    return ok;
}

static void Input(HID *h, const BYTE *Data, int Size) { if (h->Pad && Size > 0) HidDo(h->Pad, IOCTL_PAWHID_INPUT, Data, Size, NULL, 0, NULL); }

static int Classic(HID *h, PAWHID_WISH *w);
static int LowEnergy(HID *h, PAWHID_WISH *w);

/* What PawOS wants: lights, rumble, settings */
static DWORD WINAPI Wishes(void *Param)
{
    HID *h = Param;
    PAWHID_WISH *w = malloc(sizeof(*w));
    while (w && !h->End && HidDo(h->Pad, IOCTL_PAWHID_NEXT, NULL, 0, w, sizeof(*w), NULL))
    {
        w->Status = h->Gatt ? LowEnergy(h, w) : Classic(h, w);
        if (w->Status || (w->What != PAWHID_GET_FEATURE && w->What != PAWHID_GET_INPUT)) w->Size = 0;
        if (w->What != PAWHID_OUTPUT) HidDo(h->Pad, IOCTL_PAWHID_ANSWER, w, FIELD_OFFSET(PAWHID_WISH, Data) + w->Size, NULL, 0, NULL);
    }
    free(w);
    return 0;
}

static DWORD WINAPI StopThread(void *p) { GADGET *g = p; HidStop(g); InterlockedDecrement(&g->Running); return 0; }
static void StopLater(HID *h) /* from its own threads */
{
    if (h->End) return;
    InterlockedIncrement(&h->Of->Running);
    if (!Run(StopThread, h->Of)) InterlockedDecrement(&h->Of->Running);
}

static void Shut(HANDLE s)
{
    struct pawbt_call c = { PAWBT_SHUTDOWN };
    c.a = 2;
    if (s) HidDo(s, IOCTL_PAWBT, &c, sizeof(c), &c, sizeof(c), NULL);
}

static void Free(HID *h)
{
    int i;
    h->End = TRUE;
    Shut(h->Interrupt);
    Shut(h->Control);
    if (h->Gatt) GattClose(h->Gatt);
    SetEvent(h->Came);
    for (i = 0; i < 3; i++) if (h->Thread[i])
    {
        while (WaitForSingleObject(h->Thread[i], 100) == WAIT_TIMEOUT) if (h->Pad) CancelIoEx(h->Pad, NULL);
        CloseHandle(h->Thread[i]);
    }
    if (h->Interrupt) CloseHandle(h->Interrupt);
    if (h->Control) CloseHandle(h->Control);
    if (h->Pad) CloseHandle(h->Pad);
    CloseHandle(h->Came);
    free(h);
}

void HidStop(GADGET *g)
{
    HID *h;
    EnterCriticalSection(&Lock);
    h = g->Hid;
    g->Hid = NULL;
    g->Ready = FALSE;
    LeaveCriticalSection(&Lock);
    if (!h) return;
    Free(h);
    Log("%s: unplugged", Text(&g->Who));
    Changed();
}

/* ---- The older kind ---- */

static BOOL AskSdp(HID *h)
{
    BYTE *b = malloc(8192);
    PART p, Records, r, a, q, x;
    int n, t;
    BOOL ok = FALSE;

    if (!b) return FALSE;
    n = SdpAsk(&h->Who, 0x1124, b, 8192);
    if (n < 0) Log("%s: no phone book (%d)", Text(&h->Who), n);
    p.p = b; p.n = max(n, 0);
    if (SdpNext(&p, &t, &Records) && SdpNext(&Records, &t, &r) && SdpAttribute(r, 0x206, &t, &a) && SdpNext(&a, &t, &q))
        while (SdpNext(&q, &t, &x)) if (t == 4 && x.n > 0 && x.n <= (int)sizeof(h->a.Descriptor))
        {
            memcpy(h->a.Descriptor, x.p, x.n);
            h->a.Size = (WORD)x.n;
            ok = TRUE;
        }
    if (ok && (n = SdpAsk(&h->Who, 0x1200, b, 8192)) > 0)
    {
        p.p = b; p.n = n;
        if (SdpNext(&p, &t, &Records) && SdpNext(&Records, &t, &r))
        {
            if (SdpAttribute(r, 0x201, &t, &a)) h->a.Vendor = (WORD)SdpNumber(a);
            if (SdpAttribute(r, 0x202, &t, &a)) h->a.Product = (WORD)SdpNumber(a);
            if (SdpAttribute(r, 0x203, &t, &a)) h->a.Version = (WORD)SdpNumber(a);
        }
    }
    free(b);
    return ok;
}

static DWORD WINAPI InterruptReader(void *Param)
{
    HID *h = Param;
    BYTE b[2048];
    int n;
    while (!h->End)
    {
        n = BtReceive(h->Interrupt, b, sizeof(b), 5000);
        if (n == -PAWBT_EAGAIN || n == -PAWBT_ETIMEDOUT) continue;
        if (n <= 0) break;
        if (b[0] == 0xA1) Input(h, b + 1, n - 1);
    }
    StopLater(h);
    return 0;
}

static DWORD WINAPI ControlReader(void *Param)
{
    HID *h = Param;
    BYTE b[1100];
    int n;
    while (!h->End)
    {
        n = BtReceive(h->Control, b, sizeof(b), 5000);
        if (n == -PAWBT_EAGAIN || n == -PAWBT_ETIMEDOUT) continue;
        if (n <= 0) break;
        if (b[0] == 0x15) break; /* it wants to be forgotten; that is for the user to decide */
        if (b[0] >> 4 == 0 || b[0] >> 4 == 0xA) { memcpy(h->Data, b, n); h->Size = n; SetEvent(h->Came); }
    }
    StopLater(h);
    return 0;
}

static int Classic(HID *h, PAWHID_WISH *w)
{
    BYTE b[PAWHID_MAX_REPORT + 1];
    int n, Kind = w->What == PAWHID_GET_INPUT ? IN_ : w->What == PAWHID_SET_OUTPUT ? OUT_ : FEATURE;

    if (w->What == PAWHID_OUTPUT)
    {
        b[0] = 0xA2;
        memcpy(b + 1, w->Data, w->Size);
        return BtSend(h->Interrupt, b, 1 + w->Size) < 0;
    }
    ResetEvent(h->Came);
    if (w->What == PAWHID_SET_FEATURE || w->What == PAWHID_SET_OUTPUT)
    {
        b[0] = 0x50 | Kind;
        memcpy(b + 1, w->Data, w->Size);
        n = 1 + w->Size;
    }
    else
    {
        n = 0;
        b[n++] = 0x48 | Kind;
        if (w->Report) b[n++] = (BYTE)w->Report;
        b[n++] = (BYTE)w->Size; b[n++] = (BYTE)(w->Size >> 8);
    }
    if (BtSend(h->Control, b, n) < 0 || WaitForSingleObject(h->Came, 5000) || h->End) return 1;
    if (h->Data[0] >> 4 == 0) return w->What == PAWHID_SET_FEATURE || w->What == PAWHID_SET_OUTPUT ? h->Data[0] : 1;
    w->Size = min(h->Size - 1, PAWHID_MAX_REPORT);
    memcpy(w->Data, h->Data + 1, w->Size);
    return 0;
}

/* ---- The newer kind ---- */

static void News(void *Context, WORD Handle, const BYTE *Data, int Size)
{
    HID *h = Context;
    BYTE b[601];
    int i;
    if (Handle && Handle == h->a.Battery && Size) { h->Of->Battery = Data[0]; Changed(); return; }
    for (i = 0; i < h->a.Reports; i++) if (h->a.Report[i].Handle == Handle && h->a.Report[i].Kind == IN_)
    {
        b[0] = h->a.Report[i].Id;
        memcpy(b + 1, Data, Size);
        if (b[0]) Input(h, b, Size + 1);
        else Input(h, b + 1, Size);
        return;
    }
}

static int LowEnergy(HID *h, PAWHID_WISH *w)
{
    int i, n, Skip = w->Report ? 1 : 0, Kind = w->What == PAWHID_GET_INPUT ? IN_ : w->What == PAWHID_OUTPUT || w->What == PAWHID_SET_OUTPUT ? OUT_ : FEATURE;
    for (i = 0; i < h->a.Reports; i++) if (h->a.Report[i].Kind == Kind && h->a.Report[i].Id == w->Report)
    {
        REPORT *r = &h->a.Report[i];
        if (w->What == PAWHID_GET_INPUT || w->What == PAWHID_GET_FEATURE)
        {
            w->Data[0] = (BYTE)w->Report;
            n = GattRead(h->Gatt, r->Handle, w->Data + Skip, 512);
            if (n < 0) return 1;
            w->Size = n + Skip;
            return 0;
        }
        if ((int)w->Size < Skip) return 1;
        return GattWrite(h->Gatt, r->Handle, w->Data + Skip, w->Size - Skip, !(Kind == OUT_ && r->Can & 4)) < 0;
    }
    return 1;
}

static BOOL AskGatt(HID *h)
{
    CHARACTERISTIC c[48];
    WORD Range[2];
    BYTE b[16];
    int n, i;
    ABOUT *a = &h->a;

    n = GattService(h->Gatt, 0x1812, Range);
    if (n < 0) { Log("%s: not a keyboard, mouse or pad (%d)", Text(&h->Who), n); return FALSE; }
    n = GattCharacteristics(h->Gatt, Range, c, 48);
    for (i = 0; i < n; i++)
    {
        if (c[i].Uuid == 0x2A4B) /* the report map */
        {
            int s = GattRead(h->Gatt, c[i].Handle, a->Descriptor, sizeof(a->Descriptor));
            if (s <= 0) { Log("%s: its report map stays secret (%d)", Text(&h->Who), s); return FALSE; }
            a->Size = (WORD)s;
        }
        if (c[i].Uuid == 0x2A4D && a->Reports < RTL_NUMBER_OF(a->Report))
        {
            REPORT *r = &a->Report[a->Reports];
            WORD d = GattDescriptor(h->Gatt, &c[i], 0x2908);
            if (!d || GattRead(h->Gatt, d, b, 2) != 2) continue;
            r->Handle = c[i].Handle;
            r->Can = c[i].Can;
            r->Id = b[0];
            r->Kind = b[1];
            r->Notify = r->Kind == IN_ ? GattDescriptor(h->Gatt, &c[i], 0x2902) : 0;
            a->Reports++;
        }
    }
    if (!a->Size || !a->Reports) return FALSE;
    if (!GattService(h->Gatt, 0x180A, Range) && (n = GattCharacteristics(h->Gatt, Range, c, 48)) > 0)
        for (i = 0; i < n; i++) if (c[i].Uuid == 0x2A50 && GattRead(h->Gatt, c[i].Handle, b, 7) == 7)
        {
            a->Vendor = b[1] | b[2] << 8;
            a->Product = b[3] | b[4] << 8;
            a->Version = b[5] | b[6] << 8;
        }
    if (!GattService(h->Gatt, 0x180F, Range) && (n = GattCharacteristics(h->Gatt, Range, c, 48)) > 0)
        for (i = 0; i < n; i++) if (c[i].Uuid == 0x2A19) { a->Battery = c[i].Handle; a->BatteryNotify = GattDescriptor(h->Gatt, &c[i], 0x2902); }
    return GattAlive(h->Gatt);
}

/* ---- Starting ---- */

static BOOL Cached(HID *h)
{
    int n = LoadBytes(h->Of, "Hid", &h->a, sizeof(h->a));
    if (n > (int)FIELD_OFFSET(ABOUT, Descriptor) && h->a.Form == FORM && h->a.Size == n - FIELD_OFFSET(ABOUT, Descriptor) && h->a.Reports <= RTL_NUMBER_OF(h->a.Report)) return TRUE;
    ZeroMemory(&h->a, sizeof(h->a));
    h->a.Form = FORM;
    return FALSE;
}

/* Control and Interrupt: connections that the gadget made, or NULL to make them */
static BOOL Start(GADGET *g, HANDLE Control, HANDLE Interrupt)
{
    HID *h = calloc(1, sizeof(*h));
    BOOL ok = FALSE, Known;
    int i, e = 0;

    if (!h) return FALSE;
    h->Of = g;
    h->Who = g->Who;
    h->Control = Control;
    h->Interrupt = Interrupt;
    h->Came = CreateEventW(NULL, FALSE, FALSE, NULL);
    Known = Cached(h);
    if (h->Who.Type)
    {
        BYTE On[2] = { 1, 0 }, b;
        h->Gatt = GattOpen(&h->Who, News, h);
        if (h->Gatt && (Known || AskGatt(h)))
        {
            ok = Plug(h);
            for (i = 0; ok && i < h->a.Reports; i++) if (h->a.Report[i].Notify && (e = GattWrite(h->Gatt, h->a.Report[i].Notify, On, 2, TRUE)) < 0)
            {
                Log("%s: report %d stays quiet (%d)", Text(&h->Who), h->a.Report[i].Id, e);
                if (Known && e != GONE) { SaveBytes(g, "Hid", NULL, 0); ok = FALSE; } /* not what we remember: ask anew next time */
            }
            if (ok && h->a.Battery && GattRead(h->Gatt, h->a.Battery, &b, 1) == 1) { g->Battery = b; if (h->a.BatteryNotify) GattWrite(h->Gatt, h->a.BatteryNotify, On, 2, TRUE); }
            ok = ok && GattAlive(h->Gatt);
        }
    }
    else if (Known || AskSdp(h))
    {
        if (!h->Control) h->Control = BtL2cap(&h->Who, 17, 0, MEDIUM, 20000, &e);
        if (h->Control && !h->Interrupt) h->Interrupt = BtL2cap(&h->Who, 19, 0, MEDIUM, 20000, &e);
        if (h->Interrupt) ok = Plug(h);
        else Log("%s: does not take the call (%d)", Text(&h->Who), e);
    }
    if (ok && !Known) SaveBytes(g, "Hid", &h->a, FIELD_OFFSET(ABOUT, Descriptor) + h->a.Size);
    if (ok)
    {
        EnterCriticalSection(&Lock);
        if (g->Hid || g->Forgotten) ok = FALSE;
        else { g->Hid = h; g->Ready = TRUE; g->Can |= IS_HID; g->Trouble[0] = 0; }
        LeaveCriticalSection(&Lock);
    }
    if (!ok) { Free(h); return FALSE; }
    h->Thread[0] = CreateThread(NULL, 0, Wishes, h, 0, NULL);
    if (!h->Gatt)
    {
        h->Thread[1] = CreateThread(NULL, 0, InterruptReader, h, 0, NULL);
        h->Thread[2] = CreateThread(NULL, 0, ControlReader, h, 0, NULL);
    }
    Log("%s: plugged in", Text(&g->Who));
    Changed();
    return TRUE;
}

static DWORD WINAPI Starter(void *Param)
{
    GADGET *g = Param;
    int i;
    for (i = 0; i < 2 && !Start(g, NULL, NULL); i++) if (!g->Connected || g->Hid) break;
    EnterCriticalSection(&Lock);
    g->Busy = FALSE;
    LeaveCriticalSection(&Lock);
    Changed();
    InterlockedDecrement(&g->Running);
    return 0;
}

void HidStart(GADGET *g)
{
    EnterCriticalSection(&Lock);
    if (g->Hid || g->Busy || g->Forgotten) { LeaveCriticalSection(&Lock); return; }
    g->Busy = TRUE;
    InterlockedIncrement(&g->Running);
    LeaveCriticalSection(&Lock);
    if (!Run(Starter, g)) { g->Busy = FALSE; InterlockedDecrement(&g->Running); }
}

/* An older gadget calls us: first the control connection, then the other */
static struct { WHO Who; HANDLE Control; } Half[8];

typedef struct { GADGET *g; HANDLE Control, Interrupt; } CALLER;
static DWORD WINAPI TakeCall(void *Param)
{
    CALLER *c = Param;
    HidStop(c->g);
    Start(c->g, c->Control, c->Interrupt);
    InterlockedDecrement(&c->g->Running);
    free(c);
    return 0;
}

DWORD WINAPI HidListen(void *Param)
{
    WORD Psm = (WORD)(ULONG_PTR)Param;
    while (WaitForSingleObject(Stop, 0) == WAIT_TIMEOUT)
    {
        struct pawbt_l2cap a = { PAWBT_FAMILY };
        HANDLE l = BtNew(PAWBT_SEQPACKET, PAWBT_L2CAP), h;
        WHO w;
        a.psm = Psm;
        BtSecurity(l, MEDIUM);
        if (l && BtBind(l, &a, sizeof(a)) >= 0 && BtListen(l, 5) >= 0)
            while ((h = BtAccept(l, PAWBT_SEQPACKET, PAWBT_L2CAP, &w)))
            {
                GADGET *g;
                CALLER *c = NULL;
                int i;
                EnterCriticalSection(&Lock);
                g = Find(&w, FALSE);
                if (!g || !g->Paired) { LeaveCriticalSection(&Lock); Log("%s calls, but nobody knows it", Text(&w)); CloseHandle(h); continue; }
                for (i = 0; i < 8 && !(Half[i].Control && !memcmp(&Half[i].Who, &w, sizeof(w))); i++);
                if (Psm == 17)
                {
                    if (i == 8) for (i = 0; i < 7 && Half[i].Control; i++);
                    if (Half[i].Control) CloseHandle(Half[i].Control);
                    Half[i].Who = w;
                    Half[i].Control = h;
                }
                else if (i < 8 && (c = calloc(1, sizeof(*c))))
                {
                    c->g = g;
                    c->Control = Half[i].Control;
                    c->Interrupt = h;
                    Half[i].Control = NULL;
                    g->Quiet = FALSE;
                    InterlockedIncrement(&g->Running);
                }
                LeaveCriticalSection(&Lock);
                if (Psm == 19 && !c) CloseHandle(h);
                if (c && !Run(TakeCall, c)) { InterlockedDecrement(&g->Running); CloseHandle(c->Control); CloseHandle(h); free(c); }
            }
        if (l) CloseHandle(l);
        WaitForSingleObject(Stop, 3000);
    }
    return 0;
}
