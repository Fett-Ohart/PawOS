/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What Overpaw's window and its helper say to each other
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The helper (overpawhelper.exe) is a service. It alone changes real cards, and it puts them back when the window, a
 * driver's part or the helper itself crashes. One question, one answer, always these two structures.
 */
#pragma once
#include "engine.h"

#define HELPER_SERVICE L"OverpawHelper"
#define HELPER_PIPE    L"\\\\.\\pipe\\PawOS.OverpawHelper"
#define HELPER_BOOK    L"SOFTWARE\\PawOS\\Graphics\\Cards"
#define HELPER_TALK    3 /* goes up when a structure below changes */

enum { ASK_STATE, ASK_TRY, ASK_KEEP, ASK_UNDO, ASK_STOCK, ASK_GAME, ASK_GAME_OVER, ASK_AT_START, ASK_USE, ASK_START_WITH };

typedef struct ASK
{
    int size, talk, what;
    WCHAR card[32]; /* CARD.section */
    int number;     /* ASK_TRY: seconds; ASK_KEEP, ASK_AT_START: set on boot? */
    SETTINGS s;
} ASK;

typedef struct ANSWER
{
    int size, talk;
    int there, ok; /* there: the helper knows this card; ok: it did what was asked */
    int pending, in_game, trouble;
    double left;   /* seconds until a try goes back */
    LIMITS limits;
    SETTINGS now, before; /* before: what comes back if nobody keeps what is pending */
    SAVED saved;
    char error[256], note[256];
} ANSWER;

/* ---- hands.c: the maker's driver, dressed as the open driver's files, so the engine can work on it ---- */

typedef struct HANDS HANDS;
HANDS *hands_open(int vendor, int bus, FILES *f); /* NULL: the driver has nothing to offer */
void hands_close(HANDS *h);
