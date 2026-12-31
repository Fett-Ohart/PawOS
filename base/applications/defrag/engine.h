/*
 * PROJECT:     PawOS Disk Defragmenter
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The part that does the work, for the window (dfrgui.exe) and the command (defrag.exe)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winioctl.h>
#include <stdint.h>

/* What kind of drive the volume lies on. Only a drive that says it spins ever gets files moved. */
typedef enum { KIND_UNKNOWN, KIND_SPINS, KIND_SSD } DRIVE_KIND;
typedef enum { FS_OTHER, FS_BTRFS, FS_FAT } FS_KIND;

typedef enum
{
    JOB_ANALYZE,
    JOB_DEFRAGMENT,         /* on an SSD: clean up */
} JOB_KIND;

typedef enum
{
    PHASE_IDLE,
    PHASE_LOOKING,          /* reading where the files lie */
    PHASE_JOINING,          /* putting files back in one piece */
    PHASE_PACKING,          /* filling gaps at the start with files from the end */
    PHASE_CLEANING,         /* telling the SSD which room is free */
} PHASE;

typedef enum
{
    RESULT_NONE,
    RESULT_ANALYZED,
    RESULT_DONE,
    RESULT_TIDY,            /* there was nothing to do, and nothing was done */
    RESULT_STOPPED,
    RESULT_FAILED,
} RESULT;

typedef struct
{
    WCHAR Letter;
    WCHAR Label[64];
    WCHAR FsName[32];
    FS_KIND Fs;
    DRIVE_KIND Kind;
    BOOL CanTrim;
    BOOL ReadOnly;
    uint64_t Total;
    uint64_t Free;
    FILETIME LastRun;       /* zero if never */
} VOLUME_INFO;

/* One block of the picture: how many bytes of that part of the drive are what */
typedef struct
{
    uint64_t Size;
    uint64_t Used;
    uint64_t Leaving;       /* copied elsewhere, free as soon as that is safely on the disk */
    uint64_t Whole;
    uint64_t Broken;
    BOOLEAN Cleaned;
} CELL;

typedef enum { LOOK_FREE, LOOK_WHOLE, LOOK_BROKEN, LOOK_FIXED, LOOK_CLEANED, LOOK_NONE } CELL_LOOK;

#define CELL_COUNT 2400

typedef struct
{
    uint64_t Files;         /* that take up room on the drive */
    uint64_t Bytes;
    uint64_t BrokenFiles;
    uint64_t BrokenPieces;
    uint64_t SharedFiles;   /* also in a paw print, not touched */
    uint64_t SharedBroken;
    uint64_t NoRoomFiles;
    uint64_t Skipped;       /* couldn't be opened */
    uint64_t Joined;
    uint64_t Packed;
    uint64_t MovedBytes;
    uint64_t Cleaned;       /* bytes the SSD was told about */
    uint64_t LargestFree;
} STATS;

#define WORST_COUNT 10

typedef struct
{
    ULONG Pieces;
    uint64_t Bytes;
    WCHAR Path[MAX_PATH];
} WORST_FILE;

typedef struct _DEFRAG DEFRAG;

/* Called from the working thread, a few times a second at most */
typedef void (*DEFRAG_NOTIFY)(DEFRAG *Job, void *Context);

struct _DEFRAG
{
    VOLUME_INFO Volume;
    JOB_KIND Kind;
    DEFRAG_NOTIFY Notify;
    void *Context;

    volatile LONG Stop;
    HANDLE GoOn;                    /* event: not paused */

    CRITICAL_SECTION Lock;          /* for everything below */
    CELL Cells[CELL_COUNT];
    CELL_LOOK Before[CELL_COUNT];
    BOOL HaveMap, HaveBefore;
    int Writing;                    /* the block that is being written to, or -1 */
    PHASE Phase;
    int Permille;
    RESULT Result;
    DWORD Error;
    WCHAR File[MAX_PATH];
    STATS Stats;
    WORST_FILE Worst[WORST_COUNT];  /* still in pieces at the end */
    ULONG WorstCount;

    /* private to engine.c */
    struct _ENGINE *Engine;
};

/* FALSE if there is no such fixed or removable volume */
BOOL Volume_Query(WCHAR Letter, VOLUME_INFO *Info);

/* NULL if the job may be done, or else a sentence that says why not */
PCWSTR Volume_WhyNot(const VOLUME_INFO *Info, JOB_KIND Kind);

BOOL Defrag_Init(DEFRAG *Job);
void Defrag_Free(DEFRAG *Job);

/* Runs until it is done or Job->Stop is set. Fill in Volume, Kind, Notify and Context first. */
void Defrag_Run(DEFRAG *Job);

CELL_LOOK Defrag_CellLook(const CELL *Cell);

/* One or two sentences on how it went */
void Defrag_Summary(DEFRAG *Job, PWSTR Text, size_t Count);
void Defrag_SizeText(uint64_t Bytes, PWSTR Text, size_t Count);
