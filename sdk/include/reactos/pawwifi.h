/*
 * PROJECT:     PawOS Wi-Fi
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     What a program and a grafted Wi-Fi driver say to each other: \\.\PawWifi0
 *
 * Open it with CreateFileW(L"\\\\.\\PawWifi0", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, ...).
 * It isn't there: no Wi-Fi card, or one without a driver of this kind. All answers come at once, nothing blocks:
 * after SCAN and JOIN ask STATE and LIST now and then. Passwords go in and never come out again.
 */
#ifndef _PAWWIFI_H_
#define _PAWWIFI_H_

#define PAWWIFI_DEVICE  L"\\\\.\\PawWifi0"
#define PAWWIFI_CTL(n)  CTL_CODE(FILE_DEVICE_NETWORK, 0xB00 + (n), METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)

#define IOCTL_PAWWIFI_STATE     PAWWIFI_CTL(0)  /* out: PAWWIFI_STATE */
#define IOCTL_PAWWIFI_SCAN      PAWWIFI_CTL(1)  /* starts to listen for networks, 2 to 10 seconds */
#define IOCTL_PAWWIFI_LIST      PAWWIFI_CTL(2)  /* out: PAWWIFI_NETWORK[], as many as fit. One per name, strongest first */
#define IOCTL_PAWWIFI_JOIN      PAWWIFI_CTL(3)  /* in: PAWWIFI_JOIN */
#define IOCTL_PAWWIFI_LEAVE     PAWWIFI_CTL(4)  /* and stay off until JOIN or the next start */
#define IOCTL_PAWWIFI_FORGET    PAWWIFI_CTL(5)  /* in: PAWWIFI_NAME */

typedef struct _PAWWIFI_NAME
{
    ULONG Length;               /* 1 to 32 bytes, as a rule UTF-8, not terminated */
    UCHAR Name[32];
} PAWWIFI_NAME;

/* Security */
#define PAWWIFI_OPEN        0
#define PAWWIFI_WPA2        1   /* with a password. Also "WPA2/WPA3" */
#define PAWWIFI_NOT_YET     2   /* only WPA3, WPA1, WEP or a company sign-in: these drivers can't join it yet */

typedef struct _PAWWIFI_NETWORK
{
    PAWWIFI_NAME Name;
    ULONG Security;
    LONG Signal;                /* dBm: -30 is right beside it, -90 is hardly there. 0: unknown */
    ULONG Channel;
    ULONG Joined;               /* we are on it */
    ULONG Known;                /* its password is remembered */
} PAWWIFI_NETWORK;

/* What it's doing */
#define PAWWIFI_IDLE        0
#define PAWWIFI_SEARCHING   1
#define PAWWIFI_JOINING     2
#define PAWWIFI_HANDSHAKE   3
#define PAWWIFI_ON          4

/* Why the last try failed */
#define PAWWIFI_FINE            0
#define PAWWIFI_NOT_FOUND       1
#define PAWWIFI_WRONG_PASSWORD  2
#define PAWWIFI_REFUSED         3
#define PAWWIFI_CANT            4   /* it wants something these drivers can't do, see PAWWIFI_NOT_YET */

typedef struct _PAWWIFI_STATE
{
    ULONG Size;                 /* of this struct. New fields only at the end */
    ULONG State;
    ULONG Reason;
    PAWWIFI_NAME Name;          /* the network it's on or wants to join. Length 0: none */
    ULONG Scanning;
    LONG Signal;                /* dBm */
    ULONG SendKbps, ReceiveKbps;
    CHAR Chip[32];
} PAWWIFI_STATE;

typedef struct _PAWWIFI_JOIN
{
    PAWWIFI_NAME Name;
    ULONG Remember;             /* join it by itself from now on */
    ULONG UseKnown;             /* the password is remembered already, Password is ignored */
    CHAR Password[64];          /* 8 to 63 characters, terminated. Empty: an open network */
} PAWWIFI_JOIN;

#endif
