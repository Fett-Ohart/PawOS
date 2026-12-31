# The Games folder, tidy saves and what installers placed

Three things, all quiet:

1. **Games**, a real folder in the user's profile. Every installed game gets a folder with its own icon and three ways in it: *Play*, *Game files* and *Saves*. Solitaire and friends are there too.
2. **Saves out of My Documents.** Old and stubborn games write to `My Documents\My Games`, `My Documents\The Witcher 3` and so on. PawOS gives those folders the same name in `Saved Games` instead.
3. **What each installer placed.** While an installer runs, PawOS notes the files and folders it makes. The Applications Manager shows the list ("What it put on this PC") and, after an uninstall, offers whatever of it is still there.

## The rule for all of it: stay out of the way

- Nothing here moves, changes or deletes a file of a game, a mod or a save. The Games folder holds shortcuts only.
- Mods belong to the mod manager. PawOS doesn't look for them, watch them or copy them.
- A folder that is already in My Documents stays there and works as it always did.
- The second place counts for every program alike. A mod manager or a guide that says `My Documents\My Games\Skyrim` ends up at the same files as the game. The folder just isn't in the list when you open My Documents.
- A game's folder that the user deletes or renames is left alone from then on. Files the user puts into one stay, even when the game is uninstalled.
- An uninstalled game's *Play* and *Game files* go once its programs are gone, also if its uninstaller left empty folders. *Saves* stays while there are saves.

## Where things are

| Part | File | If it is missing |
| --- | --- | --- |
| The kernel asks before it opens a file by name | `ntoskrnl/io/iomgr/pawpath.c`, called by `IopParseDevice` | Files open where the program says |
| The driver knows the rules and swaps the start of the path | `drivers/filters/pawpaths` | The same |
| Sends the rules, makes the Games folder | `pawshelf.exe`, this folder. Starts with the session (Run key in `boot/bootdata/hivedef.inf`) | No new shelves, no rules until the next start |
| Tells the driver which files were made | `IopNoteNewFile`, the same place in the kernel | No lists |
| Notes what installers make | `drivers/filters/pawpaths/placed.c` | No lists |
| Gives the notes to the right program | `placed.cpp` and `ShareOut` in `shelf.h` | No lists |
| Shows the list, offers what stayed | `base/applications/rapps`, `leftovers.cpp` | The Applications Manager looks for names only, as before |
| The table of folders | `pawtidy.txt`, on the PC in `system32` | No rules |

| Setting | Place |
| --- | --- |
| On or off: Folder Options, View, "Keep new game saves in Saved Games, not in My Documents" | `HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced`, `PawTidySaves`. Counts from the next log on. Folders that already are in Saved Games are still found when it is off |
| The user's own lines for the table | `HKCU\Software\Rune Paw\PawOS\Tidy`: name = folder in My Documents, text = the game (or `*`). An empty text switches off a line of ours |
| What installers placed | `HKCU\Software\Rune Paw\PawOS\Placed\<key in Uninstall>`, `Files` |
| What pawshelf made | `HKCU\Software\Rune Paw\PawOS\Games` |

## What the driver allows

A rule reaches from one folder in the user's own profile to another one in it, with the same last name. The driver looks up the profile folder itself, so nobody can make rules for somebody else or for system folders. The file system checks the rights at the new place as always.

## What counts as an installer

A program that was started from somewhere else than Windows, Program Files, a Steam library or `AppData\Local` (Temp counts as somewhere else), or `msiexec`, with all it starts, apart from the programs it has just installed. Installed programs, games and mod managers are never followed. Notes of a program that adds nothing to "Add or Remove Programs" are dropped as soon as it is closed. Nothing leaves the PC.

A folder the installer made is one line, whatever is in it. If one installer brings several programs along, each gets what clearly belongs to it and what was made by a part of the installer that worked for it alone. The rest is in no list. After an uninstall, things in Windows, Common Files, Documents, Saved Games and Downloads are never offered, other programs' things neither, and only program files and shortcuts are ticked.

## How a game is told from another program

Steam's, GOG's and Epic's own lists of installed games, and for everything else in "Add or Remove Programs" a look into the folder for files that hardly anything but games brings along (`IsGameFile` in `shelf.h`). Free games such as OpenTTD bring none of them, so `IsKnownGame` has a short list of their names. Saves are found by name: the whole title, the part after the colon, or the name of the game's folder, with or without a version such as `1.18` behind it. No match means no *Saves* link rather than a wrong one.

`shelf.h` has no Windows in it and a test that runs anywhere:

    g++ -O2 -Wall -Wextra tests/shelf_test.cpp -o /tmp/shelf_test && /tmp/shelf_test pawtidy.txt

The table was written by hand. Lists such as Ludusavi's are made from PCGamingWiki, whose texts may not be used commercially, so nothing was copied from there.

## Tried with

Installed with their own installers in a virtual PC (2026-12-31): Battle for Wesnoth 1.18.8, OpenMW 0.48.0, OpenTTD 14.1, DOSBox 0.74-3, Mod Organizer 2.5.2, Steam's installer. DOSBox and Mod Organizer don't list themselves under installed programs, so they get no shelf and no list.

## What it does not do yet

- Files an installer overwrites are not in its list, only new ones. Changes to the registry are not noted.
- The notes are kept in memory while the installer runs. If it restarts the PC before it is closed, they are lost.
- An installer started by a portable program counts as a part of that program until both are closed.
- If My Documents or Saved Games was moved out of the profile folder, there are no rules.
- Short names such as `MYDOCU~1\MYGAMES~1` aren't recognised.
- pawshelf loads the rules at log on. A game that starts by itself at the same moment could be quicker.
- The names of the links are English only.
