/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The list of drivers that the free driver review has checked, or has taken back
 *
 * %SystemRoot%\PawGuard\checked-drivers.txt comes with the daily lists. "pawupdate.exe /lists" has checked who signed it.
 * The first line is "# PAWOS DRIVERS <number> <year>-<month>-<day>", then one driver a line: SHA-256, blank, c or p,
 * blank, name. c = checked, p = taken back. Sorted by fingerprint.
 *
 * A machine signs this list every day, so its key is easier to steal than the one for updates. That is why the list can
 * do so little: it spares people a question, or has it asked again. It can't lock up a file, and it has no say about
 * PawOS's own drivers or about what a person has answered. See README.md, "The checked list".
 */

#include "pawguard.h"

#define CHECKED_HEAD    "# PAWOS DRIVERS "
#define CHECKED_MAX     (64 * 1024 * 1024)
#define CHECKED_DAYS    30      /* an older list doesn't wave anything through */
#define DAY             ((ULONGLONG)24 * 60 * 60 * 10000000)

typedef struct _CHECKED
{
    BYTE Hash[PG_HASH_SIZE];
    BYTE Letter;
} CHECKED, *PCHECKED;

static CRITICAL_SECTION CheckedLock;
static PCHECKED Entries;            /* sorted by hash */
static ULONG Count;
static ULONGLONG Made;              /* the day it was signed */
static FILETIME FileTime;
static volatile LONG Turn;

static
int
__cdecl
Compare(const void *a, const void *b)
{
    return memcmp(((const CHECKED*)a)->Hash, ((const CHECKED*)b)->Hash, PG_HASH_SIZE);
}

static
BOOL
ReadHead(PCSTR Line, PULONGLONG Time)
{
    SYSTEMTIME Day = { 0 };
    PSTR End;
    FILETIME ft;

    if (strncmp(Line, CHECKED_HEAD, sizeof(CHECKED_HEAD) - 1))
        return FALSE;
    Line += sizeof(CHECKED_HEAD) - 1;
    if (!strtoul(Line, &End, 10) || *End != ' ')
        return FALSE;
    Day.wYear = (WORD)strtoul(End + 1, &End, 10);
    if (*End != '-')
        return FALSE;
    Day.wMonth = (WORD)strtoul(End + 1, &End, 10);
    if (*End != '-')
        return FALSE;
    Day.wDay = (WORD)strtoul(End + 1, &End, 10);
    if ((*End && *End != '\r') || !SystemTimeToFileTime(&Day, &ft))
        return FALSE;
    *Time = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return TRUE;
}

/* Read again when the file has changed. Without a file, or with one that makes no sense, nobody is checked. */
VOID
PgLoadChecked(VOID)
{
    BY_HANDLE_FILE_INFORMATION Info;
    WCHAR szPath[MAX_PATH];
    PCHECKED New = NULL, Old;
    PSTR Text = NULL, Line, Next;
    ULONG Lines = 1, Found = 0, i;
    ULONGLONG Time = 0;
    HANDLE hFile;
    DWORD cb;

    GetWindowsDirectoryW(szPath, _countof(szPath));
    StringCchCatW(szPath, _countof(szPath), L"\\PawGuard\\checked-drivers.txt");
    hFile = CreateFileW(szPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    if (!GetFileInformationByHandle(hFile, &Info) || Info.nFileSizeHigh || Info.nFileSizeLow > CHECKED_MAX ||
        CompareFileTime(&Info.ftLastWriteTime, &FileTime) == 0)
    {
        goto Done;
    }
    Text = HeapAlloc(GetProcessHeap(), 0, Info.nFileSizeLow + 1);
    if (!Text || !ReadFile(hFile, Text, Info.nFileSizeLow, &cb, NULL))
        goto Done;
    Text[cb] = 0;
    for (i = 0; i < cb; i++)
        Lines += Text[i] == '\n';
    New = HeapAlloc(GetProcessHeap(), 0, Lines * sizeof(*New));
    if (!New)
        goto Done;

    for (Line = Text; Line; Line = Next)
    {
        Next = strchr(Line, '\n');
        if (Next)
            *Next++ = 0;
        if (Line == Text)
        {
            if (!ReadHead(Line, &Time))
                break;
            continue;
        }
        if (strlen(Line) < PG_HASH_SIZE * 2 + 2 || !PgTextToHash(Line, New[Found].Hash) ||
            Line[PG_HASH_SIZE * 2] != ' ' ||
            (Line[PG_HASH_SIZE * 2 + 1] != 'c' && Line[PG_HASH_SIZE * 2 + 1] != 'p'))
        {
            continue;
        }
        New[Found++].Letter = Line[PG_HASH_SIZE * 2 + 1];
    }
    qsort(New, Found, sizeof(*New), Compare);
    /* The same driver twice: "taken back" counts */
    for (i = 1; i < Found; i++)
    {
        if (!Compare(&New[i - 1], &New[i]) && (New[i - 1].Letter == 'p' || New[i].Letter == 'p'))
            New[i - 1].Letter = New[i].Letter = 'p';
    }
    for (i = Found; i-- > 1; )
    {
        if (!Compare(&New[i - 1], &New[i]) && New[i].Letter == 'p')
            New[i - 1].Letter = 'p';
    }

    EnterCriticalSection(&CheckedLock);
    Old = Entries;
    Entries = New;
    Count = Found;
    Made = Time;
    FileTime = Info.ftLastWriteTime;
    LeaveCriticalSection(&CheckedLock);
    InterlockedIncrement(&Turn);
    if (Old)
        HeapFree(GetProcessHeap(), 0, Old);

Done:
    if (Text)
        HeapFree(GetProcessHeap(), 0, Text);
    CloseHandle(hFile);
}

VOID
PgInitChecked(VOID)
{
    InitializeCriticalSection(&CheckedLock);
    PgLoadChecked();
}

/* Changes with every new list */
LONG
PgCheckedTurn(VOID)
{
    return Turn;
}

/* Returns 'c' (checked), 'p' (taken back) or 0. What the other lists warn about was never checked. */
CHAR
PgAskChecked(const BYTE *Hash)
{
    ULONGLONG Now;
    PCHECKED Entry = NULL;
    CHAR Letter = 0;
    CHECKED Key;
    FILETIME ft;

    CopyMemory(Key.Hash, Hash, sizeof(Key.Hash));
    GetSystemTimeAsFileTime(&ft);
    Now = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    EnterCriticalSection(&CheckedLock);
    if (Count)
        Entry = bsearch(&Key, Entries, Count, sizeof(*Entries), Compare);
    if (Entry)
        Letter = Entry->Letter;
    /* Somebody could keep this PC from getting new lists, to hide that a driver was taken back */
    if (Letter == 'c' && Now > Made + CHECKED_DAYS * DAY)
        Letter = 0;
    LeaveCriticalSection(&CheckedLock);
    if (Letter == 'c' && PgIsListed(Hash))
        Letter = 0;
    return Letter;
}
