# Making an update

`make_update.py` compares two discs of PawOS and makes the files of an update. It needs Python 3 with `zstandard`, `openssl`
and `7z`. What users see of it: [UPDATES.md](../UPDATES.md).

**What is released on GitHub is public at once, and every PawOS that looks will offer it.** So try it first, with a test key.

1. Raise `PAWOS_VERSION_STR` in `sdk/include/reactos/buildno.h.cmake`, and build the disc.
2. Unpack the discs, the way Setup would: `make_update.py tree old.iso old` and `make_update.py tree new.iso new`.
   Of a version that is out, `make_update.py record new pawos-0.2.record` keeps the little that later updates need.
3. Write what's new into a text file, in plain words. `parts.txt` here says which rows the window shows.
4. `make_update.py make --old pawos-0.1.record --new new --version 0.2 --parts parts.txt --news news.txt --out out`
   Name every version that is still out there with its own `--old`.
5. `make_update.py sign KEY.pem out/update.txt`. Only the holder of the key can do this, on their own PC. It shows the text
   first, then openssl asks for the key's password. The other two files are covered by that signature.
6. A release `v0.2` on GitHub with all three files. `update.txt` last: it is what PawOS looks for in the newest release.

Every program differs in every build if the compiler writes the time into it. An update is as big as what really differs, so
look at the size that `make` prints.

## Test PCs

A virtual PC doesn't have to be installed anew for every build:

1. Once: `make_update.py key test.pem --no-password`. Everybody makes one of their own, and it stays out of shared folders.
2. Build with `-DPAWOS_UPDATE_TEST_KEY=<make_update.py show test.pem>` (both `cmake` calls, the 32-bit half too), install that
   disc in the virtual PC, and keep it.
3. For the next build, give it a higher version: `-DPAWOS_VERSION=0.1.0.1`, then `0.1.0.2` and so on.
4. `test_update.sh OLD.iso NEW.iso 0.1.0.1 test.pem update.iso`, put `update.iso` into the PC and start `go.cmd` on it. OLD is the
   disc the PC was installed from or last updated to. Files it has from somewhere in between are put right too.

Not with a new loader, with other default settings for users, or on a PC whose drive isn't Btrfs: those need Setup.

## Lists for Paw Guard

`make_update.py lists --number 7 --out out rules.yar wanted.txt`, sign `out/lists.txt`, and put everything into the release
called `lists`. That one stays marked as a **pre-release**, or PawOS would take it for the newest version.

## The key

`make_update.py key KEY.pem` makes one, locked with a password. **It never goes into the repository, a chat, a log or a
shared folder.** Whoever has it can put anything on every PawOS PC. If it is lost, no update can be signed any more, so
`keys.h` holds the public half of two keys: the one in use, and a spare that lies somewhere else.

**A PC that was installed before there was a key** believes no update. It gets the key by hand, at the PC, without a new
install: build exactly the version it has once more, with the public half in `keys.h`, put that 64-bit `pawupdate.exe` and
`addkey.cmd` on a stick, and start `addkey.cmd` as an administrator. For the next update give `make` that version twice as
`--old`: as it was, and a copy of its folder with the new `system32\pawupdate.exe`. Otherwise the update takes the program
for one that somebody changed, and leaves it alone.

## latest.txt

Only for the first versions of PawOS, which can look for a new version but not install it. They read it from the `master`
branch, so what is in it there is public at once. `Version:`, `Date:`, `Page:` (has to start with
`https://github.com/Fett-Ohart/PawOS`), an empty line, then what's new. UTF-8, at most 16 KB.
