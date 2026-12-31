/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     A card's interrupt, for every frame that starts a Linux driver on NT
 */

#include <ntifs.h>
#include <stdio.h>
#include <graft/host.h>

/* Msi: where the card keeps its message settings, 0 if it uses a wire. Dev: where the frame keeps Linux's device, empty until the card runs */
typedef struct { void **Dev; PDEVICE_OBJECT Owner; PKINTERRUPT Interrupt; KDPC Dpc; ULONG Bus, Devfn, Msi, Vector; } WIRE;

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

static ULONG Pci(ULONG Bus, ULONG Devfn, ULONG At)
{
    ULONG v = ~0u;
    if (host_pci_space(Bus, Devfn, At, &v, 4, 0) != 4) return ~0u;
    return v;
}
static void PciSet(ULONG Bus, ULONG Devfn, ULONG At, ULONG v) { host_pci_space(Bus, Devfn, At, &v, 4, 1); }

static VOID NTAPI Dpc(PKDPC d, PVOID Context, PVOID a, PVOID b)
{
    WIRE *Card = Context;
    kpi_irq_work(*Card->Dev);
}

static BOOLEAN NTAPI Isr(PKINTERRUPT i, PVOID Context)
{
    WIRE *Card = Context;
    if (!*Card->Dev || !kpi_irq_quiet(*Card->Dev)) return FALSE;
    KeInsertQueueDpc(&Card->Dpc, NULL, NULL);
    return TRUE;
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

static BOOLEAN StartMessages(WIRE *Card)
{
    ULONG At = Pci(Card->Bus, Card->Devfn, 0x34) & 0xFC, Tries = 48, Head = 0, Vector = 0, Entry = 0;
    NTSTATUS Status;
    KIRQL Irql = 0;
    int Cpu[4];

    if (!(Pci(Card->Bus, Card->Devfn, 4) & 0x100000)) return FALSE;
    for (; At >= 0x40 && Tries--; At = (Head >> 8) & 0xFC) if (((Head = Pci(Card->Bus, Card->Devfn, At)) & 0xFF) == 5) break;
    if (At < 0x40 || (Head & 0xFF) != 5) return FALSE;

    Status = TAKE && GIVE ? TAKE(Card->Owner, &FirstCpu, 1, Latched, FALSE, &Vector, &Irql, &Entry) : STATUS_NOT_SUPPORTED;
    if (NT_SUCCESS(Status))
    {
        Status = IoConnectInterrupt(&Card->Interrupt, Isr, Card, NULL, Vector, Irql, Irql, Latched, FALSE, 1, FALSE);
        if (!NT_SUCCESS(Status)) { Card->Interrupt = NULL; GIVE(Card->Owner, Vector, &FirstCpu); }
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

static void StopInterrupt(WIRE *Card)
{
    if (Card->Msi) PciSet(Card->Bus, Card->Devfn, Card->Msi, Pci(Card->Bus, Card->Devfn, Card->Msi) & ~0x10000u);
    if (Card->Interrupt) IoDisconnectInterrupt(Card->Interrupt);
    if (Card->Msi) GIVE(Card->Owner, Card->Vector, &FirstCpu);
    KeFlushQueuedDpcs();
    Card->Interrupt = NULL;
    Card->Msi = 0;
}

/* Tells Linux in Info how the interrupt comes. owner: the driver's own device object. Always gives something back unless memory is out */
void *host_irq_start(void *owner, struct kpi_pci_info *Info, int number, void **dev)
{
    WIRE *Card = ExAllocatePoolWithTag(NonPagedPool, sizeof(WIRE), 'tfrG');
    KIRQL Irql;
    KAFFINITY Affinity;
    ULONG Vector;

    if (!Card) { Info->irq = 0; return NULL; }
    RtlZeroMemory(Card, sizeof(*Card));
    Card->Dev = dev;
    Card->Owner = owner;
    KeInitializeDpc(&Card->Dpc, Dpc, Card);
    Card->Bus = Info->bus;
    Card->Devfn = Info->devfn;
    if (StartMessages(Card)) { Info->msi = 1; if (!Info->irq || Info->irq == 0xFF) Info->irq = 200 + number; }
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
    return Card;
}

void host_irq_stop(void *irq)
{
    if (!irq) return;
    StopInterrupt(irq);
    ExFreePoolWithTag(irq, 'tfrG');
}

/* A miniport doesn't get to see its own device object. The driver object knows it */
void *host_first_device(void *driver) { return ((PDRIVER_OBJECT)driver)->DeviceObject; }
