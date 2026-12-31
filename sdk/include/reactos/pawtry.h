/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     "Try this one once": how an update asks FreeLoader to start from a new tree of files
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * An update makes a complete second tree (a Btrfs subvolume) and leaves the default one alone. This note, in the part of
 * the partition that Btrfs leaves to loaders, says which tree to try. FreeLoader takes one try off, writes that down, and
 * only then starts from it. When the new PawOS runs well it becomes the default and the note goes. If it doesn't, the next
 * start finds no tries left, and uses the old one. Nobody has to do anything for that, and no power cut can break it: the
 * default is a good system at every moment.
 *
 * Written by the Btrfs driver (FSCTL_BTRFS_SET_TRY), read and counted down in boot/freeldr/freeldr/lib/fs/btrfs.c.
 */

#pragma once

#define PAWTRY_OFFSET   0xF000              /* from the start of the partition; the superblock is at 0x10000 */
#define PAWTRY_MAGIC    0x3159525457415021ULL
#define PAWTRY_MOST     3                   /* more tries than this is no note of ours */

typedef struct _PAWTRY
{
    unsigned long long Magic;
    unsigned long long Subvolume;
    unsigned char FsId[16];                 /* of the superblock: a drive that was formatted anew has no old notes */
    unsigned int Tries;                     /* how many are left */
    unsigned int Check;                     /* PawTry_Check */
} PAWTRY;

static __inline unsigned int PawTry_Check(const PAWTRY *Try)
{
    const unsigned char *Bytes = (const unsigned char *)Try;
    unsigned int Hash = 2166136261u, i;     /* FNV-1a over everything before Check */
    for (i = 0; i < sizeof(*Try) - sizeof(Try->Check); i++)
        Hash = (Hash ^ Bytes[i]) * 16777619u;
    return Hash;
}
