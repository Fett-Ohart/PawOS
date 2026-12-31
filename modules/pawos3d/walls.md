# The walls between PawOS and The Witcher 3

State: December 31, 2026. "Seen" means tried in PawOS. "Read" means looked up in program files, source or official pages. "Guess" means exactly that.

## A. Steam

| Step | State | What breaks first |
|---|---|---|
| 1. `SteamSetup.exe` runs (32-bit) | being tried | see below |
| 2. `Steam.exe` starts and updates itself (about 66 64-bit and 29 32-bit files) | not tried | read: secure connections and big downloads over our network code (guess: this is the first real stop) |
| 3. The client's main window | not tried | read: its libraries ask for 24 functions PawOS doesn't have; a missing name stops a program before it starts. The full list is below |
| 4. The built-in web browser (Chromium, `steamwebhelper.exe`), which draws nearly everything | not tried | read: its sandbox wants process rules, app containers and event tracing. Then drawing: it can use software drawing (guess) |
| 5. Signing in, buying, downloading 50 GB or more | **the owner's own step, on their own account** | needs a drive that holds up under long writing. FAT32 can't hold files over 4 GB, so NTFS or Btrfs |
| 6. Steam's service (`SteamService.exe`, 32-bit) | not tried | guess: installing a service from a 32-bit program |

Steam's own program has been 64-bit since December 2025, so 32-bit programs matter for its installer, service and helpers, not for its window.

Missing for the client's 64-bit files, checked against the test disc of `claude/pawos-clean` (77b59c6b):

- advapi32: `EventRegister`, `EventUnregister`, `EventWriteTransfer`, `EventSetInformation`, `AddMandatoryAce`
- kernel32: the first three of those too, `CreateRemoteThreadEx`, `DiscardVirtualMemory`, `Get`/`SetProcessMitigationPolicy`, `SetProcessInformation`,
  `PowerCreateRequest`, `PowerSetRequest`, `PowerClearRequest`, `WerRegisterRuntimeExceptionModule`, `RegOpenKeyExA/W`, `RegQueryValueExA/W`, `RegCloseKey`
- userenv: `CreateAppContainerProfile`, `DeriveAppContainerSidFromAppContainerName`
- whole DLLs: `mf`, `mfplat`, `mfreadwrite` (only for the video helper `winh264.dll`), `msvcr120` (only for `gldriverquery64.exe`)

## B. The game

| Step | State | What breaks first |
|---|---|---|
| 1. **A real AMD card draws** | not there | the biggest wall. AMD's driver has never met a card in PawOS, and RADV isn't connected to it (radv-needs.md) |
| 2. DirectX 11 / 12 | seen: a cube, drawn by the processor | big shaders, many threads, lots of memory. Next test: larger open 3D programs |
| 3. Several cores | another thread's work | a game on one core is no demo |
| 4. Processor extras (SSE4, AVX) | read: the kernel switches them on | saving them between threads, not tested with AVX |
| 5. Sound | no WASAPI yet; the Lantern Link thread is writing it | which sound door the game uses isn't checked. XAudio2 files (`xaudio2_7`, `XAudio2_8`) aren't there |
| 6. Controllers | `xinput1_1` to `1_3` and `9_1_0` are there, `xinput1_4` isn't | guess: the USB controller itself has no driver |
| 7. Videos in the game | not checked | Windows' Media Foundation is missing |
| 8. The launcher (REDlauncher) before the game | not tried | guess: another web window |
| 9. Copy protection | GOG sells it without any. Whether the Steam copy starts without Steam isn't confirmed | nothing of it is to be got around. The plan is to start it through Steam |
| 10. Speed and frame timing | the frame-time graph works | only means something on a real card |

## Which version of the game

CD Projekt has announced that the next big update needs Windows 11 and DirectX 12 and drops DirectX 11. An older version, "Classic", can reportedly be picked on Steam and GOG
([PC Gamer](https://pcgamer.com/games/the-witcher/the-witcher-3-reveals-new-system-requirements-and-its-now-windows-11-or-nothing)).
For us the DirectX 11 version is the easier first target: it asks least of the graphics driver. The current requirements page names 50 GB, 6 GB of memory and a
Radeon HD 7870 or better ([CD Projekt](https://support.cdprojektred.com/witcher-3/pc/sp-technical/issue/2333/the-witcher-3-wild-hunt-system-requirements)).
It says nothing about AVX.

## A demo that is true

Never show more than what runs. In rising order: the cubes with their frame-time graph (now), an open-source 3D game drawn by the processor, Steam's window, and the game itself
once a real card draws.
