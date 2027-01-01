/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The 3D settings of NVIDIA's own driver: sync, frame limit, texture quality and so on
 * COPYRIGHT:   Copyright 2026-2027 Rune Paw
 *
 * NVIDIA's driver keeps them in a list of its own, in the "base profile" that counts for every game without a profile.
 * They are read and changed through NVAPI's DRS calls. Numbers and structures are written from NVIDIA's public
 * description (github.com/NVIDIA/nvapi, MIT), nothing of theirs is shipped.
 * Everything here runs in the thread that asks NVIDIA's driver (maker.c), which also catches its crashes.
 */
#include "overpaw.h"

/* ---- the settings ---- */

#define LIST(...) (const UINT[]){__VA_ARGS__}
#define NAMES(...) (const char *const[]){__VA_ARGS__}

const RULE Rules[] =
{
    {"G-SYNC", "The screen waits for the card instead of the other way round: smooth and never torn. Needs a screen that can do it.",
     0x1194F158, 0x1094F1F7, ALSO_SAME, 1, 3, NAMES("Off", "Full screen", "Windows too"), LIST(0, 1, 2)},
    {"VSync", "No torn pictures, at the price of a little lag. Fast drops the pictures that come too early.",
     0x00A879CF, 0, 0, 0x60925292, 4, NAMES("Game decides", "Off", "On", "Fast"), LIST(0x60925292, 0x08416747, 0x47814940, 0x18888888)},
    {"Frame limit", "More pictures than the screen can show only cost power and noise.",
     0x10835002, 0, 0, 0, 0, NULL, NULL, 30, 365},
    {"Low lag", "How many pictures the processor may prepare ahead. With 1, your click shows sooner.",
     0x007BA09E, 0, 0, 0, 4, NAMES("Game decides", "1", "2", "3"), LIST(0, 1, 2, 3)},
    {"Power", "Most speed keeps the clocks up all the time. That can help against stutter, and costs power.",
     0x1057EB71, 0, 0, 5, 3, NAMES("Normal", "Adaptive", "Most speed"), LIST(5, 0, 1)},
    {"Texture quality", "How carefully surfaces are drawn.",
     0x00CE2691, 0, 0, 0, 4, NAMES("Best", "Normal", "Faster", "Fastest"), LIST(0xfffffff6, 0, 10, 20)},
    {"Sharp at a slant", "Keeps floors and roads sharp in the distance (anisotropic filtering). Costs next to nothing today.",
     0x101E61A9, 0x10D2BB16, ALSO_ONE, 1, 5, NAMES("Game decides", "2x", "4x", "8x", "16x"), LIST(1, 2, 4, 8, 16)},
    {"Smooth edges", "Softens jagged edges in every game (FXAA). Makes small text a little blurry.",
     0x1074C972, 0, 0, 0, 2, NAMES("Off", "On"), LIST(0, 1)},
    {"Soft shadows", "Darkens corners and gaps, in games that this works for (ambient occlusion).",
     0x00667329, 0x00664339, ALSO_ONE, 0, 4, NAMES("Off", "Light", "Medium", "Strong"), LIST(0, 1, 2, 3)},
    {"Triple buffering", "Only for VSync in games that use OpenGL: fewer drops in speed.",
     0x20FDD1F9, 0, 0, 0, 2, NAMES("Off", "On"), LIST(0, 1)},
    {"Room for shaders", "How much of the disk the driver may use, so that games stutter less when they meet something new.",
     0x00AC8497, 0, 0, 0x4000, 3, NAMES("Normal", "100 GB", "No limit"), LIST(0x4000, 0x19000, 0xffffffff)},
};
C_ASSERT(sizeof(Rules) / sizeof(Rules[0]) == RULE_COUNT);

static UINT Now[RULE_COUNT];   /* what the driver said */
static UINT Want[RULE_COUNT];
static LONG Asked[RULE_COUNT]; /* 1: the person changed it, 2: back to normal */
static volatile LONG There, Trouble;

/* ---- NVAPI ---- */

typedef void *(*QUERY)(UINT);
typedef void *HAND;
typedef union { UINT number; struct { UINT size; BYTE data[4096]; } bytes; WCHAR text[2048]; } VALUE;
typedef struct { UINT version; WCHAR name[2048]; UINT id, type, place, as_shipped, shipped_known; VALUE shipped, now; } SETTING;
C_ASSERT(sizeof(SETTING) == 4 + 4096 + 20 + 2 * 4100);

#define NO_SUCH_SETTING -160
#define NOT_ALLOWED -137

typedef struct CALLS
{
    int (*open)(HAND *), (*close)(HAND), (*load)(HAND), (*save)(HAND), (*base)(HAND, HAND *);
    int (*get)(HAND, HAND, UINT, SETTING *), (*set)(HAND, HAND, SETTING *), (*normal)(HAND, HAND, UINT);
} CALLS;

static BOOL calls_find(CALLS *c, QUERY q)
{
    c->open = q(0x0694d52e);
    c->close = q(0xdad9cff8);
    c->load = q(0x375dbd6b);
    c->save = q(0xfcbc7e14);
    c->base = q(0xda8466a0);
    c->get = q(0x73bf8338);
    c->set = q(0x577dd202);
    c->normal = q(0x53f0381e);
    return c->open && c->close && c->load && c->save && c->base && c->get && c->set && c->normal;
}

static int put(CALLS *c, HAND s, HAND p, SETTING *x, UINT id, UINT v)
{
    ZeroMemory(x, sizeof(*x));
    x->version = sizeof(*x) | 1 << 16;
    x->id = id;
    x->now.number = v;
    return c->set(s, p, x);
}

static int normal(CALLS *c, HAND s, HAND p, UINT id)
{
    int got = c->normal(s, p, id);
    return got == NO_SUCH_SETTING ? 0 : got; /* it never was anything else */
}

/* Called once a second. Reads the list when something is to be done, and every ten seconds. */
void rules_work(void *(*query)(UINT))
{
    static int wait;
    CALLS c;
    HAND s = NULL, p = NULL;
    SETTING *x;
    int i, got, bad = 0;
    BOOL change = FALSE;

    for (i = 0; i < RULE_COUNT; i++)
        change |= Asked[i] != 0;
    if (!change && wait-- > 0)
        return;
    wait = 10;
    if (!calls_find(&c, query) || c.open(&s))
    {
        There = FALSE;
        return;
    }
    x = malloc(sizeof(*x));
    if (x && !c.load(s) && !c.base(s, &p))
    {
        for (i = 0; i < RULE_COUNT && change; i++)
        {
            const RULE *r = &Rules[i];
            LONG what = InterlockedExchange(&Asked[i], 0);
            UINT v = Want[i];
            if (!what)
                continue;
            /* What the driver came with is taken back instead of written down, so an update of the driver can change it. */
            if (what == 2 || v == r->stock)
            {
                got = normal(&c, s, p, r->id);
                if (!got && r->also)
                    got = normal(&c, s, p, r->also);
            }
            else
            {
                got = put(&c, s, p, x, r->id, v);
                if (!got && r->also)
                    got = put(&c, s, p, x, r->also, r->also_how == ALSO_SAME ? v : 1);
            }
            if (got)
                bad = got;
        }
        if (change && !bad)
            bad = c.save(s);
        if (change)
            Trouble = bad;
        /* After a failure the list in memory is not what counts. */
        if (bad)
            c.load(s), c.base(s, &p);
        for (i = 0; i < RULE_COUNT; i++)
        {
            ZeroMemory(x, sizeof(*x));
            x->version = sizeof(*x) | 1 << 16;
            got = c.get(s, p, Rules[i].id, x);
            if (!Asked[i])
                Now[i] = !got && !x->type ? x->now.number : Rules[i].stock;
        }
        There = TRUE;
    }
    else
        There = FALSE;
    free(x);
    c.close(s);
}

/* ---- for the window ---- */

BOOL rules_there(void)
{
    return There;
}

void rules_gone(void)
{
    There = FALSE;
    Trouble = 0;
}

UINT rule_now(int i)
{
    return Asked[i] == 1 ? Want[i] : Now[i];
}

void rule_set(int i, UINT v)
{
    Want[i] = v;
    Now[i] = v;
    InterlockedExchange(&Asked[i], 1);
}

void rules_normal(void)
{
    int i;
    for (i = 0; i < RULE_COUNT; i++)
    {
        Now[i] = Rules[i].stock;
        InterlockedExchange(&Asked[i], 2);
    }
}

const char *rules_trouble(void)
{
    return !Trouble ? NULL : Trouble == NOT_ALLOWED ? "NVIDIA's driver only takes this from an administrator. Nothing was changed."
         : "NVIDIA's driver didn't take the last change, so it stays as it was.";
}
