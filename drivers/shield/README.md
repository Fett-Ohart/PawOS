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
It also stays down while Setup is still at work, so that no trouble can spoil an installation. After two such failures it stays down until `System32\config\shield.dat` is deleted. How it went: `Report`, `Reason` and `Up` in `Services\PawShield\Now` (made anew at each start).

What it is NOT yet, so nobody takes it for more than it is:
- It starts as a driver, so anything that started earlier could have tampered with it.
- Only the kernel's own code is sealed, not its data, nor drivers.
- Nothing stops devices that write to memory by themselves (needs the IOMMU).
- After a real sleep (S3) it is down until the next start.
- Programs like VirtualBox can't use VT-x or AMD-V while it's up.

| File | What |
|---|---|
| `shield.c` | getting ready, memory, questions, the way back after a failed start |
| `svm.c`, `vmx.c` | AMD's and Intel's halves, included by shield.c |
| `asm.S` | the doors in and out |
| `test/` | a build that talks on the serial port, and `nasty.sys`, a harmless stand-in for a rootkit |

Tests without a real chip: AMD in QEMU (`-accel tcg -cpu qemu64,+svm,+npt`), Intel in Bochs built with `--enable-vmx=2`.
Written from AMD's and Intel's public manuals, nothing copied from other hypervisors.
