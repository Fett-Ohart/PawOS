/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Gets fresh virus lists once a day
 *
 * This program doesn't talk to the internet itself. Two others do that and are only started here:
 * pawfresh.exe fetches ClamAV's lists, "pawupdate.exe /lists" fetches our own.
 */

#include "pawguard.h"
#include <ntsecapi.h>

#define LISTS_KEY           L"SOFTWARE\\Rune Paw\\PawOS\\Lists"
#define DRIVERS_KEY         L"SOFTWARE\\Rune Paw\\PawOS\\Drivers"
#define MINUTE              ((ULONGLONG)60 * 10000000)
#define DAY                 (24 * 60 * MINUTE)
#define MAX_RUN             (60 * 60 * 1000)        /* a slow line gets an hour */
#define MAX_LIST            (64 * 1024 * 1024)

static HANDLE hNow;                 /* set: don't wait for the next day */

static
ULONGLONG
Now(VOID)
{
    FILETIME Time;

    GetSystemTimeAsFileTime(&Time);
    return ((ULONGLONG)Time.dwHighDateTime << 32) | Time.dwLowDateTime;
}

static
ULONGLONG
ReadTime(PCWSTR Key, PCWSTR Name)
{
    ULONGLONG Time = 0;
    DWORD cb = sizeof(Time);

    if (RegGetValueW(HKEY_LOCAL_MACHINE, Key, Name, RRF_RT_ANY, NULL, &Time, &cb) != ERROR_SUCCESS || cb != sizeof(Time))
        return 0;
    return Time;
}

static
VOID
WriteTime(PCWSTR Key, PCWSTR Name, ULONGLONG Time)
{
    HKEY hKey;

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, Key, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return;
    RegSetValueExW(hKey, Name, 0, REG_QWORD, (PBYTE)&Time, sizeof(Time));
    RegCloseKey(hKey);
}

/* Many PCs start at nine. They shouldn't all ask at the same minute. */
static
ULONGLONG
RandomMinutes(ULONG Low, ULONG High)
{
    ULONG Random = GetTickCount();

    RtlGenRandom(&Random, sizeof(Random));
    return (Low + Random % (High - Low + 1)) * MINUTE;
}

/* Whole or not at all, also when the power goes out */
static
BOOL
TakeList(PCWSTR From, PCWSTR To)
{
    WIN32_FILE_ATTRIBUTE_DATA Info;
    WCHAR szNew[MAX_PATH];

    if (!GetFileAttributesExW(From, GetFileExInfoStandard, &Info) || Info.nFileSizeHigh || Info.nFileSizeLow > MAX_LIST)
        return FALSE;
    StringCchPrintfW(szNew, _countof(szNew), L"%s.new", To);
    if (CopyFileW(From, szNew, FALSE) && MoveFileExW(szNew, To, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return TRUE;
    DeleteFileW(szNew);
    return FALSE;
}

/* What the driver review has checked. It comes from somewhere else than the other lists, so it may be there when they
   aren't. PgLoadChecked notices the new one by itself. */
static
VOID
TakeDriverList(VOID)
{
    WCHAR szFolder[MAX_PATH], szFrom[MAX_PATH], szTo[MAX_PATH];
    DWORD cb = sizeof(szFolder);

    if (RegGetValueW(HKEY_LOCAL_MACHINE, DRIVERS_KEY, L"Folder", RRF_RT_REG_SZ, NULL, szFolder, &cb) != ERROR_SUCCESS)
        return;
    StringCchPrintfW(szFrom, _countof(szFrom), L"%s\\checked-drivers.txt", szFolder);
    GetWindowsDirectoryW(szTo, _countof(szTo));
    StringCchCatW(szTo, _countof(szTo), L"\\PawGuard\\checked-drivers.txt");
    TakeList(szFrom, szTo);
}

/* Our own lists. The updater has checked who made them, and tells where they are. */
static
VOID
FetchOurs(HANDLE hStop)
{
    WCHAR szProgram[MAX_PATH], szFolder[MAX_PATH], szFrom[MAX_PATH], szTo[MAX_PATH];
    BOOL bRules = FALSE;
    DWORD dwResult, cb = sizeof(szFolder), dwReady = 0, cbReady = sizeof(dwReady);
    ULONG i;

    /* An updater that doesn't know "/lists" would open its window, where nobody sees it */
    if (RegGetValueW(HKEY_LOCAL_MACHINE, LISTS_KEY, L"Ready", RRF_RT_REG_DWORD, NULL, &dwReady, &cbReady) !=
        ERROR_SUCCESS || !dwReady)
    {
        return;
    }

    GetSystemDirectoryW(szProgram, _countof(szProgram));
    StringCchCatW(szProgram, _countof(szProgram), L"\\pawupdate.exe");
    dwResult = PgRunHelper(szProgram, L"/lists", FALSE, hStop, 10 * 60 * 1000);
    TakeDriverList();
    if (dwResult != 0)
        return;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, LISTS_KEY, L"Folder", RRF_RT_REG_SZ, NULL, szFolder, &cb) != ERROR_SUCCESS)
        return;

    for (i = 0; i < 2; i++)
    {
        GetWindowsDirectoryW(szTo, _countof(szTo));
        if (i == 0)
        {
            StringCchCatW(szTo, _countof(szTo), L"\\PawGuard\\Engines\\YARA-X\\Rules");
            CreateDirectoryW(szTo, NULL);
            StringCchCatW(szTo, _countof(szTo), L"\\pawos.yar");
        }
        else
        {
            StringCchCatW(szTo, _countof(szTo), L"\\PawGuard\\wanted.txt");
        }
        StringCchPrintfW(szFrom, _countof(szFrom), L"%s\\%s", szFolder, i == 0 ? L"rules.yar" : L"wanted.txt");
        if (TakeList(szFrom, szTo) && i == 0)
            bRules = TRUE;
    }

    /* PgLoadWanted notices a new wanted list by itself */
    if (bRules)
        PgReloadEngine(L"YARA-X");
}

/* A new PC has ClamAV, but not its list yet */
BOOL
PgListMissing(VOID)
{
    WCHAR szFolder[MAX_PATH], szPath[MAX_PATH];
    WIN32_FIND_DATAW Find;
    HANDLE hFind;

    GetWindowsDirectoryW(szFolder, _countof(szFolder));
    /* Started from the disc: there is no place for a list */
    szFolder[3] = 0;
    if (GetDriveTypeW(szFolder) == DRIVE_CDROM)
        return FALSE;

    GetWindowsDirectoryW(szFolder, _countof(szFolder));
    StringCchCatW(szFolder, _countof(szFolder), L"\\PawGuard\\Engines\\ClamAV");
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\pawclam.exe", szFolder);
    if (GetFileAttributesW(szPath) == INVALID_FILE_ATTRIBUTES)
        return FALSE;
    StringCchPrintfW(szPath, _countof(szPath), L"%s\\Rules\\main.c?d", szFolder);
    hFind = FindFirstFileW(szPath, &Find);
    if (hFind == INVALID_HANDLE_VALUE)
        return TRUE;
    FindClose(hFind);
    return FALSE;
}

/* ClamAV's lists. Returns what pawfresh.exe said, see there. */
static
DWORD
FetchClam(HANDLE hStop)
{
    WCHAR szFolder[MAX_PATH], szProgram[MAX_PATH], szArguments[3 * MAX_PATH];
    DWORD dwResult;

    GetWindowsDirectoryW(szFolder, _countof(szFolder));
    StringCchCatW(szFolder, _countof(szFolder), L"\\PawGuard\\Engines\\ClamAV");
    StringCchPrintfW(szProgram, _countof(szProgram), L"%s\\Rules", szFolder);
    CreateDirectoryW(szProgram, NULL);
    StringCchPrintfW(szProgram, _countof(szProgram), L"%s\\pawfresh.exe", szFolder);
    StringCchPrintfW(szArguments, _countof(szArguments), L"\"%s\\Rules\" \"%s\\certs\"", szFolder, szFolder);
    dwResult = PgRunHelper(szProgram, szArguments, TRUE, hStop, MAX_RUN);
    if (dwResult == 0)
        PgReloadEngine(L"ClamAV");
    return dwResult;
}

static
DWORD
WINAPI
FreshThread(PVOID Parameter)
{
    HANDLE hStop = Parameter, Wait[2] = { hStop, hNow };
    ULONGLONG Last, Next, Time;
    DWORD dwResult;

    /* Never while PawOS is still starting. A new PC gets its lists soon, others when a day is over. */
    Time = Now();
    Last = PgListMissing() ? 0 : ReadTime(PG_KEY, L"ListsAsked");
    Next = Time + (Last ? RandomMinutes(5, 30) : RandomMinutes(2, 5));
    if (Last <= Time && Last + DAY > Next)
        Next = Last + DAY;

    for (;;)
    {
        /* The clock can jump, so look at it every minute instead of sleeping for a day */
        while ((Time = Now()) < Next && Next - Time <= 2 * DAY)
        {
            dwResult = WaitForMultipleObjects(2, Wait, FALSE, 60000);
            if (dwResult == WAIT_OBJECT_0 + 1)
                break;
            if (dwResult != WAIT_TIMEOUT)
                return 0;
        }

        if (PgReadValue(L"FreshLists", 1))
        {
            FetchOurs(hStop);
            dwResult = FetchClam(hStop);
        }
        else
        {
            dwResult = 1;
        }
        if (WaitForSingleObject(hStop, 0) != WAIT_TIMEOUT)
            return 0;

        PgWriteValue(L"ListsResult", dwResult);
        Time = Now();
        if (dwResult == 2)
        {
            /* No internet, most likely. A PC without any list looks again soon. */
            Next = Time + (PgListMissing() ? RandomMinutes(8, 15) : RandomMinutes(45, 75));
            continue;
        }
        if (dwResult == 3 && PgListMissing())
        {
            /* pawfresh.exe itself knows how long ClamAV's servers want to be left alone */
            Next = Time + RandomMinutes(240, 300);
            continue;
        }
        WriteTime(PG_KEY, L"ListsAsked", Time);
        if (dwResult <= 1 && PgReadValue(L"FreshLists", 1))
            WriteTime(LISTS_KEY, L"Refreshed", Time);
        Next = Time + DAY + RandomMinutes(0, 60);
    }
}

VOID
PgFetchNow(VOID)
{
    SetEvent(hNow);
}

VOID
PgInitFresh(HANDLE hStop)
{
    HANDLE hThread;

    hNow = CreateEventW(NULL, FALSE, FALSE, NULL);
    hThread = CreateThread(NULL, 0, FreshThread, hStop, 0, NULL);
    if (hThread)
        CloseHandle(hThread);
}
