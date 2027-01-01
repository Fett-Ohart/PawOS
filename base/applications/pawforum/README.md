# Ask the community

`pawforum.exe` is the PawOS forum in an ordinary window: questions, answers, asking, making an account. No web browser is
involved. It opens from **Control Panel, Help, Ask the community**, from the Help menu of every folder window, and from
the Start menu.

| File | What it does |
|---|---|
| `window.cpp` | The window. Ordinary controls on one surface, see `media/pawos/STYLE.md` |
| `net.c` | One call to the forum, through WinINet |
| `core/json.c` | Reads the forum's answers |
| `core/words.c` | Turns a post into text for a rich edit field. Scripts, styles and pictures never get through |
| `tests/run.sh` | Tests `core/` on any computer, with 200,000 broken inputs and the compiler's memory checks |

## The forum behind it

It speaks the JSON:API of [Flarum](https://flarum.org) 2 (MIT). The address stands in one place, `FORUM_ADDRESS` in
`pawforum.h`. For a test forum, an administrator sets `HKLM\SOFTWARE\PawOS\Forum`, value `Address`.

If nobody answers there, the window says so and offers the contact form and the GitHub page instead, so the link in the
Control Panel never leads nowhere.

It expects two things of the forum: the rules are discussion 1, and the tick "18 or older, and the rules" is policy 1 of
the extension `fof/terms`. Setting up the forum makes both.

## Promises

- It says nothing about the PC, not even which PawOS it has.
- The password isn't kept. The forum's key for this account is, locked with `CryptProtectData`, in
  `HKCU\Software\PawOS\Forum`.
- The key only goes to the forum's own address: the program doesn't follow when a server sends it somewhere else.
- A link in a post always shows where it leads, and nothing opens without a yes. Only web addresses open at all.

## Not in it yet

Pictures in posts (their address is shown), changing or deleting your own post, reporting a post, notifications. The
forum's web page has all of that.
