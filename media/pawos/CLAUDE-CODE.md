# Claude Code on PawOS

Claude Code is Anthropic's helper for the command window. It isn't part of PawOS and never comes with it: whoever wants it gets it from Claude's website and signs in on their own. Nothing in PawOS starts it, unless somebody turns on *Let Claude keep testing* (below).

## Getting it, the short way

Start menu, Programs, *Let Claude keep testing*: *Get Claude Code*, then *Sign in*. The switch stays off if you only want
Claude Code itself.

*Sign in* opens a window with two ways: a browser on this PC, or any other PC. For the other PC it saves the address on a
USB stick, and has a field for the code that the page shows at the end. The code isn't saved anywhere.

Copying and pasting in the command window works like in Windows 10: mark with the mouse, Ctrl+C or right-click copies,
right-click pastes. Ctrl+V pastes at the command prompt; inside Claude Code use right-click or Ctrl+Shift+V.

## Getting it by hand

1. Git for Windows, from git-scm.com. Claude Code works through the command window that comes with it.
2. The line for "Windows CMD" from Claude's website, typed into PawOS's command window (`cmd`).
3. `%USERPROFILE%\.local\bin\claude`, then sign in. Like on Windows, plain `claude` only works once that folder is in the PATH (the installer says so).

It needs about 700 MB, more than a normal PawOS stick has free: install PawOS to a drive first, or make a stick with room.

## From a stick, without installing PawOS

`make-usb-stick.sh --try-only --room 2500 BUILD-FOLDER OUT.img` makes one for sticks of 8 GB and more. `--add FOLDER` can put
Git on it beforehand, as `Claude/git`. The "try only" kind has no driver for the drives inside the PC, so whatever runs
there can't write to them.

What's different: files on the stick stay, settings and drivers are forgotten at every restart. So the switch has to be
turned on again after each start, and after a crash somebody has to start the stick again. The sign-in is a file on the
stick: whoever has the stick has it, too. Sign out (`claude auth logout`) or erase the stick when you're done.

## Testing a PC on its own

*Let Claude keep testing* (base/applications/pawkeep, more in its README) keeps Claude Code running with Remote Control,
also after a restart or a blue screen, and saves notes about crashes. Off by default. These commands were added for it and
are useful without it, too:

| Command | For |
| --- | --- |
| `pnputil` | devices with their problems; drivers in and out; devices off, on, removed |
| `driverquery` | which drivers there are and which run |
| `wevtutil` | reading, saving and clearing the event logs |
| `systeminfo` | about this PC, as text |
| `pawdesk` | pictures of the screen, windows, mouse and keyboard from a script |

They take the options that people know from Windows, as far as they have them; `/?` shows which.

## What it needed from PawOS

It's a good test for modern command-line programs, so this list also helps with others. All of it is general, nothing is made for this one program.

| What | Where |
| --- | --- |
| `curl`, `findstr` with patterns, `certutil -hashfile` for the install line | base/applications |
| `echo !NAME! \| ...` expands the name before the pipe starts | base/shell/cmd/cmd.c, `ExecuteAsync` |
| `VirtualAlloc2` keeps to the wished alignment and address range | dll/win32/kernelbase |
| Colors, cursor moves, the second screen, questions to the window, keys as text | win32ss/user/winsrv/consrv/frontends/vt.c |
| Writing UTF-8 reports the number of bytes, not of letters | consrv/condrv/text.c, `ConDrvWriteConsole` |
| Symbols the window's font doesn't have come from Lucida Console | consrv/frontends/gui/text.c, `GuiTextOut` |
| Deleting files the new way is answered on FAT so that programs go back to the old way | drivers/filesystems/fastfat/fileinfo.c, vfatfs/finfo.c |
| Waiting for the network the way libuv, Node and Bun do it (AFD poll) | drivers/network/afd/afd/select.c |

The window has 16 colors. Finer ones become the nearest of them, so pictures made of colored text look coarser than on Windows 11.

## Trying it in a virtual machine

Start `claude` and go as far as the sign-in page: that covers all of the above. Signing in is up to the person whose account it is.
