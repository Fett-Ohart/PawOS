# Drive teams

Several drives can work as one. PawOS calls that a team. It is what other systems call RAID or a storage pool, without
the homework: tick the drives, say what matters most, done.

| Team | What happens | Room | One drive dies |
| --- | --- | --- | --- |
| **Safe** | Everything is kept twice, on two different drives | half of all the drives together, less if one is much bigger than the rest | nothing is lost |
| **Fast** | All drives read and write at the same time | all drives; once the smallest is full, the others carry on without it | everything is lost |
| **One big drive** | The room is added up, whatever the sizes | all drives | everything is lost |

Two to eight drives, of different sizes and kinds if need be. A safe team is not a backup: it helps against a dead drive,
not against a deleted file.

## Where it is

- **Setup**, at the step with the drives: *Team Up...*. PawOS can be installed on the team, and then every drive of it can
  start the computer.
- **Drives** (`drives.exe`, also what `diskmgmt.msc` opens): all drives and teams and how they are doing, *Team Up Drives...*,
  and *Replace Lost Drive...* when a safe team has lost one.

Making a team erases its drives, at once and not only at the end of Setup. Both windows ask first and name the drives.

## How it works

A team is a Btrfs file system on several drives, in the normal Btrfs format. Linux opens it, and PawOS opens teams made on
Linux (RAID0, RAID1, RAID10, "single" and "dup"), but only for reading, see [BESIDE.md](BESIDE.md). Its own tables are kept twice in every team, also in a fast one.

- `sdk/lib/driveteam` makes teams and swaps drives, `teamdlg.c` there is the window. Setup and Drives share both.
- `sdk/lib/fslib/btrfslib` formats (`BtrfsFormatTeam`).
- `drivers/filesystems/btrfs` gives a team one device, `\Device\Btrfs{id}`. The partitions it consists of get no letter.
- `boot/freeldr` reads teams under the name `btrfs(id)`, so `SystemPath` can be `btrfs(id)\ReactOS`.

### When a drive is missing

- A safe team opens anyway and goes on working. Fast and big teams stay closed until the drive is back.
- When the drive comes back, everything it missed is copied to it, while you work. That is what the *team history* is for, a few bytes
  at the end of the padding of the superblock (`team_history` in `btrfs_drv.h`): which drives were gone, and what they last knew.
  Other systems ignore it.
- If both halves of a safe team were used on their own, they no longer agree. The one with the newer history wins, the other is left out
  and shows as missing. It has to be erased and added again.

## What isn't done

- Files without checksums (the page file, and files marked "nocow") aren't brought up to date on a drive that was away.
- The boot loader reads the kinds listed above, not RAID5, RAID6 or RAID1C3/C4.
- Arrays made by a mainboard's setup menu (AMD RAID, Intel RST) aren't recognized.
- A team can't be grown or changed into another kind from the windows yet. Btrfs itself can.
