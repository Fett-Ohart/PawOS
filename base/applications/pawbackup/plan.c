/*
 * PROJECT:     PawOS Backup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Puts the parts together: back up, go back, new keys, and the service that does it every day
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "win.h"
#include <sddl.h>
#include <stdlib.h>
#include <stdio.h>

#define KEYS            PLAN_KEY L"\\Keys"      /* only PawOS itself and administrators can read it */
#define DAY             (24ull * 3600 * 10000000)
#define LOCAL_DAYS      14
#define DISK_FOLDER     L"PawOS Backup"
#define CHECK_PARTS     30                      /* the whole backup disk is read once a month */

/***** what was chosen *****/

static HKEY OpenKeys(BOOL secret)
{
    SECURITY_ATTRIBUTES attributes = { sizeof(attributes) };
    HKEY key = NULL;

    if (secret)
        ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;CI;KA;;;SY)(A;CI;KA;;;BA)", SDDL_REVISION_1,
                                                             &attributes.lpSecurityDescriptor, NULL);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, secret ? KEYS : PLAN_KEY, 0, NULL, 0, KEY_READ | KEY_WRITE,
                        attributes.lpSecurityDescriptor ? &attributes : NULL, &key, NULL))
        key = NULL;
    LocalFree(attributes.lpSecurityDescriptor);
    return key;
}

/* Everybody may look at the plan, only administrators may change it */
static HKEY LookKeys(BOOL secret)
{
    HKEY key;
    return RegOpenKeyExW(HKEY_LOCAL_MACHINE, secret ? KEYS : PLAN_KEY, 0, KEY_READ, &key) ? NULL : key;
}

static BOOL GetValue(HKEY key, LPCWSTR name, void *data, DWORD size)
{
    DWORD got = size;
    return key && !RegQueryValueExW(key, name, NULL, NULL, data, &got) && got == size;
}

static void SetNumber(HKEY key, LPCWSTR name, uint64_t value)
{
    if (key)
        RegSetValueExW(key, name, 0, REG_BINARY, (const BYTE *)&value, sizeof(value));
}

void Plan_Read(PLAN *plan)
{
    HKEY key = LookKeys(FALSE);
    DWORD size = sizeof(plan->Folder) - sizeof(WCHAR), value;

    memset(plan, 0, sizeof(*plan));
    plan->Daily = plan->BeforeInstall = TRUE;
    if (!key)
        return;
    if (RegQueryValueExW(key, L"Folder", NULL, NULL, (BYTE *)plan->Folder, &size) || !GetValue(key, L"RepoId", plan->RepoId, 16))
        plan->Folder[0] = 0;
    if (GetValue(key, L"Locked", &value, sizeof(value))) plan->Locked = value;
    if (GetValue(key, L"Daily", &value, sizeof(value))) plan->Daily = value;
    if (GetValue(key, L"BeforeInstall", &value, sizeof(value))) plan->BeforeInstall = value;
    GetValue(key, L"LastDaily", &plan->LastDaily, sizeof(plan->LastDaily));
    GetValue(key, L"LastCheck", &plan->LastCheck, sizeof(plan->LastCheck));
    GetValue(key, L"NextPart", &plan->NextPart, sizeof(plan->NextPart));
    RegCloseKey(key);
}

void Plan_SetSwitch(LPCWSTR name, BOOL on)
{
    HKEY key = OpenKeys(FALSE);
    DWORD value = on;
    if (!key)
        return;
    RegSetValueExW(key, name, 0, REG_DWORD, (BYTE *)&value, sizeof(value));
    RegCloseKey(key);
}

static BOOL ReadKey(LPCWSTR name, PB_KEY *secret)
{
    HKEY key = LookKeys(TRUE);
    BOOL good = GetValue(key, name, secret, sizeof(*secret));
    if (key)
        RegCloseKey(key);
    return good;
}

/* On the disk before this returns. NULL removes it. */
static BOOL WriteKey(LPCWSTR name, const PB_KEY *secret)
{
    HKEY key = OpenKeys(TRUE);
    LONG error;
    if (!key)
        return FALSE;
    if (secret)
        error = RegSetValueExW(key, name, 0, REG_BINARY, secret->b, sizeof(*secret));
    else
    {
        error = RegDeleteValueW(key, name);
        if (error == ERROR_FILE_NOT_FOUND)
            error = 0;
    }
    if (!error)
        error = RegFlushKey(key);
    RegCloseKey(key);
    return !error;
}

static void ToUtf8(LPCWSTR text, char *utf8, int room)
{
    if (!WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, room, NULL, NULL))
        utf8[0] = 0;
}

static BOOL IsOurs(LPCWSTR folder, const uint8_t want[16])
{
    char path[MAX_PATH * 3];
    uint8_t id[16];
    ToUtf8(folder, path, sizeof(path));
    return !pb_read_id(path, id) && !memcmp(id, want, 16);
}

BOOL Plan_FindDisk(PLAN *plan)
{
    WCHAR pattern[MAX_PATH], folder[MAX_PATH], root[8];
    WIN32_FIND_DATAW data;
    DWORD drives = GetLogicalDrives();
    BOOL found = FALSE;
    HANDLE find;
    WCHAR letter;
    HKEY key;
    UINT mode;

    if (!plan->Folder[0])
        return FALSE;
    mode = SetErrorMode(SEM_FAILCRITICALERRORS);            /* no questions about empty card readers */
    if (IsOurs(plan->Folder, plan->RepoId))
        found = TRUE;
    for (letter = L'A'; !found && letter <= L'Z'; letter++)
    {
        StringCchPrintfW(root, _countof(root), L"%c:\\", letter);
        if (!(drives & (1u << (letter - L'A'))) || (GetDriveTypeW(root) != DRIVE_FIXED && GetDriveTypeW(root) != DRIVE_REMOVABLE))
            continue;
        StringCchPrintfW(pattern, _countof(pattern), L"%s" DISK_FOLDER L"\\*", root);
        find = FindFirstFileW(pattern, &data);
        if (find == INVALID_HANDLE_VALUE)
            continue;
        do
        {
            StringCchPrintfW(folder, _countof(folder), L"%s" DISK_FOLDER L"\\%s", root, data.cFileName);
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && data.cFileName[0] != L'.' && IsOurs(folder, plan->RepoId))
            {
                found = TRUE;
                StringCchCopyW(plan->Folder, _countof(plan->Folder), folder);
                key = OpenKeys(FALSE);
                if (key)
                {
                    RegSetValueExW(key, L"Folder", 0, REG_SZ, (BYTE *)folder, (DWORD)(wcslen(folder) + 1) * sizeof(WCHAR));
                    RegCloseKey(key);
                }
            }
        }
        while (!found && FindNextFileW(find, &data));
        FindClose(find);
    }
    SetErrorMode(mode);
    return found;
}

HANDLE Plan_Lock(DWORD wait)
{
    SECURITY_ATTRIBUTES attributes = { sizeof(attributes) };
    HANDLE lock;
    DWORD result;

    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1,
                                                         &attributes.lpSecurityDescriptor, NULL);
    lock = CreateMutexW(attributes.lpSecurityDescriptor ? &attributes : NULL, FALSE, L"Global\\PawOSBackup");
    LocalFree(attributes.lpSecurityDescriptor);
    if (!lock)
        return NULL;
    result = WaitForSingleObject(lock, wait);
    if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED)
        return lock;
    CloseHandle(lock);
    return NULL;
}

void Plan_Unlock(HANDLE lock)
{
    if (!lock)
        return;
    ReleaseMutex(lock);
    CloseHandle(lock);
}

/***** the backup disk *****/

static PB_STATUS Remember(LPCWSTR folder, PB_REPO *repo, BOOL locked)
{
    DWORD value = locked;
    uint64_t zero = 0;
    HKEY key;

    if (!WriteKey(L"Key", pb_key(repo)) || !WriteKey(L"KeyNext", NULL) || !(key = OpenKeys(FALSE)))
        return PB_IO;
    RegSetValueExW(key, L"RepoId", 0, REG_BINARY, pb_repo_id(repo), 16);
    RegSetValueExW(key, L"Locked", 0, REG_DWORD, (BYTE *)&value, sizeof(value));
    SetNumber(key, L"LastCheck", zero);
    RegSetValueExW(key, L"Folder", 0, REG_SZ, (const BYTE *)folder, (DWORD)(wcslen(folder) + 1) * sizeof(WCHAR));
    RegFlushKey(key);
    RegCloseKey(key);
    Say(L"Backup disk: %s", folder);
    return PB_OK;
}

PB_STATUS Plan_CreateDisk(WCHAR drive, const char *code)
{
    WCHAR folder[MAX_PATH], computer[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD size = _countof(computer);
    char path[MAX_PATH * 3];
    PB_STATUS status;
    PB_REPO *repo;
    UINT i;

    StringCchPrintfW(folder, _countof(folder), L"%c:\\" DISK_FOLDER, drive);
    if (!CreateDirectoryW(folder, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
        return PB_IO;
    if (!GetComputerNameW(computer, &size))
        StringCchCopyW(computer, _countof(computer), L"PC");
    for (i = 1; i < 1000; i++)
    {
        StringCchPrintfW(folder, _countof(folder), i == 1 ? L"%c:\\" DISK_FOLDER L"\\%s" : L"%c:\\" DISK_FOLDER L"\\%s-%u", drive, computer, i);
        if (GetFileAttributesW(folder) == INVALID_FILE_ATTRIBUTES)
            break;
    }
    ToUtf8(folder, path, sizeof(path));
    status = pb_create(path, code, &repo);
    if (status)
        return status;
    status = Remember(folder, repo, code != NULL);
    pb_close(repo);
    return status;
}

PB_STATUS Plan_UseDisk(LPCWSTR folder, const char *code)
{
    char path[MAX_PATH * 3];
    PB_STATUS status;
    PB_REPO *repo;
    int locked = 0;

    ToUtf8(folder, path, sizeof(path));
    status = pb_is_locked(path, &locked);
    if (!status)
        status = pb_open(path, code, NULL, &repo);
    if (status)
        return status;
    status = Remember(folder, repo, locked);
    pb_close(repo);
    return status;
}

void Plan_ForgetDisk(void)
{
    HKEY key = OpenKeys(FALSE);
    if (key)
    {
        RegDeleteValueW(key, L"Folder");
        RegDeleteValueW(key, L"RepoId");
        RegCloseKey(key);
    }
    WriteKey(L"Key", NULL);
    WriteKey(L"KeyNext", NULL);
}

static PB_STATUS OpenDisk(PLAN *plan, PB_REPO **repo)
{
    char path[MAX_PATH * 3];
    PB_KEY key, next;
    BOOL haskey, hasnext;
    PB_STATUS status;

    *repo = NULL;
    if (!Plan_FindDisk(plan))
        return PB_NOT_FOUND;
    ToUtf8(plan->Folder, path, sizeof(path));
    haskey = ReadKey(L"Key", &key);
    hasnext = ReadKey(L"KeyNext", &next);
    status = pb_open(path, NULL, haskey ? &key : NULL, repo);
    if (status == PB_WRONG_KEY && hasnext)
    {
        /* new keys were begun */
        status = pb_open(path, NULL, &next, repo);
        if (!status && WriteKey(L"Key", &next))
            WriteKey(L"KeyNext", NULL);
    }
    pb_wipe(&key, sizeof(key));
    pb_wipe(&next, sizeof(next));
    return status;
}

PB_STATUS Plan_OpenDisk(PB_REPO **repo)
{
    PLAN plan;
    Plan_Read(&plan);
    return OpenDisk(&plan, repo);
}

/***** backing up *****/

static int Progress(void *context, uint64_t done, uint64_t total)
{
    JOB *job = context;
    job->Done = done;
    job->Total = total;
    return !job->Stop;
}

static uint64_t Now(void)
{
    FILETIME time;
    GetSystemTimeAsFileTime(&time);
    return (uint64_t)time.dwHighDateTime << 32 | time.dwLowDateTime;
}

static uint64_t TimeOfName(const char *name)
{
    SYSTEMTIME utc = { 0 };
    FILETIME file;
    unsigned y, mo, d, h, m, s;
    if (sscanf(name, "%4u%2u%2u-%2u%2u%2u", &y, &mo, &d, &h, &m, &s) != 6)
        return 0;
    utc.wYear = y; utc.wMonth = mo; utc.wDay = d; utc.wHour = h; utc.wMinute = m; utc.wSecond = s;
    return SystemTimeToFileTime(&utc, &file) ? (uint64_t)file.dwHighDateTime << 32 | file.dwLowDateTime : 0;
}

/* Two weeks of everything, then one a week for a quarter of a year, then one a month */
static PB_STATUS DropOldDays(PB_REPO *repo, UINT *dropped)
{
    char (*names)[40];
    uint32_t count, i;
    uint64_t now = Now(), last = 0;
    PB_STATUS status = pb_day_list(repo, &names, &count);

    *dropped = 0;
    if (status)
        return status;
    for (i = count; !status && i--; )
    {
        uint64_t time = TimeOfName(names[i]), age = now > time ? now - time : 0;
        uint64_t bucket = age > 104 * DAY ? 1000000 + time / (30 * DAY) : age > 14 * DAY ? 500000 + time / (7 * DAY) : 0;
        if (!time)
            continue;                                       /* not one of ours */
        if (bucket && bucket == last)
        {
            status = pb_day_delete(repo, names[i]);
            ++*dropped;
        }
        last = bucket;
    }
    free(names);
    return status;
}

static PB_STATUS DropOldestDay(PB_REPO *repo)
{
    char (*names)[40];
    uint32_t count;
    PB_STATUS status = pb_day_list(repo, &names, &count);

    if (status)
        return status;
    if (count < 2)
        status = PB_FULL;                                   /* the last good one is never given up */
    else
    {
        Say(L"The backup disk is full, %S makes room", names[0]);
        status = pb_day_delete(repo, names[0]);
    }
    free(names);
    return status;
}

/* Tracks cost only what has changed since, but that adds up */
static void DropOldTracks(void)
{
    WCHAR root[8];
    ULARGE_INTEGER room, size;
    TRACK *list;
    UINT count, i, left;
    uint64_t now = Now();

    StringCchPrintfW(root, _countof(root), L"%c:\\", Tracks_Drive());
    if (Tracks_List(&list, &count))
        return;
    left = count;
    for (i = 0; i < count && left > 2; i++)
    {
        BOOL tight = GetDiskFreeSpaceExW(root, NULL, &size, &room) && room.QuadPart < size.QuadPart / 10;
        BOOL old = list[i].Automatic && (now - list[i].Time > LOCAL_DAYS * DAY || left > 30);
        if (!tight && !old)
            continue;
        Say(L"Track %S is thrown out (%s)", list[i].Id, tight ? L"the drive is nearly full" : L"old");
        Tracks_Delete(list[i].Id);
        left--;
        if (tight)
            Sleep(1000);                                    /* the drive counts what is free a moment later */
    }
    free(list);
}

static PB_STATUS CopyToDisk(PB_REPO *repo, const char *id, LPCWSTR title, PB_DAY *day, JOB *job)
{
    WCHAR path[MAX_PATH], computer[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD size = _countof(computer);
    char (*names)[40];
    uint32_t count;
    PB_DAY previous;
    BOOL hasprevious = FALSE;
    uint64_t before = pb_written(repo);
    PB_STATUS status;

    memset(day, 0, sizeof(*day));
    memset(&previous, 0, sizeof(previous));
    StringCchCopyA(day->Name, sizeof(day->Name), id);
    day->Time = TimeOfName(id);
    ToUtf8(title, day->Title, sizeof(day->Title));
    if (GetComputerNameW(computer, &size))
        ToUtf8(computer, day->Computer, sizeof(day->Computer));

    if (!pb_day_list(repo, &names, &count))
    {
        if (count)
        {
            hasprevious = !pb_day_read(repo, names[count - 1], &previous);
            if (hasprevious)
                job->Total = previous.Files;
        }
        free(names);
    }
    Tracks_Path(id, path);
    job->Step = STEP_SAVE;
    job->Done = job->Bytes = 0;
    status = SaveTree(repo, path, day, hasprevious ? &previous : NULL, job);
    if (!status)
        status = pb_flush(repo);
    day->Added = pb_written(repo) - before;
    if (!status)
        status = pb_day_write(repo, day);
    pb_day_free(&previous);
    return status;
}

PB_STATUS Plan_BackUp(LPCWSTR title, BOOL automatic, JOB *job, BOOL *ondisk)
{
    WCHAR path[MAX_PATH];
    PB_REPO *repo = NULL;
    PB_STATUS status, disk;
    BOOL counted = FALSE;
    uint32_t bad = 0;
    char id[40];
    PLAN plan;
    PB_DAY day;
    UINT dropped;
    HKEY key;

    *ondisk = FALSE;
    memset(&day, 0, sizeof(day));
    job->Step = STEP_TRACK;
    job->Done = job->Total = 0;
    DropOldTracks();
    status = Tracks_Make(title, automatic, id);
    if (status)
        return status;

    Plan_Read(&plan);
    disk = OpenDisk(&plan, &repo);
    if (!disk && pb_rekey_pending(repo))
    {
        job->Step = STEP_KEYS;
        disk = pb_rekey_continue(repo, Progress, job);
    }
    if (!disk)
    {
        for (;;)
        {
            disk = CopyToDisk(repo, id, title, &day, job);
            if (disk != PB_FULL)
                break;
            pb_day_free(&day);
            disk = DropOldestDay(repo);
            job->Step = STEP_CLEAN;
            if (!disk)
                disk = pb_clean(repo, Progress, job);
            if (disk)
                break;
            job->Skipped = 0;
        }
        if (!disk)
        {
            *ondisk = counted = TRUE;
            Say(L"Day %S is on the backup disk: %lu files, %I64u MB, %I64u MB new, %lu not saved",
                id, day.Files, day.Bytes >> 20, day.Added >> 20, day.Skipped);
            job->Step = STEP_CLEAN;
            if (!DropOldDays(repo, &dropped) && dropped)
                pb_clean(repo, Progress, job);
            /* a part of the old things is read again every day, so a dying disk is noticed in time */
            job->Step = STEP_CHECK;
            if (plan.LastCheck + DAY / 2 < Now() && !pb_check(repo, plan.NextPart % CHECK_PARTS, CHECK_PARTS, &bad, Progress, job))
            {
                key = OpenKeys(FALSE);
                if (key)
                {
                    DWORD next = (plan.NextPart + 1) % CHECK_PARTS;
                    SetNumber(key, L"LastCheck", Now());
                    RegSetValueExW(key, L"NextPart", 0, REG_DWORD, (BYTE *)&next, sizeof(next));
                    RegSetValueExW(key, L"BadPacks", 0, REG_DWORD, (BYTE *)&bad, sizeof(bad));
                    RegCloseKey(key);
                }
                if (bad)
                    Say(L"%lu packs on the backup disk were damaged. What was in them is saved again next time.", bad);
            }
        }
        pb_close(repo);
    }
    if (disk && disk != PB_NOT_FOUND)
        Say(L"Copying to the backup disk: error %d", disk);

    if (!counted && disk != PB_CANCELED)
    {
        pb_day_free(&day);
        memset(&day, 0, sizeof(day));
        Tracks_Path(id, path);
        counted = !CountTree(path, &day, job);
    }
    if (counted)
        Tracks_Note(id, &day);
    pb_day_free(&day);
    job->Step = STEP_NONE;
    /* without a backup disk the track is all there is, and that is fine */
    return !plan.Folder[0] || disk == PB_NOT_FOUND ? PB_OK : disk;
}

static int ByTime(const void *a, const void *b)
{
    return strcmp(((const TRACK *)a)->Id, ((const TRACK *)b)->Id);
}

PB_STATUS Plan_List(TRACK **list, UINT *count)
{
    PB_STATUS status = Tracks_List(list, count);
    char (*names)[40];
    uint32_t days, i, j;
    PB_REPO *repo;
    TRACK *bigger;
    PB_DAY day;

    if (status || Plan_OpenDisk(&repo))
        return status;
    if (!pb_day_list(repo, &names, &days))
    {
        for (i = 0; i < days; i++)
        {
            for (j = 0; j < *count; j++)
                if (!strcmp((*list)[j].Id, names[i]))
                    break;
            if (j < *count)
            {
                (*list)[j].OnDisk = TRUE;
                continue;
            }
            if (pb_day_read(repo, names[i], &day))
                continue;
            bigger = realloc(*list, (*count + 1) * sizeof(TRACK));
            if (bigger)
            {
                TRACK *track = &bigger[*count];
                *list = bigger;
                memset(track, 0, sizeof(*track));
                StringCchCopyA(track->Id, sizeof(track->Id), names[i]);
                track->Time = day.Time;
                MultiByteToWideChar(CP_UTF8, 0, day.Title, -1, track->Title, _countof(track->Title));
                track->OnDisk = TRUE;
                track->Files = day.Files;
                track->Photos = day.Photos;
                track->Documents = day.Documents;
                track->Programs = day.Programs;
                track->Bytes = day.Bytes;
                ++*count;
            }
            pb_day_free(&day);
        }
        free(names);
    }
    pb_close(repo);
    if (*count)
        qsort(*list, *count, sizeof(TRACK), ByTime);
    return PB_OK;
}

/***** going back *****/

static void CopyValues(HKEY from, HKEY to)
{
    DWORD i, namesize, size, type, longest = 0;
    WCHAR name[512];
    BYTE *data;

    RegQueryInfoKeyW(from, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &longest, NULL, NULL);
    data = malloc(longest + 16);
    if (!data)
        return;
    for (i = 0; ; i++)
    {
        namesize = _countof(name);
        size = longest + 16;
        if (RegEnumValueW(from, i, name, &namesize, NULL, &type, data, &size))
            break;
        RegSetValueExW(to, name, 0, type, data, size);
    }
    pb_wipe(data, longest + 16);
    free(data);
}

/* Old values that aren't there now would be wrong */
static void EmptyKey(HKEY key)
{
    WCHAR name[512];
    DWORD size;
    for (;;)
    {
        size = _countof(name);
        if (RegEnumValueW(key, 0, name, &size, NULL, NULL, NULL, NULL) || RegDeleteValueW(key, name))
            break;
    }
}

static LONG CarryOver(LPCWSTR from, HKEY hive, LPCWSTR to, BOOL secret)
{
    SECURITY_ATTRIBUTES attributes = { sizeof(attributes) };
    HKEY source, target;
    LONG error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, from, 0, KEY_READ, &source);

    if (error)
        return error == ERROR_FILE_NOT_FOUND ? 0 : error;
    if (secret)
        ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;CI;KA;;;SY)(A;CI;KA;;;BA)", SDDL_REVISION_1,
                                                             &attributes.lpSecurityDescriptor, NULL);
    error = RegCreateKeyExW(hive, to, 0, NULL, 0, KEY_READ | KEY_WRITE, attributes.lpSecurityDescriptor ? &attributes : NULL, &target, NULL);
    LocalFree(attributes.lpSecurityDescriptor);
    if (!error)
    {
        EmptyKey(target);
        CopyValues(source, target);
        RegCloseKey(target);
    }
    RegCloseKey(source);
    return error;
}

static LONG OpenHive(LPCWSTR live, LPCWSTR name, HKEY *hive)
{
    WCHAR windows[MAX_PATH], path[MAX_PATH];
    LONG error;

    GetWindowsDirectoryW(windows, _countof(windows));
    StringCchPrintfW(path, _countof(path), L"%s%s\\system32\\config\\%s", live, windows + 2, name);
    error = RegLoadKeyW(HKEY_LOCAL_MACHINE, L"PawOSBackupHive", path);
    if (!error)
    {
        error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"PawOSBackupHive", 0, KEY_ALL_ACCESS, hive);
        if (error)
            RegUnLoadKeyW(HKEY_LOCAL_MACHINE, L"PawOSBackupHive");
    }
    if (error)
        Say(L"%s could not be opened: error %ld", path, error);
    return error;
}

static void CloseHive(HKEY hive)
{
    LONG error;
    UINT i;
    RegFlushKey(hive);
    RegCloseKey(hive);
    /* Another program may be looking at it just now */
    for (i = 0; (error = RegUnLoadKeyW(HKEY_LOCAL_MACHINE, L"PawOSBackupHive")) && i < 20; i++)
        Sleep(100);
    if (error)
        Say(L"The other registry could not be closed: error %ld", error);
}

/* CopyFile doesn't ask as a backup program and may be refused */
static BOOL CopyOver(LPCWSTR from, LPCWSTR to)
{
    HANDLE in, out;
    DWORD size, done = 0, attributes = GetFileAttributesW(from), error;
    BYTE *data = NULL;
    BOOL good = FALSE;

    SetFileAttributesW(to, FILE_ATTRIBUTE_NORMAL);
    in = CreateFileW(from, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    out = CreateFileW(to, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (in != INVALID_HANDLE_VALUE && out != INVALID_HANDLE_VALUE)
    {
        size = GetFileSize(in, NULL);
        data = size < (16u << 20) ? malloc(size + 1) : NULL;
        good = data && ReadFile(in, data, size, &done, NULL) && done == size && WriteFile(out, data, size, &done, NULL) &&
               done == size && FlushFileBuffers(out);
    }
    error = GetLastError();
    free(data);
    if (in != INVALID_HANDLE_VALUE)
        CloseHandle(in);
    if (out != INVALID_HANDLE_VALUE)
        CloseHandle(out);
    SetFileAttributesW(to, attributes);
    SetLastError(error);
    return good;
}

/* An earlier day, or another PC's: what belongs to this PC as it is today has to come along */
static PB_STATUS FixUp(LPCWSTR live, BOOL newkeys)
{
    static const LPCWSTR Loader[] = { L"freeldr.ini", L"freeldr.sys" };
    WCHAR from[MAX_PATH], to[MAX_PATH], name[80];
    DWORD current = 1, size = sizeof(current), one = 1;
    HKEY hive, key;
    LONG error;
    UINT i;

    /* how to start. It is about the drives, not about the day. */
    for (i = 0; i < _countof(Loader); i++)
    {
        StringCchPrintfW(from, _countof(from), L"%c:\\%s", Tracks_Drive(), Loader[i]);
        StringCchPrintfW(to, _countof(to), L"%s\\%s", live, Loader[i]);
        if (GetFileAttributesW(from) == INVALID_FILE_ATTRIBUTES)
            continue;
        if (!CopyOver(from, to))
        {
            Say(L"%s could not be copied: error %lu", from, GetLastError());
            return PB_IO;
        }
    }

    error = OpenHive(live, L"system", &hive);
    if (error)
        return PB_IO;
    error = CarryOver(L"SYSTEM\\MountedDevices", hive, L"MountedDevices", FALSE);       /* which drive is which letter */
    if (!error && newkeys)
    {
        if (!RegOpenKeyExW(hive, L"Select", 0, KEY_READ, &key))
        {
            RegQueryValueExW(key, L"Default", NULL, NULL, (BYTE *)&current, &size);
            RegCloseKey(key);
        }
        /* other parts of PawOS with keys of their own make new ones when they see it, and take it away */
        StringCchPrintfW(name, _countof(name), L"ControlSet%03lu\\Control\\PawOS", current);
        error = RegCreateKeyExW(hive, name, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL);
        if (!error)
        {
            error = RegSetValueExW(key, L"RenewKeys", 0, REG_DWORD, (BYTE *)&one, sizeof(one));
            RegCloseKey(key);
        }
    }
    CloseHive(hive);
    if (!error)
    {
        error = OpenHive(live, L"software", &hive);
        if (!error)
        {
            error = CarryOver(PLAN_KEY, hive, L"Rune Paw\\PawOS\\Backup", FALSE);
            if (!error)
                error = CarryOver(KEYS, hive, L"Rune Paw\\PawOS\\Backup\\Keys", TRUE);
            CloseHive(hive);
        }
    }
    if (error)
        Say(L"The registry of the other day could not be prepared: error %ld", error);
    return error ? PB_IO : PB_OK;
}

static PB_STATUS NewKeys(const char *code, JOB *job)
{
    PB_KEY fresh;
    PB_REPO *repo;
    PLAN plan;
    PB_STATUS status;

    Plan_Read(&plan);
    if (!plan.Folder[0])
        return PB_OK;                                       /* no backup disk, nothing there to lock anew */
    status = OpenDisk(&plan, &repo);
    if (status)
        return status;
    job->Step = STEP_KEYS;
    if (!os_random(fresh.b, sizeof(fresh.b)) || !WriteKey(L"KeyNext", &fresh))
        status = PB_IO;
    if (!status)
        status = pb_rekey(repo, code, &fresh, Progress, job);
    if (!memcmp(pb_key(repo), &fresh, sizeof(fresh)))
    {
        /* From here on only the new one opens it, even if not everything has it yet */
        DWORD value = 1;
        HKEY key = OpenKeys(FALSE);
        if (WriteKey(L"Key", &fresh))
            WriteKey(L"KeyNext", NULL);
        if (key)
        {
            RegSetValueExW(key, L"Locked", 0, REG_DWORD, (BYTE *)&value, sizeof(value));
            RegCloseKey(key);
        }
    }
    pb_wipe(&fresh, sizeof(fresh));
    pb_close(repo);
    Say(L"New keys: %d", status);
    return status;
}

PB_STATUS Plan_GoBack(const char *id, const char *newcode, JOB *job)
{
    WCHAR path[MAX_PATH], live[MAX_PATH];
    char safety[40];
    PB_REPO *repo;
    PB_STATUS status;
    PB_DAY day;

    if (!Tracks_CanSwitch())
        return PB_NEWER;
    if (Tracks_SwitchPending())
        return PB_BUSY;
    job->Step = STEP_TRACK;
    status = Tracks_Make(L"Before going back", TRUE, safety);
    if (status)
        return status;

    job->Step = STEP_RESTORE;
    Tracks_Path(id, path);
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
    {
        Say(L"Going back to %S, from this drive", id);
        status = Tracks_NewLive(id, live);
        if (status)
            return status;
    }
    else
    {
        Say(L"Going back to %S, from the backup disk", id);
        status = Plan_OpenDisk(&repo);
        if (status)
            return status;
        status = pb_day_read(repo, id, &day);
        if (!status)
        {
            status = Tracks_NewLive(NULL, live);
            if (!status)
            {
                status = PutBackTree(repo, &day, live, job);
                Say(L"Put back: %d, %I64u files and folders, %lu with trouble", status, job->Done, job->Skipped);
                /* a PC with holes in it is worse than the one from before */
                if (!status && job->Skipped)
                    status = PB_DAMAGED;
                if (status)
                    DeleteTree(live);
            }
            pb_day_free(&day);
        }
        pb_close(repo);
        if (status)
            return status;
    }

    if (newcode)
        status = NewKeys(newcode, job);
    job->Step = STEP_SWITCH;
    if (!status)
        status = FixUp(live, newcode != NULL);
    if (!status)
        status = Tracks_Switch(live);
    if (status)
        DeleteTree(live);
    job->Step = STEP_NONE;
    return status;
}

PB_STATUS Plan_Restart(void)
{
    return ExitWindowsEx(EWX_REBOOT, 0) ? PB_OK : PB_IO;
}

/***** the service *****/

static SERVICE_STATUS_HANDLE s_Service;
static SERVICE_STATUS s_Status;
static HANDLE s_Quit;
static JOB s_Job;

static void Report(DWORD state)
{
    s_Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    s_Status.dwCurrentState = state;
    s_Status.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    s_Status.dwWaitHint = 10000;
    SetServiceStatus(s_Service, &s_Status);
}

static void WINAPI Control(DWORD control)
{
    if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN)
    {
        Report(SERVICE_STOP_PENDING);
        s_Job.Stop = 1;                                     /* an unfinished copy goes on where it was next time */
        SetEvent(s_Quit);
    }
    else
        Report(s_Status.dwCurrentState);
}

/* The last time it was 3 in the night, UTC */
static uint64_t LastThree(void)
{
    SYSTEMTIME local;
    FILETIME file, utc;
    uint64_t three, now;

    GetLocalTime(&local);
    SystemTimeToFileTime(&local, &file);
    now = (uint64_t)file.dwHighDateTime << 32 | file.dwLowDateTime;
    three = now / DAY * DAY + DAY / 8;
    if (three > now)
        three -= DAY;
    file.dwHighDateTime = (DWORD)(three >> 32);
    file.dwLowDateTime = (DWORD)three;
    LocalFileTimeToFileTime(&file, &utc);
    return (uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime;
}

static void WINAPI Main(DWORD argc, LPWSTR *argv)
{
    HANDLE lock;
    PLAN plan;
    HKEY key;
    BOOL ondisk, tidy = TRUE;

    s_Service = RegisterServiceCtrlHandlerW(L"PawBackup", Control);
    if (!s_Service)
        return;
    s_Quit = CreateEventW(NULL, TRUE, FALSE, NULL);
    Report(SERVICE_RUNNING);
    SetPriorityClass(GetCurrentProcess(), IDLE_PRIORITY_CLASS);
    if (Tracks_Init())
    {
        /* Let the PC start in peace. If it got this far for five minutes, the switch was a good one. */
        DWORD wait = 5 * 60 * 1000;
        while (WaitForSingleObject(s_Quit, wait) == WAIT_TIMEOUT)
        {
            wait = 60 * 1000;
            if (tidy && (lock = Plan_Lock(0)))
            {
                Tracks_Tidy();
                Plan_Unlock(lock);
                tidy = FALSE;
            }
            Plan_Read(&plan);
            if (!plan.Daily || plan.LastDaily >= LastThree() || Tracks_SwitchPending())
                continue;
            lock = Plan_Lock(0);
            if (!lock)
                continue;
            key = OpenKeys(FALSE);
            SetNumber(key, L"LastDaily", Now());            /* first: trouble is tried again tomorrow, not every minute */
            if (key)
                RegCloseKey(key);
            memset(&s_Job, 0, sizeof(s_Job));
            Plan_BackUp(plan.LastDaily ? L"Every day" : L"The first day", TRUE, &s_Job, &ondisk);
            Plan_Unlock(lock);
        }
    }
    else
        Say(L"This drive can't keep tracks, nothing to do");
    Report(SERVICE_STOPPED);
}

int Plan_Service(void)
{
    static WCHAR Name[] = L"PawBackup";
    SERVICE_TABLE_ENTRYW table[] = { { Name, Main }, { NULL, NULL } };
    return StartServiceCtrlDispatcherW(table) ? 0 : 1;
}

LPCWSTR Plan_Text(PB_STATUS status)
{
    switch (status)
    {
        case PB_OK:        return L"Done.";
        case PB_IO:        return L"The drive reported an error. Is it still plugged in?";
        case PB_FULL:      return L"The drive is full.";
        case PB_DAMAGED:   return L"Some of the backup is damaged, so nothing was changed. Try an earlier day.";
        case PB_WRONG_KEY: return L"That isn't the code for this backup.";
        case PB_NOMEM:     return L"The PC ran out of memory.";
        case PB_CANCELED:  return L"Stopped. Nothing was changed.";
        case PB_NOT_FOUND: return L"Not found.";
        case PB_BUSY:      return L"Another backup job is still busy, or a restart is waiting.";
        case PB_END:       break;
        case PB_NEWER:     return L"The part that starts PawOS is too old for this, or this backup is from a newer PawOS.";
    }
    return L"";
}
