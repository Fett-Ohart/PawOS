# PawOS beside another system

PawOS can live on the same drive as Linux, SteamOS or Windows. It uses empty space and leaves the rest alone. This is for
PCs that start with UEFI and have a GPT drive, which is nearly every PC made since about 2013.

## Installing

1. In the other system, or from its live stick, make room and leave it **empty**: no partition, not formatted.
2. Start from the PawOS stick or disc and open *Install PawOS*. At the step with the drives, Setup suggests the largest
   empty space. Check that the line says *Unpartitioned space*. Don't press *Delete* or *Team Up...* here: teaming erases
   whole drives.
3. When the PC restarts, leave the stick in. It finds the new PawOS, starts it by itself after ten seconds, and adds it to
   the end of the PC's boot menu. Any key uses the stick instead.

After that the PC starts the other system, as always. To start PawOS, pick it in the PC's boot menu (often F12, F11, F9, F8
or Esc right after switching on), or start from the stick.

From Linux the entry can also be made by hand, with the drive and the number of the partition called PawOS's EFI partition:

    sudo efibootmgr -c -d /dev/nvme0n1 -p 9 -L PawOS -l '\EFI\BOOT\bootx64.efi'

## Taking it off again

Delete the two partitions of PawOS (300 MB and the big one) with any partition tool, and the entry *PawOS* in the boot menu.
Nothing else was changed.

## What PawOS does with things that aren't its own

- **The start of the other system.** Setup makes an EFI system partition for PawOS alone. It uses an existing one only if it
  is empty or was made by PawOS before (`IsEfiSystemPartitionForUs` in `base/setup/lib/utils/partlist.c`). It holds a
  `PawOS.txt` that says what it is; the loader on the stick looks for that file (`boot/freeldr/freeldr/arch/uefi/uefistart.c`).
- **Btrfs volumes** that PawOS didn't make are read-only. PawOS marks its own in the padding of the superblock
  (`PAWOS_MADE_MAGIC` in `btrfs_drv.h`). To write to another one, set the value `Readonly` (DWORD) to 0 in
  `HKLM\SYSTEM\CurrentControlSet\Services\btrfs\its-id`. Not while Linux is asleep (hibernated), and not after it lost power:
  our driver throws away the log that Linux would replay.
- **ext2, ext3 and ext4 volumes** are read-only (`WritingSupport` and `Ext3ForceWriting` under `Services\Ext2fs\Parameters`).
- **NTFS volumes** are read-only.
- **FAT volumes** can be written to, but the check at startup only repairs the drive that PawOS runs from. For another one:
  `chkdsk X: /F`.

## What doesn't work

- A PC that starts the old way (BIOS, "CSM" or "Legacy"): Setup refuses a GPT drive there.
- If you made a partition for PawOS instead of leaving empty space, and there is no room left for the 300 MB: delete that
  partition in Setup, then choose the empty space.
- PawOS takes the PC's clock for local time, Linux for universal time. One of the two may be some hours off.
