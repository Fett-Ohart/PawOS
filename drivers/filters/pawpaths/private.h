/*
 * PROJECT:     PawOS tidy folders
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the two halves of pawpaths.sys share
 */

#pragma once

#include <ntifs.h>
#include <drivers/pawpaths/pathgate.h>
#include <drivers/pawpaths/pawpaths.h>

#define PP_TAG          'tpPP'

/* pawpaths.c */

/* Is Path the folder Folder, or something in it? */
BOOLEAN
PpIsIn(
    _In_ PCUNICODE_STRING Folder,
    _In_ PCUNICODE_STRING Path);

/* The SID a program runs with, never the one a server only borrows. Free with RtlFreeUnicodeString. */
NTSTATUS
PpGetSid(
    _In_ PEPROCESS Process,
    _Out_ PUNICODE_STRING Sid);

/* placed.c */

/* The lists, before anybody can ask; then the start, once nothing can go wrong any more */
VOID
PlPrepare(VOID);

VOID
PlStart(VOID);

VOID
NTAPI
PlFileNote(
    _In_ PDEVICE_OBJECT Volume,
    _In_opt_ PCUNICODE_STRING Folder,
    _In_ PCUNICODE_STRING Name,
    _In_ BOOLEAN IsFolder);

/* Sets Event whenever one of the caller's installers is done, until the handle is closed */
NTSTATUS
PlWake(
    _In_ PFILE_OBJECT FileObject,
    _In_ HANDLE EventHandle,
    _In_ KPROCESSOR_MODE Mode);

VOID
PlForget(
    _In_ PFILE_OBJECT FileObject);

NTSTATUS
PlTake(
    _Out_writes_bytes_to_(Length, *Written) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG_PTR Written);
