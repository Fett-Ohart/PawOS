/*
 * PROJECT:     PawOS USB printer driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the driver and the port monitor agree on
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#ifndef _PAWUSBPRINT_H_
#define _PAWUSBPRINT_H_

/* The well-known interface of USB printers */
DEFINE_GUID(GUID_DEVINTERFACE_USBPRINT, 0x28d78fad, 0x5a12, 0x11d1, 0xae, 0x5b, 0x00, 0x00, 0xf8, 0x03, 0xa8, 0xc2);

/* bProtocol of the interface */
#define USBPRINT_PROTOCOL_ONE_WAY   1
#define USBPRINT_PROTOCOL_TWO_WAY   2
#define USBPRINT_PROTOCOL_IPP       4   /* Speaks HTTP over the cable */

typedef struct _PAWUSB_INFO
{
    USHORT idVendor;
    USHORT idProduct;
    UCHAR bInterface;
    UCHAR bProtocol;
    UCHAR bCanRead;
    UCHAR bHasLanguage;             /* It speaks IPP, but understands its own language too */
} PAWUSB_INFO, *PPAWUSB_INFO;

#define IOCTL_PAWUSB_GET_INFO   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* Forgets whatever is on its way in either direction */
#define IOCTL_PAWUSB_RESET      CTL_CODE(FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_ANY_ACCESS)

/*
 * From now on the printer gets its own language instead of IPP, until the handle is closed. Meanwhile nobody else can
 * talk to it. ERROR_BUSY if somebody does right now.
 */
#define IOCTL_PAWUSB_OWN_LANGUAGE   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x902, METHOD_BUFFERED, FILE_ANY_ACCESS)

#endif /* _PAWUSBPRINT_H_ */
