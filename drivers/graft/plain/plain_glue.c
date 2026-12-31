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

typedef struct { void *Dev; PKINTERRUPT Interrupt; KDPC Dpc; ULONG Bus, Devfn, Msi, Vector; } CARD; /* Msi: where the card keeps its message settings, 0 if it uses a wire */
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

static VOID NTAPI Dpc(PKDPC d, PVOID Context, PVOID a, PVOID b)
{
    CARD *Card = Context;
    kpi_irq_work(Card->Dev);
}

static BOOLEAN NTAPI Isr(PKINTERRUPT i, PVOID Context)
{
    CARD *Card = Context;
    if (!Card->Dev || !kpi_irq_quiet(Card->Dev)) return FALSE;
    KeInsertQueueDpc(&Card->Dpc, NULL, NULL);
    return TRUE;
}

static ULONG Pci(ULONG Bus, ULONG Devfn, ULONG At)
{
    ULONG v = ~0u;
    if (host_pci_space(Bus, Devfn, At, &v, 4, 0) != 4) return ~0u;
    return v;
}
static void PciSet(ULONG Bus, ULONG Devfn, ULONG At, ULONG v) { host_pci_space(Bus, Devfn, At, &v, 4, 1); }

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
        i += Wide;
    }
    PciSet(Bus, Devfn, 4, Command | 3);
}

/*
 * A card can send its interrupt as a message: it writes a number to a processor. Real PCs need that, because which wire
 * a card has is only known to the PC's ACPI code, which we don't ask. PawOS hands such numbers out to its bus driver through this table.
 * Newer builds want a pointer to a set of processors, older ones the set itself; both only look whether it is empty.
 */
typedef struct { ULONG_PTR Mask; USHORT Group, Reserved[3]; } CPU_SET;
typedef NTSTATUS (NTAPI *TAKE_NUMBER)(PDEVICE_OBJECT Owner, CPU_SET *Cpus, ULONG Count, KINTERRUPT_MODE Mode, BOOLEAN Share, PULONG Vector, PKIRQL Irql, PULONG Entry);
typedef VOID (NTAPI *GIVE_NUMBER)(PDEVICE_OBJECT Owner, ULONG Vector, CPU_SET *Cpus);
extern NTKERNELAPI PVOID HalPrivateDispatchTable[];
#define TAKE ((TAKE_NUMBER)HalPrivateDispatchTable[27])
#define GIVE ((GIVE_NUMBER)HalPrivateDispatchTable[28])
static CPU_SET FirstCpu = { 1 };

static BOOLEAN StartMessages(CARD *Card)
{
    ULONG At = Pci(Card->Bus, Card->Devfn, 0x34) & 0xFC, Tries = 48, Head = 0, Vector = 0, Entry = 0;
    NTSTATUS Status;
    KIRQL Irql = 0;
    int Cpu[4];

    if (!(Pci(Card->Bus, Card->Devfn, 4) & 0x100000)) return FALSE;
    for (; At >= 0x40 && Tries--; At = (Head >> 8) & 0xFC) if (((Head = Pci(Card->Bus, Card->Devfn, At)) & 0xFF) == 5) break;
    if (At < 0x40 || (Head & 0xFF) != 5) return FALSE;

    Status = TAKE && GIVE ? TAKE(Device, &FirstCpu, 1, Latched, FALSE, &Vector, &Irql, &Entry) : STATUS_NOT_SUPPORTED;
    if (NT_SUCCESS(Status))
    {
        Status = IoConnectInterrupt(&Card->Interrupt, Isr, Card, NULL, Vector, Irql, Irql, Latched, FALSE, 1, FALSE);
        if (!NT_SUCCESS(Status)) { Card->Interrupt = NULL; GIVE(Device, Vector, &FirstCpu); }
    }
    if (!NT_SUCCESS(Status)) { Say("graft: no interrupts as messages (%x), using the wire\n", Status); return FALSE; }

    KeSetSystemAffinityThread(1);
    __cpuid(Cpu, 1); /* the first processor's own number */
    KeRevertToUserAffinityThread();
    Head &= ~0x710000u; /* off, and one message only */
    PciSet(Card->Bus, Card->Devfn, At, Head);
    PciSet(Card->Bus, Card->Devfn, At + 4, 0xFEE00000 | ((ULONG)Cpu[1] >> 24) << 12);
    if (Head & 0x800000) { PciSet(Card->Bus, Card->Devfn, At + 8, 0); PciSet(Card->Bus, Card->Devfn, At + 12, Entry); }
    else PciSet(Card->Bus, Card->Devfn, At + 8, Entry);
    PciSet(Card->Bus, Card->Devfn, 4, (Pci(Card->Bus, Card->Devfn, 4) & 0xFFFF) | 0x400); /* the wire stays quiet */
    PciSet(Card->Bus, Card->Devfn, At, Head | 0x10000);
    Card->Msi = At;
    Card->Vector = Vector;
    Say("graft: interrupts come as messages, number %x to processor %x\n", Entry, (ULONG)Cpu[1] >> 24);
    return TRUE;
}

static void StopInterrupt(CARD *Card)
{
    if (Card->Msi) PciSet(Card->Bus, Card->Devfn, Card->Msi, Pci(Card->Bus, Card->Devfn, Card->Msi) & ~0x10000u);
    if (Card->Interrupt) IoDisconnectInterrupt(Card->Interrupt);
    if (Card->Msi) GIVE(Device, Card->Vector, &FirstCpu);
    KeFlushQueuedDpcs();
    Card->Interrupt = NULL;
    Card->Msi = 0;
}

static void Start(struct kpi_pci_info *Info)
{
    CARD *Card = &Cards[Count];
    KIRQL Irql;
    KAFFINITY Affinity;
    ULONG Vector;
    int e;

    KeInitializeDpc(&Card->Dpc, Dpc, Card);
    Card->Bus = Info->bus;
    Card->Devfn = Info->devfn;
    if (StartMessages(Card)) { Info->msi = 1; if (!Info->irq || Info->irq == 0xFF) Info->irq = 200 + Count; }
    else if (Info->irq && Info->irq != 0xFF)
    {
        Vector = HalGetInterruptVector(PCIBus, Info->bus, Info->irq, Info->irq, &Irql, &Affinity);
        if (!NT_SUCCESS(IoConnectInterrupt(&Card->Interrupt, Isr, Card, NULL, Vector, Irql, Irql, LevelSensitive, TRUE, Affinity, FALSE)))
        {
            Say("graft: NT refused interrupt %u\n", Info->irq);
            Card->Interrupt = NULL;
            Info->irq = 0;
        }
    }
    e = kpi_pci_probe(Info, &Card->Dev);
    Say("graft: card %04x:%04x at %u:%02x.%u, irq %u: %s (%d)\n", Info->vendor, Info->device, Info->bus, Info->devfn >> 3, Info->devfn & 7,
        Info->irq, e ? "the Linux driver doesn't take it" : "runs", e);
    if (!e) { Count++; return; }
    StopInterrupt(Card);
}

static VOID NTAPI Unload(PDRIVER_OBJECT Driver)
{
    door_end();
    while (Count--)
    {
        kpi_pci_remove(Cards[Count].Dev);
        StopInterrupt(&Cards[Count]);
    }
    kpi_end();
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
        if (Count < MAX_CARDS && kpi_pci_knows(&Info)) { ReadCard(Bus, Devfn, &Info); Start(&Info); }
        if (!(Devfn & 7) && !(Pci(Bus, Devfn, 0xC) & 0x800000)) Devfn |= 7;
    }
    Say("graft: %u PCI devices here, %u for this driver\n", Seen, Count);
    door_start(Driver);
    Driver->DriverUnload = Unload;
    return STATUS_SUCCESS;
}
