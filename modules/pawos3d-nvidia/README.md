# 3D for NVIDIA cards

NVK, Mesa's own Vulkan driver for NVIDIA (26.3.2), built for PawOS. It talks to Linux's `nouveau` behind the door `\\.\PawCard0`, see
`drivers/graft/nvidia-count.md`. NVIDIA's closed driver and its programs have no part in it. It is for cards from about 2014 on (Maxwell), and
best from the GTX 16 and RTX 20 on. It shares all it can with AMD's and Intel's driver: libdrm with `pawdrm`, Mesa's patches and the test
programs in `modules/pawos3d`, and two small files of `modules/pawos3d-intel`.

## What works (2026-12-31)

On our pretend GTX 1650 for QEMU (`drivers/graft/tests/pretend/pawgpu.c` with `work=on`) `vkcube`, a turning cube, runs in PawOS start to end:
"NVIDIA GeForce GTX 1650 (NVK TU117), Vulkan 1.4.363", about 200 rounds a second, clean exit. With DXVK on top `d3d11cube` makes about 140 and
the 32-bit `d3d9cube` about 115, its first picture comes after 6 seconds. All of it also ran from an installed PawOS 1.0 stick.

**The pretend card can't draw, the window stays black.** So this shows that the driver starts, translates shaders, gets memory, hands over work,
hears that it is done, shows pictures and leaves. It says nothing about right pictures or speed. **No real NVIDIA card has run it.**
The pretend card also knows only the way without NVIDIA's firmware (`NvGspRm=0`); the real one goes through it for most things.

## Building

    tools/build-nvk.sh ../pawos3d ../pawos3d-intel MESA LIBDRM OUT

makes `vulkan_nouveau.dll` and `nouveau_icd.json`. NVK's shader compiler is written in Rust, so besides what Intel's driver needs, it wants
`rustc` with the target `x86_64-pc-windows-gnu`, `bindgen` and `cbindgen`. Programs find the driver through a value with the .json's full path
(REG_DWORD 0) under `HKLM\SOFTWARE\Khronos\Vulkan\Drivers`. With `BITS=32` in front (and an
OUT of its own) it is the one for 32-bit programs, registered under `HKLM\SOFTWARE\WOW6432Node\Khronos\Vulkan\Drivers`; then run
`../pawos3d/tools/rebase.py` over its folder.

The folder for a first try on a real PC is `drivers/graft/tests/kits/paw-nvidia`.

## What had to change

`patches/mesa-nvk-pawos.patch`, on top of the ones from `../pawos3d` and `../pawos3d-intel`:

- Windows for the pictures (`VK_KHR_win32_surface`), by way of ordinary memory as with the other two.
- The card is found by its door's number, Linux looks at a device file.
- **Off:** importing CUDA programs (needs a library we don't have), memory mapped to a wished address, and the exact times of shown pictures.

And in the shared part: `pawdrm`'s `_IOC` lost the direction of calls that libdrm makes with `drmCommandWriteRead` and its kind, so Linux saw only zeros.
