/*
 * PROJECT:     PawOS camera library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Finding cameras and reading from them
 */

#include <windows.h>
#include <initguid.h>
#include <camclient.h>
#include <setupapi.h>
#include <stdlib.h>
#include <string.h>

struct _CAM_CLIENT
{
    HANDLE Device;
    HANDLE ReadEvent;
    PAWCAM_INFO Info;
    PAWCAM_FORMAT *Formats;
    BYTE *Buffer;
    ULONG BufferSize;
};

/* setupapi is only loaded when somebody looks for a camera */
typedef HDEVINFO (WINAPI *PFN_GETCLASSDEVS)(const GUID *, PCWSTR, HWND, DWORD);
typedef BOOL (WINAPI *PFN_ENUMINTERFACES)(HDEVINFO, PSP_DEVINFO_DATA, const GUID *, DWORD, PSP_DEVICE_INTERFACE_DATA);
typedef BOOL (WINAPI *PFN_INTERFACEDETAIL)(HDEVINFO, PSP_DEVICE_INTERFACE_DATA, PSP_DEVICE_INTERFACE_DETAIL_DATA_W,
                                           DWORD, PDWORD, PSP_DEVINFO_DATA);
typedef BOOL (WINAPI *PFN_DESTROYLIST)(HDEVINFO);

static DWORD CamControl(HANDLE Device, HANDLE Event, DWORD Code,
                        const void *In, DWORD InSize, void *Out, DWORD OutSize, DWORD *Returned)
{
    OVERLAPPED Overlapped = { 0 };
    HANDLE OwnEvent = NULL;
    DWORD Done = 0, Error = ERROR_SUCCESS;

    if (!Event && !(Event = OwnEvent = CreateEventW(NULL, TRUE, FALSE, NULL)))
        return GetLastError();

    Overlapped.hEvent = Event;

    if (!DeviceIoControl(Device, Code, (void *)In, InSize, Out, OutSize, &Done, &Overlapped))
    {
        Error = GetLastError();
        if (Error == ERROR_IO_PENDING)
            Error = GetOverlappedResult(Device, &Overlapped, &Done, TRUE) ? ERROR_SUCCESS : GetLastError();
    }

    if (OwnEvent)
        CloseHandle(OwnEvent);
    if (Returned)
        *Returned = Done;
    return Error;
}

static DWORD CamOpenDevice(const WCHAR *Path, HANDLE *Device, PAWCAM_INFO *Info)
{
    DWORD Error;

    *Device = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                          OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (*Device == INVALID_HANDLE_VALUE)
        return GetLastError();

    Error = CamControl(*Device, NULL, IOCTL_PAWCAM_GET_INFO, NULL, 0, Info, sizeof(*Info), NULL);
    if (Error == ERROR_SUCCESS && Info->Version != PAWCAM_VERSION)
        Error = ERROR_REVISION_MISMATCH;
    if (Error != ERROR_SUCCESS)
        CloseHandle(*Device);
    return Error;
}

BOOL CamEnum(UINT Index, WCHAR *Path, UINT PathLength, WCHAR *Name, UINT NameLength)
{
    PFN_GETCLASSDEVS GetClassDevs;
    PFN_ENUMINTERFACES EnumInterfaces;
    PFN_INTERFACEDETAIL InterfaceDetail;
    PFN_DESTROYLIST DestroyList;
    union
    {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W Detail;
        BYTE Space[1024];
    } Buffer;
    SP_DEVICE_INTERFACE_DATA Interface;
    BOOL Found = FALSE;
    HMODULE Module;
    HDEVINFO List;

    if (!(Module = LoadLibraryW(L"setupapi.dll")))
        return FALSE;

    GetClassDevs = (PFN_GETCLASSDEVS)GetProcAddress(Module, "SetupDiGetClassDevsW");
    EnumInterfaces = (PFN_ENUMINTERFACES)GetProcAddress(Module, "SetupDiEnumDeviceInterfaces");
    InterfaceDetail = (PFN_INTERFACEDETAIL)GetProcAddress(Module, "SetupDiGetDeviceInterfaceDetailW");
    DestroyList = (PFN_DESTROYLIST)GetProcAddress(Module, "SetupDiDestroyDeviceInfoList");

    if (!GetClassDevs || !EnumInterfaces || !InterfaceDetail || !DestroyList)
        goto Exit;

    List = GetClassDevs(&GUID_DEVINTERFACE_PAWCAM, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (List == INVALID_HANDLE_VALUE)
        goto Exit;

    Interface.cbSize = sizeof(Interface);
    Buffer.Detail.cbSize = sizeof(Buffer.Detail);

    if (EnumInterfaces(List, NULL, &GUID_DEVINTERFACE_PAWCAM, Index, &Interface) &&
        InterfaceDetail(List, &Interface, &Buffer.Detail, sizeof(Buffer), NULL, NULL))
    {
        Found = TRUE;

        if (Path && PathLength)
            lstrcpynW(Path, Buffer.Detail.DevicePath, PathLength);

        if (Name && NameLength)
        {
            PAWCAM_INFO Info;
            HANDLE Device;

            lstrcpynW(Name, L"USB Camera", NameLength);

            if (CamOpenDevice(Buffer.Detail.DevicePath, &Device, &Info) == ERROR_SUCCESS)
            {
                lstrcpynW(Name, Info.Name, NameLength);
                CloseHandle(Device);
            }
        }
    }

    DestroyList(List);

Exit:
    FreeLibrary(Module);
    return Found;
}

DWORD CamOpen(const WCHAR *Path, PCAM_CLIENT *Camera)
{
    PCAM_CLIENT New;
    DWORD Error;
    ULONG i;

    *Camera = NULL;

    if (!(New = calloc(1, sizeof(*New))))
        return ERROR_NOT_ENOUGH_MEMORY;

    if ((Error = CamOpenDevice(Path, &New->Device, &New->Info)) != ERROR_SUCCESS)
    {
        free(New);
        return Error;
    }

    New->ReadEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    New->Formats = calloc(New->Info.FormatCount, sizeof(*New->Formats));
    if (!New->ReadEvent || !New->Formats)
    {
        CamClose(New);
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    for (i = 0; i < New->Info.FormatCount; i++)
    {
        Error = CamControl(New->Device, NULL, IOCTL_PAWCAM_GET_FORMAT, &i, sizeof(i),
                           &New->Formats[i], sizeof(New->Formats[i]), NULL);
        if (Error != ERROR_SUCCESS)
        {
            CamClose(New);
            return Error;
        }
    }

    *Camera = New;
    return ERROR_SUCCESS;
}

VOID CamClose(PCAM_CLIENT Camera)
{
    if (!Camera)
        return;

    CloseHandle(Camera->Device);
    if (Camera->ReadEvent)
        CloseHandle(Camera->ReadEvent);
    free(Camera->Formats);
    free(Camera->Buffer);
    free(Camera);
}

UINT CamFormatCount(PCAM_CLIENT Camera)
{
    return Camera->Info.FormatCount;
}

const PAWCAM_FORMAT *CamFormat(PCAM_CLIENT Camera, UINT Index)
{
    return Index < Camera->Info.FormatCount ? &Camera->Formats[Index] : NULL;
}

const WCHAR *CamName(PCAM_CLIENT Camera)
{
    return Camera->Info.Name;
}

DWORD CamStart(PCAM_CLIENT Camera, UINT Format, ULONG Interval)
{
    PAWCAM_START Start = { 0 };
    DWORD Error;
    BYTE *Buffer;

    Start.Format = Format;
    Start.Interval = Interval;

    Error = CamControl(Camera->Device, NULL, IOCTL_PAWCAM_START, &Start, sizeof(Start),
                       &Start, sizeof(Start), NULL);
    if (Error != ERROR_SUCCESS)
        return Error;

    if (Start.MaxFrameSize + sizeof(PAWCAM_FRAME) > Camera->BufferSize)
    {
        if (!(Buffer = realloc(Camera->Buffer, Start.MaxFrameSize + sizeof(PAWCAM_FRAME))))
        {
            CamStop(Camera);
            return ERROR_NOT_ENOUGH_MEMORY;
        }

        Camera->Buffer = Buffer;
        Camera->BufferSize = Start.MaxFrameSize + sizeof(PAWCAM_FRAME);
    }

    return ERROR_SUCCESS;
}

VOID CamStop(PCAM_CLIENT Camera)
{
    CamControl(Camera->Device, NULL, IOCTL_PAWCAM_STOP, NULL, 0, NULL, 0, NULL);
}

DWORD CamRead(PCAM_CLIENT Camera, const BYTE **Data, PAWCAM_FRAME *Frame)
{
    DWORD Error, Returned;

    if (!Camera->Buffer)
        return ERROR_NOT_READY;

    Error = CamControl(Camera->Device, Camera->ReadEvent, IOCTL_PAWCAM_READ_FRAME, NULL, 0,
                       Camera->Buffer, Camera->BufferSize, &Returned);
    if (Error != ERROR_SUCCESS)
        return Error;

    if (Returned < sizeof(*Frame))
        return ERROR_INVALID_DATA;

    memcpy(Frame, Camera->Buffer, sizeof(*Frame));
    if (Frame->Size > Returned - sizeof(*Frame))
        return ERROR_INVALID_DATA;

    *Data = Camera->Buffer + sizeof(*Frame);
    return ERROR_SUCCESS;
}

DWORD CamGetProperty(PCAM_CLIENT Camera, ULONG Number, PAWCAM_PROPERTY *Property)
{
    return CamControl(Camera->Device, NULL, IOCTL_PAWCAM_GET_PROPERTY, &Number, sizeof(Number),
                      Property, sizeof(*Property), NULL);
}

DWORD CamSetProperty(PCAM_CLIENT Camera, ULONG Number, LONG Value, ULONG Flags)
{
    PAWCAM_PROPERTY Property = { 0 };

    Property.Property = Number;
    Property.Value = Value;
    Property.Flags = Flags;
    return CamControl(Camera->Device, NULL, IOCTL_PAWCAM_SET_PROPERTY, &Property, sizeof(Property),
                      NULL, 0, NULL);
}
