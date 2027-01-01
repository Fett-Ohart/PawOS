/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     TPM 2.0 driver: several programs sharing one TPM
 *
 * A TPM has room for about three keys at once and doesn't know who loaded them. So after each
 * command the driver packs up what the program has in there and takes it out, and brings back
 * what the next command needs. Every program sees only its own keys and sessions, and a program
 * that ends leaves nothing behind.
 */

#include "pawtpm.h"
#define NDEBUG
#include <debug.h>

#define TAG_PLAIN               0x8001
#define TAG_SESSIONS            0x8002

#define CC_SEQUENCE_COMPLETE    0x13E
#define CC_SELF_TEST            0x143
#define CC_STARTUP              0x144
#define CC_SHUTDOWN             0x145
#define CC_SEQUENCE_UPDATE      0x15C
#define CC_CONTEXT_LOAD         0x161
#define CC_CONTEXT_SAVE         0x162
#define CC_FLUSH_CONTEXT        0x165
#define CC_GET_CAPABILITY       0x17A

#define CAPABILITY_HANDLES      1
#define CAPABILITY_COMMANDS     2
#define CAPABILITY_PROPERTIES   6
#define PROPERTY_MAKER          0x105
#define PROPERTY_FIRMWARE       0x10B

/* What the TPM says about each of its commands */
#define COMMAND_NUMBER          0x2000FFFF
#define COMMAND_FLUSHED         0x01000000
#define COMMAND_HANDLES(a)      (((a) >> 25) & 7)
#define COMMAND_GIVES_HANDLE    0x10000000

#define RC_INITIALIZE           0x100
#define RC_OBJECT_MEMORY        0x902
#define RC_SESSION_MEMORY       0x903
#define RC_YIELDED              0x908
#define RC_TESTING              0x90A
#define RC_RETRY                0x922
#define RC_WRONG_HANDLE         0x1CB   /* the first parameter is no handle of yours */

#define IS_KEY(h)       (((h) & HANDLE_TYPE) == HANDLE_KEY)
#define IS_SESSION(h)   (((h) & HANDLE_TYPE) == 0x02000000 || ((h) & HANDLE_TYPE) == 0x03000000)

static VOID Begin(PUCHAR Buffer, ULONG Code, ULONG Length)
{
    Buffer[0] = TAG_PLAIN >> 8;
    Buffer[1] = TAG_PLAIN & 0xFF;
    Put32(Buffer + 2, Length);
    Put32(Buffer + 6, Code);
}

static ULONG AnswerOnly(PUCHAR Buffer, ULONG Result)
{
    Begin(Buffer, Result, HEADER);
    return HEADER;
}

/* One command. A TPM that is just testing itself wants to be asked again. */
static NTSTATUS Run(PTPM_EXTENSION Ext, PUCHAR Buffer, ULONG Length, PULONG AnswerLength, LONG *Cancel)
{
    PUCHAR Copy = Ext->Scratch + PAWTPM_MAX_COMMAND;
    LARGE_INTEGER Delay;
    NTSTATUS Status;
    ULONG Try, Result;

    RtlCopyMemory(Copy, Buffer, Length);
    for (Try = 1;; Try++)
    {
        Status = ChipCommand(Ext, Buffer, Length, AnswerLength, Cancel);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("pawtpm: command 0x%lx failed, 0x%lx\n", Get32(Copy + 6), Status);
            break;
        }

        Result = Get32(Buffer + 6);
        if (Try == 30 || (Result != RC_RETRY && Result != RC_YIELDED && Result != RC_TESTING && Result != RC_INITIALIZE))
            break;
        if (Result == RC_INITIALIZE)
        {
            /* The firmware forgot to switch it on, or the PC slept */
            if (Try > 2 || Get32(Copy + 6) == CC_STARTUP)
                break;
            Begin(Buffer, CC_STARTUP, HEADER + 2);
            Buffer[HEADER] = Buffer[HEADER + 1] = 0;
            ChipCommand(Ext, Buffer, HEADER + 2, AnswerLength, NULL);
        }
        else
        {
            Delay.QuadPart = -10000LL * min(20 * Try, 200);
            KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        }
        RtlCopyMemory(Buffer, Copy, Length);
    }
    return Status;
}

/* The driver's own commands, in Scratch. TRUE if the TPM did it. */
static BOOLEAN Do(PTPM_EXTENSION Ext, ULONG Length, PULONG AnswerLength)
{
    return NT_SUCCESS(Run(Ext, Ext->Scratch, Length, AnswerLength, NULL)) && Get32(Ext->Scratch + 6) == 0;
}

static BOOLEAN Ask(PTPM_EXTENSION Ext, ULONG Capability, ULONG Property, ULONG Count, ULONG Width, PULONG Entries)
{
    ULONG Length;

    Begin(Ext->Scratch, CC_GET_CAPABILITY, HEADER + 12);
    Put32(Ext->Scratch + HEADER, Capability);
    Put32(Ext->Scratch + HEADER + 4, Property);
    Put32(Ext->Scratch + HEADER + 8, Count);
    if (!Do(Ext, HEADER + 12, &Length) || Length < HEADER + 9)
        return FALSE;

    *Entries = Get32(Ext->Scratch + HEADER + 5);
    return *Entries <= (Length - HEADER - 9) / Width;
}

static ULONG Property(PTPM_EXTENSION Ext, ULONG Number)
{
    ULONG Entries;

    /* A TPM that doesn't know the property answers with the next one */
    if (Ask(Ext, CAPABILITY_PROPERTIES, Number, 1, 8, &Entries) && Entries && Get32(Ext->Scratch + HEADER + 9) == Number)
        return Get32(Ext->Scratch + HEADER + 13);
    return 0;
}

static ULONG About(PTPM_EXTENSION Ext, ULONG Code)
{
    ULONG Index;

    for (Index = 0; Index < Ext->CommandCount; Index++)
    {
        if ((Ext->Commands[Index] & COMMAND_NUMBER) == Code)
            return Ext->Commands[Index];
    }
    return 0;
}

static VOID Flush(PTPM_EXTENSION Ext, ULONG Handle)
{
    ULONG Length;

    Begin(Ext->Scratch, CC_FLUSH_CONTEXT, HEADER + 4);
    Put32(Ext->Scratch + HEADER, Handle);
    Do(Ext, HEADER + 4, &Length);
}

static VOID Forget(PUCHAR *Slot)
{
    if (*Slot)
        ExFreePoolWithTag(*Slot, TAG_TPM);
    *Slot = NULL;
}

/* Packs up a key or session. A session is out of the TPM with this, a key isn't. */
static BOOLEAN Save(PTPM_EXTENSION Ext, ULONG Handle, PUCHAR *Slot)
{
    ULONG Length;

    Forget(Slot);
    Begin(Ext->Scratch, CC_CONTEXT_SAVE, HEADER + 4);
    Put32(Ext->Scratch + HEADER, Handle);
    if (!Do(Ext, HEADER + 4, &Length) || Length <= HEADER)
        return FALSE;

    *Slot = ExAllocatePoolWithTag(PagedPool, sizeof(ULONG) + Length - HEADER, TAG_TPM);
    if (!*Slot)
        return FALSE;
    *(PULONG)*Slot = Length - HEADER;
    RtlCopyMemory(*Slot + sizeof(ULONG), Ext->Scratch + HEADER, Length - HEADER);
    return TRUE;
}

/* The handle it got, or 0 */
static ULONG Load(PTPM_EXTENSION Ext, PUCHAR Saved)
{
    ULONG Length = HEADER + *(PULONG)Saved;

    Begin(Ext->Scratch, CC_CONTEXT_LOAD, Length);
    RtlCopyMemory(Ext->Scratch + HEADER, Saved + sizeof(ULONG), Length - HEADER);
    if (!Do(Ext, Length, &Length) || Length < HEADER + 4)
        return 0;
    return Get32(Ext->Scratch + HEADER);
}

/*
 * What people without administrator rights may ask for: making and using keys, random numbers, questions.
 * Not: wiping the TPM, its passwords, its permanent storage, its measurements, its firmware.
 */
static BOOLEAN ForEverybody(ULONG Code)
{
    return Code == 0x131 ||                         /* CreatePrimary */
           Code == CC_SEQUENCE_COMPLETE ||
           Code == 0x142 ||                         /* IncrementalSelfTest */
           (Code >= 0x146 && Code <= 0x14E) ||      /* StirRandom to NV_Read */
           (Code >= 0x150 && Code <= 0x15E) ||      /* ObjectChangeAuth to Unseal */
           (Code >= 0x160 && Code <= 0x178) ||      /* PolicySigned to ECC_Parameters */
           (Code >= 0x17A && Code <= 0x181) ||      /* GetCapability to ReadClock */
           (Code >= 0x186 && Code <= 0x193);        /* HashSequenceStart to EncryptDecrypt2 */
}

static LONG FindSession(PTPM_SPACE Space, ULONG Handle)
{
    LONG Index;

    for (Index = 0; Index < KEYS; Index++)
    {
        if (Space->SessionHandle[Index] == Handle)
            return Index;
    }
    return -1;
}

/* A list of handles only names what the program itself has loaded */
static VOID CleanList(PTPM_SPACE Space, PUCHAR Buffer, PULONG Length)
{
    ULONG Count, Index, Kept = 0, Key, Handle;
    PUCHAR List = Buffer + HEADER + 9;

    if (*Length < HEADER + 9 || Get32(Buffer + HEADER + 1) != CAPABILITY_HANDLES)
        return;
    Count = Get32(Buffer + HEADER + 5);
    if (Count > (*Length - HEADER - 9) / 4)
        return;

    for (Index = 0; Index < Count; Index++)
    {
        Handle = Get32(List + 4 * Index);
        if (IS_KEY(Handle))
        {
            for (Key = 0; Key < KEYS && Space->Loaded[Key] != Handle; Key++);
            if (Key == KEYS)
                continue;
            Handle = KEY_NAME(Key);
        }
        Put32(List + 4 * Kept++, Handle);
    }

    *Length = HEADER + 9 + 4 * Kept;
    Put32(Buffer + 2, *Length);
    Put32(Buffer + HEADER + 5, Kept);
}

/* A new key or session came out of the command: it gets a place, and a name that stays the same */
static ULONG Adopt(PTPM_EXTENSION Ext, PTPM_SPACE Space, PUCHAR Buffer, ULONG Length)
{
    ULONG Handle = Get32(Buffer + HEADER), Index;
    LONG Session;

    if (IS_KEY(Handle))
    {
        for (Index = 0; Index < KEYS && Space->Key[Index]; Index++);
        if (Index < KEYS && Save(Ext, Handle, &Space->Key[Index]))
        {
            Space->Loaded[Index] = Handle;
            Put32(Buffer + HEADER, KEY_NAME(Index));
            return Length;
        }
        Flush(Ext, Handle);
        return AnswerOnly(Buffer, RC_OBJECT_MEMORY);
    }

    if (IS_SESSION(Handle))
    {
        Session = FindSession(Space, Handle);
        if (Session < 0)
            Session = FindSession(Space, 0);
        if (Session < 0)
        {
            Flush(Ext, Handle);
            return AnswerOnly(Buffer, RC_SESSION_MEMORY);
        }
        Space->SessionHandle[Session] = Handle;
    }
    return Length;
}

NTSTATUS SpaceCommand(PTPM_EXTENSION Ext, PTPM_SPACE Space, PUCHAR Buffer, ULONG Length, PULONG AnswerLength)
{
    ULONG Code, Abilities, Handles, Index, Handle, Key;
    BOOLEAN Used[KEYS] = { FALSE }, Sessions, Good;
    BOOLEAN AllKeys = FALSE;
    NTSTATUS Status;
    LONG Session;

    *AnswerLength = 0;
    if (Length < HEADER || Get32(Buffer + 2) != Length)
        return STATUS_INVALID_PARAMETER;

    Code = Get32(Buffer + 6);
    if (Code == CC_STARTUP || Code == CC_SHUTDOWN || (!Space->Admin && !ForEverybody(Code)))
        return STATUS_ACCESS_DENIED;

    Abilities = About(Ext, Code);
    Handles = COMMAND_HANDLES(Abilities);
    if (Length < HEADER + 4 * Handles)
        Handles = 0;
    Sessions = Buffer[1] == (TAG_SESSIONS & 0xFF);

    /* The TPM counts this one's handle as a parameter */
    if (Code == CC_FLUSH_CONTEXT && Length == HEADER + 4)
    {
        Handle = Get32(Buffer + HEADER);
        if (IS_KEY(Handle))
        {
            /* Nothing of it is in the TPM right now */
            Key = 0xFFFFFF - (Handle & 0xFFFFFF);
            Good = Key < KEYS && Space->Key[Key];
            if (Good)
                Forget(&Space->Key[Key]);
            *AnswerLength = AnswerOnly(Buffer, Good ? 0 : RC_WRONG_HANDLE);
            return STATUS_SUCCESS;
        }

        Session = IS_SESSION(Handle) ? FindSession(Space, Handle) : -1;
        if (Session < 0)
        {
            *AnswerLength = AnswerOnly(Buffer, RC_WRONG_HANDLE);
            return STATUS_SUCCESS;
        }
        Forget(&Space->Session[Session]);
        Space->SessionHandle[Session] = 0;
        return Run(Ext, Buffer, Length, AnswerLength, NULL);
    }

    if (Code == CC_GET_CAPABILITY && Length == HEADER + 12)
        AllKeys = Get32(Buffer + HEADER) == CAPABILITY_HANDLES && IS_KEY(Get32(Buffer + HEADER + 4));

    /* Bring in the keys and sessions the command needs */
    for (Index = 0; Index < Handles; Index++)
    {
        Handle = Get32(Buffer + HEADER + 4 * Index);
        Sessions |= IS_SESSION(Handle);
        Key = 0xFFFFFF - (Handle & 0xFFFFFF);
        if (IS_KEY(Handle) && Key < KEYS && Space->Key[Key])
            Used[Key] = TRUE;
    }
    for (Key = 0; Key < KEYS; Key++)
    {
        Space->Loaded[Key] = 0;
        if (Space->Key[Key] && (Used[Key] || AllKeys))
            Space->Loaded[Key] = Load(Ext, Space->Key[Key]);
    }
    for (Index = 0; Index < Handles; Index++)
    {
        Handle = Get32(Buffer + HEADER + 4 * Index);
        Key = 0xFFFFFF - (Handle & 0xFFFFFF);
        if (IS_KEY(Handle) && Key < KEYS && Space->Loaded[Key])
            Put32(Buffer + HEADER + 4 * Index, Space->Loaded[Key]);
    }
    for (Session = 0; Sessions && Session < KEYS; Session++)
    {
        if (Space->Session[Session] && Load(Ext, Space->Session[Session]) != Space->SessionHandle[Session])
        {
            Forget(&Space->Session[Session]);
            Space->SessionHandle[Session] = 0;
        }
    }

    Status = Run(Ext, Buffer, Length, AnswerLength, &Space->Cancel);
    Good = NT_SUCCESS(Status) && Get32(Buffer + 6) == 0;

    /* A finished calculation is gone from the TPM, a running one has moved on */
    for (Key = 0; Key < KEYS; Key++)
    {
        if (!Good || !Used[Key] || !Space->Loaded[Key])
            continue;
        if (Abilities & COMMAND_FLUSHED)
        {
            Forget(&Space->Key[Key]);
            Space->Loaded[Key] = 0;
        }
        else if (Code == CC_SEQUENCE_UPDATE)
            Save(Ext, Space->Loaded[Key], &Space->Key[Key]);
    }

    if (Good && Code == CC_GET_CAPABILITY)
        CleanList(Space, Buffer, AnswerLength);
    if (Good && (Abilities & COMMAND_GIVES_HANDLE) && *AnswerLength >= HEADER + 4)
    {
        *AnswerLength = Adopt(Ext, Space, Buffer, *AnswerLength);
        Sessions |= *AnswerLength > HEADER && IS_SESSION(Get32(Buffer + HEADER));
    }

    /* And out again with everything */
    for (Key = 0; Key < KEYS; Key++)
    {
        if (Space->Loaded[Key])
            Flush(Ext, Space->Loaded[Key]);
        Space->Loaded[Key] = 0;
    }
    for (Session = 0; Sessions && Session < KEYS; Session++)
    {
        if (!Space->SessionHandle[Session] || Save(Ext, Space->SessionHandle[Session], &Space->Session[Session]))
            continue;
        /* It ended with this command, or the program packed it up itself and will bring it back */
        if (Code != CC_CONTEXT_SAVE || !Good)
            Space->SessionHandle[Session] = 0;
    }
    return Status;
}

VOID SpaceEmpty(PTPM_EXTENSION Ext, PTPM_SPACE Space)
{
    ULONG Index;

    for (Index = 0; Index < KEYS; Index++)
    {
        Forget(&Space->Key[Index]);
        Forget(&Space->Session[Index]);
        if (Space->SessionHandle[Index] && Ext->Started)
            Flush(Ext, Space->SessionHandle[Index]);
        Space->SessionHandle[Index] = 0;
    }
}

/* First words with the TPM: is it awake, who made it, what can it do */
NTSTATUS TpmWake(PTPM_EXTENSION Ext)
{
    ULONG Length, Entries, Index, Next = 0, Maker;

    if (!Ext->Scratch)
        Ext->Scratch = ExAllocatePoolWithTag(NonPagedPool, 2 * PAWTPM_MAX_COMMAND, TAG_TPM);
    if (!Ext->Commands)
        Ext->Commands = ExAllocatePoolWithTag(PagedPool, 1024 * sizeof(ULONG), TAG_TPM);
    if (!Ext->Scratch || !Ext->Commands)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* Only what it hasn't tested yet, normally nothing. If it finds itself broken, the next question fails. */
    Begin(Ext->Scratch, CC_SELF_TEST, HEADER + 1);
    Ext->Scratch[HEADER] = 0;
    Do(Ext, HEADER + 1, &Length);

    Ext->CommandCount = 0;
    while (Ask(Ext, CAPABILITY_COMMANDS, Next, 254, 4, &Entries) && Entries)
    {
        for (Index = 0; Index < Entries && Ext->CommandCount < 1024; Index++)
            Ext->Commands[Ext->CommandCount++] = Get32(Ext->Scratch + HEADER + 9 + 4 * Index);
        Next = (Ext->Commands[Ext->CommandCount - 1] & COMMAND_NUMBER) + 1;
        if (!Ext->Scratch[HEADER] || Ext->CommandCount == 1024)
            break;
    }
    if (!Ext->CommandCount)
        return STATUS_IO_DEVICE_ERROR;

    Maker = Property(Ext, PROPERTY_MAKER);
    Put32((PUCHAR)Ext->Info.Maker, Maker);
    Ext->Info.Version = 2;
    Ext->Info.Firmware[0] = Property(Ext, PROPERTY_FIRMWARE);
    Ext->Info.Firmware[1] = Property(Ext, PROPERTY_FIRMWARE + 1);
    return STATUS_SUCCESS;
}

/* The PC goes off. Without this the TPM takes it for an attack, and locks itself for a while after some of them. */
VOID TpmGoodbye(PTPM_EXTENSION Ext)
{
    ULONG Length;

    Begin(Ext->Scratch, CC_SHUTDOWN, HEADER + 2);
    Ext->Scratch[HEADER] = Ext->Scratch[HEADER + 1] = 0;
    if (!Do(Ext, HEADER + 2, &Length))
        DPRINT1("pawtpm: the TPM didn't take the goodbye\n");
}
