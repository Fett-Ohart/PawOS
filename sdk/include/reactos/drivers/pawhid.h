/*
 * PROJECT:     PawOS gadgets that a program feeds (pawhidbus.sys, pawhid.sys)
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     How to make a keyboard, mouse or game pad out of thin air. The Bluetooth service does, for every gadget
 *              that is connected; the idea is that of Linux's uhid.
 *
 * Open \\.\PawHid (SYSTEM and administrators only, use FILE_FLAG_OVERLAPPED), describe the gadget with
 * IOCTL_PAWHID_CREATE, and PawOS sees it plugged in. CloseHandle unplugs it.
 * Reports look as on USB: they start with the report's number, if the gadget numbers its reports at all.
 */
#pragma once

#define PAWHID_DEVICE L"\\\\.\\PawHid"

#define PAWHID_CODE(n) CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900 + (n), METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define IOCTL_PAWHID_CREATE PAWHID_CODE(0) /* in: PAWHID_GADGET and the report descriptor behind it */
#define IOCTL_PAWHID_INPUT  PAWHID_CODE(1) /* in: a report that came from the gadget */
#define IOCTL_PAWHID_NEXT   PAWHID_CODE(2) /* out: PAWHID_WISH. Waits until PawOS wants something from the gadget */
#define IOCTL_PAWHID_ANSWER PAWHID_CODE(3) /* in: PAWHID_WISH with the same Id, and Status. Every wish but PAWHID_OUTPUT needs one */

#define PAWHID_MAX_REPORT 4096
#define PAWHID_MAX_DESCRIPTOR 65535

typedef struct _PAWHID_GADGET
{
    USHORT Vendor, Product, Version;
    USHORT DescriptorSize;
    WCHAR Name[128];
    WCHAR Maker[64];
    WCHAR Serial[64];   /* also tells two gadgets of the same model apart. No backslashes, spaces or commas */
} PAWHID_GADGET;

enum
{
    PAWHID_OUTPUT = 1,  /* a report for the gadget, such as keyboard lights */
    PAWHID_SET_OUTPUT,  /* the same, asked for by HidD_SetOutputReport */
    PAWHID_SET_FEATURE,
    PAWHID_GET_FEATURE, /* Size: how much room there is */
    PAWHID_GET_INPUT,
};

typedef struct _PAWHID_WISH
{
    ULONG Id;
    ULONG What;
    LONG Status;        /* in an answer: 0 is good, anything else fails the wish */
    ULONG Report;       /* the report's number, 0 without one */
    ULONG Size;         /* bytes in Data */
    UCHAR Data[PAWHID_MAX_REPORT];
} PAWHID_WISH;
