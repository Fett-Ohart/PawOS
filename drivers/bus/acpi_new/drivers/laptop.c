/*
 * PROJECT:     PawOS ACPI
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Screen brightness through the firmware, and the special keys it reports
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * Brightness: a screen in the firmware's tree has _BCL (which levels), _BCM (set) and _BQC (ask), all in the ACPI
 * specification, appendix B. Programs and win32k come through the door \Device\PawBacklight1, see pawlaptop.h.
 *
 * Keys come in two ways. The specified one is Notify(screen, 0x86 or 0x87). The makers' way is a PNP0C14 device:
 * its _WDG lists blocks with a GUID each, an event block has the number of its Notify, and _WED says what happened.
 *
 * Firmware is only asked from worker threads at PASSIVE_LEVEL. Whatever is not known is written to the log.
 */

#include <uacpint.h>
#include <uacpi/utilities.h>
#include <stdlib.h>
#include <ntddvdeo.h>
#include <drivers/pawlaptop.h>

#define NDEBUG
#include <debug.h>

/* The specification's numbers for a screen's Notify */
#define SCREEN_NOTIFY_CYCLE     0x85
#define SCREEN_NOTIFY_BRIGHTER  0x86
#define SCREEN_NOTIFY_DARKER    0x87
#define SCREEN_NOTIFY_ZERO      0x88
#define SCREEN_NOTIFY_OFF       0x89

/* _DOS: we switch screens ourselves, and the firmware leaves the brightness alone when a key is pressed */
#define DOS_NO_BRIGHTNESS       0x04

#define MAX_LEVELS              101

/* One entry of _WDG */
#include <pshpack1.h>
typedef struct _WMI_BLOCK
{
    GUID Guid;
    union
    {
        CHAR ObjectId[2];
        UCHAR NotifyId;
    };
    UCHAR Instances;
    UCHAR Flags;
} WMI_BLOCK, *PWMI_BLOCK;

/* What HP's firmware is asked with */
typedef struct _HP_QUESTION
{
    ULONG Signature;
    ULONG Command;
    ULONG Kind;
    ULONG Size;
    ULONG Data;
} HP_QUESTION;
#include <poppack.h>

C_ASSERT(sizeof(WMI_BLOCK) == 20);

#define WMI_BLOCK_EXPENSIVE     0x01
#define WMI_BLOCK_METHOD        0x02
#define WMI_BLOCK_EVENT         0x08

static const GUID AsusEvent  = { 0x0B3CBB35, 0xE3C2, 0x45ED, { 0x91, 0xC2, 0x4C, 0x5A, 0x6D, 0x19, 0x5D, 0x1C } };
static const GUID AsusMethod = { 0x97845ED0, 0x4E6D, 0x11DE, { 0x8A, 0x39, 0x08, 0x00, 0x20, 0x0C, 0x9A, 0x66 } };
static const GUID HpEvent    = { 0x95F24279, 0x4D7B, 0x4334, { 0x93, 0x87, 0xAC, 0xCD, 0xC6, 0x7E, 0xF6, 0x1C } };
static const GUID HpMethod   = { 0x5FB7F034, 0x2C63, 0x45E9, { 0xBE, 0x91, 0x3D, 0x44, 0xE2, 0xC7, 0x07, 0xE4 } };

#define ASUS_METHOD_INIT        0x54494E49  /* INIT */
#define HP_SIGNATURE            0x55434553  /* SECU */
#define HP_READ                 1
#define HP_KIND_HOTKEY          0x0C
#define HP_EVENT_KEY            4

typedef struct _KEY_NAME
{
    USHORT Code;
    USHORT Key;
} KEY_NAME;

/* Virtual keys, which a driver has no header for */
#define VK_VOLUME_MUTE_         0xAD
#define VK_VOLUME_DOWN_         0xAE
#define VK_VOLUME_UP_           0xAF
#define VK_MEDIA_NEXT_          0xB0
#define VK_MEDIA_PREV_          0xB1
#define VK_MEDIA_STOP_          0xB2
#define VK_MEDIA_PLAY_          0xB3
#define VK_LAUNCH_MAIL_         0xB4
#define VK_LAUNCH_MEDIA_        0xB5
#define VK_LAUNCH_APP2_         0xB7
#define VK_BROWSER_HOME_        0xAC

static const KEY_NAME AsusKeys[] =
{
    { 0x30, VK_VOLUME_UP_ }, { 0x31, VK_VOLUME_DOWN_ }, { 0x32, VK_VOLUME_MUTE_ },
    { 0x33, PAWKEY_SCREEN_OFF }, { 0x34, PAWKEY_SCREEN_OFF }, { 0x35, PAWKEY_SCREEN_OFF },
    { 0x40, VK_MEDIA_PREV_ }, { 0x41, VK_MEDIA_NEXT_ }, { 0x43, VK_MEDIA_STOP_ }, { 0x45, VK_MEDIA_PLAY_ },
    { 0x4C, VK_LAUNCH_MEDIA_ }, { 0x50, VK_LAUNCH_MAIL_ }, { 0x51, VK_BROWSER_HOME_ }, { 0x55, VK_LAUNCH_APP2_ },
    { 0x5D, PAWKEY_WIRELESS }, { 0x5E, PAWKEY_WIRELESS }, { 0x5F, PAWKEY_WIRELESS }, { 0x88, PAWKEY_WIRELESS },
    { 0x6B, PAWKEY_TOUCHPAD }, { 0xB5, VK_LAUNCH_APP2_ },
    { 0xC4, PAWKEY_KEYS_BRIGHTER }, { 0xC5, PAWKEY_KEYS_DARKER },
};

static const KEY_NAME HpKeys[] =
{
    { 0x02, PAWKEY_BRIGHTER }, { 0x03, PAWKEY_DARKER },
    { 0x20E8, VK_LAUNCH_MEDIA_ }, { 0x2142, VK_LAUNCH_MEDIA_ },
    { 0x21A4, PAWKEY_TOUCHPAD }, { 0x21A5, PAWKEY_TOUCHPAD }, { 0x21A9, PAWKEY_TOUCHPAD },
};

/* The door's device extension. It starts like those of the other devices, so that the dispatcher knows it. */
typedef struct _LAPTOP_EXTENSION
{
    UACPINT_SHARED Shared;
    uacpi_namespace_node *Screen;
    BOOLEAN Asked;
    UCHAR Count;
    UCHAR Last;
    UCHAR Levels[MAX_LEVELS];
} LAPTOP_EXTENSION, *PLAPTOP_EXTENSION;

/* A maker's device. There are a handful at most. */
typedef struct _WMI_DEVICE
{
    struct _WMI_DEVICE *Next;
    uacpi_namespace_node *Node;
    ULONG Count;
    WMI_BLOCK Blocks[ANYSIZE_ARRAY];
} WMI_DEVICE, *PWMI_DEVICE;

typedef struct _LAPTOP_NEWS
{
    WORK_QUEUE_ITEM Item;
    uacpi_namespace_node *Node;
    ULONG Value;
} LAPTOP_NEWS, *PLAPTOP_NEWS;

static PLAPTOP_EXTENSION Laptop;
static PWMI_DEVICE WmiDevices;
static PCALLBACK_OBJECT KeyCallback;
static FAST_MUTEX BrightnessLock;

/* BRIGHTNESS ****************************************************************/

static
uacpi_status
CallWithInteger(
    _In_ uacpi_namespace_node *Node,
    _In_ PCSTR Method,
    _In_ ULONG Value)
{
    uacpi_object *Argument;
    uacpi_object_array Arguments = { &Argument, 1 };
    uacpi_status Status;

    Argument = uacpi_object_create_integer(Value);
    if (!Argument)
        return UACPI_STATUS_OUT_OF_MEMORY;
    Status = uacpi_execute(Node, Method, &Arguments);
    uacpi_object_unref(Argument);
    return Status;
}

/* Called with BrightnessLock. The levels come sorted, each one once. */
static
VOID
AskForLevels(
    _Inout_ PLAPTOP_EXTENSION Extension)
{
    uacpi_object *Answer;
    uacpi_object_array List;
    uacpi_u64 Value;
    BOOLEAN Has[MAX_LEVELS] = { FALSE };
    ULONG i;

    if (Extension->Asked)
        return;
    Extension->Asked = TRUE;

    if (uacpi_unlikely_error(uacpi_eval_simple_package(Extension->Screen, "_BCL", &Answer)))
        return;

    /* The first two are the firmware's own wishes for the charger and the battery */
    if (!uacpi_unlikely_error(uacpi_object_get_package(Answer, &List)))
    {
        for (i = 2; i < List.count; i++)
        {
            if (!uacpi_unlikely_error(uacpi_object_get_integer(List.objects[i], &Value)) && (Value < MAX_LEVELS))
                Has[Value] = TRUE;
        }
    }
    uacpi_object_unref(Answer);

    for (i = 0; i < MAX_LEVELS; i++)
    {
        if (Has[i])
            Extension->Levels[Extension->Count++] = (UCHAR)i;
    }
    if (Extension->Count)
        Extension->Last = Extension->Levels[Extension->Count - 1];

    DPRINT1("Laptop: the firmware knows %u levels of brightness\n", Extension->Count);
}

static
UCHAR
NearestLevel(
    _In_ PLAPTOP_EXTENSION Extension,
    _In_ ULONG Wanted)
{
    ULONG i, Best = 0;

    for (i = 1; i < Extension->Count; i++)
    {
        if (abs((int)Extension->Levels[i] - (int)Wanted) < abs((int)Extension->Levels[Best] - (int)Wanted))
            Best = i;
    }
    return Extension->Levels[Best];
}

static
NTSTATUS
BrightnessControl(
    _Inout_ PLAPTOP_EXTENSION Extension,
    _In_ ULONG Code,
    _Inout_ PVOID Buffer,
    _In_ ULONG InputLength,
    _In_ ULONG OutputLength,
    _Out_ PULONG_PTR Information)
{
    PDISPLAY_BRIGHTNESS Brightness = Buffer;
    uacpi_u64 Value;
    ULONG i;

    AskForLevels(Extension);
    if (Extension->Count < 2)
        return STATUS_NOT_SUPPORTED;

    switch (Code)
    {
        case IOCTL_VIDEO_QUERY_SUPPORTED_BRIGHTNESS:
            if (OutputLength < Extension->Count)
                return STATUS_BUFFER_TOO_SMALL;
            RtlCopyMemory(Buffer, Extension->Levels, Extension->Count);
            *Information = Extension->Count;
            return STATUS_SUCCESS;

        case IOCTL_VIDEO_QUERY_DISPLAY_BRIGHTNESS:
            if (OutputLength < sizeof(*Brightness))
                return STATUS_BUFFER_TOO_SMALL;

            /* Some firmware answers with nonsense. Then it's what was set last. */
            if (!uacpi_unlikely_error(uacpi_eval_simple_integer(Extension->Screen, "_BQC", &Value)))
            {
                for (i = 0; i < Extension->Count; i++)
                {
                    if (Extension->Levels[i] == Value)
                        Extension->Last = (UCHAR)Value;
                }
            }
            Brightness->ucDisplayPolicy = DISPLAYPOLICY_BOTH;
            Brightness->ucACBrightness = Extension->Last;
            Brightness->ucDCBrightness = Extension->Last;
            *Information = sizeof(*Brightness);
            return STATUS_SUCCESS;

        case IOCTL_VIDEO_SET_DISPLAY_BRIGHTNESS:
            if (InputLength < sizeof(*Brightness))
                return STATUS_INVALID_PARAMETER;
            Value = NearestLevel(Extension,
                                 (Brightness->ucDisplayPolicy == DISPLAYPOLICY_DC) ? Brightness->ucDCBrightness
                                                                                   : Brightness->ucACBrightness);
            if (uacpi_unlikely_error(CallWithInteger(Extension->Screen, "_BCM", (ULONG)Value)))
                return STATUS_IO_DEVICE_ERROR;
            Extension->Last = (UCHAR)Value;
            return STATUS_SUCCESS;

        default:
            return STATUS_INVALID_DEVICE_REQUEST;
    }
}

NTSTATUS
NTAPI
UacpiNtDispatchLaptop(
    _In_ PVOID Context,
    _Inout_ PIRP Irp)
{
    PLAPTOP_EXTENSION Extension = Context;
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    ULONG_PTR Information = 0;
    NTSTATUS Status;

    switch (IoStack->MajorFunction)
    {
        case IRP_MJ_CREATE:
        case IRP_MJ_CLOSE:
        case IRP_MJ_CLEANUP:
            Status = STATUS_SUCCESS;
            break;

        case IRP_MJ_DEVICE_CONTROL:
            /* The firmware can take its time, and the thread must not be stopped while it holds the lock */
            KeEnterCriticalRegion();
            ExAcquireFastMutexUnsafe(&BrightnessLock);
            Status = BrightnessControl(Extension,
                                       IoStack->Parameters.DeviceIoControl.IoControlCode,
                                       Irp->AssociatedIrp.SystemBuffer,
                                       IoStack->Parameters.DeviceIoControl.InputBufferLength,
                                       IoStack->Parameters.DeviceIoControl.OutputBufferLength,
                                       &Information);
            ExReleaseFastMutexUnsafe(&BrightnessLock);
            KeLeaveCriticalRegion();
            break;

        case IRP_MJ_POWER:
            PoStartNextPowerIrp(Irp);
            Status = STATUS_NOT_SUPPORTED;
            break;

        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    return UacpiNtCompleteIrp(Irp, Status, Information);
}

/* KEYS **********************************************************************/

static
VOID
TellKey(
    _In_ ULONG Key)
{
    if (KeyCallback)
        ExNotifyCallback(KeyCallback, UlongToPtr(Key), NULL);
}

static
VOID
TellMakersKey(
    _In_ PCSTR Maker,
    _In_reads_(Count) const KEY_NAME *Names,
    _In_ ULONG Count,
    _In_ ULONG Code)
{
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        if (Names[i].Code == Code)
        {
            TellKey(Names[i].Key);
            return;
        }
    }
    DPRINT1("Laptop: %s's firmware reports 0x%lx, and nobody knows what that is\n", Maker, Code);
}

static
PWMI_BLOCK
FindBlock(
    _In_ const GUID *Guid,
    _Out_ PWMI_DEVICE *Device)
{
    ULONG i;

    for (*Device = WmiDevices; *Device; *Device = (*Device)->Next)
    {
        for (i = 0; i < (*Device)->Count; i++)
        {
            if (RtlEqualMemory(&(*Device)->Blocks[i].Guid, Guid, sizeof(*Guid)))
                return &(*Device)->Blocks[i];
        }
    }
    return NULL;
}

/* Calls a maker's method WMxx(instance 0, Number, Data). The answer may be NULL. */
static
uacpi_status
CallMaker(
    _In_ const GUID *Guid,
    _In_ ULONG Number,
    _In_reads_bytes_(Size) PVOID Data,
    _In_ ULONG Size,
    _Out_ uacpi_object **Answer)
{
    PWMI_DEVICE Device;
    PWMI_BLOCK Block = FindBlock(Guid, &Device);
    CHAR Method[5] = "WM";
    uacpi_data_view View;
    uacpi_object *Objects[3];
    uacpi_object_array Arguments = { Objects, RTL_NUMBER_OF(Objects) };
    uacpi_status Status = UACPI_STATUS_OUT_OF_MEMORY;
    ULONG i;

    *Answer = NULL;
    if (!Block || !(Block->Flags & WMI_BLOCK_METHOD))
        return UACPI_STATUS_NOT_FOUND;

    Method[2] = Block->ObjectId[0];
    Method[3] = Block->ObjectId[1];
    View.bytes = Data;
    View.length = Size;
    Objects[0] = uacpi_object_create_integer(0);
    Objects[1] = uacpi_object_create_integer(Number);
    Objects[2] = uacpi_object_create_buffer(View);
    if (Objects[0] && Objects[1] && Objects[2])
        Status = uacpi_eval(Device->Node, Method, &Arguments, Answer);

    for (i = 0; i < RTL_NUMBER_OF(Objects); i++)
    {
        if (Objects[i])
            uacpi_object_unref(Objects[i]);
    }
    return Status;
}

static
VOID
HandleAsus(
    _In_ uacpi_object *What)
{
    uacpi_u64 Code;

    if (uacpi_unlikely_error(uacpi_object_get_integer(What, &Code)))
        return;

    /* A whole range for each, the rest of the number is the level */
    if ((Code >= 0x11) && (Code <= 0x1F))
        TellKey(PAWKEY_BRIGHTER);
    else if ((Code >= 0x20) && (Code <= 0x2E))
        TellKey(PAWKEY_DARKER);
    else
        TellMakersKey("ASUS", AsusKeys, RTL_NUMBER_OF(AsusKeys), (ULONG)Code);
}

static
VOID
HandleHp(
    _In_ uacpi_object *What)
{
    HP_QUESTION Question = { HP_SIGNATURE, HP_READ, HP_KIND_HOTKEY, sizeof(ULONG), 0 };
    uacpi_data_view View;
    uacpi_object *Answer;
    ULONG Event, Words[3];

    if (uacpi_unlikely_error(uacpi_object_get_buffer(What, &View)) || (View.length < sizeof(Event)))
        return;
    RtlCopyMemory(&Event, View.bytes, sizeof(Event));
    if (Event != HP_EVENT_KEY)
    {
        DPRINT1("Laptop: HP's event %lu, %lu bytes\n", Event, (ULONG)View.length);
        return;
    }

    /* Which key it was has to be asked for. Number 2 is for an answer of up to 4 bytes. */
    if (uacpi_unlikely_error(CallMaker(&HpMethod, 2, &Question, sizeof(Question), &Answer)) || !Answer)
        return;
    if (!uacpi_unlikely_error(uacpi_object_get_buffer(Answer, &View)) && (View.length >= sizeof(Words)))
    {
        /* A signature, an error number, and the answer */
        RtlCopyMemory(Words, View.bytes, sizeof(Words));
        if (Words[1] == 0)
            TellMakersKey("HP", HpKeys, RTL_NUMBER_OF(HpKeys), Words[2]);
    }
    uacpi_object_unref(Answer);
}

static
VOID
HandleMaker(
    _In_ PWMI_DEVICE Device,
    _In_ ULONG Value)
{
    uacpi_object *Argument, *What = NULL;
    uacpi_object_array Arguments = { &Argument, 1 };
    PWMI_BLOCK Block = NULL;
    ULONG i;

    for (i = 0; i < Device->Count; i++)
    {
        if ((Device->Blocks[i].Flags & WMI_BLOCK_EVENT) && (Device->Blocks[i].NotifyId == Value))
            Block = &Device->Blocks[i];
    }
    if (!Block)
        return;

    /* Has to be fetched in any case, some firmware says nothing more until it is */
    Argument = uacpi_object_create_integer(Value);
    if (!Argument)
        return;
    if (uacpi_unlikely_error(uacpi_eval(Device->Node, "_WED", &Arguments, &What)))
        What = NULL;
    uacpi_object_unref(Argument);
    if (!What)
        return;

    if (RtlEqualMemory(&Block->Guid, &AsusEvent, sizeof(GUID)))
        HandleAsus(What);
    else if (RtlEqualMemory(&Block->Guid, &HpEvent, sizeof(GUID)))
        HandleHp(What);
    else
        DPRINT1("Laptop: an event 0x%lx of a maker we don't know, %08lX-%04X-%04X\n",
                Value, Block->Guid.Data1, Block->Guid.Data2, Block->Guid.Data3);

    uacpi_object_unref(What);
}

static
VOID
NTAPI
NewsWorker(
    _In_ PVOID Parameter)
{
    PLAPTOP_NEWS News = Parameter;
    PWMI_DEVICE Device;

    for (Device = WmiDevices; Device; Device = Device->Next)
    {
        if (Device->Node == News->Node)
        {
            HandleMaker(Device, News->Value);
            break;
        }
    }

    if (!Device)
    {
        switch (News->Value)
        {
            case SCREEN_NOTIFY_CYCLE:
            case SCREEN_NOTIFY_BRIGHTER:
                TellKey(PAWKEY_BRIGHTER);
                break;
            case SCREEN_NOTIFY_DARKER:
            case SCREEN_NOTIFY_ZERO:
                TellKey(PAWKEY_DARKER);
                break;
            case SCREEN_NOTIFY_OFF:
                TellKey(PAWKEY_SCREEN_OFF);
                break;
        }
    }

    ExFreePoolWithTag(News, UACPINT_POOL_TAG);
}

static
BOOLEAN
IsScreen(
    _In_ uacpi_namespace_node *Node)
{
    uacpi_namespace_node *Found;

    return !uacpi_unlikely_error(uacpi_namespace_node_find(Node, "_BCM", &Found)) &&
           (uacpi_namespace_node_parent(Found) == Node) &&
           !uacpi_unlikely_error(uacpi_namespace_node_find(Node, "_BCL", &Found)) &&
           (uacpi_namespace_node_parent(Found) == Node);
}

/* Hears every Notify, at up to DISPATCH_LEVEL */
VOID
NTAPI
UacpiNtLaptopNotify(
    _In_ uacpi_namespace_node *Node,
    _In_ ULONG Value)
{
    PLAPTOP_NEWS News;
    PWMI_DEVICE Device;

    for (Device = WmiDevices; Device && (Device->Node != Node); Device = Device->Next)
        NOTHING;

    if (!Device && ((Value < SCREEN_NOTIFY_CYCLE) || (Value > SCREEN_NOTIFY_OFF) || !Laptop || !IsScreen(Node)))
        return;

    News = ExAllocatePoolWithTag(NonPagedPool, sizeof(*News), UACPINT_POOL_TAG);
    if (!News)
        return;
    News->Node = Node;
    News->Value = Value;
    ExInitializeWorkItem(&News->Item, NewsWorker, News);
    ExQueueWorkItem(&News->Item, DelayedWorkQueue);
}

/* START *********************************************************************/

typedef struct _LAPTOP_SEARCH
{
    uacpi_namespace_node *Screen;
    BOOLEAN ScreenOfPresentCard;
} LAPTOP_SEARCH, *PLAPTOP_SEARCH;

static
VOID
AddWmiDevice(
    _In_ uacpi_namespace_node *Node)
{
    PWMI_DEVICE Device;
    uacpi_object *Answer;
    uacpi_data_view View;
    ULONG Count;

    if (uacpi_unlikely_error(uacpi_eval_simple_buffer(Node, "_WDG", &Answer)))
        return;

    if (!uacpi_unlikely_error(uacpi_object_get_buffer(Answer, &View)) && (View.length >= sizeof(WMI_BLOCK)))
    {
        Count = (ULONG)(View.length / sizeof(WMI_BLOCK));
        Device = ExAllocatePoolWithTag(NonPagedPool, FIELD_OFFSET(WMI_DEVICE, Blocks[Count]), UACPINT_POOL_TAG);
        if (Device)
        {
            Device->Node = Node;
            Device->Count = Count;
            RtlCopyMemory(Device->Blocks, View.bytes, Count * sizeof(WMI_BLOCK));
            Device->Next = WmiDevices;
            WmiDevices = Device;
        }
    }
    uacpi_object_unref(Answer);
}

static
uacpi_iteration_decision
LookAtNode(
    _In_ void *User,
    _In_ uacpi_namespace_node *Node,
    _In_ uacpi_u32 Depth)
{
    static const uacpi_char *const WmiIds[] = { "PNP0C14", NULL };
    PLAPTOP_SEARCH Search = User;
    BOOLEAN Present;

    UNREFERENCED_PARAMETER(Depth);

    if (IsScreen(Node))
    {
        /* The firmware often describes screens of cards that this model doesn't have */
        Present = UacpiNtFindFilterByNode(GlobalAcpiFdo, uacpi_namespace_node_parent(Node)) != NULL;
        if (!Search->Screen || (Present && !Search->ScreenOfPresentCard))
        {
            Search->Screen = Node;
            Search->ScreenOfPresentCard = Present;
        }
    }
    else if (uacpi_device_matches_pnp_id(Node, WmiIds))
    {
        AddWmiDevice(Node);
    }
    return UACPI_ITERATION_DECISION_CONTINUE;
}

static
VOID
SwitchMakersEventsOn(VOID)
{
    PWMI_DEVICE Device;
    PWMI_BLOCK Block;
    uacpi_object *Answer;
    ULONG i, Zero[3] = { 0 };
    CHAR Method[5] = "WE";

    for (Device = WmiDevices; Device; Device = Device->Next)
    {
        for (i = 0; i < Device->Count; i++)
        {
            Block = &Device->Blocks[i];
            if ((Block->Flags & (WMI_BLOCK_EVENT | WMI_BLOCK_EXPENSIVE)) == (WMI_BLOCK_EVENT | WMI_BLOCK_EXPENSIVE))
            {
                Method[2] = "0123456789ABCDEF"[Block->NotifyId >> 4];
                Method[3] = "0123456789ABCDEF"[Block->NotifyId & 15];
                CallWithInteger(Device->Node, Method, 1);
            }
        }
    }

    /* ASUS only reports keys to those who said hello */
    if (!uacpi_unlikely_error(CallMaker(&AsusMethod, ASUS_METHOD_INIT, Zero, sizeof(Zero), &Answer)) && Answer)
        uacpi_object_unref(Answer);
}

static
VOID
NTAPI
LaptopStartWorker(
    _In_ PVOID Parameter)
{
    UNICODE_STRING DeviceName = RTL_CONSTANT_STRING(PAW_BACKLIGHT_FIRMWARE);
    UNICODE_STRING LinkName = RTL_CONSTANT_STRING(PAW_BACKLIGHT_FIRMWARE_LINK);
    UNICODE_STRING CallbackName = RTL_CONSTANT_STRING(PAW_KEY_CALLBACK);
    OBJECT_ATTRIBUTES ObjectAttributes;
    LAPTOP_SEARCH Search = { NULL, FALSE };
    PLAPTOP_EXTENSION Extension;
    PDEVICE_OBJECT DeviceObject;
    LARGE_INTEGER Delay;
    NTSTATUS Status;

    ExFreePoolWithTag(Parameter, UACPINT_POOL_TAG);

    /* The cards on the PCI bus and the embedded controller come after us, and both are needed */
    Delay.QuadPart = -5 * 1000 * 10000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);

    InitializeObjectAttributes(&ObjectAttributes, &CallbackName,
                               OBJ_CASE_INSENSITIVE | OBJ_PERMANENT | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ExCreateCallback(&KeyCallback, &ObjectAttributes, TRUE, TRUE);
    if (!NT_SUCCESS(Status))
        KeyCallback = NULL;

    uacpi_namespace_for_each_child(uacpi_namespace_root(), LookAtNode, NULL,
                                   UACPI_OBJECT_DEVICE_BIT, UACPI_MAX_DEPTH_ANY, &Search);
    SwitchMakersEventsOn();

    if (!Search.Screen)
        return;

    Status = IoCreateDevice(GlobalAcpiFdo->Shared.Self->DriverObject, sizeof(*Extension), &DeviceName,
                            FILE_DEVICE_VIDEO, 0, FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Laptop: no door for the brightness, 0x%08lx\n", Status);
        return;
    }

    Extension = DeviceObject->DeviceExtension;
    RtlZeroMemory(Extension, sizeof(*Extension));
    Extension->Shared.Type = UacpiNtDevObjLaptop;
    Extension->Shared.Self = DeviceObject;
    Extension->Screen = Search.Screen;

    /* Asking for the levels is also how the firmware learns that we take care of it */
    CallWithInteger(uacpi_namespace_node_parent(Search.Screen), "_DOS", DOS_NO_BRIGHTNESS);
    KeEnterCriticalRegion();
    ExAcquireFastMutexUnsafe(&BrightnessLock);
    AskForLevels(Extension);
    ExReleaseFastMutexUnsafe(&BrightnessLock);
    KeLeaveCriticalRegion();

    IoCreateSymbolicLink(&LinkName, &DeviceName);
    Laptop = Extension;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
}

VOID
NTAPI
UacpiNtLaptopStart(VOID)
{
    PWORK_QUEUE_ITEM Item;

    ExInitializeFastMutex(&BrightnessLock);
    Item = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Item), UACPINT_POOL_TAG);
    if (!Item)
        return;
    ExInitializeWorkItem(Item, LaptopStartWorker, Item);
    ExQueueWorkItem(Item, DelayedWorkQueue);
}
