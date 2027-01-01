/*
 * PROJECT:     PawOS Win32 Base API
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Names of Windows Store packages: taking them apart and putting them together
 * COPYRIGHT:   PackageIdFromFullName: Copyright 2021, 2023 Paul Gofman for CodeWeavers
 *              The rest: Copyright 2026 Rune Paw
 *
 * PawOS has no Store packages, but updaters (Edge WebView2 and others) are
 * linked against these. All of them only work on the text of a name.
 * PackageIdFromFullName is the one from Wine in kernelbase/wine/version.c,
 * which isn't built.
 */

#include "k32_vista.h"
#include <appmodel.h>

#define NDEBUG
#include <debug.h>

#define PUBLISHER_ID_LENGTH 13

static const struct
{
    UINT32 code;
    const WCHAR *name;
}
arch_names[] =
{
    {PROCESSOR_ARCHITECTURE_INTEL,         L"x86"},
    {PROCESSOR_ARCHITECTURE_ARM,           L"arm"},
    {PROCESSOR_ARCHITECTURE_AMD64,         L"x64"},
    {PROCESSOR_ARCHITECTURE_NEUTRAL,       L"neutral"},
    {PROCESSOR_ARCHITECTURE_ARM64,         L"arm64"},
    {PROCESSOR_ARCHITECTURE_UNKNOWN,       L"unknown"},
};

static UINT32 processor_arch_from_string(const WCHAR *str, unsigned int len)
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(arch_names); ++i)
        if (lstrlenW(arch_names[i].name) == len && !_wcsnicmp(str, arch_names[i].name, len))
            return arch_names[i].code;
    return ~0u;
}

LONG WINAPI PackageIdFromFullName(const WCHAR *full_name, UINT32 flags, UINT32 *buffer_length, BYTE *buffer)
{
    const WCHAR *name, *version_str, *arch_str, *resource_id, *publisher_id, *s;
    PACKAGE_ID *id = (PACKAGE_ID *)buffer;
    UINT32 size, buffer_size, len;

    if (flags)
        DPRINT1("Flags %#x are not supported.\n", flags);

    if (!full_name || !buffer_length)
        return ERROR_INVALID_PARAMETER;

    if (!buffer && *buffer_length)
        return ERROR_INVALID_PARAMETER;

    name = full_name;
    if (!(version_str = wcschr(name, L'_')))
        return ERROR_INVALID_PARAMETER;
    ++version_str;

    if (!(arch_str = wcschr(version_str, L'_')))
        return ERROR_INVALID_PARAMETER;
    ++arch_str;

    if (!(resource_id = wcschr(arch_str, L'_')))
        return ERROR_INVALID_PARAMETER;
    ++resource_id;

    if (!(publisher_id = wcschr(resource_id, L'_')))
        return ERROR_INVALID_PARAMETER;
    ++publisher_id;

    /* Publisher id length should be 13. */
    size = sizeof(*id) + sizeof(WCHAR) * ((version_str - name) + (publisher_id - resource_id) + 13 + 1);
    buffer_size = *buffer_length;
    *buffer_length = size;
    if (buffer_size < size)
        return ERROR_INSUFFICIENT_BUFFER;

    memset(id, 0, sizeof(*id));
    if ((id->processorArchitecture = processor_arch_from_string(arch_str, resource_id - arch_str - 1)) == ~0u)
    {
        DPRINT1("Unrecognized arch %S.\n", arch_str);
        return ERROR_INVALID_PARAMETER;
    }
    buffer += sizeof(*id);

    id->version.Major = wcstol(version_str, NULL, 10);
    if (!(s = wcschr(version_str, L'.')))
        return ERROR_INVALID_PARAMETER;
    ++s;
    id->version.Minor = wcstol(s, NULL, 10);
    if (!(s = wcschr(s, L'.')))
        return ERROR_INVALID_PARAMETER;
    ++s;
    id->version.Build = wcstol(s, NULL, 10);
    if (!(s = wcschr(s, L'.')))
        return ERROR_INVALID_PARAMETER;
    ++s;
    id->version.Revision = wcstol(s, NULL, 10);

    id->name = (WCHAR *)buffer;
    len = version_str - name - 1;
    memcpy(id->name, name, sizeof(*id->name) * len);
    id->name[len] = 0;
    buffer += sizeof(*id->name) * (len + 1);

    id->resourceId = (WCHAR *)buffer;
    len = publisher_id - resource_id - 1;
    memcpy(id->resourceId, resource_id, sizeof(*id->resourceId) * len);
    id->resourceId[len] = 0;
    buffer += sizeof(*id->resourceId) * (len + 1);

    id->publisherId = (WCHAR *)buffer;
    len = lstrlenW(publisher_id);
    if (len != 13)
        return ERROR_INVALID_PARAMETER;
    memcpy(id->publisherId, publisher_id, sizeof(*id->publisherId) * len);
    id->publisherId[len] = 0;

    return ERROR_SUCCESS;
}

/* Gives back the text, or how much room it needs (counted with the final zero) */
static LONG return_name(const WCHAR *text, UINT32 *length, WCHAR *buffer)
{
    UINT32 needed = lstrlenW(text) + 1, room = *length;

    *length = needed;
    if (room < needed)
        return ERROR_INSUFFICIENT_BUFFER;
    if (!buffer)
        return ERROR_INVALID_PARAMETER;
    memcpy(buffer, text, needed * sizeof(WCHAR));
    return ERROR_SUCCESS;
}

/* The publisher id is a hash of the publisher. Callers that only know the
 * publisher itself are told so: we have no hash in here. */
static BOOL valid_package_id(const PACKAGE_ID *id)
{
    return id && !id->reserved && id->name && id->name[0] && lstrlenW(id->name) <= 50
            && (!id->resourceId || lstrlenW(id->resourceId) <= 30)
            && id->publisherId && lstrlenW(id->publisherId) == PUBLISHER_ID_LENGTH;
}

LONG WINAPI PackageFullNameFromId(const PACKAGE_ID *id, UINT32 *length, WCHAR *full_name)
{
    WCHAR text[192];
    unsigned int i;

    if (!length || (*length && !full_name) || !valid_package_id(id))
        return ERROR_INVALID_PARAMETER;

    for (i = 0; i < ARRAY_SIZE(arch_names); ++i)
        if (arch_names[i].code == id->processorArchitecture)
            break;
    if (i == ARRAY_SIZE(arch_names))
        return ERROR_INVALID_PARAMETER;

    _snwprintf(text, ARRAY_SIZE(text), L"%s_%u.%u.%u.%u_%s_%s_%s", id->name,
            id->version.Major, id->version.Minor, id->version.Build, id->version.Revision,
            arch_names[i].name, id->resourceId ? id->resourceId : L"", id->publisherId);
    text[ARRAY_SIZE(text) - 1] = 0;
    return return_name(text, length, full_name);
}

LONG WINAPI PackageFamilyNameFromId(const PACKAGE_ID *id, UINT32 *length, WCHAR *family_name)
{
    WCHAR text[80];

    if (!length || (*length && !family_name) || !valid_package_id(id))
        return ERROR_INVALID_PARAMETER;

    _snwprintf(text, ARRAY_SIZE(text), L"%s_%s", id->name, id->publisherId);
    text[ARRAY_SIZE(text) - 1] = 0;
    return return_name(text, length, family_name);
}

LONG WINAPI PackageFamilyNameFromFullName(const WCHAR *full_name, UINT32 *length, WCHAR *family_name)
{
    /* Room for the longest full name, 127 letters */
    union
    {
        PACKAGE_ID id;
        BYTE bytes[sizeof(PACKAGE_ID) + 160 * sizeof(WCHAR)];
    } buffer;
    UINT32 size = sizeof(buffer);
    LONG ret;

    if (!full_name || !length || (*length && !family_name))
        return ERROR_INVALID_PARAMETER;

    if ((ret = PackageIdFromFullName(full_name, 0, &size, buffer.bytes)))
        return ret == ERROR_INSUFFICIENT_BUFFER ? ERROR_INVALID_PARAMETER : ret;
    return PackageFamilyNameFromId(&buffer.id, length, family_name);
}

LONG WINAPI PackageNameAndPublisherIdFromFamilyName(const WCHAR *family_name, UINT32 *name_length,
        WCHAR *name, UINT32 *publisher_length, WCHAR *publisher_id)
{
    WCHAR text[52];
    const WCHAR *end;
    LONG ret, ret2;

    if (!family_name || !name_length || !publisher_length || (*name_length && !name)
            || (*publisher_length && !publisher_id))
        return ERROR_INVALID_PARAMETER;
    if (!(end = wcschr(family_name, L'_')) || end == family_name || end - family_name > 50
            || lstrlenW(end + 1) != PUBLISHER_ID_LENGTH)
        return ERROR_INVALID_PARAMETER;

    memcpy(text, family_name, (end - family_name) * sizeof(WCHAR));
    text[end - family_name] = 0;
    ret = return_name(text, name_length, name);
    ret2 = return_name(end + 1, publisher_length, publisher_id);
    return ret ? ret : ret2;
}

/* No packages, so there are none to find */
LONG WINAPI FindPackagesByPackageFamily(const WCHAR *family_name, UINT32 filters, UINT32 *count,
        WCHAR **full_names, UINT32 *length, WCHAR *buffer, UINT32 *properties)
{
    if (!family_name || !filters || !count || !length)
        return ERROR_INVALID_PARAMETER;
    *count = 0;
    *length = 0;
    return ERROR_SUCCESS;
}
