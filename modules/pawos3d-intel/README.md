# 3D for Intel graphics

Mesa's own Vulkan driver for Intel, ANV, built for PawOS. It talks to Linux's `i915` (up to about 2023) or `xe` (Lunar Lake, Battlemage and newer)
behind the door `\\.\PawCard0`, see `drivers/graft`. It shares everything it can with AMD's driver: libdrm with `pawdrm`, Mesa's patches and the test
programs are in `modules/pawos3d` (made by the thread "Get Witcher 3 running in PawOS"; until both are merged, on branch `claude/project-thread-fe6w53`).

## What works (2026-12-31)

`modules/pawos3d/tests/vkcube.c`, a turning cube, runs in PawOS on both of our pretend chips for QEMU (`drivers/graft/tests/pretend`), start to end:

| Chip | Linux driver | |
|---|---|---|
| Comet Lake (`pawintel`, with `work=on`) | i915 | "Intel(R) UHD Graphics (CML GT2)", Vulkan 1.4.363, about 190 rounds a second |
| Lunar Lake (`pawlunar`) | xe | the same path, about 220 rounds a second |

DirectX runs on top, with the libraries of `modules/pawos3d`: `d3d11cube` (DXVK) about 160 rounds a second on Comet Lake and 195 on Lunar Lake,
`d3d12cube` (VKD3D-Proton) about 118 on both. All leave cleanly.

**32-bit programs** have a driver of their own, built from the same sources. In rounds a second, once each, four processors:

| 32-bit cube | Comet Lake, i915 | Lunar Lake, xe |
|---|---|---|
| Vulkan (`vkcube32`) | 230 | 290 |
| DirectX 9 (`d3d9cube`, DXVK) | 96 | 79 |
| DirectX 11 (`d3d11cube32`, DXVK) | 160 | 125 |

DirectX 9 on Comet Lake shows its first picture only after 19 seconds, in 64-bit too: Intel's compiler works that long on one big shader, on QEMU's
slow processor. Lunar Lake needs 1 second. How long a real processor takes isn't measured. DirectX 12 has no 32-bit half in the kit, no game we know wants it.

The pauses of 128 ms that DirectX 11 had with i915 were our pretend chip's mistake: it came back from a jump that has no way back, and then read
60 MB of empty memory as orders.

The pretend chips follow the list of orders and report back, but **they can't draw: the window stays black.** So this shows that the driver starts,
translates shaders, gets memory, hands over work, hears that it is done, shows pictures and leaves. It says nothing about right pictures or real speed.
No real Intel chip has run it.

## Building

    tools/build-anv.sh ../pawos3d MESA LIBDRM OUT

makes `vulkan_intel.dll` and `intel_icd.json`. With `BITS=32` in front it is the one
for 32-bit programs; give that an OUT of its own, and `HOST=` the first OUT saves building the translators twice. `../pawos3d/tests/build32.sh` makes the cubes.
Programs find the driver through a value with the .json's full path (REG_DWORD 0) under `HKLM\SOFTWARE\Khronos\Vulkan\Drivers`,
32-bit ones under `HKLM\SOFTWARE\WOW6432Node\Khronos\Vulkan\Drivers`. Give 32-bit libraries their own places with `../pawos3d/tools/rebase.py FOLDER`.

## The kits

- `kit/` is the folder **paw-intel** for a live stick: start i915 by hand behind the running picture, then three cubes (Vulkan, DirectX 11, 32-bit DirectX 9), and two logs.
  Beside the scripts belong `lxi915.sys`, `careful.exe`, `lxwatch.sys`, and the folders `3d` and `3d32`.
- The GameKit (`../pawos3d/kit`) has the step `6-try-the-intel-chip` for games.

Both ran from a live stick in the pretend Comet Lake laptop, its panel lit by the "BIOS" first. No real chip yet.

## What had to change

- **Bits in structures.** Compilers for Windows pack them differently, and Intel's shader compiler checks the size: `-mno-ms-bitfields`.
- **`long` has 32 bits on Windows.** Two places cut 64-bit numbers with it: a program's own memory given to the chip, and a constant in shaders.
- **The state table** was a file in memory, mapped again and again as it grew. Here it is one reserved stretch of addresses that gets filled.
- **Memory given back in pieces.** Intel's driver maps more than it wants and gives the front back. `pawdrm` now counts pieces.
- **Leaving.** When a program ends, Windows ends all other threads first and then lets the DLLs clean up. Mesa wakes its helpers there. PawOS's
  `RtlWakeAllConditionVariable` then waits forever for a thread that is gone (`InternalWake` in `sdk/lib/rtl/condvar.c`), so the window stayed.
  Here Mesa skips that step. The real repair is commit 84c81258c on `claude/project-thread-fe6w53`; not yet tried with Mesa's own step put back.
- **32-bit programs.** Vulkan's functions clean up their arguments themselves there (`VKAPI_CALL`), which Intel's files don't say, because Linux knows
  no difference: `tools/callconv.py` writes it in. The state tables reserve 16 MB each instead of 1 GB. And one old question to i915 (`GETPARAM`) holds an
  address, so it is shorter from a 32-bit program: `drivers/graft/kernel/door.c` translates it, as Linux's `i915_ioc32.c` does.
- **Left out:** waiting for a picture to be shown (`present_wait`), choosing the address of a mapping, performance counters.

## Next

A real chip. Then ray tracing (switched off, needs a bigger build), video, and windows without the detour through GDI.
