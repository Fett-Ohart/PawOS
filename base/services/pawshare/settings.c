/*
 * PROJECT:     PawOS sharing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What is shared, with whom and where; the window and the service
 *
 * HKLM\SYSTEM\CurrentControlSet\Services\pawshare\Parameters
 *   User                       the name others type in
 *   Shares\<name>              Path, Remark, ReadOnly
 *   Networks\<router's number> Home: 1 home, 2 not home
 * and the password's hash in the system's store for secrets (LSA).
 */
#define WIN32_NO_STATUS
#include <windows.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include <ntsecapi.h>
#include <stdio.h>
#include "settings.h"

#define ROOT L"SYSTEM\\CurrentControlSet\\Services\\pawshare\\Parameters"
#define SECRET L"L$PawSharingPassword"

/* MD4 of a text, in advapi32 */
typedef struct { DWORD length, maximum; PBYTE data; } HASHTEXT;
LONG WINAPI SystemFunction007(const HASHTEXT *text, PBYTE hash);

static LONG
Write(PCWSTR key, PCWSTR value, DWORD type, const void *data, DWORD size)
{
    HKEY handle;
    LONG error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, key, 0, NULL, 0,
                                 KEY_SET_VALUE, NULL, &handle, NULL);

    if (error)
        return error;
    error = RegSetValueExW(handle, value, 0, type, data, size);
    RegCloseKey(handle);
    return error;
}

static LONG
WriteText(PCWSTR key, PCWSTR value, PCWSTR text)
{
    return Write(key, value, REG_SZ, text,
                 (DWORD)(wcslen(text) + 1) * sizeof(WCHAR));
}

static BOOL
ReadText(HKEY key, PCWSTR value, PWSTR text, DWORD count)
{
    DWORD size = (count - 1) * sizeof(WCHAR), type;

    ZeroMemory(text, count * sizeof(WCHAR));
    if (RegQueryValueExW(key, value, NULL, &type, (PBYTE)text, &size) ||
        type != REG_SZ) {
        text[0] = 0;
        return FALSE;
    }
    text[count - 1] = 0;
    return TRUE;
}

static DWORD
ReadNumber(HKEY key, PCWSTR value, DWORD otherwise)
{
    DWORD number, size = sizeof(number), type;

    if (RegQueryValueExW(key, value, NULL, &type, (PBYTE)&number, &size) ||
        type != REG_DWORD)
        return otherwise;
    return number;
}

DWORD
SharesRead(SHARE *all, DWORD max)
{
    HKEY list, key;
    DWORD count = 0, i, length;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ROOT L"\\Shares", 0, KEY_READ, &list))
        return 0;
    for (i = 0; count < max; i++) {
        SHARE *share = &all[count];

        length = 81;
        if (RegEnumKeyExW(list, i, share->name, &length, NULL, NULL, NULL,
                          NULL))
            break;
        if (RegOpenKeyExW(list, share->name, 0, KEY_READ, &key))
            continue;
        ReadText(key, L"Remark", share->remark, 81);
        /* Without a word about it, others may only look */
        share->readonly = ReadNumber(key, L"ReadOnly", 1) != 0;
        if (ReadText(key, L"Path", share->path, MAX_PATH) && share->path[0])
            count++;
        RegCloseKey(key);
    }
    RegCloseKey(list);
    return count;
}

LONG
ShareAdd(const SHARE *share)
{
    WCHAR key[200];
    DWORD readonly = share->readonly != FALSE;
    LONG error;

    _snwprintf(key, 200, ROOT L"\\Shares\\%s", share->name);
    error = Write(key, L"ReadOnly", REG_DWORD, &readonly, sizeof(readonly));
    if (!error)
        error = WriteText(key, L"Remark", share->remark);
    if (!error)
        error = WriteText(key, L"Path", share->path);
    return error;
}

LONG
ShareRemove(PCWSTR name)
{
    WCHAR key[200];

    _snwprintf(key, 200, ROOT L"\\Shares\\%s", name);
    return RegDeleteKeyW(HKEY_LOCAL_MACHINE, key);
}

static LSA_HANDLE
OpenSecrets(LSA_UNICODE_STRING *name, ACCESS_MASK access)
{
    LSA_OBJECT_ATTRIBUTES attributes = { sizeof(attributes) };
    LSA_HANDLE policy;

    name->Buffer = (PWSTR)SECRET;
    name->Length = sizeof(SECRET) - sizeof(WCHAR);
    name->MaximumLength = sizeof(SECRET);
    return LsaOpenPolicy(NULL, &attributes, access, &policy) < 0 ? NULL
                                                                 : policy;
}

void
PersonRead(WCHAR user[64])
{
    HKEY key;

    user[0] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ROOT, 0, KEY_READ, &key))
        return;
    ReadText(key, L"User", user, 64);
    RegCloseKey(key);
}

LONG
PersonWrite(PCWSTR user, PCWSTR password)
{
    HASHTEXT text = { (DWORD)wcslen(password) * 2, (DWORD)wcslen(password) * 2,
                      (PBYTE)password };
    LSA_UNICODE_STRING name, data;
    LSA_HANDLE policy;
    BYTE hash[16];
    WCHAR hex[33];
    LONG status;
    int i;

    /* The name first: when saving fails, nothing has changed */
    status = WriteText(ROOT, L"User", user);
    if (status != ERROR_SUCCESS)
        return status;
    if (SystemFunction007(&text, hash) < 0)
        return ERROR_GEN_FAILURE;
    for (i = 0; i < 16; i++)
        _snwprintf(hex + i * 2, 3, L"%02x", hash[i]);
    policy = OpenSecrets(&name, POLICY_CREATE_SECRET);
    if (!policy)
        return ERROR_ACCESS_DENIED;
    data.Buffer = hex;
    /* With its end, because LSA may cut off the last letter */
    data.Length = data.MaximumLength = sizeof(hex);
    status = LsaStorePrivateData(policy, &name, &data);
    LsaClose(policy);
    SecureZeroMemory(hash, sizeof(hash));
    SecureZeroMemory(hex, sizeof(hex));
    if (status < 0)
        return LsaNtStatusToWinError(status);
    return ERROR_SUCCESS;
}

LONG
PersonRename(PCWSTR user)
{
    return WriteText(ROOT, L"User", user);
}

BOOL
PersonHash(BYTE hash[16])
{
    LSA_UNICODE_STRING name, *data = NULL;
    LSA_HANDLE policy = OpenSecrets(&name, POLICY_GET_PRIVATE_INFORMATION);
    BOOL good = FALSE;
    int i;

    if (!policy)
        return FALSE;
    if (LsaRetrievePrivateData(policy, &name, &data) >= 0 && data) {
        good = data->Length >= 64;
        for (i = 0; good && i < 16; i++) {
            WCHAR two[3] = { data->Buffer[i * 2], data->Buffer[i * 2 + 1], 0 };
            WCHAR *end;

            hash[i] = (BYTE)wcstoul(two, &end, 16);
            good = !*end;
        }
        SecureZeroMemory(data->Buffer, data->Length);
        LsaFreeMemory(data);
    }
    LsaClose(policy);
    return good;
}

/* 10., 172.16. to 172.31., 192.168. and 169.254.: never out on the internet */
static BOOL
IsPrivate(ULONG address)
{
    ULONG a = ntohl(address);

    return a >> 24 == 10 || a >> 20 == 0xac1 || a >> 16 == 0xc0a8 ||
           a >> 16 == 0xa9fe;
}

DWORD
NetworksRead(NETWORK *all, DWORD max)
{
    IP_ADAPTER_INFO *cards = NULL, *card;
    ULONG size = 0, number[2], length;
    DWORD count = 0;
    WCHAR path[200];
    HKEY list, key;

    if (GetAdaptersInfo(NULL, &size) != ERROR_BUFFER_OVERFLOW ||
        !(cards = malloc(size)) || GetAdaptersInfo(cards, &size)) {
        free(cards);
        return 0;
    }
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ROOT L"\\Networks", 0, KEY_READ,
                      &list))
        list = NULL;
    for (card = cards; card && count < max; card = card->Next) {
        NETWORK *n = &all[count];
        BYTE *mac = (BYTE *)number;

        /* Cable and Wi-Fi only: no VPN, no telephone */
        if (card->Type != MIB_IF_TYPE_ETHERNET && card->Type != 71)
            continue;
        ZeroMemory(n, sizeof(*n));
        n->address = inet_addr(card->IpAddressList.IpAddress.String);
        n->netmask = inet_addr(card->IpAddressList.IpMask.String);
        n->router = inet_addr(card->GatewayList.IpAddress.String);
        if (n->router == INADDR_NONE)
            n->router = 0;
        if (!n->address || n->address == INADDR_NONE || !IsPrivate(n->address))
            continue;
        length = 6;
        ZeroMemory(number, sizeof(number));
        if (!n->router)
            _snwprintf(n->key, 39, L"none-%08lx-%08lx",
                       ntohl(n->address & n->netmask), ntohl(n->netmask));
        else if (!SendARP(n->router, n->address, number, &length) &&
                 length == 6)
            _snwprintf(n->key, 39, L"%02x-%02x-%02x-%02x-%02x-%02x", mac[0],
                       mac[1], mac[2], mac[3], mac[4], mac[5]);
        /* As it's called in Network Connections */
        _snwprintf(path, 199, L"SYSTEM\\CurrentControlSet\\Control\\Network\\"
                   L"{4D36E972-E325-11CE-BFC1-08002BE10318}\\%hs\\Connection",
                   card->AdapterName);
        path[199] = 0;
        if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key)) {
            ReadText(key, L"Name", n->card, 132);
            RegCloseKey(key);
        }
        if (n->key[0] && list && !RegOpenKeyExW(list, n->key, 0, KEY_READ,
                                                &key)) {
            n->home = ReadNumber(key, L"Home", 0);
            RegCloseKey(key);
        }
        count++;
    }
    if (list)
        RegCloseKey(list);
    free(cards);
    return count;
}

LONG
NetworkSetHome(PCWSTR name, DWORD home)
{
    WCHAR key[200];

    if (!name[0])
        return ERROR_NOT_CONNECTED;
    _snwprintf(key, 200, ROOT L"\\Networks\\%s", name);
    return Write(key, L"Home", REG_DWORD, &home, sizeof(home));
}

LONG
SharingApply(void)
{
    SHARE *all = malloc(sizeof(SHARE) * PAWSHARE_MAX);
    BOOL any = all && SharesRead(all, PAWSHARE_MAX) != 0;
    SC_HANDLE manager, service = NULL;
    SERVICE_STATUS state;
    LONG error = 0;
    int tries;

    free(all);
    manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (manager)
        service = OpenServiceW(manager, PAWSHARE_SERVICE,
                               SERVICE_CHANGE_CONFIG | SERVICE_START |
                               SERVICE_STOP | SERVICE_QUERY_STATUS |
                               SERVICE_USER_DEFINED_CONTROL);
    /* Starts with the PC only while something is shared */
    if (!service ||
        !ChangeServiceConfigW(service, SERVICE_NO_CHANGE,
                              any ? SERVICE_AUTO_START : SERVICE_DEMAND_START,
                              SERVICE_NO_CHANGE, NULL, NULL, NULL, NULL, NULL,
                              NULL, NULL))
        error = GetLastError();
    else if (!any) {
        if (!ControlService(service, SERVICE_CONTROL_STOP, &state) &&
            GetLastError() != ERROR_SERVICE_NOT_ACTIVE)
            error = GetLastError();
    } else if (!ControlService(service, PAWSHARE_RELOAD, &state)) {
        /* It may still be stopping, because somebody just changed their mind */
        for (tries = 0; tries < 100; tries++) {
            if (!QueryServiceStatus(service, &state) ||
                state.dwCurrentState != SERVICE_STOP_PENDING)
                break;
            Sleep(100);
        }
        if (!StartServiceW(service, 0, NULL))
            error = GetLastError();
    }
    if (service)
        CloseServiceHandle(service);
    if (manager)
        CloseServiceHandle(manager);
    return error;
}
