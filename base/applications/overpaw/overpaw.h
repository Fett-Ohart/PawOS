/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the parts of the window share
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#pragma once

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winioctl.h>
#include <winreg.h>
#include <wingdi.h>
#include <winnls.h>
#include <winuser.h>
#include <shellapi.h>
#include <objbase.h>
#include <shlobj.h>
#include <commdlg.h>

#include "card.h"
#include "draw.h"
#include "engine.h"
#include "maker.h"
#include "pretend.h"
#include "resource.h"

#define VERSION "0.2"

/* The same order as PICS in res/make_res.py. */
enum { PIC_ORB, PIC_GAMES, PIC_CHART, PIC_GEAR, PIC_RADAR, PIC_CARD, PIC_COMPUTER, PIC_CAMERA, PIC_KEY, PIC_CHIP, PIC_CLOCK, PIC_FILM, PIC_MOON, PIC_SHIELD, PIC_COUNT };
#define PIC_SIZE 80

/* ---- cards.c: the cards in this PC, and what they said lately ---- */

enum { M_TEMP, M_MEMTEMP, M_BUSY, M_POWER, M_CORE, M_MEM, M_FAN, M_VRAM, M_VOLT, M_CPU, M_RAM, M_COUNT };
#define HISTORY 600 /* seconds */
#define MAX_CARDS 4

typedef struct EYES EYES;
typedef struct CARD
{
    char name[64];
    BOOL pretend, maker; /* maker: runs on AMD's or NVIDIA's own driver */
    BOOL helped;         /* a real card that the helper can change */
    int vendor, bus;
    BOOL inside;         /* in the processor, not a card of its own */
    HANDLE device;
    FILES files;
    STORE store;
    ENGINE engine; /* a real card's is a copy of the one in the helper, see link.c */
    PRETEND p;
    EYES *eyes;    /* a real card on an open driver: who reads it, see cards.c */
    BOOL seen;     /* it has been read once */
    READING r;
    TOLD told; /* maker: everything else that driver says */
    WCHAR section[32];
} CARD;

typedef struct METRIC
{
    const char *name, *unit, *digits;
    const COLOR *col;
} METRIC;
extern const METRIC Metrics[M_COUNT];

extern CARD Cards[MAX_CARDS];
extern int CardCount, CardNow; /* CardNow is -1 without a card */
extern float History[M_COUNT][HISTORY]; /* of the card on show; newest last, NONE = not known */
#define THE_CARD (CardNow < 0 ? NULL : &Cards[CardNow])

void cards_start(BOOL pretend);
void cards_show(int i);
void cards_tick(void);
BOOL cards_again(void); /* looks for other cards and drivers; TRUE when something has changed */
/* The person uses the maker's app, and there is no other card to look after: Overpaw does nothing at all. */
extern BOOL Aside;
void cards_finish(void);
double metric_now(int m);
double metric_top(int m); /* the top of its graph */
/* May settings of this card be tried? If not, `why` says why. */
BOOL card_tunable(const CARD *c, const char **why);
double seconds(void);

/* ---- link.c: changing a card, here or through the helper; like the engine_* functions ---- */

int tune_try(CARD *c, const SETTINGS *s, int length);
int tune_keep(CARD *c, int at_start);
int tune_at_start(CARD *c, int on); /* "Set on boot" */
int tune_use(CARD *c, const SETTINGS *s); /* a saved profile, now */
int tune_start_with(CARD *c, const SETTINGS *s); /* a saved profile, at every start */
int tune_undo(CARD *c);
int tune_stock(CARD *c);
int tune_game(CARD *c, const SETTINGS *s);
int tune_game_over(CARD *c);
void tune_tick(CARD *c); /* once a second */
const char *link_why(void); /* why the helper can't be used */
void link_close(void);

typedef struct TEST
{
    BOOL on, trying; /* trying: new settings are on trial */
    double end;
    int length;
    float hottest;
    char result[200];
    BOOL good;
} TEST;
extern TEST Test;
void test_start(int length, const SETTINGS *trying);
void test_stop(const char *result, BOOL good);

/* ---- games.c: settings, for everything and for each game ---- */

typedef struct LOOKS
{
    int auto_fsr;    /* 0 off, 1 quality, 2 balanced, 3 speed */
    int sharpen;     /* percent, 0 = off */
    int fps_limit;   /* 0 = none */
    int low_lag, calm, vsync, whole_pixels;
} LOOKS;

typedef struct GAME
{
    char name[64];
    WCHAR path[MAX_PATH];
    BOOL own;     /* own looks instead of the ones for everything */
    LOOKS looks;
    int set;      /* 0 none, else 1 + number of the saved profile */
    DWORD played; /* seconds */
    BOOL running;
} GAME;

#define MAX_GAMES 64
#define MAX_SETS 8 /* the window calls them profiles */
typedef struct TUNESET { char name[32]; SETTINGS s; } TUNESET;

extern GAME Games[MAX_GAMES];
extern int GameCount;
extern TUNESET Sets[MAX_SETS]; /* of the card on show */
extern int SetCount;
extern LOOKS Looks;
extern struct OPTIONS { int overlay, tray, log, adaptive, tenbit, scaling; } Options;

void settings_load(void);
void settings_save(void);
void sets_load(void);
BOOL sets_add(const char *name, const SETTINGS *s); /* a name that is there already gets the new settings */
BOOL set_starts(int i); /* does this one come at every start? */
int set_at_start(void);   /* which one does, or -1 */
void sets_remove(int i);
BOOL game_add(const WCHAR *path);
void game_remove(int i);
BOOL game_play(int i);
void games_tick(int second);
int ini_int(const WCHAR *section, const WCHAR *key, int other);
BOOL ini_put(const WCHAR *section, const WCHAR *key, int v);
BOOL ini_text(const WCHAR *section, const WCHAR *key, const WCHAR *v);
BOOL ini_flush(void);
extern BOOL CanSave; /* FALSE on the read-only live disc */
void settings_to_ini(const WCHAR *section, const SETTINGS *s);
void settings_from_ini(const WCHAR *section, SETTINGS *s);

/* ---- system.c: what PawOS itself can do today ---- */

typedef struct MODE { int w, h, hz; } MODE;
extern MODE Modes[200];
extern int ModeCount;
extern MODE ModeNow;
extern double ModeBack; /* when the old picture size comes back by itself, or 0 */

void modes_load(void);
BOOL mode_try(const MODE *m);
void mode_keep(void);
void mode_back(void);
double cpu_busy(void);
void pc_describe(char *cpu, char *ram, char *adapter, char *driver, int size);
int memory_speed(char *board, int size); /* MT/s the PC's memory runs at, 0 = not known; and who made the mainboard */
BOOL screenshot(char *said, int size);
BOOL own_folder(WCHAR *path, const WCHAR *file, int csidl);
void log_line(void);
void log_stop(void);

/* ---- ui.c: buttons and sliders ---- */

typedef struct UI
{
    CANVAS *c;
    float mx, my;
    BOOL down, pressed, released;
    int key;          /* a key for the control in focus */
    int count, hot, active, focus; /* controls are counted while a page is drawn */
    BOOL show_focus, enabled, changed;
    float left, top, width, y; /* where the page goes on */
    float focus_y, focus_h;
    BOOL typing;
} UI;
extern UI Ui;

/* Every color of the window. They come from the look that PawOS wears (media/pawos/STYLE.md). */
typedef struct SKIN
{
    COLOR face, page;     /* the window; graphs and fields */
    COLOR text, dim, off; /* words, second lines, what can't be used */
    COLOR line, heading;
    COLOR accent, on_accent;
    COLOR pick, on_pick;  /* the page on show */
    COLOR warn, bad, info;
} SKIN;
extern SKIN Skin;
/* The same color, but the window shows through: 0 to 255. */
#define TINT(col, alpha) (((col) & 0xffffff) | (COLOR)(alpha) << 24)
float skin_load(HWND hwnd); /* returns pixels in a point */

enum { PLAIN, MAIN, ON };
const char *f(const char *format, ...); /* a few short-lived texts */
BOOL ui_hit(float x, float y, float w, float h, int *id);
BOOL ui_button(float x, float y, float w, const char *text, int kind);
float ui_button_width(const char *text);
BOOL ui_nav(float x, float y, float w, float h, int pic, const char *text, BOOL on);
BOOL ui_switch(float x, float y, int *on);
BOOL ui_slider(float x, float y, float w, int *v, int lo, int hi, int step);
int ui_choice(float x, float y, const char *const *names, int n, int now);
void ui_heading(const char *text);
void ui_words(const char *text, COLOR col);
void ui_note(const char *title, const char *text, COLOR col);

/* ---- pages.c and main.c ---- */

enum { PAGE_HOME, PAGE_GAMES, PAGE_LIVE, PAGE_TUNING, PAGE_TESTING, PAGE_GRAPHICS, PAGE_DISPLAY, PAGE_CAPTURE, PAGE_SETTINGS, PAGE_COUNT };
void page_aside(void);
extern int Page;
extern HWND Window;
extern char Said[200]; /* one line about what just happened */
extern double SaidUntil;
void say(const char *format, ...);
void page_draw(int page);
const char *card_place(const CARD *c); /* "in the processor", "extra card", or "" when there is only one */
void page_typed(WCHAR ch);
#define WM_ADDGAME (WM_APP + 2)
#define WM_APPSWITCH (WM_APP + 3)
void game_ask(void);
void overlay_draw(CANVAS *c);
void overlay_show(BOOL on);
extern const char *const PageNames[PAGE_COUNT];
