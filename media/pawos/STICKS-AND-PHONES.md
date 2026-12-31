# Sticks, memory cards and phones

## Big sticks and memory cards (exFAT)

Sticks above 32 GB and most camera cards come formatted as exFAT. PawOS reads and writes it, formats it (*Format* suggests
it for sticks and cards) and checks it (`chkdsk`). It can't be installed on it.

- `drivers/filesystems/exfat`: the driver. `core/` knows the format and nothing about PawOS, so it can be tested anywhere:
  `test/run.sh` builds it on Linux, pulls the stick out at thousands of points and looks what is left. The files beside
  `core/` connect it to the kernel.
- `sdk/lib/fslib/exfatlib`: formatting and checking, on top of the same `core/`. `dll/win32/uexfat` hands it to
  `format`, `chkdsk` and the Format window.
- `core/` started as Linux's `fs/exfat`, from the copy that Microsoft publishes (WSL2-Linux-Kernel, 6.6).

**Pulled out too early:** things are written in an order in which the stick makes sense at every moment. A file that was
being written may end early, but nothing older is lost. The "in use" mark goes away about a second after the last write.

**Patents:** Microsoft published the format in 2019 and put its exFAT patents into the Open Invention Network for Linux.
A few in the US run until 2028. That network covers Linux, not PawOS by name. To leave exFAT out, remove
`add_subdirectory(exfat)`, `add_subdirectory(uexfat)` and what the build then complains about.

## Phones and cameras on a cable

**Phone Photos** (`base/applications/phonepics`) opens when a phone or camera is plugged in: small pictures by month, one
button that copies everything new to *My Pictures*, under the name of the phone and the month. It only reads. Nothing on
the phone is changed or deleted. The box at the bottom of the window stops it from opening by itself.

- It remembers what it has copied (`AppData\PawOS\Phone Photos`), so a picture you delete on the PC isn't "new" again.
- A picture is written under a name that ends in `.part` until it is whole.
- `ptp.cpp` speaks PTP, which cameras, iPhones and Android phones (MTP) understand. It looks in the folders `DCIM`,
  `Pictures` and `Movies`, takes only photos and videos, and trusts nothing that the phone says.
- `drivers/usb/winusb` and `dll/win32/winusb` let programs talk to a USB device without a driver of its own, with the same
  functions as Windows. Other programs can use them, too. `media/inf/phone.inf` ties phones to it.

Not there yet: copying files *to* a phone, the phone as a folder in My Computer, two phones at once (the first one wins).

To try it without a phone, QEMU has a pretend one: `-device usb-mtp,rootdir=FOLDER`, with a `DCIM` folder in it.

## "What do you want to do?"

When a stick, a memory card or a disc goes in, a window asks what to do with it, with the choices that fit: look at the pictures, play the music, watch the videos, play the CD, open the folder, or nothing. A tick makes the answer stick for that kind of content. From then on it just happens, and a small balloon by the clock lets you pick something else. Hold Shift while it goes in, and nothing happens. What was in the PC before you signed in isn't asked about.

**Nothing from a stick or disc is ever started by itself.** The `autorun.inf` of a stick is ignored altogether, because that is how sticks used to pass on viruses. If a CD or DVD names a program of its own (games do), it is one of the choices, marked "only if you trust it". It is never picked already, and "always" doesn't work for it.

- `base/applications/pawkit/insert.cpp` notices new drive letters, and asks drives that keep their letter every four seconds if something is in them. It holds no drive open.
- `base/applications/autoplay` is the window. It looks at names only, for two and a half seconds at most, and never opens a file except a disc's `autorun.inf`. "Always" is kept in `HKCU\Software\Rune Paw\PawOS\AutoPlay`: delete a value there, or click the balloon and take the tick away.
- Windows' own switch for administrators, `NoDriveTypeAutoRun`, works.
