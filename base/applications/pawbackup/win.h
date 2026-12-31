/*
 * PROJECT:     PawOS Backup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The parts that know PawOS: tracks on its own drive, saving files, putting them back
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <winsvc.h>
#include <winnls.h>
#include <wincon.h>
#include <strsafe.h>
#define NTOS_MODE_USER
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ndk/sefuncs.h>
#include "core/pb.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What is going on right now. The window looks at it, and sets Stop. */
typedef struct
{
    volatile LONG Stop;
    volatile LONG Step;             /* STEP_... */
    volatile uint64_t Done, Total;  /* files, or packs */
    volatile uint64_t Bytes;
    uint32_t Skipped;               /* files that could not be read or written */
    WCHAR FirstSkipped[300];
} JOB;

enum { STEP_NONE, STEP_TRACK, STEP_SAVE, STEP_CHECK, STEP_CLEAN, STEP_RESTORE, STEP_KEYS, STEP_SWITCH };

void Say(LPCWSTR format, ...);      /* into pawbackup.log, and to the debugger */
void NewId(char id[40], uint64_t *now);

/***** tracks.c: earlier days on the drive that PawOS runs from *****/

typedef struct
{
    char Id[40];
    uint64_t Time;                  /* UTC */
    WCHAR Title[200];
    BOOL Here;                      /* on this drive */
    BOOL OnDisk;                    /* on the backup disk */
    BOOL Automatic;
    uint32_t Files, Photos, Documents, Programs;
    uint64_t Bytes;
} TRACK;

BOOL Tracks_Init(void);             /* FALSE: this drive can't have tracks (not Btrfs, or the live disc) */
BOOL Tracks_CanSwitch(void);        /* the loader knows how to start from another day */
PB_STATUS Tracks_Make(LPCWSTR title, BOOL automatic, char id[40]);
void Tracks_Note(const char *id, const PB_DAY *day);    /* how many files and photos it has */
PB_STATUS Tracks_List(TRACK **list, UINT *count);       /* oldest first, free() */
PB_STATUS Tracks_Delete(const char *id);
void Tracks_Path(const char *id, LPWSTR path);          /* C:\$Tracks\id, MAX_PATH */
/* A copy of a track that can be changed, or an empty one if id is NULL. It is not used before Tracks_Switch. */
PB_STATUS Tracks_NewLive(const char *id, WCHAR path[MAX_PATH]);
PB_STATUS Tracks_Switch(LPCWSTR live);                  /* from the next start on */
BOOL Tracks_SwitchPending(void);
void Tracks_Tidy(void);             /* throws out what is left of earlier switches */
WCHAR Tracks_Drive(void);
PB_STATUS DeleteTree(LPCWSTR path);

/***** save.c, putback.c *****/

PB_STATUS OpenAt(HANDLE root, const WCHAR *path, ULONG chars, ACCESS_MASK access, ULONG options, HANDLE *file);
PB_STATUS FromNt(NTSTATUS status);
/* previous can be NULL */
PB_STATUS SaveTree(PB_REPO *repo, LPCWSTR folder, PB_DAY *day, const PB_DAY *previous, JOB *job);
/* Only counts */
PB_STATUS CountTree(LPCWSTR folder, PB_DAY *day, JOB *job);
PB_STATUS PutBackTree(PB_REPO *repo, const PB_DAY *day, LPCWSTR folder, JOB *job);
/* path: a file, or a folder with everything in it. Goes into the folder "into". */
PB_STATUS PutBackOne(PB_REPO *repo, const PB_DAY *day, LPCWSTR path, LPCWSTR into, JOB *job);
/* Compares a folder with a day, content and all. Differences go into the log. */
PB_STATUS CompareTree(PB_REPO *repo, const PB_DAY *day, LPCWSTR folder, UINT *different, JOB *job);

/***** plan.c: what the window, the service and the commands ask for *****/

typedef struct
{
    WCHAR Folder[MAX_PATH];         /* E:\PawOS Backup\MYPC, empty without a backup disk */
    uint8_t RepoId[16];
    BOOL Locked;
    BOOL Daily;
    BOOL BeforeInstall;
    uint64_t LastDaily, LastCheck;
    DWORD NextPart;
} PLAN;

void Plan_Read(PLAN *plan);
void Plan_SetSwitch(LPCWSTR name, BOOL on);
/* Finds the backup disk again if its letter has changed. FALSE: not plugged in */
BOOL Plan_FindDisk(PLAN *plan);

HANDLE Plan_Lock(DWORD wait);       /* one job at a time on the whole PC. NULL if another one is busy */
void Plan_Unlock(HANDLE lock);

/* A new backup on that drive. code: NULL without a lock */
PB_STATUS Plan_CreateDisk(WCHAR drive, const char *code);
/* One that is there already, perhaps from another PC */
PB_STATUS Plan_UseDisk(LPCWSTR folder, const char *code);
void Plan_ForgetDisk(void);
PB_STATUS Plan_OpenDisk(PB_REPO **repo);

/* The whole thing: a track, a copy on the backup disk, a check, old days thrown out. ondisk says if the copy was made. */
PB_STATUS Plan_BackUp(LPCWSTR title, BOOL automatic, JOB *job, BOOL *ondisk);
PB_STATUS Plan_List(TRACK **list, UINT *count);
/* newcode: not NULL gives the PC new keys on the way; empty without a lock */
PB_STATUS Plan_GoBack(const char *id, const char *newcode, JOB *job);
PB_STATUS Plan_Restart(void);
int Plan_Service(void);

LPCWSTR Plan_Text(PB_STATUS status);

#define PLAN_KEY L"SOFTWARE\\Rune Paw\\PawOS\\Backup"

#ifdef __cplusplus
}
#endif
