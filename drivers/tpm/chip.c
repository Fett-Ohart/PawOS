/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     TPM 2.0 driver: the two ways of talking to the chip
 *
 * Written after the TCG's "PC Client Platform TPM Profile". What real chips do differently
 * was learned from Linux (drivers/char/tpm, GPL-2.0).
 *
 * No interrupts: most PCs describe them wrongly, and nobody asks a TPM often.
 */

#include "pawtpm.h"
#define NDEBUG
#include <debug.h>

/* Registers, "TIS" */
#define TIS_ACCESS          0x00
#define  ACCESS_VALID       0x80
#define  ACCESS_OURS        0x20
#define  ACCESS_REQUEST     0x02
#define TIS_INT_ENABLE      0x08
#define TIS_STATUS          0x18
#define  STATUS_VALID       0x80
#define  STATUS_READY       0x40
#define  STATUS_GO          0x20
#define  STATUS_DATA        0x10
#define  STATUS_EXPECT      0x08
#define TIS_BURST           0x19
#define TIS_STATUS_HIGH     0x1B
#define  STATUS_CANCEL      0x01
#define TIS_FIFO            0x24
#define TIS_ID              0xF00

/* Command buffer, "CRB": the head (who uses it), and the control area the table points at */
#define HEAD_SIZE           0x40
#define HEAD_STATE          0x00
#define  STATE_ASSIGNED     0x02
#define  STATE_VALID        0x80
#define HEAD_CONTROL        0x08
#define  CONTROL_REQUEST    0x01
#define  CONTROL_LEAVE      0x02

#define CONTROL_SIZE        0x30
#define CRB_REQUEST         0x00
#define  REQUEST_READY      0x01
#define  REQUEST_IDLE       0x02
#define CRB_STATUS          0x04
#define  CRB_BROKEN         0x01
#define CRB_CANCEL          0x08
#define CRB_START           0x0C
#define CRB_INT_ENABLE      0x10
#define CRB_COMMAND_SIZE    0x18
#define CRB_COMMAND_LOW     0x1C
#define CRB_COMMAND_HIGH    0x20
#define CRB_ANSWER_SIZE     0x24
#define CRB_ANSWER_LOW      0x28
#define CRB_ANSWER_HIGH     0x2C

#define SHORT_WAIT          2000    /* ms, for everything that isn't a command */
#define LONG_WAIT           180000  /* making an RSA key can take a slow chip more than a minute */

#include <pshpack1.h>
typedef struct _TPM2_TABLE
{
    UCHAR     Header[36];
    USHORT    Class;
    USHORT    Reserved;
    ULONGLONG ControlAddress;
    ULONG     StartMethod;
} TPM2_TABLE;
#include <poppack.h>

static ULONG Read(PUCHAR Base, ULONG Register)
{
    return READ_REGISTER_ULONG((PULONG)(Base + Register));
}

static VOID Write(PUCHAR Base, ULONG Register, ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Base + Register), Value);
}

static UCHAR ReadByte(PUCHAR Base, ULONG Register)
{
    return READ_REGISTER_UCHAR(Base + Register);
}

static VOID WriteByte(PUCHAR Base, ULONG Register, UCHAR Value)
{
    WRITE_REGISTER_UCHAR(Base + Register, Value);
}

/*
 * Waits until (register & Mask) == Value. The quick things are over at once, for the others
 * the processor goes to somebody else meanwhile.
 */
static NTSTATUS Wait(PUCHAR Base, ULONG Register, BOOLEAN Byte, ULONG Mask, ULONG Value, ULONG Milliseconds, LONG *Cancel)
{
    LONGLONG End = (LONGLONG)KeQueryInterruptTime() + 10000LL * Milliseconds;
    LARGE_INTEGER Delay;
    ULONG Now, Try;
    BOOLEAN Late;

    Delay.QuadPart = -10000;
    for (Try = 0;; Try++)
    {
        Late = (LONGLONG)KeQueryInterruptTime() > End;
        Now = Byte ? ReadByte(Base, Register) : Read(Base, Register);
        /* A chip that is gone reads as all ones */
        if ((Now & Mask) == Value && Now != (Byte ? 0xFFu : 0xFFFFFFFFu))
            return STATUS_SUCCESS;
        if (Late)
            return STATUS_IO_TIMEOUT;
        if (Cancel && *Cancel)
            return STATUS_CANCELLED;

        if (Try < 40)
            KeStallExecutionProcessor(25);
        else
            KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    }
}

/* TIS *******************************************************************/

static NTSTATUS TisTake(PTPM_EXTENSION Ext)
{
    WriteByte(Ext->Base, TIS_ACCESS, ACCESS_REQUEST);
    return Wait(Ext->Base, TIS_ACCESS, TRUE, ACCESS_VALID | ACCESS_OURS, ACCESS_VALID | ACCESS_OURS, SHORT_WAIT, NULL);
}

static VOID TisLeave(PTPM_EXTENSION Ext)
{
    WriteByte(Ext->Base, TIS_STATUS, STATUS_READY);
    WriteByte(Ext->Base, TIS_ACCESS, ACCESS_OURS);
}

/* How many bytes the chip takes or gives without a pause */
static ULONG TisBurst(PTPM_EXTENSION Ext)
{
    LONGLONG End = (LONGLONG)KeQueryInterruptTime() + 10000LL * SHORT_WAIT;
    ULONG Burst;

    do
    {
        Burst = ReadByte(Ext->Base, TIS_BURST) | ((ULONG)ReadByte(Ext->Base, TIS_BURST + 1) << 8);
        if (Burst && Burst != 0xFFFF)
            return Burst;
        KeStallExecutionProcessor(25);
    } while ((LONGLONG)KeQueryInterruptTime() < End);

    return 0;
}

static NTSTATUS TisSend(PTPM_EXTENSION Ext, const UCHAR *Buffer, ULONG Length)
{
    ULONG Sent = 0, Burst;
    NTSTATUS Status;

    WriteByte(Ext->Base, TIS_STATUS, STATUS_READY);
    Status = Wait(Ext->Base, TIS_STATUS, TRUE, STATUS_READY, STATUS_READY, SHORT_WAIT, NULL);

    /* All but the last byte: after that one the chip must want no more */
    while (NT_SUCCESS(Status) && Sent < Length - 1)
    {
        Burst = TisBurst(Ext);
        if (!Burst)
            return STATUS_IO_TIMEOUT;
        for (; Burst && Sent < Length - 1; Burst--)
            WriteByte(Ext->Base, TIS_FIFO, Buffer[Sent++]);
        Status = Wait(Ext->Base, TIS_STATUS, TRUE, STATUS_VALID | STATUS_EXPECT, STATUS_VALID | STATUS_EXPECT, SHORT_WAIT, NULL);
    }
    if (!NT_SUCCESS(Status))
        return Status;

    if (!TisBurst(Ext))
        return STATUS_IO_TIMEOUT;
    WriteByte(Ext->Base, TIS_FIFO, Buffer[Sent]);
    Status = Wait(Ext->Base, TIS_STATUS, TRUE, STATUS_VALID | STATUS_EXPECT, STATUS_VALID, SHORT_WAIT, NULL);
    if (NT_SUCCESS(Status))
        WriteByte(Ext->Base, TIS_STATUS, STATUS_GO);
    return Status;
}

static NTSTATUS TisRead(PTPM_EXTENSION Ext, PUCHAR Buffer, ULONG Length)
{
    ULONG Burst;
    NTSTATUS Status;

    while (Length)
    {
        Status = Wait(Ext->Base, TIS_STATUS, TRUE, STATUS_VALID | STATUS_DATA, STATUS_VALID | STATUS_DATA, SHORT_WAIT, NULL);
        if (!NT_SUCCESS(Status))
            return Status;
        Burst = TisBurst(Ext);
        if (!Burst)
            return STATUS_IO_TIMEOUT;
        for (; Burst && Length; Burst--, Length--)
            *Buffer++ = ReadByte(Ext->Base, TIS_FIFO);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS TisCommand(PTPM_EXTENSION Ext, PUCHAR Buffer, ULONG Length, PULONG AnswerLength, LONG *Cancel)
{
    NTSTATUS Status;
    ULONG Size;

    Status = TisTake(Ext);
    if (NT_SUCCESS(Status))
        Status = TisSend(Ext, Buffer, Length);
    if (NT_SUCCESS(Status))
    {
        Status = Wait(Ext->Base, TIS_STATUS, TRUE, STATUS_VALID | STATUS_DATA, STATUS_VALID | STATUS_DATA, LONG_WAIT, Cancel);
        if (Status == STATUS_CANCELLED || Status == STATUS_IO_TIMEOUT)
        {
            /* The chip still answers, mostly with "cancelled" */
            WriteByte(Ext->Base, TIS_STATUS_HIGH, STATUS_CANCEL);
            Status = Wait(Ext->Base, TIS_STATUS, TRUE, STATUS_VALID | STATUS_DATA, STATUS_VALID | STATUS_DATA, SHORT_WAIT, NULL);
        }
    }
    if (NT_SUCCESS(Status))
        Status = TisRead(Ext, Buffer, HEADER);
    if (NT_SUCCESS(Status))
    {
        Size = Get32(Buffer + 2);
        if (Size < HEADER || Size > PAWTPM_MAX_COMMAND)
            Status = STATUS_DEVICE_PROTOCOL_ERROR;
        else
            Status = TisRead(Ext, Buffer + HEADER, Size - HEADER);
        *AnswerLength = Size;
    }

    TisLeave(Ext);
    return Status;
}

/* Command buffer ********************************************************/

/* TPMs that are started by the firmware look after their own sleep */
static BOOLEAN CrbSleeps(PTPM_EXTENSION Ext)
{
    return Ext->Method == START_BUFFER;
}

static VOID CrbLeave(PTPM_EXTENSION Ext)
{
    if (CrbSleeps(Ext))
    {
        Write(Ext->Control, CRB_REQUEST, REQUEST_IDLE);
        Wait(Ext->Control, CRB_REQUEST, FALSE, REQUEST_IDLE, 0, SHORT_WAIT, NULL);
    }
    if (Ext->Head)
        Write(Ext->Head, HEAD_CONTROL, CONTROL_LEAVE);
}

static NTSTATUS CrbTake(PTPM_EXTENSION Ext)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (Ext->Head)
    {
        Write(Ext->Head, HEAD_CONTROL, CONTROL_REQUEST);
        Status = Wait(Ext->Head, HEAD_STATE, FALSE, STATE_ASSIGNED | STATE_VALID, STATE_ASSIGNED | STATE_VALID, SHORT_WAIT, NULL);
    }
    if (NT_SUCCESS(Status) && CrbSleeps(Ext))
    {
        Write(Ext->Control, CRB_REQUEST, REQUEST_READY);
        Status = Wait(Ext->Control, CRB_REQUEST, FALSE, REQUEST_READY, 0, SHORT_WAIT, NULL);
    }
    return Status;
}

/* Whole words where possible, Intel's answer to single bytes is garbage at times */
static VOID CopyIn(PUCHAR Chip, const UCHAR *Buffer, ULONG Length)
{
    ULONG Done, Word;

    for (Done = 0; Done + 4 <= Length; Done += 4)
    {
        RtlCopyMemory(&Word, Buffer + Done, 4);
        WRITE_REGISTER_ULONG((PULONG)(Chip + Done), Word);
    }
    for (; Done < Length; Done++)
        WRITE_REGISTER_UCHAR(Chip + Done, Buffer[Done]);
}

static VOID CopyOut(PUCHAR Buffer, PUCHAR Chip, ULONG From, ULONG To)
{
    ULONG Word;

    for (; From + 4 <= To; From += 4)
    {
        Word = READ_REGISTER_ULONG((PULONG)(Chip + From));
        RtlCopyMemory(Buffer + From, &Word, 4);
    }
    for (; From < To; From++)
        Buffer[From] = READ_REGISTER_UCHAR(Chip + From);
}

static NTSTATUS CrbCommand(PTPM_EXTENSION Ext, PUCHAR Buffer, ULONG Length, PULONG AnswerLength, LONG *Cancel)
{
    BOOLEAN Firmware = Ext->Method == START_FIRMWARE || Ext->Method == START_BUFFER_BOTH;
    NTSTATUS Status;
    ULONG Size;

    if (Length > Ext->CommandSize)
        return STATUS_INVALID_BUFFER_SIZE;

    Status = CrbTake(Ext);
    if (NT_SUCCESS(Status))
    {
        Write(Ext->Control, CRB_CANCEL, 0);
        CopyIn(Ext->CommandBuffer, Buffer, Length);
        KeMemoryBarrier();

        /* Some of those that only ask for the firmware need this one too, and it harms none */
        Write(Ext->Control, CRB_START, 1);
        if (Firmware)
            Status = TpmAskFirmware(Ext, IOCTL_PAWACPI_TPM_START, NULL, 0, NULL);
    }
    if (NT_SUCCESS(Status))
    {
        Status = Wait(Ext->Control, CRB_START, FALSE, 1, 0, LONG_WAIT, Cancel);
        if (Status == STATUS_CANCELLED || Status == STATUS_IO_TIMEOUT)
        {
            Write(Ext->Control, CRB_CANCEL, 1);
            if (Firmware)
                TpmAskFirmware(Ext, IOCTL_PAWACPI_TPM_START, NULL, 0, NULL);
            Status = Wait(Ext->Control, CRB_START, FALSE, 1, 0, SHORT_WAIT, NULL);
            Write(Ext->Control, CRB_CANCEL, 0);
        }
    }
    if (NT_SUCCESS(Status) && (Read(Ext->Control, CRB_STATUS) & CRB_BROKEN))
        Status = STATUS_IO_DEVICE_ERROR;
    if (NT_SUCCESS(Status))
    {
        CopyOut(Buffer, Ext->AnswerBuffer, 0, 8);
        Size = Get32(Buffer + 2);
        if (Size < HEADER || Size > Ext->AnswerSize || Size > PAWTPM_MAX_COMMAND)
            Status = STATUS_DEVICE_PROTOCOL_ERROR;
        else
            CopyOut(Buffer, Ext->AnswerBuffer, 8, Size);
        *AnswerLength = Size;
    }

    CrbLeave(Ext);
    return Status;
}

/* Finding it ************************************************************/

/* The PC's own word on where a memory region of the TPM begins and ends */
static BOOLEAN FindRegion(PTPM_EXTENSION Ext, ULONGLONG Address, PULONGLONG Start, PULONGLONG End)
{
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor;
    ULONG Index;

    for (Index = 0; Ext->Resources && Index < Ext->Resources->List[0].PartialResourceList.Count; Index++)
    {
        Descriptor = &Ext->Resources->List[0].PartialResourceList.PartialDescriptors[Index];
        if (Descriptor->Type != CmResourceTypeMemory)
            continue;
        *Start = Descriptor->u.Memory.Start.QuadPart;
        *End = *Start + Descriptor->u.Memory.Length;
        if (Address >= *Start && Address < *End)
            return TRUE;
    }
    return FALSE;
}

static PUCHAR Map(ULONGLONG Address, ULONG Size)
{
    PHYSICAL_ADDRESS Physical;

    Physical.QuadPart = Address;
    return MmMapIoSpace(Physical, Size, MmNonCached);
}

static NTSTATUS CrbOpen(PTPM_EXTENSION Ext, ULONGLONG ControlAddress)
{
    ULONGLONG Start, End, Command, Answer;
    NTSTATUS Status;

    if (!ControlAddress)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    Ext->Control = Map(ControlAddress, CONTROL_SIZE);
    if (!Ext->Control)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* Older and AMD's ones keep the control area somewhere else and have no head */
    if (Ext->Method == START_BUFFER && FindRegion(Ext, ControlAddress, &Start, &End) && ControlAddress == Start + HEAD_SIZE)
    {
        Ext->Head = Map(Start, HEAD_SIZE);
        if (!Ext->Head)
            return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Asleep, the registers may hold nothing */
    Status = CrbTake(Ext);
    if (NT_SUCCESS(Status))
    {
        Write(Ext->Control, CRB_INT_ENABLE, 0);
        Command = Read(Ext->Control, CRB_COMMAND_LOW) | ((ULONGLONG)Read(Ext->Control, CRB_COMMAND_HIGH) << 32);
        Answer = Read(Ext->Control, CRB_ANSWER_LOW) | ((ULONGLONG)Read(Ext->Control, CRB_ANSWER_HIGH) << 32);
        Ext->CommandSize = Read(Ext->Control, CRB_COMMAND_SIZE);
        Ext->AnswerSize = Read(Ext->Control, CRB_ANSWER_SIZE);
        DPRINT("pawtpm: commands 0x%I64x (%lu), answers 0x%I64x (%lu)\n", Command, Ext->CommandSize, Answer, Ext->AnswerSize);

        /* Sizes larger than the region are a known mistake of some PCs */
        if (FindRegion(Ext, Command, &Start, &End) && Ext->CommandSize > End - Command)
            Ext->CommandSize = (ULONG)(End - Command);
        if (FindRegion(Ext, Answer, &Start, &End) && Ext->AnswerSize > End - Answer)
            Ext->AnswerSize = (ULONG)(End - Answer);
        Ext->CommandSize = min(Ext->CommandSize, PAWTPM_MAX_COMMAND);
        Ext->AnswerSize = min(Ext->AnswerSize, PAWTPM_MAX_COMMAND);

        if (!Command || !Answer || Ext->CommandSize < 0x100 || Ext->AnswerSize < 0x100)
            Status = STATUS_DEVICE_CONFIGURATION_ERROR;
        else
        {
            Ext->CommandBuffer = Map(Command, Ext->CommandSize);
            Ext->AnswerBuffer = Map(Answer, Ext->AnswerSize);
            if (!Ext->CommandBuffer || !Ext->AnswerBuffer)
                Status = STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    CrbLeave(Ext);
    return Status;
}

static NTSTATUS TisOpen(PTPM_EXTENSION Ext)
{
    ULONGLONG Start = 0xFED40000, End;
    NTSTATUS Status;
    ULONG Id;

    /* The address is the same in every PC */
    FindRegion(Ext, Start, &Start, &End);
    Ext->Base = Map(Start, 0x1000);
    if (!Ext->Base)
        return STATUS_INSUFFICIENT_RESOURCES;

    Id = Read(Ext->Base, TIS_ID);
    if (Id == 0xFFFFFFFF || Id == 0)
        return STATUS_NO_SUCH_DEVICE;

    Status = TisTake(Ext);
    if (NT_SUCCESS(Status))
        Write(Ext->Base, TIS_INT_ENABLE, Read(Ext->Base, TIS_INT_ENABLE) & 0x7FFFFFFF);
    TisLeave(Ext);
    return Status;
}

NTSTATUS ChipOpen(PTPM_EXTENSION Ext)
{
    UCHAR Bytes[256];
    TPM2_TABLE *Table = (TPM2_TABLE *)Bytes;
    ULONG Length = 0;
    NTSTATUS Status;

    Status = TpmAskFirmware(Ext, IOCTL_PAWACPI_TPM_TABLE, Bytes, sizeof(Bytes), &Length);
    if (!NT_SUCCESS(Status) || Length < sizeof(*Table))
    {
        DPRINT1("pawtpm: the PC doesn't describe its TPM (0x%lx)\n", Status);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    Ext->Method = Ext->Info.StartMethod = Table->StartMethod;
    switch (Ext->Method)
    {
        case START_REGISTERS:
            return TisOpen(Ext);

        case START_FIRMWARE:
        case START_BUFFER:
        case START_BUFFER_BOTH:
            return CrbOpen(Ext, Table->ControlAddress);
    }

    DPRINT1("pawtpm: this TPM wants to be started in a way we don't know (%lu)\n", Ext->Method);
    return STATUS_NOT_SUPPORTED;
}

VOID ChipClose(PTPM_EXTENSION Ext)
{
    if (Ext->Base)
        MmUnmapIoSpace(Ext->Base, 0x1000);
    if (Ext->Head)
        MmUnmapIoSpace(Ext->Head, HEAD_SIZE);
    if (Ext->Control)
        MmUnmapIoSpace(Ext->Control, CONTROL_SIZE);
    if (Ext->CommandBuffer)
        MmUnmapIoSpace(Ext->CommandBuffer, Ext->CommandSize);
    if (Ext->AnswerBuffer)
        MmUnmapIoSpace(Ext->AnswerBuffer, Ext->AnswerSize);
    Ext->Base = Ext->Head = Ext->Control = Ext->CommandBuffer = Ext->AnswerBuffer = NULL;
}

NTSTATUS ChipCommand(PTPM_EXTENSION Ext, PUCHAR Buffer, ULONG Length, PULONG AnswerLength, LONG *Cancel)
{
    *AnswerLength = 0;
    if (Ext->Method == START_REGISTERS)
        return TisCommand(Ext, Buffer, Length, AnswerLength, Cancel);
    return CrbCommand(Ext, Buffer, Length, AnswerLength, Cancel);
}
