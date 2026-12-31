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

int SdpAsk(const WHO *w, WORD Uuid, BYTE *Out, int Room)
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
        *p++ = 0x35; *p++ = 3; *p++ = 0x19; *p++ = Uuid >> 8; *p++ = (BYTE)Uuid;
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
static const BYTE Target[] = { HANDLE_(2), ID(1), SEQ(3), U16(0x110C), ID(4), SEQ(16), SEQ(6), U16(0x100), N16(0x17), SEQ(6), U16(0x17), N16(0x104), PUBLIC,
    ID(9), SEQ(8), SEQ(6), U16(0x110E), N16(0x106), ID(0x311), N16(1) };
static const PART Records[] = { { PnP, sizeof(PnP) }, { Source, sizeof(Source) }, { Target, sizeof(Target) } };

static BOOL Mentions(PART p, DWORD Uuid)
{
    PART a;
    int t;
    while (SdpNext(&p, &t, &a)) if ((t == 3 && SdpNumber(a) == Uuid) || (t == 6 && Mentions(a, Uuid))) return TRUE;
    return FALSE;
}

static BOOL Matches(int i, PART Wanted)
{
    PART a;
    int t;
    while (SdpNext(&Wanted, &t, &a)) if (t != 3 || (SdpNumber(a) != 0x1002 && !Mentions(Records[i], SdpNumber(a)))) return FALSE;
    return TRUE;
}

/* The attributes asked for, as one sequence; 8 bytes are kept free for nothing. Our records are small */
static int Attributes(int i, PART Ids, BYTE *Out)
{
    PART r = Records[i], a, v;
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

static DWORD WINAPI Serve(void *Param)
{
    HANDLE h = Param;
    BYTE In[700], Out[700], All[1024];
    int n;

    while ((n = BtReceive(h, In, sizeof(In), 60000)) >= 5)
    {
        PART p = { In + 5, n - 5 }, a, Ids;
        int t, i, Size = 0, Limit = 0xFFFF, From = 0, Part, Error = 3;
        BYTE *o = Out + 5;

        Out[1] = In[1]; Out[2] = In[2];
        if (In[0] == 2 && SdpNext(&p, &t, &a) && t == 6 && p.n >= 3) /* which records? */
        {
            BYTE *q = o + 4;
            for (i = 0; i < (int)RTL_NUMBER_OF(Records); i++) if (Matches(i, a)) { *q++ = 0; *q++ = 1; *q++ = 0; *q++ = (BYTE)i; Size++; }
            o[0] = o[2] = 0; o[1] = o[3] = (BYTE)Size;
            *q++ = 0;
            Out[0] = 3;
            Size = (int)(q - o);
            Error = 0;
        }
        else if (In[0] == 4 && p.n >= 6) /* attributes of one */
        {
            i = p.p[3];
            if (p.p[0] || p.p[1] != 1 || p.p[2] || i >= (int)RTL_NUMBER_OF(Records)) Error = 2;
            else
            {
                Limit = B16(p.p + 4); p.p += 6; p.n -= 6;
                if (SdpNext(&p, &t, &Ids) && t == 6 && p.n >= 1) { Size = Attributes(i, Ids, All); Out[0] = 5; Error = 0; }
            }
        }
        else if (In[0] == 6 && SdpNext(&p, &t, &a) && t == 6 && p.n >= 2) /* both in one */
        {
            Limit = B16(p.p); p.p += 2; p.n -= 2;
            if (SdpNext(&p, &t, &Ids) && t == 6 && p.n >= 1)
            {
                for (Size = 3, i = 0; i < (int)RTL_NUMBER_OF(Records); i++) if (Matches(i, a)) Size += Attributes(i, Ids, All + Size);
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
