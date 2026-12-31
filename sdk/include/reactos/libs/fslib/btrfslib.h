/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS BtrFS filesystem library
 * FILE:        include/reactos/libs/fslib/btrfslib.h
 * PURPOSE:     Public definitions for BtrFS filesystem library
 */

#ifndef __BTRFSLIB_H
#define __BTRFSLIB_H

#include <fmifs/fmifs.h>

BOOLEAN
NTAPI
BtrfsChkdsk(
    IN PUNICODE_STRING DriveRoot,
    IN PFMIFSCALLBACK Callback,
    IN BOOLEAN FixErrors,
    IN BOOLEAN Verbose,
    IN BOOLEAN CheckOnlyIfDirty,
    IN BOOLEAN ScanDrive,
    IN PVOID pUnknown1,
    IN PVOID pUnknown2,
    IN PVOID pUnknown3,
    IN PVOID pUnknown4,
    IN PULONG ExitStatus);

BOOLEAN
NTAPI
BtrfsFormat(
    IN PUNICODE_STRING DriveRoot,
    IN PFMIFSCALLBACK Callback,
    IN BOOLEAN QuickFormat,
    IN BOOLEAN BackwardCompatible,
    IN MEDIA_TYPE MediaType,
    IN PUNICODE_STRING Label,
    IN ULONG ClusterSize);

/* What several drives do together */
typedef enum _BTRFS_TEAM_KIND
{
    BtrfsTeamFast,      /* the files are spread over all drives: fast, but one broken drive takes everything along */
    BtrfsTeamSafe,      /* every file is on two drives: one of them may break */
    BtrfsTeamBig        /* the drives are used one after the other, as one big drive */
} BTRFS_TEAM_KIND;

#define BTRFS_TEAM_MAX      8
#define BTRFS_TEAM_MIN_SIZE (512ULL * 1024 * 1024)

/**
 * @brief
 * Formats several volumes as one Btrfs file system. Everything on them is lost.
 *
 * @param[in] Drives
 * NT paths of the volumes, such as \Device\Harddisk0\Partition1.
 *
 * @param[out] FileSystemId
 * Receives the id of the new file system. The driver calls it \Device\Btrfs{id}, with
 * the bytes of the id written out in memory order.
 */
NTSTATUS
NTAPI
BtrfsFormatTeam(
    _In_reads_(Count) PCUNICODE_STRING Drives,
    _In_ ULONG Count,
    _In_ BTRFS_TEAM_KIND Kind,
    _In_opt_ PUNICODE_STRING Label,
    _Out_opt_ GUID* FileSystemId);

#endif /* __BTRFSLIB_H */
