/* message_irq.c: a card's interrupt as a message instead of a wire (MSI). PASSIVE_LEVEL. */
#pragma once
typedef struct { ULONG Bus, Devfn, At, Vector; PKINTERRUPT Interrupt; PDEVICE_OBJECT Owner; } MESSAGE_IRQ; /* At: where the card keeps its message settings, 0 if off */
BOOLEAN MessageIrqStart(MESSAGE_IRQ *m, PDEVICE_OBJECT Owner, ULONG Bus, ULONG Devfn, PKSERVICE_ROUTINE Isr, PVOID Context); /* FALSE: the card or this PawOS can't, take the wire */
void MessageIrqStop(MESSAGE_IRQ *m);
