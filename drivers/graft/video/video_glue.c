/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Makes a Linux graphics driver look like a normal NT video miniport.
 *              NT's own framebuf.dll does the drawing, straight into the picture memory Linux set up.
 */

#include <ntdef.h>
#include <dderror.h>
#include <miniport.h>
#include <video.h>
#include <devioctl.h>
#include <graft/host.h>
#include <graft/guard.h>

#define MAX_MODES 64

static void *Driver; /* NT's driver object */
static char Options[256];

typedef struct
{
    void *Kpi;
    void *Dev, *Interrupt;      /* Linux's device, and how its interrupts get to it */
    struct kpi_mode Modes[MAX_MODES];
    BOOLEAN Fits[MAX_MODES];    /* the monitor that is there now can do it. NT remembers the place in the list, so nothing moves in it */
    ULONG ModeCount;
    ULONG Current;              /* index into Modes, valid when Screen.size isn't 0 */
    struct kpi_screen Screen;
} CARD;

static void DescribeMode(const CARD *Card, ULONG i, PVIDEO_MODE_INFORMATION Info)
{
    VideoPortZeroMemory(Info, sizeof(*Info));
    Info->Length = sizeof(*Info);
    Info->ModeIndex = i;
    Info->VisScreenWidth = Info->VideoMemoryBitmapWidth = Card->Modes[i].width;
    Info->VisScreenHeight = Info->VideoMemoryBitmapHeight = Card->Modes[i].height;
    /* What we'll ask Linux for. SetMode checks that it took it. */
    Info->ScreenStride = Card->Modes[i].pitch;
    Info->NumberOfPlanes = 1;
    Info->BitsPerPlane = 32;
    Info->Frequency = Card->Modes[i].hz;
    Info->XMillimeter = 320;
    Info->YMillimeter = 240;
    Info->NumberRedBits = Info->NumberGreenBits = Info->NumberBlueBits = 8;
    Info->RedMask = 0xFF0000;
    Info->GreenMask = 0x00FF00;
    Info->BlueMask = 0x0000FF;
    /* framebuf.dll passes over sizes that aren't graphics */
    Info->AttributeFlags = Card->Fits[i] ? VIDEO_MODE_GRAPHICS | VIDEO_MODE_COLOR | VIDEO_MODE_NO_OFF_SCREEN : 0;
}

/* Asks Linux which sizes the monitor can do. It may be another one than last time, or none */
static void AskModes(CARD *Card)
{
    static const struct { h_u16 Width, Height; } Usual[] = { { 1920, 1080 }, { 1280, 720 }, { 1024, 768 }, { 800, 600 }, { 640, 480 } };
    struct kpi_mode All[MAX_MODES];
    ULONG i, j;
    int n = Card->Kpi ? kpi_drm_modes(Card->Kpi, All, MAX_MODES) : 0;

    if (n <= 0) /* no monitor: what it had before, or what every monitor can do */
    {
        if (Card->ModeCount || !Card->Kpi) return;
        for (n = 0; n < (int)(sizeof(Usual) / sizeof(Usual[0])); n++)
        {
            All[n].width = Usual[n].Width;
            All[n].height = Usual[n].Height;
            All[n].hz = 60;
            All[n].pitch = kpi_drm_pitch(Usual[n].Width);
        }
    }
    for (j = 0; j < Card->ModeCount; j++) Card->Fits[j] = FALSE;
    /* Linux lists a size once for every refresh rate. The first one is the one it sets. */
    for (i = 0; i < (ULONG)n; i++)
    {
        for (j = 0; j < Card->ModeCount; j++)
            if (All[i].width == Card->Modes[j].width && All[i].height == Card->Modes[j].height) break;
        if (j == MAX_MODES) continue;
        if (j == Card->ModeCount) Card->ModeCount++;
        else if (Card->Fits[j]) continue;
        Card->Modes[j] = All[i];
        Card->Fits[j] = TRUE;
    }
}

static CARD *Cards[8]; /* the first screen of each card */

/* A cable came or went. NT then asks for every monitor again (GetChild) */
void host_monitors_changed(void *kpi)
{
    int i;
    for (i = 0; i < (int)(sizeof(Cards) / sizeof(Cards[0])); i++) if (Cards[i] && Cards[i]->Kpi == kpi)
    {
        host_log("graft: telling NT that the monitors changed\n");
        VideoPortEnumerateChildren(Cards[i], NULL);
    }
}

/* NT gives every monitor a \Device\VideoN of its own, so it can show its own part of the desktop */
static void MoreScreens(CARD *First)
{
    int i;
    for (i = 1; ; i++)
    {
        void *Kpi = kpi_drm_screen(First->Kpi, i);
        PVOID Ext;
        if (!Kpi) return;
        if (VideoPortCreateSecondaryDisplay(First, &Ext, 0) != NO_ERROR)
        {
            host_log("graft: NT doesn't take another screen\n");
            return;
        }
        ((CARD *)Ext)->Kpi = Kpi;
        AskModes(Ext);
    }
}

static VP_STATUS NTAPI Find(PVOID Ext, PVOID Context, PWSTR Args, PVIDEO_PORT_CONFIG_INFO Config, PUCHAR Again)
{
    CARD *Card = Ext;
    VIDEO_ACCESS_RANGE Ranges[KPI_BARS];
    ULONG Pci[16]; /* the start of its PCI registers */
    struct kpi_pci_info Info;
    ULONG Slot = 0;
    int i, j;

    if (Config->Length < sizeof(*Config)) return ERROR_INVALID_PARAMETER;
    VideoPortZeroMemory(Ranges, sizeof(Ranges));
    VideoPortZeroMemory(&Info, sizeof(Info));
    if (VideoPortGetAccessRanges(Ext, 0, NULL, KPI_BARS, Ranges, NULL, NULL, &Slot) != NO_ERROR ||
        VideoPortGetBusData(Ext, PCIConfiguration, 0, Pci, 0, sizeof(Pci)) < sizeof(Pci))
    {
        host_log("graft: NT doesn't tell us about the graphics card\n");
        return ERROR_DEV_NOT_EXIST;
    }

    Info.vendor = (h_u16)Pci[0];
    Info.device = Pci[0] >> 16;
    Info.subvendor = (h_u16)Pci[11];
    Info.subdevice = Pci[11] >> 16;
    Info.class_rev = Pci[2];
    Info.bus = Config->SystemIoBusNumber;
    Info.devfn = (Slot & 31) << 3 | (Slot >> 5 & 7);
    Info.irq = Config->BusInterruptVector;
    /* NT lists what the card has in use, Linux wants to know which register each piece belongs to */
    for (i = 0; i < KPI_BARS; i++)
    {
        ULONG Bar = Pci[4 + i];
        ULONGLONG Start = Bar & ((Bar & 1) ? ~3u : ~15u);
        int Wide = !(Bar & 1) && (Bar & 6) == 4 && i + 1 < KPI_BARS;
        if (Wide) Start |= (ULONGLONG)Pci[5 + i] << 32;
        for (j = 0; Start && j < KPI_BARS; j++)
        {
            if (!Ranges[j].RangeLength || (ULONGLONG)Ranges[j].RangeStart.QuadPart != Start) continue;
            Info.bar[i].start = Start;
            Info.bar[i].length = Ranges[j].RangeLength;
            Info.bar[i].is_io = Bar & 1;
        }
        i += Wide;
    }

    kpi_options(Options);
    if (kpi_start()) return ERROR_NOT_ENOUGH_MEMORY;
    Card->Interrupt = host_irq_start(host_first_device(Driver), &Info, 0, &Card->Dev);
    Card->Kpi = kpi_drm_probe(&Info, &Card->Dev);
    if (!Card->Kpi)
    {
        host_irq_stop(Card->Interrupt);
        Card->Interrupt = NULL;
        return ERROR_DEV_NOT_EXIST;
    }
    door_start(NULL);

    AskModes(Card);
    if (!Card->ModeCount) return ERROR_DEV_NOT_EXIST;
    MoreScreens(Card);
    for (i = 0; i < (int)(sizeof(Cards) / sizeof(Cards[0])); i++) if (!Cards[i]) { Cards[i] = Card; break; }
    return NO_ERROR;
}

/* If the PC stops in here or within the next minute, this driver sits out the next start, and NT draws on the BIOS's picture */
static VP_STATUS NTAPI FindAdapter(PVOID Ext, PVOID Context, PWSTR Args, PVIDEO_PORT_CONFIG_INFO Config, PUCHAR Again)
{
    VP_STATUS Status;
    host_guard_busy(1);
    Status = Find(Ext, Context, Args, Config, Again);
    host_guard_busy(0);
    return Status;
}

static BOOLEAN NTAPI Initialize(PVOID Ext)
{
    return TRUE;
}

static VP_STATUS SetMode(CARD *Card, ULONG Mode)
{
    ULONG i = Mode & ~(VIDEO_MODE_NO_ZERO_MEMORY | VIDEO_MODE_MAP_MEM_LINEAR);

    if (i >= Card->ModeCount) return ERROR_INVALID_PARAMETER;
    if (kpi_drm_set_mode(Card->Kpi, Card->Modes[i].width, Card->Modes[i].height, 32, &Card->Screen)) return ERROR_INVALID_PARAMETER;
    if (Card->Screen.pitch != Card->Modes[i].pitch)
    {
        host_log("graft: unexpected picture pitch\n");
        return ERROR_INVALID_PARAMETER;
    }
    Card->Current = i;
    return NO_ERROR;
}

static VP_STATUS MapMemory(CARD *Card, PVIDEO_MEMORY In, PVIDEO_MEMORY_INFORMATION Out, PSTATUS_BLOCK Block)
{
    PHYSICAL_ADDRESS Phys;
    ULONG Space = VIDEO_MEMORY_SPACE_MEMORY | VIDEO_MEMORY_SPACE_P6CACHE, Length = (ULONG)Card->Screen.size;
    PVOID Va = In->RequestedVirtualAddress;
    VP_STATUS Status;

    if (!Length) return ERROR_INVALID_FUNCTION;
    if (Card->Screen.virt) /* already in the kernel's own addresses, which is where framebuf.dll lives */
    {
        Out->VideoRamBase = Out->FrameBufferBase = Card->Screen.virt;
        Out->VideoRamLength = Out->FrameBufferLength = Length;
        Block->Information = sizeof(*Out);
        return NO_ERROR;
    }
    Phys.QuadPart = Card->Screen.phys;
    Status = VideoPortMapMemory(Card, Phys, &Length, &Space, &Va);
    if (Status != NO_ERROR) return Status;
    Out->VideoRamBase = Out->FrameBufferBase = Va;
    Out->VideoRamLength = Out->FrameBufferLength = Length;
    Block->Information = sizeof(*Out);
    return NO_ERROR;
}

static BOOLEAN NTAPI StartIO(PVOID Ext, PVIDEO_REQUEST_PACKET P)
{
    CARD *Card = Ext;
    PSTATUS_BLOCK S = P->StatusBlock;
    ULONG i;

#define NEED(in, out) if (P->InputBufferLength < (in) || P->OutputBufferLength < (out)) { S->Status = ERROR_INSUFFICIENT_BUFFER; return TRUE; }
    switch (P->IoControlCode)
    {
        case IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES:
            NEED(0, sizeof(VIDEO_NUM_MODES));
            AskModes(Card);
            ((PVIDEO_NUM_MODES)P->OutputBuffer)->NumModes = Card->ModeCount;
            ((PVIDEO_NUM_MODES)P->OutputBuffer)->ModeInformationLength = sizeof(VIDEO_MODE_INFORMATION);
            S->Information = sizeof(VIDEO_NUM_MODES);
            S->Status = NO_ERROR;
            break;

        case IOCTL_VIDEO_QUERY_AVAIL_MODES:
            NEED(0, Card->ModeCount * sizeof(VIDEO_MODE_INFORMATION));
            for (i = 0; i < Card->ModeCount; i++) DescribeMode(Card, i, (PVIDEO_MODE_INFORMATION)P->OutputBuffer + i);
            S->Information = Card->ModeCount * sizeof(VIDEO_MODE_INFORMATION);
            S->Status = NO_ERROR;
            break;

        case IOCTL_VIDEO_QUERY_CURRENT_MODE:
            NEED(0, sizeof(VIDEO_MODE_INFORMATION));
            if (!Card->Screen.size) { S->Status = ERROR_INVALID_FUNCTION; break; }
            DescribeMode(Card, Card->Current, P->OutputBuffer);
            S->Information = sizeof(VIDEO_MODE_INFORMATION);
            S->Status = NO_ERROR;
            break;

        case IOCTL_VIDEO_SET_CURRENT_MODE:
            NEED(sizeof(VIDEO_MODE), 0);
            S->Status = SetMode(Card, ((PVIDEO_MODE)P->InputBuffer)->RequestedMode);
            break;

        case IOCTL_VIDEO_MAP_VIDEO_MEMORY:
            NEED(sizeof(VIDEO_MEMORY), sizeof(VIDEO_MEMORY_INFORMATION));
            S->Status = MapMemory(Card, P->InputBuffer, P->OutputBuffer, S);
            break;

        case IOCTL_VIDEO_UNMAP_VIDEO_MEMORY:
            NEED(sizeof(VIDEO_MEMORY), 0);
            S->Status = Card->Screen.virt ? NO_ERROR : VideoPortUnmapMemory(Card, ((PVIDEO_MEMORY)P->InputBuffer)->RequestedVirtualAddress, NULL);
            break;

        case IOCTL_VIDEO_RESET_DEVICE:
            kpi_drm_off(Card->Kpi); /* the next mode change switches it on again */
            S->Status = NO_ERROR;
            break;

        default:
            S->Status = ERROR_INVALID_FUNCTION;
            break;
    }
    return TRUE;
}

static VP_STATUS NTAPI SetPower(PVOID Ext, ULONG Id, PVIDEO_POWER_MANAGEMENT Pm) { return NO_ERROR; }
static VP_STATUS NTAPI GetPower(PVOID Ext, ULONG Id, PVIDEO_POWER_MANAGEMENT Pm)
{
    return Pm->PowerState == VideoPowerOn || Pm->PowerState == VideoPowerHibernate ? NO_ERROR : ERROR_INVALID_FUNCTION;
}
static VP_STATUS NTAPI GetChild(PVOID Ext, PVIDEO_CHILD_ENUM_INFO Info, PVIDEO_CHILD_TYPE Type, PUCHAR Descriptor, PULONG Uid, PULONG Unused)
{
    *Unused = 0;
    if (Info->ChildIndex == 0) return VIDEO_ENUM_INVALID_DEVICE; /* ACPI asks, we have nothing to say */
    if (Info->ChildIndex == DISPLAY_ADAPTER_HW_ID)
    {
        *Type = VideoChip;
        return VIDEO_ENUM_MORE_DEVICES;
    }
    if (Info->ChildIndex != 1) return VIDEO_ENUM_NO_MORE_DEVICES;
    if (!((CARD *)Ext)->Kpi) return VIDEO_ENUM_NO_MORE_DEVICES;
    VideoPortZeroMemory(Descriptor, Info->ChildDescriptorSize);
    if (!kpi_drm_monitor(((CARD *)Ext)->Kpi, Descriptor, (int)Info->ChildDescriptorSize)) return VIDEO_ENUM_INVALID_DEVICE; /* no cable */
    *Type = Monitor;
    *Uid = 1;
    return VIDEO_ENUM_MORE_DEVICES;
}

ULONG NTAPI DriverEntry(PVOID Context1, PVOID Context2)
{
    VIDEO_HW_INITIALIZATION_DATA Init;

    ULONG Status;

    Driver = Context1;
    if (!host_guard_open(Context2, 0)) return 0xC0000001; /* STATUS_UNSUCCESSFUL, which the miniport headers don't know */
    host_log_open(Context2);
    if (!host_registry_text(Context2, L"Options", Options, sizeof(Options))) Options[0] = 0;
    host_log("graft: " GRAFT_DESCRIPTION "\n");
    host_stay_loaded(Context1); /* Linux's worker threads never end, so this code may not go away */
    VideoPortZeroMemory(&Init, sizeof(Init));
    Init.HwInitDataSize = sizeof(Init);
    Init.HwFindAdapter = FindAdapter;
    Init.HwInitialize = Initialize;
    Init.HwStartIO = StartIO;
    Init.HwDeviceExtensionSize = sizeof(CARD);
    Init.HwSetPowerState = SetPower;
    Init.HwGetPowerState = GetPower;
    Init.HwGetVideoChildDescriptor = GetChild;
    Status = VideoPortInitialize(Context1, Context2, &Init, NULL);
    if (Status) host_guard_close();
    return Status;
}
