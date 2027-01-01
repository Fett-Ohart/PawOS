/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Finds the graphics cards and the driver each one runs on
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */
#include "overpaw.h"
#include "maker.h"
#include "pawcard.h"
#include "names.h"
#include <setupapi.h>
#include <cfgmgr32.h>
#include <devguid.h>

FOUND Found[MAX_FOUND];
int FoundCount;

const char *maker_name(int vendor)
{
    return vendor == VENDOR_AMD ? "AMD" : vendor == VENDOR_NVIDIA ? "NVIDIA" : vendor == VENDOR_INTEL ? "Intel" : "Its maker";
}

const char *card_title(int vendor, int device, int revision, int bus, BOOL *inside)
{
    int i;
    /* Intel's own cards (Arc) sit behind a bridge like everybody's; the part in the processor is on the first bus. */
    *inside = vendor == VENDOR_INTEL && !bus;
    /* One number, three cards. */
    if (vendor == VENDOR_AMD && device == 0x73bf && (revision == 0xc0 || revision == 0xc1 || revision == 0xc3))
        return revision == 0xc0 ? "AMD Radeon RX 6900 XT" : revision == 0xc1 ? "AMD Radeon RX 6800 XT" : "AMD Radeon RX 6800";
    for (i = 0; i < ARRAYSIZE(CardNames); i++)
        if (CardNames[i].vendor == vendor && CardNames[i].device == device)
        {
            *inside |= CardNames[i].inside;
            return CardNames[i].name;
        }
    return vendor == VENDOR_AMD ? "AMD graphics card" : vendor == VENDOR_NVIDIA ? "NVIDIA graphics card" : vendor == VENDOR_INTEL ? "Intel Graphics" : "Graphics card";
}

HANDLE door_open(int number, DWORD access)
{
    WCHAR path[40];
    HANDLE h;
    wsprintfW(path, PAWCARD_DEVICE L"\\files", number);
    h = CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE)
        return h;
    /* A graft without that entrance: the one for games at least says which card it is. */
    path[lstrlenW(path) - 6] = 0;
    return CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

BOOL door_info(HANDLE door, struct pawdoor_info *d)
{
    DWORD n;
    ZeroMemory(d, sizeof(*d));
    return DeviceIoControl(door, IOCTL_PAWDOOR_INFO, NULL, 0, d, sizeof(*d), &n, NULL) && n == sizeof(*d) && d->is_pci;
}

/* The open drivers find their cards by themselves, so the device list doesn't know about them. Their doors do. */
#define MAX_DOORS 8
static struct pawdoor_info Doors[MAX_DOORS];
static int DoorsSeen = -1;

static void doors_look(void)
{
    WCHAR name[32], to[64];
    HANDLE door;
    int i, seen = 0;

    for (i = 0; i < MAX_DOORS; i++)
    {
        wsprintfW(name, PAWCARD_DEVICE, i);
        if (QueryDosDeviceW(name + 4, to, ARRAYSIZE(to)))
            seen |= 1 << i;
    }
    /* Opening one makes the driver set up a whole program's worth of things. Once is enough. */
    if (seen == DoorsSeen)
        return;
    DoorsSeen = seen;
    for (i = 0; i < MAX_DOORS; i++)
    {
        ZeroMemory(&Doors[i], sizeof(Doors[i]));
        if (!(seen & 1 << i))
            continue;
        door = door_open(i, GENERIC_READ);
        if (door == INVALID_HANDLE_VALUE)
            continue;
        if (!door_info(door, &Doors[i]))
            Doors[i].vendor = 0;
        CloseHandle(door);
    }
}

static void narrow(const WCHAR *from, char *to, int size)
{
    if (!WideCharToMultiByte(CP_UTF8, 0, from, -1, to, size, NULL, NULL))
        to[0] = 0;
    to[size - 1] = 0;
}

static void property(HDEVINFO set, SP_DEVINFO_DATA *dev, DWORD what, WCHAR *out, int count)
{
    ZeroMemory(out, count * sizeof(WCHAR));
    if (!SetupDiGetDeviceRegistryPropertyW(set, dev, what, NULL, (BYTE *)out, (count - 2) * sizeof(WCHAR), NULL))
        out[0] = 0;
}

static void value(HKEY key, const WCHAR *name, WCHAR *out, int count)
{
    DWORD n = (count - 1) * sizeof(WCHAR), type;
    ZeroMemory(out, count * sizeof(WCHAR));
    if (RegQueryValueExW(key, name, NULL, &type, (BYTE *)out, &n) != ERROR_SUCCESS || type != REG_SZ)
        out[0] = 0;
}

/* NVIDIA hides the number people know in the last five digits: 32.0.16.2147 is 621.47. */
static void known_version(int vendor, const WCHAR *raw, char *out, int size)
{
    WCHAR digits[32];
    int i, n = 0;

    narrow(raw, out, size);
    if (vendor != VENDOR_NVIDIA)
        return;
    for (i = 0; raw[i] && n < 31; i++)
        if (raw[i] >= '0' && raw[i] <= '9')
            digits[n++] = raw[i];
    if (n >= 9)
        _snprintf(out, size - 1, "%c%c%c.%c%c", (char)digits[n - 5], (char)digits[n - 4], (char)digits[n - 3], (char)digits[n - 2], (char)digits[n - 1]);
}

/* Was this driver put in after PawOS started? Only then a restart can help. Its INF was copied on that day. */
static BOOL since_start(const WCHAR *inf)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    WCHAR path[MAX_PATH];
    FILETIME ft;
    ULARGE_INTEGER now, made;
    UINT n = GetWindowsDirectoryW(path, MAX_PATH - 40);

    if (!n || n >= MAX_PATH - 40 || !inf[0] || lstrlenW(inf) > 30)
        return FALSE;
    lstrcatW(path, L"\\inf\\");
    lstrcatW(path, inf);
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &a))
        return FALSE;
    GetSystemTimeAsFileTime(&ft);
    now.LowPart = ft.dwLowDateTime, now.HighPart = ft.dwHighDateTime;
    made.LowPart = a.ftCreationTime.dwLowDateTime, made.HighPart = a.ftCreationTime.dwHighDateTime;
    return made.QuadPart + GetTickCount64() * 10000 > now.QuadPart;
}

static BOOL look_at(HDEVINFO set, SP_DEVINFO_DATA *dev, FOUND *d)
{
    WCHAR t[512], provider[96] = L"", version[32] = L"", date[32] = L"", inf[64] = L"";
    const WCHAR *p;
    const char *title;
    int i;
    ULONG status = 0, problem = 0;
    DWORD bus;
    BOOL screen;
    HKEY key;

    ZeroMemory(d, sizeof(*d));
    property(set, dev, SPDRP_HARDWAREID, t, ARRAYSIZE(t));
    p = wcsstr(t, L"VEN_");
    if (!p)
        return FALSE;
    d->vendor = (int)wcstol(p + 4, NULL, 16);
    if (d->vendor != VENDOR_AMD && d->vendor != VENDOR_NVIDIA && d->vendor != VENDOR_INTEL)
        return FALSE;
    p = wcsstr(t, L"DEV_");
    d->device = p ? (int)wcstol(p + 4, NULL, 16) : 0;
    p = wcsstr(t, L"REV_");
    d->revision = p ? (int)wcstol(p + 4, NULL, 16) : 0;
    /* Class 03 is graphics; the same maker also sells sound, USB and chipset parts. Lists end in an empty text. */
    screen = IsEqualGUID(&dev->ClassGuid, &GUID_DEVCLASS_DISPLAY);
    for (p = t; *p && !screen; p += lstrlenW(p) + 1)
        screen = wcsstr(p, L"CC_03") != NULL;
    property(set, dev, SPDRP_COMPATIBLEIDS, t, ARRAYSIZE(t));
    for (p = t; *p && !screen; p += lstrlenW(p) + 1)
        screen = wcsstr(p, L"CC_03") != NULL;
    if (!screen)
        return FALSE;

    property(set, dev, SPDRP_DEVICEDESC, t, ARRAYSIZE(t));
    narrow(t, d->name, sizeof(d->name));
    property(set, dev, SPDRP_SERVICE, t, ARRAYSIZE(t));
    lstrcpynW(d->service, t, ARRAYSIZE(d->service));
    d->bus = SetupDiGetDeviceRegistryPropertyW(set, dev, SPDRP_BUSNUMBER, NULL, (BYTE *)&bus, sizeof(bus), NULL) ? (int)bus : -1;

    key = SetupDiOpenDevRegKey(set, dev, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
    if (key != INVALID_HANDLE_VALUE)
    {
        value(key, L"ProviderName", provider, ARRAYSIZE(provider));
        value(key, L"DriverVersion", version, ARRAYSIZE(version));
        value(key, L"DriverDate", date, ARRAYSIZE(date));
        value(key, L"InfPath", inf, ARRAYSIZE(inf));
        RegCloseKey(key);
    }
    known_version(d->vendor, version, d->version, sizeof(d->version));
    narrow(date, d->date, sizeof(d->date));

    /* The graft's drivers all begin with lx (drivers/graft). */
    if (!_wcsnicmp(d->service, L"lx", 2))
        d->driver = DRIVER_OURS;
    else if (d->service[0] && (wcsstr(provider, L"NVIDIA") || wcsstr(provider, L"Advanced Micro Devices") || !wcsncmp(provider, L"AMD", 3)))
    {
        d->driver = DRIVER_ASLEEP;
        if (CM_Get_DevNode_Status(&status, &problem, dev->DevInst, 0) == CR_SUCCESS)
        {
            if ((status & DN_STARTED) && !(status & DN_HAS_PROBLEM))
                d->driver = DRIVER_MAKER;
            else if (status & DN_HAS_PROBLEM)
                d->problem = (int)problem;
        }
        d->fresh = d->driver == DRIVER_ASLEEP && since_start(inf);
    }
    /* An open door means the open driver runs the card, also where the maker's own is installed and didn't start. */
    for (i = 0; i < MAX_DOORS && (d->driver == DRIVER_NONE || d->driver == DRIVER_ASLEEP); i++)
        if ((int)Doors[i].vendor == d->vendor && (int)Doors[i].device == d->device && (d->bus < 0 || (int)Doors[i].bus == d->bus))
        {
            d->driver = DRIVER_OURS;
            d->problem = 0;
            d->fresh = FALSE;
            d->version[0] = d->date[0] = 0;
            d->service[0] = 0;
        }

    /* A maker's driver brings the exact name. Without one, the list only knows "VGA-compatible". */
    title = card_title(d->vendor, d->device, d->revision, d->bus, &d->inside);
    if (!d->name[0] || d->driver == DRIVER_NONE || d->driver == DRIVER_OURS)
        lstrcpynA(d->name, title, sizeof(d->name));
    return TRUE;
}

/* The service PawGrafts starts the open drivers after the desktop, one after the other, and stays for some minutes more.
 * A minute after it was first seen, whatever hasn't come won't come. */
#define WAKING_MS 75000
BOOL drivers_waking(void)
{
    static ULONGLONG looked, since;
    static BOOL running;
    ULONGLONG now = GetTickCount64();
    SERVICE_STATUS st;
    SC_HANDLE m, s;

    if (!looked || now - looked >= 1000)
    {
        looked = now;
        running = FALSE;
        m = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
        s = m ? OpenServiceW(m, L"PawGrafts", SERVICE_QUERY_STATUS) : NULL;
        if (s && QueryServiceStatus(s, &st))
            running = st.dwCurrentState == SERVICE_RUNNING || st.dwCurrentState == SERVICE_START_PENDING;
        if (s)
            CloseServiceHandle(s);
        if (m)
            CloseServiceHandle(m);
        if (!running)
            since = 0;
        else if (!since)
            since = now;
    }
    return running && now - since < WAKING_MS;
}

BOOL drivers_look(void)
{
    static FOUND now[MAX_FOUND];
    SP_DEVINFO_DATA dev;
    HDEVINFO set;
    BOOL other;
    int i, n = 0;

    doors_look();
    ZeroMemory(now, sizeof(now));
    set = SetupDiGetClassDevsW(NULL, L"PCI", NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE)
        return FALSE;
    dev.cbSize = sizeof(dev);
    for (i = 0; n < MAX_FOUND && SetupDiEnumDeviceInfo(set, i, &dev); i++)
        if (look_at(set, &dev, &now[n]))
            n++;
    SetupDiDestroyDeviceInfoList(set);
    if (n < MAX_FOUND)
        ZeroMemory(&now[n], sizeof(now[n]));
    other = n != FoundCount || memcmp(now, Found, sizeof(now));
    CopyMemory(Found, now, sizeof(now));
    FoundCount = n;
    return other;
}

/* System32 first; some drivers keep the file only in their own folder, beside the driver. Nowhere else. */
HMODULE maker_library(const WCHAR *name, int vendor)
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

/* Under which name a card on the open driver is remembered: the same in the window and in the helper. */
void card_section(WCHAR *section, const FILES *f, int number)
{
    char who[96];
    card_text(f, "unique_id", who, 17);
    who[strcspn(who, "\r\n]\\")] = 0;
    wsprintfW(section, L"Card%d %S", number, who);
}
