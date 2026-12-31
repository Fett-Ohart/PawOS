/*
 * PROJECT:     PawOS Audio Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Remembers the volume and mute the user gave a program
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 */

#pragma once

typedef struct _PROGRAM
{
    WCHAR User[128];            /* SID */
    WCHAR Path[1024];
} PROGRAM, *PPROGRAM;

VOID
IdentifyProgram(HANDLE Process, PPROGRAM Program);

BOOL
RecallVolume(const PROGRAM *Program, BOOL Recording, float *Volume, PULONG Mute);

VOID
RememberVolume(const PROGRAM *Program, BOOL Recording, float Volume, BOOL Mute);

/* The made-up device the user sent a program to. Zero: none. */
VOID
RecallDevice(const PROGRAM *Program, BOOL Recording, GUID *Device);

VOID
RememberDevice(const PROGRAM *Program, BOOL Recording, const GUID *Device);
