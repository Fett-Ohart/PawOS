# Printing and scanning in PawOS

No printer drivers to install: PawOS speaks the language that nearly every printer since about 2015 understands by
itself (IPP Everywhere, the same thing AirPrint and Mopria use), and the matching one for scanners (eSCL, "AirScan").
Older printers on a USB cable work through the open drivers that Linux uses, which are built in.
Everything here was tried with pretend printers and a pretend scanner, never with a real one yet (2026-12-31).

| Part | State | Where |
|---|---|---|
| Printers on the network | Show up by themselves within a minute, with their papers, color and both sides | `win32ss/printing/monitors/ippmon` |
| Printers on a USB cable | Show up by themselves, if they speak IPP over USB. Pulled out and back in, they go on printing | `ippmon/usb.c`, `drivers/usb/usbprint` |
| WordPad, and other programs that use its text box (`EM_FORMATRANGE`) | Works, black on white in dark looks too | `dll/win32/riched20/paint.c` |
| Printing from programs, 64-bit and 32-bit | Works | `win32ss/gdi/eng/printpdev.c`, `gdi32/objects/rasterdoc.c`, `printui/rasterdrv.c` |
| Queue window, Printing Settings, Add a Printer, test page | Work | `win32ss/printing/base/printui` |
| Scan: glass and feeder, saves PDF, PNG and JPEG, prints copies | Works | `base/applications/pawscan` |
| Older printers on a USB cable: PCL, Epson, Canon, Brother, Samsung, small HP lasers and more | Show up by themselves | `win32ss/printing/oldprinters`, `ippmon/old.c` |
| Photos: Ctrl+P in the picture viewer, or right-click, Print | Works, as large as the paper | `dll/win32/shimgvw/print.c` |
| Older printers on the network (port 9100) | Missing | |
| A maker's own Windows printer driver (64-bit), on a USB cable | Prints, with the maker's settings window. Tried with Canon's for the TS3300 series | `win32ss/printing/base/makerprn` |
| Such a driver over the network | Missing: makers bring their own port for that. The printer works without a driver there | |
| The Scan button inside other programs (TWAIN, WIA) | Missing | |
| Scanning both sides, a "Save as PDF" printer | Missing | |

## How a page gets to the printer

1. A program draws on a printer DC. win32k draws into a bitmap band by band (`printpdev.c`), so all of its drawing
   works, and gdi32 sends the bands to the spooler as PWG Raster (`rasterdoc.c`).
2. The spooler keeps the job on disk. On the live disc, where the usual folder can't be written to, it uses the
   machine's TEMP folder.
3. `ippmon.dll`, a port monitor, asks the printer what it accepts, scales or turns to gray where needed, and sends the
   job over HTTP. It keeps asking until the printer says that the page is out, and shows paper jams and empty trays.

`ippmon` finds network printers with mDNS (`mdns.c`, `discover.c`). For USB printers it opens a door on 127.0.0.1 that
leads into the cable, so the rest of the code sees one more network printer, and the Scan program finds a USB
scanner the same way.

What the driver, gdi32 and the port monitor share is in `sdk/include/reactos/pawprint.h`; printer settings are in
`win32ss/printing/include/pawdevmode.h`.

## Older printers

Each family of Linux's drivers is a small program of its own, `prn_*.exe`, so a crash in one never takes the spooler
along: `brlaser`, `hpcups`, `splix`, `foo2zjs` and `gutenprint`. `common/pawdrv.h` says what they have in common.

1. A USB printer that doesn't speak IPP tells who it is with a line of text (its IEEE 1284 ID). `old.c` asks the
   programs one after the other, in the order above, `find "ID"`. The first one that knows the printer gets it, and
   also says which papers, colors and resolutions there are.
2. A job is made into PWG Raster as for any other printer, then `prn_xxx print "model" - -` turns it into the printer's
   own language, and `old.c` sends that over the cable. While the printer doesn't take more, it asks what's wrong
   (no paper, needs attention). Cancel also empties the printer.
3. Some HP lasers need a file from HP after every power-on, see `oldprinters/foo2zjs/README.md`.

A new version of a driver: replace its `src`, redo the places marked with "PawOS", run `models.py` if it has one.

## The driver of a printer's maker

Whoever wants the driver from the maker's website can have it, and it wins over ours: PawOS's own printer on the same
cable goes away. Nobody but `makerprn.exe` ever loads the maker's code, so if that crashes, only one document is lost.

- **Installing.** Setup programs call Windows functions (`UpdateDriverForPlugAndPlayDevices` in newdev, `PrintUIEntry`
  with `/if` and `/ia` in printui); those run `makerprn install driver.inf`. Without a setup program there is the button
  "Maker's Driver..." in Add a Printer. `install.c` puts the driver into the driver store, which unpacks its cabinets
  once instead of for each file, copies what the INF lists, tells the spooler, and looks for the
  printer by its IEEE 1284 ID. If it isn't plugged in yet, ippmon runs `makerprn attach` when it is.
- **The makers' Setup programs** ask setupapi a lot before they do anything, and give up without a word if an answer is
  odd. It mattered that the driver store unpacks files that the package keeps in cabinets, that sections such as
  `NTamd64.10.0...16299` are understood and the best one is picked, and that service accounts have a profile folder.
  Tried from start to end with Canon's TS3300 package. To see what such a program asks: `set DEBUGCHANNEL=+setupapi`.
- **"Connect the cable" windows** wait for a device with the name that Windows gives a printer, such as
  `USBPRINT\CanonTS3300_seriesA06B`: 20 letters of maker and model, and a checksum of the whole. `usbprint.sys` reports
  that device below the cable. Without a maker's driver it gets our `pawprn.inf`, which does nothing, and stays quiet.
  With one, `ntprint.dll` installs the driver. The printer's port is called USB001, as such programs expect.
- **Printing.** Programs draw as always. For a printer with such a driver, winprint (`maker.c`) hands the finished pages
  to `makerprn print`. That shows them to the driver as one big picture, band by band, and the driver turns them into
  the printer's language. `eng.c` has the drawing functions of Windows that drivers call for it.
- **Settings.** `makerprn caps` asks the driver for papers, margins, color and so on when the printer is added; our own
  settings window shows those. "More from the Maker..." opens the window of the driver. Its choices are kept
  with the printer (`MakerSettings`).
- **Newer printers** that speak IPP over USB listen to their maker's language as well, on another setting of the same
  interface. They get a second port; while a document goes there, `usbprint.sys` keeps the IPP side waiting.

Limits: the maker's scanner driver doesn't run (there is no `sti_ci.dll` and no `usbscan.sys`); scanning works with printers
that do eSCL. Drivers that are only an addition to Microsoft's UNIDRV or PSCRIPT5 can't work, because those are Microsoft's;
the installer says so. The makers' extra programs may want .NET, which PawOS doesn't have; the drivers go in without. Extras that the maker does outside the driver (several pages on one sheet, posters, booklets)
have no effect. `makerprn -v ...` tells what goes on; so does the debug log.

## Trying it without a printer

- Printer: `ippeveprinter -k -d some-folder "Den Printer"` from CUPS on a Linux PC. The files it keeps are PWG Raster.
- In QEMU, mDNS needs a network that lets multicast through, so use a tap device, not `-net user`.
- USB: a small usbredir program that offers a class 7, subclass 1, protocol 4 interface and passes it on to
  `ippeveprinter`.
- A maker's Setup: the pretend printer needs the maker's own vendor and product number, and a scanner next to the printer
  if the real one has it, or the program doesn't take it for its own.
- Older printers: the same program with protocol 2 and the ID of a real printer (the Linux printer database and
  Gutenprint list many). What it receives can be looked at with foo2zjs' `zjsdecode` and its brothers.
