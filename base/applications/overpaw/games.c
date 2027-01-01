/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Settings, for everything and for each game
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#include "overpaw.h"
#include <tlhelp32.h>

GAME Games[MAX_GAMES];
int GameCount;
TUNESET Sets[MAX_SETS];
int SetCount;
LOOKS Looks;
struct OPTIONS Options;
BOOL CanSave;

static const WCHAR *ini(void)
{
    static WCHAR path[MAX_PATH];
    if (!path[0])
        own_folder(path, L"overpaw.ini", CSIDL_APPDATA);
    return path;
}

int ini_int(const WCHAR *section, const WCHAR *key, int other)
{
    WCHAR t[16];
    /* GetPrivateProfileInt doesn't promise to read a minus sign. */
    return GetPrivateProfileStringW(section, key, L"", t, ARRAYSIZE(t), ini()) ? _wtoi(t) : other;
}

BOOL ini_put(const WCHAR *section, const WCHAR *key, int v)
{
    WCHAR t[16];
    wsprintfW(t, L"%d", v);
    return WritePrivateProfileStringW(section, key, t, ini());
}

BOOL ini_text(const WCHAR *section, const WCHAR *key, const WCHAR *v)
{
    return WritePrivateProfileStringW(section, key, v, ini());
}

/* Out of every cache and onto the disk. */
BOOL ini_flush(void)
{
    HANDLE h;
    BOOL ok;
    WritePrivateProfileStringW(NULL, NULL, NULL, ini());
    h = CreateFileW(ini(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    ok = FlushFileBuffers(h);
    CloseHandle(h);
    return ok;
}

void settings_to_ini(const WCHAR *sec, const SETTINGS *s)
{
    WCHAR t[128] = L"", *p = t;
    int i;
    ini_put(sec, L"GpuClock", s->core_max);
    ini_put(sec, L"MemoryClock", s->mem_max);
    ini_put(sec, L"Voltage", s->volt);
    ini_put(sec, L"PowerLimit", s->power);
    ini_put(sec, L"SpeedMode", s->level);
    ini_put(sec, L"NoIdleSleep", s->awake);
    ini_put(sec, L"PciExpress", s->link);
    for (i = 0; i < s->fan_n; i++)
        p += wsprintfW(p, L"%d:%d ", s->fan[i][0], s->fan[i][1]);
    ini_text(sec, L"FanCurve", t);
}

/* Whatever is wrong in here is caught by settings_check before it reaches a card. */
void settings_from_ini(const WCHAR *sec, SETTINGS *s)
{
    WCHAR t[128], *p = t;
    ZeroMemory(s, sizeof(*s));
    s->core_max = ini_int(sec, L"GpuClock", 0);
    s->mem_max = ini_int(sec, L"MemoryClock", 0);
    s->volt = ini_int(sec, L"Voltage", 0);
    s->power = ini_int(sec, L"PowerLimit", 0);
    s->level = ini_int(sec, L"SpeedMode", 0);
    s->awake = ini_int(sec, L"NoIdleSleep", 0);
    s->link = ini_int(sec, L"PciExpress", 0);
    GetPrivateProfileStringW(sec, L"FanCurve", L"", t, ARRAYSIZE(t), ini());
    while (*p && s->fan_n < FAN_POINTS)
    {
        s->fan[s->fan_n][0] = wcstol(p, &p, 10);
        if (*p != ':')
            break;
        s->fan[s->fan_n++][1] = wcstol(p + 1, &p, 10);
        while (*p == ' ')
            p++;
    }
}

/* ---- the looks: kept in the registry, where the rest of PawOS can read them ---- */

#define GRAPHICS_KEY L"Software\\PawOS\\Graphics"

static void looks(const WCHAR *key, LOOKS *l, BOOL write)
{
    const struct { const WCHAR *name; int *v; } e[] = {
        {L"AutoFSR", &l->auto_fsr}, {L"Sharpen", &l->sharpen}, {L"FrameLimit", &l->fps_limit}, {L"LowLag", &l->low_lag},
        {L"CalmWhenIdle", &l->calm}, {L"VSync", &l->vsync}, {L"WholePixels", &l->whole_pixels}};
    HKEY k;
    int i;
    if (!write)
        ZeroMemory(l, sizeof(*l));
    if (RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS)
        return;
    for (i = 0; i < ARRAYSIZE(e); i++)
    {
        DWORD v = *e[i].v, n = sizeof(v), type;
        if (write)
            RegSetValueExW(k, e[i].name, 0, REG_DWORD, (BYTE *)&v, sizeof(v));
        else if (RegQueryValueExW(k, e[i].name, NULL, &type, (BYTE *)&v, &n) == ERROR_SUCCESS && type == REG_DWORD && v <= 1000)
            *e[i].v = v;
    }
    RegCloseKey(k);
}

static const WCHAR *exe_of(const GAME *g)
{
    const WCHAR *p = wcsrchr(g->path, '\\');
    return p ? p + 1 : g->path;
}

static void game_key(const GAME *g, WCHAR *key)
{
    wsprintfW(key, GRAPHICS_KEY L"\\Games\\%.120s", exe_of(g));
}

void settings_load(void)
{
    WCHAR sec[32], key[256], t[64];
    int i;

    CanSave = ini_put(L"Options", L"Started", 1) && ini_flush();
    looks(GRAPHICS_KEY, &Looks, FALSE);
    Options.overlay = ini_int(L"Options", L"Overlay", 0);
    Options.tray = ini_int(L"Options", L"Tray", 0);
    Options.log = 0; /* always asked for anew */
    Options.adaptive = ini_int(L"Options", L"AdaptiveSync", 0);
    Options.tenbit = ini_int(L"Options", L"TenBit", 0);
    Options.scaling = ini_int(L"Options", L"Scaling", 0);
    GameCount = 0;
    for (i = 0; i < MAX_GAMES; i++)
    {
        GAME *g = &Games[GameCount];
        ZeroMemory(g, sizeof(*g));
        wsprintfW(sec, L"Game%d", i);
        if (!GetPrivateProfileStringW(sec, L"Path", L"", g->path, MAX_PATH, ini()))
            break;
        GetPrivateProfileStringW(sec, L"Name", L"Game", t, ARRAYSIZE(t), ini());
        WideCharToMultiByte(CP_UTF8, 0, t, -1, g->name, sizeof(g->name), NULL, NULL);
        g->name[sizeof(g->name) - 1] = 0;
        g->own = ini_int(sec, L"OwnSettings", 0);
        g->set = ini_int(sec, L"TuningSet", 0);
        g->played = ini_int(sec, L"SecondsPlayed", 0);
        game_key(g, key);
        looks(key, &g->looks, FALSE);
        GameCount++;
    }
}

void settings_save(void)
{
    WCHAR sec[32], key[256], t[64];
    int i;

    looks(GRAPHICS_KEY, &Looks, TRUE);
    ini_put(L"Options", L"Overlay", Options.overlay);
    ini_put(L"Options", L"Tray", Options.tray);
    ini_put(L"Options", L"AdaptiveSync", Options.adaptive);
    ini_put(L"Options", L"TenBit", Options.tenbit);
    ini_put(L"Options", L"Scaling", Options.scaling);
    for (i = 0; i < GameCount; i++)
    {
        GAME *g = &Games[i];
        wsprintfW(sec, L"Game%d", i);
        MultiByteToWideChar(CP_UTF8, 0, g->name, -1, t, ARRAYSIZE(t));
        ini_text(sec, L"Name", t);
        ini_text(sec, L"Path", g->path);
        ini_put(sec, L"OwnSettings", g->own);
        ini_put(sec, L"TuningSet", g->set);
        ini_put(sec, L"SecondsPlayed", g->played);
        game_key(g, key);
        if (g->own)
            looks(key, &g->looks, TRUE);
        else
            RegDeleteKeyW(HKEY_CURRENT_USER, key);
    }
    wsprintfW(sec, L"Game%d", GameCount);
    ini_text(sec, NULL, NULL); /* the list ends here */
}

/* ---- profiles of a card: only ones that ran on this card and were kept ---- */

void sets_load(void)
{
    WCHAR sec[64], t[32];
    SetCount = 0;
    ZeroMemory(Sets, sizeof(Sets));
    if (CardNow < 0)
        return;
    while (SetCount < MAX_SETS)
    {
        wsprintfW(sec, L"%s Set%d", Cards[CardNow].section, SetCount);
        if (!GetPrivateProfileStringW(sec, L"Name", L"", t, ARRAYSIZE(t), ini()))
            break;
        WideCharToMultiByte(CP_UTF8, 0, t, -1, Sets[SetCount].name, sizeof(Sets[0].name), NULL, NULL);
        Sets[SetCount].name[sizeof(Sets[0].name) - 1] = 0;
        settings_from_ini(sec, &Sets[SetCount++].s);
    }
}

static void sets_save(void)
{
    WCHAR sec[64], t[32];
    int i;
    for (i = 0; i < SetCount; i++)
    {
        wsprintfW(sec, L"%s Set%d", Cards[CardNow].section, i);
        MultiByteToWideChar(CP_UTF8, 0, Sets[i].name, -1, t, ARRAYSIZE(t));
        ini_text(sec, L"Name", t);
        settings_to_ini(sec, &Sets[i].s);
    }
    wsprintfW(sec, L"%s Set%d", Cards[CardNow].section, SetCount);
    ini_text(sec, NULL, NULL);
}

BOOL set_starts(int i)
{
    const SAVED *s = &Cards[CardNow].engine.saved;
    return s->at_start && settings_same(&s->start, &Sets[i].s);
}

int set_at_start(void)
{
    int i;
    for (i = SetCount - 1; i >= 0 && !set_starts(i); i--) {}
    return i;
}

BOOL sets_add(const char *name, const SETTINGS *s)
{
    int i;
    if (CardNow < 0 || !name[0])
        return FALSE;
    for (i = 0; i < SetCount; i++)
        if (!lstrcmpiA(Sets[i].name, name))
        {
            BOOL starts = set_starts(i);
            Sets[i].s = *s;
            sets_save();
            return !starts || tune_start_with(&Cards[CardNow], s);
        }
    if (SetCount == MAX_SETS)
        return FALSE;
    lstrcpynA(Sets[SetCount].name, name, sizeof(Sets[0].name));
    Sets[SetCount++].s = *s;
    sets_save();
    return TRUE;
}

void sets_remove(int i)
{
    int g;
    MoveMemory(&Sets[i], &Sets[i + 1], (MAX_SETS - i - 1) * sizeof(Sets[0]));
    SetCount--;
    for (g = 0; g < GameCount; g++)
        Games[g].set = Games[g].set == i + 1 ? 0 : Games[g].set - (Games[g].set > i + 1);
    sets_save();
    settings_save();
}

/* ---- games ---- */

BOOL game_add(const WCHAR *path)
{
    GAME *g = &Games[GameCount];
    WCHAR name[64], *dot;
    int i;
    for (i = 0; i < GameCount; i++)
        if (!lstrcmpiW(Games[i].path, path))
            return FALSE;
    if (GameCount == MAX_GAMES)
        return FALSE;
    ZeroMemory(g, sizeof(*g));
    lstrcpynW(g->path, path, MAX_PATH);
    lstrcpynW(name, exe_of(g), 40);
    dot = wcsrchr(name, '.');
    if (dot)
        *dot = 0;
    CharUpperBuffW(name, 1);
    WideCharToMultiByte(CP_UTF8, 0, name, -1, g->name, sizeof(g->name), NULL, NULL);
    g->name[sizeof(g->name) - 1] = 0;
    g->looks = Looks;
    GameCount++;
    settings_save();
    return TRUE;
}

void game_remove(int i)
{
    WCHAR key[256];
    game_key(&Games[i], key);
    RegDeleteKeyW(HKEY_CURRENT_USER, key);
    MoveMemory(&Games[i], &Games[i + 1], (MAX_GAMES - i - 1) * sizeof(GAME));
    GameCount--;
    settings_save();
}

BOOL game_play(int i)
{
    WCHAR dir[MAX_PATH], *p;
    lstrcpyW(dir, Games[i].path);
    p = wcsrchr(dir, '\\');
    if (p)
        *p = 0;
    return (INT_PTR)ShellExecuteW(NULL, NULL, Games[i].path, NULL, dir, SW_SHOWNORMAL) > 32;
}

/* Which games run right now? Once every other second is plenty. */
void games_tick(int second)
{
    PROCESSENTRY32W e = {sizeof(e)};
    BOOL seen[MAX_GAMES] = {0};
    HANDLE snap;
    int i, set = 0;
    CARD *c = THE_CARD;

    if (!GameCount || second % 2)
        return;
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return;
    if (Process32FirstW(snap, &e))
        do
            for (i = 0; i < GameCount; i++)
                if (!lstrcmpiW(exe_of(&Games[i]), e.szExeFile))
                    seen[i] = TRUE;
        while (Process32NextW(snap, &e));
    CloseHandle(snap);
    for (i = 0; i < GameCount; i++)
    {
        if (seen[i])
            Games[i].played += 2;
        if (Games[i].running && !seen[i])
            settings_save(); /* the time played */
        Games[i].running = seen[i];
        if (seen[i] && Games[i].set && Games[i].set <= SetCount && !set)
            set = Games[i].set;
    }
    if (c && set && !c->engine.in_game && !c->engine.pending && !c->engine.trouble)
    {
        if (tune_game(c, &Sets[set - 1].s))
            say("Game on: the card runs \"%s\" now.", Sets[set - 1].name);
    }
    else if (c && !set && c->engine.in_game)
    {
        tune_game_over(c);
        say("Game over: the card is back to what it ran before.");
    }
}
