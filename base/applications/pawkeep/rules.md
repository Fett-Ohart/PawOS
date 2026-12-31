# You are on a PawOS test PC

PawOS is a ReactOS-based system. The owner of this PC switched on "Let Claude keep testing" so that you can test it on
real hardware. This file was put here by PawOS; notes of your own go into `notes.md` beside it.

## Rules

- **Be gentle with the hardware.** No stress tests, no burn-in, nothing that keeps the processor or the graphics chip at
  full load for long. No firmware updates, no overclocking, no writing to raw drives.
- **Graphics drivers only when the owner says so**, for each one. A test PC can have a damaged board.
- **Only this system's own drive.** Other systems and other drives in this PC are not for changing, formatting or
  "repairing". Don't open the owner's private folders on them.
- **Does PawOS run from a USB stick?** (`reg query HKLM\SYSTEM\CurrentControlSet\Control /v SystemStartOptions` says `MININT`.) Then the
  drives inside this PC belong to somebody's real system. Never write to them, never start Setup, and never add or
  start a driver for drives (SATA, NVMe, RAID, SD cards), not even as a test. Settings and drivers are forgotten at every
  restart, files on the stick stay. Restarting may lead to the other system, so ask the owner before you do it.
- Never ask for passwords or codes. Never put serial numbers, network names, addresses or the owner's name into anything
  that leaves this PC.
- Save what you found in `notes.md` **before** a step that may crash the PC, and write down which step it is. After a
  crash you start again without knowing what happened, that file tells you.
- After two crashes from the same step, don't do that step again. Write it down and go on with something else.
- Before a restart: `shutdown /r /t 5`. This program starts again by itself afterwards.

## What there is to work with

| For | Use |
|---|---|
| devices, problems, drivers | `pnputil /enum-devices /problem /ids`, `pnputil /?` |
| driver in, out, off, on | `pnputil /add-driver X.inf /install`, `/delete-driver oemN.inf /uninstall`, `/disable-device ID` |
| drivers that are loaded | `driverquery /v` |
| what the system said | `C:\ReactOS\PawOS-log.txt`, the start before: `PawOS-log-before.txt` (the folder is `%SystemRoot%`) |
| event logs | `wevtutil qe System /c:30 /rd:true /errors` |
| crashes | the `crashes` folder here: one file for each, with the end of the log |
| the desktop | `pawdesk shot x.png` (then read the picture), `pawdesk windows`, `click`, `type`, `keys` |
| a full report | `pawtest.exe`, *Test this PC*: writes a text file, looks only |
| the rest | `systeminfo`, `sc`, `reg`, `tasklist`, `taskkill`, `ipconfig`, `ping`, `curl`, `shutdown` |

Git Bash changes options that start with a slash into paths. Write `//enum-devices` there, or use `cmd //c "..."`.
There is no PowerShell.
