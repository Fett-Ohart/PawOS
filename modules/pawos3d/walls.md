# The walls between PawOS and The Witcher 3

State: December 31, 2026. "Seen" means tried in PawOS. "Read" means looked up in program files, source or official pages. "Guess" means exactly that.

## A. Steam

| Step | State | What breaks first |
|---|---|---|
| 1. `SteamSetup.exe` runs (32-bit) | seen: runs to its last page on an installed PawOS | done |
| 2. `Steam.exe` starts and updates itself (about 66 64-bit and 29 32-bit files) | seen: both rounds of updates install, then the newest 64-bit version starts by itself | done, bugs of ours on the way, see "What stopped Steam" |
| 3. The client itself | seen: starts, shows its loading picture, talks to its own web page | everything after that is drawn by the web browser of step 4 |
| 4. The built-in web browser (Chromium, `steamwebhelper.exe`), which draws nearly everything | seen: the window "Sign in to Steam" opens and moves, and shows the boxes for name and password after about two minutes, on four processors, also in the merged version. The QR code only shows "retry" in our sandbox, which has no WebSockets, so PawOS isn't cleared there | see "What stopped the web browser" and "A false alarm" |
| 5. Signing in, buying, downloading 50 GB or more | **the owner's own step, on their own account** | needs a drive that holds up under long writing. FAT32 can't hold files over 4 GB, so NTFS or Btrfs |
| 6. Steam's service (`SteamService.exe`, 32-bit) | seen: installs and starts | it crashed on `CloseTrace`, fixed |

Steam's own program has been 64-bit since December 2025, so 32-bit programs matter for its installer, service and helpers, not for its window.

### What stopped Steam

- **32-bit sockets.** `afd.sys` answered 32-bit programs in the 64-bit shape for five requests (socket state, connection handles, event select, event list, accept). A 32-bit program
  never noticed that its connection was up. `tests/netcheck.c`, 32-bit: 7 wrong before, 1 after; the 64-bit one always had 1. The one left: an extra "you can write" event after sending.
  The two accept requests are only built, not tested.
- **Certificates.** `crypt32` didn't tell `bcrypt` which RSA padding to expect, so every certificate signed with RSA and SHA-2 counted as forged. `tests/certcheck.c` shows it.
- **Moving the unpacked files into place.** Steam lists the unpacked folder with `FindFirstFileEx` and the "large fetch" hint. Our kernel32 refused the hint, Steam saw an empty folder,
  moved nothing and started over, forever. `tests/filecheck.c` asks that way now. It also wants `ktmw32.dll` and `MoveFileTransacted`: our versions change files right away
  and can't undo, `dll/win32/ktmw32/ktmw32.c` says what that means.
- **One file missing from a big folder's listing.** `FindNextFile` dropped a file when its name ended on the very last byte of the 16 KB buffer (`<=` where `<` was right, `dll/win32/kernel32/client/file/find.c`).
  Steam missed one of its 6,923 files, a different one each time, and installed everything again. `tests/listcheck.c` finds it. The line came from ReactOS, so any program there can meet it.

### What stopped the web browser

Steam's window is Chromium 126. It runs its helpers locked down, and asks far more of the system than an ordinary program. In the order they showed up:

- **Process times and counters refused.** `NtQueryInformationProcess` wanted full query rights where Windows takes the limited ones.
- **Shared memory that must stay read-only.** A security descriptor given to an unnamed object was thrown away, so any copy of the handle could get writing back. `ObInsertObject` keeps it now.
- **Missing or empty functions:** `QueryUnbiasedInterruptTimePrecise`, `CompareObjectHandles`, `GetPointerDevice`, `NetGetAadJoinInformation`, `SHGetPropertyStoreForWindow`,
  `GetIfTable2` and its family (the list of network cards), `SetProcessDpiAwareness`, `WSASendMsg`, `FreeLibraryWhenCallbackReturns`. `tools/stubhits.py` lists the empty ones a program folder asks for.
  `CancelSynchronousIo` and `SHGetPropertyStoreForWindow` still only say "not implemented", politely.
- **Integrity levels.** The kernel didn't know them, so no locked-down token could be made. Tokens now carry, copy and report a level. **Nothing is denied because of it yet**, so this sandbox is weaker than on Windows.
- **A token that pointed at freed memory.** `NtFilterToken` copied the list of restricting SIDs but not the SIDs. The bug came from ReactOS; it can hand out wrong rights or crash.
- **The door to CSRSS** (`\Windows\ApiPort`) was closed to restricted programs, so none could start. Everyone may connect now, as on Windows.
- **The shape of system calls.** Chromium reroutes some calls and only does it when ntdll's stubs look byte for byte like Windows'. Ours had the first two instructions swapped.

- **Copying a handle.** Chromium asks for a mutex with one access bit that only events have. Windows drops such bits; ours refused the whole copy, so the drawing helper never started.
- **The list of running programs.** `tlhelp32.h` had 32-bit sizes in it (`th32DefaultHeapID`, the heap entries), so `Process32FirstW` refused every 64-bit program built with the normal headers,
  and the older `Process32First` cut the names. The bug came from ReactOS. `tests/proclist.c` shows it.

- **Cancelling a wait.** `UnregisterWaitEx` has to set the event it is given, always. Ours only did when the callback ran at that very moment, so Chromium's main thread waited forever.
  Rewritten in `sdk/lib/rtl/wait.c`, without the races the old one had. The bug came from ReactOS. `tests/waitreg.c` shows it: 3 wrong before, 0 after.
- **Patching a system function took away the next page's right to run.** Writing to a copy-on-write page changed the rights of 4 KB counted from the written address, not of its page, so the change
  spilled over (`MmAccessFaultSectionView`). Every program that hooks functions can meet this: browsers, game overlays, mod loaders. The bug came from ReactOS.
  `tests/patchchild.c`: 5 wrong before, 0 after.

- **Function tables that grow.** V8 (Chromium's JavaScript) tells the system where its freshly made code is through `RtlAddGrowableFunctionTable`. It was missing, the storage helper called address 0. `tests/fntable.c`, 64-bit only.
- **"Which handles do I have open?"** A locked-down helper asks for its own list (`NtQueryInformationProcess`, class 58) and quits when nobody answers.
- **"Try to share this lock" broke the lock.** `TryAcquireSRWLockShared` on a lock that someone else held alone overwrote it with nonsense, and both sides waited forever. V8 does this all the time.
  The bug came from ReactOS. `tests/srwcheck.c`: 4 wrong before, 0 after, in both halves.
- **A library that is already open needed the loader lock.** A new thread held that lock and waited for random numbers, the main thread was fetching them with `LoadLibrary` and waited for the lock.
  The program's own modules answer without the lock now (`LdrpFindPinnedModule`), and `rpcrt4` brings `bcryptprimitives.dll` along from the start, both as on Windows. `tests/ldrlock.c`: 4 wrong before.
- **A clock that jumped.** `timeGetTime` read a different clock after `timeBeginPeriod(1)`, 15 seconds away from the first one in our VM, and went back with `timeEndPeriod`. Chromium checks that time
  only moves forward and stopped itself. Many games time their frames with it. There is one clock now, the same as `GetTickCount`, with fine steps in between (`TIME_Now` in `dll/win32/winmm/time.c`). `tests/mmclock.c`.
- **"Here's a caller" when nobody called.** A failed `accept` came back from `msafd` as a 32-bit -1. In a 64-bit program that is 4294967295 and not `INVALID_SOCKET`, so every 64-bit server that asks until nobody
  is left got a connection that doesn't exist. Steam's page and Steam's program talk over 127.0.0.1 like that. Also fixed: the own port was byte-swapped after `connect`, and `TCP_NODELAY`, `IP_TTL` and `IP_TOS`
  couldn't be read. `tests/loopcheck.c`: 24 wrong before, 0 after, in both halves, and 0 in Wine.

When a 64-bit program crashes, the debug log now also lists the likely callers (`dll/win32/kernel32/client/except.c`).

`tests/tokencheck.c` makes the two kinds of token and starts a child with each: 0 wrong in 64-bit and in 32-bit.

In the sandbox where this was tested all secure traffic is re-signed by a gateway, so its certificate was added to the test VM by hand. A normal PC doesn't need that.

**The page and the client couldn't talk (all fixed, tests `acceptex`, `bigsend`, `cbwalk`):**

- `AcceptEx` gave back addresses with a length of 131086 instead of 16, didn't notice a caller who was already waiting, and the new socket refused options after `SO_UPDATE_ACCEPT_CONTEXT`. Steam showed "Transport Error 0x3000".
- The window callback path blanked a thread's working registers (rbx, rbp, rsi, rdi, r12 to r15) while the program's own code ran inside it. A debugger or a profiler that walks the stack from there ends at address 0. Chromium has such a profiler and crashed at random.
- AFD cut every overlapped send off at its 8 KB window and reported it as finished. The first long answer of the client (names of all gamepad buttons) never arrived whole, and the page waited for it for ever. A send now stays in line until all of it went through the window. The pieces are sent in a loop: on one PC each is done before the call returns, and nesting them used up the kernel stack.

**"Connected, but no internet" (fixed, test `netadapt`):**

- `GetAdaptersAddresses` never listed the router. Windows' network list calls a PC without one "local network only", and so did ours, to every program that asked.
- A connected UDP socket gave 0.0.0.0 as its own address, the list of own addresses held only 0.0.0.0, and asking "which address would I use to get there" wasn't there.

**Several cores (all fixed):** what stopped or slowed Steam with four processors.

- TCP/IP used two locks in opposite orders when it put packets together, for every packet that came in. Two processors could each hold what the other wanted, and all downloads stopped. An entry could also be freed while another processor still used it. There is one lock now, and a packet in one piece doesn't touch the list at all.
- e1000 and NDIS assumed that sending and "that packet is out" never happen at the same moment. The ring of the card could count as full for ever, and a waiting packet could miss its last wake-up call.
- Dropping a view of a file stopped all processors once per page, also for pages that were never used. It is one stop for 32 pages now (test `viewstress`: 125 rounds before, 393 after).
- `SetThreadDpiAwarenessContext` was an empty stub that wrote to the debug log. Chromium calls it around each picture: 170 lines a second, and each line stops all processors.
- The debugger could wait for a lock whose owner it had frozen itself, and the start of the system hung.

Pausing a thread and reading its registers is fine (test `pausestress`: as fast as Wine). When every processor is busy it can take seconds, though: a paused thread waits in line like any other.

### What the client's files ask for

The first check against `claude/pawos-clean` (77b59c6b) found 24 functions missing. They exist now, most of them small and honest: event tracing (`Event*`) with nobody listening,
`AddMandatoryAce`, `CreateRemoteThreadEx`, `DiscardVirtualMemory`, `PowerCreateRequest` and its two friends, registry calls by way of kernel32. Three to know about:

- `SetProcessMitigationPolicy` says yes but enforces nothing. Chromium's sandbox is weaker here than on Windows.
- `CreateAppContainerProfile` and `DeriveAppContainerSidFromAppContainerName` say "not implemented": there are no app containers.
- `WerRegisterRuntimeExceptionModule` says "not implemented" too.

Still missing as whole DLLs: `mf`, `mfplat`, `mfreadwrite` (only for the video helper `winh264.dll`), `msvcr120` (only for `gldriverquery64.exe`).

### AMD's questions reached Linux without their direction (repaired 2027-01-01)

Found by the NVIDIA thread. libdrm's `drmCommandWrite`, `drmCommandRead` and `drmCommandWriteRead` give `_IOC` a direction that is already in its place, and `pawdrm/include/sys/ioccom.h`
shifted it once more, so it fell out. Linux then copies nothing in or out. On a real AMD chip every question of RADV and `amdcheck` would have failed. GameKit, 2, 3 and 4 have this mistake, GameKit-5 doesn't.
The pretend chip never noticed because it only looked at the call's number. Now it refuses a call that has a size but no direction: the old build fails four checks of `amdcheck`, the new one passes,
and the Vulkan and DirectX 11 cubes run on the pretend Raven and Navi 21 in PawOS. Intel's driver doesn't use these three functions for its work.
Checked by the graft thread the same evening: the new `amdcheck` passes every line on Linux's real amdgpu code (3.65) with their pretend Vega 8 in QEMU. Then GameKit-5's step 4 ran there too: RADV's Vulkan cube (879 pictures)
and the DirectX 11 cube (441) start and end, 4,402 draws and 9,544 jobs accepted, no page fault, nothing in the driver's log. Their chip runs no shaders, so the windows are black: whether pixels are right, only a real chip can say.
Seven lines "ioctl 45 ... -22" at the start are most likely Mesa asking for kinds of hardware parts the chip doesn't have (`ac_gpu_info.c` skips those and goes on); read, not traced.

### A false alarm: QEMU's AVX2

With a processor that has AVX2 (`-cpu EPYC`), Steam's drawing helper crashed in PawOS again and again. It's QEMU 8.2.2's fault: Chromium for Linux, run by the same QEMU without PawOS, drew
86,990 of 308,000 pixels wrong with EPYC and none with Nehalem. Test Steam and Chromium with `-cpu Nehalem`. `tests/avxfault.c` (page faults and paused threads, 0 wrong) and
`tests/avxops.c` (130 instructions; only the two approximate ones differ, which is allowed) found nothing wrong in PawOS. Steam on a real processor with AVX2 is untested.

The cause, found on 2027-01-01 with GameKit's 32-bit DirectX 9 cube, which crashed every time with `-cpu max` ("memory at 0x88631000 could not be read"): QEMU 8.2.2 takes index register 4
for "no index", also in AVX2's gather commands, where YMM4 is a normal index. `tests/qemugather.c` shows it on plain Linux, without PawOS. QEMU 11.2.0's source has the repair.
Use `-cpu Nehalem`, or `-cpu max,avx2=off,fma=off` to keep AVX: the cube runs with both. `tests/avx32.c`: 32-bit programs keep their YMM registers through page faults,
handled exceptions and pauses in PawOS (0 wrong of about 170,000). A real processor with AVX2 is still untested.

### Found on the merged version

- UDFS cut the addresses of its cached blocks to 32 bits, so a DVD or stick image could stop the start of the system (`WCACHE_ADDR_MASK`).
- `LoadLibraryEx` ignored every `LOAD_LIBRARY_SEARCH_...` flag, and folders from `AddDllDirectory` and `SetDefaultDllDirectories` were noted but never used. So a Vulkan driver with its helper
  files in its own folder didn't load. `tests/dllsearch.c`: 7 wrong before, 0 after, in both halves, and 0 in Wine.

### Small games through the kit

Three games run in PawOS with the processor drawing (QEMU, four cores, slow). On the way there:

- **OpenTTD** (DirectX 11): `CreateFile2` was missing. Then the kit's XAudio2 crashed on a PC without a sound device: a mistake in Wine's FAudio, `patches/wine-xaudio2-no-sound-device.patch`,
  built with `tools/build-xaudio2.sh`, checked with `tests/soundcheck.c`.
- **Battle for Wesnoth** (DirectX 11 through SDL): `CancelMibChangeNotify2` and its relatives were missing. The game and the kit both bring `libwinpthread-1.dll` in different versions, and only one
  file of a name can be loaded: `tools/own-names.py` renames the kit's. Full screen filled only 1280x720: DXVK 3.1.1 hands its presenter the old size on a resize and relies on the driver
  noticing, which Mesa's GDI path doesn't: `patches/dxvk-resize.patch`, test `tests/maxsize.c`.
- **SuperTuxKart** races on Vulkan too, in slow motion.
- PawOS's own dxgi (`CreateDXGIFactory`) failed because gdi32 asked the kernel before its own table in `D3DKMTCreateDevice`. Fixed in `claude/pawos-clean` (94d7cc4d7); test `tests/dxgicheck.c`.
- A running program that can't load a library no longer gets a message box from ntdll; it gets the error, as on Windows.
- When a picture looks frozen, check first if it is an old picture behind a window that doesn't paint.

### The 32-bit half of the kit

For older games such as The Sims 2 (32-bit, DirectX 9). The game itself has never been tried here.

- **How it's built:** Mesa 26.3.2 (lavapipe, llvmpipe) and DXVK 3.1.1 as i686, with LLVM 21.1.8 from MSYS2's i686 packages. The kit's folders are `3d32` and `runtime32`; `play.exe` picks them by looking
  at the game's own header.
- **The trap:** MSYS2's LLVM 21.1.8-4 needs the C++ library of GCC 15 (`gcc-libs 15.2.0-10`). With the one from 16.2.0 everything links, and then jumps to address 0 at the first shader.
- **Where the driver is registered:** 32-bit programs look under `HKLM\SOFTWARE\WOW6432Node\Khronos\Vulkan\Drivers`.
- **Addresses:** the libraries all wanted the same place in memory and were moved one by one at each start. `tools/rebase.py` gives each its own.
- **First picture:** 60 to 100 seconds in QEMU, because LLVM compiles the shaders under emulation. In Wine on a real processor it's there at once.
- **Tests:** `tests/d3d9cube.c`, and Irrlicht 1.8.5's demos (zlib licence).
- The 32-bit XAudio2 8 and 9 are Wine's own, without our fix for PCs without a sound device.

- **Stuck before the first picture:** the Vulkan loader asks the system's `dxgi.dll` which cards there are. Since PawOS's own answers properly (94d7cc4d7), it starts OpenGL for that, the kit's OpenGL asks
  DXVK's `dxgi.dll`, and that one is still waiting for the loader. The kit's loader no longer asks: `patches/vulkan-loader-no-dxgi.patch`.
- **Stuck at quitting:** when a program ends, Windows first ends all its threads but one and then lets the libraries clean up. If such a cleanup waited for an ended thread's lock or sent it a wakeup,
  the program stayed forever. `sdk/lib/rtl` (`srw.c`, `condvar.c`, `waitaddr.c`) now ends the program in that situation, as Windows does. Test: `tests/exitlock.c` (nine cases, both halves).

## B. The game

| Step | State | What breaks first |
|---|---|---|
| 1. **A real AMD card draws** | half: Mesa's RADV runs in PawOS and talks to the graft's door (`pawdrm/`). Seen with a pretend chip that answers but doesn't draw: Vulkan and DirectX 11 cubes run, pictures black | still the biggest wall. Neither AMD's driver nor RADV has met a real card in PawOS |
| 2. DirectX 11 / 12 | seen: a cube, drawn by the processor. OpenTTD and Battle for Wesnoth run on DirectX 11, SuperTuxKart on Vulkan and on PawOS's own OpenGL | big shaders, many threads, lots of memory |
| 3. Several cores | seen: Steam and SuperTuxKart on four | |
| 4. Processor extras (SSE4, AVX) | read: the kernel switches them on | saving them between threads, not tested with AVX |
| 5. Sound | no WASAPI yet; the Lantern Link thread is writing it | which sound door the game uses isn't checked. XAudio2 comes with the kit (Wine's), and lives without a sound device |
| 6. Controllers | `xinput1_1` to `1_3` and `9_1_0` are there, `xinput1_4` isn't | guess: the USB controller itself has no driver |
| 7. Videos in the game | not checked | Windows' Media Foundation is missing |
| 8. The launcher (REDlauncher) before the game | not tried | guess: another web window |
| 9. Copy protection | GOG sells it without any. Whether the Steam copy starts without Steam isn't confirmed | nothing of it is to be got around. The plan is to start it through Steam |
| 10. Speed and frame timing | the frame-time graph works | only means something on a real card |

## Which version of the game

The Remastered version (5.00, September 2026) is out. "Classic" (1.32) is chosen in Steam under Properties, BETAS, CLASSIC; hotfix 5.00c made it start again
([Digital Citizen](https://www.digitalcitizen.life/witcher-3-remastered-hotfix-5-00c-classic-1-32-launchable-again/)). Our kit (`kit/`) aims at Classic. Room: 50 GB, Remastered 70 GB.

Before that, CD Projekt had announced that the big update needs Windows 11 and DirectX 12 and drops DirectX 11. An older version, "Classic", can reportedly be picked on Steam and GOG
([PC Gamer](https://pcgamer.com/games/the-witcher/the-witcher-3-reveals-new-system-requirements-and-its-now-windows-11-or-nothing)).
For us the DirectX 11 version is the easier first target: it asks least of the graphics driver. The current requirements page names 50 GB, 6 GB of memory and a
Radeon HD 7870 or better ([CD Projekt](https://support.cdprojektred.com/witcher-3/pc/sp-technical/issue/2333/the-witcher-3-wild-hunt-system-requirements)).
It says nothing about AVX.

## A demo that is true

Never show more than what runs. In rising order: the cubes with their frame-time graph (now), an open-source 3D game drawn by the processor, Steam's window, and the game itself
once a real card draws.
