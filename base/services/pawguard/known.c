/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Remembers what the engines said about a file, also after a restart
 *
 * ClamAV needs about a third of a second for each megabyte. So a file is only looked at again when there
 * are new virus lists, and then quietly, while the program is already running: it was clean yesterday.
 *
 * Files are known by their fingerprint and by nothing else. Size and time would be quicker to compare,
 * but any program can set the time of a file back after it has changed it.
 */

#include "pawguard.h"

#define WAYS            4
#define SETS            2048
#define BAD_FILES       32
#define SAVE_PAUSE      (5 * 60 * 1000)
#define MAGIC           0x314B4750      /* "PGK1" */

#define YOUNG           14              /* days. A file this new is looked at again with every new list, */
#define AGAIN           7               /* older ones, and those that ClamAV gives up on, once in so many days */
#define TOO_OLD         60              /* and nothing is taken for granted after that */

typedef struct _KNOWN
{
    BYTE Hash[PG_HASH_SIZE];
    ULONGLONG Lists;                    /* which virus lists it was compared with */
    USHORT FirstDay, CheckedDay, UsedDay;
    USHORT Flags;                       /* PG_KNOWN_, 0 in a free place */
} KNOWN, *PKNOWN;

typedef struct _KNOWN_BAD
{
    PG_FINDING Finding;
    ULONGLONG Lists;
    ULONG InUse;
} KNOWN_BAD, *PKNOWN_BAD;

typedef struct _KNOWN_FILE
{
    ULONG Magic;
    ULONG Size;
    KNOWN Files[SETS][WAYS];
    KNOWN_BAD Bad[BAD_FILES];
    ULONG NextBad;
    ULONG Reserved;
    BYTE Hash[PG_HASH_SIZE];            /* of everything above, for a file that the power cut in half */
} KNOWN_FILE, *PKNOWN_FILE;

static CRITICAL_SECTION KnownLock;
static PKNOWN_FILE Known;
static WCHAR szKnown[MAX_PATH];
static BOOL bChanged;
static DWORD dwSaved;

static
USHORT
Today(VOID)
{
    FILETIME ft;

    GetSystemTimeAsFileTime(&ft);
    return (USHORT)((((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime) / ((ULONGLONG)24 * 60 * 60 * 10000000));
}

static
PKNOWN
Find(const BYTE *Hash)
{
    PKNOWN Set = Known->Files[*(const ULONG*)Hash % SETS];
    ULONG i;

    for (i = 0; i < WAYS; i++)
    {
        if (Set[i].Flags && !memcmp(Set[i].Hash, Hash, PG_HASH_SIZE))
            return &Set[i];
    }
    return NULL;
}

ULONG
PgRecall(const BYTE *Hash)
{
    ULONGLONG Lists = PgLists();
    ULONG Answer = PG_RECALL_NEW;
    USHORT Day = Today(), Age;
    PKNOWN File;

    EnterCriticalSection(&KnownLock);
    File = Known ? Find(Hash) : NULL;
    if (File)
    {
        if (File->UsedDay != Day)
        {
            File->UsedDay = Day;
            bChanged = TRUE;
        }
        Age = Day - File->CheckedDay;       /* huge if the clock went back */
        if (File->Lists == Lists)
            Answer = PG_RECALL_CLEAN;
        else if (Age > TOO_OLD || ((File->Flags & PG_KNOWN_WEAK) && PgHasBigList()))
            Answer = PG_RECALL_NEW;
        else if (Age < AGAIN && ((File->Flags & PG_KNOWN_SLOW) || (USHORT)(Day - File->FirstDay) > YOUNG))
            Answer = PG_RECALL_CLEAN;
        else
            Answer = PG_RECALL_AGAIN;
    }
    LeaveCriticalSection(&KnownLock);
    return Answer;
}

VOID
PgRemember(const BYTE *Hash, ULONGLONG Lists, USHORT Flags)
{
    USHORT Day = Today();
    PKNOWN File, Set;
    ULONG i;

    EnterCriticalSection(&KnownLock);
    if (Known)
    {
        for (i = 0; i < BAD_FILES; i++)
        {
            if (Known->Bad[i].InUse && !memcmp(Known->Bad[i].Finding.Hash, Hash, PG_HASH_SIZE))
                Known->Bad[i].InUse = FALSE;
        }
        File = Find(Hash);
        if (!File)
        {
            /* The place of the one that nobody has needed for the longest time */
            Set = Known->Files[*(const ULONG*)Hash % SETS];
            File = &Set[0];
            for (i = 0; i < WAYS && File->Flags; i++)
            {
                if (!Set[i].Flags || Set[i].UsedDay < File->UsedDay)
                    File = &Set[i];
            }
            ZeroMemory(File, sizeof(*File));
            CopyMemory(File->Hash, Hash, PG_HASH_SIZE);
            File->FirstDay = Day;
        }
        File->Lists = Lists;
        File->CheckedDay = File->UsedDay = Day;
        File->Flags = PG_KNOWN_CLEAN | Flags;
        bChanged = TRUE;
    }
    LeaveCriticalSection(&KnownLock);
}

VOID
PgForget(const BYTE *Hash)
{
    PKNOWN File;

    EnterCriticalSection(&KnownLock);
    File = Known ? Find(Hash) : NULL;
    if (File)
    {
        ZeroMemory(File, sizeof(*File));
        bChanged = TRUE;
    }
    LeaveCriticalSection(&KnownLock);
}

/* A bad file that takes long to look at would slip through again the next time */
VOID
PgRememberBad(const PG_FINDING *Finding, ULONGLONG Lists)
{
    PKNOWN_BAD Bad;
    ULONG i;

    PgForget(Finding->Hash);
    EnterCriticalSection(&KnownLock);
    if (Known)
    {
        for (i = 0; i < BAD_FILES; i++)
        {
            if (Known->Bad[i].InUse && !memcmp(Known->Bad[i].Finding.Hash, Finding->Hash, PG_HASH_SIZE))
                break;
        }
        Bad = &Known->Bad[i < BAD_FILES ? i : Known->NextBad++ % BAD_FILES];
        Bad->Finding = *Finding;
        Bad->Lists = Lists;
        Bad->InUse = TRUE;
        bChanged = TRUE;
    }
    LeaveCriticalSection(&KnownLock);
}

/* The next lists may know better, so this only counts for the same ones */
BOOL
PgRecallBad(const BYTE *Hash, PPG_FINDING Finding)
{
    ULONGLONG Lists = PgLists();
    BOOL bFound = FALSE;
    ULONG i;

    EnterCriticalSection(&KnownLock);
    for (i = 0; Known && i < BAD_FILES && !bFound; i++)
    {
        if (Known->Bad[i].InUse && Known->Bad[i].Lists == Lists && !memcmp(Known->Bad[i].Finding.Hash, Hash, PG_HASH_SIZE))
        {
            *Finding = Known->Bad[i].Finding;
            bFound = TRUE;
        }
    }
    LeaveCriticalSection(&KnownLock);
    return bFound;
}

/* KEEPING IT *****************************************************************/

static
VOID
HashOf(const KNOWN_FILE *File, BYTE *Hash)
{
    PgHashMemory(File, FIELD_OFFSET(KNOWN_FILE, Hash), Hash);
}

/* Losing this costs time and nothing else, so no fuss when it can't be written */
VOID
PgSaveKnown(BOOL bNow)
{
    WCHAR szNew[MAX_PATH];
    PKNOWN_FILE Copy = NULL;
    HANDLE hFile;
    DWORD cb;
    BOOL bOk;

    EnterCriticalSection(&KnownLock);
    if (Known && szKnown[0] && bChanged && (bNow || GetTickCount() - dwSaved > SAVE_PAUSE))
    {
        Copy = HeapAlloc(GetProcessHeap(), 0, sizeof(*Copy));
        if (Copy)
            CopyMemory(Copy, Known, sizeof(*Copy));
        bChanged = FALSE;
        dwSaved = GetTickCount();
    }
    LeaveCriticalSection(&KnownLock);
    if (!Copy)
        return;

    HashOf(Copy, Copy->Hash);
    StringCchPrintfW(szNew, _countof(szNew), L"%s.new", szKnown);
    hFile = CreateFileW(szNew, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (hFile != INVALID_HANDLE_VALUE)
    {
        bOk = WriteFile(hFile, Copy, sizeof(*Copy), &cb, NULL) && cb == sizeof(*Copy);
        CloseHandle(hFile);
        if (!bOk || !MoveFileExW(szNew, szKnown, MOVEFILE_REPLACE_EXISTING))
            DeleteFileW(szNew);
    }
    HeapFree(GetProcessHeap(), 0, Copy);
}

VOID
PgInitKnown(VOID)
{
    BYTE Hash[PG_HASH_SIZE];
    HANDLE hFile;
    DWORD cb = 0;
    BOOL bOk = FALSE;

    InitializeCriticalSection(&KnownLock);
    dwSaved = GetTickCount();
    Known = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Known));
    if (!Known)
        return;

    /* Whoever could write here could tell us that anything is clean */
    if (PgPrivateFolder(L"Known", szKnown, _countof(szKnown)) &&
        SUCCEEDED(StringCchCatW(szKnown, _countof(szKnown), L"\\files.dat")))
    {
        hFile = CreateFileW(szKnown, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (hFile != INVALID_HANDLE_VALUE)
        {
            bOk = GetFileSize(hFile, NULL) == sizeof(*Known) &&
                  ReadFile(hFile, Known, sizeof(*Known), &cb, NULL) && cb == sizeof(*Known) &&
                  Known->Magic == MAGIC && Known->Size == sizeof(*Known);
            CloseHandle(hFile);
        }
        if (bOk)
        {
            HashOf(Known, Hash);
            bOk = !memcmp(Hash, Known->Hash, sizeof(Hash));
        }
    }
    else
    {
        szKnown[0] = 0;
    }
    if (!bOk)
    {
        ZeroMemory(Known, sizeof(*Known));
        Known->Magic = MAGIC;
        Known->Size = sizeof(*Known);
    }
}
