/*
 * PROJECT:     PawOS Bluetooth service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The buttons on headphones and speakers: play, next, louder. They come as AVRCP commands (the numbers are those of
 *              AVRCP 1.0 and the AV/C panel it borrows) and leave as the media buttons of a made-up keyboard
 */
#include "bthserv.h"

typedef struct BUTTONS
{
    GADGET *Of;
    HANDLE Line, Pad, Thread, Wishes;
    volatile BOOL End, Gone;
} BUTTONS;

/* Eight buttons, one bit each */
static const BYTE Descriptor[] = { 0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x07,
    0x09, 0xCD, 0x09, 0xB7, 0x09, 0xB5, 0x09, 0xB6, 0x09, 0xE9, 0x09, 0xEA, 0x09, 0xE2, 0x81, 0x02, 0x95, 0x01, 0x81, 0x01, 0xC0 };
enum { PLAY = 1, STOP = 2, NEXT = 4, BACK = 8, LOUDER = 16, SOFTER = 32, MUTE = 64 };

static BYTE Button(GADGET *g, BYTE Code)
{
    switch (Code)
    {
    case 0x44: case 0x61: return PLAY;
    case 0x46: return SoundPlays(g) ? PLAY : 0; /* PawOS has one button for both. "Pause" must not start anything */
    case 0x45: return STOP;
    case 0x4B: return NEXT;
    case 0x4C: return BACK;
    case 0x41: return LOUDER;
    case 0x42: return SOFTER;
    case 0x43: return MUTE;
    }
    return 0;
}

static BOOL Known(BYTE Code) { return (Code >= 0x41 && Code <= 0x46) || Code == 0x4B || Code == 0x4C || Code == 0x61; }

/* Nobody can ask anything of these buttons */
static DWORD WINAPI Refuse(void *Param)
{
    BUTTONS *b = Param;
    PAWHID_WISH *w = malloc(sizeof(*w));
    while (w && !b->End && HidDo(b->Pad, IOCTL_PAWHID_NEXT, NULL, 0, w, sizeof(*w), NULL))
    {
        w->Status = 1;
        w->Size = 0;
        if (w->What != PAWHID_OUTPUT) HidDo(b->Pad, IOCTL_PAWHID_ANSWER, w, FIELD_OFFSET(PAWHID_WISH, Data), NULL, 0, NULL);
    }
    free(w);
    return 0;
}

static DWORD WINAPI Listen(void *Param)
{
    BUTTONS *b = Param;
    GADGET *g = b->Of;
    BYTE In[700], Down = 0, Old = 0, k, *a = In + 3;
    int n;

    b->Pad = PadPlug(g, 0x1209, 0x4150, 0x100, Descriptor, sizeof(Descriptor), &b->End);
    if (b->Pad) b->Wishes = CreateThread(NULL, 0, Refuse, b, 0, NULL);
    while (b->Pad && !b->End)
    {
        n = BtReceive(b->Line, In, sizeof(In), 2000);
        if (n == -PAWBT_EAGAIN || n == -PAWBT_ETIMEDOUT) n = Down = 0; /* a button that is held is told again before that */
        else if (n <= 0) break;
        if (n >= 3 && !(In[0] & 0x0E)) /* a question in one piece */
        {
            if (In[1] != 0x11 || In[2] != 0x0E) { In[0] |= 3; BtSend(b->Line, In, 3); continue; } /* not about remote controls */
            In[0] |= 2;
            if (n < 6) continue;
            if (a[2] == 0x30) { a[0] = 0x0C; a[3] = 7; a[4] = 0x48; memset(a + 5, 0xFF, 3); n = 11; }       /* who are you: a panel */
            else if (a[2] == 0x31) { a[0] = 0x0C; a[3] = 7; a[4] = 0x48; memset(a + 5, 0xFF, 3); n = 11; }  /* what is in you: one panel */
            else if (a[2] == 0x7C && a[1] == 0x48 && n >= 8 && Known(a[3] & 0x7F))
            {
                k = a[3] & 0x7F;
                a[0] = 9;
                if (a[3] & 0x80) Down = 0;
                else if (!Down) { Down = Button(g, k); Log("%s: button %02x", Text(&g->Who), k); }
            }
            else a[0] = 8; /* titles, playlists and so on: not here */
            BtSend(b->Line, In, n);
        }
        if (Down != Old) { HidDo(b->Pad, IOCTL_PAWHID_INPUT, &Down, 1, NULL, 0, NULL); Old = Down; }
    }
    b->Gone = TRUE;
    if (b->Wishes)
    {
        b->End = TRUE;
        while (WaitForSingleObject(b->Wishes, 100) == WAIT_TIMEOUT) CancelIoEx(b->Pad, NULL);
        CloseHandle(b->Wishes);
    }
    if (b->Pad) CloseHandle(b->Pad);
    return 0;
}

/* Takes the connection, or closes it if there is one already */
static void Begin(GADGET *g, HANDLE Line)
{
    BUTTONS *b;
    if (g->Buttons && ((BUTTONS *)g->Buttons)->Gone) ButtonsStop(g);
    b = calloc(1, sizeof(*b));
    EnterCriticalSection(&Lock);
    if (b && !g->Buttons && !g->Forgotten)
    {
        b->Of = g;
        b->Line = Line;
        b->Thread = CreateThread(NULL, 0, Listen, b, 0, NULL);
        if (b->Thread) { g->Buttons = b; Line = NULL; b = NULL; }
    }
    LeaveCriticalSection(&Lock);
    free(b);
    if (Line) CloseHandle(Line);
    else Log("%s: has buttons", Text(&g->Who));
}

void ButtonsStop(GADGET *g)
{
    BUTTONS *b;
    EnterCriticalSection(&Lock);
    b = g->Buttons;
    g->Buttons = NULL;
    LeaveCriticalSection(&Lock);
    if (!b) return;
    b->End = TRUE;
    BtShut(b->Line);
    WaitForSingleObject(b->Thread, INFINITE);
    CloseHandle(b->Thread);
    CloseHandle(b->Line);
    free(b);
}

/* They play. Most call us for their buttons, the others wait for us to call */
static DWORD WINAPI Caller(void *Param)
{
    GADGET *g = Param;
    HANDLE h;
    int e;
    if (WaitForSingleObject(Stop, 1500) == WAIT_TIMEOUT && g->Connected && (!g->Buttons || ((BUTTONS *)g->Buttons)->Gone))
    {
        h = BtL2cap(&g->Who, 23, 0, MEDIUM, 10000, &e);
        if (h) Begin(g, h);
        else Log("%s: no buttons (%d)", Text(&g->Who), e);
    }
    InterlockedDecrement(&g->Running);
    return 0;
}

void ButtonsStart(GADGET *g)
{
    InterlockedIncrement(&g->Running);
    if (!Run(Caller, g)) InterlockedDecrement(&g->Running);
}

DWORD WINAPI ButtonsListen(void *Nothing)
{
    while (WaitForSingleObject(Stop, 0) == WAIT_TIMEOUT)
    {
        struct pawbt_l2cap a = { PAWBT_FAMILY, 23 };
        HANDLE l = BtNew(PAWBT_SEQPACKET, PAWBT_L2CAP), h;
        WHO w;
        BtSecurity(l, MEDIUM);
        if (l && BtBind(l, &a, sizeof(a)) >= 0 && BtListen(l, 5) >= 0)
            while ((h = BtAccept(l, PAWBT_SEQPACKET, PAWBT_L2CAP, &w)))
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
