/*
 * PROJECT:     PawOS Console Server DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Escape sequences, see vt.c
 */

#pragma once

NTSTATUS
VtWriteConsole(PFRONTEND FrontEnd,
               PTEXTMODE_SCREEN_BUFFER Buff,
               PWCHAR Buffer,
               DWORD Length);

VOID
VtFree(PCONSRV_CONSOLE Console);

BOOLEAN
VtProcessKey(PCONSRV_CONSOLE Console,
             PKEY_EVENT_RECORD Key);
