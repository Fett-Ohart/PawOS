# PawOS beside another system

PawOS can live on the same drive as Linux, SteamOS or Windows. It uses empty space and leaves the rest alone. This is for
PCs that start with UEFI and have a GPT drive, which is nearly every PC made since about 2013.

## Installing

1. In the other system's live stick, or in the system itself if it can, make one of its partitions smaller and leave the
   room **empty**: no partition, not formatted. PawOS needs less than 1 GB for itself; 64 GB leaves room for programs and
   games, 30 GB is enough to try it. Setup never makes another system's partition smaller itself.
2. Start from the PawOS stick or disc and open *Install PawOS*. The page *Where should PawOS go?* names the systems it
   found, the drive, the size of the empty space and what stays as it is. *Install PawOS next to ...* needs nothing else.
   *Erase ... and give PawOS the whole drive* does what it says, after asking once more; it is offered when only one drive is
   in use. *Let me choose the drive and the partitions myself* opens the list of partitions. Don't press *Delete* or *Team Up...*
   there: teaming erases whole drives. Nothing is written before *Install* on the last page; *Cancel* leaves every drive as it
   was, also after *Delete*.
3. When the PC restarts, leave the stick in. It finds the new PawOS and starts it by itself after ten seconds. The other
   choice is the stick.

## Choosing what starts

The stick also puts PawOS first in the PC's boot order; all other entries stay behind it, in their order. So when the PC is
switched on, PawOS asks *What should this PC start?* and lists what it found on all built-in drives: PawOS, Linux, SteamOS,
Windows. After ten seconds it starts the one that was chosen last. A key stops the countdown.

The other systems are started from their own files, which nobody has touched. Windows is started by the PC itself (after one
restart), because it may keep its drive locked to that (BitLocker).

- **PawOS's question doesn't come, or it is broken:** pick the other system in the PC's own boot menu (often F12, F11, F9, F8
  or Esc right after switching on). It doesn't need anything of PawOS.
- **An update of the other system has put itself first:** start the PC from the PawOS stick once. That puts PawOS first
  again. Until then, PawOS is in the PC's own boot menu.
- **The other system should be first again:** change the boot order in the PC's setup, or from Linux: `sudo efibootmgr` shows
  the numbers, `sudo efibootmgr -o 0001,0004` sets the order.

Secure Boot has to be off: PawOS has no signature for it.

## PawOS on a USB stick

PawOS can also live on a stick of 16 GB or more that goes from PC to PC (32 GB is better). Everything stays on it: programs,
settings, drivers. It needs PCs that start with UEFI, and Secure Boot off.

1. Start from the install stick, with the other stick plugged in, too. Plug in no third one.
2. In Setup, pick *Install PawOS on the USB stick, to use it on any PC*. The choice is only there when exactly one stick
   besides the install stick is plugged in, and the drive inside the PC can't be erased meanwhile. Setup asks once more, because
   the stick gets erased.
3. At the restart, either leave both sticks in (the install stick offers *Start PawOS from the other USB stick* and does it by
   itself after ten seconds), or pick the new stick in the PC's own boot menu.
4. From then on, pick the stick in the boot menu of whatever PC it is in. Turn PawOS off before pulling it out.

On a stick, the loader doesn't ask what the PC should start, and changes nothing in the PC's firmware: no entry, no order.
The USB drivers have to start first on every PC, so their INFs say start type 0, like `hivesys.inf`. A driver from a maker that
replaces them with start type 3 would stop the stick from starting (0x7B).

## Taking it off again

From Linux: `sudo efibootmgr` shows the number of the entry *PawOS*, `sudo efibootmgr -b 0004 -B` removes it (with your
number). Then delete the two partitions of PawOS (about 260 MB, and the big one) with any partition tool. Nothing else was
changed. If the entry stays, the PC skips it when its partition is gone.

## What PawOS does with things that aren't its own

- **Drives without partitions that aren't blank** (a backup, an encrypted drive, one of a RAID): Setup never offers them, and
  asks before it uses one (`HoldsUnknownData` in `base/setup/lib/utils/partlist.c`).
- **A setup that runs by itself** (`UnattendSetupEnabled = yes`) stops and asks like any other as soon as the drive isn't
  blank. `UseDriveWithData = yes` switches that off, for test discs only.
- **Partition numbers** stay the same for Linux, also when there are gaps between them.
- **The start of the other system.** Setup makes an EFI system partition for PawOS alone. It uses an existing one only if it
  is empty or was made by PawOS before (`IsEfiSystemPartitionForUs` in `base/setup/lib/utils/partlist.c`). It holds a
  `PawOS.txt` that says what it is; the loader on the stick looks for that file (`boot/freeldr/freeldr/arch/uefi/uefistart.c`).
- **Btrfs volumes** that PawOS didn't make are read-only. PawOS marks its own in the padding of the superblock
  (`PAWOS_MADE_MAGIC` in `btrfs_drv.h`). To write to another one, set the value `Readonly` (DWORD) to 0 in
  `HKLM\SYSTEM\CurrentControlSet\Services\btrfs\its-id`. Not while Linux is asleep (hibernated), and not after it lost power:
  our driver throws away the log that Linux would replay.
- **ext2, ext3 and ext4 volumes** are read-only (`WritingSupport` and `Ext3ForceWriting` under `Services\Ext2fs\Parameters`).
- **NTFS volumes** are read-only.
- **FAT volumes** can be written to. One that we only looked at isn't changed at all, not even its dirty mark.
  The check at startup only repairs the drive that PawOS runs from. For another one:
  `chkdsk X: /F`.

## What doesn't work

- A PC that starts the old way (BIOS, "CSM" or "Legacy"): Setup doesn't install next to another system there.
- Starting PawOS from GRUB's menu: Linux doesn't add it there by itself.
- If you made a partition for PawOS instead of leaving empty space, and there is no room left for the 300 MB: delete that
  partition in Setup, then choose the empty space.
- PawOS takes the PC's clock for local time, Linux for universal time. One of the two may be some hours off.
