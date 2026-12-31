/*
 * PROJECT:     PawOS Backup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Files on the backup disk
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "win.h"
#include <ntsecapi.h>
#include <stdlib.h>

#define DIRECT_SIZE     (1u << 20)      /* for reading around the memory of the system */
#define DIRECT_ALIGN    4096u

struct OS_FILE
{
    HANDLE Handle;
    BYTE *Direct;                       /* NULL if it reads the usual way */
    uint64_t DirectAt;
    DWORD DirectSize;
    BOOL Writing;                       /* Direct is what waits to be written at DirectAt */
};

static BOOL to_wide(const char *path, WCHAR *wide, int room)
{
    WCHAR *p;
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, room))
        return FALSE;
    for (p = wide; *p; p++)
        if (*p == L'/')
            *p = L'\\';
    return TRUE;
}

static PB_STATUS why(void)
{
    DWORD error = GetLastError();
    switch (error)
    {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
            return PB_NOT_FOUND;
        case ERROR_DISK_FULL:
        case ERROR_HANDLE_DISK_FULL:
            return PB_FULL;
        case ERROR_SHARING_VIOLATION:
        case ERROR_LOCK_VIOLATION:
            return PB_BUSY;
        case ERROR_NOT_ENOUGH_MEMORY:
        case ERROR_OUTOFMEMORY:
        case ERROR_NO_SYSTEM_RESOURCES:
            return PB_NOMEM;
        default:
            Say(L"The backup disk says no: error %lu", error);
            return PB_IO;
    }
}

static PB_STATUS open_file(const char *path, DWORD access, DWORD share, DWORD how, DWORD flags, OS_FILE **result)
{
    WCHAR wide[1300];
    OS_FILE *file;
    HANDLE handle;

    *result = NULL;
    if (!to_wide(path, wide, _countof(wide)))
        return PB_IO;
    handle = CreateFileW(wide, access, share, NULL, how, flags, NULL);
    if (handle == INVALID_HANDLE_VALUE)
        return why();
    file = calloc(1, sizeof(*file));
    if (!file)
    {
        CloseHandle(handle);
        return PB_NOMEM;
    }
    file->Handle = handle;
    *result = file;
    return PB_OK;
}

/* Big files go to the disk directly. Through the memory of the system they would push out what programs need,
 * and everything is read back from the disk anyway. */
PB_STATUS os_create(const char *path, OS_FILE **file)
{
    PB_STATUS status = open_file(path, GENERIC_READ | GENERIC_WRITE, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_NO_BUFFERING, file);
    if (status)
        return status;
    (*file)->Direct = VirtualAlloc(NULL, DIRECT_SIZE, MEM_COMMIT, PAGE_READWRITE);
    (*file)->Writing = TRUE;
    if ((*file)->Direct)
        return PB_OK;
    os_close(*file);
    *file = NULL;
    return PB_NOMEM;
}

PB_STATUS os_open(const char *path, int fromdisk, OS_FILE **file)
{
    PB_STATUS status;

    if (fromdisk)
    {
        status = open_file(path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, file);
        if (!status)
        {
            (*file)->Direct = VirtualAlloc(NULL, DIRECT_SIZE, MEM_COMMIT, PAGE_READWRITE);
            if ((*file)->Direct)
                return PB_OK;
            os_close(*file);
        }
    }
    return open_file(path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, file);
}

PB_STATUS os_lock(const char *path, OS_FILE **file)
{
    /* The empty file stays. If it went away each time, the next one could come while it is still going. */
    return open_file(path, GENERIC_READ | GENERIC_WRITE, 0, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN, file);
}

static PB_STATUS write_out(OS_FILE *file)
{
    DWORD size = (file->DirectSize + DIRECT_ALIGN - 1) & ~(DIRECT_ALIGN - 1), done = 0;
    LARGE_INTEGER place;

    if (!size)
        return PB_OK;
    memset(file->Direct + file->DirectSize, 0, size - file->DirectSize);
    place.QuadPart = file->DirectAt;
    if (!SetFilePointerEx(file->Handle, place, NULL, FILE_BEGIN) || !WriteFile(file->Handle, file->Direct, size, &done, NULL))
        return why();
    return done == size ? PB_OK : PB_FULL;
}

PB_STATUS os_write(OS_FILE *file, const void *data, size_t size)
{
    const BYTE *p = data;
    PB_STATUS status;

    if (!file->Writing)
        return PB_IO;
    while (size)
    {
        DWORD part = DIRECT_SIZE - file->DirectSize;
        if (part > size)
            part = (DWORD)size;
        memcpy(file->Direct + file->DirectSize, p, part);
        file->DirectSize += part;
        p += part;
        size -= part;
        if (file->DirectSize == DIRECT_SIZE)
        {
            status = write_out(file);
            if (status)
                return status;
            file->DirectAt += DIRECT_SIZE;
            file->DirectSize = 0;
        }
    }
    return PB_OK;
}

static PB_STATUS read_at(HANDLE handle, uint64_t offset, void *data, DWORD size, DWORD *done)
{
    LARGE_INTEGER place;
    place.QuadPart = offset;
    if (!SetFilePointerEx(handle, place, NULL, FILE_BEGIN) || !ReadFile(handle, data, size, done, NULL))
        return GetLastError() == ERROR_HANDLE_EOF ? PB_OK : why();
    return PB_OK;
}

PB_STATUS os_read(OS_FILE *file, uint64_t offset, void *data, size_t size)
{
    BYTE *p = data;
    PB_STATUS status;

    if (file->Writing)
        return PB_IO;
    while (size)
    {
        DWORD part, done = 0;
        if (file->Direct)
        {
            if (offset < file->DirectAt || offset >= file->DirectAt + file->DirectSize)
            {
                file->DirectSize = 0;
                file->DirectAt = offset & ~(uint64_t)(DIRECT_ALIGN - 1);
                status = read_at(file->Handle, file->DirectAt, file->Direct, DIRECT_SIZE, &done);
                if (status)
                    return status;
                file->DirectSize = done;
                if (offset >= file->DirectAt + done)
                    return PB_IO;
            }
            done = (DWORD)(file->DirectAt + file->DirectSize - offset);
            if (done > size)
                done = (DWORD)size;
            memcpy(p, file->Direct + (offset - file->DirectAt), done);
        }
        else
        {
            part = size > (1u << 20) ? 1u << 20 : (DWORD)size;
            status = read_at(file->Handle, offset, p, part, &done);
            if (status)
                return status;
            if (!done)
                return PB_IO;
        }
        p += done;
        offset += done;
        size -= done;
    }
    return PB_OK;
}

uint64_t os_size(OS_FILE *file)
{
    LARGE_INTEGER size;
    return GetFileSizeEx(file->Handle, &size) ? size.QuadPart : 0;
}

PB_STATUS os_flush(OS_FILE *file)
{
    if (file->Writing)
    {
        /* the last piece was rounded up */
        LARGE_INTEGER end;
        PB_STATUS status = write_out(file);
        if (status)
            return status;
        end.QuadPart = file->DirectAt + file->DirectSize;
        if (!SetFilePointerEx(file->Handle, end, NULL, FILE_BEGIN) || !SetEndOfFile(file->Handle))
            return why();
    }
    return FlushFileBuffers(file->Handle) ? PB_OK : why();
}

void os_close(OS_FILE *file)
{
    if (!file)
        return;
    if (file->Direct)
        VirtualFree(file->Direct, 0, MEM_RELEASE);
    CloseHandle(file->Handle);
    free(file);
}

PB_STATUS os_rename(const char *from, const char *to)
{
    WCHAR a[1300], b[1300];
    if (!to_wide(from, a, _countof(a)) || !to_wide(to, b, _countof(b)))
        return PB_IO;
    return MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? PB_OK : why();
}

PB_STATUS os_delete(const char *path)
{
    WCHAR wide[1300];
    if (!to_wide(path, wide, _countof(wide)))
        return PB_IO;
    return DeleteFileW(wide) ? PB_OK : why();
}

PB_STATUS os_mkdir(const char *path)
{
    WCHAR wide[1300];
    if (!to_wide(path, wide, _countof(wide)))
        return PB_IO;
    return CreateDirectoryW(wide, NULL) || GetLastError() == ERROR_ALREADY_EXISTS ? PB_OK : why();
}

PB_STATUS os_list(const char *path, OS_LIST callback, void *context)
{
    WCHAR wide[1300];
    char name[800];
    WIN32_FIND_DATAW data;
    HANDLE find;

    if (!to_wide(path, wide, _countof(wide) - 2))
        return PB_IO;
    StringCchCatW(wide, _countof(wide), L"\\*");
    find = FindFirstFileW(wide, &data);
    if (find == INVALID_HANDLE_VALUE)
        return why();
    do
    {
        if (!wcscmp(data.cFileName, L".") || !wcscmp(data.cFileName, L".."))
            continue;
        if (WideCharToMultiByte(CP_UTF8, 0, data.cFileName, -1, name, sizeof(name), NULL, NULL))
            callback(context, name, (uint64_t)data.nFileSizeHigh << 32 | data.nFileSizeLow,
                     !!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY));
    }
    while (FindNextFileW(find, &data));
    FindClose(find);
    return PB_OK;
}

int os_random(void *data, size_t size)
{
    return RtlGenRandom(data, (ULONG)size);
}
