/*
 * PROJECT:     PawOS FAT file system
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Telling an SSD which room of a FAT drive is free, while the drive is in use
 */

#pragma once

/* On a handle of the volume that may manage it. In: FAT_TRIM_FREE_SPACE, out: how many clusters
 * the drive was told about. Clusters that belong to a file are left out, whatever the caller says. */
#define FSCTL_FAT_TRIM_FREE_SPACE CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 0xfa0, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* Nobody can make a file bigger meanwhile, so do it in small steps */
#define FAT_TRIM_MAX_CLUSTERS 65536

typedef struct _FAT_TRIM_FREE_SPACE
{
    ULONG StartingLcn;  /* counted like in FSCTL_GET_VOLUME_BITMAP */
    ULONG ClusterCount;
} FAT_TRIM_FREE_SPACE, *PFAT_TRIM_FREE_SPACE;
