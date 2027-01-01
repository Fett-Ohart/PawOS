/*
 * iphlpapi dll implementation -- Setting and storing route information
 *
 * These are stubs for functions that set routing information on the target
 * operating system.  They are grouped here because their implementation will
 * vary widely by operating system.
 *
 * Copyright (C) 2004 Art Yerkes
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include <config.h>
#include "iphlpapi_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(iphlpapi);

typedef struct _NAME_SERVER_LIST_PRIVATE {
    UINT NumServers;
    UINT MaxServers;
    IP_ADDR_STRING * pCurrent;
} NAME_SERVER_LIST_PRIVATE, *PNAME_SERVER_LIST_PRIVATE;

typedef VOID (*ENUM_INTERFACE_CALLBACK)(
    HKEY ChildKeyHandle,
    LPWSTR ChildKeyName,
    PVOID CallbackContext);

LSTATUS
QueryNameServer(
    IN HKEY hInterface,
    IN LPCWSTR NameServerKey,
    OUT LPWSTR * OutNameServer)
{
    DWORD dwLength, dwType;
    LPWSTR NameServer;
    LSTATUS Status;

    /* query ns */
    dwLength = 0;
    Status = RegQueryValueExW(hInterface, NameServerKey, NULL, &dwType, NULL, &dwLength);

    if (Status != ERROR_SUCCESS)
    {
        /* failed to retrieve size */
        TRACE("Status %x\n", Status);
        return Status;
    }

    /* add terminating null */
    dwLength += sizeof(WCHAR);

    /* allocate name server */
    NameServer = HeapAlloc(GetProcessHeap(), 0, dwLength);

    if (!NameServer)
    {
        /* no memory */
        return ERROR_OUTOFMEMORY;
    }

    /* query ns */
    Status = RegQueryValueExW(hInterface, NameServerKey, NULL, &dwType, (LPBYTE)NameServer, &dwLength);

    if (Status != ERROR_SUCCESS || dwType != REG_SZ)
    {
        /* failed to retrieve ns */
        HeapFree(GetProcessHeap(), 0, NameServer);
        return Status;
    }

    /* null terminate it */
    NameServer[dwLength / sizeof(WCHAR)] = L'\0';

    /* store result */
    *OutNameServer = NameServer;

    return STATUS_SUCCESS;
}


LSTATUS
EnumNameServers(
    IN HKEY hInterface,
    IN LPWSTR InterfaceName,
    PVOID ServerCallbackContext,
    EnumNameServersFunc CallbackRoutine)
{
    LSTATUS Status;
    LPWSTR NameServer;
    WCHAR Buffer[50];
    DWORD Length;
    LPWSTR Start, Comma;

    /* query static assigned name server */
    Status = QueryNameServer(hInterface, L"NameServer", &NameServer);
    if (Status != ERROR_SUCCESS)
    {
        /* query dynamic assigned name server */
        Status = QueryNameServer(hInterface, L"DhcpNameServer", &NameServer);

        if (Status != ERROR_SUCCESS)
        {
            /* failed to retrieve name servers */
            return Status;
        }
    }

    /* enumerate all name servers, terminated by comma */
    Start = NameServer;

    do
    {
        /* find next terminator */
        Comma = wcschr(Start, L',');

        if (Comma)
        {
            /* calculate length */
            Length = Comma - Start;

            /* copy name server */
            RtlMoveMemory(Buffer, Start, Length * sizeof(WCHAR));

            /* null terminate it */
            Buffer[Length] = L'\0';

            /* perform callback */
            CallbackRoutine(InterfaceName, Buffer, ServerCallbackContext);

        }
        else
        {
            /* perform callback */
            CallbackRoutine(InterfaceName, Start, ServerCallbackContext);

            /* last entry */
            break;
        }

        /* increment offset */
        Start = Comma + 1;

    }while(TRUE);

    /* free name server string */
    HeapFree(GetProcessHeap(), 0, NameServer);

    /* done */
    return ERROR_SUCCESS;
}

typedef struct _INTERFACE_ORDER
{
    DWORD Metric;
    WCHAR Name[64];
} INTERFACE_ORDER, *PINTERFACE_ORDER;

/*
 * Reads what decides about an interface's name servers.
 *
 * InterfaceMetric: the lowest is asked first, without one it comes last.
 * VpnCard: a VPN connection's card. It counts only while its volatile subkey "Up" exists, so
 *   that name servers left over from a power cut are never asked. With "OnlyNameServers" there,
 *   everything goes through the VPN, and other networks shall not learn the names being looked up.
 */
static
BOOL
QueryInterfaceOrder(
    HKEY hInterface,
    PINTERFACE_ORDER Order,
    PBOOL Only)
{
    DWORD Value, Size, Type;
    HKEY hUp;

    *Only = FALSE;
    Size = sizeof(Value);
    if (RegQueryValueExW(hInterface, L"InterfaceMetric", NULL, &Type, (LPBYTE)&Value, &Size) == ERROR_SUCCESS &&
        Type == REG_DWORD && Value != 0)
        Order->Metric = Value;
    else
        Order->Metric = MAXDWORD;

    Size = sizeof(Value);
    if (RegQueryValueExW(hInterface, L"VpnCard", NULL, &Type, (LPBYTE)&Value, &Size) != ERROR_SUCCESS ||
        Type != REG_DWORD || !Value)
        return TRUE;

    if (RegOpenKeyExW(hInterface, L"Up", 0, KEY_READ, &hUp) != ERROR_SUCCESS)
        return FALSE;
    Size = sizeof(Value);
    *Only = RegQueryValueExW(hUp, L"OnlyNameServers", NULL, &Type, (LPBYTE)&Value, &Size) == ERROR_SUCCESS &&
            Type == REG_DWORD && Value != 0;
    RegCloseKey(hUp);
    return TRUE;
}

LSTATUS
EnumInterfaces(
    ENUM_INTERFACE_CALLBACK CallbackRoutine,
    PVOID InterfaceCallbackContext)
{
    HKEY hKey, hInterface;
    LSTATUS Status;
    DWORD NumInterfaces, Count = 0, Index, Place, Length;
    PINTERFACE_ORDER Interfaces;
    INTERFACE_ORDER Current;
    BOOL Only, OnlySeen = FALSE;

    /* first open interface key */
    Status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces", 0, KEY_READ, &hKey);
    if (Status != ERROR_SUCCESS)
        return Status;

    Status = RegQueryInfoKeyW(hKey, NULL, NULL, NULL, &NumInterfaces, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    if (Status != ERROR_SUCCESS)
    {
        RegCloseKey(hKey);
        return Status;
    }

    Interfaces = HeapAlloc(GetProcessHeap(), 0, (NumInterfaces + 1) * sizeof(*Interfaces));
    if (!Interfaces)
    {
        RegCloseKey(hKey);
        return ERROR_OUTOFMEMORY;
    }

    /* put all interfaces in order */
    for (Index = 0; Index < NumInterfaces; Index++)
    {
        Length = ARRAYSIZE(Current.Name);
        if (RegEnumKeyExW(hKey, Index, Current.Name, &Length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS ||
            RegOpenKeyExW(hKey, Current.Name, 0, KEY_READ, &hInterface) != ERROR_SUCCESS)
            continue;
        if (QueryInterfaceOrder(hInterface, &Current, &Only) && (Only || !OnlySeen))
        {
            if (Only && !OnlySeen)
            {
                OnlySeen = TRUE;
                Count = 0;
            }
            for (Place = Count; Place > 0 && Interfaces[Place - 1].Metric > Current.Metric; Place--)
                Interfaces[Place] = Interfaces[Place - 1];
            Interfaces[Place] = Current;
            Count++;
        }
        RegCloseKey(hInterface);
    }

    for (Index = 0; Index < Count; Index++)
    {
        if (RegOpenKeyExW(hKey, Interfaces[Index].Name, 0, KEY_READ, &hInterface) == ERROR_SUCCESS)
        {
            CallbackRoutine(hInterface, Interfaces[Index].Name, InterfaceCallbackContext);
            RegCloseKey(hInterface);
        }
    }

    HeapFree(GetProcessHeap(), 0, Interfaces);
    RegCloseKey(hKey);
    return ERROR_SUCCESS;
}

VOID
CountNameServerCallback(
    IN LPWSTR InterfaceName,
    IN LPWSTR Server,
    IN PVOID CallbackContext)
{
    /* get context */
    PNAME_SERVER_LIST_PRIVATE Data = (PNAME_SERVER_LIST_PRIVATE)CallbackContext;

    /* increment server count */
    Data->NumServers++;
}

VOID
CountServerCallbackTrampoline(
    HKEY ChildKeyHandle,
    LPWSTR ChildKeyName,
    PVOID CallbackContext)
{
    EnumNameServers(ChildKeyHandle, ChildKeyName, CallbackContext, CountNameServerCallback);
}

LSTATUS
CountNameServers(
    IN PNAME_SERVER_LIST_PRIVATE PrivateData )
{
    return EnumInterfaces(CountServerCallbackTrampoline, (PVOID)PrivateData);
}

VOID
CreateNameServerListCallback(
    IN LPWSTR InterfaceName,
    IN LPWSTR Server,
    IN PVOID CallbackContext)
{
    /* get context */
    PNAME_SERVER_LIST_PRIVATE Data = (PNAME_SERVER_LIST_PRIVATE)CallbackContext;

    /* a network may have come up since they were counted */
    if (Data->NumServers >= Data->MaxServers)
        return;

    /* convert to ansi ns string */
    if (WideCharToMultiByte(CP_ACP, 0, Server, -1, Data->pCurrent->IpAddress.String, 16, NULL, NULL))
    {
        /* store offset to next name server struct */
        Data->pCurrent->Next = (struct _IP_ADDR_STRING*)(Data->pCurrent + 1);

        /* move to next entry */
        Data->pCurrent = Data->pCurrent->Next;

        /* increment server count */
        Data->NumServers++;
    }
    else
    {
        /* failed to convert dns server */
        Data->pCurrent->IpAddress.String[0] = '\0';
    }
}

VOID
CreateNameServerListCallbackTrampoline(
    HKEY ChildKeyHandle,
    LPWSTR ChildKeyName,
    PVOID CallbackContext)
{
    EnumNameServers(ChildKeyHandle, ChildKeyName, CallbackContext, CreateNameServerListCallback);
}

LSTATUS
MakeNameServerList(
    PNAME_SERVER_LIST_PRIVATE PrivateData )
{
    return EnumInterfaces(CreateNameServerListCallbackTrampoline, (PVOID)PrivateData);
}

PIPHLP_RES_INFO
getResInfo()
{
    NAME_SERVER_LIST_PRIVATE PrivateNSEnum;
    PIPHLP_RES_INFO ResInfo;
    IP_ADDR_STRING * DnsList = NULL;
    LSTATUS Status;

    PrivateNSEnum.NumServers = 0;

    /* count name servers */
    Status = CountNameServers(&PrivateNSEnum);

    if (Status != ERROR_SUCCESS)
    {
        /* failed to enumerate name servers */
        return NULL;
    }

    /* are there any servers */
    if (PrivateNSEnum.NumServers)
    {
        /* allocate dns servers */
        DnsList = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, PrivateNSEnum.NumServers * sizeof(IP_ADDR_STRING));

        if (!DnsList)
        {
            /* no memory */
            return NULL;
        }
    }

    /* allocate private struct */
    ResInfo = (PIPHLP_RES_INFO)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(IPHLP_RES_INFO));

    if(!ResInfo)
    {
        /* no memory */
        if (DnsList)
        {
            /* free dns list */
            HeapFree( GetProcessHeap(), 0, DnsList);
        }
        return NULL;
    }

    /* are there any servers */
    if (PrivateNSEnum.NumServers)
    {
        /* initialize enumeration context */
        PrivateNSEnum.MaxServers = PrivateNSEnum.NumServers;
        PrivateNSEnum.NumServers = 0;
        PrivateNSEnum.pCurrent = DnsList;

        /* enumerate servers */
        MakeNameServerList( &PrivateNSEnum );

        /* store result */
        ResInfo->DnsList = DnsList;
        ResInfo->riCount = PrivateNSEnum.NumServers;
    }

    /* done */
    return ResInfo;
}

VOID disposeResInfo( PIPHLP_RES_INFO InfoPtr )
{
    HeapFree(GetProcessHeap(), 0, InfoPtr->DnsList);
    RtlFreeHeap( GetProcessHeap(), 0, InfoPtr );
}
