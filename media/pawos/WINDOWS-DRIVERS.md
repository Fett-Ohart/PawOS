# Windows drivers in PawOS

The plan: our own drivers get a new PC going on day one. If somebody wants the maker's driver, they
download the Windows one from the maker's website, run it, and it works. No list of supported
drivers, no special case for one maker. When an installer trips over something, PawOS gets fixed,
so the next driver that needs the same thing works too.

Everything here was tried in a virtual machine (QEMU) with pretend cards. **No real PC yet.**

## What was tried (31 December 2026 and 1 January 2027)

| Package, from the maker's own page | Installer | Package accepted | Driver |
| --- | --- | --- | --- |
| Intel network, e1q63x64 (PRO/1000 pack) | not used, `pnputil` | yes | works: address and pings on a 82574L. On a 82576 it gets an address, but pings stay unanswered |
| Intel network 31.3 | runs, says rightly that there is no card for it | | |
| NVIDIA graphics 621.47 | finishes (its progress page needs the 32-bit Wine Gecko) | yes | not running, see below |
| AMD chipset software, from a common ASUS board's page | finishes, "installed successfully" | yes, 7 drivers | the security chip's driver loads; GPIO needs GPIOClx, a part of Windows we don't have |
| ASUS FX505DT network cable (Realtek) | finishes | yes | loads, says there is no real chip, quits cleanly |
| ASUS FX505DT Wi-Fi (Realtek) | finishes | yes | refused: needs WDI, a part of Windows we don't have |
| ASUS FX505DT touchpad, Bluetooth | finish | yes | not seen, there is no such device in the virtual machine |
| ASUS FX505DT sound, radio switch | quit without a word | no | they need .NET and the laptop's own model number |

## What can't work yet

- **Graphics drivers for pictures and games.** They sit on Windows' graphics core (WDDM), which
  PawOS doesn't have. The open source drivers in `drivers/graft` are the way there.
- **Most maker's Wi-Fi drivers.** Newer ones need WDI or NetAdapterCx.
- **Network drivers made with NetAdapterCx**, such as Realtek's newest ones for 2.5 gigabit.

## What makers' setup programs look at

- **The install log.** Some start `msiexec` with `/l*v` and then look for "MainEngineThread is returning 0"
  in the log. `dll/win32/msi` writes that line, and "Installation completed successfully."
- **Packages in packages** (embedded chainers), unpacking with `/a`, features at level 0.
- **`C:\Windows`.** Packages call `C:\Windows\System32\pnputil.exe` by name. Fresh installs have a hidden
  junction there that leads to the system folder.
- **WMI, VBScript, power plans**: is this an AMD processor, 64-bit, which devices are there, and so on.

## Tools

`pnputil` has the same words as in Windows: `/add-driver FILE.inf /install`, `/enum-drivers`,
`/delete-driver oemN.inf /uninstall`, `/enum-devices /problem`, `/scan-devices`. `pnputil /?` explains them.

A driver that can't be loaded is named in the system's debug log, together with **every** function it
misses ("Missing import"), so one try tells the whole story.

## Where things are

- `ntoskrnl/ex/drvapi.c`: kernel functions that drivers for Windows 8 to 11 ask for.
- `drivers/network/ndis/ndis/60*.c`: what network drivers talk to.
- `drivers/base/wpprecorder`: a stand-in for a small logging driver many others need.
- `dll/win32/setupapi`: reads INF files. `driverstore.c` keeps the packages; drivers for Windows 10
  run from there (directory 13).
- `dll/win32/newdev/package.c`: what installers call to put a package in or take it out.

No maker's driver may be put into this repository, and none gets taken apart.
