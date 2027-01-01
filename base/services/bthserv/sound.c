/*
 * PROJECT:     PawOS Bluetooth service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Headphones and speakers. AVDTP sets up the connection (we are A2DP's source), the audio engine lets us listen
 *              to everything the PC plays, and libsbc packs it. The numbers are those of Bluetooth's AVDTP 1.3 and A2DP 1.4
 */
#include "bthserv.h"
#include <reactos/libs/audiosrv/audioengine.h>
#include <sbc.h>

enum { DISCOVER = 1, GET_CAPABILITIES, SET_CONFIGURATION, GET_CONFIGURATION, RECONFIGURE, OPEN_, START, CLOSE_, SUSPEND, ABORT, SECURITY, GET_ALL, DELAY_REPORT };
enum { TRANSPORT = 1, CODEC = 7, DELAY = 8 };       /* kinds of capabilities */
enum { NOTHING, CONFIGURED, OPENED, STREAMING };    /* states */
#define RATE 48000
#define FRAME 128                                   /* samples in one SBC frame: 16 blocks of 8 */
#define RING (RATE / 2)
#define USUAL_DELAY 180                             /* ms, for the many that don't tell */

typedef struct SOUND
{
    GADGET *Of;
    WHO Who;
    HANDLE Signal, Media, Reader, Player;
    HANDLE Came, News;                  /* an answer came; something changed */
    volatile BOOL End, Gone, Theirs;    /* Theirs: they called us, so let them begin */
    volatile BOOL Hold;                 /* there's a call, see hands.c */
    CRITICAL_SECTION One;
    volatile int State;
    BYTE Turn, Asked, Seid;             /* Seid: their end */
    int Size;                           /* of the answer, or minus one if they said no */
    BYTE Data[1000], Codec[4];
    volatile int Delay;                 /* ms */
    /* the engine */
    HANDLE Pipe, Section, Heard;
    PAE_RING Ring;
} SOUND;

static const BYTE Can[4] = { 0x11, 0x15, 2, 51 };   /* 48 kHz joint stereo, 16 blocks, 8 bands, by loudness, bitpool up to 51 */

/* ---- Their questions ---- */

static void Reply(SOUND *s, BYTE Head, BYTE Signal, const void *Data, int Size, BOOL Yes)
{
    BYTE b[64];
    b[0] = (Head & 0xF0) | (Yes ? 2 : 3);
    b[1] = Signal;
    memcpy(b + 2, Data, Size);
    BtSend(s->Signal, b, 2 + Size);
}

/* Bluetooth's error number, or 0 */
static BYTE TakeCodec(SOUND *s, const BYTE *p, int n)
{
    BOOL Have = FALSE;
    while (n >= 2 && p[1] <= n - 2)
    {
        if (p[0] == CODEC)
        {
            if (p[1] < 6 || p[2] >> 4 || p[3]) return 0x29; /* sound in SBC only */
            if (p[4] != 0x11 && p[4] != 0x12) return 0x29;
            if (p[5] != 0x15 || p[7] < 10 || p[7] < p[6]) return 0x29;
            memcpy(s->Codec, p + 4, 4);
            Have = TRUE;
        }
        n -= 2 + p[1];
        p += 2 + p[1];
    }
    return Have ? 0 : 0x18;
}

static void Asked(SOUND *s, const BYTE *b, int n)
{
    BYTE Signal = b[1] & 63, o[16], e = 0x31; /* 31: not now */
    int k = 0;
    switch (Signal)
    {
    case DISCOVER: o[0] = 1 << 2 | (s->State ? 2 : 0); o[1] = 0; Reply(s, b[0], Signal, o, 2, TRUE); return;
    case GET_CAPABILITIES: case GET_ALL:
        o[k++] = TRANSPORT; o[k++] = 0; o[k++] = CODEC; o[k++] = 6; o[k++] = 0; o[k++] = 0;
        memcpy(o + k, Can, 4); k += 4;
        if (Signal == GET_ALL) { o[k++] = DELAY; o[k++] = 0; }
        Reply(s, b[0], Signal, o, k, TRUE);
        return;
    case SET_CONFIGURATION:
        o[0] = 0; o[1] = 0x29;
        if (n < 4 || s->State) o[1] = 0x13;
        else if (!(o[1] = TakeCodec(s, b + 4, n - 4)))
        {
            s->Seid = b[3] >> 2;
            s->State = CONFIGURED;
            Reply(s, b[0], Signal, o, 0, TRUE);
            break;
        }
        Reply(s, b[0], Signal, o, 2, FALSE);
        return;
    case GET_CONFIGURATION:
        if (!s->State) { Reply(s, b[0], Signal, &e, 1, FALSE); return; }
        o[k++] = TRANSPORT; o[k++] = 0; o[k++] = CODEC; o[k++] = 6; o[k++] = 0; o[k++] = 0;
        memcpy(o + k, s->Codec, 4);
        Reply(s, b[0], Signal, o, k + 4, TRUE);
        return;
    case OPEN_:
        if (s->State != CONFIGURED) { Reply(s, b[0], Signal, &e, 1, FALSE); return; }
        s->State = OPENED;
        Reply(s, b[0], Signal, NULL, 0, TRUE);
        break;
    case START:
        o[0] = 1 << 2; o[1] = 0x31;
        if (s->State < OPENED) { Reply(s, b[0], Signal, o, 2, FALSE); return; }
        s->State = STREAMING;
        Reply(s, b[0], Signal, NULL, 0, TRUE);
        break;
    case SUSPEND:
        o[0] = 1 << 2; o[1] = 0x31;
        if (s->State != STREAMING) { Reply(s, b[0], Signal, o, 2, FALSE); return; }
        s->State = OPENED;
        Reply(s, b[0], Signal, NULL, 0, TRUE);
        break;
    case CLOSE_: case ABORT:
        s->State = NOTHING;
        s->Gone = TRUE; /* they are through with us. Start over when they or the user want */
        Reply(s, b[0], Signal, NULL, 0, TRUE);
        break;
    case DELAY_REPORT:
        if (n >= 5) s->Delay = max(10, min((b[3] << 8 | b[4]) / 10, 480));
        Reply(s, b[0], Signal, NULL, 0, TRUE);
        break;
    default:
        o[0] = 0x19; o[1] = 0;
        Reply(s, b[0], Signal, o, 1, FALSE);
        return;
    }
    SetEvent(s->News);
}

static DWORD WINAPI Reader(void *Param)
{
    SOUND *s = Param;
    BYTE b[1000];
    int n;
    while (!s->End)
    {
        n = BtReceive(s->Signal, b, sizeof(b), 2000);
        if (n == -PAWBT_EAGAIN || n == -PAWBT_ETIMEDOUT) continue;
        if (n <= 0) break;
        if (n < 2 || b[0] & 0xC) continue; /* in pieces: nobody needs that for what we ask */
        if (!(b[0] & 3)) Asked(s, b, n);
        else if (b[0] >> 4 == s->Turn && s->Asked)
        {
            s->Asked = 0;
            s->Size = (b[0] & 3) == 2 ? n - 2 : -1;
            memcpy(s->Data, b + 2, n - 2);
            if (s->Size < 0) Log("%s: said no to %d (%x %x)", Text(&s->Who), b[1] & 63, n > 2 ? b[2] : 0, n > 3 ? b[3] : 0);
            SetEvent(s->Came);
        }
    }
    s->Gone = TRUE;
    SetEvent(s->Came);
    SetEvent(s->News);
    return 0;
}

/* ---- Our questions ---- */

/* Size of the answer in s->Data, below zero if there is none */
static int Ask(SOUND *s, BYTE Signal, const BYTE *Data, int Size)
{
    BYTE b[64];
    ResetEvent(s->Came);
    s->Turn = (s->Turn + 1) & 15;
    b[0] = s->Turn << 4;
    b[1] = Signal;
    memcpy(b + 2, Data, Size);
    s->Asked = Signal;
    if (s->Gone || BtSend(s->Signal, b, 2 + Size) < 0) return GONE;
    if (WaitForSingleObject(s->Came, 8000) || s->Gone) return GONE;
    return s->Size;
}

/* Looks for an end that plays SBC and takes it */
static BOOL Configure(SOUND *s)
{
    BYTE Ends[32], q[24];
    int n = Ask(s, DISCOVER, NULL, 0), i, k, Count = 0, Free = 0;

    if (n < 2) return FALSE;
    for (i = 0; i + 1 < n; i += 2) if (s->Data[i + 1] == 8 && Count < (int)sizeof(Ends)) { Ends[Count++] = s->Data[i] >> 2; Free += !(s->Data[i] & 2); } /* sound, and it listens */
    for (i = 0; i < Count; i++)
    {
        BYTE Seid = Ends[i] << 2, *p;
        BOOL Delay = FALSE;
        BYTE c[4] = { 0 };
        n = Ask(s, GET_ALL, &Seid, 1);
        if (n == GONE) return FALSE;
        if (n < 0) n = Ask(s, GET_CAPABILITIES, &Seid, 1);
        for (p = s->Data, k = max(n, 0); k >= 2 && p[1] <= k - 2; k -= 2 + p[1], p += 2 + p[1])
        {
            if (p[0] == DELAY) Delay = TRUE;
            if (p[0] == CODEC && p[1] >= 6 && !(p[2] >> 4) && !p[3]) memcpy(c, p + 4, 4);
        }
        if (!(c[0] & 0x10) || !(c[1] & 0x10) || !(c[1] & 4) || !(c[1] & 1) || c[3] < 10) continue; /* every headphone has to know these */
        s->Codec[0] = 0x10 | (c[0] & 1 ? 1 : 2);
        s->Codec[1] = 0x15;
        s->Codec[2] = max(c[2], 2);
        s->Codec[3] = min(c[3], 51);
        k = 0;
        q[k++] = Seid; q[k++] = 1 << 2; q[k++] = TRANSPORT; q[k++] = 0; q[k++] = CODEC; q[k++] = 6; q[k++] = 0; q[k++] = 0;
        memcpy(q + k, s->Codec, 4); k += 4;
        if (Delay) { q[k++] = DELAY; q[k++] = 0; }
        if (Ask(s, SET_CONFIGURATION, q, k) < 0) continue;
        s->Seid = Ends[i];
        s->State = CONFIGURED;
        if (Ask(s, OPEN_, &Seid, 1) < 0) return FALSE;
        s->State = OPENED;
        return TRUE;
    }
    Log("%s: %d ends, none that plays our sound", Text(&s->Who), Count);
    return FALSE;
}

static BOOL Tell(SOUND *s, BYTE Signal)
{
    BYTE Seid = s->Seid << 2;
    return Ask(s, Signal, &Seid, 1) >= 0;
}

/* ---- The audio engine ---- */

BOOL EngineAsk(HANDLE Pipe, AE_REQUEST *q, AE_REPLY *r)
{
    DWORD n, All = 0;
    q->Version = AE_VERSION;
    if (!WriteFile(Pipe, q, sizeof(*q), &n, NULL) || n != sizeof(*q)) return FALSE;
    while (All < sizeof(*r)) if (!ReadFile(Pipe, (BYTE *)r + All, sizeof(*r) - All, &n, NULL) || !n) return FALSE; else All += n;
    return r->Status >= 0;
}

static void Release(SOUND *s)
{
    if (s->Pipe) CloseHandle(s->Pipe);
    if (s->Ring) UnmapViewOfFile(s->Ring);
    if (s->Section) CloseHandle(s->Section);
    s->Pipe = s->Section = NULL;
    s->Ring = NULL;
}

static void Wake(void)
{
    SC_HANDLE m = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT), h;
    if (!m) return;
    h = OpenServiceW(m, L"AudioSrv", SERVICE_START);
    if (h) { StartServiceW(h, 0, NULL); CloseServiceHandle(h); }
    CloseServiceHandle(m);
}

HANDLE EngineDial(volatile BOOL *End)
{
    AE_REQUEST q = { 0 };
    AE_REPLY r = { 0 };
    HANDLE Pipe = INVALID_HANDLE_VALUE;
    int i;

    for (i = 0; i < 100 && !*End; i++)
    {
        Pipe = CreateFileW(AE_PIPE_NAME, GENERIC_READ | FILE_WRITE_DATA, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (Pipe != INVALID_HANDLE_VALUE) break;
        if (GetLastError() == ERROR_PIPE_BUSY) WaitNamedPipeW(AE_PIPE_NAME, 200);
        else { if (!i) Wake(); Sleep(50); }
    }
    if (Pipe == INVALID_HANDLE_VALUE) { Log("no audio engine"); return NULL; }
    q.Op = AeHello;
    q.Index = GetCurrentProcessId();
    EngineAsk(Pipe, &q, &r); /* "no sound card" is a fine answer */
    return Pipe;
}

/* From here on what the PC plays comes to us instead of the sound card */
static BOOL TakeOver(SOUND *s, int Delay)
{
    AE_REQUEST q = { 0 };
    AE_REPLY r = { 0 };

    s->Pipe = EngineDial(&s->End);
    if (!s->Pipe) return FALSE;
    q.Op = AeOpenStream;
    q.Loopback = 1;
    q.Frames = RING;
    q.Channels = AE_CHANNELS;
    if (!EngineAsk(s->Pipe, &q, &r) || r.Rate != RATE) { Log("the audio engine doesn't let us listen (%lx)", r.Status); Release(s); return FALSE; }
    s->Section = (HANDLE)(ULONG_PTR)r.Section;
    s->Ring = MapViewOfFile(s->Section, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0);
    q.Op = AeTakeOver;
    q.Index = Delay;
    EnterCriticalSection(&Lock);
    if (!MultiByteToWideChar(CP_UTF8, 0, s->Of->Name, -1, q.Session.Name, AE_NAME_LENGTH)) wcscpy(q.Session.Name, L"Bluetooth headphones");
    LeaveCriticalSection(&Lock);
    if (!s->Ring || !EngineAsk(s->Pipe, &q, &r)) { Log("the audio engine keeps its card (%lx)", r.Status); Release(s); return FALSE; }
    q.Op = AeStart;
    q.Event = (ULONG_PTR)s->Heard;
    if (!EngineAsk(s->Pipe, &q, &r)) { Log("the audio engine doesn't start (%lx)", r.Status); Release(s); return FALSE; }
    return TRUE;
}

/* ---- Playing ---- */

typedef struct { sbc_t Sbc; int Frame, Most, Have, Waiting; WORD Number; DWORD Time; float Step, Last[2]; double Where; SHORT Pcm[FRAME * 2]; BYTE Packet[1100]; } PACKER;

/* One finished frame of samples. FALSE: the connection is gone */
static BOOL Pack(SOUND *s, PACKER *p)
{
    ssize_t n = 0;
    if (!p->Waiting) { p->Have = 13; }
    if (sbc_encode(&p->Sbc, p->Pcm, sizeof(p->Pcm), p->Packet + p->Have, sizeof(p->Packet) - p->Have, &n) <= 0 || n <= 0) return TRUE;
    p->Have += (int)n;
    if (++p->Waiting < p->Most) return TRUE;
    /* RTP's header, then how many frames */
    p->Packet[0] = 0x80; p->Packet[1] = 0x60;
    p->Packet[2] = p->Number >> 8; p->Packet[3] = (BYTE)p->Number;
    p->Packet[4] = (BYTE)(p->Time >> 24); p->Packet[5] = (BYTE)(p->Time >> 16); p->Packet[6] = (BYTE)(p->Time >> 8); p->Packet[7] = (BYTE)p->Time;
    p->Packet[8] = p->Packet[9] = p->Packet[10] = 0; p->Packet[11] = 1;
    p->Packet[12] = (BYTE)p->Waiting;
    p->Number++;
    p->Time += FRAME * p->Waiting;
    p->Waiting = 0;
    return BtSend(s->Media, p->Packet, p->Have) >= 0;
}

/* Until something ends it */
static void Play(SOUND *s)
{
    PACKER *p = calloc(1, sizeof(*p));
    LONG64 Read = 0;
    DWORD Last = GetTickCount();
    WORD Mtu = 0;
    int Fill = 0, Delay = s->Delay, One = sizeof(p->Packet), Packets = 0;
    float Step = s->Codec[0] & 1 ? 1.0f : RATE / 44100.0f;

    if (!p) return;
    if (BtGet(s->Media, 274, 12, &Mtu, 2) != 2 || Mtu < 200) Mtu = 672; /* BT_SNDMTU */
    sbc_init(&p->Sbc, 0);
    p->Sbc.frequency = s->Codec[0] & 1 ? SBC_FREQ_48000 : SBC_FREQ_44100;
    p->Sbc.blocks = SBC_BLK_16;
    p->Sbc.subbands = SBC_SB_8;
    p->Sbc.mode = s->Codec[0] & 1 ? SBC_MODE_JOINT_STEREO : SBC_MODE_JOINT_STEREO;
    p->Sbc.allocation = SBC_AM_LOUDNESS;
    p->Sbc.bitpool = min(s->Codec[3], 51);
    One = (int)sbc_get_frame_length(&p->Sbc);
    p->Most = max(1, min(15, (min((int)Mtu, (int)sizeof(p->Packet)) - 13) / One));
    Log("%s: plays, %d frames of %d bytes in %d, %d ms late", Text(&s->Who), p->Most, One, Mtu, Delay);
    Read = s->Ring->Write;
    while (!s->End && !s->Gone)
    {
        LONG64 Write;
        HANDLE w[2] = { s->Heard, s->News };
        WaitForMultipleObjects(2, w, FALSE, 500);
        if (s->Delay != Delay) break; /* they told how late they are: the engine wants to know */
        if (WaitForSingleObject(s->Pipe, 0) == WAIT_FAILED) break;
        Write = s->Ring->Write;
        MemoryBarrier();
        if (s->Hold)
        {
            if (s->State == STREAMING && Tell(s, SUSPEND)) { s->State = OPENED; Log("%s: the music waits", Text(&s->Who)); }
            if (Write < Read || Write - Read > RATE / 5) Read = Write - RATE / 50;
            while (Read < Write)
            {
                int n = (int)min(Write - Read, RING - Read % RING);
                HandsPlay(s->Of, &s->Ring->Data[Read % RING * 2], n);
                Read += n;
            }
            s->Ring->Read = Read;
            Last = GetTickCount();
            continue;
        }
        if (Write == Read)
        {
            if (GetTickCount() - Last > 4000)
            {
                DWORD n;
                if (s->State == STREAMING && Tell(s, SUSPEND)) { s->State = OPENED; Log("%s: rests", Text(&s->Who)); }
                if (!PeekNamedPipe(s->Pipe, NULL, 0, NULL, &n, NULL)) { Log("the audio engine is gone"); break; }
                Last = GetTickCount();
            }
            continue;
        }
        Last = GetTickCount();
        if (s->State != STREAMING)
        {
            if (!Tell(s, START)) { if (s->Gone) break; Sleep(300); if (s->State != STREAMING) { Read = s->Ring->Write; s->Ring->Read = Read; continue; } }
            s->State = STREAMING;
            Write = s->Ring->Write;
            if (Write - Read > RATE / 20) Read = Write - RATE / 20; /* never late for good */
            p->Waiting = Fill = 0;
        }
        if (Write < Read || Write - Read > RATE / 5) { Log("%s: too slow, %d samples left out", Text(&s->Who), (int)(Write - Read)); Read = Write - RATE / 50; }
        while (Read < Write)
        {
            const float *f = &s->Ring->Data[Read % RING * 2];
            int c;
            /* 44.1 kHz for the few that can't do 48: in between samples lie on a straight line */
            while (p->Where < 1.0)
            {
                for (c = 0; c < 2; c++)
                {
                    float v = Step == 1.0f ? f[c] : (float)(p->Last[c] + (f[c] - p->Last[c]) * p->Where);
                    p->Pcm[Fill * 2 + c] = (SHORT)(max(-1.0f, min(v, 1.0f)) * 32767.0f);
                }
                p->Where += Step;
                if (++Fill == FRAME) { Fill = 0; if (!Pack(s, p)) { s->Gone = TRUE; break; } if (!Packets++) Log("%s: first sound", Text(&s->Who)); }
            }
            p->Where -= 1.0;
            p->Last[0] = f[0]; p->Last[1] = f[1];
            Read++;
            if (s->Gone) break;
        }
        s->Ring->Read = Read;
    }
    sbc_finish(&p->Sbc);
    free(p);
}

static DWORD WINAPI Player(void *Param)
{
    SOUND *s = Param;
    GADGET *g = s->Of;
    BOOL ok = TRUE;
    int e = 0, i;

    /* who calls us usually also sets things up. If not, we do */
    for (i = 0; s->Theirs && i < 30 && s->State < OPENED && !s->End && !s->Gone; i++) WaitForSingleObject(s->News, 100);
    if (s->State < OPENED) ok = !s->Gone && !s->State && Configure(s);
    else for (i = 0; i < 50 && !s->Media && !s->End && !s->Gone; i++) WaitForSingleObject(s->News, 100);
    if (ok && !s->Media) s->Media = BtL2cap(&s->Who, 25, 0, MEDIUM, 10000, &e);
    if (s->Media && !s->End)
    {
        WORD Room = 8192;
        BtSet(s->Media, 1, 7, &(DWORD){ Room }, 4); /* SO_SNDBUF: a short queue, so what is played is fresh */
        ButtonsStart(g);
        HandsStart(g);
        WaitForSingleObject(s->News, 300); /* most tell their delay now */
        while (!s->End && !s->Gone)
        {
            if (!TakeOver(s, s->Delay)) { for (i = 0; i < 30 && !s->End && !s->Gone; i++) Sleep(100); continue; }
            if (!g->Ready) { g->Ready = TRUE; g->Trouble[0] = 0; Changed(); }
            Play(s);
            Release(s);
        }
    }
    else if (!s->End) Log("%s: no sound (%d)", Text(&s->Who), e);
    g->Ready = FALSE;
    s->Gone = TRUE;
    Changed();
    return 0;
}

/* ---- From outside ---- */

static BOOL Begin(GADGET *g, HANDLE Signal, BOOL Theirs)
{
    SOUND *s = calloc(1, sizeof(*s));
    if (!s) return FALSE;
    s->Of = g;
    s->Who = g->Who;
    s->Signal = Signal;
    s->Theirs = Theirs;
    s->Delay = USUAL_DELAY;
    s->Came = CreateEventW(NULL, TRUE, FALSE, NULL);
    s->News = CreateEventW(NULL, FALSE, FALSE, NULL);
    s->Heard = CreateEventW(NULL, FALSE, FALSE, NULL);
    EnterCriticalSection(&Lock);
    if (g->Sound || g->Forgotten) { LeaveCriticalSection(&Lock); CloseHandle(s->Came); CloseHandle(s->News); CloseHandle(s->Heard); free(s); return FALSE; }
    g->Sound = s;
    g->Can |= IS_SINK;
    s->Reader = CreateThread(NULL, 0, Reader, s, 0, NULL);
    s->Player = CreateThread(NULL, 0, Player, s, 0, NULL);
    SetThreadPriority(s->Player, THREAD_PRIORITY_TIME_CRITICAL);
    LeaveCriticalSection(&Lock);
    return TRUE;
}

BOOL SoundPlays(GADGET *g)
{
    BOOL Yes;
    EnterCriticalSection(&Lock);
    Yes = g->Sound && ((SOUND *)g->Sound)->State == STREAMING;
    LeaveCriticalSection(&Lock);
    return Yes;
}

void SoundHold(GADGET *g, BOOL On)
{
    SOUND *s;
    int i;
    BOOL Wait = On;
    for (i = 0; i < 100 && (!i || Wait); i++) /* most can't do both at once, so the music has to end first */
    {
        EnterCriticalSection(&Lock);
        s = g->Sound;
        if (s) { s->Hold = On; SetEvent(s->News); }
        Wait = On && s && s->State == STREAMING && !s->Gone && !s->End;
        LeaveCriticalSection(&Lock);
        if (Wait) Sleep(10);
    }
}

/* Without Lock */
void SoundStop(GADGET *g)
{
    SOUND *s;
    ButtonsStop(g);
    HandsStop(g);
    EnterCriticalSection(&Lock);
    s = g->Sound;
    g->Sound = NULL;
    LeaveCriticalSection(&Lock);
    if (!s) return;
    s->End = TRUE;
    SetEvent(s->News);
    SetEvent(s->Came);
    BtShut(s->Media);
    BtShut(s->Signal);
    WaitForSingleObject(s->Player, INFINITE);
    WaitForSingleObject(s->Reader, INFINITE);
    CloseHandle(s->Player); CloseHandle(s->Reader); CloseHandle(s->Came); CloseHandle(s->News); CloseHandle(s->Heard);
    if (s->Media) CloseHandle(s->Media);
    CloseHandle(s->Signal);
    free(s);
    Log("%s: quiet again", Text(&g->Who));
    Changed();
}

static DWORD WINAPI Caller(void *Param)
{
    GADGET *g = Param;
    int e = 0;
    HANDLE h;
    if (g->Sound && ((SOUND *)g->Sound)->Gone) SoundStop(g);
    h = g->Sound ? NULL : BtL2cap(&g->Who, 25, 0, MEDIUM, 20000, &e);
    if (h && !Begin(g, h, FALSE)) CloseHandle(h);
    if (!h && !g->Sound) Log("%s: does not take the call (%d)", Text(&g->Who), e);
    EnterCriticalSection(&Lock);
    g->Busy = FALSE;
    LeaveCriticalSection(&Lock);
    Changed();
    InterlockedDecrement(&g->Running);
    return 0;
}

void SoundStart(GADGET *g)
{
    EnterCriticalSection(&Lock);
    if (g->Busy || g->Forgotten || (g->Sound && !((SOUND *)g->Sound)->Gone)) { LeaveCriticalSection(&Lock); return; }
    g->Busy = TRUE;
    InterlockedIncrement(&g->Running);
    LeaveCriticalSection(&Lock);
    if (!Run(Caller, g)) { g->Busy = FALSE; InterlockedDecrement(&g->Running); }
}

/* Headphones that are switched on call us: first the connection for talking, then the one for music */
DWORD WINAPI SoundListen(void *Nothing)
{
    while (WaitForSingleObject(Stop, 0) == WAIT_TIMEOUT)
    {
        struct pawbt_l2cap a = { PAWBT_FAMILY, 25 };
        HANDLE l = BtNew(PAWBT_SEQPACKET, PAWBT_L2CAP), h;
        WHO w;
        BtSecurity(l, MEDIUM);
        if (l && BtBind(l, &a, sizeof(a)) >= 0 && BtListen(l, 5) >= 0)
            while ((h = BtAccept(l, PAWBT_SEQPACKET, PAWBT_L2CAP, &w)))
            {
                GADGET *g;
                SOUND *s;
                BOOL Used = FALSE;
                EnterCriticalSection(&Lock);
                g = Find(&w, FALSE);
                if (g && !g->Paired) g = NULL;
                if (g) InterlockedIncrement(&g->Running);
                s = g ? g->Sound : NULL;
                if (s && !s->Gone && !s->Media) { s->Media = h; SetEvent(s->News); Used = TRUE; }
                LeaveCriticalSection(&Lock);
                if (!g) { Log("%s wants to play, but nobody knows it", Text(&w)); CloseHandle(h); continue; }
                if (!Used)
                {
                    if (s && s->Gone) { SoundStop(g); s = NULL; }
                    if (s || !Begin(g, h, TRUE)) CloseHandle(h);
                    else g->Quiet = FALSE;
                }
                InterlockedDecrement(&g->Running);
            }
        if (l) CloseHandle(l);
        WaitForSingleObject(Stop, 3000);
    }
    return 0;
}
