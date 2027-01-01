# The brain graft

This folder lets PawOS use Linux drivers. The driver file itself stays exactly as the Linux people wrote it. Around it
sits a thin layer of our own code that answers every question the driver asks: "give me memory", "wake me in two
seconds", "here is a packet". No Linux runs underneath, and there is no virtual machine. The driver is an ordinary
`.sys` file in the PawOS kernel and talks straight to the hardware.

**The goal (Fett, December 31, 2026): the graft fills every gap.** The maker's Windows driver goes first and the graft steps back.
Where something is still missing, the graft supplies that piece, and only if that can't be done, the whole driver. If a maker's
driver is installed but can't start, PawOS moves that part to the graft by itself, says so in one sentence and keeps the maker's driver.
None of this automatic part is built yet.

Linux version: **7.4** (the newest stable one on December 31, 2026; `linux/VERSION` says it).

First patient: `lxe100.sys`, Linux's `e100` driver for Intel PRO/100 network cards (1997 to about 2006).
ReactOS has no driver for these.

Second patient: `lxbochs.sys`, Linux's `bochs` driver for the graphics card of QEMU and Bochs virtual machines, together
with Linux's whole graphics core (DRM) and its memory manager (TTM). AMD's driver stands on the same two.

Third, still in the waiting room: `lxamdgpu.sys`, AMD's driver. On a pretend Vega 8 in QEMU (`tests/pretend/`) it starts, does jobs for programs, stops
and starts again. It has never met a real card and draws nothing on the screen yet. See [amd-count.md](amd-count.md).

Fourth, in the same waiting room: `lxnouveau.sys`, Linux's open driver for NVIDIA cards. See [nvidia-count.md](nvidia-count.md).

Fifth and sixth: `lxxe.sys` and `lxi915.sys`, Linux's two drivers for Intel graphics, new and older. See [intel-count.md](intel-count.md).

## What is where

| Folder | What it is | Whose |
|---|---|---|
| `linux/` | Files copied from Linux. **Never edit them.** `sha256sum -c SHA256SUMS` proves it. | Linux |
| `include/linux/` | Signposts: every Linux header name leads to `graft/linuxkpi.h` | ours |
| `include/graft/linuxkpi.h` | The Linux words the drivers know: types, locks, registers, packets | ours |
| `include/graft/host.h` | The border. The only file both the Linux side and the NT side may read | ours |
| `core/linuxkpi.c` | The Linux functions behind those words | ours |
| `core/interrupt_nt.c` | A card's interrupts, as messages or over the wire, for both frames | ours |
| `core/host_nt.c` | Memory, timers and deferred work from the NT kernel | ours |
| `ndis/ndis_glue.c` | Makes a Linux network driver look like a normal NT one (NDIS 5) | ours |
| `tools/elf2coff.py` | Turns what the Linux compiler makes into an object file our linker takes | ours |
| `e100/` | Name, card list (`.inf`) and build recipe of the first driver | ours |
| `kernel/` | The newer, bigger translator: Linux's **real** headers, and our code only where Linux touches the processor, threads, memory or devices | ours |
| `kernel/include/` | Our stand-ins for the few headers that must be different here, and Linux's build settings (`graft/config.h`) | ours |
| `kernel/families/` | Settings, files and translator parts that only one kind of driver needs, such as `net` | ours |
| `kernel/generated/` | Headers Linux's own build makes with those settings | made by Linux's build |
| `kernel/files.txt`, `files-amd.txt`, `files-nvidia.txt`, `files-xe.txt`, `files-i915.txt` | Which Linux files every graphics driver brings along, and what each big one needs on top | ours |
| `kernel/settings.txt` | How we set Linux's own setup program | ours |
| `tools/new-linux.py` | Moves the graft to another Linux version, and builds AMD's driver | ours |
| `plain/plain_glue.c` | The plainest frame for a Linux driver, for trying one out: start and stop it like a service | ours |
| `iwlwifi/`, `rtw88/`, `rtw89/`, `mt76/`, `ath9k/`, `ath10k/`, `ath11k/`, `ath12k/`, `brcmfmac/`, `brcmsmac/`, and for sticks `*u/` and `usbnet/` | Name, card list and build recipe of the Wi-Fi drivers: [WIFI-CHIPS.md](WIFI-CHIPS.md) | ours |
| `door/door_nt.c`, `kernel/door.c` | The door for programs: `\\.\PawCard0`. NT's half and Linux's half | ours |
| `include/graft/pawdoor.h` | How a program uses the door. MIT licence, copy it freely | ours |
| `vgem/` | Name and build recipe of a Linux graphics driver without a card, for trying the door | ours |
| `qxl/`, `vram/` | Linux's driver for QEMU's qxl card, and our own test driver that keeps pictures in the card's own memory | ours |
| `virtio/` | Name and build recipe of Linux's driver for QEMU's pretend 3D card, our rehearsal for a real one | ours |
| `edu/` | Our test driver for QEMU's practice card (`-device edu`), and `freeze.c`, which freezes the PC on purpose | ours |
| `bt/` | NT's side of Bluetooth: the door `\\.\PawBluetooth` (manual: `include/graft/pawbt.h`), `\Device\RfComm` for programs, and `lxbtwire.sys`, a driver for an adapter on a serial port, only for tests | ours |
| `btusb/` | Name, model list (made by `tools/make-bt-inf.py`) and build recipe of `lxbtusb.sys`, Linux's driver for USB Bluetooth adapters | ours |
| `watch/` | The restart timer: Linux's drivers for the countdown chip on a mainboard, started and stopped by hand | recipe and `watch.c` ours |
| `lxuvc/` | Webcams with odd habits: recipe for Linux's `uvcvideo`, and `camera_nt.c`, which puts it behind `drivers/usb/pawcam`'s door. `lxuvc.inf` is made by `tools/make-uvc-inf.py` | ours |
| `amdgpu/`, `nouveau/`, `xe/`, `i915/` | Build recipes for AMD's driver, the open NVIDIA driver and Intel's two. Their files aren't here | ours |
| `video/video_glue.c` | Makes a Linux graphics driver look like a normal NT one (video miniport) | ours |
| `bochs/` | Name, card list and build recipe of the second driver | ours |

## Two translators, for now

The network driver sits on the small one (`include/graft/linuxkpi.h`): short, and every word written by hand. That doesn't
scale to a driver with millions of lines. The new one in `kernel/` turns it around. All headers and much of the library code are
Linux's own (locks that sleep, wait queues, trees, text printing, reference counting), and we supply what's underneath:
threads, spinlocks, time, work queues, RCU, memory, pages, devices and the log. The network driver should move over one day.

What the linker still misses is the to-do list for the next driver. Words that nobody has needed yet are in
`kernel/missing.c`, and using one writes `MISSING WORD` to the log.

## How a picture gets on the screen

NT asks `video_glue.c` for the screen sizes. Those come from Linux's driver, which reads them from the screen (EDID). When
NT picks one, `kernel/drm.c` asks Linux's graphics core to show a piece of picture memory in that size, just as Linux's own text
console would. NT maps that memory, and its `framebuf.dll` draws into it with the processor. No 3D and no speed-up yet.

Every monitor that the card can feed at once (four at most) is a "screen": a `\Device\VideoN` of its own for NT, with its own settings, sizes and picture
memory. Which socket belongs to which screen can change: a monitor gets the screen it had before, but if NT's picture is on a screen whose cable is out,
a monitor that is there takes over. So there is always something to look at. When NT stops using a screen, it goes off, or black if its picture is in
the card's own memory, because that could move while it is off.

To use it: `cmake -DGRAFT_BOCHS=ON`. Then `lxbochs.sys` takes the card and ReactOS's own `bochsmp` stays out of the build.

## How a program talks to the card

A game's graphics library (Mesa) opens the card, asks Linux's own questions (`ioctl`) and lets the driver show it memory (`mmap`).
Here it opens `\\.\PawCard0` and sends the same questions, with the same numbers and structures, through `DeviceIoControl`. The driver
notices no difference. `include/graft/pawdoor.h` is the whole manual.

A program that only wants to know how the card is doing (Overpaw) opens `\\.\PawCard0\files` and asks for Linux's small text files by name:
`hwmon/temp1_input`, `gpu_busy_percent` ([pawcard.h](include/graft/pawcard.h)). Nothing can be drawn through that entrance. Only PawOS itself can write, a few
names only, and the fan goes back to automatic when it lets go. Drivers of both kinds are covered: those that bring their own files (`amdgpu`) and those
that only name their sensors (`nouveau`, `i915`, `xe`). `tests/cardfiles.c` reads everything a card has.

Two things differ from Linux. All pages of a mapping come at once, not when they are first touched, and the driver can't move that memory
away while a program sees it. And nobody but PawOS itself may change the screen.

A wrong address in a question gives `-EFAULT`, as on Linux. A program that ends without tidying up loses its views first, then its memory.
Every new driver frame calls `door_start` when its card runs and `door_end` before it goes.

## A careful first start

`tests/careful.c` is for a card that no grafted driver has met yet:

    careful lxamdgpu lxamdgpu.sys E:\graft.txt lxwatch.sys "virtual_display=all runpm=0"

The last part is optional: Linux's own settings for that driver.

1. The driver's messages go to that file. An ordinary thread doesn't go on before its line is on the disk, so after a freeze the last
   line is the last thing that worked. Any driver with the plain frame does this when its registry key has the value `LogFile`.
2. `lxwatch.sys` starts the countdown chip on the mainboard: 90 seconds, then the PC restarts, however frozen it is.
   Linux's drivers for AMD mainboards (`sp5100_tco`) and QEMU's `-device i6300esb` are in it. Without such a chip `careful` says so and asks.
3. The driver starts. Whoever can read the question on the screen presses Y, and the countdown stops.

## How a packet travels

Out: program, TCP/IP, NDIS, `MiniportSendPackets`, copy into an `sk_buff`, the driver's `ndo_start_xmit`, card.

In: card, interrupt, the driver's own handler, `napi_schedule`, a DPC runs the driver's `poll`, `netif_receive_skb`,
`NdisMIndicateReceivePacket`, TCP/IP, program.

What each word of the translator really does, and how it was tested: [STATUS.md](STATUS.md).

## Two compilers

Linux code counts on `unsigned long` having 64 bits, and here it has 32. It also passes parameters between functions
differently. So everything on the Linux side is built by Linux's own gcc (13.3 so far), `ld -r` joins it, and
`tools/elf2coff.py` converts the result for our linker. Only the functions in `host.h` cross the border. They are marked
`BORDER`, which makes both compilers use the Windows way there. The converter stops the build if the Linux side
calls anything beyond that border, and keeps its names private.

## Adding another driver

Step by step: [ADD-A-DRIVER.md](ADD-A-DRIVER.md).

### On the older, small translator (network only)

1. Copy its files, unchanged, into `linux/` at the same path as in Linux, and update `SHA256SUMS`.
2. Make a folder like `e100/` with `add_grafted_net_driver(...)`, an `.inf` with its device ids, and an `.rc`.
3. Build (`ninja lxe100` builds just that one). Whatever is missing goes into `linuxkpi.h` or `linuxkpi.c`, never into the driver.

## Moving to a newer Linux

Fetch `linux-X.Y.tar.xz` and `sha256sums.asc` from kernel.org, compare, unpack. For AMD, run Linux's setup once in that folder with
`DRM_AMDGPU` on. Then, in this folder:

1. `python3 tools/new-linux.py settings LINUX` asks Linux's setup program for our settings.
2. `python3 tools/new-linux.py try LINUX` compiles everything outside this folder and lists what no longer fits. Mend that in
   `kernel/`, `include/graft/` or the two lists, never in Linux's files.
3. `python3 tools/new-linux.py words LINUX` lists words that are new and still missing.
4. `python3 tools/new-linux.py take LINUX` copies exactly the files we need into `linux/`, with checksums.
5. Build, and run the tests in STATUS.md. If they don't pass, `git revert` brings the old version back.

The first such move, from 6.12 to 7.4, took one night. The last state on 6.12.124 is commit 4242ea46.

## Building AMD's driver

`python3 tools/new-linux.py try LINUX --with-amd`, then `... join LINUX amd.obj`, then build with `-DGRAFT_AMD=/path/to/amd.obj`.
Try it with `tests/load.c`: `load lxamdgpu d:\lxamdgpu.sys 5` starts and stops it five times.

The NVIDIA driver is built the same way, with `--with-nvidia` and `-DGRAFT_NVIDIA=`. Intel's two with `--with-xe` or `--with-i915`, and `-DGRAFT_XE=`,
`-DGRAFT_I915=`. One driver per `try` and `join`.
`tests/pretend` holds a pretend GTX 1650 for QEMU, and `tests/nvidia.c` tries the driver from a program: see [nvidia-count.md](nvidia-count.md).
It also holds two pretend Intel chips with screens: see [intel-count.md](intel-count.md).

## Not there yet

- 64-bit builds with GCC only, on a Linux PC that has its own gcc, ld and Python 3. The folder is skipped for 32-bit and for Microsoft's compiler.
- Programs can open the card, and `tests/draw.c` draws in 3D by hand, but no 3D library (Mesa) uses it yet. Two programs can share pictures and fences as handles, 32-bit programs work.
- Graphics: no 3D, no hardware cursor, no sleep, 32-bit colour only.
- Firmware files: the newer translator reads them from `system32\drivers\firmware`, the network driver's older one always says "not found". Two card versions (82551 revisions 15 and 16) need one and won't
  start. The others only lose a speed-up.
- Sleep and wake, waking the PC over the network, jumbo frames, checksum offload, more than one interrupt per card.
- Every packet is copied once in each direction. Simple and safe, but not the fastest.
- The Linux side has no unwind data, so a debugger can't trace a crash back through it.
- One driver per `.sys` file, and each carries its own copy of the layer.

## Looking inside

CMake options for tests in QEMU: `GRAFT_DEBUGCON` copies the driver's messages to `-debugcon file:NAME`, and
`GRAFT_SELFTEST` starts and stops each card 20 times at boot and runs Linux's own card test. Both are off normally.

## Licence

The Linux files are GPL-2.0-only (`linux/COPYING`), so everything linked together with them is too. That fits
ReactOS (GPL-2.0-or-later). Whoever gets the `.sys` file must be able to get this source.
