/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The 3D and screen settings of AMD's own driver: Anti-Lag, Chill, FreeSync and so on
 * COPYRIGHT:   Copyright 2026-2027 Rune Paw
 *
 * AMD's driver hands out objects for them through ADLX (amdadlx64.dll). Which call sits where is written from AMD's
 * public description (github.com/GPUOpen-LibrariesAndSDKs/ADLX, MIT), nothing of theirs is shipped.
 * One choice counts for all of AMD's cards (or screens) in this PC that can do it.
 * Everything here runs in the thread that asks AMD's driver (maker.c), which also catches its crashes.
 */
#include "overpaw.h"

#define NAMES(...) (const char *const[]){__VA_ARGS__}
#define LIST(...) (const UINT[]){__VA_ARGS__}

/* How the object of a setting is laid out */
enum { SWITCH, NUMBER, UPSCALE, CHILL, VSYNC, SLANT, MODES };
/* Who hands the object out: for a card, for the whole PC, or for a screen */
enum { CARD_SET, PC_SET, SCREEN_SET };

static const struct { int kind, of, slot, newest; } How[TWEAK_COUNT] =
{
    {SWITCH, SCREEN_SET, 9}, {SWITCH, CARD_SET, 3}, {CHILL, CARD_SET, 4}, {NUMBER, CARD_SET, 9}, {VSYNC, CARD_SET, 8}, {SWITCH, CARD_SET, 7},
    {UPSCALE, PC_SET, 14}, {SWITCH, PC_SET, 17, 1}, {NUMBER, CARD_SET, 5}, {NUMBER, CARD_SET, 6}, {SWITCH, CARD_SET, 18, 2}, {SLANT, CARD_SET, 12},
    {MODES, CARD_SET, 10}, {SWITCH, CARD_SET, 11}, {MODES, CARD_SET, 13}, {SWITCH, SCREEN_SET, 10}, {SWITCH, SCREEN_SET, 13},
};

#define OFF_ON 2, NAMES("Off", "On"), LIST(0, TWEAK_ON)
const TWEAK Tweaks[TWEAK_COUNT] =
{
    {"FreeSync", "The screen waits for the card instead of the other way round: smooth and never torn.", TWEAK_ON, OFF_ON},
    {"Anti-Lag", "Your click shows sooner, when the card has more to do than the processor.", 0, OFF_ON},
    {"Chill", "Draws fewer pictures while you hold still, to save power and noise.", 0, OFF_ON, "Holding still", "Moving", "FPS"},
    {"Frame limit", "More pictures than the screen can show only cost power and noise.", 0, OFF_ON, "At most", NULL, "FPS"},
    {"VSync", "No torn pictures, at the price of a little lag.", 1, 4, NAMES("Always off", "Game decides", "On, unless the game says no", "Always on"), LIST(0, 1, 2, 3)},
    {"Enhanced Sync", "VSync with less lag: pictures that come too early are dropped.", 0, OFF_ON},
    {"Super Resolution", "Games that run below the screen's size are made bigger and sharper. It works for games in full screen.", 0, OFF_ON, "Sharpness", NULL, "%"},
    {"Fluid Motion Frames", "The driver draws pictures in between, so motion looks smoother. Costs a little lag.", 0, OFF_ON},
    {"Boost", "Fewer pixels while you turn quickly, for more speed. Only some games can do it.", 0, OFF_ON, "Smallest size", NULL, "%"},
    {"Image sharpening", "Makes games look crisper.", 0, OFF_ON, "Sharpness", NULL, "%"},
    {"Sharpen the desktop too", "The same for videos and programs.", 0, OFF_ON},
    {"Sharp at a slant", "Keeps floors and roads sharp in the distance (anisotropic filtering). For older games.", 0, 5,
     NAMES("Game decides", "2x", "4x", "8x", "16x"), LIST(0, 2, 4, 8, 16)},
    {"Smooth edges", "Takes the steps out of slanted lines (anti-aliasing). For older games.", 0, 5,
     NAMES("Game decides", "Better than the game's", "2x", "4x", "8x"), LIST(0, 1 << 12, 2 << 12 | 2, 2 << 12 | 4, 2 << 12 | 8)},
    {"Smooth edges afterwards", "Softens jagged edges in every game (MLAA). Makes small text a little blurry.", 0, OFF_ON},
    {"Fine shapes", "How finely games may split up surfaces (tessellation). Less is faster.", 0, 6,
     NAMES("AMD decides", "Game decides", "Off", "8x", "16x", "64x"), LIST(0, 1 << 12, 2 << 12 | 1, 2 << 12 | 8, 2 << 12 | 16, 2 << 12 | 64)},
    {"Virtual Super Resolution", "Offers sizes above what the screen has; the card shrinks the picture. Looks finer, costs speed.", 0, OFF_ON},
    {"Whole pixels", "Old games are made bigger by 2, 3 or 4 exactly, so their pixels stay sharp (integer scaling).", 0, OFF_ON},
};

static TWEAKNOW Now[TWEAK_COUNT];
static UINT Want[TWEAK_COUNT];
static LONG Asked[TWEAK_COUNT];
static volatile LONG There, Trouble;

/* ---- AMD's objects: the first thing in each is the list of its calls ---- */

typedef void *OBJ;
typedef struct { int lo, hi, step; } SPAN;
#define CALL(o, slot) ((*(void ***)(o))[slot])
#define GOOD(got) ((UINT)(got) <= 2) /* done, it was so already, it had started already */

static HMODULE Dll;
static OBJ System, Services, Services2, Screens;
static int Newest;

static int ask(OBJ o, int slot, void *out) { return ((int (WINAPI *)(OBJ, void *))CALL(o, slot))(o, out); }
static int ask_for(OBJ o, int slot, OBJ what, OBJ *out) { return ((int (WINAPI *)(OBJ, OBJ, OBJ *))CALL(o, slot))(o, what, out); }
static int tell(OBJ o, int slot, int v) { return ((int (WINAPI *)(OBJ, int))CALL(o, slot))(o, v); }
static int tell_on(OBJ o, int slot, BOOL on) { return ((int (WINAPI *)(OBJ, BYTE))CALL(o, slot))(o, on ? 1 : 0); }
static BOOL yes(OBJ o, int slot) { BYTE b = 0; return GOOD(ask(o, slot, &b)) && b; }
static int number(OBJ o, int slot) { int v = 0; return GOOD(ask(o, slot, &v)) ? v : 0; }

static void drop(OBJ *o)
{
    if (*o)
        ((LONG (WINAPI *)(OBJ))CALL(*o, 1))(*o);
    *o = NULL;
}

static OBJ cast(OBJ o, const WCHAR *to)
{
    OBJ got = NULL;
    return GOOD(((int (WINAPI *)(OBJ, const WCHAR *, OBJ *))CALL(o, 2))(o, to, &got)) ? got : NULL;
}

/* ---- one setting of one card or screen ---- */

static void tweak_read(OBJ o, int i, TWEAKNOW *t)
{
    static const struct { int range, get; } at[] = {{0, 0}, {5, 6}, {6, 7}, {5, 6}};
    int kind = How[i].kind;
    SPAN r = {0, 0, 0};

    t->there = TRUE;
    if (kind <= CHILL)
    {
        t->v = yes(o, 4) ? TWEAK_ON : 0;
        if (kind != SWITCH && GOOD(ask(o, at[kind].range, &r)) && r.lo >= 0 && r.hi > r.lo && r.hi < 4096)
        {
            t->lo = r.lo, t->hi = r.hi, t->step = max(r.step, 1);
            t->v |= number(o, at[kind].get) & 4095;
            if (kind == CHILL)
                t->v |= (number(o, 7) & 4095) << 12;
        }
    }
    else if (kind == VSYNC)
        t->v = number(o, 5);
    else if (kind == SLANT)
        t->v = yes(o, 4) ? number(o, 5) : 0;
    else
    {
        int mode = number(o, 4);
        t->v = mode << 12 | (mode == 2 ? number(o, 5) & 4095 : 0);
    }
}

static int tweak_write(OBJ o, int i, UINT v)
{
    int got = 0, kind = How[i].kind, lo = v & 4095, hi = v >> 12 & 4095;
    BOOL on = (v & TWEAK_ON) != 0;

    switch (kind)
    {
        case SWITCH:
            return tell_on(o, 5, on);
        case NUMBER:
        case UPSCALE:
            got = tell_on(o, kind == NUMBER ? 7 : 5, on);
            return GOOD(got) && on && lo ? tell(o, 8, lo) : got;
        case CHILL:
            got = tell_on(o, 8, on);
            if (!GOOD(got) || !on || !lo || !hi)
                return got;
            /* The lower one never goes above the higher one, so the order matters. */
            if (lo > number(o, 7))
                return GOOD(got = tell(o, 10, hi)) ? tell(o, 9, lo) : got;
            return GOOD(got = tell(o, 9, lo)) ? tell(o, 10, hi) : got;
        case VSYNC:
            return tell(o, 6, v);
        case SLANT:
            got = tell_on(o, 6, v != 0);
            return GOOD(got) && v ? tell(o, 7, v) : got;
        default:
        {
            int mode = How[i].slot == 10 ? 7 : 6; /* smooth edges has one more question before its orders */
            got = tell(o, mode, hi);
            return GOOD(got) && hi == 2 ? tell(o, mode + 1, lo) : got;
        }
    }
}

/* One setting of every card or screen: changes it when it's asked, and says how it is at the first that can do it. */
static int tweak_work(OBJ list, int i, BOOL change, UINT v, TWEAKNOW *t)
{
    OBJ from = How[i].of == SCREEN_SET ? Screens : Services2 ? Services2 : Services;
    int k, got = 0, bad = 0, n = How[i].of == PC_SET ? 1 : list ? (int)((UINT (WINAPI *)(OBJ))CALL(list, 3))(list) : 0;

    for (k = 0; k < n && k < 16 && from && How[i].newest <= Newest; k++)
    {
        OBJ one = NULL, o = NULL;
        if (How[i].of == PC_SET)
            got = ask(from, How[i].slot, &o);
        else if (GOOD(((int (WINAPI *)(OBJ, UINT, OBJ *))CALL(list, 11))(list, k, &one)) && one)
            got = ask_for(from, How[i].slot, one, &o);
        if (GOOD(got) && o && yes(o, 3))
        {
            if (change && !GOOD(got = tweak_write(o, i, v)))
                bad = got;
            if (!t->there)
                tweak_read(o, i, t);
        }
        drop(&o);
        drop(&one);
    }
    return bad;
}

/* ---- called from maker.c ---- */

void tweaks_open(void)
{
    int (*start)(ULONGLONG, OBJ *), (*version)(ULONGLONG *);
    ULONGLONG v = 0;

    There = FALSE;
    Dll = maker_library(sizeof(void *) == 8 ? L"amdadlx64.dll" : L"amdadlx32.dll", VENDOR_AMD);
    if (!Dll)
        return;
    start = (void *)GetProcAddress(Dll, "ADLXInitialize");
    version = (void *)GetProcAddress(Dll, "ADLXQueryFullVersion");
    /* It wants to hear which version we were made for; its own is always right, we ask for newer parts one by one. */
    if (!start || !version || !GOOD(version(&v)) || !GOOD(start(v, &System)) || !System)
    {
        System = NULL;
        return;
    }
    if (!GOOD(ask(System, 7, &Services)))
        Services = NULL;
    if (!GOOD(ask(System, 3, &Screens)))
        Screens = NULL;
    Newest = 0;
    if (Services && (Services2 = cast(Services, L"IADLX3DSettingsServices2")) != NULL)
        Newest = 2;
    else if (Services && (Services2 = cast(Services, L"IADLX3DSettingsServices1")) != NULL)
        Newest = 1;
}

void tweaks_close(void)
{
    int (*end)(void) = Dll ? (void *)GetProcAddress(Dll, "ADLXTerminate") : NULL;

    There = FALSE;
    drop(&Services2);
    drop(&Services);
    drop(&Screens);
    if (System && end)
        end();
    System = NULL;
    if (Dll)
        FreeLibrary(Dll);
    Dll = NULL;
}

void tweaks_gone(void)
{
    There = FALSE;
}

/* Called once a second. Asks the driver when something is to be done, and every ten seconds. */
void tweaks_work(void)
{
    static int wait;
    OBJ cards = NULL, screens = NULL;
    BOOL change = FALSE;
    int i, got, bad = 0, any = 0;

    for (i = 0; i < TWEAK_COUNT; i++)
        change |= Asked[i] != 0;
    if (!System || (!change && wait-- > 0))
        return;
    wait = 10;
    if (!GOOD(ask(System, 1, &cards)))
        cards = NULL;
    if (!Screens || !GOOD(ask(Screens, 4, &screens)))
        screens = NULL;
    for (i = 0; i < TWEAK_COUNT && change; i++)
    {
        TWEAKNOW t = {0};
        if (InterlockedExchange(&Asked[i], 0) && (got = tweak_work(How[i].of == SCREEN_SET ? screens : cards, i, TRUE, Want[i], &t)))
            bad = got;
    }
    if (change)
        Trouble = bad;
    /* Some switch others off (Chill and Anti-Lag), so all of them are read again. */
    for (i = 0; i < TWEAK_COUNT; i++)
    {
        TWEAKNOW t = {0};
        tweak_work(How[i].of == SCREEN_SET ? screens : cards, i, FALSE, 0, &t);
        any |= t.there;
        if (!Asked[i])
            Now[i] = t;
    }
    drop(&screens);
    drop(&cards);
    There = any;
}

/* ---- for the window ---- */

BOOL tweaks_there(void)
{
    return There;
}

TWEAKNOW tweak_now(int i)
{
    TWEAKNOW t = Now[i];
    if (Asked[i])
        t.v = Want[i];
    return t;
}

void tweak_set(int i, UINT v)
{
    Want[i] = v;
    Now[i].v = v;
    InterlockedExchange(&Asked[i], 1);
}

void tweaks_normal(void)
{
    int i;
    for (i = 0; i < TWEAK_COUNT; i++)
        if (Now[i].there)
            tweak_set(i, Tweaks[i].stock);
}

const char *tweaks_trouble(void)
{
    return Trouble ? "AMD's driver didn't take the last change. What you see is what it says now." : NULL;
}
