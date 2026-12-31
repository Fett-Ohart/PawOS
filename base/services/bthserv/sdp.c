/*
 * PROJECT:     PawOS Bluetooth service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SDP, the phone book of the older kind of Bluetooth: asking what a gadget can do, and saying what we can
 */
#include "bthserv.h"

static WORD B16(const BYTE *p) { return p[0] << 8 | p[1]; }

/* ---- Reading ---- */

BOOL SdpNext(PART *From, int *Type, PART *Out)
{
    static const BYTE Sizes[] = { 1, 2, 4, 8, 16 };
    const BYTE *p = From->p;
    int n = From->n, t, k, Head = 1, Size;

    if (n < 1) return FALSE;
    t = *p >> 3;
    k = *p & 7;
    if (k < 5) Size = t ? Sizes[k] : 0;
    else
    {
        Head += 1 << (k - 5);
        if (n < Head) return FALSE;
        Size = k == 5 ? p[1] : k == 6 ? B16(p + 1) : p[1] ? -1 : p[2] << 16 | B16(p + 3);
    }
    if (Size < 0 || Size > n - Head) return FALSE;
    if (Type) *Type = t;
    Out->p = p + Head;
    Out->n = Size;
    From->p += Head + Size;
    From->n -= Head + Size;
    return TRUE;
}

/* A number, or a service's short name out of a long one */
DWORD SdpNumber(PART p)
{
    DWORD r = 0;
    int i;
    if (p.n == 16) p.n = 4;
    for (i = 0; i < p.n; i++) r = r << 8 | p.p[i];
    return r;
}

BOOL SdpAttribute(PART Record, WORD Id, int *Type, PART *Out)
{
    PART a;
    int t;
    while (SdpNext(&Record, &t, &a))
    {
        BOOL Hit = t == 1 && a.n == 2 && B16(a.p) == Id;
        if (!SdpNext(&Record, &t, &a)) return FALSE;
        if (Hit) { if (Type) *Type = t; *Out = a; return TRUE; }
    }
    return FALSE;
}

/* ---- Asking ---- */

static int AskFor(const WHO *w, const BYTE *Uuid, int Length, BYTE *Out, int Room)
{
    BYTE Ask[64], In[2048], More[17] = { 0 };
    int n, e, All = 0, Turn = 0;
    HANDLE h = BtL2cap(w, 1, 0, 0, 20000, &e);

    if (!h) return e;
    for (;;)
    {
        BYTE *p = Ask;
        int Bytes;
        *p++ = 6; *p++ = 0; *p++ = (BYTE)++Turn; p += 2;
        *p++ = 0x35; *p++ = (BYTE)Length; memcpy(p, Uuid, Length); p += Length;
        *p++ = 0xFF; *p++ = 0xFF;
        *p++ = 0x35; *p++ = 5; *p++ = 0x0A; *p++ = 0; *p++ = 0; *p++ = 0xFF; *p++ = 0xFF;
        memcpy(p, More, More[0] + 1); p += More[0] + 1;
        Ask[3] = 0; Ask[4] = (BYTE)(p - Ask - 5);
        e = BtSend(h, Ask, (int)(p - Ask));
        if (e < 0) break;
        n = e = BtReceive(h, In, sizeof(In), 10000);
        if (n < 0) break;
        e = -71;
        if (n < 8 || In[0] != 7 || (Bytes = B16(In + 5)) > n - 8) break;
        if (Bytes > Room - All) break;
        memcpy(Out + All, In + 7, Bytes);
        All += Bytes;
        if (!In[7 + Bytes]) { e = All; break; }
        if (In[7 + Bytes] > 16 || In[7 + Bytes] > n - 8 - Bytes || Turn > 200) break;
        memcpy(More, In + 7 + Bytes, In[7 + Bytes] + 1);
    }
    CloseHandle(h);
    return e;
}

int SdpAsk(const WHO *w, WORD Uuid, BYTE *Out, int Room)
{
    BYTE u[] = { 0x19, Uuid >> 8, (BYTE)Uuid };
    return AskFor(w, u, 3, Out, Room);
}

int SdpAskLong(const WHO *w, const BYTE Uuid[16], BYTE *Out, int Room)
{
    BYTE u[17] = { 0x1C };
    memcpy(u + 1, Uuid, 16);
    return AskFor(w, u, 17, Out, Room);
}

/* ---- Answering ---- */

#define U16(x) 0x19, (x) >> 8, (x) & 0xFF
#define N16(x) 0x09, (x) >> 8, (x) & 0xFF
#define ID(x) 0x09, (x) >> 8, (x) & 0xFF
#define SEQ(n) 0x35, n
#define HANDLE_(n) ID(0), 0x0A, 0, 1, 0, n
#define PUBLIC ID(5), SEQ(3), U16(0x1002)

static const BYTE PnP[] = { HANDLE_(0), ID(1), SEQ(3), U16(0x1200), PUBLIC, ID(9), SEQ(8), SEQ(6), U16(0x1200), N16(0x103),
    ID(0x200), N16(0x103), ID(0x201), N16(0x1209), ID(0x202), N16(0x4150), ID(0x203), N16(0x100), ID(0x204), 0x28, 1, ID(0x205), N16(2) };
/* We play music: A2DP source, and its remote control's other end */
static const BYTE Source[] = { HANDLE_(1), ID(1), SEQ(3), U16(0x110A), ID(4), SEQ(16), SEQ(6), U16(0x100), N16(0x19), SEQ(6), U16(0x19), N16(0x103), PUBLIC,
    ID(9), SEQ(8), SEQ(6), U16(0x110D), N16(0x103), ID(0x100), 0x25, 5, 'P', 'a', 'w', 'O', 'S', ID(0x311), N16(1) };
static const BYTE Target[] = { HANDLE_(2), ID(1), SEQ(3), U16(0x110C), ID(4), SEQ(16), SEQ(6), U16(0x100), N16(0x17), SEQ(6), U16(0x17), N16(0x100), PUBLIC,
    ID(9), SEQ(8), SEQ(6), U16(0x110E), N16(0x100), ID(0x311), N16(1) };
/* To headsets with a microphone we are a phone, see hands.c */
static const BYTE Gateway[] = { HANDLE_(3), ID(1), SEQ(6), U16(0x111F), U16(0x1203), ID(4), SEQ(12), SEQ(3), U16(0x100), SEQ(5), U16(3), 0x08, HANDS_CHANNEL, PUBLIC,
    ID(9), SEQ(8), SEQ(6), U16(0x111E), N16(0x107), ID(0x100), 0x25, 5, 'P', 'a', 'w', 'O', 'S', ID(0x301), 0x08, 0, ID(0x311), N16(0x20) };
static const PART Records[] = { { PnP, sizeof(PnP) }, { Source, sizeof(Source) }, { Target, sizeof(Target) }, { Gateway, sizeof(Gateway) } };
#define OURS ((int)RTL_NUMBER_OF(Records))

/* What programs offer, as long as they are connected to us. Behind ours */
struct OFFER { OFFER *Next; int Number, n; BYTE d[1]; };
static OFFER *Offers;
static int LastNumber = OURS;

/* A record without a handle, or with one that we replace. NULL: that's no record */
OFFER *SdpOffer(const BYTE *d, int n)
{
    PART All = { d, n }, r, a, v;
    OFFER *o;
    int t, u;
    const BYTE *s;
    if (n > 4000 || !SdpNext(&All, &t, &r) || t != 6 || !(o = malloc(sizeof(*o) + n + 8))) return NULL;
    EnterCriticalSection(&Lock);
    o->Number = LastNumber = LastNumber >= 0xFFFF ? OURS : LastNumber + 1;
    memcpy(o->d, "\x09\0\0\x0A\0\x01", 6);
    o->d[6] = o->Number >> 8;
    o->d[7] = (BYTE)o->Number;
    o->n = 8;
    while (s = r.p, r.n > 0 && SdpNext(&r, &t, &a) && t == 1 && a.n == 2 && SdpNext(&r, &u, &v))
        if (B16(a.p)) { memcpy(o->d + o->n, s, r.p - s); o->n += (int)(r.p - s); }
    if (r.n > 0 || o->n == 8) { free(o); o = NULL; }
    else { o->Next = Offers; Offers = o; }
    LeaveCriticalSection(&Lock);
    return o;
}

DWORD SdpWithdraw(OFFER *o)
{
    OFFER **p;
    DWORD h = 0x10000 + o->Number;
    EnterCriticalSection(&Lock);
    for (p = &Offers; *p && *p != o; p = &(*p)->Next);
    if (*p) *p = o->Next;
    LeaveCriticalSection(&Lock);
    free(o);
    return h;
}

DWORD SdpHandle(const OFFER *o) { return 0x10000 + o->Number; }

/* With Lock held. The records one after the other: i starts with 0 */
static BOOL Record(int *i, OFFER **o, PART *p, int *Number)
{
    if (*i < OURS) { *p = Records[*i]; *Number = (*i)++; *o = NULL; return TRUE; }
    *o = *o ? (*o)->Next : Offers;
    if (!*o) return FALSE;
    p->p = (*o)->d; p->n = (*o)->n; *Number = (*o)->Number;
    return TRUE;
}

static BOOL Same(PART a, PART b) /* names of services, short or long */
{
    static const BYTE Base[] = { 0, 0, 0x10, 0, 0x80, 0, 0, 0x80, 0x5F, 0x9B, 0x34, 0xFB };
    if (SdpNumber(a) != SdpNumber(b)) return FALSE;
    return !memcmp(a.n == 16 ? a.p + 4 : Base, b.n == 16 ? b.p + 4 : Base, 12);
}

static BOOL Mentions(PART p, PART Uuid)
{
    PART a;
    int t;
    while (SdpNext(&p, &t, &a)) if ((t == 3 && Same(a, Uuid)) || (t == 6 && Mentions(a, Uuid))) return TRUE;
    return FALSE;
}

static BOOL Matches(PART r, PART Wanted)
{
    PART a;
    int t;
    while (SdpNext(&Wanted, &t, &a)) if (t != 3 || (SdpNumber(a) != 0x1002 && !Mentions(r, a))) return FALSE;
    return TRUE;
}

/* The attributes asked for, as one sequence */
static int Attributes(PART r, PART Ids, BYTE *Out)
{
    PART a, v;
    int t, n = 3;
    while (r.n > 0)
    {
        const BYTE *s = r.p;
        PART k = Ids;
        WORD Id;
        BOOL Hit = FALSE;
        SdpNext(&r, &t, &a);
        Id = B16(a.p);
        if (!SdpNext(&r, &t, &v)) break;
        while (SdpNext(&k, &t, &a)) if ((a.n == 2 && B16(a.p) == Id) || (a.n == 4 && Id >= B16(a.p) && Id <= B16(a.p + 2))) Hit = TRUE;
        if (Hit) { memcpy(Out + n, s, r.p - s); n += (int)(r.p - s); }
    }
    Out[0] = 0x36; Out[1] = (n - 3) >> 8; Out[2] = (BYTE)(n - 3);
    return n;
}

#define ALL 32768
static DWORD WINAPI Serve(void *Param)
{
    HANDLE h = Param;
    BYTE In[700], Out[700], *All = malloc(ALL);
    int n;

    while (All && (n = BtReceive(h, In, sizeof(In), 60000)) >= 5)
    {
        PART p = { In + 5, n - 5 }, a, Ids, r;
        OFFER *f = NULL;
        int t, i = 0, k, Size = 0, Limit = 0xFFFF, From = 0, Part, Error = 3;
        BYTE *o = Out + 5;

        Out[1] = In[1]; Out[2] = In[2];
        if (In[0] == 2 && SdpNext(&p, &t, &a) && t == 6 && p.n >= 3) /* which records? */
        {
            BYTE *q = o + 4;
            EnterCriticalSection(&Lock);
            while (Size < 100 && Record(&i, &f, &r, &k)) if (Matches(r, a)) { *q++ = 0; *q++ = 1; *q++ = k >> 8; *q++ = (BYTE)k; Size++; }
            LeaveCriticalSection(&Lock);
            o[0] = o[2] = 0; o[1] = o[3] = (BYTE)Size;
            *q++ = 0;
            Out[0] = 3;
            Size = (int)(q - o);
            Error = 0;
        }
        else if (In[0] == 4 && p.n >= 6) /* attributes of one */
        {
            int Wanted = B16(p.p + 2);
            if (B16(p.p) != 1) Wanted = -1;
            Limit = B16(p.p + 4); p.p += 6; p.n -= 6;
            if (SdpNext(&p, &t, &Ids) && t == 6 && p.n >= 1)
            {
                Error = 2;
                EnterCriticalSection(&Lock);
                while (Error && Record(&i, &f, &r, &k)) if (k == Wanted) { Size = Attributes(r, Ids, All); Out[0] = 5; Error = 0; }
                LeaveCriticalSection(&Lock);
            }
        }
        else if (In[0] == 6 && SdpNext(&p, &t, &a) && t == 6 && p.n >= 2) /* both in one */
        {
            Limit = B16(p.p); p.p += 2; p.n -= 2;
            if (SdpNext(&p, &t, &Ids) && t == 6 && p.n >= 1)
            {
                Size = 3;
                EnterCriticalSection(&Lock);
                while (Record(&i, &f, &r, &k)) if (Size + r.n + 3 <= ALL && Matches(r, a)) Size += Attributes(r, Ids, All + Size);
                LeaveCriticalSection(&Lock);
                All[0] = 0x36; All[1] = (Size - 3) >> 8; All[2] = (BYTE)(Size - 3);
                Out[0] = 7;
                Error = 0;
            }
        }
        if (!Error && Out[0] != 3)
        {
            if (p.p[0] == 2 && p.n >= 3) From = B16(p.p + 1);
            if (From >= Size) Error = 5;
            else
            {
                Part = min(min(Size - From, max(Limit, 7)), 600);
                o[0] = Part >> 8; o[1] = (BYTE)Part;
                memcpy(o + 2, All + From, Part);
                From += Part;
                if (From < Size) { o[2 + Part] = 2; o[3 + Part] = From >> 8; o[4 + Part] = (BYTE)From; Size = Part + 5; }
                else { o[2 + Part] = 0; Size = Part + 3; }
            }
        }
        if (Error) { Out[0] = 1; o[0] = 0; o[1] = (BYTE)Error; Size = 2; }
        Out[3] = Size >> 8; Out[4] = (BYTE)Size;
        if (BtSend(h, Out, 5 + Size) < 0) break;
    }
    free(All);
    CloseHandle(h);
    return 0;
}

DWORD WINAPI SdpServer(void *Nothing)
{
    while (WaitForSingleObject(Stop, 0) == WAIT_TIMEOUT)
    {
        struct pawbt_l2cap a = { PAWBT_FAMILY, 1 };
        HANDLE l = BtNew(PAWBT_SEQPACKET, PAWBT_L2CAP), h;
        BtSecurity(l, 1);
        if (l && BtBind(l, &a, sizeof(a)) >= 0 && BtListen(l, 5) >= 0)
            while ((h = BtAccept(l, PAWBT_SEQPACKET, PAWBT_L2CAP, NULL))) if (!Run(Serve, h)) CloseHandle(h);
        if (l) CloseHandle(l);
        WaitForSingleObject(Stop, 3000);
    }
    return 0;
}
