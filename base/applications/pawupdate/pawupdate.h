/*
 * PROJECT:     PawOS Updates
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the parts of pawupdate.exe say to each other
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * main.cpp     which part runs
 * window.cpp   what people see. It may do nothing itself, it asks the service
 * service.c    looks for updates, downloads and checks them, and decides after a start if the new PawOS is a good one
 * step.c       puts the update into a second tree of files, while the PC shuts down
 * net.c        downloads
 * core/        reads and checks what came from the internet
 */

#pragma once

#include "../pawbackup/win.h"
#include "core/pu.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SERVICE_NAME    L"PawUpdate"

/* HKEY_LOCAL_MACHINE */
#define PU_KEY_NAME     L"SOFTWARE\\Rune Paw\\PawOS\\Updates"
/* Source       somewhere else to get updates from, for tests: http://10.0.2.2:8000/ . Has to be signed all the same.
 * From         a folder with an update in it, instead of the internet: D:\update . Gone when somebody looks on the internet
 * Off          parts the user doesn't want, "id id id"
 * Armed        1: the version in Ready goes in at the next shutdown, 2: the last one comes off
 * ArmWhenReady 1: the user wants it at the next shutdown, however long the download takes
 * Ready        the version that is downloaded and checked
 * Trying       the version that was put in at the last shutdown. Gone as soon as it is clear how that went
 * Installed    the version that went in last, InstalledAt when (UTC, FILETIME). Gone when it was taken off
 * Failed       the version that didn't start, or where something was wrong with putting it in
 */

typedef enum
{
    PS_IDLE,            /* didn't look yet */
    PS_LOOKING,
    PS_NOTHING,         /* the newest one is on this PC */
    PS_FOUND,
    PS_GETTING,
    PS_READY,           /* downloaded and checked */
    PS_TRYING           /* this start is the first one of a new PawOS */
} PS_STATE;

typedef enum
{
    PE_NONE,
    PE_OFFLINE,
    PE_NOT_OURS,        /* the signature is wrong */
    PE_BROKEN,
    PE_DAMAGED,
    PE_NO_ROOM,
    PE_DISK,
    PE_NO_KEY,          /* this PawOS was built without a key, so it can't believe anybody */
    PE_NO_FILE,         /* the folder has no update, or the stick is gone */
    PE_SAME             /* only pawupdate /from: nothing newer in there */
} PE_ERROR;

/* Shared memory, written only by the service */
typedef struct
{
    volatile LONG Change;               /* goes up with every change of what is below, odd while it is being changed */
    LONG State, Error;
    LONG CanInstall;                    /* the PawOS drive is Btrfs and the loader can try a new tree */
    ULONGLONG Done, Total;              /* bytes to download, while PS_GETTING */
    ULONGLONG PartBytes[PU_MAX_PARTS];  /* what this PC has to download */
    ULONG PartFiles[PU_MAX_PARTS];      /* 0: this PC has all of that already */
    PU_NOTE Note;                       /* the pointer in it is not for other programs */
    char News[8192];
} PU_SHARED;

#define PU_SHARED_NAME  L"Global\\PawOSUpdate"

/* What the window asks the service for: ControlService() */
#define ASK_LOOK        128
#define ASK_GET         129
#define ASK_STOP        130
#define ASK_STAY        131         /* a window is open */

/***** net.c *****/

/* 0 stops */
typedef int (*NET_WRITE)(void *context, const void *data, size_t size);
/* length 0: all of it */
PE_ERROR Net_Get(LPCWSTR url, ULONGLONG offset, ULONGLONG length, NET_WRITE write, void *context, volatile LONG *stop);
PE_ERROR Net_GetSmall(LPCWSTR url, size_t most, char **data, size_t *size, volatile LONG *stop);    /* free() */
/* file: a name in the release "where", or in the newest one if that is NULL */
void Net_Url(const char *where, const char *file, WCHAR url[600]);

/***** service.c *****/

int Service_Run(void);
void Log(LPCWSTR format, ...);          /* pawupdate.log in the Windows folder */
extern const PU_KEY g_Keys[];
BOOL ReadText(LPCWSTR name, LPWSTR text, DWORD chars);
void WriteText(LPCWSTR name, LPCWSTR text);         /* NULL deletes it */
DWORD ReadNumberValue(LPCWSTR name, DWORD other);
void WriteNumberValue(LPCWSTR name, DWORD value);   /* 0 deletes it */
/* Opens, checks and reads a signed text. *data has to be freed after the note was used. */
PE_ERROR OpenNote(char *data, size_t size, const char *kind, PU_NOTE *note);
PE_ERROR ReadPackedList(const char *data, size_t size, const PU_NOTE *note, PU_LIST *list);
BOOL HashFile(LPCWSTR path, PU_SHA *sha);
/* Must "entry" (a file) be put on this PC? root: "C:" or a tree that has everything of it */
BOOL IsNeeded(const PU_ENTRY *entry, LPCWSTR root);
void FullPath(const char *path, LPCWSTR root, LPWSTR full);     /* MAX_PATH */
void StagePath(LPCWSTR root, const char *version, UINT index, LPWSTR full);     /* where a downloaded file waits */
char *LoadFile(LPCWSTR path, size_t most, size_t *size);        /* with a zero behind it; free() */
BOOL SaveFile(LPCWSTR path, const void *data, size_t size);
BOOL IsWanted(const PU_NOTE *note, const PU_ENTRY *entry);      /* the user may have turned a part off */
int Lists_Run(void);                    /* pawupdate /lists */

/***** step.c *****/

int Step_Run(void);                     /* pawupdate /step, from winlogon */
void WantPrivileges(void);
typedef struct { ULONGLONG Subvolume, Default, Try; ULONG Tries; } TREES;
BOOL Trees_Get(TREES *trees);
BOOL Trees_SetTry(LPCWSTR tree, ULONG tries);
BOOL Trees_CanTry(void);

/***** window.cpp *****/

int Window_Run(HINSTANCE hInstance, int show, BOOL quiet);
BOOL Ask(DWORD what);                   /* the service: ASK_... */
int From_Run(LPCWSTR folder);           /* pawupdate /from FOLDER */

#ifdef __cplusplus
}
#endif
