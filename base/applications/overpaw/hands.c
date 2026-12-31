/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Changes a card through AMD's or NVIDIA's own driver. Only the helper uses this
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The engine speaks the language of the open drivers' files. This translates: reading "hwmon/power1_cap" asks the
 * maker's library, writing it sets the limit there. The declarations are written from the makers' public descriptions,
 * the same ones as in maker.c. Nothing here is guarded: a library that crashes takes the worker along, and the helper
 * starts a new one, which puts the card back first.
 */
#include "overpaw.h"
#include "helper.h"

struct HANDS
{
    int vendor, bus;
    HMODULE dll;
    int edit[3]; /* clocks and voltage, on the way to a "c" */
    /* NVIDIA */
    void *dev;
    /* AMD */
    void *ctx;
    int index, caps, count;
    struct { int feature, lo, hi, usual; } range[96];
};

#define FN(name) ((void *)GetProcAddress(h->dll, name))

static int text(char *buf, int size, const char *format, ...)
{
    char t[512];
    va_list va;
    int n;
    va_start(va, format);
    n = _vsnprintf(t, sizeof(t), format, va);
    va_end(va);
    if (n < 0 || n > size)
        return -1;
    CopyMemory(buf, t, n);
    return n;
}
#define IS(s) (!lstrcmpA(name, s))

/* ---- NVIDIA, through NVML ---- */

typedef struct { UINT version; int type, pstate, offset, lo, hi; } NVOFFSET;

/* type: 0 graphics, 2 memory. Newer drivers have one call for both, older ones a pair for each. */
static BOOL nv_offset(HANDS *h, int type, int *now, int *lo, int *hi)
{
    int (*get)(void *, NVOFFSET *) = FN("nvmlDeviceGetClockOffsets");
    int (*old)(void *, int *) = FN(type ? "nvmlDeviceGetMemClkVfOffset" : "nvmlDeviceGetGpcClkVfOffset");
    int (*span)(void *, int *, int *) = FN(type ? "nvmlDeviceGetMemClkMinMaxVfOffset" : "nvmlDeviceGetGpcClkMinMaxVfOffset");
    NVOFFSET o = {sizeof(o) | 1 << 24, type};
    if (get && !get(h->dev, &o))
    {
        *now = o.offset;
        *lo = o.lo;
        *hi = o.hi;
        return *lo < *hi;
    }
    return old && span && !old(h->dev, now) && !span(h->dev, lo, hi) && *lo < *hi;
}

static BOOL nv_set_offset(HANDS *h, int type, int v)
{
    int (*set)(void *, NVOFFSET *) = FN("nvmlDeviceSetClockOffsets");
    int (*old)(void *, int) = FN(type ? "nvmlDeviceSetMemClkVfOffset" : "nvmlDeviceSetGpcClkVfOffset");
    NVOFFSET o = {sizeof(o) | 1 << 24, type, 0, v};
    int now, lo, hi;
    if (!nv_offset(h, type, &now, &lo, &hi))
        return v == 0; /* a card that can't has nothing to put back */
    if (now == v)
        return TRUE;
    return (set && !set(h->dev, &o)) || (old && !old(h->dev, v));
}

static UINT nv_get(HANDS *h, const char *name)
{
    int (*get)(void *, UINT *) = FN(name);
    UINT v = 0;
    return get && !get(h->dev, &v) ? v : ~0u;
}

static UINT nv_get2(HANDS *h, const char *name, UINT which)
{
    int (*get)(void *, UINT, UINT *) = FN(name);
    UINT v = 0;
    return get && !get(h->dev, which, &v) ? v : ~0u;
}

static int nv_fans(HANDS *h)
{
    UINT n = nv_get(h, "nvmlDeviceGetNumFans");
    return n <= 8 && FN("nvmlDeviceSetFanSpeed_v2") && FN("nvmlDeviceSetDefaultFanSpeed_v2") && FN("nvmlDeviceGetFanControlPolicy_v2") ? (int)n : 0;
}

static int nv_read_file(void *ctx, const char *name, char *buf, int size)
{
    HANDS *h = ctx;
    int (*two)(void *, UINT *, UINT *);
    int core, clo, chi, mem, mlo, mhi;
    BOOL has_core, has_mem;
    char t[256] = "", *p = t;
    UINT v = ~0u, a, b;

    if (IS("vendor"))
        return text(buf, size, "0x10de\n");
    if (IS("paw_offsets"))
        return text(buf, size, "core mem\n");
    if (IS("pp_od_clk_voltage"))
    {
        has_core = nv_offset(h, 0, &core, &clo, &chi);
        has_mem = nv_offset(h, 2, &mem, &mlo, &mhi);
        if (!has_core && !has_mem)
            return -1;
        if (has_core)
            p += sprintf(p, "OD_SCLK:\n1: %dMhz\n", core);
        if (has_mem)
            p += sprintf(p, "OD_MCLK:\n1: %dMhz\n", mem);
        p += sprintf(p, "OD_RANGE:\n");
        if (has_core)
            p += sprintf(p, "SCLK: %dMhz %dMhz\n", clo, chi);
        if (has_mem)
            p += sprintf(p, "MCLK: %dMhz %dMhz\n", mlo, mhi);
        return text(buf, size, "%s", t);
    }
    if (IS("hwmon/power1_cap_min") || IS("hwmon/power1_cap_max"))
    {
        two = FN("nvmlDeviceGetPowerManagementLimitConstraints");
        if (two && FN("nvmlDeviceSetPowerManagementLimit") && !two(h->dev, &a, &b) && a < b)
            v = name[18] == 'i' ? a : b;
    }
    else if (IS("hwmon/power1_cap"))
        v = nv_get(h, "nvmlDeviceGetPowerManagementLimit");
    else if (IS("hwmon/power1_cap_default"))
        v = nv_get(h, "nvmlDeviceGetPowerManagementDefaultLimit");
    else if (IS("hwmon/temp2_input"))
        v = nv_get2(h, "nvmlDeviceGetTemperature", 0);
    else if (IS("hwmon/temp2_crit"))
        v = nv_get2(h, "nvmlDeviceGetTemperatureThreshold", 1);
    else if (!nv_fans(h))
        return -1;
    else if (IS("hwmon/pwm1_max"))
        return text(buf, size, "255\n");
    else if (IS("hwmon/pwm1_enable"))
    {
        /* One fan left by hand counts as by hand. */
        int i, hand = 0;
        for (i = 0; i < nv_fans(h); i++)
        {
            v = nv_get2(h, "nvmlDeviceGetFanControlPolicy_v2", i);
            if (v == ~0u)
                return -1;
            hand |= v == 1;
        }
        return text(buf, size, "%d\n", hand ? 1 : 2);
    }
    else if (IS("hwmon/pwm1"))
    {
        v = nv_get(h, "nvmlDeviceGetFanSpeed");
        return v == ~0u ? -1 : text(buf, size, "%d\n", (int)(v * 2.55 + 0.5));
    }
    if (v == ~0u)
        return -1;
    return text(buf, size, "%u000\n", v); /* milliwatts and degrees, both times 1000 */
}

static BOOL nv_spin(HANDS *h, UINT percent)
{
    int (*set)(void *, UINT, UINT) = FN("nvmlDeviceSetFanSpeed_v2");
    int (*span)(void *, UINT *, UINT *) = FN("nvmlDeviceGetMinMaxFanSpeed");
    UINT lo = 30, hi = 100;
    int i;
    BOOL ok = TRUE;
    /* The card's own lowest speed counts, whatever the curve says. */
    if (span && span(h->dev, &lo, &hi))
        lo = 30, hi = 100;
    percent = min(max(percent, lo), hi);
    for (i = 0; i < nv_fans(h); i++)
        ok = !set(h->dev, i, percent) && ok;
    return ok;
}

static int nv_write_file(void *ctx, const char *name, const char *t)
{
    HANDS *h = ctx;
    int (*one)(void *, UINT);
    int v, i, ok;
    UINT now;

    if (IS("pp_od_clk_voltage"))
    {
        if (sscanf(t, "s 1 %d", &v) == 1)
            h->edit[0] = v;
        else if (sscanf(t, "m 1 %d", &v) == 1)
            h->edit[1] = v;
        else if (t[0] == 'r' || t[0] == 'c')
        {
            if (t[0] == 'r')
                h->edit[0] = h->edit[1] = 0;
            ok = nv_set_offset(h, 0, h->edit[0]);
            return nv_set_offset(h, 2, h->edit[1]) && ok;
        }
        else
            return 0;
        return 1;
    }
    if (IS("hwmon/power1_cap"))
    {
        one = FN("nvmlDeviceSetPowerManagementLimit");
        now = (UINT)(strtod(t, NULL) / 1000);
        return nv_get(h, "nvmlDeviceGetPowerManagementLimit") == now || (one && !one(h->dev, now));
    }
    if (!nv_fans(h))
        return 0;
    if (IS("hwmon/pwm1_enable"))
    {
        if (atoi(t) == 1)
        {
            now = nv_get(h, "nvmlDeviceGetFanSpeed");
            return nv_spin(h, now == ~0u ? 100 : now);
        }
        one = FN("nvmlDeviceSetDefaultFanSpeed_v2");
        for (ok = 1, i = 0; i < nv_fans(h); i++)
            ok = !one(h->dev, i) && ok;
        return ok;
    }
    if (IS("hwmon/pwm1"))
        return nv_spin(h, (UINT)(atoi(t) / 2.55 + 0.5));
    return 0;
}

static BOOL nv_hands(HANDS *h)
{
    int (*init)(void) = FN("nvmlInit_v2"), (*count)(UINT *) = FN("nvmlDeviceGetCount_v2"), (*at)(UINT, void **) = FN("nvmlDeviceGetHandleByIndex_v2");
    int (*pci)(void *, void *) = FN("nvmlDeviceGetPciInfo_v3");
    struct { char old_id[16]; UINT domain, bus, device, id, sub; char busid[32]; } where;
    UINT i, n = 0;

    if (!init || !count || !at || init())
        return FALSE;
    if (count(&n))
        return FALSE;
    for (i = 0; i < n; i++)
    {
        void *d;
        ZeroMemory(&where, sizeof(where));
        /* Never guess which card is meant: with only one there is nothing to guess. */
        if (!at(i, &d) && ((pci && !pci(d, &where) && (int)where.bus == h->bus) || n == 1))
        {
            h->dev = d;
            return TRUE;
        }
    }
    return FALSE;
}

/* ---- AMD, through ADL's Overdrive 8 (RX 5000 series on; some Vega cards) ---- */

enum { OD_CORE = 0, OD_MEM = 8, OD_POWER = 9, OD_CURVE = 19, OD_VOLT = 37 };
enum { CAN_CORE = 1 << 0, CAN_MEM = 1 << 2, CAN_POWER = 1 << 3, CAN_CURVE = 1 << 13, CAN_VOLT = 1 << 17 };
typedef struct { int count; struct { int value, asked, reset; } s[160]; } ODSET;
typedef struct { int count, v[160]; } ODNOW;

static void *WINAPI adl_room(int size) { return calloc(1, size); }

static BOOL amd_now(HANDS *h, int *v)
{
    int (*get)(void *, int, int *, int **) = FN("ADL2_Overdrive8_Current_SettingX2_Get");
    int n = h->count, *list = NULL;
    BOOL ok = get && !get(h->ctx, h->index, &n, &list) && list && n > 0;
    ZeroMemory(v, ARRAYSIZE(h->range) * sizeof(int));
    if (ok)
        CopyMemory(v, list, min(n, ARRAYSIZE(h->range)) * sizeof(int));
    free(list);
    return ok;
}

static BOOL amd_set(HANDS *h, const int *which, const int *value, int n, BOOL reset)
{
    int (*set)(void *, int, ODSET *, ODNOW *) = FN("ADL2_Overdrive8_Setting_Set");
    ODSET s;
    ODNOW now;
    int i;
    ZeroMemory(&s, sizeof(s));
    ZeroMemory(&now, sizeof(now));
    s.count = now.count = h->count;
    for (i = 0; i < n; i++)
    {
        s.s[which[i]].asked = 1;
        s.s[which[i]].reset = reset;
        s.s[which[i]].value = reset ? h->range[which[i]].usual : value[i];
    }
    return set && !set(h->ctx, h->index, &s, &now);
}

static BOOL amd_can(HANDS *h, int bit, int id)
{
    return (h->caps & bit) && id < h->count && h->range[id].lo < h->range[id].hi;
}
/* The voltage can only go down here, so it has to be counted from 0. */
#define VOLT_OK (amd_can(h, CAN_VOLT, OD_VOLT) && h->range[OD_VOLT].lo < 0 && h->range[OD_VOLT].usual == 0)
#define POWER_OK (amd_can(h, CAN_POWER, OD_POWER) && h->range[OD_POWER].usual == 0)
#define OFFSET(id) (h->range[id].lo < 0) /* the newest cards count their clocks from their own */

static BOOL amd_curve_ok(HANDS *h)
{
    int i;
    for (i = 0; i < 10; i++)
        if (!amd_can(h, CAN_CURVE, OD_CURVE + i))
            return FALSE;
    return TRUE;
}

static int amd_read_file(void *ctx, const char *name, char *buf, int size)
{
    HANDS *h = ctx;
    int v[ARRAYSIZE(h->range)], i, own;
    char t[400], *p = t;

    if (IS("vendor"))
        return text(buf, size, "0x1002\n");
    if (IS("paw_offsets"))
        return text(buf, size, "power%s%s\n", OFFSET(OD_CORE) ? " core" : "", OFFSET(OD_MEM) ? " mem" : "");
    if (IS("pp_od_clk_voltage"))
    {
        if ((!amd_can(h, CAN_CORE, OD_CORE) && !amd_can(h, CAN_MEM, OD_MEM) && !VOLT_OK) || !amd_now(h, v))
            return -1;
        if (amd_can(h, CAN_CORE, OD_CORE))
            p += sprintf(p, "OD_SCLK:\n1: %dMhz\n", v[OD_CORE]);
        if (amd_can(h, CAN_MEM, OD_MEM))
            p += sprintf(p, "OD_MCLK:\n1: %dMhz\n", v[OD_MEM]);
        if (VOLT_OK)
            p += sprintf(p, "OD_VDDGFX_OFFSET:\n%dmV\n", v[OD_VOLT]);
        p += sprintf(p, "OD_RANGE:\n");
        if (amd_can(h, CAN_CORE, OD_CORE))
            p += sprintf(p, "SCLK: %dMhz %dMhz\n", h->range[OD_CORE].lo, h->range[OD_CORE].hi);
        if (amd_can(h, CAN_MEM, OD_MEM))
            p += sprintf(p, "MCLK: %dMhz %dMhz\n", h->range[OD_MEM].lo, h->range[OD_MEM].hi);
        return text(buf, size, "%s", t);
    }
    if (!strncmp(name, "hwmon/power1_cap", 16) && POWER_OK)
    {
        if (IS("hwmon/power1_cap_min"))
            return text(buf, size, "%d000000\n", h->range[OD_POWER].lo);
        if (IS("hwmon/power1_cap_max"))
            return text(buf, size, "%d000000\n", h->range[OD_POWER].hi);
        if (IS("hwmon/power1_cap_default"))
            return text(buf, size, "0\n");
        return IS("hwmon/power1_cap") && amd_now(h, v) ? text(buf, size, v[OD_POWER] ? "%d000000\n" : "%d\n", v[OD_POWER]) : -1;
    }
    if (IS("paw_fan_curve") && amd_curve_ok(h) && amd_now(h, v))
    {
        for (own = i = 0; i < 10; i++)
            own |= v[OD_CURVE + i] != h->range[OD_CURVE + i].usual;
        return text(buf, size, own ? "own\n" : "auto\n");
    }
    return -1;
}

/* The card takes five points, the curve has up to eight: five are read off it, and the last one is always full speed. */
static BOOL amd_curve(HANDS *h, const char *t)
{
    static const int spots[5] = {45, 60, 72, 84, 95};
    int which[10], v[10], i, k;
    SETTINGS s;

    for (i = 0; i < 10; i++)
        which[i] = OD_CURVE + i;
    if (!strcmp(t, "auto"))
        return amd_set(h, which, NULL, 10, TRUE);
    ZeroMemory(&s, sizeof(s));
    while (s.fan_n < FAN_POINTS && sscanf(t, "%d:%d%n", &s.fan[s.fan_n][0], &s.fan[s.fan_n][1], &k) == 2)
    {
        s.fan_n++;
        t += k;
    }
    if (s.fan_n < 2)
        return FALSE;
    for (i = 0; i < 5; i++)
    {
        int temp = min(max(spots[i], h->range[which[i * 2]].lo), h->range[which[i * 2]].hi);
        int speed = i == 4 ? 100 : (int)(fan_at(&s, temp) + 0.5);
        v[i * 2] = temp;
        v[i * 2 + 1] = min(max(speed, h->range[which[i * 2 + 1]].lo), h->range[which[i * 2 + 1]].hi);
    }
    return amd_set(h, which, v, 10, FALSE);
}

static int amd_write_file(void *ctx, const char *name, const char *t)
{
    HANDS *h = ctx;
    int which[3], value[3], n = 0, v;

    if (IS("pp_od_clk_voltage"))
    {
        if (sscanf(t, "s 1 %d", &v) == 1)
            h->edit[0] = v;
        else if (sscanf(t, "m 1 %d", &v) == 1)
            h->edit[1] = v;
        else if (sscanf(t, "vo %d", &v) == 1)
            h->edit[2] = v;
        else if (t[0] == 'r' || t[0] == 'c')
        {
            BOOL back = t[0] == 'r';
            if (back)
                ZeroMemory(h->edit, sizeof(h->edit));
            if (amd_can(h, CAN_CORE, OD_CORE) && (back || h->edit[0]))
                value[n] = h->edit[0], which[n++] = OD_CORE;
            if (amd_can(h, CAN_MEM, OD_MEM) && (back || h->edit[1]))
                value[n] = h->edit[1], which[n++] = OD_MEM;
            if (VOLT_OK && (back || h->edit[2]))
                value[n] = h->edit[2], which[n++] = OD_VOLT;
            return !n || amd_set(h, which, value, n, back);
        }
        else
            return 0;
        return 1;
    }
    if (IS("hwmon/power1_cap") && POWER_OK)
    {
        which[0] = OD_POWER;
        value[0] = (int)(strtod(t, NULL) / 1e6);
        return amd_set(h, which, value, 1, value[0] == 0);
    }
    if (IS("paw_fan_curve") && amd_curve_ok(h))
        return amd_curve(h, t);
    return 0;
}

static BOOL amd_hands(HANDS *h)
{
    typedef struct
    {
        int size, index;
        char udid[256];
        int bus, device, function, vendor;
        char name[256], display[256];
        int present, exist;
        char path[256], path_ext[256], pnp[256];
        int os_index;
    } ADLCARD;
    int (*create)(void *, int, void **) = FN("ADL2_Main_Control_Create"), (*count)(void *, int *) = FN("ADL2_Adapter_NumberOfAdapters_Get");
    int (*list)(void *, ADLCARD *, int) = FN("ADL2_Adapter_AdapterInfo_Get");
    int (*first)(void *, int, int *, int *, void **) = FN("ADL2_Overdrive8_Init_SettingX2_Get");
    ADLCARD *cards;
    void *ranges = NULL;
    int i, n = 0, one = TRUE;

    /* 0: also cards without a screen, because a service has none. */
    if (!create || !count || !list || !first || create(adl_room, 0, &h->ctx) < 0)
        return FALSE;
    if (count(h->ctx, &n) < 0 || n < 1 || n > 1000)
        return FALSE;
    cards = calloc(n, sizeof(ADLCARD));
    if (!cards)
        return FALSE;
    cards[0].size = sizeof(ADLCARD);
    h->index = -1;
    if (list(h->ctx, cards, n * sizeof(ADLCARD)) >= 0)
    {
        for (i = 1; i < n; i++)
            one = one && cards[i].bus == cards[0].bus;
        for (i = 0; i < n && h->index < 0; i++)
            if (cards[i].bus == h->bus || one)
                h->index = cards[i].index;
    }
    free(cards);
    if (h->index < 0)
        return FALSE;
    n = 77; /* how many settings AMD's list has today */
    if (first(h->ctx, h->index, &h->caps, &n, &ranges) || !ranges || n < 1)
        return FALSE;
    h->count = min(n, ARRAYSIZE(h->range));
    CopyMemory(h->range, ranges, h->count * sizeof(h->range[0]));
    free(ranges);
    return TRUE;
}

/* ---- both ---- */

void hands_close(HANDS *h)
{
    int (*end)(void);
    int (*end_amd)(void *);
    if (!h)
        return;
    if (h->dll && h->vendor == VENDOR_NVIDIA && (end = FN("nvmlShutdown")))
        end();
    if (h->dll && h->ctx && (end_amd = FN("ADL2_Main_Control_Destroy")))
        end_amd(h->ctx);
    if (h->dll)
        FreeLibrary(h->dll);
    free(h);
}

HANDS *hands_open(int vendor, int bus, FILES *f)
{
    HANDS *h = calloc(1, sizeof(HANDS));
    if (!h)
        return NULL;
    h->vendor = vendor;
    h->bus = bus;
    h->dll = maker_library(vendor == VENDOR_NVIDIA ? L"nvml.dll" : L"atiadlxx.dll", vendor);
    if (!h->dll || !(vendor == VENDOR_NVIDIA ? nv_hands(h) : amd_hands(h)))
    {
        hands_close(h);
        return NULL;
    }
    f->read = vendor == VENDOR_NVIDIA ? nv_read_file : amd_read_file;
    f->write = vendor == VENDOR_NVIDIA ? nv_write_file : amd_write_file;
    f->ctx = h;
    return h;
}
