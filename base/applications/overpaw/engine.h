/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The part that changes the card, with the safety net around it
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#pragma once
#include "card.h"

#define FAN_POINTS 8
#define VOLT_LOWEST (-150)
#define LONGEST_TRY 1800

enum { LEVEL_AUTO, LEVEL_HIGH, LEVEL_LOW };

/* 0 everywhere means: as the card came. */
typedef struct SETTINGS
{
    int core_max, mem_max; /* MHz */
    int volt;              /* millivolts, 0 or below: more is never allowed */
    int power;             /* W */
    int level;
    int fan_n;             /* 0: the card runs its fan itself */
    int fan[FAN_POINTS][2]; /* hotspot temperature, fan percent; rising */
    int awake;             /* 1: no deep sleep between two pictures (AMD calls that GFXOFF) */
    int link;              /* the highest PCI Express generation the card may use */
} SETTINGS;

/* rel: counted from what the card does by itself, as in "+100 MHz" or "-6 %"; stock is 0 then. */
typedef struct RANGE { int ok, lo, hi, stock, rel; } RANGE;

enum { FAN_NO, FAN_US, FAN_CARD }; /* who follows an own curve: nobody, this engine every second, the card itself */

typedef struct LIMITS
{
    RANGE core, mem, power;
    int volt, fan, level, unlocked;
    int idle, link; /* idle: the deep sleep can be switched; link: the highest generation card and slot can do */
} LIMITS;

typedef struct SAVED
{
    int there, at_start, held_back; /* held_back: the last run ended in a crash */
    SETTINGS s;     /* kept last */
    SETTINGS start; /* what comes at every start, if at_start; using another profile for a while doesn't change it */
} SAVED;

/* Where the engine remembers things. Everything returns 1 when it worked. */
typedef struct STORE
{
    int (*marked)(void *ctx);          /* is the "own settings are on" mark there? */
    int (*mark)(void *ctx, int on);    /* must be on the disk before it returns */
    int (*load)(void *ctx, SAVED *s);
    int (*save)(void *ctx, const SAVED *s);
    void *ctx;
} STORE;

typedef struct ENGINE
{
    const FILES *f;
    const STORE *store;
    double (*clock)(void);
    LIMITS limits;
    SETTINGS now, before, before_game;
    SAVED saved;
    int pending, in_game;
    double pending_end, fan_temp;
    int trouble; /* going back hasn't worked yet; tried again every second */
    int fan_taken, fan_misses, hold_mark, ticks;
    char error[256], note[256];
} ENGINE;

/* All of these return 1 when it worked; if not, e->error says why. */
void engine_start(ENGINE *e, const FILES *f, const STORE *store, double (*clock)(void));
int engine_try(ENGINE *e, const SETTINGS *s, int seconds);
int engine_keep(ENGINE *e, int at_start); /* at_start 0: what comes at every start stays as it was */
int engine_undo(ENGINE *e);
int engine_stock(ENGINE *e);
int engine_at_start(ENGINE *e, int on); /* on: the settings kept last */
int engine_start_with(ENGINE *e, const SETTINGS *s); /* a profile for every start; doesn't change the card now */
int engine_use(ENGINE *e, const SETTINGS *s); /* a profile, which was tried and kept before, so it stays at once */
/* A game's own set, and what ran before it. */
int engine_game(ENGINE *e, const SETTINGS *s);
int engine_game_over(ENGINE *e);
void engine_tick(ENGINE *e); /* once a second */
int engine_finish(ENGINE *e); /* before the program ends */

int settings_stock(const SETTINGS *s);
/* Only makes the card do less: less power, no deep sleep, a slower slot. A crash is no reason to take these away. */
int settings_gentle(const SETTINGS *s, const LIMITS *l);
int settings_same(const SETTINGS *a, const SETTINGS *b);
int settings_check(const SETTINGS *s, const LIMITS *l, char *why, int size);
double fan_at(const SETTINGS *s, double t);
