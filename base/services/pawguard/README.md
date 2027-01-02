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
| The drivers: knows which may load, asks about new ones | `base/services/pawguard/drivers.c` | Drivers are checked like programs |
| The two scanner engines, each its own program | `base/services/pawguard/engines` | Only the wanted list is checked |
| What was clean before, also after a restart | `base/services/pawguard/known.c` | Every first start takes longer |
| Looks at files while nobody waits | `base/services/pawguard/later.c` | Files that take long are never finished |
| Fresh lists, once a day | `base/services/pawguard/fresh.c`, `engines/clam/pawfresh.c` | The lists get old |
| The window and the corner card | `dll/cpl/pawguard` | Checking goes on, only silently |
| What they say to each other | `sdk/include/reactos/drivers/pawguard` | |

| Data | Place |
| --- | --- |
| Wanted list, one program a line: SHA-256, level (0 test, 1 low, 2 medium, 3 severe, 4 misused driver), name | `%SystemRoot%\PawGuard\wanted.txt` |
| The same for drivers, comes with PawOS, made by `lists/makedrivers.py` | `%SystemRoot%\PawGuard\known-drivers.txt` |
| Engines | `%SystemRoot%\PawGuard\Engines\ClamAV\pawclam.exe`, `...\YARA-X\pawyara.exe` |
| Their signatures and rules | the folder `Rules` beside each engine. ClamAV also needs its `certs` folder there |
| Files that were clean, by fingerprint, and the last bad ones | `%SystemRoot%\PawGuard\Known\files.dat` |
| Locker | `%SystemRoot%\PawGuard\Locker` |
| Known drivers, one a line: SHA-256, state (0 part of PawOS, 1 allowed, 2 waiting, 3 kept out, 4 bad), `+` if it came with the one before, time, path | `%SystemRoot%\PawGuard\Drivers\drivers.txt` |
| On or off, and files you took back | `HKLM\SYSTEM\CurrentControlSet\Services\PawGuard\Parameters` |
| What the window shows under "Lately", for each user | `HKCU\Software\PawOS\Paw Guard` |
| How many folders are shared with the home network, for the firewall's text in the window | `HKLM\SYSTEM\CurrentControlSet\Services\pawshare\Parameters\Shares`, written by the Sharing tab |

PawOS comes without a wanted list for programs so far. Out of the box the checker only knows EICAR, the harmless file that everybody
tests virus scanners with. The two engines are built separately and only
get onto the disc if CMake is told where they are: `-DPAWGUARD_ENGINES=<folder>`. Whoever hands out such a disc
must hand out the source of the engines and their libraries beside it. Their signatures are never on the disc.

## The two engines

ClamAV knows millions of bad files one by one. YARA-X looks for tell-tale patterns. The checker asks both about every
program it hasn't seen before; one "bad" is enough, and the worse of two levels counts.

They read files that somebody may have built to break them, so they live behind a fence (`engines.c`):

- They never open the file. The checker copies up to 64 MB of it into memory they can only read.
- They run without administrator rights and privileges, can't start other programs, and get at most 3 GB of memory.
- On a drive with file permissions they can't change PawOS. FAT32 has none, so there a captured engine could still write
  files. The guard needs its file filter for that.
- An engine that crashes is ended and started again, with longer breaks if it keeps
  happening. Meanwhile the other engine and the wanted list go on.
- What they say to each other is described in `engines/engine.h`.

ClamAV's own memory of clean files is off, because it also keeps files whose time ran out.

### Files that take long

ClamAV needs about a third of a second for each megabyte, and Qt, Steam and installers are big. So nobody waits for the end:

- A program waits 8 seconds at most, and for all its DLLs together 12. A file so big that reading it alone takes 10 seconds
  starts then. YARA-X is quick, its answer is always waited for.
- After that the program runs, and ClamAV goes on with the file at the lowest priority, up to ten minutes. If it turns out
  to be bad, the program is ended, and so is every program that has loaded a bad DLL, and the file is locked up
  (`PgLateBad`). So a bad program can run for a while if it is big. Before, its check was cut off after 8 seconds and it ran
  for good.
- Renaming itself meanwhile doesn't help it: its program is ended by the name it was started with, and the file is looked
  for in the same folder. If it moved further away, it is turned away at its next start from the drive.
- ClamAV has two lanes. While a big file is in one of them, other programs take the other. If both are taken by files that
  take long, a program is only looked at by YARA-X and starts, and ClamAV looks at it later.
- A second click on the same program doesn't start a second check.
- An older `pawclam.exe` has one lane and its own limit of 8 seconds. That works too, only slower. An older `pawguard.exe`
  works with the new `pawclam.exe`.

Lantern Audio, 120 MB in 40 files, until its window is there, in an emulated PC with two processors:

| | Before | Now |
| --- | --- | --- |
| Very first start | 106 s | 39 s |
| First start after a restart | 106 s | 22 s |
| Started again | 10 s | 10 s |

### Files that were clean before

`known.c` keeps the fingerprints of 8,192 clean files across restarts, in a folder that only the system and administrators
can open. Only the fingerprint counts: size and time would be quicker to compare, but any program can set a file's time back.

- With the same virus lists, a known file starts at once.
- With new lists it also starts at once, and is looked at again quietly afterwards. That happens with every new list during
  the first 14 days on this PC, because a list often learns about a new virus only days later, and then once a week. After
  60 days without a check it counts as new.
- New lists also make the checker look again at every program that is running.
- Files that start before the lists are loaded are looked at once they are there.
- The last 32 bad ones are kept too, so a bad file that takes long can't slip through again.

ClamAV's full list (3.6 million signatures, December 2026) takes 110 MB on the drive, about 1.1 GB of memory and, on a
normal Linux machine, 10 to 15 seconds to load. Until it is loaded, programs are only checked by YARA-X and the wanted
list. `clamav-mingw.patch` also makes the checking itself faster: ClamAV read every logical signature again as text for
every file, and jumped all over the memory to compare patterns. On the same Linux machine, with ClamAV's daily list:

| | Before | After |
| --- | --- | --- |
| 15 KB program | 190 ms | 19 ms |
| `calc.exe`, 0.7 MB | 590 ms | 110 ms |
| `shell32.dll`, 18 MB | 8.0 s | 2.3 s |

2,124 files, half of them made to match signatures, got the same answer from both.

"Use less memory" in the window (off unless someone turns it on, on by itself with less than 6 GB of memory) starts ClamAV without the pattern signatures of its daily
list. In an emulated PC that took it from 1,097 to 424 MB and from 3.63 to 3.35 million signatures. The ones left out are
the newer patterns, which also catch slightly changed copies, so it is a real loss.

On PawOS this was only tried in an emulated PC, which is many times slower than a real one: about 2 minutes to load the
full list, 0.2 seconds for a small program, 8 seconds for the 4 MB `explorer.exe`. A real PC hasn't been timed.

A YARA rule can say how bad its find is: `meta: paw_level = 0` to `3`. Without it, it is 2. ClamAV has no levels, so
`pawclam.c` guesses from the signature's name.

## Fresh lists

Once a day, at a random minute, the checker starts two other programs and waits for them. It has no internet code of its
own. A new PC starts 2 to 5 minutes after it is on, one that was off for longer than a day after 5 to 30 minutes. Without
internet it tries again about every hour, and every 8 to 15 minutes as long as a PC has no list at all. There is no card
and no question. Until the first list is there, the window says "Almost ready" instead of "All systems nominal".

- `pawfresh.exe`, beside `pawclam.exe`, is ClamAV's own updater library. It asks `database.clamav.net` for ClamAV's lists,
  usually only for what changed, and checks them against ClamAV's certificate before the old ones go. It has no
  administrator rights. ClamAV's servers see the internet address and a random number the program made up for itself,
  nothing about files or programs. When they say "not so often", it waits.
- `pawupdate.exe /lists` fetches our own YARA rules and wanted list, once there are any, and checks who made them. It puts
  the folder with the newest ones into `HKLM\SOFTWARE\Rune Paw\PawOS\Lists`, value `Folder`. The checker copies them
  from there. It is only asked when the value `Ready` in that key is 1, because older updaters don't know `/lists`.

  The same call fetches the driver review's list, see "The checked list". It lies in `...\PawOS\Drivers`, value `Folder`.

An engine starts again when its rules are new. Until it has loaded them, the other one goes on alone. The time of the last
good look is in the same key, value `Refreshed`. `FreshLists` = 0 under `Services\PawGuard\Parameters` turns all of it off, and
`sc control PawGuard 128` does it right away. `ListsResult` says how it went (see `pawfresh.c`).

PawOS's name lookup can't ask for text entries yet, so `pawfresh.exe` finds out over the web what is newest. That works, and
is a little more for ClamAV's servers to do.

They are built outside the normal build, because they need other tools:

    engines/clam/build.sh /tmp/clam
    cargo build --release --target x86_64-pc-windows-gnu      (in engines/yara)

ClamAV is GPL 2 only and YARA-X has parts under Apache 2.0, which don't mix in one program. Keep them apart.
`engines/clam/build.sh` leaves out ClamAV's unrar, because its licence isn't free, so it can't look inside RAR archives.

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

## Sticks and drives that are plugged in

The part that shows the cards (`dll/cpl/pawguard/stick.c`) notices a new USB drive, stick or memory card within two
seconds, also one that was there before signing in, and has the files on it checked quietly. Nothing is shown unless
something bad was found; then the usual card says so.

It is a quick look: the folders on top first, at most 3000 files or 5 minutes, and no file over 64 MB. After the first
200 files it works half the time at most. What it doesn't get to is still checked when it is started. On a new PC it looks
a second time once the virus list is there. While it looks, "Safely remove" can say that the drive is in use.
DWORD `Sticks` = 0 under `Services\PawGuard\Parameters` turns it off.

## Ransomware

Ransomware turns somebody's documents into noise and wants money for the key. The watch notices a program that does this, holds
it, and asks. It works without virus lists and without the guard dog, so also against something nobody has seen before.

- **The door** is in the kernel (`ntoskrnl/io/iomgr/pawwatch.c`). Writes, renames, deletions, cuts, writable mappings and opens
  that empty a file pass by it, before the file is locked.
- **The judge** (`drivers/filters/pawguard/judge.c`, plain C, so it can be tried on any machine) looks at up to 4 KB and says
  "a good document", "noise" or "neither". Noise has no order at all, and doesn't begin like a picture, an archive, a song or
  another known kind of file. Of 17,628 ordinary documents 3 looked like noise, of 14,674 texts none.
- **The memory** (`drivers/filters/pawguard/watch.c`) knows for half an hour where a good document was and where noise was
  written, as fingerprints of the paths. Noise in the place of a good document, under the same name or one with an ending
  added, is a strike against the program. So are documents that vanish beside noise, but these count less.
- **5 documents in a minute or 10 in an hour** hold the program. 20 in a minute for the weaker kind. Only what it does to
  documents waits, everything else goes on. Without an answer for 10 minutes its changes fail, and go on failing.
- **"I asked for it"** lets that program do it for an hour. **"Stop it"** ends it and puts it into the locker. A part of PawOS
  is only ended: a script that uses one could be behind it.

Programs are told apart by their path, so one that starts a new process for each file is seen as well. If the checker or
the scanner is off, nobody is held, and what was held goes on. `Scramble` = 0 under the service's `Parameters` turns only
this watch off.

**It costs the first files.** About 5 documents are lost before it is sure, about 20 if the program also makes up new names. Only
a backup on a drive that isn't plugged in brings them back.

**It asks about honest programs that do the same thing**: locking many files one by one with a tool whose files have no mark
at the beginning, and deleting the originals. That is what ransomware does, and only the user knows the difference.
Ordinary archives with a password have such a mark and go through.

**A picture or sound file that looks like noise** is told apart by how its type begins (`Marks` in `judge.c`). A type that is
missing there can cause a false alarm when a program converts many files at once: add its beginning to the list.

Gaps: a ransomware that uses ordinary archives with a password (zip, 7z, rar), because people do that too, or puts the beginning
of a well-known type in front of its noise; noise behind more
than 4 KB of untouched beginning; a program that writes to the raw drive; changes to a mapped file by a
program that ends without letting go of it; files opened by their number; renames on network drives; one program that
writes all the noise and another that deletes the documents more than 10 seconds later, because that is also what tidying up
looks like. A user without administrator rights sees no
card, so for them the program stays held. Someone with administrator rights can turn it off, like everything here.

## When something ends him

Nasty programs like to end the guard first. So:

* `services.exe` notices when a service's process ends without a goodbye, marks the service as stopped and follows its
  `FailureActions` (registry, under the service). Ours are in `pawguard_reg.inf`: start again after 1 second, then 5,
  then 15 each time; ten quiet minutes and it counts anew. Services without `FailureActions` just count as stopped.
  Only "start again" is done so far; "restart the PC" and "run a command" are written down in the event log as not done.
* If he isn't back after 25 seconds, the card watcher (`GuardWatch` in `guard.cpl`) says so, with "Start him again",
  which also undoes a "disabled". The same if he was stopped in the ordinary way (`net stop`), because nasty programs do
  that too. If he was disabled before anybody signed in, nobody is asked: that was somebody's choice.
* If he goes down three times within ten minutes, a card says that too and offers to check the PC.

Gaps: while he's down (usually a second or two) programs start unchecked. Only administrators have the card watcher, and
whoever ends the watcher too gets no card. An update from a version without this needs the registry value as well.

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

## Makers we know

Scanners are wrong now and then, and nobody wants to lose Steam to that. So when an engine doesn't like a program, the checker
looks at its signature before it does anything:

- **A rule that only looks for patterns, and a genuine signature of a maker we know:** the program runs, and a card asks. "It's
  fine" counts for this rule and this maker, so also for the next update. "Lock it up" beats the signature from then on.
- **The file itself is on a list** (ours or an engine's): it is locked up, signed or not. Makers' keys have been stolen before.
  The checker notices the difference by asking the engine again with one more byte at the end.
- **No signature, a broken one, or a name we don't know:** as before.

A signature is genuine if it speaks of exactly this file, leads to an authority in `signer/roots.h` (not to the system's list,
where anybody with administrator rights can add one), and the certificate was valid when the file was signed. That time
needs a time stamp that is just as genuine. Without one, the certificate has to be valid today.
Programs from 2012 to 2017 mostly carry Symantec's old time stamp, which is too weak to be believed by our rules. The one
certificate that made them counts by its own fingerprint (`IsOldStamper`). Still older ones aren't recognized.

`signature.c` only works out the fingerprints. Reading the signature is left to `signer/pawsign.exe`, which runs without rights like
the engines. The worst that a trick against it can achieve is a question instead of a locked up file.
The names are in `signer/sign.h`, each one read off a real file. Programs signed by Microsoft aren't recognized, because their
authority isn't built in. Installers of the kind .msi aren't either, they have their signature in another place.

`signer/tests/run.sh` tries all this on Linux, with forged signatures, and with real programs if you name some.

## Drivers

A driver has full power over the PC, the guard included. So a new one waits until somebody says yes, signed or not.

- **When a driver loads**, only its fingerprint is compared. `MmLoadSystemImage` asks through `MiAskDriverGate`. If a driver
  needs another one, the kernel holds its load lock meanwhile, so nobody may wait for a person there. An unknown driver
  is turned away with `STATUS_DRIVER_BLOCKED` (1275), looked at by the engines, and then a card asks.
- **When a driver is installed**, the installer should ask first: `PawGuardAskAboutDriver` in
  `sdk/include/reactos/drivers/pawguard/askdriver.h`. One question for a whole package. setupapi's
  `SetupCopyOEMInf` asks, after the package is in the driver store. A no, or no answer within 5 minutes, takes the package
  out again and the installer gets `ERROR_DRIVER_BLOCKED`. If somebody allows it later, the next try goes through.
  newdev puts a driver from a disc or folder into the store first, so "Found new hardware" asks the same way.
- **"Allow it"** starts a driver without a device right away. One for a device starts with the next restart, and the card says so.
- **Every answer** can be changed under "New drivers" in the window. That counts from the next restart.
- **Some drivers start before the guard**, such as those for drives, and are never asked. At its own start the guard looks
  through what is running. A card names an unknown one and says that it is running already. "Keep it out" makes it start
  on demand only, so that it is turned away from the next restart on (the old value is kept as `PawGuardStart` in the
  service's key). A device's driver, a file system or one that the loader starts stays in: the PC may need it to start.
- **New virus lists** make the engines look again at all drivers that didn't come with PawOS. A find turns the driver away from
  then on, even if it was allowed.

PawOS's own drivers are known without a list on the disc: at the first start, everything in the system folder, in the list of
services and in memory is taken as it is. The same happens when PawOS itself has changed, seen by the kernel's date and the
date of the last update. What somebody has kept out stays out. Until that is done (a minute or two in an emulated PC), nobody
is turned away.

If the scanner or "Ask me about new drivers" is turned off, drivers come in without a question and count as allowed later.
That way, turning it on again can't take away the driver that makes the picture. `DriverCheck` = 0 under the service's
`Parameters` does the same.

**For testers:** a driver of PawOS that you copied into a PC by hand is unknown there, and is turned away until you allow it.
Copy the kernel too, or set `DriverCheck` to 0.

Gaps: drivers that start before the checker (disk, file system, screen) aren't compared, only what is installed later. The name on
the card is what the file says about itself; signatures aren't looked at yet. And an administrator's program can change the list.

### Drivers that attackers like

A signature says who made a driver, not that it has no holes. `lists/known-drivers.txt` holds the fingerprints from the public
LOLDrivers list (Apache License 2.0), sorted into two kinds:

- **Made to do harm** (3): locked up like any other bad file.
- **A real product's driver that attackers bring along, because it lets them take over a PC** (4): MSI Afterburner's, CPU-Z's
  and HWiNFO's are on the list. Locking these up would be a silly false alarm, so the card only warns. LOLDrivers also calls
  some real products malicious (Internet Download Manager, WinDivert, GMER). `makedrivers.py` puts them here.

To renew it, get https://www.loldrivers.io/api/drivers.json and run `python3 -I lists/makedrivers.py drivers.json >
lists/known-drivers.txt`. A line in wanted.txt beats the same one in here, so the daily lists can correct it.

### The checked list

A small maker can't always pay for a signature that we know. The free driver review scans such a driver, tries it out in a
sealed virtual PC and scans it again 48 hours later. What came through stands in
`%SystemRoot%\PawGuard\checked-drivers.txt` (`checked.c`):

    # PAWOS DRIVERS <number> <year>-<month>-<day>
    <SHA-256> c <name>        checked: comes in without a card, when it is installed and when it loads
    <SHA-256> p <name>        taken back: a card asks again, also if it came in by this list earlier

- "Checked" only means that nothing bad was found. The engines still look at each driver, and wanted.txt and known-drivers.txt beat a `c`.
- **A stolen key can do little.** A machine signs the list every night, so its key is easier to get at than the one for updates.
  A thief could spare a bad driver its card, no more: the list doesn't install anything, can't lock up a file, has no say about
  PawOS's own drivers, and the engines and a person's answer beat it. After a theft, the update with the new key also has to
  delete the value `Number`, or a list with a very high number keeps the new ones out.
- A taken-back driver of a device keeps running until somebody says "Keep it out", because the PC may need it to start.
- A list older than 30 days lets nobody in any more (`p` still counts). Without a list, everything is as if there were none.
- `pawupdate.exe /lists` fetches it, checks who signed it and refuses an older number. `PAWOS_DRIVER_KEYS` and
  `PAWOS_DRIVER_HOME` in its `keys.h` are empty until the review is public, and until then it asks nobody.
- In `Drivers\drivers.txt` such a driver has the state 5. For a guard from before this list that is an unknown one, so it asks.

### Sending one in

"New drivers" has a page for it, and the card about a new driver a quiet link (`dll/cpl/pawguard/send.c`). Both stay hidden until the build
has an address: `cmake -DPAWOS_REVIEW_HOME=https://...`, empty by default.

- **A person picks a download, an .inf, or a link.** For a driver that is installed already, the page finds its .inf by itself. A .sys without its
  .inf isn't taken, because nobody could try it out.
- **Nothing goes out before "Send it".** The page first shows each file by name: what the .inf names, no more. Names that lead out of the
  .inf's folder are left out. Several files go as one .zip, always packed the same way, so that the same driver has the same fingerprint everywhere.
- **The server is asked for the fingerprint first.** A driver that it knows isn't sent again. 200 MB is the limit, above that only a link works.
- **The mail address is optional.** It goes along with this one driver and isn't kept on the PC. The page promises that it is deleted 30 days after the
  last answer; the server's `books.py` does that.
- **The server can't talk to people.** It answers with single words (`state: looked`), and PawOS has the sentences. Any other word counts as "I couldn't
  reach the driver check".
- Sending in is no answer to the card: the driver stays out until somebody says yes, or until it stands on the checked list.

## What it does not do yet

- It only sees programs, DLLs and drivers when they load. It doesn't look at documents, scripts or downloads, except
  with "Check my PC now" and on sticks.
- "Check my PC now" looks at the drives of this PC, not inside archives. Files that take ClamAV longer than 8 seconds are
  finished in the background, so a find can show up as a card after the check says it is done.
- A program is checked when it is read from the drive. PawOS keeps programs in memory for a while after they close, and
  starting one from there is not a new check. So a program that ran while the guard was off, or before a list knew it, can
  start again until the PC restarts. If it is running when a new virus list comes, it is found. "Check my PC now" finds it too.
- A program that runs as administrator can turn it off, and today everyone is an administrator.
- The wanted list isn't signed or encrypted yet.
- On the live disc there is no place for the locker, so bad programs are stopped but stay where they are.
- The window is in English only.

## The guard dog

It notices what a scanner can't: programs that act like trouble. It **never stops anything by itself**. It asks with a
small card, and the user decides. The driver tells it about every program that starts; no program waits for that.

**It is off until somebody says yes** (Fett's rule): with the tick box in Setup, which starts empty, or with the switch
in the window. Until then it sees nothing at all. Setup's tick box turns on the watching and the learning, and
writes `...\Parameters\Dog` and `Learn`. If Setup runs by itself, the dog stays off. The page is `GuardPageDlgProc` in
`dll/win32/syssetup/wizard.c`; what it says has to stay true, so change it together with the dog.

When it is on, it watches for these:

| It barks when | "Stop it" does |
| --- | --- |
| a program that pretends to be a document runs (`photo.jpg.exe`) | ends it and puts it into the locker |
| a program with the name of a part of PawOS runs from another folder | the same |
| a program for documents opens a command tool (`cmd`, PowerShell, script hosts and a few more) | closes the tool |
| something odd set itself to start with PawOS: disguised, hidden, or in a folder for temporary files | takes it out, a copy stays under `...\Parameters\TakenOut` |

"It's fine" is remembered under `...\Parameters\Fine`. Without an answer it doesn't ask again until the next start.
It is remembered by the file's path alone, so another program that takes its place isn't asked about either. The scanner
still looks at it: that one goes by what is in the file.

**Learning habits** is off until the user turns it on. Then the dog notes which programs outside PawOS run, on how many
days, and which of them open command tools. After 14 days it asks when a program that ran on at least 3 days opens such a
tool for the first time. New programs and updates alone are never a reason to bark.

Promises to the user, which every change has to keep:

- The notes stay on this PC. `pawguard.exe` has no network code, and must not get any.
- No contents of files or windows, no keys pressed, no websites, no times of the day.
- The user sees all notes in the window, can take out one, and can **scrub** everything: the notes (memory and disk), every
  "It's fine", and the dog's lines under "Lately" of that user. `...\Parameters\TakenOut` stays, it is there to put things back.
  When the dog or its learning is switched off, a small tip asks about the scrub. Ignoring it keeps everything.
- Switched off means off: the driver stops listening to starts and throws away what it still had.
- A scrub can't reach into backups and paw prints (Btrfs snapshots) made before, and the window says so. The file is filled
  with zeros before it is deleted, but Btrfs, SSDs and the registry may keep old blocks until they are needed for something else.
  Seen in QEMU on Btrfs: no file or window shows the notes any more, but a search through the raw drive still found a line.
- The notes are plain text, in
  `%SystemRoot%\PawGuard\Dog\notes.txt`, for administrators and the system only. "Open his file" in the window shows that
  very file, not a copy made for show: the dog brings it up to date first, and reads the same lines back in at the
  next start. It also says if the dog and the learning are on, and lists what the user called fine.

What it doesn't do yet: it asks after the program has started, not before. It doesn't notice
shortcuts in the Startup folder, services, planned tasks, or batch files with a double name. Someone with
administrator rights can turn it off, and that is everyone today.

## "Check this file with the cloud"

In the right-click menu of every file. It opens the window (`dll/cpl/pawguard/cloud.c`), which first says who would be
asked and what they get to see. Only the button "Ask them" sends anything. The answers are shown in the window.

| Who | What it knows | How it is asked |
| --- | --- | --- |
| Our own scanner | what is on this PC | `PawGuardCheckFile`, before anyone else |
| [CIRCL hashlookup](https://www.circl.lu/services/hashlookup/), Luxembourg | known files, mostly ordinary ones. Free for all uses if it is named (CC-BY) | HTTPS, SHA-1 |
| [Team Cymru's Malware Hash Registry](https://hash.cymru.com), USA | dangerous files. **Free for non-commercial use only: ask them before PawOS earns money** | port 43, SHA-256, not encrypted |
| VirusTotal | what dozens of scanners say | not at all. There is a link, and only a click on it opens the browser |

Promises to the user, which every change has to keep:

- Only the file's fingerprint is sent, and only after the user has read who gets it. Never the file, its name or its folder.
- A file is never called safe because nobody knows it, or because it is on a list of known files.

CIRCL marks a file as `KnownMalicious` when it was ever in a collection of malware. That is also true for the text of the
GPL, so it only counts together with a trust below 50. WannaCry has 30, the GPL has 100.
