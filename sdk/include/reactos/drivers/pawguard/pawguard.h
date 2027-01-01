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
    ULONG ProcessId;                    /* who wants to load it */
    ULONG Driver;                       /* the kernel wants it for itself */
    WCHAR Path[PAWGUARD_MAX_PATH];      /* NT path, empty if it couldn't be found out */
} PAWGUARD_REQUEST, *PPAWGUARD_REQUEST;

#define PAWGUARD_VERDICT_CLEAN      0
#define PAWGUARD_VERDICT_BAD        1
#define PAWGUARD_VERDICT_UNREADABLE 2   /* couldn't look inside. It starts, and counts as unchecked. */
#define PAWGUARD_VERDICT_LOCKED     3   /* somebody locked the file against reading, so it doesn't start */
#define PAWGUARD_VERDICT_UNKNOWN    4   /* only for drivers: nobody has allowed it yet, so it stays out */

typedef struct _PAWGUARD_ANSWER
{
    ULONGLONG Id;
    ULONG Verdict;
    LONG Status;                        /* why it was unreadable */
} PAWGUARD_ANSWER, *PPAWGUARD_ANSWER;

typedef struct _PAWGUARD_READ
{
    ULONGLONG Id;                       /* of the request */
    ULONGLONG Offset;
} PAWGUARD_READ, *PPAWGUARD_READ;

typedef struct _PAWGUARD_COUNTS
{
    ULONGLONG Checked;
    ULONGLONG Stopped;
    ULONGLONG Unchecked;                /* let through: no answer in time, or unreadable */
    ULONGLONG Scrambled;                /* documents that became noise, whoever did it and for whatever reason */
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

/* in: PAWGUARD_READ, out: the bytes of the program that waits */
#define IOCTL_PAWGUARD_READ \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0xA43, METHOD_OUT_DIRECT, FILE_READ_ACCESS | FILE_WRITE_ACCESS)

/* A program that has just been started, for the guard dog. The driver only collects these while
   somebody holds a handle that asked for them before. */
typedef struct _PAWGUARD_START
{
    ULONG ProcessId;
    ULONG ParentId;
    ULONGLONG Time;                     /* when the process was made, tells it from a later one with this id */
    WCHAR Path[PAWGUARD_MAX_PATH];      /* NT paths. The parent's is empty if it is gone already. */
    WCHAR Parent[PAWGUARD_MAX_PATH];
} PAWGUARD_START, *PPAWGUARD_START;

/* out: PAWGUARD_START, or nothing after a second without one */
#define IOCTL_PAWGUARD_NEXT_START   PAWGUARD_CTL(4, FILE_READ_ACCESS | FILE_WRITE_ACCESS)

/* A program that turned several documents into noise, one after the other. It can't touch documents
   until there is an answer. The driver only watches while somebody holds a handle that asked before. */
#define PAWGUARD_MAX_HELD_IDS   16

typedef struct _PAWGUARD_HELD
{
    ULONGLONG Id;
    ULONG Files;                        /* how many were lost or nearly lost */
    ULONG ProcessCount;
    struct
    {
        ULONG Id;
        ULONG Reserved;
        ULONGLONG Time;                 /* when it was made */
    } Processes[PAWGUARD_MAX_HELD_IDS]; /* the newest ones that took part */
    WCHAR Path[PAWGUARD_MAX_PATH];      /* NT paths */
    WCHAR Document[PAWGUARD_MAX_PATH];  /* the last one */
} PAWGUARD_HELD, *PPAWGUARD_HELD;

/* out: PAWGUARD_HELD, or nothing after a second without one */
#define IOCTL_PAWGUARD_NEXT_HELD    PAWGUARD_CTL(5, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
/* in: PAWGUARD_ANSWER, the Verdict is one of these */
#define IOCTL_PAWGUARD_ANSWER_HELD  PAWGUARD_CTL(6, FILE_READ_ACCESS | FILE_WRITE_ACCESS)

#define PAWGUARD_HELD_MINE  0           /* goes on, and isn't asked about for an hour */
#define PAWGUARD_HELD_STOP  1           /* hears "no" from now on */
#define PAWGUARD_HELD_DONE  2           /* after STOP: it's closed, so forget it */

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

/* Why the guard dog barks */
#define PAWGUARD_BARK_DISGUISE  1       /* runs, and pretends to be a document */
#define PAWGUARD_BARK_SYSTEM    2       /* runs, and has the name of a part of PawOS */
#define PAWGUARD_BARK_DOCUMENT  3       /* a document program started a command tool */
#define PAWGUARD_BARK_HABIT     4       /* a known program started a command tool for the first time */
#define PAWGUARD_BARK_AUTOSTART 5       /* set itself to start with PawOS, and looks odd */
#define PAWGUARD_BARK_SIGNED    6       /* the scanner doesn't like it, but it is signed by a known maker (Name) */
#define PAWGUARD_BARK_SCRAMBLE  7       /* scrambles documents, and is held. Not from the dog, but from the scanner. */

/* Item.Done of a driver */
#define PAWGUARD_EARLY          1       /* it started before the guard */
#define PAWGUARD_TAKEN_BACK     2       /* the driver review had checked it, and doesn't vouch for it any more */

/* What is known about a driver */
#define PAWGUARD_DRIVER_PART    0       /* came with PawOS, or was there before the drivers were watched */
#define PAWGUARD_DRIVER_ALLOWED 1
#define PAWGUARD_DRIVER_WAITING 2       /* nobody has decided yet, so it stays out */
#define PAWGUARD_DRIVER_REFUSED 3
#define PAWGUARD_DRIVER_BAD     4       /* the scanner found something */

/* How far PawGuardAskDriver is */
#define PAWGUARD_ASK_WAIT       0
#define PAWGUARD_ASK_YES        1
#define PAWGUARD_ASK_NO         2
#define PAWGUARD_ASK_BAD        3

#define PAWGUARD_LEARN_DAYS     14      /* the dog only listens for this long before it uses what it learned */

typedef enum _PAWGUARD_COMMAND
{
    PawGuardStatus,         /* Reply.Status */
    PawGuardSetEnabled,     /* Request.Value: 0 = off, 1 = on. Kept for the next start. */
    PawGuardNextAlert,      /* Reply.Item, and takes it off the list. ERROR_NO_MORE_ITEMS */
    PawGuardGetLocked,      /* Request.Value: index. Reply.Item. ERROR_NO_MORE_ITEMS */
    PawGuardGiveBack,       /* Request.Id. Puts a file back and trusts it from now on. */
    PawGuardDelete,         /* Request.Id. Deletes a locked up file for good. */
    PawGuardCheckFile,      /* Request.Path (Win32). Reply.Value: 0 = clean, 1 = bad, now in the alerts */
    PawGuardSetDog,         /* Request.Value: 0 = off, 1 = on. Kept for the next start. */
    PawGuardSetLearn,       /* Request.Value: may the dog learn habits? Kept for the next start. */
    PawGuardGetNote,        /* Request.Value: index. Reply.Item: Path, Level = on how many days, Time = the last one */
    PawGuardForgetNotes,    /* Request.Path (as in the note), or empty for everything the dog was ever told */
    PawGuardNextBark,       /* Reply.Item: Level = PAWGUARD_BARK_, Path, Name = who started it. ERROR_NO_MORE_ITEMS */
    PawGuardAnswerBark,     /* Request.Id. Value: 0 = it's fine, 1 = stop it. Reply.Item if it was locked up. */
    PawGuardSetLessMemory,  /* Request.Value: 1 = leave part of the rules out. Kept for the next start. */
    PawGuardAskDriver,      /* Request.Path (Win32): a driver or a folder with a driver package. Reply.Item.Id: a ticket */
    PawGuardDriverAnswer,   /* Request.Id: the ticket. Reply.Value = PAWGUARD_ASK_. See askdriver.h */
    PawGuardNextDriver,     /* Reply.Item: a driver to ask the user about. Done = 1: it started before the guard,
                               so it is running. Name: filled in if attackers like to use it. ERROR_NO_MORE_ITEMS */
    PawGuardGetDriver,      /* Request.Value: index. Reply.Item: Level = PAWGUARD_DRIVER_, not the PART ones. Done, Name as above.
                               ERROR_NO_MORE_ITEMS */
    PawGuardSetDriver,      /* Request.Id, Value: 1 = allow, 0 = keep out. Counts for all drivers of its package.
                               Reply.Value: 1 = only after a restart, 2 = it stays in, the PC may need it to start */
    PawGuardSetDriverCheck, /* Request.Value: 0 = let every driver in, 1 = ask. Kept for the next start. */
    PawGuardNotesFile,      /* Reply.Item.Path: the file with everything the dog knows, as of now, for people to read */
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
        ULONG Dog;
        ULONG Learn;
        ULONG LearnDays;                /* until the dog uses what it learned */
        ULONG Learned;                  /* how many things the dog knows, notes and "It's fine" */
        ULONG LessMemory;
        ULONG Memory;                   /* what the scanner engines use now, in MB */
        ULONG Loading;                  /* an engine is still reading its rules */
        ULONG ListMissing;              /* a new PC: the first virus list hasn't arrived yet */
        ULONG DriverCheck;              /* ask about unknown drivers */
        PAWGUARD_COUNTS Counts;
    } Status;
    PAWGUARD_ITEM Item;
} PAWGUARD_REPLY, *PPAWGUARD_REPLY;
