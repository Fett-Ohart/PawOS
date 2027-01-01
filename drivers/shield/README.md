# The Shield

A small layer *underneath* PawOS (a hypervisor) that even the kernel can't get past. AMD (AMD-V) and Intel (VT-x).
**Early version, never run on a real PC yet.**

What it does when PawOS starts:
- puts the running PawOS inside a guest, on every processor,
- makes the kernel's code read only from below: a write to it gets a fault instead,
- hides its own memory: PawOS reads zeros there,
- says honestly that it's there (CPUID leaf 0x40000000, "PawOS Shield"). It never gives programs made-up answers about the PC.

**When it stays down, PawOS starts as if it weren't there:** the processor can't do it, it's switched off in the BIOS, something
else already uses it (PawOS inside some virtual PCs), Safe Mode, "Start without the Shield" in the F8 menu (`/NOSHIELD`),
`Enabled` = 0 under `Services\PawShield\Parameters`, or the last start with it didn't get through its first 90 seconds.
It also stays down during Setup and on discs and sticks PawOS runs from: a failure can't be written down there, so it would come back at every start. Likewise during the one try that a fresh update gets: trouble with the Shield alone would take the whole update back. For tests, `/TRYSHIELD` among the start options brings it up there anyway. After two such failures it stays down until `System32\config\shield.dat` is deleted. How it went: `Report`, `Reason` and `Up` in `Services\PawShield\Now` (made anew at each start).

**When it starts.** After a start that went well (90 seconds, or switched off properly) the Shield leaves a note on the Btrfs drive
(`sdk/include/reactos/shieldnote.h`, in the part Btrfs keeps free, next to the note of an update). FreeLoader takes the note back
and adds `/SHIELDEARLY`: then the Shield starts as the very first driver. Without a note it starts a few seconds later, once the
drives are there, and has to prove itself first. If FreeLoader finds a note that was taken back and never renewed, the last start
ended badly: `/SHIELDFAILED`, and the Shield stays out. The note belongs to one subvolume, so a freshly updated PawOS starts late first.
On FAT32 there's no place for the note: always the later start. FreeLoader's part is in both `freeldr.sys` and `rosload.exe`:
change them together.

**When a processor gets stuck on the way in,** another one notices after 10 seconds and restarts the PC, which then starts without the Shield.

**Drivers can ask to be sealed** (`sdk/include/reactos/drivers/pawguard/pawseal.h`), Paw Guard's does. They may ask before the Shield is up.
Only for drivers that never unload.

What it is NOT yet, so nobody takes it for more than it is:
- It starts after FreeLoader and the kernel, so whatever changes those two comes before it.
- Only code is sealed: the kernel's, and Paw Guard's driver with what it's made of and the kernel's two pointers to it. Not their changing data, nor other drivers.
- Nothing stops devices that write to memory by themselves (needs the IOMMU).
- PawOS only has a light sleep, and the Shield stays up through it. Before the firmware's real sleep (S3) gets used, it needs a way back up.
- Programs like VirtualBox can't use VT-x or AMD-V while it's up.

| File | What |
|---|---|
| `shield.c` | getting ready, memory, questions, the way back after a failed start |
| `svm.c`, `vmx.c` | AMD's and Intel's halves, included by shield.c |
| `asm.S` | the doors in and out |
| `test/` | a build that talks on the serial port, and `nasty.sys`, a harmless stand-in for a rootkit |

Devices above the first 512 GB of addresses (some AMD PCs put NVMe drives there) are added to the tables when they're first touched.
To see the stuck processor: build with `-DSHIELD_HANG=2`.

Tests without a real chip: AMD in QEMU (`-accel tcg -cpu qemu64,+svm,+npt`), Intel in Bochs built with `--enable-vmx=2`.
Written from AMD's and Intel's public manuals, nothing copied from other hypervisors.
