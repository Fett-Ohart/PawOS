/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     A card's interrupt, for every frame that starts a Linux driver on NT
 */

#include <ntifs.h>
#include <stdio.h>
#include <graft/host.h>
#include "message_irq.h"

/* Interrupt: the wire, if it uses one. Dev: where the frame keeps Linux's device, empty until the card runs */
typedef struct { void **Dev; PKINTERRUPT Interrupt; KDPC Dpc; MESSAGE_IRQ Message; } WIRE;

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
    KeInitializeDpc(&Card->Dpc, Dpc, Card);
    if (MessageIrqStart(&Card->Message, owner, Info->bus, Info->devfn, Isr, Card)) { Info->msi = 1; if (!Info->irq || Info->irq == 0xFF) Info->irq = 200 + number; }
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
    WIRE *Card = irq;
    if (!Card) return;
    MessageIrqStop(&Card->Message);
    if (Card->Interrupt) IoDisconnectInterrupt(Card->Interrupt);
    KeFlushQueuedDpcs();
    ExFreePoolWithTag(irq, 'tfrG');
}

/* A miniport doesn't get to see its own device object. The driver object knows it */
void *host_first_device(void *driver) { return ((PDRIVER_OBJECT)driver)->DeviceObject; }
