/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         stubs
 * PROGRAMMERS:     Timo Kreuzer (timo.kreuzer@reactos.org)
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>

#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

ULONG ProcessCount;
SIZE_T KeXStateLength = sizeof(XSAVE_FORMAT);

PVOID
KiSwitchKernelStackHelper(
    LONG_PTR StackOffset,
    PVOID OldStackBase);

/*
 * Kernel stack layout (example pointers):
 * 0xFFFFFC0F'2D008000 KTHREAD::StackBase
 *    [XSAVE_AREA size == KeXStateLength = 0x440]
 * 0xFFFFFC0F'2D007BC0 KTHREAD::StateSaveArea _XSAVE_FORMAT
 * 0xFFFFFC0F'2D007B90 KTHREAD::InitialStack
 *    [0x190 bytes KTRAP_FRAME]
 * 0xFFFFFC0F'2D007A00 KTHREAD::TrapFrame
 *    [KSTART_FRAME] or ...
 *    [KSWITCH_FRAME]
 * 0xFFFFFC0F'2D007230 KTHREAD::KernelStack
 */

PVOID
NTAPI
KiSwitchKernelStack(PVOID StackBase, PVOID StackLimit)
{
    PKTHREAD CurrentThread;
    PVOID OldStackBase;
    LONG_PTR StackOffset;
    SIZE_T StackSize;
    PKIPCR Pcr;
    ULONG Eflags;

    /* Get the current thread */
    CurrentThread = KeGetCurrentThread();

    /* Save the old stack base */
    OldStackBase = CurrentThread->StackBase;

    /* Get the size of the current stack */
    StackSize = (ULONG_PTR)CurrentThread->StackBase - CurrentThread->StackLimit;
    ASSERT(StackSize <= (ULONG_PTR)StackBase - (ULONG_PTR)StackLimit);

    /* Copy the current stack contents to the new stack */
    RtlCopyMemory((PUCHAR)StackBase - StackSize,
                  (PVOID)CurrentThread->StackLimit,
                  StackSize);

    /* Calculate the offset between the old and the new stack */
    StackOffset = (PUCHAR)StackBase - (PUCHAR)CurrentThread->StackBase;

    /* Disable interrupts while messing with the stack */
    Eflags = __readeflags();
    _disable();

    /* Set the new trap frame */
    CurrentThread->TrapFrame = (PKTRAP_FRAME)Add2Ptr(CurrentThread->TrapFrame,
                                                     StackOffset);

    /* Set the new initial stack */
    CurrentThread->InitialStack = Add2Ptr(CurrentThread->InitialStack,
                                          StackOffset);

    /* Switch StateSaveArea */
    CurrentThread->StateSaveArea = Add2Ptr(CurrentThread->StateSaveArea,
                                           StackOffset);

    /* Set the new stack limits */
    CurrentThread->StackBase = StackBase;
    CurrentThread->StackLimit = (ULONG_PTR)StackLimit;
    CurrentThread->LargeStack = TRUE;

    /* Adjust RspBase in the PCR */
    Pcr = (PKIPCR)KeGetPcr();
    Pcr->Prcb.RspBase += StackOffset;

    /* Adjust Rsp0 in the TSS */
    Pcr->TssBase->Rsp0 += StackOffset;

    /* Restore interrupts */
    __writeeflags(Eflags);

    return OldStackBase;
}

DECLSPEC_NORETURN
VOID
KiIdleLoop(VOID)
{
    PKPRCB Prcb = KeGetCurrentPrcb();
    PKTHREAD OldThread, NewThread;
#ifdef CONFIG_SMP
    BOOLEAN Search = TRUE;
#endif

    /* Now loop forever */
    while (TRUE)
    {
        /* Start of the idle loop: disable interrupts */
        _enable();
        YieldProcessor();
        YieldProcessor();
        _disable();

        /* Check for pending timers, pending DPCs, or pending ready threads */
        if ((Prcb->DpcData[0].DpcQueueDepth) ||
            (Prcb->TimerRequest) ||
            (Prcb->DeferredReadyListHead.Next))
        {
            /* Quiesce the DPC software interrupt */
            HalClearSoftwareInterrupt(DISPATCH_LEVEL);

            /* Handle it */
            KiRetireDpcList(Prcb);
        }

        /* Check if a new thread is scheduled for execution, or one is ready.
         * A thread ready on a busy processor runs here too: look for one
         * once each time the processor wakes up, not over and over while the
         * only ones there may not run here. */
        if ((Prcb->NextThread) || (Prcb->ReadySummary)
#ifdef CONFIG_SMP
            || (Search && KiIsThreadReadyElsewhere(Prcb))
#endif
           )
        {
#ifdef CONFIG_SMP
            Search = FALSE;
#endif

            /* Enable interrupts */
            _enable();

#ifdef CONFIG_SMP
            /* Do the swap at SYNCH_LEVEL */
            KfRaiseIrql(SYNCH_LEVEL);
#endif

            /* Take the next thread under the PRCB lock: other processors
             * replace it, or ready it elsewhere, under that lock while it is
             * on standby (KiUpdateEffectiveAffinityThread,
             * KiSetPriorityThread, KiDeferredReadyThread), and a thread taken
             * here without it runs on two processors */
            KiAcquirePrcbLock(Prcb);
            OldThread = Prcb->CurrentThread;
            NewThread = KiIdleTakeNextThread(Prcb);
            if (NewThread)
            {
                KiReleasePrcbLock(Prcb);

                /* Switch away from the idle thread */
                KiSwapContext(APC_LEVEL, OldThread);
            }
            else
            {
                KiReleasePrcbLock(Prcb);
#ifdef CONFIG_SMP
                /* A thread elsewhere is about to be switched out: look again */
                Search = KiStealPending(Prcb);
#endif
            }

#ifdef CONFIG_SMP
            /* Go back to DISPATCH_LEVEL */
            KeLowerIrql(DISPATCH_LEVEL);
#endif
        }
        else
        {
#ifdef CONFIG_SMP
            /*
             * The idle loop runs at DISPATCH_LEVEL, which masks the
             * DISPATCH_VECTOR reschedule IPI another processor sends (via
             * KiIpiSend/IPI_DPC) when it readies a thread for us: at CR8 ==
             * DISPATCH_LEVEL that vector's priority class is not greater than
             * the processor priority, so the local APIC holds it pending and
             * the halt is never woken by it -- only the periodic clock tick
             * frees us, adding up to a full tick (~15 ms) of latency to every
             * cross-processor wakeup. Drop to APC_LEVEL across the halt so the
             * DISPATCH_VECTOR is deliverable (it still masks APC and below).
             * A wakeup IPI made pending while interrupts were disabled here is
             * delivered by the sti;hlt in the HAL idle routine. APC_LEVEL is
             * restored to DISPATCH_LEVEL before the next loop iteration touches
             * scheduler state. KiDpcInterruptHandler recognises the idle thread
             * and leaves NextThread set for the switch below rather than
             * enqueueing the idle thread itself. */
            KeLowerIrql(APC_LEVEL);

            /* Continue staying idle. Note the HAL returns with interrupts on */
            Prcb->PowerState.IdleFunction(&Prcb->PowerState);

            /* Back to DISPATCH_LEVEL before re-checking the scheduler state */
            KfRaiseIrql(DISPATCH_LEVEL);

            /* Look at the other processors again */
            Search = TRUE;
#else
            /* Continue staying idle. Note the HAL returns with interrupts on */
            Prcb->PowerState.IdleFunction(&Prcb->PowerState);
#endif
        }
    }
}

VOID
NTAPI
KiSwapProcess(IN PKPROCESS NewProcess,
              IN PKPROCESS OldProcess)
{
    PKIPCR Pcr = (PKIPCR)KeGetPcr();

#ifdef CONFIG_SMP
    /* Update active processor mask */
    InterlockedXor64((PLONG64)&NewProcess->ActiveProcessors, Pcr->Prcb.SetMember);
    InterlockedXor64((PLONG64)&OldProcess->ActiveProcessors, Pcr->Prcb.SetMember);
#endif

    /* Update CR3 */
    __writecr3(NewProcess->DirectoryTableBase[0]);

    /* Update IOPM offset */
    Pcr->TssBase->IoMapBase = NewProcess->IopmOffset;
}

NTSTATUS
NTAPI
NtSetLdtEntries(ULONG Selector1, LDT_ENTRY LdtEntry1, ULONG Selector2, LDT_ENTRY LdtEntry2)
{
    UNIMPLEMENTED;
    __debugbreak();
    return STATUS_UNSUCCESSFUL;
}

NTSTATUS
NTAPI
NtVdmControl(IN ULONG ControlCode,
             IN PVOID ControlData)
{
    /* Not supported */
    return STATUS_NOT_IMPLEMENTED;
}
