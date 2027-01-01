/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The pretend card
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pretend.h"

static const int Stock[3] = {2475, 1000, 0};

static double clamp(double v, double lo, double hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static int core(const PRETEND *p)
{
    if (!strcmp(p->level, "low"))
        return 500;
    if (p->load < 0.1)
        return 25 + (int)(p->load * 900);
    return (int)(p->used[0] * (0.90 + 0.05 * p->load) * pow(clamp(p->cap / 227.0, 0.8, 1.03), 0.4));
}

static int mem(const PRETEND *p)
{
    if (!strcmp(p->level, "low") || (p->load < 0.1 && strcmp(p->level, "high")))
        return 96;
    return p->used[1];
}

static double power(const PRETEND *p)
{
    double volts = 1.0 + p->used[2] / 1000.0;
    double w = 18.0 + p->load * 215.0 * (core(p) / 2350.0) * volts * volts;
    return w > p->cap ? p->cap : w;
}

static double wave(const PRETEND *p, double speed, double size)
{
    double t = p->last - p->began;
    return (sin(t * speed) + sin(t * speed * 2.7) * 0.5) * size * (p->load > 0.1 ? p->load : 0.1);
}

static void step(PRETEND *p)
{
    double now = p->clock(), dt = now - p->last, k, goal;
    if (dt < 0.05)
        return;
    p->last = now;
    if (p->fan_mode == 2)
        p->pwm = p->hot < 58 ? 0 : (int)(clamp((p->hot - 55) * 2.4, 18, 90) * 2.55);
    goal = 34 + power(p) * 0.34 - p->pwm / 255.0 * 24;
    k = dt / 9 > 1 ? 1 : dt / 9;
    p->hot += (goal + power(p) * 0.05 - p->hot) * k;
    p->edge += (goal - p->edge) * k;
    p->memt += (goal + 4 - p->memt) * k * 0.7;
}

static int answer(char *buf, int size, double v)
{
    char t[32];
    int n = sprintf(t, "%.0f\n", v);
    if (n > size)
        return -1;
    memcpy(buf, t, n);
    return n;
}

static int pretend_read(void *ctx, const char *name, char *buf, int size)
{
    PRETEND *p = ctx;
    char t[400];
    int n;

    if (p->gone)
        return -1;
    step(p);
#define IS(s) (!strcmp(name, s))
    if (p->kind != PRETEND_RX6800)
    {
        if (IS("vendor"))
        {
            memcpy(buf, "0x10de\n", 7);
            return 7;
        }
        if (p->kind == PRETEND_GEFORCE_GSP)
            return -1;
        if (IS("hwmon/power1_input")) return answer(buf, size, clamp(power(p) * 0.7 + wave(p, 1.7, 3), 5, 200) * 1e6);
        if (IS("hwmon/pwm1")) return answer(buf, size, p->pwm / 2.55);
        if (!IS("hwmon/temp1_input") && !IS("hwmon/fan1_input") && !IS("hwmon/in0_input") && !IS("hwmon/pwm1_enable"))
            return -1;
    }
    if (IS("vendor"))
    {
        memcpy(buf, "0x1002\n", 7);
        return 7;
    }
    if (IS("gpu_busy_percent")) return answer(buf, size, floor(clamp(p->load * 100 + wave(p, 1.3, 2), 0, 99)));
    if (IS("mem_info_vram_total")) return answer(buf, size, 17179869184.0);
    if (IS("mem_info_vram_used")) return answer(buf, size, 1.4e9 + 6.2e9 * p->load);
    if (IS("hwmon/temp1_input")) return answer(buf, size, (p->edge + wave(p, 0.4, 0.4)) * 1e3);
    if (IS("hwmon/temp2_input")) return answer(buf, size, (p->hot + wave(p, 0.6, 0.9)) * 1e3);
    if (IS("hwmon/temp3_input")) return answer(buf, size, floor(p->memt / 2 + 0.5) * 2e3);
    if (IS("hwmon/temp2_crit")) return answer(buf, size, 110000);
    if (IS("hwmon/freq1_input")) return answer(buf, size, floor(core(p) + wave(p, 2.1, 14)) * 1e6);
    if (IS("hwmon/freq2_input")) return answer(buf, size, mem(p) * 1e6);
    if (IS("hwmon/power1_average")) return answer(buf, size, clamp(power(p) + wave(p, 1.7, 3), 5, p->cap) * 1e6);
    if (IS("hwmon/power1_cap")) return answer(buf, size, p->cap * 1e6);
    if (IS("hwmon/power1_cap_default")) return answer(buf, size, 227e6);
    if (IS("hwmon/power1_cap_min")) return answer(buf, size, 208e6);
    if (IS("hwmon/power1_cap_max")) return answer(buf, size, p->locked ? 227e6 : 261e6);
    if (IS("hwmon/in0_input")) return answer(buf, size, 760 + floor(330 * p->load) + p->used[2]);
    if (IS("hwmon/fan1_input")) return answer(buf, size, p->pwm * 3300 / 255);
    if (IS("hwmon/pwm1")) return answer(buf, size, p->pwm);
    if (IS("hwmon/pwm1_max")) return answer(buf, size, 255);
    if (IS("hwmon/pwm1_enable")) return answer(buf, size, p->fan_mode);

    if (IS("paw_idle_sleep")) return answer(buf, size, !p->awake);

    if (IS("paw_pcie_gen"))
        n = sprintf(t, "%d 4 %d\n", p->link ? p->link : 4, p->link);
    else if (IS("pp_od_clk_voltage") && !p->locked)
        n = sprintf(t, "OD_SCLK:\n0: 500Mhz\n1: %dMhz\nOD_MCLK:\n0: 97Mhz\n1: %dMHz\nOD_VDDGFX_OFFSET:\n%dmV\n"
                       "OD_RANGE:\nSCLK:     500Mhz       2800Mhz\nMCLK:     674Mhz       1075Mhz\n",
                    p->edit[0], p->edit[1], p->edit[2]);
    else if (IS("pp_dpm_mclk"))
        n = sprintf(t, "0: 96Mhz\n1: 456Mhz\n2: 673Mhz\n3: %dMhz\n", p->used[1]);
    else if (IS("power_dpm_force_performance_level"))
        n = sprintf(t, "%s\n", p->level);
    else
        return -1;
    if (n > size)
        return -1;
    memcpy(buf, t, n);
    return n;
}

static int pretend_write(void *ctx, const char *name, const char *text)
{
    PRETEND *p = ctx;
    int a = 0, b = 0;

    step(p);
    if (p->gone || p->kind != PRETEND_RX6800 || (p->refuse && !strcmp(name, p->refuse)))
        return 0;
    p->writes++;
    if (IS("pp_od_clk_voltage") && !p->locked)
    {
        if (sscanf(text, "s %d %d", &a, &b) == 2 && a == 1 && b >= 500 && b <= 2800)
            p->edit[0] = b;
        else if (sscanf(text, "m %d %d", &a, &b) == 2 && a == 1 && b >= 674 && b <= 1075)
            p->edit[1] = b;
        else if (sscanf(text, "vo %d", &a) == 1) /* the real driver takes any number here, unchecked */
            p->edit[2] = a;
        else if (!strcmp(text, "r"))
        {
            memcpy(p->edit, Stock, sizeof(Stock));
            memcpy(p->used, Stock, sizeof(Stock));
        }
        else if (!strcmp(text, "c"))
            memcpy(p->used, p->edit, sizeof(p->used));
        else
            return 0;
        return 1;
    }
    if (IS("power_dpm_force_performance_level") && (!strcmp(text, "auto") || !strcmp(text, "low") || !strcmp(text, "high")))
    {
        strcpy(p->level, text);
        return 1;
    }
    if (IS("hwmon/power1_cap"))
    {
        a = (int)(strtod(text, NULL) / 1e6);
        if (a < 208 || a > (p->locked ? 227 : 261))
            return 0;
        p->cap = a;
        return 1;
    }
    if (IS("paw_idle_sleep"))
    {
        p->awake = !atoi(text);
        return 1;
    }
    if (IS("paw_pcie_gen"))
    {
        a = atoi(text);
        if (a < 0 || a > 4)
            return 0;
        p->link = a;
        return 1;
    }
    if (IS("hwmon/pwm1_enable"))
    {
        p->fan_mode = atoi(text);
        return 1;
    }
    if (IS("hwmon/pwm1") && p->fan_mode == 1)
    {
        p->pwm = (int)clamp(atoi(text), 0, 255);
        return 1;
    }
    return 0;
}

void pretend_start(PRETEND *p, int kind, FILES *f, double (*clock)(void))
{
    memset(p, 0, sizeof(*p));
    p->clock = clock;
    p->kind = kind;
    p->last = p->began = clock();
    p->load = 0.06;
    p->hot = 46;
    p->edge = 42;
    p->memt = 48;
    memcpy(p->edit, Stock, sizeof(Stock));
    memcpy(p->used, Stock, sizeof(Stock));
    p->cap = 227;
    p->fan_mode = 2;
    strcpy(p->level, "auto");
    f->read = pretend_read;
    f->write = pretend_write;
    f->ctx = p;
}

int pretend_miscalculates(const PRETEND *p)
{
    return p->used[1] > 1040 || p->used[2] < -80 || p->used[0] - p->used[2] * 2 > 2720;
}
