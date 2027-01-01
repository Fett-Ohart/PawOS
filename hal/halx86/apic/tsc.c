/*
 * PROJECT:         ReactOS HAL
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            hal/halx86/apic/tsc.c
 * PURPOSE:         HAL Routines for TSC handling
 * PROGRAMMERS:     Timo Kreuzer (timo.kreuzer@reactos.org)
 */

/* INCLUDES ******************************************************************/

#include <hal.h>
#include "tsc.h"
#include "apicp.h"
#define NDEBUG
#include <debug.h>

LARGE_INTEGER HalpCpuClockFrequency = {{INITIAL_STALL_COUNT * 1000000}};
static BOOLEAN HalpTscCalibrated = FALSE;

/* PRIVATE FUNCTIONS *********************************************************/

/* PIT channel 2, gated through the system control port B (0x61) */
#define SYSTEM_CONTROL_PORT_B   0x61
#define PORTB_TIMER2_GATE       0x01
#define PORTB_SPEAKER_DATA      0x02
#define PORTB_TIMER2_OUTPUT     0x20

/* About 50 ms of PIT counts: long enough for an exact TSC rate */
#define TSC_CALIBRATION_MS      50
#define TSC_CALIBRATION_COUNT   (PIT_FREQUENCY * TSC_CALIBRATION_MS / 1000)
C_ASSERT(TSC_CALIBRATION_COUNT <= 0xFFFF);
#define TSC_CALIBRATION_RUNS    3

/*
 * When to give up on the PIT: 50 ms are 500 million ticks on a 10 GHz processor.
 * This is ten times as much, so that a virtual machine that is held up still passes.
 */
#define TSC_CALIBRATION_TIMEOUT 5000000000ULL

/* No processor that we run on has a TSC slower than this; a PIT that is done sooner isn't there */
#define TSC_MINIMUM_FREQUENCY   100000000ULL

/*
 * Measure the TSC rate against PIT channel 2, by polling it with interrupts
 * disabled. Counting the TSC between a few RTC periodic interrupts instead
 * depends on when those interrupts are delivered: in a virtual machine the
 * ticks raised while interrupts were off arrive bunched up (or late), and the
 * performance counter ran at less than half or nearly twice the real rate.
 *
 * Returns 0 if the PIT doesn't count. Intel's chipsets since Skylake can switch
 * off its clock, and the firmware of many laptops does: the output then stays low
 * forever.
 */
static
ULONG64
HalpMeasureTscWithPit(VOID)
{
    UCHAR PortB;
    ULONG64 Start, End;
    BOOLEAN Done;

    /* Enable the gate of timer 2, with the speaker off */
    PortB = __inbyte(SYSTEM_CONTROL_PORT_B);
    __outbyte(SYSTEM_CONTROL_PORT_B, (PortB & ~PORTB_SPEAKER_DATA) | PORTB_TIMER2_GATE);

    /* Timer 2, low then high byte, mode 0: the output goes high at terminal count */
    __outbyte(TIMER_CONTROL_PORT, 0xB0);
    __outbyte(TIMER_CHANNEL2_DATA_PORT, TSC_CALIBRATION_COUNT & 0xFF);
    Start = __rdtsc();
    __outbyte(TIMER_CHANNEL2_DATA_PORT, TSC_CALIBRATION_COUNT >> 8);

    /* Wait for the count to run out */
    do
    {
        Done = !!(__inbyte(SYSTEM_CONTROL_PORT_B) & PORTB_TIMER2_OUTPUT);
        End = __rdtsc();
    } while (!Done && (End - Start < TSC_CALIBRATION_TIMEOUT));

    /* Restore port B */
    __outbyte(SYSTEM_CONTROL_PORT_B, PortB);

    return Done ? End - Start : 0;
}

/*
 * The TSC rate as the processor itself tells it, or 0 if it doesn't. Only used
 * without a working PIT, which means on Intel's newer processors.
 */
static
ULONG64
HalpGetTscFrequencyFromCpu(VOID)
{
    INT CpuInfo[4];
    ULONG MaxLeaf, Family, Model;
    ULONG64 Crystal;

    __cpuid(CpuInfo, 0);
    MaxLeaf = CpuInfo[0];

    /* "GenuineIntel" only, the others don't fill these in the same way */
    if ((CpuInfo[1] != 0x756E6547) || (CpuInfo[3] != 0x49656E69) || (CpuInfo[2] != 0x6C65746E))
        return 0;

    __cpuid(CpuInfo, 1);
    Family = (CpuInfo[0] >> 8) & 0xF;
    Model = ((CpuInfo[0] >> 4) & 0xF) | ((CpuInfo[0] >> 12) & 0xF0);

    /* Leaf 15h: TSC rate = crystal (ECX) * EBX / EAX */
    if (MaxLeaf >= 0x15)
    {
        __cpuid(CpuInfo, 0x15);
        Crystal = (ULONG)CpuInfo[2];

        /* Skylake, Kaby Lake, Coffee Lake and Comet Lake for PCs leave the crystal out. It has 24 MHz. */
        if ((Crystal == 0) && (Family == 6) &&
            ((Model == 0x4E) || (Model == 0x5E) || (Model == 0x8E) ||
             (Model == 0x9E) || (Model == 0xA5) || (Model == 0xA6)))
        {
            Crystal = 24000000;
        }

        if ((Crystal != 0) && (CpuInfo[0] != 0) && (CpuInfo[1] != 0))
            return Crystal * (ULONG)CpuInfo[1] / (ULONG)CpuInfo[0];
    }

    /* Leaf 16h: the base rate in MHz, which is the TSC rate up to rounding */
    if (MaxLeaf >= 0x16)
    {
        __cpuid(CpuInfo, 0x16);
        return (ULONG64)(CpuInfo[0] & 0xFFFF) * 1000000;
    }

    return 0;
}

VOID
NTAPI
HalpInitializeTsc(VOID)
{
    ULONG_PTR Flags;
    ULONG64 Ticks, MinTicks = ~0ULL;
    ULONG i;

    /* Check if the CPU supports RDTSC */
    if (!(KeGetCurrentPrcb()->FeatureBits & KF_RDTSC))
    {
        KeBugCheck(HAL_INITIALIZATION_FAILED);
    }

    /* Save flags and disable interrupts */
    Flags = __readeflags();
    _disable();

    /* A measurement can only come out too long (the end of the count is
     * noticed late, e.g. when a virtual CPU is held up), so keep the
     * shortest of a few */
    for (i = 0; i < TSC_CALIBRATION_RUNS; i++)
    {
        Ticks = HalpMeasureTscWithPit();
        MinTicks = min(MinTicks, Ticks);

        /* Once is enough to know that the PIT doesn't count */
        if (Ticks == 0)
            break;
    }

    HalpCpuClockFrequency.QuadPart = MinTicks * PIT_FREQUENCY / TSC_CALIBRATION_COUNT;
    if (HalpCpuClockFrequency.QuadPart < TSC_MINIMUM_FREQUENCY)
    {
        HalpCpuClockFrequency.QuadPart = HalpGetTscFrequencyFromCpu();

        /* Nothing known at all: rather stall too long than too short, and start anyway */
        if (HalpCpuClockFrequency.QuadPart < TSC_MINIMUM_FREQUENCY)
            HalpCpuClockFrequency.QuadPart = 4000000000ULL;
    }
    ASSERT(HalpCpuClockFrequency.QuadPart != 0);
    HalpTscCalibrated = TRUE;

    /* Restore flags */
    __writeeflags(Flags);
}

/*
 * Make KeStallExecutionProcessor keep time on the current processor. Called by
 * every processor from HalpInitProcessor, and by the boot processor again in
 * HalInitSystem phase 0. The boot processor measures the TSC on the first
 * call -- polling the PIT needs no interrupts, so this works before the
 * kernel initializes the debugger transport. Every later call, and every
 * other processor, uses that rate: KeQueryPerformanceCounter already treats
 * it as the rate of every processor's TSC. A processor left on
 * INITIAL_STALL_COUNT stalls for a fraction of what was asked, about 1/20 on
 * a 2 GHz TSC.
 */
VOID
NTAPI
HalpCalibrateStallExecution(VOID)
{
    if (!HalpTscCalibrated)
        HalpInitializeTsc();

    KeGetPcr()->StallScaleFactor = (ULONG)(HalpCpuClockFrequency.QuadPart / 1000000);
}

/* PUBLIC FUNCTIONS ***********************************************************/

LARGE_INTEGER
NTAPI
KeQueryPerformanceCounter(
    OUT PLARGE_INTEGER PerformanceFrequency OPTIONAL)
{
    LARGE_INTEGER Result;

    /* Make sure it's calibrated */
    ASSERT(HalpCpuClockFrequency.QuadPart != 0);

    /* Does the caller want the frequency? */
    if (PerformanceFrequency)
    {
        /* Return tsc frequency */
        *PerformanceFrequency = HalpCpuClockFrequency;
    }

    /* Return the current value */
    Result.QuadPart = __rdtsc();
    return Result;
}

VOID
NTAPI
KeStallExecutionProcessor(ULONG MicroSeconds)
{
    ULONG64 StartTime, EndTime;

    /* Get the initial time */
    StartTime = __rdtsc();

    /* Calculate the ending time */
    EndTime = StartTime + KeGetPcr()->StallScaleFactor * MicroSeconds;

    /* Loop until time is elapsed */
    while (__rdtsc() < EndTime);
}

VOID
NTAPI
HalCalibratePerformanceCounter(
    IN volatile PLONG Count,
    IN ULONGLONG NewCount)
{
    UNIMPLEMENTED;
    ASSERT(FALSE);
}

