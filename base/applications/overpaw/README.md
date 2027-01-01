# Overpaw

The graphics card control center of PawOS: watch the card, tune it, test it, and give each game its own settings.
What AMD's Adrenalin does on Windows, without ads, an account or anything that counts what you do. It never goes online.

It is one program for every card. It asks the driver that is loaded what the card can do and shows only that, so an
AMD card gets its full set of controls, an NVIDIA card gets what its open driver offers, and a PC with both gets a
switcher. The older Linux version (Rust) lives in Rune Paw's own tools; this one is written anew for PawOS in C.

## What works today, without a graphics driver

| Page | Works now |
|---|---|
| Home | Processor, memory and screen of this PC, most played game |
| Games | A list of games, start them, time played, own settings for each, a tuning set that comes and goes with the game |
| Live | Graphs with the exact value under the mouse, a log that is on the disk every second |
| Tuning, Stress test | Everything, on a **pretend card** (Home, "Try a pretend card", or `overpaw /pretend`) |
| Graphics | Choices are saved, but **nothing acts on them yet** |
| Display | Resolution and refresh rate, with a 15 second way back |
| Capture | Screenshots (Ctrl+Shift+S), the strip with the numbers (Ctrl+Shift+O), and buttons that start Pawparazzi for recording and drawing |
| Settings | Staying next to the clock, keys, what is in this PC |

It opens with **Graphics** in Control Panel (`dll/cpl/graphics`), from the search in the Start menu, or as `overpaw`.

Never tried on a real graphics card.
Tried in PawOS itself in QEMU, with pretend cards: tuning, the test, screen sizes, screenshots and the number strip.
The live disc is read-only, so there Overpaw says that it can't keep anything. To test saving on it, attach a writable
disk and set `TEMP` to a folder on it before starting Overpaw: that is where it looks when the user's folders fail.

## What each feature still needs

"Card files" is the small device in `pawcard.h`: the graft passes the Linux driver's own text files on.
"3D" is a 3D driver for PawOS (Mesa's RADV for AMD, NVK for NVIDIA) and a hook where it shows each finished frame.

| In Adrenalin | In Overpaw | Needs |
|---|---|---|
| Temperatures, clocks, fan speed, power, memory | Live, Home | Card files |
| Tuning: clocks, undervolt, power limit, fan curve | Tuning | Card files; the helper (below) is there |
| Fan curve on RX 7000 and newer | not yet | The driver's `gpu_od/fan_ctrl` files; another format |
| Stress test | Stress test (rehearsal) | 3D: work that has a known right answer |
| HYPR-RX and its Eco version | "One press" on Home (power limit only so far) | Card files, later 3D |
| Radeon Super Resolution | Auto-FSR, off until you say so | 3D: scale the finished frame (FSR 1 is open, MIT) |
| Image Sharpening | Sharpen | 3D, the same place |
| Frame Rate Target Control, Chill | Frame limit, Calm when you stand still | 3D: wait before the next frame |
| Anti-Lag | Low lag | 3D |
| Integer scaling, GPU scaling | Whole-pixel scaling, Scaling | The display part of the driver |
| FreeSync, 10-bit color, 120 and 240 Hz | Display | The display part of the driver, and passing its modes on to PawOS |
| Metrics overlay | Strip over windows and the desktop | 3D for full-screen games and frames per second |
| Record, instant replay, stream | not yet | The card's video encoder (Mesa's VA-API or Vulkan Video) |
| Fluid Motion Frames | not yet | 3D, and an open way to make in-between frames |
| Noise suppression, AI chat, image tools | not planned | They aren't about the graphics card |
| Ads, news, account | never | |

The choices on the page Graphics are in `HKCU\Software\PawOS\Graphics`, a game's own ones below it in
`Games\NAME.exe`. Whatever draws the frames later reads them there, and so can PawOS's own Display settings.

## The maker's own driver

A card on an open driver is found through its device `\\.\PawCardN` (drivers/graft/door), which says which card it is, but passes
on no temperature, load or speed yet. Overpaw leaves out what a driver doesn't tell and says so once. What people call the card comes
from `names.h`, made by `res/make_names.py` out of the public list https://pci-ids.ucw.cz; run that again for newer cards.

A card can also run on the driver from AMD's or NVIDIA's website. Overpaw finds out by itself (`driver.c`): it looks at
every graphics card on the PCI bus, whose driver it has, and whether that driver runs. It looks again every 10 seconds,
so nothing has to be restarted. The open drivers start after the desktop, by the service `PawGrafts`; while that one is
at work (at most 75 seconds), Overpaw looks every 2 seconds and says "still waking up" instead of warning. An open
driver's door counts more than a maker's driver that didn't start. Then it asks the libraries that the driver itself installed (`maker.c`), and shows what
they tell: the graphs, and everything else in a list below them on the page Live.

| Maker | Library | What it tells |
|---|---|---|
| NVIDIA | `nvml.dll` | Temperature and its limits, clocks, load (also of the video parts), power and its limits, memory, fans, PCI Express, Resizable BAR, what holds the card back, BIOS, energy used |
| NVIDIA | `nvapi64.dll` | The fan's revolutions, where the first one doesn't know them; the 3D settings (below) |
| AMD | `atiadlxx.dll` | All sensors of AMD's performance log (about 50), kind, size, speed and use of the memory |

- None of the makers' files are in PawOS. The declarations are written from the public descriptions.
- The library comes from System32 or from the driver's own folder, nowhere else, and only while that driver runs a card.
- Each maker has a thread of its own. If its library crashes or hangs, Overpaw says so and goes on.
- Changing clocks, power limit and fan goes through the helper (below).
- **NVIDIA's 3D settings** (`rules.c`) are on the page Graphics while NVIDIA's driver runs the card: G-SYNC, VSync, frame
  limit, low lag, power, texture quality, anisotropic filtering, FXAA, ambient occlusion, triple buffering, shader cache.
  They go into the driver's own list (NVAPI's DRS, the base profile), so they work in every game without a 3D driver of
  ours, and NVIDIA's own app shows the same values. "All back to normal" takes them out again. Numbers and sizes were
  checked against NVIDIA's public header with a stand-in; no real driver has taken one yet.
- **AMD's settings** (`radeon.c`), same page, while AMD's driver runs the card: FreeSync, Anti-Lag, Chill, frame limit,
  VSync, Enhanced Sync, Super Resolution, Fluid Motion Frames, Boost, sharpening, anisotropic filtering, anti-aliasing,
  tessellation, Virtual Super Resolution, whole pixels. They go through ADLX (`amdadlx64.dll`); only what the card and
  its driver can do is shown. Checked with a stand-in that is built from AMD's public headers; no real driver yet.
- Not there yet: settings for a single game in NVIDIA's or AMD's driver, colors of a screen.
- Tried in QEMU only, with stand-ins for the libraries that give made-up numbers. **No real driver of either maker has
  answered yet**: PawOS can't run their drivers so far.

## The maker's app

Adrenalin, the NVIDIA app or GeForce Experience come along with the driver. PawOS leaves them installed but keeps them
from starting, and says so: one note when it happens, and a box at the top of Overpaw with the reason and a switch.
The words are in `maker.h`, in one place. What the app collects is taken from the maker's own page and nothing else.

- `overpaw /check` runs at every logon before the programs start (`base/shell/explorer/startup.cpp`), and ends.
- It changes two ordinary settings and writes the old ones to `HKLM\SOFTWARE\PawOS\Graphics\MakerApps`: programs at logon
  get the "off" mark of Windows' Task Manager (`StartupApproved`, which PawOS's desktop now honors for every program),
  and the app's own services are set to Disabled (`NvContainerLocalSystem`, `FvSvc`, `AUEPLauncher`).
- What the driver needs stays: `NVDisplay.ContainerLocalSystem`, AMD External Events Utility, AMD Crash Defender.
- Switched on, everything is put back, and Overpaw steps aside: it reads and changes nothing, has no keys and no strip,
  doesn't stay next to the clock, and the Graphics button opens the maker's app. In a PC with cards of both makers it
  only leaves that maker's card alone.
- The choice survives an update of the driver. The switch needs an administrator.
- Not handled: programs started by the task scheduler, because PawOS doesn't run Windows' newer tasks yet. When it does,
  AMD's `StartCN` belongs in here.

## What the open NVIDIA driver lets a program do

Read in nouveau's source (Linux master, 2026-12-31), not tried on a card:

| Card | Readable | Changeable |
|---|---|---|
| Up to the GTX 10 series | Temperature; on many cards also fan speed, power and voltage | Fan (on some), temperature limits, and on some old ones the speed step, by hand, in a debug file |
| GTX 16, RTX 20 and newer | **Nothing**, when the card runs its own GSP firmware, which is the default: that keeps the sensors to itself, and nouveau starts none of its sensor code | Nothing |

Patches that would read temperature, power, clocks and load on the newer cards were posted in July 2026
([message](https://lkml.iu.edu/2607.2/08790.html)); the sensor code in master doesn't use them yet. Overpaw doesn't
steer an NVIDIA fan yet: nouveau counts it in percent where AMD counts to 255.

## The safety net

1. New settings go back by themselves unless somebody presses Keep. A black screen is fine.
2. "Try and test it" puts the old ones back at the first wrong answer, or when it gets too hot.
3. Before the first change a mark goes to the disk, and every clean end takes it away. If it is there at a start, the
   PC died with own settings on: the card then runs as it came, and Overpaw says so. The exception are settings that only
   make the card do less (`settings_gentle`): somebody chose them because of crashes, so a crash doesn't take them away.
4. Voltage only goes down, by 150 mV at most. The driver doesn't check this itself on some cards.
5. An own fan curve gives at least 60 % at 90 degrees and always 100 % within 10 degrees of the limit.
6. If going back fails, it is tried every second, and nothing new is taken until it worked.
7. If the driver drops the speeds, which it does when it restarts the card, everything goes back.

**"Set on boot" is off until somebody turns it on** (page Tuning, beside Keep, or under a profile).

## Profiles

Up to 8 per card: kept settings under a name (page Tuning, "Save profile"). The same name again replaces the old one.

- **Switch:** one press, on Home or on Tuning. Nothing counts down then, because only settings that were kept can become
  a profile. If one doesn't work at once, the card goes back; a crash is handled as above.
- **At every start:** a switch under each profile, off by default, one profile at a time. Using another one for a while
  doesn't change which one starts, and neither does keeping other settings, unless "Set on boot" is ticked there. After a crash the card goes back to it only if it is gentle (see 3).
- **For a game:** page Games, "Tuning while it runs".

In code: `engine_use`, `engine_start_with`, `SAVED.start`; the names are in `games.c`, per user, in `overpaw.ini`. The
settings for every start are for the whole PC (the helper keeps them in the registry), so they come before anybody signs in.

## The helper

Real cards are changed by a service, `overpawhelper.exe` (`helper.c`), never by the window. It has two processes: a
watcher, and a worker that runs the engine. If the worker crashes, hangs for 20 seconds or is killed, the watcher starts
a new one, whose first act is to put the card back. If the window goes away, what was only being tried goes back. The
service runs only while Overpaw is open or own settings are on, and starts with the PC only for "Set on boot".
`hands.c` makes NVIDIA's NVML and AMD's ADL look like the open driver's files, so there is one engine for all of them.

Tried in QEMU with a stand-in for `nvml.dll`: crash, hang, kill, stop, power cut. Also on an installed
PawOS: Overpaw killed while a setting was only being tried, and the old one was back within its 30 seconds. **Never with a real card or driver**,
and the AMD half of `hands.c` not at all. A normal shutdown needs the change in csrss and services.exe that came with it
(services now hear about it); without that the helper takes every shutdown for a crash.

## Against crashes: power limit, idle power saving, PCI Express speed, memory speed

On the page Tuning. The first three are ordinary settings: tried, kept, set on boot if wanted. The PC's memory speed is
only shown (from the BIOS's own list, SMBIOS), because only the BIOS can change it.

| What | File on `\\.\PawCard0` | Says |
|---|---|---|
| Idle power saving (GFXOFF) | `paw_idle_sleep` | `1` on, `0` off; takes the same |
| PCI Express speed | `paw_pcie_gen` | `NOW MOST HELD`, such as `4 4 0`; takes `3`, or `0` to let go |

The open AMD driver has both (`drivers/graft/kernel/amd/settings.c`); they were never tried on a real card, and a chip
that can't do one keeps it grey. With "Set on boot" the helper also writes the gentle ones, and a lower power limit, to
`StartValues` in the driver's service key (same names, text values). The driver applies them before anything uses the card.

## Parts

| File | What |
|---|---|
| `card.c` | Reads the driver's files |
| `engine.c` | Changes the card, with the safety net. No Windows calls, so it is tested anywhere |
| `pretend.c` | Three pretend cards: a Radeon with everything, a GeForce with a few sensors, a GeForce with none |
| `helper.c`, `hands.c`, `link.c` | The service that changes real cards; the makers' libraries for it; the window's talk with it |
| `cards.c` | The cards in this PC, their history, the test |
| `driver.c`, `maker.c`, `rules.c`, `radeon.c` | Which driver runs a card; asking AMD's or NVIDIA's own driver; NVIDIA's 3D settings; AMD's settings |
| `makerapp.c` | Keeps the maker's app from starting until somebody wants it |
| `games.c`, `system.c` | Settings and games; screen modes, screenshots, processor, log |
| `draw.c`, `ui.c` | Shapes, text and controls, drawn by the processor |
| `skin.c` | Every color, taken from the look that PawOS wears (`media/pawos/STYLE.md`). Use `Skin`, never a color of your own |
| `pages.c`, `main.c` | The pages; the window |
| `res/make_res.py` | Makes the pictures (from `media/pawos/icons`) and the fonts (Nunito, OFL) |

    cc -Wall -I. tests/test.c card.c engine.c pretend.c -lm -o /tmp/t && /tmp/t     # the safety net
    ninja overpaw                                                                    # in a PawOS build

FSR, FreeSync, Radeon, GeForce and Adrenalin are names of AMD and NVIDIA. Nothing here is taken from their programs.
