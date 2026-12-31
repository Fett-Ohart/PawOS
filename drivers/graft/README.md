# The brain graft

This folder lets PawOS use Linux drivers. The driver file itself stays exactly as the Linux people wrote it. Around it
sits a thin layer of our own code that answers every question the driver asks: "give me memory", "wake me in two
seconds", "here is a packet". No Linux runs underneath, and there is no virtual machine. The driver is an ordinary
`.sys` file in the PawOS kernel and talks straight to the hardware.

First patient: `lxe100.sys`, Linux 6.12.124's `e100` driver for Intel PRO/100 network cards (1997 to about 2006).
ReactOS has no driver for these.

Second patient: `lxbochs.sys`, Linux's `bochs` driver for the graphics card of QEMU and Bochs virtual machines, together
with Linux's whole graphics core (DRM) and its memory manager (TTM). AMD's driver stands on the same two.

## What is where

| Folder | What it is | Whose |
|---|---|---|
| `linux-6.12.124/` | Files copied from Linux. **Never edit them.** `sha256sum -c SHA256SUMS` proves it. | Linux |
| `include/linux/` | Signposts: every Linux header name leads to `graft/linuxkpi.h` | ours |
| `include/graft/linuxkpi.h` | The Linux words the drivers know: types, locks, registers, packets | ours |
| `include/graft/host.h` | The border. The only file both the Linux side and the NT side may read | ours |
| `core/linuxkpi.c` | The Linux functions behind those words | ours |
| `core/host_nt.c` | Memory, timers and deferred work from the NT kernel | ours |
| `ndis/ndis_glue.c` | Makes a Linux network driver look like a normal NT one (NDIS 5) | ours |
| `tools/elf2coff.py` | Turns what the Linux compiler makes into an object file our linker takes | ours |
| `e100/` | Name, card list (`.inf`) and build recipe of the first driver | ours |

| `kernel/` | The newer, bigger translator: Linux's **real** headers, and our code only where Linux touches the processor, threads, memory or devices | ours |
| `kernel/include/` | Our stand-ins for the few headers that must be different here, and Linux's build settings (`graft/config.h`) | ours |
| `kernel/generated/` | Headers Linux's own build makes with those settings | made by Linux's build |
| `kernel/files.txt` | Which Linux files every graphics driver brings along (127) | ours |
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

To use it: `cmake -DGRAFT_BOCHS=ON`. Then `lxbochs.sys` takes the card and ReactOS's own `bochsmp` stays out of the build.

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

## Adding another network driver

1. Copy its files, unchanged, into `linux-6.12.124/` at the same path as in Linux, and update `SHA256SUMS`.
2. Make a folder like `e100/` with `add_grafted_net_driver(...)`, an `.inf` with its device ids, and an `.rc`.
3. Build (`ninja lxe100` builds just that one). Whatever is missing goes into `linuxkpi.h` or `linuxkpi.c`, never into the driver.

## Not there yet

- 64-bit builds with GCC only, on a Linux PC that has its own gcc, ld and Python 3. The folder is skipped for 32-bit and for Microsoft's compiler.
- Graphics: no 3D, no hardware cursor, no sleep, one screen, 32-bit colour only.
- Firmware files: `request_firmware()` always says "not found". Two card versions (82551 revisions 15 and 16) need one and won't
  start. The others only lose a speed-up.
- Sleep and wake, waking the PC over the network, jumbo frames, checksum offload, MSI interrupts.
- Every packet is copied once in each direction. Simple and safe, but not the fastest.
- The Linux side has no unwind data, so a debugger can't trace a crash back through it.
- One driver per `.sys` file, and each carries its own copy of the layer.

## Looking inside

CMake options for tests in QEMU: `GRAFT_DEBUGCON` copies the driver's messages to `-debugcon file:NAME`, and
`GRAFT_SELFTEST` starts and stops each card 20 times at boot and runs Linux's own card test. Both are off normally.

## Licence

The Linux files are GPL-2.0-only (`linux-6.12.124/COPYING`), so everything linked together with them is too. That fits
ReactOS (GPL-2.0-or-later). Whoever gets the `.sys` file must be able to get this source.
