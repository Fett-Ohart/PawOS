/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The part that changes the card, with the safety net around it
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "engine.h"

#ifdef _WIN32
#define vsnprintf _vsnprintf
#endif

static const char *const Levels[] = {"auto", "high", "low"};

static int say(char *to, int size, const char *format, ...)
{
    va_list va;
    va_start(va, format);
    vsnprintf(to, size, format, va);
    va_end(va);
    to[size - 1] = 0;
    return 0;
}
#define FAIL(...) say(e->error, sizeof(e->error), __VA_ARGS__)
#define NOTE(...) say(e->note, sizeof(e->note), __VA_ARGS__)

int settings_same(const SETTINGS *a, const SETTINGS *b)
{
    return a->core_max == b->core_max && a->mem_max == b->mem_max && a->volt == b->volt && a->power == b->power &&
           a->level == b->level && a->fan_n == b->fan_n && a->awake == b->awake && a->link == b->link && !memcmp(a->fan, b->fan, a->fan_n * sizeof(a->fan[0]));
}

int settings_stock(const SETTINGS *s)
{
    static const SETTINGS stock;
    return settings_same(s, &stock);
}

int settings_gentle(const SETTINGS *s, const LIMITS *l)
{
    return !settings_stock(s) && !s->core_max && !s->mem_max && !s->volt && !s->level && !s->fan_n &&
           (!s->power || (l->power.ok && s->power <= l->power.stock));
}

double fan_at(const SETTINGS *s, double t)
{
    int i;
    if (!s->fan_n)
        return 100;
    if (t <= s->fan[0][0])
        return s->fan[0][1];
    for (i = 1; i < s->fan_n; i++)
    {
        const int *a = s->fan[i - 1], *b = s->fan[i];
        if (t <= b[0])
            return a[1] + (b[1] - a[1]) * (t - a[0]) / (b[0] - a[0]);
    }
    return s->fan[s->fan_n - 1][1];
}

/* The driver doesn't check the voltage at all on some cards, so we do. */
int settings_check(const SETTINGS *s, const LIMITS *l, char *why, int size)
{
    const struct { const char *what, *unit; int v; const RANGE *r; } n[] = {
        {"GPU clock", "MHz", s->core_max, &l->core},
        {"memory clock", "MHz", s->mem_max, &l->mem},
        {"power limit", l->power.rel ? "%" : "W", s->power, &l->power},
    };
    int i;

    for (i = 0; i < 3; i++)
    {
        if (!n[i].v)
            continue;
        if (!n[i].r->ok)
            return say(why, size, "This card or driver doesn't let us set the %s.", n[i].what);
        if (n[i].v < n[i].r->lo || n[i].v > n[i].r->hi)
            return say(why, size, "The %s can be %d to %d %s, not %d.", n[i].what, n[i].r->lo, n[i].r->hi, n[i].unit, n[i].v);
    }
    if (s->volt && !l->volt)
        return say(why, size, "This card or driver doesn't let us set the voltage.");
    if (s->volt > 0 || s->volt < VOLT_LOWEST)
        return say(why, size, "The voltage can go down by up to %d mV, never up.", -VOLT_LOWEST);
    if (s->level < LEVEL_AUTO || s->level > LEVEL_LOW || (s->level && !l->level))
        return say(why, size, "That speed mode isn't available.");
    if (s->awake && (s->awake != 1 || !l->idle))
        return say(why, size, "This card or driver doesn't let us switch the idle power saving.");
    if (s->link && (s->link < 3 || s->link > l->link))
        return say(why, size, "This card or driver doesn't let us set the PCI Express speed like that.");
    if (s->fan_n)
    {
        if (!l->fan)
            return say(why, size, "This card's fan can't be steered by this version.");
        if (s->fan_n < 2 || s->fan_n > FAN_POINTS)
            return say(why, size, "The fan curve needs 2 to %d points.", FAN_POINTS);
        for (i = 0; i < s->fan_n; i++)
        {
            if (s->fan[i][0] < 0 || s->fan[i][0] > 110 || s->fan[i][1] < 0 || s->fan[i][1] > 100 ||
                (i && (s->fan[i][0] <= s->fan[i - 1][0] || s->fan[i][1] < s->fan[i - 1][1])))
                return say(why, size, "The fan curve must rise from left to right.");
        }
        if (fan_at(s, 90) < 60)
            return say(why, size, "At 90 \xC2\xB0""C the fan must run at 60%% or more.");
    }
    return 1;
}

static int put(ENGINE *e, const char *name, const char *format, ...)
{
    char text[64];
    va_list va;
    va_start(va, format);
    vsnprintf(text, sizeof(text), format, va);
    va_end(va);
    text[sizeof(text) - 1] = 0;
    if (e->f->write(e->f->ctx, name, text))
        return 1;
    return FAIL("The driver refused \"%s\" (%s).", text, name);
}

static int table(ENGINE *e, TABLE *t)
{
    char buf[1024];
    memset(t, 0, sizeof(*t));
    if (card_text(e->f, "pp_od_clk_voltage", buf, sizeof(buf)))
        card_table(buf, t);
    return t->there;
}

/* The driver drops our speeds when it has to restart the card. */
static int table_differs(ENGINE *e)
{
    TABLE t;
    if (!table(e, &t))
        return 0;
    return (e->now.core_max && t.core_max != e->now.core_max) || (e->now.mem_max && t.mem_max != e->now.mem_max) ||
           (e->now.volt && t.offset != e->now.volt);
}

/* "paw_pcie_gen" says "NOW MOST HELD", each a PCI Express generation; HELD is 0 when nobody holds it. */
static int slot(ENGINE *e, int *now, int *most, int *held)
{
    char buf[64];
    return card_text(e->f, "paw_pcie_gen", buf, sizeof(buf)) && sscanf(buf, "%d %d %d", now, most, held) == 3;
}

static void read_limits(ENGINE *e)
{
    LIMITS *l = &e->limits;
    double lo = card_number(e->f, "hwmon/power1_cap_min"), hi = card_number(e->f, "hwmon/power1_cap_max");
    double usual = card_number(e->f, "hwmon/power1_cap_default");
    char buf[1024], units[64];
    int i, most;
    TABLE t;

    memset(l, 0, sizeof(*l));
    /* Says which numbers count from the card's own ones: "core mem power". */
    if (!card_text(e->f, "paw_offsets", units, sizeof(units)))
        units[0] = 0;
    l->unlocked = table(e, &t);
    if (t.has_core && t.has_core_range && t.core_lo < t.core_hi)
        l->core.ok = 1, l->core.lo = t.core_lo, l->core.hi = t.core_hi, l->core.stock = t.core_max;
    if (t.has_mem && t.has_mem_range && t.mem_lo < t.mem_hi)
        l->mem.ok = 1, l->mem.lo = t.mem_lo, l->mem.hi = t.mem_hi, l->mem.stock = t.mem_max;
    l->volt = t.has_offset;
    l->core.rel = strstr(units, "core") != NULL;
    l->mem.rel = strstr(units, "mem") != NULL;
    l->power.rel = strstr(units, "power") != NULL;
    if (l->core.rel)
        l->core.stock = 0;
    if (l->mem.rel)
        l->mem.stock = 0;
    if (!HAVE(usual))
        usual = card_number(e->f, "hwmon/power1_cap");
    if (l->power.rel)
    {
        l->power.ok = HAVE(lo) && HAVE(hi) && lo < hi;
        l->power.lo = (int)(lo / 1e6);
        l->power.hi = (int)(hi / 1e6);
    }
    else if (HAVE(lo) && hi > 0 && usual > 0)
    {
        /* Some cards say 0 for "lowest": then half of the usual. */
        l->power.ok = 1;
        l->power.lo = (int)((lo > 0 ? lo : usual / 2) / 1e6);
        l->power.hi = (int)(hi / 1e6);
        l->power.stock = (int)(usual / 1e6);
    }
    /*
     * Newer cards (RX 7000 on) on the open driver run their own curve in another
     * way, and nouveau counts the fan to 100: neither is steered yet.
     */
    if (card_text(e->f, "paw_fan_curve", buf, sizeof(buf)))
        l->fan = FAN_CARD;
    else if (card_number(e->f, "hwmon/pwm1_max") == 255 && !card_text(e->f, "gpu_od/fan_ctrl/fan_curve", buf, sizeof(buf)) &&
             HAVE(card_number(e->f, "hwmon/pwm1_enable")) && HAVE(card_number(e->f, "hwmon/temp2_input")))
        l->fan = FAN_US;
    l->idle = HAVE(card_number(e->f, "paw_idle_sleep"));
    l->link = slot(e, &i, &most, &i) ? most : 0;
    l->level = card_text(e->f, "power_dpm_force_performance_level", buf, sizeof(buf));
}

static int drive_fan(ENGINE *e, int first)
{
    double t, limit, pct;
    if (!e->now.fan_n || e->limits.fan == FAN_CARD)
        return 1;
    e->fan_taken = 1;
    t = card_number(e->f, "hwmon/temp2_input");
    if (!HAVE(t))
        return FAIL("The temperature can't be read, so the fan stays automatic.");
    t /= 1000;
    limit = card_number(e->f, "hwmon/temp2_crit");
    limit = HAVE(limit) ? limit / 1000 : 110;
    /* Up at once, down only after 3 degrees, so it doesn't hum up and down. */
    if (first || t >= e->fan_temp || e->fan_temp - t >= 3)
        e->fan_temp = t;
    pct = t >= limit - 10 ? 100 : fan_at(&e->now, e->fan_temp);
    if (card_number(e->f, "hwmon/pwm1_enable") != 1 && !put(e, "hwmon/pwm1_enable", "1"))
        return 0;
    return put(e, "hwmon/pwm1", "%d", (int)(pct * 2.55 + 0.5));
}

/* A card that follows the curve by itself gets it once, as "40:0 55:25 ...", or "auto". */
static int give_curve(ENGINE *e, const SETTINGS *s)
{
    char text[128], *p = text;
    int i;
    for (i = 0; i < s->fan_n; i++)
        p += sprintf(p, "%s%d:%d", i ? " " : "", s->fan[i][0], s->fan[i][1]);
    if (e->f->write(e->f->ctx, "paw_fan_curve", s->fan_n ? text : "auto"))
        return 1;
    return FAIL("The driver refused the fan curve.");
}

/* The fan is only free once it says so itself. */
static void free_fan(ENGINE *e)
{
    if (!e->fan_taken || e->now.fan_n)
        return;
    if (card_number(e->f, "hwmon/pwm1_enable") == 2)
        e->fan_taken = 0;
    else
        e->f->write(e->f->ctx, "hwmon/pwm1_enable", "2");
}

/*
 * As the card came. Tries every part even if one fails. What didn't work is
 * tried again every second, and `now` keeps saying what is on until then.
 */
static int to_stock(ENGINE *e)
{
    static const SETTINGS stock;
    char buf[1024];
    TABLE t;
    double v;
    int ok = 1, now, most, held;

    if (!card_vendor(e->f))
        ok = FAIL("The card doesn't answer.");
    v = card_number(e->f, "hwmon/pwm1_enable");
    /* No fan here that a program could hold: laptops, and cards that follow a curve by themselves. */
    if (!HAVE(v) && !HAVE(card_number(e->f, "hwmon/pwm1_max")))
        e->fan_taken = 0;
    if (e->fan_taken || v == 1)
    {
        if (v == 2 || card_text(e->f, "gpu_od/fan_ctrl/fan_curve", buf, sizeof(buf)))
            e->fan_taken = 0;
        else
        {
            e->fan_taken = !put(e, "hwmon/pwm1_enable", "2");
            ok &= !e->fan_taken;
        }
    }
    if (card_text(e->f, "paw_fan_curve", buf, sizeof(buf)) ? strncmp(buf, "auto", 4) != 0 : e->limits.fan == FAN_CARD)
        ok &= give_curve(e, &stock);
    /* Unlocked once means the table must be there now, readable or not. */
    if (table(e, &t) || e->limits.unlocked)
    {
        ok &= put(e, "pp_od_clk_voltage", "r");
        ok &= put(e, "pp_od_clk_voltage", "c");
    }
    v = card_number(e->f, "hwmon/power1_cap_default");
    if (HAVE(v))
        ok &= put(e, "hwmon/power1_cap", "%.0f", v);
    else if (e->limits.power.ok)
        ok &= put(e, "hwmon/power1_cap", "%d000000", e->limits.power.stock);
    if (card_text(e->f, "power_dpm_force_performance_level", buf, sizeof(buf)) ? strncmp(buf, "auto", 4) != 0 : e->limits.level)
        ok &= put(e, "power_dpm_force_performance_level", "auto");

    v = card_number(e->f, "paw_idle_sleep");
    if (HAVE(v) ? v == 0 : e->limits.idle)
        ok &= put(e, "paw_idle_sleep", "1");
    if (slot(e, &now, &most, &held) ? held : e->limits.link)
        ok &= put(e, "paw_pcie_gen", "0");

    e->trouble = !ok;
    if (!ok)
        return 0;
    memset(&e->now, 0, sizeof(e->now));
    if (!e->hold_mark)
        e->store->mark(e->store->ctx, 0);
    return 1;
}

static int apply(ENGINE *e, const SETTINGS *s)
{
    if (!settings_check(s, &e->limits, e->error, sizeof(e->error)))
        return 0;
    if (settings_stock(s))
        return to_stock(e);
    /* The mark must be on the disk before the first change. */
    if (!e->store->mark(e->store->ctx, 1))
        return FAIL("The safety mark couldn't be saved, so nothing was changed.");
    e->now = *s;
    if (e->limits.unlocked)
    {
        if (!put(e, "pp_od_clk_voltage", "r"))
            return 0;
        if (s->core_max || s->mem_max || s->volt)
        {
            TABLE t;
            if ((s->core_max && !put(e, "pp_od_clk_voltage", "s 1 %d", s->core_max)) ||
                (s->mem_max && !put(e, "pp_od_clk_voltage", "m 1 %d", s->mem_max)) ||
                (s->volt && !put(e, "pp_od_clk_voltage", "vo %d", s->volt)) || !put(e, "pp_od_clk_voltage", "c"))
                return 0;
            if (!table(e, &t) || table_differs(e))
                return FAIL("The driver said yes but didn't take the new speeds over.");
        }
    }
    if (e->limits.power.ok)
    {
        int want = s->power ? s->power : e->limits.power.stock;
        double got;
        if (!put(e, "hwmon/power1_cap", "%d000000", want))
            return 0;
        got = card_number(e->f, "hwmon/power1_cap");
        if (!HAVE(got))
            return FAIL("The driver doesn't say if it took the power limit over.");
        got /= 1e6;
        if (got < want - 1 || got > want + 1)
            return FAIL("The driver didn't take the power limit over.");
    }
    if (e->limits.level && !put(e, "power_dpm_force_performance_level", Levels[s->level]))
        return 0;
    if (e->limits.idle && (!put(e, "paw_idle_sleep", s->awake ? "0" : "1") || card_number(e->f, "paw_idle_sleep") != !s->awake))
        return FAIL("The driver didn't take the idle power saving over.");
    if (e->limits.link)
    {
        int now, most, held;
        if (!put(e, "paw_pcie_gen", "%d", s->link))
            return 0;
        if (!slot(e, &now, &most, &held) || held != s->link)
            return FAIL("The driver didn't take the PCI Express speed over.");
    }
    if (e->limits.fan == FAN_CARD)
        return give_curve(e, s);
    if (s->fan_n)
        return drive_fan(e, 1);
    if (e->limits.fan)
    {
        e->fan_taken = 1;
        free_fan(e);
    }
    return 1;
}

int engine_undo(ENGINE *e)
{
    if (!e->pending)
        return 1;
    e->pending = 0;
    if (apply(e, &e->before))
        return 1;
    if (!to_stock(e))
        return 0;
    NOTE("The settings from before didn't come back, so the card runs as it came.");
    return 1;
}

static int save(ENGINE *e)
{
    return e->store->save(e->store->ctx, &e->saved);
}

void engine_start(ENGINE *e, const FILES *f, const STORE *store, double (*clock)(void))
{
    int died;

    memset(e, 0, sizeof(*e));
    e->f = f;
    e->store = store;
    e->clock = clock;
    if (!store->load(store->ctx, &e->saved))
        memset(&e->saved, 0, sizeof(e->saved));
    /*
     * The mark says "own settings are on". It is taken away at every clean
     * end, so finding it means the PC or this program died with them on.
     */
    died = store->marked(store->ctx);
    if (died)
    {
        read_limits(e);
        if (!e->saved.at_start || !settings_gentle(&e->saved.start, &e->limits))
        {
            e->saved.held_back = 1;
            e->saved.at_start = 0;
        }
        else if (!settings_same(&e->saved.s, &e->saved.start))
            NOTE("Last time ended in a crash, a freeze or a power cut, so the card is back to the calm settings for every start.");
        /* Saved before the mark goes, or the next start wouldn't know. */
        e->hold_mark = !save(e);
        e->fan_taken = 1;
        to_stock(e);
    }
    if (!e->trouble)
        read_limits(e);
    if (!e->trouble && e->saved.at_start && !apply(e, &e->saved.start))
    {
        NOTE("Your saved settings didn't work at this start: %.180s", e->error);
        to_stock(e);
    }
    e->error[0] = 0;
}

int engine_try(ENGINE *e, const SETTINGS *s, int seconds)
{
    char why[256];

    if (e->trouble)
        return FAIL("The card is still being put back. Please wait for that, or restart the PC.");
    if (e->in_game)
        return FAIL("A game is running with its own set. Close it first.");
    if (!settings_check(s, &e->limits, e->error, sizeof(e->error)))
        return 0;
    /* A second try during the first still goes back to the last kept state. */
    if (!e->pending)
        e->before = e->now;
    e->note[0] = 0;
    /* The end is set before anything is written. */
    e->pending = 1;
    e->pending_end = e->clock() + (seconds < 5 ? 5 : seconds > LONGEST_TRY ? LONGEST_TRY : seconds);
    if (apply(e, s))
        return 1;
    strcpy(why, e->error);
    if (engine_undo(e))
        return FAIL("%.180s Everything is back as before.", why);
    return FAIL("%.180s Going back failed too.", why);
}

int engine_keep(ENGINE *e, int at_start)
{
    if (!e->pending)
        return FAIL("Too late: the new settings had already gone back.");
    e->pending = 0;
    e->saved.s = e->now;
    e->saved.there = !settings_stock(&e->now);
    if (at_start && e->saved.there)
    {
        e->saved.start = e->now;
        e->saved.at_start = 1;
    }
    e->saved.held_back = 0;
    return save(e) || FAIL("They are on, but couldn't be saved.");
}

/* Whoever presses this wants peace, at the next start too. */
int engine_stock(ENGINE *e)
{
    int kept;
    e->pending = e->in_game = 0;
    e->saved.at_start = 0;
    kept = save(e);
    e->note[0] = 0;
    if (!to_stock(e))
        return 0;
    return kept || FAIL("The card runs as it came, but that couldn't be saved.");
}

int engine_at_start(ENGINE *e, int on)
{
    if (on && !e->saved.there)
        return FAIL("Nothing is saved yet.");
    if (on)
        e->saved.start = e->saved.s;
    e->saved.at_start = on;
    return save(e) || FAIL("That couldn't be saved.");
}

int engine_start_with(ENGINE *e, const SETTINGS *s)
{
    if (settings_stock(s))
        return FAIL("That is how the card starts anyway.");
    if (!settings_check(s, &e->limits, e->error, sizeof(e->error)))
        return 0;
    e->saved.start = *s;
    e->saved.at_start = 1;
    e->saved.held_back = 0;
    return save(e) || FAIL("That couldn't be saved.");
}

int engine_use(ENGINE *e, const SETTINGS *s)
{
    char why[256];
    SETTINGS before = e->now;
    if (e->trouble || e->pending || e->in_game)
        return FAIL("The card is busy with other settings.");
    if (!settings_check(s, &e->limits, e->error, sizeof(e->error)))
        return 0;
    e->note[0] = 0;
    if (!apply(e, s))
    {
        strcpy(why, e->error);
        if (apply(e, &before) || to_stock(e))
            return FAIL("%.180s The profile wasn't used.", why);
        return FAIL("%.180s Going back failed too.", why);
    }
    e->saved.s = *s;
    e->saved.there = !settings_stock(s);
    e->saved.held_back = 0;
    return save(e) || FAIL("It is on, but that couldn't be saved.");
}

int engine_game(ENGINE *e, const SETTINGS *s)
{
    char why[256];
    if (e->trouble || e->pending || e->in_game)
        return FAIL("The card is busy with other settings.");
    if (!settings_check(s, &e->limits, e->error, sizeof(e->error)))
        return 0;
    e->before_game = e->now;
    if (apply(e, s))
        return e->in_game = 1;
    strcpy(why, e->error);
    if (!apply(e, &e->before_game))
        to_stock(e);
    return FAIL("%s", why);
}

int engine_game_over(ENGINE *e)
{
    if (!e->in_game)
        return 1;
    e->in_game = 0;
    return apply(e, &e->before_game) || to_stock(e);
}

void engine_tick(ENGINE *e)
{
    e->ticks++;
    if (e->trouble)
    {
        e->pending = e->in_game = 0;
        if (to_stock(e))
        {
            read_limits(e);
            NOTE("Going back took more than one try, but now the card runs as it came.");
        }
        return;
    }
    if (e->pending && e->clock() >= e->pending_end)
    {
        if (engine_undo(e))
            NOTE("Nobody pressed Keep, so the settings from before are back.");
    }
    else if (e->ticks % 3 == 0 && table_differs(e))
    {
        /* Settings that made the card restart aren't worth going back to. */
        e->pending = e->in_game = 0;
        if (!settings_gentle(&e->saved.start, &e->limits))
            e->saved.at_start = 0;
        save(e);
        to_stock(e);
        NOTE("The driver dropped your speeds, which mostly means it had to restart the card. It runs as it came now.");
    }
    if (drive_fan(e, 0))
        e->fan_misses = 0;
    /* One missed look is nothing. Three, and the card takes over itself. */
    else if (++e->fan_misses >= 3)
    {
        e->fan_misses = 0;
        e->now.fan_n = 0;
        NOTE("Your own fan curve is off: %.180s", e->error);
    }
    free_fan(e);
}

int engine_finish(ENGINE *e)
{
    e->pending = e->in_game = 0;
    return (!e->trouble && settings_stock(&e->now) && !e->fan_taken) || to_stock(e);
}
