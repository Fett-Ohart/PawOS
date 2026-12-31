/*
 * PROJECT:     PawOS Games folder
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tells pawpaths.sys which folders in My Documents have a tidier place
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Nothing is ever moved here. A folder that is already in My Documents has no rule and stays as it is.
 */

#include "pawshelf.h"
#include <winioctl.h>
#include <drivers/pawpaths/pawpaths.h>

using namespace Shelf;

Text ReadFileText(const Text &path)
{
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                               OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return Text();
    DWORD size = GetFileSize(hFile, NULL), read = 0;
    Text text;
    if (size && size < 1024 * 1024)
    {
        std::vector<char> bytes(size);
        if (ReadFile(hFile, &bytes[0], size, &read, NULL) && read)
        {
            INT length = MultiByteToWideChar(CP_UTF8, 0, &bytes[0], read, NULL, 0);
            if (length > 0)
            {
                text.resize(length);
                MultiByteToWideChar(CP_UTF8, 0, &bytes[0], read, &text[0], length);
            }
        }
    }
    CloseHandle(hFile);
    return text;
}

Text RegText(HKEY root, const Text &key, LPCWSTR value, REGSAM view)
{
    HKEY hKey;
    WCHAR text[1024], full[1024];
    DWORD type, cb = sizeof(text) - sizeof(WCHAR);
    if (RegOpenKeyExW(root, key.c_str(), 0, KEY_QUERY_VALUE | view, &hKey) != ERROR_SUCCESS)
        return Text();
    LONG error = RegQueryValueExW(hKey, value, NULL, &type, (LPBYTE)text, &cb);
    RegCloseKey(hKey);
    if (error != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ))
        return Text();
    text[cb / sizeof(WCHAR)] = 0;
    if (type == REG_EXPAND_SZ)
    {
        DWORD length = ExpandEnvironmentStringsW(text, full, _countof(full));
        if (length && length <= _countof(full))
            return full;
    }
    return text;
}

Text KnownFolder(REFKNOWNFOLDERID id, bool create)
{
    PWSTR path = NULL;
    Text text;
    if (SUCCEEDED(SHGetKnownFolderPath(id, create ? KF_FLAG_CREATE : KF_FLAG_DONT_VERIFY, NULL, &path)) && path)
        text = path;
    CoTaskMemFree(path);
    return text;
}

/* Is it there, whatever the rules say? The list of the folder above always shows what is really in it.
 * Asking for the name itself wouldn't do: FindFirstFile looks at the tidy place too */
bool IsReally(const Text &path)
{
    WIN32_FIND_DATAW data;
    size_t slash = path.rfind(L'\\');
    if (slash == Text::npos)
        return false;
    HANDLE hFind = FindFirstFileW((path.substr(0, slash) + L"\\*").c_str(), &data);
    if (hFind == INVALID_HANDLE_VALUE)
        return false;
    bool found;
    do
        found = Same(data.cFileName, path.substr(slash + 1));
    while (!found && FindNextFileW(hFind, &data));
    FindClose(hFind);
    return found;
}

bool IsFolder(const Text &path)
{
    DWORD attributes = GetFileAttributesW(path.c_str());
    return !path.empty() && attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

/* The shipped lines, with the user's own ones on top */
std::vector<TidyLine> TidyTable()
{
    std::vector<TidyLine> table;
    WCHAR path[MAX_PATH];
    GetSystemDirectoryW(path, _countof(path));
    PathAppendW(path, L"pawtidy.txt");
    Texts lines = Lines(ReadFileText(path));
    TidyLine line;
    for (size_t i = 0; i < lines.size(); i++)
        if (ReadTidyLine(lines[i], line))
            table.push_back(line);

    HKEY hKey;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, TIDY_KEY, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return table;
    WCHAR name[PAWPATHS_MAX_NAME];
    for (DWORD i = 0;; i++)
    {
        DWORD cch = _countof(name);
        LONG error = RegEnumValueW(hKey, i, name, &cch, NULL, NULL, NULL, NULL);
        if (error == ERROR_MORE_DATA)
            continue;
        if (error != ERROR_SUCCESS)
            break;
        Text game = RegText(HKEY_CURRENT_USER, TIDY_KEY, name);
        for (size_t j = table.size(); j-- > 0;)
            if (Same(table[j].Folder, name))
                table.erase(table.begin() + j);
        if (!Trim(game).empty() && ReadTidyLine(Text(name) + L"=" + game, line))
            table.push_back(line);
    }
    RegCloseKey(hKey);
    return table;
}

/* The part after the profile folder, or nothing if the path is somewhere else */
static Text InProfile(const Text &profile, const Text &path)
{
    if (profile.empty() || path.size() <= profile.size() + 1 || path[profile.size()] != L'\\' ||
        !Same(path.substr(0, profile.size()), profile))
        return Text();
    return path.substr(profile.size() + 1);
}

bool LoadRules()
{
    Text profile = KnownFolder(FOLDERID_Profile), documents = KnownFolder(FOLDERID_Documents);
    Text saves = KnownFolder(FOLDERID_SavedGames, true);
    Text from = InProfile(profile, documents), to = InProfile(profile, saves);
    std::vector<PAWPATHS_RULE> rules;
    bool wanted = SHRegGetBoolUSValueW(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", L"PawTidySaves", FALSE, TRUE);

    if (!from.empty() && !to.empty() && IsFolder(saves))
    {
        std::vector<TidyLine> table = TidyTable();
        for (size_t i = 0; i < table.size() && rules.size() < PAWPATHS_MAX_RULES; i++)
        {
            const Text &folder = table[i].Folder;
            if (IsReally(documents + L"\\" + folder))
                continue;
            /* Switched off: nothing new goes there, but games have to find what is there already */
            if (!wanted && !IsReally(saves + L"\\" + folder))
                continue;
            PAWPATHS_RULE rule;
            ZeroMemory(&rule, sizeof(rule));
            if (from.size() + folder.size() + 2 > PAWPATHS_MAX_NAME || to.size() + folder.size() + 2 > PAWPATHS_MAX_NAME)
                continue;
            lstrcpyW(rule.From, (from + L"\\" + folder).c_str());
            lstrcpyW(rule.To, (to + L"\\" + folder).c_str());
            rules.push_back(rule);
        }
    }

    HANDLE hDevice = CreateFileW(PAWPATHS_WIN32_NAME, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hDevice == INVALID_HANDLE_VALUE)
        return false;
    DWORD returned;
    BOOL ok = DeviceIoControl(hDevice, IOCTL_PAWPATHS_SET_RULES, rules.empty() ? NULL : &rules[0],
                              (DWORD)(rules.size() * sizeof(PAWPATHS_RULE)), NULL, 0, &returned, NULL);
    CloseHandle(hDevice);
    return ok != FALSE;
}
