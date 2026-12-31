/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reading the drivers' files
 *              Formats: docs.kernel.org/gpu/amdgpu/thermal.html and
 *              docs.kernel.org/driver-api/thermal/nouveau_thermal.html
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "card.h"

int card_text(const FILES *f, const char *name, char *buf, int size)
{
    int n = f->read(f->ctx, name, buf, size - 1);
    if (n < 0)
    {
        buf[0] = 0;
        return 0;
    }
    buf[n] = 0;
    return 1;
}

double card_number(const FILES *f, const char *name)
{
    char buf[64], *end;
    double v;
    if (!card_text(f, name, buf, sizeof(buf)))
        return NONE;
    v = strtod(buf, &end);
    return end == buf ? NONE : v;
}

int card_vendor(const FILES *f)
{
    char buf[32];
    return card_text(f, "vendor", buf, sizeof(buf)) ? (int)strtol(buf, NULL, 16) : 0;
}

static double part(const FILES *f, const char *name, double by)
{
    double v = card_number(f, name);
    return HAVE(v) ? v / by : NONE;
}

void card_read(const FILES *f, READING *r)
{
    char buf[1024], *line;
    double pwm, full;

    r->edge = part(f, "hwmon/temp1_input", 1e3);
    r->hotspot = part(f, "hwmon/temp2_input", 1e3);
    r->memtemp = part(f, "hwmon/temp3_input", 1e3);
    r->hotspot_limit = part(f, "hwmon/temp2_crit", 1e3);
    r->core = part(f, "hwmon/freq1_input", 1e6);
    r->mem = part(f, "hwmon/freq2_input", 1e6);
    r->busy = card_number(f, "gpu_busy_percent");
    /* Newer cards only have the second one. */
    r->power = part(f, "hwmon/power1_average", 1e6);
    if (!HAVE(r->power))
        r->power = part(f, "hwmon/power1_input", 1e6);
    r->power_cap = part(f, "hwmon/power1_cap", 1e6);
    r->volts = card_number(f, "hwmon/in0_input");
    r->fan_rpm = card_number(f, "hwmon/fan1_input");
    pwm = card_number(f, "hwmon/pwm1");
    /* amdgpu counts the fan to 255 and says so; nouveau counts in percent. */
    full = card_number(f, "hwmon/pwm1_max");
    if (!HAVE(full) || full <= 0)
        full = card_vendor(f) == VENDOR_AMD ? 255 : 100;
    r->fan_pct = HAVE(pwm) ? pwm * 100 / full : NONE;
    r->vram_used = part(f, "mem_info_vram_used", 1073741824.0);
    r->vram_total = part(f, "mem_info_vram_total", 1073741824.0);

    /* "3: 1000Mhz *": the highest step is the card's full memory speed. */
    r->memtop = NONE;
    if (card_text(f, "pp_dpm_mclk", buf, sizeof(buf)))
    {
        for (line = buf; line && *line; line = strchr(line, '\n'), line = line ? line + 1 : NULL)
        {
            int step, mhz;
            if (sscanf(line, "%d: %d", &step, &mhz) == 2 && mhz > r->memtop)
                r->memtop = mhz;
        }
    }
}

void card_table(const char *text, TABLE *t)
{
    char line[96], section[32] = "";
    int a, b;

    memset(t, 0, sizeof(*t));
    while (*text)
    {
        size_t n = strcspn(text, "\n"), k = n < sizeof(line) - 1 ? n : sizeof(line) - 1;
        memcpy(line, text, k);
        line[k] = 0;
        text += n + (text[n] == '\n');

        if (!strncmp(line, "OD_", 3))
        {
            t->there = 1;
            sscanf(line, "%31[^: ]", section);
        }
        /*
         * "1:" is the highest speed. Older cards list a voltage with each step
         * and want it back with it; those are left alone.
         */
        else if (!strcmp(section, "OD_SCLK") && !strstr(line, "mV") && sscanf(line, "1: %d", &a) == 1)
            t->core_max = a, t->has_core = 1;
        else if (!strcmp(section, "OD_MCLK") && !strstr(line, "mV") && sscanf(line, "1: %d", &a) == 1)
            t->mem_max = a, t->has_mem = 1;
        else if (!strcmp(section, "OD_VDDGFX_OFFSET") && sscanf(line, "%d", &a) == 1)
            t->offset = a, t->has_offset = 1;
        else if (!strcmp(section, "OD_RANGE") && sscanf(line, "SCLK: %d%*[MmHhz] %d", &a, &b) == 2)
            t->core_lo = a, t->core_hi = b, t->has_core_range = 1;
        else if (!strcmp(section, "OD_RANGE") && sscanf(line, "MCLK: %d%*[MmHhz] %d", &a, &b) == 2)
            t->mem_lo = a, t->mem_hi = b, t->has_mem_range = 1;
    }
}
