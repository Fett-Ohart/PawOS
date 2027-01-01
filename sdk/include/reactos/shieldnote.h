/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How the Shield gets to start before everything else, and never more than once into the same trouble
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * Before the drives are there, the Shield can neither read nor write that a start went wrong. So FreeLoader does it.
 * After a start that went well, the Shield leaves a note "ready". FreeLoader takes it back before it starts PawOS and says
 * /SHIELDEARLY: the Shield comes up before the other drivers. If the note is found taken at the next start, that one
 * didn't get far enough to renew it, and FreeLoader says /SHIELDFAILED. Without a note the Shield starts later, as it does
 * the first time on a PC, and remembers trouble in a file.
 *
 * It is the same kind of note as an update's (pawtry.h), at a place of its own. Tries: 1 ready, 0 taken. Subvolume: the
 * tree of files the Shield did well in, so the one of an update has to show first that it works, too.
 *
 * Written by the Btrfs driver (FSCTL_BTRFS_SET_SHIELD), read and taken in boot/freeldr/freeldr/lib/fs/btrfs.c.
 */

#pragma once

#include <reactos/pawtry.h>

#define SHIELDNOTE_OFFSET   0xE000
#define SHIELDNOTE_MAGIC    0x31444C4548535750ULL
