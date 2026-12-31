/*
 * PROJECT:     PawOS Backup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tracks: how the whole drive was at some moment, on the drive itself
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Btrfs can keep a drive's whole tree of files as it is now, in a moment and without copying anything: a snapshot.
 * They lie in the hidden folder $Tracks, each with a small .ini that says what it is. The .ini comes last, so a track
 * without one was never finished.
 *
 * Going back never changes files that are in use. It makes a second, complete tree and tells the drive to start with that
 * one next time (FSCTL_BTRFS_SET_DEFAULT_SUBVOL). That is one single change on the disk: either all of it or nothing.
 * The tree PawOS was installed into is then in the folder $Root, with $Tracks in it.
 */

#include "win.h"
#include <sddl.h>
#include <stdlib.h>
#include <stdio.h>
#include "../../../drivers/filesystems/btrfs/btrfsioctl.h"

static WCHAR s_Drive = L'C';
static WCHAR s_Hub[MAX_PATH];           /* C:\$Tracks */
static BOOL s_Good, s_CanSwitch;

#define FS_TREE 5                       /* the tree that is always there */

void Say(LPCWSTR format, ...)
{
    WCHAR line[1024], path[MAX_PATH];
    char utf8[3072];
    SYSTEMTIME now;
    HANDLE file;
    DWORD done;
    va_list args;
    int length;

    va_start(args, format);
    StringCchVPrintfW(line, _countof(line), format, args);
    va_end(args);
    DbgPrint("PAWBACKUP: %S\n", line);

    GetWindowsDirectoryW(path, _countof(path) - 20);
    StringCchCatW(path, _countof(path), L"\\pawbackup.log");
    file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return;
    if (GetFileSize(file, NULL) > (1u << 20))
    {
        /* don't grow for ever */
        CloseHandle(file);
        file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, TRUNCATE_EXISTING, 0, NULL);
        if (file == INVALID_HANDLE_VALUE)
            return;
    }
    GetLocalTime(&now);
    length = sprintf(utf8, "%04u-%02u-%02u %02u:%02u:%02u ", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    length += WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8 + length, sizeof(utf8) - length - 2, NULL, NULL) - 1;
    utf8[length++] = '\r';
    utf8[length++] = '\n';
    WriteFile(file, utf8, length, &done, NULL);
    CloseHandle(file);
}

PB_STATUS FromNt(NTSTATUS status)
{
    if (NT_SUCCESS(status))
        return PB_OK;
    switch (status)
    {
        case STATUS_OBJECT_NAME_NOT_FOUND:
        case STATUS_OBJECT_PATH_NOT_FOUND:
        case STATUS_NO_SUCH_FILE:
            return PB_NOT_FOUND;
        case STATUS_DISK_FULL:
            return PB_FULL;
        case STATUS_NO_MEMORY:
        case STATUS_INSUFFICIENT_RESOURCES:
            return PB_NOMEM;
        default:
            return PB_IO;
    }
}

static void Enable(LPCWSTR name)
{
    TOKEN_PRIVILEGES privileges = { 1 };
    HANDLE token;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token))
        return;
    privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, name, &privileges.Privileges[0].Luid))
        AdjustTokenPrivileges(token, FALSE, &privileges, 0, NULL, NULL);
    CloseHandle(token);
}

static HANDLE OpenFolder(LPCWSTR path, ACCESS_MASK access)
{
    HANDLE handle = CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    return handle == INVALID_HANDLE_VALUE ? NULL : handle;
}

/* Which tree a folder is in, and which one comes at the next start */
static BOOL GetTree(LPCWSTR path, btrfs_default_subvol *tree)
{
    IO_STATUS_BLOCK iosb;
    HANDLE folder = OpenFolder(path, FILE_READ_ATTRIBUTES | SYNCHRONIZE);
    NTSTATUS status;

    if (!folder)
        return FALSE;
    status = NtFsControlFile(folder, NULL, NULL, NULL, &iosb, FSCTL_BTRFS_GET_DEFAULT_SUBVOL, NULL, 0, tree, sizeof(*tree));
    CloseHandle(folder);
    return NT_SUCCESS(status);
}

BOOL Tracks_Init(void)
{
    WCHAR windows[MAX_PATH], root[16], options[2048];
    DWORD size = sizeof(options) - sizeof(WCHAR);
    btrfs_default_subvol tree;
    HKEY key;

    Enable(SE_BACKUP_NAME);
    Enable(SE_RESTORE_NAME);
    Enable(SE_SECURITY_NAME);
    Enable(SE_TAKE_OWNERSHIP_NAME);
    Enable(SE_MANAGE_VOLUME_NAME);
    Enable(SE_SHUTDOWN_NAME);

    GetWindowsDirectoryW(windows, _countof(windows));
    s_Drive = windows[0];
    StringCchPrintfW(root, _countof(root), L"%c:\\", s_Drive);
    StringCchPrintfW(s_Hub, _countof(s_Hub), L"%c:\\$Root", s_Drive);
    s_Good = GetTree(root, &tree);
    if (s_Good && tree.subvol != FS_TREE && GetFileAttributesW(s_Hub) != INVALID_FILE_ATTRIBUTES)
        StringCchCatW(s_Hub, _countof(s_Hub), L"\\$Tracks");
    else
        StringCchPrintfW(s_Hub, _countof(s_Hub), L"%c:\\$Tracks", s_Drive);

    s_CanSwitch = FALSE;
    if (s_Good && !RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control", 0, KEY_QUERY_VALUE, &key))
    {
        if (!RegQueryValueExW(key, L"SystemStartOptions", NULL, NULL, (BYTE *)options, &size))
        {
            options[size / sizeof(WCHAR)] = 0;
            s_CanSwitch = wcsstr(options, L"SUBVOL=") != NULL;
        }
        RegCloseKey(key);
    }
    return s_Good;
}

BOOL Tracks_CanSwitch(void) { return s_CanSwitch; }
WCHAR Tracks_Drive(void) { return s_Drive; }

void Tracks_Path(const char *id, LPWSTR path)
{
    StringCchPrintfW(path, MAX_PATH, L"%s\\%S", s_Hub, id);
}

static void IniPath(const char *id, LPWSTR path)
{
    StringCchPrintfW(path, MAX_PATH, L"%s\\%S.ini", s_Hub, id);
}

void NewId(char id[40], uint64_t *now)
{
    FILETIME time;
    SYSTEMTIME utc;
    static uint64_t last;

    GetSystemTimeAsFileTime(&time);
    *now = (uint64_t)time.dwHighDateTime << 32 | time.dwLowDateTime;
    /* two in the same second would get the same name */
    if (*now / 10000000 <= last / 10000000)
        *now = last + 10000000;
    last = *now;
    time.dwHighDateTime = (DWORD)(*now >> 32);
    time.dwLowDateTime = (DWORD)*now;
    FileTimeToSystemTime(&time, &utc);
    memset(id, 0, 40);
    sprintf(id, "%04u%02u%02u-%02u%02u%02u", utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond);
}

static BOOL TimeOfId(const char *id, uint64_t *time)
{
    SYSTEMTIME utc = { 0 };
    FILETIME file;
    unsigned y, mo, d, h, m, s;

    if (strlen(id) != 15 || sscanf(id, "%4u%2u%2u-%2u%2u%2u", &y, &mo, &d, &h, &m, &s) != 6)
        return FALSE;
    utc.wYear = y; utc.wMonth = mo; utc.wDay = d; utc.wHour = h; utc.wMinute = m; utc.wSecond = s;
    if (!SystemTimeToFileTime(&utc, &file))
        return FALSE;
    *time = (uint64_t)file.dwHighDateTime << 32 | file.dwLowDateTime;
    return TRUE;
}

static PB_STATUS MakeHub(void)
{
    SECURITY_ATTRIBUTES attributes = { sizeof(attributes) };

    /* What was private in a day stays private, each file keeps its own rights. This is for the folder itself. */
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAG:SYD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1,
                                                         &attributes.lpSecurityDescriptor, NULL);
    if (CreateDirectoryW(s_Hub, attributes.lpSecurityDescriptor ? &attributes : NULL))
        SetFileAttributesW(s_Hub, FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
    LocalFree(attributes.lpSecurityDescriptor);
    return GetFileAttributesW(s_Hub) == INVALID_FILE_ATTRIBUTES ? PB_IO : PB_OK;
}

/* What programs told the registry is in memory for a few seconds. A track is taken from the disk. */
static void FlushRegistry(void)
{
    static const LPCWSTR Hives[] = { L"SYSTEM", L"SOFTWARE", L"SAM", L"SECURITY" };
    WCHAR name[256];
    HKEY key;
    DWORD i;

    for (i = 0; i < _countof(Hives); i++)
    {
        if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, Hives[i], 0, KEY_QUERY_VALUE, &key))
        {
            RegFlushKey(key);
            RegCloseKey(key);
        }
    }
    for (i = 0; !RegEnumKeyW(HKEY_USERS, i, name, _countof(name)); i++)
    {
        if (!RegOpenKeyExW(HKEY_USERS, name, 0, KEY_QUERY_VALUE, &key))
        {
            RegFlushKey(key);
            RegCloseKey(key);
        }
    }
}

/* A snapshot of the folder "of", or an empty tree if that is NULL */
static PB_STATUS NewTree(LPCWSTR of, LPCWSTR name)
{
    BYTE buffer[sizeof(btrfs_create_snapshot) + MAX_PATH * sizeof(WCHAR)];
    btrfs_create_snapshot *snapshot = (btrfs_create_snapshot *)buffer;
    btrfs_create_subvol *subvol = (btrfs_create_subvol *)buffer;
    USHORT length = (USHORT)(wcslen(name) * sizeof(WCHAR));
    HANDLE hub, source = NULL;
    IO_STATUS_BLOCK iosb;
    NTSTATUS status;

    hub = OpenFolder(s_Hub, FILE_ADD_SUBDIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE);
    if (!hub)
        return PB_IO;
    memset(buffer, 0, sizeof(buffer));
    if (of)
    {
        source = OpenFolder(of, FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE);
        if (!source)
        {
            CloseHandle(hub);
            return PB_NOT_FOUND;
        }
        snapshot->subvol = source;
        snapshot->namelen = length;
        memcpy(snapshot->name, name, length);
        status = NtFsControlFile(hub, NULL, NULL, NULL, &iosb, FSCTL_BTRFS_CREATE_SNAPSHOT, snapshot,
                                 offsetof(btrfs_create_snapshot, name) + length, NULL, 0);
        CloseHandle(source);
    }
    else
    {
        subvol->namelen = length;
        memcpy(subvol->name, name, length);
        status = NtFsControlFile(hub, NULL, NULL, NULL, &iosb, FSCTL_BTRFS_CREATE_SUBVOL, subvol,
                                 offsetof(btrfs_create_subvol, name) + length, NULL, 0);
    }
    CloseHandle(hub);
    if (!NT_SUCCESS(status))
        Say(L"Making the tree %s failed: %08lx", name, status);
    return FromNt(status);
}

/* Memory that was put on the disk. It would only keep a lot of room busy in every track. */
static void DropMemoryFiles(LPCWSTR tree)
{
    static const LPCWSTR Files[] = { L"pagefile.sys", L"hiberfil.sys", L"swapfile.sys" };
    WCHAR path[MAX_PATH];
    UINT i;

    for (i = 0; i < _countof(Files); i++)
    {
        StringCchPrintfW(path, _countof(path), L"%s\\%s", tree, Files[i]);
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
            continue;
        SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
        if (!DeleteFileW(path))
            Say(L"%s stays in the track: error %lu", path, GetLastError());
    }
}

/* The top of a drive often has no rights of its own on the disk, and gets the usual ones for a drive. As a folder in
 * another folder it would get that one's instead, and so would everything in it that has none. So they are written down. */
static void CopyTopRights(LPCWSTR root, LPCWSTR tree)
{
    const SECURITY_INFORMATION parts = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    HANDLE from = OpenFolder(root, READ_CONTROL), to = OpenFolder(tree, WRITE_DAC | WRITE_OWNER);
    BYTE security[4096];
    ULONG needed;
    NTSTATUS status = STATUS_ACCESS_DENIED;

    if (from && to)
        status = NtQuerySecurityObject(from, parts, security, sizeof(security), &needed);
    if (NT_SUCCESS(status))
        status = NtSetSecurityObject(to, parts, security);
    if (!NT_SUCCESS(status))
        Say(L"The rights of %s could not be copied: %08lx", root, status);
    if (from)
        CloseHandle(from);
    if (to)
        CloseHandle(to);
}

PB_STATUS Tracks_Make(LPCWSTR title, BOOL automatic, char id[40])
{
    WCHAR root[8], path[MAX_PATH], ini[MAX_PATH], name[40];
    uint64_t now;
    PB_STATUS status;
    UINT tries;

    if (!s_Good)
        return PB_NOT_FOUND;
    status = MakeHub();
    if (status)
        return status;
    /* The name is the time, so two in the same second have to wait for each other */
    for (tries = 0; tries < 3; tries++)
    {
        NewId(id, &now);
        Tracks_Path(id, path);
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
            break;
        Sleep(1000);
    }
    StringCchPrintfW(name, _countof(name), L"%S", id);
    StringCchPrintfW(root, _countof(root), L"%c:\\", s_Drive);

    FlushRegistry();
    status = NewTree(root, name);
    if (status)
        return status;
    CopyTopRights(root, path);
    DropMemoryFiles(path);
    if (!SetFileAttributesW(path, FILE_ATTRIBUTE_READONLY))
        Say(L"The track %s could not be locked: error %lu", name, GetLastError());

    IniPath(id, ini);
    /* the mark at the start makes the file Unicode */
    {
        static const WCHAR Start[] = L"\xFEFF[Track]\r\n";
        HANDLE file = CreateFileW(ini, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        DWORD done;
        if (file == INVALID_HANDLE_VALUE)
        {
            DeleteTree(path);
            return PB_IO;
        }
        WriteFile(file, Start, sizeof(Start) - sizeof(WCHAR), &done, NULL);
        CloseHandle(file);
    }
    WritePrivateProfileStringW(L"Track", L"Title", title, ini);
    WritePrivateProfileStringW(L"Track", L"Automatic", automatic ? L"1" : L"0", ini);
    Say(L"Track %s made: %s", name, title);
    return PB_OK;
}

static void WriteNumber(LPCWSTR ini, LPCWSTR name, uint64_t value)
{
    WCHAR text[32];
    StringCchPrintfW(text, _countof(text), L"%I64u", value);
    WritePrivateProfileStringW(L"Track", name, text, ini);
}

void Tracks_Note(const char *id, const PB_DAY *day)
{
    WCHAR ini[MAX_PATH];
    IniPath(id, ini);
    WriteNumber(ini, L"Files", day->Files);
    WriteNumber(ini, L"Photos", day->Photos);
    WriteNumber(ini, L"Documents", day->Documents);
    WriteNumber(ini, L"Programs", day->Programs);
    WriteNumber(ini, L"Bytes", day->Bytes);
}

static uint64_t ReadNumber(LPCWSTR ini, LPCWSTR name)
{
    WCHAR text[32];
    GetPrivateProfileStringW(L"Track", name, L"0", text, _countof(text), ini);
    return _wcstoui64(text, NULL, 10);
}

static int ByTime(const void *a, const void *b)
{
    return strcmp(((const TRACK *)a)->Id, ((const TRACK *)b)->Id);
}

PB_STATUS Tracks_List(TRACK **list, UINT *count)
{
    WCHAR pattern[MAX_PATH], ini[MAX_PATH], path[MAX_PATH];
    WIN32_FIND_DATAW data;
    TRACK *tracks = NULL, *bigger;
    UINT room = 0;
    HANDLE find;

    *list = NULL;
    *count = 0;
    StringCchPrintfW(pattern, _countof(pattern), L"%s\\*.ini", s_Hub);
    find = s_Good ? FindFirstFileW(pattern, &data) : INVALID_HANDLE_VALUE;
    if (find == INVALID_HANDLE_VALUE)
        return PB_OK;
    do
    {
        TRACK *track;
        size_t length = wcslen(data.cFileName);
        if (length != 15 + 4)
            continue;
        if (*count == room)
        {
            room = room ? room * 2 : 32;
            bigger = realloc(tracks, room * sizeof(TRACK));
            if (!bigger)
            {
                free(tracks);
                FindClose(find);
                *count = 0;
                return PB_NOMEM;
            }
            tracks = bigger;
        }
        track = &tracks[*count];
        memset(track, 0, sizeof(*track));
        WideCharToMultiByte(CP_ACP, 0, data.cFileName, 15, track->Id, 15, NULL, NULL);
        Tracks_Path(track->Id, path);
        if (!TimeOfId(track->Id, &track->Time) || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
            continue;
        IniPath(track->Id, ini);
        GetPrivateProfileStringW(L"Track", L"Title", L"", track->Title, _countof(track->Title), ini);
        track->Automatic = GetPrivateProfileIntW(L"Track", L"Automatic", 0, ini);
        track->Files = (uint32_t)ReadNumber(ini, L"Files");
        track->Photos = (uint32_t)ReadNumber(ini, L"Photos");
        track->Documents = (uint32_t)ReadNumber(ini, L"Documents");
        track->Programs = (uint32_t)ReadNumber(ini, L"Programs");
        track->Bytes = ReadNumber(ini, L"Bytes");
        track->Here = TRUE;
        (*count)++;
    }
    while (FindNextFileW(find, &data));
    FindClose(find);
    if (*count)
        qsort(tracks, *count, sizeof(TRACK), ByTime);
    *list = tracks;
    return PB_OK;
}

/***** deleting *****/

static NTSTATUS DeleteHandle(HANDLE file)
{
    FILE_DISPOSITION_INFORMATION disposition = { TRUE };
    IO_STATUS_BLOCK iosb;
    return NtSetInformationFile(file, &iosb, &disposition, sizeof(disposition), FileDispositionInformation);
}

static void MakeWritable(HANDLE file)
{
    FILE_BASIC_INFORMATION basic;
    IO_STATUS_BLOCK iosb;
    memset(&basic, 0, sizeof(basic));
    basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    NtSetInformationFile(file, &iosb, &basic, sizeof(basic), FileBasicInformation);
}

PB_STATUS OpenAt(HANDLE root, const WCHAR *path, ULONG chars, ACCESS_MASK access, ULONG options, HANDLE *file)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING name;
    IO_STATUS_BLOCK iosb;

    name.Buffer = (WCHAR *)path;
    name.Length = name.MaximumLength = (USHORT)(chars * sizeof(WCHAR));
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, root, NULL);
    return FromNt(NtOpenFile(file, access | SYNCHRONIZE, &attributes, &iosb,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             options | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT | FILE_OPEN_REPARSE_POINT));
}

/* Everything inside the folder, not the folder. Goes on after an error. */
static PB_STATUS EmptyFolder(HANDLE folder)
{
    BYTE *buffer = malloc(65536);
    IO_STATUS_BLOCK iosb;
    BOOL restart = TRUE;
    PB_STATUS result = PB_OK, status;
    UINT rounds = 0;

    if (!buffer)
        return PB_NOMEM;
    /* What is deleted changes the list, so it is asked for from the start until nothing is left */
    for (;;)
    {
        FILE_DIRECTORY_INFORMATION *entry = (FILE_DIRECTORY_INFORMATION *)buffer;
        UINT deleted = 0, seen = 0;
        NTSTATUS nt = NtQueryDirectoryFile(folder, NULL, NULL, NULL, &iosb, buffer, 65536, FileDirectoryInformation,
                                           FALSE, NULL, restart);
        if (!NT_SUCCESS(nt))
            break;
        for (;;)
        {
            ULONG chars = entry->FileNameLength / sizeof(WCHAR);
            if (!(chars == 1 && entry->FileName[0] == L'.') && !(chars == 2 && entry->FileName[0] == L'.' && entry->FileName[1] == L'.'))
            {
                HANDLE file;
                BOOL isfolder = (entry->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(entry->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
                seen++;
                status = OpenAt(folder, entry->FileName, chars,
                                DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | (isfolder ? FILE_LIST_DIRECTORY | FILE_TRAVERSE : 0),
                                0, &file);
                /* The earlier tracks are empty stand-ins in the later ones. Btrfs lets those be deleted, but not changed */
                if (status && isfolder)
                    status = OpenAt(folder, entry->FileName, chars, DELETE | FILE_READ_ATTRIBUTES | FILE_LIST_DIRECTORY | FILE_TRAVERSE,
                                    0, &file);
                if (status)
                    Say(L"%.*s can't be opened to delete it", (int)chars, entry->FileName);
                if (!status)
                {
                    if (entry->FileAttributes & FILE_ATTRIBUTE_READONLY)
                        MakeWritable(file);
                    if (isfolder)
                        EmptyFolder(file);
                    nt = DeleteHandle(file);
                    CloseHandle(file);
                    status = FromNt(nt);
                }
                if (status)
                    result = status;
                else
                    deleted++;
            }
            if (!entry->NextEntryOffset)
                break;
            entry = (FILE_DIRECTORY_INFORMATION *)((BYTE *)entry + entry->NextEntryOffset);
        }
        restart = TRUE;
        if (!deleted && seen)
            break;                          /* the rest can't be deleted */
        if (!seen && ++rounds > 1)
            break;
        if (deleted)
            result = PB_OK;
    }
    free(buffer);
    return result;
}

PB_STATUS DeleteTree(LPCWSTR path)
{
    HANDLE folder = OpenFolder(path, DELETE | FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE);
    PB_STATUS status;

    if (!folder)
    {
        /* a track that is locked only lets itself be unlocked first */
        SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
        folder = OpenFolder(path, DELETE | FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE);
        if (!folder)
            return GetLastError() == ERROR_FILE_NOT_FOUND ? PB_NOT_FOUND : PB_IO;
    }
    MakeWritable(folder);
    status = EmptyFolder(folder);
    if (!status)
        status = FromNt(DeleteHandle(folder));
    CloseHandle(folder);
    if (status)
        Say(L"%s could not be deleted completely", path);
    return status;
}

PB_STATUS Tracks_Delete(const char *id)
{
    WCHAR path[MAX_PATH], ini[MAX_PATH];
    uint64_t time;

    if (!s_Good || !TimeOfId(id, &time))
        return PB_NOT_FOUND;
    IniPath(id, ini);
    DeleteFileW(ini);                       /* first, half a track must not look like a whole one */
    Tracks_Path(id, path);
    return DeleteTree(path);
}

/***** going back *****/

PB_STATUS Tracks_NewLive(const char *id, WCHAR path[MAX_PATH])
{
    WCHAR name[40], source[MAX_PATH], inner[MAX_PATH];
    uint64_t now;
    char newid[40];
    PB_STATUS status;

    if (!s_Good)
        return PB_NOT_FOUND;
    status = MakeHub();
    if (status)
        return status;
    NewId(newid, &now);
    StringCchPrintfW(name, _countof(name), L"live-%S", newid);
    if (id)
        Tracks_Path(id, source);
    status = NewTree(id ? source : NULL, name);
    if (status)
        return status;
    StringCchPrintfW(path, MAX_PATH, L"%s\\%s", s_Hub, name);
    if (id)
    {
        /* The tracks themselves aren't in a track, only their empty names */
        StringCchPrintfW(inner, _countof(inner), L"%s\\$Tracks", path);
        if (GetFileAttributesW(inner) != INVALID_FILE_ATTRIBUTES)
            DeleteTree(inner);
    }
    return PB_OK;
}

PB_STATUS Tracks_Switch(LPCWSTR live)
{
    IO_STATUS_BLOCK iosb;
    HANDLE folder;
    NTSTATUS status;

    if (!s_CanSwitch)
        return PB_NEWER;
    folder = OpenFolder(live, FILE_READ_ATTRIBUTES | FILE_TRAVERSE | SYNCHRONIZE);
    if (!folder)
        return PB_NOT_FOUND;
    status = NtFsControlFile(folder, NULL, NULL, NULL, &iosb, FSCTL_BTRFS_SET_DEFAULT_SUBVOL, NULL, 0, NULL, 0);
    CloseHandle(folder);
    Say(L"The next start uses %s: %08lx", live, status);
    return FromNt(status);
}

BOOL Tracks_SwitchPending(void)
{
    WCHAR root[8];
    btrfs_default_subvol tree;
    StringCchPrintfW(root, _countof(root), L"%c:\\", s_Drive);
    return s_Good && GetTree(root, &tree) && tree.subvol != tree.default_subvol;
}

/* The first tree can't be deleted, only emptied. The BIOS part of the loader reads freeldr.sys from there, so
 * small files at the top stay. */
static void EmptyFirstTree(void)
{
    WCHAR first[16], path[MAX_PATH];
    btrfs_default_subvol tree;
    WIN32_FIND_DATAW data;
    HANDLE find;

    StringCchPrintfW(first, _countof(first), L"%c:\\$Root", s_Drive);
    if (!GetTree(first, &tree) || tree.subvol != FS_TREE)
        return;
    StringCchPrintfW(path, _countof(path), L"%s\\*", first);
    find = FindFirstFileW(path, &data);
    if (find == INVALID_HANDLE_VALUE)
        return;
    do
    {
        StringCchPrintfW(path, _countof(path), L"%s\\%s", first, data.cFileName);
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            if (!wcscmp(data.cFileName, L".") || !wcscmp(data.cFileName, L"..") ||
                !_wcsicmp(data.cFileName, L"$Tracks") || !_wcsicmp(data.cFileName, L"$Root"))
            {
                continue;
            }
            Say(L"Tidying %s", path);
            if (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                RemoveDirectoryW(path);
            else
                DeleteTree(path);
        }
        else if (data.nFileSizeHigh || data.nFileSizeLow > (16u << 20))
        {
            SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
            DeleteFileW(path);
        }
    }
    while (FindNextFileW(find, &data));
    FindClose(find);
}

/* Only after a good start: until then the old tree is what could still save the day */
void Tracks_Tidy(void)
{
    WCHAR root[8], pattern[MAX_PATH], path[MAX_PATH];
    char id[40];
    btrfs_default_subvol here, tree;
    WIN32_FIND_DATAW data;
    HANDLE find;
    uint64_t time;

    StringCchPrintfW(root, _countof(root), L"%c:\\", s_Drive);
    if (!s_Good || !GetTree(root, &here) || here.subvol != here.default_subvol)
        return;

    StringCchPrintfW(pattern, _countof(pattern), L"%s\\*", s_Hub);
    find = FindFirstFileW(pattern, &data);
    if (find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || wcslen(data.cFileName) >= _countof(id))
                continue;
            StringCchPrintfW(path, _countof(path), L"%s\\%s", s_Hub, data.cFileName);
            if (!wcsncmp(data.cFileName, L"live-", 5))
            {
                if (!GetTree(path, &tree) || tree.subvol == here.subvol || tree.subvol == FS_TREE)
                    continue;
            }
            else
            {
                WCHAR ini[MAX_PATH];
                WideCharToMultiByte(CP_ACP, 0, data.cFileName, -1, id, sizeof(id), NULL, NULL);
                if (!TimeOfId(id, &time))
                    continue;
                IniPath(id, ini);
                if (GetFileAttributesW(ini) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND)
                    continue;
            }
            Say(L"Tidying %s", path);
            DeleteTree(path);
        }
        while (FindNextFileW(find, &data));
        FindClose(find);
    }

    if (here.subvol != FS_TREE)
        EmptyFirstTree();
}
