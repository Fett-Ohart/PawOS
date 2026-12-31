# PawOS Kit

Small comforts, in three programs. All of it is our own code. Only the window for updates goes online, and only when the user asks it to.

| Keys | What it does |
|---|---|
| Win+F | Search box: files on every built-in drive, programs, settings and sums. Enter opens, Ctrl+Enter shows the folder. |
| Space in a folder or on the desktop | Peek: photos, text, folders, facts about anything else. Arrows go to the next file, Space or Esc closes. |
| Win+V | Clipboard history. Off until the user turns it on. |
| Win+Shift+S | Screenshot: drag a box, click a window, or Enter for everything. Copies it and saves a PNG in My Pictures\Screenshots. |
| Win+Z | Window layouts: pick a place for the window you are using, or save how the windows lie now as a layout of your own (up to four). |
| Win+Shift+Z | Packs: saves which programs and folders are open and where, and opens them all again. A pack can sit on the desktop, and the search box finds it by name. |
| Shift while dragging a window | Drops it into the layout used last. |
| F2 with several files selected | Renames them all: a pattern with numbers, replacing words, big and small letters. Shows every new name first and can undo. |
| The speaker beside the clock | A slider for the whole PC and one for each program that plays something. The light part of each slider dances with how loud it is right now. A click on the picture mutes it, the wheel and the arrow keys work too. |
| Right-click, "Color tag" | Colored dots on files and folders, seven colors, each with a name of your own if you like. Type a color's name into the search box to see everything that has it. |
| A folder's View menu, "Columns" | Folders side by side: the way here on the left, what's inside the selected folder or a preview of the file on the right. Click any column to go there; Left and Right step out and in. |
| Put in a stick, a memory card or a disc | Asks "What do you want PawOS to do?", as XP did. Hold Shift while it goes in to skip that. |
| "Updates" in the search box | Says if there is a newer PawOS and what is new in it. Can look once a week if the user ticks the box. It never downloads or installs anything by itself. |
| Right-click pictures, "Make smaller copies" | Copies with fewer dots in a folder beside them, without the notes a camera hides in photos. |

Dragging a window to an edge or corner, and Win+arrows, work without the kit: that part is in win32k (`IntGetNextSnapEdge`, `GetSnapActivationPoint`). The kit only draws the pink outline that shows where the window will land, so `EdgePlace` in `zones.cpp` has to know the same places.

- `pawkit.exe` starts with the user's session (Run key in `boot/bootdata/hivedef.inf`) and owns the keys.
- `pawpeek.exe` shows the peek window. It is a program of its own, so a broken file can't take the desktop down. The Space key itself is in `dll/win32/shell32/PawPeek.cpp`, which also starts the renaming and the smaller copies; the switch is in Folder Options, View.
- `insert.cpp` notices what goes in and starts `autoplay.exe` for it. How that behaves is in `media/pawos/STICKS-AND-PHONES.md`.
- `pawupdate.exe` is the only part that talks to the internet. It reads `media/pawos/update/latest.txt` from GitHub over HTTPS; the README there says how to announce a version. What it reads is checked in `update.h` (test: `tests/update_test.cpp`), and "Get it" only opens pages of our own project.
- `canvas.cpp` also draws the folder tabs. Those belong to the folder windows: `pawtabs.cpp` is the strip and the end of `shellbrowser.cpp` the rest, in `dll/win32/browseui`. shell32 asks for a tab through `sdk/include/reactos/pawtabcmd.h`.
- Other programs ask for files or open the box through `sdk/include/reactos/pawkit.h`.

## Packs

`pack.cpp` keeps them in `HKCU\Software\Rune Paw\PawOS\Kit\Packs`. It remembers each program with what it was started with, and all tabs of a folder window (it asks the window, see `pawtabcmd.h`). What is open already is only put back into its place. A program that shows two windows is started once. A command line can hold private things, so the list shows it before it is saved, and it never leaves the PC. `pawkit.exe /pack NAME` opens one.

## Columns

They belong to shell32 (`PawColumns.cpp`), not to the kit. The open folder stays CDefView's normal list, so renaming, sorting and everything else works as before; the lists beside it are simple ones, and a click in them makes the window go to that folder. The mode is saved as Windows' old "filmstrip" number, which nothing else here uses. Network folders and archives aren't listed until they are opened, and a list beside stops after 5000 items or one and a half seconds. Drag a border to change the width (`HKCU\Software\Rune Paw\PawOS\Columns`).

## Color tags

They belong to shell32 (`PawTags.cpp`), the kit only finds them. `HKCU\Software\Rune Paw\PawOS\Tags` has one value for each file, named after its path (`sdk/include/reactos/pawtags.h`), because FAT has no room for a tag in the file itself. They go along when a file is renamed, moved or copied in a folder window, come back with it from the Recycle Bin, and go when it is deleted for good. A program that moves a file without telling the shell leaves the tag behind.

## How the search works

`drives.cpp` reads every file name once at start and then listens for changes. Names stay in memory and are never written to disk. USB sticks, network drives and recycle bins are left out. `names.h` holds the list and the ranking, `sums.h` the sums; both build on any computer:

    g++ -O2 -Wall -Wextra tests/names_test.cpp -o /tmp/names_test && /tmp/names_test

The renaming rules (`rename.h`) and the shrinking (`shrink.h`) have tests of the same kind beside it.

## Clipboard and privacy

At most 25 things, in memory only, gone at log off. Copies that carry the "don't record this" marks of password managers are skipped. A password copied from a program that doesn't set such a mark is kept like any other text.
