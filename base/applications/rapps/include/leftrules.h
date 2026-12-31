/*
 * PROJECT:     PawOS Applications Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What may count as left behind by a program. Careful rather than complete.
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * No Windows headers in here, so tests/leftrules_test.cpp can run on any computer.
 */

#pragma once

#include <wctype.h>
#include <wchar.h>

#define LEFT_MAX_NAME 128

namespace LeftRules
{

static inline bool Same(const wchar_t *a, const wchar_t *b)
{
    while (*a && towlower(*a) == towlower(*b))
        a++, b++;
    return !*a && !*b;
}

static inline bool StartsWith(const wchar_t *text, const wchar_t *start)
{
    while (*start && towlower(*text) == towlower(*start))
        text++, start++;
    return !*start;
}

/* "7-Zip 24.09 (x64 edition)" -> "7-Zip". out holds LEFT_MAX_NAME letters */
static inline void CleanName(const wchar_t *name, wchar_t *out)
{
    size_t length = 0;
    while (*name == L' ')
        name++;
    for (size_t i = 0; name[i] && length < LEFT_MAX_NAME - 1; i++)
    {
        bool start = i && name[i - 1] == L' ';
        if (start)
        {
            const wchar_t *p = name + i;
            if (*p == L'(' || *p == L'[')
                break;
            if (StartsWith(p, L"version ") || StartsWith(p, L"v. "))
                break;
            if (towlower(*p) == L'v' && iswdigit(p[1]))
                p++;
            /* a number with a dot is a version. One without can belong to the name: "Portal 2" */
            const wchar_t *q = p;
            while (iswdigit(*q))
                q++;
            if (q != p && *q == L'.' && iswdigit(q[1]))
                break;
        }
        out[length++] = name[i];
    }
    while (length && (out[length - 1] == L' ' || out[length - 1] == L'-' || out[length - 1] == L','))
        length--;
    out[length] = 0;
}

/* Is this name special enough to look for? */
static inline bool IsUsable(const wchar_t *name)
{
    static const wchar_t *const common[] =
    {
        L"app", L"apps", L"application", L"applications", L"bin", L"cache", L"common", L"common files", L"config", L"data",
        L"default", L"desktop", L"documents", L"downloads", L"driver", L"drivers", L"files", L"fonts", L"game", L"games",
        L"identities", L"install", L"installer", L"local", L"media", L"microsoft", L"microsoft corporation", L"mozilla",
        L"music", L"my documents", L"package cache", L"packages", L"pawos", L"pictures", L"policies", L"program",
        L"program files", L"programs", L"reactos", L"reactos team", L"roaming", L"rune paw", L"rune paw games", L"classes",
        L"clients", L"setup", L"shared", L"software", L"startup", L"start menu", L"accessories", L"administrative tools",
        L"steamapps", L"system", L"system32", L"temp", L"tools", L"uninstall", L"update", L"user", L"users", L"utilities",
        L"videos", L"windows", L"wow6432node", L"the", L"unknown"
    };
    size_t length = wcslen(name), letters = 0;
    if (length < 3 || length >= LEFT_MAX_NAME || name[0] == L'{' || name[length - 1] == L'.' || name[length - 1] == L' ')
        return false;
    for (size_t i = 0; i < length; i++)
    {
        if (name[i] < 32 || wcschr(L"\\/:*?\"<>|%", name[i]))
            return false;
        letters += iswalpha(name[i]) != 0;
    }
    if (letters < 2)
        return false;
    for (size_t i = 0; i < sizeof(common) / sizeof(common[0]); i++)
    {
        if (Same(name, common[i]))
            return false;
    }
    return true;
}

/* Is inner the folder outer, or something in it? Without a backslash at the end */
static inline bool IsInside(const wchar_t *inner, const wchar_t *outer)
{
    size_t length = wcslen(outer);
    while (length && outer[length - 1] == L'\\')
        length--;
    for (size_t i = 0; i < length; i++)
    {
        if (towlower(inner[i]) != towlower(outer[i]))
            return false;
    }
    return length && (!inner[length] || inner[length] == L'\\');
}

/* Something the installer placed that isn't in the usual spots: may it be offered? never: folders where nothing is, such as
 * Windows and those with the user's own things. On the desktop only shortcuts count */
static inline bool MayOffer(const wchar_t *path, const wchar_t *desktop, const wchar_t *const *never, size_t count)
{
    size_t length = wcslen(path);
    for (size_t i = 0; i < count; i++)
    {
        if (never[i][0] && IsInside(path, never[i]))
            return false;
    }
    return !desktop[0] || !IsInside(path, desktop) || (length > 4 && Same(path + length - 4, L".lnk"));
}

/* May this folder go as a whole? kept: folders that have to stay, count of them. Those they lie in have to stay as well.
 * Things inside one of them are fine: that is where programs live. */
static inline bool MayGo(const wchar_t *path, const wchar_t *const *kept, size_t count)
{
    size_t length = wcslen(path);
    /* C:\Something at least. No network paths, no ways around with dots or short names */
    if (length < 5 || !iswalpha(path[0]) || path[1] != L':' || path[2] != L'\\' || path[3] == L'\\' ||
        path[length - 1] == L'\\' || wcsstr(path, L"..") || wcsstr(path, L"\\.\\") || wcschr(path, L'~') || wcschr(path, L'/'))
    {
        return false;
    }
    for (size_t i = 0; i < count; i++)
    {
        if (kept[i][0] && IsInside(kept[i], path))
            return false;
    }
    return true;
}

}
