/*
 * PROJECT:     PawOS pretend CD drives
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How virtdisk.dll talks to pawdisc.sys
 *
 * Open \\.\PawDisc, give it an image with IOCTL_PAWDISC_OPEN, then ATTACH.
 * The driver gets the image as an open handle, never as a name: that way a
 * program can only mount what it may read itself.
 * All sizes are the same for 32-bit and 64-bit programs.
 */

#pragma once

#define PAWDISC_DEVICE L"\\\\.\\PawDisc"

#define PAWDISC_MAX_PATH 1024   /* letters, with the 0 at the end */
#define PAWDISC_MAX_DISCS 64

#define PAWDISC_PERMANENT 1     /* stays when the handle is closed */
#define PAWDISC_NO_LETTER 2     /* the caller takes its drive letter away */

#define PAWDISC_NO_NUMBER 0xFFFFFFFF

typedef struct _PAWDISC_OPEN
{
    ULONGLONG File;             /* a handle that may read */
    WCHAR Path[PAWDISC_MAX_PATH]; /* only to show it, the driver never opens it */
} PAWDISC_OPEN;

typedef struct _PAWDISC_ABOUT
{
    ULONGLONG Size;             /* of the image, in bytes */
    ULONG Attached;
    ULONG Flags;                /* PAWDISC_... */
    ULONG Number;               /* N of \\.\CdRomN, or PAWDISC_NO_NUMBER while it starts */
    ULONG Slot;
    WCHAR Path[PAWDISC_MAX_PATH];
} PAWDISC_ABOUT;

/* in: PAWDISC_OPEN */
#define IOCTL_PAWDISC_OPEN   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* in: ULONG flags. Fails with a sharing violation if that image is in a drive already */
#define IOCTL_PAWDISC_ATTACH CTL_CODE(FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* the image of this handle, whoever attached it */
#define IOCTL_PAWDISC_DETACH CTL_CODE(FILE_DEVICE_UNKNOWN, 0x902, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* out: PAWDISC_ABOUT for the image of this handle */
#define IOCTL_PAWDISC_QUERY  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x903, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* in: ULONG, start at this slot. out: PAWDISC_ABOUT of the first drive from there on. Needs no image */
#define IOCTL_PAWDISC_NEXT   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x904, METHOD_BUFFERED, FILE_ANY_ACCESS)
