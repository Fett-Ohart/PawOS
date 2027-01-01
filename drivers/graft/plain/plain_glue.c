/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     The plainest frame for a Linux driver: finds its cards by itself, no NT driver class around it.
 *              For trying drivers out. Start and stop it like any service ("net start NAME").
 */

#include <ntifs.h>
#include <stdio.h>
#include <graft/host.h>

#define MAX_CARDS 4

typedef struct { void *Dev, *Interrupt; } CARD;
static CARD Cards[MAX_CARDS];
static ULONG Count;
static PDEVICE_OBJECT Device; /* nobody opens it (programs open the ones from door/door_nt.c), but NT only lets a driver leave that has one */

static void Say(const char *Format, ...)
{
    char Line[200];
    va_list a;
    va_start(a, Format);
    _vsnprintf(Line, sizeof(Line) - 1, Format, a);
    Line[sizeof(Line) - 1] = 0;
    va_end(a);
    host_log(Line);
}

void host_monitors_changed(void *kpi) { } /* NT isn't drawing here, so nobody has to know */

static ULONG Pci(ULONG Bus, ULONG Devfn, ULONG At)
{
    ULONG v = ~0u;
    if (host_pci_space(Bus, Devfn, At, &v, 4, 0) != 4) return ~0u;
    return v;
}
static void PciSet(ULONG Bus, ULONG Devfn, ULONG At, ULONG v) { host_pci_space(Bus, Devfn, At, &v, 4, 1); }

/*
 * A card nobody uses may be asleep (D3hot): it says its name, but its windows answer nothing. Laptops like that for
 * their second graphics chip. Waking can wipe its addresses, so they are put back.
 */
static void WakeCard(ULONG Bus, ULONG Devfn)
{
    ULONG Keep[16], At, v, i, Steps = 0;
    LARGE_INTEGER Wait = { .QuadPart = -20 * 10000LL };

    if (!(Pci(Bus, Devfn, 4) & 0x100000)) return; /* no list of abilities */
    for (At = Pci(Bus, Devfn, 0x34) & 0xFC; At >= 0x40 && Steps < 48 && (Pci(Bus, Devfn, At) & 0xFF) != 1; Steps++) At = Pci(Bus, Devfn, At) >> 8 & 0xFC;
    if (At < 0x40 || Steps == 48) return;
    v = Pci(Bus, Devfn, At + 4);
    if (v == ~0u || !(v & 3)) return;
    for (i = 0; i < 16; i++) Keep[i] = Pci(Bus, Devfn, i * 4);
    PciSet(Bus, Devfn, At + 4, v & ~0x8003u); /* the upper bit would wipe a wake-up note of the card */
    KeDelayExecutionThread(KernelMode, FALSE, &Wait);
    for (i = 15; i > 0; i--)
        if (i != 2 && i != 11 && i != 13 && Pci(Bus, Devfn, i * 4) != Keep[i]) PciSet(Bus, Devfn, i * 4, i == 1 ? Keep[i] & 0xFFFF : Keep[i]);
    Say("graft: card %02x:%02x.%u was asleep (D%u), now D%u\n", Bus, Devfn >> 3, Devfn & 7, v & 3, Pci(Bus, Devfn, At + 4) & 3);
}

/* The BIOS or NT already gave out the addresses. How big each one is, the card says when asked. */
static void ReadCard(ULONG Bus, ULONG Devfn, struct kpi_pci_info *Info)
{
    ULONG Command = Pci(Bus, Devfn, 4) & 0xFFFF, Sub = Pci(Bus, Devfn, 0x2C), i;

    Info->bus = Bus;
    Info->devfn = Devfn;
    Info->subvendor = (h_u16)Sub;
    Info->subdevice = Sub >> 16;
    Info->irq = Pci(Bus, Devfn, 0x3C) & 0xFF;
    PciSet(Bus, Devfn, 4, Command & ~3); /* not listening while we ask */
    for (i = 0; i < 6; i++)
    {
        ULONG At = 0x10 + i * 4, Low = Pci(Bus, Devfn, At), High = 0, Mask, MaskHigh = ~0u, Wide = (Low & 7) == 4;
        ULONG64 Start, Size;
        PciSet(Bus, Devfn, At, ~0u);
        Mask = Pci(Bus, Devfn, At);
        PciSet(Bus, Devfn, At, Low);
        if (Wide)
        {
            High = Pci(Bus, Devfn, At + 4);
            PciSet(Bus, Devfn, At + 4, ~0u);
            MaskHigh = Pci(Bus, Devfn, At + 4);
            PciSet(Bus, Devfn, At + 4, High);
        }
        Mask &= Low & 1 ? ~3u : ~15u;
        Start = ((ULONG64)High << 32) | (Low & (Low & 1 ? ~3u : ~15u));
        Size = ~(((ULONG64)MaskHigh << 32) | Mask) + 1;
        if (Low & 1) Size &= 0xFFFF;
        if (Mask && Start)
        {
            Info->bar[i].start = Start;
            Info->bar[i].length = Size;
            Info->bar[i].is_io = Low & 1;
            Say("graft: card %02x:%02x.%u window %u: %s %I64x, %I64x bytes\n", Bus, Devfn >> 3, Devfn & 7, i, Low & 1 ? "ports" : "memory", Start, Size);
        }
        else if (Mask) Say("graft: card %02x:%02x.%u window %u has no address, nobody gave it one (%I64x bytes)\n", Bus, Devfn >> 3, Devfn & 7, i, Size);
        i += Wide;
    }
    PciSet(Bus, Devfn, 4, Command | 3);
}

static void Start(struct kpi_pci_info *Info)
{
    CARD *Card = &Cards[Count];
    int e;

    Card->Interrupt = host_irq_start(Device, Info, Count, &Card->Dev);
    e = kpi_pci_probe(Info, &Card->Dev);
    Say("graft: card %04x:%04x at %u:%02x.%u, irq %u: %s (%d)\n", Info->vendor, Info->device, Info->bus, Info->devfn >> 3, Info->devfn & 7,
        Info->irq, e ? "the Linux driver doesn't take it" : "runs", e);
    if (!e) { Count++; return; }
    host_irq_stop(Card->Interrupt);
}

/* Two words from whoever starts us by itself (base/services/pawgrafts), in our registry key:
 * Only = "1F99 1F95": no other chips than these, even if Linux knows them.
 * Spare = "1": not the card that shows the picture. Linux would set up its screens anew, and NT, which draws into the
 * firmware's picture, would go dark. If nobody can say which card that is, none is spare. */
static char Only[256], Spare[8];
#define MAX_NOTE 130

typedef struct { PHYSICAL_ADDRESS Base; ULONG Size, Width, Height, PixelsPerLine, Format; } FIRMWARE_PICTURE; /* inbv.h */
static BOOLEAN ShowsThePicture(const struct kpi_pci_info *Info)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"InbvGetGopFrameBufferInfo");
    BOOLEAN (NTAPI *Ask)(FIRMWARE_PICTURE *) = (PVOID)(ULONG_PTR)MmGetSystemRoutineAddress(&Name);
    ULONG64 Room[16] = { 0 };
    FIRMWARE_PICTURE *Picture = (PVOID)Room;
    ULONG i;

    if (!Ask || !Ask(Picture) || !Picture->Base.QuadPart) return TRUE;
    for (i = 0; i < 6; i++)
        if (!Info->bar[i].is_io && (ULONG64)Picture->Base.QuadPart - Info->bar[i].start < Info->bar[i].length) return TRUE;
    return FALSE;
}
static BOOLEAN Wanted(const struct kpi_pci_info *Info)
{
    char Id[8];
    sprintf(Id, "%04X", Info->device);
    if (Only[0] && !strstr(Only, Id)) { Say("graft: %04x:%04x isn't one of the chips this may start on\n", Info->vendor, Info->device); return FALSE; }
    return TRUE;
}

/* The note that says "this driver is on trial" (base/services/pawgrafts) goes away when PawOS is shut down the normal way.
 * Services aren't told about that, drivers are, and early enough for a file to be deleted. */
static char Note[MAX_NOTE];
static NTSTATUS NTAPI Shutdown(PDEVICE_OBJECT Dev, PIRP Irp)
{
    WCHAR Wide[MAX_NOTE];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Oa;
    ULONG i;

    (void)Dev;
    for (i = 0; Note[i]; i++) Wide[i] = (UCHAR)Note[i];
    Wide[i] = 0;
    RtlInitUnicodeString(&Name, Wide);
    InitializeObjectAttributes(&Oa, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (i) ZwDeleteFile(&Oa);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static VOID NTAPI Unload(PDRIVER_OBJECT Driver)
{
    door_end();
    while (Count--)
    {
        kpi_pci_remove(Cards[Count].Dev);
        host_irq_stop(Cards[Count].Interrupt);
    }
    kpi_end();
    if (Note[0]) IoUnregisterShutdownNotification(Device);
    IoDeleteDevice(Device);
    Say("graft: " GRAFT_DESCRIPTION " has left\n");
    host_log_close();
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING Path)
{
    ULONG Bus, Devfn, Seen = 0;
    char Options[256];
    NTSTATUS Status = IoCreateDevice(Driver, 0, NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &Device);

    if (!NT_SUCCESS(Status)) return Status;

    host_log_open(Path);
    if (host_registry_text(Path, L"Options", Options, sizeof(Options))) kpi_options(Options);
    if (!host_registry_text(Path, L"Only", Only, sizeof(Only))) Only[0] = 0;
    if (!host_registry_text(Path, L"Note", Note, sizeof(Note))) Note[0] = 0;
    if (!host_registry_text(Path, L"Spare", Spare, sizeof(Spare))) Spare[0] = 0;
    Say("graft: " GRAFT_DESCRIPTION " starts\n");
    if (kpi_start())
    {
        host_log_close();
        IoDeleteDevice(Device);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    for (Bus = 0; Bus < 256; Bus++) for (Devfn = 0; Devfn < 256; Devfn++)
    {
        ULONG Id = Pci(Bus, Devfn, 0);
        struct kpi_pci_info Info = { 0 };
        if (Id == ~0u || !Id) { if (!(Devfn & 7)) Devfn |= 7; continue; }
        Seen++;
        Info.vendor = (h_u16)Id;
        Info.device = Id >> 16;
        Info.class_rev = Pci(Bus, Devfn, 8);
        if (Count < MAX_CARDS && kpi_pci_knows(&Info) && Wanted(&Info))
        {
            WakeCard(Bus, Devfn);
            ReadCard(Bus, Devfn, &Info);
            if (Spare[0] == '1' && ShowsThePicture(&Info)) Say("graft: %04x:%04x shows the picture, so it's left alone\n", Info.vendor, Info.device);
            else Start(&Info);
        }
        if (!(Devfn & 7) && !(Pci(Bus, Devfn, 0xC) & 0x800000)) Devfn |= 7;
    }
    Say("graft: %u PCI devices here, %u for this driver\n", Seen, Count);
    door_start(Driver);
    Driver->MajorFunction[IRP_MJ_SHUTDOWN] = Shutdown;
    if (Note[0]) IoRegisterShutdownNotification(Device);
    Driver->DriverUnload = Unload;
    return STATUS_SUCCESS;
}
