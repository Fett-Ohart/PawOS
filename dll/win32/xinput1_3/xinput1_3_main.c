/*
 * PROJECT:     PawOS XInput
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Gives games up to four controllers, all looking like Xbox controllers
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The layout of the PlayStation reports is described by Linux's
 * drivers/hid/hid-playstation.c.
 */

/*
 * The other xinput DLLs only forward to this one. The first call looks for
 * controllers and starts a thread. From then on only that thread opens, reads,
 * writes and closes devices; the functions games call just copy from and to
 * the slots, so a game may ask a thousand times a second.
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winreg.h>
#include <wingdi.h>
#include <winuser.h>
#include <setupapi.h>
#include <winternl.h>
#include <hidusage.h>
#include <hidsdi.h>
#include <xinput.h>
#include <reactos/drivers/pawpad.h>

#include <wine/debug.h>

WINE_DEFAULT_DEBUG_CHANNEL(xinput);

#define XINPUT_GAMEPAD_GUIDE        0x0400  /* only XInputGetStateEx tells it */
#define XINPUT_CAPS_FFB_SUPPORTED   0x0001

#define SCAN_INTERVAL_MS            1000
#define REPEAT_DELAY_MS             400
#define REPEAT_INTERVAL_MS          100
#define MAX_REPORT                  1024

typedef struct
{
    XINPUT_CAPABILITIES Capabilities;
    WORD VendorId;
    WORD ProductId;
    WORD VersionNumber;
    WORD unk1;
    DWORD unk2;
} XINPUT_CAPABILITIES_EX;

typedef enum { KIND_PAWPAD, KIND_DUALSHOCK4, KIND_DUALSENSE } PAD_KIND;

typedef struct
{
    /* guarded by Lock */
    BOOL Connected;
    XINPUT_STATE State;
    XINPUT_VIBRATION Wanted;
    HIDD_ATTRIBUTES Attributes;
    DWORD KeysTold;             /* what XInputGetKeystroke has reported so far */
    DWORD KeyHeld;              /* the key that repeats */
    DWORD RepeatTime;

    /* only for the thread, or for the first call before there is one */
    HANDLE Device;
    PAD_KIND Kind;
    WCHAR Path[MAX_PATH];
    HIDP_CAPS Caps;
    OVERLAPPED ReadOverlapped;
    OVERLAPPED WriteOverlapped;
    BOOL Writing;
    XINPUT_VIBRATION Sent;
    BYTE ReadBuffer[MAX_REPORT];
    BYTE WriteBuffer[MAX_REPORT];
} SLOT;

static SLOT Slots[XUSER_MAX_COUNT];
static CRITICAL_SECTION Lock;
static HANDLE WakeEvent;
static BOOL Started;
static BOOL Enabled = TRUE;
static BOOL UsePlayStation = TRUE;

/* Understanding reports */

/* Direction pads count clockwise from up */
static WORD HatButtons(UINT Hat)
{
    static const WORD Buttons[8] =
    {
        XINPUT_GAMEPAD_DPAD_UP,
        XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_RIGHT,
        XINPUT_GAMEPAD_DPAD_RIGHT,
        XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_RIGHT,
        XINPUT_GAMEPAD_DPAD_DOWN,
        XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_LEFT,
        XINPUT_GAMEPAD_DPAD_LEFT,
        XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_LEFT
    };
    return Hat < 8 ? Buttons[Hat] : 0;
}

static WORD MapBits(DWORD Bits, const WORD *Map, UINT Count)
{
    WORD Buttons = 0;
    UINT i;

    for (i = 0; i < Count; i++)
        if (Bits & (1u << i))
            Buttons |= Map[i];
    return Buttons;
}

/* 0 to 255 becomes -32768 to 32767, with 128 in the middle as exactly 0 */
static SHORT WidenAxis(BYTE Value, BOOL UpsideDown)
{
    int Wide = (Value - 128) * (Value < 128 ? 256 : 258);

    if (UpsideDown)
        Wide = -Wide;
    return (SHORT)max(-32768, min(32767, Wide));
}

static BOOL ParsePawPad(const BYTE *Data, DWORD Length, XINPUT_GAMEPAD *Pad)
{
    static const WORD Map[10] =
    {
        XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
        XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER,
        XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START,
        XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB
    };
    PAWPAD_REPORT Report;

    if (Length < 1 + sizeof(Report))
        return FALSE;
    memcpy(&Report, Data + 1, sizeof(Report));

    Pad->wButtons = MapBits(Report.Buttons, Map, 10) |
                    HatButtons(((Report.Buttons >> PAWPAD_HAT_SHIFT) & 0xF) - 1);
    if (Report.Buttons & PAWPAD_BUTTON_GUIDE)
        Pad->wButtons |= XINPUT_GAMEPAD_GUIDE;
    Pad->bLeftTrigger = Report.LeftTrigger;
    Pad->bRightTrigger = Report.RightTrigger;
    Pad->sThumbLX = (SHORT)(Report.X ^ 0x8000);
    Pad->sThumbLY = (SHORT)(Report.Y ^ 0x7FFF);
    Pad->sThumbRX = (SHORT)(Report.Rx ^ 0x8000);
    Pad->sThumbRY = (SHORT)(Report.Ry ^ 0x7FFF);
    return TRUE;
}

/* Both PlayStation controllers, by cable */
static BOOL ParsePlayStation(PAD_KIND Kind, const BYTE *Data, DWORD Length, XINPUT_GAMEPAD *Pad)
{
    /* square, cross, circle, triangle are where X, A, B, Y sit on an Xbox controller */
    static const WORD Face[4] = { XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_Y };
    static const WORD Other[8] =
    {
        XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER, 0, 0,
        XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START,
        XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB
    };
    const BYTE *Buttons = Data + (Kind == KIND_DUALSHOCK4 ? 5 : 8);
    const BYTE *Triggers = Data + (Kind == KIND_DUALSHOCK4 ? 8 : 5);

    if (Length < 11 || Data[0] != 1)
        return FALSE;

    Pad->wButtons = HatButtons(Buttons[0] & 0xF) | MapBits(Buttons[0] >> 4, Face, 4) | MapBits(Buttons[1], Other, 8);
    if (Buttons[2] & 1)
        Pad->wButtons |= XINPUT_GAMEPAD_GUIDE;
    Pad->bLeftTrigger = Triggers[0];
    Pad->bRightTrigger = Triggers[1];
    Pad->sThumbLX = WidenAxis(Data[1], FALSE);
    Pad->sThumbLY = WidenAxis(Data[2], TRUE);
    Pad->sThumbRX = WidenAxis(Data[3], FALSE);
    Pad->sThumbRY = WidenAxis(Data[4], TRUE);
    return TRUE;
}

static void TakeReport(SLOT *Slot, DWORD Length)
{
    XINPUT_GAMEPAD Pad;
    BOOL Known;

    memset(&Pad, 0, sizeof(Pad));
    if (Slot->Kind == KIND_PAWPAD)
        Known = ParsePawPad(Slot->ReadBuffer, Length, &Pad);
    else
        Known = ParsePlayStation(Slot->Kind, Slot->ReadBuffer, Length, &Pad);
    if (!Known)
        return;

    EnterCriticalSection(&Lock);
    if (memcmp(&Slot->State.Gamepad, &Pad, sizeof(Pad)))
    {
        Slot->State.Gamepad = Pad;
        Slot->State.dwPacketNumber++;
    }
    LeaveCriticalSection(&Lock);
}

/* Devices */

static BOOL StartRead(SLOT *Slot)
{
    ResetEvent(Slot->ReadOverlapped.hEvent);
    return ReadFile(Slot->Device, Slot->ReadBuffer, Slot->Caps.InputReportByteLength, NULL, &Slot->ReadOverlapped) ||
           GetLastError() == ERROR_IO_PENDING;
}

static void CloseSlot(SLOT *Slot)
{
    DWORD Length;

    TRACE("Closing %s\n", debugstr_w(Slot->Path));

    EnterCriticalSection(&Lock);
    Slot->Connected = FALSE;
    memset(&Slot->State, 0, sizeof(Slot->State));
    memset(&Slot->Wanted, 0, sizeof(Slot->Wanted));
    LeaveCriticalSection(&Lock);

    CancelIo(Slot->Device);
    GetOverlappedResult(Slot->Device, &Slot->ReadOverlapped, &Length, TRUE);
    if (Slot->Writing)
        GetOverlappedResult(Slot->Device, &Slot->WriteOverlapped, &Length, TRUE);
    Slot->Writing = FALSE;
    CloseHandle(Slot->Device);
    Slot->Device = NULL;
}

/* Tells the controller the newest motor speeds, if they changed and it isn't still busy */
static void UpdateMotors(SLOT *Slot)
{
    XINPUT_VIBRATION Wanted = { 0, 0 };
    BYTE *Report = Slot->WriteBuffer;
    DWORD Length;
    BYTE Left, Right;

    if (Slot->Writing)
    {
        if (!GetOverlappedResult(Slot->Device, &Slot->WriteOverlapped, &Length, FALSE) &&
            GetLastError() == ERROR_IO_INCOMPLETE)
        {
            return;
        }
        Slot->Writing = FALSE;
    }

    EnterCriticalSection(&Lock);
    if (Enabled)
        Wanted = Slot->Wanted;
    LeaveCriticalSection(&Lock);

    if (!memcmp(&Wanted, &Slot->Sent, sizeof(Wanted)))
        return;
    Slot->Sent = Wanted;
    Left = HIBYTE(Wanted.wLeftMotorSpeed);
    Right = HIBYTE(Wanted.wRightMotorSpeed);

    memset(Report, 0, Slot->Caps.OutputReportByteLength);
    switch (Slot->Kind)
    {
        case KIND_PAWPAD:
            Report[1] = Left;
            Report[2] = Right;
            break;
        case KIND_DUALSHOCK4:
            Report[0] = 0x05;
            Report[1] = 0x01;   /* only the motors change, not the light */
            Report[4] = Right;
            Report[5] = Left;
            break;
        case KIND_DUALSENSE:
            Report[0] = 0x02;
            Report[1] = 0x03;   /* motors, in the way a DualShock 4 has them */
            Report[3] = Right;
            Report[4] = Left;
            break;
    }

    ResetEvent(Slot->WriteOverlapped.hEvent);
    if (WriteFile(Slot->Device, Report, Slot->Caps.OutputReportByteLength, NULL, &Slot->WriteOverlapped) ||
        GetLastError() == ERROR_IO_PENDING)
    {
        Slot->Writing = TRUE;
    }
    else
    {
        WARN("Could not set the motors: %lu\n", GetLastError());
    }
}

/* Says what a device is from its path, without opening it */
static BOOL KnowPath(const WCHAR *Path, PAD_KIND *Kind)
{
    WCHAR Lower[MAX_PATH];
    const WCHAR *Sony;
    UINT Product;

    lstrcpynW(Lower, Path, MAX_PATH);
    _wcslwr(Lower);

    if (wcsstr(Lower, L"&ig_"))
    {
        *Kind = KIND_PAWPAD;
        return TRUE;
    }

    Sony = wcsstr(Lower, L"vid_054c&pid_");
    if (!Sony || !UsePlayStation)
        return FALSE;
    Product = wcstoul(Sony + 13, NULL, 16);
    if (Product == 0x05C4 || Product == 0x09CC || Product == 0x0BA0)
        *Kind = KIND_DUALSHOCK4;
    else if (Product == 0x0CE6 || Product == 0x0DF2)
        *Kind = KIND_DUALSENSE;
    else
        return FALSE;
    return TRUE;
}

static BOOL CheckDevice(HANDLE Device, PAD_KIND Kind, HIDP_CAPS *Caps, HIDD_ATTRIBUTES *Attributes)
{
    PHIDP_PREPARSED_DATA Preparsed;
    HIDP_VALUE_CAPS Value;
    USHORT Count = 1;
    BOOL Good;

    Attributes->Size = sizeof(*Attributes);
    if (!HidD_GetAttributes(Device, Attributes) || !HidD_GetPreparsedData(Device, &Preparsed))
        return FALSE;

    Good = HidP_GetCaps(Preparsed, Caps) == HIDP_STATUS_SUCCESS &&
           Caps->UsagePage == HID_USAGE_PAGE_GENERIC &&
           (Caps->Usage == HID_USAGE_GENERIC_GAMEPAD || Caps->Usage == HID_USAGE_GENERIC_JOYSTICK) &&
           Caps->InputReportByteLength > 10 && Caps->InputReportByteLength <= MAX_REPORT &&
           Caps->OutputReportByteLength <= MAX_REPORT;
    if (Good && Kind == KIND_PAWPAD)
    {
        /* somebody else's driver may name its devices like ours */
        Good = Caps->InputReportByteLength == 1 + sizeof(PAWPAD_REPORT) &&
               HidP_GetSpecificValueCaps(HidP_Input, PAWPAD_USAGE_PAGE, 0, PAWPAD_USAGE_LEFT_TRIGGER,
                                         &Value, &Count, Preparsed) == HIDP_STATUS_SUCCESS && Count;
    }
    HidD_FreePreparsedData(Preparsed);
    return Good;
}

static void AddDevice(const WCHAR *Path, PAD_KIND Kind)
{
    BYTE Report[1 + MAX_REPORT];
    HIDD_ATTRIBUTES Attributes;
    SLOT *Slot = NULL;
    HIDP_CAPS Caps;
    HANDLE Device;
    UINT i;

    for (i = 0; i < XUSER_MAX_COUNT; i++)
    {
        if (Slots[i].Device && !_wcsicmp(Slots[i].Path, Path))
            return;
        if (!Slots[i].Device && !Slot)
            Slot = &Slots[i];
    }
    if (!Slot || wcslen(Path) >= MAX_PATH)
        return;

    Device = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (Device == INVALID_HANDLE_VALUE)
        return;
    if (!CheckDevice(Device, Kind, &Caps, &Attributes))
    {
        CloseHandle(Device);
        return;
    }

    /* what is held down right now, because some controllers only report changes */
    memset(Report, 0, sizeof(Report));
    Report[0] = Kind == KIND_PAWPAD ? 0 : 1;
    if (!HidD_GetInputReport(Device, Report, Caps.InputReportByteLength))
        memset(Report, 0, sizeof(Report));
    else if (Kind == KIND_PAWPAD)
    {
        /* the driver knows which quarter of the ring is lit */
        i = Report[1 + FIELD_OFFSET(PAWPAD_REPORT, Player)];
        if (i >= 1 && i <= XUSER_MAX_COUNT && !Slots[i - 1].Device)
            Slot = &Slots[i - 1];
    }

    TRACE("Player %u: %s\n", (UINT)(Slot - Slots) + 1, debugstr_w(Path));
    Slot->Device = Device;
    Slot->Kind = Kind;
    Slot->Caps = Caps;
    Slot->Writing = FALSE;
    memset(&Slot->Sent, 0, sizeof(Slot->Sent));
    wcscpy(Slot->Path, Path);

    EnterCriticalSection(&Lock);
    memset(&Slot->State, 0, sizeof(Slot->State));
    memset(&Slot->Wanted, 0, sizeof(Slot->Wanted));
    Slot->State.dwPacketNumber = 1;
    Slot->Attributes = Attributes;
    Slot->KeysTold = 0;
    Slot->KeyHeld = 0;
    Slot->Connected = TRUE;
    LeaveCriticalSection(&Lock);

    if (Report[0] == 1 || Kind == KIND_PAWPAD)
    {
        memcpy(Slot->ReadBuffer, Report, Caps.InputReportByteLength);
        /* all zero would mean sticks pushed into a corner */
        if (Kind != KIND_PAWPAD || Report[1] || Report[2] || Report[3] || Report[4])
            TakeReport(Slot, Caps.InputReportByteLength);
    }
}

static void ScanDevices(void)
{
    BYTE Buffer[FIELD_OFFSET(SP_DEVICE_INTERFACE_DETAIL_DATA_W, DevicePath) + MAX_PATH * sizeof(WCHAR)];
    PSP_DEVICE_INTERFACE_DETAIL_DATA_W Detail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)Buffer;
    SP_DEVICE_INTERFACE_DATA Interface;
    PAD_KIND Kind;
    HDEVINFO Set;
    GUID HidGuid;
    DWORD i;

    HidD_GetHidGuid(&HidGuid);
    Set = SetupDiGetClassDevsW(&HidGuid, NULL, NULL, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
    if (Set == INVALID_HANDLE_VALUE)
        return;

    Interface.cbSize = sizeof(Interface);
    for (i = 0; SetupDiEnumDeviceInterfaces(Set, NULL, &HidGuid, i, &Interface); i++)
    {
        Detail->cbSize = sizeof(*Detail);
        if (SetupDiGetDeviceInterfaceDetailW(Set, &Interface, Detail, sizeof(Buffer), NULL, NULL) &&
            KnowPath(Detail->DevicePath, &Kind))
        {
            AddDevice(Detail->DevicePath, Kind);
        }
    }
    SetupDiDestroyDeviceInfoList(Set);
}

static DWORD WINAPI ControllerThread(void *Unused)
{
    HANDLE Handles[1 + 2 * XUSER_MAX_COUNT];
    BOOL Reading[XUSER_MAX_COUNT] = { FALSE };
    DWORD LastScan = GetTickCount(), Elapsed, Length;
    UINT i, Count;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    for (;;)
    {
        Count = 0;
        Handles[Count++] = WakeEvent;
        for (i = 0; i < XUSER_MAX_COUNT; i++)
        {
            if (!Slots[i].Device)
                continue;

            if (!Reading[i])
            {
                Reading[i] = StartRead(&Slots[i]);
                if (!Reading[i])
                {
                    /* nothing under way, which is what CloseSlot has to see */
                    Slots[i].ReadOverlapped.Internal = 0;
                    SetEvent(Slots[i].ReadOverlapped.hEvent);
                    CloseSlot(&Slots[i]);
                    continue;
                }
            }
            UpdateMotors(&Slots[i]);
            Handles[Count++] = Slots[i].ReadOverlapped.hEvent;
            if (Slots[i].Writing)
                Handles[Count++] = Slots[i].WriteOverlapped.hEvent;
        }

        Elapsed = GetTickCount() - LastScan;
        if (Elapsed < SCAN_INTERVAL_MS)
            WaitForMultipleObjects(Count, Handles, FALSE, SCAN_INTERVAL_MS - Elapsed);

        for (i = 0; i < XUSER_MAX_COUNT; i++)
        {
            if (!Slots[i].Device)
                continue;
            if (GetOverlappedResult(Slots[i].Device, &Slots[i].ReadOverlapped, &Length, FALSE))
            {
                Reading[i] = FALSE;
                TakeReport(&Slots[i], Length);
            }
            else if (GetLastError() != ERROR_IO_INCOMPLETE)
            {
                /* unplugged */
                Reading[i] = FALSE;
                CloseSlot(&Slots[i]);
            }
        }

        if (GetTickCount() - LastScan >= SCAN_INTERVAL_MS)
        {
            ScanDevices();
            LastScan = GetTickCount();
        }
    }
    return 0;
}

static void ReadSettings(void)
{
    DWORD Value, Size = sizeof(Value);
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\PawOS\\Controllers", 0, KEY_READ, &Key))
        return;
    if (!RegQueryValueExW(Key, L"PlayStationAsXbox", NULL, NULL, (BYTE *)&Value, &Size) && !Value)
        UsePlayStation = FALSE;
    RegCloseKey(Key);
}

/* Every function begins here, with the slot number checked and the lock taken */
static void Enter(void)
{
    HMODULE Module;
    HANDLE Thread;
    UINT i;

    EnterCriticalSection(&Lock);
    if (Started)
        return;
    Started = TRUE;

    /* our thread never ends, so the DLL must stay */
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       (const WCHAR *)Enter, &Module);

    ReadSettings();
    WakeEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    for (i = 0; i < XUSER_MAX_COUNT; i++)
    {
        Slots[i].ReadOverlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        Slots[i].WriteOverlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    }

    /* games often look for controllers just once, at the start: have the answer ready */
    ScanDevices();
    Thread = CreateThread(NULL, 0, ControllerThread, NULL, 0, NULL);
    if (Thread)
        CloseHandle(Thread);
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, void *Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(Instance);
        InitializeCriticalSection(&Lock);
    }
    return TRUE;
}

/* What games call */

void WINAPI XInputEnable(BOOL Enable)
{
    Enter();
    Enabled = Enable;
    LeaveCriticalSection(&Lock);
    SetEvent(WakeEvent);
}

DWORD WINAPI XInputSetState(DWORD Index, XINPUT_VIBRATION *Vibration)
{
    BOOL Connected, Changed = FALSE;

    if (Index >= XUSER_MAX_COUNT || !Vibration)
        return ERROR_BAD_ARGUMENTS;

    Enter();
    Connected = Slots[Index].Connected;
    if (Connected)
    {
        Changed = memcmp(&Slots[Index].Wanted, Vibration, sizeof(*Vibration)) != 0;
        Slots[Index].Wanted = *Vibration;
    }
    LeaveCriticalSection(&Lock);

    if (Changed)
        SetEvent(WakeEvent);
    return Connected ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}

/* The buttons as they are, with the one in the middle. State is what games know as XINPUT_STATE. */
static DWORD GetState(DWORD Index, XINPUT_STATE *State)
{
    BOOL Connected;

    if (Index >= XUSER_MAX_COUNT || !State)
        return ERROR_BAD_ARGUMENTS;

    Enter();
    Connected = Slots[Index].Connected;
    if (Connected)
    {
        *State = Slots[Index].State;
        if (!Enabled)
            memset(&State->Gamepad, 0, sizeof(State->Gamepad));
    }
    LeaveCriticalSection(&Lock);
    return Connected ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI XInputGetState(DWORD Index, XINPUT_STATE *State)
{
    DWORD Ret = GetState(Index, State);

    if (Ret == ERROR_SUCCESS)
        State->Gamepad.wButtons &= ~XINPUT_GAMEPAD_GUIDE;
    return Ret;
}

/* The structure has a reserved field at the end that not every caller knows: leave it alone */
DWORD WINAPI XInputGetStateEx(DWORD Index, XINPUT_STATE_EX *State)
{
    return GetState(Index, (XINPUT_STATE *)State);
}

DWORD WINAPI XInputGetCapabilitiesEx(DWORD Unknown, DWORD Index, DWORD Flags, XINPUT_CAPABILITIES_EX *Capabilities)
{
    XINPUT_CAPABILITIES *Caps;
    BOOL Connected;

    if (Index >= XUSER_MAX_COUNT || !Capabilities || (Flags & ~XINPUT_FLAG_GAMEPAD))
        return ERROR_BAD_ARGUMENTS;

    memset(Capabilities, 0, sizeof(*Capabilities));
    Enter();
    Connected = Slots[Index].Connected;
    if (Connected)
    {
        Capabilities->VendorId = Slots[Index].Attributes.VendorID;
        Capabilities->ProductId = Slots[Index].Attributes.ProductID;
        Capabilities->VersionNumber = Slots[Index].Attributes.VersionNumber;
    }
    LeaveCriticalSection(&Lock);
    if (!Connected)
        return ERROR_DEVICE_NOT_CONNECTED;

    Caps = &Capabilities->Capabilities;
    Caps->Type = XINPUT_DEVTYPE_GAMEPAD;
    Caps->SubType = XINPUT_DEVSUBTYPE_GAMEPAD;
    Caps->Flags = XINPUT_CAPS_FFB_SUPPORTED;
    Caps->Gamepad.wButtons = 0xF3FF;    /* all there are */
    Caps->Gamepad.bLeftTrigger = Caps->Gamepad.bRightTrigger = 0xFF;
    Caps->Gamepad.sThumbLX = Caps->Gamepad.sThumbLY = (SHORT)0xFFFF;
    Caps->Gamepad.sThumbRX = Caps->Gamepad.sThumbRY = (SHORT)0xFFFF;
    Caps->Vibration.wLeftMotorSpeed = Caps->Vibration.wRightMotorSpeed = 0xFFFF;
    return ERROR_SUCCESS;
}

DWORD WINAPI XInputGetCapabilities(DWORD Index, DWORD Flags, XINPUT_CAPABILITIES *Capabilities)
{
    XINPUT_CAPABILITIES_EX Extended;
    DWORD Ret;

    if (!Capabilities)
        return ERROR_BAD_ARGUMENTS;
    Ret = XInputGetCapabilitiesEx(1, Index, Flags, &Extended);
    if (Ret == ERROR_SUCCESS)
        *Capabilities = Extended.Capabilities;
    return Ret;
}

DWORD WINAPI XInputGetBatteryInformation(DWORD Index, BYTE Type, XINPUT_BATTERY_INFORMATION *Battery)
{
    BOOL Connected;

    if (Index >= XUSER_MAX_COUNT || Type > BATTERY_DEVTYPE_HEADSET || !Battery)
        return ERROR_BAD_ARGUMENTS;

    Enter();
    Connected = Slots[Index].Connected;
    LeaveCriticalSection(&Lock);

    /* all of them hang on a cable so far, and we don't look for headsets */
    Battery->BatteryType = Connected && Type == BATTERY_DEVTYPE_GAMEPAD ? BATTERY_TYPE_WIRED : BATTERY_TYPE_DISCONNECTED;
    Battery->BatteryLevel = Battery->BatteryType == BATTERY_TYPE_WIRED ? BATTERY_LEVEL_FULL : BATTERY_LEVEL_EMPTY;
    return Connected ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}

/* The controller's own headset plug isn't supported */
DWORD WINAPI XInputGetDSoundAudioDeviceGuids(DWORD Index, GUID *Render, GUID *Capture)
{
    BOOL Connected;

    if (Index >= XUSER_MAX_COUNT || !Render || !Capture)
        return ERROR_BAD_ARGUMENTS;

    Enter();
    Connected = Slots[Index].Connected;
    LeaveCriticalSection(&Lock);
    memset(Render, 0, sizeof(*Render));
    memset(Capture, 0, sizeof(*Capture));
    return Connected ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI XInputGetAudioDeviceIds(DWORD Index, WCHAR *Render, UINT *RenderCount, WCHAR *Capture, UINT *CaptureCount)
{
    BOOL Connected;

    if (Index >= XUSER_MAX_COUNT)
        return ERROR_BAD_ARGUMENTS;

    Enter();
    Connected = Slots[Index].Connected;
    LeaveCriticalSection(&Lock);
    if (Render && RenderCount && *RenderCount)
        *Render = 0;
    if (Capture && CaptureCount && *CaptureCount)
        *Capture = 0;
    if (RenderCount)
        *RenderCount = 0;
    if (CaptureCount)
        *CaptureCount = 0;
    return Connected ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}

/* Everything that can be a keystroke, one bit each */
static const WORD Keys[32] =
{
    VK_PAD_A, VK_PAD_B, VK_PAD_X, VK_PAD_Y,
    VK_PAD_RSHOULDER, VK_PAD_LSHOULDER, VK_PAD_LTRIGGER, VK_PAD_RTRIGGER,
    VK_PAD_DPAD_UP, VK_PAD_DPAD_DOWN, VK_PAD_DPAD_LEFT, VK_PAD_DPAD_RIGHT,
    VK_PAD_START, VK_PAD_BACK, VK_PAD_LTHUMB_PRESS, VK_PAD_RTHUMB_PRESS,
    VK_PAD_LTHUMB_UP, VK_PAD_LTHUMB_DOWN, VK_PAD_LTHUMB_RIGHT, VK_PAD_LTHUMB_LEFT,
    VK_PAD_LTHUMB_UPLEFT, VK_PAD_LTHUMB_UPRIGHT, VK_PAD_LTHUMB_DOWNRIGHT, VK_PAD_LTHUMB_DOWNLEFT,
    VK_PAD_RTHUMB_UP, VK_PAD_RTHUMB_DOWN, VK_PAD_RTHUMB_RIGHT, VK_PAD_RTHUMB_LEFT,
    VK_PAD_RTHUMB_UPLEFT, VK_PAD_RTHUMB_UPRIGHT, VK_PAD_RTHUMB_DOWNRIGHT, VK_PAD_RTHUMB_DOWNLEFT
};

/* A stick is one key at a time: position in the list of eight above, or no bit at all */
static DWORD StickKey(SHORT X, SHORT Y, int DeadZone)
{
    static const signed char Direction[3][3] =
    {
        /* left, middle, right */
        { 7, 1, 6 },    /* down */
        { 3, -1, 2 },
        { 4, 0, 5 }     /* up */
    };
    int Column = X > DeadZone ? 2 : X < -DeadZone ? 0 : 1;
    int Row = Y > DeadZone ? 2 : Y < -DeadZone ? 0 : 1;

    return Direction[Row][Column] < 0 ? 0 : 1u << Direction[Row][Column];
}

static DWORD PressedKeys(const XINPUT_GAMEPAD *Pad)
{
    static const WORD Buttons[16] =
    {
        XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
        XINPUT_GAMEPAD_RIGHT_SHOULDER, XINPUT_GAMEPAD_LEFT_SHOULDER, 0, 0,
        XINPUT_GAMEPAD_DPAD_UP, XINPUT_GAMEPAD_DPAD_DOWN, XINPUT_GAMEPAD_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_RIGHT,
        XINPUT_GAMEPAD_START, XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB
    };
    DWORD Pressed = 0;
    UINT i;

    for (i = 0; i < 16; i++)
        if (Pad->wButtons & Buttons[i])
            Pressed |= 1u << i;
    if (Pad->bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD)
        Pressed |= 1u << 6;
    if (Pad->bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD)
        Pressed |= 1u << 7;
    Pressed |= StickKey(Pad->sThumbLX, Pad->sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) << 16;
    Pressed |= StickKey(Pad->sThumbRX, Pad->sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE) << 24;
    return Pressed;
}

/* Lock held */
static BOOL NextKeystroke(UINT Index, XINPUT_KEYSTROKE *Keystroke)
{
    SLOT *Slot = &Slots[Index];
    DWORD Pressed, Up, Down, Now = GetTickCount();
    WORD Flags;
    UINT i;

    if (!Slot->Connected)
        return FALSE;

    Pressed = Enabled ? PressedKeys(&Slot->State.Gamepad) : 0;
    Up = Slot->KeysTold & ~Pressed;
    Down = Pressed & ~Slot->KeysTold;

    if (Up)
    {
        /* let go first, so a stick is never in two directions */
        Up &= 0 - Up;
        Slot->KeysTold &= ~Up;
        if (Slot->KeyHeld == Up)
            Slot->KeyHeld = 0;
        Down = Up;
        Flags = XINPUT_KEYSTROKE_KEYUP;
    }
    else if (Down)
    {
        Down &= 0 - Down;
        Slot->KeysTold |= Down;
        Slot->KeyHeld = Down;
        Slot->RepeatTime = Now + REPEAT_DELAY_MS;
        Flags = XINPUT_KEYSTROKE_KEYDOWN;
    }
    else if (Slot->KeyHeld && (LONG)(Now - Slot->RepeatTime) >= 0)
    {
        Down = Slot->KeyHeld;
        Slot->RepeatTime = Now + REPEAT_INTERVAL_MS;
        Flags = XINPUT_KEYSTROKE_KEYDOWN | XINPUT_KEYSTROKE_REPEAT;
    }
    else
    {
        return FALSE;
    }

    for (i = 0; !(Down & (1u << i)); i++)
        ;
    memset(Keystroke, 0, sizeof(*Keystroke));
    Keystroke->VirtualKey = Keys[i];
    Keystroke->Flags = Flags;
    Keystroke->UserIndex = (BYTE)Index;
    return TRUE;
}

DWORD WINAPI XInputGetKeystroke(DWORD Index, DWORD Reserved, PXINPUT_KEYSTROKE Keystroke)
{
    DWORD Ret = ERROR_DEVICE_NOT_CONNECTED;
    UINT i;

    if ((Index >= XUSER_MAX_COUNT && Index != XUSER_INDEX_ANY) || !Keystroke)
        return ERROR_BAD_ARGUMENTS;

    Enter();
    for (i = 0; i < XUSER_MAX_COUNT && Ret != ERROR_SUCCESS; i++)
    {
        if (Index != XUSER_INDEX_ANY && Index != i)
            continue;
        if (NextKeystroke(i, Keystroke))
            Ret = ERROR_SUCCESS;
        else if (Slots[i].Connected)
            Ret = ERROR_EMPTY;
    }
    LeaveCriticalSection(&Lock);
    return Ret;
}
