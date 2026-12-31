# The Games folder and tidy saves

Two things, both quiet:

1. **Games**, a real folder in the user's profile. Every installed game gets a folder with its own icon and three ways in it: *Play*, *Game files* and *Saves*. Solitaire and friends are there too.
2. **Saves out of My Documents.** Old and stubborn games write to `My Documents\My Games`, `My Documents\The Witcher 3` and so on. PawOS gives those folders the same name in `Saved Games` instead.

## The rule for both: stay out of the way

- Nothing here moves, changes or deletes a file of a game, a mod or a save. The Games folder holds shortcuts only.
- Mods belong to the mod manager. PawOS doesn't look for them, watch them or copy them.
- A folder that is already in My Documents stays there and works as it always did.
- The second place counts for every program alike. A mod manager or a guide that says `My Documents\My Games\Skyrim` ends up at the same files as the game. The folder just isn't in the list when you open My Documents.
- A game's folder that the user deletes or renames is left alone from then on. Files the user puts into one stay, even when the game is uninstalled.

## Where things are

| Part | File | If it is missing |
| --- | --- | --- |
| The kernel asks before it opens a file by name | `ntoskrnl/io/iomgr/pawpath.c`, called by `IopParseDevice` | Files open where the program says |
| The driver knows the rules and swaps the start of the path | `drivers/filters/pawpaths` | The same |
| Sends the rules, makes the Games folder | `pawshelf.exe`, this folder. Starts with the session (Run key in `boot/bootdata/hivedef.inf`) | No new shelves, no rules until the next start |
| The table of folders | `tidy.txt`, on the PC `system32\pawtidy.txt` | No rules |

| Setting | Place |
| --- | --- |
| On or off: Folder Options, View, "Keep new game saves in Saved Games, not in My Documents" | `HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced`, `PawTidySaves`. Counts from the next log on. Folders that already are in Saved Games are still found when it is off |
| The user's own lines for the table | `HKCU\Software\Rune Paw\PawOS\Tidy`: name = folder in My Documents, text = the game (or `*`). An empty text switches off a line of ours |
| What pawshelf made | `HKCU\Software\Rune Paw\PawOS\Games` |

## What the driver allows

A rule reaches from one folder in the user's own profile to another one in it, with the same last name. The driver looks up the profile folder itself, so nobody can make rules for somebody else or for system folders. The file system checks the rights at the new place as always.

## How a game is told from another program

Steam's, GOG's and Epic's own lists of installed games, and for everything else in "Add or Remove Programs" a look into the folder for files that hardly anything but games brings along (`IsGameFile` in `shelf.h`). Saves are found by name: the whole title, the part after the colon, or the name of the game's folder. No match means no *Saves* link rather than a wrong one.

`shelf.h` has no Windows in it and a test that runs anywhere:

    g++ -O2 -Wall -Wextra tests/shelf_test.cpp -o /tmp/shelf_test && /tmp/shelf_test tidy.txt

The table was written by hand. Lists such as Ludusavi's are made from PCGamingWiki, whose texts may not be used commercially, so nothing was copied from there.

## What it does not do yet

- If My Documents or Saved Games was moved out of the profile folder, there are no rules.
- Short names such as `MYDOCU~1\MYGAMES~1` aren't recognised.
- pawshelf loads the rules at log on. A game that starts by itself at the same moment could be quicker.
- The names of the links are English only.
