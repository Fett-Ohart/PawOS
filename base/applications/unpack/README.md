# unpack.exe, the PawOS archive helper

Opens zip, 7z, rar, tar, gz, bz2, xz and zst files for the folder windows. It has no window of its own:
`dll/shellext/zipfldr` puts "Extract here" and "Extract All..." in the right-click menu and starts it.

- It is a separate program so that a nasty archive can only crash this helper, never Explorer.
- The reading is done by libarchive (`sdk/lib/3rdparty/libarchive`).
- Files are first extracted to a hidden `~unpackXXXX` folder and moved into place when all is well.
  Nothing is ever replaced: a second "Holiday" becomes "Holiday (2)".
- One thing inside the archive comes out as it is. Several things get a folder with the archive's name.

## What it guards against

| Trick | Answer |
|---|---|
| Names such as `..\evil.exe`, `C:\evil.exe` or `file:stream` | `safename.h`: left out or made harmless. The zip wizard uses it too |
| Links that point outside the folder | Never created |
| A tiny file that unpacks into something enormous | Asks after 1 GB if that is over 200 times the archive's size, and never fills the drive completely |
| Endless numbers of files | Asks after 100,000 |
| Damaged files | A file with a wrong checksum is thrown away. The user can keep the good ones |

## Not yet

- 7z and rar files with a password (libarchive can't open them). Zip files with a password work.
- Opening or dragging out a single file from the folder view.
