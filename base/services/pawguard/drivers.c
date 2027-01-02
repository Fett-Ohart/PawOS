/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Knows which drivers may load, and asks about new ones
 *
 * A driver runs with full power over the PC, so a new one waits until somebody has said yes. When a
 * driver loads, only its fingerprint is compared: other drivers may be waiting for it, so there is
 * no time for a person then. The question comes when a driver is installed (PgAskDriver), or after
 * an unknown one was turned away.
 *
 * The list is %SystemRoot%\PawGuard\Drivers\drivers.txt, one driver a line: SHA-256, state, time, path.
 * Without a list, or after PawOS itself has changed, everything in the system folder is taken as it is.
 */

#include "pawguard.h"
#include <ndk/exfuncs.h>

#define DRIVER_WAIT     60000       /* ms for the engines. Somebody is installing it, so not for ever. */
#define MAX_DRIVERS     8192
#define MAX_TICKETS     16
#define MAX_PACKAGE     256         /* drivers in one. Any more only meet the door. */
#define MAX_DEPTH       8
#define STATE_BY_LIST   5                   /* only in the file: allowed, but not by a person */
#define SERVICES_KEY    L"SYSTEM\\CurrentControlSet\\Services"
#define OLD_START       L"PawGuardStart"    /* when a driver started before it was refused */
#define UPDATES_KEY     L"SOFTWARE\\Rune Paw\\PawOS\\Updates"

typedef struct _DRIVER
{
    ULONGLONG Id;
    ULONGLONG Group;                /* drivers that came in one package share the answer */
    ULONGLONG Time;
    ULONG State;                    /* PAWGUARD_DRIVER_ */
    BOOL bLooked;                   /* the engines had a look since it came */
    BOOL bTold;                     /* the window knows */
    BOOL bEarly;                    /* it was running before the guard was */
    BOOL bByList;                   /* nobody said yes to it, the checked list did */
    BOOL bTakenBack;                /* the checked list had it, and has taken it back */
    BYTE Hash[PG_HASH_SIZE];
    PWSTR Path;                     /* Win32 */
} DRIVER, *PDRIVER;

/* Somebody installs a driver and waits for the answer */
typedef struct _TICKET
{
    ULONGLONG Id;                   /* and the group of the new drivers in it */
    BOOL bWalked;
    BOOL bBad;
    ULONG Count;
    ULONGLONG Drivers[MAX_PACKAGE]; /* their Ids. The group isn't enough: the last one who asks takes it over. */
    WCHAR Path[PAWGUARD_MAX_PATH];
} TICKET, *PTICKET;

static CRITICAL_SECTION DriverLock; /* for all of the below. Never held while a file is read. */
static PDRIVER Drivers;
static ULONG DriverCount, DriverRoom;
static TICKET Tickets[MAX_TICKETS]; /* the oldest one makes room */
static ULONG NextTicket;
static ULONGLONG NextId = 1;
static BOOL bChanged;
static ULONGLONG KnownStamp;

static BOOL bUsable;                /* there is a place for the list */
static volatile LONG bCheck;
static volatile LONG bTakeAll;      /* taking stock, nobody is turned away meanwhile */
static HANDLE hWork, hStop;
static WCHAR szList[MAX_PATH], szNewList[MAX_PATH];

static
ULONGLONG
Now(VOID)
{
    FILETIME ft;

    GetSystemTimeAsFileTime(&ft);
    return ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

/* THE LIST *******************************************************************/

static
PDRIVER
FindHash(const BYTE *Hash)
{
    ULONG i;

    for (i = 0; i < DriverCount; i++)
    {
        if (!memcmp(Drivers[i].Hash, Hash, PG_HASH_SIZE))
            return &Drivers[i];
    }
    return NULL;
}

/* Group 0 = on its own */
static
PDRIVER
FindId(ULONGLONG Id)
{
    ULONG i;

    for (i = 0; i < DriverCount; i++)
    {
        if (Drivers[i].Id == Id)
            return &Drivers[i];
    }
    return NULL;
}

static
PDRIVER
AddDriver(const BYTE *Hash, PCWSTR Path, ULONG State, ULONGLONG Time, ULONGLONG Group)
{
    SIZE_T cb = (wcslen(Path) + 1) * sizeof(WCHAR);
    PDRIVER Driver, New;
    ULONG Room;

    if (DriverCount == DriverRoom)
    {
        Room = DriverRoom ? DriverRoom * 2 : 512;
        if (Room > MAX_DRIVERS)
            return NULL;
        New = Drivers ? HeapReAlloc(GetProcessHeap(), 0, Drivers, Room * sizeof(*New)) :
                        HeapAlloc(GetProcessHeap(), 0, Room * sizeof(*New));
        if (!New)
            return NULL;
        Drivers = New;
        DriverRoom = Room;
    }
    Driver = &Drivers[DriverCount];
    ZeroMemory(Driver, sizeof(*Driver));
    Driver->Path = HeapAlloc(GetProcessHeap(), 0, cb);
    if (!Driver->Path)
        return NULL;
    CopyMemory(Driver->Path, Path, cb);
    CopyMemory(Driver->Hash, Hash, PG_HASH_SIZE);
    Driver->State = State;
    Driver->Time = Time;
    Driver->Id = NextId++;
    Driver->Group = Group ? Group : Driver->Id;
    DriverCount++;
    bChanged = TRUE;
    return Driver;
}

/* Changes when PawOS itself was updated or installed again: then its drivers are new, and nobody
   should be asked about them. */
static
ULONGLONG
SystemStamp(VOID)
{
    static const PCWSTR Kernels[] = { L"ntkrnlmp.exe", L"ntoskrnl.exe" };
    WIN32_FILE_ATTRIBUTE_DATA Data;
    WCHAR szFolder[MAX_PATH], szKernel[MAX_PATH];
    ULONGLONG Stamp = 0, Updated = 0;
    DWORD cb = sizeof(Updated), dwType;
    HKEY hKey;
    ULONG i;

    GetSystemDirectoryW(szFolder, _countof(szFolder));
    for (i = 0; i < _countof(Kernels); i++)
    {
        StringCchPrintfW(szKernel, _countof(szKernel), L"%s\\%s", szFolder, Kernels[i]);
        if (GetFileAttributesExW(szKernel, GetFileExInfoStandard, &Data))
        {
            Stamp = Stamp * 31 + ((ULONGLONG)Data.ftLastWriteTime.dwHighDateTime << 32 | Data.ftLastWriteTime.dwLowDateTime) +
                    Data.nFileSizeLow;
        }
    }
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, UPDATES_KEY, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(hKey, L"InstalledAt", NULL, &dwType, (PBYTE)&Updated, &cb) == ERROR_SUCCESS)
            Stamp ^= Updated;
        RegCloseKey(hKey);
    }
    return Stamp ? Stamp : 1;
}

static
VOID
LoadList(VOID)
{
    BYTE Hash[PG_HASH_SIZE];
    ULONGLONG Time, LastGroup = 0;
    PSTR Text = NULL, Line, End, Blank;
    WCHAR szPath[PAWGUARD_MAX_PATH];
    DWORD cbFile, cb;
    HANDLE hFile;
    PDRIVER Driver;
    ULONG State;
    BOOL bSame, bByList;

    hFile = CreateFileW(szList, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    cbFile = GetFileSize(hFile, NULL);
    if (cbFile < 32 * 1024 * 1024)
        Text = HeapAlloc(GetProcessHeap(), 0, cbFile + 1);
    if (Text && ReadFile(hFile, Text, cbFile, &cb, NULL))
    {
        Text[cb] = 0;
        for (Line = Text; *Line; Line = End)
        {
            End = strchr(Line, '\n');
            if (End)
                *End++ = 0;
            else
                End = Line + strlen(Line);

            /* The first line: as of which PawOS */
            if (Line[0] == '>')
            {
                KnownStamp = _strtoui64(Line + 1, NULL, 16);
                continue;
            }

            /* hash, blank, state (5 = allowed by the checked list), blank or + for "same package as the line before", time, blank, path */
            if (!PgTextToHash(Line, Hash) || Line[64] != ' ' || Line[65] < '0' || Line[65] > '5' ||
                (Line[66] != ' ' && Line[66] != '+'))
            {
                continue;
            }
            State = Line[65] - '0';
            bByList = State == STATE_BY_LIST;
            if (bByList)
                State = PAWGUARD_DRIVER_ALLOWED;
            bSame = Line[66] == '+';
            Time = _strtoui64(Line + 67, &Blank, 16);
            if (*Blank != ' ' || !MultiByteToWideChar(CP_UTF8, 0, Blank + 1, -1, szPath, _countof(szPath)))
                continue;
            if (FindHash(Hash))
                continue;
            Driver = AddDriver(Hash, szPath, State, Time, bSame ? LastGroup : 0);
            if (!Driver)
                break;
            Driver->bLooked = TRUE;
            Driver->bByList = bByList;
            /* Asked once. From now on it is in the window, a card at every start would be a pest. */
            Driver->bTold = TRUE;
            LastGroup = Driver->Group;
        }
    }
    if (Text)
        HeapFree(GetProcessHeap(), 0, Text);
    CloseHandle(hFile);
    bChanged = FALSE;
}

/* Into a new file first, so a crash can't leave half of it */
static
VOID
SaveList(VOID)
{
    WCHAR szHash[PG_HASH_SIZE * 2 + 1];
    SIZE_T cbRoom, cbUsed = 0;
    ULONGLONG LastGroup = 0;
    PSTR Text = NULL;
    DWORD cbWritten;
    HANDLE hFile;
    BOOL bOk;
    ULONG i;

    EnterCriticalSection(&DriverLock);
    if (bChanged && bUsable)
    {
        cbRoom = 64 + DriverCount * (SIZE_T)(96 + PAWGUARD_MAX_PATH * 3);
        Text = HeapAlloc(GetProcessHeap(), 0, cbRoom);
        if (Text)
        {
            StringCbPrintfA(Text, cbRoom, ">%I64x\n", KnownStamp);
            cbUsed = strlen(Text);
            for (i = 0; i < DriverCount; i++)
            {
                PgHashToText(Drivers[i].Hash, szHash);
                StringCbPrintfA(Text + cbUsed, cbRoom - cbUsed, "%ls %lu%c%I64x ", szHash,
                                Drivers[i].bByList ? STATE_BY_LIST : Drivers[i].State,
                                i && Drivers[i].Group == LastGroup ? '+' : ' ', Drivers[i].Time);
                cbUsed += strlen(Text + cbUsed);
                cbUsed += WideCharToMultiByte(CP_UTF8, 0, Drivers[i].Path, -1, Text + cbUsed,
                                              (int)min(cbRoom - cbUsed, PAWGUARD_MAX_PATH * 3), NULL, NULL);
                /* Over the final zero */
                Text[cbUsed - 1] = '\n';
                LastGroup = Drivers[i].Group;
            }
            bChanged = FALSE;
        }
    }
    LeaveCriticalSection(&DriverLock);
    if (!Text)
        return;

    hFile = CreateFileW(szNewList, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    bOk = hFile != INVALID_HANDLE_VALUE;
    if (bOk)
    {
        bOk = WriteFile(hFile, Text, (DWORD)cbUsed, &cbWritten, NULL) && cbWritten == cbUsed && FlushFileBuffers(hFile);
        CloseHandle(hFile);
        bOk = bOk && MoveFileExW(szNewList, szList, MOVEFILE_REPLACE_EXISTING);
    }
    if (!bOk)
    {
        /* Try again the next time something happens */
        DeleteFileW(szNewList);
        bChanged = TRUE;
    }
    HeapFree(GetProcessHeap(), 0, Text);
}

/* LOOKING AT FILES ***********************************************************/

/* Made for the kernel? Ordinary programs and DLLs in a driver package are checked when they start. */
static
BOOL
IsDriverFile(HANDLE hFile)
{
    IMAGE_DOS_HEADER Dos;
    IMAGE_NT_HEADERS32 Nt;          /* up to Subsystem both kinds look the same */
    DWORD cb;

    return ReadFile(hFile, &Dos, sizeof(Dos), &cb, NULL) && cb == sizeof(Dos) && Dos.e_magic == IMAGE_DOS_SIGNATURE &&
           SetFilePointer(hFile, Dos.e_lfanew, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
           ReadFile(hFile, &Nt, sizeof(Nt), &cb, NULL) && cb == sizeof(Nt) && Nt.Signature == IMAGE_NT_SIGNATURE &&
           Nt.OptionalHeader.Subsystem == IMAGE_SUBSYSTEM_NATIVE;
}

/* Returns a PAWGUARD_VERDICT. bAny: also if it doesn't look like a driver. bQuiet: nobody waits for it. */
static
ULONG
LookAtFile(PCWSTR Path, BOOL bAny, BOOL bEngines, BOOL bQuiet, PPG_FINDING Finding)
{
    ULONG Verdict = PAWGUARD_VERDICT_UNREADABLE;
    PG_SOURCE Source = { NULL };

    Source.hFile = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                               OPEN_EXISTING, 0, NULL);
    if (Source.hFile == INVALID_HANDLE_VALUE)
        return Verdict;
    /* Drivers have full power, so they get the time that ClamAV needs for the biggest ones */
    Source.bThorough = TRUE;
    Source.bQuiet = bQuiet;
    Source.dwWait = DRIVER_WAIT;
    if (bAny || IsDriverFile(Source.hFile))
        Verdict = PgScan(&Source, bEngines, Finding);
    CloseHandle(Source.hFile);
    return Verdict;
}

typedef VOID (*FILE_ACTION)(PCWSTR Path, PVOID Context);

static
VOID
WalkFolder(PCWSTR Folder, ULONG Depth, FILE_ACTION Action, PVOID Context)
{
    struct { WIN32_FIND_DATAW Find; WCHAR szPath[PAWGUARD_MAX_PATH]; } *Work;
    HANDLE hFind;

    Work = HeapAlloc(GetProcessHeap(), 0, sizeof(*Work));
    if (!Work)
        return;
    if (SUCCEEDED(StringCchPrintfW(Work->szPath, _countof(Work->szPath), L"%s\\*", Folder)) &&
        (hFind = FindFirstFileW(Work->szPath, &Work->Find)) != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp(Work->Find.cFileName, L".") || !wcscmp(Work->Find.cFileName, L"..") ||
                (Work->Find.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                FAILED(StringCchPrintfW(Work->szPath, _countof(Work->szPath), L"%s\\%s", Folder, Work->Find.cFileName)))
            {
                continue;
            }
            if (!(Work->Find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                Action(Work->szPath, Context);
            else if (Depth)
                WalkFolder(Work->szPath, Depth - 1, Action, Context);
        } while (WaitForSingleObject(hStop, 0) == WAIT_TIMEOUT && FindNextFileW(hFind, &Work->Find));
        FindClose(hFind);
    }
    HeapFree(GetProcessHeap(), 0, Work);
}

/* TAKING STOCK ***************************************************************/

typedef struct _STOCK
{
    ULONG State;
    BOOL bAny;
    BOOL bEarly;
} STOCK, *PSTOCK;

static
VOID
TakeFile(PCWSTR Path, PVOID Context)
{
    PSTOCK Stock = Context;
    PG_FINDING Finding;
    PDRIVER Driver;

    if (LookAtFile(Path, Stock->bAny, FALSE, FALSE, &Finding) != PAWGUARD_VERDICT_CLEAN)
        return;
    EnterCriticalSection(&DriverLock);
    /* What somebody has refused stays refused */
    Driver = FindHash(Finding.Hash);
    if (!Driver)
        Driver = AddDriver(Finding.Hash, Path, Stock->State, Now(), 0);
    if (Driver && Stock->bEarly)
        Driver->bEarly = TRUE;
    LeaveCriticalSection(&DriverLock);
}

/* The ways a driver's path is written in the registry and by the kernel */
static
BOOL
DriverPath(PCWSTR Written, PWSTR Out, SIZE_T cchOut)
{
    WCHAR szWindows[MAX_PATH];
    PCWSTR Root;

    GetWindowsDirectoryW(szWindows, _countof(szWindows));
    /* What the loader brought: multi(0)disk(0)rdisk(0)partition(1)\PawOS\system32\... */
    Root = wcsstr(Written, L")\\");
    if (Root)
        return SUCCEEDED(StringCchPrintfW(Out, cchOut, L"%.2s%s", szWindows, Root + 1));
    if (!_wcsnicmp(Written, L"\\??\\", 4))
        return SUCCEEDED(StringCchCopyW(Out, cchOut, Written + 4));
    if (!_wcsnicmp(Written, L"\\SystemRoot\\", 12))
        return SUCCEEDED(StringCchPrintfW(Out, cchOut, L"%s%s", szWindows, Written + 11));
    if (!_wcsnicmp(Written, L"%SystemRoot%\\", 13))
        return SUCCEEDED(StringCchPrintfW(Out, cchOut, L"%s%s", szWindows, Written + 12));
    if (Written[0] && Written[1] == L':')
        return SUCCEEDED(StringCchCopyW(Out, cchOut, Written));
    if (!Written[0] || Written[0] == L'\\')
        return FALSE;
    return SUCCEEDED(StringCchPrintfW(Out, cchOut, L"%s\\%s", szWindows, Written));
}

/* Calls back for every driver in the registry, until the callback returns FALSE */
typedef BOOL (*SERVICE_ACTION)(PCWSTR Name, PCWSTR Path, HKEY hKey, PVOID Context);

static
VOID
WalkServices(SERVICE_ACTION Action, PVOID Context)
{
    WCHAR szName[256], szWritten[PAWGUARD_MAX_PATH], szPath[PAWGUARD_MAX_PATH];
    DWORD i, cch, cb, dwType, dwKind;
    HKEY hServices, hKey;
    BOOL bGoOn = TRUE;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SERVICES_KEY, 0, KEY_READ, &hServices) != ERROR_SUCCESS)
        return;
    for (i = 0; bGoOn && (cch = _countof(szName),
                RegEnumKeyExW(hServices, i, szName, &cch, NULL, NULL, NULL, NULL) == ERROR_SUCCESS); i++)
    {
        if (RegOpenKeyExW(hServices, szName, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
            continue;
        cb = sizeof(dwKind);
        if (RegQueryValueExW(hKey, L"Type", NULL, &dwType, (PBYTE)&dwKind, &cb) == ERROR_SUCCESS && dwType == REG_DWORD &&
            (dwKind == SERVICE_KERNEL_DRIVER || dwKind == SERVICE_FILE_SYSTEM_DRIVER || dwKind == SERVICE_RECOGNIZER_DRIVER))
        {
            cb = sizeof(szWritten) - sizeof(WCHAR);
            ZeroMemory(szWritten, sizeof(szWritten));
            if (RegQueryValueExW(hKey, L"ImagePath", NULL, &dwType, (PBYTE)szWritten, &cb) != ERROR_SUCCESS || !szWritten[0])
                StringCchPrintfW(szWritten, _countof(szWritten), L"system32\\drivers\\%s.sys", szName);
            if (DriverPath(szWritten, szPath, _countof(szPath)))
                bGoOn = Action(szName, szPath, hKey, Context);
        }
        RegCloseKey(hKey);
    }
    RegCloseKey(hServices);
}

static
BOOL
TakeService(PCWSTR Name, PCWSTR Path, HKEY hKey, PVOID Context)
{
    TakeFile(Path, Context);
    return WaitForSingleObject(hStop, 0) == WAIT_TIMEOUT;
}

/* Everything that is in the kernel already */
static
VOID
TakeLoaded(PSTOCK Stock)
{
    PRTL_PROCESS_MODULES Modules = NULL;
    WCHAR szWritten[PAWGUARD_MAX_PATH], szPath[PAWGUARD_MAX_PATH];
    ULONG cb = 256 * 1024, i;
    NTSTATUS Status = STATUS_INFO_LENGTH_MISMATCH;

    while (Status == STATUS_INFO_LENGTH_MISMATCH && cb <= 16 * 1024 * 1024)
    {
        if (Modules)
            HeapFree(GetProcessHeap(), 0, Modules);
        Modules = HeapAlloc(GetProcessHeap(), 0, cb);
        if (!Modules)
            return;
        Status = NtQuerySystemInformation(SystemModuleInformation, Modules, cb, NULL);
        cb *= 2;
    }
    for (i = 0; NT_SUCCESS(Status) && i < Modules->NumberOfModules; i++)
    {
        PSTR Name = (PSTR)Modules->Modules[i].FullPathName;

        Name[sizeof(Modules->Modules[i].FullPathName) - 1] = 0;
        MultiByteToWideChar(CP_ACP, 0, Name, -1, szWritten, _countof(szWritten));
        if (DriverPath(szWritten, szPath, _countof(szPath)))
            TakeFile(szPath, Stock);
    }
    HeapFree(GetProcessHeap(), 0, Modules);
}

static
VOID
TakeStock(VOID)
{
    STOCK Stock = { PAWGUARD_DRIVER_PART, FALSE, FALSE };
    WCHAR szFolder[MAX_PATH];
    ULONGLONG Stamp = SystemStamp();

    GetSystemDirectoryW(szFolder, _countof(szFolder));
    WalkFolder(szFolder, 0, TakeFile, &Stock);
    StringCchCatW(szFolder, _countof(szFolder), L"\\drivers");
    WalkFolder(szFolder, MAX_DEPTH, TakeFile, &Stock);

    Stock.bAny = TRUE;
    WalkServices(TakeService, &Stock);
    TakeLoaded(&Stock);

    /* Half a stock would turn good drivers away the next time */
    if (WaitForSingleObject(hStop, 0) != WAIT_TIMEOUT)
        return;
    EnterCriticalSection(&DriverLock);
    KnownStamp = Stamp;
    bChanged = TRUE;
    LeaveCriticalSection(&DriverLock);
}

/* The loader forgets where it found the drivers of this kind, the kernel only has their bare names */
static
BOOL
TakeBootService(PCWSTR Name, PCWSTR Path, HKEY hKey, PVOID Context)
{
    DWORD Begin, cb = sizeof(Begin), dwType;

    if (RegQueryValueExW(hKey, L"Start", NULL, &dwType, (PBYTE)&Begin, &cb) == ERROR_SUCCESS && dwType == REG_DWORD &&
        Begin == SERVICE_BOOT_START)
    {
        TakeFile(Path, Context);
    }
    return WaitForSingleObject(hStop, 0) == WAIT_TIMEOUT;
}

/* Drivers that start before the guard were never asked. An unknown one among them is running
   already, but at least somebody hears about it. */
static
VOID
LookAtEarlyOnes(VOID)
{
    STOCK Stock = { bCheck ? PAWGUARD_DRIVER_WAITING : PAWGUARD_DRIVER_ALLOWED, TRUE, TRUE };

    TakeLoaded(&Stock);
    WalkServices(TakeBootService, &Stock);
}

/* AT THE DOOR ****************************************************************/

/* The lock is held. Lets a driver in that nobody has decided about. */
static
VOID
LetInByList(PDRIVER Driver)
{
    Driver->State = PAWGUARD_DRIVER_ALLOWED;
    Driver->bByList = TRUE;
    Driver->bTakenBack = FALSE;
    Driver->bTold = TRUE;
    bChanged = TRUE;
}

BOOL
PgDriverMayLoad(const BYTE *Hash, PCWSTR NtPath)
{
    WCHAR szPath[PAWGUARD_MAX_PATH];
    BOOL bYes = TRUE;
    PDRIVER Driver;
    CHAR Letter;

    if (!bUsable)
        return TRUE;
    Letter = PgAskChecked(Hash);

    EnterCriticalSection(&DriverLock);
    Driver = FindHash(Hash);
    if (Driver)
    {
        /* One that came in while nobody was asked can come in again when somebody is */
        if (!bCheck && Driver->State == PAWGUARD_DRIVER_WAITING)
        {
            Driver->State = PAWGUARD_DRIVER_ALLOWED;
            bChanged = TRUE;
        }
        if (bCheck && Driver->State == PAWGUARD_DRIVER_WAITING && Letter == 'c')
            LetInByList(Driver);
        bYes = !bCheck || Driver->State == PAWGUARD_DRIVER_PART || Driver->State == PAWGUARD_DRIVER_ALLOWED;
    }
    else
    {
        /* While nobody is asked, new ones count as allowed. Else the next start could be one without
           a picture, when the check is turned on again. */
        PgFriendlyPath(NtPath, szPath, _countof(szPath));
        bYes = !bCheck || bTakeAll;
        Driver = AddDriver(Hash, szPath, bTakeAll ? PAWGUARD_DRIVER_PART :
                                         bCheck ? PAWGUARD_DRIVER_WAITING : PAWGUARD_DRIVER_ALLOWED, Now(), 0);
        /* No room to remember it, so nobody could ever say yes to it */
        if (!Driver)
            bYes = TRUE;
        else if (Driver->State == PAWGUARD_DRIVER_WAITING && Letter == 'c')
        {
            LetInByList(Driver);
            bYes = TRUE;
        }
        else
            Driver->bTakenBack = Letter == 'p';
    }
    LeaveCriticalSection(&DriverLock);
    SetEvent(hWork);
    return bYes;
}

BOOL
PgDriverIsAllowed(const BYTE *Hash)
{
    PDRIVER Driver;
    BOOL bAllowed;

    EnterCriticalSection(&DriverLock);
    Driver = FindHash(Hash);
    bAllowed = Driver && Driver->State == PAWGUARD_DRIVER_ALLOWED && Driver->bLooked;
    LeaveCriticalSection(&DriverLock);
    return bAllowed;
}

/* THE CHECKED LIST ***********************************************************/

static BOOL IsForDevice(PCWSTR Path);

/* There is a new list. Who waits may be on it by now, and it may have taken something back. */
static
VOID
CompareWithChecked(VOID)
{
    WCHAR szPath[PAWGUARD_MAX_PATH];
    BYTE Hash[PG_HASH_SIZE];
    PDRIVER Driver;
    BOOL bDevice;
    CHAR Letter;
    ULONG i;

    for (i = 0; WaitForSingleObject(hStop, 0) == WAIT_TIMEOUT; i++)
    {
        EnterCriticalSection(&DriverLock);
        while (i < DriverCount && Drivers[i].State != PAWGUARD_DRIVER_WAITING && !Drivers[i].bByList)
            i++;
        if (i >= DriverCount)
        {
            LeaveCriticalSection(&DriverLock);
            break;
        }
        CopyMemory(Hash, Drivers[i].Hash, sizeof(Hash));
        StringCchCopyW(szPath, _countof(szPath), Drivers[i].Path);
        LeaveCriticalSection(&DriverLock);

        Letter = PgAskChecked(Hash);
        if (!Letter)
            continue;
        bDevice = Letter == 'p' && IsForDevice(szPath);

        EnterCriticalSection(&DriverLock);
        Driver = FindHash(Hash);
        if (Driver && Letter == 'c' && Driver->State == PAWGUARD_DRIVER_WAITING)
        {
            LetInByList(Driver);
        }
        else if (Driver && Letter == 'p' && Driver->bByList && !Driver->bTakenBack)
        {
            /* A card asks about it. Until then it stays out from the next start on, but not one for a
               device: that could be the one that makes the picture. */
            Driver->bTakenBack = TRUE;
            Driver->bTold = FALSE;
            if (!bDevice)
            {
                Driver->State = PAWGUARD_DRIVER_WAITING;
                Driver->bByList = FALSE;
            }
            bChanged = TRUE;
        }
        LeaveCriticalSection(&DriverLock);
    }
}

/* LOOKING INSIDE, BEFORE AND AFTER *******************************************/

/* A new driver is looked at before the user is asked. bAgain: all but PawOS's own, because there
   are new virus lists. */
static
VOID
LookInside(BOOL bAgain)
{
    WCHAR szPath[PAWGUARD_MAX_PATH], szNtPath[PAWGUARD_MAX_PATH + 4];
    BYTE Hash[PG_HASH_SIZE];
    PG_FINDING Finding = { 0 };
    PDRIVER Driver;
    ULONG i, Verdict;
    BOOL bBad;

    for (i = 0; WaitForSingleObject(hStop, 0) == WAIT_TIMEOUT; i++)
    {
        EnterCriticalSection(&DriverLock);
        while (i < DriverCount &&
               (Drivers[i].State == PAWGUARD_DRIVER_PART || Drivers[i].State == PAWGUARD_DRIVER_BAD ||
                (Drivers[i].bLooked && !bAgain)))
        {
            i++;
        }
        if (i >= DriverCount)
        {
            LeaveCriticalSection(&DriverLock);
            break;
        }
        CopyMemory(Hash, Drivers[i].Hash, sizeof(Hash));
        StringCchCopyW(szPath, _countof(szPath), Drivers[i].Path);
        LeaveCriticalSection(&DriverLock);

        /* If it is another file by now, that one comes to the door by itself */
        Verdict = LookAtFile(szPath, TRUE, TRUE, bAgain, &Finding);
        bBad = Verdict == PAWGUARD_VERDICT_BAD && !memcmp(Finding.Hash, Hash, sizeof(Hash));

        EnterCriticalSection(&DriverLock);
        Driver = FindHash(Hash);
        if (Driver)
        {
            Driver->bLooked = TRUE;
            if (bBad)
            {
                Driver->State = PAWGUARD_DRIVER_BAD;
                bChanged = TRUE;
            }
        }
        LeaveCriticalSection(&DriverLock);
        if ((bBad || Finding.bDoubt) && SUCCEEDED(StringCchPrintfW(szNtPath, _countof(szNtPath), L"\\??\\%s", szPath)))
        {
            if (bBad)
                PgHandleBadFile(szNtPath, &Finding);
            else
                PgDoubt(szNtPath, &Finding);
        }
    }
}

/* ASKING BEFORE SOMETHING IS INSTALLED ***************************************/

static
VOID
TicketFile(PCWSTR Path, PVOID Context)
{
    PTICKET Ticket = Context;
    PG_FINDING Finding;
    PDRIVER Driver;
    ULONG Verdict;
    CHAR Letter;

    Verdict = LookAtFile(Path, FALSE, FALSE, FALSE, &Finding);
    if (Verdict == PAWGUARD_VERDICT_BAD)
        Ticket->bBad = TRUE;
    if (Verdict != PAWGUARD_VERDICT_CLEAN)
        return;
    Letter = PgAskChecked(Finding.Hash);

    EnterCriticalSection(&DriverLock);
    Driver = FindHash(Finding.Hash);
    if (!Driver)
    {
        Driver = AddDriver(Finding.Hash, Path, bCheck ? PAWGUARD_DRIVER_WAITING : PAWGUARD_DRIVER_ALLOWED, Now(), Ticket->Id);
        if (Driver && Driver->State == PAWGUARD_DRIVER_WAITING && Letter == 'c')
            LetInByList(Driver);
        else if (Driver)
            Driver->bTakenBack = Letter == 'p';
    }
    else if (Driver->State == PAWGUARD_DRIVER_WAITING && Letter == 'c')
    {
        Driver->Group = Ticket->Id;
        LetInByList(Driver);
    }
    else if (Driver->State == PAWGUARD_DRIVER_WAITING || Driver->State == PAWGUARD_DRIVER_REFUSED)
    {
        /* Installing it again is a good reason to ask again */
        Driver->State = PAWGUARD_DRIVER_WAITING;
        Driver->Group = Ticket->Id;
        Driver->bTold = FALSE;
        Driver->bTakenBack = Letter == 'p';
        bChanged = TRUE;
    }
    else if (Driver->State == PAWGUARD_DRIVER_BAD)
    {
        Ticket->bBad = TRUE;
    }
    if (Driver && Ticket->Count < MAX_PACKAGE)
        Ticket->Drivers[Ticket->Count++] = Driver->Id;
    LeaveCriticalSection(&DriverLock);
}

static
VOID
WalkTickets(VOID)
{
    TICKET Ticket;
    DWORD dwAttributes;
    ULONG i;

    for (i = 0; i < MAX_TICKETS; i++)
    {
        EnterCriticalSection(&DriverLock);
        Ticket = Tickets[i];
        LeaveCriticalSection(&DriverLock);
        if (!Ticket.Id || Ticket.bWalked)
            continue;

        dwAttributes = GetFileAttributesW(Ticket.Path);
        if (dwAttributes != INVALID_FILE_ATTRIBUTES && (dwAttributes & FILE_ATTRIBUTE_DIRECTORY))
            WalkFolder(Ticket.Path, MAX_DEPTH, TicketFile, &Ticket);
        else
            TicketFile(Ticket.Path, &Ticket);

        EnterCriticalSection(&DriverLock);
        if (Tickets[i].Id == Ticket.Id)
        {
            Tickets[i].bWalked = TRUE;
            Tickets[i].bBad = Ticket.bBad;
            Tickets[i].Count = Ticket.Count;
            CopyMemory(Tickets[i].Drivers, Ticket.Drivers, sizeof(Ticket.Drivers));
        }
        LeaveCriticalSection(&DriverLock);
    }
}

DWORD
PgAskDriver(PCWSTR Path, PULONGLONG Id)
{
    PTICKET Ticket;

    /* Ticket 0 is always a yes */
    *Id = 0;
    /* While the guard gets to know PawOS's own drivers, minutes long, nobody is turned away */
    if (!bUsable || bTakeAll)
        return ERROR_SUCCESS;
    EnterCriticalSection(&DriverLock);
    Ticket = &Tickets[NextTicket++ % MAX_TICKETS];
    Ticket->Id = *Id = NextId++;
    Ticket->bWalked = Ticket->bBad = FALSE;
    Ticket->Count = 0;
    StringCchCopyW(Ticket->Path, _countof(Ticket->Path), Path);
    LeaveCriticalSection(&DriverLock);
    SetEvent(hWork);
    return ERROR_SUCCESS;
}

DWORD
PgDriverAnswer(ULONGLONG Id, PULONG pAnswer)
{
    DWORD dwError = ERROR_NOT_FOUND;
    PDRIVER Driver;
    ULONG i, j;

    EnterCriticalSection(&DriverLock);
    for (i = 0; i < MAX_TICKETS; i++)
    {
        if (!Id || Tickets[i].Id != Id)
            continue;

        dwError = ERROR_SUCCESS;
        *pAnswer = Tickets[i].bBad ? PAWGUARD_ASK_BAD : Tickets[i].bWalked ? PAWGUARD_ASK_YES : PAWGUARD_ASK_WAIT;
        for (j = 0; *pAnswer != PAWGUARD_ASK_BAD && j < Tickets[i].Count; j++)
        {
            Driver = FindId(Tickets[i].Drivers[j]);
            if (!Driver)
                continue;
            if (Driver->State == PAWGUARD_DRIVER_BAD)
                *pAnswer = PAWGUARD_ASK_BAD;
            else if (Driver->State == PAWGUARD_DRIVER_REFUSED)
                *pAnswer = PAWGUARD_ASK_NO;
            else if (*pAnswer == PAWGUARD_ASK_YES && (Driver->State == PAWGUARD_DRIVER_WAITING || !Driver->bLooked) &&
                     Driver->State != PAWGUARD_DRIVER_PART)
                *pAnswer = PAWGUARD_ASK_WAIT;
        }
        break;
    }
    LeaveCriticalSection(&DriverLock);
    return dwError;
}

/* THE WINDOW *****************************************************************/

static
VOID
FillItem(const DRIVER *Driver, PPAWGUARD_ITEM Item)
{
    Item->Id = Driver->Id;
    Item->Time = Driver->Time;
    Item->Level = Driver->State;
    Item->Done = (Driver->bEarly ? PAWGUARD_EARLY : 0) | (Driver->bTakenBack ? PAWGUARD_TAKEN_BACK : 0);
    Item->Name[0] = 0;
    PgIsMisused(Driver->Hash, Item->Name, _countof(Item->Name));
    StringCchCopyW(Item->Path, _countof(Item->Path), Driver->Path);
}

DWORD
PgNextDriver(PPAWGUARD_ITEM Item)
{
    DWORD dwError = ERROR_NO_MORE_ITEMS;
    ULONG i, j;

    EnterCriticalSection(&DriverLock);
    for (i = 0; bCheck && i < DriverCount && dwError != ERROR_SUCCESS; i++)
    {
        if (Drivers[i].bTold || (Drivers[i].State != PAWGUARD_DRIVER_WAITING &&
                                 !(Drivers[i].State == PAWGUARD_DRIVER_ALLOWED && Drivers[i].bTakenBack)))
        {
            continue;
        }

        /* One question for a whole package, once all of it was looked at */
        for (j = 0; j < MAX_TICKETS; j++)
        {
            if (Tickets[j].Id == Drivers[i].Group && !Tickets[j].bWalked)
                break;
        }
        if (j < MAX_TICKETS)
            continue;
        for (j = 0; j < DriverCount; j++)
        {
            if (Drivers[j].Group == Drivers[i].Group &&
                (!Drivers[j].bLooked || Drivers[j].State == PAWGUARD_DRIVER_BAD))
            {
                break;
            }
        }
        if (j < DriverCount)
            continue;

        FillItem(&Drivers[i], Item);
        for (j = 0; j < DriverCount; j++)
        {
            if (Drivers[j].Group != Drivers[i].Group)
                continue;
            Drivers[j].bTold = TRUE;
            if (!Item->Name[0])
                PgIsMisused(Drivers[j].Hash, Item->Name, _countof(Item->Name));
        }
        dwError = ERROR_SUCCESS;
    }
    LeaveCriticalSection(&DriverLock);
    return dwError;
}

/* Newest first */
DWORD
PgGetDriver(ULONG Index, PPAWGUARD_ITEM Item)
{
    DWORD dwError = ERROR_NO_MORE_ITEMS;
    ULONG i;

    EnterCriticalSection(&DriverLock);
    for (i = DriverCount; i-- > 0; )
    {
        if (Drivers[i].State == PAWGUARD_DRIVER_PART || Index-- > 0)
            continue;
        FillItem(&Drivers[i], Item);
        dwError = ERROR_SUCCESS;
        break;
    }
    LeaveCriticalSection(&DriverLock);
    return dwError;
}

typedef struct _START
{
    PCWSTR Path;
    BOOL bFound, bDevice;
    ULONG Kind, Begin;              /* SERVICE_KERNEL_DRIVER, SERVICE_BOOT_START and so on */
    WCHAR szName[256];
} START, *PSTART;

/* Is this service the driver of a device? Devices that are unplugged count too. The service's own
   Enum key only knows the ones that it really runs, so not one that was turned away.
   Enum\bus\device\instance has the value Service. */
static
BOOL
HasDevice(HKEY hParent, PCWSTR SubKey, ULONG Depth, PCWSTR Service)
{
    WCHAR szName[256];
    BOOL bFound = FALSE;
    DWORD i, cch;
    HKEY hKey;

    if (Depth == 3)
    {
        cch = sizeof(szName);
        return RegGetValueW(hParent, SubKey, L"Service", RRF_RT_REG_SZ, NULL, szName, &cch) == ERROR_SUCCESS &&
               !_wcsicmp(szName, Service);
    }
    if (RegOpenKeyExW(hParent, SubKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return FALSE;
    for (i = 0; !bFound && (cch = _countof(szName),
                RegEnumKeyExW(hKey, i, szName, &cch, NULL, NULL, NULL, NULL) == ERROR_SUCCESS); i++)
    {
        /* PawOS's own: drivers without a device have an entry there as well */
        if (Depth || _wcsicmp(szName, L"Root"))
            bFound = HasDevice(hKey, szName, Depth + 1, Service);
    }
    RegCloseKey(hKey);
    return bFound;
}

static
BOOL
FindService(PCWSTR Name, PCWSTR Path, HKEY hKey, PVOID Context)
{
    DWORD cb, dwType;
    PSTART Start = Context;

    if (_wcsicmp(Path, Start->Path))
        return TRUE;
    Start->bFound = TRUE;
    StringCchCopyW(Start->szName, _countof(Start->szName), Name);
    cb = sizeof(Start->Kind);
    RegQueryValueExW(hKey, L"Type", NULL, &dwType, (PBYTE)&Start->Kind, &cb);
    cb = sizeof(Start->Begin);
    RegQueryValueExW(hKey, L"Start", NULL, &dwType, (PBYTE)&Start->Begin, &cb);
    Start->bDevice = HasDevice(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Enum", 0, Name);
    return FALSE;
}

static
BOOL
IsForDevice(PCWSTR Path)
{
    START Start = { Path };

    WalkServices(FindService, &Start);
    return Start.bFound && Start.bDevice;
}

static
DWORD
WINAPI
StartThread(PVOID Parameter)
{
    SC_HANDLE hManager, hService = NULL;

    hManager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (hManager)
        hService = OpenServiceW(hManager, Parameter, SERVICE_START);
    if (hService)
    {
        StartServiceW(hService, 0, NULL);
        CloseServiceHandle(hService);
    }
    if (hManager)
        CloseServiceHandle(hManager);
    HeapFree(GetProcessHeap(), 0, Parameter);
    return 0;
}

static
BOOL
SetBegin(PCWSTR Name, DWORD Begin)
{
    SC_HANDLE hManager, hService = NULL;
    BOOL bOk = FALSE;

    hManager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (hManager)
        hService = OpenServiceW(hManager, Name, SERVICE_CHANGE_CONFIG);
    if (hService)
    {
        bOk = ChangeServiceConfigW(hService, SERVICE_KERNEL_DRIVER, Begin, SERVICE_NO_CHANGE, NULL, NULL,
                                   NULL, NULL, NULL, NULL, NULL);
        CloseServiceHandle(hService);
    }
    if (hManager)
        CloseServiceHandle(hManager);
    return bOk;
}

/* It was turned away and may come in now. A driver without a device starts right away, one for a
   device gets its chance when the PC starts again. Returns TRUE if that is needed. */
static
BOOL
StartDriver(PCWSTR Path)
{
    START Start = { Path };
    DWORD Begin, cb = sizeof(Begin);
    WCHAR szKey[512];
    PWSTR Name;
    HANDLE hThread = NULL;

    WalkServices(FindService, &Start);
    if (Start.bFound)
    {
        StringCchPrintfW(szKey, _countof(szKey), SERVICES_KEY L"\\%s", Start.szName);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, szKey, OLD_START, RRF_RT_REG_DWORD, NULL, &Begin, &cb) == ERROR_SUCCESS &&
            SetBegin(Start.szName, Begin))
        {
            RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, szKey, OLD_START);
        }
    }
    if (!Start.bFound || Start.bDevice)
        return Start.bFound;

    Name = HeapAlloc(GetProcessHeap(), 0, sizeof(Start.szName));
    if (Name)
    {
        CopyMemory(Name, Start.szName, sizeof(Start.szName));
        hThread = CreateThread(NULL, 0, StartThread, Name, 0, NULL);
        if (hThread)
            CloseHandle(hThread);
        else
            HeapFree(GetProcessHeap(), 0, Name);
    }
    return !hThread;
}

/* One that starts before the guard can only be kept out by not starting it that early. Never done
   to what the PC may need to start: a drive's driver, a file system. Returns FALSE then. */
static
BOOL
StartLater(PCWSTR Path)
{
    START Start = { Path };
    WCHAR szKey[512];

    WalkServices(FindService, &Start);
    if (!Start.bFound || Start.bDevice || Start.Kind != SERVICE_KERNEL_DRIVER || Start.Begin == SERVICE_BOOT_START)
        return FALSE;
    if (Start.Begin >= SERVICE_DEMAND_START)
        return TRUE;

    /* Remembered for when the answer changes */
    StringCchPrintfW(szKey, _countof(szKey), SERVICES_KEY L"\\%s", Start.szName);
    return RegSetKeyValueW(HKEY_LOCAL_MACHINE, szKey, OLD_START, REG_DWORD, &Start.Begin,
                           sizeof(Start.Begin)) == ERROR_SUCCESS &&
           SetBegin(Start.szName, SERVICE_DEMAND_START);
}

DWORD
PgSetDriver(ULONGLONG Id, BOOL bAllow, PULONG pRestart)
{
    WCHAR szPath[PAWGUARD_MAX_PATH] = L"";
    DWORD dwError = ERROR_NOT_FOUND;
    ULONGLONG Group = 0;
    BOOL bEarly = FALSE;
    ULONG i;

    EnterCriticalSection(&DriverLock);
    for (i = 0; i < DriverCount; i++)
    {
        if (Drivers[i].Id == Id && Drivers[i].State != PAWGUARD_DRIVER_PART)
        {
            Group = Drivers[i].Group;
            bEarly = Drivers[i].bEarly;
            StringCchCopyW(szPath, _countof(szPath), Drivers[i].Path);
            dwError = ERROR_SUCCESS;
        }
    }
    for (i = 0; dwError == ERROR_SUCCESS && i < DriverCount; i++)
    {
        if (Drivers[i].Group != Group || Drivers[i].State == PAWGUARD_DRIVER_PART)
            continue;
        /* One that the scanner doesn't like only if it is the one that was asked for. And then the
           scanner has to let it in as well. */
        if (Drivers[i].State == PAWGUARD_DRIVER_BAD && Drivers[i].Id != Id)
            continue;
        if (bAllow && Drivers[i].State == PAWGUARD_DRIVER_BAD && !PgTrust(Drivers[i].Hash))
            dwError = ERROR_ACCESS_DENIED;
        else
            Drivers[i].State = bAllow ? PAWGUARD_DRIVER_ALLOWED : PAWGUARD_DRIVER_REFUSED;
        Drivers[i].bTold = TRUE;
        /* From now on this is a person's answer, and the checked list has no say any more */
        Drivers[i].bByList = Drivers[i].bTakenBack = FALSE;
        bChanged = TRUE;
    }
    LeaveCriticalSection(&DriverLock);

    if (dwError == ERROR_SUCCESS)
    {
        SaveList();
        if (bAllow)
            *pRestart = StartDriver(szPath) && !bEarly;
        else
            *pRestart = !bEarly || StartLater(szPath) ? 1 : 2;
    }
    return dwError;
}

VOID
PgSetDriverCheck(BOOL bOn)
{
    InterlockedExchange(&bCheck, bOn);
}

/* What came in while nobody looked stays in */
VOID
PgTakeLoadedDrivers(VOID)
{
    STOCK Stock = { PAWGUARD_DRIVER_ALLOWED, TRUE, FALSE };

    if (!bUsable)
        return;
    TakeLoaded(&Stock);
    WalkServices(TakeBootService, &Stock);
}

BOOL
PgDriverCheckOn(VOID)
{
    return bUsable && bCheck;
}

/* ALWAYS THERE ***************************************************************/

static
DWORD
WINAPI
DriverThread(PVOID Parameter)
{
    HANDLE Handles[2] = { hStop, hWork };
    ULONG Turn, LastTurn = PgEngineTurn();
    DWORD dwWait, dwSince = GetTickCount();
    BOOL bAgain = FALSE;
    LONG Checked = 0;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    if (bTakeAll)
    {
        TakeStock();
        SaveList();
        InterlockedExchange(&bTakeAll, FALSE);
    }
    else
    {
        LookAtEarlyOnes();
    }

    do
    {
        WalkTickets();
        if (Checked != PgCheckedTurn())
        {
            Checked = PgCheckedTurn();
            CompareWithChecked();
        }
        LookInside(FALSE);

        /* New virus lists: look at everything again, once the PC has settled */
        Turn = PgEngineTurn();
        if (Turn != LastTurn)
        {
            LastTurn = Turn;
            dwSince = GetTickCount();
            bAgain = TRUE;
        }
        if (bAgain && GetTickCount() - dwSince >= 2 * 60 * 1000)
        {
            bAgain = FALSE;
            LookInside(TRUE);
        }
        SaveList();
        dwWait = WaitForMultipleObjects(2, Handles, FALSE, 30000);
    } while (dwWait != WAIT_OBJECT_0);
    SaveList();
    return 0;
}

VOID
PgInitDrivers(HANDLE hStopEvent)
{
    WCHAR szFolder[MAX_PATH];
    HANDLE hThread;

    InitializeCriticalSection(&DriverLock);
    hStop = hStopEvent;
    hWork = CreateEventW(NULL, FALSE, FALSE, NULL);
    bCheck = PgReadValue(L"DriverCheck", 1) != 0;

    /* The live disc has no place for a list, so there nobody is asked */
    if (!hWork || !PgPrivateFolder(L"Drivers", szFolder, _countof(szFolder)))
        return;
    StringCchPrintfW(szList, _countof(szList), L"%s\\drivers.txt", szFolder);
    StringCchPrintfW(szNewList, _countof(szNewList), L"%s\\drivers.new", szFolder);

    LoadList();
    bTakeAll = !DriverCount || KnownStamp != SystemStamp();
    hThread = CreateThread(NULL, 0, DriverThread, NULL, 0, NULL);
    if (hThread)
    {
        CloseHandle(hThread);
        bUsable = TRUE;
    }
}
