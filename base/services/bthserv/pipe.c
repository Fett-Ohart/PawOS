/*
 * PROJECT:     PawOS Bluetooth service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     \\.\pipe\PawBluetooth: how the Bluetooth window and other programs of the person at this PC talk to us.
 *              One line of UTF-8 in, some lines out:
 *                state               how things are: see State below
 *                wait N              the same, but only once it is no longer the state with number N, or after 15 seconds
 *                scan on|off         look around. Goes off by itself 30 seconds after the last "scan on"
 *                open on|off         others can find this PC, and offer to pair. Off by itself after 30 seconds too
 *                pair|forget|connect|disconnect ADDRESS TYPE
 *                answer yes|no [code]
 *                microphone on|off ADDRESS TYPE   whether programs may use the one of this headset
 *                power on|off
 *              For programs, through bluetoothapis.dll:
 *                radio               this PC's adapter: address and name
 *                list                the older kind of gadgets: address, class, paired, connected, seconds since seen, name
 *                sdp ADDRESS TYPE UUID   what a gadget says about a service (32 hexadecimal digits), in hexadecimal digits
 *                offer RECORD        tell others about a service of this PC (an SDP record in hexadecimal digits), until the pipe closes
 */
#include "bthserv.h"
#include <sddl.h>

static HANDLE News;             /* set and renewed at every change */
static LONG Number = 1;
static DWORD ScanUntil, OpenUntil;

void Changed(void)
{
    HANDLE Old, New = CreateEventW(NULL, TRUE, FALSE, NULL);
    InterlockedIncrement(&Number);
    Old = InterlockedExchangePointer(&News, New);
    if (Old) { SetEvent(Old); CloseHandle(Old); } /* whoever waits has a copy */
}

static const char *Kind(GADGET *g)
{
    DWORD c = g->Class;
    if (g->Look >> 6 == 0xF) switch (g->Look & 63) { case 1: return "keyboard"; case 2: return "mouse"; case 3: case 4: return "pad"; }
    if (g->Look >> 6 == 1) return "phone";
    if (g->Look >> 6 == 2) return "computer";
    if (g->Look >> 6 == 3) return "watch";
    if (g->Look >> 6 == 0x25) return "sound";
    switch (c >> 8 & 31)
    {
    case 1: return "computer";
    case 2: return "phone";
    case 4: return "sound";
    case 5: return c & 0x40 ? "keyboard" : c & 0x80 ? "mouse" : (c >> 2 & 15) == 1 || (c >> 2 & 15) == 2 ? "pad" : "other";
    case 7: return "watch";
    }
    return g->Can & IS_SINK ? "sound" : "other";
}

/* microphone (0 none, 1 not wanted, 2 there, 3 in use) belongs to the gadget before it. The others:
   number N / adapter there power scanning open / question kind address type value / gadget address type paired connected ready busy rssi battery kind|name|trouble */
static int State(char *b, int Room)
{
    GADGET *g;
    int n = 0;
    EnterCriticalSection(&Lock);
    n += _snprintf(b + n, Room - n, "number %ld\nadapter %d %d %d %d %s\n", Number, Us.There, Us.Power, Us.Scanning, Us.Open, Us.Name);
    if (Question.What) n += _snprintf(b + n, Room - n, "question %d %s %d %s\n", Question.What, Text(&Question.Who), Question.Who.Type, Question.Value);
    for (g = Gadgets; g && Room - n > 600; g = g->Next)
    {
        if (!g->Paired && !g->Busy && !g->Connected && (!g->Seen || GetTickCount() - g->Seen > 40000)) continue;
        n += _snprintf(b + n, Room - n, "gadget %s %d %d %d %d %d %d %d %s|%s|%s\n", Text(&g->Who), g->Who.Type, g->Paired, g->Connected, g->Ready, g->Busy, g->Rssi, g->Battery, Kind(g), g->Name, g->Trouble);
        if (HandsState(g)) n += _snprintf(b + n, Room - n, "microphone %d\n", HandsState(g));
    }
    LeaveCriticalSection(&Lock);
    return n;
}

static int List(char *b, int Room)
{
    GADGET *g;
    int n = 0;
    b[0] = 0;
    EnterCriticalSection(&Lock);
    for (g = Gadgets; g && Room - n > 400; g = g->Next)
        if (!g->Who.Type && (g->Paired || g->Connected || g->Seen))
            n += _snprintf(b + n, Room - n, "device %s %lu %d %d %lu %s\n", Text(&g->Who), g->Class, g->Paired, g->Connected, g->Seen ? (GetTickCount() - g->Seen) / 1000 : 999999, g->Name);
    LeaveCriticalSection(&Lock);
    if (!n) n = sprintf(b, "none\n");
    return n;
}

static int Sdp(const WHO *w, const char *a, char *b, int Room)
{
    BYTE Uuid[16], *d;
    unsigned v;
    int i, n;
    for (i = 0; i < 16; i++) if (sscanf(a + 2 * i, "%2x", &v) != 1) return sprintf(b, "no 1\n"); else Uuid[i] = (BYTE)v;
    if (!(d = malloc(12000))) return sprintf(b, "no 1\n");
    n = SdpAskLong(w, Uuid, d, 12000);
    if (n < 0) n = sprintf(b, "no %d\n", -n);
    else
    {
        char *o = b + sprintf(b, "sdp ");
        for (i = 0; i < n; i++) o += sprintf(o, "%02x", d[i]);
        n = (int)(o - b);
    }
    free(d);
    return n;
}

static BOOL Address(const char *s, WHO *w)
{
    unsigned a[6], t, i;
    if (sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x %u", a, a + 1, a + 2, a + 3, a + 4, a + 5, &t) != 7 || t > 2) return FALSE;
    for (i = 0; i < 6; i++) w->Address[5 - i] = (BYTE)a[i];
    w->Type = (BYTE)t;
    return TRUE;
}

static DWORD WINAPI PairThread(void *p) { PairWith(p); free(p); return 0; }

static int Offer(OFFER **o, const char *a, char *b)
{
    BYTE *d = malloc(strlen(a) / 2 + 1);
    unsigned v;
    int n;
    for (n = 0; d && sscanf(a + 2 * n, "%2x", &v) == 1; n++) d[n] = (BYTE)v;
    if (*o) SdpWithdraw(*o);
    *o = d ? SdpOffer(d, n) : NULL;
    free(d);
    return *o ? sprintf(b, "offered %lu\n", SdpHandle(*o)) : sprintf(b, "no 1\n");
}

static int Do(char *b, int n, int Room, OFFER **o)
{
    static const char Sorry[] = "What?\n", Fine[] = "ok\n";
    WHO w, *Copy;
    GADGET *g;
    BOOL On;
    char *a;

    b[n] = 0;
    b[strcspn(b, "\r\n")] = 0;
    a = strchr(b, ' ');
    if (a) *a++ = 0; else a = b + strlen(b);
    On = !strcmp(a, "on");
    if (!strcmp(b, "state")) return State(b, Room);
    if (!strcmp(b, "list")) return List(b, Room);
    if (!strcmp(b, "offer")) return Offer(o, a, b);
    if (!strcmp(b, "radio"))
    {
        WHO Own = { 0 };
        memcpy(Own.Address, Us.Address, 6);
        return Us.There ? sprintf(b, "radio %s %d %d %s\n", Text(&Own), Us.Power, Us.Open, Us.Name) : sprintf(b, "none\n");
    }
    if (!strcmp(b, "wait"))
    {
        HANDLE h = NULL;
        EnterCriticalSection(&Lock); /* Changed doesn't take it, but the copy is made before the number is looked at */
        DuplicateHandle(GetCurrentProcess(), News, GetCurrentProcess(), &h, SYNCHRONIZE, FALSE, 0);
        LeaveCriticalSection(&Lock);
        if (atol(a) == Number && h) { WaitForSingleObject(h, 15000); Sleep(60); } /* changes come in bunches */
        if (h) CloseHandle(h);
        return State(b, Room);
    }
    if (!strcmp(b, "scan")) { ScanUntil = On ? GetTickCount() + 30000 : 0; n = Scan(On); }
    else if (!strcmp(b, "open")) { OpenUntil = On ? GetTickCount() + 30000 : 0; n = OpenHouse(On); }
    else if (!strcmp(b, "power")) n = Power(On);
    else if (!strcmp(b, "answer")) { char *c = strchr(a, ' '); n = Answer(!strncmp(a, "yes", 3), c ? c + 1 : ""); }
    else if (!strcmp(b, "microphone") && a[0])
    {
        On = a[1] == 'n';
        n = 1;
        if (Address(a + (On ? 3 : 4), &w))
        {
            EnterCriticalSection(&Lock);
            g = Find(&w, FALSE);
            if (g) InterlockedIncrement(&g->Running);
            LeaveCriticalSection(&Lock);
            if (g) { HandsAllow(g, On); InterlockedDecrement(&g->Running); Changed(); n = 0; }
        }
    }
    else if (!Address(a, &w)) { strcpy(b, Sorry); return sizeof(Sorry) - 1; }
    else if (!strcmp(b, "sdp")) { char u[33] = ""; if (strlen(a) >= 20 + 32) memcpy(u, a + 20, 32); return Sdp(&w, u, b, Room); }
    else if (!strcmp(b, "pair"))
    {
        n = 0;
        Copy = malloc(sizeof(w));
        if (Copy) { *Copy = w; if (!Run(PairThread, Copy)) free(Copy); }
    }
    else
    {
        EnterCriticalSection(&Lock);
        g = Find(&w, FALSE);
        if (g) InterlockedIncrement(&g->Running);
        LeaveCriticalSection(&Lock);
        n = 1;
        if (g && !strcmp(b, "forget"))
        {
            HidStop(g);
            SoundStop(g);
            Unpair(&w);
            n = 0;
            EnterCriticalSection(&Lock);
            g->Paired = FALSE;
            g->Keys = g->Seen = 0;
            Forget(g);
            LeaveCriticalSection(&Lock);
        }
        if (g && !strcmp(b, "connect")) { g->Quiet = FALSE; Arrange(g); n = 0; }
        if (g && !strcmp(b, "disconnect")) { g->Quiet = TRUE; HidStop(g); SoundStop(g); n = CutOff(&w); }
        if (g) InterlockedDecrement(&g->Running);
        Changed();
    }
    if (n) return sprintf(b, "no %d\n", n);
    strcpy(b, Fine);
    return sizeof(Fine) - 1;
}

static DWORD WINAPI Client(void *Param)
{
    HANDLE p = Param;
    char *b = malloc(32768);
    OFFER *Offer = NULL;
    DWORD n;
    while (b && ReadFile(p, b, 8200, &n, NULL) && n)
    {
        n = Do(b, n, 32768, &Offer);
        if (!WriteFile(p, b, n, &n, NULL)) break;
    }
    if (Offer) SdpWithdraw(Offer);
    free(b);
    DisconnectNamedPipe(p);
    CloseHandle(p);
    return 0;
}

static DWORD WINAPI Housekeeping(void *Nothing)
{
    while (WaitForSingleObject(Stop, 3000) == WAIT_TIMEOUT)
    {
        GADGET **q, *g;
        if (ScanUntil && (int)(GetTickCount() - ScanUntil) > 0) { ScanUntil = 0; Scan(FALSE); }
        else if (ScanUntil && Us.Power && !Us.Scanning && !Question.What)
        {
            BOOL Busy = FALSE;
            EnterCriticalSection(&Lock);
            for (g = Gadgets; g; g = g->Next) Busy |= g->Busy;
            LeaveCriticalSection(&Lock);
            if (!Busy) Scan(TRUE); /* Linux looks for ten seconds and stops */
        }
        if (OpenUntil && (int)(GetTickCount() - OpenUntil) > 0) { OpenUntil = 0; OpenHouse(FALSE); }
        EnterCriticalSection(&Lock); /* strangers who went away */
        for (q = &Gadgets; (g = *q);)
            if (!g->Paired && !g->Busy && !g->Connected && !g->Running && !g->Hid && !g->Sound && GetTickCount() - g->Seen > 120000) { *q = g->Next; free(g); }
            else q = &g->Next;
        LeaveCriticalSection(&Lock);
    }
    return 0;
}

DWORD WINAPI PipeThread(void *Nothing)
{
    SECURITY_ATTRIBUTES s = { sizeof(s) };
    HANDLE p;

    Changed();
    Run(Housekeeping, NULL);
    /* the system, administrators and whoever sits at the PC; nobody over the network */
    ConvertStringSecurityDescriptorToSecurityDescriptorA("D:P(D;;GA;;;NU)(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)", SDDL_REVISION_1, &s.lpSecurityDescriptor, NULL);
    for (;;)
    {
        p = CreateNamedPipeW(L"\\\\.\\pipe\\PawBluetooth", PIPE_ACCESS_DUPLEX, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES, 32768, 1024, 0, s.lpSecurityDescriptor ? &s : NULL);
        if (p == INVALID_HANDLE_VALUE) { Log("pipe: %lu", GetLastError()); if (WaitForSingleObject(Stop, 3000) != WAIT_TIMEOUT) return 0; continue; }
        if (!ConnectNamedPipe(p, NULL) && GetLastError() != ERROR_PIPE_CONNECTED) { CloseHandle(p); Sleep(100); continue; }
        if (!Run(Client, p)) CloseHandle(p);
    }
}
