# Optional extras

Some files aren't fully free to share: their formats have patents, or the maker of a chip only gives out finished files.
Like Linux Mint and Ubuntu, PawOS asks once in Setup, and gets them when the answer is yes.

- **Setup:** one box on a page of its own, after the look. It's off until somebody ticks it. Setup only writes the answer
  down. It never waits for the internet.
- **After the first start:** `pawextra.exe /quiet` gets what is missing, 20 seconds after signing in. Without internet it
  tries again, and at the next sign-in too. It ends at once when nothing is wanted or missing.
- **Later:** Control Panel, Optional Extras. The same switch, what is there, and where each file is from, with the licences.
  Switching it off takes the video files away again.
- **From another program:** `pawextra.exe /add video` or `/add pictures` when somebody clicked on "get it" there.

The answer is `Wanted` (0 or 1) in `HKLM\SOFTWARE\Rune Paw\PawOS\Extras`. The files go to `%ProgramFiles%\PawOS Extras`,
where only administrators can write. Programs look there each time they need one and do without it if it's missing.
PawOS from a disc or stick can't keep them, so there the window says so.

## What there is

| File | For | From | Licence |
|---|---|---|---|
| `openh264.dll` | phone videos (H.264) in Player | Cisco's own server | Cisco's binary licence, Cisco pays the patent fee |
| `dav1d.dll` | web videos (AV1) in Player | the MSYS2 project | BSD-2-Clause |

`base/applications/pawextra/extras.lst` is the list, made by `media/pawos/extras/make_list.py`. A new file is a line in that
script, a line of text in the window and in Setup, and its licence in `pawextra.rc`.

`wifi.lst` is for the files of Wi-Fi chips. It's empty until those drivers are part of PawOS. The code for them is there:
only what this PC's chip asks for is taken, into `system32\drivers\firmware`.

## Rules

- **None of these files go into this repository, onto a disc or into a release.** Cisco's licence is only paid for files that
  come from Cisco to the user's PC, and nobody gives away a paid one for iPhone pictures (HEVC).
- Every download and every file inside it has a known fingerprint (SHA-256). Anything else is thrown away.
- Nothing about the PC is sent, not even its version.
- No nagging: one question in Setup, and one line in a program that misses something.

## Without internet

A folder `PawOS Extras` on any stick, disc or drive is used first. It may hold the files themselves or the packages from the
addresses in the list. "From a folder..." in the window takes any other folder. The fingerprints count there as well.
