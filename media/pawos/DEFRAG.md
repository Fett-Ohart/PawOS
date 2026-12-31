# Disk Defragmenter

In the places Windows XP had it: Start > All Programs > Accessories > System Tools, the Tools tab of a drive's Properties,
and `dfrg.msc`. For the command prompt there is `defrag C:` (`-a` only looks, `-v` says more).

| Drive | What *Defragment* does |
| --- | --- |
| Hard drive | Puts broken files back in one piece, then moves files up to fill the gaps |
| SSD | The button says *Clean Up*. It tells the SSD which room is free (TRIM). No file is ever moved or rewritten |
| Doesn't say what it is | Only *Analyze*. Nothing is moved on a guess |

It works on Btrfs and FAT32. NTFS and exFAT are left alone, and so is every Btrfs drive that PawOS didn't make (it mounts
those only for reading, see [BESIDE.md](BESIDE.md)).

**Pressing it often does no harm.** Telling an SSD which room is free writes no files to it, and if no room was freed since
the last time, nothing is sent at all. A tidy hard drive isn't touched either. The window says so in both cases.

**The blocks are real.** Each one is a part of the drive and gets the color of what the file system says lies there. They
change when a file has been moved, not on a timer.

## How it works

- `base/applications/defrag`: `engine.c` does the work, for the window (`dfrgui.c`) and the command (`defrag.c`).
- **Btrfs**: `drivers/filesystems/btrfs/defrag.c`. The bytes are copied as they are, compressed or not, and checked against
  their checksums. Then the file points to the copy. The old place stays taken until the change is safely on the drive, so a
  power cut leaves every file whole. What a paw print (a snapshot from Backup) or another file shares is never moved: it
  would take up room twice from then on. Such a file can stay in pieces.
- **FAT32**: the calls Windows has for this (`FSCTL_MOVE_FILE`), already in the driver. Cleaning up an SSD goes through
  `FSCTL_FAT_TRIM_FREE_SPACE` (`sdk/include/reactos/drivers/fastfat/fattrim.h`), so the drive needn't be locked.
- **What kind of drive it is** comes from the drive: how fast it spins, or that it doesn't. SATA drives answer through
  `storahci`, which also turns the cleanup into SATA's own TRIM.

## What isn't done

- Only tried in QEMU, with pretend SATA drives, and not with drive teams.
- A USB case often hides what is inside. Those drives count as "doesn't say".
- Folders, the page file and Btrfs' own tables stay where they are.
- There's no schedule. It runs when somebody presses the button.
