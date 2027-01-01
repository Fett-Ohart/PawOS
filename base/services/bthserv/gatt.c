/*
 * PROJECT:     PawOS Bluetooth service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ATT and GATT, how Low Energy gadgets are asked for anything. We are always the one who asks
 */
#include "bthserv.h"

struct GATT
{
    HANDLE Link, Reader, Came;
    CRITICAL_SECTION One;   /* ATT allows one question at a time */
    GATT_NEWS News;
    void *Context;
    BOOL Dead;
    DWORD Securing;         /* since when encryption is being switched on; Linux lets nothing through until then */
    BYTE Asked;             /* the question we wait for */
    int Size, Error;
    BYTE Data[600];
};

static WORD W(const BYTE *p) { return p[0] | p[1] << 8; }

static void Secure(GATT *g) { g->Securing = GetTickCount() | 1; if (BtSecurity(g->Link, MEDIUM) < 0) g->Securing = 0; }
static BOOL Patience(GATT *g, int r)
{
    DWORD Since = g->Securing;
    if (r != -PAWBT_ENOTCONN || !Since || g->Dead || (int)(GetTickCount() - Since) > 20000) return FALSE;
    Sleep(20);
    return TRUE;
}

static DWORD WINAPI Reader(void *Param)
{
    GATT *g = Param;
    BYTE b[600], a[8];
    int n;

    while (!g->Dead)
    {
        n = BtReceive(g->Link, b, sizeof(b), 2000);
        if (n == -PAWBT_EAGAIN || n == -PAWBT_ETIMEDOUT) continue;
        if (Patience(g, n)) continue;
        if (n <= 0) { if (!g->Dead) Log("link closed while listening (%d)", n); break; }
        if (b[0] == 0x1B && n >= 3) g->News(g->Context, W(b + 1), b + 3, n - 3);
        else if (b[0] == 0x1D && n >= 3) { a[0] = 0x1E; BtSend(g->Link, a, 1); g->News(g->Context, W(b + 1), b + 3, n - 3); }
        else if (b[0] == 1 && n >= 5) { if (g->Asked == b[1]) { g->Error = b[4]; g->Size = 0; g->Asked = 0; SetEvent(g->Came); } }
        else if (b[0] & 1) { if (g->Asked == b[0] - 1) { g->Error = 0; g->Size = n; memcpy(g->Data, b, n); g->Asked = 0; SetEvent(g->Came); } }
        else if (b[0] == 2) { a[0] = 3; a[1] = 0x05; a[2] = 2; BtSend(g->Link, a, 3); } /* how long may packets be: 517 */
        else if (!(b[0] & 0x40)) { a[0] = 1; a[1] = b[0]; a[2] = n > 2 ? b[1] : 0; a[3] = n > 2 ? b[2] : 0; a[4] = b[0] == 4 || b[0] == 6 || b[0] == 8 || b[0] == 0x10 ? 0x0A : 6; BtSend(g->Link, a, 5); } /* we have nothing to offer */
    }
    g->Dead = TRUE;
    SetEvent(g->Came);
    return 0;
}

/* The answer is in g->Data; its size, or minus ATT's error number, or GONE */
static int Ask(GATT *g, const BYTE *q, int n)
{
    int Tries, r;
    for (Tries = 0; ; Tries++)
    {
        ResetEvent(g->Came);
        g->Asked = q[0];
        do r = g->Dead ? GONE : BtSend(g->Link, q, n); while (Patience(g, r));
        if (r < 0) { if (!g->Dead) Log("link closed while asking (%d)", r); return GONE; }
        if (WaitForSingleObject(g->Came, 30000) || g->Dead) { g->Dead = TRUE; return GONE; }
        if ((g->Error == 5 || g->Error == 0xF || g->Error == 0xC) && !Tries) { Secure(g); continue; } /* not without encryption */
        return g->Error ? -g->Error : g->Size;
    }
}

GATT *GattOpen(const WHO *w, GATT_NEWS News, void *Context)
{
    GATT *g = calloc(1, sizeof(*g));
    BYTE q[3] = { 2, 0x05, 2 };
    int e;

    if (!g) return NULL;
    g->Link = BtL2cap(w, 0, 4, 0, 30000, &e);
    if (!g->Link) { Log("%s: no link for questions (%d)", Text(w), e); free(g); return NULL; }
    InitializeCriticalSection(&g->One);
    g->News = News;
    g->Context = Context;
    g->Came = CreateEventW(NULL, TRUE, FALSE, NULL);
    Secure(g);
    g->Reader = CreateThread(NULL, 0, Reader, g, 0, NULL);
    Ask(g, q, 3);
    return g;
}

BOOL GattAlive(GATT *g) { return !g->Dead; }

void GattClose(GATT *g)
{
    struct pawbt_call c = { PAWBT_SHUTDOWN };
    c.a = 2;
    g->Dead = TRUE;
    SetEvent(g->Came);
    HidDo(g->Link, IOCTL_PAWBT, &c, sizeof(c), &c, sizeof(c), NULL);
    WaitForSingleObject(g->Reader, INFINITE);
    CloseHandle(g->Reader);
    CloseHandle(g->Link);
    CloseHandle(g->Came);
    DeleteCriticalSection(&g->One);
    free(g);
}

int GattService(GATT *g, WORD Uuid, WORD Range[2])
{
    BYTE q[9] = { 6, 1, 0, 0xFF, 0xFF, 0x00, 0x28, (BYTE)Uuid, Uuid >> 8 };
    int n;
    EnterCriticalSection(&g->One);
    n = Ask(g, q, 9);
    if (n >= 5) { Range[0] = W(g->Data + 1); Range[1] = W(g->Data + 3); }
    LeaveCriticalSection(&g->One);
    return n >= 5 ? 0 : n < 0 ? n : -10;
}

int GattCharacteristics(GATT *g, const WORD Range[2], CHARACTERISTIC *c, int Room)
{
    DWORD From = Range[0];
    int Count = 0, n, i, Step;
    EnterCriticalSection(&g->One);
    while (From <= Range[1] && Count < Room)
    {
        BYTE q[7] = { 8, (BYTE)From, (BYTE)(From >> 8), (BYTE)Range[1], Range[1] >> 8, 0x03, 0x28 };
        n = Ask(g, q, 7);
        if (n < 9) { if (n == GONE) Count = GONE; break; }
        Step = g->Data[1];
        if (Step < 7) break;
        for (i = 2; i + Step <= n && Count < Room; i += Step)
        {
            const BYTE *d = g->Data + i;
            if (Count) c[Count - 1].End = W(d) - 1;
            c[Count].Can = d[2];
            c[Count].Handle = W(d + 3);
            c[Count].Uuid = Step == 7 ? W(d + 5) : 0; /* long names are nobody's we know */
            c[Count].End = Range[1];
            Count++;
            From = W(d) + 1;
        }
    }
    LeaveCriticalSection(&g->One);
    return Count;
}

WORD GattDescriptor(GATT *g, const CHARACTERISTIC *c, WORD Uuid)
{
    DWORD From = c->Handle + 1;
    WORD Found = 0;
    int n, i;
    EnterCriticalSection(&g->One);
    while (!Found && From <= c->End)
    {
        BYTE q[5] = { 4, (BYTE)From, (BYTE)(From >> 8), (BYTE)c->End, c->End >> 8 };
        int Step;
        n = Ask(g, q, 5);
        if (n < 6) break;
        Step = g->Data[1] == 1 ? 4 : 18;
        for (i = 2; i + Step <= n; i += Step)
        {
            From = W(g->Data + i) + 1;
            if (Step == 4 && W(g->Data + i + 2) == Uuid) { Found = W(g->Data + i); break; }
        }
    }
    LeaveCriticalSection(&g->One);
    return Found;
}

int GattRead(GATT *g, WORD Handle, BYTE *Out, int Room)
{
    BYTE q[5] = { 0x0A, (BYTE)Handle, Handle >> 8 };
    int n, All = 0, First = 0;
    EnterCriticalSection(&g->One);
    n = Ask(g, q, 3);
    if (n < 0) All = n;
    else for (;;)
    {
        n = min(n - 1, Room - All);
        memcpy(Out + All, g->Data + 1, n);
        All += n;
        if (!First) First = n;
        if (n < 22 || n < First || All >= Room) break;
        q[0] = 0x0C; q[3] = (BYTE)All; q[4] = All >> 8; /* the next piece */
        n = Ask(g, q, 5);
        if (n <= 1) break;
    }
    LeaveCriticalSection(&g->One);
    return All;
}

int GattWrite(GATT *g, WORD Handle, const BYTE *Data, int Size, BOOL Answer)
{
    BYTE q[600] = { Answer ? 0x12 : 0x52, (BYTE)Handle, Handle >> 8 };
    int n;
    if (Size > 512) return -13;
    memcpy(q + 3, Data, Size);
    if (!Answer) return BtSend(g->Link, q, 3 + Size) < 0 ? GONE : 0;
    EnterCriticalSection(&g->One);
    n = Ask(g, q, 3 + Size);
    LeaveCriticalSection(&g->One);
    return min(n, 0);
}
