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

typedef struct _WANTED
{
    BYTE Hash[PG_HASH_SIZE];
    ULONG Level;
    WCHAR Name[PAWGUARD_MAX_NAME];
} WANTED, *PWANTED;

static CRITICAL_SECTION WantedLock;
static PWANTED Wanted;              /* sorted by hash */
static ULONG WantedCount;
static FILETIME WantedTime;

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
VOID
PgLoadWanted(VOID)
{
    WCHAR szPath[MAX_PATH];
    BY_HANDLE_FILE_INFORMATION Info;
    PWANTED NewList = NULL, OldList;
    ULONG Count = 0, Lines = 1;
    PSTR Text = NULL, Line, Next;
    HANDLE hFile;
    DWORD cbRead, i;

    GetWindowsDirectoryW(szPath, _countof(szPath));
    StringCchCatW(szPath, _countof(szPath), L"\\PawGuard\\wanted.txt");
    hFile = CreateFileW(szPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return;

    if (!GetFileInformationByHandle(hFile, &Info) || Info.nFileSizeHigh ||
        Info.nFileSizeLow > 256 * 1024 * 1024 ||
        CompareFileTime(&Info.ftLastWriteTime, &WantedTime) == 0)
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
        if (Line[0] != ' ' || Line[1] < '0' || Line[1] > '3' || Line[2] != ' ')
            continue;
        Entry->Level = Line[1] - '0';
        if (!MultiByteToWideChar(CP_UTF8, 0, Line + 3, -1, Entry->Name, _countof(Entry->Name)))
            StringCchCopyW(Entry->Name, _countof(Entry->Name), L"?");
        Count++;
    }
    qsort(NewList, Count, sizeof(*NewList), CompareWanted);

    EnterCriticalSection(&WantedLock);
    OldList = Wanted;
    Wanted = NewList;
    WantedCount = Count;
    WantedTime = Info.ftLastWriteTime;
    LeaveCriticalSection(&WantedLock);
    if (OldList)
        HeapFree(GetProcessHeap(), 0, OldList);

Done:
    if (Text)
        HeapFree(GetProcessHeap(), 0, Text);
    CloseHandle(hFile);
}

ULONG
PgKnownCount(VOID)
{
    return WantedCount + 1;     /* and the test file */
}

static
BOOL
IsTrusted(const BYTE *Hash)
{
    WCHAR szName[PG_HASH_SIZE * 2 + 1];
    BOOL bTrusted = FALSE;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, PG_KEY L"\\Trusted", 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        PgHashToText(Hash, szName);
        bTrusted = RegQueryValueExW(hKey, szName, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
        RegCloseKey(hKey);
    }
    return bTrusted;
}

BOOL
PgTrust(const BYTE *Hash)
{
    WCHAR szName[PG_HASH_SIZE * 2 + 1];
    DWORD dwOne = 1;
    LONG lError;
    HKEY hKey;

    lError = RegCreateKeyExW(HKEY_LOCAL_MACHINE, PG_KEY L"\\Trusted", 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL);
    if (lError == ERROR_SUCCESS)
    {
        PgHashToText(Hash, szName);
        lError = RegSetValueExW(hKey, szName, 0, REG_DWORD, (PBYTE)&dwOne, sizeof(dwOne));
        RegCloseKey(hKey);
    }
    return lError == ERROR_SUCCESS;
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
static
NTSTATUS
ReadAt(const PG_SOURCE *Source, HANDLE hEvent, ULONGLONG Offset, PVOID Buffer, ULONG cb, PULONG pcbRead)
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

/* Files that every engine found clean, so that copies and second looks are quick. Forgotten when
   an engine gets ready, because it may have new rules. */
#define CLEAN_FILES     4096
static BYTE CleanFiles[CLEAN_FILES][PG_HASH_SIZE];
static ULONG CleanTurn;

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
ULONG
AskEngines(const PG_SOURCE *Source, HANDLE hEvent, PPG_FINDING Finding)
{
    ULONG Verdict = PAWGUARD_VERDICT_CLEAN, Size = 0, Turn = PgEngineTurn();
    BOOL bAll = TRUE, bWhole;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG cbRead;
    PBYTE Memory;

    Memory = PgBeginAsk();
    if (!Memory)
        return Verdict;

    while (Size < PG_ENGINE_MEMORY)
    {
        Status = ReadAt(Source, hEvent, Size, Memory + Size, min(CHUNK_SIZE, PG_ENGINE_MEMORY - Size), &cbRead);
        if (!NT_SUCCESS(Status) || !cbRead)
            break;
        Size += cbRead;
    }
    bWhole = NT_SUCCESS(Status);

    if (Size && PgAskEngines(Size, Finding, &bAll))
    {
        Verdict = PAWGUARD_VERDICT_BAD;
    }
    else if (bWhole && bAll && Turn == PgEngineTurn())
    {
        EnterCriticalSection(&WantedLock);
        if (Turn == CleanTurn)
            CopyMemory(CleanFiles[(*(ULONG*)Finding->Hash) % CLEAN_FILES], Finding->Hash, PG_HASH_SIZE);
        LeaveCriticalSection(&WantedLock);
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
    WANTED Key;
    PWANTED Entry;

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
        Status = ReadAt(Source, hEvent, Offset, Buffer, CHUNK_SIZE, &cbRead);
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
    else
    {
        CopyMemory(Key.Hash, Finding->Hash, sizeof(Key.Hash));
        EnterCriticalSection(&WantedLock);
        Entry = WantedCount ? bsearch(&Key, Wanted, WantedCount, sizeof(*Wanted), CompareWanted) : NULL;
        if (Entry)
        {
            Finding->Level = Entry->Level;
            StringCchCopyW(Finding->Name, _countof(Finding->Name), Entry->Name);
            Verdict = PAWGUARD_VERDICT_BAD;
        }
        LeaveCriticalSection(&WantedLock);
    }

    if (Verdict == PAWGUARD_VERDICT_CLEAN && bEngines && !IsKnownClean(Finding->Hash) &&
        !(Source->hDevice && PgDriverIsAllowed(Finding->Hash)))
        Verdict = AskEngines(Source, hEvent, Finding);

    if (Verdict == PAWGUARD_VERDICT_BAD && IsTrusted(Finding->Hash))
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
