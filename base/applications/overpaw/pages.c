/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The pages
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#include "overpaw.h"

const char *const PageNames[PAGE_COUNT] = {"Home", "Games", "Live", "Tuning", "Stress test", "Graphics", "Display", "Capture", "Settings"};

#define DEG "\xC2\xB0""C"
static SETTINGS Draft, Taken;
static BOOL Tried; /* the draft was tried: keep it on the sliders when it goes back */
static int DraftOf = -1;
static int GameOpen = -1, Range = 1, Minutes = 1;
static char SetName[32];

static const char *value(int m)
{
    double v = metric_now(m);
    return HAVE(v) ? f(Metrics[m].digits, v) : "";
}

/* A number to read from across the room. */
static void big(float x, int m)
{
    const char *v = value(m);
    float w;
    draw_text(Ui.c, x, Ui.y, 13, Skin.dim, LEFT, 0, Metrics[m].name);
    w = draw_text(Ui.c, x, Ui.y + 16, 28 | BOLD, *Metrics[m].col, LEFT, 0, v);
    draw_text(Ui.c, x + w + 5, Ui.y + 32, 14 | BOLD, Skin.dim, LEFT, 0, Metrics[m].unit);
}

/* The card's numbers in one row. What the driver doesn't tell isn't there, and is said once, below. */
static void big_row(const CARD *c, const int *m, int count)
{
    static const char *const words[M_COUNT] = {"temperature", "memory temperature", "load", "power draw", "clock", "memory clock", "fan speed"};
    const double of[M_COUNT] = {HAVE(c->r.hotspot) ? c->r.hotspot : c->r.edge, c->r.memtemp, c->r.busy, c->r.power, c->r.core, c->r.mem, c->r.fan_rpm};
    char missing[120] = "";
    int i, shown = 0, gone = 0, left = 0;

    for (i = 0; i < count; i++)
        left += !HAVE(of[m[i]]);
    for (i = 0; i < count; i++)
        if (HAVE(of[m[i]]))
        {
            if (value(m[i])[0])
                big(Ui.left + Ui.width / 4 * shown, m[i]);
            shown++;
        }
        else
        {
            if (gone++)
                lstrcatA(missing, gone == left ? " or " : ", ");
            lstrcatA(missing, words[m[i]]);
        }
    if (shown)
        Ui.y += 74;
    /* A maker's driver may simply not have answered yet; nothing_to_see() says so. */
    if (!gone || (c->maker && !c->told.count))
        return;
    if (shown)
    {
        ui_words(f("This card's driver doesn't tell its %s.", missing), Skin.dim);
        Ui.y += 16;
    }
    else
        ui_note(f("No %s from this card yet", missing),
                c->maker ? "Its driver doesn't tell them to programs."
                         : "The card works, but its open driver doesn't pass these numbers on yet. When it does, they show up here by themselves.",
                Skin.info);
}

/* Something that is saved but can't work before the graphics driver can do it. */
static void waits(float right, float y)
{
    draw_text(Ui.c, right, y, 13, Skin.warn, RIGHT, 0, "waits for the driver");
}

/*
 * The app that came with the maker's driver. A real box, although the style guide knows none: this one has to be big and
 * clear, with the switch at its top.
 */
static void app_box(MAKERAPP *a)
{
    const char *says = a->vendor == VENDOR_AMD ? AMD_SAYS : NVIDIA_SAYS, *words;
    float x = Ui.left + 20, w = Ui.width - 40, top = Ui.y, y, h, b;
    char on_words[256], off_words[400];
    int on = a->on;
    BOOL used;

    _snprintf(on_words, sizeof(on_words) - 1, "%s", Aside ? "Overpaw is out of the way: it changes nothing and runs nothing. The Graphics button in Control Panel opens that app now."
                                                         : "Overpaw keeps its paws off this maker's card and only looks after the other one.");
    on_words[sizeof(on_words) - 1] = 0;
    _snprintf(off_words, sizeof(off_words) - 1, "%s %s", app_driver_words(a), APP_OFF_WORDS);
    off_words[sizeof(off_words) - 1] = 0;
    words = a->on ? on_words : off_words;
    h = 82 + draw_words(Ui.c, 0, 0, w, 14, Skin.text, words, FALSE);
    if (!a->on)
        h += 24 + draw_words(Ui.c, 0, 0, w, 13, Skin.dim, says, FALSE) + draw_words(Ui.c, 0, 0, w, 13, Skin.dim, APP_OFF_STAR, FALSE);
    if (a->failed && !a->on)
        h += 26;
    h += 58;
    draw_edge(Ui.c, Ui.left, top, Ui.width, h, 12, 2, Skin.warn);

    y = top + 18;
    draw_text(Ui.c, x, y, 15 | BOLD, Skin.text, LEFT, w - 60, a->name);
    draw_text(Ui.c, x + w - 56, y + 1, 14, Skin.dim, RIGHT, 0, a->on ? "on" : "switched off");
    used = ui_switch(x + w - 46, y - 1, &on);
    y += 32;
    draw_words(Ui.c, x, y, w, 14 | BOLD, Skin.heading, a->on ? "You switched it on, and that's fine" : APP_OFF_HEAD, TRUE);
    y += 24;
    y += draw_words(Ui.c, x, y, w, 14, Skin.text, words, TRUE) + 10;
    if (!a->on)
    {
        y += draw_words(Ui.c, x, y, w, 13, Skin.dim, says, TRUE) + 10;
        y += draw_words(Ui.c, x, y, w, 13, Skin.dim, APP_OFF_STAR, TRUE) + 4;
        if (a->failed)
        {
            draw_text(Ui.c, x, y + 4, 13, Skin.bad, LEFT, w, "Not everything could be switched off. That takes an administrator's account.");
            y += 26;
        }
    }
    y = top + h - 48;
    if (a->on)
    {
        b = ui_button_width("Open it");
        if (ui_button(x, y, b, "Open it", MAIN))
            app_open(a);
        x += b + 10;
    }
    b = ui_button_width(a->on ? "Switch it off again" : "Turn it back on");
    if (ui_button(x, y, b, a->on ? "Switch it off again" : "Turn it back on", PLAIN))
    {
        on = !a->on;
        used = TRUE;
    }
    if (!a->on)
    {
        float k = ui_button_width("Read the maker's page");
        if (ui_button(x + b + 10, y, k, "Read the maker's page", PLAIN) &&
            (INT_PTR)ShellExecuteW(Window, L"open", a->vendor == VENDOR_AMD ? AMD_PAGE : NVIDIA_PAGE, NULL, NULL, SW_SHOWNORMAL) <= 32)
            say("The page didn't open.");
    }
    Ui.y = top + h + 24;
    if (used)
    {
        int i;
        /* Their app and Overpaw must not both set the card. */
        for (i = 0; i < CardCount && on; i++)
            if (Cards[i].vendor == a->vendor && Cards[i].helped)
                tune_stock(&Cards[i]);
        if (!app_switch(a, on))
            say("PawOS didn't allow all of that. It takes an administrator's account.");
        PostMessageW(Window, WM_APPSWITCH, 0, 0); /* the cards change, so not while a page is drawn */
    }
}

static void app_boxes(void)
{
    int i;
    for (i = 0; i < 2; i++)
        if (Apps[i].there)
            app_box(&Apps[i]);
}

void page_aside(void)
{
    app_boxes();
}

/* What runs this card, for the line under its name. */
static const char *driver_words(const FOUND *d)
{
    switch (d->driver)
    {
        case DRIVER_OURS:
            return d->vendor == VENDOR_INTEL ? "the open Intel driver from Linux, running" : d->vendor == VENDOR_AMD ? "the open AMD driver from Linux, running" : "the open NVIDIA driver from Linux, running";
        case DRIVER_MAKER:
            return f("%s's own driver %s", maker_name(d->vendor), d->version);
        case DRIVER_ASLEEP:
            return d->problem ? f("%s's own driver %s, installed but not running (code %d)", maker_name(d->vendor), d->version, d->problem)
                              : f("%s's own driver %s, installed but not running", maker_name(d->vendor), d->version);
    }
    return "no driver of its own yet";
}

const char *card_place(const CARD *c)
{
    if (c->pretend || (CardCount < 2 && FoundCount < 2 && !c->inside))
        return "";
    return c->inside ? "in the processor" : "extra card";
}

static const char *runs_on(const CARD *c)
{
    const char *where = card_place(c);
    int i;
    if (c->pretend)
        return "A pretend card: nothing here touches a real one";
    for (i = 0; i < FoundCount && c->maker; i++)
        if (Found[i].vendor == c->vendor && Found[i].bus == c->bus)
            return f("%s on %s", !where[0] ? "Runs" : c->inside ? "In the processor, runs" : "The extra card, runs", driver_words(&Found[i]));
    return f("%s on the open %s from Linux", !where[0] ? "Runs" : c->inside ? "In the processor, runs" : "The extra card, runs",
             c->vendor == VENDOR_AMD ? "AMD driver" : c->vendor == VENDOR_NVIDIA ? "NVIDIA driver" : c->vendor == VENDOR_INTEL ? "Intel driver" : "driver");
}

/* Cards that Overpaw can't talk to, and why. Says how many it told about. */
static int silent_cards(void)
{
    int i, told = 0;
    for (i = 0; i < FoundCount; i++)
    {
        const FOUND *d = &Found[i];
        if (d->driver == DRIVER_ASLEEP)
        {
            char why[40] = "";
            if (d->problem)
                _snprintf(why, sizeof(why) - 1, " (code %d)", d->problem);
            ui_note(f("%s: %s's own driver is installed, but it isn't running", d->name, maker_name(d->vendor)),
                    f(d->fresh ? "PawOS hasn't got it started yet%s. It's new here, so restart the PC once. Until then the screen works through the plain driver."
                               : "PawOS couldn't start it%s. The screen works through the plain driver, and this card's pages fill up by themselves once its driver runs.", why), Skin.warn);
            told++;
        }
        else if (d->driver == DRIVER_NONE)
        {
            ui_note(d->name, "It's in this PC, but no driver for it runs yet. Its pages fill up by themselves once one does.", Skin.info);
            told++;
        }
    }
    return told;
}

/* Everything the maker's driver says beyond the graphs. */
static void other_facts(const CARD *c)
{
    BOOL two = Ui.width > 560;
    float w = two ? (Ui.width - 28) / 2 : Ui.width, y0;
    int i, rows = two ? (c->told.count + 1) / 2 : c->told.count;

    if (!c->maker || !c->told.count)
        return;
    ui_heading(f("Everything else %s's driver says", maker_name(c->vendor)));
    y0 = Ui.y;
    for (i = 0; i < c->told.count; i++)
    {
        float x = Ui.left + (i >= rows ? w + 28 : 0), y = y0 + i % rows * 24;
        float used = draw_text(Ui.c, x, y, 13, Skin.dim, LEFT, 0, c->told.facts[i].name);
        draw_text(Ui.c, x + w, y, 13 | BOLD, Skin.text, RIGHT, w - used - 10, c->told.facts[i].value);
    }
    Ui.y = y0 + rows * 24 + 12;
}

static void no_card(void)
{
    float w = ui_button_width("Try a pretend card");
    if (FoundCount && drivers_waking())
    {
        ui_note(FoundCount > 1 ? "Your graphics cards are still waking up" : "Your graphics card is still waking up",
            "PawOS starts graphics drivers a moment after the desktop. This takes up to a minute, and the page fills up by itself.", Skin.info);
        return;
    }
    if (!silent_cards())
        ui_note("No graphics card's own driver is running yet",
            "PawOS is still learning to run them. Everything about this PC and its screen works today; the card's own pages fill up "
            "by themselves once a driver answers.", Skin.warn);
    if (ui_button(Ui.left, Ui.y, w, "Try a pretend card", MAIN))
    {
        cards_start(TRUE);
        say("Three pretend cards are in. Nothing here touches your PC's real one.");
    }
    Ui.y += 56;
}

static void switcher(void)
{
    const char *names[MAX_CARDS];
    int i;
    if (CardCount < 2)
        return;
    for (i = 0; i < CardCount; i++)
        names[i] = card_place(&Cards[i])[0] ? f("%s, %s", Cards[i].name, card_place(&Cards[i])) : Cards[i].name;
    i = ui_choice(Ui.left, Ui.y, names, CardCount, CardNow);
    if (i >= 0)
        cards_show(i);
    Ui.y += 54;
}

static void nothing_to_see(const CARD *c)
{
    if (c->maker)
    {
        const char *why = maker_state(c->vendor);
        if (!c->told.count)
            ui_note("No answer from the card's driver yet", why[0] ? why : "Overpaw has just asked. This takes a few seconds.", Skin.info);
    }
}

/* The screen is still PawOS's plain picture, whatever else the card's driver does. */
static BOOL plain_picture(const char *driver)
{
    return !_strnicmp(driver, "uefifb", 6) || !_strnicmp(driver, "vga", 3) || !_strnicmp(driver, "vbe", 3);
}

static void picture_note(const CARD *c)
{
    static char cpu[128], ram[128], adapter[128], driver[128];
    if (!driver[0])
        pc_describe(cpu, ram, adapter, driver, 128);
    if (!c->pretend && !c->maker && plain_picture(driver))
    {
        ui_words("The picture on your screen still comes from PawOS's plain screen driver. The card's own driver runs beside it, for 3D.", Skin.dim);
        Ui.y += 16;
    }
}

/* ---- Home ---- */

static void mood(float x, const char *name, const char *what, SETTINGS s)
{
    CARD *c = THE_CARD;
    BOOL on = settings_same(&c->engine.now, &s);
    float w = (Ui.width - 24) / 3;
    if (ui_button(x, Ui.y, w, name, on ? ON : PLAIN) && !on && !tune_try(c, &s, 30))
        say("%s", c->engine.error);
    draw_words(Ui.c, x + 4, Ui.y + 44, w - 8, 13, Skin.dim, what, TRUE);
}

static const char *profile_words(const SETTINGS *s, const LIMITS *l)
{
    static char t[200];
    char *p = t;
    t[0] = 0;
    if (s->core_max)
        p += sprintf(p, l->core.rel ? "GPU %+d MHz, " : "GPU %d MHz, ", s->core_max);
    if (s->mem_max)
        p += sprintf(p, l->mem.rel ? "memory %+d MHz, " : "memory %d MHz, ", s->mem_max);
    if (s->power)
        p += sprintf(p, l->power.rel ? "%+d %% power, " : "%d W, ", s->power);
    if (s->volt)
        p += sprintf(p, "%d mV, ", s->volt);
    p += sprintf(p, "%s%s%s", s->level == LEVEL_HIGH ? "always fast, " : s->level == LEVEL_LOW ? "always slow, " : "", s->fan_n ? "own fan curve, " : "",
                 s->awake ? "no idle power saving, " : "");
    if (s->link)
        p += sprintf(p, "PCIe Gen %d, ", s->link);
    if (p > t)
        p[-2] = 0;
    return t;
}

static void profile_use(int i)
{
    CARD *c = THE_CARD;
    if (tune_use(c, &Sets[i].s))
        say("The card runs \"%s\" now.", Sets[i].name);
    else
        say("%s", c->engine.error);
}

/* One press for each saved profile. */
static void profiles(const CARD *c)
{
    const char *names[MAX_SETS];
    int i, now = -1, used;
    for (i = 0; i < SetCount; i++)
    {
        names[i] = Sets[i].name;
        if (settings_same(&c->engine.now, &Sets[i].s))
            now = i;
    }
    if (!SetCount)
        return;
    ui_heading("Your profiles");
    Ui.enabled = !Test.on && !c->engine.in_game && !c->engine.trouble && !c->engine.pending;
    used = ui_choice(Ui.left, Ui.y, names, SetCount, now);
    Ui.enabled = TRUE;
    Ui.y += 42;
    if (set_at_start() >= 0)
        ui_words(f("\"%s\" comes at every start of the PC.", Sets[set_at_start()].name), Skin.dim);
    Ui.y += 18;
    if (used >= 0 && used != now)
        profile_use(used);
}

static void home(void)
{
    static const int row[] = {M_TEMP, M_BUSY, M_POWER, M_FAN};
    CARD *c = THE_CARD;
    const char *why;
    int i, best;
    float step = Ui.width / 4;

    if (!CanSave)
        ui_note("Nothing can be saved here", "Overpaw found no disk it can write to. That's normal when PawOS runs from the disc: look around, and install PawOS to keep things.", Skin.warn);
    app_boxes();
    if (c)
    {
        draw_pic(Ui.c, PIC_CARD, Ui.left, Ui.y, 58, 1);
        draw_text(Ui.c, Ui.left + 74, Ui.y + 6, 20 | BOLD, Skin.text, LEFT, Ui.width - 80, c->name);
        draw_text(Ui.c, Ui.left + 74, Ui.y + 34, 13, Skin.dim, LEFT, Ui.width - 80,
                  runs_on(c));
        Ui.y += 78;
        switcher();
        nothing_to_see(c);
        picture_note(c);
        big_row(c, row, 4);
        if (card_tunable(c, &why) && c->engine.limits.power.ok)
        {
            SETTINGS quiet = {0}, stock = {0}, full = {0};
            const LIMITS *l = &c->engine.limits;
            quiet.power = l->power.ok && l->power.lo < l->power.stock ? l->power.lo : 0;
            full.power = l->power.ok && l->power.hi > l->power.stock ? l->power.hi : 0;
            ui_heading("One press");
            Ui.enabled = !Test.on && !c->engine.in_game && !c->engine.trouble && quiet.power;
            mood(Ui.left, "Quiet", f(l->power.rel ? "%d %% power: cooler, and the fan stays calm" : "%d W at most: cooler, and the fan stays calm", quiet.power), quiet);
            Ui.enabled = Ui.enabled || (!Test.on && !c->engine.in_game && !c->engine.trouble);
            mood(Ui.left + (Ui.width + 12) / 3, "As it came", "The way the maker set the card up", stock);
            Ui.enabled = Ui.enabled && full.power;
            mood(Ui.left + (Ui.width + 12) * 2 / 3, "Full power", f(l->power.rel ? "Up to %+d %% power: faster, warmer, louder" : "Up to %d W: faster, warmer, louder", full.power), full);
            Ui.enabled = TRUE;
            Ui.y += 100;
        }
        if (card_tunable(c, &why))
            profiles(c);
    }
    else
        no_card();

    ui_heading("This PC");
    big(Ui.left, M_CPU);
    big(Ui.left + step, M_RAM);
    draw_text(Ui.c, Ui.left + step * 2, Ui.y, 13, Skin.dim, LEFT, 0, "Screen");
    draw_text(Ui.c, Ui.left + step * 2, Ui.y + 21, 20 | BOLD, Skin.text, LEFT, 0, f("%d x %d", ModeNow.w, ModeNow.h));
    if (ModeNow.hz > 1)
        draw_text(Ui.c, Ui.left + step * 3, Ui.y + 21, 20 | BOLD, Skin.text, LEFT, 0, f("%d Hz", ModeNow.hz));
    Ui.y += 78;

    ui_heading("Most played");
    for (best = -1, i = 0; i < GameCount; i++)
        if (best < 0 || Games[i].played > Games[best].played)
            best = i;
    if (best < 0)
        ui_words("No games yet. Add them on the page Games, and each one can have its own settings.", Skin.dim);
    else
    {
        draw_pic(Ui.c, PIC_GAMES, Ui.left, Ui.y, 34, 1);
        draw_text(Ui.c, Ui.left + 48, Ui.y, 15 | BOLD, Skin.text, LEFT, Ui.width - 190, Games[best].name);
        draw_text(Ui.c, Ui.left + 48, Ui.y + 19, 13, Skin.dim, LEFT, 0, f("%lu h %lu min", Games[best].played / 3600, Games[best].played / 60 % 60));
        if (ui_button(Ui.left + Ui.width - 90, Ui.y, 90, "Play", MAIN) && !game_play(best))
            say("%s didn't start.", Games[best].name);
        Ui.y += 48;
    }
}

/* ---- the looks, for everything or for one game ---- */

static BOOL row_switch(const char *name, const char *what, int *v, BOOL waiting)
{
    BOOL used;
    float h = draw_words(Ui.c, 0, 0, Ui.width - 220, 13, Skin.dim, what, FALSE);
    draw_text(Ui.c, Ui.left, Ui.y, 14 | BOLD, Skin.text, LEFT, 0, name);
    draw_words(Ui.c, Ui.left, Ui.y + 20, Ui.width - 220, 13, Skin.dim, what, TRUE);
    used = ui_switch(Ui.left + Ui.width - 46, Ui.y + 4, v);
    if (waiting)
        waits(Ui.left + Ui.width - 60, Ui.y + 7);
    Ui.y += h + 36;
    return used;
}

static BOOL looks_rows(LOOKS *l)
{
    static const char *const fsr[] = {"Off", "Quality", "Balanced", "Speed"};
    BOOL used = FALSE;
    int got;

    draw_text(Ui.c, Ui.left, Ui.y, 14 | BOLD, Skin.text, LEFT, 0, "Auto-FSR");
    waits(Ui.left + Ui.width, Ui.y);
    Ui.y += 20;
    ui_words("A game that draws fewer pixels than your screen has gets scaled up sharply instead of blurry. Works for every game, a bit like Auto HDR.", Skin.dim);
    Ui.y += 6;
    got = ui_choice(Ui.left, Ui.y, fsr, 4, l->auto_fsr);
    if (got >= 0)
        l->auto_fsr = got, used = TRUE;
    Ui.y += 54;

    draw_text(Ui.c, Ui.left, Ui.y + 3, 14 | BOLD, Skin.text, LEFT, 0, "Sharpen");
    used |= ui_slider(Ui.left + 150, Ui.y, Ui.width - 400, &l->sharpen, 0, 100, 5);
    draw_text(Ui.c, Ui.left + Ui.width - 230, Ui.y + 3, 14 | BOLD, Skin.accent, LEFT, 0, l->sharpen ? f("%d %%", l->sharpen) : "off");
    waits(Ui.left + Ui.width, Ui.y + 4);
    Ui.y += 40;
    draw_text(Ui.c, Ui.left, Ui.y + 3, 14 | BOLD, Skin.text, LEFT, 0, "Frame limit");
    got = l->fps_limit ? l->fps_limit : 365;
    if (ui_slider(Ui.left + 150, Ui.y, Ui.width - 400, &got, 30, 365, 5))
        l->fps_limit = got >= 365 ? 0 : got, used = TRUE;
    draw_text(Ui.c, Ui.left + Ui.width - 230, Ui.y + 3, 14 | BOLD, Skin.accent, LEFT, 0, l->fps_limit ? f("%d FPS", l->fps_limit) : "none");
    waits(Ui.left + Ui.width, Ui.y + 4);
    Ui.y += 48;

    used |= row_switch("Low lag", "The processor waits with the next picture until the card is ready for it, so your click shows sooner.", &l->low_lag, TRUE);
    used |= row_switch("Calm when you stand still", "Fewer frames while nothing moves, more as soon as you do. Saves power and noise.", &l->calm, TRUE);
    used |= row_switch("VSync", "No torn pictures. Adaptive Sync does it better where the screen has it.", &l->vsync, TRUE);
    used |= row_switch("Whole-pixel scaling", "Old games and pixel art are made 2, 3 or 4 times bigger, never smeared.", &l->whole_pixels, TRUE);
    return used;
}

/* ---- Games ---- */

void game_ask(void)
{
    WCHAR path[MAX_PATH] = L"";
    OPENFILENAMEW o;
    ZeroMemory(&o, sizeof(o));
    o.lStructSize = sizeof(o);
    o.hwndOwner = Window;
    o.lpstrFilter = L"Programs\0*.exe\0";
    o.lpstrFile = path;
    o.nMaxFile = MAX_PATH;
    o.lpstrTitle = L"Which game?";
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (GetOpenFileNameW(&o))
    {
        if (game_add(path))
            GameOpen = GameCount - 1;
        else
            say(GameCount == MAX_GAMES ? "The list is full." : "That one is already in the list.");
    }
}

static void games(void)
{
    float w = ui_button_width("Add a game");
    int i;

    if (ui_button(Ui.left + Ui.width - w, Ui.y - 50, w, "Add a game", MAIN))
        PostMessageW(Window, WM_ADDGAME, 0, 0); /* not from in here: the dialog would draw a page inside a page */
    if (!GameCount)
    {
        ui_words("Nothing here yet. Add a game, and it can have its own graphics settings and its own tuning set, which switch on when it "
                 "starts and off when it ends.", Skin.dim);
        return;
    }
    for (i = 0; i < GameCount; i++)
    {
        GAME *g = &Games[i];
        BOOL used = FALSE;
        draw_pic(Ui.c, PIC_GAMES, Ui.left, Ui.y, 34, 1);
        draw_text(Ui.c, Ui.left + 48, Ui.y, 15 | BOLD, Skin.text, LEFT, Ui.width - 290, g->name);
        draw_text(Ui.c, Ui.left + 48, Ui.y + 19, 13, g->running ? Skin.accent : Skin.dim, LEFT, 0,
                  f("%s%lu h %lu min played", g->running ? "Running now, " : "", g->played / 3600, g->played / 60 % 60));
        if (ui_button(Ui.left + Ui.width - 206, Ui.y, 108, GameOpen == i ? "Close" : "Settings", PLAIN))
            GameOpen = GameOpen == i ? -1 : i;
        if (ui_button(Ui.left + Ui.width - 90, Ui.y, 90, "Play", MAIN) && !game_play(i))
            say("%s didn't start.", g->name);
        Ui.y += 52;
        if (GameOpen == i)
        {
            const char *names[MAX_SETS + 1];
            int k;
            names[0] = "Leave the card alone";
            for (k = 0; k < SetCount; k++)
                names[k + 1] = Sets[k].name;
            draw_text(Ui.c, Ui.left, Ui.y, 14 | BOLD, Skin.text, LEFT, 0, "Tuning while it runs");
            Ui.y += 26;
            if (SetCount)
            {
                k = ui_choice(Ui.left, Ui.y, names, SetCount + 1, g->set);
                if (k >= 0)
                    g->set = k, used = TRUE;
                Ui.y += 54;
            }
            else
            {
                ui_words("Save a profile on the page Tuning first, then pick it here.", Skin.dim);
                Ui.y += 16;
            }
            used |= row_switch("Its own graphics settings", "Otherwise it gets the ones from the page Graphics.", &g->own, FALSE);
            if (g->own)
                used |= looks_rows(&g->looks);
            if (used)
                settings_save();
            if (ui_button(Ui.left, Ui.y, ui_button_width("Take it off the list"), "Take it off the list", PLAIN))
            {
                game_remove(i);
                GameOpen = -1;
                return;
            }
            Ui.y += 62;
        }
    }
}

/* ---- Live ---- */

static const int Seconds[] = {60, 120, 600};

static void live(void)
{
    static const char *const names[] = {"1 minute", "2 minutes", "10 minutes"};
    CARD *c = THE_CARD;
    BOOL two = Ui.width > 560;
    float w = two ? (Ui.width - 28) / 2 : Ui.width, y0;
    int got, m, n = 0;

    got = ui_choice(Ui.left, Ui.y, names, 3, Range);
    if (got >= 0)
        Range = got;
    if (ui_button(Ui.left + Ui.width - 170, Ui.y, 170, Options.log ? "Stop writing down" : "Write it all down", PLAIN))
    {
        Options.log = !Options.log;
        if (!Options.log)
            log_stop();
        say(Options.log ? "One line a second goes to Documents, folder Overpaw. It survives a freeze." : "The log is in Documents, folder Overpaw.");
    }
    Ui.y += 54;
    switcher();
    if (c)
    {
        nothing_to_see(c);
        if (!c->maker && (c->pretend || c->seen) && !HAVE(c->r.edge) && !HAVE(c->r.hotspot) && !HAVE(c->r.busy) && !HAVE(c->r.core))
            ui_note("Nothing from this card yet", "The card works, but its open driver doesn't pass its numbers on yet. When it does, they show up here by themselves.", Skin.info);
    }
    y0 = Ui.y;
    for (m = 0; m < M_COUNT; m++)
    {
        float x, y, v[121], top;
        int k, span = Seconds[Range], points = min(span, 120) + 1;
        const char *now = value(m), *more = "";
        if (!now[0])
            continue; /* what the driver doesn't tell isn't shown */
        x = Ui.left + (two && n % 2 ? w + 28 : 0);
        y = y0 + (two ? n / 2 : n) * 138;
        n++;
        if (c && m == M_POWER && HAVE(c->r.power_cap))
            more = f(" of %.0f", c->r.power_cap);
        if (c && m == M_VRAM && HAVE(c->r.vram_total))
            more = f(" of %.0f", c->r.vram_total);
        if (m == M_RAM)
            more = f(" of %.1f", metric_top(M_RAM));
        if (c && m == M_FAN && HAVE(c->r.fan_pct))
            more = c->r.fan_rpm < 1 ? " (stands still)" : "";
        draw_text(Ui.c, x, y, 14 | BOLD, Skin.text, LEFT, 0, Metrics[m].name);
        draw_text(Ui.c, x + w, y, 14 | BOLD, *Metrics[m].col, RIGHT, 0,
                  m == M_FAN ? f("%s RPM%s%s", now, more, !more[0] && HAVE(c->r.fan_pct) ? f(", %.0f %%", c->r.fan_pct) : "") : f("%s%s %s", now, more, Metrics[m].unit));
        top = (float)metric_top(m);
        for (k = 0; k < points; k++)
        {
            int at = HISTORY - 1 - (points - 1 - k) * span / (points - 1);
            float h = History[m][max(at, 0)];
            v[k] = h < 0 ? -1 : h / top;
        }
        draw_box(Ui.c, x, y + 26, w, 88, 6, Skin.page, Skin.page);
        draw_line(Ui.c, x, y + 70, x + w, y + 70, 1, TINT(Skin.text, 40));
        draw_graph(Ui.c, x, y + 26, w, 88, v, points, *Metrics[m].col);
        if (Ui.mx >= x && Ui.mx < x + w && Ui.my >= y + 26 && Ui.my < y + 114)
        {
            k = (int)((Ui.mx - x) / w * (points - 1) + 0.5f);
            if (v[k] >= 0)
            {
                const char *t = f(f("%s %%s, %%d s ago", Metrics[m].digits), v[k] * top, Metrics[m].unit, (points - 1 - k) * span / (points - 1));
                float tw = text_width(Ui.c, 13, t) + 16, tx = max(x, min(x + w - tw, Ui.mx - tw / 2));
                draw_line(Ui.c, x + w * k / (points - 1), y + 26, x + w * k / (points - 1), y + 114, 1, TINT(Skin.text, 160));
                draw_box(Ui.c, tx, y + 30, tw, 24, 7, TINT(Skin.face, 240), TINT(Skin.face, 240));
                draw_text(Ui.c, tx + 8, y + 33, 13, Skin.text, LEFT, 0, t);
            }
        }
    }
    Ui.y = y0 + (two ? (n + 1) / 2 : n) * 138;
    if (!c)
        no_card();
    else
        other_facts(c);
}

/* ---- Tuning ---- */

static void test_running(void)
{
    double left = Test.end - seconds();
    float done = (float)(1 - left / Test.length);
    BOOL was = Ui.enabled;
    done = done < 0 ? 0 : done > 1 ? 1 : done;
    draw_text(Ui.c, Ui.left, Ui.y + 8, 15 | BOLD, Skin.text, LEFT, 0, Test.trying ? "Testing your new settings" : "Testing");
    draw_text(Ui.c, Ui.left + Ui.width - 104, Ui.y + 8, 15 | BOLD, Skin.accent, RIGHT, 0, f("%d s left", max(0, (int)left)));
    Ui.enabled = TRUE;
    if (ui_button(Ui.left + Ui.width - 90, Ui.y, 90, "Stop", PLAIN))
        test_stop("Stopped by you.", FALSE);
    Ui.enabled = was;
    draw_box(Ui.c, Ui.left, Ui.y + 48, Ui.width, 10, 5, TINT(Skin.text, 50), TINT(Skin.text, 50));
    draw_box(Ui.c, Ui.left, Ui.y + 48, max(10, Ui.width * done), 10, 5, Skin.accent, Skin.accent);
    Ui.y += 82;
}

/* What a PC with crashes may need, and what can't be changed from here. */
static void slot_and_memory(CARD *c)
{
    static const char *const sleeps[] = {"On, as it came", "Off"};
    static const char *const links[] = {"By itself", "Gen 3 at most"};
    static char board[64];
    static int speed = -1;
    LIMITS *l = &c->engine.limits;
    BOOL msi, was = Ui.enabled;
    int got, now = 0, most, held;
    char t[64];

    if (speed < 0)
        speed = memory_speed(board, sizeof(board));
    msi = strstr(board, "Micro-Star") || strstr(board, "MSI");

    ui_heading("When the PC crashes, freezes or shows a green screen");
    ui_words("These make the card and its slot calmer. A lower power limit, above, belongs to them.", Skin.dim);
    Ui.y += 8;
    draw_text(Ui.c, Ui.left, Ui.y + 8, 14 | BOLD, Skin.text, LEFT, 0, "Idle power saving");
    Ui.enabled = was && l->idle;
    got = ui_choice(Ui.left + 170, Ui.y, sleeps, 2, Draft.awake);
    if (got >= 0)
        Draft.awake = got;
    Ui.y += 40;
    Ui.y += 14 + draw_words(Ui.c, Ui.left + 170, Ui.y, Ui.width - 170, 13, Skin.dim, l->idle ?
        "The card switches most of itself off between two pictures (GFXOFF). Some PCs crash when it wakes up. Off costs a few watts while nothing happens." :
        "Called GFXOFF. This card's driver doesn't let programs switch it.", TRUE);

    if (!c->inside) /* graphics in the processor has no slot */
    {
        draw_text(Ui.c, Ui.left, Ui.y + 8, 14 | BOLD, Skin.text, LEFT, 0, "PCI Express speed");
        Ui.enabled = was && l->link > 3;
        got = ui_choice(Ui.left + 170, Ui.y, links, 2, Draft.link == 3);
        if (got >= 0)
            Draft.link = got ? 3 : 0;
        Ui.enabled = was;
        if (card_text(&c->files, "paw_pcie_gen", t, sizeof(t)) && sscanf(t, "%d %d %d", &now, &most, &held) == 3)
            draw_text(Ui.c, Ui.left + Ui.width, Ui.y + 8, 14 | BOLD, Skin.accent, RIGHT, 0, f("now Gen %d", now));
        Ui.y += 40;
        Ui.y += 14 + draw_words(Ui.c, Ui.left + 170, Ui.y, Ui.width - 170, 13, Skin.dim,
            f("How fast the slot and the card talk. Games hardly notice Gen 3.%s The surest place is the PC's BIOS, because it counts from the first second: press Del or F2 right after switching on%s.",
              l->link > 3 ? "" : l->link == 3 ? " This one doesn't go faster than Gen 3 anyway." : " This card's driver doesn't let programs set it.",
              msi ? ", then look for \"PCI_E1 Gen Switch\"" : " and look for the speed of the first PCI Express slot"), TRUE);
    }

    draw_text(Ui.c, Ui.left, Ui.y, 14 | BOLD, Skin.text, LEFT, 0, "The PC's memory");
    draw_text(Ui.c, Ui.left + 170, Ui.y, 14 | BOLD, Skin.accent, LEFT, 0, speed > 0 ? f("%d MT/s", speed) : "Its speed isn't known");
    Ui.y += 22;
    Ui.y += 20 + draw_words(Ui.c, Ui.left + 170, Ui.y, Ui.width - 170, 13, Skin.dim,
        f("Only the BIOS can change this one%s. One step slower, such as 3600 instead of 4000, helps many PCs that crash.",
          msi ? ", on the page OC, as \"DRAM Frequency\"" : ", often under \"Memory\" or \"XMP\""), TRUE);
}

static void number(const char *name, const char *unit, const char *what, int *v, const RANGE *r, int step)
{
    int now = *v ? *v : r->stock;
    if (!r->ok)
        return;
    draw_text(Ui.c, Ui.left, Ui.y + 3, 14 | BOLD, Skin.text, LEFT, 0, name);
    if (ui_slider(Ui.left + 170, Ui.y, Ui.width - 300, &now, r->lo, r->hi, step))
        *v = now == r->stock ? 0 : now;
    draw_text(Ui.c, Ui.left + Ui.width, Ui.y + 3, 14 | BOLD, *v ? Skin.warn : Skin.accent, RIGHT, 0, f(r->rel && now ? "%+d %s" : "%d %s", now, unit));
    Ui.y += 40 + draw_words(Ui.c, Ui.left + 170, Ui.y + 27, Ui.width - 170, 13, Skin.dim, what, TRUE);
}

static void fan_editor(void)
{
    float x = Ui.left + 40, y = Ui.y, w = Ui.width - 60, h = 170;
    CARD *c = THE_CARD;
    int i, id;

    draw_box(Ui.c, x, y, w, h, 6, Skin.page, Skin.page);
    for (i = 0; i <= 100; i += 25)
    {
        draw_line(Ui.c, x, y + h - h * i / 100, x + w, y + h - h * i / 100, 1, TINT(Skin.text, 40));
        draw_text(Ui.c, x - 8, y + h - h * i / 100 - 9, 13, Skin.dim, RIGHT, 0, f("%d%%", i));
    }
#define FX(t) (x + w * ((t) - 20) / 90.0f)
#define FY(p) (y + h - h * (p) / 100.0f)
    for (i = 30; i <= 110; i += 20)
        draw_text(Ui.c, FX(i), y + h + 6, 13, Skin.dim, CENTER, 0, f("%d " DEG, i));
    if (HAVE(c->r.hotspot))
        draw_line(Ui.c, FX((float)c->r.hotspot), y, FX((float)c->r.hotspot), y + h, 1.5f, TINT(Skin.heading, 160));
    for (i = 0; i <= Draft.fan_n; i++)
    {
        float x0 = i ? FX(Draft.fan[i - 1][0]) : x, y0 = FY(Draft.fan[max(i - 1, 0)][1]);
        float x1 = i < Draft.fan_n ? FX(Draft.fan[i][0]) : x + w, y1 = FY(Draft.fan[min(i, Draft.fan_n - 1)][1]);
        draw_line(Ui.c, x0, y0, x1, y1, 2.5f, Skin.accent);
    }
    for (i = 0; i < Draft.fan_n; i++)
    {
        int *p = Draft.fan[i], t = p[0], v = p[1];
        int lo_t = i ? Draft.fan[i - 1][0] + 2 : 25, hi_t = i < Draft.fan_n - 1 ? Draft.fan[i + 1][0] - 2 : 105;
        int lo_v = i ? Draft.fan[i - 1][1] : 0, hi_v = i < Draft.fan_n - 1 ? Draft.fan[i + 1][1] : 100;
        BOOL on;
        ui_hit(FX(t) - 13, FY(v) - 13, 26, 26, &id);
        on = Ui.enabled && (Ui.active == id || Ui.focus == id);
        if (Ui.enabled && Ui.active == id && Ui.down)
        {
            t = 20 + (int)((Ui.mx - x) / w * 90 + 0.5f);
            v = (int)((y + h - Ui.my) / h * 100 + 0.5f);
        }
        if (Ui.enabled && Ui.focus == id && Ui.key)
        {
            t += Ui.key == VK_RIGHT ? 1 : Ui.key == VK_LEFT ? -1 : 0;
            v += Ui.key == VK_UP ? 1 : Ui.key == VK_DOWN ? -1 : 0;
            Ui.key = 0;
        }
        t = max(lo_t, min(hi_t, t));
        v = max(lo_v, min(hi_v, v));
        if (t != p[0] || v != p[1])
        {
            p[0] = t;
            p[1] = v;
            Ui.changed = TRUE;
        }
        if (on || Ui.hot == id)
            draw_glow(Ui.c, FX(p[0]) - 8, FY(p[1]) - 8, 16, 16, 8, 9, TINT(Skin.accent, 128));
        draw_box(Ui.c, FX(p[0]) - 8, FY(p[1]) - 8, 16, 16, 8, Skin.accent, Skin.accent);
        draw_box(Ui.c, FX(p[0]) - 5, FY(p[1]) - 5, 10, 10, 5, Skin.on_accent, Skin.on_accent);
        if (on)
            draw_text(Ui.c, max(x + 45, min(x + w - 45, FX(p[0]))), max(y + 2, FY(p[1]) - 32), 13 | BOLD, Skin.text, CENTER, 0, f("%d " DEG ", %d %%", p[0], p[1]));
    }
    Ui.y += h + 34;
}

static void tuning(void)
{
    static const char *const levels[] = {"By itself", "Always fast", "Always slow"};
    static const char *const fans[] = {"By itself", "My own curve"};
    static const int curve[5][2] = {{40, 0}, {55, 25}, {70, 45}, {85, 70}, {95, 100}};
    CARD *c = THE_CARD;
    ENGINE *e = c ? &c->engine : NULL;
    char why[256] = "";
    const char *no;
    int got, i;
    BOOL ready, same;

    switcher();
    if (!card_tunable(c, &no))
    {
        if (c)
        {
            ui_note("Nothing to tune on this card", no, Skin.info);
            slot_and_memory(c);
        }
        else
            no_card();
        return;
    }
    if (DraftOf != CardNow)
    {
        DraftOf = CardNow;
        Draft = Taken = e->now;
        Tried = FALSE;
    }
    if (!settings_same(&e->now, &Taken))
    {
        /* Follow the card, but a try that went back leaves the sliders for another go. */
        Taken = e->now;
        if (!Tried)
            Draft = Taken;
    }

    ui_words("Nothing you try stays by accident: new settings go back by themselves unless you press Keep, and after a crash the card starts as it came.", Skin.dim);
    Ui.y += 14;
    if (e->trouble)
        ui_note("The card isn't back to normal yet", "Overpaw tries again every second. If this doesn't go away, restart the PC: that always puts the card back.", Skin.bad);
    if (e->saved.held_back)
        ui_note("Your own settings are switched off for now", "Last time ended in a crash, a freeze or a power cut while they were on. They are still saved: press \"My saved ones\" to look at them again.", Skin.warn);
    if (Test.on)
        test_running();
    else if (Test.trying && Test.result[0])
        ui_note(Test.good ? "All good" : "Too much for this card", Test.good ? "The test passed. Press Keep below if you want to stay with these." :
                f("%s The old ones are back. Take a small step down and try again.", Test.result), Test.good ? Skin.accent : Skin.bad);
    if (e->note[0] && !Test.trying)
        ui_note("Good to know", e->note, Skin.accent);

    Ui.enabled = !Test.on && !e->in_game && !e->trouble;
    number("GPU clock", "MHz", e->limits.core.rel ? "Added to the card's own speed. More is more frames, until it isn't stable any more." : "The highest speed. Faster is more frames, until it isn't stable any more.", &Draft.core_max, &e->limits.core, 5);
    number("Memory clock", "MHz", "Many cards don't like this one. Go in small steps.", &Draft.mem_max, &e->limits.mem, 2);
    number("Power limit", e->limits.power.rel ? "%" : "W", "Lower is cooler and quieter. Higher lets it stay fast for longer.", &Draft.power, &e->limits.power, 1);
    if (e->limits.volt)
    {
        int v = -Draft.volt;
        draw_text(Ui.c, Ui.left, Ui.y + 3, 14 | BOLD, Skin.text, LEFT, 0, "Undervolt");
        if (ui_slider(Ui.left + 170, Ui.y, Ui.width - 300, &v, 0, -VOLT_LOWEST, 5))
            Draft.volt = -v;
        draw_text(Ui.c, Ui.left + Ui.width, Ui.y + 3, 14 | BOLD, v ? Skin.warn : Skin.accent, RIGHT, 0, v ? f("-%d mV", v) : "0 mV");
        Ui.y += 40 + draw_words(Ui.c, Ui.left + 170, Ui.y + 27, Ui.width - 170, 13, Skin.dim, "Cooler, often faster too. More voltage isn't offered: it wears the card out.", TRUE);
    }
    if (e->limits.level)
    {
        draw_text(Ui.c, Ui.left, Ui.y + 8, 14 | BOLD, Skin.text, LEFT, 0, "Speed");
        got = ui_choice(Ui.left + 170, Ui.y, levels, 3, Draft.level);
        if (got >= 0)
            Draft.level = got;
        Ui.y += 50;
    }
    if (e->limits.fan)
    {
        draw_text(Ui.c, Ui.left, Ui.y + 8, 14 | BOLD, Skin.text, LEFT, 0, "Fan");
        got = ui_choice(Ui.left + 170, Ui.y, fans, 2, Draft.fan_n != 0);
        if (got == 0)
            Draft.fan_n = 0;
        if (got == 1 && !Draft.fan_n)
        {
            Draft.fan_n = 5;
            CopyMemory(Draft.fan, curve, sizeof(curve));
        }
        Ui.y += 52;
        if (Draft.fan_n)
            fan_editor();
    }

    slot_and_memory(c);

    same = settings_same(&Draft, &e->now);
    ready = Ui.enabled && !same && settings_check(&Draft, &e->limits, why, sizeof(why));
    if (why[0])
    {
        ui_words(why, Skin.warn);
        Ui.y += 8;
    }
    {
        float x = Ui.left;
        BOOL all = Ui.enabled;
        Ui.enabled = ready;
        /* The test needs a 3D driver of our own; until then only the pretend card can do it. */
        if (c->pretend && ui_button(x, Ui.y, 158, "Try and test it", MAIN))
        {
            Tried = TRUE;
            test_start(60, &Draft);
        }
        if (ui_button(c->pretend ? x += 166 : x, Ui.y, 158, "Try for 30 seconds", c->pretend ? PLAIN : MAIN))
        {
            Tried = TRUE;
            Test.result[0] = 0;
            if (!tune_try(c, &Draft, 30))
                say("%s", e->error);
        }
        Ui.enabled = all && !same;
        if (ui_button(x += 166, Ui.y, 84, "Forget", PLAIN))
        {
            Draft = e->now;
            Tried = FALSE;
            Test.result[0] = 0;
        }
        Ui.enabled = all && !settings_stock(&e->now);
        if (ui_button(x += 92, Ui.y, 110, "As it came", PLAIN))
        {
            Tried = FALSE;
            Test.result[0] = 0;
            say(tune_stock(c) ? "The card runs as it came, at the next start of the PC too." : "%s", e->error);
        }
        Ui.enabled = all && e->saved.there && !settings_same(&e->saved.s, &Draft);
        if (x + 118 + 126 <= Ui.left + Ui.width)
            x += 118;
        else
            x = Ui.left, Ui.y += 44;
        if (ui_button(x, Ui.y, 126, "My saved ones", PLAIN))
            Draft = e->saved.s;
        Ui.enabled = all;
        Ui.y += 56;
    }

    {
        int on = e->saved.at_start;
        BOOL all = Ui.enabled;
        const char *name = NULL;
        if (set_at_start() >= 0)
            name = Sets[set_at_start()].name;
        Ui.enabled = all && (on || e->saved.there) && !e->pending;
        if (row_switch("Set on boot", name ? f("Your profile \"%s\" comes at every start of the PC, before games and other programs.", name) :
                       on ? f("This comes at every start of the PC: %s.", profile_words(&e->saved.start, &e->limits)) :
                       e->saved.there ? "The settings you kept come back at every start of the PC. After a crash the fast ones wait until you say so; those that only make the card calmer stay." :
                       "Off until you turn it on. Keep some settings first, then they can come back at every start of the PC.", &on, FALSE))
            say(tune_at_start(c, on) ? on ? "On. Your settings come back at every start." : "Off. The card starts as it came." : "%s", e->error);
        Ui.enabled = all;
    }

    ui_heading("Profiles");
    if (!SetCount)
    {
        ui_words("Settings under a name, such as Quiet evening. Switch between them with one press, here or on Home, let one come at every start, or give one to a game.", Skin.dim);
        Ui.y += 10;
    }
    for (i = 0; i < SetCount; i++)
    {
        int starts = set_starts(i);
        BOOL all = Ui.enabled, on = settings_same(&e->now, &Sets[i].s);
        draw_text(Ui.c, Ui.left, Ui.y, 14 | BOLD, Skin.text, LEFT, Ui.width - 290, Sets[i].name);
        draw_text(Ui.c, Ui.left, Ui.y + 19, 13, Skin.dim, LEFT, Ui.width - 290, profile_words(&Sets[i].s, &e->limits));
        Ui.enabled = all && !e->pending;
        if (ui_button(Ui.left + Ui.width - 274, Ui.y, 86, on ? "In use" : "Use", on ? ON : PLAIN) && !on)
            profile_use(i);
        Ui.enabled = all;
        if (ui_button(Ui.left + Ui.width - 180, Ui.y, 86, "Change", PLAIN))
        {
            /* Under the same name it replaces this one. */
            Draft = Sets[i].s;
            Tried = TRUE;
            lstrcpynA(SetName, Sets[i].name, sizeof(SetName));
            say("Its settings are on the sliders above. Try and keep them, then save them under the same name.");
        }
        if (ui_button(Ui.left + Ui.width - 86, Ui.y, 86, "Delete", PLAIN))
        {
            if (starts && !tune_at_start(c, FALSE))
                say("%s", e->error);
            else
                sets_remove(i);
            break;
        }
        Ui.y += 44;
        if (ui_switch(Ui.left, Ui.y, &starts))
        {
            if (starts ? tune_start_with(c, &Sets[i].s) : tune_at_start(c, FALSE))
                say(starts ? "On. \"%s\" comes at every start of the PC." : "Off. The card starts as it came.", Sets[i].name);
            else
                say("%s", e->error);
        }
        draw_text(Ui.c, Ui.left + 58, Ui.y + 3, 13, Skin.dim, LEFT, Ui.width - 60, settings_gentle(&Sets[i].s, &e->limits) ?
                  "At every start, also after a crash" : "At every start, but not after a crash");
        Ui.y += 46;
    }
    {
        /* Only what this card really runs, and was kept, can become a profile. */
        BOOL all = Ui.enabled, kept = !e->pending && !settings_stock(&e->now);
        int id;
        if (!kept)
            ui_words("Keep some settings of your own first, then you can save them as a profile here.", Skin.dim);
        else
        {
            ui_hit(Ui.left, Ui.y, 260, 36, &id);
            Ui.typing = Ui.focus == id;
            draw_box(Ui.c, Ui.left, Ui.y, 260, 36, 8, Skin.page, Skin.page);
            draw_edge(Ui.c, Ui.left, Ui.y, 260, 36, 8, 1.4f, Ui.typing ? Skin.accent : Skin.line);
            draw_text(Ui.c, Ui.left + 14, Ui.y + 8, 14, SetName[0] ? Skin.text : Skin.dim, LEFT, 236,
                      SetName[0] || Ui.typing ? f("%s%s", SetName, Ui.typing ? "|" : "") : "A name, such as Quiet evening");
            Ui.enabled = all && SetName[0];
            if (ui_button(Ui.left + 270, Ui.y, 150, "Save profile", MAIN))
            {
                if (sets_add(SetName, &e->now))
                {
                    say("Saved. You can switch to it on Home, and give it to a game on the page Games.");
                    SetName[0] = 0;
                }
                else
                    say(SetCount == MAX_SETS ? "%d profiles are the most. Delete one first." : "That couldn't be saved.", MAX_SETS);
            }
        }
        Ui.enabled = all;
        Ui.y += 48;
    }
    Ui.enabled = TRUE;
}

void page_typed(WCHAR ch)
{
    int n = lstrlenA(SetName), k;
    if (ch == '\b')
    {
        while (n && (SetName[--n] & 0xC0) == 0x80)
            ;
        SetName[n] = 0;
    }
    else if (ch >= ' ' && n < sizeof(SetName) - 4)
    {
        k = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, SetName + n, sizeof(SetName) - 1 - n, NULL, NULL);
        SetName[n + k] = 0;
    }
}

/* ---- Stress test ---- */

static void testing(void)
{
    static const int row[] = {M_TEMP, M_POWER, M_CORE, M_FAN};
    static const char *const names[] = {"1 minute", "3 minutes", "10 minutes"};
    static const int length[] = {60, 180, 600};
    CARD *c = THE_CARD;
    const char *no;
    int got;

    switcher();
    if (!card_tunable(c, &no) || !c->pretend)
    {
        if (c)
            ui_note("No test for this card yet", "The test has to work the card hard through a 3D driver, and PawOS doesn't have one yet.", Skin.info);
        else
            no_card();
        return;
    }
    ui_words("Works the card as hard as it can and compares every answer. Wrong answers mean the settings are too much, long before a game would crash. "
             "It stops by itself 3 degrees below the card's limit.", Skin.dim);
    Ui.y += 18;
    if (c->pretend)
        ui_note("This is a rehearsal", "The pretend card only plays along. The real test needs PawOS's 3D driver.", Skin.warn);
    if (Test.on)
        test_running();
    else
    {
        got = ui_choice(Ui.left, Ui.y, names, 3, Minutes);
        if (got >= 0)
            Minutes = got;
        Ui.y += 48;
        Ui.enabled = !c->engine.pending && !c->engine.trouble;
        if (ui_button(Ui.left, Ui.y, 150, "Start the test", MAIN))
            test_start(length[Minutes], NULL);
        Ui.enabled = TRUE;
        Ui.y += 60;
    }
    if (!Test.on && Test.result[0])
        ui_note(Test.good ? "All good" : "Not this time", f("%s Hottest: %.0f " DEG ".", Test.result, Test.hottest), Test.good ? Skin.accent : Skin.bad);
    big_row(c, row, 4);
}

/* ---- Graphics ---- */

/* What NVIDIA's own driver can do to a picture. It does it by itself, so these work today. */
static void nvidia_rules(void)
{
    const char *bad = rules_trouble();
    int i, k, got;

    ui_heading("NVIDIA's own settings");
    ui_words("They count for every game and start with the next one you open. A game with a profile of its own in NVIDIA's list keeps that.", Skin.dim);
    Ui.y += 8;
    if (bad)
        ui_note("That didn't work", bad, Skin.bad);
    for (i = 0; i < RULE_COUNT; i++)
    {
        const RULE *r = &Rules[i];
        UINT now = rule_now(i);
        draw_text(Ui.c, Ui.left, Ui.y, 14 | BOLD, Skin.text, LEFT, 0, r->name);
        Ui.y += 20;
        ui_words(r->what, Skin.dim);
        Ui.y += 6;
        if (r->n)
        {
            for (k = 0; k < r->n && r->values[k] != now; k++)
                ;
            got = ui_choice(Ui.left, Ui.y, r->names, r->n, k < r->n ? k : -1);
            if (k == r->n)
                draw_text(Ui.c, Ui.left + Ui.width, Ui.y + 8, 13, Skin.dim, RIGHT, 0, "set by another program");
            if (got >= 0)
                rule_set(i, r->values[got]);
            Ui.y += 54;
        }
        else
        {
            int v = now ? (int)now : r->hi;
            if (ui_slider(Ui.left, Ui.y, Ui.width - 120, &v, r->lo, r->hi, 5))
                rule_set(i, v >= r->hi ? 0 : (UINT)v);
            draw_text(Ui.c, Ui.left + Ui.width, Ui.y + 3, 14 | BOLD, Skin.accent, RIGHT, 0, now ? f("%u FPS", now) : "none");
            Ui.y += 44;
        }
    }
    if (ui_button(Ui.left, Ui.y, ui_button_width("All back to normal"), "All back to normal", PLAIN))
    {
        rules_normal();
        say("NVIDIA's settings are as they came with the driver.");
    }
    Ui.y += 60;
    ui_heading("For every kind of card");
}

static void amd_tweaks(void)
{
    const char *bad = tweaks_trouble();
    int i, k, got;

    ui_heading("AMD's own settings");
    ui_words("They count for every game and for all of AMD's cards in this PC. Some switch others off: Chill and Anti-Lag don't go together.", Skin.dim);
    Ui.y += 8;
    if (bad)
        ui_note("That didn't work", bad, Skin.bad);
    for (i = 0; i < TWEAK_COUNT; i++)
    {
        const TWEAK *w = &Tweaks[i];
        TWEAKNOW t = tweak_now(i);
        UINT v = w->values[1] == TWEAK_ON ? t.v & TWEAK_ON : t.v;
        if (!t.there)
            continue;
        draw_text(Ui.c, Ui.left, Ui.y, 14 | BOLD, Skin.text, LEFT, 0, w->name);
        Ui.y += 20;
        ui_words(w->what, Skin.dim);
        Ui.y += 6;
        for (k = 0; k < w->n && w->values[k] != v; k++)
            ;
        got = ui_choice(Ui.left, Ui.y, w->names, w->n, k < w->n ? k : -1);
        if (k == w->n)
            draw_text(Ui.c, Ui.left + Ui.width, Ui.y + 8, 13, Skin.dim, RIGHT, 0, "set by another program");
        if (got >= 0)
            tweak_set(i, w->values[1] == TWEAK_ON ? w->values[got] | (t.v & ~TWEAK_ON) : w->values[got]);
        Ui.y += 54;
        if (w->number && t.hi && (t.v & TWEAK_ON))
        {
            int a = t.v & 4095, b = t.v >> 12 & 4095;
            BOOL moved = ui_slider(Ui.left + 130, Ui.y, Ui.width - 250, &a, t.lo, t.hi, t.step);
            draw_text(Ui.c, Ui.left, Ui.y + 3, 13, Skin.dim, LEFT, 0, w->number);
            draw_text(Ui.c, Ui.left + Ui.width, Ui.y + 3, 14 | BOLD, Skin.accent, RIGHT, 0, f("%d %s", a, w->unit));
            Ui.y += 38;
            if (w->number2)
            {
                if (moved)
                    b = max(a, b);
                if (ui_slider(Ui.left + 130, Ui.y, Ui.width - 250, &b, t.lo, t.hi, t.step))
                    a = min(a, b), moved = TRUE;
                draw_text(Ui.c, Ui.left, Ui.y + 3, 13, Skin.dim, LEFT, 0, w->number2);
                draw_text(Ui.c, Ui.left + Ui.width, Ui.y + 3, 14 | BOLD, Skin.accent, RIGHT, 0, f("%d %s", b, w->unit));
                Ui.y += 38;
            }
            if (moved)
                tweak_set(i, TWEAK_ON | a | (w->number2 ? b << 12 : 0));
            Ui.y += 8;
        }
    }
    if (ui_button(Ui.left, Ui.y, ui_button_width("All back to normal"), "All back to normal", PLAIN))
    {
        tweaks_normal();
        say("AMD's settings are as they came with the driver.");
    }
    Ui.y += 60;
    ui_heading("For every kind of card");
}

static void graphics(void)
{
    const CARD *c = THE_CARD;
    if (c && c->maker && c->vendor == VENDOR_NVIDIA && rules_there())
        nvidia_rules();
    if (c && c->maker && c->vendor == VENDOR_AMD && tweaks_there())
        amd_tweaks();
    ui_note("Saved now, working later", "These need a 3D driver, and PawOS is still growing one. What you choose is kept, and starts to work when the driver can do it.", Skin.warn);
    if (looks_rows(&Looks))
        settings_save();
    ui_words("Smooth in-between frames aren't here: they need a 3D driver first, and an open way to make them.", Skin.dim);
    Ui.y += 10;
}

/* ---- Display ---- */

static void display(void)
{
    static const char *const scaling[] = {"Fill, keep the shape", "Stretch", "Leave it small"};
    static MODE pick;
    const char *names[60];
    int i, n = 0, hz = 0, now = -1, got, at[60];

    if (!pick.w)
        pick = ModeNow;
    ui_heading("Resolution");
    for (i = 0; i < ModeCount && n < 60; i++)
        if (!i || Modes[i].w != Modes[i - 1].w || Modes[i].h != Modes[i - 1].h)
        {
            if (Modes[i].w == pick.w && Modes[i].h == pick.h)
                now = n;
            at[n] = i;
            names[n++] = f("%d x %d", Modes[i].w, Modes[i].h);
        }
    if (n)
    {
        got = ui_choice(Ui.left, Ui.y, names, n, now);
        if (got >= 0)
            pick = Modes[at[got]];
        Ui.y += 54;
    }
    if (!ModeCount)
        ui_words("The screen's driver doesn't list any sizes.", Skin.dim);

    ui_heading("Refresh rate");
    for (i = 0, n = 0, now = 0; i < ModeCount && n < 12; i++)
        if (Modes[i].w == pick.w && Modes[i].h == pick.h)
        {
            if (Modes[i].hz == pick.hz)
                now = n;
            hz = Modes[i].hz;
            at[n] = i;
            names[n++] = hz > 1 ? f("%d Hz", hz) : "The screen decides";
        }
    got = ui_choice(Ui.left, Ui.y, names, n, now);
    if (got >= 0)
        pick = Modes[at[got]];
    if (n)
        pick = got >= 0 ? pick : Modes[at[now]];
    Ui.y += 50;
    Ui.enabled = memcmp(&pick, &ModeNow, sizeof(pick)) != 0 && !ModeBack;
    if (ui_button(Ui.left, Ui.y, 130, "Use this", MAIN) && !mode_try(&pick))
        say("The screen didn't take that one.");
    Ui.enabled = TRUE;
    Ui.y += 40;
    Ui.y += 22;

    ui_heading("With a graphics driver");
    got = row_switch("Adaptive Sync", "The screen waits for each frame, so nothing tears or stutters. Needs a screen that can do it.", &Options.adaptive, TRUE);
    got |= row_switch("10-bit color", "Smoother skies and shadows on screens that can show it.", &Options.tenbit, TRUE);
    draw_text(Ui.c, Ui.left, Ui.y, 14 | BOLD, Skin.text, LEFT, 0, "Scaling");
    waits(Ui.left + Ui.width, Ui.y);
    Ui.y += 26;
    i = ui_choice(Ui.left, Ui.y, scaling, 3, Options.scaling);
    if (i >= 0)
        Options.scaling = i, got = TRUE;
    Ui.y += 48;
    if (got > 0 || i >= 0)
        settings_save();
}

/* ---- Capture ---- */

static void capture(void)
{
    ui_heading("Screenshots");
    ui_words("Ctrl+Shift+S takes one at any time while Overpaw runs. They go to Pictures, folder Overpaw.", Skin.dim);
    Ui.y += 10;
    if (ui_button(Ui.left, Ui.y, 170, "Take one now", MAIN))
        PostMessageW(Window, WM_HOTKEY, 2, 0);
    if (ui_button(Ui.left + 178, Ui.y, 150, "Open the folder", PLAIN))
    {
        WCHAR path[MAX_PATH];
        if (own_folder(path, L"", CSIDL_MYPICTURES))
            ShellExecuteW(Window, L"open", path, NULL, NULL, SW_SHOWNORMAL);
        else
            say("There's no folder yet: Overpaw found no disk it can write to.");
    }
    Ui.y += 64;
    ui_heading("Numbers over your game");
    if (row_switch("Show them", "A small strip in the corner with temperature, load and fan speed. Ctrl+Shift+O switches it. It stays above the desktop and games in a "
                   "window; full-screen games need the 3D driver, and so does the frame counter.", &Options.overlay, FALSE))
    {
        overlay_show(Options.overlay);
        settings_save();
    }
    Ui.y += 10;
    ui_heading("Video");
    ui_words("Pawparazzi records the screen with the PC's sound, and draws on pictures. Win+Shift+R starts and stops it at any time.", Skin.dim);
    Ui.y += 10;
    if (ui_button(Ui.left, Ui.y, 170, "Record the screen", MAIN) && (INT_PTR)ShellExecuteW(Window, NULL, L"pawsnap.exe", L"/record", NULL, SW_SHOWNORMAL) <= 32)
        say("Pawparazzi isn't on this PC.");
    if (ui_button(Ui.left + 178, Ui.y, 190, "A picture to draw on", PLAIN) && (INT_PTR)ShellExecuteW(Window, NULL, L"pawsnap.exe", L"/shot", NULL, SW_SHOWNORMAL) <= 32)
        say("Pawparazzi isn't on this PC.");
    Ui.y += 54;
    ui_words("Instant replay and streaming aren't in yet. They need the part of the card that turns pictures into video without slowing the game down.", Skin.dim);
}

/* ---- Settings ---- */

static void options(void)
{
    static char cpu[128], ram[128], adapter[128], driver[128];
    const char *rows[12][2];
    int i, n = 0;

    if (!cpu[0])
        pc_describe(cpu, ram, adapter, driver, 128);
    if (row_switch("Stay when I close the window", "Overpaw waits as a small picture next to the clock, so the keys, the numbers over your game and the games' own sets keep working.", &Options.tray, FALSE))
        settings_save();

    ui_heading("Keys");
    rows[n][0] = "Ctrl+Shift+P", rows[n++][1] = "Open Overpaw";
    rows[n][0] = "Ctrl+Shift+O", rows[n++][1] = "Numbers over your game, on and off";
    rows[n][0] = "Ctrl+Shift+S", rows[n++][1] = "Screenshot";
    for (i = 0; i < n; i++, Ui.y += 26)
    {
        draw_text(Ui.c, Ui.left, Ui.y, 14 | BOLD, Skin.accent, LEFT, 0, rows[i][0]);
        draw_text(Ui.c, Ui.left + 160, Ui.y, 14, Skin.text, LEFT, Ui.width - 160, rows[i][1]);
    }
    Ui.y += 18;

    ui_heading("This PC");
    n = 0;
    rows[n][0] = "Processor", rows[n++][1] = cpu;
    rows[n][0] = "Memory", rows[n++][1] = ram;
    rows[n][0] = "Screen picture", rows[n++][1] = plain_picture(driver) ? f("PawOS's plain screen driver (%s)", driver) : f("%s (%s)", adapter, driver);
    if (!FoundCount)
        rows[n][0] = "Graphics card", rows[n++][1] = CardNow < 0 ? "None found that Overpaw knows" : Cards[CardNow].name;
    for (i = 0; i < FoundCount && i < 4; i++)
        rows[n][0] = i ? "" : "Graphics card", rows[n++][1] = f("%s%s: %s", Found[i].name, Found[i].inside ? " in the processor" : "", driver_words(&Found[i]));
    rows[n][0] = "Overpaw", rows[n++][1] = VERSION " by Rune Paw";
    for (i = 0; i < n; i++, Ui.y += 26)
    {
        draw_text(Ui.c, Ui.left, Ui.y, 14, Skin.dim, LEFT, 0, rows[i][0]);
        draw_text(Ui.c, Ui.left + 160, Ui.y, 14 | BOLD, Skin.text, LEFT, Ui.width - 160, rows[i][1]);
    }
    Ui.y += 18;
    ui_words("No ads, no account, no counting what you do. Overpaw never goes online.", Skin.accent);
    Ui.y += 10;
}

void page_draw(int page)
{
    static void (*const pages[PAGE_COUNT])(void) = {home, games, live, tuning, testing, graphics, display, capture, options};
    pages[page]();
}

/* ---- the strip over the game ---- */

void overlay_draw(CANVAS *c)
{
    static const struct { int m; const char *name; } show[] = {{M_TEMP, "GPU"}, {M_BUSY, "Load"}, {M_POWER, "Power"}, {M_FAN, "Fan"}, {M_CPU, "CPU"}, {M_RAM, "RAM"}};
    float x = 14;
    int i;
    for (i = 0; i < c->w * c->h; i++)
        c->px[i] = Skin.face & 0xffffff;
    for (i = 0; i < ARRAYSIZE(show); i++)
    {
        const char *v = value(show[i].m);
        if (!v[0])
            continue;
        x += draw_text(c, x, 5, 13, Skin.dim, LEFT, 0, show[i].name) + 5;
        x += draw_text(c, x, 5, 13 | BOLD, *Metrics[show[i].m].col, LEFT, 0, f("%s %s", v, Metrics[show[i].m].unit)) + 16;
    }
    c->clip.right = (int)(x * c->s); /* how wide the strip has to be */
}
