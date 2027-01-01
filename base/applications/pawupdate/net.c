/*
 * PROJECT:     PawOS Updates
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Downloads. Says nothing about this PC, not even its version
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "pawupdate.h"
#include <wininet.h>
#include <stdlib.h>

#define HOME            L"https://github.com/Fett-Ohart/PawOS/releases/"

void Net_Url(const char *where, const char *file, WCHAR url[600])
{
    WCHAR source[400];
    if (ReadText(L"From", source, _countof(source)) && source[0])
        StringCchPrintfW(url, 600, L"%s\\%S", source, file);
    else if (ReadText(L"Source", source, _countof(source)) && source[0])
        StringCchPrintfW(url, 600, L"%s%S", source, file);
    else if (where)
        StringCchPrintfW(url, 600, HOME L"download/%S/%S", where, file);
    else
        StringCchPrintfW(url, 600, HOME L"latest/download/%S", file);
}

/* A folder on a stick or a disc. What is in it has to be signed like everything else. */
static PE_ERROR GetLocal(LPCWSTR path, ULONGLONG offset, ULONGLONG length, NET_WRITE write, void *context, volatile LONG *stop)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    LARGE_INTEGER at;
    ULONGLONG done = 0;
    PE_ERROR error = PE_NONE;
    BYTE *buffer = malloc(65536);
    DWORD got;

    at.QuadPart = offset;
    if (file == INVALID_HANDLE_VALUE || !buffer || !SetFilePointerEx(file, at, NULL, FILE_BEGIN))
    {
        Log(L"%s: error %lu", path, GetLastError());
        error = PE_NO_FILE;
    }
    while (!error && (!length || done < length))
    {
        DWORD most = length ? (DWORD)min(length - done, 65536) : 65536;
        if ((stop && *stop) || !ReadFile(file, buffer, most, &got, NULL))
            error = PE_NO_FILE;
        if (error || !got)
            break;
        if (!write(context, buffer, got))
            error = PE_DISK;
        done += got;
    }
    if (!error && length && done < length)
        error = PE_NO_FILE;
    if (file != INVALID_HANDLE_VALUE)
        CloseHandle(file);
    free(buffer);
    return error;
}

PE_ERROR Net_Get(LPCWSTR url, ULONGLONG offset, ULONGLONG length, NET_WRITE write, void *context, volatile LONG *stop)
{
    const DWORD flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI |
                        INTERNET_FLAG_NO_AUTH | (!_wcsnicmp(url, L"https:", 6) ? INTERNET_FLAG_SECURE : 0);
    HINTERNET net, file;
    DWORD timeout = 30000, status = 0, size = sizeof(status), got;
    ULONGLONG skip = 0, done = 0;
    PE_ERROR error = PE_OFFLINE;
    WCHAR range[80] = L"";
    BYTE *buffer;

    if (_wcsnicmp(url, L"http", 4))
        return GetLocal(url, offset, length, write, context, stop);
    buffer = malloc(65536);
    if (!buffer)
        return PE_DISK;
    net = InternetOpenW(L"PawOS", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!net)
    {
        free(buffer);
        return PE_OFFLINE;
    }
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    if (length)
        StringCchPrintfW(range, _countof(range), L"Range: bytes=%I64u-%I64u\r\n", offset, offset + length - 1);
    file = InternetOpenUrlW(net, url, range[0] ? range : NULL, (DWORD)-1, flags, 0);
    if (file && HttpQueryInfoW(file, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &size, NULL) &&
        (status == 200 || (length && status == 206)))
    {
        /* one that doesn't know ranges sends everything */
        if (length && status == 200)
            skip = offset;
        error = PE_NONE;
        while (!error && (!length || done < length))
        {
            DWORD use, from = 0;
            if (stop && *stop)
                break;
            if (!InternetReadFile(file, buffer, 65536, &got))
                error = PE_OFFLINE;
            if (error || !got)
                break;
            if (skip)
            {
                from = (DWORD)min(skip, got);
                skip -= from;
            }
            use = got - from;
            if (length && use > length - done)
                use = (DWORD)(length - done);
            if (use && !write(context, buffer + from, use))
                error = PE_DISK;
            done += use;
        }
        if (!error && ((length && done < length) || (stop && *stop)))
            error = PE_OFFLINE;
    }
    else
    {
        Log(L"%s: status %lu, error %lu", url, status, GetLastError());
        if (status == 404)
            error = PE_NO_FILE;
    }
    if (file)
        InternetCloseHandle(file);
    InternetCloseHandle(net);
    free(buffer);
    return error;
}

typedef struct { char *Data; size_t Size, Room, Most; } MEMORY;

static int Remember(void *context, const void *data, size_t size)
{
    MEMORY *memory = context;
    if (size > memory->Most - memory->Size)
        return 0;
    if (memory->Size + size + 1 > memory->Room)
    {
        size_t room = max(memory->Room * 2, memory->Size + size + 1);
        char *bigger = realloc(memory->Data, room);
        if (!bigger)
            return 0;
        memory->Data = bigger;
        memory->Room = room;
    }
    memcpy(memory->Data + memory->Size, data, size);
    memory->Size += size;
    return 1;
}

PE_ERROR Net_GetSmall(LPCWSTR url, size_t most, char **data, size_t *size, volatile LONG *stop)
{
    MEMORY memory = { NULL, 0, 0, most };
    PE_ERROR error = Net_Get(url, 0, 0, Remember, &memory, stop);
    if (!error && !memory.Size)
        error = PE_BROKEN;
    if (error)
    {
        free(memory.Data);
        memory.Data = NULL;
        memory.Size = 0;
        if (error == PE_DISK)
            error = PE_BROKEN;          /* longer than one of ours can be */
    }
    *data = memory.Data;
    *size = memory.Size;
    return error;
}
