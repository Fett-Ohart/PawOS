/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Cards that run on AMD's or NVIDIA's own driver, and the apps that come with it
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#pragma once

/* ---- driver.c: which driver runs a card ---- */

enum
{
    DRIVER_NONE,   /* nothing but the plain screen driver */
    DRIVER_OURS,   /* the open Linux driver inside PawOS */
    DRIVER_MAKER,  /* the maker's own, and it runs */
    DRIVER_ASLEEP  /* the maker's own is installed, but doesn't run */
};

typedef struct FOUND
{
    int vendor, device, revision, bus, driver;
    BOOL inside; /* sits in the processor */
    int problem; /* PawOS's number for why it doesn't run, or 0 */
    BOOL fresh;  /* installed since PawOS was started */
    char name[96], version[32], date[32];
    WCHAR service[64];
} FOUND;

#define MAX_FOUND 8
extern FOUND Found[MAX_FOUND];
extern int FoundCount;

BOOL drivers_look(void);               /* TRUE when something has changed since the last look */
BOOL drivers_waking(void);             /* PawOS is still starting the open drivers, so nothing is wrong yet */
const char *maker_name(int vendor);    /* "AMD", "NVIDIA", "Intel" */
/* The name people know, and whether it sits in the processor. Never empty. */
const char *card_title(int vendor, int device, int revision, int bus, BOOL *inside);
struct pawdoor_info;
HANDLE door_open(int number, DWORD access); /* INVALID_HANDLE_VALUE: no such card */
BOOL door_info(HANDLE door, struct pawdoor_info *d); /* which card an open driver runs (pawcard.h) */
HMODULE maker_library(const WCHAR *name, int vendor); /* a file that the maker's driver brought, or NULL */
void card_section(WCHAR *section, const FILES *f, int number);
#define MAKER_SECTION L"Maker%04x %d" /* vendor, bus */

/* ---- maker.c: what the maker's driver tells ---- */

typedef struct FACT { char name[44], value[84]; } FACT;
#define MAX_FACTS 72

typedef struct TOLD
{
    int bus;    /* on which PCI bus the card sits */
    BOOL fresh; /* the driver answered at the last try */
    READING r;
    int count;
    FACT facts[MAX_FACTS];
} TOLD;

void maker_start(int vendor);
void maker_stop(void);
BOOL maker_told(int vendor, int bus, TOLD *t); /* FALSE while there is no answer yet */
const char *maker_state(int vendor);           /* why there is no answer, in plain words, or "" */

/* ---- rules.c: the 3D settings of NVIDIA's own driver, for every game ---- */

enum { ALSO_SAME = 1, ALSO_ONE }; /* a second setting that goes along: the same number, or 1 for "on" */

typedef struct RULE
{
    const char *name, *what;
    UINT id, also;
    int also_how;
    UINT stock; /* without a choice of the person */
    int n;      /* choices, or 0: a number from lo to hi, and 0 for none */
    const char *const *names;
    const UINT *values;
    int lo, hi;
} RULE;

#define RULE_COUNT 11
extern const RULE Rules[RULE_COUNT];

void rules_work(void *(*query)(UINT)); /* in the thread that talks to the driver */
void rules_gone(void);
BOOL rules_there(void);
UINT rule_now(int i);
void rule_set(int i, UINT v);
void rules_normal(void);
const char *rules_trouble(void); /* why the last change failed, or NULL */

/* ---- radeon.c: the 3D and screen settings of AMD's own driver ---- */

#define TWEAK_ON (1u << 24) /* with a number in the lower 12 bits, and Chill's second one in the next 12 */

typedef struct TWEAK
{
    const char *name, *what;
    UINT stock;
    int n;
    const char *const *names;
    const UINT *values;
    const char *number, *number2, *unit; /* what the sliders under it mean, or NULL */
} TWEAK;
typedef struct TWEAKNOW { BOOL there; UINT v; int lo, hi, step; } TWEAKNOW;

#define TWEAK_COUNT 17
extern const TWEAK Tweaks[TWEAK_COUNT];

void tweaks_open(void);  /* these four in the thread that talks to the driver */
void tweaks_work(void);
void tweaks_close(void);
void tweaks_gone(void);
BOOL tweaks_there(void);
TWEAKNOW tweak_now(int i);
void tweak_set(int i, UINT v);
void tweaks_normal(void);
const char *tweaks_trouble(void);

/* ---- makerapp.c: the app that comes with the maker's driver ---- */

typedef struct MAKERAPP
{
    int vendor;
    const char *name;
    WCHAR exe[MAX_PATH];
    BOOL there;
    int on;      /* the person wants it: Overpaw keeps its paws off that maker's cards */
    BOOL failed; /* couldn't be switched off, most likely no administrator */
} MAKERAPP;

extern MAKERAPP Apps[2];
MAKERAPP *app_new(void);               /* looks, switches off what nobody asked for; the app that needs a note, or NULL */
MAKERAPP *app_in_charge(int vendor);   /* the app the person switched on, or NULL; vendor 0: any */
BOOL app_switch(MAKERAPP *a, BOOL on);
void app_open(const MAKERAPP *a);
const char *app_driver_words(const MAKERAPP *a); /* is the driver that came with the app in use? After drivers_look */
int app_check(void);                   /* overpaw /check: once at every logon */
int app_note(HINSTANCE inst);          /* overpaw /note: says what has just been switched off */

/* The words of the box, all in one place (decided 2026-12-31). */
#define APP_OFF_HEAD  "We switched off the extra app that came with your graphics driver"
/* After one sentence about the driver (app_driver_words). */
#define APP_OFF_WORDS "We switched the app off because it is full of ads, bloatware, tracking and privacy problems.*"
#define APP_OFF_STAR  "* That's our opinion, even if a great many people share it. If you still want to use it, we respect that, and Overpaw will step aside."
/* What the app collects: only what the maker's own page says, read on 2026-12-31. Check the page before changing a word. */
#define AMD_SAYS      "What AMD says itself: its User Experience Program collects, only if you agree, your language and country, your PC's hardware, the games you " \
                      "play, the features and programs you use and for how long, and crashes."
#define AMD_PAGE      L"https://www.amd.com/en/legal/privacy/user-experience-program.html"
#define NVIDIA_SAYS   "What NVIDIA says itself, about GeForce Experience: it needs to know your PC's hardware, your software for gaming and content creation, which " \
                      "features you use, and your region. Recommendations and error logs only if you agree."
#define NVIDIA_PAGE   L"https://www.nvidia.com/en-us/privacy-center/"
/* The short note when it happens; %s is the app's name. */
#define APP_NOTE_HEAD "%s is installed, but switched off"
#define APP_NOTE      "Click here to see why we switched the app off, and to turn it on if you want it."
