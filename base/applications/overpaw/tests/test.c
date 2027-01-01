/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests of the safety net on the pretend card. On any computer:
 *              cc -Wall -I.. test.c ../card.c ../engine.c ../pretend.c -lm -o /tmp/t && /tmp/t
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#include <stdio.h>
#include <stdlib.h>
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

/* A card behind a maker's driver: counts from its own numbers and follows a fan curve by itself. */
static struct { int core, edit, mem, power, own, refuse; char curve[128]; } M;
static int m_read(void *c, const char *name, char *buf, int size)
{
    char t[200];
    int n;
    if (!strcmp(name, "vendor")) n = sprintf(t, "0x1002\n");
    else if (!strcmp(name, "paw_offsets")) n = sprintf(t, "power core mem\n");
    else if (!strcmp(name, "pp_od_clk_voltage"))
        n = sprintf(t, "OD_SCLK:\n1: %dMhz\nOD_MCLK:\n1: %dMhz\nOD_RANGE:\nSCLK: -500Mhz 1000Mhz\nMCLK: -200Mhz 300Mhz\n", M.core, M.mem);
    else if (!strcmp(name, "hwmon/power1_cap_min")) n = sprintf(t, "-6000000\n");
    else if (!strcmp(name, "hwmon/power1_cap_max")) n = sprintf(t, "15000000\n");
    else if (!strcmp(name, "hwmon/power1_cap_default")) n = sprintf(t, "0\n");
    else if (!strcmp(name, "hwmon/power1_cap")) n = sprintf(t, "%d000000\n", M.power);
    else if (!strcmp(name, "paw_fan_curve")) n = sprintf(t, M.own ? "own\n" : "auto\n");
    else return -1;
    memcpy(buf, t, n);
    return n;
}
static int m_write(void *c, const char *name, const char *t)
{
    if (M.refuse) return 0;
    if (!strcmp(name, "pp_od_clk_voltage"))
    {
        if (sscanf(t, "s 1 %d", &M.edit) == 1 || sscanf(t, "m 1 %d", &M.mem) == 1) return 1;
        if (*t == 'r') M.core = M.edit = M.mem = 0;
        else if (*t == 'c') M.core = M.edit;
        return 1;
    }
    if (!strcmp(name, "hwmon/power1_cap")) { M.power = (int)(atof(t) / 1e6); return 1; }
    if (!strcmp(name, "paw_fan_curve")) { M.own = strcmp(t, "auto") != 0; strcpy(M.curve, t); return 1; }
    return 0;
}
static void makers_card(void)
{
    static const FILES mf = {m_read, m_write, NULL};
    static const SETTINGS more = {100, -50, 0, -6, 0, 2, {{50, 20}, {90, 100}}};
    SETTINGS s = {-600};
    memset(&M, 0, sizeof(M)); memset(&Disk, 0, sizeof(Disk)); Mark = 0;
    engine_start(&E, &mf, &Store, now);
    OK(E.limits.core.ok && E.limits.core.rel && !E.limits.core.stock && E.limits.core.lo == -500 && E.limits.mem.hi == 300);
    OK(E.limits.power.ok && E.limits.power.rel && E.limits.power.lo == -6 && E.limits.power.hi == 15 && E.limits.fan == FAN_CARD);
    OK(!engine_try(&E, &s, 30) && strstr(E.error, "-500"));
    OK(engine_try(&E, &more, 30) && M.core == 100 && M.mem == -50 && M.power == -6 && !strcmp(M.curve, "50:20 90:100") && Mark);
    ticks(10);
    OK(settings_same(&E.now, &more) && M.own);
    OK(engine_undo(&E) && !M.core && !M.mem && !M.power && !M.own && !Mark);
    engine_try(&E, &more, 30); engine_start(&E, &mf, &Store, now); /* died: the next one puts it back */
    OK(!M.core && !M.mem && !M.power && !M.own && !Mark && E.saved.held_back);
    engine_try(&E, &more, 30); M.refuse = 1;
    OK(!engine_undo(&E) && E.trouble && Mark);
    M.refuse = 0; ticks(1);
    OK(!E.trouble && !M.core && !M.own && !Mark);
}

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

    /* what makes a card steadier: tried and kept like all else, but a crash doesn't take it away */
    {
        SETTINGS calm = {0, 0, 0, 208}, four = calm, wild;
        calm.awake = 1; calm.link = 3;
        fresh(1);
        OK(E.limits.idle && E.limits.link == 4 && !E.saved.at_start);
        OK(engine_try(&E, &calm, 60) && P.awake && P.link == 3 && P.cap == 208);
        OK(engine_undo(&E) && !P.awake && !P.link && P.cap == 227);
        OK(engine_try(&E, &calm, 60) && engine_keep(&E, 0) && engine_finish(&E) && !P.awake && !P.link);
        engine_start(&E, &F, &Store, now); OK(stock() && !P.awake && !P.link); /* set on boot is off */
        OK(engine_at_start(&E, 1)); engine_start(&E, &F, &Store, now);
        OK(P.awake && P.link == 3 && P.cap == 208 && Mark);
        engine_start(&E, &F, &Store, now); /* a crash */
        OK(P.awake && P.link == 3 && P.cap == 208 && Mark && E.saved.at_start && !E.saved.held_back && settings_same(&E.now, &calm));
        wild = calm; wild.volt = -50; P.locked = 0; engine_start(&E, &F, &Store, now);
        OK(engine_try(&E, &wild, 60) && engine_keep(&E, 1)); engine_start(&E, &F, &Store, now);
        OK(E.saved.held_back && !E.saved.at_start && stock() && !P.awake && !P.link);
        four.link = 5; OK(!engine_try(&E, &four, 60)); four.link = 2; OK(!engine_try(&E, &four, 60));
        P.refuse = "paw_pcie_gen"; OK(!engine_try(&E, &calm, 60) && P.cap == 227 && !P.awake);
    }

    /* profiles: one for every start, others for a while */
    {
        SETTINGS calm = {0, 0, 0, 208}, none = {0};
        calm.awake = 1;
        fresh(0);
        OK(!engine_start_with(&E, &none) && engine_start_with(&E, &calm) && stock() && E.saved.at_start && !E.saved.there);
        engine_finish(&E); engine_start(&E, &F, &Store, now);
        OK(P.awake && P.cap == 208);
        OK(engine_use(&E, &Fast) && P.used[0] == 2600 && !P.awake && !E.pending && E.saved.there && settings_same(&E.saved.start, &calm));
        engine_finish(&E); engine_start(&E, &F, &Store, now); /* the one for every start, not the last one */
        OK(P.awake && P.cap == 208 && P.used[0] == 2475);
        engine_use(&E, &Fast); engine_start(&E, &F, &Store, now); /* a crash with the fast one */
        OK(P.awake && P.cap == 208 && P.used[0] == 2475 && E.saved.at_start && !E.saved.held_back && E.note[0]);
        engine_use(&E, &Fast);
        OK(engine_try(&E, &Kept, 60) && !engine_use(&E, &calm) && engine_keep(&E, 0) && E.saved.at_start && settings_same(&E.saved.start, &calm));
        OK(engine_use(&E, &calm) && engine_try(&E, &Kept, 60) && engine_keep(&E, 0) && E.saved.at_start && settings_same(&E.saved.start, &calm));
        OK(engine_try(&E, &Fast, 60) && engine_keep(&E, 1) && settings_same(&E.saved.start, &Fast));
        P.refuse = "power_dpm_force_performance_level";
        OK(!engine_use(&E, &calm) && E.error[0] && settings_same(&E.saved.s, &Fast));
        P.refuse = NULL;
        fresh(0); engine_start_with(&E, &calm); engine_use(&E, &calm);
        OK(engine_stock(&E) && stock() && !E.saved.at_start);
    }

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

    makers_card();
    printf("%d checks, %d failed\n", Checks, Bad);
    return Bad != 0;
}
