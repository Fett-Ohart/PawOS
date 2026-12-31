/*
 * PROJECT:     PawOS drive teams
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Makes several whole drives work as one, for Setup and Disk Management
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#ifndef _DRIVETEAM_H
#define _DRIVETEAM_H

#include <fslib/btrfslib.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _DRIVETEAM_DISK
{
    ULONG Number;           /* N of \Device\HarddiskN */
    ULONGLONG Size;         /* In bytes */
    ULONG SectorSize;
    BOOLEAN Removable;      /* A stick or a card, not for a team */
    BOOLEAN External;       /* On USB: can be pulled out by accident */
    BOOLEAN HasSystem;      /* The running system is on it */
    WCHAR Model[64];
} DRIVETEAM_DISK, *PDRIVETEAM_DISK;

/* "\Device\Btrfs{" + id + "}" */
#define DRIVETEAM_NAME_LENGTH (15 + 36 + 2)

/* Looks at one disk. Fails if there is none of that number. */
NTSTATUS
NTAPI
DriveTeamQueryDisk(
    _In_ ULONG Number,
    _Out_ PDRIVETEAM_DISK Disk);

typedef struct _DRIVETEAM_INFO
{
    WCHAR Name[DRIVETEAM_NAME_LENGTH];
    ULONG Members;                  /* As many drives as belong to it */
    ULONG Missing;                  /* Of these, not here now */
    ULONG Disks[BTRFS_TEAM_MAX];    /* The numbers of those that are here */
} DRIVETEAM_INFO, *PDRIVETEAM_INFO;

/* The teams that are known now, one after the other. Returns FALSE after the last one. */
BOOLEAN
NTAPI
DriveTeamEnum(
    _In_ ULONG Index,
    _Out_ PDRIVETEAM_INFO Team);

/* If this open partition belongs to a team, writes the device name of the team and returns TRUE */
BOOLEAN
NTAPI
DriveTeamOfPartition(
    _In_ HANDLE Partition,
    _Out_writes_(DRIVETEAM_NAME_LENGTH) PWSTR Name);

/* How many bytes of files fit on a team. Zero if these drives can't form one. */
ULONGLONG
NTAPI
DriveTeamCapacity(
    _In_reads_(Count) const ULONGLONG* Sizes,
    _In_ ULONG Count,
    _In_ BTRFS_TEAM_KIND Kind);

/**
 * @brief
 * Erases whole disks and makes one team out of them.
 *
 * @param[in] Gpt
 * The kind of partition table the disks get. Only MBR starts on a PC with an old BIOS.
 *
 * @param[in] BootSize
 * If not zero, every disk gets a first partition of this many bytes for the boot loader.
 * It is not formatted here.
 *
 * @param[out] FileSystemId
 * The id of the team, see DriveTeamGetName().
 */
NTSTATUS
NTAPI
DriveTeamCreate(
    _In_reads_(Count) const ULONG* Disks,
    _In_ ULONG Count,
    _In_ BTRFS_TEAM_KIND Kind,
    _In_opt_ PCWSTR Label,
    _In_ BOOLEAN Gpt,
    _In_ ULONGLONG BootSize,
    _Out_ GUID* FileSystemId);

/* Writes the device name of the team, and waits up to WaitSeconds until it can be opened */
NTSTATUS
NTAPI
DriveTeamGetName(
    _In_ const GUID* FileSystemId,
    _Out_writes_(DRIVETEAM_NAME_LENGTH) PWSTR Name,
    _In_ ULONG WaitSeconds);

/* Opens the root folder of the team */
NTSTATUS
NTAPI
DriveTeamOpen(
    _In_ PCWSTR Name,
    _Out_ PHANDLE Root);

/* Erases a disk and puts it in the place of one that is missing from a safe team.
 * Returns once the files are being copied to it, see DriveTeamRepairProgress(). */
NTSTATUS
NTAPI
DriveTeamReplaceMissing(
    _In_ PCWSTR Name,
    _In_ ULONG NewDisk);

/* How far that is, in percent. 100 if nothing is going on. */
ULONG
NTAPI
DriveTeamRepairProgress(
    _In_ PCWSTR Name);

#ifdef __cplusplus
}
#endif

#endif /* _DRIVETEAM_H */
