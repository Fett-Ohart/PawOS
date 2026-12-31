# The programs PawOS offers

"Applications Manager" (`base/applications/rapps`) shows the programs on this list. The list is
inside of the program, so it is there at once and without internet. "Update" fetches
`programs.cab` from the `master` branch of this repository, so a new list reaches everybody
without a new PawOS.

ReactOS has a list of its own with about 400 programs, chosen for an older kind of Windows.
Whoever wants it: Settings, own source, `https://rapps.reactos.org/rappmgr2.cab`.

## Rules

1. **Tried first.** A program gets on the list after it was installed from its real installer in
   PawOS, started, and used for its main job. Write into the table below what was tried.
2. **From the makers.** The download comes straight from the maker's server, by an address with
   the version in it, so the fingerprint (SHA1) stays right. No mirrors of our own.
3. **Nothing sneaky.** No adverts, no bundled extras, no programs that report on their users
   without asking.
4. **Plain words.** One sentence that says what somebody can do with it.

## What was tried

All of it on 31 December 2026, in a virtual PC (QEMU), never on a real one yet.

| Program | Tried | It needs from PawOS |
|---|---|---|
| LibreOffice 26.8.4 | installed, wrote a letter, spell check, saved it, opened it again from its file | the newer Open and Save windows (pull request 48), `mfplat.dll` and `mfreadwrite.dll` (pull request 36) |
| GIMP 3.2.8 | installed, new picture, painted with the mouse, exported a PNG, opened that PNG in the picture viewer | `loadFrom` in manifests (144be3e85), `NotifyRouteChange2` (e7f93c830), "runas" without a password (59cb4ffb0) |
| Thunderbird | installed, opened, looked around; no mail account was set up | |
| VLC | installed, played a file | |
| SumatraPDF | installed, opened a PDF | |

Not on the list yet:

- **foobar2000**: installs and opens, but no song was played with it so far.
- **Krita 5.3.5**: opens, paints and saves, but only with Mesa's `opengl32.dll` lying beside it as
  `opengl32sw.dll`. Without that it crashes at the start, because PawOS has no OpenGL 3 of its own
  yet. In QEMU 8.2 it also needs `-cpu Nehalem`.

## Adding or updating one

1. Write or change `<name>.txt` (UTF-8) and put a picture at `icons/<name>.ico`. The download
   belongs into `[Section.amd64]`: a 64-bit PawOS doesn't show programs without it.
2. `python3 make-list.py --fill` downloads all of them, writes size and fingerprint, and packs
   `programs.cab`.
3. Commit the `.txt`, the icon and `programs.cab`.

`python3 make-list.py --check` tells whether a download disappeared or changed.
