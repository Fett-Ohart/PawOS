/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the parts of the checker share
 */

#pragma once

#define WIN32_NO_STATUS
#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winnls.h>
#include <winsvc.h>
#include <winioctl.h>
#include <strsafe.h>
#define NTOS_MODE_USER
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>

#include <drivers/pawguard/pawguard.h>
#include "odd.h"
#include "engines/engine.h"

#define PG_HASH_SIZE    32
#define PG_KEY          L"SYSTEM\\CurrentControlSet\\Services\\PawGuard\\Parameters"

typedef struct _PG_FINDING
{
    ULONG Level;
    WCHAR Name[PAWGUARD_MAX_NAME];
    BYTE Hash[PG_HASH_SIZE];
    LONG Status;                    /* why it is unreadable */
    BOOL bByHand;                   /* the user wants it locked up, the scanner needn't agree */
    BOOL bExact;                    /* an engine knows this very file, not only something like it */
    BOOL bDoubt;                    /* an engine doesn't like it, but it is signed by a maker we know. The
                                       verdict is clean, and the user is asked. See PgDoubt. */
    WCHAR Maker[32];                /* that maker */
} PG_FINDING, *PPG_FINDING;

/* A file to look at: one of our own handles, or a program that waits at the door */
typedef struct _PG_SOURCE
{
    HANDLE hFile;
    HANDLE hDevice;                 /* and if this isn't NULL, the request with this Id */
    ULONGLONG Id;
    PCWSTR Path;                    /* NT path, to find it again when the engines need longer. May be NULL. */
    DWORD ProcessId;                /* who loads it, 0 if it isn't a program that is starting */
    DWORD dwWait;                   /* how long the engines may take, in ms. 0: as long as a program waits. */
    BOOL bThorough;                 /* asked for by a person: also look again at what was clean yesterday */
    BOOL bQuiet;                    /* nobody waits, so take as long as needed */
} PG_SOURCE, *PPG_SOURCE;

/* scan.c: looks inside files */
VOID PgInitScan(VOID);
VOID PgLoadWanted(VOID);
ULONG PgKnownCount(VOID);
/* A driver of a real product, but attackers like to use it. Name: what the list calls it. */
BOOL PgIsMisused(const BYTE *Hash, PWSTR Name, ULONG cchName);
BOOL PgIsListed(const BYTE *Hash);
VOID PgHashToText(const BYTE *Hash, WCHAR Text[PG_HASH_SIZE * 2 + 1]);
BOOL PgTextToHash(PCSTR Text, BYTE *Hash);
/* Returns a PAWGUARD_VERDICT. Finding is only filled in for a bad file. */
ULONG PgScan(const PG_SOURCE *Source, BOOL bEngines, PPG_FINDING Finding);
/* Trusts a file from now on, although it is on the wanted list */
BOOL PgTrust(const BYTE *Hash);
/* The other way round: a maker's signature doesn't help this file anymore */
BOOL PgDistrust(const BYTE *Hash);
/* What the scanner thought it saw is fine in everything from this maker, so also in the next update */
BOOL PgTrustMaker(const PG_FINDING *Finding);
/* Page aligned buffer and offset. *pcbRead is 0 at the end. */
LONG PgReadAt(const PG_SOURCE *Source, HANDLE hEvent, ULONGLONG Offset, PVOID Buffer, ULONG cb, PULONG pcbRead);

VOID PgHashMemory(const VOID *Data, SIZE_T Size, BYTE *Hash);

/* signature.c: does a program carry the genuine signature of a maker we know? */
BOOL PgFindMaker(const PG_SOURCE *Source, HANDLE hEvent, PWSTR Maker, SIZE_T cchMaker);

/* locker.c: where bad files are locked up */
BOOL PgInitLocker(VOID);
/* Takes the file away if it still is the one with this hash. Path is an NT path. */
BOOL PgLockUp(PCWSTR Path, const PG_FINDING *Finding, PPAWGUARD_ITEM Item);
DWORD PgGetLocked(ULONG Index, PPAWGUARD_ITEM Item);
DWORD PgGiveBack(ULONGLONG Id);
DWORD PgDeleteLocked(ULONGLONG Id);
/* A folder in %SystemRoot%\PawGuard that only the system and administrators may open */
BOOL PgPrivateFolder(PCWSTR Name, PWSTR Out, SIZE_T cchOut);
HANDLE PgOpenNtPath(PCWSTR Path, ACCESS_MASK Access, ULONG Share, ULONG Disposition);
BOOL PgIsSystemPath(PCWSTR NtPath);
VOID PgFriendlyPath(PCWSTR NtPath, PWSTR Out, SIZE_T cchOut);

/* dog.c: the guard dog, watches what programs do */
VOID PgInitDog(VOID);
VOID PgSetDog(BOOL bOn);
VOID PgSetLearn(BOOL bLearn);
VOID PgDogStatus(PPAWGUARD_REPLY Reply);
DWORD PgGetNote(ULONG Index, PPAWGUARD_ITEM Item);
DWORD PgForgetNotes(PCWSTR Path);
DWORD PgNotesFile(PWSTR Path, SIZE_T cchPath);
DWORD PgNextBark(PPAWGUARD_ITEM Item);
DWORD PgAnswerBark(ULONGLONG Id, BOOL bStopIt, PPAWGUARD_ITEM Item);
/* Notices programs that scramble one document after the other. Belongs to the scanner, not to the dog. */
VOID PgWatchDocuments(BOOL bOn);
/* A question for the user: the scanner doesn't like a program that a known maker signed */
VOID PgDoubt(PCWSTR NtPath, const PG_FINDING *Finding);
/* Ends all that run from this file, else it can't be locked up */
VOID PgStopProgram(PCWSTR NtPath);
/* Not another word about this program */
VOID PgItsFine(PCWSTR Path);

/* drivers.c: which drivers may load */
VOID PgInitDrivers(HANDLE hStopEvent);
/* Only compares. An unknown one is put on the list, and the user is asked later. */
BOOL PgDriverMayLoad(const BYTE *Hash, PCWSTR NtPath);
/* Somebody allowed it after the engines looked at it. They look again when there are new virus lists,
   not when it loads. */
BOOL PgDriverIsAllowed(const BYTE *Hash);
DWORD PgAskDriver(PCWSTR Path, PULONGLONG Id);
DWORD PgDriverAnswer(ULONGLONG Id, PULONG pAnswer);
DWORD PgNextDriver(PPAWGUARD_ITEM Item);
DWORD PgGetDriver(ULONG Index, PPAWGUARD_ITEM Item);
DWORD PgSetDriver(ULONGLONG Id, BOOL bAllow, PULONG pRestart);
VOID PgSetDriverCheck(BOOL bOn);
BOOL PgDriverCheckOn(VOID);
VOID PgTakeLoadedDrivers(VOID);

/* checked.c: what the driver review says about a driver */
VOID PgInitChecked(VOID);
VOID PgLoadChecked(VOID);
LONG PgCheckedTurn(VOID);
CHAR PgAskChecked(const BYTE *Hash);    /* 'c' = checked, 'p' = taken back, 0 = it doesn't know */

/* service.c: locks a bad file up and puts it on the list for the window */
VOID PgHandleBadFile(PCWSTR NtPath, const PG_FINDING *Finding);
/* numbers under PG_KEY */
DWORD PgReadValue(PCWSTR Name, DWORD dwDefault);
DWORD PgWriteValue(PCWSTR Name, DWORD dwValue);

/* engines.c: the scanner engines, each in a program of its own */
VOID PgInitEngines(HANDLE hStopEvent, BOOL bLessMemory);
VOID PgSetLessMemory(BOOL bLess);
ULONG PgEngineMemory(PBOOL pLoading);
BOOL PgIsEngine(DWORD ProcessId);
ULONG PgEngineRules(VOID);
/* Changes when an engine gets ready: what was clean before may not be clean now */
ULONG PgEngineTurn(VOID);
/* Which rules there are. Another number means other rules. */
ULONGLONG PgLists(VOID);
BOOL PgHasBigList(VOID);                /* ClamAV's list is there, even if it isn't loaded yet */
BOOL PgEnginesReady(VOID);

#define PG_STUCK            660000      /* ms. pawclam.exe gives up on a file by itself before that. */

/* A file that the engines look at. Belongs to one thread at a time. */
typedef struct _PG_LANE
{
    ULONG Number;
    BOOL bTaken, bLate, bQuiet;
    PBYTE Memory;                       /* PG_ENGINE_MEMORY bytes, the engines look at the first Size */
    ULONG Size;
    BOOL bWhole;                        /* the memory holds the file that the fingerprint is about */
    BOOL bWeak;                         /* ClamAV has no list */
    BOOL bAsked;                        /* ClamAV hasn't answered yet */
    BOOL bIgnore;                       /* and its answer doesn't matter any more */
    ULONGLONG Lists;
    HANDLE hAnswered;
    PG_ENGINE_ANSWER Answer, Second;    /* ClamAV's, YARA-X's */
    PG_FINDING Finding;
    WCHAR Path[PAWGUARD_MAX_PATH];
} PG_LANE, *PPG_LANE;

#define PG_ENGINE_GONE      0xFF        /* in an answer: the engine ended before it had one */

#define PG_LANE_CLEAN       0
#define PG_LANE_BAD         1
#define PG_LANE_SLOW        2           /* ClamAV gave up */
#define PG_LANE_UNKNOWN     3           /* an engine is missing */

PPG_LANE PgTakeLane(const BYTE *Hash, DWORD dwWait, BOOL bQuiet, BOOL bPatient, PBOOL pSame);
VOID PgAskLane(PPG_LANE Lane, ULONG Size);
VOID PgAskSecond(PPG_LANE Lane, ULONG Size);
BOOL PgWaitLane(PPG_LANE Lane, DWORD dwWait);
VOID PgMakeLaneLate(PPG_LANE Lane);
VOID PgBreakLane(PPG_LANE Lane);
ULONG PgLaneResult(PPG_LANE Lane);      /* fills Lane->Finding in if it's bad */
VOID PgLeaveLane(PPG_LANE Lane);
/* scan.c: FALSE if there was no answer in time */
BOOL PgLaneIsExact(PPG_LANE Lane, DWORD dwWait);
/* Question: a SIGN_ASK and what belongs to it. Returns an index into SignMakers, or -1. */
LONG PgAskSigner(const VOID *Question, ULONG cb);
VOID PgReloadEngine(PCWSTR Folder);
DWORD PgRunHelper(PCWSTR Program, PCWSTR Arguments, BOOL bWeak, HANDLE hStopEvent, DWORD dwTimeout);

/* known.c: what the engines said before */
#define PG_KNOWN_CLEAN      1
#define PG_KNOWN_SLOW       2           /* ClamAV gave up on it, so don't try too often */
#define PG_KNOWN_WEAK       4           /* ClamAV wasn't asked, there was no list yet */

#define PG_RECALL_NEW       0
#define PG_RECALL_CLEAN     1
#define PG_RECALL_AGAIN     2           /* clean, but there are new lists: look again when there is time */

VOID PgInitKnown(VOID);
VOID PgSaveKnown(BOOL bNow);
ULONG PgRecall(const BYTE *Hash);
VOID PgRemember(const BYTE *Hash, ULONGLONG Lists, USHORT Flags);
VOID PgForget(const BYTE *Hash);
VOID PgRememberBad(const PG_FINDING *Finding, ULONGLONG Lists);
BOOL PgRecallBad(const BYTE *Hash, PPG_FINDING Finding);

/* later.c: looks at files while nobody waits */
VOID PgInitLater(HANDLE hStop);
/* Ends what runs from the file already, and locks it up */
VOID PgLateBad(PCWSTR Path, const PG_FINDING *Finding);
VOID PgLookLater(PCWSTR Path, const BYTE *Hash);
VOID PgFinishLater(PPG_LANE Lane, PCWSTR Path, BOOL bIgnore);

/* fresh.c: new virus lists once a day */
VOID PgInitFresh(HANDLE hStop);
VOID PgFetchNow(VOID);
BOOL PgListMissing(VOID);
#define PG_CONTROL_FETCH    128     /* sc control PawGuard 128 */
