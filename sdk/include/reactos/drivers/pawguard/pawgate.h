/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The one door between the kernel and pawguard.sys
 */

#pragma once

/* Asked before a file becomes a program, DLL or driver in memory. The thread runs at PASSIVE_LEVEL,
   so it may wait, but not for a person: a driver that another driver needs is asked about while
   the kernel holds its load lock. Driver is TRUE if the kernel wants to load the file for itself.
   Anything but success stops the file. */
typedef
NTSTATUS
(NTAPI *PPAW_IMAGE_GATE)(
    _In_ PFILE_OBJECT FileObject,
    _In_ BOOLEAN Driver);

/* Can be set once per start. The driver that sets it must never unload. */
NTSTATUS
NTAPI
PawSetImageGate(
    _In_ PPAW_IMAGE_GATE Gate);
