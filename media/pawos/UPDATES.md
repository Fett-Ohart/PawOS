# Updates

The window is **PawOS Update** (`pawupdate.exe`). It is in the Start menu, in the Control Panel and on a tab in System
Properties, both called Automatic Updates, where Windows XP had them. The code is in `base/applications/pawupdate`.

- Nothing goes in unless the user presses the button, and the PC never restarts by itself.
- PawOS looks when it is asked to, or once a week if the user turned that on. Looking asks GitHub for a file, and sends
  nothing about the user or the PC.
- It goes in while the PC shuts down, into a copy of the system. If that copy doesn't start well, the next start is the
  PawOS from before. One press takes an update off again, until the next one goes in.
- After its first good start PawOS looks again for a driver for everything that had none (`TryDevices` in `service.c`), because
  the update may have brought one. Without that, a device that once found no driver is never tried again.
- An update has to be signed with our key. A PawOS that was built without a key (`keys.h` is empty) doesn't take any.
- It needs PawOS on a Btrfs drive. Anybody else gets a button to our download page.

Paw Guard's signed lists use the same tool and the same key: `pawupdate /lists` gets the newest set and ends with 0 if
`HKLM\SOFTWARE\Rune Paw\PawOS\Lists`, `Folder`, names it. That folder is always a complete and checked set. ClamAV's own lists
don't come this way, `freshclam` gets them from ClamAV.

How to make one: [update/README.md](update/README.md). What the files look like, and how it goes in:
`base/applications/pawupdate/FORMAT.md`.

## From a folder or a stick

"From a folder..." in the window takes the files of an update from any folder. They have to be signed just the same.
For test PCs there is `pawupdate /from D:\update`: no window and no questions, it gets the update ready for the next shutdown.
It ends with 0 if that worked, 9 if this PawOS is as new, or another number from `PE_ERROR` in `pawupdate.h`. The PC doesn't
restart by itself: `shutdown -r -t 0` does it.

## Testing

- `sh base/applications/pawupdate/tests/run.sh` checks the part that reads what came from the internet, on any Linux.
- Test builds have a key of their own: `make_update.py key test.pem --no-password` makes one, and
  `cmake -DPAWOS_UPDATE_TEST_KEY=<what "make_update.py show test.pem" says>` builds a PawOS that believes it. A PawOS that others
  get is built without, so it never takes an update from a test key.
- Each test build needs a higher version, up to four numbers: `cmake -DPAWOS_VERSION=0.1.0.7`.
- `HKLM\SOFTWARE\Rune Paw\PawOS\Updates`, `Source` = `http://10.0.2.2:8000/` gets updates from the PC a virtual one runs on
  (all files side by side there).
