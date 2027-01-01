/*
 * PROJECT:     PawOS
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Tests touchpad.c anywhere: gcc -DPAD_TEST -I.. -fsanitize=address,undefined touchtest.c ../touchpad.c
 */
#include "shim.h"
#include "touchpad.h"
#include <stdlib.h>

/* Two fingers a report, 4 by 2 inches, 800 steps an inch, after Microsoft's sample */
#define FINGER 0x05,0x0D,0x09,0x22,0xA1,0x02,0x15,0,0x25,1,0x09,0x47,0x09,0x42,0x95,2,0x75,1,0x81,2,0x95,2,0x81,3,\
 0x25,0x0F,0x75,4,0x95,1,0x09,0x51,0x81,2,0x05,1,0x15,0,0x26,0x80,0x0C,0x75,0x10,0x55,0x0E,0x65,0x13,0x09,0x30,\
 0x35,0,0x46,0x90,1,0x95,1,0x81,2,0x26,0x40,6,0x46,0xC8,0,0x09,0x31,0x81,2,0xC0
static const UCHAR Desc[] = {
 0x05,1,0x09,2,0xA1,1,0x85,1,0x09,1,0xA1,0,0x05,9,0x19,1,0x29,2,0x15,0,0x25,1,0x75,1,0x95,2,0x81,2,0x95,6,0x81,3,
 0x05,1,0x09,0x30,0x09,0x31,0x09,0x38,0x15,0x81,0x25,0x7F,0x75,8,0x95,3,0x81,6,0xC0,0xC0,
 0x05,0x0D,0x09,5,0xA1,1,0x85,4,FINGER,FINGER,
 0x05,0x0D,0x55,0x0C,0x66,1,0x10,0x47,0xFF,0xFF,0,0,0x27,0xFF,0xFF,0,0,0x75,0x10,0x95,1,0x09,0x56,0x81,2,
 0x09,0x54,0x25,0x7F,0x95,1,0x75,8,0x81,2,0x05,9,0x09,1,0x25,1,0x75,1,0x95,1,0x81,2,0x95,7,0x81,3,0xC0,
 0x05,0x0D,0x09,0x0E,0xA1,1,0x85,3,0x09,0x22,0xA1,2,0x09,0x52,0x15,0,0x25,0x0A,0x75,8,0x95,1,0xB1,2,0xC0,0xC0 };

/* One finger a report, as Elan's touchpads send them */
static const UCHAR Single[] = { 0x05,0x0D,0x09,5,0xA1,1,0x85,4,FINGER,
 0x05,0x0D,0x55,0x0C,0x66,1,0x10,0x47,0xFF,0xFF,0,0,0x27,0xFF,0xFF,0,0,0x75,0x10,0x95,1,0x09,0x56,0x81,2,
 0x09,0x54,0x25,0x7F,0x95,1,0x75,8,0x81,2,0x05,9,0x09,1,0x25,1,0x75,1,0x95,1,0x81,2,0x95,7,0x81,3,0xC0 };

static PAD_STATE Pad;
static int Clicks[3], Ups[3], X, Y, Wheel, Last, Bad;
static ULONGLONG Now = 1000;

static void Sink(void *c, const PAD_MOUSE *m)
{
    (void)c;
    for (int b = 0; b < 3; b++) {
        if ((m->Buttons & ~Last) >> b & 1) Clicks[b]++;
        if ((Last & ~m->Buttons) >> b & 1) Ups[b]++;
    }
    Last = m->Buttons; if (abs(X) > 1000000 || abs(Y) > 1000000 || abs(Wheel) > 1000000) X = Y = Wheel = 0;
    X += m->X; Y += m->Y; Wheel += m->Wheel;
}
typedef struct { int id, x, y, up, palm; } F;
static void Frame(int button, int n, const F *f)
{
    for (int at = 0; at == 0 || at < n; at += 2) {
        UCHAR r[15] = { 4 };
        for (int i = 0; i < 2 && at + i < n; i++) {
            UCHAR *p = r + 1 + 5 * i; const F *g = &f[at + i];
            p[0] = (!g->palm) | (!g->up) << 1 | g->id << 4; p[1] = g->x; p[2] = g->x >> 8; p[3] = g->y; p[4] = g->y >> 8;
        }
        r[13] = at ? 0 : n; r[14] = button;
        PadReport(&Pad, r, sizeof(r), Now);
    }
    Now += 8;
}
/* Lost: one report in so many never arrives. Zero: the same, but it comes without its number of fingers */
static int Lost, Zero;
static void Send(int button, int n, const F *f)
{
    for (int at = 0; at < n; at++) {
        const F *g = &f[at]; int scan = Now * 10;
        UCHAR r[10] = { 4, (!g->palm) | (!g->up) << 1 | g->id << 4, g->x, g->x >> 8, g->y, g->y >> 8, scan, scan >> 8, at ? 0 : n, button };
        if (Lost && rand() % Lost == 0) continue;
        if (Zero && rand() % Zero == 0) r[8] = 0;
        PadReport(&Pad, r, sizeof(r), Now);
    }
    Now += 8;
}
static void Wait(int ms) { while (ms > 0) { PadTick(&Pad, Now); Now += 8; ms -= 8; } }
static void Reset(void) { Wait(500); memset(Clicks, 0, sizeof(Clicks)); memset(Ups, 0, sizeof(Ups)); X = Y = Wheel = 0; }
static void Touch(int n, int x, int y, int dx, int dy, int frames, int button)
{
    F f[5];
    for (int i = 0; i <= frames; i++) {
        for (int k = 0; k < n; k++) f[k] = (F){ k + 1, x + k * 300 + dx * i, y + dy * i, i == frames, 0 };
        Frame(button && i > 2 && i < frames - 2, n, f); PadTick(&Pad, Now);
    }
}
static void Stroke(int n, int x, int y, int dx, int dy, int frames)
{
    F f[5];
    for (int i = 0; i <= frames; i++) {
        for (int k = 0; k < n; k++) f[k] = (F){ k, x + k * 300 + dx * i, y + dy * i, i == frames, 0 };
        Send(0, n, f); PadTick(&Pad, Now);
    }
}
static void Check(const char *what, int ok)
{
    printf("%s %s  (clicks %d %d %d, ups %d %d %d, moved %d %d, wheel %d)\n", ok ? "ok  " : "BAD ", what,
           Clicks[0], Clicks[1], Clicks[2], Ups[0], Ups[1], Ups[2], X, Y, Wheel);
    Bad += !ok; Reset();
}
int main(void)
{
    Check("descriptor", PadParse(&Pad.Layout, Desc, sizeof(Desc)) && PadInitialize(&Pad, Sink, 0) && Pad.IsPad && Pad.Width == 10160 && Pad.Height == 5080);
    const PAD_FIELD *m = PadFind(&Pad.Layout, 'F', 0, 0x0D, 0x52);
    Check("input mode", m && m->Report == 3 && m->Bits == 8 && !m->Offset && Pad.Layout.FeatureBits[3] == 8);
    Touch(1, 500, 500, 10, 0, 60, 0); Check("move right", X > 100 && !Y && !Clicks[0]);
    Touch(1, 1500, 500, -2, 4, 60, 0); Check("move down slowly", X < 0 && Y > 30 && !Clicks[0]);
    Touch(1, 500, 500, 0, 0, 8, 0); Wait(400); Check("tap", Clicks[0] == 1 && Ups[0] == 1 && !X && !Y);
    Touch(1, 500, 500, 0, 0, 40, 0); Wait(400); Check("resting is no tap", !Clicks[0]);
    Touch(1, 500, 500, 0, 0, 8, 0); Wait(60); Touch(1, 500, 500, 0, 0, 8, 0); Wait(400); Check("double tap", Clicks[0] == 2 && Ups[0] == 2);
    Touch(1, 500, 500, 0, 0, 8, 0); Wait(60); Touch(1, 500, 500, 10, 0, 60, 0); Wait(400); Check("tap and drag", Clicks[0] == 1 && Ups[0] == 1 && X > 100);
    Touch(2, 500, 500, 0, 0, 8, 0); Wait(400); Check("two finger tap", Clicks[1] == 1 && Ups[1] == 1 && !Clicks[0]);
    Touch(3, 500, 500, 0, 0, 8, 0); Wait(400); Check("three finger tap, two reports", Clicks[2] == 1 && Ups[2] == 1);
    Touch(2, 500, 1200, 0, -10, 60, 0); Check("scroll up", Wheel < -3 && !X && !Y && !Clicks[1]);
    Touch(2, 500, 200, 0, 10, 60, 0); Check("scroll down", Wheel > 3 && !X && !Y);
    Touch(1, 500, 500, 0, 0, 20, 1); Check("press", Clicks[0] == 1 && Ups[0] == 1 && !Clicks[1]);
    Touch(1, 2800, 1500, 0, 0, 20, 1); Check("press bottom right", Clicks[1] == 1 && Ups[1] == 1 && !Clicks[0]);
    Touch(2, 500, 500, 0, 0, 20, 1); Check("press with two", Clicks[1] == 1 && Ups[1] == 1);
    { F f = { 1, 500, 500, 0, 1 }; for (int i = 0; i < 40; i++) { f.x += 10; f.up = i == 39; Frame(0, 1, &f); } } Check("palm", !X && !Clicks[0]);
    { F f = { 1, 500, 500, 0, 0 }; for (int i = 0; i < 6; i++) Frame(0, 1, &f); Frame(0, 0, &f); Wait(400); } Check("lift without a word", Clicks[0] == 1 && Ups[0] == 1);
    Touch(1, 500, 500, 0, 0, 8, 0); Wait(60); Touch(1, 1500, 1000, 10, 0, 60, 0); Wait(400); Check("tap, then elsewhere: no drag", Clicks[0] == 1 && Ups[0] == 1 && X > 100);
    Touch(1, 500, 500, 0, 0, 8, 0); { F f = { 1, 500, 500, 0, 0 }; Frame(0, 1, &f); f.x = 3000; Frame(0, 1, &f); f.x = 500; Frame(0, 1, &f); f.up = 1; Frame(0, 1, &f); } Wait(400); Check("a finger doesn't fly", !X && !Y);
    { UCHAR r[] = { 1, 1, 5, 0xFB, 1 }; PadReport(&Pad, r, 5, Now); r[1] = 0; r[2] = r[3] = r[4] = 0; PadReport(&Pad, r, 5, Now); }
    Check("plain mouse report", X == 5 && Y == -5 && Wheel == 1 && Clicks[0] == 1 && Ups[0] == 1);
    memset(&Pad, 0, sizeof(Pad)); Check("single descriptor", PadParse(&Pad.Layout, Single, sizeof(Single)) && PadInitialize(&Pad, Sink, 0) && Pad.IsPad);
    for (int round = 0; round < 4; round++) {
        static const char *How[] = { "all well", "reports lost", "no number of fingers", "both" }; char t[80]; int all, moved;
        srand(7); Lost = round & 1 ? 6 : 0; Zero = round & 2 ? 6 : 0; printf("-- one finger a report, %s\n", How[round]);
#define DO(what, ok) do { snprintf(t, sizeof(t), "%s", what); Check(t, ok); } while (0)
        for (int i = 0; i < 50; i++) { Stroke(1, 500 + i * 10, 500, 2, 1, 120); Wait(80); } all = Clicks[0] + Clicks[1] + Clicks[2]; moved = X; DO("50 slow strokes, no click", !all && moved > 2800);
        for (int i = 0; i < 50; i++) { Stroke(1, 300, 500, 20, 0, 50); Wait(80); } all = Clicks[0] + Clicks[1] + Clicks[2]; DO("50 fast strokes, no click", !all && X > 13000);
        for (int i = 0; i < 50; i++) { Stroke(2, 500, 300, 0, 10, 60); Wait(80); } all = Clicks[0] + Clicks[1] + Clicks[2]; DO("50 scrolls, no click", !all && Wheel > 150 && abs(X) + abs(Y) < 200);
        for (int i = 0; i < 50; i++) { Stroke(1, 500, 500, 0, 0, 10); Wait(400); } DO("50 taps", Clicks[0] >= 49 && Clicks[0] <= 50 && Ups[0] == Clicks[0] && !Clicks[1]);
        Stroke(1, 500, 500, 0, 0, 8); Wait(60); Stroke(1, 500, 500, 10, 0, 60); Wait(400); DO("tap and drag", Clicks[0] == 1 && Ups[0] == 1 && X > 100);
    }
    Lost = Zero = 0;
    /* Nonsense must not hurt */
    srand(1);
    for (int i = 0; i < 300000; i++) {
        static PAD_STATE P; UCHAR d[sizeof(Desc)], r[40]; memset(&P, 0, sizeof(P)); memcpy(d, Desc, sizeof(d));
        for (int k = rand() % 6; k >= 0; k--) d[rand() % sizeof(d)] = rand();
        if (PadParse(&P.Layout, d, rand() % 4 ? sizeof(d) : rand() % sizeof(d)) && PadInitialize(&P, Sink, 0))
            for (int j = 0; j < 6; j++) { for (int k = 0; k < 40; k++) r[k] = rand(); r[0] = j & 1 ? 4 : r[0]; PadReport(&P, r, rand() % 41, Now += 8); PadTick(&P, Now); }
    }
    printf("%s, %d wrong\n", Bad ? "FAILED" : "all fine", Bad);
    return Bad != 0;
}
