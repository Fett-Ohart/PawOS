/*
 * PROJECT:     Test this PC
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What's built in and plugged in, and which driver looks after it. Reads only.
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "pawtest.h"
#include <winsvc.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <psapi.h>
#include <winioctl.h>
#include <usbioctl.h>
#include <hidsdi.h>
#include <mmsystem.h>
#include <xinput.h>

static const GUID UsbHubGuid = { 0xF18A0E88, 0xC30C, 0x11D0, { 0x88, 0x15, 0x00, 0xA0, 0xC9, 0x06, 0xBE, 0xD8 } };

/* One entry of a resource list as the kernel keeps it in the registry, 20 bytes on 64-bit PawOS */
#include <pshpack4.h>
typedef struct _RESOURCE
{
    BYTE Type;
    BYTE Share;
    WORD Flags;
    union
    {
        struct { ULONGLONG Start; DWORD Length; } Range;
        struct { DWORD Level, Vector; ULONG_PTR Affinity; } Interrupt;
        struct { DWORD Start, Length, Reserved; } Bus;
        BYTE Room[8 + sizeof(ULONG_PTR)];
    } u;
} RESOURCE;

typedef struct _RESOURCES
{
    DWORD ListCount;
    DWORD InterfaceType;
    DWORD BusNumber;
    WORD Version;
    WORD Revision;
    DWORD Count;
    RESOURCE Entry[1];
} RESOURCES;
#include <poppack.h>
C_ASSERT(sizeof(RESOURCE) == 12 + sizeof(ULONG_PTR));

static BOOL
ReadResources(PCWSTR Instance, PCWSTR SubKey, PCWSTR Value)
{
    WCHAR Path[512];
    BYTE Buffer[4096];
    DWORD Size = sizeof(Buffer), i;
    const RESOURCES *List = (const RESOURCES *)Buffer;
    ULONGLONG Length;
    HKEY hKey;
    LONG Error;

    _snwprintf(Path, _countof(Path) - 1, L"SYSTEM\\CurrentControlSet\\Enum\\%s\\%s", Instance, SubKey);
    Path[_countof(Path) - 1] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &hKey))
        return FALSE;
    Error = RegQueryValueExW(hKey, Value, NULL, NULL, Buffer, &Size);
    RegCloseKey(hKey);
    if (Error || Size < FIELD_OFFSET(RESOURCES, Entry) || !List->ListCount)
        return FALSE;

    for (i = 0; i < List->Count && FIELD_OFFSET(RESOURCES, Entry[i + 1]) <= Size; ++i)
    {
        const RESOURCE *Entry = &List->Entry[i];

        switch (Entry->Type)
        {
            case 1:
                Out(L"      ports %04I64X, %lu", Entry->u.Range.Start, Entry->u.Range.Length);
                break;
            case 2:
                Out(L"      interrupt %lu, vector %lu%s%s", Entry->u.Interrupt.Level, Entry->u.Interrupt.Vector,
                    Entry->Flags & 1 ? L", edge" : L", level", Entry->Flags & 2 ? L", message" : L"");
                break;
            case 3:
            case 7:
                Length = Entry->u.Range.Length;
                if (Entry->Type == 7)
                    Length <<= Entry->Flags & 0x200 ? 8 : Entry->Flags & 0x400 ? 16 : Entry->Flags & 0x800 ? 32 : 0;
                Out(L"      memory %010I64X, %I64u KB%s%s, flags %04X", Entry->u.Range.Start, Length / 1024,
                    Entry->Flags & 4 ? L", prefetchable" : L"", Entry->u.Range.Start >> 32 ? L", above 4 GB" : L"",
                    Entry->Flags);
                break;
            case 6:
                Out(L"      bus numbers %lu, %lu of them", Entry->u.Bus.Start, Entry->u.Bus.Length);
                break;
            case 5: /* the driver's own notes */
                break;
            default:
                Out(L"      type %u, flags %04X, %08I64X %08lX", Entry->Type, Entry->Flags, Entry->u.Range.Start,
                    Entry->u.Range.Length);
        }
    }
    return TRUE;
}

static void
ShowResources(PCWSTR Instance)
{
    if (!ReadResources(Instance, L"Control", L"AllocConfig") && ReadResources(Instance, L"LogConf", L"BootConfig"))
        Out(L"      (as the firmware left it, nothing assigned by PawOS)");
}

/* Several texts in one, only the first few */
static void
Join(PCWSTR List, PWSTR Text, size_t Size, int Most)
{
    Text[0] = 0;
    for (; *List && Most; List += wcslen(List) + 1, --Most)
    {
        if (wcslen(Text) + wcslen(List) + 4 > Size)
            break;
        if (Text[0])
            wcscat(Text, L" | ");
        wcscat(Text, List);
    }
}

static void
Property(HDEVINFO hList, SP_DEVINFO_DATA *Device, DWORD Which, PWSTR Text, DWORD Letters)
{
    ZeroMemory(Text, Letters * sizeof(WCHAR));
    /* Room for two zeros at the end, whatever the driver's INF wrote */
    SetupDiGetDeviceRegistryPropertyW(hList, Device, Which, NULL, (PBYTE)Text, (Letters - 2) * sizeof(WCHAR), NULL);
}

static BOOL
IsUnder(PCWSTR Instance, PCWSTR Bus)
{
    return !_wcsnicmp(Instance, Bus, wcslen(Bus));
}

void
CheckParts(void)
{
    HDEVINFO hList;
    SP_DEVINFO_DATA Device = { sizeof(Device) };
    WCHAR Instance[MAX_DEVICE_ID_LEN + 1], Name[256], Service[128], Class[64], Ids[2048], Text[1024];
    ULONG Status, Problem;
    int i, Bad = 0, Count = 0;

    hList = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (hList == INVALID_HANDLE_VALUE)
    {
        Result(RESULT_LOOK, L"The list of parts can't be read (error %lu)", GetLastError());
        return;
    }
    for (i = 0; SetupDiEnumDeviceInfo(hList, i, &Device); ++i)
    {
        Instance[0] = 0;
        SetupDiGetDeviceInstanceIdW(hList, &Device, Instance, _countof(Instance), NULL);
        /* Old-style drivers that are only a name, and pieces of drives, which "Drives" shows better */
        if (IsUnder(Instance, L"ROOT\\LEGACY_") || IsUnder(Instance, L"STORAGE\\"))
            continue;
        Count++;

        Property(hList, &Device, SPDRP_FRIENDLYNAME, Name, _countof(Name));
        /* Somebody may have named their phone after themselves. Kinds of parts are fine, names aren't. */
        if (!Name[0] || IsUnder(Instance, L"BTH") || IsUnder(Instance, L"USB") || IsUnder(Instance, L"WPD"))
            Property(hList, &Device, SPDRP_DEVICEDESC, Name, _countof(Name));
        Property(hList, &Device, SPDRP_SERVICE, Service, _countof(Service));
        Property(hList, &Device, SPDRP_CLASS, Class, _countof(Class));
        Status = Problem = 0;
        if (CM_Get_DevNode_Status(&Status, &Problem, Device.DevInst, 0) != CR_SUCCESS)
            Status = Problem = 0;

        Out(L"%s%s  [%s]  driver: %s", Problem ? L"!! " : L"", Name[0] ? Name : L"(no name)",
            Class[0] ? Class : L"no class", Service[0] ? Service : L"none");
        if (Problem || !(Status & DN_STARTED))
            Out(L"      %s, problem code %lu, status %08lX", Status & DN_STARTED ? L"started" : L"NOT started",
                Problem, Status);
        Property(hList, &Device, SPDRP_HARDWAREID, Ids, _countof(Ids));
        Join(Ids, Text, _countof(Text), 2);
        if (Text[0])
            Out(L"      %s", Text);
        if (IsUnder(Instance, L"ACPI\\"))
        {
            Property(hList, &Device, SPDRP_COMPATIBLEIDS, Ids, _countof(Ids));
            Join(Ids, Text, _countof(Text), 4);
            if (Text[0])
                Out(L"      like: %s", Text);
        }
        if (IsUnder(Instance, L"ACPI\\") || IsUnder(Instance, L"PCI\\"))
            ShowResources(Instance);
        if (Problem)
            Bad++;
    }
    SetupDiDestroyDeviceInfoList(hList);
    if (Bad)
        Result(RESULT_LOOK, L"%d parts, %d without a working driver", Count, Bad);
    else
        Result(RESULT_FINE, L"%d parts, none of them asks for a driver", Count);
}

void
CheckDrivers(void)
{
    static const PCWSTR Services[] =
    {
        /* touchpad, keyboard, battery */
        L"pawi2c", L"i2chid", L"hidclass", L"HidUsb", L"kbdhid", L"mouhid", L"i8042prt", L"CmBatt", L"BattC", L"Compbatt",
        /* USB */
        L"usbxhci", L"usbehci", L"usbohci", L"usbuhci", L"usbhub", L"usbccgp", L"USBSTOR", L"pawpad", L"usbrndis",
        /* network */
        L"rtl8168", L"RTL8168", L"e1000", L"Tcpip", L"Dhcp", L"Dnscache", L"nwifi", L"wlansvc",
        /* sound */
        L"HDAudBus", L"hdaudio", L"wdmaud", L"sysaudio", L"AudioSrv",
        /* drives */
        L"storahci", L"stornvme", L"btrfs", L"fastfat",
        /* graphics; only looked up, never started from here */
        L"lxamdgpu", L"lxnouveau", L"lxi915", L"lxxe",
    };
    PVOID Bases[512];
    DWORD Needed = 0, i, Count, Code, Failed = 0;
    WCHAR Path[MAX_PATH], Line[512];
    SC_HANDLE hManager, hService;
    SERVICE_STATUS Status;

    Out(L"Loaded:");
    if (!EnumDeviceDrivers(Bases, sizeof(Bases), &Needed))
        Needed = 0;
    Count = min(Needed / sizeof(PVOID), _countof(Bases));
    for (i = 0, Line[0] = 0; i < Count; ++i)
    {
        if (!GetDeviceDriverBaseNameW(Bases[i], Path, _countof(Path)))
            wcscpy(Path, L"?");
        if (wcslen(Line) + wcslen(Path) > 100)
        {
            Out(L"  %s", Line);
            Line[0] = 0;
        }
        if (Line[0])
            wcscat(Line, L" ");
        wcsncat(Line, Path, _countof(Line) - wcslen(Line) - 1);
    }
    Out(L"  %s", Line);

    Out(L"");
    Out(L"Services:");
    hManager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    for (i = 0; hManager && i < _countof(Services); ++i)
    {
        hService = OpenServiceW(hManager, Services[i], SERVICE_QUERY_STATUS);
        if (!hService)
        {
            Code = GetLastError();
            Out(L"  %s: %s", Services[i], Code == ERROR_SERVICE_DOES_NOT_EXIST ? L"not there" : L"can't be asked");
            continue;
        }
        if (QueryServiceStatus(hService, &Status))
        {
            Code = Status.dwWin32ExitCode;
            Out(L"  %s: %s, last error %lu%s", Services[i],
                Status.dwCurrentState == SERVICE_RUNNING ? L"runs" :
                Status.dwCurrentState == SERVICE_STOPPED ? L"doesn't run" : L"in between",
                Code == ERROR_SERVICE_SPECIFIC_ERROR ? Status.dwServiceSpecificExitCode : Code,
                Code == ERROR_SERVICE_NEVER_STARTED ? L" (never started)" : L"");
            if (Status.dwCurrentState == SERVICE_STOPPED && Code && Code != ERROR_SERVICE_NEVER_STARTED)
                Failed++;
        }
        CloseServiceHandle(hService);
    }
    if (hManager)
        CloseServiceHandle(hManager);
    if (Failed)
        Result(RESULT_LOOK, L"%lu drivers loaded, %lu tried to start and failed", Count, Failed);
    else
        Result(Count ? RESULT_FINE : RESULT_LOOK, L"%lu drivers loaded", Count);
}

/* The card and every bridge above it, because a card is only reachable through their windows */
void
CheckCards(void)
{
    static const PCWSTR Drivers[] = { L"lxamdgpu", L"lxnouveau", L"lxi915", L"lxxe" };
    static const PCWSTR Values[] = { L"Start", L"Options", L"LogFile" };
    HDEVINFO hList;
    SP_DEVINFO_DATA Device = { sizeof(Device) };
    WCHAR Instance[MAX_DEVICE_ID_LEN + 1], Ids[2048], Name[256], Text[600];
    DEVINST Node, Parent;
    ULONG Size;
    DWORD Type, Bytes, Status, Problem;
    HKEY hKey;
    int i, j, Count = 0;

    hList = SetupDiGetClassDevsW(NULL, L"PCI", NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    for (i = 0; hList != INVALID_HANDLE_VALUE && SetupDiEnumDeviceInfo(hList, i, &Device); ++i)
    {
        BOOL Card = FALSE;
        PCWSTR Id;

        /* CC_03 is "something that makes a picture", whatever driver it has */
        Property(hList, &Device, SPDRP_HARDWAREID, Ids, _countof(Ids));
        for (Id = Ids; *Id; Id += wcslen(Id) + 1)
            Card |= wcsstr(Id, L"&CC_03") != NULL;
        Property(hList, &Device, SPDRP_COMPATIBLEIDS, Ids, _countof(Ids));
        for (Id = Ids; *Id; Id += wcslen(Id) + 1)
            Card |= wcsstr(Id, L"CC_03") != NULL;
        if (!Card)
            continue;

        Count++;
        Property(hList, &Device, SPDRP_DEVICEDESC, Name, _countof(Name));
        Out(L"Card %d: %s", Count, Name);
        for (Node = Device.DevInst, j = 0; j < 8; Node = Parent, ++j)
        {
            if (CM_Get_Device_IDW(Node, Instance, _countof(Instance), 0) != CR_SUCCESS || !IsUnder(Instance, L"PCI\\"))
                break;
            Size = sizeof(Ids) - 2 * sizeof(WCHAR);
            ZeroMemory(Ids, sizeof(Ids));
            CM_Get_DevNode_Registry_PropertyW(Node, CM_DRP_HARDWAREID, NULL, Ids, &Size, 0);
            Status = Problem = 0;
            CM_Get_DevNode_Status(&Status, &Problem, Node, 0);
            Out(L"  %s %s  (status %08lX, problem %lu)", j ? L"behind bridge" : L"is", Ids, Status, Problem);
            ShowResources(Instance);
            if (CM_Get_Parent(&Parent, Node, 0) != CR_SUCCESS)
                break;
        }
    }
    if (hList != INVALID_HANDLE_VALUE)
        SetupDiDestroyDeviceInfoList(hList);

    Out(L"");
    for (i = 0; i < _countof(Drivers); ++i)
    {
        _snwprintf(Text, _countof(Text), L"SYSTEM\\CurrentControlSet\\Services\\%s", Drivers[i]);
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Text, 0, KEY_READ, &hKey))
        {
            Out(L"Driver %s: not installed", Drivers[i]);
            continue;
        }
        for (j = 0; j < _countof(Values); ++j)
        {
            Bytes = sizeof(Text) - sizeof(WCHAR);
            ZeroMemory(Text, sizeof(Text));
            if (RegQueryValueExW(hKey, Values[j], NULL, &Type, (PBYTE)Text, &Bytes))
                continue;
            if (Type == REG_DWORD)
                Out(L"Driver %s: %s = %lu", Drivers[i], Values[j], *(DWORD *)Text);
            else if (Type == REG_SZ || Type == REG_EXPAND_SZ)
                Out(L"Driver %s: %s = %s", Drivers[i], Values[j], Text);
        }
        RegCloseKey(hKey);
    }
    Out(L"None of these drivers was started for this test, and nothing was written to a card.");
    Result(Count ? RESULT_FINE : RESULT_LOOK, L"%d graphics card%s", Count, Count == 1 ? L"" : L"s");
}

static BOOL
Descriptor(HANDLE hHub, DWORD Port, USHORT Value, BYTE *Data, WORD Room, DWORD *Got)
{
    BYTE Buffer[sizeof(USB_DESCRIPTOR_REQUEST) + 1024];
    USB_DESCRIPTOR_REQUEST *Request = (USB_DESCRIPTOR_REQUEST *)Buffer;
    DWORD Size;

    ZeroMemory(Buffer, sizeof(Buffer));
    Request->ConnectionIndex = Port;
    Request->SetupPacket.wValue = Value;
    Request->SetupPacket.wLength = Room;
    if (!DeviceIoControl(hHub, IOCTL_USB_GET_DESCRIPTOR_FROM_NODE_CONNECTION, Buffer, sizeof(USB_DESCRIPTOR_REQUEST) + Room,
                         Buffer, sizeof(USB_DESCRIPTOR_REQUEST) + Room, &Size, NULL))
        return FALSE;
    *Got = Size > FIELD_OFFSET(USB_DESCRIPTOR_REQUEST, Data) ? Size - FIELD_OFFSET(USB_DESCRIPTOR_REQUEST, Data) : 0;
    *Got = min(*Got, Room);
    CopyMemory(Data, Request->Data, *Got);
    return *Got != 0;
}

void
CheckUsb(void)
{
    static const PCWSTR Speeds[] = { L"low (1.5)", L"full (12)", L"high (480)", L"super (5000)" };
    HDEVINFO hList;
    SP_DEVICE_INTERFACE_DATA Interface = { sizeof(Interface) };
    BYTE Room[1200], Data[1024];
    SP_DEVICE_INTERFACE_DETAIL_DATA_W *Detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)Room;
    USB_NODE_INFORMATION Hub;
    BYTE InfoRoom[sizeof(USB_NODE_CONNECTION_INFORMATION_EX) + 32 * sizeof(USB_PIPE_INFO)];
    USB_NODE_CONNECTION_INFORMATION_EX *Info = (USB_NODE_CONNECTION_INFORMATION_EX *)InfoRoom;
    DWORD Size, i, Port, Got, Hubs = 0, Gadgets = 0, Bad = 0;
    HANDLE hHub;

    hList = SetupDiGetClassDevsW(&UsbHubGuid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    for (i = 0; hList != INVALID_HANDLE_VALUE && SetupDiEnumDeviceInterfaces(hList, NULL, &UsbHubGuid, i, &Interface); ++i)
    {
        Detail->cbSize = sizeof(*Detail);
        if (!SetupDiGetDeviceInterfaceDetailW(hList, &Interface, Detail, sizeof(Room), NULL, NULL))
            continue;
        hHub = CreateFileW(Detail->DevicePath, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        ZeroMemory(&Hub, sizeof(Hub));
        if (hHub == INVALID_HANDLE_VALUE ||
            !DeviceIoControl(hHub, IOCTL_USB_GET_NODE_INFORMATION, &Hub, sizeof(Hub), &Hub, sizeof(Hub), &Size, NULL))
        {
            Out(L"Hub %lu: doesn't answer, error %lu", i + 1, GetLastError());
            Bad++;
            if (hHub != INVALID_HANDLE_VALUE)
                CloseHandle(hHub);
            continue;
        }
        Hubs++;
        Out(L"Hub %lu: %u ports", i + 1, Hub.u.HubInformation.HubDescriptor.bNumberOfPorts);
        for (Port = 1; Port <= Hub.u.HubInformation.HubDescriptor.bNumberOfPorts; ++Port)
        {
            ZeroMemory(InfoRoom, sizeof(InfoRoom));
            Info->ConnectionIndex = Port;
            if (!DeviceIoControl(hHub, IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX, Info, sizeof(InfoRoom),
                                 Info, sizeof(InfoRoom), &Size, NULL))
            {
                Out(L"  port %lu: no answer, error %lu", Port, GetLastError());
                continue;
            }
            if (Info->ConnectionStatus == NoDeviceConnected)
                continue;
            Gadgets++;
            Out(L"  port %lu: %04X:%04X revision %04X, class %02X/%02X/%02X, speed %s, status %d%s", Port,
                Info->DeviceDescriptor.idVendor, Info->DeviceDescriptor.idProduct, Info->DeviceDescriptor.bcdDevice,
                Info->DeviceDescriptor.bDeviceClass, Info->DeviceDescriptor.bDeviceSubClass,
                Info->DeviceDescriptor.bDeviceProtocol, Info->Speed < _countof(Speeds) ? Speeds[Info->Speed] : L"unknown",
                Info->ConnectionStatus, Info->DeviceIsHub ? L", a hub" : L"");
            if (Info->ConnectionStatus != DeviceConnected)
            {
                Bad++;
                continue;
            }
            /* The numbers of the texts stay, the texts themselves (one is the serial number) aren't asked for */
            Out(L"    device descriptor:");
            OutHex((const BYTE *)&Info->DeviceDescriptor, sizeof(Info->DeviceDescriptor));
            if (Descriptor(hHub, Port, USB_CONFIGURATION_DESCRIPTOR_TYPE << 8, Data, sizeof(Data), &Got))
            {
                Out(L"    configuration descriptor:");
                OutHex(Data, Got);
            }
            else
            {
                Out(L"    configuration descriptor: error %lu", GetLastError());
            }
        }
        CloseHandle(hHub);
    }
    if (hList != INVALID_HANDLE_VALUE)
        SetupDiDestroyDeviceInfoList(hList);
    if (!Hubs)
        Result(RESULT_LOOK, L"No USB hub answers");
    else if (Bad)
        Result(RESULT_LOOK, L"%lu gadgets plugged in, %lu of them or their hubs don't answer right", Gadgets, Bad);
    else
        Result(RESULT_FINE, L"%lu gadgets on %lu hubs", Gadgets, Hubs);
}

void
CheckInput(void)
{
    HDEVINFO hList;
    SP_DEVICE_INTERFACE_DATA Interface = { sizeof(Interface) };
    BYTE Room[1200];
    SP_DEVICE_INTERFACE_DETAIL_DATA_W *Detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)Room;
    GUID Hid;
    HANDLE hDevice;
    HIDD_ATTRIBUTES Id = { sizeof(Id) };
    PHIDP_PREPARSED_DATA Data;
    HIDP_CAPS Caps;
    WCHAR Name[128], ValueName[128], Path[] = L"SOFTWARE\\PawOS\\Controllers";
    BYTE Value[256];
    DWORD Error, i, Count = 0, Letters, Bytes, Type;
    HKEY hKey;

    Out(L"Mouse: %s, %d buttons, wheel: %s", GetSystemMetrics(SM_MOUSEPRESENT) ? L"yes" : L"NO",
        GetSystemMetrics(SM_CMOUSEBUTTONS), GetSystemMetrics(SM_MOUSEWHEELPRESENT) ? L"yes" : L"no");
    Out(L"Keyboard: type %d, %d function keys", GetKeyboardType(0), GetKeyboardType(2));

    HidD_GetHidGuid(&Hid);
    hList = SetupDiGetClassDevsW(&Hid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    for (i = 0; hList != INVALID_HANDLE_VALUE && SetupDiEnumDeviceInterfaces(hList, NULL, &Hid, i, &Interface); ++i)
    {
        Detail->cbSize = sizeof(*Detail);
        if (!SetupDiGetDeviceInterfaceDetailW(hList, &Interface, Detail, sizeof(Room), NULL, NULL))
            continue;
        Count++;
        Error = 0;
        hDevice = CreateFileW(Detail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        if (hDevice == INVALID_HANDLE_VALUE)
        {
            Error = GetLastError();
            hDevice = CreateFileW(Detail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        }
        if (hDevice == INVALID_HANDLE_VALUE)
        {
            Out(L"HID %lu: doesn't open, error %lu", Count, Error);
            continue;
        }
        ZeroMemory(&Caps, sizeof(Caps));
        ZeroMemory(Name, sizeof(Name));
        HidD_GetAttributes(hDevice, &Id);
        if (HidD_GetPreparsedData(hDevice, &Data))
        {
            HidP_GetCaps(Data, &Caps);
            HidD_FreePreparsedData(Data);
        }
        /* Not for Bluetooth: people name those themselves */
        if (!wcsstr(Detail->DevicePath, L"{00001124") && !wcsstr(Detail->DevicePath, L"bth"))
            HidD_GetProductString(hDevice, Name, sizeof(Name) - sizeof(WCHAR));
        Out(L"HID %lu: %04X:%04X \"%s\", usage %02X/%02X, reports in %u, out %u, feature %u, reading and writing: %s (error %lu)",
            Count, Id.VendorID, Id.ProductID, Name, Caps.UsagePage, Caps.Usage, Caps.InputReportByteLength,
            Caps.OutputReportByteLength, Caps.FeatureReportByteLength, Error ? L"refused" : L"works", Error);
        CloseHandle(hDevice);
    }
    if (hList != INVALID_HANDLE_VALUE)
        SetupDiDestroyDeviceInfoList(hList);

    if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &hKey))
    {
        for (i = 0;; ++i)
        {
            Letters = _countof(ValueName);
            Bytes = sizeof(Value) - sizeof(WCHAR);
            ZeroMemory(Value, sizeof(Value));
            if (RegEnumValueW(hKey, i, ValueName, &Letters, NULL, &Type, Value, &Bytes))
                break;
            if (Type == REG_DWORD)
                Out(L"Controllers: %s = %lu", ValueName, *(DWORD *)Value);
            else if (Type == REG_SZ)
                Out(L"Controllers: %s = %s", ValueName, (PWSTR)Value);
        }
        RegCloseKey(hKey);
    }
    if (!GetSystemMetrics(SM_MOUSEPRESENT))
        Result(RESULT_LOOK, L"No mouse found");
    else if (Count)
        Result(RESULT_FINE, L"Mouse is there, and %lu more to press and move", Count);
    else
        Result(RESULT_FINE, L"Mouse is there");
}

/* Ten seconds to press something */
void
CheckPad(void)
{
    typedef DWORD (WINAPI *XINPUTGETSTATE)(DWORD, XINPUT_STATE *);
    XINPUTGETSTATE GetPad = NULL;
    XINPUT_STATE First[4], Now;
    JOYINFOEX JoyFirst[16], Joy;
    JOYCAPSW Caps;
    BOOL There[4] = { 0 }, Moved[4] = { 0 }, JoyThere[16] = { 0 }, JoyMoved[16] = { 0 };
    PCWSTR Name = L"xinput1_4.dll";
    HMODULE hModule = LoadLibraryW(Name);
    DWORD Start = GetTickCount();
    int i, Found = 0, Changed = 0;

    if (!hModule)
        hModule = LoadLibraryW(Name = L"xinput1_3.dll");
    if (hModule)
        GetPad = (XINPUTGETSTATE)GetProcAddress(hModule, "XInputGetState");
    Out(L"XInput: %s", GetPad ? Name : L"missing");

    for (i = 0; i < 4 && GetPad; ++i)
        There[i] = !GetPad(i, &First[i]);
    for (i = 0; i < 16; ++i)
    {
        JoyFirst[i].dwSize = sizeof(JOYINFOEX);
        JoyFirst[i].dwFlags = JOY_RETURNALL;
        JoyThere[i] = joyGetPosEx(i, &JoyFirst[i]) == JOYERR_NOERROR;
    }
    while (GetTickCount() - Start < 10000)
    {
        for (i = 0; i < 4 && GetPad; ++i)
        {
            if (There[i] && !GetPad(i, &Now) && memcmp(&Now.Gamepad, &First[i].Gamepad, sizeof(Now.Gamepad)))
                Moved[i] = TRUE;
        }
        for (i = 0; i < 16; ++i)
        {
            Joy.dwSize = sizeof(Joy);
            Joy.dwFlags = JOY_RETURNALL;
            if (JoyThere[i] && joyGetPosEx(i, &Joy) == JOYERR_NOERROR &&
                (Joy.dwButtons != JoyFirst[i].dwButtons || Joy.dwPOV != JoyFirst[i].dwPOV ||
                 abs((int)Joy.dwXpos - (int)JoyFirst[i].dwXpos) > 4000 || abs((int)Joy.dwYpos - (int)JoyFirst[i].dwYpos) > 4000))
                JoyMoved[i] = TRUE;
        }
        Sleep(15);
    }
    for (i = 0; i < 4; ++i)
    {
        Out(L"XInput slot %d: %s", i, !There[i] ? L"empty" : Moved[i] ? L"changed" : L"never changed");
        Found += There[i];
        Changed += Moved[i];
    }
    for (i = 0; i < 16; ++i)
    {
        if (!JoyThere[i])
            continue;
        ZeroMemory(&Caps, sizeof(Caps));
        joyGetDevCapsW(i, &Caps, sizeof(Caps));
        Out(L"Joystick %d (%04X:%04X, %u axes, %u buttons): %s", i, Caps.wMid, Caps.wPid, Caps.wNumAxes, Caps.wNumButtons,
            JoyMoved[i] ? L"changed" : L"never changed");
        Found++;
        Changed += JoyMoved[i];
    }
    if (!Found)
        Result(RESULT_NONE, L"No controller found");
    else if (Changed)
        Result(RESULT_FINE, L"The controller answers");
    else
        Result(RESULT_LOOK, L"There's a controller, but nothing changed");
}
