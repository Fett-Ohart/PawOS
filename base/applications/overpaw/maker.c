/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Asks AMD's or NVIDIA's own driver everything it tells a program
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Nothing of theirs is shipped: these are the libraries that the driver itself installs, and they are loaded only when
 * that driver runs a card. The few declarations below are written from the makers' public descriptions:
 *   NVIDIA  NVML (docs.nvidia.com/deploy/nvml-api) and NVAPI (github.com/NVIDIA/nvapi, MIT)
 *   AMD     ADL (github.com/GPUOpen-LibrariesAndSDKs/display-library, MIT)
 * Only asking, never changing. Each maker gets a thread of its own, so a driver that hangs doesn't take the window along.
 */
#include "overpaw.h"
#include "maker.h"
#include <pseh/pseh2.h>

#define MAX_TOLD 4

typedef struct WORKER
{
    int vendor;
    HANDLE thread, stop;
    char state[160];
    TOLD told[MAX_TOLD];
    int count;
} WORKER;

static WORKER *Workers[2]; /* AMD, NVIDIA */
static CRITICAL_SECTION Lock;
static BOOL LockThere;

/* ---- helpers ---- */

static void fact(TOLD *t, const char *name, const char *format, ...)
{
    FACT *a;
    va_list va;
    if (t->count >= MAX_FACTS)
        return;
    a = &t->facts[t->count++];
    lstrcpynA(a->name, name, sizeof(a->name));
    va_start(va, format);
    _vsnprintf(a->value, sizeof(a->value) - 1, format, va);
    va_end(va);
    a->value[sizeof(a->value) - 1] = 0;
}

static void nothing(TOLD *t, int bus)
{
    double *v = (double *)&t->r;
    int i;
    ZeroMemory(t, sizeof(*t));
    t->bus = bus;
    for (i = 0; i < sizeof(t->r) / sizeof(double); i++)
        v[i] = NONE;
}

static void state(WORKER *w, const char *text)
{
    EnterCriticalSection(&Lock);
    lstrcpynA(w->state, text, sizeof(w->state));
    LeaveCriticalSection(&Lock);
}

/* System32 first; some drivers keep the file only in their own folder, beside the driver. Nowhere else. */
static HMODULE library(const WCHAR *name, int vendor)
{
    WCHAR path[MAX_PATH], image[MAX_PATH], key[160], *p;
    HMODULE dll;
    HKEY k;
    int i;
    UINT n = GetSystemDirectoryW(path, MAX_PATH - 40);

    wsprintfW(path + n, L"\\%s", name);
    dll = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    for (i = 0; i < FoundCount && !dll; i++)
    {
        DWORD size = sizeof(image) - sizeof(WCHAR), type;
        if (Found[i].vendor != vendor || Found[i].driver != DRIVER_MAKER)
            continue;
        wsprintfW(key, L"SYSTEM\\CurrentControlSet\\Services\\%s", Found[i].service);
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key, 0, KEY_READ, &k) != ERROR_SUCCESS)
            continue;
        ZeroMemory(image, sizeof(image));
        if (RegQueryValueExW(k, L"ImagePath", NULL, &type, (BYTE *)image, &size) == ERROR_SUCCESS)
        {
            /* \SystemRoot\System32\DriverStore\FileRepository\...\nvlddmkm.sys, or System32\... */
            const WCHAR *from = image;
            if (!_wcsnicmp(from, L"\\SystemRoot\\", 12))
                from += 12;
            p = wcsrchr(image, '\\');
            if (p && !_wcsnicmp(from, L"System32\\", 9) && !wcsstr(from, L".."))
            {
                p[0] = 0;
                n = GetWindowsDirectoryW(path, MAX_PATH - 1);
                if (n + lstrlenW(from) + lstrlenW(name) + 3 < MAX_PATH)
                {
                    wsprintfW(path + n, L"\\%s\\%s", from, name);
                    dll = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
                }
            }
        }
        RegCloseKey(k);
    }
    return dll;
}

/* ---- NVIDIA ---- */

typedef void *NVDEV;
typedef struct { char old_id[16]; UINT domain, bus, device, id, sub; char busid[32]; } NVPCI;
typedef struct { UINT gpu, mem; } NVLOAD;
typedef struct { ULONGLONG total, free, used; } NVMEM;
typedef struct { UINT version, fan, rpm; } NVFAN;
typedef struct { UINT field, scope; LONGLONG when, took; int type, error; union { double d; UINT u; ULONGLONG q; } v; } NVFIELD;

typedef int (*NV_INT)(NVDEV, UINT *);
typedef int (*NV_INT2)(NVDEV, UINT *, UINT *);
typedef int (*NV_WHICH)(NVDEV, UINT, UINT *);
typedef int (*NV_LONG)(NVDEV, ULONGLONG *);
typedef int (*NV_TEXT)(NVDEV, char *, UINT);
typedef int (*NV_ANY)(NVDEV, void *);

typedef struct NVIDIA
{
    HMODULE dll, api;
    void *(*query)(UINT);
    void *handles[64];
    int nhandles;
    char driver[80];
} NVIDIA;

static FARPROC nv(NVIDIA *n, const char *name) { return GetProcAddress(n->dll, name); }

static UINT nv_int(NVIDIA *n, NVDEV d, const char *name)
{
    NV_INT fn = (NV_INT)nv(n, name);
    UINT v = 0;
    return fn && !fn(d, &v) ? v : ~0u;
}

static UINT nv_which(NVIDIA *n, NVDEV d, const char *name, UINT which)
{
    NV_WHICH fn = (NV_WHICH)nv(n, name);
    UINT v = 0;
    return fn && !fn(d, which, &v) ? v : ~0u;
}

#define KNOWN(v) ((v) != ~0u)
#define PUT(to, v, by) do { UINT got_ = (v); if (KNOWN(got_)) (to) = got_ / (by); } while (0)

static const char *nv_open(NVIDIA *n)
{
    int (*init)(void), (*version)(char *, UINT);
    int (*start)(void), (*all)(void **, int *);
    int got;

    n->dll = library(L"nvml.dll", VENDOR_NVIDIA);
    if (!n->dll)
        return "NVIDIA's driver runs, but it didn't bring the part that answers questions (nvml.dll).";
    init = (void *)nv(n, "nvmlInit_v2");
    got = init ? init() : 12;
    if (got)
    {
        FreeLibrary(n->dll);
        n->dll = NULL;
        return got == 9 ? "NVIDIA's own part says that its driver isn't loaded." : got == 18 ? "NVIDIA's driver was changed. Restart PawOS to finish that."
             : "NVIDIA's own part (nvml.dll) doesn't start here.";
    }
    version = (void *)nv(n, "nvmlSystemGetDriverVersion");
    if (version && version(n->driver, sizeof(n->driver)))
        n->driver[0] = 0;

    /* NVAPI is only asked for the fan's revolutions, which NVML knows on newer cards alone. */
    n->api = library(L"nvapi64.dll", VENDOR_NVIDIA);
    n->query = n->api ? (void *)GetProcAddress(n->api, "nvapi_QueryInterface") : NULL;
    if (n->query)
    {
        start = n->query(0x0150e828);
        all = n->query(0xe5ac921f);
        if (!start || !all || start() || all(n->handles, &n->nhandles))
            n->nhandles = 0;
    }
    return NULL;
}

static void nv_close(NVIDIA *n)
{
    int (*end)(void);
    end = n->query ? n->query(0xd22bdd7e) : NULL;
    if (end)
        end();
    if (n->api)
        FreeLibrary(n->api);
    end = n->dll ? (void *)nv(n, "nvmlShutdown") : NULL;
    if (end)
        end();
    if (n->dll)
        FreeLibrary(n->dll);
    ZeroMemory(n, sizeof(*n));
}

static void nv_card(NVIDIA *n, NVDEV d, TOLD *t)
{
    static const struct { const char *name; ULONGLONG bit; } reasons[] =
    {
        {"nothing to do", 1}, {"a fixed speed was set", 2}, {"the power limit", 4}, {"an emergency brake", 8}, {"two cards in step", 0x10},
        {"heat", 0x20 | 0x40}, {"the power supply", 0x80}, {"the screen's needs", 0x100}, {"the board's limit", 0x200}, {"the voltage limit", 0x400}
    };
    static const struct { const char *call, *name; } loads[] =
    {
        {"nvmlDeviceGetEncoderUtilization", "Video encoder load"}, {"nvmlDeviceGetDecoderUtilization", "Video decoder load"},
        {"nvmlDeviceGetJpgUtilization", "Picture decoder load"}, {"nvmlDeviceGetOfaUtilization", "Motion finder load"}
    };
    static const char *const clocks[] = {"Graphics clock", "Shader clock", "Memory clock", "Video clock"};
    static const char *const fans[] = {"Fan 1", "Fan 2", "Fan 3", "Fan 4"};
    static const char *const limits[] = {"Switches off at", "Slows down at", "Memory slows down at", "Best kept below"};
    static const char *const kinds[] = {"", "", "Kepler", "Maxwell", "Pascal", "Volta", "Turing", "Ampere", "Ada", "Hopper", "Blackwell", "", "", "Rubin"};
    NVPCI pci;
    NVLOAD load;
    NVMEM mem = {0}, bar = {0};
    NVFAN fan = {sizeof(NVFAN) | 1 << 24, 0, 0};
    NVFIELD field;
    NV_ANY any;
    NV_INT2 two;
    NV_LONG big;
    NV_TEXT text;
    ULONGLONG q = 0;
    UINT a, b, i;
    char s[96];

    ZeroMemory(&pci, sizeof(pci));
    any = (NV_ANY)nv(n, "nvmlDeviceGetPciInfo_v3");
    nothing(t, any && !any(d, &pci) ? (int)pci.bus : -1);
    t->fresh = TRUE;

    PUT(t->r.edge, nv_which(n, d, "nvmlDeviceGetTemperature", 0), 1.0);
    PUT(t->r.hotspot_limit, nv_which(n, d, "nvmlDeviceGetTemperatureThreshold", 1), 1.0);
    PUT(t->r.core, nv_which(n, d, "nvmlDeviceGetClockInfo", 0), 1.0);
    PUT(t->r.mem, nv_which(n, d, "nvmlDeviceGetClockInfo", 2), 1.0);
    PUT(t->r.memtop, nv_which(n, d, "nvmlDeviceGetMaxClockInfo", 2), 1.0);
    PUT(t->r.power, nv_int(n, d, "nvmlDeviceGetPowerUsage"), 1000.0);
    PUT(t->r.power_cap, nv_int(n, d, "nvmlDeviceGetEnforcedPowerLimit"), 1000.0);
    PUT(t->r.fan_pct, nv_int(n, d, "nvmlDeviceGetFanSpeed"), 1.0);
    any = (NV_ANY)nv(n, "nvmlDeviceGetFieldValues");
    if (any)
    {
        ZeroMemory(&field, sizeof(field));
        field.field = 82;
        if (!((int (*)(NVDEV, int, NVFIELD *))any)(d, 1, &field) && !field.error && field.v.u > 0 && field.v.u < 200)
            t->r.memtemp = field.v.u;
    }
    any = (NV_ANY)nv(n, "nvmlDeviceGetMemoryInfo");
    if (any && !any(d, &mem) && mem.total)
    {
        t->r.vram_used = mem.used / 1073741824.0;
        t->r.vram_total = mem.total / 1073741824.0;
    }
    any = (NV_ANY)nv(n, "nvmlDeviceGetFanSpeedRPM");
    if (any && !any(d, &fan))
        t->r.fan_rpm = fan.rpm;
    else if (n->nhandles)
    {
        int (*bus)(void *, UINT *) = n->query(0x1be0b8e5), (*tach)(void *, UINT *) = n->query(0x5f608315);
        for (i = 0; bus && tach && i < (UINT)n->nhandles && i < 64; i++)
            if (!bus(n->handles[i], &a) && (int)a == t->bus && !tach(n->handles[i], &b))
                t->r.fan_rpm = b;
    }

    /* Everything else it says. */
    if (n->driver[0])
        fact(t, "Driver", "%s", n->driver);
    a = nv_int(n, d, "nvmlDeviceGetArchitecture");
    if (a < ARRAYSIZE(kinds) && kinds[a][0])
        fact(t, "Family", "%s", kinds[a]);
    a = nv_int(n, d, "nvmlDeviceGetNumGpuCores");
    if (KNOWN(a))
        fact(t, "CUDA cores", "%u", a);
    text = (NV_TEXT)nv(n, "nvmlDeviceGetVbiosVersion");
    if (text && !text(d, s, sizeof(s)))
        fact(t, "Card's BIOS", "%s", s);
    big = (NV_LONG)nv(n, "nvmlDeviceGetCurrentClocksEventReasons");
    if (!big)
        big = (NV_LONG)nv(n, "nvmlDeviceGetCurrentClocksThrottleReasons");
    if (big && !big(d, &q))
    {
        s[0] = 0;
        for (i = 0; i < ARRAYSIZE(reasons); i++)
            if ((q & reasons[i].bit) && lstrlenA(s) + lstrlenA(reasons[i].name) + 3 < (int)sizeof(s))
            {
                if (s[0])
                    lstrcatA(s, ", ");
                lstrcatA(s, reasons[i].name);
            }
        fact(t, "Held back by", "%s", s[0] ? s : "nothing");
    }
    a = nv_int(n, d, "nvmlDeviceGetPerformanceState");
    if (a < 16)
        fact(t, "Speed step", "P%u (P0 is the fastest)", a);
    for (i = 0; i < 4; i++)
    {
        a = nv_which(n, d, "nvmlDeviceGetClockInfo", i);
        b = nv_which(n, d, "nvmlDeviceGetMaxClockInfo", i);
        if (KNOWN(a))
            fact(t, clocks[i], KNOWN(b) ? "%u of %u MHz" : "%u MHz", a, b);
    }
    any = (NV_ANY)nv(n, "nvmlDeviceGetUtilizationRates");
    if (any && !any(d, &load))
    {
        t->r.busy = load.gpu;
        fact(t, "Memory traffic", "%u %%", load.mem);
    }
    for (i = 0; i < ARRAYSIZE(loads); i++)
    {
        two = (NV_INT2)nv(n, loads[i].call);
        if (two && !two(d, &a, &b))
            fact(t, loads[i].name, "%u %%", a);
    }
    for (i = 0; i < 4; i++)
    {
        a = nv_which(n, d, "nvmlDeviceGetTemperatureThreshold", i);
        if (KNOWN(a) && a > 0 && a < 200)
            fact(t, limits[i], "%u \xC2\xB0""C", a);
    }
    a = nv_int(n, d, "nvmlDeviceGetNumFans");
    for (i = 0; KNOWN(a) && a > 1 && i < a && i < 4; i++)
    {
        b = nv_which(n, d, "nvmlDeviceGetFanSpeed_v2", i);
        if (KNOWN(b))
            fact(t, fans[i], "%u %%", b);
    }
    a = nv_int(n, d, "nvmlDeviceGetPowerManagementDefaultLimit");
    if (KNOWN(a))
        fact(t, "Power limit as it came", "%u W", a / 1000);
    two = (NV_INT2)nv(n, "nvmlDeviceGetPowerManagementLimitConstraints");
    if (two && !two(d, &a, &b))
        fact(t, "Power limit can be", "%u to %u W", a / 1000, b / 1000);
    big = (NV_LONG)nv(n, "nvmlDeviceGetTotalEnergyConsumption");
    if (big && !big(d, &q))
        fact(t, "Used since the driver started", "%.2f kWh", q / 3.6e9);
    a = nv_int(n, d, "nvmlDeviceGetMemoryBusWidth");
    if (KNOWN(a))
        fact(t, "Memory width", "%u bits", a);
    any = (NV_ANY)nv(n, "nvmlDeviceGetBAR1MemoryInfo");
    if (any && !any(d, &bar) && bar.total && mem.total)
        fact(t, "Resizable BAR", bar.total >= mem.total ? "on, the processor sees all of it" : "off, the processor sees %.0f MB", bar.total / 1048576.0);
    a = nv_int(n, d, "nvmlDeviceGetCurrPcieLinkGeneration");
    b = nv_int(n, d, "nvmlDeviceGetCurrPcieLinkWidth");
    if (KNOWN(a) && KNOWN(b))
        fact(t, "PCI Express now", "%u.0 x%u", a, b);
    a = nv_int(n, d, "nvmlDeviceGetMaxPcieLinkGeneration");
    b = nv_int(n, d, "nvmlDeviceGetMaxPcieLinkWidth");
    if (KNOWN(a) && KNOWN(b))
        fact(t, "PCI Express at most", "%u.0 x%u", a, b);
    a = nv_which(n, d, "nvmlDeviceGetPcieThroughput", 0);
    b = nv_which(n, d, "nvmlDeviceGetPcieThroughput", 1);
    if (KNOWN(a) && KNOWN(b))
        fact(t, "Card sends, receives", "%.1f, %.1f MB/s", a / 1024.0, b / 1024.0);
    a = nv_int(n, d, "nvmlDeviceGetPcieReplayCounter");
    if (KNOWN(a))
        fact(t, "PCI Express repeats", "%u (many mean a bad seat or cable)", a);
    a = nv_int(n, d, "nvmlDeviceGetDisplayActive");
    if (KNOWN(a))
        fact(t, "Has a screen", a ? "yes" : "no");
}

static int nv_read(NVIDIA *n, TOLD *out)
{
    int (*count)(UINT *) = (void *)nv(n, "nvmlDeviceGetCount_v2"), (*at)(UINT, NVDEV *) = (void *)nv(n, "nvmlDeviceGetHandleByIndex_v2");
    UINT i, all = 0;
    int got = 0;
    NVDEV d;

    if (!count || !at || count(&all))
        return 0;
    for (i = 0; i < all && got < MAX_TOLD; i++)
        if (!at(i, &d))
            nv_card(n, d, &out[got++]);
    return got;
}

/* ---- AMD ---- */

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
typedef struct { int size; struct { int there, value; } s[256]; } ADLLOG;
typedef struct { LONGLONG size; char type[256]; LONGLONG bandwidth; } ADLMEM;

typedef struct AMD
{
    ADLLOG log;
    HMODULE dll;
    void *ctx;
    ADLCARD *cards;
    int ncards;
} AMD;

static void *WINAPI adl_room(int size) { return malloc(size); }

/* Numbers from AMD's list of sensors; those on the graphs above have no name here. */
static const struct { int id; const char *name, *unit; } AmdSensors[] =
{
    {28, "Graphics part", "\xC2\xB0""C"}, {29, "Chip's other part", "\xC2\xB0""C"}, {50, "Hotspot, graphics chiplet", "\xC2\xB0""C"},
    {51, "Hotspot, memory chiplets", "\xC2\xB0""C"}, {10, "Voltage parts, graphics", "\xC2\xB0""C"}, {24, "Voltage parts, chip", "\xC2\xB0""C"},
    {11, "Voltage parts, memory", "\xC2\xB0""C"}, {25, "Voltage parts, memory 1", "\xC2\xB0""C"}, {26, "Voltage parts, memory 2", "\xC2\xB0""C"},
    {12, "Liquid", "\xC2\xB0""C"}, {42, "Liquid 1", "\xC2\xB0""C"}, {43, "Liquid 2", "\xC2\xB0""C"}, {13, "Bridge chip", "\xC2\xB0""C"},
    {32, "Processor", "\xC2\xB0""C"},
    {3, "Chip clock", "MHz"}, {44, "Fabric clock", "MHz"}, {4, "Video clock", "MHz"}, {5, "Video clock 2", "MHz"}, {6, "Video encoder clock", "MHz"},
    {7, "Video clock (VCN)", "MHz"}, {36, "Video clock (VCN 2)", "MHz"}, {37, "Video clock (VCN 2b)", "MHz"}, {34, "Processor clock", "MHz"},
    {20, "Memory traffic", "%"},
    {73, "Whole card's power", "W"}, {30, "Graphics part's power", "W"}, {17, "Chip's other power", "W"}, {33, "Processor's power", "W"},
    {46, "Processor and graphics", "W"}, {47, "Shared power limit", "W"}, {48, "Processor's power limit", "W"}, {49, "Graphics power limit", "W"},
    {31, "Graphics current", "A"}, {18, "Chip's other current", "A"}, {16, "Chip voltage", "mV"}, {22, "Memory voltage", "mV"},
    {52, "Held back by heat", "%"}, {53, "Held back by hot memory", "%"}, {54, "Held back by hot voltage parts", "%"},
    {55, "Held back by the power limit", "%"}, {56, "Held back by the current limit", "%"}, {57, "Held back by the voltage limit", "%"},
    {41, "PCI Express lanes", ""},
};

static const char *amd_open(AMD *a)
{
    int (*create)(void *, int, void **), (*count)(void *, int *), (*list)(void *, ADLCARD *, int);
    int n = 0;

    a->dll = library(L"atiadlxx.dll", VENDOR_AMD);
    if (!a->dll)
        return "AMD's driver runs, but it didn't bring the part that answers questions (atiadlxx.dll).";
    create = (void *)GetProcAddress(a->dll, "ADL2_Main_Control_Create");
    count = (void *)GetProcAddress(a->dll, "ADL2_Adapter_NumberOfAdapters_Get");
    list = (void *)GetProcAddress(a->dll, "ADL2_Adapter_AdapterInfo_Get");
    if (!create || !count || !list || create(adl_room, 1, &a->ctx) < 0)
    {
        a->ctx = NULL;
        return "AMD's own part (atiadlxx.dll) doesn't start here.";
    }
    if (count(a->ctx, &n) < 0 || n < 1 || n > 1000)
        return "AMD's own part doesn't see a card.";
    a->cards = calloc(n, sizeof(ADLCARD));
    if (!a->cards)
        return "Out of memory.";
    a->cards[0].size = sizeof(ADLCARD);
    if (list(a->ctx, a->cards, n * sizeof(ADLCARD)) < 0)
        return "AMD's own part doesn't list its cards.";
    a->ncards = n;
    return NULL;
}

static void amd_close(AMD *a)
{
    int (*end)(void *) = a->dll ? (void *)GetProcAddress(a->dll, "ADL2_Main_Control_Destroy") : NULL;
    if (end && a->ctx)
        end(a->ctx);
    free(a->cards);
    if (a->dll)
        FreeLibrary(a->dll);
    ZeroMemory(a, sizeof(*a));
}

static void amd_card(AMD *a, const ADLCARD *card, TOLD *t)
{
    ADLLOG *log = &a->log;
    int (*ask)(void *, int, ADLLOG *) = (void *)GetProcAddress(a->dll, "ADL2_New_QueryPMLogData_Get");
    int (*memory)(void *, int, ADLMEM *) = (void *)GetProcAddress(a->dll, "ADL2_Adapter_MemoryInfo_Get");
    int (*used)(void *, int, int *) = (void *)GetProcAddress(a->dll, "ADL2_Adapter_VRAMUsage_Get");
    ADLMEM mem;
    int i, mb = 0;

    nothing(t, card->bus);
    ZeroMemory(log, sizeof(*log));
    log->size = sizeof(*log);
    if (ask && !ask(a->ctx, card->index, log))
    {
        t->fresh = TRUE;
#define S(id, to) if (log->s[id].there) (to) = log->s[id].value
        S(8, t->r.edge);
        S(27, t->r.hotspot);
        S(9, t->r.memtemp);
        S(1, t->r.core);
        S(2, t->r.mem);
        S(19, t->r.busy);
        S(23, t->r.power);
        S(21, t->r.volts);
        S(14, t->r.fan_rpm);
        S(15, t->r.fan_pct);
        for (i = 0; i < ARRAYSIZE(AmdSensors); i++)
            if (log->s[AmdSensors[i].id].there)
                fact(t, AmdSensors[i].name, "%d %s", log->s[AmdSensors[i].id].value, AmdSensors[i].unit);
    }
    ZeroMemory(&mem, sizeof(mem));
    if (memory && !memory(a->ctx, card->index, &mem) && mem.size > 0)
    {
        t->fresh = TRUE;
        t->r.vram_total = mem.size / 1073741824.0;
        mem.type[sizeof(mem.type) - 1] = 0;
        fact(t, "Kind of memory", "%s", mem.type);
        if (mem.bandwidth > 0)
            fact(t, "Memory speed", "%.0f GB/s", mem.bandwidth / 1000.0);
    }
    if (used && !used(a->ctx, card->index, &mb) && mb >= 0)
        t->r.vram_used = mb / 1024.0;
}

static int amd_read(AMD *a, TOLD *out)
{
    int i, k, got = 0;
    /* One card is listed once for each of its screens. */
    for (i = 0; i < a->ncards && got < MAX_TOLD; i++)
    {
        if (!a->cards[i].present)
            continue;
        for (k = 0; k < got && out[k].bus != a->cards[i].bus; k++)
            ;
        if (k == got)
            amd_card(a, &a->cards[i], &out[got++]);
    }
    return got;
}

/* ---- the threads ---- */

typedef struct BRAIN { NVIDIA nv; AMD amd; } BRAIN;

/* In functions of their own: only a call can be guarded for certain (see sdk/tools/seh_audit.py). */
static __declspec(noinline) const char *brain_open(BRAIN *b, int vendor) { return vendor == VENDOR_NVIDIA ? nv_open(&b->nv) : amd_open(&b->amd); }
static __declspec(noinline) int brain_read(BRAIN *b, int vendor, TOLD *t) { return vendor == VENDOR_NVIDIA ? nv_read(&b->nv, t) : amd_read(&b->amd, t); }
static __declspec(noinline) void brain_close(BRAIN *b, int vendor) { if (vendor == VENDOR_NVIDIA) nv_close(&b->nv); else amd_close(&b->amd); }

static DWORD WINAPI work(void *arg)
{
    WORKER *w = arg;
    BRAIN *b = calloc(1, sizeof(BRAIN));
    TOLD *t = calloc(MAX_TOLD, sizeof(TOLD));
    volatile BOOL open = FALSE, dead = FALSE;
    int volatile n;

    while (b && t && !dead && WaitForSingleObject(w->stop, 0) != WAIT_OBJECT_0)
    {
        const char *volatile why = NULL;
        n = 0;
        _SEH2_TRY
        {
            if (!open)
            {
                why = brain_open(b, w->vendor);
                open = !why;
                if (why)
                    brain_close(b, w->vendor);
            }
            if (open)
                n = brain_read(b, w->vendor, t);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            why = "The maker's own part crashed, so Overpaw stopped asking it. The card itself goes on as before.";
            dead = TRUE;
            n = 0;
        }
        _SEH2_END;
        EnterCriticalSection(&Lock);
        CopyMemory(w->told, t, sizeof(TOLD) * MAX_TOLD);
        w->count = n;
        LeaveCriticalSection(&Lock);
        state(w, why ? why : n ? "" : "The maker's driver runs, but it lists no card.");
        if (WaitForSingleObject(w->stop, open && n ? 1000 : 10000) == WAIT_OBJECT_0)
            break;
    }
    if (open && !dead)
    {
        _SEH2_TRY { brain_close(b, w->vendor); }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER) { }
        _SEH2_END;
    }
    free(t);
    free(b);
    return 0;
}

void maker_start(int vendor)
{
    int side = vendor == VENDOR_NVIDIA;
    WORKER *w;

    if (!LockThere)
    {
        InitializeCriticalSection(&Lock);
        LockThere = TRUE;
    }
    if (Workers[side])
        return;
    w = calloc(1, sizeof(WORKER));
    if (!w)
        return;
    w->vendor = vendor;
    w->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    w->thread = w->stop ? CreateThread(NULL, 0, work, w, 0, NULL) : NULL;
    if (!w->thread)
    {
        if (w->stop)
            CloseHandle(w->stop);
        free(w);
        return;
    }
    Workers[side] = w;
}

void maker_stop(void)
{
    int i;
    for (i = 0; i < 2; i++)
    {
        WORKER *w = Workers[i];
        if (!w)
            continue;
        Workers[i] = NULL;
        SetEvent(w->stop);
        /* A driver that hangs keeps its thread and its room; both end with the program. */
        if (WaitForSingleObject(w->thread, 2000) != WAIT_OBJECT_0)
            continue;
        CloseHandle(w->thread);
        CloseHandle(w->stop);
        free(w);
    }
}

BOOL maker_told(int vendor, int bus, TOLD *t)
{
    WORKER *w = Workers[vendor == VENDOR_NVIDIA];
    BOOL got = FALSE;
    int i;

    if (!w)
        return FALSE;
    EnterCriticalSection(&Lock);
    for (i = 0; i < w->count && !got; i++)
        if (w->told[i].fresh && (w->told[i].bus == bus || (w->count == 1 && (bus < 0 || w->told[i].bus < 0))))
        {
            *t = w->told[i];
            got = TRUE;
        }
    LeaveCriticalSection(&Lock);
    return got;
}

const char *maker_state(int vendor)
{
    static char text[160];
    WORKER *w = Workers[vendor == VENDOR_NVIDIA];
    text[0] = 0;
    if (w)
    {
        EnterCriticalSection(&Lock);
        lstrcpynA(text, w->state, sizeof(text));
        LeaveCriticalSection(&Lock);
    }
    return text;
}
