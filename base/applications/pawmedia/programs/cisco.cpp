/*
 * PROJECT:     PawOS Player
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Fetches Cisco's OpenH264 library, checks it and loads it
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Cisco's conditions for the paid patent fee: the file comes from Cisco to the user's own PC, the user can switch it on
 * and off, and the program says where it comes from and shows Cisco's text (IDS_CISCO_LICENCE).
 * The address has no encryption. That is fine, because only the one file with the known fingerprint is ever loaded.
 */

#include "precomp.h"
#include <wininet.h>
#include <bzlib.h>
extern "C"
{
#include <libavutil/mem.h>
#include <libavutil/sha.h>
}
#include "cisco.h"
#include "extras.h"

/* A test build can use a file and a server of its own */
#ifndef CISCO_URL
#define CISCO_URL   L"http://ciscobinary.openh264.org/openh264-2.7.0-win64.dll.bz2"
#define CISCO_HASH  "0ef5e7f3b38753b15c13afa0418d4d7805fa228e6adfd3e425bbf758cff1c288"
#endif
#define CISCO_FILE  L"openh264-2.7.0-win64.dll"
#define MAX_PACKED  (4 * 1024 * 1024)
#define MAX_FILE    (16 * 1024 * 1024)
#define KEY         L"Software\\PawOS\\Player"

/* PawOS started from its disc can't write into the user's folder, only into the one for passing things */
static BOOL FilePath(LPWSTR path, BOOL make, BOOL passing)
{
    if (passing)
    {
        DWORD length = GetTempPathW(MAX_PATH, path);
        if (!length || length >= MAX_PATH)
            return FALSE;
    }
    else if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | (make ? CSIDL_FLAG_CREATE : 0), NULL, SHGFP_TYPE_CURRENT, path)))
    {
        return FALSE;
    }
    if (!PathAppendW(path, L"PawOS"))
        return FALSE;
    if (make)
        CreateDirectoryW(path, NULL);
    if (!PathAppendW(path, L"Decoders"))
        return FALSE;
    if (make)
        CreateDirectoryW(path, NULL);
    return PathAppendW(path, CISCO_FILE);
}

static BOOL IsRight(const BYTE *data, DWORD size)
{
    BYTE digest[32];
    char text[65];
    AVSHA *sha = av_sha_alloc();
    if (!sha)
        return FALSE;
    av_sha_init(sha, 256);
    av_sha_update(sha, data, size);
    av_sha_final(sha, digest);
    av_free(sha);
    for (INT i = 0; i < 32; i++)
        StringCchPrintfA(text + i * 2, 3, "%02x", digest[i]);
    return !lstrcmpA(text, CISCO_HASH);
}

/* Keeps the file open, so nothing can change it between the check and the loading */
static HANDLE OpenCheckedAt(LPCWSTR path)
{
    HANDLE hFile = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return hFile;
    DWORD size = GetFileSize(hFile, NULL), got = 0;
    BYTE *data = size && size <= MAX_FILE ? (BYTE *)malloc(size) : NULL;
    BOOL right = data && ReadFile(hFile, data, size, &got, NULL) && got == size && IsRight(data, size);
    free(data);
    if (!right)
    {
        CloseHandle(hFile);
        return INVALID_HANDLE_VALUE;
    }
    return hFile;
}

static HANDLE OpenChecked(LPWSTR path)
{
    HANDLE hFile = INVALID_HANDLE_VALUE;
    if (Extras_Path(path, L"openh264.dll"))     /* fetched for everybody on this PC, by Setup */
        hFile = OpenCheckedAt(path);
    if (hFile == INVALID_HANDLE_VALUE && FilePath(path, FALSE, FALSE))
        hFile = OpenCheckedAt(path);
    if (hFile == INVALID_HANDLE_VALUE && FilePath(path, FALSE, TRUE))
        hFile = OpenCheckedAt(path);
    return hFile;
}

static BOOL Save(const BYTE *data, DWORD size, BOOL passing)
{
    WCHAR path[MAX_PATH];
    DWORD written = 0;
    if (!FilePath(path, TRUE, passing))
        return FALSE;
    HANDLE hFile = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    BOOL done = WriteFile(hFile, data, size, &written, NULL) && written == size;
    CloseHandle(hFile);
    if (!done)
        DeleteFileW(path);
    return done;
}

BOOL Cisco_IsHere()
{
    WCHAR path[MAX_PATH];
    HANDLE hFile = OpenChecked(path);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    CloseHandle(hFile);
    return TRUE;
}

BOOL Cisco_IsOn()
{
    DWORD on = 1, size = sizeof(on);
    SHGetValueW(HKEY_CURRENT_USER, KEY, L"CiscoDecoder", NULL, &on, &size);
    return on != 0;
}

void Cisco_SetOn(BOOL on)
{
    DWORD value = on != 0;
    SHSetValueW(HKEY_CURRENT_USER, KEY, L"CiscoDecoder", REG_DWORD, &value, sizeof(value));
}

HMODULE Cisco_Load()
{
    WCHAR path[MAX_PATH];
    if (!Cisco_IsOn())
        return NULL;
    HANDLE hFile = OpenChecked(path);
    if (hFile == INVALID_HANDLE_VALUE)
        return NULL;
    HMODULE library = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    CloseHandle(hFile);
    return library;
}

static CiscoResult Fetch(HWND hwnd)
{
    CiscoResult result = CISCO_NO_INTERNET;
    BYTE *packed = (BYTE *)malloc(MAX_PACKED), *data = (BYTE *)malloc(MAX_FILE);
    DWORD size = 0, length = 0, status = 0, n = sizeof(DWORD);
    BOOL complete = FALSE;
    HINTERNET net = InternetOpenW(L"PawOS Player", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    HINTERNET url = net ? InternetOpenUrlW(net, CISCO_URL, NULL, 0, INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                                           INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_UI, 0) : NULL;
    if (packed && data && url && HttpQueryInfoW(url, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &n, NULL) &&
        status == 200)
    {
        n = sizeof(DWORD);
        if (!HttpQueryInfoW(url, HTTP_QUERY_CONTENT_LENGTH | HTTP_QUERY_FLAG_NUMBER, &length, &n, NULL))
            length = 0;
        DWORD got;
        while (size < MAX_PACKED && InternetReadFile(url, packed + size, min((DWORD)16384, MAX_PACKED - size), &got))
        {
            if (!got)
            {
                complete = !length || size == length;
                break;
            }
            size += got;
            if (length)
                PostMessageW(hwnd, WM_CISCO_PROGRESS, MulDiv(min(size, length), 100, length), 0);
        }
    }
    if (url)
        InternetCloseHandle(url);
    if (net)
        InternetCloseHandle(net);

    if (complete)
    {
        unsigned int full = MAX_FILE;
        result = CISCO_WRONG_FILE;
        if (BZ2_bzBuffToBuffDecompress((char *)data, &full, (char *)packed, size, 0, 0) == BZ_OK && IsRight(data, full))
            result = Save(data, full, FALSE) || Save(data, full, TRUE) ? CISCO_OK : CISCO_NO_ROOM;
    }
    free(packed);
    free(data);
    return result;
}

static DWORD WINAPI FetchThread(LPVOID param)
{
    HWND hwnd = (HWND)param;
    PostMessageW(hwnd, WM_CISCO_DONE, Fetch(hwnd), 0);
    return 0;
}

BOOL Cisco_Fetch(HWND hwnd)
{
    HANDLE hThread = CreateThread(NULL, 0, FetchThread, hwnd, 0, NULL);
    if (!hThread)
        return FALSE;
    CloseHandle(hThread);
    return TRUE;
}
