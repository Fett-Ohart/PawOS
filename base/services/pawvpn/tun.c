/*
 * PROJECT:     PawOS VPN service
 * LICENSE:     GPL-2.0 (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     The virtual network card of a connection, its address, routes and name servers
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *              The rings follow Wintun's api/session.c, Copyright (C) 2018-2021 WireGuard LLC
 *
 * The driver is drivers/network/dd/wintun. It shares two rings of memory with
 * us: packets PawOS sends turn up in the first, what we put into the second
 * arrives in PawOS. Only one thread works with a card, so there are no locks.
 */

#include "pawvpn.h"
#include <winioctl.h>
#include <objbase.h>
#include <cfgmgr32.h>
#include <windns.h>
BOOL WINAPI DnsFlushResolverCache(VOID);
#include <initguid.h>
#include <devpropdef.h>
#include <devpkey.h>
#include <ndisguid.h>
#include <devguid.h>
#include <swdevice.h>

DWORD WINAPI NciSetConnectionName(const GUID *Guid, LPCWSTR NewName);

#define RING_CAPACITY   0x400000    /* 4 MB, a power of two */
#define ALIGN4(Size)    (((ULONG)(Size) + 3) & ~3u)
#define MAX_PACKET      0xFFFF
#define RING_TRAILER    (ALIGN4(sizeof(ULONG) + MAX_PACKET) - 4)
#define RING_WRAP(x)    ((x) & (RING_CAPACITY - 1))
#define MAX_ROUTES      128

typedef struct _TUN_RING
{
    volatile ULONG Head;
    volatile ULONG Tail;
    volatile LONG Alertable;
    BYTE Data[RING_CAPACITY + RING_TRAILER];
} TUN_RING;

typedef struct _TUN_RINGS
{
    struct
    {
        ULONG Size;
        TUN_RING *Ring;
        HANDLE TailMoved;
    } Send, Receive;
} TUN_RINGS;

#define IOCTL_TUN_REGISTER_RINGS CTL_CODE(51820U, 0x970U, METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA)

struct _TUN
{
    HSWDEVICE Card;
    HANDLE Device;
    TUN_RINGS Rings;
    ULONG ReadHead, WriteTail;
    GUID Id;
    WCHAR IdText[40];
    DWORD Index;
    TUN_NET Net;
    MIB_IPFORWARDROW Routes[MAX_ROUTES];
    BOOL Everything;
    DWORD RouteCount;
    MIB_IPFORWARDROW Servers[16];   /* the ways to the servers, past us. dwForwardDest 0: free */
};

#define INTERFACES L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\"
#define CARDS L"SYSTEM\\CurrentControlSet\\Services\\RasMan\\Cards"

/* THE DEVICE *****************************************************************/

typedef struct _CREATED
{
    HANDLE Done;
    HRESULT Result;
    WCHAR InstanceId[MAX_DEVICE_ID_LEN];
} CREATED;

static void WINAPI CardCreated(HSWDEVICE Card, HRESULT Result, PVOID Context, PCWSTR InstanceId)
{
    CREATED *Created = Context;

    Created->Result = Result;
    if (InstanceId)
        lstrcpynW(Created->InstanceId, InstanceId, _countof(Created->InstanceId));
    SetEvent(Created->Done);
}

static DWORD CreateDevice(PTUN Tun, PCWSTR Name, BOOL Driver, PWSTR InstanceId)
{
    static const WCHAR HardwareId[] = L"Wintun\0";
    CREATED Created = { NULL };
    SW_DEVICE_CREATE_INFO Info = { sizeof(Info) };
    DEVPROPERTY Property[2];
    HRESULT Result;

    Info.pszInstanceId = Tun->IdText;
    Info.pszzHardwareIds = Driver ? HardwareId : L"\0";
    Info.CapabilityFlags = SWDeviceCapabilitiesSilentInstall | SWDeviceCapabilitiesDriverRequired;
    Info.pszDeviceDescription = L"VPN connection";
    ZeroMemory(Property, sizeof(Property));
    Property[0].CompKey.Key = DEVPKEY_Device_ClassGuid;
    Property[0].CompKey.Store = DEVPROP_STORE_SYSTEM;
    Property[0].Type = DEVPROP_TYPE_GUID;
    Property[0].Buffer = (PVOID)&GUID_DEVCLASS_NET;
    Property[0].BufferSize = sizeof(GUID);
    Property[1].CompKey.Key = DEVPKEY_Device_FriendlyName;
    Property[1].CompKey.Store = DEVPROP_STORE_SYSTEM;
    Property[1].Type = DEVPROP_TYPE_STRING;
    Property[1].Buffer = (PVOID)Name;
    Property[1].BufferSize = (lstrlenW(Name) + 1) * sizeof(WCHAR);

    Created.Done = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Created.Done)
        return GetLastError();
    Result = SwDeviceCreate(L"Wintun", L"HTREE\\ROOT\\0", &Info, _countof(Property), Property, CardCreated, &Created,
                            &Tun->Card);
    if (SUCCEEDED(Result))
    {
        WaitForSingleObject(Created.Done, INFINITE);
        Result = Created.Result;
    }
    CloseHandle(Created.Done);
    if (FAILED(Result))
    {
        Say(L"the network card can't be made: %08lx", Result);
        return ERROR_DEVICE_NOT_AVAILABLE;
    }
    lstrcpynW(InstanceId, Created.InstanceId, MAX_DEVICE_ID_LEN);
    return ERROR_SUCCESS;
}

static BOOL OpenDriverKey(PWSTR InstanceId, REGSAM Access, REGDISPOSITION How, HKEY *Key)
{
    DEVINST Device;

    return CM_Locate_DevNodeW(&Device, InstanceId, CM_LOCATE_DEVNODE_PHANTOM) == CR_SUCCESS &&
           CM_Open_DevNode_Key(Device, Access, 0, How, Key, CM_REGISTRY_SOFTWARE) == CR_SUCCESS;
}

static DWORD CreateCard(PTUN Tun, PCWSTR Name, PWSTR InstanceId)
{
    WCHAR Text[64] = L"";
    DWORD Error, Size = sizeof(Text) - sizeof(WCHAR);
    HKEY Key;

    /* As Wintun does: first the device alone, to write down which identity its network
       connection shall get, or it would be a new connection to PawOS each time */
    Error = CreateDevice(Tun, Name, FALSE, InstanceId);
    if (Error != ERROR_SUCCESS)
        return Error;
    if (OpenDriverKey(InstanceId, KEY_SET_VALUE, RegDisposition_OpenAlways, &Key))
    {
        RegSetValueExW(Key, L"SuggestedInstanceId", 0, REG_BINARY, (BYTE *)&Tun->Id, sizeof(Tun->Id));
        RegCloseKey(Key);
    }
    SwDeviceClose(Tun->Card);
    Tun->Card = NULL;
    Error = CreateDevice(Tun, Name, TRUE, InstanceId);
    if (Error != ERROR_SUCCESS)
        return Error;

    /* What it really got counts */
    if (OpenDriverKey(InstanceId, KEY_QUERY_VALUE, RegDisposition_OpenExisting, &Key))
    {
        if (RegQueryValueExW(Key, L"NetCfgInstanceId", NULL, NULL, (BYTE *)Text, &Size) == ERROR_SUCCESS &&
            SUCCEEDED(CLSIDFromString(Text, &Tun->Id)))
            lstrcpynW(Tun->IdText, Text, _countof(Tun->IdText));
        RegCloseKey(Key);
    }
    return ERROR_SUCCESS;
}

static DWORD OpenCard(PTUN Tun, PWSTR InstanceId)
{
    WCHAR Path[1024];
    ULONG Tries, Size;

    /* The driver needs a moment after the device is there */
    for (Tries = 0; Tries < 150; Tries++)
    {
        if (CM_Get_Device_Interface_List_SizeW(&Size, (GUID *)&GUID_DEVINTERFACE_NET, InstanceId,
                                               CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS &&
            Size > 1 && Size <= _countof(Path) &&
            CM_Get_Device_Interface_ListW((GUID *)&GUID_DEVINTERFACE_NET, InstanceId, Path, Size,
                                          CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS && Path[0])
        {
            Tun->Device = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0,
                                      NULL);
            if (Tun->Device != INVALID_HANDLE_VALUE)
                return ERROR_SUCCESS;
        }
        Sleep(100);
    }
    Say(L"the network card doesn't open: %lu", GetLastError());
    return ERROR_DEVICE_NOT_AVAILABLE;
}

static DWORD StartRings(PTUN Tun)
{
    DWORD Returned;
    BYTE *Memory;

    Memory = VirtualAlloc(NULL, 2 * sizeof(TUN_RING), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!Memory)
        return ERROR_OUTOFMEMORY;
    Tun->Rings.Send.Size = Tun->Rings.Receive.Size = FIELD_OFFSET(TUN_RING, Data) + RING_CAPACITY + RING_TRAILER;
    Tun->Rings.Send.Ring = (TUN_RING *)Memory;
    Tun->Rings.Receive.Ring = (TUN_RING *)(Memory + sizeof(TUN_RING));
    Tun->Rings.Send.TailMoved = CreateEventW(NULL, FALSE, FALSE, NULL);
    Tun->Rings.Receive.TailMoved = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!Tun->Rings.Send.TailMoved || !Tun->Rings.Receive.TailMoved)
        return ERROR_OUTOFMEMORY;
    if (!DeviceIoControl(Tun->Device, IOCTL_TUN_REGISTER_RINGS, &Tun->Rings, sizeof(Tun->Rings), NULL, 0, &Returned,
                         NULL))
        return GetLastError();
    return ERROR_SUCCESS;
}

/* PACKETS ********************************************************************/

HANDLE TunEvent(PTUN Tun)
{
    return Tun->Rings.Send.TailMoved;
}

const BYTE *TunRead(PTUN Tun, DWORD *Size)
{
    TUN_RING *Ring = Tun->Rings.Send.Ring;
    ULONG Tail = ReadULongAcquire(&Ring->Tail);
    ULONG There;

    if (Tail >= RING_CAPACITY || Tail == Tun->ReadHead)
        return NULL;
    There = RING_WRAP(Tail - Tun->ReadHead);
    *Size = *(ULONG *)&Ring->Data[Tun->ReadHead];
    if (There < sizeof(ULONG) || *Size > MAX_PACKET || ALIGN4(sizeof(ULONG) + *Size) > There)
        return NULL;
    return &Ring->Data[Tun->ReadHead + sizeof(ULONG)];
}

void TunReadDone(PTUN Tun, const BYTE *Packet)
{
    ULONG Size = *(const ULONG *)(Packet - sizeof(ULONG));

    Tun->ReadHead = RING_WRAP(Tun->ReadHead + ALIGN4(sizeof(ULONG) + Size));
    WriteULongRelease(&Tun->Rings.Send.Ring->Head, Tun->ReadHead);
}

void TunWrite(PTUN Tun, const void *Packet, DWORD Size)
{
    TUN_RING *Ring = Tun->Rings.Receive.Ring;
    ULONG Head = ReadULongAcquire(&Ring->Head);
    ULONG Need = ALIGN4(sizeof(ULONG) + Size);

    /* A full ring drops packets, as a real cable would */
    if (Head >= RING_CAPACITY || Size > MAX_PACKET || Need > RING_WRAP(Head - Tun->WriteTail - 4))
        return;
    *(ULONG *)&Ring->Data[Tun->WriteTail] = Size;
    CopyMemory(&Ring->Data[Tun->WriteTail + sizeof(ULONG)], Packet, Size);
    Tun->WriteTail = RING_WRAP(Tun->WriteTail + Need);
    WriteULongRelease(&Ring->Tail, Tun->WriteTail);
    MemoryBarrier();
    if (Ring->Alertable)
        SetEvent(Tun->Rings.Receive.TailMoved);
}

/* ADDRESS, NAME SERVERS ******************************************************/

static void AddressText(DWORD Address, PWSTR Text)
{
    BYTE *b = (BYTE *)&Address;
    wsprintfW(Text, L"%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

static void SetText(HKEY Key, PCWSTR Value, PCWSTR Text, BOOL List)
{
    WCHAR Buffer[100] = { 0 };

    lstrcpynW(Buffer, Text, _countof(Buffer) - 1);
    RegSetValueExW(Key, Value, 0, List ? REG_MULTI_SZ : REG_SZ, (BYTE *)Buffer,
                   (lstrlenW(Buffer) + (List ? 2 : 1)) * sizeof(WCHAR));
}

static void SetNumber(HKEY Key, PCWSTR Value, DWORD Number)
{
    RegSetValueExW(Key, Value, 0, REG_DWORD, (BYTE *)&Number, sizeof(Number));
}

/* TCP/IP reads all this when the card says that its cable is in, which is when the rings start */
static DWORD WriteSettings(PTUN Tun)
{
    WCHAR Path[160], Text[100] = L"", One[20];
    HKEY Key;
    DWORD Error, i;

    wsprintfW(Path, INTERFACES L"%s", Tun->IdText);
    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, Path, 0, NULL, 0, KEY_SET_VALUE | KEY_CREATE_SUB_KEY, NULL, &Key, NULL);
    if (Error != ERROR_SUCCESS)
        return Error;
    SetNumber(Key, L"EnableDHCP", 0);
    AddressText(Tun->Net.Address, One);
    SetText(Key, L"IPAddress", One, TRUE);
    AddressText(Tun->Net.Mask, One);
    SetText(Key, L"SubnetMask", One, TRUE);
    SetText(Key, L"DefaultGateway", L"", TRUE);
    SetNumber(Key, L"MTU", Tun->Net.Mtu);
    /* The lowest metric also asks this network's name servers first */
    SetNumber(Key, L"InterfaceMetric", 1);
    for (i = 0; i < Tun->Net.DnsCount; i++)
    {
        AddressText(Tun->Net.Dns[i], One);
        if (i)
            lstrcatW(Text, L",");
        lstrcatW(Text, One);
    }
    SetText(Key, L"NameServer", Text, FALSE);

    /* iphlpapi asks these name servers only while "Up" is there: from TunReady to a restart at most */
    SetNumber(Key, L"VpnCard", 1);
    RegCloseKey(Key);

    /* Remembered, so that a crash doesn't leave name servers behind that nobody can reach */
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, CARDS, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, NULL) == ERROR_SUCCESS)
    {
        SetNumber(Key, Tun->IdText, 1);
        RegCloseKey(Key);
    }
    return ERROR_SUCCESS;
}

static void ForgetSettings(PCWSTR IdText)
{
    WCHAR Path[160];
    HKEY Key;

    wsprintfW(Path, INTERFACES L"%s", IdText);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_SET_VALUE, &Key) == ERROR_SUCCESS)
    {
        RegDeleteKeyW(Key, L"Up");
        RegDeleteValueW(Key, L"NameServer");
        RegDeleteValueW(Key, L"IPAddress");
        RegDeleteValueW(Key, L"SubnetMask");
        RegCloseKey(Key);
    }
    DnsFlushResolverCache();
}

void TunCleanUp(void)
{
    WCHAR Id[64];
    DWORD Size;
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, CARDS, 0, KEY_ALL_ACCESS, &Key) != ERROR_SUCCESS)
        return;
    while (Size = _countof(Id), RegEnumValueW(Key, 0, Id, &Size, NULL, NULL, NULL, NULL) == ERROR_SUCCESS)
    {
        ForgetSettings(Id);
        if (RegDeleteValueW(Key, Id) != ERROR_SUCCESS)
            break;
    }
    RegCloseKey(Key);
}

/* TCP/IP's number for the card, once it has our address */
static DWORD FindIndex(PTUN Tun)
{
    IP_ADAPTER_INFO *All, *One;
    CHAR Name[64];
    ULONG Size;
    DWORD Index = 0, Tries;

    wsprintfA(Name, "%ls", Tun->IdText);
    for (Tries = 0; Tries < 150 && !Index; Tries++)
    {
        if (Tries)
            Sleep(100);
        Size = 0;
        GetAdaptersInfo(NULL, &Size);
        Size += 4096;
        All = malloc(Size);
        if (All && GetAdaptersInfo(All, &Size) == ERROR_SUCCESS)
        {
            for (One = All; One; One = One->Next)
            {
                if (!lstrcmpiA(One->AdapterName, Name) &&
                    inet_addr(One->IpAddressList.IpAddress.String) == Tun->Net.Address)
                    Index = One->Index;
            }
        }
        free(All);
    }
    return Index;
}

/* ROUTES *********************************************************************/

void TunReady(PTUN Tun)
{
    WCHAR Path[160];
    HKEY Key;

    wsprintfW(Path, INTERFACES L"%s\\Up", Tun->IdText);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, Path, 0, NULL, REG_OPTION_VOLATILE, KEY_SET_VALUE, NULL,
                        &Key, NULL) == ERROR_SUCCESS)
    {
        /* When everything goes through the VPN, no other network gets to see which names are looked up */
        SetNumber(Key, L"OnlyNameServers", Tun->Everything && Tun->Net.DnsCount);
        RegCloseKey(Key);
    }
    DnsFlushResolverCache();
}

DWORD TunRoute(PTUN Tun, DWORD Address, DWORD Mask)
{
    MIB_IPFORWARDROW *Row = &Tun->Routes[Tun->RouteCount];
    DWORD Error;

    if (!Mask)
    {
        Tun->Everything = TRUE;
        /* Everything: two halves win over the normal way out without touching it */
        Error = TunRoute(Tun, 0, inet_addr("128.0.0.0"));
        return Error ? Error : TunRoute(Tun, inet_addr("128.0.0.0"), inet_addr("128.0.0.0"));
    }
    if (Tun->RouteCount == MAX_ROUTES)
        return ERROR_OUTOFMEMORY;
    ZeroMemory(Row, sizeof(*Row));
    Row->dwForwardDest = Address & Mask;
    Row->dwForwardMask = Mask;
    Row->dwForwardNextHop = Tun->Net.Address;
    Row->dwForwardIfIndex = Tun->Index;
    Row->dwForwardType = MIB_IPROUTE_TYPE_DIRECT;
    Row->dwForwardProto = MIB_IPPROTO_NETMGMT;
    Row->dwForwardMetric1 = 1;
    /* The card's own network has its route already */
    if (Mask == Tun->Net.Mask && Row->dwForwardDest == (Tun->Net.Address & Mask))
        return ERROR_SUCCESS;
    Error = CreateIpForwardEntry(Row);
    if (Error == ERROR_SUCCESS)
        Tun->RouteCount++;
    return Error;
}

void TunKeepServer(PTUN Tun, DWORD Server)
{
    MIB_IPFORWARDTABLE *Table;
    MIB_IPFORWARDROW *Row, *Best = NULL;
    ULONG Size = 0;
    DWORD i;

    GetIpForwardTable(NULL, &Size, FALSE);
    Size += 1024;
    Table = malloc(Size);
    if (!Table || GetIpForwardTable(Table, &Size, FALSE) != ERROR_SUCCESS)
    {
        free(Table);
        return;
    }
    for (i = 0; i < Table->dwNumEntries; i++)
    {
        Row = &Table->table[i];
        if (Row->dwForwardIfIndex == Tun->Index || (Server & Row->dwForwardMask) != Row->dwForwardDest ||
            Row->dwForwardMask == 0xFFFFFFFF)
            continue;
        if (!Best || ntohl(Row->dwForwardMask) > ntohl(Best->dwForwardMask) ||
            (Row->dwForwardMask == Best->dwForwardMask && Row->dwForwardMetric1 < Best->dwForwardMetric1))
            Best = Row;
    }
    for (i = 0; i < _countof(Tun->Servers) && Tun->Servers[i].dwForwardDest != Server; i++)
        ;
    /* The network may have changed since: another Wi-Fi, a cable pulled out */
    if (i < _countof(Tun->Servers) &&
        (!Best || Best->dwForwardNextHop != Tun->Servers[i].dwForwardNextHop ||
         Best->dwForwardIfIndex != Tun->Servers[i].dwForwardIfIndex))
    {
        DeleteIpForwardEntry(&Tun->Servers[i]);
        Tun->Servers[i].dwForwardDest = 0;
        i = _countof(Tun->Servers);
    }
    if (Best && i == _countof(Tun->Servers))
    {
        for (i = 0; i < _countof(Tun->Servers) && Tun->Servers[i].dwForwardDest; i++)
            ;
        if (i < _countof(Tun->Servers))
        {
            Tun->Servers[i] = *Best;
            Tun->Servers[i].dwForwardDest = Server;
            Tun->Servers[i].dwForwardMask = 0xFFFFFFFF;
            Tun->Servers[i].dwForwardProto = MIB_IPPROTO_NETMGMT;
            if (CreateIpForwardEntry(&Tun->Servers[i]) != ERROR_SUCCESS)
                Tun->Servers[i].dwForwardDest = 0;
        }
    }
    free(Table);
}

/* ALL OF IT ******************************************************************/

DWORD TunOpen(PTUN *Result, PCWSTR Name, GUID *Id, const TUN_NET *Net)
{
    WCHAR InstanceId[MAX_DEVICE_ID_LEN], Free[PAWVPN_MAX_NAME + 1];
    DWORD Error, i;
    PTUN Tun = calloc(1, sizeof(*Tun));

    *Result = NULL;
    if (!Tun)
        return ERROR_OUTOFMEMORY;
    Tun->Device = INVALID_HANDLE_VALUE;
    Tun->Id = *Id;
    Tun->Net = *Net;
    StringFromGUID2(Id, Tun->IdText, _countof(Tun->IdText));

    Error = CreateCard(Tun, Name, InstanceId);
    if (Error == ERROR_SUCCESS)
        Error = OpenCard(Tun, InstanceId);
    if (Error == ERROR_SUCCESS)
        Error = WriteSettings(Tun);
    if (Error == ERROR_SUCCESS)
        Error = StartRings(Tun);
    if (Error == ERROR_SUCCESS)
    {
        Tun->Index = FindIndex(Tun);
        if (!Tun->Index)
        {
            Say(L"TCP/IP didn't take the network card");
            Error = ERROR_DEVICE_NOT_AVAILABLE;
        }
    }
    if (Error != ERROR_SUCCESS)
    {
        TunClose(Tun);
        return Error;
    }
    lstrcpynW(Free, Name, _countof(Free));
    for (i = 2; i < 20 && NciSetConnectionName(&Tun->Id, Free) == ERROR_DUP_NAME; i++)
        _snwprintf(Free, _countof(Free) - 1, L"%.200s %lu", Name, i);
    *Id = Tun->Id;
    *Result = Tun;
    return ERROR_SUCCESS;
}

void TunClose(PTUN Tun)
{
    WCHAR IdText[40];
    HKEY Key;
    DWORD i;

    if (!Tun)
        return;
    for (i = 0; i < Tun->RouteCount; i++)
        DeleteIpForwardEntry(&Tun->Routes[i]);
    for (i = 0; i < _countof(Tun->Servers); i++)
        if (Tun->Servers[i].dwForwardDest)
            DeleteIpForwardEntry(&Tun->Servers[i]);
    if (Tun->Device != INVALID_HANDLE_VALUE)
        CloseHandle(Tun->Device);
    if (Tun->Card)
        SwDeviceClose(Tun->Card);
    if (Tun->Rings.Send.TailMoved)
        CloseHandle(Tun->Rings.Send.TailMoved);
    if (Tun->Rings.Receive.TailMoved)
        CloseHandle(Tun->Rings.Receive.TailMoved);
    if (Tun->Rings.Send.Ring)
        VirtualFree(Tun->Rings.Send.Ring, 0, MEM_RELEASE);
    lstrcpyW(IdText, Tun->IdText);
    free(Tun);

    ForgetSettings(IdText);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, CARDS, 0, KEY_SET_VALUE, &Key) == ERROR_SUCCESS)
    {
        RegDeleteValueW(Key, IdText);
        RegCloseKey(Key);
    }
}

DWORD TunOldMask(DWORD Address)
{
    BYTE First = *(BYTE *)&Address;

    return htonl(First < 128 ? 0xFF000000 : First < 192 ? 0xFFFF0000 : 0xFFFFFF00);
}
