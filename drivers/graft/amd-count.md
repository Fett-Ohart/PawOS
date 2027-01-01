# How big is AMD's driver for the graft?

Counted on 2026-12-31 with Linux 7.4's `amdgpu`, unchanged, against the translator in `kernel/`. None of its files are in this
repository. `tools/new-linux.py try LINUX --with-amd` repeats the count.

| | Linux 6.12.124 | Linux 7.4 |
|---|---|---|
| Files that build | 778 of 778 | **962 of 962** |
| Words the translator lacked at first | 104 | about 98 |
| Words it lacks now | | **0** |
| Finished driver | never joined | `lxamdgpu.sys`, 12 MB. Starts and works on our pretend Vega 8 (STATUS.md) |
| Has met a real card | no | **no** |

Left out by the settings used: ACPI (laptop parts), sound over HDMI, compute without graphics (KFD), very old cards (SI and CIK).

"Lacks 0 words" is a small sentence. It means every question gets an answer. It doesn't mean the answers are good enough for a real card.
Which ones are, says [STATUS.md](STATUS.md).

## The real mountain: words that exist but aren't good enough yet

1. **Picture memory types** (`set_pages_*`): only nod today. A real card would read stale data.
2. **Several processor cores**: read only, never run. Any PC with an AMD card has them.
3. **Memory**: AMD wants gigabytes in pieces, gets 2 MB blocks that are only handed back when the driver leaves.
4. **Our screen glue** (`kernel/drm.c`) only knows simple cards whose memory is one flat window.
5. **Programs opening the card** (`ioctl`, `mmap`, file handles): not there. Without them no 3D, because Mesa, the open 3D library, needs
   them, and Mesa has to be brought over too.
6. **Sleep, power and fan control** on real hardware.

## What can be tested without an AMD card

- Done: the new words, on QEMU's practice card. Done: starting the driver without a card, and it leaves cleanly.
- AMD's screen timing mathematics (floating point in the kernel): same input here and on Linux must give the same output.
- The whole road for 3D, with `virtio-gpu`, Linux's driver for a virtual 3D card in QEMU, and Mesa.

QEMU has no imitation of any card `amdgpu` drives. Waking up a card, its firmware, its screens and its speed need a real one,
in a spare PC.

## Firmware: what the licence says

`amdgpu` names 567 firmware files. AMD's licence (read in Debian's copyright file for firmware-nonfree, 2025-08-08; the original in
linux-firmware couldn't be reached from here) lets anyone copy and pass them on, free of charge, in binary form, if AMD's
copyright, permission and disclaimer texts come along. It forbids taking them apart and points to US export law. It isn't
an open licence, so the files don't belong among this repository's GPL sources. Linux distributions ship them as a
separate package. This is a reading by a programmer's assistant, not legal advice. **No firmware is in this repository.**
