/*
 * PROJECT:     PawOS Updates
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Looks, downloads, checks. And after an update: was that a good start?
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Only looks when somebody asks, and never installs, restarts or arms anything by itself. When there is nothing to do and
 * no window is open, it ends.
 */

#include "pawupdate.h"
#include <tlhelp32.h>
#include <cfgmgr32.h>
#include <regstr.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <reactos/buildno.h>
#include "keys.h"

const PU_KEY g_Keys[] =
{
    PAWOS_UPDATE_KEYS
#ifdef PAWOS_UPDATE_TEST_KEY
    { { PAWOS_UPDATE_TEST_KEY } },
#endif
    { { 0 } }
};

/***** small things *****/

void Log(LPCWSTR format, ...)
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
    DbgPrint("PAWUPDATE: %S\n", line);

    GetWindowsDirectoryW(path, _countof(path) - 20);
    StringCchCatW(path, _countof(path), L"\\pawupdate.log");
    file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return;
    if (GetFileSize(file, NULL) > (1u << 20))
    {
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

BOOL ReadText(LPCWSTR name, LPWSTR text, DWORD chars)
{
    DWORD size = (chars - 1) * sizeof(WCHAR), type;
    HKEY key;
    LONG error;

    text[0] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, PU_KEY_NAME, 0, KEY_QUERY_VALUE, &key))
        return FALSE;
    error = RegQueryValueExW(key, name, NULL, &type, (BYTE *)text, &size);
    RegCloseKey(key);
    if (error || type != REG_SZ)
    {
        text[0] = 0;
        return FALSE;
    }
    text[size / sizeof(WCHAR)] = 0;
    return TRUE;
}

static void Write(LPCWSTR name, DWORD type, const void *data, DWORD size)
{
    HKEY key;
    LONG error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, PU_KEY_NAME, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL);
    if (error)
    {
        Log(L"%s can't be noted down: error %ld", name, error);
        return;
    }
    if (data)
        RegSetValueExW(key, name, 0, type, data, size);
    else
        RegDeleteValueW(key, name);
    RegFlushKey(key);
    RegCloseKey(key);
}

void WriteText(LPCWSTR name, LPCWSTR text)
{
    Write(name, REG_SZ, text, text ? (DWORD)(wcslen(text) + 1) * sizeof(WCHAR) : 0);
}

DWORD ReadNumberValue(LPCWSTR name, DWORD other)
{
    DWORD value = other, size = sizeof(value), type;
    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, PU_KEY_NAME, 0, KEY_QUERY_VALUE, &key))
        return other;
    if (RegQueryValueExW(key, name, NULL, &type, (BYTE *)&value, &size) || type != REG_DWORD)
        value = other;
    RegCloseKey(key);
    return value;
}

void WriteNumberValue(LPCWSTR name, DWORD value)
{
    Write(name, REG_DWORD, value ? &value : NULL, sizeof(value));
}

/***** files *****/

void FullPath(const char *path, LPCWSTR root, LPWSTR full)
{
    WCHAR windows[MAX_PATH], rest[MAX_PATH] = L"";
    MultiByteToWideChar(CP_UTF8, 0, path + 2, -1, rest, _countof(rest));
    GetWindowsDirectoryW(windows, _countof(windows));
    if (path[0] == 'W')
        StringCchPrintfW(full, MAX_PATH, L"%s\\%s\\%s", root, windows + 3, rest);
    else
        StringCchPrintfW(full, MAX_PATH, L"%s\\%s", root, rest);
}

void StagePath(LPCWSTR root, const char *version, UINT index, LPWSTR full)
{
    WCHAR windows[MAX_PATH];
    GetWindowsDirectoryW(windows, _countof(windows));
    StringCchPrintfW(full, MAX_PATH, L"%s\\%s\\UpdateFiles\\%S\\%05u", root, windows + 3, version, index);
}

static void StageFile(LPCWSTR root, const char *version, LPCWSTR name, LPWSTR full)
{
    WCHAR windows[MAX_PATH];
    GetWindowsDirectoryW(windows, _countof(windows));
    StringCchPrintfW(full, MAX_PATH, L"%s\\%s\\UpdateFiles\\%S\\%s", root, windows + 3, version, name);
}

char *LoadFile(LPCWSTR path, size_t most, size_t *size)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    DWORD high = 0, low, got = 0;
    char *data = NULL;
    if (file == INVALID_HANDLE_VALUE)
        return NULL;
    low = GetFileSize(file, &high);
    if (!high && low <= most)
        data = malloc((size_t)low + 1);
    if (data && (!ReadFile(file, data, low, &got, NULL) || got != low))
    {
        free(data);
        data = NULL;
    }
    CloseHandle(file);
    if (data)
        data[low] = 0;
    *size = low;
    return data;
}

BOOL SaveFile(LPCWSTR path, const void *data, size_t size)
{
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD done = 0;
    BOOL good;
    if (file == INVALID_HANDLE_VALUE)
        return FALSE;
    good = WriteFile(file, data, (DWORD)size, &done, NULL) && done == size;
    CloseHandle(file);
    return good;
}

BOOL HashFile(LPCWSTR path, PU_SHA *sha)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_BACKUP_SEMANTICS, NULL);
    PU_HASHER *hasher;
    BYTE *buffer;
    DWORD got = 0;
    BOOL good = FALSE;

    if (file == INVALID_HANDLE_VALUE)
        return FALSE;
    hasher = pu_hash_begin();
    buffer = malloc(1 << 18);
    while (hasher && buffer && (good = ReadFile(file, buffer, 1 << 18, &got, NULL)) && got)
        pu_hash_add(hasher, buffer, got);
    free(buffer);
    pu_hash_end(hasher, sha);
    CloseHandle(file);
    return good;
}

BOOL IsNeeded(const PU_ENTRY *entry, LPCWSTR root)
{
    WCHAR path[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA data;
    PU_SHA sha;

    FullPath(entry->Path, root, path);
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &data))
        return entry->What == PU_PUT;
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        return FALSE;
    if (entry->What == PU_PUT && pu_is_program(entry->Path) &&
        ((ULONGLONG)data.nFileSizeHigh << 32 | data.nFileSizeLow) != entry->Size)
    {
        return TRUE;
    }
    if (!HashFile(path, &sha))
        return entry->What == PU_PUT && pu_is_program(entry->Path);
    if (entry->What == PU_DROP)
        return pu_known(entry, &sha);
    if (!memcmp(&sha, &entry->Sha, sizeof(sha)))
        return FALSE;
    /* A text or a settings file that isn't as any PawOS had it: somebody changed it, so it is theirs */
    return pu_is_program(entry->Path) || pu_known(entry, &sha);
}

BOOL IsWanted(const PU_NOTE *note, const PU_ENTRY *entry)
{
    const PU_PART *part = &note->Parts[entry->Part];
    WCHAR off[600], look[40];
    if (part->Ask == PU_ALWAYS)
        return TRUE;
    if (!ReadText(L"Off", off + 1, _countof(off) - 2))
        return part->Ask == PU_ASK_ON;
    off[0] = L' ';
    StringCchCatW(off, _countof(off), L" ");
    StringCchPrintfW(look, _countof(look), L" %S ", part->Id);
    return !wcsstr(off, look);
}

/***** signed texts *****/

static BOOL HasKey(void)
{
    static const PU_KEY none;
    return memcmp(&g_Keys[0], &none, sizeof(none)) != 0;
}

PE_ERROR OpenNote(char *data, size_t size, const char *kind, PU_NOTE *note)
{
    char *text;
    PU_STATUS status;
    if (!HasKey())
        return PE_NO_KEY;
    status = pu_open(data, size, g_Keys, &text);
    if (!status)
        status = pu_read_note(text, kind, note);
    return !status ? PE_NONE : status == PU_NOT_OURS ? PE_NOT_OURS : PE_BROKEN;
}

typedef struct { char *Data; size_t Size, Room; } MEMORY;

static int ToMemory(void *context, const void *data, size_t size)
{
    MEMORY *memory = context;
    if (size > memory->Room - memory->Size)
        return 0;
    memcpy(memory->Data + memory->Size, data, size);
    memory->Size += size;
    return 1;
}

PE_ERROR ReadPackedList(const char *data, size_t size, const PU_NOTE *note, PU_LIST *list)
{
    ULONGLONG whole;
    MEMORY memory;
    PU_UNPACK *unpack;
    PU_STATUS status;
    PU_SHA sha;

    memset(list, 0, sizeof(*list));
    pu_hash(data, size, &sha);
    if (size != note->List.Size || size < 9 || memcmp(&sha, &note->List.Sha, sizeof(sha)))
        return PE_DAMAGED;
    memcpy(&whole, data, 8);
    if (whole > PU_MAX_LIST)
        return PE_BROKEN;
    memory.Size = 0;
    memory.Room = (size_t)whole;
    memory.Data = malloc(memory.Room + 1);
    unpack = memory.Data ? pu_unpack_begin(whole, ToMemory, &memory) : NULL;
    if (!unpack)
    {
        free(memory.Data);
        return PE_BROKEN;
    }
    status = pu_unpack_add(unpack, data + 8, size - 8);
    if (pu_unpack_end(unpack, NULL) || status)
    {
        free(memory.Data);
        return PE_DAMAGED;
    }
    memory.Data[memory.Size] = 0;
    return pu_read_list(memory.Data, note, list) ? PE_BROKEN : PE_NONE;
}

/***** the service *****/

static SERVICE_STATUS_HANDLE s_Handle;
static SERVICE_STATUS s_Status;
static HANDLE s_Quit, s_Ask;
static volatile LONG s_WantLook, s_WantGet, s_Stop, s_Stay, s_Down;
static PU_SHARED *s_Shared, s_Local;
static char *s_NoteData, *s_NoteRaw, *s_ListRaw;    /* as it came, for the folder of the update */
static size_t s_NoteSize, s_ListSize;
static PU_LIST s_List;
static BYTE *s_Needed;                              /* for each entry of the list */
static WCHAR s_Root[8] = L"C:";

static void Publish(void)
{
    if (!s_Shared)
        return;
    InterlockedIncrement(&s_Shared->Change);
    memcpy((BYTE *)s_Shared + sizeof(LONG), (BYTE *)&s_Local + sizeof(LONG), sizeof(s_Local) - sizeof(LONG));
    InterlockedIncrement(&s_Shared->Change);
}

static void Set(PS_STATE state, PE_ERROR error)
{
    s_Local.State = state;
    s_Local.Error = error;
    Publish();
}

static BOOL MakeShared(void)
{
    SECURITY_ATTRIBUTES attributes = { sizeof(attributes) };
    HANDLE section;
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GR;;;WD)", SDDL_REVISION_1,
                                                         &attributes.lpSecurityDescriptor, NULL);
    section = CreateFileMappingW(INVALID_HANDLE_VALUE, &attributes, PAGE_READWRITE, 0, sizeof(PU_SHARED), PU_SHARED_NAME);
    LocalFree(attributes.lpSecurityDescriptor);
    if (section)
        s_Shared = MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, sizeof(PU_SHARED));
    if (!s_Shared)
        Log(L"No shared memory: error %lu", GetLastError());
    return s_Shared != NULL;
}

static void Forget(void)
{
    pu_free_list(&s_List);
    free(s_Needed);
    free(s_NoteData);
    free(s_NoteRaw);
    free(s_ListRaw);
    s_Needed = NULL;
    s_NoteData = s_NoteRaw = s_ListRaw = NULL;
    memset(&s_Local.Note, 0, sizeof(s_Local.Note));
    s_Local.News[0] = 0;
}

static char *Twice(const char *data, size_t size)
{
    char *copy = malloc(size + 1);
    if (copy)
        memcpy(copy, data, size);
    return copy;
}

/* Which files of the update this PC needs */
static void Count(void)
{
    UINT i;
    memset(s_Local.PartBytes, 0, sizeof(s_Local.PartBytes));
    memset(s_Local.PartFiles, 0, sizeof(s_Local.PartFiles));
    for (i = 0; i < s_List.Count && !s_Stop; i++)
    {
        const PU_ENTRY *entry = &s_List.Entries[i];
        if (entry->What == PU_PUT || entry->What == PU_DROP)
        {
            s_Needed[i] = IsNeeded(entry, s_Root);
            if (!s_Needed[i])
                continue;
            s_Local.PartBytes[entry->Part] += entry->Packed;
        }
        s_Local.PartFiles[entry->Part]++;
    }
}

/* Takes over a signed text and a list, from the net or from the folder of an update that is ready */
static PE_ERROR Take(char *note, size_t notesize, char *list, size_t listsize)
{
    PE_ERROR error;
    size_t length;

    s_NoteData = note;
    s_NoteRaw = Twice(note, notesize);
    s_NoteSize = notesize;
    error = s_NoteRaw ? OpenNote(note, notesize, "system", &s_Local.Note) : PE_DISK;
    if (error)
    {
        free(list);
        return error;
    }
    length = min(strlen(s_Local.Note.News), sizeof(s_Local.News) - 1);
    memcpy(s_Local.News, s_Local.Note.News, length);
    s_Local.News[length] = 0;
    if (!list)
        return PE_NONE;
    s_ListRaw = list;
    s_ListSize = listsize;
    error = ReadPackedList(list, listsize, &s_Local.Note, &s_List);
    if (error)
        return error;
    s_Needed = calloc(s_List.Count + 1, 1);
    return s_Needed ? PE_NONE : PE_DISK;
}

static void Look(void)
{
    WCHAR url[600];
    char *note, *list;
    size_t notesize, listsize;
    PE_ERROR error;
    LONG before = s_Local.State;

    if (!HasKey())
    {
        /* Whatever came back, it couldn't be believed: don't even ask */
        Set(before, PE_NO_KEY);
        return;
    }
    Forget();
    Set(PS_LOOKING, PE_NONE);
    Net_Url(NULL, "update.txt", url);
    error = Net_GetSmall(url, PU_MAX_NOTE, &note, &notesize, &s_Stop);
    if (error == PE_NO_FILE && !_wcsnicmp(url, L"http", 4))
    {
        /* The server is there and has no update yet, like after the very first release */
        Log(L"Looked: no update there yet");
        Set(PS_NOTHING, PE_NONE);
        return;
    }
    if (!error)
        error = Take(note, notesize, NULL, 0);
    if (!error)
    {
        Log(L"Looked: the newest one is %S, this is " TEXT(PAWOS_VERSION_STR), s_Local.Note.Version);
        /* Never an older one, also if it is signed: it could have holes that are closed by now */
        if (!pu_newer(s_Local.Note.Version, PAWOS_VERSION_STR))
        {
            Set(PS_NOTHING, PE_NONE);
            return;
        }
        Net_Url(s_Local.Note.Where, s_Local.Note.List.Name, url);
        error = Net_GetSmall(url, (size_t)s_Local.Note.List.Size, &list, &listsize, &s_Stop);
        if (!error)
        {
            char *again = Twice(s_NoteRaw, s_NoteSize);
            size_t size = s_NoteSize;
            Forget();
            error = again ? Take(again, size, list, listsize) : PE_DISK;
        }
        if (!error)
        {
            Count();
            Set(PS_FOUND, PE_NONE);
            return;
        }
    }
    Log(L"Looking failed: %d", error);
    Forget();
    Set(before == PS_TRYING ? PS_TRYING : PS_IDLE, error);
}

/***** downloading *****/

typedef struct
{
    UINT Index;                 /* the entry whose bytes come now */
    UINT End;                   /* the first one after this piece */
    ULONGLONG At;               /* place in the pack */
    PU_UNPACK *Unpack;
    HANDLE File;
    WCHAR Path[MAX_PATH];
    PE_ERROR Error;
} PIECE;

static int ToFile(void *context, const void *data, size_t size)
{
    DWORD done;
    return WriteFile(((PIECE *)context)->File, data, (DWORD)size, &done, NULL) && done == size;
}

/* Closes the file that is being written and says if it is what it should be */
static BOOL EndFile(PIECE *piece, const PU_ENTRY *entry)
{
    PU_SHA sha;
    BOOL good;
    if (!piece->Unpack)
        return TRUE;
    good = !pu_unpack_end(piece->Unpack, &sha) && entry && !memcmp(&sha, &entry->Sha, sizeof(sha));
    piece->Unpack = NULL;
    CloseHandle(piece->File);
    if (!good)
        DeleteFileW(piece->Path);
    return good;
}

static int ToFiles(void *context, const void *data, size_t size)
{
    PIECE *piece = context;
    const BYTE *bytes = data;

    while (size && piece->Index < piece->End)
    {
        const PU_ENTRY *entry = &s_List.Entries[piece->Index];
        size_t use;
        if (s_Needed[piece->Index] != 1 || entry->What != PU_PUT || piece->At >= entry->Offset + entry->Packed)
        {
            piece->Index++;
            continue;
        }
        if (piece->At < entry->Offset)
        {
            /* something in between that this PC doesn't need */
            use = (size_t)min(entry->Offset - piece->At, size);
            bytes += use;
            size -= use;
            piece->At += use;
            continue;
        }
        if (!piece->Unpack)
        {
            StagePath(s_Root, s_Local.Note.Version, piece->Index, piece->Path);
            piece->File = CreateFileW(piece->Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
            if (piece->File == INVALID_HANDLE_VALUE)
            {
                piece->Error = PE_DISK;
                return 0;
            }
            piece->Unpack = pu_unpack_begin(entry->Size, ToFile, piece);
            if (!piece->Unpack)
            {
                CloseHandle(piece->File);
                piece->Error = PE_DISK;
                return 0;
            }
        }
        use = (size_t)min(entry->Offset + entry->Packed - piece->At, size);
        {
            PU_STATUS status = pu_unpack_add(piece->Unpack, bytes, use);
            if (status)
            {
                piece->Error = status == PU_DAMAGED ? PE_DAMAGED : PE_DISK;
                return 0;
            }
        }
        bytes += use;
        size -= use;
        piece->At += use;
        s_Local.Done += use;
        if (piece->At == entry->Offset + entry->Packed)
        {
            if (!EndFile(piece, entry))
            {
                piece->Error = PE_DAMAGED;
                return 0;
            }
            s_Needed[piece->Index] = 2;                 /* here now */
            piece->Index++;
        }
    }
    Publish();
    return !s_Stop;
}

static BOOL MakeStage(void)
{
    WCHAR path[MAX_PATH], windows[MAX_PATH];
    GetWindowsDirectoryW(windows, _countof(windows));
    StringCchPrintfW(path, _countof(path), L"%s\\UpdateFiles", windows);
    CreateDirectoryW(path, NULL);
    StringCchCatW(path, _countof(path), L"\\");
    StringCchPrintfW(path + wcslen(path), 40, L"%S", s_Local.Note.Version);
    return CreateDirectoryW(path, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
}

static PE_ERROR Get(void)
{
    enum { GAP = 65536, MOST = 32 << 20 };
    WCHAR url[600], path[MAX_PATH], windows[MAX_PATH];
    ULARGE_INTEGER room;
    ULONGLONG unpacked = 0;
    PE_ERROR error = PE_NONE;
    UINT i, tries = 0;

    if (!s_Local.CanInstall)
        return PE_BROKEN;
    s_Local.Done = s_Local.Total = 0;
    GetWindowsDirectoryW(windows, _countof(windows));
    if (!MakeStage())
        return PE_DISK;
    for (i = 0; i < s_List.Count; i++)
    {
        const PU_ENTRY *entry = &s_List.Entries[i];
        PU_SHA sha;
        if (entry->What != PU_PUT || !s_Needed[i])
            continue;
        s_Needed[i] = 3;                                /* the user doesn't want it */
        if (!IsWanted(&s_Local.Note, entry))
            continue;
        s_Needed[i] = 1;
        StagePath(s_Root, s_Local.Note.Version, i, path);
        if (HashFile(path, &sha) && !memcmp(&sha, &entry->Sha, sizeof(sha)))
        {
            s_Needed[i] = 2;                            /* from a try that was cut off */
            continue;
        }
        s_Local.Total += entry->Packed;
        unpacked += entry->Size;
    }
    Set(PS_GETTING, PE_NONE);
    if (GetDiskFreeSpaceExW(windows, &room, NULL, NULL) && room.QuadPart < unpacked + (300u << 20))
    {
        Log(L"%I64u MB needed, %I64u MB free", (unpacked >> 20) + 300, room.QuadPart >> 20);
        return PE_NO_ROOM;
    }

    Net_Url(s_Local.Note.Where, s_Local.Note.Pack.Name, url);
    for (i = 0; i < s_List.Count && !s_Stop; )
    {
        const PU_ENTRY *entry = &s_List.Entries[i], *next;
        ULONGLONG start = entry->Offset, end = entry->Offset + entry->Packed;
        PIECE piece = { 0 };
        UINT last;

        if (entry->What != PU_PUT || s_Needed[i] != 1)
        {
            i++;
            continue;
        }
        /* neighbours come together */
        for (last = i + 1; last < s_List.Count; last++)
        {
            next = &s_List.Entries[last];
            if (next->What != PU_PUT || s_Needed[last] != 1)
                continue;
            if (next->Offset < end || next->Offset - end > GAP || next->Offset + next->Packed - start > MOST)
                break;
            end = next->Offset + next->Packed;
        }
        piece.Index = i;
        piece.End = last;
        piece.At = start;
        error = Net_Get(url, start, end - start, ToFiles, &piece, &s_Stop);
        EndFile(&piece, NULL);
        if (piece.Error)
            error = piece.Error;
        if (error == PE_DISK || s_Stop)
            break;
        if (error && ++tries >= 5)
            break;
        if (error)
        {
            /* goes on with the first file that is still missing */
            Log(L"A piece didn't arrive (%d), try %u", error, tries);
            if (WaitForSingleObject(s_Quit, 3000 * tries) == WAIT_OBJECT_0)
                break;
            s_Local.Done = 0;
            for (last = 0; last < s_List.Count; last++)
            {
                next = &s_List.Entries[last];
                if (next->What == PU_PUT && s_Needed[last] == 2)
                    s_Local.Done += next->Packed;
            }
            s_Local.Done = min(s_Local.Done, s_Local.Total);
            error = PE_NONE;
            continue;
        }
        tries = 0;
        i = last;
    }
    if (s_Stop)
        return PE_NONE;
    if (error)
        return error;

    /* These two last. Everything gets checked against them once more before it goes in. */
    StageFile(s_Root, s_Local.Note.Version, L"list", path);
    if (!SaveFile(path, s_ListRaw, s_ListSize))
        return PE_DISK;
    StageFile(s_Root, s_Local.Note.Version, L"note", path);
    if (!SaveFile(path, s_NoteRaw, s_NoteSize))
        return PE_DISK;
    {
        WCHAR version[24];
        StringCchPrintfW(version, _countof(version), L"%S", s_Local.Note.Version);
        WriteText(L"Ready", version);
        WriteText(L"Failed", NULL);
    }
    Log(L"PawOS %S is downloaded and checked", s_Local.Note.Version);
    return PE_NONE;
}

/* An update that was downloaded before the last start */
static BOOL TakeReady(void)
{
    WCHAR version[24], path[MAX_PATH];
    char name[24];
    char *note, *list;
    size_t notesize, listsize;
    PE_ERROR error;

    if (!ReadText(L"Ready", version, _countof(version)) || !version[0])
        return FALSE;
    StringCchPrintfA(name, sizeof(name), "%S", version);
    if (pu_newer(name, PAWOS_VERSION_STR))
    {
        StageFile(s_Root, name, L"note", path);
        note = LoadFile(path, PU_MAX_NOTE, &notesize);
        StageFile(s_Root, name, L"list", path);
        list = LoadFile(path, PU_MAX_LIST, &listsize);
        if (note && list)
        {
            error = Take(note, notesize, list, listsize);
            if (!error && !strcmp(s_Local.Note.Version, name))
                return TRUE;
            Forget();
        }
        else
        {
            free(note);
            free(list);
        }
    }
    Log(L"What was ready (%s) isn't any more", version);
    WriteText(L"Ready", NULL);
    if (ReadNumberValue(L"Armed", 0) == 1)
        WriteNumberValue(L"Armed", 0);
    return FALSE;
}

/* What is in it for the window, without reading every file of the PC again: whatever got downloaded was needed */
static void CountReady(void)
{
    WCHAR path[MAX_PATH];
    UINT i;

    for (i = 0; i < s_List.Count; i++)
    {
        const PU_ENTRY *entry = &s_List.Entries[i];
        if (entry->What == PU_PUT)
        {
            StagePath(s_Root, s_Local.Note.Version, i, path);
            if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
                continue;
            s_Local.PartBytes[entry->Part] += entry->Packed;
        }
        else if (entry->What == PU_DROP)
            continue;
        s_Local.PartFiles[entry->Part]++;
    }
}

/***** was that a good start? *****/

static BOOL ExplorerRuns(void)
{
    PROCESSENTRY32W entry = { sizeof(entry) };
    HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    BOOL found = FALSE, more;
    if (list == INVALID_HANDLE_VALUE)
        return FALSE;
    for (more = Process32FirstW(list, &entry); more && !found; more = Process32NextW(list, &entry))
        found = !_wcsicmp(entry.szExeFile, L"explorer.exe");
    CloseHandle(list);
    return found;
}

/* What was downloaded for this version, or for one that never went in. How to take this one off stays. */
static void ThrowOut(void)
{
    WCHAR windows[MAX_PATH], path[MAX_PATH];
    WIN32_FIND_DATAW data;
    HANDLE find;

    GetWindowsDirectoryW(windows, _countof(windows));
    StringCchPrintfW(path, _countof(path), L"%s\\UpdateFiles\\*", windows);
    find = FindFirstFileW(path, &data);
    if (find == INVALID_HANDLE_VALUE)
        return;
    do
    {
        /* Folders of a version begin with a number, and nothing else is ours to delete */
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || data.cFileName[0] < L'0' || data.cFileName[0] > L'9')
            continue;
        StringCchPrintfW(path, _countof(path), L"%s\\UpdateFiles\\%s", windows, data.cFileName);
        DeleteTree(path);
    }
    while (FindNextFileW(find, &data));
    FindClose(find);
}

/* One device that has no driver. PawOS looks once, and after that it leaves such a device alone for good. */
static BOOL TryDevice(HKEY enumKey, LPWSTR id, BOOL (WINAPI *install)(HWND, HINSTANCE, LPCWSTR, INT))
{
    DWORD flags = 0, size = sizeof(flags), type, left;
    BOOL good = FALSE;
    DEVINST device;
    HKEY key;

    if (RegOpenKeyExW(enumKey, id, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &key))
        return FALSE;
    if (RegQueryValueExW(key, L"Service", NULL, NULL, NULL, NULL) == ERROR_FILE_NOT_FOUND &&
        !RegQueryValueExW(key, L"ConfigFlags", NULL, &type, (BYTE *)&flags, &size) && type == REG_DWORD &&
        (flags & CONFIGFLAG_FAILEDINSTALL) && !(flags & CONFIGFLAG_DISABLED) &&
        CM_Locate_DevNodeW(&device, id, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS)
    {
        left = flags & ~CONFIGFLAG_FAILEDINSTALL;
        RegSetValueExW(key, L"ConfigFlags", 0, REG_DWORD, (BYTE *)&left, sizeof(left));
        install(NULL, NULL, id, SW_HIDE);
        good = !RegQueryValueExW(key, L"Service", NULL, NULL, NULL, NULL);
        /* Still nothing: as before, or the next start would ask the user for a driver */
        if (!good)
            RegSetValueExW(key, L"ConfigFlags", 0, REG_DWORD, (BYTE *)&flags, sizeof(flags));
    }
    RegCloseKey(key);
    return good;
}

/* An update can bring a driver for something that had none. Nothing else would try again. */
static void TryDevices(void)
{
    WCHAR bus[128], device[256], instance[256], id[700];
    HMODULE newdev = LoadLibraryW(L"newdev.dll");
    BOOL (WINAPI *install)(HWND, HINSTANCE, LPCWSTR, INT) = newdev ? (void *)GetProcAddress(newdev, "DevInstallW") : NULL;
    HKEY enumKey, busKey, deviceKey;
    DWORD i, j, k, size;

    if (install && !RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Enum", 0, KEY_READ, &enumKey))
    {
        for (i = 0; size = _countof(bus), !RegEnumKeyExW(enumKey, i, bus, &size, NULL, NULL, NULL, NULL); i++)
        {
            if (RegOpenKeyExW(enumKey, bus, 0, KEY_READ, &busKey))
                continue;
            for (j = 0; size = _countof(device), !RegEnumKeyExW(busKey, j, device, &size, NULL, NULL, NULL, NULL); j++)
            {
                if (RegOpenKeyExW(busKey, device, 0, KEY_READ, &deviceKey))
                    continue;
                for (k = 0; size = _countof(instance), !RegEnumKeyExW(deviceKey, k, instance, &size, NULL, NULL, NULL, NULL); k++)
                {
                    StringCchPrintfW(id, _countof(id), L"%s\\%s\\%s", bus, device, instance);
                    if (TryDevice(enumKey, id, install))
                        Log(L"%s\\%s has a driver now", bus, device);
                }
                RegCloseKey(deviceKey);
            }
            RegCloseKey(busKey);
        }
        RegCloseKey(enumKey);
    }
    if (newdev)
        FreeLibrary(newdev);
}

static void Finish(void)
{
    TREES trees;
    WCHAR root[8];

    StringCchPrintfW(root, _countof(root), L"%s\\", s_Root);
    if (!Trees_Get(&trees))
        return;
    if (trees.Subvolume != trees.Default && Tracks_Switch(root))
    {
        Log(L"The new PawOS runs, but it can't be made the usual one. The next start is the old one again.");
        return;
    }
    Trees_SetTry(root, 0);
    WriteNumberValue(L"New", 0);
    ThrowOut();
    Log(L"A good start. PawOS " TEXT(PAWOS_VERSION_STR) L" stays.");
    if (!s_Down)
        TryDevices();
}

/* Is somebody logged on who should have the usual desktop? */
static BOOL WantsDesktop(void)
{
    WCHAR shell[MAX_PATH] = L"", name[128];
    DWORD size = sizeof(shell) - sizeof(WCHAR), i;
    HKEY key;

    if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon", 0, KEY_QUERY_VALUE, &key))
    {
        RegQueryValueExW(key, L"Shell", NULL, NULL, (BYTE *)shell, &size);
        RegCloseKey(key);
    }
    if (_wcsnicmp(shell, L"explorer", 8))
        return FALSE;
    for (i = 0; !RegEnumKeyW(HKEY_USERS, i, name, _countof(name)); i++)
    {
        if (!wcsncmp(name, L"S-1-5-21-", 9))
            return TRUE;
    }
    return FALSE;
}

/* Good: the desktop has been there for 20 seconds, or nobody logged on for 3 minutes and nothing broke */
static void Judge(void)
{
    UINT idle = 0, missing = 0, seen = 0;
    s_Local.State = PS_TRYING;
    Publish();
    while (seen < 20 && idle < 180)
    {
        BOOL quit = WaitForSingleObject(s_Quit, 2000) == WAIT_OBJECT_0;
        seen = ExplorerRuns() ? seen + 2 : 0;
        if (!seen && WantsDesktop())
            missing += 2;
        else if (!seen)
            idle += 2;
        if (missing >= 300)
        {
            Log(L"Somebody is logged on, and there is no desktop. The next start is the PawOS from before.");
            return;
        }
        if (!quit)
            continue;
        /* switched off early, but by somebody who could. Without a desktop the old one is the better bet. */
        if (s_Down && seen >= 2)
            break;
        Log(L"Too short to tell if this start was a good one");
        return;
    }
    Finish();
}

static void AfterStart(void)
{
    WCHAR version[24];
    WCHAR root[8];

    if (ReadNumberValue(L"New", 0))
    {
        Judge();
        s_Local.State = PS_IDLE;
        return;
    }
    if (ReadText(L"Trying", version, _countof(version)))
    {
        /* This is the old one, and it only gets to run when the new one didn't make it */
        Log(L"PawOS %s didn't start well, so this is the one from before", version);
        StringCchPrintfW(root, _countof(root), L"%s\\", s_Root);
        Trees_SetTry(root, 0);
        WriteText(L"Failed", version);
        WriteText(L"Trying", NULL);
        /* Not offered again as if nothing had happened. Whoever looks and wants it still can, most of it is here already. */
        WriteText(L"Ready", NULL);
    }
}

/***** *****/

static void Report(DWORD state)
{
    s_Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    s_Status.dwCurrentState = state;
    s_Status.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    s_Status.dwWaitHint = 10000;
    SetServiceStatus(s_Handle, &s_Status);
}

static void WINAPI Control(DWORD control)
{
    switch (control)
    {
        case SERVICE_CONTROL_SHUTDOWN:
            s_Down = 1;
            /* fall through */
        case SERVICE_CONTROL_STOP:
            Report(SERVICE_STOP_PENDING);
            s_Stop = 1;                     /* a download goes on where it was next time */
            SetEvent(s_Quit);
            return;
        case ASK_LOOK:
            s_WantLook = 1;
            break;
        case ASK_GET:
            s_WantGet = 1;
            break;
        case ASK_STOP:
            s_Stop = 1;
            break;
    }
    s_Stay = 1;
    SetEvent(s_Ask);
    Report(s_Status.dwCurrentState);
}

static void WINAPI Main(DWORD argc, LPWSTR *argv)
{
    HANDLE wait[2];
    WCHAR windows[MAX_PATH];
    PE_ERROR error;

    s_Quit = CreateEventW(NULL, TRUE, FALSE, NULL);
    s_Ask = CreateEventW(NULL, FALSE, FALSE, NULL);
    s_Handle = RegisterServiceCtrlHandlerW(SERVICE_NAME, Control);
    if (!s_Handle)
        return;
    GetWindowsDirectoryW(windows, _countof(windows));
    s_Root[0] = windows[0];
    WantPrivileges();
    s_Local.CanInstall = Tracks_Init() && Tracks_CanSwitch() && Trees_CanTry();
    MakeShared();
    Report(SERVICE_RUNNING);
    AfterStart();
    if (TakeReady())
    {
        CountReady();
        s_Local.State = PS_READY;
    }
    Publish();

    wait[0] = s_Quit;
    wait[1] = s_Ask;
    for (;;)
    {
        DWORD result = WaitForMultipleObjects(2, wait, FALSE, 3 * 60 * 1000);
        if (result == WAIT_OBJECT_0)
            break;
        if (result == WAIT_TIMEOUT)
        {
            if (!InterlockedExchange(&s_Stay, 0))
                break;
            continue;
        }
        if (InterlockedExchange(&s_WantLook, 0))
        {
            s_Stop = 0;
            Look();
        }
        if (InterlockedExchange(&s_WantGet, 0))
        {
            s_Stop = 0;
            if (s_Local.State == PS_FOUND)
            {
                error = Get();
                if (error)
                    Log(L"Downloading failed: %d", error);
                else if (!s_Stop && ReadNumberValue(L"ArmWhenReady", 0))
                    WriteNumberValue(L"Armed", 1);
                WriteNumberValue(L"ArmWhenReady", 0);
                Set(!error && !s_Stop ? PS_READY : PS_FOUND, error);
            }
        }
    }
    Report(SERVICE_STOPPED);
}

int Service_Run(void)
{
    static WCHAR Name[] = SERVICE_NAME;
    SERVICE_TABLE_ENTRYW table[] = { { Name, Main }, { NULL, NULL } };
    return StartServiceCtrlDispatcherW(table) ? 0 : 1;
}

/***** lists for Paw Guard: pawupdate /lists *****/

typedef struct { HANDLE File; PU_HASHER *Hasher; ULONGLONG Left; } SAVE;

static int ToChecked(void *context, const void *data, size_t size)
{
    SAVE *save = context;
    DWORD done;
    if (size > save->Left)
        return 0;
    save->Left -= size;
    pu_hash_add(save->Hasher, data, size);
    return WriteFile(save->File, data, (DWORD)size, &done, NULL) && done == size;
}

static PE_ERROR GetChecked(const PU_NOTE *note, const PU_FILE *file, LPCWSTR path)
{
    SAVE save = { CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL), pu_hash_begin(), file->Size };
    WCHAR url[600];
    PE_ERROR error;
    PU_SHA sha;

    if (save.File == INVALID_HANDLE_VALUE || !save.Hasher)
    {
        pu_hash_end(save.Hasher, NULL);
        return PE_DISK;
    }
    Net_Url(note->Where, file->Name, url);
    error = Net_Get(url, 0, 0, ToChecked, &save, NULL);
    pu_hash_end(save.Hasher, &sha);
    if (!FlushFileBuffers(save.File) && !error)
        error = PE_DISK;
    CloseHandle(save.File);
    if (!error && (save.Left || memcmp(&sha, &file->Sha, sizeof(sha))))
        error = PE_DAMAGED;
    return error;
}

/*
 * Gets the newest signed set, if there is a newer one than HKLM\SOFTWARE\Rune Paw\PawOS\Lists "Number". "Folder" there
 * always names a complete and checked one, and only changes when the next is complete.
 * Returns 0: "Folder" is the newest one. Otherwise a PE_ERROR, and "Folder" is as it was.
 */
int Lists_Run(void)
{
    static const WCHAR Key[] = L"SOFTWARE\\Rune Paw\\PawOS\\Lists";
    static PU_NOTE note;
    WCHAR url[600], folder[MAX_PATH], path[MAX_PATH], old[MAX_PATH] = L"";
    DWORD number = 0, size = sizeof(number), i;
    char *data;
    size_t length;
    PE_ERROR error;
    HKEY key;

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, Key, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &key, NULL))
        return PE_DISK;
    RegQueryValueExW(key, L"Number", NULL, NULL, (BYTE *)&number, &size);
    size = sizeof(old) - sizeof(WCHAR);
    if (RegQueryValueExW(key, L"Folder", NULL, NULL, (BYTE *)old, &size) || GetFileAttributesW(old) == INVALID_FILE_ATTRIBUTES)
        number = 0;

    Net_Url("lists", "lists.txt", url);
    error = Net_GetSmall(url, PU_MAX_NOTE, &data, &length, NULL);
    if (!error)
        error = OpenNote(data, length, "lists", &note);
    if (!error && note.Number > number)
    {
        GetWindowsDirectoryW(folder, _countof(folder));
        StringCchCatW(folder, _countof(folder), L"\\PawGuard");
        CreateDirectoryW(folder, NULL);
        StringCchCatW(folder, _countof(folder), L"\\lists");
        CreateDirectoryW(folder, NULL);
        StringCchPrintfW(path, _countof(path), L"%s\\%lu", folder, note.Number);
        StringCchCopyW(folder, _countof(folder), path);
        CreateDirectoryW(folder, NULL);
        for (i = 0; !error && i < note.FileCount; i++)
        {
            StringCchPrintfW(path, _countof(path), L"%s\\%S", folder, note.Files[i].Name);
            error = GetChecked(&note, &note.Files[i], path);
        }
        if (!error)
        {
            RegSetValueExW(key, L"Folder", 0, REG_SZ, (BYTE *)folder, (DWORD)(wcslen(folder) + 1) * sizeof(WCHAR));
            RegSetValueExW(key, L"Number", 0, REG_DWORD, (BYTE *)&note.Number, sizeof(DWORD));
            RegFlushKey(key);
        }
        else
            DeleteTree(folder);
        Log(L"Lists %lu: %d", note.Number, error);
    }
    RegCloseKey(key);
    free(data);
    return error;
}
