/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Pretend cards that answer like the real drivers, so nothing here
 *              has to be tried on somebody's own card first
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#pragma once
#include "card.h"

enum
{
    PRETEND_RX6800,     /* amdgpu: everything */
    PRETEND_GEFORCE,    /* nouveau up to the GTX 10 series: a few sensors, nothing to change */
    PRETEND_GEFORCE_GSP /* nouveau from the RTX 20 series on: nothing at all (Linux 7.x, 2026) */
};

typedef struct PRETEND
{
    int kind;
    double (*clock)(void);
    double load, last, began, hot, edge, memt;
    int edit[3], used[3]; /* core, memory, voltage: being edited, and in use */
    int cap, fan_mode, pwm, locked, awake, link;
    char level[16];
    /* for the tests */
    const char *refuse;
    int gone, writes;
} PRETEND;

void pretend_start(PRETEND *p, int kind, FILES *f, double (*clock)(void));
/* Would a real card of this sort miscalculate with these settings? */
int pretend_miscalculates(const PRETEND *p);
