/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Locks bad files up, and gives them back
 *
 * A locked up file is %SystemRoot%\PawGuard\Locker\<id>.paw: a header, then the file with every
 * byte changed by a random pattern. That isn't secrecy, the pattern is in the header. It makes
 * sure that nothing can start the file by accident and that other scanners leave it alone.
 */

#include "pawguard.h"
#include <ntsecapi.h>

#define LOCKER_MAGIC    0x4C574150      /* "PAWL" */
#define PATTERN_SIZE    4096

typedef struct _LOCKER_HEADER
{
    ULONG Magic;
    ULONG Size;             /* of this header */
    PAWGUARD_ITEM Item;
    BYTE Hash[PG_HASH_SIZE];
    BYTE Pattern[PATTERN_SIZE];
} LOCKER_HEADER, *PLOCKER_HEADER;

static CRITICAL_SECTION LockerLock;
static WCHAR szLocker[MAX_PATH];

HANDLE
PgOpenNtPath(PCWSTR Path, ACCESS_MASK Access, ULONG Share, ULONG Disposition)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;
    UNICODE_STRING Name;
    HANDLE hFile;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateFile(&hFile, Access | SYNCHRONIZE, &ObjectAttributes, &Iosb, NULL,
                          FILE_ATTRIBUTE_NORMAL, Share, Disposition,
                          FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return INVALID_HANDLE_VALUE;
    }
    return hFile;
}

/* "\Device\HarddiskVolume1\Games\chess.exe" becomes "C:\Games\chess.exe" */
VOID
PgFriendlyPath(PCWSTR NtPath, PWSTR Out, SIZE_T cchOut)
{
    WCHAR szDrive[3] = L"A:", szTarget[MAX_PATH], szWindows[MAX_PATH];
    UINT i;
    SIZE_T cch;

    if (!wcsncmp(NtPath, L"\\??\\", 4))
    {
        StringCchCopyW(Out, cchOut, NtPath + 4);
        return;
    }
    /* A drive can have two letters. PawOS's own files keep the one that PawOS itself uses, so ask
       for that one first. The live system has C: and X: for the same drive. */
    GetWindowsDirectoryW(szWindows, _countof(szWindows));
    for (i = 0; i <= 26; i++)
    {
        szDrive[0] = i ? L'A' + i - 1 : szWindows[0];
        if (!QueryDosDeviceW(szDrive, szTarget, _countof(szTarget)))
            continue;
        cch = wcslen(szTarget);
        if (cch && !_wcsnicmp(NtPath, szTarget, cch) && NtPath[cch] == L'\\')
        {
            StringCchPrintfW(Out, cchOut, L"%s%s", szDrive, NtPath + cch);
            return;
        }
    }
    StringCchCopyW(Out, cchOut, NtPath);
}

BOOL
PgPrivateFolder(PCWSTR Name, PWSTR Out, SIZE_T cchOut)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    SECURITY_DESCRIPTOR sd;
    SID_IDENTIFIER_AUTHORITY Authority = { SECURITY_NT_AUTHORITY };
    ULONG_PTR AclBuffer[32];
    PACL pAcl = (PACL)AclBuffer;
    PSID pSystem = NULL, pAdmins = NULL;
    const DWORD dwInherit = CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE;

    GetWindowsDirectoryW(Out, (UINT)cchOut);
    StringCchCatW(Out, cchOut, L"\\PawGuard");
    CreateDirectoryW(Out, NULL);
    StringCchCatW(Out, cchOut, L"\\");
    StringCchCatW(Out, cchOut, Name);

    if (AllocateAndInitializeSid(&Authority, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &pSystem) &&
        AllocateAndInitializeSid(&Authority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                 0, 0, 0, 0, 0, 0, &pAdmins) &&
        InitializeAcl(pAcl, sizeof(AclBuffer), ACL_REVISION) &&
        AddAccessAllowedAceEx(pAcl, ACL_REVISION, dwInherit, FILE_ALL_ACCESS, pSystem) &&
        AddAccessAllowedAceEx(pAcl, ACL_REVISION, dwInherit, FILE_ALL_ACCESS, pAdmins) &&
        InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION) &&
        SetSecurityDescriptorDacl(&sd, TRUE, pAcl, FALSE))
    {
        sa.lpSecurityDescriptor = &sd;
    }
    CreateDirectoryW(Out, sa.lpSecurityDescriptor ? &sa : NULL);
    if (pSystem) FreeSid(pSystem);
    if (pAdmins) FreeSid(pAdmins);
    return GetFileAttributesW(Out) != INVALID_FILE_ATTRIBUTES;
}

BOOL
PgInitLocker(VOID)
{
    InitializeCriticalSection(&LockerLock);
    return PgPrivateFolder(L"Locker", szLocker, _countof(szLocker));
}

static
VOID
LockerPath(ULONGLONG Id, PWSTR Out, SIZE_T cchOut)
{
    StringCchPrintfW(Out, cchOut, L"%s\\%016I64x.paw", szLocker, Id);
}

/* Copies the rest of hFrom to hTo and changes every byte with the pattern */
static
BOOL
CopyChanged(HANDLE hFrom, HANDLE hTo, const BYTE *Pattern)
{
    BYTE *Buffer;
    DWORD cb, cbWritten, i;
    BOOL bOk = FALSE;

    Buffer = HeapAlloc(GetProcessHeap(), 0, PATTERN_SIZE * 16);
    if (!Buffer)
        return FALSE;
    while (ReadFile(hFrom, Buffer, PATTERN_SIZE * 16, &cb, NULL))
    {
        if (cb == 0)
        {
            bOk = FlushFileBuffers(hTo);
            break;
        }
        for (i = 0; i < cb; i++)
            Buffer[i] ^= Pattern[i % PATTERN_SIZE];
        if (!WriteFile(hTo, Buffer, cb, &cbWritten, NULL) || cbWritten != cb)
            break;
    }
    HeapFree(GetProcessHeap(), 0, Buffer);
    return bOk;
}

static
BOOL
IsSystemFile(PCWSTR FriendlyPath)
{
    WCHAR szWindows[MAX_PATH];
    UINT cch = GetWindowsDirectoryW(szWindows, _countof(szWindows));

    return !_wcsnicmp(FriendlyPath, szWindows, cch) && FriendlyPath[cch] == L'\\';
}

BOOL
PgIsSystemPath(PCWSTR NtPath)
{
    WCHAR szPath[PAWGUARD_MAX_PATH];

    PgFriendlyPath(NtPath, szPath, _countof(szPath));
    return IsSystemFile(szPath);
}

BOOL
PgLockUp(PCWSTR Path, const PG_FINDING *Finding, PPAWGUARD_ITEM Item)
{
    HANDLE hFile = INVALID_HANDLE_VALUE, hLocker;
    FILE_DISPOSITION_INFORMATION Disposition;
    FILE_BASIC_INFORMATION Basic;
    WCHAR szLockerFile[MAX_PATH];
    PLOCKER_HEADER Header;
    IO_STATUS_BLOCK Iosb;
    PG_SOURCE Source = { NULL };
    PG_FINDING Again;
    FILETIME ft;
    DWORD cb;
    BOOL bOk = FALSE;
    ULONG Try, Verdict;

    ZeroMemory(Item, sizeof(*Item));
    GetSystemTimeAsFileTime(&ft);
    Item->Time = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    Item->Level = Finding->Level;
    Item->Done = PAWGUARD_DONE_STOPPED;
    StringCchCopyW(Item->Name, _countof(Item->Name), Finding->Name);
    PgFriendlyPath(Path, Item->Path, _countof(Item->Path));

    /* A wrong entry on the list must never take PawOS apart */
    if (Path[0] == 0 || IsSystemFile(Item->Path))
        return FALSE;

    /* Whoever wanted to start it may need a moment to let go of it */
    for (Try = 0; Try < 15; Try++)
    {
        hFile = PgOpenNtPath(Path, GENERIC_READ | FILE_WRITE_ATTRIBUTES | DELETE, FILE_SHARE_READ, FILE_OPEN);
        if (hFile != INVALID_HANDLE_VALUE || GetLastError() != ERROR_SHARING_VIOLATION)
            break;
        Sleep(200);
    }
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;

    Header = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Header));
    Source.hFile = hFile;

    /* It has to be the same file, not one that took its place meanwhile */
    if (Header &&
        ((Verdict = PgScan(&Source, TRUE, &Again)) == PAWGUARD_VERDICT_BAD ||
         (Finding->bByHand && Verdict == PAWGUARD_VERDICT_CLEAN)) &&
        !memcmp(Again.Hash, Finding->Hash, PG_HASH_SIZE) &&
        RtlGenRandom((PVOID)&Item->Id, sizeof(Item->Id)) &&
        RtlGenRandom(Header->Pattern, sizeof(Header->Pattern)))
    {
        Item->Id |= 1;      /* never 0 */
        Item->Done = PAWGUARD_DONE_LOCKED;
        Header->Magic = LOCKER_MAGIC;
        Header->Size = sizeof(*Header);
        Header->Item = *Item;
        CopyMemory(Header->Hash, Finding->Hash, PG_HASH_SIZE);

        EnterCriticalSection(&LockerLock);
        LockerPath(Item->Id, szLockerFile, _countof(szLockerFile));
        hLocker = CreateFileW(szLockerFile, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        if (hLocker != INVALID_HANDLE_VALUE)
        {
            SetFilePointer(hFile, 0, NULL, FILE_BEGIN);
            bOk = WriteFile(hLocker, Header, sizeof(*Header), &cb, NULL) && cb == sizeof(*Header) &&
                  CopyChanged(hFile, hLocker, Header->Pattern);
            CloseHandle(hLocker);

            /* Only delete the original once the copy is safely on the disk */
            if (bOk)
            {
                /* "Read only" would protect it, times of 0 stay as they are */
                ZeroMemory(&Basic, sizeof(Basic));
                Basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
                NtSetInformationFile(hFile, &Iosb, &Basic, sizeof(Basic), FileBasicInformation);

                Disposition.DeleteFile = TRUE;
                bOk = NT_SUCCESS(NtSetInformationFile(hFile, &Iosb, &Disposition, sizeof(Disposition),
                                                      FileDispositionInformation));
            }
            if (!bOk)
                DeleteFileW(szLockerFile);
        }
        LeaveCriticalSection(&LockerLock);
    }

    if (!bOk)
    {
        Item->Id = 0;
        Item->Done = PAWGUARD_DONE_STOPPED;
    }
    if (Header)
        HeapFree(GetProcessHeap(), 0, Header);
    CloseHandle(hFile);
    return bOk;
}

/* Opens a locked up file and reads its header. The place in the file is behind the header then. */
static
HANDLE
OpenLocked(PCWSTR File, PLOCKER_HEADER Header)
{
    HANDLE hFile;
    DWORD cb;

    hFile = CreateFileW(File, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return hFile;

    if (!ReadFile(hFile, Header, sizeof(*Header), &cb, NULL) || cb != sizeof(*Header) ||
        Header->Magic != LOCKER_MAGIC || Header->Size != sizeof(*Header))
    {
        CloseHandle(hFile);
        SetLastError(ERROR_FILE_CORRUPT);
        return INVALID_HANDLE_VALUE;
    }
    Header->Item.Name[PAWGUARD_MAX_NAME - 1] = 0;
    Header->Item.Path[PAWGUARD_MAX_PATH - 1] = 0;
    return hFile;
}

DWORD
PgGetLocked(ULONG Index, PPAWGUARD_ITEM Item)
{
    WCHAR szPath[MAX_PATH];
    WIN32_FIND_DATAW Find;
    PLOCKER_HEADER Header;
    DWORD dwError = ERROR_NO_MORE_ITEMS;
    HANDLE hFind, hFile;

    Header = HeapAlloc(GetProcessHeap(), 0, sizeof(*Header));
    if (!Header)
        return ERROR_NOT_ENOUGH_MEMORY;

    EnterCriticalSection(&LockerLock);
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\*.paw", szLocker);
    hFind = FindFirstFileW(szPath, &Find);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        do
        {
            StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s", szLocker, Find.cFileName);
            hFile = OpenLocked(szPath, Header);
            if (hFile == INVALID_HANDLE_VALUE)
                continue;
            CloseHandle(hFile);
            if (Index-- == 0)
            {
                *Item = Header->Item;
                dwError = ERROR_SUCCESS;
                break;
            }
        } while (FindNextFileW(hFind, &Find));
        FindClose(hFind);
    }
    LeaveCriticalSection(&LockerLock);
    HeapFree(GetProcessHeap(), 0, Header);
    return dwError;
}

DWORD
PgGiveBack(ULONGLONG Id)
{
    WCHAR szLockerFile[MAX_PATH];
    DWORD dwError = ERROR_SUCCESS;
    PLOCKER_HEADER Header;
    HANDLE hFile, hLocker;

    Header = HeapAlloc(GetProcessHeap(), 0, sizeof(*Header));
    if (!Header)
        return ERROR_NOT_ENOUGH_MEMORY;

    EnterCriticalSection(&LockerLock);
    LockerPath(Id, szLockerFile, _countof(szLockerFile));
    hLocker = OpenLocked(szLockerFile, Header);
    if (hLocker == INVALID_HANDLE_VALUE)
    {
        dwError = GetLastError();
    }
    else
    {
        /* Never over a file that is there now */
        hFile = CreateFileW(Header->Item.Path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        if (hFile == INVALID_HANDLE_VALUE)
        {
            dwError = GetLastError();
        }
        else
        {
            if (!CopyChanged(hLocker, hFile, Header->Pattern))
                dwError = ERROR_WRITE_FAULT;
            CloseHandle(hFile);
            if (dwError == ERROR_SUCCESS && !PgTrust(Header->Hash))
                dwError = ERROR_CANTWRITE;
            if (dwError != ERROR_SUCCESS)
                DeleteFileW(Header->Item.Path);
        }
        CloseHandle(hLocker);
        if (dwError == ERROR_SUCCESS)
        {
            DeleteFileW(szLockerFile);
            PgItsFine(Header->Item.Path);
        }
    }
    LeaveCriticalSection(&LockerLock);
    HeapFree(GetProcessHeap(), 0, Header);
    return dwError;
}

DWORD
PgDeleteLocked(ULONGLONG Id)
{
    WCHAR szLockerFile[MAX_PATH];
    DWORD dwError = ERROR_SUCCESS;

    EnterCriticalSection(&LockerLock);
    LockerPath(Id, szLockerFile, _countof(szLockerFile));
    if (!DeleteFileW(szLockerFile))
        dwError = GetLastError();
    LeaveCriticalSection(&LockerLock);
    return dwError;
}
