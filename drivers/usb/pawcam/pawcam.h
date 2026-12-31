/*
 * PROJECT:     PawOS camera driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     USB Video Class cameras: private definitions
 */

#ifndef _PAWCAM_PRIVATE_H_
#define _PAWCAM_PRIVATE_H_

#include <ntddk.h>
#include <usbdi.h>
#include <usbdlib.h>
#include <usbioctl.h>
#include <drivers/pawcam.h>

#define PAWCAM_TAG 'maCP'

/* USB Video Class 1.5 *******************************************************/

#define UVC_CLASS                   0x0E
#define UVC_SUBCLASS_CONTROL        1
#define UVC_SUBCLASS_STREAMING      2

#define UVC_CS_INTERFACE            0x24

#define UVC_VC_HEADER               1
#define UVC_VC_INPUT_TERMINAL       2
#define UVC_VC_PROCESSING_UNIT      5
#define UVC_ITT_CAMERA              0x0201

#define UVC_VS_INPUT_HEADER         1
#define UVC_VS_FORMAT_UNCOMPRESSED  4
#define UVC_VS_FRAME_UNCOMPRESSED   5
#define UVC_VS_FORMAT_MJPEG         6
#define UVC_VS_FRAME_MJPEG          7

#define UVC_SET_CUR                 0x01
#define UVC_GET_CUR                 0x81
#define UVC_GET_MIN                 0x82
#define UVC_GET_MAX                 0x83
#define UVC_GET_RES                 0x84
#define UVC_GET_DEF                 0x87

#define UVC_VS_PROBE                1
#define UVC_VS_COMMIT               2

#define UVC_HEADER_FID              0x01
#define UVC_HEADER_EOF              0x02
#define UVC_HEADER_ERR              0x40

#include <pshpack1.h>
typedef struct _UVC_PROBE
{
    USHORT bmHint;
    UCHAR bFormatIndex;
    UCHAR bFrameIndex;
    ULONG dwFrameInterval;
    USHORT wKeyFrameRate;
    USHORT wPFrameRate;
    USHORT wCompQuality;
    USHORT wCompWindowSize;
    USHORT wDelay;
    ULONG dwMaxVideoFrameSize;
    ULONG dwMaxPayloadTransferSize;
    /* 1.1 */
    ULONG dwClockFrequency;
    UCHAR bmFramingInfo;
    UCHAR bPreferedVersion;
    UCHAR bMinVersion;
    UCHAR bMaxVersion;
    /* 1.5 */
    UCHAR bUsage;
    UCHAR bBitDepthLuma;
    UCHAR bmSettings;
    UCHAR bMaxNumberOfRefFramesPlus1;
    USHORT bmRateControlModes;
    ULONGLONG bmLayoutPerStream;
} UVC_PROBE, *PUVC_PROBE;
#include <poppack.h>
C_ASSERT(sizeof(UVC_PROBE) == 48);

/* The device ****************************************************************/

typedef struct _CAMERA_FORMAT
{
    PAWCAM_FORMAT Public;
    UCHAR FormatIndex;
    UCHAR FrameIndex;
} CAMERA_FORMAT, *PCAMERA_FORMAT;

typedef enum _FRAME_STATE
{
    FrameFree,
    FrameFilling,
    FrameReady,
    FrameReading
} FRAME_STATE;

typedef struct _CAMERA_FRAME
{
    FRAME_STATE State;
    PUCHAR Data;
    PAWCAM_FRAME Header;
} CAMERA_FRAME, *PCAMERA_FRAME;

#define FRAME_COUNT 4
#define URB_COUNT   8

struct _CAMERA_EXTENSION;

typedef struct _CAMERA_URB
{
    struct _CAMERA_EXTENSION *Camera;
    PIRP Irp;
    PURB Urb;
    PUCHAR Buffer;
} CAMERA_URB, *PCAMERA_URB;

typedef struct _CAMERA_EXTENSION
{
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT Pdo;
    PDEVICE_OBJECT Lower;
    IO_REMOVE_LOCK RemoveLock;
    UNICODE_STRING LinkName;
    BOOLEAN IsStarted;
    BOOLEAN IsGone;

    PUSB_CONFIGURATION_DESCRIPTOR Config;
    USBD_CONFIGURATION_HANDLE ConfigHandle;
    USB_DEVICE_DESCRIPTOR DeviceDescriptor;
    PAWCAM_INFO Info;

    UCHAR ControlInterface;
    UCHAR StreamInterface;
    USHORT UvcVersion;
    UCHAR CameraTerminal;   /* 0: none */
    ULONG CameraControls;
    UCHAR ProcessingUnit;   /* 0: none */
    ULONG ProcessingControls;

    ULONG FormatCount;
    PCAMERA_FORMAT Formats;

    /* Serializes starting and stopping */
    KMUTEX StreamMutex;
    PFILE_OBJECT Owner;     /* who has the camera on, or waits for a yes */
    ULONG OwnerId;
    BOOLEAN IsAsking;
    PAWCAM_START Wanted;    /* while asking, and after a yes */

    /* The desktop */
    PFILE_OBJECT Watcher;
    ULONG WatchChange;
    KEVENT WatchEvent;

    PCAMERA_FORMAT Format;
    BOOLEAN IsBulk;
    USBD_PIPE_HANDLE Pipe;
    ULONG PayloadSize;      /* what the camera sends behind one header */
    ULONG PacketSize;
    ULONG PacketsPerUrb;
    ULONG UrbSize;
    CAMERA_URB Urbs[URB_COUNT];

    /* The rest belongs to StreamLock */
    KSPIN_LOCK StreamLock;
    BOOLEAN IsStreaming;
    LONG UrbsOut;           /* + 1 while streaming */
    KEVENT UrbsDone;
    KEVENT FrameEvent;
    ULONG FrameSize;        /* of a frame buffer */
    CAMERA_FRAME Frames[FRAME_COUNT];
    PCAMERA_FRAME Filling;
    BOOLEAN IsFrameBad;
    BOOLEAN HasFid;
    BOOLEAN IgnoreFid;
    UCHAR Fid;
    ULONG Sequence;
    ULONG BulkBytes;        /* of the payload that is under way */
    UCHAR BulkFlags;
    ULONG ErrorsInRow;
} CAMERA_EXTENSION, *PCAMERA_EXTENSION;

/* uvc.c */

NTSTATUS
UsbSubmitUrb(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PURB Urb);

NTSTATUS
UvcRequest(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ UCHAR Request,
    _In_ USHORT Value,
    _In_ USHORT Index,
    _Inout_updates_bytes_(Length) PVOID Data,
    _In_ ULONG Length);

NTSTATUS
UvcReadDescriptors(
    _In_ PCAMERA_EXTENSION Camera);

NTSTATUS
UvcSelectConfiguration(
    _In_ PCAMERA_EXTENSION Camera);

NTSTATUS
UvcSelectStream(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ ULONG MinimumPayload,
    _Out_ PULONG PacketSize,
    _Out_ PULONG PacketsPerUrb);

VOID
UvcStopStream(
    _In_ PCAMERA_EXTENSION Camera);

NTSTATUS
UvcNegotiate(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PCAMERA_FORMAT Format,
    _In_ ULONG Interval,
    _Out_ PUVC_PROBE Result);

/* Where the pictures come from: uvc.c and usbstream.c, or a Linux driver
 * (drivers/graft/lxuvc). Camera->Format says which picture is wanted. */

NTSTATUS
SourceGetProperty(
    _In_ PCAMERA_EXTENSION Camera,
    _Inout_ PPAWCAM_PROPERTY Property);

NTSTATUS
SourceSetProperty(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PPAWCAM_PROPERTY Property);

NTSTATUS
SourcePrepare(
    _In_ PCAMERA_EXTENSION Camera,
    _Inout_ PULONG Interval);

NTSTATUS
SourceGo(
    _In_ PCAMERA_EXTENSION Camera);

VOID
SourceStop(
    _In_ PCAMERA_EXTENSION Camera);

VOID
SourceFree(
    _In_ PCAMERA_EXTENSION Camera);

/* door.c */

NTSTATUS
CompleteIrp(
    _In_ PIRP Irp,
    _In_ NTSTATUS Status,
    _In_ ULONG_PTR Information);

VOID
DoorInitialize(
    _In_ PCAMERA_EXTENSION Camera);

NTSTATUS
DoorOpen(
    _In_ PCAMERA_EXTENSION Camera);

VOID
DoorShut(
    _In_ PCAMERA_EXTENSION Camera);

NTSTATUS
DoorDispatch(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PIRP Irp);

/* stream.c */

/* Putting pictures together, with StreamLock held */
VOID
FrameBegin(
    _In_ PCAMERA_EXTENSION Camera);

VOID
FrameAppend(
    _In_ PCAMERA_EXTENSION Camera,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length);

VOID
FrameEnd(
    _In_ PCAMERA_EXTENSION Camera);

NTSTATUS
StreamStart(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PFILE_OBJECT FileObject,
    _Inout_ PPAWCAM_START Start);

VOID
StreamStop(
    _In_ PCAMERA_EXTENSION Camera,
    _In_opt_ PFILE_OBJECT FileObject);

NTSTATUS
StreamRead(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PFILE_OBJECT FileObject,
    _Out_writes_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length,
    _Out_ PULONG_PTR Written);

/* What the desktop sees and says */
NTSTATUS
StreamWatch(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PFILE_OBJECT FileObject,
    _Inout_ PPAWCAM_WATCH Watch);

NTSTATUS
StreamAnswer(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PFILE_OBJECT FileObject,
    _In_ PPAWCAM_ANSWER Answer);

VOID
StreamForgetWatcher(
    _In_ PCAMERA_EXTENSION Camera,
    _In_ PFILE_OBJECT FileObject);

/* Before the device goes away: nobody can read any more */
VOID
StreamCleanup(
    _In_ PCAMERA_EXTENSION Camera);

#endif /* _PAWCAM_PRIVATE_H_ */
