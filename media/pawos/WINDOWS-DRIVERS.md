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
| OpenVPN's network adapter, tap-windows6 9.27.0 | not used, `pnputil` | yes | works: a small test program opened it like a VPN does and answered pings through it; restarts and taking it out are fine. OpenVPN itself wasn't tried |
| NVIDIA graphics 621.47 | finishes (its progress page needs Wine Gecko, PawOS offers to fetch it) | yes | not running, see below |
| AMD chipset software, from a common ASUS board's page | finishes, "installed successfully" | yes, 7 drivers | the security chip's driver loads; GPIO needs GPIOClx, a part of Windows we don't have |
| ASUS FX505DT network cable (Realtek) | finishes | yes | loads, says there is no real chip, quits cleanly |
| ASUS FX505DT Wi-Fi (Realtek) | finishes | yes | loads and registers, says there is no real chip, quits cleanly |
| Red Hat's display-only driver viogpudo (virtio-win) | not used | yes | works: draws the desktop at the monitor's own size |
| ASUS FX505DT touchpad, Bluetooth | finish | yes | not seen, there is no such device in the virtual machine |
| ASUS FX505DT sound, radio switch | finish | yes | not seen, there is no such device in the virtual machine |
| Common ASUS board's sound (Realtek) | finishes, its own log says result 0 | yes | not seen, there is no such device in the virtual machine |
| Common ASUS board's network cable (Realtek) | says it isn't for this system, rightly: that download holds only Windows 11 files, PawOS counts as Windows 10 | | |
| HP laptop, older packages (wireless button, touchpad, Bluetooth and so on), seven in a row | finish | yes | not seen, there is no such device in the virtual machine |
| HP laptop, newer packages (.NET): wireless button, drive protection, Intel chipset, Realtek cable | finish. One of them (sp141286) ends with code 9009, from a slip in HP's own script, after its driver is in | yes | not seen |
| HP laptop, Intel Rapid Storage (.NET) | finishes | yes | loads at the next start and the PC starts fine. The pretend controller has no working parts, so the driver gives it up (code 10), as it should |
| HP Support Solutions Framework | "Installation complete." | | three of its four background services stay running; HPSysInfoCap stops, it asks for the list of Store apps (`Windows.Management.Deployment.PackageManager`), which PawOS doesn't have |
| HP BIOS updates | not tried on purpose | | |

## What can't work yet

- **Graphics drivers for pictures and games: not on a real card yet.** They sit on Windows' graphics
  core (WDDM). Ours, `drivers/directx/dxgkrnl`, hands out work and memory on the card, restarts a card
  that hangs, and passes on the laptop firmware's answers (ACPI). In virtual machines an open source 3D driver
  (viogpu3d) draws the whole desktop through it and does jobs for programs. NVIDIA's 621.47 gets as far as
  recognising a pretend GTX 1650 and reading its BIOS, then it stops, because that BIOS isn't a real one.
  Cards with page tables of their own (WDDM 2, all of today's) have what they need in `gpummu.c` and `sync.c`:
  every program its own addresses, and fences that programs and the card wait for. Tried with pretend cards only.
  Still missing there: drawing the desktop, pages bigger than 4 KB, sharing fences between programs,
  cards that use the processor's page tables (IoMmu), and hardware queues.
- **Wi-Fi on a real chip: not tried.** Drivers made for Windows 10 (WDI) are taken in, and our
  pretend card joins open and WPA2 networks. No roaming, no sleep, no WPA3 yet.
- **Network drivers made with NetAdapterCx**, such as Realtek's newest ones for 2.5 gigabit.

## Giving Setup a driver

For a PC whose drive, network card or something else PawOS doesn't know, like the $OEM$ folder of Windows XP. The
install stick is an ordinary drive named PAWOS, and it has two folders for this:

| Folder on the stick | What happens with it |
| --- | --- |
| `Drivers` | Every driver in it is used as soon as PawOS starts from the stick, and installed together with PawOS |
| `Extra Files` | Everything in it is copied to C:, folders as they are. `Extra Files\Tools\a.exe` becomes `C:\Tools\a.exe`. Nothing in it is started |

1. Download the driver for Windows 10, 64-bit, on any PC. If it's a setup program, unpack it (7-Zip can often do that).
   It's the folder with the `.inf`, `.sys` and `.cat` files that counts.
2. Copy that whole folder into `Drivers`. Several are fine, each in a folder of its own.
3. Start the PC from the stick. A drive that needs the driver is in Setup's list by itself.

Limits: a driver for the USB port the stick is in doesn't help, because PawOS has to read the stick first. A disc (DVD) can't be
written to, so the folders work on a stick only. A driver with a second driver on top of it (a filter) gets that second
one in Setup's second half. About 700 MB fit, on a stick made for more (`--room`) more.

How it works: `TakeDriversFromStick` in `dll/win32/syssetup/install.c` adds the folder with `pnputil` before the
desktop or Setup starts. When the files are copied, `base/setup/reactos/stickextras.c` takes each running driver that
starts with the PC over into the new registry, with an entry in the `CriticalDeviceDatabase`, so the new PawOS finds its
own drive. The packages go to `ExtraDrivers` in the system folder, and Setup's second half adds them before it
installs the devices.

## Turning a device off

"Disable" in Device Manager, and any setup program that asks for the same,
turns a device off until it is enabled again, also after a restart. A device
that is in use goes off at the next restart. These can't be turned off:
the drive PawOS starts from or keeps its page file on, everything that drive
hangs on, the graphics card the firmware shows its picture on, the plain
picture of a PC without a graphics driver (`uefifb`), and a PS/2 keyboard, which
is what laptops have. A "disabled" mark left on a drive or graphics card of this
kind is ignored. On a PC started by its
BIOS, every graphics card the BIOS set up counts as that card.

## What makers' setup programs look at

- **The install log.** Some start `msiexec` with `/l*v` and then look for "MainEngineThread is returning 0"
  in the log. `dll/win32/msi` writes that line, and "Installation completed successfully."
- **Packages in packages** (embedded chainers), unpacking with `/a`, features at level 0.
- **`C:\Windows`.** Packages call `C:\Windows\System32\pnputil.exe` by name. Fresh installs have a hidden
  junction there that leads to the system folder.
- **.NET and web pages.** When a program needs .NET (`mscoree`) or shows a web page in its window
  (`mshtml`) and the part isn't there, PawOS asks whether to fetch Wine Mono or Wine Gecko from winehq.org,
  checks it (SHA-256) and installs it: `rundll32 shell32.dll,Control_RunDLL appwiz.cpl,,install_mono` or
  `install_gecko`. Programs nobody can see are not asked. Mono reports itself as .NET 4.8.1.
- **Where a function lives.** New programs ask for `api-ms-win-...` instead of a DLL. The table in
  `sdk/lib/apisets` must name a DLL that has every function asked for, else the program doesn't start.
- **Two services with one display name.** Two of AMD's drivers have the same. Windows takes the second
  one in anyway, and so does `setupapi`: it leaves the display name out then.
- **Who signed this file.** HP's newer setup programs ask about themselves (`WTGetSignatureInfo`, and from
  .NET through `mscoree/paw_signer.c`) and about their catalogs (`CryptCATEnumerateAttr` and its
  relatives in `wintrust`).
- **Command line tools without a window.** `sc`, `expand`, `wmic`, `pnputil` and so on are started with no
  handles at all, and the exit code of a batch file counts. All tools use `sdk/lib/conutils`: after a change
  there, **every** one of them has to go into an update.
- **Background services.** They wait for other services (`NotifyServiceStatusChange`), offer calls to
  programs in two forms at once (NDR and NDR64, `rpcrt4`), ask who is calling (`RpcServerInqCallAttributes`),
  and ask whether they run inside a Store package (no). A service that fails shows no box on the desktop.
- **Windows 10's own classes** (`windows.data`): `Windows.Data.Xml.Dom.XmlDocument` and
  `Windows.Data.Json`. They are found through `ActivatableClassId` in `boot/bootdata/hivesft.inf`.
- **News from WMI.** Programs fetch a stand-in for their receiver from `unsecapp.exe`. Ours hands the
  receiver back, because our WMI runs inside the program. WMI sends no news yet.
- **WMI, VBScript, power plans**: is this an AMD processor, 64-bit, which devices are there, and so on.

## Tools

`pnputil` has the same words as in Windows: `/add-driver FILE.inf /install`, `/enum-drivers`,
`/delete-driver oemN.inf /uninstall`, `/enum-devices /problem`, `/scan-devices`. `pnputil /?` explains them.

A driver that can't be loaded is named in the system's debug log, together with **every** function it
misses ("Missing import"), so one try tells the whole story.

## Where things are

- `ntoskrnl/ex/drvapi.c`: kernel functions that drivers for Windows 8 to 11 ask for.
  `strtok_s` and its relatives for drivers are there too, `StorPortQuerySystemTime` is in `storport`.
- `drivers/network/ndis/ndis/60*.c`: what network drivers talk to.
- `drivers/network/ndis/ndis/60wdi*.c`: WDI, what Wi-Fi drivers for Windows 10 talk to. Pretend card for
  trying it: `drivers/network/ndis/tests/wdicard`.
- `drivers/directx/dxgkrnl`: what graphics drivers talk to. Pretend cards for trying WDDM 2: `tests/mmucard`,
  `mmutest` checks them.
- `ntoskrnl/kse/versionlie.c`: drivers made for Windows 10 hear that this is Windows 10.
- `drivers/base/wpprecorder`: a stand-in for a small logging driver many others need.
- `dll/win32/setupapi`: reads INF files. `driverstore.c` keeps the packages; drivers for Windows 10
  run from there (directory 13).
- `dll/win32/newdev/package.c`: what installers call to put a package in or take it out.

No maker's driver may be put into this repository, and none gets taken apart.
- `dll/win32/newdev/missing.c`: `PawInstallMissingDrivers`, behind "Scan for hardware changes" in Device Manager and
  `pnputil /scan-devices`. Every device without a driver gets another try, also those given up on before, and the
  answer says how many got one.
- `media/inf/chipset.inf`: names for parts of the PC that need no driver (temperature sensors, management engine,
  serial buses and the like). Its entries fit worse than any maker's, so a maker's driver always wins. The names of
  PCI parts come from the PCI ID list (pci-ids.ucw.cz).
- `dll/win32/wbemprox`, `MSSMBios_RawSMBiosTables`: HP's setup programs read the board's number there.
- `dll/ntdll/ldr`: 64-bit .NET programs start in `_CorExeMain` (`LdrpStartWithDotNet`), and .NET DLLs made for any
  processor load into 64-bit programs (`LdrpConvertDotNetImage`). HP's newer driver packages are such programs.
- `dll/win32/wintrust/siginfo.c`, `WTGetSignatureInfo`: is this file signed, and is the signature good.
- `dll/win32/mscoree/paw_signer.c`: lets .NET programs ask who signed a program, a driver catalog, an MSI package or a
  cabinet. Mono's own certificate reader only takes plain certificates.
- `base/system/expand`: takes options in any place, `-F:`, `-D`, and a folder as the destination.
