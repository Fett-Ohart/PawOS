/*
 * PROJECT:     PawOS archive helper
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Turn a name from inside an archive into one that is safe to create
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include <atlstr.h>

/*
 * Archives come from strangers, so the names inside can't be trusted.
 * Returns false for a name that tries to climb out of the folder ("..").
 * Otherwise 'safe' gets a relative path with '\' between the parts, where
 * - drive letters, "\\server" and leading slashes no longer mean anything,
 * - characters Windows programs can't handle are replaced by '_'. That includes
 *   ':', which would otherwise reach another drive or a hidden stream,
 * - device names such as CON or NUL.txt get a '_' in front.
 * 'safe' is empty when nothing is left, for example for "./".
 */
static inline bool ArchiveSafeName(PCWSTR name, CStringW &safe)
{
    static const PCWSTR devices[] = { L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$", L"CLOCK$" };
    safe.Empty();

    while (*name)
    {
        size_t cch = wcscspn(name, L"/\\");
        CStringW part(name, (int)cch);
        name += cch;
        if (*name)
            name++;

        /* NT ignores dots and spaces at the end, so judge the name without them */
        CStringW bare = part;
        bare.TrimRight(L". ");
        if (bare.IsEmpty())
        {
            int dots = 0;
            for (int i = 0; i < part.GetLength(); ++i)
                dots += part[i] == L'.';
            if (dots >= 2)
                return false; /* "..", ".. " and friends */
            continue; /* "", "." */
        }
        part = bare;

        PWSTR chars = part.GetBuffer();
        for (int i = 0; chars[i]; ++i)
        {
            WCHAR ch = chars[i];
            if (ch < 32 || wcschr(L"<>:\"|?*", ch) ||
                (ch >= 0x202A && ch <= 0x202E) || (ch >= 0x2066 && ch <= 0x2069))
            {
                /* The last two are "write right to left" marks, used to make evil.exe look like a picture */
                chars[i] = L'_';
            }
        }
        part.ReleaseBuffer();

        CStringW stem = part.Left((int)wcscspn(part, L"."));
        stem.TrimRight(L' ');
        bool device = false;
        for (size_t i = 0; i < _countof(devices); ++i)
            device = device || !_wcsicmp(stem, devices[i]);
        if (stem.GetLength() == 4 && (!_wcsnicmp(stem, L"COM", 3) || !_wcsnicmp(stem, L"LPT", 3)))
        {
            WCHAR n = stem[3];
            device = device || (n >= L'0' && n <= L'9') || n == 0xB9 || n == 0xB2 || n == 0xB3;
        }
        if (device)
            part = L"_" + part;

        if (!safe.IsEmpty())
            safe += L'\\';
        safe += part;
    }
    return true;
}
