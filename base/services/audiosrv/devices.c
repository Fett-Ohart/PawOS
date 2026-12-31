/*
 * PROJECT:     PawOS Audio Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Made-up sound devices, and what is sent from one to another
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * A mixer program (Lantern Audio, for example) makes devices like "Music" or
 * "Stream mix". Programs see them beside the real ones: they play into one, or
 * record from one as if it were a microphone. Routes carry the sound of a
 * device on to others, and to the real speakers. All of it lives here and in
 * the registry, so it goes on working while the mixer program is closed.
 */

#include "audiosrv.h"
#include "devices.h"

#include <stdio.h>
#include <winerror.h>
#include <winreg.h>

#define NDEBUG
#include <debug.h>

#define MAX_DEVICES         64
#define MAX_ROUTES          512
#define FULL_VOLUME         10000
#define MUTED               0x80000000

/* The microphone runs by its own clock, so a little is kept ready */
#define HEARD_FRAMES        (DEVICE_PERIOD * 12)
#define HEARD_START         (DEVICE_PERIOD * 2)
#define HEARD_MOST          (DEVICE_PERIOD * 6)

struct _DEVICE
{
    AE_DEVICE_INFO Info;
    ULONG Waiting;              /* Only while the order is made */
    float Mix[DEVICE_PERIOD * AE_CHANNELS];
};

typedef struct _ROUTE
{
    PDEVICE From, To;
    ULONG Mute;
    float Volume;
} ROUTE, *PROUTE;

static const GUID SpeakersId = AE_SPEAKERS_ID;
static const GUID MicrophoneId = AE_MICROPHONE_ID;
static const WCHAR DevicesKey[] = L"SOFTWARE\\PawOS\\Sound\\Devices";

/* In an order in which every device comes after all that send to it */
static PDEVICE Devices[MAX_DEVICES];
static ULONG DeviceCount;
static ROUTE Routes[MAX_ROUTES];
static ULONG RouteCount;
static PDEVICE Defaults[2];         /* By flow */

static float Heard[HEARD_FRAMES * AE_CHANNELS];
static ULONG HeardFirst, HeardCount;
static BOOL HeardRuns;

PDEVICE Speakers, Microphone;
ULONG DevicesGeneration = 1;
volatile BOOL DevicesUnsaved;

static float
CheckVolume(float Volume)
{
    /* Written so that a NaN ends up as 0 */
    if (!(Volume > 0.0f))
        return 0.0f;
    return Volume > 1.0f ? 1.0f : Volume;
}

/* FINDING ********************************************************************/

PDEVICE
FindDevice(const GUID *Id)
{
    ULONG i;

    for (i = 0; i < DeviceCount; i++)
    {
        if (IsEqualGUID(&Devices[i]->Info.Id, Id))
            return Devices[i];
    }
    return NULL;
}

PDEVICE
DefaultDevice(ULONG Flow)
{
    return Defaults[Flow];
}

const GUID *
DeviceId(PDEVICE Device)
{
    return &Device->Info.Id;
}

ULONG
DeviceKind(PDEVICE Device)
{
    return Device->Info.Kind;
}

PDEVICE
NextDevice(ULONG Index)
{
    return Index < DeviceCount ? Devices[Index] : NULL;
}

VOID
GetDevice(PDEVICE Device, PAE_DEVICE_INFO Info)
{
    *Info = Device->Info;
    if (Device == Defaults[AE_FLOW_RENDER])
        Info->Kind |= AE_DEVICE_DEFAULT_PLAY;
    if (Device == Defaults[AE_FLOW_CAPTURE])
        Info->Kind |= AE_DEVICE_DEFAULT_RECORD;
}

static PROUTE
FindRoute(PDEVICE From, PDEVICE To)
{
    ULONG i;

    for (i = 0; i < RouteCount; i++)
    {
        if (Routes[i].From == From && Routes[i].To == To)
            return &Routes[i];
    }
    return NULL;
}

/* Devices is in order, so once through is enough */
static BOOL
Reaches(PDEVICE From, PDEVICE To, BOOL Heard)
{
    BOOL Has[MAX_DEVICES] = { FALSE };
    ULONG i, r, t;

    for (i = 0; i < DeviceCount; i++)
    {
        if (Devices[i] == From)
            Has[i] = TRUE;
        if (!Has[i])
            continue;
        if (Devices[i] == To)
            return TRUE;
        if (Heard && Devices[i]->Info.Mute)
            continue;
        for (r = 0; r < RouteCount; r++)
        {
            if (Routes[r].From != Devices[i] || (Heard && Routes[r].Mute))
                continue;
            for (t = i + 1; t < DeviceCount; t++)
            {
                if (Devices[t] == Routes[r].To)
                    Has[t] = TRUE;
            }
        }
    }
    return FALSE;
}

BOOL
DeviceReaches(PDEVICE From, PDEVICE To)
{
    return Reaches(From, To, TRUE);
}

/* Puts every device after all that send to it. There are no circles, SetRoute sees to that. */
static VOID
SortDevices(VOID)
{
    PDEVICE Sorted[MAX_DEVICES];
    ULONG Done, i, r;

    for (i = 0; i < DeviceCount; i++)
        Devices[i]->Waiting = 0;
    for (r = 0; r < RouteCount; r++)
        Routes[r].To->Waiting++;

    for (Done = 0; Done < DeviceCount; Done++)
    {
        for (i = 0; i < DeviceCount && Devices[i]->Waiting; i++)
            ;
        if (i == DeviceCount)
        {
            DPRINT1("The routes go in a circle\n");
            return;
        }
        Sorted[Done] = Devices[i];
        Devices[i]->Waiting = (ULONG)-1;     /* Taken */
        for (r = 0; r < RouteCount; r++)
        {
            if (Routes[r].From == Devices[i])
                Routes[r].To->Waiting--;
        }
    }
    memcpy(Devices, Sorted, DeviceCount * sizeof(PDEVICE));
}

/* SOUND **********************************************************************/

VOID
DevicesClear(VOID)
{
    ULONG i;

    for (i = 0; i < DeviceCount; i++)
        memset(Devices[i]->Mix, 0, sizeof(Devices[i]->Mix));
}

float *
DeviceMix(PDEVICE Device)
{
    return Device->Mix;
}

VOID
DevicesHear(float *Data, ULONG Frames)
{
    float Volume = Microphone->Info.Mute ? 0.0f : Microphone->Info.Volume;
    ULONG Place, i;

    for (i = 0; i < Frames * AE_CHANNELS; i++)
        Data[i] *= Volume;

    for (i = 0; i < Frames && HeardCount < HEARD_FRAMES; i++, HeardCount++)
    {
        Place = (HeardFirst + HeardCount) % HEARD_FRAMES;
        Heard[Place * 2] = Data[i * 2];
        Heard[Place * 2 + 1] = Data[i * 2 + 1];
    }
    if (HeardCount > HEARD_MOST)
    {
        /* Nobody takes it, or the speakers are slower. Don't let the delay grow. */
        i = HeardCount - HEARD_START;
        HeardFirst = (HeardFirst + i) % HEARD_FRAMES;
        HeardCount = HEARD_START;
    }
}

VOID
DevicesForget(VOID)
{
    HeardCount = 0;
    HeardRuns = FALSE;
}

static VOID
TakeHeard(float *Out)
{
    ULONG i;

    if (!HeardRuns && HeardCount < HEARD_START)
        return;
    HeardRuns = HeardCount >= DEVICE_PERIOD;
    if (!HeardRuns)
        return;

    for (i = 0; i < DEVICE_PERIOD; i++)
    {
        *Out++ = Heard[HeardFirst * 2];
        *Out++ = Heard[HeardFirst * 2 + 1];
        HeardFirst = (HeardFirst + 1) % HEARD_FRAMES;
    }
    HeardCount -= DEVICE_PERIOD;
}

VOID
DevicesRun(VOID)
{
    ULONG d, r, i;

    TakeHeard(Microphone->Mix);

    for (d = 0; d < DeviceCount; d++)
    {
        PDEVICE Device = Devices[d];
        float *Peak = Device->Info.Peak;
        float Volume = Device->Info.Mute ? 0.0f : Device->Info.Volume;

        /* The microphone's volume is in it already, the speakers have their own */
        if (Device == Microphone || Device == Speakers)
            Volume = 1.0f;

        Peak[0] = Peak[0] > 0.001f ? Peak[0] * 0.9f : 0.0f;
        Peak[1] = Peak[1] > 0.001f ? Peak[1] * 0.9f : 0.0f;
        for (i = 0; i < DEVICE_PERIOD * AE_CHANNELS; i++)
        {
            float Sample = Device->Mix[i] * Volume;
            float Size = Sample < 0.0f ? -Sample : Sample;

            Device->Mix[i] = Sample;
            if (Size > Peak[i & 1])
                Peak[i & 1] = Size > 1.0f ? 1.0f : Size;
        }

        for (r = 0; r < RouteCount; r++)
        {
            float *To = Routes[r].To->Mix;

            Volume = Routes[r].Volume;
            if (Routes[r].From != Device || Routes[r].Mute || Volume == 0.0f)
                continue;
            for (i = 0; i < DEVICE_PERIOD * AE_CHANNELS; i++)
                To[i] += Device->Mix[i] * Volume;
        }
    }
}

/* CHANGING *******************************************************************/

static PDEVICE
AddDevice(const GUID *Id, ULONG Kind, PCWSTR Name)
{
    PDEVICE Device;

    if (DeviceCount == MAX_DEVICES)
        return NULL;
    Device = calloc(1, sizeof(*Device));
    if (!Device)
        return NULL;
    Device->Info.Id = *Id;
    Device->Info.Kind = Kind;
    Device->Info.Volume = 1.0f;
    lstrcpynW(Device->Info.Name, Name, AE_NAME_LENGTH);
    Devices[DeviceCount++] = Device;
    DevicesGeneration++;
    return Device;
}

HRESULT
SetDevice(const AE_DEVICE_INFO *Info, ULONG Fields)
{
    static const GUID Zero;
    PDEVICE Device = FindDevice(&Info->Id);
    WCHAR Name[AE_NAME_LENGTH];

    if (Device == Speakers || (Device == Microphone && (Fields & (AE_FIELD_NAME | AE_FIELD_KIND))))
        return E_INVALIDARG;

    memcpy(Name, Info->Name, sizeof(Name));
    Name[AE_NAME_LENGTH - 1] = UNICODE_NULL;

    if (!Device)
    {
        if (!(Fields & AE_FIELD_NAME) || !(Fields & AE_FIELD_KIND) || !Name[0] ||
            IsEqualGUID(&Info->Id, &Zero) ||
            (Info->Kind & ~(AE_DEVICE_PLAYS | AE_DEVICE_RECORDS)))
        {
            return E_INVALIDARG;
        }
        Device = AddDevice(&Info->Id, Info->Kind, Name);
        if (!Device)
            return E_OUTOFMEMORY;
    }
    else
    {
        if (Fields & AE_FIELD_KIND)
        {
            if (Info->Kind & ~(AE_DEVICE_PLAYS | AE_DEVICE_RECORDS))
                return E_INVALIDARG;
            if (Device->Info.Kind != Info->Kind)
            {
                Device->Info.Kind = Info->Kind;
                if (!(Info->Kind & AE_DEVICE_PLAYS) && Defaults[AE_FLOW_RENDER] == Device)
                    Defaults[AE_FLOW_RENDER] = Speakers;
                if (!(Info->Kind & AE_DEVICE_RECORDS) && Defaults[AE_FLOW_CAPTURE] == Device)
                    Defaults[AE_FLOW_CAPTURE] = Microphone;
                DevicesGeneration++;
            }
        }
        if ((Fields & AE_FIELD_NAME) && Name[0] && wcscmp(Device->Info.Name, Name))
        {
            wcscpy(Device->Info.Name, Name);
            DevicesGeneration++;
        }
    }

    if (Fields & AE_FIELD_VOLUME)
        Device->Info.Volume = CheckVolume(Info->Volume);
    if (Fields & AE_FIELD_MUTE)
        Device->Info.Mute = Info->Mute != 0;
    DevicesUnsaved = TRUE;
    return S_OK;
}

HRESULT
DeleteDevice(const GUID *Id)
{
    PDEVICE Device = FindDevice(Id);
    ULONG i, Kept = 0;

    if (!Device)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (Device == Speakers || Device == Microphone)
        return E_INVALIDARG;

    for (i = 0; i < RouteCount; i++)
    {
        if (Routes[i].From != Device && Routes[i].To != Device)
            Routes[Kept++] = Routes[i];
    }
    RouteCount = Kept;

    for (i = Kept = 0; i < DeviceCount; i++)
    {
        if (Devices[i] != Device)
            Devices[Kept++] = Devices[i];
    }
    DeviceCount = Kept;

    if (Defaults[AE_FLOW_RENDER] == Device)
        Defaults[AE_FLOW_RENDER] = Speakers;
    if (Defaults[AE_FLOW_CAPTURE] == Device)
        Defaults[AE_FLOW_CAPTURE] = Microphone;
    free(Device);
    DevicesGeneration++;
    DevicesUnsaved = TRUE;
    return S_OK;
}

HRESULT
SetDefaultDevice(const GUID *Id, ULONG Flow)
{
    PDEVICE Device = FindDevice(Id);

    if (!Device)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (!(Device->Info.Kind & (Flow == AE_FLOW_CAPTURE ? AE_DEVICE_RECORDS : AE_DEVICE_PLAYS)))
        return E_INVALIDARG;
    if (Defaults[Flow] != Device)
    {
        Defaults[Flow] = Device;
        DevicesGeneration++;
        DevicesUnsaved = TRUE;
    }
    return S_OK;
}

HRESULT
GetRoute(ULONG Index, PAE_ROUTE_INFO Info)
{
    if (Index >= RouteCount)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    Info->From = Routes[Index].From->Info.Id;
    Info->To = Routes[Index].To->Info.Id;
    Info->Mute = Routes[Index].Mute;
    Info->Volume = Routes[Index].Volume;
    return S_OK;
}

HRESULT
SetRoute(const AE_ROUTE_INFO *Info)
{
    PDEVICE From = FindDevice(&Info->From), To = FindDevice(&Info->To);
    PROUTE Route;

    if (!From || !To)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (From == Speakers || To == Microphone)
        return E_INVALIDARG;

    Route = FindRoute(From, To);
    if (!Route)
    {
        /* Never in a circle, not even through a muted route: somebody may unmute it */
        if (Reaches(To, From, FALSE))
            return HRESULT_FROM_WIN32(ERROR_CIRCULAR_DEPENDENCY);
        if (RouteCount == MAX_ROUTES)
            return E_OUTOFMEMORY;
        Route = &Routes[RouteCount++];
        Route->From = From;
        Route->To = To;
        SortDevices();
    }
    Route->Mute = Info->Mute != 0;
    Route->Volume = CheckVolume(Info->Volume);
    DevicesUnsaved = TRUE;
    return S_OK;
}

HRESULT
DeleteRoute(const AE_ROUTE_INFO *Info)
{
    PDEVICE From = FindDevice(&Info->From), To = FindDevice(&Info->To);
    PROUTE Route = From && To ? FindRoute(From, To) : NULL;

    if (!Route)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    *Route = Routes[--RouteCount];
    DevicesUnsaved = TRUE;
    return S_OK;
}

/* REMEMBERING ****************************************************************/

/*
 * Devices\{id}: Name, Kind, Level and one Level for each device it sends to
 * (the value is named by its id). Devices itself holds the two defaults.
 */

static ULONG
PackVolume(float Volume, ULONG Mute)
{
    return (ULONG)(Volume * FULL_VOLUME + 0.5f) | (Mute ? MUTED : 0);
}

static float
UnpackVolume(ULONG Value)
{
    Value &= ~MUTED;
    return Value < FULL_VOLUME ? (float)Value / FULL_VOLUME : 1.0f;
}

static VOID
IdToText(const GUID *Id, PWSTR Text)
{
    _snwprintf(Text, 39, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
               Id->Data1, Id->Data2, Id->Data3, Id->Data4[0], Id->Data4[1], Id->Data4[2],
               Id->Data4[3], Id->Data4[4], Id->Data4[5], Id->Data4[6], Id->Data4[7]);
    Text[38] = UNICODE_NULL;
}

static BOOL
TextToId(PCWSTR Text, GUID *Id)
{
    ULONG d[11], i;

    if (wcslen(Text) != 38 ||
        swscanf(Text, L"{%8lx-%4lx-%4lx-%2lx%2lx-%2lx%2lx%2lx%2lx%2lx%2lx}",
                &d[0], &d[1], &d[2], &d[3], &d[4], &d[5], &d[6], &d[7], &d[8], &d[9], &d[10]) != 11)
    {
        return FALSE;
    }
    Id->Data1 = d[0];
    Id->Data2 = (USHORT)d[1];
    Id->Data3 = (USHORT)d[2];
    for (i = 0; i < 8; i++)
        Id->Data4[i] = (UCHAR)d[3 + i];
    return TRUE;
}

static BOOL
ReadNumber(HKEY Key, PCWSTR Name, PULONG Value)
{
    ULONG Type, Size = sizeof(*Value);

    return RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)Value, &Size) == ERROR_SUCCESS &&
           Type == REG_DWORD && Size == sizeof(*Value);
}

static BOOL
ReadString(HKEY Key, PCWSTR Name, PWSTR Text, ULONG Count)
{
    ULONG Type, Size = (Count - 1) * sizeof(WCHAR);

    memset(Text, 0, Count * sizeof(WCHAR));
    return RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)Text, &Size) == ERROR_SUCCESS &&
           Type == REG_SZ && Text[0];
}

static VOID
LoadDefault(HKEY Root, PCWSTR Value, ULONG Flow)
{
    WCHAR Text[40];
    GUID Id;

    if (ReadString(Root, Value, Text, RTL_NUMBER_OF(Text)) && TextToId(Text, &Id))
        SetDefaultDevice(&Id, Flow);
}

/* First all devices, then what they send, because that needs both ends */
static VOID
LoadDevice(HKEY Root, PCWSTR IdText, BOOL SecondTime)
{
    AE_DEVICE_INFO Info;
    AE_ROUTE_INFO Route;
    WCHAR Text[64];
    ULONG Index, Level, Count, Type, Size;
    HKEY Key;

    memset(&Info, 0, sizeof(Info));
    if (!TextToId(IdText, &Info.Id) ||
        RegOpenKeyExW(Root, IdText, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
    {
        return;
    }

    if (!SecondTime)
    {
        ULONG Fields = AE_FIELD_NAME | AE_FIELD_KIND;

        if (ReadNumber(Key, L"Level", &Level))
        {
            Fields |= AE_FIELD_VOLUME | AE_FIELD_MUTE;
            Info.Volume = UnpackVolume(Level);
            Info.Mute = Level & MUTED;
        }
        if (IsEqualGUID(&Info.Id, &MicrophoneId))
            SetDevice(&Info, Fields & (AE_FIELD_VOLUME | AE_FIELD_MUTE));
        else if (ReadString(Key, L"Name", Info.Name, AE_NAME_LENGTH) && ReadNumber(Key, L"Kind", &Info.Kind))
            SetDevice(&Info, Fields);
    }
    else for (Index = 0; ; Index++)
    {
        LONG Error;

        Count = RTL_NUMBER_OF(Text);
        Size = sizeof(Level);
        Error = RegEnumValueW(Key, Index, Text, &Count, NULL, &Type, (PBYTE)&Level, &Size);
        if (Error == ERROR_MORE_DATA)
            continue;
        if (Error != ERROR_SUCCESS)
            break;
        if (Type != REG_DWORD || Size != sizeof(Level) || !TextToId(Text, &Route.To))
            continue;
        Route.From = Info.Id;
        Route.Volume = UnpackVolume(Level);
        Route.Mute = Level & MUTED;
        SetRoute(&Route);
    }
    RegCloseKey(Key);
}

VOID
DevicesInit(VOID)
{
    WCHAR Text[64];
    ULONG Round, Index, Count;
    HKEY Root;

    Microphone = AddDevice(&MicrophoneId, AE_DEVICE_RECORDS | AE_DEVICE_REAL, L"");
    Speakers = AddDevice(&SpeakersId, AE_DEVICE_PLAYS | AE_DEVICE_REAL, L"");
    if (!Microphone || !Speakers)
        ExitProcess(1);
    Defaults[AE_FLOW_RENDER] = Speakers;
    Defaults[AE_FLOW_CAPTURE] = Microphone;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, DevicesKey, 0, KEY_READ, &Root) != ERROR_SUCCESS)
        return;
    for (Round = 0; Round < 2; Round++)
    {
        for (Index = 0; ; Index++)
        {
            Count = RTL_NUMBER_OF(Text);
            if (RegEnumKeyExW(Root, Index, Text, &Count, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
                break;
            LoadDevice(Root, Text, Round != 0);
        }
    }
    LoadDefault(Root, L"DefaultPlay", AE_FLOW_RENDER);
    LoadDefault(Root, L"DefaultRecord", AE_FLOW_CAPTURE);
    RegCloseKey(Root);
    DevicesUnsaved = FALSE;
}

static VOID
WriteNumber(HKEY Key, PCWSTR Name, ULONG Value)
{
    RegSetValueExW(Key, Name, 0, REG_DWORD, (PBYTE)&Value, sizeof(Value));
}

static VOID
WriteString(HKEY Key, PCWSTR Name, PCWSTR Text)
{
    RegSetValueExW(Key, Name, 0, REG_SZ, (PBYTE)Text, (ULONG)(wcslen(Text) + 1) * sizeof(WCHAR));
}

typedef struct _SAVED
{
    GUID Defaults[2];
    ULONG DeviceCount, RouteCount;
    AE_DEVICE_INFO Devices[MAX_DEVICES];
    AE_ROUTE_INFO Routes[MAX_ROUTES];
} SAVED, *PSAVED;

static BOOL
IsSaved(const SAVED *Saved, PCWSTR Text)
{
    GUID Id;
    ULONG i;

    if (!TextToId(Text, &Id))
        return FALSE;
    for (i = 0; i < Saved->DeviceCount; i++)
    {
        if (IsEqualGUID(&Saved->Devices[i].Id, &Id))
            return TRUE;
    }
    return FALSE;
}

static VOID
SaveDevice(HKEY Root, const SAVED *Saved, const AE_DEVICE_INFO *Device)
{
    WCHAR Text[64];
    ULONG i, Count, Type;
    HKEY Key;
    GUID To;

    IdToText(&Device->Id, Text);
    if (RegCreateKeyExW(Root, Text, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &Key, NULL) != ERROR_SUCCESS)
        return;

    if (!(Device->Kind & AE_DEVICE_REAL))
    {
        WriteString(Key, L"Name", Device->Name);
        WriteNumber(Key, L"Kind", Device->Kind);
    }
    WriteNumber(Key, L"Level", PackVolume(Device->Volume, Device->Mute));

    for (i = 0; i < Saved->RouteCount; i++)
    {
        if (!IsEqualGUID(&Saved->Routes[i].From, &Device->Id))
            continue;
        IdToText(&Saved->Routes[i].To, Text);
        WriteNumber(Key, Text, PackVolume(Saved->Routes[i].Volume, Saved->Routes[i].Mute));
    }

    /* Routes that are gone. From the back, so that the numbers stay right. */
    if (RegQueryInfoKeyW(Key, NULL, NULL, NULL, NULL, NULL, NULL, &Count, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
        Count = 0;
    while (Count--)
    {
        ULONG Length = RTL_NUMBER_OF(Text);

        if (RegEnumValueW(Key, Count, Text, &Length, NULL, &Type, NULL, NULL) != ERROR_SUCCESS ||
            !TextToId(Text, &To))
        {
            continue;
        }
        for (i = 0; i < Saved->RouteCount; i++)
        {
            if (IsEqualGUID(&Saved->Routes[i].From, &Device->Id) && IsEqualGUID(&Saved->Routes[i].To, &To))
                break;
        }
        if (i == Saved->RouteCount)
            RegDeleteValueW(Key, Text);
    }
    RegCloseKey(Key);
}

VOID
DevicesSave(PCRITICAL_SECTION Lock)
{
    PSAVED Saved = malloc(sizeof(*Saved));
    WCHAR Text[64];
    ULONG i, Count;
    HKEY Root;

    if (!Saved)
        return;

    /* The sound can't wait for the registry, so only the copy is made with the lock */
    EnterCriticalSection(Lock);
    DevicesUnsaved = FALSE;
    Saved->Defaults[0] = Defaults[0]->Info.Id;
    Saved->Defaults[1] = Defaults[1]->Info.Id;
    Saved->DeviceCount = Saved->RouteCount = 0;
    for (i = 0; i < DeviceCount; i++)
    {
        if (Devices[i] != Speakers)
            Saved->Devices[Saved->DeviceCount++] = Devices[i]->Info;
    }
    for (i = 0; i < RouteCount; i++)
        GetRoute(i, &Saved->Routes[Saved->RouteCount++]);
    LeaveCriticalSection(Lock);

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, DevicesKey, 0, NULL, 0, KEY_READ | KEY_WRITE | DELETE,
                        NULL, &Root, NULL) == ERROR_SUCCESS)
    {
        for (i = 0; i < Saved->DeviceCount; i++)
            SaveDevice(Root, Saved, &Saved->Devices[i]);

        if (RegQueryInfoKeyW(Root, NULL, NULL, NULL, &Count, NULL, NULL, NULL, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            Count = 0;
        while (Count--)
        {
            ULONG Length = RTL_NUMBER_OF(Text);

            if (RegEnumKeyExW(Root, Count, Text, &Length, NULL, NULL, NULL, NULL) == ERROR_SUCCESS &&
                !IsSaved(Saved, Text))
            {
                RegDeleteKeyW(Root, Text);
            }
        }

        IdToText(&Saved->Defaults[0], Text);
        WriteString(Root, L"DefaultPlay", Text);
        IdToText(&Saved->Defaults[1], Text);
        WriteString(Root, L"DefaultRecord", Text);
        RegCloseKey(Root);
    }
    free(Saved);
}
