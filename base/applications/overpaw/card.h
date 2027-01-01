/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the open graphics drivers show and accept
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#pragma once

/* No windows.h in card, pretend and engine: tests/test.c runs them on any computer. */

#define NONE (-1e18) /* "the card doesn't say"; numbers may be below 0 */
#define HAVE(v) ((v) > -1e17)

/*
 * The card's files, under the names the Linux driver gives them (amdgpu, nouveau):
 * "gpu_busy_percent" in the card's device folder, "hwmon/temp2_input" in its
 * sensor folder. The real card and the pretend one both answer to this.
 * Nothing here asks "which maker?" to decide what to show: a file that is there
 * is a feature, a file that isn't there is not.
 */
typedef struct FILES
{
    int (*read)(void *ctx, const char *name, char *buf, int size); /* length, or -1 */
    int (*write)(void *ctx, const char *name, const char *text);   /* 1 = taken */
    void *ctx;
} FILES;

#define VENDOR_AMD 0x1002
#define VENDOR_NVIDIA 0x10de
#define VENDOR_INTEL 0x8086

int card_vendor(const FILES *f);
int card_text(const FILES *f, const char *name, char *buf, int size);
double card_number(const FILES *f, const char *name);

typedef struct READING
{
    double edge, hotspot, memtemp, hotspot_limit; /* degrees C */
    double core, mem, memtop;                     /* MHz */
    double busy;                                  /* percent */
    double power, power_cap;                      /* W */
    double volts;                                 /* mV */
    double fan_rpm, fan_pct;
    double vram_used, vram_total;                 /* GB */
} READING;

void card_read(const FILES *f, READING *r);

typedef struct TABLE
{
    int there; /* the driver's tuning table is switched on */
    int core_max, mem_max, core_lo, core_hi, mem_lo, mem_hi, offset;
    int has_core, has_mem, has_core_range, has_mem_range, has_offset;
} TABLE;

void card_table(const char *text, TABLE *t);
