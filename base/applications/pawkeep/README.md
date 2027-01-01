# Let Claude keep testing

A switch for PCs that are there to be tested. While it's on, Claude Code runs with Remote Control, and starts again after
a restart, a blue screen, or when it ended. Start menu, Programs, *Let Claude keep testing*.

- **Off until somebody turns it on**, with a question first. While it's on there is a sign beside the clock; a click opens
  the window with the switch.
- **No open door.** Neither this program nor Claude Code listens on the network. Claude Code connects outward, to the
  account that the owner signed in with. PawOS never sees the password.
- **Nothing of Anthropic's is in PawOS.** `getclaude.cmd` fetches Claude Code from claude.ai and Git from github.com, when
  somebody presses the button.

## Signing in (`signin.c`)

*Sign in* opens a small window. Behind it runs `claude auth login`, without a console, through pipes. Two ways:

- **A browser on this PC.** Claude Code starts the program named in `BROWSER` with an address that reports back by itself.
  That program is pawkeep: it hands the address to the window, and the button opens it.
- **Any other PC.** The address from Claude Code's text goes onto a stick (`Claude sign-in.html`) or the clipboard. That
  page ends with a code, which the person puts into the window.

The code goes straight to Claude Code and is not saved or logged. Addresses that aren't Claude's are turned away. An
address is good for one try, so after a wrong code the window fetches a new one.

## What the switch changes, and puts back when it's turned off

| Where | What |
|---|---|
| `HKCU\Software\PawOS\KeepTesting` | the switches, when it began, the last sign of life (every minute) |
| `HKCU\...\Run\KeepTesting` | start with PawOS |
| `CrashControl\AutoReboot` = 2 | restart after a blue screen, unless it comes within the first two minutes: that would go on forever |
| `CrashControl\KeepLog` = 1 | the kernel keeps its log on the drive, from the next start on |
| screen saver, sleep | off while it runs, not saved |

## The log that survives a crash

`ntoskrnl/kd64/kdkeep.c`. With `KeepLog` everything that the kernel, the drivers and programs print goes to
`%SystemRoot%\PawOS-log.txt`, four times a second and right through to the drive. No start option and no debugger is
needed. The log of the start before is `PawOS-log-before.txt`. Before a blue screen the kernel adds the reason and the call
stack and waits up to two seconds for them to arrive. That works when the crash didn't happen inside an interrupt; then
only the log up to a quarter of a second before is there. 32 MB at most for each file.

## After a crash

The program marks when it runs and takes the mark away when PawOS shuts down. If the mark is still there at the start,
the last session ended without a goodbye, and a note with the end of the log goes to `C:\Claude\crashes`. After three
crashes in a row within ten minutes of the start, the switch turns itself off and says so.

A PC that freezes without a blue screen needs its power button. If PawOS asks for a password at the start, Claude waits
until somebody has typed it.

## For Claude

`C:\Claude` is the folder it works in. `rules.md` is copied there as `CLAUDE.md` if there is none: be gentle, no graphics
drivers without a yes, which commands there are. *Fewer questions* starts Claude Code with `--permission-mode auto`.
