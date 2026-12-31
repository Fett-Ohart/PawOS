# Backup

"Follow your tracks back": PawOS keeps earlier days of the whole computer, and can go back to one of them. In the Start menu
it is called **Backup** (`pawbackup.exe`).

| | What it is | Helps against |
| --- | --- | --- |
| **Paw print** (track) | A picture of the PawOS drive, on the same drive. Takes a second and almost no room. | a bad update or driver, a deleted file |
| **Backup disk** | A whole copy on another drive. After the first time only what is new gets copied. | all that, and a broken, lost or wiped PC |

- **Every day at 3 AM**, or as soon as the PC is on after that: a paw print, and a copy if the backup disk is there.
- **Before installing programs** from the Applications Manager: a paw print.
- Both are switches in the window.
- **Go back to this day** saves the present first, puts the day together next to it, and only then switches over, with one
  number on the drive. A power cut on the way leaves the PC as it was. You can go back from going back.
- **Just get one file** opens the day as a folder, or searches it on the backup disk.
- **Lock**: the backup disk can be locked with a code of 25 letters. The PC remembers it. Whoever loses both the PC and the
  code can't open the backup, and neither can we.
- **New keys on the way**: for after a break-in. Everything on the backup disk is locked anew and the old code stops working.

## Restore onto an empty PC

Install PawOS, open Backup, *Choose a backup disk*, pick the backup that is on it, type the code, pick a day, *Go back*.

## What it needs, and what it doesn't do

- PawOS on a **Btrfs** drive, which is what Setup picks. On FAT32 the window says so and does nothing.
- Only the PawOS drive is copied. Games and files on other drives aren't in it.
- Left out: the page file, the sleep file, folders for temporary files.
- A bigger or smaller drive, another kind of drive, BIOS or UEFI don't matter for going back. A PC with quite different
  hardware may ask for drivers.

## How long days are kept

On the PawOS drive: 14 days, 30 paw prints at most, fewer when the drive is nearly full. On the backup disk: every day for two
weeks, then one a week for three months, then one a month. When the disk is full the oldest go first.

## How it works

- A paw print is a read-only Btrfs snapshot in the hidden folder `C:\$Tracks`.
- Going back makes a normal copy (snapshot) of it and sets it as the drive's default subvolume. FreeLoader reads that number
  and hands it to the kernel (`/SUBVOL=`), and the Btrfs driver starts from there. After that, the drive's first folder shows
  up as the hidden `C:\$Root`. What isn't needed any more is tidied away five minutes after a good start, never before.
- The backup disk can have any file system. What is on it: `base/applications/pawbackup/FORMAT.md`.
- Each time a thirtieth of the backup disk is read again. What is broken is copied anew from the PC if it is still there.

## For testers

`pawbackup /list`, `/now "Name"`, `/verify <day> <folder>` (compares every file with its rights, times, streams and content),
`/check` (reads the whole backup disk). All commands are at the top of `base/applications/pawbackup/main.cpp`; what they say
also goes to the debug log, except the code.
