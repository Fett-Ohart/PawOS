/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     TPM 2.0 driver: shared between its three parts
 */

#pragma once

#include <ntifs.h>
#include <drivers/pawtpm/pawtpm.h>

#define TAG_TPM         'mpTP'

/* The "TPM2" table's start methods */
#define START_FIRMWARE      2   /* command buffer, the firmware has to be told */
#define START_REGISTERS     6   /* no command buffer, bytes go through a register (TIS, also called FIFO) */
#define START_BUFFER        7   /* command buffer */
#define START_BUFFER_BOTH   8   /* command buffer, and the firmware has to be told */

#define HEADER          10
#define KEYS            3       /* every TPM 2.0 has room for three keys and three sessions */
#define HANDLE_KEY      0x80000000
#define HANDLE_TYPE     0xFF000000
#define KEY_NAME(Index) (HANDLE_KEY | (0xFFFFFF - (Index)))

/* What one opened handle owns. The TPM itself is empty between two commands. */
typedef struct _TPM_SPACE
{
    PUCHAR Key[KEYS];           /* a key as the TPM packed it up (only the TPM can read it), its size in front */
    ULONG  Loaded[KEYS];        /* its number inside the TPM, during a command only */
    PUCHAR Session[KEYS];
    ULONG  SessionHandle[KEYS];
    LONG   Cancel;
    BOOLEAN Admin;
} TPM_SPACE, *PTPM_SPACE;

typedef struct _TPM_EXTENSION
{
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT Lower;
    IO_REMOVE_LOCK RemoveLock;
    KEVENT         Free;        /* one command at a time */
    BOOLEAN        Started;
    BOOLEAN        Linked;

    /* chip.c */
    ULONG  Method;
    PUCHAR Base;                /* TIS: 0x1000 bytes of registers */
    PUCHAR Head;                /* command buffer: who may use it, not every TPM has that */
    PUCHAR Control;
    PUCHAR CommandBuffer;
    PUCHAR AnswerBuffer;
    ULONG  CommandSize;
    ULONG  AnswerSize;
    PCM_RESOURCE_LIST Resources;

    /* space.c */
    PULONG Commands;            /* what the TPM can do and how many handles each command takes */
    ULONG  CommandCount;
    PUCHAR Scratch;             /* the driver's own commands */

    PAWTPM_INFO Info;
} TPM_EXTENSION, *PTPM_EXTENSION;

FORCEINLINE ULONG Get32(const UCHAR *Bytes)
{
    return ((ULONG)Bytes[0] << 24) | ((ULONG)Bytes[1] << 16) | ((ULONG)Bytes[2] << 8) | Bytes[3];
}

FORCEINLINE VOID Put32(PUCHAR Bytes, ULONG Value)
{
    Bytes[0] = (UCHAR)(Value >> 24);
    Bytes[1] = (UCHAR)(Value >> 16);
    Bytes[2] = (UCHAR)(Value >> 8);
    Bytes[3] = (UCHAR)Value;
}

/* chip.c: how bytes get to the TPM and back */
NTSTATUS ChipOpen(PTPM_EXTENSION Ext);
VOID ChipClose(PTPM_EXTENSION Ext);
/* One command, the answer lands in the same Buffer of PAWTPM_MAX_COMMAND bytes. PASSIVE_LEVEL, the TPM belongs to the caller. */
NTSTATUS ChipCommand(PTPM_EXTENSION Ext, PUCHAR Buffer, ULONG Length, PULONG AnswerLength, LONG *Cancel);

/* space.c: several programs sharing one TPM */
NTSTATUS TpmWake(PTPM_EXTENSION Ext);
VOID TpmGoodbye(PTPM_EXTENSION Ext);
NTSTATUS SpaceCommand(PTPM_EXTENSION Ext, PTPM_SPACE Space, PUCHAR Buffer, ULONG Length, PULONG AnswerLength);
VOID SpaceEmpty(PTPM_EXTENSION Ext, PTPM_SPACE Space);

/* pawtpm.c */
NTSTATUS TpmAskFirmware(PTPM_EXTENSION Ext, ULONG Code, PVOID Out, ULONG OutLength, PULONG Returned);
