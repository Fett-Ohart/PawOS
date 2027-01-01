# Add your own driver

For anybody who wants to put another Linux driver on the graft. You need a Linux PC with gcc, Python 3 and the PawOS build tools; no real hardware.

## The idea in four lines

- Linux's files are never edited. If one doesn't compile or misses a function ("a word"), our side changes.
- `kernel/` holds what every driver shares. `kernel/families/NAME/` holds what one kind of driver shares (network, USB, Bluetooth).
- One small file on PawOS's side (the "frame") makes the result look like a normal PawOS driver: `plain/`, `video/`, `ndis/`.
- Both sides meet only in `include/graft/host*.h`, in plain C. No Linux header and no NT header there.

## Steps

1. **Get Linux.** `linux-7.4.tar.xz` from kernel.org (the number in `linux/VERSION`), check its sha256, unpack. Call the folder LINUX.
2. **Family.** Does `kernel/families/` have one that fits? If your driver needs Linux settings that the common ones don't have, use or make a family; never add to the
   common `kernel/settings.txt`, because that changes the insides of AMD's and NVIDIA's drivers too. A family is a folder with
   - `settings.txt`: `CONFIG_X=y` lines, only what differs from the common ones,
   - `files.txt`: Linux files to add, and `without PREFIX` lines for common ones you don't want (`without drivers/gpu/`, `without OWN/drm.c`),
   - any `*.c`: your part of the translator,
   - `include/`: stand-ins for Linux headers, found before all others. `include/graft/config.h` is made by `tools/new-linux.py settings LINUX`.
3. **Folder for the driver** with a `CMakeLists.txt` and an `.rc`. Shape:
   ```
   graft_kernel_object(lxthing FAMILY net SOURCES ${GRAFT_LINUX}/drivers/.../thing.c)
   add_grafted_driver(lxthing plain/plain_glue.c ${lxthing_OBJ} lxthing.rc "What it is")
   set_target_properties(lxthing lxthing_host PROPERTIES EXCLUDE_FROM_ALL TRUE)
   ```
   `FAMILY a b` takes several families; the first one's settings count. Add the folder at the end of `CMakeLists.txt` here once it links.
   **USB gadgets:** `FAMILY usb` and `add_grafted_usb_driver(lxthing ${lxthing_OBJ} lxthing.rc "What it is")`, no glue of your own needed; `xpad/` is the example.
   **USB network adapters and Wi-Fi sticks:** `FAMILY net usb usb-net` (Wi-Fi: `net wifi wifi-chips usb usb-net`) with the ordinary network macros; `usbnet/` is the example.
   **Settings that make it dependable** go into `OPTIONS "name=value ..."` of the network macros. The `.inf` comes from `tools/make-inf.py`, so that the maker's driver wins over ours.
   NT starts it for a gadget like any USB driver, so it needs an `.inf` with the gadget's `USB\VID_...&PID_...`. For a gadget with several functions name the whole
   gadget there, not one `&MI_..` piece: Linux wants to see all of it. If the other functions should stay with PawOS's own drivers, as a webcam's microphone
   does, name the piece: Linux then sees a gadget with only that function (`lxuvc/`).
   Programs that talk to the gadget through a door of yours: define `GRAFT_USB_DOOR` and write the five functions in `include/graft/usb_door.h`.
4. **Compile and count.** `python3 tools/new-linux.py try LINUX --family net`, then `... words LINUX --family net`. The second lists every missing word,
   who asks for it, and which Linux file has it. Work until the list is empty:
   - Linux's own file does the job and brings few new words: add it to your `files.txt`.
   - It touches threads, memory, interrupts, devices: write it in your family's `.c`.
   - Nobody will call it: `NOTHING(word)` or `REFUSE(word)` as in `kernel/missing.c`. Using it writes `MISSING WORD` to the log.
5. **Copy** exactly the Linux files that are needed: `try LINUX` without words or family (compiles everything), then `take LINUX`.
6. **Build:** `ninja lxthing`. Then start it in a VM: `sc create lxthing type= kernel binPath= C:\...\lxthing.sys`, `sc start`, `sc stop`. Turn on `GRAFT_DEBUGCON`
   to see its messages with `-debugcon file:NAME`, or put a path into the service's registry value `LogFile`.
7. **Prove it.** One and four cores, start and stop several times, data that you compare byte by byte. Write what you saw into `STATUS.md`:
   *real*, *enough* or *nods* for each part, *seen* or *read* for the test, and what you did **not** test.

## Traps that cost us hours

- A word that "nods" (says "fine", does nothing) looks like success. Say in the log when one is used, or refuse.
- `long` is 64 bits on Linux's side and 32 on ours. Never put it into `host*.h`.
- Linux's handlers run in a DPC here, not in the interrupt. You can't sleep there, and neither can Linux.
- `_SEH2_TRY` catches nothing unless `${PSEH_LIB}` is linked to the target that compiles it. `add_grafted_driver` does that for its own parts.
- NT hands out one interrupt per card. Drivers fall back to that if `pci_enable_msix_range` refuses; make it refuse, not nod.
- Each `.sys` carries its own copy of the translator. Two grafted drivers can't call each other. If one needs another's Linux code, take both families into one `.sys`.
- Linux's firmware files stay out of this public repo. They are read from `system32\drivers\firmware`.
- `new-linux.py take` rewrites the folder `linux/`. After a merge, run `try` and `take` again instead of solving conflicts in there by hand.
- Linux's setup program leaves out what nobody asked for, even settings that are normally on. A driver can compile, link and load without its PCI part. Look for `default y` in its `Kconfig`.
- `FOLDERS` in a driver's `CMakeLists.txt` names folders below `linux/` where its files look for their own headers.
- A Linux function with a parameter called `jiffies` calls it as a function, because ours is a macro. `kernel/include/linux/jiffies.h` leaves the macro out for such files
  (`GRAFT_FILE_<file>`).
- PawOS starts with `ntkrnlmp.exe` and `halmp.dll`. Replacing only `ntoskrnl.exe` on a disc tests nothing.
- A driver that has never met its card gets `CAREFUL` in CMakeLists.txt: it isn't on the disc and stays off until somebody starts it (registry value `Careful`).
- Never touch an adapter or card after its stop, NT may still ask. Look at `Enter` in `ndis/ndis_glue.c`.

## House rules

Commit messages carry `[skip ci]`. Nothing from leaked or taken-apart Windows code. A driver goes on the disc only after it has run in a VM, and on a real PC only when Fett says so.
