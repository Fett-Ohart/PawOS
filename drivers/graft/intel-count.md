# Intel graphics: how far the graft is

Counted on 2026-12-31 with Linux 7.4, unchanged. None of these drivers' files are in this repository, and no firmware.
Linux has two drivers for Intel graphics and both are here, because together they cover nearly every Intel PC in use:

| | `xe` | `i915` |
|---|---|---|
| For | Lunar Lake, Panther Lake and Arc "Battlemage". Older ones, from Tiger Lake on, only when forced | everything before that, up to Meteor Lake and Arrow Lake, and the first Arc cards |
| Files that build | 424 of 424 | 483 of 483 |
| Words the translator lacks | 0 | 0 |
| Finished driver | `lxxe.sys`, 3.9 MB | `lxi915.sys`, 4.3 MB |
| Starts and leaves in a virtual machine without a card | 5 of 5 on one processor, 5 of 5 on four | 5 of 5 on one, 5 of 5 on four |
| Has met a real chip | **no** | **no** |

"Lacks 0 words" means every question gets an answer, not that every answer is good enough. QEMU has no imitation of an Intel graphics chip,
so only the first steps have run: the driver registers, finds nothing, tidies up.

## Building them

    python3 tools/new-linux.py try LINUX --with-xe        (or --with-i915)
    python3 tools/new-linux.py join LINUX /some/where/xe.obj
    cmake ... -DGRAFT_XE=/some/where/xe.obj -DGRAFT_I915=/some/where/i915.obj    then    ninja lxxe lxi915

`GRAFT_WORK` must be another folder for each of the two. `xe` borrows the screen code of `i915` and builds it with other settings, so the same file
is compiled twice, once for each. Run `new-linux.py settings LINUX` first: it also has Linux make two headers that `xe` needs.

What only Intel needs is in `kernel/families/intel/`. `missing.c` there lists what says no, or nods.

## Left out on purpose

- Graphics memory shared freely with a program's own memory (`DRM_GPUSVM`, "userptr"): needs Linux's view of a program's memory. Mesa works without it.
- Saving the chip's state after a crash (`I915_CAPTURE_ERROR`), virtual graphics chips for virtual machines, performance counters.

## What a first picture needs

Read in the drivers' code, nothing tried.

| What | State here |
|---|---|
| The table of the laptop's screen (VBT). On UEFI PCs the BIOS leaves it in memory and points to it in the chip's PCI settings (0xFC) | Linux finds it with ACPI's help (`intel_opregion.c`), and ACPI is off here. To do |
| The memory the BIOS set aside for graphics | looked up the way Linux does at its start, not seen running |
| Firmware from linux-firmware: `i915/` and `xe/`, for the screen's sleep states (DMC), the chip's scheduler (GuC) and video (HuC) | Goes to `system32\drivers\firmware`, licence beside it. Without DMC there is still a picture. `xe` can't do without GuC |
| A frame that shows the picture to NT | `video/video_glue.c`, now used by `lxbochs`. To do |
| Switching the chip off to save power | says no, it stays on |
