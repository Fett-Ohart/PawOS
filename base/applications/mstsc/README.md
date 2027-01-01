# Remote Desktop

Connects PawOS **out** to another PC. Letting others control a PawOS PC isn't part of it.

- `mstsc.exe` is the window: XP's place, name, tabs and command line (`/v: /f /w: /h: /admin /multimon /prompt /edit`).
  It keeps the settings in an `.rdp` file, `My Documents\Default.rdp` unless the user picks another, in the same form as
  Windows, and starts the engine with it. Names in the file that it doesn't know stay as they are.
- `pawrdp.exe` is the engine: FreeRDP with OpenSSL inside, one program. It isn't built with PawOS. Run
  `engine/build.sh` once (about 10 minutes, needs the net) and then `cmake .`; without it the disc has the window but
  can't connect, and cmake says so.

**Why not the old engine:** it was rdesktop 1.x. It didn't check who the other PC is, its random numbers were guessable,
and it had no NLA, the sign-in that every Windows PC asks for since Windows 8.

## Between the two
| | |
|---|---|
| `PAWRDP_READY` (environment) | Name of an event. The engine sets it when it shows something, and "Connecting..." goes away. |
| `PAWRDP_PROMPT=1` (environment) | Ask for the password even if one is saved. |
| Exit code | 0: there was a connection and it's over. Anything else: show the window again. |

The engine asks for the password with PawOS's own sign-in window. A password is only kept if the user ticks it, under
`TERMSRV/<computer>` like on Windows. An `.rdp` file from somebody else that wants to share drives, the clipboard's
neighbors (printers, microphone, camera) or other devices is asked about first.

## Changing the engine
`engine/freerdp-pawos.patch` holds our changes to FreeRDP 3.35.1. Most are in one new file, `client/Windows/wf_paw.c`:
questions, messages in plain words, how it ends. For a new version change the names and sha256 in `build.sh`, and check
FreeRDP's security notes: this program reads data from other computers.
