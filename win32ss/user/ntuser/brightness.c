/*
 * PROJECT:         PawOS Win32k subsystem
 * LICENSE:         GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:         The special keys of laptops, and the brightness of the built-in screen
 * COPYRIGHT:       Copyright 2027 Rune Paw
 *
 * Drivers and keyboards only note down a key here. The power thread of CSRSS does what it stands for, without
 * USER's lock, because some firmware takes a tenth of a second to change the brightness.
 * The doors to the brightness and the numbers of the keys are in pawlaptop.h.
 */

/* INCLUDES ******************************************************************/

#include <win32k.h>
#include <drivers/pawlaptop.h>
DBG_DEFAULT_CHANNEL(UserPowerManager);

/* GLOBALS *******************************************************************/

#define BRIGHTNESS_STEP     10
#define MAX_LEVELS          256
#define MAX_KEYS            16

static ULONG gaulKeys[MAX_KEYS];
static ULONG gcKeys;
/* The graphics card knows better than the firmware */
static const PCWSTR Doors[] = { PAW_BACKLIGHT_CARD, PAW_BACKLIGHT_FIRMWARE };

/* What to bring back after the sleep */
static BOOL gbWasDimmed;
static UCHAR gucBeforeSleep;
static ULONG gulDimmedDoor;

/* PRIVATE FUNCTIONS *********************************************************/

static
NTSTATUS
IntAskDoor(
    _In_ PDEVICE_OBJECT Device,
    _In_ ULONG Code,
    _In_opt_ PVOID Input,
    _In_ ULONG InputLength,
    _Out_opt_ PVOID Output,
    _In_ ULONG OutputLength,
    _Out_ PULONG_PTR Information)
{
    IO_STATUS_BLOCK IoStatus;
    KEVENT Event;
    PIRP Irp;
    NTSTATUS Status;

    *Information = 0;
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(Code, Device, Input, InputLength, Output, OutputLength,
                                        FALSE, &Event, &IoStatus);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = IoCallDriver(Device, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }
    if (NT_SUCCESS(Status))
        *Information = IoStatus.Information;
    return Status;
}

/* Opens one door, if there is a screen behind it. The levels come from dark to bright. */
static
PFILE_OBJECT
IntOpenDoor(
    _In_ PCWSTR Name,
    _Out_ PDEVICE_OBJECT *Device,
    _Out_writes_(MAX_LEVELS) PUCHAR Levels,
    _Out_ PULONG Count)
{
    UNICODE_STRING DeviceName;
    PFILE_OBJECT FileObject;
    ULONG_PTR Length;

    RtlInitUnicodeString(&DeviceName, Name);
    if (!NT_SUCCESS(IoGetDeviceObjectPointer(&DeviceName, FILE_READ_ATTRIBUTES, &FileObject, Device)))
        return NULL;

    if (NT_SUCCESS(IntAskDoor(*Device, IOCTL_VIDEO_QUERY_SUPPORTED_BRIGHTNESS, NULL, 0,
                              Levels, MAX_LEVELS, &Length)) &&
        (Length >= 2) && (Length <= MAX_LEVELS))
    {
        *Count = (ULONG)Length;
        return FileObject;
    }

    ObDereferenceObject(FileObject);
    return NULL;
}

static
BOOL
IntGetBrightness(
    _In_ PDEVICE_OBJECT Device,
    _Out_ PUCHAR Level)
{
    DISPLAY_BRIGHTNESS Brightness;
    ULONG_PTR Length;

    if (!NT_SUCCESS(IntAskDoor(Device, IOCTL_VIDEO_QUERY_DISPLAY_BRIGHTNESS, NULL, 0,
                               &Brightness, sizeof(Brightness), &Length)) ||
        (Length < sizeof(Brightness)))
    {
        return FALSE;
    }
    *Level = (Brightness.ucDisplayPolicy == DISPLAYPOLICY_DC) ? Brightness.ucDCBrightness
                                                              : Brightness.ucACBrightness;
    return TRUE;
}

static
BOOL
IntSetBrightness(
    _In_ PDEVICE_OBJECT Device,
    _In_ UCHAR Level)
{
    DISPLAY_BRIGHTNESS Brightness;
    ULONG_PTR Length;

    Brightness.ucDisplayPolicy = DISPLAYPOLICY_BOTH;
    Brightness.ucACBrightness = Level;
    Brightness.ucDCBrightness = Level;
    return NT_SUCCESS(IntAskDoor(Device, IOCTL_VIDEO_SET_DISPLAY_BRIGHTNESS, &Brightness, sizeof(Brightness),
                                 NULL, 0, &Length));
}

/* The next level at least a step away, or the last one there is */
static
UCHAR
IntNextLevel(
    _In_reads_(Count) const UCHAR *Levels,
    _In_ ULONG Count,
    _In_ UCHAR Now,
    _In_ BOOL Brighter)
{
    ULONG i, First = 0;

    if (Brighter)
    {
        for (i = 0; i < Count; i++)
        {
            if (Levels[i] >= Now + BRIGHTNESS_STEP)
                return Levels[i];
        }
        return Levels[Count - 1];
    }

    /* Zero can mean off, and then nobody finds the way back */
    if ((Levels[0] == 0) && (Count > 2))
        First = 1;
    for (i = Count; i-- > First; )
    {
        if (Levels[i] + BRIGHTNESS_STEP <= Now)
            return Levels[i];
    }
    return Levels[First];
}

/* This thread has no desktop, so neither HWND_BROADCAST nor IntAddAtom knows where to go from here */
static
VOID
IntTellNewBrightness(
    _In_ UCHAR Level)
{
    PDESKTOP Desktop = IntGetActiveDesktop();
    RTL_ATOM Message;
    HWND *List, *Child;

    if (!Desktop || !Desktop->pDeskInfo->spwnd ||
        !NT_SUCCESS(RtlAddAtomToAtomTable(gAtomTable, PAW_BRIGHTNESS_MESSAGE, &Message)))
    {
        return;
    }

    List = IntWinListChildren(Desktop->pDeskInfo->spwnd);
    if (!List)
        return;
    for (Child = List; *Child; Child++)
        UserPostMessage(*Child, Message, Level, 0);
    ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
}

static
VOID
IntStepBrightness(
    _In_ BOOL Brighter)
{
    UCHAR Levels[MAX_LEVELS];
    PDEVICE_OBJECT Device;
    PFILE_OBJECT FileObject;
    UCHAR Now, New;
    ULONG i, Count;
    BOOL Done;

    for (i = 0; i < RTL_NUMBER_OF(Doors); i++)
    {
        FileObject = IntOpenDoor(Doors[i], &Device, Levels, &Count);
        if (!FileObject)
            continue;

        Done = IntGetBrightness(Device, &Now);
        if (Done)
        {
            New = IntNextLevel(Levels, Count, Now, Brighter);
            Done = (New == Now) || IntSetBrightness(Device, New);
        }
        ObDereferenceObject(FileObject);

        if (Done)
        {
            /* The taskbar shows it, also at the end of the scale, so that the key isn't silent */
            UserEnterExclusive();
            IntTellNewBrightness(New);
            UserLeave();
            return;
        }
    }
    TRACE("No screen whose brightness could be changed\n");
}

static
VOID
IntPressKey(
    _In_ WORD Key)
{
    KEYBDINPUT Input = { 0 };

    UserEnterExclusive();
    Input.wVk = Key;
    Input.dwFlags = KEYEVENTF_EXTENDEDKEY;
    UserSendKeyboardInput(&Input, FALSE);
    Input.dwFlags |= KEYEVENTF_KEYUP;
    UserSendKeyboardInput(&Input, FALSE);
    UserLeave();
}

static
VOID
IntDoSpecialKey(
    _In_ ULONG Key)
{
    BOOL Asleep;

    /* While the PC sleeps every key only wakes it */
    UserEnterExclusive();
    Asleep = UserInputWakesPc(TRUE);
    if (!Asleep && (Key == PAWKEY_SLEEP) && hwndSAS)
        UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_POWER, LN_POWER_SLEEP_BUTTON);
    UserLeave();
    if (Asleep)
        return;

    if (Key == PAWKEY_BRIGHTER)
        IntStepBrightness(TRUE);
    else if (Key == PAWKEY_DARKER)
        IntStepBrightness(FALSE);
    else if ((Key != 0) && (Key < 0x100))
        IntPressKey((WORD)Key);
    else if (Key != PAWKEY_SLEEP)
        ERR("Special key 0x%x has no work to do yet\n", Key);
}

static
VOID
NTAPI
IntSpecialKeyCallback(
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Key,
    _In_opt_ PVOID Unused)
{
    UserSpecialKey(PtrToUlong(Key));
}

/* PUBLIC FUNCTIONS **********************************************************/

/* Notes a key down for the power thread. Can be called with and without USER's lock. */
VOID
UserSpecialKey(
    _In_ ULONG Key)
{
    IntAcquirePowerCalloutLock();
    if (gcKeys < MAX_KEYS)
        gaulKeys[gcKeys++] = Key;
    IntReleasePowerCalloutLock();
    KeSetEvent(gpPowerRequestCalloutEvent, EVENT_INCREMENT, FALSE);
}

/* On the power thread, without USER's lock */
VOID
IntDoSpecialKeys(VOID)
{
    ULONG Keys[MAX_KEYS], Count, i;

    IntAcquirePowerCalloutLock();
    Count = gcKeys;
    RtlCopyMemory(Keys, gaulKeys, Count * sizeof(Keys[0]));
    gcKeys = 0;
    IntReleasePowerCalloutLock();

    for (i = 0; i < Count; i++)
        IntDoSpecialKey(Keys[i]);
}

/* For the sleep: the light goes as low as it can, and comes back afterwards. On the power thread. */
VOID
IntDimForSleep(
    _In_ BOOL Dim)
{
    UCHAR Levels[MAX_LEVELS];
    PDEVICE_OBJECT Device;
    PFILE_OBJECT FileObject;
    ULONG i, Count;

    if (!Dim && !gbWasDimmed)
        return;

    for (i = 0; i < RTL_NUMBER_OF(Doors); i++)
    {
        /* Back through the door it went through, even if another one has opened since */
        if (!Dim && (gulDimmedDoor != i))
            continue;
        FileObject = IntOpenDoor(Doors[i], &Device, Levels, &Count);
        if (!FileObject)
            continue;

        if (Dim)
        {
            if (IntGetBrightness(Device, &gucBeforeSleep) && IntSetBrightness(Device, Levels[0]))
            {
                gbWasDimmed = TRUE;
                gulDimmedDoor = i;
            }
        }
        else if (!IntSetBrightness(Device, gucBeforeSleep))
        {
            ERR("The brightness before the sleep didn't come back\n");
        }
        ObDereferenceObject(FileObject);
        if (!Dim || gbWasDimmed)
            break;
    }
    if (!Dim)
        gbWasDimmed = FALSE;
}

VOID
IntInitSpecialKeys(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(PAW_KEY_CALLBACK);
    OBJECT_ATTRIBUTES ObjectAttributes;
    PCALLBACK_OBJECT Callback;

    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT | OBJ_KERNEL_HANDLE,
                               NULL, NULL);
    if (!NT_SUCCESS(ExCreateCallback(&Callback, &ObjectAttributes, TRUE, TRUE)) ||
        !ExRegisterCallback(Callback, IntSpecialKeyCallback, NULL))
    {
        ERR("The special keys of drivers won't arrive\n");
    }
}

/* EOF */
