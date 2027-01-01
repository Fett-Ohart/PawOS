/*
 * PROJECT:     PawOS DirectX Graphics Kernel, tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the pretend card and its test program agree on
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 */

#pragma once

/* The card's commands, one after the other in memory the GPU address leads to. */
#define CMD_NOP         0
#define CMD_FILL        1       /* A: where, B: bytes, C: 64-bit pattern */
#define CMD_COPY        2       /* A: where to, B: from, C: bytes */
#define CMD_SLEEP       3       /* A: milliseconds */
#define CMD_HANG        4
#define CMD_SETPTE      5       /* paging only. A: table, B: its segment, or BY_ADDRESS,
                                 * C: first entry, D: how many; entries follow */
#define CMD_REPEAT      6       /* the same with one entry for all */
#define CMD_FLUSH       7       /* paging only. A: from, B: to (0: all), C: root's offset, D: segment */
#define CMD_BLIT        8       /* A: where to, B: from, C: bytes per line, lines << 32,
                                 * D: from one line to the next there, and here << 32 */

#define BY_ADDRESS      (~0ULL)

typedef struct _CARD_COMMAND
{
    UINT32  Op;
    UINT32  Size;               /* of the command, in bytes */
    UINT64  A, B, C, D;
} CARD_COMMAND;

/* Comes with each job. The card refuses jobs with another number. */
#define JOB_MAGIC       0x50415721

typedef struct _CARD_JOB_DATA
{
    UINT32  Magic;
    UINT32  Reserved[3];
} CARD_JOB_DATA;

/* Comes with each allocation. */
#define ALLOC_VISIBLE   1       /* the CPU may look into it */
#define ALLOC_SYSTEM    2       /* stays in system memory */
#define ALLOC_SCREEN    4       /* the screen shows it, by its physical address */

typedef struct _CARD_ALLOC_DATA
{
    UINT64  Size;
    UINT32  Flags;
    UINT32  Pitch;              /* pictures: bytes from one line to the next */
} CARD_ALLOC_DATA;

/* The card's own diary (D3DKMTEscape). */
#define ESCAPE_MAGIC    0x4D4D5543

typedef struct _CARD_DIARY
{
    UINT32  Magic;              /* in */
    UINT32  Config;
    UINT32  UpdateMode;
    UINT32  Levels;
    UINT64  VideoMemory;
    UINT64  DriverRange;        /* addresses the driver took for itself */
    UINT64  DriverRangeSize;
    UINT32  Jobs;
    UINT32  PagingJobs;
    UINT32  Faults;
    UINT32  Flushes;
    UINT32  EngineResets;
    UINT32  CardResets;
    UINT32  EntriesWritten;
    UINT32  Processes;          /* alive now */
    UINT32  Presents;           /* pictures copied for the graphics core, in jobs */
    /* Everything below must stay 0. */
    UINT32  Stale;              /* an old address was used: a FLUSH_TLB is missing */
    UINT32  BadEntries;         /* page table entries that make no sense */
    UINT32  BadMemory;          /* an entry led out of the card's memory */
    UINT32  BadCalls;           /* the graphics core broke a documented rule */
    UINT32  PagingFaults;       /* the paging process itself hit a wrong address */
} CARD_DIARY;
