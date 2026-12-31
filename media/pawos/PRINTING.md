# Printing and scanning in PawOS

No printer drivers to install: PawOS speaks the language that nearly every printer since about 2015 understands by
itself (IPP Everywhere, the same thing AirPrint and Mopria use), and the matching one for scanners (eSCL, "AirScan").
Everything here was tried with pretend printers and a pretend scanner, never with a real one yet (2026-12-31).

| Part | State | Where |
|---|---|---|
| Printers on the network | Show up by themselves within a minute, with their papers, color and both sides | `win32ss/printing/monitors/ippmon` |
| Printers on a USB cable | Show up by themselves, if they speak IPP over USB. Pulled out and back in, they go on printing | `ippmon/usb.c`, `drivers/usb/usbprint` |
| WordPad, and other programs that use its text box (`EM_FORMATRANGE`) | Works, black on white in dark looks too | `dll/win32/riched20/paint.c` |
| Printing from programs, 64-bit and 32-bit | Works | `win32ss/gdi/eng/printpdev.c`, `gdi32/objects/rasterdoc.c`, `printui/rasterdrv.c` |
| Queue window, Printing Settings, Add a Printer, test page | Work | `win32ss/printing/base/printui` |
| Scan: glass and feeder, saves PDF, PNG and JPEG, prints copies | Works | `base/applications/pawscan` |
| Older printers that only know PCL, PostScript or their maker's own language | Missing | |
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

## Trying it without a printer

- Printer: `ippeveprinter -k -d some-folder "Den Printer"` from CUPS on a Linux PC. The files it keeps are PWG Raster.
- In QEMU, mDNS needs a network that lets multicast through, so use a tap device, not `-net user`.
- USB: a small usbredir program that offers a class 7, subclass 1, protocol 4 interface and passes it on to
  `ippeveprinter`.
