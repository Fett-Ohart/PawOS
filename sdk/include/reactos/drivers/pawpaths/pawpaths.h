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

/* in: a ULONGLONG with the handle of an event. It is set whenever one of the caller's installers
   is done, for as long as this handle to the driver is open. */
#define IOCTL_PAWPATHS_WAKE \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* What one installer made: a character that is the number of the program in it that did it, then
   "C:\Path\file", with a backslash at the end if it is a folder. What is in such a folder isn't
   listed. An empty name is the end. */
typedef struct _PAWPATHS_PLACED
{
    ULONG NotAll;       /* there was too much */
    WCHAR Names[ANYSIZE_ARRAY];
} PAWPATHS_PLACED, *PPAWPATHS_PLACED;

#define PAWPATHS_PLACED_SIZE    (300 * 1024)    /* bytes, holds the longest list */

/* out: the PAWPATHS_PLACED of an installer that is done. The driver forgets it. Ask until there
   are no more. */
#define IOCTL_PAWPATHS_TAKE_PLACED \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x902, METHOD_BUFFERED, FILE_ANY_ACCESS)
