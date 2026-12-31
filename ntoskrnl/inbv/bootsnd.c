/*
 * PROJECT:     PawOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sound for the full color boot animation
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Plays one sound before there are any drivers, on Intel HD Audio and on
 * Intel's AC'97. Any other sound chip stays silent.
 *
 * The boot must never wait for this. Everything happens in a thread of its own,
 * every wait has a limit, and there are no interrupts: the chip fetches the
 * sound from memory by itself. Between start and end the chip isn't touched,
 * because its real driver may take it over at any time. That driver resets it
 * first, and then the sound ends early.
 *
 * The boot option /NOBOOTSOUND turns it off.
 * The sound is made by media/pawos/boot/make_bootsound.py.
 */

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

#include "bootsnd.h"

#define TAG_SND             'dnSP'
#define SND_RATE            48000
#define SND_FRAME           4           /* Bytes: 16 bits, stereo */
#define SND_MAX_FRAMES      (SND_RATE * 10)
#define SND_LATEST          3000        /* When the chip isn't ready by then (ms), it's too late */

/* Memory that the chip sees, one block: */
#define SND_CORB            0x0000      /* HDA: commands to the codec */
#define SND_RIRB            0x0800      /* HDA: its answers */
#define SND_LIST            0x1000      /* The list of buffers */
#define SND_SILENCE         0x2000
#define SND_SILENCE_SIZE    0x10000
#define SND_SOUND           (SND_SILENCE + SND_SILENCE_SIZE)

/* HD Audio controller */
#define HDA_SIZE            0x1000
#define HDA_GCAP            0x00
#define HDA_GCTL            0x08
#define HDA_STATESTS        0x0E
#define HDA_INTCTL          0x20
#define HDA_CORBLBASE       0x40
#define HDA_CORBUBASE       0x44
#define HDA_CORBWP          0x48
#define HDA_CORBRP          0x4A
#define HDA_CORBCTL         0x4C
#define HDA_CORBSIZE        0x4E
#define HDA_RIRBLBASE       0x50
#define HDA_RIRBUBASE       0x54
#define HDA_RIRBWP          0x58
#define HDA_RINTCNT         0x5A
#define HDA_RIRBCTL         0x5C
#define HDA_RIRBSTS         0x5D
#define HDA_RIRBSIZE        0x5E
#define HDA_STREAM(n)       (0x80 + (n) * 0x20)
#define HDA_SD_CTL          0x00
#define HDA_SD_CBL          0x08
#define HDA_SD_LVI          0x0C
#define HDA_SD_FMT          0x12
#define HDA_SD_BDPL         0x18
#define HDA_SD_BDPU         0x1C
#define HDA_ENTRIES         256
#define HDA_FORMAT          0x0011      /* 48 kHz, 16 bits, stereo */
#define HDA_TAG             1

/* HD Audio codec */
#define HDA_GET(Verb, Data) (0xF0000 | ((Verb) << 8) | (Data))
#define HDA_SET(Verb, Data) (0x70000 | ((Verb) << 8) | (Data))
#define HDA_PARAM(Id)       HDA_GET(0x00, Id)
#define HDA_NO_ANSWER       0xFFFFFFFF
#define HDA_MAX_DEPTH       6
#define HDA_OUTPUT          0           /* Kinds of widgets */
#define HDA_MIXER           2
#define HDA_SELECTOR        3
#define HDA_PIN             4

/* AC'97: the mixer, and the controller */
#define AC_RESET            0x00
#define AC_MASTER           0x02
#define AC_HEADPHONE        0x04
#define AC_PCM_OUT          0x18
#define AC_PO_BDBAR         0x10
#define AC_PO_LVI           0x15
#define AC_PO_CR            0x1B
#define AC_GLOB_CNT         0x2C
#define AC_GLOB_STA         0x30
#define AC_ENTRIES          32
#define AC_ENTRY_FRAMES     0x7FF0

typedef struct _SND_CONTEXT
{
    const UCHAR* Data;
    ULONG Frames;
    PUCHAR Memory;                      /* What the chip sees */
    ULONG Physical;
    SIZE_T Size;
    ULONG Bus;
    PCI_SLOT_NUMBER Slot;
    LARGE_INTEGER GiveUp;

    PUCHAR Hda;                         /* Registers while they are mapped */
    ULONG Stream;
    ULONG Write, Read;
    BOOLEAN Dead;
    ULONG AmpDefault;
    ULONG Outputs;
} SND_CONTEXT, *PSND_CONTEXT;

static const USHORT SndStep[] =
{
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130,
    143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282,
    1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
    9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};
static const CHAR SndMove[] = { -1, -1, -1, -1, 2, 4, 6, 8 };

/* AC'97 controllers that work like Intel's first one (which virtual machines have, too) */
static const USHORT SndIntelAc97[] =
{
    0x2415, 0x2425, 0x2445, 0x2485, 0x24C5, 0x24D5, 0x25A6, 0x266E, 0x2698, 0x27DE, 0x7195
};

/* HELPERS ********************************************************************/

static VOID
SndSleep(ULONG Milliseconds)
{
    LARGE_INTEGER Delay;
    Delay.QuadPart = -10000LL * Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
}

static BOOLEAN
SndTooLate(PSND_CONTEXT Snd)
{
    return KeQueryPerformanceCounter(NULL).QuadPart > Snd->GiveUp.QuadPart;
}

static ULONG
SndPciRead(PSND_CONTEXT Snd, ULONG Offset)
{
    ULONG Value = 0;
    if (HalGetBusDataByOffset(PCIConfiguration, Snd->Bus, Snd->Slot.u.AsULONG, &Value, Offset, sizeof(Value)) != sizeof(Value))
        return 0xFFFFFFFF;
    return Value;
}

/* Lets the chip answer at its addresses and read from memory */
static VOID
SndPciEnable(PSND_CONTEXT Snd, USHORT Bits)
{
    USHORT Command = (USHORT)SndPciRead(Snd, FIELD_OFFSET(PCI_COMMON_CONFIG, Command));
    if ((Command & Bits) == Bits)
        return;
    Command |= Bits;
    HalSetBusDataByOffset(PCIConfiguration, Snd->Bus, Snd->Slot.u.AsULONG, &Command, FIELD_OFFSET(PCI_COMMON_CONFIG, Command), sizeof(Command));
}

/* Unpacks the sound into memory that the chip can read */
static BOOLEAN
SndUnpack(PSND_CONTEXT Snd)
{
    PHYSICAL_ADDRESS Low, High, Any;
    PSHORT Out;
    ULONG i, c;
    LONG Value[2] = {0, 0}, Index[2] = {0, 0};

    Low.QuadPart = Any.QuadPart = 0;
    High.QuadPart = 0xFFFFFFFF;
    Snd->Size = SND_SOUND + Snd->Frames * SND_FRAME;
    Snd->Memory = MmAllocateContiguousMemorySpecifyCache(Snd->Size, Low, High, Any, MmNonCached);
    if (!Snd->Memory)
        return FALSE;
    Snd->Physical = MmGetPhysicalAddress(Snd->Memory).LowPart;
    RtlZeroMemory(Snd->Memory, SND_SOUND);

    Out = (PSHORT)(Snd->Memory + SND_SOUND);
    for (i = 0; i < Snd->Frames; ++i)
    {
        for (c = 0; c < 2; ++c)
        {
            ULONG Code = (Snd->Data[sizeof(ULONG) + i] >> (c * 4)) & 15;
            LONG Step = SndStep[Index[c]], Change = Step >> 3;
            if (Code & 1) Change += Step >> 2;
            if (Code & 2) Change += Step >> 1;
            if (Code & 4) Change += Step;
            Value[c] += (Code & 8) ? -Change : Change;
            Value[c] = min(max(Value[c], -32768), 32767);
            Index[c] = min(max(Index[c] + SndMove[Code & 7], 0), (LONG)RTL_NUMBER_OF(SndStep) - 1);
            *Out++ = (SHORT)Value[c];
        }
    }
    return TRUE;
}

static VOID
SndFree(PSND_CONTEXT Snd)
{
    if (Snd->Memory)
        MmFreeContiguousMemorySpecifyCache(Snd->Memory, Snd->Size, MmNonCached);
    Snd->Memory = NULL;
}

/* HD AUDIO *******************************************************************/

#define HdaRead8(Snd, Reg)          READ_REGISTER_UCHAR((Snd)->Hda + (Reg))
#define HdaRead16(Snd, Reg)         READ_REGISTER_USHORT((PUSHORT)((Snd)->Hda + (Reg)))
#define HdaRead32(Snd, Reg)         READ_REGISTER_ULONG((PULONG)((Snd)->Hda + (Reg)))
#define HdaWrite8(Snd, Reg, Value)  WRITE_REGISTER_UCHAR((Snd)->Hda + (Reg), (UCHAR)(Value))
#define HdaWrite16(Snd, Reg, Value) WRITE_REGISTER_USHORT((PUSHORT)((Snd)->Hda + (Reg)), (USHORT)(Value))
#define HdaWrite32(Snd, Reg, Value) WRITE_REGISTER_ULONG((PULONG)((Snd)->Hda + (Reg)), (ULONG)(Value))

/* Waits up to 50 ms until the bits of a register have a value */
static BOOLEAN
HdaWait(PSND_CONTEXT Snd, ULONG Reg, ULONG Size, ULONG Mask, ULONG Value)
{
    ULONG i, Now;
    for (i = 0; i < 60; ++i)
    {
        Now = (Size == 1) ? HdaRead8(Snd, Reg) : (Size == 2) ? HdaRead16(Snd, Reg) : HdaRead32(Snd, Reg);
        if ((Now & Mask) == Value)
            return TRUE;
        if (i < 10) KeStallExecutionProcessor(10); else SndSleep(1);
    }
    return FALSE;
}

/* Finds the registers, wherever they are now */
static BOOLEAN
HdaMap(PSND_CONTEXT Snd)
{
    PHYSICAL_ADDRESS Address;
    ULONG Low = SndPciRead(Snd, 0x10), High = 0;

    if ((Low & 1) || Low == 0xFFFFFFFF)
        return FALSE;
    if ((Low & 6) == 4)
        High = SndPciRead(Snd, 0x14);
    Address.QuadPart = ((ULONGLONG)High << 32) | (Low & ~0xF);
    if (!Address.QuadPart || !(SndPciRead(Snd, FIELD_OFFSET(PCI_COMMON_CONFIG, Command)) & PCI_ENABLE_MEMORY_SPACE))
        return FALSE;
    Snd->Hda = MmMapIoSpace(Address, HDA_SIZE, MmNonCached);
    return (Snd->Hda != NULL);
}

static VOID
HdaUnmap(PSND_CONTEXT Snd)
{
    if (Snd->Hda)
        MmUnmapIoSpace(Snd->Hda, HDA_SIZE);
    Snd->Hda = NULL;
}

/* Sends a command to the codec and returns the answer */
static ULONG
HdaAsk(PSND_CONTEXT Snd, ULONG Node, ULONG Command)
{
    volatile ULONG* Corb = (volatile ULONG*)(Snd->Memory + SND_CORB);
    volatile ULONG* Rirb = (volatile ULONG*)(Snd->Memory + SND_RIRB);
    ULONG i, Answer, Info;

    if (Snd->Dead || SndTooLate(Snd))
        return HDA_NO_ANSWER;

    Snd->Write = (Snd->Write + 1) & 0xFF;
    Corb[Snd->Write] = Node | Command; /* Node also has the codec's address */
    KeMemoryBarrier();
    HdaWrite16(Snd, HDA_CORBWP, Snd->Write);
    for (i = 0; i < 150; ++i)
    {
        while ((HdaRead16(Snd, HDA_RIRBWP) & 0xFF) != Snd->Read)
        {
            Snd->Read = (Snd->Read + 1) & 0xFF;
            Answer = Rirb[Snd->Read * 2];
            Info = Rirb[Snd->Read * 2 + 1];
            HdaWrite8(Snd, HDA_RIRBSTS, 5);
            if (!(Info & 0x10)) /* Not something it says without being asked */
                return Answer;
        }
        if (i < 100) KeStallExecutionProcessor(10); else SndSleep(1);
    }
    DPRINT1("Boot sound: no answer to %08lx\n", Node | Command);
    Snd->Dead = TRUE;
    return HDA_NO_ANSWER;
}

/* Full volume without boost. Direction is 0x8000 for an output, 0x4000 for an input. */
static VOID
HdaOpen(PSND_CONTEXT Snd, ULONG Node, ULONG Caps, ULONG Direction, ULONG Input)
{
    ULONG Amp = HDA_NO_ANSWER;

    if (!(Caps & ((Direction == 0x8000) ? 4 : 2)))
        return;
    if (Caps & 8)
        Amp = HdaAsk(Snd, Node, HDA_PARAM((Direction == 0x8000) ? 0x12 : 0x0D));
    if (Amp == HDA_NO_ANSWER || !Amp)
        Amp = (Direction == 0x8000) ? Snd->AmpDefault : 0;
    HdaAsk(Snd, Node, 0x30000 | Direction | 0x3000 | (Input << 8) | (Amp & 0x7F));
}

/* Opens the way from a widget back to a converter. FALSE if there is none. */
static BOOLEAN
HdaRoute(PSND_CONTEXT Snd, ULONG Node, ULONG Depth)
{
    ULONG Codec = Node & 0xF0000000, Caps, Kind, Count, i, j, Entry = 0, Bits, Id, Last = 0, Index = 0;
    BOOLEAN Long;

    Caps = HdaAsk(Snd, Node, HDA_PARAM(0x09));
    if (Caps == HDA_NO_ANSWER || (Caps & 0x200)) /* Digital */
        return FALSE;
    Kind = (Caps >> 20) & 15;
    if (Kind == HDA_OUTPUT)
    {
        if (Caps & 0x400)
            HdaAsk(Snd, Node, HDA_SET(0x05, 0));
        HdaOpen(Snd, Node, Caps, 0x8000, 0);
        HdaAsk(Snd, Node, 0x20000 | HDA_FORMAT);
        HdaAsk(Snd, Node, HDA_SET(0x06, HDA_TAG << 4));
        return !Snd->Dead;
    }
    if (Depth == HDA_MAX_DEPTH || !(Caps & 0x100) || (Kind != HDA_MIXER && Kind != HDA_SELECTOR && Kind != HDA_PIN) || (Kind == HDA_PIN && Depth))
        return FALSE;

    Count = HdaAsk(Snd, Node, HDA_PARAM(0x0E));
    if (Count == HDA_NO_ANSWER)
        return FALSE;
    Long = !!(Count & 0x80);
    Count &= 0x7F;
    Bits = Long ? 16 : 8;
    for (i = 0; i < Count; ++i)
    {
        if (!(i % (32 / Bits)))
            Entry = HdaAsk(Snd, Node, HDA_GET(0x02, i));
        if (Entry == HDA_NO_ANSWER)
            return FALSE;
        Id = (Entry >> (i % (32 / Bits) * Bits)) & ((1 << Bits) - 1);
        /* The top bit means: all from the last one up to this one */
        j = Id & ((1 << (Bits - 1)) - 1);
        for (Last = (Id != j && i) ? Last + 1 : j; Last && Last <= j; ++Last, ++Index)
        {
            if (!HdaRoute(Snd, Codec | (Last << 20), Depth + 1))
                continue;
            if (Caps & 0x400)
                HdaAsk(Snd, Node, HDA_SET(0x05, 0));
            if (Kind != HDA_MIXER && Count > 1)
                HdaAsk(Snd, Node, HDA_SET(0x01, Index));
            if (Kind != HDA_PIN)
                HdaOpen(Snd, Node, Caps, 0x4000, (Kind == HDA_MIXER) ? Index : 0);
            HdaOpen(Snd, Node, Caps, 0x8000, 0);
            return !Snd->Dead;
        }
        Last = j;
    }
    return FALSE;
}

/* Opens the loudspeakers, headphones and line outputs of a codec */
static VOID
HdaOpenCodec(PSND_CONTEXT Snd, ULONG Codec)
{
    ULONG Groups, Group, Nodes, Node, First, Last, Pass, Caps, PinCaps, Config, Kind;
    BOOLEAN Headphones = FALSE;

    Codec <<= 28;
    Groups = HdaAsk(Snd, Codec, HDA_PARAM(0x04));
    if (Groups == HDA_NO_ANSWER)
        return;
    First = (Groups >> 16) & 0xFF;
    for (Group = First; Group < First + (Groups & 0xFF); ++Group)
    {
        if ((HdaAsk(Snd, Codec | (Group << 20), HDA_PARAM(0x05)) & 0xFF) != 1) /* Audio */
            continue;
        HdaAsk(Snd, Codec | (Group << 20), HDA_SET(0x05, 0)); /* Wake up */
        SndSleep(1);
        Snd->AmpDefault = HdaAsk(Snd, Codec | (Group << 20), HDA_PARAM(0x12));
        Nodes = HdaAsk(Snd, Codec | (Group << 20), HDA_PARAM(0x04));
        if (Nodes == HDA_NO_ANSWER)
            return;
        Last = ((Nodes >> 16) & 0xFF) + (Nodes & 0xFF);
        /* First look for plugged in headphones, then open everything, but not the speakers next to headphones */
        for (Pass = 0; Pass < 2; ++Pass)
        {
            for (Node = (Nodes >> 16) & 0xFF; Node < Last && !Snd->Dead; ++Node)
            {
                ULONG Pin = Codec | (Node << 20);
                Caps = HdaAsk(Snd, Pin, HDA_PARAM(0x09));
                if (Caps == HDA_NO_ANSWER || ((Caps >> 20) & 15) != HDA_PIN || (Caps & 0x200))
                    continue;
                PinCaps = HdaAsk(Snd, Pin, HDA_PARAM(0x0C));
                Config = HdaAsk(Snd, Pin, HDA_GET(0x1C, 0));
                Kind = (Config >> 20) & 15;
                if (PinCaps == HDA_NO_ANSWER || !(PinCaps & 0x10) || (Config >> 30) == 1 || Kind > 2)
                    continue;
                if (!Pass)
                {
                    if (Kind == 2 && (PinCaps & 6) == 4 && !(Config & 0x100) && (HdaAsk(Snd, Pin, HDA_GET(0x09, 0)) & 0x80000000) && !Snd->Dead)
                        Headphones = TRUE;
                    continue;
                }
                if ((Headphones && Kind == 1) || !HdaRoute(Snd, Pin, 0))
                    continue;
                HdaAsk(Snd, Pin, HDA_SET(0x07, 0x40 | ((Kind == 2 && (PinCaps & 8)) ? 0x80 : 0)));
                if (PinCaps & 0x10000) /* An amplifier outside of the codec */
                    HdaAsk(Snd, Pin, HDA_SET(0x0C, 2));
                ++Snd->Outputs;
            }
        }
    }
}

static BOOLEAN
HdaStart(PSND_CONTEXT Snd)
{
    volatile ULONG* List;
    ULONG i, Cap, Codecs, Stream, Total = 0;

    SndPciEnable(Snd, PCI_ENABLE_MEMORY_SPACE | PCI_ENABLE_BUS_MASTER);
    if (!HdaMap(Snd))
        return FALSE;
    Cap = HdaRead16(Snd, HDA_GCAP);
    if (Cap == 0xFFFF || !(Cap >> 12)) /* Not there, or no outputs */
        return FALSE;
    Snd->Stream = Stream = HDA_STREAM((Cap >> 8) & 15);

    /* Reset it. The codecs then report within 25 frames, about half a millisecond. */
    HdaWrite32(Snd, HDA_GCTL, 0);
    if (!HdaWait(Snd, HDA_GCTL, 4, 1, 0))
        return FALSE;
    SndSleep(1);
    HdaWrite32(Snd, HDA_GCTL, 1);
    if (!HdaWait(Snd, HDA_GCTL, 4, 1, 1))
        return FALSE;
    SndSleep(2);
    Codecs = HdaRead16(Snd, HDA_STATESTS) & 0x7FFF;
    if (!Codecs)
        return FALSE;
    HdaWrite32(Snd, HDA_INTCTL, 0);

    /* The mailbox: 256 commands and answers */
    Snd->Write = Snd->Read = 0;
    HdaWrite8(Snd, HDA_CORBCTL, 0);
    HdaWrite8(Snd, HDA_RIRBCTL, 0);
    HdaWrite32(Snd, HDA_CORBLBASE, Snd->Physical + SND_CORB);
    HdaWrite32(Snd, HDA_CORBUBASE, 0);
    HdaWrite8(Snd, HDA_CORBSIZE, 2);
    HdaWrite16(Snd, HDA_CORBWP, 0);
    HdaWrite16(Snd, HDA_CORBRP, 0x8000);
    HdaWait(Snd, HDA_CORBRP, 2, 0x8000, 0x8000); /* Not every chip shows this bit */
    HdaWrite16(Snd, HDA_CORBRP, 0);
    HdaWait(Snd, HDA_CORBRP, 2, 0x8000, 0);
    HdaWrite32(Snd, HDA_RIRBLBASE, Snd->Physical + SND_RIRB);
    HdaWrite32(Snd, HDA_RIRBUBASE, 0);
    HdaWrite8(Snd, HDA_RIRBSIZE, 2);
    HdaWrite16(Snd, HDA_RIRBWP, 0x8000);
    HdaWrite16(Snd, HDA_RINTCNT, 1);
    HdaWrite8(Snd, HDA_CORBCTL, 2);
    HdaWrite8(Snd, HDA_RIRBCTL, 3); /* Virtual chips need the interrupt bit to go on. HDA_INTCTL keeps the interrupt away. */

    Snd->Outputs = 0;
    Snd->Dead = FALSE;
    for (i = 0; i < 15 && !Snd->Dead; ++i)
        if (Codecs & (1 << i))
            HdaOpenCodec(Snd, i);

    /* From here on the chip must only read our memory, never write it */
    HdaWrite8(Snd, HDA_CORBCTL, 0);
    HdaWrite8(Snd, HDA_RIRBCTL, 0);
    HdaWait(Snd, HDA_RIRBCTL, 1, 2, 0);
    if (Snd->Dead || !Snd->Outputs)
        return FALSE;

    /* The sound, and then more than a minute of silence: this chip plays its list in circles */
    List = (volatile ULONG*)(Snd->Memory + SND_LIST);
    for (i = 0; i < HDA_ENTRIES; ++i)
    {
        ULONG Length = i ? SND_SILENCE_SIZE : Snd->Frames * SND_FRAME;
        List[i * 4] = Snd->Physical + (i ? SND_SILENCE : SND_SOUND);
        List[i * 4 + 1] = 0;
        List[i * 4 + 2] = Length;
        List[i * 4 + 3] = 0;
        Total += Length;
    }
    HdaWrite8(Snd, Stream + HDA_SD_CTL, 1);
    HdaWait(Snd, Stream + HDA_SD_CTL, 1, 1, 1);
    HdaWrite8(Snd, Stream + HDA_SD_CTL, 0);
    if (!HdaWait(Snd, Stream + HDA_SD_CTL, 1, 1, 0))
        return FALSE;
    HdaWrite8(Snd, Stream + HDA_SD_CTL + 2, HDA_TAG << 4);
    HdaWrite32(Snd, Stream + HDA_SD_CBL, Total);
    HdaWrite16(Snd, Stream + HDA_SD_LVI, HDA_ENTRIES - 1);
    HdaWrite16(Snd, Stream + HDA_SD_FMT, HDA_FORMAT);
    HdaWrite32(Snd, Stream + HDA_SD_BDPL, Snd->Physical + SND_LIST);
    HdaWrite32(Snd, Stream + HDA_SD_BDPU, 0);
    KeMemoryBarrier();
    HdaWrite8(Snd, Stream + HDA_SD_CTL, 2);
    return TRUE;
}

/* TRUE when the chip surely doesn't use our memory any more */
static BOOLEAN
HdaStop(PSND_CONTEXT Snd)
{
    BOOLEAN Stopped = FALSE;

    if (!Snd->Hda && !HdaMap(Snd))
        return FALSE;
    if (HdaRead16(Snd, HDA_GCAP) != 0xFFFF)
    {
        /* Is it still playing our list, or has its driver taken over? */
        if (HdaRead32(Snd, Snd->Stream + HDA_SD_BDPL) == Snd->Physical + SND_LIST)
        {
            HdaWrite8(Snd, Snd->Stream + HDA_SD_CTL, 0);
            Stopped = HdaWait(Snd, Snd->Stream + HDA_SD_CTL, 1, 2, 0);
        }
        else
            Stopped = TRUE;
    }
    HdaUnmap(Snd);
    return Stopped;
}

/* AC'97 **********************************************************************/

#define AcPort(Base, Reg)   ((PUCHAR)(ULONG_PTR)((Base) + (Reg)))

static ULONG
AcBase(PSND_CONTEXT Snd, ULONG Offset)
{
    ULONG Base = SndPciRead(Snd, Offset);
    if (!(Base & 1) || Base == 0xFFFFFFFF || !(SndPciRead(Snd, FIELD_OFFSET(PCI_COMMON_CONFIG, Command)) & PCI_ENABLE_IO_SPACE))
        return 0;
    return Base & 0xFFFC;
}

static BOOLEAN
AcStart(PSND_CONTEXT Snd)
{
    ULONG Mixer, Port, i, Left = Snd->Frames;
    volatile ULONG* List = (volatile ULONG*)(Snd->Memory + SND_LIST);

    SndPciEnable(Snd, PCI_ENABLE_IO_SPACE | PCI_ENABLE_BUS_MASTER);
    Mixer = AcBase(Snd, 0x10);
    Port = AcBase(Snd, 0x14);
    if (!Mixer || !Port)
        return FALSE;

    /* Out of the reset, and wait for the codec */
    WRITE_PORT_ULONG((PULONG)AcPort(Port, AC_GLOB_CNT), 2);
    for (i = 0; !(READ_PORT_ULONG((PULONG)AcPort(Port, AC_GLOB_STA)) & 0x100); ++i)
    {
        if (i == 100 || SndTooLate(Snd))
            return FALSE;
        SndSleep(5);
    }
    WRITE_PORT_USHORT((PUSHORT)AcPort(Mixer, AC_RESET), 0);
    SndSleep(1);
    WRITE_PORT_USHORT((PUSHORT)AcPort(Mixer, AC_MASTER), 0);
    WRITE_PORT_USHORT((PUSHORT)AcPort(Mixer, AC_HEADPHONE), 0);
    WRITE_PORT_USHORT((PUSHORT)AcPort(Mixer, AC_PCM_OUT), 0x0808);

    WRITE_PORT_UCHAR(AcPort(Port, AC_PO_CR), 2);
    for (i = 0; READ_PORT_UCHAR(AcPort(Port, AC_PO_CR)) & 2; ++i)
    {
        if (i == 50)
            return FALSE;
        SndSleep(1);
    }

    /* This chip stops by itself at the end of the list */
    for (i = 0; i < AC_ENTRIES && Left; ++i)
    {
        ULONG Frames = min(Left, AC_ENTRY_FRAMES);
        List[i * 2] = Snd->Physical + SND_SOUND + (Snd->Frames - Left) * SND_FRAME;
        List[i * 2 + 1] = Frames * 2;
        Left -= Frames;
    }
    KeMemoryBarrier();
    WRITE_PORT_ULONG((PULONG)AcPort(Port, AC_PO_BDBAR), Snd->Physical + SND_LIST);
    WRITE_PORT_UCHAR(AcPort(Port, AC_PO_LVI), (UCHAR)(i - 1));
    WRITE_PORT_UCHAR(AcPort(Port, AC_PO_CR), 1);
    return TRUE;
}

static BOOLEAN
AcStop(PSND_CONTEXT Snd)
{
    ULONG Port = AcBase(Snd, 0x14);

    if (!Port)
        return FALSE;
    if (READ_PORT_ULONG((PULONG)AcPort(Port, AC_PO_BDBAR)) == Snd->Physical + SND_LIST)
        WRITE_PORT_UCHAR(AcPort(Port, AC_PO_CR), 0);
    return TRUE;
}

/* THREAD *********************************************************************/

static BOOLEAN
SndIsIntelAc97(ULONG Id)
{
    ULONG i;
    if ((Id & 0xFFFF) != 0x8086)
        return FALSE;
    for (i = 0; i < RTL_NUMBER_OF(SndIntelAc97); ++i)
        if (SndIntelAc97[i] == (Id >> 16))
            return TRUE;
    return FALSE;
}

/* Tries the chip at the current place. FALSE to look for another one. */
static BOOLEAN
SndPlay(PSND_CONTEXT Snd)
{
    ULONG Id = SndPciRead(Snd, 0), Class = SndPciRead(Snd, 8) >> 16;
    BOOLEAN Hda = (Class == 0x0403), Playing, Stopped;

    if (!Hda && !(Class == 0x0401 && SndIsIntelAc97(Id)))
        return FALSE;
    if (!Snd->Memory && !SndUnpack(Snd))
        return TRUE;

    Playing = Hda ? HdaStart(Snd) : AcStart(Snd);
    DPRINT1("Boot sound: %s %08lx at %lu.%lu.%lu, %lu outputs\n", Playing ? "playing on" : "can't use", Id,
            Snd->Bus, Snd->Slot.u.bits.DeviceNumber, Snd->Slot.u.bits.FunctionNumber, Hda ? Snd->Outputs : 1);
    if (!Playing)
    {
        /* Leave it in reset, so that it surely forgets our memory */
        if (Snd->Hda)
        {
            HdaWrite32(Snd, HDA_GCTL, 0);
            HdaWait(Snd, HDA_GCTL, 4, 1, 0);
        }
        HdaUnmap(Snd);
        return FALSE;
    }

    HdaUnmap(Snd);
    SndSleep(Snd->Frames / (SND_RATE / 1000) + 500);
    Stopped = Hda ? HdaStop(Snd) : AcStop(Snd);
    DPRINT1("Boot sound: %s\n", Stopped ? "done" : "chip is gone");
    if (!Stopped)
        Snd->Memory = NULL; /* Rather lose this memory than have the chip read what comes there next */
    return TRUE;
}

static VOID
NTAPI
SndThread(
    _In_ PVOID Context)
{
    PSND_CONTEXT Snd = Context;
    LARGE_INTEGER Frequency;
    ULONG Device, Function, Header;
    BOOLEAN Done = FALSE;

    Snd->GiveUp = KeQueryPerformanceCounter(&Frequency);
    Snd->GiveUp.QuadPart += Frequency.QuadPart * SND_LATEST / 1000;

    for (Snd->Bus = 0; Snd->Bus < 256 && !Done && !SndTooLate(Snd); ++Snd->Bus)
    {
        for (Device = 0; Device < PCI_MAX_DEVICES && !Done; ++Device)
        {
            for (Function = 0; Function < PCI_MAX_FUNCTION && !Done; ++Function)
            {
                Snd->Slot.u.AsULONG = 0;
                Snd->Slot.u.bits.DeviceNumber = Device;
                Snd->Slot.u.bits.FunctionNumber = Function;
                if ((SndPciRead(Snd, 0) & 0xFFFF) != 0xFFFF)
                    Done = SndPlay(Snd);
                else if (!Function)
                    break;
                if (!Function)
                {
                    Header = SndPciRead(Snd, 0x0C);
                    if (!(Header & 0x800000)) /* It has only one function */
                        break;
                }
            }
        }
    }

    SndFree(Snd);
    ExFreePoolWithTag(Snd, TAG_SND);

    /* Without a sound chip this is over at once, and other processors may still
     * be setting up what a thread needs to end (LPC lock, reaper) */
    while (ExpInitializationPhase < 2)
        SndSleep(100);

    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* PUBLIC *********************************************************************/

CODE_SEG("INIT")
VOID
SndBegin(
    _In_opt_ PVOID Data)
{
    PSND_CONTEXT Snd;
    HANDLE ThreadHandle;

    if (!Data)
        return;
    if (KeLoaderBlock && KeLoaderBlock->LoadOptions && strstr(KeLoaderBlock->LoadOptions, "NOBOOTSOUND"))
        return;

    Snd = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Snd), TAG_SND);
    if (!Snd)
        return;
    RtlZeroMemory(Snd, sizeof(*Snd));
    Snd->Data = Data;
    Snd->Frames = min(*(PULONG)Data, SND_MAX_FRAMES);
    if (!NT_SUCCESS(PsCreateSystemThread(&ThreadHandle, 0, NULL, NULL, NULL, SndThread, Snd)))
    {
        ExFreePoolWithTag(Snd, TAG_SND);
        return;
    }
    ObCloseHandle(ThreadHandle, KernelMode);
}
