/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Looks inside a file and says if it is on the wanted list
 *
 * This is the small engine of our own. The big ones (ClamAV, YARA-X) will be asked from here.
 */

#include "pawguard.h"
#include "engines/engine.h"
#include <mbedtls/sha256.h>

#define CHUNK_SIZE      (256 * 1024)
#define EICAR_LENGTH    68

/* On the lists: a driver of a real product that attackers use, too. Not bad, but worth a word of warning. */
#define LEVEL_MISUSED   4

typedef struct _WANTED
{
    BYTE Hash[PG_HASH_SIZE];
    ULONG Level;
    WCHAR Name[PAWGUARD_MAX_NAME];
} WANTED, *PWANTED;

static CRITICAL_SECTION WantedLock;

/* What the first one says counts. So a new list can correct the one that PawOS came with. */
static struct
{
    PCWSTR File;
    PWANTED Entries;                /* sorted by hash */
    ULONG Count;
    FILETIME Time;
} Lists[] =
{
    { L"wanted.txt" },
    { L"known-drivers.txt" },       /* see lists/makedrivers.py */
};

/* The EICAR test file: harmless, and every scanner in the world reports it. It is stored
   with each byte changed, so that other scanners don't report this program instead. */
static const BYTE Eicar[EICAR_LENGTH] =
{
    0x02, 0x6F, 0x15, 0x7B, 0x0A, 0x7F, 0x1A, 0x1B, 0x0A, 0x01, 0x6E, 0x06,
    0x0A, 0x00, 0x02, 0x6F, 0x6E, 0x72, 0x0A, 0x04, 0x73, 0x6D, 0x19, 0x19,
    0x73, 0x6D, 0x27, 0x7E, 0x1F, 0x13, 0x19, 0x1B, 0x08, 0x77, 0x09, 0x0E,
    0x1B, 0x14, 0x1E, 0x1B, 0x08, 0x1E, 0x77, 0x1B, 0x14, 0x0E, 0x13, 0x0C,
    0x13, 0x08, 0x0F, 0x09, 0x77, 0x0E, 0x1F, 0x09, 0x0E, 0x77, 0x1C, 0x13,
    0x16, 0x1F, 0x7B, 0x7E, 0x12, 0x71, 0x12, 0x70,
};
#define EICAR_KEY 0x5A

void
mbedtls_platform_zeroize(void *buf, size_t len)
{
    SecureZeroMemory(buf, len);
}

VOID
PgHashToText(const BYTE *Hash, WCHAR Text[PG_HASH_SIZE * 2 + 1])
{
    ULONG i;

    for (i = 0; i < PG_HASH_SIZE; i++)
        StringCchPrintfW(Text + i * 2, 3, L"%02x", Hash[i]);
}

BOOL
PgTextToHash(PCSTR Text, BYTE *Hash)
{
    ULONG i;

    for (i = 0; i < PG_HASH_SIZE * 2; i++)
    {
        CHAR c = Text[i];
        BYTE Value;

        if (c >= '0' && c <= '9') Value = c - '0';
        else if (c >= 'a' && c <= 'f') Value = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') Value = c - 'A' + 10;
        else return FALSE;

        if (i & 1) Hash[i / 2] |= Value;
        else Hash[i / 2] = Value << 4;
    }
    return TRUE;
}

static
int
__cdecl
CompareWanted(const void *a, const void *b)
{
    return memcmp(((const WANTED*)a)->Hash, ((const WANTED*)b)->Hash, PG_HASH_SIZE);
}

/* THE WANTED LIST ************************************************************/

VOID
PgInitScan(VOID)
{
    InitializeCriticalSection(&WantedLock);
    PgLoadWanted();
}

/* %SystemRoot%\PawGuard\wanted.txt, one program a line: SHA-256, level 0 to 3, name.
   Read again when the file has changed. A list that can't be read keeps the old one. */
static
VOID
LoadList(ULONG List)
{
    WCHAR szPath[MAX_PATH];
    BY_HANDLE_FILE_INFORMATION Info;
    PWANTED NewList = NULL, OldList;
    ULONG Count = 0, Lines = 1;
    PSTR Text = NULL, Line, Next;
    HANDLE hFile;
    DWORD cbRead, i;

    GetWindowsDirectoryW(szPath, _countof(szPath));
    StringCchCatW(szPath, _countof(szPath), L"\\PawGuard\\");
    StringCchCatW(szPath, _countof(szPath), Lists[List].File);
    hFile = CreateFileW(szPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return;

    if (!GetFileInformationByHandle(hFile, &Info) || Info.nFileSizeHigh ||
        Info.nFileSizeLow > 256 * 1024 * 1024 ||
        CompareFileTime(&Info.ftLastWriteTime, &Lists[List].Time) == 0)
    {
        goto Done;
    }

    Text = HeapAlloc(GetProcessHeap(), 0, Info.nFileSizeLow + 1);
    if (!Text || !ReadFile(hFile, Text, Info.nFileSizeLow, &cbRead, NULL))
        goto Done;
    Text[cbRead] = 0;

    for (i = 0; i < cbRead; i++)
        Lines += Text[i] == '\n';
    NewList = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Lines * sizeof(*NewList));
    if (!NewList)
        goto Done;

    for (Line = Text; Line; Line = Next)
    {
        PWANTED Entry = &NewList[Count];
        PSTR End;

        Next = strchr(Line, '\n');
        if (Next) *Next++ = 0;
        End = Line + strlen(Line);
        while (End > Line && (End[-1] == '\r' || End[-1] == ' ')) *--End = 0;

        /* hash, blank, level, blank, name */
        if (End - Line < PG_HASH_SIZE * 2 + 4 || !PgTextToHash(Line, Entry->Hash))
            continue;
        Line += PG_HASH_SIZE * 2;
        if (Line[0] != ' ' || Line[1] < '0' || Line[1] > '4' || Line[2] != ' ')
            continue;
        Entry->Level = Line[1] - '0';
        if (!MultiByteToWideChar(CP_UTF8, 0, Line + 3, -1, Entry->Name, _countof(Entry->Name)))
            StringCchCopyW(Entry->Name, _countof(Entry->Name), L"?");
        Count++;
    }
    qsort(NewList, Count, sizeof(*NewList), CompareWanted);

    EnterCriticalSection(&WantedLock);
    OldList = Lists[List].Entries;
    Lists[List].Entries = NewList;
    Lists[List].Count = Count;
    Lists[List].Time = Info.ftLastWriteTime;
    LeaveCriticalSection(&WantedLock);
    if (OldList)
        HeapFree(GetProcessHeap(), 0, OldList);

Done:
    if (Text)
        HeapFree(GetProcessHeap(), 0, Text);
    CloseHandle(hFile);
}

VOID
PgLoadWanted(VOID)
{
    ULONG i;

    for (i = 0; i < _countof(Lists); i++)
        LoadList(i);
}

static
BOOL
FindWanted(const BYTE *Hash, PWANTED Found)
{
    PWANTED Entry = NULL;
    WANTED Key;
    ULONG i;

    CopyMemory(Key.Hash, Hash, sizeof(Key.Hash));
    EnterCriticalSection(&WantedLock);
    for (i = 0; i < _countof(Lists) && !Entry; i++)
    {
        if (Lists[i].Count)
            Entry = bsearch(&Key, Lists[i].Entries, Lists[i].Count, sizeof(WANTED), CompareWanted);
    }
    if (Entry)
        *Found = *Entry;
    LeaveCriticalSection(&WantedLock);
    return Entry != NULL;
}

BOOL
PgIsMisused(const BYTE *Hash, PWSTR Name, ULONG cchName)
{
    WANTED Entry;

    if (!FindWanted(Hash, &Entry) || Entry.Level != LEVEL_MISUSED)
        return FALSE;
    StringCchCopyW(Name, cchName, Entry.Name);
    return TRUE;
}

/* Does one of these lists have anything at all to say about it? */
BOOL
PgIsListed(const BYTE *Hash)
{
    WANTED Entry;

    return FindWanted(Hash, &Entry);
}

ULONG
PgKnownCount(VOID)
{
    return Lists[0].Count + Lists[1].Count + 1;     /* and the test file */
}

/* Files that every engine found clean, so that copies and second looks are quick. Forgotten when
   an engine gets ready, because it may have new rules. */
#define CLEAN_FILES     4096
static BYTE CleanFiles[CLEAN_FILES][PG_HASH_SIZE];
static ULONG CleanTurn;

/* What somebody decided about a file, kept under its fingerprint */
#define SAID_TRUST      1
#define SAID_DISTRUST   2

static
DWORD
ReadSaid(PCWSTR Name)
{
    DWORD dwSaid = 0, cb = sizeof(dwSaid), dwType;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, PG_KEY L"\\Trusted", 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(hKey, Name, NULL, &dwType, (PBYTE)&dwSaid, &cb) != ERROR_SUCCESS || dwType != REG_DWORD)
            dwSaid = 0;
        RegCloseKey(hKey);
    }
    return dwSaid;
}

static
BOOL
WriteSaid(PCWSTR Name, DWORD dwSaid)
{
    LONG lError;
    HKEY hKey;

    lError = RegCreateKeyExW(HKEY_LOCAL_MACHINE, PG_KEY L"\\Trusted", 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL);
    if (lError == ERROR_SUCCESS)
    {
        lError = RegSetValueExW(hKey, Name, 0, REG_DWORD, (PBYTE)&dwSaid, sizeof(dwSaid));
        RegCloseKey(hKey);
    }
    return lError == ERROR_SUCCESS;
}

static
DWORD
WhatTheUserSaid(const BYTE *Hash)
{
    WCHAR szName[PG_HASH_SIZE * 2 + 1];

    PgHashToText(Hash, szName);
    return ReadSaid(szName);
}

static
BOOL
RememberSaid(const BYTE *Hash, DWORD dwSaid)
{
    WCHAR szName[PG_HASH_SIZE * 2 + 1];

    PgHashToText(Hash, szName);
    return WriteSaid(szName, dwSaid);
}

/* Not a fingerprint, so the two can't be mixed up */
static
VOID
MakerAndName(const PG_FINDING *Finding, PWSTR Out, SIZE_T cchOut)
{
    StringCchPrintfW(Out, cchOut, L"%s: %s", Finding->Maker, Finding->Name);
}

BOOL
PgTrustMaker(const PG_FINDING *Finding)
{
    WCHAR szName[PAWGUARD_MAX_NAME + 40];

    MakerAndName(Finding, szName, _countof(szName));
    return WriteSaid(szName, SAID_TRUST);
}

BOOL
PgTrust(const BYTE *Hash)
{
    return RememberSaid(Hash, SAID_TRUST);
}

BOOL
PgDistrust(const BYTE *Hash)
{
    BOOL bOk = RememberSaid(Hash, SAID_DISTRUST);

    /* It was put there when the question came up */
    EnterCriticalSection(&WantedLock);
    ZeroMemory(CleanFiles[(*(const ULONG*)Hash) % CLEAN_FILES], PG_HASH_SIZE);
    LeaveCriticalSection(&WantedLock);
    return bOk;
}

/* LOOKING INSIDE *************************************************************/

/* As EICAR says: the text stands at the very start, and only blanks may follow */
static
BOOL
IsTestFile(const BYTE *Data, SIZE_T Size)
{
    SIZE_T i;

    if (Size < EICAR_LENGTH || Size > 128)
        return FALSE;
    for (i = 0; i < EICAR_LENGTH; i++)
    {
        if ((Data[i] ^ EICAR_KEY) != Eicar[i])
            return FALSE;
    }
    for (; i < Size; i++)
    {
        if (!strchr(" \t\r\n\x1A", Data[i]) || !Data[i])
            return FALSE;
    }
    return TRUE;
}

/* Reads from an open program. *pcbRead is 0 at the end. */
NTSTATUS
PgReadAt(const PG_SOURCE *Source, HANDLE hEvent, ULONGLONG Offset, PVOID Buffer, ULONG cb, PULONG pcbRead)
{
    PAWGUARD_READ Read = { Source->Id, Offset };
    LARGE_INTEGER Where;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;

    *pcbRead = 0;
    if (Source->hDevice)
    {
        Status = NtDeviceIoControlFile(Source->hDevice, hEvent, NULL, NULL, &Iosb, IOCTL_PAWGUARD_READ,
                                       &Read, sizeof(Read), Buffer, cb);
    }
    else
    {
        Where.QuadPart = Offset;
        Status = NtReadFile(Source->hFile, hEvent, NULL, NULL, &Iosb, Buffer, cb, &Where, NULL);
    }
    if (Status == STATUS_PENDING)
    {
        WaitForSingleObject(hEvent, INFINITE);
        Status = Iosb.Status;
    }
    if (Status == STATUS_END_OF_FILE)
        return STATUS_SUCCESS;
    if (NT_SUCCESS(Status))
        *pcbRead = (ULONG)Iosb.Information;
    return Status;
}

static
BOOL
IsKnownClean(const BYTE *Hash)
{
    ULONG Slot = (*(const ULONG*)Hash) % CLEAN_FILES, Turn = PgEngineTurn();
    BOOL bClean = FALSE;

    EnterCriticalSection(&WantedLock);
    if (Turn != CleanTurn)
    {
        ZeroMemory(CleanFiles, sizeof(CleanFiles));
        CleanTurn = Turn;
    }
    else
    {
        bClean = !memcmp(CleanFiles[Slot], Hash, PG_HASH_SIZE);
    }
    LeaveCriticalSection(&WantedLock);
    return bClean;
}

static
VOID
RememberClean(const BYTE *Hash, ULONG Turn)
{
    if (Turn != PgEngineTurn())
        return;
    EnterCriticalSection(&WantedLock);
    if (Turn == CleanTurn)
        CopyMemory(CleanFiles[(*(const ULONG*)Hash) % CLEAN_FILES], Hash, PG_HASH_SIZE);
    LeaveCriticalSection(&WantedLock);
}

static
ULONG
AskEngines(const PG_SOURCE *Source, HANDLE hEvent, PPG_FINDING Finding)
{
    ULONG Verdict = PAWGUARD_VERDICT_CLEAN, Size = 0, Turn = PgEngineTurn();
    BOOL bAll = TRUE, bWhole;
    PG_FINDING Again;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG cbRead;
    PBYTE Memory;

    Memory = PgBeginAsk();
    if (!Memory)
        return Verdict;

    while (Size < PG_ENGINE_MEMORY)
    {
        Status = PgReadAt(Source, hEvent, Size, Memory + Size, min(CHUNK_SIZE, PG_ENGINE_MEMORY - Size), &cbRead);
        if (!NT_SUCCESS(Status) || !cbRead)
            break;
        Size += cbRead;
    }
    bWhole = NT_SUCCESS(Status);

    if (Size && PgAskEngines(Size, Finding, &bAll))
    {
        Verdict = PAWGUARD_VERDICT_BAD;

        /* Do they know this very file, or does it only look like something? With one more byte at
           its end it has another fingerprint and still looks the same. */
        if (Size < PG_ENGINE_MEMORY)
        {
            Memory[Size] = 0;
            Finding->bExact = !PgAskEngines(Size + 1, &Again, &bAll) && bAll;
        }
    }
    else if (bWhole && bAll)
    {
        RememberClean(Finding->Hash, Turn);
    }
    PgEndAsk();
    return Verdict;
}

ULONG
PgScan(const PG_SOURCE *Source, BOOL bEngines, PPG_FINDING Finding)
{
    ULONG Verdict = PAWGUARD_VERDICT_UNREADABLE;
    BOOL bTest = FALSE;
    mbedtls_sha256_context Sha;
    ULONGLONG Offset;
    ULONG cbRead;
    PBYTE Buffer = NULL;
    HANDLE hEvent;
    NTSTATUS Status;
    WANTED Entry;
    DWORD Said = 0;
    WCHAR szFine[PAWGUARD_MAX_NAME + 40];

    ZeroMemory(Finding, sizeof(*Finding));
    mbedtls_sha256_init(&Sha);
    mbedtls_sha256_starts_ret(&Sha, 0);

    /* Page aligned, for files that were opened without a cache */
    Buffer = VirtualAlloc(NULL, CHUNK_SIZE, MEM_COMMIT, PAGE_READWRITE);
    hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Buffer || !hEvent)
        goto Done;

    for (Offset = 0; ; Offset += cbRead)
    {
        Status = PgReadAt(Source, hEvent, Offset, Buffer, CHUNK_SIZE, &cbRead);
        if (!NT_SUCCESS(Status))
        {
            Finding->Status = Status;
            if (Status == STATUS_FILE_LOCK_CONFLICT)
                Verdict = PAWGUARD_VERDICT_LOCKED;
            goto Done;
        }
        if (!cbRead)
            break;

        if (Offset == 0)
            bTest = IsTestFile(Buffer, cbRead);
        mbedtls_sha256_update_ret(&Sha, Buffer, cbRead);
    }
    mbedtls_sha256_finish_ret(&Sha, Finding->Hash);
    Verdict = PAWGUARD_VERDICT_CLEAN;

    if (bTest)
    {
        Finding->Level = PAWGUARD_LEVEL_TEST;
        StringCchCopyW(Finding->Name, _countof(Finding->Name), L"EICAR test file");
        Verdict = PAWGUARD_VERDICT_BAD;
    }
    else if (FindWanted(Finding->Hash, &Entry) && Entry.Level != LEVEL_MISUSED)
    {
        Finding->Level = Entry.Level;
        StringCchCopyW(Finding->Name, _countof(Finding->Name), Entry.Name);
        Verdict = PAWGUARD_VERDICT_BAD;
    }

    Said = Verdict == PAWGUARD_VERDICT_BAD ? WhatTheUserSaid(Finding->Hash) : 0;
    if (Verdict == PAWGUARD_VERDICT_CLEAN && bEngines && !IsKnownClean(Finding->Hash) &&
        !(Source->hDevice && PgDriverIsAllowed(Finding->Hash)))
    {
        ULONG Turn = PgEngineTurn();

        Verdict = AskEngines(Source, hEvent, Finding);
        if (Verdict == PAWGUARD_VERDICT_BAD)
            Said = WhatTheUserSaid(Finding->Hash);

        /* Rules that look for patterns are wrong now and then, and nobody wants to lose Steam to one */
        if (Verdict == PAWGUARD_VERDICT_BAD && !Said && !Finding->bExact &&
            PgFindMaker(Source, hEvent, Finding->Maker, _countof(Finding->Maker)))
        {
            MakerAndName(Finding, szFine, _countof(szFine));
            Finding->bDoubt = ReadSaid(szFine) != SAID_TRUST;
            Verdict = PAWGUARD_VERDICT_CLEAN;
            RememberClean(Finding->Hash, Turn);
        }
    }

    if (Verdict == PAWGUARD_VERDICT_BAD && Said == SAID_TRUST)
        Verdict = PAWGUARD_VERDICT_CLEAN;

Done:
    /* Back to the start, for whoever reads it next */
    if (Source->hFile)
        SetFilePointer(Source->hFile, 0, NULL, FILE_BEGIN);
    if (hEvent)
        CloseHandle(hEvent);
    if (Buffer)
        VirtualFree(Buffer, 0, MEM_RELEASE);
    mbedtls_sha256_free(&Sha);
    return Verdict;
}
