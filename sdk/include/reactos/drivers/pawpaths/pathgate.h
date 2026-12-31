/*
 * PROJECT:     PawOS tidy folders
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The one door between the kernel and pawpaths.sys
 */

#pragma once

/* Asked before a file system sees the name of a file that is about to be opened. Folder is the
   name of the folder a relative name starts from, or NULL. TRUE means: use NewName instead, a
   full name on the same volume. The kernel frees its buffer with ExFreePool. */
typedef
BOOLEAN
(NTAPI *PPAW_PATH_GATE)(
    _In_ PDEVICE_OBJECT Volume,
    _In_opt_ PCUNICODE_STRING Folder,
    _In_ PCUNICODE_STRING Name,
    _Out_ PUNICODE_STRING NewName);

/* Can be set once per start. The driver that sets it must never unload. */
NTSTATUS
NTAPI
PawSetPathGate(
    _In_ PPAW_PATH_GATE Gate);
