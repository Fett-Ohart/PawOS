/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Interrupts as messages (MSI). A card can send its interrupt as a message: it writes a number to a
 *              processor. Real PCs need that, because which wire a card has is only known to the PC's ACPI code.
 */
#include <ntifs.h>
#include <stdio.h>
#include <graft/host.h>
#include "message_irq.h"

/*
 * PawOS hands such numbers out to its bus driver through this table.
 * Newer builds want a pointer to a set of processors, older ones the set itself; both only look whether it is empty.
 */
typedef struct { ULONG_PTR Mask; USHORT Group, Reserved[3]; } CPU_SET;
typedef NTSTATUS (NTAPI *TAKE_NUMBER)(PDEVICE_OBJECT Owner, CPU_SET *Cpus, ULONG Count, KINTERRUPT_MODE Mode, BOOLEAN Share, PULONG Vector, PKIRQL Irql, PULONG Entry);
typedef VOID (NTAPI *GIVE_NUMBER)(PDEVICE_OBJECT Owner, ULONG Vector, CPU_SET *Cpus);
extern NTKERNELAPI PVOID HalPrivateDispatchTable[];
#define TAKE ((TAKE_NUMBER)HalPrivateDispatchTable[27])
#define GIVE ((GIVE_NUMBER)HalPrivateDispatchTable[28])
static CPU_SET FirstCpu = { 1 };

static ULONG Get(MESSAGE_IRQ *m, ULONG At)
{
    ULONG v = ~0u;
    return host_pci_space(m->Bus, m->Devfn, At, &v, 4, 0) == 4 ? v : ~0u;
}
static void Set(MESSAGE_IRQ *m, ULONG At, ULONG v) { host_pci_space(m->Bus, m->Devfn, At, &v, 4, 1); }

BOOLEAN MessageIrqStart(MESSAGE_IRQ *m, PDEVICE_OBJECT Owner, ULONG Bus, ULONG Devfn, PKSERVICE_ROUTINE Isr, PVOID Context)
{
    ULONG At, Tries = 48, Head = 0, Vector = 0, Entry = 0;
    NTSTATUS Status;
    KIRQL Irql = 0;
    int Cpu[4];
    char Line[120];

    RtlZeroMemory(m, sizeof(*m));
    m->Bus = Bus;
    m->Devfn = Devfn;
    m->Owner = Owner;
    At = Get(m, 0x34) & 0xFC;
    if (!(Get(m, 4) & 0x100000)) return FALSE;
    for (; At >= 0x40 && Tries--; At = (Head >> 8) & 0xFC) if (((Head = Get(m, At)) & 0xFF) == 5) break;
    if (At < 0x40 || (Head & 0xFF) != 5) return FALSE;

    Status = TAKE && GIVE ? TAKE(Owner, &FirstCpu, 1, Latched, FALSE, &Vector, &Irql, &Entry) : STATUS_NOT_SUPPORTED;
    if (NT_SUCCESS(Status))
    {
        Status = IoConnectInterrupt(&m->Interrupt, Isr, Context, NULL, Vector, Irql, Irql, Latched, FALSE, 1, FALSE);
        if (!NT_SUCCESS(Status)) { m->Interrupt = NULL; GIVE(Owner, Vector, &FirstCpu); }
    }
    if (!NT_SUCCESS(Status))
    {
        _snprintf(Line, sizeof(Line), "graft: no interrupts as messages (%x), using the wire\n", Status);
        host_log(Line);
        return FALSE;
    }

    KeSetSystemAffinityThread(1);
    __cpuid(Cpu, 1); /* the first processor's own number */
    KeRevertToUserAffinityThread();
    Head &= ~0x710000u; /* off, and one message only */
    Set(m, At, Head);
    Set(m, At + 4, 0xFEE00000 | ((ULONG)Cpu[1] >> 24) << 12);
    if (Head & 0x800000) { Set(m, At + 8, 0); Set(m, At + 12, Entry); }
    else Set(m, At + 8, Entry);
    Set(m, 4, (Get(m, 4) & 0xFFFF) | 0x400); /* the wire stays quiet */
    Set(m, At, Head | 0x10000);
    m->At = At;
    m->Vector = Vector;
    _snprintf(Line, sizeof(Line), "graft: interrupts come as messages, number %x to processor %x\n", Entry, (ULONG)Cpu[1] >> 24);
    host_log(Line);
    return TRUE;
}

void MessageIrqStop(MESSAGE_IRQ *m)
{
    if (!m->At) return;
    Set(m, m->At, Get(m, m->At) & ~0x10000u);
    Set(m, 4, Get(m, 4) & 0xFFFF & ~0x400u); /* as we found it */
    IoDisconnectInterrupt(m->Interrupt);
    GIVE(m->Owner, m->Vector, &FirstCpu);
    m->At = 0;
}
