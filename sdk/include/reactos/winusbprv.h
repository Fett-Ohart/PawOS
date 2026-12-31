/*
 * PROJECT:     PawOS USB access for programs
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What winusb.dll and winusb.sys say to each other (our own, not for programs)
 */

#ifndef _WINUSBPRV_H_
#define _WINUSBPRV_H_

#define WU_CTL(n, method) CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900 + (n), method, FILE_READ_ACCESS | FILE_WRITE_ACCESS)

/* out: device descriptor, then the whole configuration descriptor */
#define IOCTL_WU_DESCRIPTORS    WU_CTL(0, METHOD_BUFFERED)
/* in: WU_REQUEST, out: data */
#define IOCTL_WU_CONTROL_IN     WU_CTL(1, METHOD_OUT_DIRECT)
#define IOCTL_WU_READ           WU_CTL(2, METHOD_OUT_DIRECT)
/* in: WU_REQUEST, "out" buffer: data to send */
#define IOCTL_WU_CONTROL_OUT    WU_CTL(3, METHOD_IN_DIRECT)
#define IOCTL_WU_WRITE          WU_CTL(4, METHOD_IN_DIRECT)
/* in: WU_REQUEST */
#define IOCTL_WU_RESET_PIPE     WU_CTL(5, METHOD_BUFFERED)
#define IOCTL_WU_ABORT_PIPE     WU_CTL(6, METHOD_BUFFERED)
#define IOCTL_WU_SELECT_ALT     WU_CTL(7, METHOD_BUFFERED)
/* out: ULONG, 1 low or full speed, 3 high speed or more */
#define IOCTL_WU_SPEED          WU_CTL(8, METHOD_BUFFERED)

#define WU_MAX_TRANSFER 65536        /* one piece on the wire */
#define WU_MAX_REQUEST  (4 * 1024 * 1024)

typedef struct _WU_REQUEST
{
    UCHAR Setup[8];             /* control: the setup packet */
    UCHAR Pipe;                 /* address of the endpoint */
    UCHAR Interface;            /* select: number of the interface... */
    UCHAR Alternate;            /* ...and which of its settings */
    UCHAR Reserved;
} WU_REQUEST, *PWU_REQUEST;

#endif
