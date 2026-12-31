/*
 * PROJECT:     PawOS camera driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The door between camera drivers and the libraries that show
 *              cameras to programs (DirectShow, Media Foundation, avicap32)
 *
 * Every camera has a device interface GUID_DEVINTERFACE_PAWCAM. All structures
 * look the same to 32-bit and 64-bit programs.
 */

#ifndef _PAWCAM_H_
#define _PAWCAM_H_

#define PAWCAM_VERSION 1

/* {3E1B7D52-6C0F-4B0E-9A57-7061772E6361} */
DEFINE_GUID(GUID_DEVINTERFACE_PAWCAM,
            0x3E1B7D52, 0x6C0F, 0x4B0E, 0x9A, 0x57, 0x70, 0x61, 0x77, 0x2E, 0x63, 0x61);

#define PAWCAM_IOCTL(n, method) CTL_CODE(FILE_DEVICE_VIDEO, 0xC00 + (n), method, FILE_READ_ACCESS)

/* out: PAWCAM_INFO */
#define IOCTL_PAWCAM_GET_INFO      PAWCAM_IOCTL(0, METHOD_BUFFERED)
/* in: ULONG index, out: PAWCAM_FORMAT */
#define IOCTL_PAWCAM_GET_FORMAT    PAWCAM_IOCTL(1, METHOD_BUFFERED)
/* in, out: PAWCAM_START. Turns the camera on. STATUS_DEVICE_BUSY: another
 * program has it. STATUS_ACCESS_DENIED: the user said no. */
#define IOCTL_PAWCAM_START         PAWCAM_IOCTL(2, METHOD_BUFFERED)
#define IOCTL_PAWCAM_STOP          PAWCAM_IOCTL(3, METHOD_BUFFERED)
/* out: PAWCAM_FRAME and the picture behind it. Waits up to a second for the
 * next one, then returns STATUS_IO_TIMEOUT. */
#define IOCTL_PAWCAM_READ_FRAME    PAWCAM_IOCTL(4, METHOD_OUT_DIRECT)
/* in: ULONG property, out: PAWCAM_PROPERTY */
#define IOCTL_PAWCAM_GET_PROPERTY  PAWCAM_IOCTL(5, METHOD_BUFFERED)
/* in: PAWCAM_PROPERTY, of which Property, Value and Flags count */
#define IOCTL_PAWCAM_SET_PROPERTY  PAWCAM_IOCTL(6, METHOD_BUFFERED)

/* For the desktop, which asks the user and shows that the camera is on. While
 * somebody watches, a program gets no pictures and the camera stays off until
 * the answer comes; without a watcher every program may use the camera.
 * in, out: PAWCAM_WATCH. Comes back when Change isn't the camera's any more
 * (0: right away), or after a minute. One watcher at a time. */
#define IOCTL_PAWCAM_WATCH         PAWCAM_IOCTL(7, METHOD_BUFFERED)
/* in: PAWCAM_ANSWER, on the handle of the watcher. No: also turns it off. */
#define IOCTL_PAWCAM_ANSWER        PAWCAM_IOCTL(8, METHOD_BUFFERED)

typedef struct _PAWCAM_INFO
{
    ULONG Version;
    ULONG FormatCount;
    USHORT VendorId;
    USHORT ProductId;
    ULONG Reserved;
    WCHAR Name[128];
} PAWCAM_INFO, *PPAWCAM_INFO;

#define PAWCAM_MAX_INTERVALS 16

#define PAWCAM_FOURCC(a, b, c, d) \
    ((ULONG)(a) | ((ULONG)(b) << 8) | ((ULONG)(c) << 16) | ((ULONG)(d) << 24))
#define PAWCAM_MJPG PAWCAM_FOURCC('M', 'J', 'P', 'G')

typedef struct _PAWCAM_FORMAT
{
    ULONG FourCC;
    ULONG BitCount;         /* 0: compressed */
    ULONG Width;
    ULONG Height;
    ULONG MaxFrameSize;
    ULONG DefaultInterval;  /* time per picture, in units of 100 ns */
    ULONG IntervalCount;    /* 0: from Interval[0] to [1] in steps of [2] */
    ULONG Interval[PAWCAM_MAX_INTERVALS];
} PAWCAM_FORMAT, *PPAWCAM_FORMAT;

typedef struct _PAWCAM_START
{
    ULONG Format;           /* index, as in IOCTL_PAWCAM_GET_FORMAT */
    ULONG Interval;         /* 0: the camera's choice */
    ULONG MaxFrameSize;     /* out */
    ULONG Reserved;
} PAWCAM_START, *PPAWCAM_START;

typedef struct _PAWCAM_FRAME
{
    ULONG Size;             /* of the picture, without this header */
    ULONG Sequence;         /* a gap: pictures were lost */
    LONGLONG Time;          /* since the PC started, in units of 100 ns */
} PAWCAM_FRAME, *PPAWCAM_FRAME;

/* Numbers of VideoProcAmpProperty, and of CameraControlProperty from 0x100 */
#define PAWCAM_BRIGHTNESS       0
#define PAWCAM_CONTRAST         1
#define PAWCAM_HUE              2
#define PAWCAM_SATURATION       3
#define PAWCAM_SHARPNESS        4
#define PAWCAM_GAMMA            5
#define PAWCAM_WHITE_BALANCE    7
#define PAWCAM_BACKLIGHT        8
#define PAWCAM_GAIN             9
#define PAWCAM_POWER_LINE       13      /* 0 off, 1 50 Hz, 2 60 Hz */
#define PAWCAM_ZOOM             0x103
#define PAWCAM_EXPOSURE         0x104   /* in units of 100 us */
#define PAWCAM_FOCUS            0x106

#define PAWCAM_FLAG_AUTO        1
#define PAWCAM_FLAG_MANUAL      2

typedef struct _PAWCAM_PROPERTY
{
    ULONG Property;
    LONG Value;
    LONG Minimum;
    LONG Maximum;
    LONG Step;
    LONG Default;
    ULONG Flags;            /* how it is set now */
    ULONG Capabilities;     /* how it can be set */
} PAWCAM_PROPERTY, *PPAWCAM_PROPERTY;

#define PAWCAM_STATE_OFF        0
#define PAWCAM_STATE_ASKING     1
#define PAWCAM_STATE_ON         2

typedef struct _PAWCAM_WATCH
{
    ULONG Change;
    ULONG State;
    ULONG ProcessId;        /* who has it, or wants it */
    ULONG Reserved;
} PAWCAM_WATCH, *PPAWCAM_WATCH;

typedef struct _PAWCAM_ANSWER
{
    ULONG ProcessId;
    ULONG IsAllowed;
} PAWCAM_ANSWER, *PPAWCAM_ANSWER;

#endif /* _PAWCAM_H_ */
