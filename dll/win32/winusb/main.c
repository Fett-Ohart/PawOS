/*
 * PROJECT:     PawOS USB access for programs
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     winusb.dll: lets a program talk to the USB device behind a handle of winusb.sys
 */

#include <stdarg.h>

#include <windef.h>
#include <winbase.h>
#include <winioctl.h>
#include <winusb.h>
#include <winusbprv.h>

#define ENDPOINTS 32                    /* 16 numbers, both directions */
#define SLOT(Id) (((Id) & 15) | ((Id) >> 3 & 16))
#define DEFAULT_CONTROL_TIMEOUT 5000

typedef struct
{
    ULONG Policy[RESET_PIPE_ON_RESUME + 1];
    PUCHAR Rest;                        /* read from the device, not yet asked for */
    ULONG RestStart, RestLength;
} PIPE;

/* What all handles of one opened device share */
typedef struct
{
    LONG References;
    HANDLE File;
    CRITICAL_SECTION Lock;
    ULONG AutoSuspend, SuspendDelay;
    PIPE Pipes[ENDPOINTS];
    ULONG Length;                       /* of the configuration */
    USB_DEVICE_DESCRIPTOR Device;
    UCHAR Alternate[256];
    USB_CONFIGURATION_DESCRIPTOR Config;
} SHARED;

typedef struct
{
    ULONG Magic;
    SHARED *Shared;
    UCHAR Number;
} INTERFACE;

#define MAGIC 0x42535557

static BOOL Fail(DWORD Error)
{
    SetLastError(Error);
    return FALSE;
}

static INTERFACE *Get(WINUSB_INTERFACE_HANDLE Handle)
{
    INTERFACE *Interface = Handle;

    if (Interface && Interface != INVALID_HANDLE_VALUE && Interface->Magic == MAGIC) return Interface;
    SetLastError(ERROR_INVALID_HANDLE);
    return NULL;
}

/* One request to the driver, waiting for the end. Works for handles opened with and without
 * FILE_FLAG_OVERLAPPED. Timeout 0: wait forever. */
static BOOL Ask(SHARED *Shared, DWORD Code, WU_REQUEST *Request, PVOID Data, ULONG Length, PULONG Done, ULONG Timeout)
{
    OVERLAPPED Overlapped = { 0 };
    DWORD Bytes = 0, Error = ERROR_SUCCESS;
    BOOL TimedOut = FALSE;

    if (Done) *Done = 0;
    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Overlapped.hEvent) return FALSE;
    if (!DeviceIoControl(Shared->File, Code, Request, Request ? sizeof(*Request) : 0, Data, Length, &Bytes, &Overlapped))
    {
        Error = GetLastError();
        if (Error == ERROR_IO_PENDING)
        {
            if (WaitForSingleObject(Overlapped.hEvent, Timeout ? Timeout : INFINITE) != WAIT_OBJECT_0)
            {
                TimedOut = TRUE;
                CancelIoEx(Shared->File, &Overlapped);
            }
            /* also after cancelling: the buffer is in use until the request has ended */
            Error = GetOverlappedResult(Shared->File, &Overlapped, &Bytes, TRUE) ? ERROR_SUCCESS : GetLastError();
            if (Error && TimedOut) Error = ERROR_SEM_TIMEOUT;
        }
    }
    CloseHandle(Overlapped.hEvent);
    if (Done) *Done = Bytes;
    SetLastError(Error);
    return !Error;
}

/* The program brought its own OVERLAPPED: the request goes straight through */
static BOOL AskAsync(SHARED *Shared, DWORD Code, WU_REQUEST *Request, PVOID Data, ULONG Length, PULONG Done, LPOVERLAPPED Overlapped)
{
    DWORD Bytes = 0;
    BOOL Ok = DeviceIoControl(Shared->File, Code, Request, sizeof(*Request), Data, Length, &Bytes, Overlapped);

    if (Done) *Done = Bytes;
    return Ok;
}

PUSB_COMMON_DESCRIPTOR WINAPI WinUsb_ParseDescriptors(PVOID Buffer, ULONG Length, PVOID Start, LONG Type)
{
    PUCHAR p = Start, End = (PUCHAR)Buffer + Length;

    if (p < (PUCHAR)Buffer) return NULL;
    while (p + sizeof(USB_COMMON_DESCRIPTOR) <= End)
    {
        PUSB_COMMON_DESCRIPTOR Common = (PVOID)p;
        if (Common->bLength < sizeof(*Common) || p + Common->bLength > End) break;
        if (Common->bDescriptorType == Type) return Common;
        p += Common->bLength;
    }
    return NULL;
}

PUSB_INTERFACE_DESCRIPTOR WINAPI WinUsb_ParseConfigurationDescriptor(PUSB_CONFIGURATION_DESCRIPTOR Config, PVOID Start,
    LONG Number, LONG Alternate, LONG Class, LONG SubClass, LONG Protocol)
{
    PVOID p = Start;

    for (;;)
    {
        PUSB_INTERFACE_DESCRIPTOR Desc = (PVOID)WinUsb_ParseDescriptors(Config, Config->wTotalLength, p, USB_INTERFACE_DESCRIPTOR_TYPE);
        if (!Desc) return NULL;
        if (Desc->bLength >= sizeof(*Desc) &&
            (Number == -1 || Number == Desc->bInterfaceNumber) && (Alternate == -1 || Alternate == Desc->bAlternateSetting) &&
            (Class == -1 || Class == Desc->bInterfaceClass) && (SubClass == -1 || SubClass == Desc->bInterfaceSubClass) &&
            (Protocol == -1 || Protocol == Desc->bInterfaceProtocol)) return Desc;
        p = (PUCHAR)Desc + Desc->bLength;
    }
}

/* Endpoint number Index of an interface, or the one with the address Id if Index is -1 */
static PUSB_ENDPOINT_DESCRIPTOR FindEndpoint(INTERFACE *Interface, UCHAR Alternate, LONG Index, UCHAR Id)
{
    PUSB_CONFIGURATION_DESCRIPTOR Config = &Interface->Shared->Config;
    PUSB_INTERFACE_DESCRIPTOR Desc = WinUsb_ParseConfigurationDescriptor(Config, Config, Interface->Number, Alternate, -1, -1, -1);
    PUCHAR p, End = (PUCHAR)Config + Config->wTotalLength;
    LONG n = 0;

    if (!Desc) return NULL;
    for (p = (PUCHAR)Desc + Desc->bLength; p + 2 <= End && p[0] >= 2 && p + p[0] <= End && p[1] != USB_INTERFACE_DESCRIPTOR_TYPE; p += p[0])
    {
        PUSB_ENDPOINT_DESCRIPTOR Endpoint = (PVOID)p;
        if (p[1] != USB_ENDPOINT_DESCRIPTOR_TYPE || p[0] < sizeof(*Endpoint)) continue;
        if (Index == -1 ? Endpoint->bEndpointAddress == Id : n == Index) return Endpoint;
        n++;
    }
    return NULL;
}

static PIPE *FindPipe(INTERFACE *Interface, UCHAR Id, PULONG PacketSize)
{
    PUSB_ENDPOINT_DESCRIPTOR Endpoint = FindEndpoint(Interface, Interface->Shared->Alternate[Interface->Number], -1, Id);

    if (!Endpoint)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if (PacketSize) *PacketSize = Endpoint->wMaxPacketSize & 0x7FF ? Endpoint->wMaxPacketSize & 0x7FF : 1;
    return &Interface->Shared->Pipes[SLOT(Id)];
}

BOOL WINAPI WinUsb_Initialize(HANDLE Device, PWINUSB_INTERFACE_HANDLE Handle)
{
    ULONG i, Size = sizeof(USB_DEVICE_DESCRIPTOR) + 65535, Done;
    PUSB_INTERFACE_DESCRIPTOR First;
    INTERFACE *Interface;
    SHARED Asking, *Shared;
    PUCHAR Data;

    if (!Handle) return Fail(ERROR_INVALID_PARAMETER);
    *Handle = NULL;
    if (!Device || Device == INVALID_HANDLE_VALUE) return Fail(ERROR_INVALID_HANDLE);
    Data = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Data) return Fail(ERROR_NOT_ENOUGH_MEMORY);
    Asking.File = Device;
    if (!Ask(&Asking, IOCTL_WU_DESCRIPTORS, NULL, Data, Size, &Done, 0))
    {
        HeapFree(GetProcessHeap(), 0, Data);
        return FALSE;
    }
    Shared = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Shared) + Done);
    Interface = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Interface));
    if (!Shared || !Interface || Done < sizeof(Shared->Device) + sizeof(Shared->Config))
    {
        if (Shared) HeapFree(GetProcessHeap(), 0, Shared);
        if (Interface) HeapFree(GetProcessHeap(), 0, Interface);
        HeapFree(GetProcessHeap(), 0, Data);
        return Fail(ERROR_NOT_ENOUGH_MEMORY);
    }
    memcpy(&Shared->Device, Data, sizeof(Shared->Device));
    memcpy(&Shared->Config, Data + sizeof(Shared->Device), Done - sizeof(Shared->Device));
    HeapFree(GetProcessHeap(), 0, Data);
    Shared->Config.wTotalLength = (USHORT)(Done - sizeof(Shared->Device));
    First = WinUsb_ParseConfigurationDescriptor(&Shared->Config, &Shared->Config, -1, -1, -1, -1, -1);
    if (!First)
    {
        HeapFree(GetProcessHeap(), 0, Shared);
        HeapFree(GetProcessHeap(), 0, Interface);
        return Fail(ERROR_BAD_DEVICE);
    }
    Shared->References = 1;
    Shared->File = Device;
    Shared->AutoSuspend = TRUE;
    Shared->SuspendDelay = 5000;
    InitializeCriticalSection(&Shared->Lock);
    for (i = 0; i < ENDPOINTS; i++)
    {
        Shared->Pipes[i].Policy[ALLOW_PARTIAL_READS] = TRUE;
        Shared->Pipes[i].Policy[MAXIMUM_TRANSFER_SIZE] = WU_MAX_REQUEST;
    }
    Shared->Pipes[0].Policy[PIPE_TRANSFER_TIMEOUT] = DEFAULT_CONTROL_TIMEOUT;
    Interface->Magic = MAGIC;
    Interface->Shared = Shared;
    Interface->Number = First->bInterfaceNumber;
    *Handle = Interface;
    return TRUE;
}

BOOL WINAPI WinUsb_Free(WINUSB_INTERFACE_HANDLE Handle)
{
    INTERFACE *Interface = Get(Handle);
    SHARED *Shared;
    ULONG i;

    if (!Interface) return FALSE;
    Shared = Interface->Shared;
    Interface->Magic = 0;
    HeapFree(GetProcessHeap(), 0, Interface);
    if (InterlockedDecrement(&Shared->References)) return TRUE;
    for (i = 0; i < ENDPOINTS; i++) if (Shared->Pipes[i].Rest) HeapFree(GetProcessHeap(), 0, Shared->Pipes[i].Rest);
    DeleteCriticalSection(&Shared->Lock);
    HeapFree(GetProcessHeap(), 0, Shared);
    return TRUE;
}

BOOL WINAPI WinUsb_GetAssociatedInterface(WINUSB_INTERFACE_HANDLE Handle, UCHAR Index, PWINUSB_INTERFACE_HANDLE Associated)
{
    INTERFACE *Interface = Get(Handle), *New;
    PUSB_INTERFACE_DESCRIPTOR Desc;
    PUSB_CONFIGURATION_DESCRIPTOR Config;
    PVOID p;
    LONG n = -1;

    if (!Interface) return FALSE;
    if (!Associated) return Fail(ERROR_INVALID_PARAMETER);
    *Associated = NULL;
    Config = &Interface->Shared->Config;
    /* Index 0 is the interface after the first one */
    for (p = Config; (Desc = WinUsb_ParseConfigurationDescriptor(Config, p, -1, 0, -1, -1, -1)); p = (PUCHAR)Desc + Desc->bLength)
        if (n++ == Index) break;
    if (!Desc) return Fail(ERROR_NO_MORE_ITEMS);
    New = HeapAlloc(GetProcessHeap(), 0, sizeof(*New));
    if (!New) return Fail(ERROR_NOT_ENOUGH_MEMORY);
    *New = *Interface;
    New->Number = Desc->bInterfaceNumber;
    InterlockedIncrement(&New->Shared->References);
    *Associated = New;
    return TRUE;
}

BOOL WINAPI WinUsb_GetDescriptor(WINUSB_INTERFACE_HANDLE Handle, UCHAR Type, UCHAR Index, USHORT Language, PUCHAR Buffer, ULONG Length, PULONG Done)
{
    INTERFACE *Interface = Get(Handle);
    WINUSB_SETUP_PACKET Setup = { 0x80, USB_REQUEST_GET_DESCRIPTOR, (USHORT)(Type << 8 | Index), Language, 0 };
    const void *Known = NULL;
    ULONG Size = 0;

    if (!Interface) return FALSE;
    if (!Done || (!Buffer && Length)) return Fail(ERROR_INVALID_PARAMETER);
    /* a part of a composite device sees its own configuration, not the whole device's */
    if (Type == USB_DEVICE_DESCRIPTOR_TYPE) Known = &Interface->Shared->Device, Size = sizeof(USB_DEVICE_DESCRIPTOR);
    else if (Type == USB_CONFIGURATION_DESCRIPTOR_TYPE && !Index) Known = &Interface->Shared->Config, Size = Interface->Shared->Config.wTotalLength;
    if (Known)
    {
        *Done = min(Length, Size);
        memcpy(Buffer, Known, *Done);
        return TRUE;
    }
    return WinUsb_ControlTransfer(Handle, Setup, Buffer, min(Length, 0xFFFF), Done, NULL);
}

BOOL WINAPI WinUsb_QueryInterfaceSettings(WINUSB_INTERFACE_HANDLE Handle, UCHAR Alternate, PUSB_INTERFACE_DESCRIPTOR Out)
{
    INTERFACE *Interface = Get(Handle);
    PUSB_INTERFACE_DESCRIPTOR Desc;

    if (!Interface) return FALSE;
    if (!Out) return Fail(ERROR_INVALID_PARAMETER);
    Desc = WinUsb_ParseConfigurationDescriptor(&Interface->Shared->Config, &Interface->Shared->Config, Interface->Number, Alternate, -1, -1, -1);
    if (!Desc) return Fail(ERROR_NO_MORE_ITEMS);
    memcpy(Out, Desc, sizeof(*Out));
    return TRUE;
}

BOOL WINAPI WinUsb_QueryDeviceInformation(WINUSB_INTERFACE_HANDLE Handle, ULONG What, PULONG Length, PVOID Buffer)
{
    INTERFACE *Interface = Get(Handle);
    ULONG Speed;

    if (!Interface) return FALSE;
    if (!Length || !Buffer || What != DEVICE_SPEED) return Fail(ERROR_INVALID_PARAMETER);
    if (*Length < 1) return Fail(ERROR_INSUFFICIENT_BUFFER);
    if (!Ask(Interface->Shared, IOCTL_WU_SPEED, NULL, &Speed, sizeof(Speed), NULL, 0)) return FALSE;
    *(PUCHAR)Buffer = (UCHAR)Speed;
    *Length = 1;
    return TRUE;
}

BOOL WINAPI WinUsb_GetCurrentAlternateSetting(WINUSB_INTERFACE_HANDLE Handle, PUCHAR Alternate)
{
    INTERFACE *Interface = Get(Handle);

    if (!Interface) return FALSE;
    if (!Alternate) return Fail(ERROR_INVALID_PARAMETER);
    *Alternate = Interface->Shared->Alternate[Interface->Number];
    return TRUE;
}

BOOL WINAPI WinUsb_SetCurrentAlternateSetting(WINUSB_INTERFACE_HANDLE Handle, UCHAR Alternate)
{
    INTERFACE *Interface = Get(Handle);
    WU_REQUEST Request = { { 0 } };
    BOOL Ok;

    if (!Interface) return FALSE;
    if (!WinUsb_ParseConfigurationDescriptor(&Interface->Shared->Config, &Interface->Shared->Config, Interface->Number, Alternate, -1, -1, -1))
        return Fail(ERROR_NO_MORE_ITEMS);
    Request.Interface = Interface->Number;
    Request.Alternate = Alternate;
    EnterCriticalSection(&Interface->Shared->Lock);
    Ok = Ask(Interface->Shared, IOCTL_WU_SELECT_ALT, &Request, NULL, 0, NULL, 0);
    if (Ok) Interface->Shared->Alternate[Interface->Number] = Alternate;
    LeaveCriticalSection(&Interface->Shared->Lock);
    return Ok;
}

BOOL WINAPI WinUsb_QueryPipe(WINUSB_INTERFACE_HANDLE Handle, UCHAR Alternate, UCHAR Index, PWINUSB_PIPE_INFORMATION Info)
{
    INTERFACE *Interface = Get(Handle);
    PUSB_ENDPOINT_DESCRIPTOR Endpoint;

    if (!Interface) return FALSE;
    if (!Info) return Fail(ERROR_INVALID_PARAMETER);
    Endpoint = FindEndpoint(Interface, Alternate, Index, 0);
    if (!Endpoint) return Fail(ERROR_NO_MORE_ITEMS);
    Info->PipeType = Endpoint->bmAttributes & 3;
    Info->PipeId = Endpoint->bEndpointAddress;
    Info->MaximumPacketSize = Endpoint->wMaxPacketSize;
    Info->Interval = Endpoint->bInterval;
    return TRUE;
}

static BOOL PolicySize(ULONG Policy, PULONG Size)
{
    if (Policy < SHORT_PACKET_TERMINATE || Policy > RESET_PIPE_ON_RESUME) return FALSE;
    *Size = Policy == PIPE_TRANSFER_TIMEOUT || Policy == MAXIMUM_TRANSFER_SIZE ? sizeof(ULONG) : sizeof(UCHAR);
    return TRUE;
}

static BOOL GetValue(ULONG Value, ULONG Size, PULONG Length, PVOID Buffer)
{
    if (!Length || !Buffer) return Fail(ERROR_INVALID_PARAMETER);
    if (*Length < Size) return Fail(ERROR_INSUFFICIENT_BUFFER);
    if (Size == sizeof(ULONG)) *(ULONG UNALIGNED *)Buffer = Value;
    else *(PUCHAR)Buffer = (UCHAR)Value;
    *Length = Size;
    return TRUE;
}

BOOL WINAPI WinUsb_GetPipePolicy(WINUSB_INTERFACE_HANDLE Handle, UCHAR Id, ULONG Policy, PULONG Length, PVOID Buffer)
{
    INTERFACE *Interface = Get(Handle);
    ULONG Size;
    PIPE *Pipe;

    if (!Interface) return FALSE;
    if (!PolicySize(Policy, &Size)) return Fail(ERROR_INVALID_PARAMETER);
    Pipe = Id ? FindPipe(Interface, Id, NULL) : &Interface->Shared->Pipes[0];
    return Pipe && GetValue(Pipe->Policy[Policy], Size, Length, Buffer);
}

BOOL WINAPI WinUsb_SetPipePolicy(WINUSB_INTERFACE_HANDLE Handle, UCHAR Id, ULONG Policy, ULONG Length, PVOID Buffer)
{
    INTERFACE *Interface = Get(Handle);
    ULONG Size;
    PIPE *Pipe;

    if (!Interface) return FALSE;
    if (!PolicySize(Policy, &Size) || Policy == MAXIMUM_TRANSFER_SIZE || !Buffer || Length < Size) return Fail(ERROR_INVALID_PARAMETER);
    Pipe = Id ? FindPipe(Interface, Id, NULL) : &Interface->Shared->Pipes[0];
    if (!Pipe) return FALSE;
    Pipe->Policy[Policy] = Size == sizeof(ULONG) ? *(ULONG UNALIGNED *)Buffer : !!*(PUCHAR)Buffer;
    return TRUE;
}

/* Kept for the program to read back; the device stays awake */
BOOL WINAPI WinUsb_GetPowerPolicy(WINUSB_INTERFACE_HANDLE Handle, ULONG Policy, PULONG Length, PVOID Buffer)
{
    INTERFACE *Interface = Get(Handle);

    if (!Interface) return FALSE;
    if (Policy == AUTO_SUSPEND) return GetValue(Interface->Shared->AutoSuspend, sizeof(UCHAR), Length, Buffer);
    if (Policy == SUSPEND_DELAY) return GetValue(Interface->Shared->SuspendDelay, sizeof(ULONG), Length, Buffer);
    return Fail(ERROR_INVALID_PARAMETER);
}

BOOL WINAPI WinUsb_SetPowerPolicy(WINUSB_INTERFACE_HANDLE Handle, ULONG Policy, ULONG Length, PVOID Buffer)
{
    INTERFACE *Interface = Get(Handle);

    if (!Interface) return FALSE;
    if (Buffer && Policy == AUTO_SUSPEND && Length >= sizeof(UCHAR)) Interface->Shared->AutoSuspend = !!*(PUCHAR)Buffer;
    else if (Buffer && Policy == SUSPEND_DELAY && Length >= sizeof(ULONG)) Interface->Shared->SuspendDelay = *(ULONG UNALIGNED *)Buffer;
    else return Fail(ERROR_INVALID_PARAMETER);
    return TRUE;
}

BOOL WINAPI WinUsb_ControlTransfer(WINUSB_INTERFACE_HANDLE Handle, WINUSB_SETUP_PACKET Setup, PUCHAR Buffer, ULONG Length, PULONG Done, LPOVERLAPPED Overlapped)
{
    INTERFACE *Interface = Get(Handle);
    DWORD Code = Setup.RequestType & 0x80 && Length ? IOCTL_WU_CONTROL_IN : IOCTL_WU_CONTROL_OUT;
    WU_REQUEST Request = { { 0 } };

    if (!Interface) return FALSE;
    if (Length > 0xFFFF || (Length && !Buffer)) return Fail(ERROR_INVALID_PARAMETER);
    C_ASSERT(sizeof(Setup) == sizeof(Request.Setup));
    memcpy(Request.Setup, &Setup, sizeof(Setup));
    if (Overlapped) return AskAsync(Interface->Shared, Code, &Request, Buffer, Length, Done, Overlapped);
    return Ask(Interface->Shared, Code, &Request, Buffer, Length, Done, Interface->Shared->Pipes[0].Policy[PIPE_TRANSFER_TIMEOUT]);
}

static BOOL PipeCommand(WINUSB_INTERFACE_HANDLE Handle, UCHAR Id, DWORD Code)
{
    INTERFACE *Interface = Get(Handle);
    WU_REQUEST Request = { { 0 } };

    if (!Interface || !FindPipe(Interface, Id, NULL)) return FALSE;
    Request.Pipe = Id;
    return Ask(Interface->Shared, Code, &Request, NULL, 0, NULL, 0);
}

BOOL WINAPI WinUsb_AbortPipe(WINUSB_INTERFACE_HANDLE Handle, UCHAR Id)
{
    return PipeCommand(Handle, Id, IOCTL_WU_ABORT_PIPE);
}

BOOL WINAPI WinUsb_ResetPipe(WINUSB_INTERFACE_HANDLE Handle, UCHAR Id)
{
    return PipeCommand(Handle, Id, IOCTL_WU_RESET_PIPE);
}

BOOL WINAPI WinUsb_FlushPipe(WINUSB_INTERFACE_HANDLE Handle, UCHAR Id)
{
    INTERFACE *Interface = Get(Handle);
    PIPE *Pipe;

    if (!Interface || !(Pipe = FindPipe(Interface, Id, NULL))) return FALSE;
    EnterCriticalSection(&Interface->Shared->Lock);
    Pipe->RestLength = 0;
    LeaveCriticalSection(&Interface->Shared->Lock);
    return TRUE;
}

static BOOL Transfer(INTERFACE *Interface, PIPE *Pipe, UCHAR Id, PUCHAR Buffer, ULONG Length, PULONG Done)
{
    WU_REQUEST Request = { { 0 } };
    DWORD Error;

    Request.Pipe = Id;
    if (Ask(Interface->Shared, Id & 0x80 ? IOCTL_WU_READ : IOCTL_WU_WRITE, &Request, Buffer, Length, Done, Pipe->Policy[PIPE_TRANSFER_TIMEOUT])) return TRUE;
    Error = GetLastError();
    if (Error == ERROR_GEN_FAILURE && Pipe->Policy[AUTO_CLEAR_STALL]) Ask(Interface->Shared, IOCTL_WU_RESET_PIPE, &Request, NULL, 0, NULL, 0);
    return Fail(Error);
}

BOOL WINAPI WinUsb_ReadPipe(WINUSB_INTERFACE_HANDLE Handle, UCHAR Id, PUCHAR Buffer, ULONG Length, PULONG Done, LPOVERLAPPED Overlapped)
{
    INTERFACE *Interface = Get(Handle);
    ULONG Packet, Whole, Part, Got, Total = 0;
    WU_REQUEST Request = { { 0 } };
    BOOL Ok = TRUE;
    PUCHAR Extra;
    PIPE *Pipe;

    if (Done) *Done = 0;
    if (!Interface || !(Pipe = FindPipe(Interface, Id, &Packet))) return FALSE;
    if (!(Id & 0x80) || (Length && !Buffer)) return Fail(ERROR_INVALID_PARAMETER);
    if (Overlapped)
    {
        if (Length > WU_MAX_REQUEST) return Fail(ERROR_INVALID_PARAMETER);
        Request.Pipe = Id;
        return AskAsync(Interface->Shared, IOCTL_WU_READ, &Request, Buffer, Length, Done, Overlapped);
    }

    /* what the last read left over */
    EnterCriticalSection(&Interface->Shared->Lock);
    if (Pipe->RestLength && Length)
    {
        Total = min(Length, Pipe->RestLength);
        memcpy(Buffer, Pipe->Rest + Pipe->RestStart, Total);
        Pipe->RestStart += Total;
        Pipe->RestLength -= Total;
    }
    LeaveCriticalSection(&Interface->Shared->Lock);
    if (Total)
    {
        /* the packet it came from may have been the last one, so don't wait for more */
        if (Done) *Done = Total;
        return TRUE;
    }

    /* A device sends whole packets, so whole packets have to fit */
    do
    {
        Whole = min(Length - Total, WU_MAX_REQUEST);
        Whole -= Whole % Packet;
        if (!Whole && Total < Length) break;
        Ok = Transfer(Interface, Pipe, Id, Buffer + Total, Whole, &Got);
        Total += Got;
        if (!Ok || (Got < Whole && !(Pipe->Policy[IGNORE_SHORT_PACKETS] && Got))) goto Out;
    } while (Total < Length);

    Part = Length - Total;
    if (Part)
    {
        Extra = HeapAlloc(GetProcessHeap(), 0, Packet);
        if (!Extra) return Fail(ERROR_NOT_ENOUGH_MEMORY);
        Ok = Transfer(Interface, Pipe, Id, Extra, Packet, &Got);
        memcpy(Buffer + Total, Extra, min(Got, Part));
        Total += min(Got, Part);
        if (Ok && Got > Part && Pipe->Policy[ALLOW_PARTIAL_READS] && !Pipe->Policy[AUTO_FLUSH])
        {
            EnterCriticalSection(&Interface->Shared->Lock);
            if (Pipe->Rest) HeapFree(GetProcessHeap(), 0, Pipe->Rest);
            Pipe->Rest = Extra;
            Pipe->RestStart = Part;
            Pipe->RestLength = Got - Part;
            LeaveCriticalSection(&Interface->Shared->Lock);
            Extra = NULL;
        }
        else if (Ok && Got > Part && !Pipe->Policy[ALLOW_PARTIAL_READS])
        {
            Ok = FALSE;
            SetLastError(ERROR_MORE_DATA);
        }
        if (Extra)
        {
            DWORD Error = GetLastError();
            HeapFree(GetProcessHeap(), 0, Extra);
            SetLastError(Error);
        }
    }
Out:
    if (Done) *Done = Total;
    return Ok;
}

BOOL WINAPI WinUsb_WritePipe(WINUSB_INTERFACE_HANDLE Handle, UCHAR Id, PUCHAR Buffer, ULONG Length, PULONG Done, LPOVERLAPPED Overlapped)
{
    INTERFACE *Interface = Get(Handle);
    ULONG Packet, Part, Got, Total = 0;
    WU_REQUEST Request = { { 0 } };
    BOOL Ok;
    PIPE *Pipe;

    if (Done) *Done = 0;
    if (!Interface || !(Pipe = FindPipe(Interface, Id, &Packet))) return FALSE;
    if (Id & 0x80 || (Length && !Buffer)) return Fail(ERROR_INVALID_PARAMETER);
    if (Overlapped)
    {
        if (Length > WU_MAX_REQUEST) return Fail(ERROR_INVALID_PARAMETER);
        Request.Pipe = Id;
        return AskAsync(Interface->Shared, IOCTL_WU_WRITE, &Request, Buffer, Length, Done, Overlapped);
    }
    do
    {
        Part = min(Length - Total, WU_MAX_REQUEST);
        Ok = Transfer(Interface, Pipe, Id, Buffer + Total, Part, &Got);
        Total += Got;
    } while (Ok && Got == Part && Total < Length);
    /* an empty packet says "that was all" */
    if (Ok && Length && !(Length % Packet) && Pipe->Policy[SHORT_PACKET_TERMINATE]) Ok = Transfer(Interface, Pipe, Id, NULL, 0, &Got);
    if (Done) *Done = Total;
    return Ok;
}

BOOL WINAPI WinUsb_GetOverlappedResult(WINUSB_INTERFACE_HANDLE Handle, LPOVERLAPPED Overlapped, LPDWORD Done, BOOL Wait)
{
    INTERFACE *Interface = Get(Handle);

    return Interface && GetOverlappedResult(Interface->Shared->File, Overlapped, Done, Wait);
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, LPVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(Instance);
    return TRUE;
}
