# The PawOS look

Everything that makes PawOS look like PawOS, and the scripts that draw it.

| Folder | What it makes |
|---|---|
| `theme` | The themes in `media/themes`: `python3 make_theme.py moon-glass` (dark, thin bars, round buttons, drawn by `glass.py`) and `python3 make_theme.py midnight-rune` (light). Seven more looks go through `glass.py` too: `sunny-hills`, `deep-blue`, `clockwork-cabin`, `cassette-sunset`, `rainy-window`, `copper-coat`, `fresh-tracks`. `python3 make_theme.py check` measures if every text can be read on what's behind it. [Pictures of all of them](theme/looks.jpg). `python3 make_previews.py` draws the small pictures for the Themes tab (`media/themes/*/preview.jpg`) and for the theme page in Setup (`dll/win32/syssetup/resources/thm*.bmp`); run it after changing a look |
| `boot` | The loading, shutdown and setup text screens in `ntoskrnl/inbv/resources`: `python3 make_boot.py` |
| `shell` | `python3 make_shell.py`: the banner beside the classic Start menu and the user's paw picture. `python3 make_toolbars.py`: the pictures on toolbar buttons |
| `logos` | The PawOS name and badge in dialogs: "Please wait", log on, shut down, log off, About, the live CD window, Setup: `python3 make_logos.py`. The pictures of the installer and the other wizards: `python3 make_wizards.py` |
| `wallpaper` | The wallpapers, always on the CD. `src` has the scripts that drew them (Blender's `bpy`, numpy, Pillow, scipy) |
| `names` | Puts "PawOS" where people read ReactOS: `python3 rename.py`, after every merge from ReactOS |
| `icons` | The system's icons, in the Paper Moon style: cut paper from a night forest. `paper.py` draws the pictures (every size on its own, simpler ones for 24 pixels and less), `icons.txt` says which picture goes on which icon, `python3 make_icons.py` puts them there. It needs Node with Playwright. `moving` holds the pictures that move: Paw Guard's glint and the dog that sits down. **A look can bring its own icons:** `clockwork` holds the Clockwork Workshop pictures (made by `clockwork.py` with Blender, `pip install bpy`), and `python3 make_icons.py --set clockwork ClockworkCabin` packs them into `media/themes/ClockworkCabin/icons.pak`. While that look is on, `user32` (`misc/pawicons.c`) swaps each system icon for its picture from the pack. An icon without one keeps its Paper Moon picture, and icons of other people's programs are never touched. Run the command again after changing any Paper Moon icon |
| `art` | The 3D paw badge that the others use |
| `readme` | The pictures on the GitHub page (`.github/README.md`, which GitHub shows instead of ReactOS's own `README.md`) |
| `fonts` | Nunito (SIL Open Font License, see `Nunito-OFL.txt`): the letters in windows and in the word PawOS. `make_fonts.py` cut the normal and bold files that go on the CD |
| `sounds` | The system sounds in `media/sounds`, made from scratch in code, no recordings: `python3 make_sounds.py`. `PICKS` says which flavor each one uses. `boot/bootdata/hivedef.inf` and `dll/win32/syssetup/wizard.c` say when they play |

**Building a window?** [STYLE.md](STYLE.md) says how it should look, and where the shared drawing code is.

[MULTICORE.md](MULTICORE.md) is about something else: running on several processor cores.
[LAPTOPS.md](LAPTOPS.md) is about touchpads, batteries and what else laptops need.
[PRINTING.md](PRINTING.md) is about printers and scanners.
[ACCESSIBILITY.md](ACCESSIBILITY.md) is about StickyKeys, high contrast, voices and the rest of Accessibility Options.
[DRIVES.md](DRIVES.md) is about something else: several drives that work as one.
[DISC-IMAGES.md](DISC-IMAGES.md) is about ISO files: Mount, Eject, and the pretend disc drive behind them.
[DEFRAG.md](DEFRAG.md) is about the Disk Defragmenter: hard drives, SSDs, and what it never touches.
[BESIDE.md](BESIDE.md) is about installing next to another system on the same drive.
[SCREENS.md](SCREENS.md) is about several screens: Win+P, Display settings, and how one desktop gets onto all of them.
[PICTURES.md](PICTURES.md) is about WebP, AVIF and iPhone (HEIC) pictures, and why two of them need the extras.
[STICKS-AND-PHONES.md](STICKS-AND-PHONES.md) is about big USB sticks, memory cards, and photos from a phone.
[EXTRAS.md](EXTRAS.md) is about files that others own: how Setup asks, and where PawOS gets them.
[pawforum](../../base/applications/pawforum/README.md) is about "Ask the community": the forum in a window of its own.
[BACKUP.md](BACKUP.md) is about Backup and going back to an earlier day.
[UPDATES.md](UPDATES.md) is about updates: how they go in, and how to make one.
[WINDOWS-DRIVERS.md](WINDOWS-DRIVERS.md) is about using drivers made for Windows.
[TASKS.md](TASKS.md) is about Scheduled Tasks: programs that run by themselves.

The drawing scripts need Python 3 with Pillow and numpy. Building PawOS doesn't: the finished pictures are in the repository.
After changing a picture, touch the `.rc` file that names it, or the build keeps the old one.

**A new theme** needs an entry in `LOOKS` in `make_theme.py`, a line in `media/themes/CMakeLists.txt`, and its folder in
both `sdk/cmake/CMakeMacros.cmake` and `boot/bootdata/packages/reactos.dff.in` (numbers from 100 on are ours).
For Setup's list it needs a line in `Themes[]` in `dll/win32/syssetup/wizard.c`, a name and the picture that `make_previews.py` draws.

**A theme's own wallpaper** is named in `s_ThemeWallpapers[]` in `dll/cpl/desk/background.c`. It comes along when somebody
picks the theme, unless they had chosen a picture of their own before. On the live CD the theme changes but the wallpaper
stays, because the picture can't be unpacked there.

**Large and Extra large letters** (Display Properties, Appearance) are 1.25 and 1.5 times as big. `bigger()` in `glass.py`
makes them from the normal size, the Start menu and the room between desktop icons follow.

**Which theme PawOS starts with** is in `boot/bootdata/bootcd/unattend.inf` and `boot/bootdata/livecd/unattend.inf`,
the wallpaper in `boot/bootdata/hivedef.inf`: Moon Glass, with the wallpaper Midnight Rune (the paw in the stars, 1920x1080, filling the screen without stretching). Midnight Rune Hills comes along as a second choice.

The themes are based on Lautus, the grey theme that comes with ReactOS (by Pisarz, GPL 2.0). The pictures are by Rune Paw.
The loading screen has 16 colors in all, shared by every picture on it. From December 20 to 31 the badge wears a hat.

## The boot animation

On a screen with a 32-bit linear framebuffer the kernel plays a full color animation instead of the
16 color loading screen: stars form a paw, the name fades in, and a trail of paw prints follows the
real loading progress. Everything else falls back to the 16 color screen.

- `boot/make_fx.py` draws the pictures and writes `ntoskrnl/inbv/resources/bootfx.bin` and `ntoskrnl/inbv/bootfxdata.h`.
  Touch `ntoskrnl/ntoskrnl.rc` afterwards, the build doesn't notice a changed .bin.
- `ntoskrnl/inbv/bootfx.c` draws the frames (whole numbers only, in tiles, only what changed). `bootanim.c` runs it in its own thread.
- From December 20 to 31 a Santa hat drops onto the paw here too.
- `boot/fxtest.c` plays it on a normal computer and saves the frames, without starting an OS.
- The boot option `/HDBOOT` makes the loader switch to the screen's own resolution (up to 1920x1200, else
  1024x768 on BIOS computers and the biggest that fits on UEFI ones). The text mode Setup doesn't use it.
- A blue screen goes back to that video mode by itself on BIOS computers (`hal/halx86/generic/x86bios.c`).

**Before it**, the loader (`boot/freeldr`) shows a small paw on black that fills up while it loads, at the screen's own size on UEFI
computers, and a thin line on BIOS ones. Then it fades to black, and the animation builds its big paw around the same spot.

- No text, except "Press a key for more choices" as long as a key helps. Any key shows the list, F8 the startup options, Enter starts at once.
- Errors and questions always show their text. For everything else: the boot option `/SOS` lists each file, and `Quiet=No` in the
  `[Display]` section of `freeldr.ini` brings back the menu and the text from the start.
- `boot/make_start.py` makes the paw's outline and the small font, `boot/freeldr/freeldr/arch/uefi/uefipaint.c` draws them. The
  question "What should this PC start?" (`uefistart.c`) uses the same.
- If the screen's own mode can't be used, the loader goes back to a low one, and the question to the firmware's plain text.

**Its sound** is `boot/bootsound.wav`, made in code except for one bark (Freesound 630648, public domain, CC0).
`python3 boot/make_bootsound.py` packs it into `ntoskrnl/inbv/resources/bootsnd.bin`, and `ntoskrnl/inbv/bootsnd.c` plays it
before there are any drivers. It knows Intel HD Audio, which most PCs have, and Intel's AC'97. On other sound chips, and on USB sound,
the loading screen is silent. The start-up never waits for it. The boot option `/NOBOOTSOUND` turns it off.

## The Start menu

`base/shell/explorer/pawstart.cpp` is the two column menu: programs on the left (the ones kept there, then the ones
used most), places on the right, and typing searches the programs, the Control Panel, a few tools without a shortcut and, through PawKit, the files. Everyday words for them ("wifi", "uninstall") are in `base/shell/explorer/pawwords.h`; PawOS's own files stay out of the results. Right click a program to keep it or take it off.
The frosted glass is a blurred copy of the screen behind the menu. The colors come from the theme. The classic menu is
still there: right click the taskbar, Properties, Start Menu.

## The names

People see **PawOS by Rune Paw**; ReactOS keeps its credit ("Built on ReactOS", its copyright lines, the licence).

- `names/rename.py` changes the English texts. It can run again at any time: `--check` only lists what it would change.
  It leaves credits, registry keys, folders and web addresses alone, because programs look for those.
- The version people see is `PAWOS_VERSION_STR` in `sdk/include/reactos/buildno.h.cmake`. ReactOS's own version stays for programs.
- Still called ReactOS: the `reactos` folder, and every language other than English.

## Windows that PawOS draws itself

They all follow [STYLE.md](STYLE.md). New English texts stand in a `lang/paw.rc` of their own in each module; languages
without a translation show those.

| Window | Where | Good to know |
|---|---|---|
| Welcome screen, lock screen | `dll/win32/msgina/welcome.cpp` | On while `LogonType` in the `Winlogon` key isn't 0. "Other User" leads to the classic Log On box. Hidden people: `SpecialAccounts\UserList`, as in Windows XP. The picture is the wallpaper of `HKEY_USERS\.DEFAULT` |
| Themes tab | `dll/cpl/desk/themes.c` | Shows every folder in `Resources\Themes`; a `preview.jpg` beside the theme is its picture |
| Theme page in Setup | `ThemePageDlgProc` in `dll/win32/syssetup/wizard.c` | The picked look holds for everybody who gets an account later |
| Side bar and drive bars in folders | `dll/win32/shell32/PawSide.cpp`, `LVM_PAWTILES` in `comctl32` | Folder Options, "Show common tasks in folders" turns the side bar off |
| Control Panel | `dll/win32/shell32/folders/CControlPanelFolder.cpp` | Settings for experts are hidden by the `don't load` key in `boot/bootdata/hivesft.inf` and still start by name |
| Task Manager graphs | `base/applications/taskmgr/pawgraph.c` | |
| Device Manager header and details | `dll/win32/devmgr/devmgmt/DevicePanes.cpp` | |
