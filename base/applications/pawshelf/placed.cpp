/*
 * PROJECT:     PawOS Games folder
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Keeps a list of what each installer placed, for a full uninstall later
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * pawpaths.sys notes what installers make. Here the notes are given to the program they belong to. Nothing is changed or
 * deleted: the Applications Manager shows the list, and offers what is left of it when the program is uninstalled.
 */

#include "pawshelf.h"
#include <winioctl.h>
#include <drivers/pawpaths/pawpaths.h>

using namespace Shelf;

static HANDLE s_hDriver = INVALID_HANDLE_VALUE;

/* An event that is set when an installer is done, or NULL */
HANDLE WatchInstallers()
{
    HANDLE hEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    s_hDriver = CreateFileW(PAWPATHS_WIN32_NAME, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ULONGLONG handle = (ULONG_PTR)hEvent;
    DWORD returned;
    if (hEvent && s_hDriver != INVALID_HANDLE_VALUE &&
        DeviceIoControl(s_hDriver, IOCTL_PAWPATHS_WAKE, &handle, sizeof(handle), NULL, 0, &returned, NULL))
    {
        return hEvent;
    }
    if (hEvent)
        CloseHandle(hEvent);
    return NULL;
}

static Text ShortPath(INT folder)
{
    WCHAR path[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, folder | CSIDL_FLAG_DONT_VERIFY, NULL, SHGFP_TYPE_CURRENT, path)))
        return Text();
    return NoSlash(path);
}

/* Places where things come and go by themselves */
static Texts PassingPlaces()
{
    Texts places;
    WCHAR path[MAX_PATH], full[MAX_PATH];
    if (GetTempPathW(_countof(path), path) && GetLongPathNameW(path, full, _countof(full)))
        places.push_back(NoSlash(full));
    places.push_back(ShortPath(CSIDL_WINDOWS) + L"\\Temp");
    places.push_back(ShortPath(CSIDL_WINDOWS) + L"\\Prefetch");
    places.push_back(ShortPath(CSIDL_INTERNET_CACHE));
    places.push_back(ShortPath(CSIDL_COOKIES));
    places.push_back(ShortPath(CSIDL_HISTORY));
    places.push_back(ShortPath(CSIDL_RECENT));
    return places;
}

/* What is really there now, and will stay */
static Notes WhatStayed(const WCHAR *names, const WCHAR *end)
{
    Notes notes;
    Texts passing = PassingPlaces();
    for (; names < end && *names; names += lstrlenW(names) + 1)
    {
        Note made = { (unsigned)names[0], names + 1 };
        Text note = made.Path, path = NoSlash(note);
        DWORD attributes = GetFileAttributesW(path.c_str());
        bool folder = note.size() != path.size();
        if (attributes == INVALID_FILE_ATTRIBUTES || folder != ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0))
            continue;
        /* An installer may have used C:\PROGRA~1 */
        WCHAR full[MAX_PATH];
        DWORD length = GetLongPathNameW(path.c_str(), full, _countof(full));
        if (length && length < _countof(full))
        {
            path = full;
            made.Path = folder ? path + L"\\" : path;
        }
        bool stays = Lower(path).find(L"\\$recycle.bin") == Text::npos && Lower(path).find(L"\\recycler\\") == Text::npos;
        for (size_t i = 0; i < passing.size(); i++)
            stays = stays && !IsIn(path, passing[i]);
        if (stays)
            notes.push_back(made);
    }
    return notes;
}

static Texts ReadPlaced(const Text &key)
{
    Texts notes;
    std::vector<WCHAR> data;
    DWORD type, size = 0;
    if (SHGetValueW(HKEY_CURRENT_USER, key.c_str(), L"Files", &type, NULL, &size) != ERROR_SUCCESS || type != REG_MULTI_SZ)
        return notes;
    data.resize(size / sizeof(WCHAR) + 2);
    if (SHGetValueW(HKEY_CURRENT_USER, key.c_str(), L"Files", &type, &data[0], &size) != ERROR_SUCCESS)
        return notes;
    for (const WCHAR *name = &data[0]; *name; name += lstrlenW(name) + 1)
        notes.push_back(name);
    return notes;
}

static void WritePlaced(const Text &key, const Texts &notes, bool notAll)
{
    std::vector<WCHAR> data;
    for (size_t i = 0; i < notes.size(); i++)
        data.insert(data.end(), notes[i].c_str(), notes[i].c_str() + notes[i].size() + 1);
    data.push_back(0);
    SHSetValueW(HKEY_CURRENT_USER, key.c_str(), L"Files", REG_MULTI_SZ, &data[0], (DWORD)(data.size() * sizeof(WCHAR)));
    DWORD one = 1;
    if (notAll)
        SHSetValueW(HKEY_CURRENT_USER, key.c_str(), L"NotAll", REG_DWORD, &one, sizeof(one));
}

/* Lists of programs that are gone */
static void ForgetGone(const std::vector<Program> &programs)
{
    HKEY hKey;
    Texts gone;
    WCHAR name[256];
    if (RegOpenKeyExW(HKEY_CURRENT_USER, PLACED_KEY, 0, KEY_READ | KEY_WRITE, &hKey) != ERROR_SUCCESS)
        return;
    for (DWORD i = 0; RegEnumKeyW(hKey, i, name, _countof(name)) == ERROR_SUCCESS; i++)
    {
        bool there = false;
        for (size_t p = 0; p < programs.size() && !there; p++)
            there = Same(programs[p].Key, name);
        if (!there)
            gone.push_back(name);
    }
    for (size_t i = 0; i < gone.size(); i++)
        SHDeleteKeyW(hKey, gone[i].c_str());
    RegCloseKey(hKey);
}

void SyncPlaced()
{
    std::vector<Program> programs = InstalledPrograms();
    ForgetGone(programs);
    if (s_hDriver == INVALID_HANDLE_VALUE)
        return;

    std::vector<ULONGLONG> buffer(PAWPATHS_PLACED_SIZE / sizeof(ULONGLONG));
    PAWPATHS_PLACED *placed = (PAWPATHS_PLACED *)&buffer[0];
    DWORD returned;
    while (DeviceIoControl(s_hDriver, IOCTL_PAWPATHS_TAKE_PLACED, NULL, 0, placed, PAWPATHS_PLACED_SIZE, &returned, NULL))
    {
        Notes notes = WhatStayed(placed->Names, (const WCHAR *)((const BYTE *)placed + returned));
        std::vector<Texts> shares = ShareOut(notes, programs);
        for (size_t p = 0; p < programs.size(); p++)
        {
            if (shares[p].empty())
                continue;
            /* An update adds to what the first installer placed */
            Text key = Text(PLACED_KEY L"\\") + programs[p].Key;
            Texts all = ReadPlaced(key);
            for (size_t i = 0; i < shares[p].size(); i++)
                AddNote(all, shares[p][i]);
            WritePlaced(key, all, placed->NotAll != 0);
        }
    }
}
