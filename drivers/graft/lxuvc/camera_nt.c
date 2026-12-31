/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Linux's cameras behind PawOS's camera door: door.c and stream.c of drivers/usb/pawcam ask the
 *              user and hand out the pictures, this file fetches them from Linux's driver
 */

#include <pawcam.h>
#include <stdio.h>
#include <graft/host_camera.h>
#include <graft/usb_door.h>

typedef struct _LINUX_CAMERA
{
    CAMERA_EXTENSION Camera;    /* first */
    void *Linux;
    BOOLEAN IsOn;
} LINUX_CAMERA, *PLINUX_CAMERA;

static PLINUX_CAMERA Own(PCAMERA_EXTENSION Camera) { return (PLINUX_CAMERA)Camera; }

static NTSTATUS FromLinux(int Error)
{
    switch (-Error)
    {
        case 0:  return STATUS_SUCCESS;
        case 2:  return STATUS_NOT_FOUND;               /* ENOENT */
        case 12: return STATUS_INSUFFICIENT_RESOURCES;  /* ENOMEM */
        case 16: return STATUS_DEVICE_BUSY;             /* EBUSY */
        case 19:                                        /* ENODEV */
        case 108: return STATUS_DEVICE_NOT_CONNECTED;   /* ESHUTDOWN */
        case 22: return STATUS_INVALID_PARAMETER;       /* EINVAL */
        case 34: return STATUS_INVALID_PARAMETER;       /* ERANGE */
    }
    return STATUS_IO_DEVICE_ERROR;
}

/* What usb/usb_glue.c wants *************************************************/

NTSTATUS UsbDoorCreate(PDEVICE_OBJECT Bus, PVOID *Door)
{
    PLINUX_CAMERA Own = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Own), PAWCAM_TAG);
    NTSTATUS Status;

    if (!Own) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Own, sizeof(*Own));
    Own->Camera.Pdo = Bus;
    DoorInitialize(&Own->Camera);
    Status = IoRegisterDeviceInterface(Bus, &GUID_DEVINTERFACE_PAWCAM, NULL, &Own->Camera.LinkName);
    if (!NT_SUCCESS(Status)) { ExFreePoolWithTag(Own, PAWCAM_TAG); return Status; }
    *Door = Own;
    return STATUS_SUCCESS;
}

static NTSTATUS ReadFormats(PLINUX_CAMERA Own)
{
    PCAMERA_EXTENSION Camera = &Own->Camera;
    struct host_cam_format f;
    ULONG Count = 0, i, k;

    while (Count < 200 && !kpi_cam_format(Own->Linux, Count, &f)) Count++;
    if (!Count) return STATUS_NOT_SUPPORTED;
    if (Camera->Formats) ExFreePoolWithTag(Camera->Formats, PAWCAM_TAG);
    Camera->Formats = ExAllocatePoolWithTag(NonPagedPool, Count * sizeof(CAMERA_FORMAT), PAWCAM_TAG);
    if (!Camera->Formats) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Camera->Formats, Count * sizeof(CAMERA_FORMAT));
    for (i = 0; i < Count; i++)
    {
        PPAWCAM_FORMAT p = &Camera->Formats[i].Public;
        if (kpi_cam_format(Own->Linux, i, &f)) return STATUS_DEVICE_NOT_CONNECTED;
        p->FourCC = f.fourcc;
        p->BitCount = f.bits;
        p->Width = f.width;
        p->Height = f.height;
        p->MaxFrameSize = f.size;
        p->DefaultInterval = f.interval_default;
        p->IntervalCount = f.intervals;
        for (k = 0; k < PAWCAM_MAX_INTERVALS; k++) p->Interval[k] = f.interval[k];
    }
    Camera->FormatCount = Count;
    return STATUS_SUCCESS;
}

NTSTATUS UsbDoorOpen(PVOID Door, void *Dev)
{
    PLINUX_CAMERA Own = Door;
    PCAMERA_EXTENSION Camera = &Own->Camera;
    char Name[128] = "";
    ULONG Bytes;
    NTSTATUS Status;

    if (Own->Linux) kpi_cam_forget(Own->Linux);
    Own->Linux = kpi_cam_find(Dev, Name, sizeof(Name), &Camera->Info.VendorId, &Camera->Info.ProductId);
    if (!Own->Linux) { DbgPrint("lxuvc: Linux finds no camera in there\n"); return STATUS_NOT_SUPPORTED; }
    Status = ReadFormats(Own);
    if (!NT_SUCCESS(Status)) return Status;
    Camera->Info.Version = PAWCAM_VERSION;
    Camera->Info.FormatCount = Camera->FormatCount;
    RtlZeroMemory(Camera->Info.Name, sizeof(Camera->Info.Name));
    RtlUTF8ToUnicodeN(Camera->Info.Name, sizeof(Camera->Info.Name) - sizeof(WCHAR), &Bytes, Name, (ULONG)strlen(Name));
    DbgPrint("lxuvc: %s (%04x:%04x), %lu formats\n", Name, Camera->Info.VendorId, Camera->Info.ProductId, Camera->FormatCount);
    Camera->IsGone = FALSE;
    return DoorOpen(Camera);
}

void UsbDoorShut(PVOID Door)
{
    PLINUX_CAMERA Own = Door;
    Own->Camera.IsGone = TRUE;
    DoorShut(&Own->Camera);
    KeSetEvent(&Own->Camera.FrameEvent, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&Own->Camera.WatchEvent, IO_NO_INCREMENT, FALSE);
}

void UsbDoorFree(PVOID Door)
{
    PLINUX_CAMERA Own = Door;
    PCAMERA_EXTENSION Camera = &Own->Camera;

    if (NT_SUCCESS(IoAcquireRemoveLock(&Camera->RemoveLock, Own))) IoReleaseRemoveLockAndWait(&Camera->RemoveLock, Own);
    StreamCleanup(Camera);
    if (Own->Linux) kpi_cam_forget(Own->Linux);
    RtlFreeUnicodeString(&Camera->LinkName);
    if (Camera->Formats) ExFreePoolWithTag(Camera->Formats, PAWCAM_TAG);
    ExFreePoolWithTag(Own, PAWCAM_TAG);
}

NTSTATUS UsbDoorDispatch(PVOID Door, PIRP Irp) { return DoorDispatch(&((PLINUX_CAMERA)Door)->Camera, Irp); }

/* What stream.c and door.c want *********************************************/

NTSTATUS SourcePrepare(PCAMERA_EXTENSION Camera, PULONG Interval)
{
    /* Linux's driver asks the camera and turns it on in one go. stream.c isn't ready for pictures yet,
     * and drops them until it is */
    int Error = kpi_cam_start(Own(Camera)->Linux, (int)(Camera->Format - Camera->Formats), (h_u32 *)Interval, Camera);
    return FromLinux(Error);
}
NTSTATUS SourceGo(PCAMERA_EXTENSION Camera) { return STATUS_SUCCESS; }
VOID SourceStop(PCAMERA_EXTENSION Camera) { kpi_cam_stop(Own(Camera)->Linux); }
VOID SourceFree(PCAMERA_EXTENSION Camera) { }

BORDER void host_cam_picture(void *Door, const void *Data, h_u32 Size)
{
    PCAMERA_EXTENSION Camera = Door;
    KIRQL Irql;

    KeAcquireSpinLock(&Camera->StreamLock, &Irql);
    if (Camera->IsStreaming)
    {
        FrameBegin(Camera);
        if (Data) FrameAppend(Camera, Data, Size);
        FrameEnd(Camera); /* gives an empty or wrong one back by itself */
    }
    KeReleaseSpinLock(&Camera->StreamLock, Irql);
}

NTSTATUS SourceGetProperty(PCAMERA_EXTENSION Camera, PPAWCAM_PROPERTY Property)
{
    struct host_cam_property p = { Property->Property };
    int Error = kpi_cam_get(Own(Camera)->Linux, &p);

    if (Error) return FromLinux(Error);
    Property->Value = p.value;
    Property->Minimum = p.minimum;
    Property->Maximum = p.maximum;
    Property->Step = p.step;
    Property->Default = p.normal;
    Property->Flags = p.flags;
    Property->Capabilities = p.can;
    return STATUS_SUCCESS;
}

NTSTATUS SourceSetProperty(PCAMERA_EXTENSION Camera, PPAWCAM_PROPERTY Property)
{
    struct host_cam_property p = { Property->Property, Property->Value };
    p.flags = Property->Flags;
    return FromLinux(kpi_cam_set(Own(Camera)->Linux, &p));
}
