/*
 * PROJECT:     PawOS firewall
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What tcpip.sys and firewall.cpl say to each other
 */

#pragma once

#define PAWFW_DEVICE_NAME   L"\\Device\\PawFirewall"
#define PAWFW_LINK_NAME     L"\\DosDevices\\PawFirewall"
#define PAWFW_WIN32_NAME    L"\\\\.\\PawFirewall"

/* Longest program path a rule can hold, in characters, with the final zero */
#define PAWFW_MAX_PATH      512
#define PAWFW_MAX_RULES     256

/* What the user decided about a program */
#define PAWFW_BLOCK         0
#define PAWFW_ALLOW         1
#define PAWFW_FORGET        2   /* only in PAWFW_RULE, removes the rule */

typedef struct _PAWFW_STATUS
{
    ULONG Enabled;
    ULONG RuleCount;
    ULONGLONG Stopped;          /* uninvited packets stopped since the start */
    ULONG Following;            /* conversations it keeps track of right now */
    ULONG Reserved;
} PAWFW_STATUS, *PPAWFW_STATUS;

typedef struct _PAWFW_RULE
{
    ULONG Action;
    WCHAR Program[PAWFW_MAX_PATH];  /* NT path, \Device\HarddiskVolume1\... */
} PAWFW_RULE, *PPAWFW_RULE;

/* Someone knocked on the door of a program the user has not decided about */
typedef struct _PAWFW_QUESTION
{
    ULONG RemoteAddress;        /* IPv4, network byte order */
    USHORT LocalPort;           /* host byte order */
    USHORT Protocol;            /* 6 = TCP, 17 = UDP */
    WCHAR Program[PAWFW_MAX_PATH];
} PAWFW_QUESTION, *PPAWFW_QUESTION;

/* A door for the home network, see IOCTL_PAWFW_OPEN_HOME. Network byte order. */
typedef struct _PAWFW_HOME_DOOR
{
    ULONG Address;              /* our own IPv4 address on that network */
    ULONG Router;               /* its router, which never comes in. 0 = none */
    USHORT LocalPort;           /* host byte order */
    USHORT Protocol;            /* 6 = TCP, 17 = UDP */
} PAWFW_HOME_DOOR, *PPAWFW_HOME_DOOR;

#define PAWFW_CTL(Function, Access) \
    CTL_CODE(FILE_DEVICE_NETWORK, 0xA00 + (Function), METHOD_BUFFERED, (Access))

/* out: PAWFW_STATUS */
#define IOCTL_PAWFW_GET_STATUS      PAWFW_CTL(0, FILE_READ_ACCESS)
/* in: ULONG, 0 = off, 1 = on. Kept for the next start. */
#define IOCTL_PAWFW_SET_ENABLED     PAWFW_CTL(1, FILE_WRITE_ACCESS)
/* in: ULONG index, out: PAWFW_RULE. STATUS_NO_MORE_ENTRIES after the last. */
#define IOCTL_PAWFW_GET_RULE        PAWFW_CTL(2, FILE_READ_ACCESS)
/* in: PAWFW_RULE. Kept for the next start. */
#define IOCTL_PAWFW_SET_RULE        PAWFW_CTL(3, FILE_WRITE_ACCESS)
/* out: PAWFW_QUESTION, and takes it off the list.
   STATUS_NO_MORE_ENTRIES if there is nothing to ask. */
#define IOCTL_PAWFW_NEXT_QUESTION   PAWFW_CTL(4, FILE_WRITE_ACCESS)
/* in: PAWFW_HOME_DOOR. Lets PCs of that adapter's own subnet reach a socket of
   the calling program, and nobody else. A rule that blocks the program is
   stronger. The door closes with this handle, with the program, and as soon as
   the adapter loses that address. */
#define IOCTL_PAWFW_OPEN_HOME       PAWFW_CTL(5, FILE_WRITE_ACCESS)
