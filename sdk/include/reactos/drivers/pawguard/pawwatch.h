/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How the kernel tells pawguard.sys what programs do to files
 */

#pragma once

typedef enum _PAW_FILE_ACT
{
    PawFileReplacing,   /* about to be opened in a way that empties it. Not open yet, only the names are there. */
    PawFileWriting,     /* Data, Length, Offset */
    PawFileRenaming,    /* Data, Length: the caller's FILE_RENAME_INFORMATION */
    PawFileDeleting,    /* not open yet if bOpen is FALSE */
    PawFileCutting,     /* gets a new end. Offset: where */
    PawFileMapping,     /* into memory, to write there */
    PawFileUnmapped,    /* again. Maybe the handle is closed already. */
    PawFileClosing,     /* the last handle. Nobody may wait here. */
} PAW_FILE_ACT;

typedef struct _PAW_FILE_EVENT
{
    PAW_FILE_ACT Act;
    BOOLEAN bOpen;
    PFILE_OBJECT FileObject;
    const VOID *Data;           /* in the program's memory: it may vanish or change at any time */
    ULONG Length;
    LARGE_INTEGER Offset;       /* -1: at the end, wherever that is */
} PAW_FILE_EVENT, *PPAW_FILE_EVENT;

/* Only called for real files and for programs, never for the kernel's own work. No locks are held
   and the thread runs at PASSIVE_LEVEL, so it may wait. Anything but success stops the act. */
typedef
NTSTATUS
(NTAPI *PPAW_FILE_WATCH)(
    _In_ PPAW_FILE_EVENT Event);

/* Can be set once per start. The driver that sets it must never unload. */
NTSTATUS
NTAPI
PawSetFileWatch(
    _In_ PPAW_FILE_WATCH Watch);

/* Reads from an open file, whatever it was opened for, and leaves its position alone.
   Buffer: non-paged and aligned to a page, so that it also works without the cache. */
NTSTATUS
NTAPI
PawReadFileObject(
    _In_ PFILE_OBJECT FileObject,
    _In_ ULONGLONG Offset,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG Read);
