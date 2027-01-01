/*
 * PROJECT:     PawOS power profile helper
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Power plans as programs for Windows Vista and newer know them
 *
 * A plan is a key named by its GUID, with a name, a description and settings below it. Programs
 * can list, copy, name, change, choose and delete plans. PawOS itself does not act on the
 * settings yet, they are only kept.
 *
 * Written from Microsoft's public documentation of these functions.
 */

#include <stdarg.h>

#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <ntsecapi.h>
#include <stdio.h>
#include <powrprof.h>
#include <wine/debug.h>

WINE_DEFAULT_DEBUG_CHANNEL(powrprof);

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#endif

#define SCHEMES_KEY  L"SYSTEM\\CurrentControlSet\\Control\\Power\\User\\PowerSchemes"
#define SETTINGS_KEY L"SYSTEM\\CurrentControlSet\\Control\\Power\\PowerSettings"
#define GUID_CHARS   37
#define KEY_CHARS    (ARRAY_SIZE(SCHEMES_KEY) + 3 * GUID_CHARS + 40)

/* The three plans every Windows has */
static const struct
{
    GUID Guid;
    PCWSTR Name;
    PCWSTR Description;
} StandardPlans[] =
{
    { { 0x381b4222, 0xf694, 0x41f0, { 0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e } },
      L"Balanced", L"Saves energy when the PC has little to do." },
    { { 0x8c5e7fda, 0xe8bf, 0x4a96, { 0x9a, 0x85, 0xa6, 0xe2, 0x3a, 0x8c, 0x63, 0x5c } },
      L"High performance", L"Speed first, uses more energy." },
    { { 0xa1841308, 0x3541, 0x4fab, { 0xbc, 0x81, 0xf7, 0x15, 0x56, 0xf2, 0x0b, 0x4a } },
      L"Power saver", L"Saves energy where it can." },
};

static void
GuidToText(const GUID *Guid, PWSTR Text)
{
    swprintf(Text, L"%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             Guid->Data1, Guid->Data2, Guid->Data3, Guid->Data4[0], Guid->Data4[1], Guid->Data4[2],
             Guid->Data4[3], Guid->Data4[4], Guid->Data4[5], Guid->Data4[6], Guid->Data4[7]);
}

static BOOL
TextToGuid(PCWSTR Text, GUID *Guid)
{
    unsigned int a, b, c, d[8], i;

    if (wcslen(Text) != GUID_CHARS - 1 ||
        swscanf(Text, L"%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x", &a, &b, &c,
                &d[0], &d[1], &d[2], &d[3], &d[4], &d[5], &d[6], &d[7]) != 11)
    {
        return FALSE;
    }

    Guid->Data1 = a;
    Guid->Data2 = (WORD)b;
    Guid->Data3 = (WORD)c;
    for (i = 0; i < 8; i++)
        Guid->Data4[i] = (BYTE)d[i];
    return TRUE;
}

static LONG
StorePlan(const GUID *Scheme, PCWSTR Name, PCWSTR Description)
{
    WCHAR Path[KEY_CHARS], Text[GUID_CHARS];
    HKEY Key;
    LONG Error;

    GuidToText(Scheme, Text);
    swprintf(Path, L"%s\\%s", SCHEMES_KEY, Text);
    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, Path, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, NULL);
    if (Error != ERROR_SUCCESS)
        return Error;

    Error = RegSetValueExW(Key, L"FriendlyName", 0, REG_SZ, (const BYTE *)Name,
                           (DWORD)((wcslen(Name) + 1) * sizeof(WCHAR)));
    if (Error == ERROR_SUCCESS)
        Error = RegSetValueExW(Key, L"Description", 0, REG_SZ, (const BYTE *)Description,
                               (DWORD)((wcslen(Description) + 1) * sizeof(WCHAR)));
    RegCloseKey(Key);
    return Error;
}

/* Opens the list of plans. The first one who asks with enough rights writes down the standard ones. */
static LONG
OpenPlans(REGSAM Access, PHKEY Plans)
{
    DWORD i;
    LONG Error;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, SCHEMES_KEY, 0, Access, Plans);
    if (Error != ERROR_FILE_NOT_FOUND)
        return Error;

    for (i = 0; i < ARRAY_SIZE(StandardPlans); i++)
    {
        Error = StorePlan(&StandardPlans[i].Guid, StandardPlans[i].Name, StandardPlans[i].Description);
        if (Error != ERROR_SUCCESS)
            return Error;
    }
    return RegOpenKeyExW(HKEY_LOCAL_MACHINE, SCHEMES_KEY, 0, Access, Plans);
}

static LONG
OpenPlan(const GUID *Scheme, REGSAM Access, PHKEY Plan)
{
    WCHAR Text[GUID_CHARS];
    HKEY Plans;
    LONG Error;

    if (!Scheme)
        return ERROR_INVALID_PARAMETER;

    Error = OpenPlans(KEY_READ, &Plans);
    if (Error != ERROR_SUCCESS)
        return Error;

    GuidToText(Scheme, Text);
    Error = RegOpenKeyExW(Plans, Text, 0, Access, Plan);
    RegCloseKey(Plans);
    return Error;
}

/* "subgroup\setting", or as much of it as was given */
static void
SettingPath(const GUID *SubGroup, const GUID *Setting, PWSTR Path)
{
    Path[0] = UNICODE_NULL;
    if (SubGroup)
        GuidToText(SubGroup, Path);
    if (Setting)
    {
        if (SubGroup)
            wcscat(Path, L"\\");
        GuidToText(Setting, Path + wcslen(Path));
    }
}

static LONG
OpenPart(const GUID *Scheme, const GUID *SubGroup, const GUID *Setting, BOOL Write, PHKEY Part)
{
    WCHAR Path[2 * GUID_CHARS + 1];
    HKEY Plan;
    LONG Error;

    Error = OpenPlan(Scheme, Write ? KEY_READ | KEY_WRITE : KEY_READ, &Plan);
    if (Error != ERROR_SUCCESS)
        return Error;

    if (!SubGroup && !Setting)
    {
        *Part = Plan;
        return ERROR_SUCCESS;
    }

    SettingPath(SubGroup, Setting, Path);
    if (Write)
        Error = RegCreateKeyExW(Plan, Path, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, Part, NULL);
    else
        Error = RegOpenKeyExW(Plan, Path, 0, KEY_READ, Part);
    RegCloseKey(Plan);
    return Error;
}

/* What a plan starts with when nobody changed the setting in it */
static LONG
OpenDefaults(const GUID *Scheme, const GUID *SubGroup, const GUID *Setting, BOOL Write, PHKEY Part)
{
    WCHAR Path[KEY_CHARS], Names[2 * GUID_CHARS + 1], Plan[GUID_CHARS];

    if (!Scheme || !Setting)
        return ERROR_INVALID_PARAMETER;

    SettingPath(SubGroup, Setting, Names);
    GuidToText(Scheme, Plan);
    swprintf(Path, L"%s\\%s\\DefaultPowerSchemeValues\\%s", SETTINGS_KEY, Names, Plan);
    if (Write)
        return RegCreateKeyExW(HKEY_LOCAL_MACHINE, Path, 0, NULL, 0, KEY_SET_VALUE, NULL, Part, NULL);
    return RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE, Part);
}

static LONG
ReadIndex(HKEY Key, PCWSTR Value, LPDWORD Index)
{
    DWORD Type, Size = sizeof(*Index);
    LONG Error = RegQueryValueExW(Key, Value, NULL, &Type, (LPBYTE)Index, &Size);

    if (Error == ERROR_SUCCESS && Type != REG_DWORD)
        Error = ERROR_INVALID_DATA;
    return Error;
}

static DWORD
ReadPlanIndex(const GUID *Scheme, const GUID *SubGroup, const GUID *Setting, PCWSTR Value, LPDWORD Index)
{
    HKEY Key;
    LONG Error;

    if (!Scheme || !Setting || !Index)
        return ERROR_INVALID_PARAMETER;

    Error = OpenPart(Scheme, SubGroup, Setting, FALSE, &Key);
    if (Error == ERROR_SUCCESS)
    {
        Error = ReadIndex(Key, Value, Index);
        RegCloseKey(Key);
    }
    if (Error == ERROR_FILE_NOT_FOUND)
    {
        Error = OpenDefaults(Scheme, SubGroup, Setting, FALSE, &Key);
        if (Error == ERROR_SUCCESS)
        {
            Error = ReadIndex(Key, Value, Index);
            RegCloseKey(Key);
        }
    }
    return Error;
}

static DWORD
WriteIndex(LONG Error, HKEY Key, PCWSTR Value, DWORD Index)
{
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = RegSetValueExW(Key, Value, 0, REG_DWORD, (const BYTE *)&Index, sizeof(Index));
    RegCloseKey(Key);
    return Error;
}

static DWORD
ReadText(const GUID *Scheme, const GUID *SubGroup, const GUID *Setting, PCWSTR Value, PUCHAR Buffer, LPDWORD Size)
{
    HKEY Key;
    LONG Error;

    if (!Size)
        return ERROR_INVALID_PARAMETER;
    Error = OpenPart(Scheme, SubGroup, Setting, FALSE, &Key);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = RegQueryValueExW(Key, Value, NULL, NULL, Buffer, Size);
    RegCloseKey(Key);
    return Error;
}

static DWORD
WriteText(const GUID *Scheme, const GUID *SubGroup, const GUID *Setting, PCWSTR Value, PUCHAR Buffer, DWORD Size)
{
    HKEY Key;
    LONG Error;

    if (!Buffer)
        return ERROR_INVALID_PARAMETER;
    Error = OpenPart(Scheme, SubGroup, Setting, TRUE, &Key);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = RegSetValueExW(Key, Value, 0, REG_SZ, Buffer, Size);
    RegCloseKey(Key);
    return Error;
}

DWORD WINAPI
PowerGetActiveScheme(HKEY UserRootPowerKey, GUID **ActivePolicyGuid)
{
    WCHAR Text[GUID_CHARS + 1];
    DWORD Type, Size = GUID_CHARS * sizeof(WCHAR);
    HKEY Plans;
    GUID Guid = StandardPlans[0].Guid;

    TRACE("(%p,%p)\n", UserRootPowerKey, ActivePolicyGuid);

    if (!ActivePolicyGuid)
        return ERROR_INVALID_PARAMETER;

    /* A limited user may be the first to ask, then the answer is the plan everybody starts with */
    if (OpenPlans(KEY_READ, &Plans) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(Plans, L"ActivePowerScheme", NULL, &Type, (LPBYTE)Text, &Size) == ERROR_SUCCESS &&
            Type == REG_SZ)
        {
            Text[Size / sizeof(WCHAR)] = UNICODE_NULL;
            TextToGuid(Text, &Guid);
        }
        RegCloseKey(Plans);
    }

    *ActivePolicyGuid = LocalAlloc(LMEM_FIXED, sizeof(GUID));
    if (!*ActivePolicyGuid)
        return ERROR_NOT_ENOUGH_MEMORY;
    **ActivePolicyGuid = Guid;
    return ERROR_SUCCESS;
}

DWORD WINAPI
PowerSetActiveScheme(HKEY UserRootPowerKey, const GUID *SchemeGuid)
{
    WCHAR Text[GUID_CHARS];
    HKEY Key;
    LONG Error;

    TRACE("(%p,%s)\n", UserRootPowerKey, debugstr_guid(SchemeGuid));

    Error = OpenPlan(SchemeGuid, KEY_READ, &Key);
    if (Error != ERROR_SUCCESS)
        return Error;
    RegCloseKey(Key);

    Error = OpenPlans(KEY_SET_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
        return Error;
    GuidToText(SchemeGuid, Text);
    Error = RegSetValueExW(Key, L"ActivePowerScheme", 0, REG_SZ, (const BYTE *)Text, sizeof(Text));
    RegCloseKey(Key);
    return Error;
}

DWORD WINAPI
PowerDuplicateScheme(HKEY RootPowerKey, const GUID *SourceSchemeGuid, GUID **DestinationSchemeGuid)
{
    WCHAR Text[GUID_CHARS];
    HKEY Source, Plans, Copy;
    DWORD Disposition;
    GUID *New;
    LONG Error;

    TRACE("(%p,%s,%p)\n", RootPowerKey, debugstr_guid(SourceSchemeGuid), DestinationSchemeGuid);

    if (!DestinationSchemeGuid)
        return ERROR_INVALID_PARAMETER;

    New = *DestinationSchemeGuid;
    if (!New)
    {
        New = LocalAlloc(LMEM_FIXED, sizeof(GUID));
        if (!New)
            return ERROR_NOT_ENOUGH_MEMORY;
        if (!RtlGenRandom(New, sizeof(GUID)))
        {
            LocalFree(New);
            return ERROR_GEN_FAILURE;
        }
        New->Data3 = (New->Data3 & 0x0FFF) | 0x4000;
        New->Data4[0] = (New->Data4[0] & 0x3F) | 0x80;
    }

    Error = OpenPlan(SourceSchemeGuid, KEY_READ, &Source);
    if (Error == ERROR_SUCCESS)
    {
        Error = OpenPlans(KEY_READ | KEY_WRITE, &Plans);
        if (Error == ERROR_SUCCESS)
        {
            GuidToText(New, Text);
            Error = RegCreateKeyExW(Plans, Text, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Copy, &Disposition);
            if (Error == ERROR_SUCCESS)
            {
                if (Disposition == REG_OPENED_EXISTING_KEY)
                    Error = ERROR_ALREADY_EXISTS;
                else
                    Error = RegCopyTreeW(Source, NULL, Copy);
                RegCloseKey(Copy);
            }
            RegCloseKey(Plans);
        }
        RegCloseKey(Source);
    }

    if (Error == ERROR_SUCCESS)
        *DestinationSchemeGuid = New;
    else if (!*DestinationSchemeGuid)
        LocalFree(New);
    return Error;
}

DWORD WINAPI
PowerDeleteScheme(HKEY RootPowerKey, const GUID *SchemeGuid)
{
    WCHAR Text[GUID_CHARS];
    GUID *Active;
    HKEY Plans;
    BOOL IsActive;
    LONG Error;

    TRACE("(%p,%s)\n", RootPowerKey, debugstr_guid(SchemeGuid));

    if (!SchemeGuid)
        return ERROR_INVALID_PARAMETER;

    Error = PowerGetActiveScheme(NULL, &Active);
    if (Error != ERROR_SUCCESS)
        return Error;
    IsActive = IsEqualGUID(Active, SchemeGuid);
    LocalFree(Active);
    if (IsActive)
        return ERROR_ACCESS_DENIED;

    Error = OpenPlans(KEY_READ | KEY_WRITE, &Plans);
    if (Error != ERROR_SUCCESS)
        return Error;
    GuidToText(SchemeGuid, Text);
    Error = RegDeleteTreeW(Plans, Text);
    RegCloseKey(Plans);
    return Error;
}

DWORD WINAPI
PowerEnumerate(HKEY RootPowerKey, const GUID *SchemeGuid, const GUID *SubGroup, POWER_DATA_ACCESSOR AccessFlags,
               ULONG Index, UCHAR *Buffer, DWORD *BufferSize)
{
    WCHAR Text[GUID_CHARS + 1];
    HKEY Key;
    GUID Guid;
    DWORD i, Chars;
    LONG Error;

    TRACE("(%p,%s,%s,%d,%lu,%p,%p)\n", RootPowerKey, debugstr_guid(SchemeGuid), debugstr_guid(SubGroup),
          AccessFlags, Index, Buffer, BufferSize);

    if (!BufferSize)
        return ERROR_INVALID_PARAMETER;

    if (AccessFlags == ACCESS_SCHEME)
        Error = OpenPlans(KEY_READ, &Key);
    else if (AccessFlags == ACCESS_SUBGROUP)
        Error = OpenPlan(SchemeGuid, KEY_READ, &Key);
    else if (AccessFlags == ACCESS_INDIVIDUAL_SETTING)
        Error = OpenPart(SchemeGuid, SubGroup, NULL, FALSE, &Key);
    else
        return ERROR_INVALID_PARAMETER;
    if (Error != ERROR_SUCCESS)
        return Error == ERROR_FILE_NOT_FOUND ? ERROR_NO_MORE_ITEMS : Error;

    /* Only count what is a GUID */
    for (i = 0;; i++)
    {
        Chars = ARRAY_SIZE(Text);
        Error = RegEnumKeyExW(Key, i, Text, &Chars, NULL, NULL, NULL, NULL);
        if (Error == ERROR_MORE_DATA)
            continue;
        if (Error != ERROR_SUCCESS)
            break;
        if (TextToGuid(Text, &Guid) && Index-- == 0)
            break;
    }
    RegCloseKey(Key);
    if (Error != ERROR_SUCCESS)
        return Error;

    if (Buffer && *BufferSize < sizeof(GUID))
        Error = ERROR_MORE_DATA;
    else if (Buffer)
        CopyMemory(Buffer, &Guid, sizeof(Guid));
    *BufferSize = sizeof(GUID);
    return Error;
}

DWORD WINAPI
PowerReadFriendlyName(HKEY RootPowerKey, const GUID *SchemeGuid, const GUID *SubGroup, const GUID *Setting,
                      PUCHAR Buffer, LPDWORD BufferSize)
{
    return ReadText(SchemeGuid, SubGroup, Setting, L"FriendlyName", Buffer, BufferSize);
}

DWORD WINAPI
PowerReadDescription(HKEY RootPowerKey, const GUID *SchemeGuid, const GUID *SubGroup, const GUID *Setting,
                     PUCHAR Buffer, LPDWORD BufferSize)
{
    return ReadText(SchemeGuid, SubGroup, Setting, L"Description", Buffer, BufferSize);
}

DWORD WINAPI
PowerWriteFriendlyName(HKEY RootPowerKey, const GUID *SchemeGuid, const GUID *SubGroup, const GUID *Setting,
                       PUCHAR Buffer, DWORD BufferSize)
{
    return WriteText(SchemeGuid, SubGroup, Setting, L"FriendlyName", Buffer, BufferSize);
}

DWORD WINAPI
PowerWriteDescription(HKEY RootPowerKey, const GUID *SchemeGuid, const GUID *SubGroup, const GUID *Setting,
                      PUCHAR Buffer, DWORD BufferSize)
{
    return WriteText(SchemeGuid, SubGroup, Setting, L"Description", Buffer, BufferSize);
}

/* What is known about a setting itself, whatever the plan */
static LONG
OpenSetting(const GUID *SubGroup, const GUID *Setting, const ULONG *Choice, BOOL Write, PHKEY Part)
{
    WCHAR Path[KEY_CHARS], Names[2 * GUID_CHARS + 1], Number[12] = L"";

    if (!Setting)
        return ERROR_INVALID_PARAMETER;
    SettingPath(SubGroup, Setting, Names);
    if (Choice)
        swprintf(Number, L"\\%lu", *Choice);
    swprintf(Path, L"%s\\%s%s", SETTINGS_KEY, Names, Number);
    if (Write)
        return RegCreateKeyExW(HKEY_LOCAL_MACHINE, Path, 0, NULL, 0, KEY_SET_VALUE, NULL, Part, NULL);
    return RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE, Part);
}

DWORD WINAPI
PowerWriteSettingAttributes(const GUID *SubGroup, const GUID *Setting, DWORD Attributes)
{
    HKEY Key = NULL;
    LONG Error = OpenSetting(SubGroup, Setting, NULL, TRUE, &Key);

    return WriteIndex(Error, Key, L"Attributes", Attributes);
}

DWORD WINAPI
PowerReadSettingAttributes(const GUID *SubGroup, const GUID *Setting)
{
    DWORD Attributes = 0;
    HKEY Key;

    if (OpenSetting(SubGroup, Setting, NULL, FALSE, &Key) == ERROR_SUCCESS)
    {
        if (ReadIndex(Key, L"Attributes", &Attributes) != ERROR_SUCCESS)
            Attributes = 0;
        RegCloseKey(Key);
    }
    return Attributes;
}

DWORD WINAPI
PowerReadPossibleFriendlyName(HKEY RootPowerKey, const GUID *SubGroup, const GUID *Setting, ULONG Choice,
                              PUCHAR Buffer, LPDWORD BufferSize)
{
    HKEY Key;
    LONG Error;

    if (!BufferSize)
        return ERROR_INVALID_PARAMETER;
    Error = OpenSetting(SubGroup, Setting, &Choice, FALSE, &Key);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = RegQueryValueExW(Key, L"FriendlyName", NULL, NULL, Buffer, BufferSize);
    RegCloseKey(Key);
    return Error;
}

DWORD WINAPI
PowerWritePossibleFriendlyName(HKEY RootPowerKey, const GUID *SubGroup, const GUID *Setting, ULONG Choice,
                               PUCHAR Buffer, DWORD BufferSize)
{
    HKEY Key;
    LONG Error;

    if (!Buffer)
        return ERROR_INVALID_PARAMETER;
    Error = OpenSetting(SubGroup, Setting, &Choice, TRUE, &Key);
    if (Error != ERROR_SUCCESS)
        return Error;
    Error = RegSetValueExW(Key, L"FriendlyName", 0, REG_SZ, Buffer, BufferSize);
    RegCloseKey(Key);
    return Error;
}

DWORD WINAPI
PowerRemovePowerSetting(const GUID *SubGroup, const GUID *Setting)
{
    WCHAR Path[KEY_CHARS], Names[2 * GUID_CHARS + 1];

    if (!Setting)
        return ERROR_INVALID_PARAMETER;
    SettingPath(SubGroup, Setting, Names);
    swprintf(Path, L"%s\\%s", SETTINGS_KEY, Names);
    return RegDeleteTreeW(HKEY_LOCAL_MACHINE, Path);
}

/* The same four functions for "plugged in" (AC) and "on battery" (DC) */
#define INDEX_FUNCTIONS(Kind, Value) \
DWORD WINAPI \
PowerRead##Kind##ValueIndex(HKEY Root, const GUID *Scheme, const GUID *SubGroup, const GUID *Setting, LPDWORD Index) \
{ \
    return ReadPlanIndex(Scheme, SubGroup, Setting, Value, Index); \
} \
\
DWORD WINAPI \
PowerWrite##Kind##ValueIndex(HKEY Root, const GUID *Scheme, const GUID *SubGroup, const GUID *Setting, DWORD Index) \
{ \
    HKEY Key = NULL; \
    LONG Error = Setting ? OpenPart(Scheme, SubGroup, Setting, TRUE, &Key) : ERROR_INVALID_PARAMETER; \
    return WriteIndex(Error, Key, Value, Index); \
} \
\
DWORD WINAPI \
PowerRead##Kind##DefaultIndex(HKEY Root, const GUID *Scheme, const GUID *SubGroup, const GUID *Setting, LPDWORD Index) \
{ \
    HKEY Key; \
    LONG Error = Index ? OpenDefaults(Scheme, SubGroup, Setting, FALSE, &Key) : ERROR_INVALID_PARAMETER; \
    if (Error != ERROR_SUCCESS) \
        return Error; \
    Error = ReadIndex(Key, Value, Index); \
    RegCloseKey(Key); \
    return Error; \
} \
\
DWORD WINAPI \
PowerWrite##Kind##DefaultIndex(HKEY Root, const GUID *Scheme, const GUID *SubGroup, const GUID *Setting, DWORD Index) \
{ \
    HKEY Key = NULL; \
    LONG Error = OpenDefaults(Scheme, SubGroup, Setting, TRUE, &Key); \
    return WriteIndex(Error, Key, Value, Index); \
}

INDEX_FUNCTIONS(AC, L"ACSettingIndex")
INDEX_FUNCTIONS(DC, L"DCSettingIndex")
