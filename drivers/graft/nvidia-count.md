# NVIDIA cards: how far the graft is

Counted on 2026-12-31 with Linux 7.4's `nouveau`, unchanged. None of its files are in this repository, and no firmware.
Fett's choice: Linux's open driver (Nouveau) with Mesa's open Vulkan driver (NVK), included by default. Not NVIDIA's closed driver.

| | |
|---|---|
| Files that build | 760 of 760 |
| Words the translator lacked at first | 24, plus 6 for Linux's maple tree |
| Words it lacks now | 0 |
| Finished driver | `lxnouveau.sys`, 3.5 MB |
| Starts and leaves in a virtual machine without a card | 5 of 5 on one processor, 5 of 5 on four |
| Starts, runs and leaves on our pretend GTX 1650 | 5 of 5 on one processor, 5 of 5 on four |
| Has met a real card | **no** |

"Lacks 0 words" means every question gets an answer, not that every answer is good enough.

## The pretend card

QEMU has no NVIDIA card, so we made one: `tests/pretend/pawgpu.c`. It has the right number on the door, a clock, memory, and registers that
remember what was written. With `work=on` it also takes orders: it walks the card's page tables, runs the lists of work, copies memory and reports back.
With `work=on,screen=on` it has an HDMI socket with a full HD monitor, too. It can't draw in 3D. To build it: put `pawgpu.c`, `pawgpu_work.h` and `pawgpu_screen.h` into QEMU's `hw/misc`, add
`system_ss.add(files('pawgpu.c'))` to the `meson.build` there (made with QEMU 8.2.2), and run
`python3 tests/pretend/rom.py card.rom` for its BIOS, which is all ours. Then `-device pawgpu,rom=card.rom`.
For the socket the BIOS must say so: `rom.py card.rom screen`, then `-device pawgpu,rom=card.rom,work=on,screen=on,id=nv`. `screendump FILE nv` shows that monitor,
`qom-set /machine/peripheral/nv cable off` pulls its cable, `trace=FILE` writes down every register (lines with `S` are orders to the screen part, lines with `#` are remarks).

**It takes orders only the older way:** start Nouveau with `nouveau.config=NvGspRm=0` and have the `acr`, `gr`, `sec2` and `nvdec` firmware files in place. The way through NVIDIA's own
firmware (GSP), which a real card normally takes, goes up to starting that firmware, no further.

`asleep=on` makes it a card that can sleep: `qom-set /machine/peripheral/nv nap on` before the driver starts, and it answers nothing until somebody wakes it.

## The first real card (December 31, 2026, 8:52 PM Chicago)

A laptop's GTX 1650 (10de:1f99, TU117, next to an Intel chip), from the live stick, by hand: no freeze. The driver knew the chip, got its BIOS from `_ROM` (61440 bytes), loaded all
GSP files and stopped with -2 at `nvidia/tu117/acr/bl.bin`. **The GSP way needs that one file of the older kind, too.** The kits up to paw-nvidia-3 didn't have it. So take every file
`firmware.tsv` lists for a chip, never a selection. `tools/check-firmware.py tu117 FOLDER` checks that.
The pretend card hadn't shown it, because its BIOS had no start-up program for the GSP in it. Now it has an empty one of the right shape: without the file it stops exactly like the real
card, with all files it goes on through both signed starts and ends, cleanly, where NVIDIA's firmware itself would have to run (-5).

**Second try, 10:14 PM the same evening, all 26 files there: IT RUNS.** NVIDIA's own firmware started on the real GTX 1650 and the driver took the chip, started by `pawgrafts.exe` from the
live stick, no freeze. Seen on photos; the log and the first cube on it are still to come.

## Temperature, clock, load and power (January 1, 2027, UTC)

Linux 7.4's Nouveau can't ask a card that runs NVIDIA's firmware for any of this. `kernel/nvidia/sensors.c`, a file of our own, does:
it gives the firmware one page of memory and has it write there every half second, as NVIDIA's own open driver does, and as patches for
Nouveau from July 2026 do that aren't in Linux yet. Programs read it at the card's door (`IOCTL_PAWCARD_READ`, `include/graft/pawcard.h`):
`hwmon/temp1_input`, `hwmon/freq1_input`, `hwmon/freq2_input` (memory), `gpu_busy_percent`, `mem_busy_percent`, `hwmon/power1_input`.
What the card doesn't have is "not found". The fan isn't in firmware 570's list. Without the firmware only the temperature is there.
Nothing is asked before somebody reads; ten seconds after the last reading it stops. The first reading takes up to 1.5 seconds.

- Tried in QEMU only, with a pretend firmware (`tests/pretend/nvsensors.h`): all numbers right, rest and second start, driver stopped while
  it was being read, four processors. Without firmware: the pretend card's 47 degrees, two processors. `tests/sensors.c` is the reader.
- **Not tried: NVIDIA's real firmware.** Whether it takes these two questions from us, and which numbers a GTX 1650 in a laptop fills in, only a
  real card can say. If it says no, one line goes to the log and it isn't asked again.
- Found on the way: Linux's `sysfs_emit` writes nothing when its folder of small files is switched off, as it is here. So every such file of every
  grafted driver was read as empty text. `kernel/include/linux/sysfs.h` and `kernel/misc.c` repair it; AMD's and Intel's drivers need to be joined again.

## What it showed with orders and a monitor (January 1, 2027, UTC)

- The whole driver starts, all engines. `tests/nvidia.c` 139 of 139, with `copy`: the card's copy unit moves memory and says when it's done.
- **3D libraries on top** (`modules/pawos3d-nvidia`): Vulkan, DirectX 11 and 32-bit DirectX 9 cubes run from start to end. Their windows stay black, this card can't draw.
- **`lxnouveau` shows a picture** (`graft.picture=1`): it reads the monitor's letter, sets the clock, answers the card's three questions and switches it on.
- **PawOS's whole desktop runs on `lxnouveauv`**, the same driver in the frame for NT's screens, with the picture in the card's own memory: 1920x1080 with one and four processors,
  1680x1050 with two. Cubes in a window on that desktop too. Cable out and in again: the desktop comes back.
- **All eleven screen sizes, twice over** (`tests/setmode.c 2`): right with one, two and four processors. The first tries ended in a blue screen (C2), and that was PawOS's core, not the driver:
  opening a file on a FAT drive could take the end mark of a thread's stack back up (`ntoskrnl/mm/ARM3/procsup.c`, `ke/amd64/stubs.c`; `tests/deep.c` shows the difference).
- Found on the way: Nouveau keeps a record of its own with the card, not Linux's. `kernel/drm.c` took it for Linux's and found no screen (-95). Now a family can say where Linux's is (`graft_drm_of`).
- With the repair "one thread, one Linux task" (1606b01a6) joined in: 139 of 139 and all three cubes again, one and four processors. Before it, a 3D program could stop in the middle with -14.
- **Not tried:** DisplayPort and a laptop's built-in screen on this chip, two screens, a PC where this is the only card, sleep. The mouse pointer is drawn by NT.

## What it showed before that, without orders

December 31, 2026:

- **A real bug of ours, for every NVIDIA card:** the translator didn't tell Linux which of a card's windows are 64 bits wide. Nouveau counts windows that way and
  gave up with -12. Fixed in `kernel/device.c`.
- Nouveau now starts completely, says "4096 MiB", opens `\\.\PawCard0` and leaves again. Leaving takes 15 seconds, because the pretend card never finishes the last order
  and Linux waits that long. A real card that hangs would do the same.
- `tests/nvidia.c` asks through the door what NVK asks first: 108 of 108 right on one processor and on four. Memory in the PC and on the card, up to 16 MB, filled and read; addresses on the card given and taken away.
- Card gone in the middle (`dies=N`, after 20 to 78,650 accesses, eight tries): never a hang, never a crash, everything put away. Nouveau grumbles "mm not clean" when it dies early.
  That is its own note about its own card memory.
- The real firmware (570.144) loads, the 28.5 MB file included, and Nouveau reads its version. The next step needs signed code out of a real card's BIOS and stops with -22, cleanly.

Memory that seems left behind after programs were there (11 pieces of 1 KB per processor) is a reserve Linux keeps on purpose. Built with `GRAFT_LEAKS`,
`kernel/mm.c` names who asked for every piece that wasn't given back.

## Building it

Nouveau has settings of its own in `kernel/families/nvidia`. After changing one, run `new-linux.py settings LINUX` first; the first build in a new work folder needs it too.

    python3 tools/new-linux.py settings LINUX
    python3 tools/new-linux.py try LINUX --with-nvidia
    python3 tools/new-linux.py join LINUX /some/where/nouveau.obj
    cmake ... -DGRAFT_NVIDIA=/some/where/nouveau.obj    then    ninja lxnouveau lxnouveauv

Settings of the driver itself go into the registry value `Options`, as on Linux's command line: `nouveau.debug=debug`. With the name in front, because the graphics core has a
`debug` too. `firmware_class.path=D:/firmware` looks for firmware there first. `tests/load.c` takes them as its fourth word.

## First candidate: GTX 1650 (TU117, "Turing")

Read in the driver's code, nothing tried. In a laptop with an AMD chip that runs the screen, this is a kind first patient: the driver can fail without
taking the picture away. The price is the same as for AMD's: no IOMMU between the card and PawOS's memory.

| What it needs | State here |
|---|---|
| Its video BIOS. Nouveau looks in the card's own memory, then its ROM, then ACPI, then the PCI ROM window | The ACPI way is off (`CONFIG_ACPI`). A laptop that only offers that one would need it, handed over like AMD's in `kernel/acpi.c` |
| Firmware: `nvidia/tu117/gsp/`, versions 570.144 first, then 535.113.01 (`gsp`, `bootloader`, `booter_load`, `booter_unload`) | Goes to `system32\drivers\firmware`. In linux-firmware many are links to `tu116` or `tu102`: here they must be real copies |
| Loading the 28.5 MB `gsp` file. Linux's code puts it into single pages, so our limit of 2 MB in one piece doesn't matter | works in QEMU with 1.5 GB of memory. For a moment it wants one 28.5 MB piece of NT's own memory; if there is none, the log says -12, not "file missing" |
| Interrupts as messages (MSI) | `pci_enable_msi` says yes when `plain_glue.c` got one, otherwise the wire is used |
| Switching the card off to save power, waking it | says no. A laptop's second card stays on |
| Short waits | under 0.2 ms they are exact (`usleep_range`), longer ones last until NT's next tick, 10 to 16 ms. Slow, not wrong: a card that doesn't answer is given up after half a minute instead of two seconds |
| Sensors and fan | registered, nobody looks at them yet |

With the GSP firmware the card runs itself (clocks, power, fans) and the driver only asks. Without it Nouveau falls back to its older way, which needs the
`acr`, `gr`, `sec2` and `nvdec` files.

## The firmware's licence

`LICENSES/LICENCE.nvidia` in linux-firmware, read on December 31, 2026. Section 2.1.2 lets anyone copy and pass on the files "solely for use on operating
systems distributed under the terms of an OSI-approved open source license", unmodified and with a copy of that licence. PawOS is GPL, so a PawOS disc may carry them,
with the licence text beside them. Taking them apart is forbidden. They aren't open source, so they stay out of this repository.
This is a reading by a programmer's assistant, not legal advice.

## NVK, the part for games

NVK does Vulkan 1.4 on GeForce 600 and newer, needs a driver like the one in Linux 6.6 or newer, and with Zink on top it also does OpenGL on this card
([Mesa](https://docs.mesa3d.org/drivers/nvk.html)). It needs what AMD's RADV needs from the door: memory, sending work, waiting for it, sharing between programs.
So Mesa on Windows-style libdrm (the Witcher 3 thread's work) comes first, NVK after it.

## Next

1. The careful first start (`tests/careful.c`) on a real card, when Fett says so. Firmware in place first, then `nvidia 0`, then `nvidia 0 copy`: the first work the card does by itself.
2. A desktop PC whose monitor hangs on the NVIDIA card: `lxnouveauv` as a service in the group Video with `framebuf` as its display driver, like Intel's. In that place `_ROM` can't be asked yet.

## Laptops, and the kit for a first start by hand (December 31, 2026)

- Many laptops have no memory chip for the GTX's own BIOS. The PC's BIOS hands it out through the ACPI method `_ROM`.
  `host_acpi_rom` (core/host_nt.c) asks PawOS's ACPI driver for it, the way a Windows driver would, and Nouveau finds it
  as its source "PLATFORM". Tested with PawOS 011cc051276 started from its USB stick: a pretend laptop (QEMU q35, UEFI),
  the card behind a PCI Express bridge, its own BIOS chip empty, `_ROM` in an extra ACPI table.
- `tests/kits/paw-nvidia`: the start files. The whole kit also has lxnouveau.sys, lxwatch.sys, careful.exe, nvidia.exe and
  NVIDIA's firmware with its licence. Firmware never goes into this repository.
- `graft.steps=1` now writes down Nouveau's steps too. Blocks of more than eight steps in a row are only counted.
- Results there: number 3 (without firmware) 108 right, then "no line to the card" as always on the pretend one. Numbers 1
  and 2 load the firmware and stop cleanly at the signed part that only a real card has. A card that dies: no freeze.
- Not known: everything a real card does. No restart timer for Intel mainboards yet (Linux has it: iTCO_wdt).

## NVIDIA's firmware: which files, for which chip

`kernel/families/nvidia/firmware.tsv` lists them for every GeForce from the GTX 900 to the RTX 50 series: device IDs, source in
linux-firmware 20261224, target, size, SHA-256. Fetch only the block of the chip in the PC, GitLab refuses hundreds of requests
at once. The two big files (28 MB for GTX 16 and RTX 20, 63 MB for RTX 30 to 50) lie once, in tu102 or ga102: `fw_other_name`
in kernel/extras.c looks there, because NT's drives don't have Linux's links. Tested for the GTX 1650 only, on the pretend card.
