# What an update looks like

Three files, made by `media/pawos/update/make_update.py`. A release on GitHub, `v<version>`, holds all three.

## Signed text: `update.txt`, `lists.txt`

    PAWOS SIGNED 1
    <128 hex digits: the signature, r and s>
    Kind: system
    Version: 0.2
    ...

The signature is ECDSA with P-256 over the SHA-256 of everything after the second line. The public keys are in `keys.h`.
`Kind` is signed too, so a text for lists can never pass as one for the system. At most 256 KB.

`Kind: system`:

| Line | |
|---|---|
| `Version: 0.2` | Has to be higher than `PAWOS_VERSION_STR` of the PawOS that looks. An older one is never offered, signed or not |
| `Date: 2027-01-15` | |
| `Where: v0.2` | The release with the two files below |
| `List: <sha256> <bytes> pawos-0.2.list` | |
| `Pack: <bytes> pawos-0.2.pack` | |
| `Part: id\|always\|icon\|Title\|What it is` | A row in the window. `always`, `on` (can be turned off) or `off` (can be turned on). Icons: `chip`, `shield`, `brush`, anything else is a window |

After an empty line: what's new, for people.

`Kind: lists` has `Number:` (goes up with every set), `Date:`, `Where: lists` and `File: <sha256> <bytes> <name>` for each file.

## The list

8 bytes with the size, then one zstd frame. Lines with tabs between the fields:

    F part sha256 size offset packed known path     a file. offset and packed: where it is in the pack
    D part known path                               a file that is gone
    V part key name type new old                    a registry value
    X part key name old                             a registry value that is gone

- Paths start with `W\` (the Windows folder) or `S\` (its drive). Everything that would leave those is refused.
- `known`: the first 16 digits of the SHA-256 this file had in earlier versions, or `-`. A program is always put right. Any
  other file (texts, settings) only if it still is as some PawOS had it: a changed one is the user's.
- `old`: what the value was in earlier versions, in hex, `-` for "wasn't there". A value that is something else stays.

## The pack

Every file as a zstd frame of its own, one after the other. PawOS asks for the pieces it needs (HTTP ranges), so somebody
with the version before only downloads what changed. Every file is checked against the list when it arrives, and again
just before it goes in.

## What an update never touches

FreeLoader and `freeldr.ini` (they lie outside of what can be put back), the registry's files, user folders, the settings of
each user, `win.ini` and `system.ini`. A new FreeLoader needs Setup.

## How it goes in

1. The service downloads into `<Windows>\UpdateFiles\<version>`.
2. When the user shuts down, winlogon runs `pawupdate /step` after everybody is logged off. It makes a paw print of the
   system, then a second tree beside it, and changes only that one: files, and the registry's files, which it loads for it.
   What it replaces moves to `UpdateFiles\undo` in the new tree.
3. It leaves FreeLoader a note: try that tree once (`sdk/include/reactos/pawtry.h`). The tree from before stays the default.
4. FreeLoader takes the try off the note first and then starts the new tree. After 20 seconds of desktop (or 3 minutes
   with nobody logged on) the service makes it the default.
5. If that never happens, the next start is the tree from before, by itself, and the window says so.

So the default tree is a whole and tested system at every moment, and there is no moment where a power cut can break it.
Taking an update off is the same thing with what is in `undo`: documents made since then stay.

What happened is in `pawupdate.log` in the Windows folder.
