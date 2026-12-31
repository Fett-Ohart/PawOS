/*
 * PROJECT:     Test this PC
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The PC itself: processor, screen, network, drives, battery, firmware, start log. Reads only.
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include "pawtest.h"
#include <iphlpapi.h>
#include <setupapi.h>
#include <winioctl.h>
#include <ntddstor.h>
#include <batclass.h>

static const GUID BatteryGuid = { 0x72631E54, 0x78A4, 0x11D0, { 0xBC, 0xF7, 0x00, 0xAA, 0x00, 0xB7, 0xB3, 0x2A } };

static void
RegText(PCWSTR Path, PCWSTR Name, PWSTR Text, DWORD Letters)
{
    DWORD Bytes = (Letters - 1) * sizeof(WCHAR), Type;
    HKEY hKey;

    ZeroMemory(Text, Letters * sizeof(WCHAR));
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &hKey))
        return;
    if (RegQueryValueExW(hKey, Name, NULL, &Type, (PBYTE)Text, &Bytes) || Type != REG_SZ)
        Text[0] = 0;
    RegCloseKey(hKey);
}

void
CheckPc(void)
{
    typedef BOOL (WINAPI *GETFIRMWARETYPE)(int *);
    static const PCWSTR Bios[] = { L"SystemManufacturer", L"SystemProductName", L"BaseBoardProduct", L"BIOSVendor",
                                   L"BIOSVersion", L"BIOSReleaseDate" };
    GETFIRMWARETYPE GetType = (GETFIRMWARETYPE)GetProcAddress(GetModuleHandleW(L"kernel32"), "GetFirmwareType");
    WCHAR Text[256], Cpu[256];
    SYSTEM_INFO Info;
    MEMORYSTATUSEX Memory = { sizeof(Memory) };
    int Type = 0, i;

    RegText(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"BuildLab", Text, _countof(Text));
    Out(L"PawOS build: %s", Text);
    for (i = 0; i < _countof(Bios); ++i)
    {
        RegText(L"HARDWARE\\DESCRIPTION\\System\\BIOS", Bios[i], Text, _countof(Text));
        Out(L"%s: %s", Bios[i], Text);
    }
    if (GetType && GetType(&Type))
        Out(L"Started by: %s", Type == 2 ? L"UEFI" : Type == 1 ? L"the old way (BIOS)" : L"unknown");
    RegText(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString", Cpu, _countof(Cpu));
    RegText(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"Identifier", Text, _countof(Text));
    GetNativeSystemInfo(&Info);
    GlobalMemoryStatusEx(&Memory);
    Out(L"Processor: %s (%s), %lu processors", Cpu, Text, Info.dwNumberOfProcessors);
    Out(L"Memory: %I64u MB, %I64u MB free; page file limit %I64u MB, %I64u MB free", Memory.ullTotalPhys >> 20,
        Memory.ullAvailPhys >> 20, Memory.ullTotalPageFile >> 20, Memory.ullAvailPageFile >> 20);
    Out(L"Running for %lu seconds", GetTickCount() / 1000);
    Result(RESULT_FINE, L"%lu processors, %I64u GB of memory", Info.dwNumberOfProcessors,
           (Memory.ullTotalPhys + (512 << 20)) >> 30);
}

void
CheckScreen(void)
{
    HDEVINFO hList;
    SP_DEVINFO_DATA Device = { sizeof(Device) };
    DISPLAY_DEVICEW Card = { sizeof(Card) };
    DEVMODEW Mode, Now;
    WCHAR Line[512], One[64];
    BYTE Edid[512];
    DWORD Size, i, j, Count;
    HKEY hKey;

    ZeroMemory(&Now, sizeof(Now));
    Now.dmSize = sizeof(Now);
    EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &Now);
    for (i = 0; EnumDisplayDevicesW(NULL, i, &Card, 0); ++i)
    {
        Out(L"%s: %s, flags %08lX, %s", Card.DeviceName, Card.DeviceString, Card.StateFlags, Card.DeviceID);
        for (j = Count = 0, Line[0] = 0;; ++j)
        {
            ZeroMemory(&Mode, sizeof(Mode));
            Mode.dmSize = sizeof(Mode);
            if (!EnumDisplaySettingsW(Card.DeviceName, j, &Mode) || j > 1000)
                break;
            if (Mode.dmBitsPerPel != 32)
                continue;
            _snwprintf(One, _countof(One), L" %lux%lu@%lu", Mode.dmPelsWidth, Mode.dmPelsHeight, Mode.dmDisplayFrequency);
            if (wcslen(Line) + wcslen(One) > 100)
            {
                Out(L"  %s", Line);
                Line[0] = 0;
            }
            wcscat(Line, One);
            Count++;
        }
        Out(L"  %s  (%lu modes with 32 bits)", Line, Count);
        ZeroMemory(&Card, sizeof(Card));
        Card.cb = sizeof(Card);
    }

    /* What the screen says about itself, without its serial number */
    hList = SetupDiGetClassDevsW(NULL, L"DISPLAY", NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    for (i = 0; hList != INVALID_HANDLE_VALUE && SetupDiEnumDeviceInfo(hList, i, &Device); ++i)
    {
        hKey = SetupDiOpenDevRegKey(hList, &Device, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (hKey == INVALID_HANDLE_VALUE)
            continue;
        Size = sizeof(Edid);
        if (!RegQueryValueExW(hKey, L"EDID", NULL, NULL, Edid, &Size) && Size >= 128)
        {
            ZeroMemory(Edid + 12, 4);
            for (j = 54; j < 126; j += 18)
            {
                if (!Edid[j] && !Edid[j + 1] && Edid[j + 3] == 0xFF)
                    ZeroMemory(Edid + j + 5, 13);
            }
            Out(L"Screen %lu, EDID (serial number and with it the check number taken out):", i + 1);
            OutHex(Edid, 128);
        }
        RegCloseKey(hKey);
    }
    if (hList != INVALID_HANDLE_VALUE)
        SetupDiDestroyDeviceInfoList(hList);
    Result(RESULT_FINE, L"%lu x %lu, %lu bits, %lu Hz", Now.dmPelsWidth, Now.dmPelsHeight, Now.dmBitsPerPel,
           Now.dmDisplayFrequency);
}

void
CheckNetwork(void)
{
    /* PawOS's own home on the internet. A connection is made and closed again, nothing is sent. */
    static const char Home[] = "github.com";
    ULONG Size = 64 * 1024;
    IP_ADAPTER_ADDRESSES *List = malloc(Size), *One;
    struct addrinfo Hints = { 0 }, *Address = NULL;
    WSADATA Data;
    SOCKET Socket;
    DWORD Start, Took;
    int Error, Up = 0, Count = 0;
    BOOL Online = FALSE;

    WSAStartup(MAKEWORD(2, 2), &Data);
    Error = List ? GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_GATEWAYS, NULL, List, &Size) : ERROR_OUTOFMEMORY;
    if (Error)
        Out(L"The list of network cards gives error %d", Error);
    for (One = Error ? NULL : List; One; One = One->Next)
    {
        if (One->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
            continue;
        Count++;
        Up += One->OperStatus == IfOperStatusUp;
        /* Not the connection's name: people write there whose it is */
        Out(L"%s: %s, kind %lu, speed %I64u, packet size %lu, address: %s, way out: %s, name server: %s", One->Description,
            One->OperStatus == IfOperStatusUp ? L"connected" : L"not connected", One->IfType, One->TransmitLinkSpeed,
            One->Mtu, One->FirstUnicastAddress ? L"yes" : L"no", One->FirstGatewayAddress ? L"yes" : L"no",
            One->FirstDnsServerAddress ? L"yes" : L"no");
    }
    Hints.ai_family = AF_INET;
    Hints.ai_socktype = SOCK_STREAM;
    Start = GetTickCount();
    Error = getaddrinfo(Home, "443", &Hints, &Address);
    Out(L"Looking up github.com: %s, error %d, %lu ms", Error ? L"FAILED" : L"works", Error, GetTickCount() - Start);
    if (!Error)
    {
        Socket = socket(AF_INET, SOCK_STREAM, 0);
        Start = GetTickCount();
        Error = connect(Socket, Address->ai_addr, (int)Address->ai_addrlen) ? WSAGetLastError() : 0;
        Took = GetTickCount() - Start;
        Out(L"Connecting to github.com: %s, error %d, %lu ms", Error ? L"FAILED" : L"works", Error, Took);
        Online = !Error;
        closesocket(Socket);
        freeaddrinfo(Address);
    }
    if (Online)
        Result(RESULT_FINE, L"The internet works");
    else if (Up)
        Result(RESULT_LOOK, L"A network card is connected, but the internet doesn't answer");
    else
        Result(RESULT_LOOK, Count ? L"%d network cards, none is connected" : L"No network card has a driver", Count);
}

static PCWSTR
Megabytes(ULONGLONG Bytes, PWSTR Text)
{
    if (Bytes >> 30 >= 10)
        _snwprintf(Text, 32, L"%I64u GB", Bytes >> 30);
    else
        _snwprintf(Text, 32, L"%I64u MB", Bytes >> 20);
    return Text;
}

void
CheckDrives(void)
{
    WCHAR Path[64], Text[64], More[64], System[32], Roots[256], Model[128];
    BYTE Room[16384], *Test = VirtualAlloc(NULL, 1 << 20, MEM_COMMIT, PAGE_READWRITE);
    STORAGE_PROPERTY_QUERY Query = { StorageDeviceProperty, PropertyStandardQuery };
    STORAGE_DEVICE_DESCRIPTOR *About = (STORAGE_DEVICE_DESCRIPTOR *)Room;
    DRIVE_LAYOUT_INFORMATION_EX *Layout = (DRIVE_LAYOUT_INFORMATION_EX *)Room;
    PARTITION_INFORMATION_EX *Part;
    GET_LENGTH_INFORMATION Length;
    ULARGE_INTEGER Free, Total;
    DWORD Size, i, j, Start, Got, Took, Megs, Count = 0;
    HANDLE hDrive;
    PWSTR Root;

    for (i = 0; i < 16; ++i)
    {
        _snwprintf(Path, _countof(Path), L"\\\\.\\PhysicalDrive%lu", i);
        /* Opened for reading only: this handle can't change anything on the drive */
        hDrive = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                             FILE_FLAG_NO_BUFFERING, NULL);
        if (hDrive == INVALID_HANDLE_VALUE)
        {
            if (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND)
                Out(L"Drive %lu: doesn't open, error %lu", i, GetLastError());
            continue;
        }
        Count++;
        Model[0] = 0;
        ZeroMemory(Room, sizeof(Room));
        if (DeviceIoControl(hDrive, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), Room, sizeof(Room) - 1, &Size, NULL))
        {
            _snwprintf(Model, _countof(Model) - 1, L"%S %S %S, bus %d",
                       About->VendorIdOffset && About->VendorIdOffset < Size ? (char *)Room + About->VendorIdOffset : "",
                       About->ProductIdOffset && About->ProductIdOffset < Size ? (char *)Room + About->ProductIdOffset : "",
                       About->ProductRevisionOffset && About->ProductRevisionOffset < Size ?
                       (char *)Room + About->ProductRevisionOffset : "", About->BusType);
            Model[_countof(Model) - 1] = 0;
        }
        Length.Length.QuadPart = 0;
        DeviceIoControl(hDrive, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Length, sizeof(Length), &Size, NULL);
        Out(L"Drive %lu: %s, %s", i, Model, Megabytes(Length.Length.QuadPart, Text));

        ZeroMemory(Room, sizeof(Room));
        if (DeviceIoControl(hDrive, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, Room, sizeof(Room), &Size, NULL))
        {
            for (j = 0; j < Layout->PartitionCount && j < 100; ++j)
            {
                Part = &Layout->PartitionEntry[j];
                if (!Part->PartitionLength.QuadPart)
                    continue;
                if (Layout->PartitionStyle == PARTITION_STYLE_GPT)
                    Out(L"  part %lu: from %s, %s, GPT type %08lX", Part->PartitionNumber,
                        Megabytes(Part->StartingOffset.QuadPart, Text), Megabytes(Part->PartitionLength.QuadPart, More),
                        Part->Gpt.PartitionType.Data1);
                else
                    Out(L"  part %lu: from %s, %s, MBR type %02X", Part->PartitionNumber,
                        Megabytes(Part->StartingOffset.QuadPart, Text), Megabytes(Part->PartitionLength.QuadPart, More),
                        Part->Mbr.PartitionType);
            }
        }
        else
        {
            Out(L"  the list of partitions can't be read, error %lu", GetLastError());
        }

        /* 64 MB from the start, thrown away again: is it fast, does it stumble? */
        for (Start = GetTickCount(), Megs = 0; Test && Megs < 64 && GetTickCount() - Start < 4000; ++Megs)
        {
            if (!ReadFile(hDrive, Test, 1 << 20, &Got, NULL) || Got != 1 << 20)
                break;
        }
        Took = max(1, GetTickCount() - Start);
        Out(L"  reading: %lu MB in %lu ms (%lu MB/s)%s", Megs, Took, Megs * 1000 / Took,
            Megs < 64 && Took < 4000 ? L", then it stopped" : L"");
        CloseHandle(hDrive);
    }

    SetErrorMode(SEM_FAILCRITICALERRORS);
    GetLogicalDriveStringsW(_countof(Roots) - 1, Roots);
    for (Root = Roots; *Root; Root += wcslen(Root) + 1)
    {
        static const PCWSTR Kinds[] = { L"?", L"?", L"can be pulled out", L"built in", L"network", L"disc", L"in memory" };
        UINT Kind = GetDriveTypeW(Root);

        if (Kind == DRIVE_CDROM)
        {
            Out(L"%s disc drive, not opened", Root);    /* an empty one would hold us up for 20 seconds */
            continue;
        }
        System[0] = 0;
        Free.QuadPart = Total.QuadPart = 0;
        GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, System, _countof(System));
        GetDiskFreeSpaceExW(Root, NULL, &Total, &Free);
        Out(L"%s %s, %s, %s, %s free", Root, Kind < _countof(Kinds) ? Kinds[Kind] : L"?", System[0] ? System : L"no file system",
            Megabytes(Total.QuadPart, Text), Megabytes(Free.QuadPart, More));
    }
    if (Count)
        Result(RESULT_FINE, L"%lu drive%s, only read, nothing written", Count, Count == 1 ? L"" : L"s");
    else
        Result(RESULT_LOOK, L"No drive found");
}

void
CheckBattery(void)
{
    SYSTEM_POWER_STATUS Power = { 0 };
    HDEVINFO hList;
    SP_DEVICE_INTERFACE_DATA Interface = { sizeof(Interface) };
    BYTE Room[1200];
    SP_DEVICE_INTERFACE_DETAIL_DATA_W *Detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)Room;
    BATTERY_QUERY_INFORMATION Query;
    BATTERY_INFORMATION About;
    BATTERY_WAIT_STATUS Wait;
    BATTERY_STATUS Status;
    DWORD Size, Waiting, i, Count = 0;
    HANDLE hBattery;

    GetSystemPowerStatus(&Power);
    Out(L"PawOS says: charger %u (1 = in), flags %02X, %u percent, %lu seconds left", Power.ACLineStatus, Power.BatteryFlag,
        Power.BatteryLifePercent, Power.BatteryLifeTime);
    hList = SetupDiGetClassDevsW(&BatteryGuid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    for (i = 0; hList != INVALID_HANDLE_VALUE && SetupDiEnumDeviceInterfaces(hList, NULL, &BatteryGuid, i, &Interface); ++i)
    {
        Detail->cbSize = sizeof(*Detail);
        if (!SetupDiGetDeviceInterfaceDetailW(hList, &Interface, Detail, sizeof(Room), NULL, NULL))
            continue;
        hBattery = CreateFileW(Detail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_EXISTING, 0, NULL);
        if (hBattery == INVALID_HANDLE_VALUE)
        {
            Out(L"Battery %lu: doesn't open, error %lu", i + 1, GetLastError());
            continue;
        }
        ZeroMemory(&Query, sizeof(Query));
        ZeroMemory(&About, sizeof(About));
        ZeroMemory(&Status, sizeof(Status));
        Waiting = 0;
        if (!DeviceIoControl(hBattery, IOCTL_BATTERY_QUERY_TAG, &Waiting, sizeof(Waiting), &Query.BatteryTag,
                             sizeof(Query.BatteryTag), &Size, NULL) || !Query.BatteryTag)
        {
            Out(L"Battery %lu: none in this place, error %lu", i + 1, GetLastError());
            CloseHandle(hBattery);
            continue;
        }
        Count++;
        Query.InformationLevel = BatteryInformation;
        if (DeviceIoControl(hBattery, IOCTL_BATTERY_QUERY_INFORMATION, &Query, sizeof(Query), &About, sizeof(About), &Size, NULL))
            Out(L"Battery %lu: %.4S, when new %lu mWh, full now %lu mWh, warnings at %lu and %lu, %lu times charged, can %08lX",
                i + 1, (char *)About.Chemistry, About.DesignedCapacity, About.FullChargedCapacity, About.DefaultAlert1,
                About.DefaultAlert2, About.CycleCount, About.Capabilities);
        else
            Out(L"Battery %lu: tells nothing about itself, error %lu", i + 1, GetLastError());
        ZeroMemory(&Wait, sizeof(Wait));
        Wait.BatteryTag = Query.BatteryTag;
        if (DeviceIoControl(hBattery, IOCTL_BATTERY_QUERY_STATUS, &Wait, sizeof(Wait), &Status, sizeof(Status), &Size, NULL))
            Out(L"  state %08lX (1 charger, 2 emptying, 4 charging, 8 nearly empty), %lu mWh, %lu mV, rate %ld mW",
                Status.PowerState, Status.Capacity, Status.Voltage, (LONG)Status.Rate);
        else
            Out(L"  its state can't be read, error %lu", GetLastError());
        CloseHandle(hBattery);
    }
    if (hList != INVALID_HANDLE_VALUE)
        SetupDiDestroyDeviceInfoList(hList);
    if (!Count)
        Result(RESULT_NONE, L"No battery found");
    else if (Power.BatteryLifePercent <= 100)
        Result(RESULT_FINE, L"%u percent, charger %s", Power.BatteryLifePercent, Power.ACLineStatus == 1 ? L"in" : L"not in");
    else
        Result(RESULT_LOOK, L"There is one, but its level can't be read");
}

/* Names of methods in the firmware's tables. Only looked for, never called: some switch a card off. */
static void
FindNames(const BYTE *Table, DWORD Size)
{
    static const char Names[][5] = { "_ROM", "_DSM", "_PR0", "_PR3", "_ON_", "_OFF", "_PS0", "_PS3", "_LID", "_BCM", "_BCL",
                                     "_BST", "_BIF", "_BIX", "_CRS", "_DEP", "_DOD", "ATRM", "ATPX", "ATIF", "NVOP", "WMMX" };
    WCHAR Line[512], One[32];
    DWORD i, j, Count;

    for (i = 0, Line[0] = 0; i < _countof(Names); ++i)
    {
        for (j = Count = 0; j + 4 <= Size; ++j)
            Count += !memcmp(Table + j, Names[i], 4);
        if (!Count)
            continue;
        _snwprintf(One, _countof(One), L" %S x%lu", Names[i], Count);
        wcscat(Line, One);
    }
    Out(L"  names in it:%s", Line);
}

static int g_Tables;

static void
WalkTables(HKEY hParent, PCWSTR Name, int Depth)
{
    WCHAR Child[256];
    DWORD i, Size = 0, Letters;
    BYTE *Data;
    HKEY hKey;

    if (Depth > 5 || RegOpenKeyExW(hParent, Name, 0, KEY_READ, &hKey))
        return;
    if (!RegQueryValueExW(hKey, L"00000000", NULL, NULL, NULL, &Size) && Size >= 36 && Size < 4 << 20 &&
        (Data = malloc(Size)) != NULL)
    {
        if (!RegQueryValueExW(hKey, L"00000000", NULL, NULL, Data, &Size))
        {
            /* The licence key for Windows lives in MSDM and SLIC. PawOS doesn't put those there, but better safe. */
            if (memcmp(Data, "MSDM", 4) && memcmp(Data, "SLIC", 4))
            {
                g_Tables++;
                Out(L"");
                Out(L"Table %.4S, %lu bytes", (char *)Data, Size);
                FindNames(Data, Size);
                OutHex(Data, Size);
            }
        }
        free(Data);
    }
    for (i = 0;; ++i)
    {
        Letters = _countof(Child);
        if (RegEnumKeyExW(hKey, i, Child, &Letters, NULL, NULL, NULL, NULL))
            break;
        WalkTables(hKey, Child, Depth + 1);
    }
    RegCloseKey(hKey);
}

void
CheckTables(void)
{
    WCHAR List[1024];

    RegText(L"HARDWARE\\ACPI", L"Tables", List, _countof(List));
    Out(L"All tables (name:bytes): %s", List[0] ? List : L"not listed");
    WalkTables(HKEY_LOCAL_MACHINE, L"HARDWARE\\ACPI", 0);
    Result(g_Tables ? RESULT_FINE : RESULT_LOOK, L"%d tables from the PC's maker", g_Tables);
}

static char *
ReadPiece(HANDLE hFile, LONGLONG From, DWORD Length, DWORD *Got)
{
    LARGE_INTEGER Place;
    char *Data = malloc(Length + 1);

    *Got = 0;
    Place.QuadPart = From;
    if (Data && SetFilePointerEx(hFile, Place, NULL, FILE_BEGIN))
        ReadFile(hFile, Data, Length, Got, NULL);
    if (Data)
        Data[*Got] = 0;
    return Data;
}

/* The lines from the left out middle that one of our drivers wrote */
static void
ShowMiddle(HANDLE hFile, LONGLONG From, LONGLONG To)
{
    static const char *const Words[] = { "i2c", "hid", "acpi", "rtl", "usb", "hdaud", "nvme", "ahci", "btrfs", "graft", "err",
                                         "fail", "bugcheck" };
    DWORD Got, Shown = 0, i;
    char *Data, *Line, *End, *p;

    while (From < To && Shown < 3000)
    {
        Data = ReadPiece(hFile, From, (DWORD)min(To - From, 1 << 20), &Got);
        if (!Data || !Got)
        {
            free(Data);
            break;
        }
        From += Got;
        for (Line = Data; *Line && Shown < 3000; Line = End)
        {
            End = strchr(Line, '\n');
            End = End ? End + 1 : Line + strlen(Line);
            for (i = 0; i < _countof(Words); ++i)
            {
                size_t Length = strlen(Words[i]);

                for (p = Line; p + Length <= End && _strnicmp(p, Words[i], Length); ++p)
                    ;
                if (p + Length <= End)
                {
                    OutText(Line, (int)(End - Line));
                    Shown++;
                    break;
                }
            }
        }
        free(Data);
    }
}

void
CheckStartLog(void)
{
    static const PCWSTR Places[] = { L"pawos.log", L"ReactOS\\debug.log" };
    const DWORD First = 192 * 1024, Last = 256 * 1024;
    WCHAR Roots[256], Path[MAX_PATH];
    LARGE_INTEGER Size;
    HANDLE hFile;
    PWSTR Root;
    DWORD Got;
    char *Data;
    int i, Found = 0;

    SetErrorMode(SEM_FAILCRITICALERRORS);
    ZeroMemory(Roots, sizeof(Roots));
    GetLogicalDriveStringsW(_countof(Roots) - 2, Roots);
    for (Root = Roots; *Root; Root += wcslen(Root) + 1)
    {
        if (GetDriveTypeW(Root) == DRIVE_CDROM)
            continue;   /* nobody writes logs there, and an empty one makes everybody wait */
        for (i = 0; i < _countof(Places); ++i)
        {
            _snwprintf(Path, _countof(Path), L"%s%s", Root, Places[i]);
            hFile = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                OPEN_EXISTING, 0, NULL);
            if (hFile == INVALID_HANDLE_VALUE)
            {
                if (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND &&
                    GetLastError() != ERROR_NOT_READY)
                    Out(L"%s: there, but doesn't open, error %lu", Path, GetLastError());
                continue;
            }
            Size.QuadPart = 0;
            GetFileSizeEx(hFile, &Size);
            Found++;
            Out(L"----- %s, %I64u KB", Path, Size.QuadPart / 1024);
            Data = ReadPiece(hFile, 0, First, &Got);
            if (Data)
                OutText(Data, Got);
            free(Data);
            if (Size.QuadPart > First + Last)
            {
                Out(L"----- from the middle only lines about parts and errors");
                ShowMiddle(hFile, First, Size.QuadPart - Last);
                Out(L"----- the end of it");
            }
            if (Size.QuadPart > First)
            {
                Data = ReadPiece(hFile, max(First, Size.QuadPart - Last), Last, &Got);
                if (Data)
                    OutText(Data, Got);
                free(Data);
            }
            CloseHandle(hFile);
        }
    }
    if (Found)
        Result(RESULT_FINE, L"Copied, without private things");
    else
        Result(RESULT_NONE, L"No start log found");
}
