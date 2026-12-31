# The brain graft

This folder lets PawOS use Linux drivers. The driver file itself stays exactly as the Linux people wrote it. Around it
sits a thin layer of our own code that answers every question the driver asks: "give me memory", "wake me in two
seconds", "here is a packet". No Linux runs underneath, and there is no virtual machine. The driver is an ordinary
`.sys` file in the PawOS kernel and talks straight to the hardware.

First patient: `lxe100.sys`, Linux 6.12.124's `e100` driver for Intel PRO/100 network cards (1997 to about 2006).
ReactOS has no driver for these.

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
| `e100/` | Name, card list (`.inf`) and build recipe of the first driver | ours |

## How a packet travels

Out: program, TCP/IP, NDIS, `MiniportSendPackets`, copy into an `sk_buff`, the driver's `ndo_start_xmit`, card.

In: card, interrupt, the driver's own handler, `napi_schedule`, a DPC runs the driver's `poll`, `netif_receive_skb`,
`NdisMIndicateReceivePacket`, TCP/IP, program.

What each word of the translator really does, and how it was tested: [STATUS.md](STATUS.md).

## Adding another driver

1. Copy its files, unchanged, into `linux-6.12.124/` at the same path as in Linux, and update `SHA256SUMS`.
2. Make a folder like `e100/` with `add_grafted_net_driver(...)`, an `.inf` with its device ids, and an `.rc`.
3. Build (`ninja lxe100` builds just that one). Whatever is missing goes into `linuxkpi.h` or `linuxkpi.c`, never into the driver.
4. Look for `unsigned long` in the driver first. It has 64 bits on Linux and **32 bits here**. A pointer or an
   address kept in one would be cut in half.

## Not there yet

- 64-bit builds with GCC only. The folder is skipped for 32-bit and for Microsoft's compiler.
- Firmware files: `request_firmware()` always says "not found". Two card versions (82551 revisions 15 and 16) need one and won't
  start. The others only lose a speed-up.
- Sleep and wake, waking the PC over the network, jumbo frames, checksum offload, MSI interrupts.
- Every packet is copied once in each direction. Simple and safe, but not the fastest.
- One driver per `.sys` file, and each carries its own copy of the layer.

## Looking inside

CMake options for tests in QEMU: `GRAFT_DEBUGCON` copies the driver's messages to `-debugcon file:NAME`, and
`GRAFT_SELFTEST` starts and stops each card 20 times at boot and runs Linux's own card test. Both are off normally.

## Licence

The Linux files are GPL-2.0-only (`linux-6.12.124/COPYING`), so everything linked together with them is too. That fits
ReactOS (GPL-2.0-or-later). Whoever gets the `.sys` file must be able to get this source.
