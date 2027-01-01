/*
 * PROJECT:     Paw Guard window
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Looks at USB sticks and drives by itself when they are plugged in
 */

/* Nothing is shown unless something bad was found, and then the usual card tells. It's a quick
   look, not a promise: the folders on top first, and it stops after a while. Whatever it didn't
   get to is still checked when it is started. */

#include "guard.h"
#include <ntddstor.h>

#define LOOK_EVERY_MS       2000
#define TRY_AGAIN_MS        30000           /* an empty card reader, or the virus list isn't there yet */
#define MAX_LOOK_MS         (5 * 60 * 1000)
#define MAX_LOOK_FILES      3000
#define FULL_SPEED_FILES    200
#define MAX_FILE_SIZE       (64 * 1024 * 1024)      /* the engines don't get more than this */
#define MAX_FOLDERS         2000

typedef struct _DRIVE
{
    BOOL bHere;
    BOOL bPlugged;          /* hangs on a cable or in a slot, so it's ours to look at */
    BOOL bLooked;
    ULONG Known;            /* how many threats the guard knew when it looked */
    DWORD dwTried;
} DRIVE, *PDRIVE;

typedef struct _FOLDER
{
    struct _FOLDER *Next;
    WCHAR szPath[ANYSIZE_ARRAY];
} FOLDER, *PFOLDER;

typedef struct _LOOK_WORK
{
    WIN32_FIND_DATAW Find;
    WCHAR szPath[PAWGUARD_MAX_PATH];
    PAWGUARD_REPLY Reply;
} LOOK_WORK, *PLOOK_WORK;

static
BOOL
IsPlugged(WCHAR Letter)
{
    WCHAR szRoot[] = L"A:\\", szDevice[] = L"\\\\.\\A:", szWindows[MAX_PATH];
    STORAGE_PROPERTY_QUERY Query = { StorageDeviceProperty, PropertyStandardQuery };
    union { STORAGE_DEVICE_DESCRIPTOR Descriptor; BYTE Bytes[1024]; } Out;
    HANDLE hDevice;
    UINT uType;
    DWORD cb;
    BOOL bOk;

    /* PawOS itself may run from a stick */
    if (!GetWindowsDirectoryW(szWindows, _countof(szWindows)) || towupper(szWindows[0]) == Letter)
        return FALSE;

    szRoot[0] = szDevice[4] = Letter;
    uType = GetDriveTypeW(szRoot);
    if (uType != DRIVE_REMOVABLE && uType != DRIVE_FIXED)
        return FALSE;

    hDevice = CreateFileW(szDevice, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hDevice != INVALID_HANDLE_VALUE)
    {
        ZeroMemory(&Out, sizeof(Out));
        bOk = DeviceIoControl(hDevice, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), &Out, sizeof(Out), &cb, NULL);
        CloseHandle(hDevice);
        if (bOk && (Out.Descriptor.BusType == BusTypeUsb || Out.Descriptor.BusType == BusType1394 ||
                    Out.Descriptor.BusType == BusTypeSd || Out.Descriptor.BusType == BusTypeMmc))
        {
            return TRUE;
        }
    }
    /* A and B are floppies, and those rattle */
    return uType == DRIVE_REMOVABLE && Letter > L'B';
}

static
VOID
AddFolder(PFOLDER **Last, PULONG Count, PCWSTR Path)
{
    SIZE_T cb = (wcslen(Path) + 1) * sizeof(WCHAR);
    PFOLDER Folder;

    if (*Count >= MAX_FOLDERS || !(Folder = HeapAlloc(GetProcessHeap(), 0, FIELD_OFFSET(FOLDER, szPath) + cb)))
        return;
    Folder->Next = NULL;
    CopyMemory(Folder->szPath, Path, cb);
    **Last = Folder;
    *Last = &Folder->Next;
    ++*Count;
}

/* Returns FALSE if the drive couldn't be read at all */
static
BOOL
LookAtDrive(WCHAR Letter, PLOOK_WORK Work)
{
    WCHAR szDrive[] = L"A:";
    PFOLDER First = NULL, *Last = &First, Folder;
    ULONG Folders = 0, Files = 0;
    DWORD dwStart = GetTickCount(), dwFile;
    BOOL bRead = FALSE, bStop = FALSE;
    HANDLE hFind;

    szDrive[0] = Letter;
    AddFolder(&Last, &Folders, szDrive);
    while ((Folder = First) != NULL)
    {
        if (!bStop && SUCCEEDED(StringCchPrintfW(Work->szPath, _countof(Work->szPath), L"%s\\*", Folder->szPath)) &&
            (hFind = FindFirstFileW(Work->szPath, &Work->Find)) != INVALID_HANDLE_VALUE)
        {
            bRead = TRUE;
            do
            {
                if (!wcscmp(Work->Find.cFileName, L".") || !wcscmp(Work->Find.cFileName, L"..") ||
                    (Work->Find.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                    FAILED(StringCchPrintfW(Work->szPath, _countof(Work->szPath), L"%s\\%s",
                                            Folder->szPath, Work->Find.cFileName)))
                {
                    continue;
                }
                if (Work->Find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                {
                    AddFolder(&Last, &Folders, Work->szPath);
                    continue;
                }
                if (Work->Find.nFileSizeHigh || !Work->Find.nFileSizeLow || Work->Find.nFileSizeLow > MAX_FILE_SIZE)
                    continue;

                dwFile = GetTickCount();
                GuardCall(PawGuardCheckFile, 0, 0, Work->szPath, &Work->Reply);

                /* A big drive gets half the time at most, so that nobody notices */
                if (++Files > FULL_SPEED_FILES)
                    Sleep(min(GetTickCount() - dwFile, 500) + 1);
                bStop = Files >= MAX_LOOK_FILES || GetTickCount() - dwStart > MAX_LOOK_MS ||
                        !(GetLogicalDrives() & (1 << (Letter - L'A')));
            } while (!bStop && FindNextFileW(hFind, &Work->Find));
            FindClose(hFind);
        }
        First = Folder->Next;
        if (!First)
            Last = &First;
        HeapFree(GetProcessHeap(), 0, Folder);
    }
    return bRead;
}

static
DWORD
WINAPI
StickThread(PVOID Parameter)
{
    static DRIVE Drives[26];
    PLOOK_WORK Work = Parameter;
    DWORD dwDrives;
    ULONG i;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    for (;; Sleep(LOOK_EVERY_MS))
    {
        dwDrives = GetLogicalDrives();
        for (i = 0; i < _countof(Drives); i++)
        {
            PDRIVE Drive = &Drives[i];

            if (!(dwDrives & (1 << i)))
            {
                Drive->bHere = FALSE;
                continue;
            }
            if (!Drive->bHere)
            {
                ZeroMemory(Drive, sizeof(*Drive));
                Drive->bHere = TRUE;
                Drive->bPlugged = IsPlugged((WCHAR)(L'A' + i));
                Drive->dwTried = GetTickCount() - TRY_AGAIN_MS;
            }
            if (!Drive->bPlugged || GetTickCount() - Drive->dwTried < TRY_AGAIN_MS)
                continue;
            Drive->dwTried = GetTickCount();

            /* Once is enough, unless the guard knew next to nothing then: on a new PC the virus list
               comes a few minutes after the first start, and it takes a moment to read it */
            if (GuardCall(PawGuardStatus, 0, 0, NULL, &Work->Reply) != ERROR_SUCCESS || !Work->Reply.Status.Enabled ||
                (Drive->bLooked && Work->Reply.Status.Known / 2 <= Drive->Known))
            {
                continue;
            }
            Drive->Known = Work->Reply.Status.Known;
            Drive->bLooked = LookAtDrive((WCHAR)(L'A' + i), Work);
            Drive->dwTried = GetTickCount();
        }
    }
    return 0;
}

VOID
WatchSticks(VOID)
{
    PLOOK_WORK Work;
    HANDLE hThread;
    DWORD dwOn = 1, cb = sizeof(dwOn);
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\PawGuard\\Parameters", 0,
                      KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(hKey, L"Sticks", NULL, NULL, (PBYTE)&dwOn, &cb) != ERROR_SUCCESS)
            dwOn = 1;
        RegCloseKey(hKey);
    }
    if (!dwOn || !(Work = HeapAlloc(GetProcessHeap(), 0, sizeof(*Work))))
        return;

    /* Empty card readers must not ask for a disk */
    SetErrorMode(SetErrorMode(0) | SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    hThread = CreateThread(NULL, 0, StickThread, Work, 0, NULL);
    if (hThread)
        CloseHandle(hThread);
    else
        HeapFree(GetProcessHeap(), 0, Work);
}
