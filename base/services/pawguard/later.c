/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Looks at files while nobody waits for the answer
 *
 * Two kinds come here: files that ClamAV needs longer for than somebody wants to wait, and files that were
 * clean before, but not yet compared with the newest virus lists. Their programs run already. If one turns
 * out to be bad, it is ended and locked up then.
 */

#include "pawguard.h"
#include <psapi.h>

#define MAX_LATER       512
#define START_PAUSE     60000           /* leave PawOS alone while it is starting */

typedef struct _LATER
{
    BYTE Hash[PG_HASH_SIZE];            /* all zero if nobody has read the whole file yet */
    WCHAR Path[PAWGUARD_MAX_PATH];
} LATER, *PLATER;

static CRITICAL_SECTION LaterLock;
static PLATER Later;                    /* a ring */
static ULONG LaterFirst, LaterCount;
static HANDLE hLater, hStop;
static const BYTE NoHash[PG_HASH_SIZE];

/* THE WAITING LIST ***********************************************************/

/* Hash is NULL if it isn't known */
VOID
PgLookLater(PCWSTR Path, const BYTE *Hash)
{
    PLATER Entry;
    ULONG i;

    if (!Later || !Path || !Path[0])
        return;
    if (!Hash)
        Hash = NoHash;
    EnterCriticalSection(&LaterLock);
    for (i = 0; i < LaterCount; i++)
    {
        Entry = &Later[(LaterFirst + i) % MAX_LATER];
        if (!memcmp(Entry->Hash, Hash, PG_HASH_SIZE) && (Hash != NoHash || !_wcsicmp(Entry->Path, Path)))
            break;
    }
    /* No place left: it isn't remembered as clean either, so it comes back at its next start */
    if (i == LaterCount && LaterCount < MAX_LATER)
    {
        Entry = &Later[(LaterFirst + LaterCount++) % MAX_LATER];
        CopyMemory(Entry->Hash, Hash, PG_HASH_SIZE);
        StringCchCopyW(Entry->Path, _countof(Entry->Path), Path);
        SetEvent(hLater);
    }
    LeaveCriticalSection(&LaterLock);
}

static
BOOL
TakeLater(PLATER Out)
{
    BOOL bFound = FALSE;

    EnterCriticalSection(&LaterLock);
    if (LaterCount)
    {
        *Out = Later[LaterFirst];
        LaterFirst = (LaterFirst + 1) % MAX_LATER;
        LaterCount--;
        bFound = TRUE;
    }
    LeaveCriticalSection(&LaterLock);
    return bFound;
}

/* BAD AFTER ALL **************************************************************/

/* A DLL can't be locked up while programs have it loaded. Parts of PawOS aren't ended for it: the PC would go down
   with them. The file stays then, and isn't let in again. */
static
BOOL
Uses(HANDLE hProcess, PCWSTR NtPath)
{
    WCHAR szPath[PAWGUARD_MAX_PATH];
    MEMORY_BASIC_INFORMATION Info;
    PVOID Last = NULL;
    PBYTE Address = NULL;

    /* Not with EnumProcessModules: that misses the DLLs of 32-bit programs */
    while (VirtualQueryEx(hProcess, Address, &Info, sizeof(Info)) == sizeof(Info) &&
           (PBYTE)Info.BaseAddress + Info.RegionSize > Address)
    {
        if (Info.State == MEM_COMMIT && Info.Type == MEM_IMAGE && Info.AllocationBase != Last)
        {
            Last = Info.AllocationBase;
            if (GetMappedFileNameW(hProcess, Last, szPath, _countof(szPath)) && !_wcsicmp(szPath, NtPath))
                return TRUE;
        }
        Address = (PBYTE)Info.BaseAddress + Info.RegionSize;
    }
    return FALSE;
}

static
VOID
StopUsers(PCWSTR NtPath)
{
    DWORD Ids[2048];
    WCHAR szPath[PAWGUARD_MAX_PATH];
    HANDLE hProcess;
    DWORD cb, i;

    if (!EnumProcesses(Ids, sizeof(Ids), &cb))
        return;
    for (i = 0; i < cb / sizeof(DWORD); i++)
    {
        if (!Ids[i] || Ids[i] == GetCurrentProcessId())
            continue;
        hProcess = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | SYNCHRONIZE, FALSE, Ids[i]);
        if (!hProcess)
            continue;
        if (GetProcessImageFileNameW(hProcess, szPath, _countof(szPath)) && !PgIsSystemPath(szPath) &&
            Uses(hProcess, NtPath) && TerminateProcess(hProcess, STATUS_VIRUS_INFECTED))
        {
            WaitForSingleObject(hProcess, 5000);
        }
        CloseHandle(hProcess);
    }
}

/* The way the kernel names it: \??\C:\file is \Device\HarddiskVolume1\file there */
static
VOID
DevicePath(PCWSTR Path, PWSTR Out, SIZE_T cchOut)
{
    WCHAR szDrive[3] = L"A:", szTarget[MAX_PATH];

    if (!wcsncmp(Path, L"\\??\\", 4) && Path[4] && Path[5] == L':')
    {
        szDrive[0] = Path[4];
        if (QueryDosDeviceW(szDrive, szTarget, _countof(szTarget)))
        {
            StringCchPrintfW(Out, cchOut, L"%s%s", szTarget, Path + 6);
            return;
        }
    }
    StringCchCopyW(Out, cchOut, Path);
}

/* Ends everything that runs from this file or has it loaded */
static
VOID
StopAll(PCWSTR Path)
{
    WCHAR szPath[PAWGUARD_MAX_PATH];

    /* A wrong entry on the list must never take PawOS apart */
    if (!PgIsSystemPath(Path))
    {
        DevicePath(Path, szPath, _countof(szPath));
        PgStopProgram(szPath);
        StopUsers(szPath);
    }
}

/* Its program may be running already */
VOID
PgLateBad(PCWSTR Path, const PG_FINDING *Finding)
{
    StopAll(Path);
    PgHandleBadFile(Path, Finding);
}

/* Opens the file again and looks if it still is the same one. Bad: what was wrong with it, if that is known.
   Then it doesn't get away by deleting or changing its file while it runs. */
static
VOID
LookAgain(PCWSTR Path, const BYTE *Hash, const PG_FINDING *Bad)
{
    PG_SOURCE Source = { NULL };
    PG_FINDING Finding;
    ULONG Verdict;

    Source.hFile = PgOpenNtPath(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN);
    if (Source.hFile == INVALID_HANDLE_VALUE)
    {
        if (Bad)
            PgLateBad(Path, Bad);
        return;
    }
    Source.bQuiet = TRUE;
    Source.Path = Path;
    Verdict = PgScan(&Source, TRUE, &Finding);
    CloseHandle(Source.hFile);
    if (memcmp(Hash, NoHash, PG_HASH_SIZE) && memcmp(Finding.Hash, Hash, PG_HASH_SIZE))
    {
        if (Bad)
            StopAll(Path);          /* but this file is another one, so it stays where it is */
        return;
    }

    if (Verdict == PAWGUARD_VERDICT_BAD)
    {
        PgLateBad(Path, &Finding);
    }
    else if (Finding.bDoubt)
    {
        PgDoubt(Path, &Finding);
    }
}

/* A bad program that isn't where it was started any more may have another name by now, and PawOS starts it
   from memory without asking us. The usual trick is a new name in the same folder. Size: what the lane had. */
static
VOID
LookAround(PCWSTR Path, const BYTE *Hash, ULONG Size)
{
    WCHAR szFolder[PAWGUARD_MAX_PATH], szPath[PAWGUARD_MAX_PATH + 4];
    WIN32_FIND_DATAW Find;
    HANDLE hFind;
    PWSTR Slash;

    PgFriendlyPath(Path, szFolder, _countof(szFolder));
    Slash = wcsrchr(szFolder, L'\\');
    if (!Slash || GetFileAttributesW(szFolder) != INVALID_FILE_ATTRIBUTES)
        return;
    Slash[1] = 0;
    StringCchPrintfW(szPath, _countof(szPath), L"%s*", szFolder);
    hFind = FindFirstFileW(szPath, &Find);
    if (hFind == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if ((Find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (Size < PG_ENGINE_MEMORY ? Find.nFileSizeHigh || Find.nFileSizeLow != Size :
                                       !Find.nFileSizeHigh && Find.nFileSizeLow < Size))
        {
            continue;
        }
        if (SUCCEEDED(StringCchPrintfW(szPath, _countof(szPath), L"\\??\\%s%s", szFolder, Find.cFileName)))
            LookAgain(szPath, Hash, NULL);
    }
    while (FindNextFileW(hFind, &Find));
    FindClose(hFind);
}

/* The kernel only asks when a program comes from the drive. One that runs since yesterday isn't asked about
   again, so with new lists we look for ourselves. */
static
VOID
LookAtRunning(VOID)
{
    WCHAR szPath[PAWGUARD_MAX_PATH];
    DWORD Ids[2048];
    HANDLE hProcess;
    DWORD cb, i;

    if (!EnumProcesses(Ids, sizeof(Ids), &cb))
        return;
    for (i = 0; i < cb / sizeof(DWORD); i++)
    {
        if (!Ids[i] || PgIsEngine(Ids[i]))
            continue;
        hProcess = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, Ids[i]);
        if (!hProcess)
            continue;
        if (GetProcessImageFileNameW(hProcess, szPath, _countof(szPath)))
            PgLookLater(szPath, NULL);
        CloseHandle(hProcess);
    }
}

static
DWORD
WINAPI
LaterThread(PVOID Parameter)
{
    static LATER Entry;
    ULONGLONG Lists = 0;
    HANDLE Wait[2] = { hStop, hLater };
    DWORD Start;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    if (WaitForSingleObject(hStop, START_PAUSE) != WAIT_TIMEOUT)
        return 0;
    for (;;)
    {
        if (WaitForMultipleObjects(2, Wait, FALSE, 60000) == WAIT_OBJECT_0)
            return 0;
        if (PgEnginesReady() && Lists != PgLists())
        {
            Lists = PgLists();
            LookAtRunning();
        }
        for (;;)
        {
            while (!PgEnginesReady())
            {
                if (WaitForSingleObject(hStop, 5000) != WAIT_TIMEOUT)
                    return 0;
            }
            if (!TakeLater(&Entry))
                break;
            Start = GetTickCount();
            LookAgain(Entry.Path, Entry.Hash, NULL);
            /* Half of the time at most, so that fans stay quiet */
            if (WaitForSingleObject(hStop, min(GetTickCount() - Start, 5000)) != WAIT_TIMEOUT)
                return 0;
        }
    }
}

/* FILES THAT TAKE LONG *******************************************************/

/* A thread for each file, there are never more than lanes */
static
DWORD
WINAPI
LateThread(PVOID Parameter)
{
    PPG_LANE Lane = Parameter;
    PG_FINDING Finding;
    WCHAR szPath[PAWGUARD_MAX_PATH];
    ULONGLONG Lists;
    ULONG Result, Size;
    BOOL bIgnore;

    if (!PgWaitLane(Lane, PG_STUCK))
        PgBreakLane(Lane);
    Lists = Lane->Lists;
    Size = Lane->Size;
    bIgnore = Lane->bIgnore;
    Result = PgLaneResult(Lane);
    if (!bIgnore && Result == PG_LANE_BAD)
        PgLaneIsExact(Lane, PG_STUCK);
    Finding = Lane->Finding;
    StringCchCopyW(szPath, _countof(szPath), Lane->Path);
    if (!bIgnore)
    {
        if (Result == PG_LANE_BAD && Lane->bWhole)
            PgRememberBad(&Finding, Lists);
        else if (Result != PG_LANE_BAD && Result != PG_LANE_UNKNOWN && Lane->bWhole)
            PgRemember(Finding.Hash, Lists, (Result == PG_LANE_SLOW ? PG_KNOWN_SLOW : 0) | (Lane->bWeak ? PG_KNOWN_WEAK : 0));
    }
    PgLeaveLane(Lane);

    if (!bIgnore && szPath[0])
    {
        if (Result == PG_LANE_BAD)
        {
            LookAround(szPath, Finding.Hash, Size);
            LookAgain(szPath, Finding.Hash, &Finding);
        }
        else if (Result == PG_LANE_UNKNOWN)
            PgLookLater(szPath, Finding.Hash);      /* new lists came in the middle of it */
    }
    return 0;
}

/* The caller can't wait any longer. The lane isn't its own any more after this. */
VOID
PgFinishLater(PPG_LANE Lane, PCWSTR Path, BOOL bIgnore)
{
    HANDLE hThread;

    StringCchCopyW(Lane->Path, _countof(Lane->Path), Path ? Path : L"");
    Lane->bIgnore = bIgnore;
    PgMakeLaneLate(Lane);
    hThread = CreateThread(NULL, 0, LateThread, Lane, 0, NULL);
    if (hThread)
    {
        CloseHandle(hThread);
    }
    else
    {
        PgBreakLane(Lane);
        PgLeaveLane(Lane);
    }
}

VOID
PgInitLater(HANDLE hStopEvent)
{
    HANDLE hThread;

    hStop = hStopEvent;
    InitializeCriticalSection(&LaterLock);
    hLater = CreateEventW(NULL, FALSE, FALSE, NULL);
    Later = HeapAlloc(GetProcessHeap(), 0, MAX_LATER * sizeof(*Later));
    hThread = CreateThread(NULL, 0, LaterThread, NULL, 0, NULL);
    if (hThread)
        CloseHandle(hThread);
}
