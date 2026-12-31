/*
 * PROJECT:     PawOS Updates
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Puts an update in, or takes it off, while the PC shuts down
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Winlogon starts this when everybody is logged off and all programs are closed, so nothing gets lost that was saved in the
 * last minute. The PawOS that is running stays as it is, file by file. What changes is a second, complete tree of files
 * (a Btrfs snapshot, that takes a moment and almost no room). At the end one note on the drive asks the loader to try that
 * one, once: sdk/include/reactos/pawtry.h. Whatever goes wrong before the note, or the power: nothing has happened.
 */

#include "pawupdate.h"
#include <stdio.h>
#include <stdlib.h>
#include <reactos/buildno.h>
#include "../../../drivers/filesystems/btrfs/btrfsioctl.h"

#define HIVE_SYSTEM     L"PawUpdateSystem"
#define HIVE_SOFTWARE   L"PawUpdateSoftware"

/* What SYSTEM may do, but only after it says that it wants to. By number: asking for the numbers by name needs lsass, and that
 * one doesn't answer any more while the PC shuts down. */
void WantPrivileges(void)
{
    static const ULONG Numbers[] = { 17 /* backup */, 18 /* restore */, 28 /* manage volume */ };
    NTSTATUS status;
    BOOLEAN old;
    UINT i;

    for (i = 0; i < _countof(Numbers); i++)
    {
        status = RtlAdjustPrivilege(Numbers[i], TRUE, FALSE, &old);
        if (!NT_SUCCESS(status))
            Log(L"Privilege %lu isn't there: %08lx", Numbers[i], status);
    }
}

/***** the two trees *****/

static NTSTATUS Fsctl(LPCWSTR path, ULONG code, void *in, ULONG insize, void *out, ULONG outsize)
{
    IO_STATUS_BLOCK iosb;
    NTSTATUS status;
    HANDLE folder = CreateFileW(path, FILE_READ_ATTRIBUTES | FILE_TRAVERSE | SYNCHRONIZE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (folder == INVALID_HANDLE_VALUE)
        return STATUS_OBJECT_NAME_NOT_FOUND;
    status = NtFsControlFile(folder, NULL, NULL, NULL, &iosb, code, in, insize, out, outsize);
    CloseHandle(folder);
    return status;
}

BOOL Trees_Get(TREES *trees)
{
    WCHAR root[8];
    btrfs_default_subvol tree;
    btrfs_try note;
    NTSTATUS status;

    memset(trees, 0, sizeof(*trees));
    StringCchPrintfW(root, _countof(root), L"%c:\\", Tracks_Drive());
    status = Fsctl(root, FSCTL_BTRFS_GET_DEFAULT_SUBVOL, NULL, 0, &tree, sizeof(tree));
    if (NT_SUCCESS(status))
        status = Fsctl(root, FSCTL_BTRFS_GET_TRY, NULL, 0, &note, sizeof(note));
    if (!NT_SUCCESS(status))
        return FALSE;
    trees->Subvolume = tree.subvol;
    trees->Default = tree.default_subvol;
    trees->Try = note.subvol;
    trees->Tries = note.tries;
    return TRUE;
}

BOOL Trees_SetTry(LPCWSTR tree, ULONG tries)
{
    uint32_t count = tries;
    NTSTATUS status = Fsctl(tree, FSCTL_BTRFS_SET_TRY, &count, sizeof(count), NULL, 0);
    if (!NT_SUCCESS(status))
        Log(L"The note for the loader (%s, %lu) failed: %08lx", tree, tries, status);
    return NT_SUCCESS(status);
}

/* The loader isn't part of an update, and one from before all this wouldn't look at the note */
BOOL Trees_CanTry(void)
{
    WCHAR options[2048];
    DWORD size = sizeof(options) - sizeof(WCHAR);
    BOOL found = FALSE;
    TREES trees;
    HKEY key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control", 0, KEY_QUERY_VALUE, &key))
        return FALSE;
    if (!RegQueryValueExW(key, L"SystemStartOptions", NULL, NULL, (BYTE *)options, &size))
    {
        options[size / sizeof(WCHAR)] = 0;
        found = wcsstr(options, L"PAWTRY") != NULL;
    }
    RegCloseKey(key);
    return found && Trees_Get(&trees);
}

/***** the registry of the second tree *****/

typedef struct { HKEY Hive; WCHAR ControlSet[24]; } HIVES[2];      /* 0 = SYSTEM, 1 = SOFTWARE */

/* FALSE: something didn't get to the disk, so the tree can't be used */
static BOOL CloseHives(HIVES hives)
{
    static const LPCWSTR Names[2] = { HIVE_SYSTEM, HIVE_SOFTWARE };
    BOOL good = TRUE;
    LONG error;
    UINT i;
    for (i = 0; i < 2; i++)
    {
        if (!hives[i].Hive)
            continue;
        error = RegFlushKey(hives[i].Hive);
        if (error)
        {
            Log(L"%s can't be saved: error %ld", Names[i], error);
            good = FALSE;
        }
        RegCloseKey(hives[i].Hive);
        hives[i].Hive = NULL;
        error = RegUnLoadKeyW(HKEY_LOCAL_MACHINE, Names[i]);
        if (error)
            Log(L"%s can't be closed: error %ld", Names[i], error);
    }
    return good;
}

static BOOL OpenHives(LPCWSTR live, HIVES hives)
{
    static const LPCWSTR Names[2] = { HIVE_SYSTEM, HIVE_SOFTWARE };
    static const char *const Files[2] = { "W\\system32\\config\\system", "W\\system32\\config\\software" };
    WCHAR path[MAX_PATH];
    DWORD current = 1, size = sizeof(current);
    LONG error;
    HKEY key;
    UINT i;

    memset(hives, 0, sizeof(HIVES));
    for (i = 0; i < 2; i++)
    {
        FullPath(Files[i], live, path);
        RegUnLoadKeyW(HKEY_LOCAL_MACHINE, Names[i]);
        error = RegLoadKeyW(HKEY_LOCAL_MACHINE, Names[i], path);
        if (!error)
            error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Names[i], 0, KEY_ALL_ACCESS, &hives[i].Hive);
        if (error)
        {
            Log(L"%s can't be opened: error %ld", path, error);
            CloseHives(hives);
            return FALSE;
        }
    }
    if (!RegOpenKeyExW(hives[0].Hive, L"Select", 0, KEY_READ, &key))
    {
        RegQueryValueExW(key, L"Default", NULL, NULL, (BYTE *)&current, &size);
        RegCloseKey(key);
    }
    StringCchPrintfW(hives[0].ControlSet, _countof(hives[0].ControlSet), L"ControlSet%03lu", current);
    return TRUE;
}

/* A key as the list names it: SOFTWARE\... or SYSTEM\CurrentControlSet\... */
static LONG OpenKeyOf(HIVES hives, const char *path, BOOL create, HKEY *key)
{
    WCHAR wide[512], full[560];
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, _countof(wide));
    if (!_wcsnicmp(wide, L"SOFTWARE\\", 9))
        StringCchCopyW(full, _countof(full), wide + 9);
    else
        StringCchPrintfW(full, _countof(full), L"%s\\%s", hives[0].ControlSet, wide + 25);  /* SYSTEM\CurrentControlSet\ */
    if (create)
        return RegCreateKeyExW(hives[_wcsnicmp(wide, L"SOFTWARE\\", 9) ? 0 : 1].Hive, full, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, key, NULL);
    return RegOpenKeyExW(hives[_wcsnicmp(wide, L"SOFTWARE\\", 9) ? 0 : 1].Hive, full, 0, KEY_READ | KEY_WRITE, key);
}

/* What a value is now, in hex, "-" if there is none. free() */
static char *ReadValue(HKEY key, LPCWSTR name, DWORD *type)
{
    static const char Digits[] = "0123456789abcdef";
    DWORD size = 0, i;
    BYTE *data;
    char *hex;

    *type = 0;
    if (!key || RegQueryValueExW(key, name, NULL, type, NULL, &size))
        return _strdup("-");
    data = malloc(size + 1);
    hex = malloc(2 * (size_t)size + 1);
    if (!data || !hex || RegQueryValueExW(key, name, NULL, type, data, &size))
    {
        free(data);
        free(hex);
        return NULL;
    }
    for (i = 0; i < size; i++)
    {
        hex[2 * i] = Digits[data[i] >> 4];
        hex[2 * i + 1] = Digits[data[i] & 15];
    }
    hex[2 * size] = 0;
    free(data);
    return hex;
}

/* hex "-": away with it */
static LONG SetValue(HKEY key, LPCWSTR name, DWORD type, const char *hex)
{
    size_t room = strlen(hex) / 2 + 1;
    BYTE *data;
    LONG error;
    int size;

    if (!strcmp(hex, "-"))
    {
        error = RegDeleteValueW(key, name);
        return error == ERROR_FILE_NOT_FOUND ? 0 : error;
    }
    data = malloc(room);
    if (!data)
        return ERROR_NOT_ENOUGH_MEMORY;
    size = pu_unhex(hex, data, room);
    error = size < 0 ? ERROR_INVALID_DATA : RegSetValueExW(key, name, 0, type, data, size);
    free(data);
    return error;
}

/***** how to take it off again: UpdateFiles\undo\undo *****/

static FILE *s_Undo;

static void UndoFolder(LPCWSTR live, LPCWSTR name, LPWSTR path)
{
    FullPath("W\\UpdateFiles\\undo", live, path);
    if (name)
    {
        StringCchCatW(path, MAX_PATH, L"\\");
        StringCchCatW(path, MAX_PATH, name);
    }
}

static void UndoFile(LPCWSTR live, UINT index, LPWSTR path)
{
    WCHAR name[16];
    StringCchPrintfW(name, _countof(name), L"%05u", index);
    UndoFolder(live, name, path);
}

/***** in *****/

static BOOL MakeFolders(LPWSTR path, size_t root)
{
    size_t i;
    for (i = root + 1; path[i]; i++)
    {
        if (path[i] != L'\\')
            continue;
        path[i] = 0;
        if (!CreateDirectoryW(path, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
        {
            Log(L"The folder %s can't be made: error %lu", path, GetLastError());
            path[i] = L'\\';
            return FALSE;
        }
        path[i] = L'\\';
    }
    return TRUE;
}

static BOOL Move(LPCWSTR from, LPCWSTR to)
{
    if (MoveFileExW(from, to, 0))
        return TRUE;
    Log(L"%s can't become %s: error %lu", from, to, GetLastError());
    return FALSE;
}

static BOOL PutFile(LPCWSTR live, const PU_NOTE *note, const PU_ENTRY *entry, UINT index)
{
    WCHAR target[MAX_PATH], stage[MAX_PATH], old[MAX_PATH];
    PU_SHA sha;
    DWORD attributes;
    UINT i;

    FullPath(entry->Path, live, target);
    attributes = GetFileAttributesW(target);
    if (entry->What == PU_PUT)
    {
        StagePath(live, note->Version, index, stage);
        if (!HashFile(stage, &sha) || memcmp(&sha, &entry->Sha, sizeof(sha)))
        {
            Log(L"%S isn't there, or not what it should be", entry->Path);
            return FALSE;
        }
        if (!MakeFolders(target, wcslen(live)))
            return FALSE;
    }
    if (attributes != INVALID_FILE_ATTRIBUTES)
    {
        if (attributes & FILE_ATTRIBUTE_READONLY)
            SetFileAttributesW(target, attributes & ~FILE_ATTRIBUTE_READONLY);
        UndoFile(live, index, old);
        if (!Move(target, old))
            return FALSE;
    }
    if (entry->What == PU_PUT && !Move(stage, target))
        return FALSE;
    fprintf(s_Undo, "%c\t%u\t%d\t", entry->What, index, attributes != INVALID_FILE_ATTRIBUTES);
    for (i = 0; i < PU_HASH; i++)
        fprintf(s_Undo, "%02x", entry->Sha.b[i]);
    fprintf(s_Undo, "\t%s\n", entry->Path);
    return TRUE;
}

static BOOL PutValue(HIVES hives, const PU_ENTRY *entry)
{
    const char *want = entry->What == PU_VALUE ? entry->New : "-";
    WCHAR name[256];
    HKEY key = NULL;
    DWORD type;
    LONG error;
    char *now;

    MultiByteToWideChar(CP_UTF8, 0, entry->Name, -1, name, _countof(name));
    error = OpenKeyOf(hives, entry->Path, FALSE, &key);
    if (error)
        key = NULL;
    now = ReadValue(key, name, &type);
    if (!now)
    {
        if (key)
            RegCloseKey(key);
        return FALSE;
    }
    error = 0;
    /* Only a setting that is as PawOS made it. If it's something else, the user or a program wanted that. */
    if (strcmp(now, want) && pu_was(entry, now))
    {
        if (!key)
            error = OpenKeyOf(hives, entry->Path, TRUE, &key);
        if (!error)
            error = SetValue(key, name, entry->Type, want);
        if (!error)
            fprintf(s_Undo, "V\t%s\t%s\t%lu\t%s\t%s\n", entry->Path, entry->Name, type, now, want);
        else
            Log(L"%S, %S can't be set: error %ld", entry->Path, entry->Name, error);
    }
    free(now);
    if (key)
        RegCloseKey(key);
    return !error;
}

/* What the new PawOS should know when it starts */
static BOOL Leave(HIVES hives, const char *installed)
{
    static const LPCWSTR Gone[] = { L"Armed", L"Ready", L"Trying", L"Failed", L"Installed", L"InstalledAt" };
    DWORD one = 1;
    WCHAR version[24];
    FILETIME now;
    HKEY key;
    LONG error;
    UINT i;

    error = RegCreateKeyExW(hives[1].Hive, PU_KEY_NAME + 9, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &key, NULL);  /* without SOFTWARE\ */
    if (error)
        return FALSE;
    for (i = 0; i < _countof(Gone); i++)
        RegDeleteValueW(key, Gone[i]);
    error = RegSetValueExW(key, L"New", 0, REG_DWORD, (BYTE *)&one, sizeof(one));
    if (!error && installed)
    {
        StringCchPrintfW(version, _countof(version), L"%S", installed);
        GetSystemTimeAsFileTime(&now);
        error = RegSetValueExW(key, L"Installed", 0, REG_SZ, (BYTE *)version, (DWORD)(wcslen(version) + 1) * sizeof(WCHAR));
        RegSetValueExW(key, L"InstalledAt", 0, REG_BINARY, (BYTE *)&now, sizeof(now));
    }
    RegCloseKey(key);
    return !error;
}

static BOOL PutIn(LPCWSTR live, LPCWSTR ready)
{
    static PU_NOTE note;
    PU_LIST list = { 0 };
    WCHAR path[MAX_PATH], folder[MAX_PATH];
    char *data = NULL, version[24], part[40];
    size_t size;
    BOOL good = FALSE;
    HIVES hives;
    UINT i, files = 0;

    /* All of it from the beginning, as if it came from the net just now */
    StringCchPrintfA(version, sizeof(version), "%S", ready);
    StringCchPrintfA(part, sizeof(part), "W\\UpdateFiles\\%s", version);
    FullPath(part, live, folder);
    StringCchPrintfW(path, _countof(path), L"%s\\note", folder);
    data = LoadFile(path, PU_MAX_NOTE, &size);
    if (!data || OpenNote(data, size, "system", &note) || strcmp(note.Version, version) || !pu_newer(version, PAWOS_VERSION_STR))
    {
        Log(L"The note of %s isn't good", ready);
        free(data);
        return FALSE;
    }
    {
        char *packed;
        StringCchPrintfW(path, _countof(path), L"%s\\list", folder);
        packed = LoadFile(path, PU_MAX_LIST, &size);
        if (!packed || ReadPackedList(packed, size, &note, &list))
        {
            Log(L"The list of %s isn't good", ready);
            free(packed);
            free(data);
            return FALSE;
        }
        free(packed);
    }

    UndoFolder(live, NULL, path);
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
        DeleteTree(path);
    CreateDirectoryW(path, NULL);
    UndoFolder(live, L"undo", path);
    s_Undo = _wfopen(path, L"wb");
    if (!s_Undo || !OpenHives(live, hives))
        goto end;

    for (i = 0; i < list.Count; i++)
    {
        const PU_ENTRY *entry = &list.Entries[i];
        if (!IsWanted(&note, entry))
            continue;
        if (entry->What == PU_PUT || entry->What == PU_DROP)
        {
            if (!IsNeeded(entry, live))
                continue;
            if (!PutFile(live, &note, entry, i))
                break;
            files++;
        }
        else if (!PutValue(hives, entry))
            break;
    }
    good = i == list.Count && Leave(hives, note.Version);
    good = CloseHives(hives) && good;
    Log(L"PawOS %s: %u files, %s", ready, files, good ? L"all in place" : L"stopped");
end:
    if (s_Undo && (ferror(s_Undo) | fclose(s_Undo)))
        good = FALSE;
    if (good)
        DeleteTree(folder);         /* what is left in there, in the new tree only */
    pu_free_list(&list);
    free(data);
    return good;
}

/***** and off again *****/

static char *Field(char **rest)
{
    char *start = *rest, *tab;
    if (!start)
        return "";
    tab = strchr(start, '\t');
    if (tab)
        *tab++ = 0;
    *rest = tab;
    return start;
}

static BOOL TakeFileOff(LPCWSTR live, char what, char *rest)
{
    WCHAR target[MAX_PATH], old[MAX_PATH];
    UINT index = strtoul(Field(&rest), NULL, 10);
    BOOL had = atoi(Field(&rest));
    const char *hash = Field(&rest), *path = Field(&rest);
    PU_SHA now, put;

    if (!pu_good_path(path) || pu_unhex(hash, put.b, PU_HASH) != PU_HASH)
        return FALSE;
    FullPath(path, live, target);
    if (GetFileAttributesW(target) != INVALID_FILE_ATTRIBUTES)
    {
        /* Changed since then: a text of the user stays. A program goes, it has to fit to the others. */
        if (what == PU_DROP || !HashFile(target, &now) || (memcmp(&now, &put, sizeof(now)) && !pu_is_program(path)))
            return TRUE;
        SetFileAttributesW(target, FILE_ATTRIBUTE_NORMAL);
        if (!DeleteFileW(target))
        {
            Log(L"%s can't be taken away: error %lu", target, GetLastError());
            return FALSE;
        }
    }
    if (!had)
        return TRUE;
    UndoFile(live, index, old);
    return MakeFolders(target, wcslen(live)) && Move(old, target);
}

static BOOL TakeValueOff(HIVES hives, char *rest)
{
    const char *path = Field(&rest), *name = Field(&rest);
    DWORD type = strtoul(Field(&rest), NULL, 10), nowtype;
    const char *old = Field(&rest), *put = Field(&rest);
    WCHAR wide[256];
    HKEY key = NULL;
    LONG error = 0;
    char *now;

    MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, _countof(wide));
    if (OpenKeyOf(hives, path, strcmp(old, "-") != 0, &key))
        return !strcmp(old, "-");
    now = ReadValue(key, wide, &nowtype);
    if (now && !strcmp(now, put))
        error = SetValue(key, wide, type, old);
    free(now);
    RegCloseKey(key);
    return !error;
}

static BOOL TakeOff(LPCWSTR live)
{
    WCHAR path[MAX_PATH];
    char *data, *line, *next;
    size_t size;
    BOOL good = TRUE;
    HIVES hives;

    UndoFolder(live, L"undo", path);
    data = LoadFile(path, 256u << 20, &size);
    if (!data || !OpenHives(live, hives))
    {
        Log(L"There is nothing to take off");
        free(data);
        return FALSE;
    }
    for (line = data; good && *line; line = next)
    {
        char what = line[0], *rest = line + 2;
        next = strchr(line, '\n');
        if (!next || line[1] != '\t')
        {
            good = FALSE;
            break;
        }
        *next++ = 0;
        good = what == 'V' ? TakeValueOff(hives, rest) : TakeFileOff(live, what, rest);
    }
    good = good && Leave(hives, NULL);
    good = CloseHives(hives) && good;
    free(data);
    UndoFolder(live, NULL, path);
    if (good)
        DeleteTree(path);
    Log(L"Taking the update off: %s", good ? L"done" : L"stopped");
    return good;
}

/***** *****/

int Step_Run(void)
{
    WCHAR version[24], title[200], live[MAX_PATH];
    DWORD armed = ReadNumberValue(L"Armed", 0), start = GetTickCount();
    BOOL good;
    char id[40];

    if (armed != 1 && armed != 2)
        return 0;
    WantPrivileges();
    ReadText(armed == 1 ? L"Ready" : L"Installed", version, _countof(version));
    if (!Tracks_Init() || !Tracks_CanSwitch() || !Trees_CanTry())
    {
        Log(L"This PC can't put updates in");
        return 1;
    }
    /* Somebody wants to go back to an earlier day with Backup. That comes first, and this waits for the next time. */
    if (Tracks_SwitchPending())
    {
        Log(L"Another change is waiting for the next start already");
        return 1;
    }
    /* Whatever happens now, not again and again at each shutdown */
    WriteNumberValue(L"Armed", 0);
    Log(armed == 1 ? L"Putting PawOS %s in" : L"Taking PawOS %s off", version);

    StringCchPrintfW(title, _countof(title), armed == 1 ? L"Before the update to PawOS %s" : L"Before taking PawOS %s off", version);
    good = !Tracks_Make(title, TRUE, id) && !Tracks_NewLive(id, live);
    if (good)
    {
        good = armed == 1 ? PutIn(live, version) : TakeOff(live);
        if (good)
        {
            /* First what to say when it doesn't start, then the note */
            WriteText(L"Trying", version);
            good = Trees_SetTry(live, 1);
            if (!good)
                WriteText(L"Trying", NULL);
        }
        if (!good)
        {
            Trees_SetTry(live, 0);
            DeleteTree(live);
        }
    }
    if (!good)
        WriteText(L"Failed", version);
    Log(L"%s after %lu seconds", good ? L"Ready to be tried" : L"Nothing was changed", (GetTickCount() - start) / 1000);
    return !good;
}
