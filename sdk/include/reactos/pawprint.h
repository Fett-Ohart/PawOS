/*
 * PROJECT:     PawOS driverless printing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Structures shared by win32k, gdi32, printui and the IPP port monitor
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * How a page travels:
 *   program -> GDI draws into a bitmap held by the page device in win32k
 *   (printpdev.c) -> gdi32 (rasterdoc.c) reads it back and writes PWG Raster
 *   into the spooler -> ippmon.dll sends the job to the printer over IPP.
 *
 * All lengths are in 1/100 mm, always for the sheet held upright (portrait).
 * Only fixed size types are used, because 32-bit programs talk to the 64-bit
 * spooler and kernel with these.
 */

#ifndef _PAWPRINT_H_
#define _PAWPRINT_H_

#define PAWPRINT_DRIVER_NAME    L"PawOS Driverless Printer"

/* Private part of the DEVMODE (dmDriverExtra) */
#define PAWPRINT_DEVMODE_MAGIC  0x50574150  /* "PAWP" */

typedef struct _PAWPRINT_DEVMODE
{
    ULONG ulMagic;
    ULONG cjSize;
    ULONG ulPaperWidth;
    ULONG ulPaperHeight;
    ULONG ulMarginLeft;
    ULONG ulMarginTop;
    ULONG ulMarginRight;
    ULONG ulMarginBottom;
    ULONG ulDpi;
    ULONG fColor;
} PAWPRINT_DEVMODE, *PPAWPRINT_DEVMODE;

/* What a printer can do. Kept by the port monitor as REG_BINARY in
 * Control\Print\Printers\<name>\PrinterDriverData */
#define PAWPRINT_CAPS_VALUE     L"PawPrintCaps"

/* What the user chose in the settings window of the printer's maker: the maker's own DEVMODE, written by makerprn.exe */
#define PAWPRINT_MAKER_VALUE    L"MakerSettings"
#define PAWPRINT_CAPS_VERSION   1

#define PAWPRINT_CAP_COLOR      0x0001
#define PAWPRINT_CAP_DUPLEX     0x0002
#define PAWPRINT_CAP_COPIES     0x0004

typedef struct _PAWPRINT_MEDIA
{
    ULONG ulWidth;
    ULONG ulHeight;
    ULONG ulMarginLeft;
    ULONG ulMarginTop;
    ULONG ulMarginRight;
    ULONG ulMarginBottom;
    LONG  lPaper;               /* DMPAPER_* */
    WCHAR szName[32];           /* Shown to the user, e.g. "Letter" */
} PAWPRINT_MEDIA, *PPAWPRINT_MEDIA;

typedef struct _PAWPRINT_CAPS
{
    ULONG ulVersion;
    ULONG ulFlags;              /* PAWPRINT_CAP_* */
    ULONG ulDpi;
    ULONG ulMaxCopies;
    ULONG iDefaultMedia;
    ULONG cMedia;
    PAWPRINT_MEDIA aMedia[1];
} PAWPRINT_CAPS, *PPAWPRINT_CAPS;

/* Own paper numbers start here when a size has no DMPAPER_ number */
#define PAWPRINT_PAPER_FIRST    (DMPAPER_USER + 1)

/* Escape of the page device: copy a rectangle of the page, as 32 bit
 * blue-green-red-unused pixels without padding, into the output buffer */
#define PAWPRINT_ESC_READPAGE   0x50570001

typedef struct _PAWPRINT_READPAGE
{
    ULONG x;
    ULONG y;
    ULONG cx;
    ULONG cy;
} PAWPRINT_READPAGE, *PPAWPRINT_READPAGE;

#define PAWPRINT_HMM_TO_PELS(hmm, dpi)  (((hmm) * (dpi) + 1270) / 2540)

#endif /* _PAWPRINT_H_ */
