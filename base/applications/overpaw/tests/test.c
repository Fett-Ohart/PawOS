/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests of the safety net on the pretend card. On any computer:
 *              cc -Wall -I.. test.c ../card.c ../engine.c ../pretend.c -lm -o /tmp/t && /tmp/t
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#include <stdio.h>
#include <string.h>
#include "engine.h"
#include "pretend.h"

static double Now;
static double now(void) { return Now; }
static int Bad, Checks, Mark, NoMark, NoSave;
static SAVED Disk;
#define OK(x) (Checks++, (x) ? 0 : (Bad++, printf("line %d: %s\n", __LINE__, #x)))

static int marked(void *c) { return Mark; }
static int mark(void *c, int on) { if (NoMark) return 0; Mark = on; return 1; }
static int load(void *c, SAVED *s) { *s = Disk; return 1; }
static int save(void *c, const SAVED *s) { if (NoSave) return 0; Disk = *s; return 1; }
static const STORE Store = {marked, mark, load, save, NULL};
static PRETEND P;
static FILES F;
static ENGINE E;
static const SETTINGS Fast = {2600, 1030, -50, 240};
static const SETTINGS Kept = {2500};
static const SETTINGS Fan = {0, 0, 0, 0, 0, 2, {{50, 20}, {90, 100}}};

static void fresh(int locked)
{
    Mark = NoMark = NoSave = 0;
    memset(&Disk, 0, sizeof(Disk));
    pretend_start(&P, PRETEND_RX6800, &F, now);
    P.locked = locked;
    engine_start(&E, &F, &Store, now);
}
static int stock(void)
{
    return P.used[0] == 2475 && P.used[1] == 1000 && !P.used[2] && P.cap == 227 && !strcmp(P.level, "auto") && P.fan_mode == 2 && settings_stock(&E.now);
}
static void ticks(int n) { while (n--) { Now += 0.01; engine_tick(&E); } }

int main(void)
{
    READING r;
    int i, w;

    /* goes back by itself */
    fresh(0);
    OK(E.limits.core.lo == 500 && E.limits.core.hi == 2800 && E.limits.core.stock == 2475 && E.limits.power.hi == 261);
    OK(engine_try(&E, &Fast, 5) && P.used[0] == 2600 && P.used[2] == -50 && P.cap == 240 && Mark);
    Now += 5.1; engine_tick(&E);
    OK(stock() && !Mark && E.note[0]);
    OK(!engine_keep(&E, 1) && strstr(E.error, "Too late"));

    /* a second try goes back to the kept state */
    fresh(0);
    OK(engine_try(&E, &Kept, 60) && engine_keep(&E, 0) && engine_try(&E, &Fast, 60));
    { SETTINGS s = {2700}; OK(engine_try(&E, &s, 60)); }
    OK(engine_undo(&E) && settings_same(&E.now, &Kept) && P.used[0] == 2500);

    /* saved settings come back only after a clean end */
    fresh(0);
    engine_try(&E, &Fast, 60); engine_keep(&E, 1); OK(engine_finish(&E) && stock() && !Mark);
    engine_start(&E, &F, &Store, now);
    OK(settings_same(&E.now, &Fast) && Mark);
    engine_start(&E, &F, &Store, now); /* the PC died: no goodbye */
    OK(stock() && !E.saved.at_start && E.saved.held_back && E.saved.there && !Mark);
    engine_finish(&E); engine_start(&E, &F, &Store, now);
    OK(stock() && E.saved.held_back);

    /* a crash during a tryout; and one where the reason can't be saved */
    fresh(0); engine_try(&E, &Fast, 60); engine_start(&E, &F, &Store, now);
    OK(stock() && E.saved.held_back && !E.saved.there);
    fresh(0); engine_try(&E, &Fast, 60); NoSave = 1; engine_start(&E, &F, &Store, now);
    OK(stock() && Mark);

    /* no mark, no change */
    fresh(0); NoMark = 1;
    OK(!engine_try(&E, &Fast, 60) && P.used[0] == 2475);

    /* a refusal halfway puts everything back */
    fresh(0); P.refuse = "power_dpm_force_performance_level";
    OK(!engine_try(&E, &Fast, 60) && strstr(E.error, "back as before") && stock() && !E.pending);

    /* never more voltage, never outside the range, never a cold-hearted fan */
    fresh(0); w = P.writes;
    {
        SETTINGS bad[] = {{0, 0, 1}, {0, 0, -151}, {2801}, {0, 100}, {0, 0, 0, 262}, {0, 0, 0, 0, 3},
                          {0, 0, 0, 0, 0, 2, {{50, 20}, {90, 40}}}, {0, 0, 0, 0, 0, 2, {{50, 60}, {90, 40}}}, {0, 0, 0, 0, 0, 9}};
        for (i = 0; i < 9; i++)
            OK(!engine_try(&E, &bad[i], 60) && !engine_game(&E, &bad[i]));
    }
    OK(P.writes == w);

    /* a locked driver still offers power and fan */
    fresh(1);
    OK(!E.limits.unlocked && !E.limits.core.ok && !E.limits.volt && E.limits.fan && E.limits.power.hi == 227);
    { SETTINGS s = {0, 0, 0, 210}; OK(!engine_try(&E, &Fast, 60) && engine_try(&E, &s, 60) && P.cap == 210 && engine_undo(&E) && P.cap == 227); }

    /* the fan follows the curve, screams near the limit, and is let go */
    fresh(0); P.hot = 70;
    OK(engine_try(&E, &Fan, 60) && P.fan_mode == 1);
    card_read(&F, &r);
    OK(r.fan_pct > 55 && r.fan_pct < 65);
    OK(r.fan_rpm > 1700 && r.fan_rpm < 2200);
    P.hot = 102; engine_tick(&E); OK(P.pwm == 255);
    OK(engine_stock(&E) && P.fan_mode == 2);

    /* going back is tried until it works */
    fresh(0); engine_try(&E, &Fast, 60); P.gone = 1;
    OK(!engine_undo(&E)); ticks(1);
    OK(E.trouble && !settings_stock(&E.now) && Mark && !engine_try(&E, &Fast, 60));
    P.gone = 0; ticks(1);
    OK(!E.trouble && stock() && !Mark);

    /* one bad second changes nothing; many give the fan back */
    fresh(0); engine_try(&E, &Fan, 600);
    P.gone = 1; ticks(1); P.gone = 0; ticks(1); OK(settings_same(&E.now, &Fan));
    P.gone = 1; ticks(6); P.gone = 0; ticks(2); OK(P.fan_mode == 2);

    /* after a crash the mark stays until the card is back */
    fresh(0); engine_try(&E, &Fast, 60); P.gone = 1; engine_start(&E, &F, &Store, now);
    OK(E.trouble && Mark);
    P.gone = 0; ticks(1);
    OK(!E.trouble && E.saved.held_back && !Mark && E.limits.core.hi == 2800);

    /* a restarted card is noticed */
    fresh(0); engine_try(&E, &Fast, 60); engine_keep(&E, 1);
    P.edit[0] = P.used[0] = 2475; P.edit[1] = P.used[1] = 1000; P.edit[2] = P.used[2] = 0;
    ticks(3); OK(stock() && !E.saved.at_start && E.note[0] && E.saved.there);

    /* a game's set comes and goes, and the kept one returns */
    fresh(0); engine_try(&E, &Kept, 60); engine_keep(&E, 0);
    OK(engine_game(&E, &Fast) && P.used[0] == 2600 && !engine_try(&E, &Kept, 60));
    OK(engine_game_over(&E) && P.used[0] == 2500 && !P.used[2] && P.cap == 227);
    OK(engine_stock(&E) && stock());

    /* a GeForce shows what nouveau tells and offers nothing to change */
    for (i = PRETEND_GEFORCE; i <= PRETEND_GEFORCE_GSP; i++)
    {
        fresh(0); pretend_start(&P, i, &F, now); P.pwm = 128; engine_start(&E, &F, &Store, now);
        card_read(&F, &r);
        OK(card_vendor(&F) == VENDOR_NVIDIA && !HAVE(r.hotspot) && !HAVE(r.core) && !HAVE(r.busy));
        OK(i == PRETEND_GEFORCE ? r.edge > 30 && r.fan_pct > 49 && r.fan_pct < 51 && r.fan_rpm > 1600 && r.power > 0
                                : !HAVE(r.edge) && !HAVE(r.fan_rpm) && !HAVE(r.power));
        OK(!E.limits.unlocked && !E.limits.core.ok && !E.limits.power.ok && !E.limits.fan && !E.limits.volt && !E.limits.level);
        OK(!engine_try(&E, &Kept, 60) && !engine_try(&E, &Fan, 60) && !P.writes && !Mark && !E.trouble && engine_finish(&E));
    }

    printf("%d checks, %d failed\n", Checks, Bad);
    return Bad != 0;
}
