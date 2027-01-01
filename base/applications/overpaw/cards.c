/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The cards in this PC, and what they said lately
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#include "overpaw.h"
#include "pawcard.h"

const METRIC Metrics[M_COUNT] = {
    {"GPU temperature", "\xC2\xB0""C", "%.0f", &Skin.heading}, {"Memory temperature", "\xC2\xB0""C", "%.0f", &Skin.info},
    {"GPU load", "%", "%.0f", &Skin.accent},                  {"Power draw", "W", "%.0f", &Skin.warn},
    {"GPU clock", "MHz", "%.0f", &Skin.accent},               {"Memory clock", "MHz", "%.0f", &Skin.info},
    {"Fan speed", "RPM", "%.0f", &Skin.accent},               {"Graphics memory", "GB", "%.1f", &Skin.info},
    {"GPU voltage", "mV", "%.0f", &Skin.warn},             {"Processor load", "%", "%.0f", &Skin.accent},
    {"PC memory", "GB", "%.1f", &Skin.info}};

CARD Cards[MAX_CARDS];
int CardCount, CardNow = -1;
BOOL Aside;
float History[M_COUNT][HISTORY];
TEST Test;

double seconds(void)
{
    static LARGE_INTEGER per;
    LARGE_INTEGER t;
    if (!per.QuadPart)
        QueryPerformanceFrequency(&per);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / per.QuadPart;
}

/* ---- the real card, through the driver (pawcard.h) ---- */

static int real_read(void *ctx, const char *name, char *buf, int size)
{
    DWORD n;
    return DeviceIoControl(*(HANDLE *)ctx, IOCTL_PAWCARD_READ, (void *)name, lstrlenA(name) + 1, buf, size, &n, NULL) ? (int)n : -1;
}

/* ---- where a pretend card's engine remembers things: Overpaw's ini file ---- */

static int marked(void *ctx) { return ini_int(((CARD *)ctx)->section, L"OwnSettingsAreOn", 0); }
static int mark(void *ctx, int on)
{
    /* A pretend card has nothing to protect, so it also plays along on the read-only live disc. */
    return (ini_put(((CARD *)ctx)->section, L"OwnSettingsAreOn", on) && ini_flush()) || ((CARD *)ctx)->pretend;
}

static void start_section(const WCHAR *sec, WCHAR *start)
{
    wsprintfW(start, L"%s AtStart", sec);
}

static int load(void *ctx, SAVED *s)
{
    const WCHAR *sec = ((CARD *)ctx)->section;
    WCHAR start[64];
    ZeroMemory(s, sizeof(*s));
    s->there = ini_int(sec, L"Saved", 0);
    s->at_start = ini_int(sec, L"AtStart", 0);
    s->held_back = ini_int(sec, L"HeldBack", 0);
    settings_from_ini(sec, &s->s);
    start_section(sec, start);
    settings_from_ini(start, &s->start);
    if (settings_stock(&s->start))
        s->start = s->s;
    return 1;
}

static int save(void *ctx, const SAVED *s)
{
    const WCHAR *sec = ((CARD *)ctx)->section;
    WCHAR start[64];
    settings_to_ini(sec, &s->s);
    start_section(sec, start);
    settings_to_ini(start, &s->start);
    return ini_put(sec, L"Saved", s->there) && ini_put(sec, L"HeldBack", s->held_back) && ini_put(sec, L"AtStart", s->at_start) && ini_flush();
}

/* A maker's driver has no such files; its answers come from maker.c. */
static int no_read(void *ctx, const char *name, char *buf, int size)
{
    return -1;
}

static BOOL knows_something(const READING *r)
{
    return HAVE(r->edge) || HAVE(r->hotspot) || HAVE(r->core) || HAVE(r->busy) || HAVE(r->power) || HAVE(r->fan_rpm) || HAVE(r->vram_used);
}

/* ---- a real card is asked in a thread of its own: one that has to wake up first takes a second or two, and the window must not wait for it ---- */

struct EYES
{
    HANDLE device, stop, thread;
    FILES files;
    CRITICAL_SECTION lock;
    READING r;
    BOOL seen;
};

static DWORD WINAPI look(void *p)
{
    EYES *e = p;
    do
    {
        READING r;
        card_read(&e->files, &r);
        EnterCriticalSection(&e->lock);
        e->r = r;
        e->seen = TRUE;
        LeaveCriticalSection(&e->lock);
    } while (WaitForSingleObject(e->stop, 1000) == WAIT_TIMEOUT);
    return 0;
}

static void eyes_close(CARD *c)
{
    EYES *e = c->eyes;
    c->eyes = NULL;
    if (!e)
        return;
    SetEvent(e->stop);
    /* A driver that hangs keeps its thread and its room; both end with the program. */
    if (e->thread && WaitForSingleObject(e->thread, 3000) != WAIT_OBJECT_0)
        return;
    if (e->thread)
        CloseHandle(e->thread);
    if (e->device != INVALID_HANDLE_VALUE)
        CloseHandle(e->device);
    CloseHandle(e->stop);
    DeleteCriticalSection(&e->lock);
    free(e);
}

static void eyes_open(CARD *c, int number)
{
    EYES *e = calloc(1, sizeof(EYES));
    if (!e)
        return;
    e->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!e->stop)
    {
        free(e);
        return;
    }
    InitializeCriticalSection(&e->lock);
    e->device = door_open(number, GENERIC_READ);
    e->files.read = real_read;
    e->files.ctx = &e->device;
    c->eyes = e;
    if (e->device != INVALID_HANDLE_VALUE)
        e->thread = CreateThread(NULL, 0, look, e, 0, NULL);
    if (!e->thread)
        eyes_close(c);
}

static void real_look(CARD *c)
{
    BOOL first = FALSE;
    if (!c->eyes)
        return;
    EnterCriticalSection(&c->eyes->lock);
    if (c->eyes->seen)
    {
        first = !c->seen;
        c->seen = TRUE;
        c->r = c->eyes->r;
    }
    LeaveCriticalSection(&c->eyes->lock);
    if (first && !knows_something(&c->r))
    {
        /* This driver can't say how its card is doing. An open door may cost it memory on the card, so close it. */
        eyes_close(c);
        CloseHandle(c->device);
        c->device = INVALID_HANDLE_VALUE;
        c->files.read = no_read;
    }
}

static void nothing_read(READING *r)
{
    double *v = (double *)r;
    int i;
    for (i = 0; i < sizeof(*r) / sizeof(double); i++)
        v[i] = NONE;
}

static void refresh(CARD *c)
{
    if (c->pretend)
        card_read(&c->files, &c->r);
    else if (!c->maker)
        real_look(c);
    else if (maker_told(c->vendor, c->bus, &c->told))
        c->r = c->told.r;
    else
    {
        nothing_read(&c->r);
        c->told.count = 0;
    }
}

static void add(CARD *c)
{
    if (!c->maker && !c->vendor)
        c->vendor = card_vendor(&c->files);
    if (c->pretend)
    {
        c->store.marked = marked;
        c->store.mark = mark;
        c->store.load = load;
        c->store.save = save;
        c->store.ctx = c;
        engine_start(&c->engine, &c->files, &c->store, seconds);
    }
    CardCount++;
}

void cards_start(BOOL pretend)
{
    static const char *const names[] = {"Pretend Radeon RX 6800", "Pretend GeForce (GTX kind)", "Pretend GeForce (RTX kind)"};
    int i;

    if (!pretend)
        drivers_look();
    for (i = 0; i < MAX_CARDS && !pretend; i++)
    {
        CARD *c = &Cards[CardCount];
        struct pawdoor_info info;
        ZeroMemory(c, sizeof(*c));
        c->device = door_open(i, GENERIC_READ);
        if (c->device == INVALID_HANDLE_VALUE)
            continue;
        c->files.read = real_read;
        c->files.ctx = &c->device;
        nothing_read(&c->r);
        card_text(&c->files, "name", c->name, sizeof(c->name));
        c->name[strcspn(c->name, "\r\n")] = 0;
        if (door_info(c->device, &info))
        {
            const char *title = card_title(info.vendor, info.device, info.revision, info.bus, &c->inside);
            c->vendor = info.vendor;
            c->bus = info.bus;
            if (!c->name[0])
                lstrcpynA(c->name, title, sizeof(c->name));
        }
        if (!c->name[0])
            lstrcpyA(c->name, "Graphics card");
        card_section(c->section, &c->files, i);
        eyes_open(c, i);
        add(c);
    }
    for (i = 0; i < FoundCount && CardCount < MAX_CARDS && !pretend; i++)
    {
        CARD *c = &Cards[CardCount];
        /* Whoever wants the maker's app gets it alone. */
        if (Found[i].driver != DRIVER_MAKER || app_in_charge(Found[i].vendor))
            continue;
        ZeroMemory(c, sizeof(*c));
        c->maker = TRUE;
        c->device = INVALID_HANDLE_VALUE;
        c->vendor = Found[i].vendor;
        c->bus = Found[i].bus;
        c->inside = Found[i].inside;
        lstrcpynA(c->name, Found[i].name, sizeof(c->name));
        c->files.read = no_read;
        c->files.ctx = c;
        wsprintfW(c->section, MAKER_SECTION, c->vendor, c->bus);
        add(c);
        maker_start(c->vendor);
    }
    Aside = !pretend && !CardCount && app_in_charge(0);
    for (i = 0; i < 3 && CardCount < MAX_CARDS && pretend; i++)
    {
        CARD *c = &Cards[CardCount];
        ZeroMemory(c, sizeof(*c));
        c->pretend = TRUE;
        c->device = INVALID_HANDLE_VALUE;
        lstrcpyA(c->name, names[i]);
        wsprintfW(c->section, L"Pretend%d", i);
        pretend_start(&c->p, i, &c->files, seconds);
        add(c);
    }
    for (i = 0; i < M_COUNT * HISTORY; i++)
        (&History[0][0])[i] = (float)NONE;
    cards_show(CardCount ? 0 : -1);
}

void cards_show(int i)
{
    int m, k;
    if (Test.on)
        test_stop("Stopped, because another card was picked.", FALSE);
    CardNow = i;
    for (m = 0; m < M_CPU; m++)
        for (k = 0; k < HISTORY; k++)
            History[m][k] = (float)NONE;
    sets_load();
    if (i >= 0)
        refresh(&Cards[i]);
}

double metric_now(int m)
{
    return History[m][HISTORY - 1];
}

double metric_top(int m)
{
    CARD *c = THE_CARD;
    double top = 100;
    int i;
    MEMORYSTATUSEX ms = {sizeof(ms)};

    switch (m)
    {
        case M_POWER: top = c && HAVE(c->r.power_cap) ? c->r.power_cap * 1.05 : 150; break;
        case M_CORE: top = c && c->engine.limits.core.ok ? c->engine.limits.core.hi : 2500; break;
        case M_MEM: top = c && HAVE(c->r.memtop) ? c->r.memtop * 1.1 : 1000; break;
        case M_FAN: top = 3300; break;
        case M_VRAM: top = c && c->r.vram_total > 0 ? c->r.vram_total : 8; break;
        case M_VOLT: top = 1300; break;
        case M_RAM: GlobalMemoryStatusEx(&ms); top = ms.ullTotalPhys / 1073741824.0; break;
    }
    for (i = 0; i < HISTORY; i++)
        if (History[m][i] > top)
            top = History[m][i];
    return top;
}

BOOL card_tunable(const CARD *c, const char **why)
{
    const LIMITS *l;
    if (!c)
        *why = "There is no card here that Overpaw can talk to yet.";
    else if (!c->pretend && !c->maker && c->device == INVALID_HANDLE_VALUE)
        *why = "This card's open driver doesn't pass on its speeds, fan or power limit yet, so there is nothing to change. When it learns to, the controls show up here by themselves.";
    else if (!c->pretend && !c->helped)
        *why = link_why();
    else
    {
        l = &c->engine.limits;
        if (l->core.ok || l->mem.ok || l->power.ok || l->fan || l->level || l->volt || c->engine.trouble)
            return TRUE;
        *why = c->maker ? "This card's driver doesn't let programs change its speeds, fan or power limit. That's common with laptops."
             : c->vendor == VENDOR_NVIDIA ? "The open NVIDIA driver doesn't let programs change this card's speeds, voltage or power limit. If it learns to, the controls show up here by themselves."
                                          : "The driver doesn't let programs change this card.";
    }
    return FALSE;
}

void test_start(int length, const SETTINGS *trying)
{
    CARD *c = THE_CARD;
    const char *why;
    if (!card_tunable(c, &why) || Test.on)
        return;
    ZeroMemory(&Test, sizeof(Test));
    if (trying)
    {
        /* The engine takes everything back by itself if this window hangs. */
        if (!tune_try(c, trying, length + 30))
        {
            say("%s", c->engine.error);
            return;
        }
        Test.trying = TRUE;
    }
    Test.on = TRUE;
    Test.length = length;
    Test.end = seconds() + length;
    c->p.load = 0.98;
}

void test_stop(const char *result, BOOL good)
{
    CARD *c = THE_CARD;
    Test.on = FALSE;
    Test.good = good;
    lstrcpynA(Test.result, result, sizeof(Test.result));
    if (!c)
        return;
    c->p.load = 0.06;
    if (Test.trying && !good)
        tune_undo(c);
}

void cards_tick(void)
{
    CARD *c = THE_CARD;
    MEMORYSTATUSEX ms = {sizeof(ms)};
    double v[M_COUNT];
    int i;

    for (i = 0; i < CardCount; i++)
        tune_tick(&Cards[i]);
    for (i = 0; i < M_COUNT; i++)
        v[i] = NONE;
    if (c)
    {
        READING *r = &c->r;
        refresh(c);
        v[M_TEMP] = HAVE(r->hotspot) ? r->hotspot : r->edge;
        v[M_MEMTEMP] = r->memtemp;
        v[M_BUSY] = r->busy;
        v[M_POWER] = r->power;
        v[M_CORE] = r->core;
        v[M_MEM] = r->mem;
        v[M_FAN] = r->fan_rpm;
        v[M_VRAM] = r->vram_used;
        v[M_VOLT] = r->volts;
    }
    v[M_CPU] = cpu_busy();
    if (GlobalMemoryStatusEx(&ms))
        v[M_RAM] = (ms.ullTotalPhys - ms.ullAvailPhys) / 1073741824.0;
    for (i = 0; i < M_COUNT; i++)
    {
        MoveMemory(&History[i][0], &History[i][1], (HISTORY - 1) * sizeof(float));
        History[i][HISTORY - 1] = (float)v[i];
    }

    if (Test.on && c)
    {
        double limit = HAVE(c->r.hotspot_limit) ? c->r.hotspot_limit : 100;
        if (v[M_TEMP] > Test.hottest)
            Test.hottest = (float)v[M_TEMP];
        if (Test.trying && !c->engine.pending)
            test_stop(c->engine.note[0] ? c->engine.note : "The settings went back during the test.", FALSE);
        else if (!HAVE(v[M_TEMP]))
            test_stop("Stopped: the temperature can't be read.", FALSE);
        else if (v[M_TEMP] >= limit - 3)
            test_stop("Stopped: the card got too hot.", FALSE);
        else if (seconds() > Test.end - Test.length + 5 && pretend_miscalculates(&c->p))
            test_stop("Failed: the card gave wrong answers with these settings.", FALSE);
        else if (seconds() >= Test.end)
            test_stop("Passed. Every answer was right.", TRUE);
    }
}

BOOL cards_again(void)
{
    static int apps = -1;
    int i, now, changed;

    if (Test.on || (CardNow >= 0 && Cards[0].pretend))
        return FALSE;
    app_new();
    for (now = i = 0; i < 2; i++)
        now = now * 4 + (Apps[i].there ? 2 : 0) + (Apps[i].on ? 1 : 0);
    changed = drivers_look() || (apps >= 0 && now != apps);
    apps = now;
    if (!changed)
        return FALSE;
    cards_finish();
    CardCount = 0;
    CardNow = -1;
    cards_start(FALSE);
    return TRUE;
}

void cards_finish(void)
{
    int i;
    if (Test.on)
        test_stop("", FALSE);
    for (i = 0; i < CardCount; i++)
    {
        /* What a real card runs belongs to the helper, and stays on when this window closes. */
        if (Cards[i].pretend)
            engine_finish(&Cards[i].engine);
        eyes_close(&Cards[i]);
        if (Cards[i].device != INVALID_HANDLE_VALUE)
            CloseHandle(Cards[i].device);
    }
    link_close();
    maker_stop();
}
