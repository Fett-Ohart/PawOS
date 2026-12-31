/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What pawguard.sys, pawguard.exe and guard.cpl say to each other
 */

#pragma once

#define PAWGUARD_MAX_PATH       512     /* characters, with the final zero */
#define PAWGUARD_MAX_NAME       64

/* DRIVER <-> CHECKER *********************************************************/

#define PAWGUARD_DEVICE_NAME    L"\\Device\\PawGuard"
#define PAWGUARD_LINK_NAME      L"\\DosDevices\\PawGuard"
#define PAWGUARD_WIN32_NAME     L"\\\\.\\PawGuard"

/* A program that wants to start and waits for the checker's word */
typedef struct _PAWGUARD_REQUEST
{
    ULONGLONG Id;
    ULONGLONG File;                     /* handle in the checker, open for reading. Close it. */
    ULONG ProcessId;                    /* who wants to load it */
    ULONG Reserved;
    WCHAR Path[PAWGUARD_MAX_PATH];      /* NT path, empty if it couldn't be found out */
} PAWGUARD_REQUEST, *PPAWGUARD_REQUEST;

#define PAWGUARD_VERDICT_CLEAN      0
#define PAWGUARD_VERDICT_BAD        1
#define PAWGUARD_VERDICT_UNREADABLE 2   /* couldn't look inside. It starts, and counts as unchecked. */
#define PAWGUARD_VERDICT_LOCKED     3   /* somebody locked the file against reading, so it doesn't start */

typedef struct _PAWGUARD_ANSWER
{
    ULONGLONG Id;
    ULONG Verdict;
    ULONG Reserved;
} PAWGUARD_ANSWER, *PPAWGUARD_ANSWER;

typedef struct _PAWGUARD_READ
{
    ULONGLONG File;                     /* the handle from the request */
    ULONGLONG Offset;
} PAWGUARD_READ, *PPAWGUARD_READ;

typedef struct _PAWGUARD_COUNTS
{
    ULONGLONG Checked;
    ULONGLONG Stopped;
    ULONGLONG Unchecked;                /* let through: no answer in time, or unreadable */
} PAWGUARD_COUNTS, *PPAWGUARD_COUNTS;

#define PAWGUARD_CTL(Function, Access) \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA40 + (Function), METHOD_BUFFERED, (Access))

/* out: PAWGUARD_REQUEST, or nothing after a second without one. The first call makes the
   calling process the checker; it stays that until its last such handle is closed. */
#define IOCTL_PAWGUARD_WAIT         PAWGUARD_CTL(0, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
/* in: PAWGUARD_ANSWER */
#define IOCTL_PAWGUARD_ANSWER       PAWGUARD_CTL(1, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
/* out: PAWGUARD_COUNTS */
#define IOCTL_PAWGUARD_GET_COUNTS   PAWGUARD_CTL(2, FILE_READ_ACCESS)

/* in: PAWGUARD_READ, out: the bytes. A program is opened for running, not for reading, and some
   file systems (Btrfs) then refuse the checker's own reads. The driver may. */
#define IOCTL_PAWGUARD_READ \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA43, METHOD_OUT_DIRECT, FILE_READ_ACCESS | FILE_WRITE_ACCESS)

/* CHECKER <-> WINDOW *********************************************************/

/* One message each way. Only administrators and the system may use it. */
#define PAWGUARD_PIPE_NAME      L"\\\\.\\pipe\\PawGuard"

/* Threat levels */
#define PAWGUARD_LEVEL_TEST     0       /* harmless, only made to try the guard */
#define PAWGUARD_LEVEL_LOW      1
#define PAWGUARD_LEVEL_MEDIUM   2
#define PAWGUARD_LEVEL_SEVERE   3

/* What became of a file */
#define PAWGUARD_DONE_LOCKED    0       /* taken away and locked up */
#define PAWGUARD_DONE_STOPPED   1       /* may not start, but is still where it was */

typedef enum _PAWGUARD_COMMAND
{
    PawGuardStatus,         /* Reply.Status */
    PawGuardSetEnabled,     /* Request.Value: 0 = off, 1 = on. Kept for the next start. */
    PawGuardNextAlert,      /* Reply.Item, and takes it off the list. ERROR_NO_MORE_ITEMS */
    PawGuardGetLocked,      /* Request.Value: index. Reply.Item. ERROR_NO_MORE_ITEMS */
    PawGuardGiveBack,       /* Request.Id. Puts a file back and trusts it from now on. */
    PawGuardDelete,         /* Request.Id. Deletes a locked up file for good. */
    PawGuardCheckFile,      /* Request.Path (Win32). Reply.Value: 0 = clean, 1 = bad, now in the alerts */
} PAWGUARD_COMMAND;

typedef struct _PAWGUARD_CALL
{
    ULONG Command;
    ULONG Value;
    ULONGLONG Id;
    WCHAR Path[PAWGUARD_MAX_PATH];
} PAWGUARD_CALL, *PPAWGUARD_CALL;

typedef struct _PAWGUARD_ITEM
{
    ULONGLONG Id;                       /* 0 if it isn't locked up */
    ULONGLONG Time;                     /* FILETIME */
    ULONG Level;
    ULONG Done;
    WCHAR Name[PAWGUARD_MAX_NAME];      /* what the threat is called */
    WCHAR Path[PAWGUARD_MAX_PATH];      /* where the file was */
} PAWGUARD_ITEM, *PPAWGUARD_ITEM;

typedef struct _PAWGUARD_REPLY
{
    ULONG Error;                        /* Win32 error, 0 = fine */
    ULONG Value;
    struct
    {
        ULONG Enabled;
        ULONG Known;                    /* entries on the wanted list */
        PAWGUARD_COUNTS Counts;
    } Status;
    PAWGUARD_ITEM Item;
} PAWGUARD_REPLY, *PPAWGUARD_REPLY;
