/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     How PawOS's own Bluetooth helper talks to the Bluetooth driver
 *
 * Open \\.\PawBluetooth once for every connection you want (SYSTEM and administrators only). Each handle is one Linux socket: ask for
 * its kind with PAWBT_NEW, then bind, connect, listen, send and receive as Linux's manual pages l2cap(7), rfcomm(7) and
 * BlueZ's doc/mgmt-api.txt say. Every call is DeviceIoControl(IOCTL_PAWBT) with a struct pawbt_call, the bytes follow it.
 * Calls wait in the calling thread, but use FILE_FLAG_OVERLAPPED anyway, or a thread that receives keeps others from sending.
 * CloseHandle wakes whoever still waits.
 */
#pragma once

#define PAWBT_DEVICE L"\\\\.\\PawBluetooth"
#define IOCTL_PAWBT 0x0022E000 /* CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS) */

/* Kinds, for PAWBT_NEW */
enum { PAWBT_STREAM = 1, PAWBT_DGRAM = 2, PAWBT_RAW = 3, PAWBT_SEQPACKET = 5 };
enum { PAWBT_L2CAP = 0, PAWBT_HCI = 1, PAWBT_SCO = 2, PAWBT_RFCOMM = 3 };

enum
{
    PAWBT_NEW = 1,  /* a = kind, b = protocol */
    PAWBT_BIND,     /* name */
    PAWBT_CONNECT,  /* name. ms = how long to try, -1 without a limit */
    PAWBT_LISTEN,   /* a = how many may wait */
    PAWBT_ACCEPT,   /* on a fresh handle: handle = the one that listens. ms. name comes back */
    PAWBT_SEND,     /* data. ms */
    PAWBT_RECEIVE,  /* size = room for data. ms. name, flags and data come back */
    PAWBT_SETOPT,   /* a = level, b = option, data */
    PAWBT_GETOPT,   /* a = level, b = option, size = room */
    PAWBT_NAME,     /* name comes back: our own end */
    PAWBT_PEER,     /* name comes back: the other end */
    PAWBT_SHUTDOWN, /* a = 0 receive, 1 send, 2 both */
};

struct pawbt_call
{
    unsigned int op;
    int result;                 /* 0 or a count, or Linux's error number, negative */
    int a, b;
    int ms;
    unsigned int flags;         /* received: Linux's MSG_ flags */
    unsigned long long handle;
    unsigned int name_size;
    unsigned int size;          /* bytes behind this structure */
    unsigned char name[32];
};
#define PAWBT_MAX 65536         /* bytes in one call */

/* Linux's error numbers that matter here */
#define PAWBT_EINTR 4
#define PAWBT_EAGAIN 11
#define PAWBT_EACCES 13
#define PAWBT_ENODEV 19
#define PAWBT_ECONNRESET 104
#define PAWBT_ENOTCONN 107
#define PAWBT_ETIMEDOUT 110
#define PAWBT_ECONNREFUSED 111
#define PAWBT_EHOSTDOWN 112

/* The addresses in "name". Numbers are little endian, as everywhere on a PC */
#define PAWBT_FAMILY 31
#pragma pack(push, 1)
struct pawbt_l2cap  { unsigned short family, psm; unsigned char address[6]; unsigned short cid; unsigned char type, pad; }; /* type 0: classic, 1: LE public, 2: LE random */
struct pawbt_rfcomm { unsigned short family; unsigned char address[6], channel, pad; };
struct pawbt_hci    { unsigned short family, dev, channel; };
#pragma pack(pop)
#define PAWBT_HCI_NONE 0xFFFF
#define PAWBT_HCI_CONTROL 3     /* the channel for BlueZ's management commands */
