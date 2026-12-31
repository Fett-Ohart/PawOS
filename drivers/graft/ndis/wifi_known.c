/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     The networks whose password is remembered. They stand in the registry, one key for each, named after the
 *              network in hexadecimal. Only the system and administrators may open them: the driver can join before
 *              anybody has signed in, and other users of the PC don't get to read the passwords.
 */

#include <ntifs.h>
#include "wifi_known.h"

#define KNOWN_TAG   'nKrG'
#define KNOWN_KEY   L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\PawWifi"

typedef struct _RECORD { LARGE_INTEGER Used; CHAR Password[64]; } RECORD;

static NTSTATUS OpenAll(PHANDLE Key)
{
    static SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
    UNICODE_STRING name = RTL_CONSTANT_STRING(KNOWN_KEY);
    ULONG system[SECURITY_MAX_SID_SIZE / sizeof(ULONG) + 1], admins[SECURITY_MAX_SID_SIZE / sizeof(ULONG) + 1], acl[64];
    SECURITY_DESCRIPTOR sd;
    OBJECT_ATTRIBUTES oa;

    RtlInitializeSid(system, &Nt, 1);
    *RtlSubAuthoritySid(system, 0) = SECURITY_LOCAL_SYSTEM_RID;
    RtlInitializeSid(admins, &Nt, 2);
    *RtlSubAuthoritySid(admins, 0) = SECURITY_BUILTIN_DOMAIN_RID;
    *RtlSubAuthoritySid(admins, 1) = DOMAIN_ALIAS_RID_ADMINS;
    if (!NT_SUCCESS(RtlCreateAcl((PACL)acl, sizeof(acl), ACL_REVISION)) ||
        !NT_SUCCESS(RtlAddAccessAllowedAceEx((PACL)acl, ACL_REVISION, CONTAINER_INHERIT_ACE, KEY_ALL_ACCESS, system)) ||
        !NT_SUCCESS(RtlAddAccessAllowedAceEx((PACL)acl, ACL_REVISION, CONTAINER_INHERIT_ACE, KEY_ALL_ACCESS, admins)) ||
        !NT_SUCCESS(RtlCreateSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION)) ||
        !NT_SUCCESS(RtlSetDaclSecurityDescriptor(&sd, TRUE, (PACL)acl, FALSE)))
        return STATUS_UNSUCCESSFUL;
    sd.Control |= SE_DACL_PROTECTED;
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, &sd);
    return ZwCreateKey(Key, KEY_ALL_ACCESS, &oa, 0, NULL, REG_OPTION_NON_VOLATILE, NULL);
}
static void KeyName(WCHAR *to, const UCHAR *name, ULONG n)
{
    static const WCHAR hex[] = L"0123456789ABCDEF";
    ULONG i;
    for (i = 0; i < n; i++) { to[2 * i] = hex[name[i] >> 4]; to[2 * i + 1] = hex[name[i] & 15]; }
    to[2 * n] = 0;
}
static int Digit(WCHAR c) { return c >= L'0' && c <= L'9' ? c - L'0' : c >= L'A' && c <= L'F' ? c - L'A' + 10 : -1; }

ULONG WifiKnownRead(WIFI_KNOWN *List, ULONG Most)
{
    static UNICODE_STRING value = RTL_CONSTANT_STRING(L"Network");
    union { KEY_BASIC_INFORMATION k; KEY_VALUE_PARTIAL_INFORMATION v; UCHAR room[256]; } u;
    HANDLE all, one;
    ULONG found = 0, i, j, got;

    if (!NT_SUCCESS(OpenAll(&all))) return 0;
    for (i = 0; found < Most; i++)
    {
        WIFI_KNOWN *w = &List[found];
        UNICODE_STRING name;
        OBJECT_ATTRIBUTES oa;
        NTSTATUS s = ZwEnumerateKey(all, i, KeyBasicInformation, &u, sizeof(u), &got);
        if (s == STATUS_BUFFER_OVERFLOW) continue;
        if (!NT_SUCCESS(s)) break;
        w->Length = u.k.NameLength / sizeof(WCHAR) / 2;
        if (!w->Length || w->Length > 32 || u.k.NameLength % 4) continue;
        for (j = 0; j < w->Length; j++)
        {
            int a = Digit(u.k.Name[2 * j]), b = Digit(u.k.Name[2 * j + 1]);
            if (a < 0 || b < 0) break;
            w->Name[j] = (UCHAR)(a << 4 | b);
        }
        if (j < w->Length) continue;
        name.Buffer = u.k.Name;
        name.Length = name.MaximumLength = (USHORT)u.k.NameLength;
        InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, all, NULL);
        if (!NT_SUCCESS(ZwOpenKey(&one, KEY_READ, &oa))) continue;
        s = ZwQueryValueKey(one, &value, KeyValuePartialInformation, &u, sizeof(u), &got);
        ZwClose(one);
        if (!NT_SUCCESS(s) || u.v.Type != REG_BINARY || u.v.DataLength != sizeof(RECORD)) continue;
        RtlCopyMemory(&w->Used, u.v.Data + FIELD_OFFSET(RECORD, Used), sizeof(w->Used));
        RtlCopyMemory(w->Password, u.v.Data + FIELD_OFFSET(RECORD, Password), sizeof(w->Password));
        w->Password[63] = 0;
        found++;
    }
    RtlSecureZeroMemory(&u, sizeof(u));
    ZwClose(all);
    return found;
}

void WifiKnownSave(const WIFI_KNOWN *Network)
{
    static UNICODE_STRING value = RTL_CONSTANT_STRING(L"Network");
    WCHAR hex[65];
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    HANDLE all, one;
    RECORD r;

    if (!Network->Length || Network->Length > 32 || !NT_SUCCESS(OpenAll(&all))) return;
    KeyName(hex, Network->Name, Network->Length);
    RtlInitUnicodeString(&name, hex);
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, all, NULL);
    if (NT_SUCCESS(ZwCreateKey(&one, KEY_ALL_ACCESS, &oa, 0, NULL, REG_OPTION_NON_VOLATILE, NULL)))
    {
        KeQuerySystemTime(&r.Used);
        RtlCopyMemory(r.Password, Network->Password, sizeof(r.Password));
        ZwSetValueKey(one, &value, 0, REG_BINARY, &r, sizeof(r));
        ZwClose(one);
        RtlSecureZeroMemory(&r, sizeof(r));
    }
    ZwClose(all);
}

void WifiKnownForget(const UCHAR *Name, ULONG Length)
{
    WCHAR hex[65];
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    HANDLE all, one;

    if (!Length || Length > 32 || !NT_SUCCESS(OpenAll(&all))) return;
    KeyName(hex, Name, Length);
    RtlInitUnicodeString(&name, hex);
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, all, NULL);
    if (NT_SUCCESS(ZwOpenKey(&one, DELETE, &oa))) { ZwDeleteKey(one); ZwClose(one); }
    ZwClose(all);
}
