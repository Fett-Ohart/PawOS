# 3D programs in PawOS

Goal: run The Witcher 3, bought and installed through Steam. This folder holds the test programs, the tools, and the two lists that tell how far away that is:

- [walls.md](walls.md): every step from here to the game, and what is expected to break first at each one
- [radv-needs.md](radv-needs.md): what Mesa's AMD driver (RADV) needs from the driver graft to draw on a real card

## What works (December 31, 2026)

Seen in QEMU, one processor core, no graphics card. The processor draws everything ("software drawing").

| Test | How it gets drawn | Result in PawOS |
|---|---|---|
| `vkcube` | Vulkan 1.3 → Mesa's lavapipe | spins, about 65 frames a second |
| `d3d11cube` | DirectX 11 → DXVK 3.1.1 → lavapipe | spins with the frame-time graph, 2 to 3 frames a second |
| `d3d12cube` | DirectX 12 → VKD3D-Proton 3.2 → lavapipe, window through DXVK's dxgi | spins, about 11 frames a second |
| `tlscheck` | thread local variables of DLLs loaded later | 0 wrong |

The numbers say little: QEMU also imitates the processor there. The same DirectX 11 cube makes about 500 frames a second under Wine on the same computer.
| SuperTuxKart 64-bit, four cores | PawOS's own OpenGL, and Vulkan → lavapipe | loads and drives a race, in slow motion |
| Irrlicht's SpecialFX demo (32-bit, four cores) | DirectX 9 → DXVK → lavapipe, all 32-bit | the whole scene: textures, water, light; 0.2 pictures a second in QEMU |
| OpenTTD 16, Battle for Wesnoth 1.18 (64-bit, four cores) | DirectX 11 → DXVK → lavapipe | menus and mouse work; in OpenTTD a new game runs |
| `vkcube`, `d3d11cube` on AMD's driver | RADV → libdrm + `pawdrm/` → a pretend Raven chip | run, pictures black: the pretend chip answers but doesn't draw |

**Not tried:** a real graphics card, The Sims 2, any game downloaded through Steam.

`kit/` is the GameKit: double-click steps for trying Steam games, 64-bit and 32-bit, on a real PC (get ready, play, save the logs, try the AMD chip, try the Intel chip, take the parts out again).
It also runs straight from a live stick: there the stick is drive C, the kit already lies in `C:\GameKit`, and step 1 copies nothing (it used to delete the kit).
`play.c` finds the installed games and puts the parts next to the chosen one.
`pawdrm/` lets libdrm talk to the graft's `\\.\PawCard0`; `tools/build-radv.sh MESA LIBDRM OUT` builds AMD's Vulkan driver on top.

## What PawOS was missing

- Lavapipe turns shaders into machine code and looks up helper functions in all loaded DLLs with `K32EnumProcessModulesEx`. That was an empty shell, so
  DirectX 11 jumped to address 0 at its first frame. Now it is real (`dll/win32/psapi`, `kernel32`).
- Everything else came with `claude/pawos-clean`: thread local variables for DLLs loaded later, `WaitOnAddress`, the `...Ex` calls, the D3DKMT names.

## Known problems

- **The Vulkan loader must not ask our own dxgi for the card:** that runs in a circle through OpenGL and DXVK, and DirectX 11 programs freeze before the first picture. So our loader doesn't ask
  (`patches/vulkan-loader-no-dxgi.patch`). It finds drivers under `HKLM\SOFTWARE\Khronos\Vulkan\Drivers`; environment variables don't count for administrators.
- **Red and blue swapped** with DXVK: a mistake in Mesa's Windows window code, not ours. `patches/mesa-win32-rgba.patch` is the fix for its source.
  The DLL used in the tests was not rebuilt; the same format was changed in the finished file (one byte), which gives the same result.
- `GetProcessGroupAffinity` and `GetThreadGroupAffinity` are still empty shells. Nothing has failed because of them.
- The first DirectX 11 frame takes 6 to 9 seconds in QEMU, because the shaders are being made.

## The parts, and their licences

None of these are in this repository. The tests used the ready 64-bit packages of [MSYS2](https://packages.msys2.org) (mingw64); VKD3D-Proton was built from its source. The 32-bit Mesa and DXVK are built from source too, see `walls.md`, "The 32-bit half of the kit".

| Part | Version | Licence |
|---|---|---|
| [Mesa](https://mesa3d.org) lavapipe | 26.3.2 | MIT, some parts others |
| [LLVM](https://llvm.org) | 23.1.7 | Apache-2.0 with LLVM exception |
| [Vulkan loader](https://github.com/KhronosGroup/Vulkan-Loader) | 1.4.370 | Apache-2.0 |
| [DXVK](https://github.com/doitsujin/dxvk) | 3.1.1 | zlib |
| [VKD3D-Proton](https://github.com/HansKristian-Work/vkd3d-proton) | 3.2 | LGPL-2.1 |
| GCC's and winpthreads' libraries, SPIRV-Tools, zlib, zstd, libffi, libxml2, libiconv, gettext's libintl, tre | as packaged | GPL with runtime exception, MIT, Apache-2.0, BSD, LGPL |

If PawOS ever ships them, their licence texts go along, and for LGPL parts the source too.

## Run it again

`tests/build.sh` builds the test programs with Ubuntu's mingw-w64. `tools/` has the scripts that were used; the paths inside are for `/home/user/w3d`.
`netcheck` (sockets, needs any web server to talk to), `certcheck` (certificate chains) `filecheck` (listing, moving and deleting files), `timecheck` (size and time asked in five ways) `listcheck` (folder listings against Steam's own list) and `tokencheck` (the locked-down tokens of browsers) are built for 64-bit and 32-bit, because the two halves can fail differently.
`hd.sh` starts a PawOS installed on a disk, `inject.sh` puts freshly built modules into it, `pcap.py` lists captured packets. `go.sh BASE VM` does all of it in one go, `lg.sh` shows the interesting log lines,
`memfind.py` searches a running machine's memory, `delay.py` lists missing functions that a program only notices when it calls them, `stubhits.py` the empty ones.
`stacks.c` prints where every thread of a running program stands (for hangs), `sayfile.c` copies text files into the debug log, `vm.py` types, clicks and takes pictures.

1. Put the DLLs of the parts above and the built tests into `set/`. `imp.py SYSTEM32` lists what the set asks for and PawOS lacks; `stubs.py DIR` lists what is only an empty shell.
2. `wrun.sh PICTURE SECONDS vkcube.exe 10` tries a test under Wine first.
3. `dbgiso.py IN OUT` makes a disc that starts the live desktop with the debug log on; `tools.sh` packs the set into a second disc.
4. `boot.sh NAME DISC`, then `desk.py NAME`: starts PawOS and remembers the moment the desktop is there.
5. `t.sh NAME DISC 35 d3d11cube 60`: back to that moment, runs the test, shows the log and takes a picture. This takes about 40 seconds.

The build's own test programs, in `tests/`, are GPL-2.0-or-later.

## The cubes for a real chip (`cubes/`)

`Intel cubes.cmd` and `NVIDIA cubes.cmd` start `pawcubes.exe`, which runs `vkcube`, `d3d11cube` and the 32-bit `d3d9cube` one after the other. Made after
the first real laptop, where the cubes closed on a slow stick before anyone saw why. It finds the chip's door by the driver's name, copies itself to the PC's own
drive, waits up to 15 minutes for a first picture, counts 15 seconds from there and asks what was seen. A cube that stops keeps a box open with the reason.
The log beside the two files ends with the driver's own log. The package holds `PawCubes/3d`, `PawCubes/3d32` (the libraries of the Intel and NVIDIA kits) and
`PawCubes/driver` (newer `lxi915.sys` and `lxnouveau.sys` for the two `Newer ... driver.cmd`). Started by hand, the cubes work as before, without boxes.
As part of PawOS they lie in `%SystemRoot%\PawCubes`, with a Start menu entry (`lnk.py` makes it) and `LICENCES.txt` beside them, and the log goes to `%SystemRoot%\PawGrafts`. While a cube spins, the
card's temperature, clock, load and power go into the log every two seconds, if its driver knows them. Only the wanted chip's Vulkan driver is loaded, and no layers that
other drivers put in everywhere (`VK_LOADER_DRIVERS_SELECT`, `VK_LOADER_LAYERS_DISABLE`): a maker's driver may be installed without running.
