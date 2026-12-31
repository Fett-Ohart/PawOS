/*
 * PROJECT:     PawOS camera library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     What DirectShow, Media Foundation and avicap32 share: finding
 *              cameras, reading pictures, and turning them into plain colors
 */

#pragma once

#include <windef.h>
#include <winbase.h>
#include <winioctl.h>
#include <drivers/pawcam.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _CAM_CLIENT CAM_CLIENT, *PCAM_CLIENT;

/* The camera with that number. FALSE: there are no more. */
BOOL CamEnum(UINT Index, WCHAR *Path, UINT PathLength, WCHAR *Name, UINT NameLength);

/* All of these return ERROR_SUCCESS or a Windows error */
DWORD CamOpen(const WCHAR *Path, PCAM_CLIENT *Camera);
VOID CamClose(PCAM_CLIENT Camera);

UINT CamFormatCount(PCAM_CLIENT Camera);
const PAWCAM_FORMAT *CamFormat(PCAM_CLIENT Camera, UINT Index);
const WCHAR *CamName(PCAM_CLIENT Camera);

/* Interval 0: the camera's choice. ERROR_BUSY: another program has it.
 * ERROR_ACCESS_DENIED: the user doesn't want this program to see. */
DWORD CamStart(PCAM_CLIENT Camera, UINT Format, ULONG Interval);
VOID CamStop(PCAM_CLIENT Camera);

/* The next picture as the camera sends it. *Data stays valid until the next
 * call. Waits up to a second (ERROR_SEM_TIMEOUT). CamStop from another thread
 * ends the wait. */
DWORD CamRead(PCAM_CLIENT Camera, const BYTE **Data, PAWCAM_FRAME *Frame);

DWORD CamGetProperty(PCAM_CLIENT Camera, ULONG Number, PAWCAM_PROPERTY *Property);
DWORD CamSetProperty(PCAM_CLIENT Camera, ULONG Number, LONG Value, ULONG Flags);

/* Conversion. Stride is negative for pictures that start at the bottom. */
BOOL CamCanConvert(const PAWCAM_FORMAT *Format);
BOOL CamToBgr(const PAWCAM_FORMAT *Format, const BYTE *Data, UINT Size,
              BYTE *Bits, LONG Stride, UINT BytesPerPixel);
/* Luma, then pairs of U and V at half the size */
BOOL CamToNv12(const PAWCAM_FORMAT *Format, const BYTE *Data, UINT Size,
               BYTE *Luma, LONG LumaStride, BYTE *Chroma, LONG ChromaStride);

#ifdef __cplusplus
}
#endif
