# Disc images (ISO files)

Right-click an `.iso` file and choose **Mount** (a double-click does the same). It becomes a drive of its own, with a
letter, and opens. Right-click that drive and choose **Eject** to take it away again. The file itself is never changed.
Several can be in at once. They are gone after a restart, like on Windows.

Mounting doesn't start the program on the disc by itself. That stays up to you.

## How it works

| Part | What it does |
|---|---|
| `drivers/storage/pawdisc` | The pretend disc drive. Each mounted file becomes one drive that answers the commands of a real one (SCSI/MMC), so `cdrom.sys`, the drive letters and the file systems (ISO 9660, Joliet, UDF) need to know nothing about it |
| `dll/win32/virtdisk/iso.c` | Windows' own calls for this: `OpenVirtualDisk`, `AttachVirtualDisk`, `DetachVirtualDisk`, `GetVirtualDiskPhysicalPath` and so on. Installers and other programs that mount ISO files on Windows use the same ones |
| `base/applications/mountiso` | The menu entry. Scripts can use it too: `mountiso /quiet file.iso`, `mountiso /eject /quiet file.iso` |
| `boot/bootdata/hivecls.inf`, `hivesys.inf` | The file type and the driver's registry entries |

`virtdisk.dll` opens the file with the rights of whoever asks and gives the open file to the driver. So nobody can mount
a file they aren't allowed to read, and no administrator is needed. A program that mounts a file without
`ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME` loses the drive when it closes its handle or ends.

`mountiso` turns a file down that is shorter than the disc in it says: a download that stopped halfway. The calls in
`virtdisk.dll` don't check that.

The size decides which disc the drive says is in it: CD, DVD or Blu-ray.

## What it doesn't do

- Only plain images (2048 bytes a sector). No `.bin`/`.cue`, `.nrg`, `.mdf`, and no music tracks.
- Old copy protection that looks for flaws in the real disc (SafeDisc, SecuROM) finds none in an ISO file.
- Virtual hard disks (`.vhd`, `.vhdx`): `OpenVirtualDisk` says it has no provider for them.
- Nothing is written to a mounted disc.

## Repairs in other parts that came with it

They help real disc drives too.

- `udfs`: a drive with a UDF disc in it can be unplugged. The driver didn't pass that news on, and PawOS crashed.
- `mountmgr`: disc drives on USB and SATA count as removable. Before, it looked for a mount point database on the disc,
  and if the drive was unplugged at that moment, both waited for each other forever (several cores).
- `sptilib`: programs that send SCSI commands themselves (burners, old games) see the drive's own error, 32-bit ones get
  their data in the right place, and a bad address no longer crashes the PC.
- `shell32`, `rshell`: drives that come and go show up in an open My Computer at once. Nothing on a new drive is started
  from there any more, `autoplay.exe` asks first. Eject works while a window shows the disc, a window on a drive that is
  gone returns to My Computer, and the next disc under the same letter shows its own name.
- `pawkit`: tells My Computer when a disc is put in or taken out.
- `win32k`: several cores, any program: a new drawing context could lose its data the moment another thread threw an old
  one away. Programs crashed or painted nothing at random.
- `user32`: looking for the icon of a file that can't be read (a scratched disc) no longer crashes Explorer.

The command sets come from the public SCSI and MMC standards, the calls from Microsoft's public documentation.
