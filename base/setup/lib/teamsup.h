/*
 * PROJECT:     PawOS Setup Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Installing on a team of drives
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

/* TRUE if this is the device name of a team. Id gets its 16 bytes as they are on disk. */
BOOLEAN
NTAPI
GetTeamId(
    _In_ PCWSTR DeviceName,
    _Out_writes_opt_(16) PUCHAR Id);

BOOLEAN
NTAPI
IsTeamPartition(
    _In_ PPARTENTRY PartEntry);

NTSTATUS
NTAPI
FormatTeamBootPartitions(
    _In_reads_(Count) const ULONG* Disks,
    _In_ ULONG Count);

NTSTATUS
NTAPI
InstallTeamBootManagers(
    _In_ ARCHITECTURE_TYPE ArchType,
    _In_ PPARTLIST List,
    _In_ PPARTENTRY SystemPartition,
    _In_ PVOLENTRY InstallVolume,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCUNICODE_STRING DestinationArcPath);

/* EOF */
