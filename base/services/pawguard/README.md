# Paw Guard's file guard

Looks at every program before it starts. If the program is on the wanted list, it doesn't start, and the file goes into
a locker where it can't do anything. ("Paw Guard" is a working name.)

## Where things are

| Part | File | If it is missing |
| --- | --- | --- |
| The gate: the kernel asks before it loads a program, a DLL or a driver | `ntoskrnl/mm/pawgate.c` | Programs start as always |
| The door: holds the start until there is an answer | `drivers/filters/pawguard` | Programs start as always |
| The checker: reads the file, compares, locks up | `base/services/pawguard` | The door lets everything through |
| The guard dog: watches what programs do, and asks | `base/services/pawguard/dog.c` | Checking goes on |
| The window and the corner card | `dll/cpl/pawguard` | Checking goes on, only silently |
| What they say to each other | `sdk/include/reactos/drivers/pawguard` | |

| Data | Place |
| --- | --- |
| Wanted list, one program a line: SHA-256, level (0 test, 1 low, 2 medium, 3 severe), name | `%SystemRoot%\PawGuard\wanted.txt` |
| Locker | `%SystemRoot%\PawGuard\Locker` |
| On or off, and files you took back | `HKLM\SYSTEM\CurrentControlSet\Services\PawGuard\Parameters` |
| What the window shows under "Lately", for each user | `HKCU\Software\PawOS\Paw Guard` |

PawOS comes without a wanted list so far. Out of the box the checker only knows EICAR, the harmless file that everybody
tests virus scanners with. The two scanner engines, with their millions of signatures, are the next step.

## When it speaks up

A card in the corner needs a good reason:

- The scanner stopped a program.
- Another computer knocks on a program that waits for connections, **and** the program
  - pretends to be a picture or a document (`photo.jpg.exe`),
  - has the name of a part of PawOS but is outside the Windows folder,
  - runs from a folder for temporary files or the recycle bin, or
  - is hidden, or in a hidden folder.

Everything else is one quiet line in the window. The visitor stays outside either way until somebody says yes. The card
never takes the keyboard, waits while something fills the whole screen, and ignoring it is the safe answer.

## Choices

- If the checker doesn't answer within 20 seconds, the program starts and is counted as unchecked. A PC that can't start
  anything would be worse.
- A file that can't be read also starts and is counted as unchecked. Only a file that somebody locked against reading
  is refused, because that is a way to hide from the checker.
- Programs are opened for running, not for reading, and Btrfs then refuses reads from outside the kernel. So the driver
  reads for the checker, through the same open file.
- Files under the Windows folder are stopped but never moved, so a mistake can't break the PC.
- "Give it back" also trusts exactly that file from then on. Changed files are checked again.
- Only the system and administrators can talk to the door and the checker.

## What it does not do yet

- It only sees programs, DLLs and drivers when they load. It doesn't look at documents, scripts or downloads, except
  with "Check my PC now".
- "Check my PC now" looks at the drives of this PC, not inside archives and not at programs that already run.
- A program is checked when it is read from the drive. PawOS keeps programs in memory for a while after they close, and
  starting one from there is not a new check. So a program that ran while the guard was off, or before the wanted list
  knew it, can start again until the PC restarts. "Check my PC now" finds it.
- A program that runs as administrator can turn it off, and today everyone is an administrator.
- The wanted list isn't signed or encrypted yet.
- On the live disc there is no place for the locker, so bad programs are stopped but stay where they are.
- The window is in English only.

## The guard dog

It notices what a scanner can't: programs that act like trouble. It **never stops anything by itself**. It asks with a
small card, and the user decides. The driver tells it about every program that starts; no program waits for that.

It always watches for these (the "Guard dog" switch in the window turns it off):

| It barks when | "Stop it" does |
| --- | --- |
| a program that pretends to be a document runs (`photo.jpg.exe`) | ends it and puts it into the locker |
| a program with the name of a part of PawOS runs from another folder | the same |
| a program for documents opens a command tool (`cmd`, PowerShell, script hosts and a few more) | closes the tool |
| something odd set itself to start with PawOS: disguised, hidden, or in a folder for temporary files | takes it out, a copy stays under `...\Parameters\TakenOut` |

"It's fine" is remembered under `...\Parameters\Fine`. Without an answer it doesn't ask again until the next start.

**Learning habits** is off until the user turns it on. Then the dog notes which programs outside PawOS run, on how many
days, and which of them open command tools. After 14 days it asks when a program that ran on at least 3 days opens such a
tool for the first time. New programs and updates alone are never a reason to bark.

Promises to the user, which every change has to keep:

- The notes stay on this PC. `pawguard.exe` has no network code, and must not get any.
- No contents of files or windows, no keys pressed, no websites, no times of the day.
- The user sees all notes in the window and can erase one or all, from the disk too. They are plain text, in
  `%SystemRoot%\PawGuard\Dog\notes.txt`, for administrators and the system only.

What it doesn't do yet: it asks after the program has started, not before. It doesn't notice programs that change many
files at once, shortcuts in the Startup folder, services, planned tasks, or batch files with a double name. Someone with
administrator rights can turn it off, and that is everyone today.
