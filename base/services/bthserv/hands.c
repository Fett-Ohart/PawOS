/*
 * PROJECT:     PawOS Bluetooth service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The microphone of headphones. To them we are a phone (Hands-Free Profile 1.8, we are the "audio gateway"), and a
 *              program that records is a call. Music and microphone don't fit through the air together, so while it lasts everything
 *              the PC plays goes the way of the call too: mono, in the quality of one. libsbc packs the better of the two kinds (mSBC)
 */
#include "bthserv.h"
#include <reactos/libs/audiosrv/audioengine.h>
#include <math.h>
#include <sbc.h>

#define RATE 48000
#define RING (RATE / 2)
#define DEEP 24                         /* how many samples the filter looks back, at the slower rate */
#define QUEUE 8192
#define LINGER 1500                     /* ms: programs often stop and start again */
enum { PLAIN = 1, WIDE = 2 };           /* Bluetooth's numbers for CVSD, 8 kHz, and mSBC, 16 kHz */

typedef struct { int Times, At; float Tap[DEEP * 6], Past[DEEP * 6]; } FILTER;

typedef struct HANDS
{
    GADGET *Of;
    WHO Who;
    HANDLE Line, Reader, Bringer;       /* the connection for words, and the threads */
    HANDLE News, Answer;
    volatile BOOL End, Gone, Ready;
    volatile BOOL Negotiates, Talking;
    volatile int Codecs, Codec;         /* Codecs: one bit each */
    BOOL NoWide;                        /* it didn't work with this one */
    HANDLE Pipe, Section;
    PAE_RING Ring;
    CRITICAL_SECTION Mouth, One;        /* for the line; for the filter and the queue */
    FILTER Down;
    SHORT Queue[QUEUE];                 /* what the PC plays, at the rate of the call */
    int Fill;
} HANDS;

/* ---- From 48 kHz to the rate of a call and back ---- */

static void FilterInit(FILTER *f, int Times)
{
    int i, n = DEEP * Times;
    double Sum = 0, x;
    memset(f, 0, sizeof(*f));
    f->Times = Times;
    for (i = 0; i < n; i++)
    {
        x = (i - (n - 1) / 2.0) * 0.9 / Times; /* a bit below half of the slower rate */
        f->Tap[i] = (float)((x ? sin(3.14159265358979 * x) / (3.14159265358979 * x) : 1) * (0.54 - 0.46 * cos(6.28318530717959 * i / (n - 1))));
        Sum += f->Tap[i];
    }
    for (i = 0; i < n; i++) f->Tap[i] /= (float)Sum;
}

/* One in, TRUE when there is one out */
static BOOL FilterDown(FILTER *f, float In, float *Out)
{
    int n = DEEP * f->Times, i;
    float Sum = 0;
    memmove(f->Past, f->Past + 1, (n - 1) * sizeof(float));
    f->Past[n - 1] = In;
    if (++f->At < f->Times) return FALSE;
    f->At = 0;
    for (i = 0; i < n; i++) Sum += f->Past[i] * f->Tap[i];
    *Out = Sum;
    return TRUE;
}

/* One in, Times out */
static void FilterUp(FILTER *f, float In, float *Out)
{
    int i, k;
    memmove(f->Past + 1, f->Past, (DEEP - 1) * sizeof(float));
    f->Past[0] = In;
    for (i = 0; i < f->Times; i++)
    {
        float Sum = 0;
        for (k = 0; k < DEEP; k++) Sum += f->Past[k] * f->Tap[i + k * f->Times];
        Out[i] = Sum * f->Times;
    }
}

/* ---- Words. They ask, we answer; what we say by ourselves starts with a plus as well ---- */

static void Say(HANDS *h, const char *Format, ...)
{
    char b[300] = "\r\n";
    va_list a;
    int n;
    va_start(a, Format);
    n = _vsnprintf(b + 2, sizeof(b) - 5, Format, a);
    va_end(a);
    if (n < 0) return;
    memcpy(b + 2 + n, "\r\n", 2);
    EnterCriticalSection(&h->Mouth);
    BtSend(h->Line, b, n + 4);
    LeaveCriticalSection(&h->Mouth);
}

static void Battery(HANDS *h, int Percent)
{
    if (Percent < 0 || Percent > 100 || h->Of->Battery == Percent) return;
    h->Of->Battery = Percent;
    Changed();
}

static void Word(HANDS *h, char *w)
{
    int a, b, i;
    char *p;

    if (!strncmp(w, "AT+BRSF=", 8))
    {
        h->Negotiates = Us.Wide && atoi(w + 8) & 0x80;
        Say(h, "+BRSF: %d", Us.Wide ? 0x600 : 0x400); /* we know their battery, and can choose how sound is packed */
    }
    else if (!strncmp(w, "AT+BAC=", 7))
    {
        for (a = 0, p = w + 7; *p; p += strcspn(p, ","), p += *p == ',') if ((i = atoi(p)) > 0 && i < 31) a |= 1 << i;
        h->Codecs = a;
    }
    else if (!strcmp(w, "AT+CIND=?"))
        Say(h, "+CIND: (\"call\",(0,1)),(\"callsetup\",(0-3)),(\"service\",(0,1)),(\"signal\",(0-5)),(\"roam\",(0,1)),(\"battchg\",(0-5)),(\"callheld\",(0-2))");
    else if (!strcmp(w, "AT+CIND?")) Say(h, "+CIND: %d,0,1,5,0,5,0", h->Talking);
    else if (!strcmp(w, "AT+CHLD=?")) Say(h, "+CHLD: 0");
    else if (!strcmp(w, "AT+BIND=?")) Say(h, "+BIND: (2)");
    else if (!strcmp(w, "AT+BIND?")) Say(h, "+BIND: 2,1");
    else if (sscanf(w, "AT+BIEV=%d,%d", &a, &b) == 2) { if (a == 2) Battery(h, b); }
    else if (!strncmp(w, "AT+XAPL=", 8)) Say(h, "+XAPL=PawOS,2"); /* the older way to tell about the battery */
    else if (!strncmp(w, "AT+IPHONEACCEV=", 15))
    {
        for (p = w + 15; (p = strchr(p, ',')) != NULL && sscanf(p, ",%d,%d", &a, &b) == 2; p = strchr(p + 1, ',') ? strchr(p + 1, ',') : p + strlen(p))
            if (a == 1 && b >= 0 && b <= 9) Battery(h, (b + 1) * 10);
    }
    else if (!strncmp(w, "AT+BCS=", 7)) { Say(h, "OK"); h->Codec = atoi(w + 7); SetEvent(h->Answer); return; }
    else if (!strcmp(w, "AT+CLCC")) { if (h->Talking) Say(h, "+CLCC: 1,1,0,0,0"); }
    else if (!strcmp(w, "AT+COPS?")) Say(h, "+COPS: 0,0,\"PawOS\"");
    else if (!strcmp(w, "AT+BCC") || !strncmp(w, "ATD", 3) || !strncmp(w, "AT+BLDN", 7) || !strncmp(w, "AT+BVRA", 7)) { Say(h, "ERROR"); return; } /* nobody to call from here */
    else if (strcmp(w, "ATA") && strncmp(w, "AT+C", 4) && strncmp(w, "AT+V", 4) && strncmp(w, "AT+B", 4) && strncmp(w, "AT+N", 4)) { Say(h, "ERROR"); return; }
    Say(h, "OK");
    if (!strncmp(w, "AT+CMER=", 8) && !h->Ready)
    {
        Log("%s: has a microphone, packs %x", Text(&h->Who), h->Codecs);
        h->Ready = TRUE;
        SetEvent(h->News);
        Changed();
    }
}

static DWORD WINAPI Reader(void *Param)
{
    HANDS *h = Param;
    char In[512], w[256];
    int n, i, k = 0;
    while (!h->End)
    {
        n = BtReceive(h->Line, In, sizeof(In), 2000);
        if (n == -PAWBT_EAGAIN || n == -PAWBT_ETIMEDOUT) continue;
        if (n <= 0) break;
        for (i = 0; i < n; i++)
            if (In[i] == '\r' || In[i] == '\n') { w[k] = 0; if (k) { Log("%s: %s", Text(&h->Who), w); Word(h, w); } k = 0; }
            else if (k < (int)sizeof(w) - 1 && In[i] != ' ') w[k++] = In[i];
    }
    h->Gone = TRUE;
    h->Ready = FALSE;
    SetEvent(h->News);
    SetEvent(h->Answer);
    Changed();
    return 0;
}

/* ---- The microphone in the audio engine ---- */

static void Release(HANDS *h)
{
    if (h->Pipe) CloseHandle(h->Pipe);
    if (h->Ring) UnmapViewOfFile(h->Ring);
    if (h->Section) CloseHandle(h->Section);
    h->Pipe = h->Section = NULL;
    h->Ring = NULL;
}

static BOOL Bring(HANDS *h)
{
    AE_REQUEST q = { 0 };
    AE_REPLY r = { 0 };

    h->Pipe = EngineDial(&h->End);
    if (!h->Pipe) return FALSE;
    q.Op = AeOpenStream;
    q.Frames = RING;
    q.Channels = AE_CHANNELS;
    if (!EngineAsk(h->Pipe, &q, &r) || r.Rate != RATE) { Release(h); return FALSE; }
    h->Section = (HANDLE)(ULONG_PTR)r.Section;
    h->Ring = MapViewOfFile(h->Section, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0);
    q.Op = AeBringMicrophone;
    EnterCriticalSection(&Lock);
    if (!MultiByteToWideChar(CP_UTF8, 0, h->Of->Name, -1, q.Session.Name, AE_NAME_LENGTH)) wcscpy(q.Session.Name, L"Bluetooth microphone");
    LeaveCriticalSection(&Lock);
    if (!h->Ring || !EngineAsk(h->Pipe, &q, &r)) { Log("the audio engine doesn't take the microphone (%lx)", r.Status); Release(h); return FALSE; }
    q.Op = AeStart;
    q.Event = (ULONG_PTR)h->News;
    if (!EngineAsk(h->Pipe, &q, &r)) { Release(h); return FALSE; }
    return TRUE;
}

static void Heard(HANDS *h, float Sample)
{
    PAE_RING r = h->Ring;
    LONG64 w = r->Write;
    if (w - r->Read >= RING) return; /* nobody takes it */
    r->Data[w % RING * 2] = r->Data[w % RING * 2 + 1] = Sample;
    MemoryBarrier();
    r->Write = w + 1;
}

/* Programs that wait for sound mustn't hang when the call doesn't come about */
static void Silence(HANDS *h, DWORD Ms)
{
    DWORD Begin = GetTickCount(), Last = Begin, Now;
    while (!h->End && !h->Gone && h->Ring->Wanted && (Now = GetTickCount()) - Begin < Ms)
    {
        int i;
        for (i = min((Now - Last) * (RATE / 1000), RING / 2); i > 0; i--) Heard(h, 0);
        Last = Now;
        Sleep(10);
    }
}

/* ---- A call ---- */

typedef struct
{
    FILTER Up;
    sbc_t Pack, Unpack;
    BYTE In[600], Out[600];
    int InFill, OutFill, Lost, Bad;
    BYTE Turn, Next;
    DWORD Heard, Sent, Loudest;
} CALL;

static void Samples(HANDS *h, CALL *c, const SHORT *s, int n)
{
    float Out[6];
    int i, k;
    for (i = 0; i < n; i++)
    {
        FilterUp(&c->Up, s[i] / 32768.0f, Out);
        for (k = 0; k < c->Up.Times; k++) Heard(h, Out[k]);
        c->Loudest = max(c->Loudest, (DWORD)abs(s[i]));
    }
    c->Heard += n;
}

/* What the PC plays, silence if there is none */
static void Played(HANDS *h, SHORT *s, int n)
{
    int k;
    EnterCriticalSection(&h->One);
    k = min(n, h->Fill);
    memcpy(s, h->Queue, k * sizeof(SHORT));
    memmove(h->Queue, h->Queue + k, (h->Fill - k) * sizeof(SHORT));
    h->Fill -= k;
    LeaveCriticalSection(&h->One);
    memset(s + k, 0, (n - k) * sizeof(SHORT));
}

static const BYTE Turns[4] = { 0x08, 0x38, 0xC8, 0xF8 };

/* The better kind arrives in pieces: 01, a number that says whose turn it is, 57 bytes for 120 samples, one byte of nothing */
static void Unwrap(HANDS *h, CALL *c)
{
    SHORT s[120];
    size_t n;
    int i, k;
    for (i = 0; c->InFill - i >= 60;)
    {
        BYTE *p = c->In + i;
        for (k = 0; k < 4 && p[1] != Turns[k]; k++);
        if (p[0] != 1 || k == 4 || p[2] != 0xAD) { i++; c->Lost++; continue; }
        for (; c->Heard && c->Next != k; c->Next = (c->Next + 1) & 3) { memset(s, 0, sizeof(s)); Samples(h, c, s, 120); c->Bad++; } /* some got lost on the way */
        n = 0;
        if (sbc_decode(&c->Unpack, p + 2, 57, s, sizeof(s), &n) <= 0 || n != sizeof(s)) { memset(s, 0, sizeof(s)); c->Bad++; }
        Samples(h, c, s, 120);
        c->Next = (k + 1) & 3;
        i += 60;
    }
    memmove(c->In, c->In + i, c->InFill - i);
    c->InFill -= i;
}

static BOOL Send(HANDS *h, CALL *c, HANDLE Voice, int Size)
{
    SHORT s[300];
    ssize_t n;
    if (h->Codec == WIDE)
    {
        while (c->OutFill < Size)
        {
            BYTE *p = c->Out + c->OutFill;
            Played(h, s, 120);
            p[0] = 1; p[1] = Turns[c->Turn++ & 3]; p[59] = 0;
            if (sbc_encode(&c->Pack, s, 240, p + 2, 57, &n) <= 0 || n != 57) return FALSE;
            c->OutFill += 60;
        }
        if (BtSend(Voice, c->Out, Size) < 0) return FALSE;
        memmove(c->Out, c->Out + Size, c->OutFill - Size);
        c->OutFill -= Size;
    }
    else
    {
        Played(h, s, Size / 2);
        if (BtSend(Voice, s, Size & ~1) < 0) return FALSE;
    }
    c->Sent++;
    return TRUE;
}

/* How the sound is packed: agreed anew for every call */
static BOOL Agree(HANDS *h)
{
    int Want = h->Negotiates && h->Codecs & 1 << WIDE && !h->NoWide ? WIDE : PLAIN;
    h->Codec = Want;
    if (!h->Negotiates) return TRUE;
    ResetEvent(h->Answer);
    h->Codec = 0;
    Say(h, "+BCS: %d", Want);
    WaitForSingleObject(h->Answer, 4000);
    if (h->Codec == Want) return TRUE;
    Log("%s: does not answer how to pack (%d)", Text(&h->Who), h->Codec);
    if (Want == WIDE) h->NoWide = TRUE;
    return FALSE;
}

/* Until nobody listens any more. FALSE: it didn't work */
static BOOL Call(HANDS *h)
{
    CALL *c = calloc(1, sizeof(*c));
    HANDLE Voice = NULL;
    BYTE In[256];
    DWORD Quiet, Last;
    WORD Mtu = 0;
    int e = 0, n, Size, Misses = 0;
    BOOL ok = FALSE;

    if (!c) return FALSE;
    SoundHold(h->Of, TRUE);
    h->Talking = TRUE;
    Changed();
    Say(h, "+CIEV: 1,1");
    if (!Agree(h)) goto Done;
    FilterInit(&c->Up, h->Codec == WIDE ? 3 : 6);
    EnterCriticalSection(&h->One);
    FilterInit(&h->Down, c->Up.Times);
    h->Fill = 0;
    LeaveCriticalSection(&h->One);
    Voice = BtVoice(&h->Who, h->Codec == WIDE, 10000, &e);
    if (!Voice) { Log("%s: no call (%d)", Text(&h->Who), e); if (h->Codec == WIDE) h->NoWide = TRUE; goto Done; }
    if (h->Codec == WIDE) { sbc_init_msbc(&c->Pack, 0); sbc_init_msbc(&c->Unpack, 0); }
    BtGet(Voice, 274, 12, &Mtu, 2); /* BT_SNDMTU */
    Size = min(h->Codec == WIDE ? 24 : 48, Mtu ? Mtu : 48); /* until we see what comes */
    Log("%s: a call, kind %d, pieces up to %d", Text(&h->Who), h->Codec, Mtu);
    Last = Quiet = GetTickCount();
    while (!h->End && !h->Gone && !h->Of->NoMicrophone)
    {
        n = BtReceive(Voice, In, sizeof(In), 100);
        if (n == -PAWBT_EAGAIN || n == -PAWBT_ETIMEDOUT) { if (++Misses > 50) break; n = 0; Silence(h, 1); }
        else if (n <= 0) break;
        else Misses = 0;
        if (n)
        {
            Size = Mtu ? min(n, Mtu) : n; /* theirs and ours have the same beat, so nothing piles up */
            if (h->Codec == WIDE) { if (c->InFill + n > (int)sizeof(c->In)) c->InFill = 0; memcpy(c->In + c->InFill, In, n); c->InFill += n; Unwrap(h, c); }
            else Samples(h, c, (SHORT *)In, n / 2);
        }
        if (!Send(h, c, Voice, Size)) break;
        if (h->Ring->Wanted) Quiet = GetTickCount();
        else if (GetTickCount() - Quiet > LINGER) break;
        if (GetTickCount() - Last > 1000 && WaitForSingleObject(h->Pipe, 0) == WAIT_FAILED) break;
    }
    ok = c->Heard > 0;
    Log("%s: call over (%d), %lu samples heard, loudest %lu, %lu pieces sent, %d bytes skipped, %d frames lost", Text(&h->Who), n, c->Heard, c->Loudest, c->Sent, c->Lost, c->Bad);
    if (!ok && h->Codec == WIDE) h->NoWide = TRUE;
    if (h->Codec == WIDE) { sbc_finish(&c->Pack); sbc_finish(&c->Unpack); }
Done:
    if (Voice) { BtShut(Voice); CloseHandle(Voice); }
    h->Talking = FALSE;
    Say(h, "+CIEV: 1,0");
    SoundHold(h->Of, FALSE);
    Changed();
    free(c);
    return ok;
}

static DWORD WINAPI Bringer(void *Param)
{
    HANDS *h = Param;
    BYTE Old = 0;
    DWORD n;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    if (LoadBytes(h->Of, "NoMicrophone", &Old, 1) == 1) h->Of->NoMicrophone = Old;
    while (!h->End && !h->Gone)
    {
        BOOL Wish = h->Ready && !h->Of->NoMicrophone;
        if (h->Ring && (!Wish || !PeekNamedPipe(h->Pipe, NULL, 0, NULL, &n, NULL))) Release(h);
        if (Wish && !h->Ring) Bring(h);
        if (h->Ring && h->Ring->Wanted) { if (!Call(h)) Silence(h, 3000); }
        else WaitForSingleObject(h->News, 3000);
    }
    Release(h);
    return 0;
}

/* What the PC plays (48 kHz, stereo). FALSE: there is no call, so it's for the music connection */
BOOL HandsPlay(GADGET *g, const float *Data, int n)
{
    HANDS *h;
    float One;
    EnterCriticalSection(&Lock);
    h = g->Hands;
    if (h && !h->Talking) h = NULL;
    if (h)
    {
        EnterCriticalSection(&h->One);
        for (; n > 0 && h->Down.Times; n--, Data += 2)
            if (FilterDown(&h->Down, (Data[0] + Data[1]) / 2, &One))
            {
                if (h->Fill >= RATE / h->Down.Times / 8) /* an eighth of a second behind: catch up */
                {
                    int Keep = RATE / h->Down.Times / 25;
                    memmove(h->Queue, h->Queue + h->Fill - Keep, Keep * sizeof(SHORT));
                    h->Fill = Keep;
                }
                h->Queue[h->Fill++] = (SHORT)(max(-1.0f, min(One, 1.0f)) * 32767.0f);
            }
        LeaveCriticalSection(&h->One);
    }
    LeaveCriticalSection(&Lock);
    return h != NULL;
}

/* ---- From outside ---- */

/* Takes the connection, or closes it if there is one already */
static void Begin(GADGET *g, HANDLE Line)
{
    HANDS *h;
    if (g->Hands && ((HANDS *)g->Hands)->Gone) HandsStop(g);
    h = calloc(1, sizeof(*h));
    if (!h) { CloseHandle(Line); return; }
    h->Of = g;
    h->Who = g->Who;
    h->Line = Line;
    h->Codecs = 1 << PLAIN;
    InitializeCriticalSection(&h->One);
    InitializeCriticalSection(&h->Mouth);
    h->News = CreateEventW(NULL, FALSE, FALSE, NULL);
    h->Answer = CreateEventW(NULL, TRUE, FALSE, NULL);
    EnterCriticalSection(&Lock);
    if (!g->Hands && !g->Forgotten)
    {
        g->Hands = h;
        h->Reader = CreateThread(NULL, 0, Reader, h, 0, NULL);
        h->Bringer = CreateThread(NULL, 0, Bringer, h, 0, NULL);
        h = NULL;
    }
    LeaveCriticalSection(&Lock);
    if (!h) return;
    DeleteCriticalSection(&h->One);
    DeleteCriticalSection(&h->Mouth);
    CloseHandle(h->News); CloseHandle(h->Answer); CloseHandle(Line);
    free(h);
}

/* Without Lock */
void HandsStop(GADGET *g)
{
    HANDS *h;
    EnterCriticalSection(&Lock);
    h = g->Hands;
    g->Hands = NULL;
    LeaveCriticalSection(&Lock);
    if (!h) return;
    h->End = TRUE;
    BtShut(h->Line);
    SetEvent(h->News);
    SetEvent(h->Answer);
    WaitForSingleObject(h->Reader, INFINITE);
    WaitForSingleObject(h->Bringer, INFINITE);
    CloseHandle(h->Reader); CloseHandle(h->Bringer); CloseHandle(h->News); CloseHandle(h->Answer); CloseHandle(h->Line);
    DeleteCriticalSection(&h->One);
    DeleteCriticalSection(&h->Mouth);
    free(h);
}

/* With Lock. 0: none, 1: could be used but the user said no, 2: there, 3: in use */
int HandsState(GADGET *g)
{
    HANDS *h = g->Hands;
    return !h || !h->Ready ? 0 : g->NoMicrophone ? 1 : h->Talking ? 3 : 2;
}

void HandsAllow(GADGET *g, BOOL Yes)
{
    BYTE b = !Yes;
    g->NoMicrophone = !Yes;
    SaveBytes(g, "NoMicrophone", &b, Yes ? 0 : 1);
    EnterCriticalSection(&Lock);
    if (g->Hands) SetEvent(((HANDS *)g->Hands)->News);
    LeaveCriticalSection(&Lock);
}

/* On which channel they take calls; 0: they don't */
static BYTE Channel(const WHO *w)
{
    BYTE *b = malloc(4096), c = 0;
    PART All, List, r, p, One, u;
    int n = b ? SdpAsk(w, 0x111E, b, 4096) : 0, t;
    All.p = b; All.n = n;
    if (n > 0 && SdpNext(&All, &t, &List))
        while (!c && SdpNext(&List, &t, &r))
            if (SdpAttribute(r, 4, &t, &p))
                while (SdpNext(&p, &t, &One))
                    if (t == 6 && SdpNext(&One, &t, &u) && t == 3 && SdpNumber(u) == 3 && SdpNext(&One, &t, &u)) c = (BYTE)SdpNumber(u);
    free(b);
    return c;
}

/* Most call us, the others wait for us to call */
static DWORD WINAPI Caller(void *Param)
{
    GADGET *g = Param;
    HANDLE h;
    BYTE c;
    int e;
    if (WaitForSingleObject(Stop, 2500) == WAIT_TIMEOUT && g->Connected && (!g->Hands || ((HANDS *)g->Hands)->Gone) && (c = Channel(&g->Who)) != 0)
    {
        h = BtRfcomm(&g->Who, c, MEDIUM, 10000, &e);
        if (h) Begin(g, h);
        else Log("%s: no microphone (%d)", Text(&g->Who), e);
    }
    InterlockedDecrement(&g->Running);
    return 0;
}

void HandsStart(GADGET *g)
{
    InterlockedIncrement(&g->Running);
    if (!Run(Caller, g)) InterlockedDecrement(&g->Running);
}

DWORD WINAPI HandsListen(void *Nothing)
{
    while (WaitForSingleObject(Stop, 0) == WAIT_TIMEOUT)
    {
        struct pawbt_rfcomm a = { PAWBT_FAMILY };
        HANDLE l = BtNew(PAWBT_STREAM, PAWBT_RFCOMM), h;
        WHO w;
        a.channel = HANDS_CHANNEL;
        BtSecurity(l, MEDIUM);
        if (l && BtBind(l, &a, sizeof(a)) >= 0 && BtListen(l, 5) >= 0)
            while ((h = BtAccept(l, PAWBT_STREAM, PAWBT_RFCOMM, &w)))
            {
                GADGET *g;
                EnterCriticalSection(&Lock);
                g = Find(&w, FALSE);
                if (g && !g->Paired) g = NULL;
                if (g) InterlockedIncrement(&g->Running);
                LeaveCriticalSection(&Lock);
                if (!g) { CloseHandle(h); continue; }
                Begin(g, h);
                InterlockedDecrement(&g->Running);
            }
        if (l) CloseHandle(l);
        WaitForSingleObject(Stop, 3000);
    }
    return 0;
}
