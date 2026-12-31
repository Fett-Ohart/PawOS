/*
 * PROJECT:     PawOS Backup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads a track and puts everything into the backup that isn't there yet
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "win.h"
#include <stdlib.h>

/* FileIdBothDirectoryInformation, which our user mode headers leave out */
typedef struct
{
    ULONG NextEntryOffset;
    ULONG FileIndex;
    LARGE_INTEGER CreationTime;
    LARGE_INTEGER LastAccessTime;
    LARGE_INTEGER LastWriteTime;
    LARGE_INTEGER ChangeTime;
    LARGE_INTEGER EndOfFile;
    LARGE_INTEGER AllocationSize;
    ULONG FileAttributes;
    ULONG FileNameLength;
    ULONG EaSize;
    CCHAR ShortNameLength;
    WCHAR ShortName[12];
    LARGE_INTEGER FileId;
    WCHAR FileName[ANYSIZE_ARRAY];
} BOTH_INFO;

#define PATH_ROOM   32700
#define SECTOR      4096
#define READ_ROOM   (2 * PB_MAX_CHUNK + SECTOR)     /* a round number of sectors, for reading without the system's memory */
#define BIG_FILE    131072
#define ID_MASK     0xffffffffffull     /* the rest says which tree a file is in, and every track is another one */

typedef struct
{
    PB_REPO *Repo;                      /* NULL: only count */
    PB_WRITER *Writer;
    PB_DAY *Day;
    JOB *Job;
    HANDLE Root;
    WCHAR *Path;
    ULONG PathChars;

    PB_READER *Before;                  /* the list of the day before, in the same order */
    PB_ENTRY Old;
    BOOL HasOld;

    PB_ENTRY New;
    BYTE *Data;                         /* READ_ROOM */
    uint8_t *Ids;                       /* of the file and all its streams, one behind the other */
    uint32_t IdCount, IdRoom;
    BYTE *Security;
    BYTE *Extra;
    BYTE *Streams;

    struct { uint64_t Id; WCHAR *Path; ULONG Chars; } *Links;
    uint32_t LinkCount, LinkRoom;
} SAVE;

#define SECURITY_ROOM   65536
#define EXTRA_ROOM      MAXIMUM_REPARSE_DATA_BUFFER_SIZE
#define STREAMS_ROOM    65536

static void Skip(SAVE *save, LPCWSTR why)
{
    save->Job->Skipped++;
    save->Day->Skipped++;
    save->Path[save->PathChars] = 0;
    if (save->Job->Skipped == 1)
        StringCchCopyNW(save->Job->FirstSkipped, _countof(save->Job->FirstSkipped), save->Path, _countof(save->Job->FirstSkipped) - 1);
    if (save->Job->Skipped <= 50)
        Say(L"Not saved: %.700s (%s)", save->Path, why);
}

static BOOL HasSlash(const WCHAR *path, ULONG chars)
{
    while (chars--)
        if (path[chars] == L'\\')
            return TRUE;
    return FALSE;
}

/* Not worth saving, made again by itself. Whole parts of the path only. */
static BOOL IsJunk(SAVE *save, ULONG chars)
{
    static const LPCWSTR Top[] = { L"$Tracks", L"$Root", L"System Volume Information", L"pagefile.sys", L"hiberfil.sys", L"swapfile.sys" };
    const WCHAR *path = save->Path;
    WCHAR windows[MAX_PATH];
    UINT i;

    if (!HasSlash(path, chars))
    {
        for (i = 0; i < _countof(Top); i++)
            if (wcslen(Top[i]) == chars && !_wcsnicmp(Top[i], path, chars))
                return TRUE;
        return FALSE;
    }
    GetWindowsDirectoryW(windows, _countof(windows));
    /* what's in the folders for temporary files, the folders stay */
    for (i = 0; i + 6 < chars; i++)
        if (path[i] == L'\\' && !_wcsnicmp(path + i, L"\\Temp\\", 6))
        {
            ULONG start = i;
            while (start && path[start - 1] != L'\\')
                start--;
            /* ...\Local Settings\Temp, and Temp of the Windows folder, which is at the top */
            if ((i - start == 14 && !_wcsnicmp(path + start, L"Local Settings", 14)) || (start == 0 && i == wcslen(windows + 3) && !_wcsnicmp(path, windows + 3, i)))
                return TRUE;
        }
    return FALSE;
}

static BOOL HasEnding(const WCHAR *name, ULONG chars, const WCHAR *endings)
{
    ULONG dot = chars, length;

    while (dot && name[dot - 1] != L'.')
        dot--;
    if (!dot)
        return FALSE;
    length = chars - dot;
    for (; *endings; endings += wcslen(endings) + 1)
        if (wcslen(endings) == length && !_wcsnicmp(endings, name + dot, length))
            return TRUE;
    return FALSE;
}

static void CountFile(SAVE *save, uint64_t size)
{
    static const WCHAR Photos[] = L"jpg\0jpeg\0png\0gif\0bmp\0webp\0heic\0tif\0tiff\0raw\0cr2\0nef\0dng\0";
    static const WCHAR Documents[] = L"doc\0docx\0odt\0rtf\0txt\0pdf\0xls\0xlsx\0ods\0csv\0ppt\0pptx\0odp\0md\0";
    static const WCHAR Programs[] = L"exe\0";
    const WCHAR *path = save->Path;
    ULONG chars = save->PathChars;
    WCHAR windows[MAX_PATH];
    size_t length;

    save->Day->Files++;
    save->Day->Bytes += size;
    save->Job->Done++;
    save->Job->Bytes += size;

    /* PawOS brings pictures and texts of its own. People ask how many of THEIRS are safe. */
    GetWindowsDirectoryW(windows, _countof(windows));
    length = wcslen(windows + 3);
    if (chars > length && !_wcsnicmp(path, windows + 3, length) && path[length] == L'\\')
        return;
    if (HasEnding(path, chars, Photos))
        save->Day->Photos++;
    else if (HasEnding(path, chars, Documents))
        save->Day->Documents++;
    else if (HasEnding(path, chars, Programs))
        save->Day->Programs++;
}

static PB_STATUS AddId(SAVE *save, const PB_ID *id)
{
    if (save->IdCount == save->IdRoom)
    {
        uint32_t room = save->IdRoom ? save->IdRoom * 2 : 256;
        uint8_t *bigger = realloc(save->Ids, room * PB_ID_SIZE);
        if (!bigger)
            return PB_NOMEM;
        save->Ids = bigger;
        save->IdRoom = room;
    }
    memcpy(save->Ids + save->IdCount++ * PB_ID_SIZE, id->b, PB_ID_SIZE);
    return PB_OK;
}

/* From the start to the end of an open file. *trouble: the file can't be read, the backup is fine */
static PB_STATUS SaveContent(SAVE *save, HANDLE file, uint64_t *size, BOOL *trouble)
{
    IO_STATUS_BLOCK iosb;
    LARGE_INTEGER offset;
    ULONG have = 0, at = 0, cut, want;
    BOOL end = FALSE;
    PB_STATUS status;
    NTSTATUS nt;
    PB_ID id;

    offset.QuadPart = 0;
    *size = 0;
    for (;;)
    {
        while (!end && have - at < PB_MAX_CHUNK)
        {
            /* The rest goes to the front, so that it ends at a whole sector: the next read starts there */
            ULONG left = have - at, front = (SECTOR - left % SECTOR) % SECTOR;
            if (at != front)
                memmove(save->Data + front, save->Data + at, left);
            at = front;
            have = front + left;
            want = READ_ROOM - have;
            nt = NtReadFile(file, NULL, NULL, NULL, &iosb, save->Data + have, want, &offset, NULL);
            if (nt == STATUS_END_OF_FILE || (NT_SUCCESS(nt) && !iosb.Information))
                end = TRUE;
            else if (!NT_SUCCESS(nt))
            {
                *trouble = TRUE;
                return PB_OK;
            }
            else
            {
                have += (ULONG)iosb.Information;
                offset.QuadPart += iosb.Information;
                end = iosb.Information < want;
            }
        }
        if (have == at)
            return PB_OK;
        if (save->Job->Stop)
            return PB_CANCELED;
        cut = pb_cut(save->Data + at, have - at);
        status = pb_put(save->Repo, save->Data + at, cut, &id);
        if (!status)
            status = AddId(save, &id);
        if (status)
            return status;
        at += cut;
        *size += cut;
    }
}

/* The parts of a file that hide behind its name, like where a download came from */
static PB_STATUS SaveStreams(SAVE *save, HANDLE file)
{
    IO_STATUS_BLOCK iosb;
    FILE_STREAM_INFORMATION *info = (FILE_STREAM_INFORMATION *)save->Streams;
    PB_ENTRY *entry = &save->New;
    PB_STATUS status;

    if (!NT_SUCCESS(NtQueryInformationFile(file, &iosb, save->Streams, STREAMS_ROOM, FileStreamInformation)) || !iosb.Information)
        return PB_OK;
    for (;; info = (FILE_STREAM_INFORMATION *)((BYTE *)info + info->NextEntryOffset))
    {
        ULONG chars = info->StreamNameLength / sizeof(WCHAR);
        if (chars && !(chars >= 2 && info->StreamName[0] == L':' && info->StreamName[1] == L':'))
        {
            HANDLE stream;
            if (entry->StreamCount == PB_MAX_STREAMS || save->PathChars + chars >= PATH_ROOM)
            {
                Skip(save, L"too many streams");
                return PB_OK;
            }
            memcpy(save->Path + save->PathChars, info->StreamName, chars * sizeof(WCHAR));
            status = OpenAt(save->Root, save->Path, save->PathChars + chars, FILE_READ_DATA, 0, &stream);
            if (status)
                Skip(save, L"stream");
            else
            {
                PB_STREAM *out = &entry->Streams[entry->StreamCount];
                uint32_t before = save->IdCount;
                BOOL trouble = FALSE;

                status = SaveContent(save, stream, &out->Size, &trouble);
                CloseHandle(stream);
                if (status)
                    return status;
                if (trouble)
                {
                    save->IdCount = before;
                    Skip(save, L"stream");
                }
                else
                {
                    out->Name = (const uint8_t *)info->StreamName;
                    out->NameChars = chars;
                    out->IdCount = save->IdCount - before;
                    entry->StreamCount++;
                }
            }
        }
        if (!info->NextEntryOffset)
            return PB_OK;
    }
}

/* A second name for a file that was saved already */
static BOOL FindLink(SAVE *save, uint64_t id)
{
    uint32_t i;

    for (i = 0; i < save->LinkCount; i++)
    {
        if (save->Links[i].Id == id)
        {
            save->New.Type = PB_HARDLINK;
            save->New.Extra = (const uint8_t *)save->Links[i].Path;
            save->New.ExtraSize = save->Links[i].Chars * sizeof(WCHAR);
            return TRUE;
        }
    }
    return FALSE;
}

static PB_STATUS RememberLink(SAVE *save, uint64_t id)
{
    if (save->LinkCount == save->LinkRoom)
    {
        uint32_t room = save->LinkRoom ? save->LinkRoom * 2 : 64;
        void *bigger = realloc(save->Links, room * sizeof(*save->Links));
        if (!bigger)
            return PB_NOMEM;
        save->Links = bigger;
        save->LinkRoom = room;
    }
    save->Links[save->LinkCount].Path = malloc(save->PathChars * sizeof(WCHAR));
    if (!save->Links[save->LinkCount].Path)
        return PB_NOMEM;
    memcpy(save->Links[save->LinkCount].Path, save->Path, save->PathChars * sizeof(WCHAR));
    save->Links[save->LinkCount].Chars = save->PathChars;
    save->Links[save->LinkCount++].Id = id;
    return PB_OK;
}

/* Goes forward in the list of the day before. It must be on the same path, or there is nothing about it. */
static PB_STATUS FindOld(SAVE *save, BOOL *found)
{
    int order = -1;

    *found = FALSE;
    while (save->Before)
    {
        if (save->HasOld)
        {
            order = pb_path_compare(save->Old.Path, save->Old.PathChars, (const uint8_t *)save->Path, save->PathChars);
            if (order >= 0)
                break;
        }
        save->HasOld = pb_reader_next(save->Before, &save->Old) == PB_OK;
        if (!save->HasOld)
        {
            /* the end, or it can't be read. Then everything is read from the files again, that's all. */
            pb_reader_free(save->Before);
            save->Before = NULL;
        }
    }
    *found = save->HasOld && order == 0;
    return PB_OK;
}

static BOOL HasAll(SAVE *save, const PB_ENTRY *entry)
{
    uint32_t i, j;
    PB_ID id;

    for (i = 0; i < entry->IdCount; i++)
    {
        memcpy(id.b, entry->Ids + i * PB_ID_SIZE, PB_ID_SIZE);
        if (!pb_has(save->Repo, &id))
            return FALSE;
    }
    for (j = 0; j < entry->StreamCount; j++)
        for (i = 0; i < entry->Streams[j].IdCount; i++)
        {
            memcpy(id.b, entry->Streams[j].Ids + i * PB_ID_SIZE, PB_ID_SIZE);
            if (!pb_has(save->Repo, &id))
                return FALSE;
        }
    return TRUE;
}

/* save->Path is the thing, info says what the folder knows about it */
static PB_STATUS SaveThing(SAVE *save, const BOTH_INFO *info)
{
    BOOL isfolder = !!(info->FileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    BOOL reparse = !!(info->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
    PB_ENTRY *entry = &save->New;
    IO_STATUS_BLOCK iosb;
    FILE_STANDARD_INFORMATION standard;
    HANDLE file;
    ULONG needed, access, i;
    uint32_t links = 0;
    uint8_t *ids;
    uint64_t size = 0;
    BOOL found, trouble = FALSE;
    PB_STATUS status;

    if (isfolder)
        save->Day->Folders++;
    else
        CountFile(save, info->EndOfFile.QuadPart);
    if (!save->Repo)
        return PB_OK;

    status = FindOld(save, &found);
    if (status)
        return status;
    /* The change time moves with anything that is done to a file, its rights too, and programs don't set it.
     * Files with several names are looked at again, the other names can be new. */
    if (found && save->Old.Changed == (uint64_t)info->ChangeTime.QuadPart && save->Old.Written == (uint64_t)info->LastWriteTime.QuadPart &&
        save->Old.Created == (uint64_t)info->CreationTime.QuadPart && save->Old.FileId == (info->FileId.QuadPart & ID_MASK) &&
        save->Old.Attributes == info->FileAttributes &&
        ((save->Old.Type == PB_FILE && !isfolder && !reparse && save->Old.Size == (uint64_t)info->EndOfFile.QuadPart && !save->Old.ExtraSize) ||
         (save->Old.Type == PB_FOLDER && isfolder && !reparse)) && HasAll(save, &save->Old))
    {
        return pb_writer_add(save->Writer, &save->Old);
    }

    memset(entry, 0, offsetof(PB_ENTRY, Streams));
    save->IdCount = 0;
    entry->Attributes = info->FileAttributes;
    entry->Created = info->CreationTime.QuadPart;
    entry->Written = info->LastWriteTime.QuadPart;
    entry->Changed = info->ChangeTime.QuadPart;
    entry->FileId = info->FileId.QuadPart & ID_MASK;
    entry->Path = (const uint8_t *)save->Path;
    entry->PathChars = save->PathChars;
    entry->Type = reparse ? (isfolder ? PB_REPARSE_FOLDER : PB_REPARSE_FILE) : isfolder ? PB_FOLDER : PB_FILE;

    access = FILE_READ_ATTRIBUTES | READ_CONTROL | (isfolder ? 0 : FILE_READ_DATA);
    /* Big files past the memory of the system: it is better kept for what the person is doing */
    status = OpenAt(save->Root, save->Path, save->PathChars, access,
                    !isfolder && !reparse && info->EndOfFile.QuadPart >= BIG_FILE ? FILE_NO_INTERMEDIATE_BUFFERING : 0, &file);
    if (status)
    {
        Skip(save, L"can't be opened");
        --*(isfolder ? &save->Day->Folders : &save->Day->Files);   /* it isn't in the list */
        return PB_OK;
    }

    if (NT_SUCCESS(NtQuerySecurityObject(file, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                         save->Security, SECURITY_ROOM, &needed)))
    {
        entry->Security = save->Security;
        entry->SecuritySize = RtlLengthSecurityDescriptor(save->Security);     /* "needed" can be the whole buffer */
    }

    if (reparse)
    {
        if (NT_SUCCESS(NtFsControlFile(file, NULL, NULL, NULL, &iosb, FSCTL_GET_REPARSE_POINT, NULL, 0, save->Extra, EXTRA_ROOM)))
        {
            entry->Extra = save->Extra;
            entry->ExtraSize = (uint32_t)iosb.Information;
        }
        else
            trouble = TRUE;
    }
    else if (!isfolder)
    {
        if (NT_SUCCESS(NtQueryInformationFile(file, &iosb, &standard, sizeof(standard), FileStandardInformation)))
            links = standard.NumberOfLinks;
        if (links > 1 && FindLink(save, entry->FileId))
        {
            CloseHandle(file);
            return pb_writer_add(save->Writer, entry);
        }
        status = SaveContent(save, file, &size, &trouble);
        entry->Size = size;
        entry->IdCount = save->IdCount;
        if (!status && !trouble && links > 1)
        {
            entry->Extra = (const uint8_t *)&links;
            entry->ExtraSize = sizeof(links);
            status = RememberLink(save, entry->FileId);
        }
    }
    if (!status && !trouble)
        status = SaveStreams(save, file);
    CloseHandle(file);
    if (status)
        return status;
    if (trouble)
    {
        Skip(save, L"can't be read");
        --*(isfolder ? &save->Day->Folders : &save->Day->Files);   /* it isn't in the list */
        return PB_OK;
    }
    /* the array may have moved while it grew */
    ids = save->Ids;
    entry->Ids = ids;
    ids += entry->IdCount * PB_ID_SIZE;
    for (i = 0; i < entry->StreamCount; i++)
    {
        entry->Streams[i].Ids = ids;
        ids += entry->Streams[i].IdCount * PB_ID_SIZE;
    }
    return pb_writer_add(save->Writer, entry);
}

/* The same order as pb_path_compare */
static int ByName(const void *a, const void *b)
{
    const BOTH_INFO *x = *(BOTH_INFO * const *)a, *y = *(BOTH_INFO * const *)b;
    return pb_path_compare((const uint8_t *)x->FileName, x->FileNameLength / sizeof(WCHAR),
                           (const uint8_t *)y->FileName, y->FileNameLength / sizeof(WCHAR));
}

/* Everything in the folder save->Path, sorted. *memory and *sorted have to be freed. */
static PB_STATUS ReadFolder(SAVE *save, BYTE **memory, BOTH_INFO ***sorted, ULONG *count)
{
    ULONG size = 0, room = 65536 * 2, i = 0;
    BYTE *data = malloc(room), *bigger;
    IO_STATUS_BLOCK iosb;
    ULONG last = 0;
    BOOL first = TRUE;
    HANDLE folder;
    PB_STATUS status;
    NTSTATUS nt;

    *memory = NULL;
    *sorted = NULL;
    *count = 0;
    if (!data)
        return PB_NOMEM;
    status = OpenAt(save->Root, save->Path, save->PathChars, FILE_LIST_DIRECTORY, FILE_DIRECTORY_FILE, &folder);
    if (status)
    {
        free(data);
        return status;
    }
    for (;;)
    {
        BOTH_INFO *info;

        if (room - size < 65536)
        {
            bigger = realloc(data, room *= 2);
            if (!bigger)
            {
                status = PB_NOMEM;
                break;
            }
            data = bigger;
        }
        nt = NtQueryDirectoryFile(folder, NULL, NULL, NULL, &iosb, data + size, 65536, FileIdBothDirectoryInformation, FALSE, NULL, first);
        if (nt == STATUS_NO_MORE_FILES || nt == STATUS_NO_SUCH_FILE)
            break;
        if (!NT_SUCCESS(nt))
        {
            status = FromNt(nt);
            break;
        }
        if (!first)
            ((BOTH_INFO *)(data + last))->NextEntryOffset = size - last;     /* one long chain */
        first = FALSE;
        for (last = size; ; last += info->NextEntryOffset)
        {
            info = (BOTH_INFO *)(data + last);
            i++;
            if (!info->NextEntryOffset)
                break;
        }
        size = (size + (ULONG)iosb.Information + 7) & ~7u;
    }
    CloseHandle(folder);
    if (!status && i)
    {
        BOTH_INFO *info = (BOTH_INFO *)data;
        *sorted = malloc(i * sizeof(**sorted));
        if (!*sorted)
            status = PB_NOMEM;
        else
        {
            for (;;)
            {
                ULONG length = info->FileNameLength / sizeof(WCHAR);
                if (!(length == 1 && info->FileName[0] == L'.') && !(length == 2 && info->FileName[0] == L'.' && info->FileName[1] == L'.'))
                    (*sorted)[(*count)++] = info;
                if (!info->NextEntryOffset)
                    break;
                info = (BOTH_INFO *)((BYTE *)info + info->NextEntryOffset);
            }
            qsort(*sorted, *count, sizeof(**sorted), ByName);
        }
    }
    if (status)
        free(data);
    else
        *memory = data;
    return status;
}

static PB_STATUS SaveFolder(SAVE *save)
{
    BOTH_INFO **sorted;
    BYTE *memory;
    ULONG count, i, chars = save->PathChars;
    PB_STATUS status = ReadFolder(save, &memory, &sorted, &count);

    if (status == PB_NOMEM)
        return status;
    if (status && !save->PathChars)
        return status;                  /* not even the top: that is no backup */
    if (status)
    {
        Skip(save, L"folder can't be read");
        return PB_OK;
    }
    for (i = 0; !status && i < count; i++)
    {
        const BOTH_INFO *info = sorted[i];
        ULONG length = info->FileNameLength / sizeof(WCHAR);

        if (save->Job->Stop)
        {
            status = PB_CANCELED;
            break;
        }
        save->PathChars = chars;
        if (chars + length + 300 >= PATH_ROOM)
        {
            Skip(save, L"the path is too long");
            continue;
        }
        if (chars)
            save->Path[save->PathChars++] = L'\\';
        memcpy(save->Path + save->PathChars, info->FileName, info->FileNameLength);
        save->PathChars += length;
        if (IsJunk(save, save->PathChars))
            continue;
        status = SaveThing(save, info);
        if (!status && (info->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(info->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            status = SaveFolder(save);
    }
    save->PathChars = chars;
    free(memory);
    free(sorted);
    return status;
}

static PB_STATUS Walk(PB_REPO *repo, LPCWSTR folder, PB_DAY *day, const PB_DAY *previous, JOB *job)
{
    SAVE *save = calloc(1, sizeof(*save));
    BOTH_INFO top;
    FILE_BASIC_INFORMATION basic;
    FILE_INTERNAL_INFORMATION internal;
    IO_STATUS_BLOCK iosb;
    PB_STATUS status = PB_OK;
    uint32_t i;

    if (!save)
        return PB_NOMEM;
    save->Repo = repo;
    save->Day = day;
    save->Job = job;
    save->Path = malloc((PATH_ROOM + 1) * sizeof(WCHAR));
    if (repo)
    {
        save->Data = VirtualAlloc(NULL, READ_ROOM, MEM_COMMIT, PAGE_READWRITE);
        save->Security = malloc(SECURITY_ROOM);
        save->Extra = malloc(EXTRA_ROOM);
        save->Streams = malloc(STREAMS_ROOM);
        save->Writer = pb_writer_new(repo);
        if (previous)
            save->Before = pb_reader_new(repo, previous);
    }
    if (!save->Path || (repo && (!save->Data || !save->Security || !save->Extra || !save->Streams || !save->Writer)))
        status = PB_NOMEM;
    if (!status)
    {
        save->Root = CreateFileW(folder, FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        if (save->Root == INVALID_HANDLE_VALUE)
        {
            save->Root = NULL;
            status = PB_NOT_FOUND;
        }
    }
    if (!status && repo)
    {
        /* the top of the drive has rights and times too. Its path is empty. */
        memset(&top, 0, sizeof(top));
        if (NT_SUCCESS(NtQueryInformationFile(save->Root, &iosb, &basic, sizeof(basic), FileBasicInformation)) &&
            NT_SUCCESS(NtQueryInformationFile(save->Root, &iosb, &internal, sizeof(internal), FileInternalInformation)))
        {
            top.FileAttributes = (basic.FileAttributes & ~FILE_ATTRIBUTE_READONLY) | FILE_ATTRIBUTE_DIRECTORY;
            top.CreationTime = basic.CreationTime;
            top.LastWriteTime = basic.LastWriteTime;
            top.ChangeTime = basic.ChangeTime;
            top.FileId = internal.IndexNumber;
            status = SaveThing(save, &top);
        }
    }
    if (!status)
        status = SaveFolder(save);
    if (repo && save->Writer)
    {
        if (!status)
            status = pb_writer_end(save->Writer, day);
        else
            pb_writer_free(save->Writer);
    }

    if (save->Root)
        CloseHandle(save->Root);
    pb_reader_free(save->Before);
    for (i = 0; i < save->LinkCount; i++)
        free(save->Links[i].Path);
    free(save->Links);
    free(save->Path);
    if (save->Data)
        VirtualFree(save->Data, 0, MEM_RELEASE);
    free(save->Ids);
    free(save->Security);
    free(save->Extra);
    free(save->Streams);
    free(save);
    return status;
}

PB_STATUS SaveTree(PB_REPO *repo, LPCWSTR folder, PB_DAY *day, const PB_DAY *previous, JOB *job)
{
    return Walk(repo, folder, day, previous, job);
}

PB_STATUS CountTree(LPCWSTR folder, PB_DAY *day, JOB *job)
{
    return Walk(NULL, folder, day, NULL, job);
}
