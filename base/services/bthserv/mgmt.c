/*
 * PROJECT:     PawOS Bluetooth service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The adapter: switching it on, looking around, pairing. In the words of BlueZ's doc/mgmt-api.txt
 */
#include "bthserv.h"

enum { READ_INDEXES = 3, READ_INFO, SET_POWER, SET_DISCOVERABLE, SET_CONNECTABLE, SET_FAST_CONNECTABLE, SET_BONDABLE, SET_SSP = 0xB, SET_LE = 0xD, SET_CLASS,
       SET_NAME, LOAD_LINK_KEYS = 0x12, LOAD_LTKS, DISCONNECT, PIN_REPLY = 0x16, PIN_REFUSE, SET_IO = 0x18, PAIR, CANCEL_PAIR, UNPAIR, CONFIRM_YES, CONFIRM_NO,
       PASSKEY_REPLY, PASSKEY_NO, START_LOOKING = 0x23, STOP_LOOKING, CONFIRM_NAME, SET_DEVICE_ID = 0x28, SET_SECURE = 0x2D, LOAD_IRKS = 0x30, SET_WIDEBAND = 0x47,
       ADD_DEVICE = 0x33, REMOVE_DEVICE };
enum { DONE = 1, STATUS, INDEX_ADDED = 4, INDEX_REMOVED, NEW_SETTINGS, NAME_CHANGED = 8, NEW_LINK_KEY, NEW_LTK, CONNECTED, DISCONNECTED, CONNECT_FAILED,
       ASK_PIN, ASK_CONFIRMATION, ASK_PASSKEY, AUTH_FAILED, FOUND, LOOKING, UNPAIRED = 0x16, SHOW_PASSKEY, NEW_IRK };

ADAPTER Us;
QUESTION Question;

static HANDLE Wire;                 /* the management socket */
static CRITICAL_SECTION One;        /* one command at a time */
static struct { WORD Code; HANDLE Came; int Status, Size; BYTE Data[1024]; } Reply;

static WORD W(const BYTE *p) { return p[0] | p[1] << 8; }
static DWORD D(const BYTE *p) { return W(p) | (DWORD)W(p + 2) << 16; }
static WHO Who(const BYTE *p) { WHO w; w.Type = p[6]; memcpy(w.Address, p, 6); return w; }
static void Put(BYTE *p, const WHO *w) { memcpy(p, w->Address, 6); p[6] = w->Type; }

/* Not for the thread that reads the answers */
static int Command(WORD Code, WORD Index, const void *Data, int Size, void *Out, int Room, int Ms)
{
    BYTE b[4096];
    int r = -1;

    if (Size > (int)sizeof(b) - 6) return -1;
    b[0] = (BYTE)Code; b[1] = Code >> 8; b[2] = (BYTE)Index; b[3] = Index >> 8; b[4] = (BYTE)Size; b[5] = Size >> 8;
    if (Size) memcpy(b + 6, Data, Size);
    EnterCriticalSection(&One);
    ResetEvent(Reply.Came);
    Reply.Code = Code;
    if (Wire && BtSend(Wire, b, 6 + Size) > 0 && !WaitForSingleObject(Reply.Came, Ms))
    {
        r = Reply.Status;
        if (Out) memcpy(Out, Reply.Data, min(Room, Reply.Size));
        if (!r && Code >= SET_POWER && Code <= SET_LE && Reply.Size == 4) { Us.Settings = D(Reply.Data); Us.Power = Us.Settings & 1; } /* the others hear it as an event, we only here */
    }
    Reply.Code = 0;
    LeaveCriticalSection(&One);
    if (r) Log("command %02x: %d", Code, r);
    return r;
}

int Mgmt(WORD Code, const void *Data, int Size, void *Out, int Room, int Ms) { return Us.There ? Command(Code, Us.Index, Data, Size, Out, Room, Ms) : -1; }
static int Switch(WORD Code, BYTE On) { return Mgmt(Code, &On, 1, NULL, 0, 15000); }

/* ---- What the window and the start-up ask for ---- */

int Power(BOOL On)
{
    int r = Switch(SET_POWER, !!On);
    HKEY k;
    DWORD Off = !On;
    if (!r && !RegCreateKeyExA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\BthServ\\Parameters", 0, NULL, 0, KEY_WRITE, NULL, &k, NULL))
    {
        RegSetValueExA(k, "SwitchedOff", 0, REG_DWORD, (BYTE *)&Off, 4);
        RegCloseKey(k);
    }
    return r;
}

int Rename(const char *Name)
{
    BYTE b[260] = { 0 };
    strncpy((char *)b, Name, 247);
    strncpy((char *)b + 249, Name, 10);
    return Mgmt(SET_NAME, b, sizeof(b), NULL, 0, 10000);
}

int Scan(BOOL On)
{
    BYTE Kinds = 7;
    if (!!On == Us.Scanning) return 0;
    return Mgmt(On ? START_LOOKING : STOP_LOOKING, &Kinds, 1, NULL, 0, 10000);
}

int OpenHouse(BOOL On)
{
    BYTE b[3] = { !!On, 0, 0 };
    if (Us.Open == !!On) return 0;
    Us.Open = !!On;
    Switch(SET_BONDABLE, !!On);
    return Mgmt(SET_DISCOVERABLE, b, 3, NULL, 0, 10000);
}

static const char *Reason(int s)
{
    switch (s)
    {
    case 4: case 8: case 0xE: return "It did not answer. Is it switched on and close by?";
    case 5: return "The number was wrong, or the gadget said no.";
    case 0xB: return "The gadget said no.";
    case 0x10: return "Cancelled.";
    case 0xF: return "Bluetooth is switched off.";
    case 0xA: return "Bluetooth is busy. Try again in a moment.";
    }
    return "That did not work. Put the gadget in pairing mode and try again.";
}

int PairWith(const WHO *w)
{
    BYTE b[8];
    GADGET *g;
    int r;

    Scan(FALSE);
    EnterCriticalSection(&Lock);
    g = Find(w, TRUE);
    if (!g || g->Busy) { LeaveCriticalSection(&Lock); return 0xA; }
    g->Busy = TRUE;
    g->Quiet = FALSE;
    g->Trouble[0] = 0;
    InterlockedIncrement(&g->Running);
    LeaveCriticalSection(&Lock);
    Changed();
    Put(b, w);
    b[7] = 4; /* we have a screen and a keyboard */
    Switch(SET_BONDABLE, 1);
    r = Mgmt(PAIR, b, 8, NULL, 0, 90000);
    if (r < 0) Mgmt(CANCEL_PAIR, b, 7, NULL, 0, 5000);
    if (r == 0x13) r = 0; /* it was already */
    if (!Us.Open) Switch(SET_BONDABLE, 0);
    EnterCriticalSection(&Lock);
    g->Busy = FALSE;
    if (Question.What && !memcmp(&Question.Who, &g->Who, sizeof(WHO))) Question.What = ASK_NOTHING;
    if (r) strcpy(g->Trouble, Reason(r));
    else { g->Paired = TRUE; Remember(g); }
    LeaveCriticalSection(&Lock);
    Log("pairing %s: %d", Text(&g->Who), r);
    Changed();
    if (!r) Arrange(g);
    InterlockedDecrement(&g->Running);
    return r;
}

int Answer(BOOL Yes, const char *Code)
{
    QUESTION q;
    BYTE b[24] = { 0 };

    EnterCriticalSection(&Lock);
    q = Question;
    Question.What = ASK_NOTHING;
    LeaveCriticalSection(&Lock);
    Changed();
    if (!q.What) return 1;
    Put(b, &q.Who);
    if (q.What == ASK_SHOW) return Yes ? 0 : Mgmt(CANCEL_PAIR, b, 7, NULL, 0, 5000);
    if (q.What != ASK_TYPE) return Mgmt(Yes ? CONFIRM_YES : CONFIRM_NO, b, 7, NULL, 0, 5000);
    if (q.Pin)
    {
        if (!Yes || !*Code) return Mgmt(PIN_REFUSE, b, 7, NULL, 0, 5000);
        b[7] = (BYTE)min(strlen(Code), 16);
        memcpy(b + 8, Code, b[7]);
        return Mgmt(PIN_REPLY, b, 24, NULL, 0, 5000);
    }
    if (!Yes || !*Code) return Mgmt(PASSKEY_NO, b, 7, NULL, 0, 5000);
    *(DWORD UNALIGNED *)(b + 7) = strtoul(Code, NULL, 10);
    return Mgmt(PASSKEY_REPLY, b, 11, NULL, 0, 5000);
}

int Unpair(const WHO *w)
{
    BYTE b[8];
    Put(b, w);
    if (w->Type) Mgmt(REMOVE_DEVICE, b, 7, NULL, 0, 5000);
    b[7] = 1;
    return Mgmt(UNPAIR, b, 8, NULL, 0, 10000);
}

int CutOff(const WHO *w)
{
    BYTE b[7];
    Put(b, w);
    if (w->Type) Mgmt(REMOVE_DEVICE, b, 7, NULL, 0, 5000);
    return Mgmt(DISCONNECT, b, 7, NULL, 0, 10000);
}

/* Low Energy gadgets sleep, and wake up by calling out: from now on Linux listens for this one */
static void Expect(const WHO *w)
{
    BYTE b[8];
    if (!w->Type) return;
    Put(b, w);
    b[7] = 2;
    Mgmt(ADD_DEVICE, b, 8, NULL, 0, 5000);
}

DWORD WINAPI Expect_(void *p) { Expect(p); free(p); return 0; }

/* ---- Start-up of an adapter ---- */

static DWORD WINAPI Prepare(void *Nothing)
{
    BYTE Info[300], *Keys;
    GADGET *g;
    WHO All[200];
    int n, i, Count = 0;
    DWORD Off = 0, Size = 4;
    char Name[64] = "PawOS";
    static const BYTE Id[8] = { 2, 0, 0x09, 0x12, 0x50, 0x41, 0, 1 }; /* USB numbers, vendor 1209 (pid.codes) */
    static const BYTE Computer[2] = { 1, 0 };

    if (Mgmt(READ_INFO, NULL, 0, Info, sizeof(Info), 10000)) { Log("no word from the adapter"); return 0; }
    memcpy(Us.Address, Info, 6);
    Us.Settings = D(Info + 13);
    Log("adapter %d, version %d, can %x, is %x", Us.Index, Info[6], D(Info + 9), Us.Settings);

    Us.Wide = !!(D(Info + 9) & 1 << 17);

    /* The keys first: after the power is on gadgets may call at any moment */
    Keys = malloc(8192);
    if (!Keys) return 0;
    EnterCriticalSection(&Lock);
    for (n = 0, g = Gadgets; g; g = g->Next) if (g->Keys & KEY_LINK && n < 100) { memcpy(Keys + 3 + n * 25, g->LinkKey, 25); n++; }
    LeaveCriticalSection(&Lock);
    Keys[0] = 0; Keys[1] = (BYTE)n; Keys[2] = 0;
    Mgmt(LOAD_LINK_KEYS, Keys, 3 + n * 25, NULL, 0, 5000);
    EnterCriticalSection(&Lock);
    for (n = 0, g = Gadgets; g; g = g->Next) if (g->Keys & KEY_LTK) for (i = 0; i < 2; i++) if (g->Ltk[i][9] && n < 100) { memcpy(Keys + 2 + n * 36, g->Ltk[i], 36); n++; }
    LeaveCriticalSection(&Lock);
    Keys[0] = (BYTE)n; Keys[1] = 0;
    Mgmt(LOAD_LTKS, Keys, 2 + n * 36, NULL, 0, 5000);
    EnterCriticalSection(&Lock);
    for (n = 0, g = Gadgets; g; g = g->Next) if (g->Keys & KEY_IRK && n < 100) { memcpy(Keys + 2 + n * 23, g->Irk, 23); n++; }
    LeaveCriticalSection(&Lock);
    Keys[0] = (BYTE)n; Keys[1] = 0;
    Mgmt(LOAD_IRKS, Keys, 2 + n * 23, NULL, 0, 5000);
    free(Keys);

    Switch(SET_LE, 1);
    Switch(SET_SSP, 1);
    if (Us.Wide) Us.Wide = !Switch(SET_WIDEBAND, 1);
    Switch(SET_SECURE, 1);
    { BYTE Io = 4; Mgmt(SET_IO, &Io, 1, NULL, 0, 5000); }
    Mgmt(SET_DEVICE_ID, Id, 8, NULL, 0, 5000);
    Mgmt(SET_CLASS, Computer, 2, NULL, 0, 5000);
    GetComputerNameA(Name, (n = sizeof(Name), (DWORD *)&n));
    strcpy(Us.Name, Name);
    Rename(Name);
    Switch(SET_BONDABLE, 0);
    Switch(SET_CONNECTABLE, 1);
    Switch(SET_FAST_CONNECTABLE, 1);
    RegGetValueA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\BthServ\\Parameters", "SwitchedOff", RRF_RT_REG_DWORD, NULL, &Off, &Size);
    if (!Off) Switch(SET_POWER, 1);

    EnterCriticalSection(&Lock);
    for (g = Gadgets; g; g = g->Next) if (g->Paired && Count < 200) All[Count++] = g->Who;
    LeaveCriticalSection(&Lock);
    for (i = 0; i < Count; i++) Expect(&All[i]);
    if (!Off) for (i = 0; i < Count; i++) if (!All[i].Type) /* the older kind: knock once, it may be awake */
    {
        EnterCriticalSection(&Lock);
        g = Find(&All[i], FALSE);
        LeaveCriticalSection(&Lock);
        if (g) Arrange(g);
    }
    Changed();
    return 0;
}

/* ---- Events ---- */

static void FromEir(GADGET *g, const BYTE *p, int n)
{
    int i;
    while (n > 1 && p[0] && p[0] < n)
    {
        int k = p[0] - 1;
        const BYTE *d = p + 2;
        switch (p[1])
        {
        case 8: if (g->Name[0]) break; /* the short name only if there is no better one */
        case 9: k = min(k, (int)sizeof(g->Name) - 1); memcpy(g->Name, d, k); g->Name[k] = 0; break;
        case 0x0D: if (k >= 3) g->Class = d[0] | d[1] << 8 | d[2] << 16; break;
        case 0x19: if (k >= 2) g->Look = W(d); break;
        case 2: case 3:
            for (i = 0; i + 1 < k; i += 2)
            {
                if (W(d + i) == 0x1812 || W(d + i) == 0x1124) g->Can |= IS_HID;
                if (W(d + i) == 0x110B) g->Can |= IS_SINK;
            }
        }
        n -= p[0] + 1;
        p += p[0] + 1;
    }
    if ((g->Class >> 8 & 31) == 5) g->Can |= IS_HID;
    if ((g->Class >> 8 & 31) == 4 && g->Class & 0x200000 && (g->Class >> 2 & 63) != 2) g->Can |= IS_SINK; /* sound, and more than a phone headset */
}

static void Ask(int What, const BYTE *p, DWORD Number, BOOL Pin)
{
    EnterCriticalSection(&Lock);
    Question.What = What;
    Question.Who = Who(p);
    Question.Pin = Pin;
    if (Pin) sprintf(Question.Value, "%lu", Number);
    else sprintf(Question.Value, "%06lu", Number);
    Find(&Question.Who, TRUE);
    LeaveCriticalSection(&Lock);
    Log("question %d about %s: %s", What, Text(&Question.Who), Question.Value);
    Changed();
}

/* Answers to Linux from the reading thread go out without waiting for a reply */
static void Quick(WORD Code, const void *Data, int Size)
{
    BYTE b[64] = { (BYTE)Code, Code >> 8, (BYTE)Us.Index, Us.Index >> 8, (BYTE)Size, 0 };
    memcpy(b + 6, Data, Size);
    BtSend(Wire, b, 6 + Size);
}

/* An old gadget wants a PIN. Keyboards get a number to type, the rest nearly always has 0000 */
static void PinQuestion(const BYTE *p)
{
    BYTE b[24] = { 0 };
    WHO w = Who(p);
    DWORD c = 0, n;
    BOOL Busy = FALSE;
    GADGET *g;

    EnterCriticalSection(&Lock);
    g = Find(&w, FALSE);
    if (g) { c = g->Class; Busy = g->Busy; }
    LeaveCriticalSection(&Lock);
    memcpy(b, p, 7);
    if (!Busy && !Us.Open) { Quick(PIN_REFUSE, b, 7); return; }
    if ((c >> 8 & 31) == 5 && c & 0x40)
    {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        n = 100000 + (t.LowPart * 2654435761u >> 8) % 900000;
        b[7] = (BYTE)sprintf((char *)b + 8, "%lu", n);
        Ask(ASK_SHOW, p, n, TRUE);
    }
    else if ((c >> 8 & 31) == 5 || (c >> 8 & 31) == 4) { b[7] = 4; memcpy(b + 8, "0000", 4); }
    else { Ask(ASK_TYPE, p, 0, TRUE); return; }
    Quick(PIN_REPLY, b, 24);
}

static void Lost(GADGET *g) { HidStop(g); SoundStop(g); }
static DWORD WINAPI LostThread(void *p) { GADGET *g = p; Lost(g); InterlockedDecrement(&g->Running); return 0; }
/* Headphones that are switched on call by themselves, first give them time for it */
static DWORD WINAPI ArrangeThread(void *p) { GADGET *g = p; if (!g->Who.Type) Sleep(3000); if (g->Connected) Arrange(g); InterlockedDecrement(&g->Running); return 0; }

static void Event(WORD Code, WORD Index, const BYTE *p, int n)
{
    GADGET *g = NULL;
    WHO w;

    if (Code == DONE || Code == STATUS)
    {
        if (n < 3) return;
        if (Reply.Code != W(p)) { if (p[2]) Log("late answer to %02x: %d", W(p), p[2]); return; }
        Reply.Status = p[2];
        Reply.Size = min(n - 3, (int)sizeof(Reply.Data));
        memcpy(Reply.Data, p + 3, Reply.Size);
        SetEvent(Reply.Came);
        return;
    }
    if (Code == INDEX_ADDED && !Us.There) { Us.Index = Index; Us.There = TRUE; Run(Prepare, NULL); return; }
    if (!Us.There || Index != Us.Index) return;
    w.Type = 0;
    switch (Code)
    {
    case INDEX_REMOVED:
        Log("adapter gone");
        ZeroMemory(&Us, sizeof(Us));
        Changed();
        return;
    case NEW_SETTINGS:
        if (n >= 4) Us.Settings = D(p);
        Us.Power = Us.Settings & 1;
        Changed();
        return;
    case LOOKING:
        if (n >= 2) Us.Scanning = p[1];
        Changed();
        return;
    case ASK_PIN: if (n >= 8) PinQuestion(p); return;
    case ASK_CONFIRMATION:
        if (n < 12) return;
        EnterCriticalSection(&Lock);
        w = Who(p);
        g = Find(&w, FALSE);
        n = g && g->Busy;
        LeaveCriticalSection(&Lock);
        if (!n && !Us.Open) { Quick(CONFIRM_NO, p, 7); return; } /* nobody here asked for this */
        if (n && p[7]) { Quick(CONFIRM_YES, p, 7); return; } /* no number to compare, and the user picked this gadget a moment ago */
        Ask(p[7] ? ASK_YESNO : ASK_CONFIRM, p, D(p + 8), FALSE);
        return;
    case ASK_PASSKEY: if (n >= 7) Ask(ASK_TYPE, p, 0, FALSE); return;
    case SHOW_PASSKEY: if (n >= 12 && !(Question.What == ASK_SHOW && p[11])) Ask(ASK_SHOW, p, D(p + 7), FALSE); return;
    }

    /* The rest is about one gadget */
    if (n < 7) return;
    if (Code == NEW_LINK_KEY || Code == NEW_LTK) { if (n < 8) return; w = Who(p + 1); }
    else if (Code == NEW_IRK) { if (n < 30) return; w = Who(p + 7); }
    else w = Who(p);
    EnterCriticalSection(&Lock);
    if (Code == NEW_IRK)
    {
        /* Behind a passing address was this one: from now on we know it by its real name */
        WHO r;
        memcpy(r.Address, p + 1, 6);
        r.Type = 2;
        if (memcmp(p + 1, "\0\0\0\0\0", 6) && memcmp(&r, &w, sizeof(w)) && (g = Find(&r, FALSE)))
        {
            GADGET *Old = Find(&w, FALSE), **q;
            if (Old && !Old->Running) { for (q = &Gadgets; *q != Old; q = &(*q)->Next); *q = Old->Next; free(Old); Old = NULL; }
            if (!Old) g->Who = w;
        }
    }
    g = Find(&w, Code == FOUND || Code == CONNECTED || Code == NEW_LINK_KEY || Code == NEW_LTK || Code == NEW_IRK);
    if (!g) { LeaveCriticalSection(&Lock); return; }
    switch (Code)
    {
    case FOUND:
        if (n < 14) break;
        g->Seen = GetTickCount();
        g->Rssi = (signed char)p[7];
        FromEir(g, p + 14, min(n - 14, W(p + 12)));
        if (D(p + 8) & 1) { BYTE b[8]; memcpy(b, p, 7); b[7] = g->Name[0] != 0; Quick(CONFIRM_NAME, b, 8); }
        break;
    case CONNECTED:
        if (n >= 13) FromEir(g, p + 13, min(n - 13, W(p + 11)));
        g->Connected = TRUE;
        g->Seen = GetTickCount();
        Log("connected: %s", Text(&w));
        if (g->Paired && (w.Type || g->Can & IS_SINK) && !g->Busy) { InterlockedIncrement(&g->Running); if (!Run(ArrangeThread, g)) InterlockedDecrement(&g->Running); }
        break;
    case DISCONNECTED:
        g->Connected = g->Ready = FALSE;
        Log("disconnected: %s (%d)", Text(&w), n > 7 ? p[7] : -1);
        InterlockedIncrement(&g->Running);
        if (!Run(LostThread, g)) InterlockedDecrement(&g->Running);
        break;
    case CONNECT_FAILED: Log("no connection to %s: %d", Text(&w), n > 7 ? p[7] : -1); break;
    case AUTH_FAILED:
        Log("pairing failed: %s: %d", Text(&w), n > 7 ? p[7] : -1);
        if (Question.What && !memcmp(&Question.Who, &w, sizeof(w))) Question.What = ASK_NOTHING;
        break;
    case NEW_LINK_KEY:
        if (n < 26) break;
        memcpy(g->LinkKey, p + 1, 25);
        if (p[0]) { g->Keys |= KEY_LINK; g->Paired = TRUE; Remember(g); }
        break;
    case NEW_LTK:
        if (n < 37 || !p[0]) break;
        memcpy(g->Ltk[p[9] ? 1 : 0], p + 1, 36); /* one for each direction; the newer kind has one for both */
        g->Keys |= KEY_LTK;
        g->Paired = TRUE;
        Remember(g);
        break;
    case NEW_IRK:
        if (!p[0]) break;
        memcpy(g->Irk, p + 7, 23);
        g->Keys |= KEY_IRK;
        if (g->Paired) Remember(g);
        break;
    case UNPAIRED: g->Paired = FALSE; g->Keys = 0; Forget(g); break;
    }
    LeaveCriticalSection(&Lock);
    Changed();
}

DWORD WINAPI MgmtThread(void *Nothing)
{
    struct pawbt_hci a = { PAWBT_FAMILY, PAWBT_HCI_NONE, PAWBT_HCI_CONTROL };
    static BYTE b[4096];
    int n;

    InitializeCriticalSection(&One);
    Reply.Came = CreateEventW(NULL, TRUE, FALSE, NULL);
    for (;;)
    {
        HANDLE h;
        while (!(h = BtNew(PAWBT_RAW, PAWBT_HCI))) if (WaitForSingleObject(Stop, 2000) != WAIT_TIMEOUT) return 0; /* no adapter was ever plugged in */
        if (BtBind(h, &a, sizeof(a)) < 0) { CloseHandle(h); Sleep(2000); continue; }
        Wire = h;
        Log("the driver is there");
        {
            BYTE List[6] = { READ_INDEXES, 0, 0xFF, 0xFF, 0, 0 }; /* its answer comes in below, as we are the ones reading */
            BtSend(h, List, 6);
        }
        while ((n = BtReceive(h, b, sizeof(b), 1000)) >= 6 || n == -PAWBT_EAGAIN || n == -PAWBT_ETIMEDOUT)
        {
            if (WaitForSingleObject(Stop, 0) == WAIT_OBJECT_0) break;
            if (n < 6) continue;
            if (W(b) == DONE && W(b + 6) == READ_INDEXES && !Reply.Code)
            {
                if (n >= 13 && W(b + 9)) Event(INDEX_ADDED, W(b + 11), NULL, 0);
                continue;
            }
            Event(W(b), W(b + 2), b + 6, min(n - 6, W(b + 4)));
        }
        Log("the driver is gone (%d)", n);
        Wire = NULL;
        ZeroMemory(&Us, sizeof(Us));
        Changed();
        CloseHandle(h);
        if (WaitForSingleObject(Stop, 1000) != WAIT_TIMEOUT) return 0;
    }
}
