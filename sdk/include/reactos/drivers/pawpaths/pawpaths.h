/*
 * PROJECT:     PawOS tidy folders
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What pawshelf.exe tells pawpaths.sys
 */

#pragma once

#define PAWPATHS_DEVICE_NAME    L"\\Device\\PawPaths"
#define PAWPATHS_LINK_NAME      L"\\DosDevices\\PawPaths"
#define PAWPATHS_WIN32_NAME     L"\\\\.\\PawPaths"

#define PAWPATHS_MAX_RULES      128
#define PAWPATHS_MAX_NAME       128     /* characters, with the final zero */

/* Both are relative to the profile folder of the user who asks, with the same last part:
   "My Documents\My Games" and "Saved Games\My Games". */
typedef struct _PAWPATHS_RULE
{
    WCHAR From[PAWPATHS_MAX_NAME];
    WCHAR To[PAWPATHS_MAX_NAME];
} PAWPATHS_RULE, *PPAWPATHS_RULE;

/* in: PAWPATHS_RULEs, or nothing. They replace all earlier ones of this user. */
#define IOCTL_PAWPATHS_SET_RULES \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900, METHOD_BUFFERED, FILE_ANY_ACCESS)
