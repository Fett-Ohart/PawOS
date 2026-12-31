# Before AMD's driver meets its first real chip

Nothing here has been tried on a real chip, and nobody has said yes to a test yet. Facts about the driver were read in Linux 7.4's own code;
facts from other people's reports have a link. Written on December 31, 2026.

## Two chips compared

| | Vega 8 inside a Ryzen 5 3550H ("Picasso", 1002:15D8), PawOS started straight from USB | Radeon RX 6800 (Navi 21, 1002:73BF), lent to a virtual machine |
|---|---|---|
| Memory | A piece of the PC's own memory, set aside by the BIOS. The driver reaches it directly by its real address, so PawOS must never use that piece | 16 GB of its own, reached through a window in the card |
| Its BIOS (video BIOS) | Not on a chip of its own. The driver asks ACPI (table VFCT), then looks at the start of the video memory, then the ROM. ACPI is switched off in our build, so our translator reads that table itself | On the card. QEMU can hand it over |
| Firmware files | `raven_*` and `picasso_*`: `gpu_info asd ta ce pfp me mec mec2 rlc sdma vcn`, `raven_dmcu` for the screen, `picasso_rlc_am4` for desktop chips only. The power processor's own program comes from the PC's BIOS | `sienna_cichlid_*`: `sos ta smc ce pfp me mec mec2 rlc sdma vcn dmcub`. The driver has to start the security and power processors itself, which is more to go wrong |
| Screen part | DCN 1.0, the simplest of the new ones. The built-in panel (eDP) must be switched on in the right order, with its light | DCN 3.0, with a processor of its own (DMCUB). Cable to a monitor |
| Power | An older power part (SMU 10), separate code | SMU 11 |
| Stuck chip | The driver doesn't reset this family by itself (`soc15_asic_reset` does nothing for Raven). Then only a restart of the PC helps, or holding the power button | Reported to come back fine in a virtual machine ([vendor-reset, issue 35](https://github.com/gnif/vendor-reset/issues/35)), though not by everybody |
| Protection | None. A wrong address can write over any of PawOS's memory | The host's IOMMU keeps mistakes inside the virtual machine |
| Our log | No serial port. A file on the stick | Easy, out of the virtual machine |

**Easier first: the Vega 8, started directly.** Fewer processors to wake up, a simpler screen part, and nothing of the PC's own system has to give up its screen.
The price is no safety net around it, so the start must be careful (below). The RX 6800 stays the better second one: it is what modern AMD cards look like.

Lending a processor's Radeon to a *virtual machine* is the worst of both. People report one start per restart of the host, and a video BIOS that must be found
by hand ([notes on 1002:1638](https://gist.github.com/matt22207/bb1ba1811a08a715e32f106450b0418a),
[Proxmox forum, 5600G](https://forum.proxmox.com/threads/amd-ryzen-5600g-igpu-code-43-error.138665/)). There the driver must also know that it is in a virtual machine:
otherwise it takes the host's memory address for ours and writes over PawOS. Our translator didn't tell it until December 31, 2026; now it does, and `edu/` checks it.

## For the 3D part (Mesa's RADV)

Nothing differs in what the graft must offer: memory, page tables, sending work, waiting for it (`amdgpu`'s own ioctls and DRM syncobj).
RADV gives Vulkan 1.4 from GCN 3 on, so on both ([Mesa](https://docs.mesa3d.org/drivers/radv.html)).
DXVK 3 wants Vulkan 1.4 and Mesa 25 ([DXVK](https://github.com/doitsujin/dxvk/wiki/Driver-support)). VKD3D-Proton recommends Mesa 26.1
([README](https://github.com/HansKristian-Work/vkd3d-proton)). What Vega lacks in hardware: ray tracing and mesh shaders. DirectX 11 games don't need them.
Vega 8 shares the PC's memory and is slow: fine to prove that it works, no showcase.

## What must work first

| | State |
|---|---|
| One processor core is enough to start with (boot menu) | works; 2 and 4 pass our tests in QEMU too |
| Real memory types (`set_pages_*`), or the chip reads old data | written, page tables checked in QEMU; a real cache hasn't been seen |
| The chip's piece of memory is reserved in PawOS and reached by its real address | the BIOS reports it as reserved, NT leaves such memory alone, and the translator refuses windows onto NT's own memory. A 2 GB window works in QEMU with the change in `ntoskrnl/mm/amd64/init.c`; the kernel on the stick needs it too |
| The video BIOS from ACPI's VFCT table | works in QEMU with a table of our own |
| MSI interrupts (one is enough) | works in QEMU with `edu`, on one and four cores; no real card yet |
| PCI Express settings beyond 256 bytes | read, not seen; QEMU's `q35` can test it |
| The driver lets go when something fails half-way | seen only without a card |
| A log that survives a freeze | works in QEMU, on a FAT32 drive and on the PawOS USB stick itself |
| The PC restarts by itself after a freeze | works in QEMU; the chip on AMD mainboards has its Linux driver in place, not seen |
| Firmware files in `system32\drivers\firmware\amdgpu`, never in this repository | place works |
| Our screen frame (NT draws on the chip) | not there. A first test can do without: a log, then one test picture |
| PawOS itself starts from USB on that PC, with the plain display driver | not tried on any real PC. **Comes before everything else here** |

## A safe start on a laptop's own screen

1. PawOS always starts with the plain display driver, which draws in the picture the PC's BIOS made. AMD's driver is never in the list of drivers that start by themselves.
2. It is started by hand from the desktop. A live USB keeps no changes, so every restart is a plain start again.
   Later, with changes kept: write "trying" before the start and wipe it after a minute of good picture. If "trying" is still there at the next start, the driver stays off.
3. `careful` (README.md) starts it: first the log, then the countdown chip on the mainboard, then the driver. No Y within 90 seconds, and the PC restarts by itself,
   even when it is frozen solid. Should that chip not work there, `careful` says so before anything starts, and holding the power button does it.
4. There is no way back to the plain driver without a restart once AMD's driver has set the screen up anew.
5. The very first start uses `virtual_display=all runpm=0 aspm=0 gpu_recovery=0`: the driver leaves the screen part alone, so the BIOS's picture should stay,
   and nothing goes to sleep or resets on its own.
6. Small steps, a restart between them: find the parts of the chip and stop; memory and one interrupt; a picture on the panel; only then the 3D part.

## What could go wrong for the PC

- **The internal drive.** "Not used" isn't enough: with wrong addresses nothing is certain. Save the files elsewhere first, and leave the drive's driver out of the test
  stick, or take the drive out.
- **Heat and power.** No clock, voltage or fan setting is ever written by us; AMD's defaults stay, except where an owner's card needs less (next point). No stress tests on a PC with a damaged board.
- **The second graphics chip** (GTX 1650 in that laptop) is left alone.
- For the RX 6800 in a virtual machine: the host has no screen while its only card is lent, a crash may need the power switch, and without an IOMMU the test doesn't happen.

The owner decides, and is there while it runs.
- **One known RX 6800 that crashed under load** until four things were set. Two are in the PC's BIOS (PCIe Gen 3, slower memory). Two belong to the driver, are lost at every
  start, and must be there before any program uses the card: GFXOFF off, and at most 208 W instead of 227.
  - GFXOFF: Linux's own option, in the registry value `Options`: `ppfeaturemask=0xfff73fff` (AMD's default without the bit 0x8000). Works today, not tried on a card.
  - Watts: Linux only has the file `power1_cap` for it. To be made: the driver writes a list from the registry (name and value) right after its start and **before the door
    for programs opens**; if a value is refused, the door stays shut and the log says why. Overpaw shows and changes the same list.
