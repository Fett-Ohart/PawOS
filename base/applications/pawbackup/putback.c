/*
 * PROJECT:     PawOS Backup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Writes files from the backup back, and compares them
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "win.h"
#include <stdlib.h>

#define PATH_ROOM       32700
#define SECURITY_PARTS  (OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION)
/* The others say how a file is stored, not what the person chose */
#define ATTRIBUTES      (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE | \
                         FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED)

typedef struct
{
    PB_REPO *Repo;
    const PB_DAY *Day;
    JOB *Job;
    HANDLE Root;
    WCHAR *Path;                /* below Root, PATH_ROOM */
    ULONG Chars;
    BYTE *Data, *Other;
    BOOL Whole;                 /* a whole drive with everybody's rights. Otherwise the files get the rights of the folder they go to. */
} PUT;

static void Skip(PUT *put, LPCWSTR why, PB_STATUS status)
{
    put->Job->Skipped++;
    put->Path[put->Chars] = 0;
    if (put->Job->Skipped == 1)
        StringCchCopyNW(put->Job->FirstSkipped, _countof(put->Job->FirstSkipped), put->Path, _countof(put->Job->FirstSkipped) - 1);
    if (put->Job->Skipped <= 200)
        Say(L"%.700s: %s (%d)", put->Path, why, status);
}

static NTSTATUS Create(PUT *put, ULONG chars, ACCESS_MASK access, ULONG how, ULONG options, HANDLE *file)
{
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING name;
    IO_STATUS_BLOCK iosb;

    name.Buffer = put->Path;
    name.Length = name.MaximumLength = (USHORT)(chars * sizeof(WCHAR));
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, put->Root, NULL);
    return NtCreateFile(file, access | SYNCHRONIZE, &attributes, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, how,
                        options | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT | FILE_OPEN_REPARSE_POINT, NULL, 0);
}

/* PB_IO and friends are the backup's, *nt is the drive's */
static PB_STATUS WriteContent(PUT *put, HANDLE file, const uint8_t *ids, uint32_t count, NTSTATUS *nt)
{
    IO_STATUS_BLOCK iosb;
    LARGE_INTEGER offset;
    uint32_t i, size;
    PB_STATUS status;
    PB_ID id;

    offset.QuadPart = 0;
    *nt = STATUS_SUCCESS;
    for (i = 0; i < count; i++)
    {
        if (put->Job->Stop)
            return PB_CANCELED;
        memcpy(id.b, ids + i * PB_ID_SIZE, PB_ID_SIZE);
        status = pb_get(put->Repo, &id, put->Data, PB_MAX_CHUNK, &size);
        if (status)
            return status;
        *nt = NtWriteFile(file, NULL, NULL, NULL, &iosb, put->Data, size, &offset, NULL);
        if (!NT_SUCCESS(*nt))
            return PB_OK;
        offset.QuadPart += size;
        put->Job->Bytes += size;
    }
    return PB_OK;
}

static void SetTimes(HANDLE file, const PB_ENTRY *entry)
{
    FILE_BASIC_INFORMATION basic;
    IO_STATUS_BLOCK iosb;

    basic.CreationTime.QuadPart = entry->Created;
    basic.LastWriteTime.QuadPart = entry->Written;
    basic.LastAccessTime.QuadPart = entry->Written;
    basic.ChangeTime.QuadPart = entry->Changed;
    basic.FileAttributes = entry->Attributes & ATTRIBUTES;
    if (!basic.FileAttributes)
        basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    NtSetInformationFile(file, &iosb, &basic, sizeof(basic), FileBasicInformation);
}

static NTSTATUS SetSecurity(HANDLE file, const PB_ENTRY *entry)
{
    NTSTATUS nt;
    void *copy;

    if (!entry->SecuritySize)
        return STATUS_SUCCESS;
    copy = malloc(entry->SecuritySize);         /* it wants to be aligned */
    if (!copy)
        return STATUS_NO_MEMORY;
    memcpy(copy, entry->Security, entry->SecuritySize);
    nt = RtlValidRelativeSecurityDescriptor(copy, entry->SecuritySize, 0) ?
         NtSetSecurityObject(file, SECURITY_PARTS, copy) : STATUS_INVALID_SECURITY_DESCR;
    free(copy);
    return nt;
}

/* Trouble with one file is noted and the rest goes on, a full drive ends it all */
static PB_STATUS Trouble(PUT *put, LPCWSTR what, NTSTATUS nt)
{
    if (nt == STATUS_DISK_FULL)
        return PB_FULL;
    if (nt == STATUS_NO_MEMORY || nt == STATUS_INSUFFICIENT_RESOURCES)
        return PB_NOMEM;
    Skip(put, what, (PB_STATUS)nt);
    return PB_OK;
}

static PB_STATUS PutFile(PUT *put, const PB_ENTRY *entry)
{
    ACCESS_MASK rights = put->Whole ? WRITE_DAC | WRITE_OWNER : 0;
    BOOL folder = entry->Type == PB_FOLDER || entry->Type == PB_REPARSE_FOLDER;
    ULONG chars = put->Chars, i;
    IO_STATUS_BLOCK iosb;
    PB_STATUS status;
    HANDLE file, stream;
    NTSTATUS nt;

    nt = Create(put, chars, rights | DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | (folder ? FILE_LIST_DIRECTORY | FILE_WRITE_DATA : FILE_WRITE_DATA),
                folder ? FILE_OPEN_IF : FILE_OVERWRITE_IF, folder ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE, &file);
    if (!NT_SUCCESS(nt))
        return Trouble(put, L"could not be made", nt);

    status = PB_OK;
    if (entry->Type == PB_FILE)
        status = WriteContent(put, file, entry->Ids, entry->IdCount, &nt);
    else if (entry->Type != PB_FOLDER)
        nt = NtFsControlFile(file, NULL, NULL, NULL, &iosb, FSCTL_SET_REPARSE_POINT, (void *)entry->Extra, entry->ExtraSize, NULL, 0);
    if (status == PB_NOT_FOUND || status == PB_DAMAGED || status == PB_IO || !NT_SUCCESS(nt))
    {
        /* Better no file than one that looks fine and isn't */
        FILE_DISPOSITION_INFORMATION disposition = { TRUE };
        NtSetInformationFile(file, &iosb, &disposition, sizeof(disposition), FileDispositionInformation);
        CloseHandle(file);
        if (NT_SUCCESS(nt))
        {
            Skip(put, L"damaged in the backup", status);
            return PB_OK;
        }
        return Trouble(put, L"could not be written", nt);
    }

    for (i = 0; !status && i < entry->StreamCount; i++)
    {
        const PB_STREAM *in = &entry->Streams[i];
        if (chars + in->NameChars >= PATH_ROOM)
            continue;
        memcpy(put->Path + chars, in->Name, in->NameChars * sizeof(WCHAR));
        nt = Create(put, chars + in->NameChars, FILE_WRITE_DATA, FILE_OVERWRITE_IF, 0, &stream);
        if (NT_SUCCESS(nt))
        {
            status = WriteContent(put, stream, in->Ids, in->IdCount, &nt);
            CloseHandle(stream);
            if (status == PB_NOT_FOUND || status == PB_DAMAGED || status == PB_IO)
            {
                Skip(put, L"stream damaged in the backup", status);
                status = PB_OK;
            }
        }
        if (!status && !NT_SUCCESS(nt))
            status = Trouble(put, L"stream could not be written", nt);
    }
    put->Chars = chars;

    /* folders get theirs at the very end, when nothing is written into them any more */
    if (!status && entry->Type != PB_FOLDER)
    {
        if (put->Whole)
        {
            nt = SetSecurity(file, entry);
            if (!NT_SUCCESS(nt))
                status = Trouble(put, L"rights", nt);
        }
        SetTimes(file, entry);
    }
    CloseHandle(file);
    return status;
}

/* Another name for a file that is there already */
static PB_STATUS PutLink(PUT *put, const PB_ENTRY *entry)
{
    FILE_LINK_INFORMATION *link;
    ULONG size = offsetof(FILE_LINK_INFORMATION, FileName) + put->Chars * sizeof(WCHAR);
    IO_STATUS_BLOCK iosb;
    PB_STATUS status;
    WCHAR *other;
    HANDLE file;
    NTSTATUS nt;

    other = malloc(entry->ExtraSize + sizeof(WCHAR));
    link = calloc(1, size + sizeof(WCHAR));
    if (!other || !link)
    {
        free(other);
        free(link);
        return PB_NOMEM;
    }
    memcpy(other, entry->Extra, entry->ExtraSize);
    status = OpenAt(put->Root, other, entry->ExtraSize / sizeof(WCHAR), FILE_WRITE_ATTRIBUTES, 0, &file);
    if (status)
        Skip(put, L"the file behind this name is missing", status);
    else
    {
        link->ReplaceIfExists = TRUE;
        link->RootDirectory = put->Root;
        link->FileNameLength = put->Chars * sizeof(WCHAR);
        memcpy(link->FileName, put->Path, link->FileNameLength);
        nt = NtSetInformationFile(file, &iosb, link, size, FileLinkInformation);
        if (!NT_SUCCESS(nt))
            Skip(put, L"second name", (PB_STATUS)nt);
        SetTimes(file, entry);
        CloseHandle(file);
    }
    free(other);
    free(link);
    return PB_OK;
}

static BOOL Begin(PUT *put, PB_REPO *repo, const PB_DAY *day, LPCWSTR folder, ACCESS_MASK more, JOB *job)
{
    memset(put, 0, sizeof(*put));
    put->Repo = repo;
    put->Day = day;
    put->Job = job;
    put->Path = malloc((PATH_ROOM + 1) * sizeof(WCHAR));
    put->Data = malloc(PB_MAX_CHUNK);
    put->Root = CreateFileW(folder, FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE | more,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (put->Root == INVALID_HANDLE_VALUE)
        put->Root = NULL;
    return put->Path && put->Data && put->Root;
}

static void End(PUT *put)
{
    if (put->Root)
        CloseHandle(put->Root);
    free(put->Path);
    free(put->Data);
    free(put->Other);
}

static PB_STATUS OpenEntry(PUT *put, ACCESS_MASK access, HANDLE *file)
{
    return OpenAt(put->Root, put->Path, put->Chars, access, 0, file);
}

PB_STATUS PutBackTree(PB_REPO *repo, const PB_DAY *day, LPCWSTR folder, JOB *job)
{
    PB_READER *reader = NULL;
    PB_ENTRY *entry = malloc(sizeof(*entry));
    PB_STATUS status = PB_OK;
    int pass;
    PUT put;

    if (!Begin(&put, repo, day, folder, FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY, job) || !entry)
        status = put.Root ? PB_NOMEM : PB_NOT_FOUND;
    put.Whole = TRUE;
    job->Total = (uint64_t)day->Files + day->Folders;
    job->Done = 0;
    /* Second round: rights and times of the folders. Writing into them would have changed the times. */
    for (pass = 0; !status && pass < 2; pass++)
    {
        reader = pb_reader_new(repo, day);
        if (!reader)
            status = PB_NOMEM;
        while (!status)
        {
            status = pb_reader_next(reader, entry);
            if (status)
                break;
            if (job->Stop)
            {
                status = PB_CANCELED;
                break;
            }
            if (entry->PathChars >= PATH_ROOM)
            {
                put.Chars = 0;
                if (!pass)
                    Skip(&put, L"a path that is too long", PB_NOT_FOUND);
                job->Done += !pass;
                continue;
            }
            put.Chars = entry->PathChars;
            memcpy(put.Path, entry->Path, entry->PathChars * sizeof(WCHAR));
            if (pass)
            {
                HANDLE handle;
                NTSTATUS nt;
                if (entry->Type != PB_FOLDER || OpenEntry(&put, WRITE_DAC | WRITE_OWNER | FILE_WRITE_ATTRIBUTES, &handle))
                    continue;
                nt = SetSecurity(handle, entry);
                if (!NT_SUCCESS(nt))
                    Skip(&put, L"rights", (PB_STATUS)nt);
                SetTimes(handle, entry);
                CloseHandle(handle);
                continue;
            }
            job->Done++;
            if (!put.Chars)
                continue;
            status = entry->Type == PB_HARDLINK ? PutLink(&put, entry) : PutFile(&put, entry);
        }
        if (status == PB_END)
            status = PB_OK;
        pb_reader_free(reader);
        /* All of the list, or it doesn't count */
        if (!status && !pass && job->Done != job->Total)
        {
            Say(L"The list has %I64u things and should have %I64u", job->Done, job->Total);
            status = PB_DAMAGED;
        }
    }
    End(&put);
    free(entry);
    return status;
}

/* The entry with that path, for a second name whose content is with another one */
static PB_STATUS PutContentOf(PUT *put, const uint8_t *path, uint32_t chars)
{
    PB_READER *reader = pb_reader_new(put->Repo, put->Day);
    PB_ENTRY *entry = malloc(sizeof(*entry));
    PB_STATUS status = PB_NOMEM;

    if (reader && entry)
    {
        while (!(status = pb_reader_next(reader, entry)))
        {
            if (entry->PathChars == chars && !memcmp(entry->Path, path, chars * sizeof(WCHAR)))
            {
                status = PutFile(put, entry);
                break;
            }
        }
    }
    pb_reader_free(reader);
    free(entry);
    return status;
}

PB_STATUS PutBackOne(PB_REPO *repo, const PB_DAY *day, LPCWSTR path, LPCWSTR into, JOB *job)
{
    PB_READER *reader = NULL;
    PB_ENTRY *entry = malloc(sizeof(*entry));
    ULONG length = (ULONG)wcslen(path), namechars, i, n;
    WCHAR *spoken = NULL, *name = NULL;
    BOOL found = FALSE;
    PB_STATUS status = PB_OK;
    LPCWSTR base, dot;
    PUT put;

    if (!Begin(&put, repo, day, into, FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY, job) || !entry)
        status = put.Root ? PB_NOMEM : PB_NOT_FOUND;
    if (!status)
    {
        spoken = malloc((PATH_ROOM + 1) * sizeof(WCHAR));
        name = malloc((length + 20) * sizeof(WCHAR));
        reader = pb_reader_new(repo, day);
        if (!spoken || !name || !reader)
            status = PB_NOMEM;
    }
    if (!status)
    {
        /* Never over a file that is there: "letter (2).txt" */
        base = wcsrchr(path, L'\\') ? wcsrchr(path, L'\\') + 1 : path;
        dot = wcsrchr(base, L'.');
        if (!dot || dot == base)
            dot = base + wcslen(base);
        StringCchCopyW(name, length + 20, base);
        for (n = 2; n < 1000; n++)
        {
            HANDLE there;
            if (OpenAt(put.Root, name, (ULONG)wcslen(name), FILE_READ_ATTRIBUTES, 0, &there))
                break;
            CloseHandle(there);
            StringCchPrintfW(name, length + 20, L"%.*s (%lu)%s", (int)(dot - base), base, n, dot);
        }
        namechars = (ULONG)wcslen(name);
    }
    while (!status)
    {
        status = pb_reader_next(reader, entry);
        if (status)
            break;
        if (job->Stop)
        {
            status = PB_CANCELED;
            break;
        }
        if (entry->PathChars < length || entry->PathChars >= PATH_ROOM - 20)
            continue;
        memcpy(spoken, entry->Path, entry->PathChars * sizeof(WCHAR));
        spoken[entry->PathChars] = 0;
        if (_wcsnicmp(spoken, path, length) || (spoken[length] && spoken[length] != L'\\'))
        {
            if (found)
                break;                  /* everything in a folder comes right behind it */
            continue;
        }
        found = TRUE;
        memcpy(put.Path, name, namechars * sizeof(WCHAR));
        i = entry->PathChars - length;
        memcpy(put.Path + namechars, spoken + length, i * sizeof(WCHAR));
        put.Chars = namechars + i;
        job->Done++;
        status = entry->Type == PB_HARDLINK ? PutContentOf(&put, entry->Extra, entry->ExtraSize / sizeof(WCHAR)) : PutFile(&put, entry);
    }
    if (status == PB_END && found)
        status = PB_OK;
    else if (status == PB_END)
        status = PB_NOT_FOUND;
    pb_reader_free(reader);
    End(&put);
    free(entry);
    free(spoken);
    free(name);
    return status;
}

/***** comparing *****/

static BOOL SameContent(PUT *put, HANDLE file, const uint8_t *ids, uint32_t count, uint64_t size)
{
    IO_STATUS_BLOCK iosb;
    LARGE_INTEGER offset;
    uint32_t i, part;
    PB_ID id;
    NTSTATUS nt;

    offset.QuadPart = 0;
    for (i = 0; i < count; i++)
    {
        memcpy(id.b, ids + i * PB_ID_SIZE, PB_ID_SIZE);
        if (pb_get(put->Repo, &id, put->Data, PB_MAX_CHUNK, &part))
            return FALSE;
        nt = NtReadFile(file, NULL, NULL, NULL, &iosb, put->Other, part, &offset, NULL);
        if (!NT_SUCCESS(nt) || iosb.Information != part || memcmp(put->Data, put->Other, part))
            return FALSE;
        offset.QuadPart += part;
    }
    if ((uint64_t)offset.QuadPart != size)
        return FALSE;
    /* and nothing behind it */
    nt = NtReadFile(file, NULL, NULL, NULL, &iosb, put->Other, 1, &offset, NULL);
    return nt == STATUS_END_OF_FILE || (NT_SUCCESS(nt) && !iosb.Information);
}

static LPCWSTR Different(PUT *put, const PB_ENTRY *entry)
{
    BOOL folder = entry->Type == PB_FOLDER || entry->Type == PB_REPARSE_FOLDER;
    ULONG chars = put->Chars, needed, i;
    FILE_BASIC_INFORMATION basic;
    IO_STATUS_BLOCK iosb;
    LPCWSTR what = NULL;
    HANDLE file, stream;

    if (OpenEntry(put, FILE_READ_ATTRIBUTES | READ_CONTROL | (folder ? 0 : FILE_READ_DATA), &file))
        return L"is missing";
    if (!NT_SUCCESS(NtQueryInformationFile(file, &iosb, &basic, sizeof(basic), FileBasicInformation)))
        what = L"can't be asked";
    else if (!(basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != !folder)
        what = L"is another kind of thing";
    else if (entry->PathChars && ((basic.FileAttributes ^ entry->Attributes) & ATTRIBUTES))
        what = L"has other attributes";
    else if (entry->PathChars && entry->Type != PB_HARDLINK &&
             ((uint64_t)basic.LastWriteTime.QuadPart != entry->Written || (uint64_t)basic.CreationTime.QuadPart != entry->Created))
        what = L"has another time";
    else if (entry->Type == PB_FILE && !SameContent(put, file, entry->Ids, entry->IdCount, entry->Size))
        what = L"has other content";
    else if (entry->Type == PB_REPARSE_FILE || entry->Type == PB_REPARSE_FOLDER)
    {
        if (!NT_SUCCESS(NtFsControlFile(file, NULL, NULL, NULL, &iosb, FSCTL_GET_REPARSE_POINT, NULL, 0, put->Other, 65536)) ||
            iosb.Information != entry->ExtraSize || memcmp(put->Other, entry->Extra, entry->ExtraSize))
            what = L"points somewhere else";
    }
    if (!what && entry->SecuritySize)
    {
        if (!NT_SUCCESS(NtQuerySecurityObject(file, SECURITY_PARTS, put->Other, 65536, &needed)) ||
            RtlLengthSecurityDescriptor(put->Other) != entry->SecuritySize || memcmp(put->Other, entry->Security, entry->SecuritySize))
            what = L"has other rights";
    }
    for (i = 0; !what && i < entry->StreamCount; i++)
    {
        const PB_STREAM *in = &entry->Streams[i];
        memcpy(put->Path + chars, in->Name, in->NameChars * sizeof(WCHAR));
        if (OpenAt(put->Root, put->Path, chars + in->NameChars, FILE_READ_DATA, 0, &stream))
            what = L"lost a stream";
        else
        {
            if (!SameContent(put, stream, in->Ids, in->IdCount, in->Size))
                what = L"has another stream";
            CloseHandle(stream);
        }
    }
    CloseHandle(file);
    return what;
}

PB_STATUS CompareTree(PB_REPO *repo, const PB_DAY *day, LPCWSTR folder, UINT *different, JOB *job)
{
    PB_READER *reader = NULL;
    PB_ENTRY *entry = malloc(sizeof(*entry));
    PB_STATUS status = PB_OK;
    PB_DAY count;
    uint64_t compared = 0;
    LPCWSTR what;
    PUT put;

    *different = 0;
    job->Done = 0;
    if (!Begin(&put, repo, day, folder, 0, job) || !entry)
        status = put.Root ? PB_NOMEM : PB_NOT_FOUND;
    if (!status)
    {
        put.Other = malloc(PB_MAX_CHUNK);
        reader = pb_reader_new(repo, day);
        if (!put.Other || !reader)
            status = PB_NOMEM;
    }
    while (!status && !(status = pb_reader_next(reader, entry)))
    {
        job->Done++;
        if (entry->PathChars >= PATH_ROOM - 300)
        {
            ++*different;
            continue;
        }
        put.Chars = entry->PathChars;
        memcpy(put.Path, entry->Path, put.Chars * sizeof(WCHAR));
        what = Different(&put, entry);
        if (what)
        {
            put.Path[entry->PathChars] = 0;
            if (++*different <= 100)
                Say(L"%.700s %s", put.Path, what);
        }
    }
    if (status == PB_END)
        status = PB_OK;
    pb_reader_free(reader);
    End(&put);
    free(entry);
    compared = job->Done;
    if (!status && compared != (uint64_t)day->Files + day->Folders)
        status = PB_DAMAGED;
    if (!status)
    {
        /* what is there and shouldn't be. The top folder itself isn't counted here. */
        memset(&count, 0, sizeof(count));
        status = CountTree(folder, &count, job);
        if (!status && (count.Files != day->Files || count.Folders + 1 != day->Folders))
        {
            Say(L"%lu files and %lu folders are there, the day has %lu and %lu", count.Files, count.Folders + 1, day->Files, day->Folders);
            ++*different;
        }
    }
    job->Done = compared;
    return status;
}
