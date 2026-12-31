/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads the names on every drive and keeps up with what changes
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Only names are read, never what is in a file. They stay in memory: nothing is written down and nothing is sent.
 * It runs as the person who is logged on, so it can't see more than they can.
 */

#include "precomp.h"
#include "drives.h"

#define READ_AGAIN_MS   (5 * 60 * 1000)     /* for drives that don't tell when something changes */
#define OVERFLOW_MS     (60 * 1000)         /* at most one new reading a minute when there is too much to follow */

WCHAR g_Fold[65536];

struct CDrive
{
    WCHAR Letter;
    CRITICAL_SECTION Lock;
    CRITICAL_SECTION Applying;  /* held while changes go in, so a list isn't deleted under them. Taken before Lock */
    CNames *Names;          /* what is searched */
    CNames *Reading;        /* the new list during a reading, or NULL. Changes go into both */
    BOOL Used, Watched, Again;
    DWORD ReadAt;
    HANDLE Wake;
};

static CDrive s_Drives[26];
static HWND s_hwndNotify;
static UINT s_Message;

/* The folders PawOS and its programs live in. Their files come after your own */
static WCHAR s_System[3][MAX_PATH];

static BOOL IsSystemPath(LPCWSTR path)
{
    for (INT i = 0; i < 3; i++)
    {
        if (s_System[i][0] && !lstrcmpiW(path, s_System[i]))
            return TRUE;
    }
    return FALSE;
}

static BOOL IsSkipped(LPCWSTR name)
{
    return !lstrcmpiW(name, L"$Recycle.Bin") || !lstrcmpiW(name, L"RECYCLER") || !lstrcmpiW(name, L"RECYCLED") ||
           !lstrcmpiW(name, L"System Volume Information") || !lstrcmpiW(name, L"$Tracks") || !lstrcmpiW(name, L"$Root"); /* earlier days */
}

static WORD FlagsOf(DWORD attributes, LPCWSTR path, WORD parent)
{
    WORD flags = parent & (NAME_SYSTEM | NAME_HIDDEN);
    if (attributes & FILE_ATTRIBUTE_DIRECTORY)
    {
        flags |= NAME_FOLDER;
        if (IsSystemPath(path))
            flags |= NAME_SYSTEM;
    }
    if (attributes & FILE_ATTRIBUTE_HIDDEN)
        flags |= NAME_HIDDEN;
    return flags;
}

/* Reads a folder and everything below it. The lock is only held while names go in, not while the drive works */
static void ReadBelow(CDrive *drive, CNames *names, DWORD top)
{
    enum { BATCH = 64 };
    WIN32_FIND_DATAW *fd = new WIN32_FIND_DATAW[BATCH];
    DWORD *todo = NULL, cTodo = 0, cMax = 0;
    WCHAR path[MAX_PATH * 2];
    DWORD folder = top;

    for (;;)
    {
        EnterCriticalSection(&drive->Lock);
        INT length = names->IsAlive(folder) ? names->Path(folder, path, _countof(path) - 3) : 0;
        WORD flags = names->Entry(folder).Flags;
        LeaveCriticalSection(&drive->Lock);

        if (length)
        {
            lstrcpyW(path + length, L"\\*");
            HANDLE hFind = FindFirstFileW(path, &fd[0]);
            BOOL more = hFind != INVALID_HANDLE_VALUE;
            while (more)
            {
                INT count = 1;
                while (count < BATCH && (more = FindNextFileW(hFind, &fd[count])))
                    count++;

                EnterCriticalSection(&drive->Lock);
                for (INT i = 0; i < count; i++)
                {
                    LPCWSTR name = fd[i].cFileName;
                    BOOL isFolder = fd[i].dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
                    if ((name[0] == L'.' && (!name[1] || (name[1] == L'.' && !name[2]))) || (isFolder && IsSkipped(name)))
                        continue;
                    INT cName = lstrlenW(name);
                    path[length + 1] = 0;
                    if (isFolder && length + 1 + cName < (INT)_countof(path))
                        lstrcpyW(path + length + 1, name);
                    DWORD entry = names->Add(folder, name, cName, FlagsOf(fd[i].dwFileAttributes, path, flags));
                    /* a link to another folder isn't followed: it could lead in circles */
                    if (entry == NO_ENTRY || !isFolder || (fd[i].dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                        continue;
                    if (cTodo == cMax)
                    {
                        DWORD c = cMax ? cMax * 2 : 1024;
                        DWORD *p = (DWORD *)realloc(todo, c * sizeof(DWORD));
                        if (!p)
                            continue;
                        todo = p;
                        cMax = c;
                    }
                    todo[cTodo++] = entry;
                }
                LeaveCriticalSection(&drive->Lock);

                if (more)
                    more = FindNextFileW(hFind, &fd[0]);
            }
            if (hFind != INVALID_HANDLE_VALUE)
                FindClose(hFind);
        }
        if (!cTodo)
            break;
        folder = todo[--cTodo];
    }
    free(todo);
    delete[] fd;
}

static DWORD WINAPI ReadThread(LPVOID param)
{
    CDrive *drive = (CDrive *)param;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;)
    {
        WCHAR root[] = { drive->Letter, L':', 0 };
        CNames *names = new CNames;
        DWORD top = names->Add(NO_ENTRY, root, 2, NAME_FOLDER);

        EnterCriticalSection(&drive->Lock);
        drive->Again = FALSE;
        drive->Reading = names;
        if (!drive->Names)
            drive->Names = names;       /* the first time, search in what there is so far */
        LeaveCriticalSection(&drive->Lock);

        if (top != NO_ENTRY)
            ReadBelow(drive, names, top);

        EnterCriticalSection(&drive->Applying);
        EnterCriticalSection(&drive->Lock);
        CNames *old = drive->Names != names ? drive->Names : NULL;
        drive->Names = names;
        drive->Reading = NULL;
        drive->ReadAt = GetTickCount();
        LeaveCriticalSection(&drive->Lock);
        LeaveCriticalSection(&drive->Applying);
        delete old;
        PostMessageW(s_hwndNotify, s_Message, 0, 0);

        do
            WaitForSingleObject(drive->Wake, INFINITE);
        while (!drive->Again);
    }
    return 0;
}

static void ReadAgain(CDrive *drive)
{
    drive->Again = TRUE;
    SetEvent(drive->Wake);
}

/***** what changed *****/

/* Finds the entry for a path below the drive's root. *parent is the folder it is in, or NO_ENTRY if that isn't known */
static DWORD Lookup(CNames *names, LPCWSTR path, INT length, DWORD *parent, INT *name)
{
    DWORD entry = names->Count() ? 0 : NO_ENTRY;
    *parent = NO_ENTRY;
    INT start = 0;
    while (entry != NO_ENTRY)
    {
        INT end = start;
        while (end < length && path[end] != L'\\')
            end++;
        *name = start;
        *parent = entry;
        entry = names->Find(entry, path + start, end - start);
        if (end == length)
            return entry;
        start = end + 1;
    }
    *parent = NO_ENTRY;
    return NO_ENTRY;
}

static BOOL IsBelowSkipped(LPCWSTR path, INT length)
{
    WCHAR first[64];
    INT i = 0;
    while (i < length && path[i] != L'\\' && i < (INT)_countof(first) - 1)
    {
        first[i] = path[i];
        i++;
    }
    first[i] = 0;
    return IsSkipped(first);
}

static void Added(CDrive *drive, CNames *names, LPCWSTR path, INT length)
{
    WCHAR full[MAX_PATH * 2];
    if (length + 4 > (INT)_countof(full))
        return;
    full[0] = drive->Letter;
    full[1] = L':';
    full[2] = L'\\';
    CopyMemory(full + 3, path, length * sizeof(WCHAR));
    full[3 + length] = 0;
    DWORD attributes = GetFileAttributesW(full);
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return;     /* gone again */

    DWORD parent, entry = NO_ENTRY;
    INT name;
    EnterCriticalSection(&drive->Lock);
    Lookup(names, path, length, &parent, &name);
    if (parent != NO_ENTRY)
        entry = names->Add(parent, path + name, length - name, FlagsOf(attributes, full, names->Entry(parent).Flags));
    LeaveCriticalSection(&drive->Lock);

    /* a folder moved here from somewhere else brings everything in it */
    if (entry != NO_ENTRY && (attributes & FILE_ATTRIBUTE_DIRECTORY) && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        ReadBelow(drive, names, entry);
}

static void Changed(CDrive *drive, CNames *names, const BYTE *buffer)
{
    LPCWSTR oldName = NULL;
    INT cOld = 0;
    for (;;)
    {
        const FILE_NOTIFY_INFORMATION *info = (const FILE_NOTIFY_INFORMATION *)buffer;
        INT length = info->FileNameLength / sizeof(WCHAR), name;
        DWORD parent, entry;
        if (length && !IsBelowSkipped(info->FileName, length))
        {
            switch (info->Action)
            {
                case FILE_ACTION_ADDED:
                    Added(drive, names, info->FileName, length);
                    break;

                case FILE_ACTION_REMOVED:
                    EnterCriticalSection(&drive->Lock);
                    entry = Lookup(names, info->FileName, length, &parent, &name);
                    if (entry != NO_ENTRY)
                        names->Remove(entry);
                    LeaveCriticalSection(&drive->Lock);
                    break;

                case FILE_ACTION_RENAMED_OLD_NAME:
                    oldName = info->FileName;
                    cOld = length;
                    break;

                case FILE_ACTION_RENAMED_NEW_NAME:
                {
                    BOOL done = FALSE;
                    EnterCriticalSection(&drive->Lock);
                    entry = oldName ? Lookup(names, oldName, cOld, &parent, &name) : NO_ENTRY;
                    if (entry != NO_ENTRY)
                    {
                        Lookup(names, info->FileName, length, &parent, &name);
                        done = parent != NO_ENTRY && names->Rename(entry, parent, info->FileName + name, length - name);
                    }
                    LeaveCriticalSection(&drive->Lock);
                    if (!done)
                        Added(drive, names, info->FileName, length);
                    oldName = NULL;
                    break;
                }
            }
        }
        if (!info->NextEntryOffset)
            break;
        buffer += info->NextEntryOffset;
    }
}

static DWORD WINAPI WatchThread(LPVOID param)
{
    CDrive *drive = (CDrive *)param;
    const DWORD size = 64 * 1024;
    BYTE *buffer = new BYTE[size];
    WCHAR root[] = { drive->Letter, L':', L'\\', 0 };
    HANDLE hDir = CreateFileW(root, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    while (hDir != INVALID_HANDLE_VALUE)
    {
        DWORD got = 0;
        drive->Watched = TRUE;
        if (!ReadDirectoryChangesW(hDir, buffer, size, TRUE, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME,
                                   &got, NULL, NULL))
        {
            if (GetLastError() != ERROR_NOTIFY_ENUM_DIR)
                break;
            got = 0;
        }
        if (!got)
        {
            /* more happened than fits: read the drive again */
            DWORD age = GetTickCount() - drive->ReadAt;
            if (!drive->Reading && age < OVERFLOW_MS)
                Sleep(OVERFLOW_MS - age);
            ReadAgain(drive);
            continue;
        }
        EnterCriticalSection(&drive->Applying);
        EnterCriticalSection(&drive->Lock);
        CNames *names = drive->Names, *reading = drive->Reading;
        LeaveCriticalSection(&drive->Lock);
        if (names)
            Changed(drive, names, buffer);
        if (reading && reading != names)
            Changed(drive, reading, buffer);
        LeaveCriticalSection(&drive->Applying);
        PostMessageW(s_hwndNotify, s_Message, 0, 0);
    }
    drive->Watched = FALSE;
    if (hDir != INVALID_HANDLE_VALUE)
        CloseHandle(hDir);
    delete[] buffer;
    return 0;
}

/***** for the search box *****/

void Drives_Init(HWND hwndNotify, UINT message)
{
    s_hwndNotify = hwndNotify;
    s_Message = message;
    for (INT i = 0; i < 65536; i++)
        g_Fold[i] = (WCHAR)i;
    /* not the letter 0, and in pieces, because that is what CharLowerBuff is made for */
    for (INT i = 1; i < 65536; i += 255)
        CharLowerBuffW(g_Fold + i, min(255, 65536 - i));

    GetWindowsDirectoryW(s_System[0], MAX_PATH);
    SHGetSpecialFolderPathW(NULL, s_System[1], CSIDL_PROGRAM_FILES, FALSE);
    SHGetSpecialFolderPathW(NULL, s_System[2], CSIDL_PROGRAM_FILESX86, FALSE);
    Drives_Refresh();
}

static BOOL IsSearched(DWORD letters, INT i)
{
    WCHAR root[] = { (WCHAR)(L'A' + i), L':', L'\\', 0 };
    if (!(letters & (1 << i)))
        return FALSE;
    UINT type = GetDriveTypeW(root);
    /* not USB sticks: watching one would keep it from being taken out safely */
    return type == DRIVE_FIXED || type == DRIVE_RAMDISK || (s_System[0][0] & ~0x20) == root[0];
}

void Drives_Refresh()
{
    DWORD letters = GetLogicalDrives();
    for (INT i = 0; i < 26; i++)
    {
        CDrive *drive = &s_Drives[i];
        if (!IsSearched(letters, i))
            continue;
        if (!drive->Used)
        {
            DWORD id;
            drive->Letter = (WCHAR)(L'A' + i);
            InitializeCriticalSection(&drive->Lock);
            InitializeCriticalSection(&drive->Applying);
            drive->Wake = CreateEventW(NULL, FALSE, FALSE, NULL);
            drive->ReadAt = GetTickCount();
            drive->Used = TRUE;
            CloseHandle(CreateThread(NULL, 0, WatchThread, drive, 0, &id));
            CloseHandle(CreateThread(NULL, 0, ReadThread, drive, 0, &id));
        }
        else if (!drive->Watched && !drive->Reading && GetTickCount() - drive->ReadAt > READ_AGAIN_MS)
        {
            ReadAgain(drive);
        }
    }
}

DWORD Drives_Count(BOOL *reading)
{
    DWORD count = 0;
    *reading = FALSE;
    for (INT i = 0; i < 26; i++)
    {
        CDrive *drive = &s_Drives[i];
        if (!drive->Used)
            continue;
        EnterCriticalSection(&drive->Lock);
        if (drive->Names)
            count += drive->Names->Alive();
        if (!drive->Names || drive->Reading == drive->Names)
            *reading = TRUE;
        LeaveCriticalSection(&drive->Lock);
    }
    return count;
}

INT Drives_Search(LPCWSTR text, CFound *found, INT max, DWORD *total)
{
    CQuery query(text);
    DWORD letters = GetLogicalDrives();
    INT count = 0;
    *total = 0;
    for (INT i = 0; i < 26 && query.Count; i++)
    {
        CDrive *drive = &s_Drives[i];
        if (!drive->Used || !(letters & (1 << i)))
            continue;
        CHits<MAX_FOUND> hits;
        EnterCriticalSection(&drive->Lock);
        if (drive->Names)
            drive->Names->Search(query, hits);
        *total += hits.Total;
        for (INT j = 0; j < hits.Count; j++)
        {
            INT score = hits.Hit[j].Score, k;
            if (count == max && score <= found[max - 1].Score)
                break;
            CFound one;
            if (!drive->Names->Path(hits.Hit[j].Entry, one.Path, _countof(one.Path)))
                continue;
            one.Score = score;
            one.Flags = drive->Names->Entry(hits.Hit[j].Entry).Flags;
            for (k = count < max ? count++ : max - 1; k > 0 && found[k - 1].Score < score; k--)
                found[k] = found[k - 1];
            found[k] = one;
        }
        LeaveCriticalSection(&drive->Lock);
    }
    return count;
}
