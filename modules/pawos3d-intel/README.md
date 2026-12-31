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

DirectX runs on top, with the libraries of `modules/pawos3d`: `d3d11cube` (DXVK) about 30 rounds a second on Comet Lake and 195 on Lunar Lake,
`d3d12cube` (VKD3D-Proton) about 118 on both. All leave cleanly. Why DirectX 11 is slower with i915 (a pause of about 128 ms now and then) is open.

The pretend chips follow the list of orders and report back, but **they can't draw: the window stays black.** So this shows that the driver starts,
translates shaders, gets memory, hands over work, hears that it is done, shows pictures and leaves. It says nothing about right pictures or real speed.
No real Intel chip has run it.

## Building

    tools/build-anv.sh ../pawos3d MESA LIBDRM OUT

makes `vulkan_intel.dll` and `intel_icd.json`. `patches/pawdrm-for-intel.patch` belongs into `modules/pawos3d` first, if it isn't there yet.
Programs find the driver through a value with the .json's full path (REG_DWORD 0) under `HKLM\SOFTWARE\Khronos\Vulkan\Drivers`.

## What had to change

- **Bits in structures.** Compilers for Windows pack them differently, and Intel's shader compiler checks the size: `-mno-ms-bitfields`.
- **`long` has 32 bits on Windows.** Two places cut 64-bit numbers with it: a program's own memory given to the chip, and a constant in shaders.
- **The state table** was a file in memory, mapped again and again as it grew. Here it is one reserved stretch of addresses that gets filled.
- **Memory given back in pieces.** Intel's driver maps more than it wants and gives the front back. `pawdrm` now counts pieces.
- **Leaving.** When a program ends, Windows ends all other threads first and then lets the DLLs clean up. Mesa wakes its helpers there. PawOS's
  `RtlWakeAllConditionVariable` then waits forever for a thread that is gone (`InternalWake` in `sdk/lib/rtl/condvar.c`), so the window stayed.
  Here Mesa skips that step. The real repair is commit 84c81258c on `claude/project-thread-fe6w53`; not yet tried with Mesa's own step put back.
- **Left out:** waiting for a picture to be shown (`present_wait`), choosing the address of a mapping, performance counters.

## Next

A real chip. Then ray tracing (switched off, needs a bigger build), video, 32-bit programs, and windows without the detour through GDI.
