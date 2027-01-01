/*
 * PROJECT:     PawOS Security Account Manager (SAM) Server
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Who may do what with the accounts
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Until now everybody could do everything: a limited user could change the
 * administrator's password or become an administrator. Now it is like Windows'
 * own defaults: everybody may look, and change a password whose old one they
 * know, only administrators and the system may change anything else.
 */

#include "samsrv.h"
#include <ndk/cmfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/sefuncs.h>

/* What people who aren't administrators may ask for, and what there is at all */
static const struct
{
    ACCESS_MASK Everybody;
    ACCESS_MASK All;
} Rights[] =
{
    [SamDbServerObject] =
    {
        READ_CONTROL | SAM_SERVER_CONNECT | SAM_SERVER_ENUMERATE_DOMAINS | SAM_SERVER_LOOKUP_DOMAIN,
        SAM_SERVER_ALL_ACCESS
    },
    [SamDbDomainObject] =
    {
        READ_CONTROL | DOMAIN_READ_PASSWORD_PARAMETERS | DOMAIN_READ_OTHER_PARAMETERS |
        DOMAIN_GET_ALIAS_MEMBERSHIP | DOMAIN_LIST_ACCOUNTS | DOMAIN_LOOKUP,
        DOMAIN_ALL_ACCESS
    },
    [SamDbAliasObject] =
    {
        READ_CONTROL | ALIAS_LIST_MEMBERS | ALIAS_READ_INFORMATION,
        ALIAS_ALL_ACCESS
    },
    [SamDbGroupObject] =
    {
        READ_CONTROL | GROUP_READ_INFORMATION | GROUP_LIST_MEMBERS,
        GROUP_ALL_ACCESS
    },
    [SamDbUserObject] =
    {
        READ_CONTROL | USER_READ_GENERAL | USER_READ_PREFERENCES | USER_READ_LOGON | USER_READ_ACCOUNT |
        USER_CHANGE_PASSWORD | USER_LIST_GROUPS | USER_READ_GROUP_INFORMATION,
        USER_ALL_ACCESS
    },
};

static BOOLEAN
SampIsMember(IN HANDLE Token,
             IN ULONG FirstRid,
             IN ULONG SecondRid)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    PSID Sid;
    BOOL Member = FALSE;

    if (!NT_SUCCESS(RtlAllocateAndInitializeSid(&NtAuthority, SecondRid ? 2 : 1,
                                                FirstRid, SecondRid, 0, 0, 0, 0, 0, 0, &Sid)))
        return FALSE;
    if (!CheckTokenMembership(Token, Sid, &Member))
        Member = FALSE;
    RtlFreeSid(Sid);
    return !!Member;
}

/* Whether the one who called us over RPC is an administrator or the system */
static BOOLEAN
SampIsClientAdministrator(VOID)
{
    RPC_STATUS RpcStatus;
    HANDLE Token;
    BOOLEAN Result = FALSE;

    RpcStatus = RpcImpersonateClient(NULL);
    if (RpcStatus == RPC_S_NO_CALL_ACTIVE)
        return TRUE; /* The security subsystem itself */
    if (RpcStatus != RPC_S_OK)
    {
        ERR("RpcImpersonateClient() failed (Error %ld)\n", RpcStatus);
        return FALSE;
    }

    if (NT_SUCCESS(NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, &Token)))
    {
        Result = SampIsMember(Token, SECURITY_LOCAL_SYSTEM_RID, 0) ||
                 SampIsMember(Token, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS);
        NtClose(Token);
    }
    RpcRevertToSelf();
    return Result;
}

NTSTATUS
SampCheckClientAccess(IN PSAM_DB_OBJECT ParentObject,
                      IN SAM_DB_OBJECT_TYPE ObjectType,
                      IN OUT PACCESS_MASK DesiredAccess)
{
    ACCESS_MASK Allowed;

    if (ParentObject != NULL && ParentObject->Trusted)
        return STATUS_SUCCESS;

    /* Most callers only want to look */
    Allowed = Rights[ObjectType].Everybody;
    if ((*DesiredAccess & ~Allowed) == 0)
        return STATUS_SUCCESS;

    if (SampIsClientAdministrator())
        Allowed = Rights[ObjectType].All | ACCESS_SYSTEM_SECURITY;

    if (*DesiredAccess & MAXIMUM_ALLOWED)
        *DesiredAccess = (*DesiredAccess & ~MAXIMUM_ALLOWED) | (Allowed & ~ACCESS_SYSTEM_SECURITY);

    if (*DesiredAccess & ~Allowed)
    {
        WARN("Access 0x%08lx to object type %d denied\n", *DesiredAccess & ~Allowed, ObjectType);
        return STATUS_ACCESS_DENIED;
    }
    return STATUS_SUCCESS;
}

static VOID
SampProtectKey(IN HANDLE ParentKey,
               IN PUNICODE_STRING Name,
               IN PSECURITY_DESCRIPTOR SecurityDescriptor)
{
    union
    {
        KEY_BASIC_INFORMATION Info;
        UCHAR Bytes[sizeof(KEY_BASIC_INFORMATION) + 256 * sizeof(WCHAR)];
    } Buffer;
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING SubKey;
    ULONG_PTR Old[128];
    HANDLE Key;
    ULONG Index, Length;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, Name, OBJ_CASE_INSENSITIVE, ParentKey, NULL);
    Status = NtOpenKey(&Key, READ_CONTROL | WRITE_DAC | KEY_ENUMERATE_SUB_KEYS, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
    {
        WARN("Failed to open %wZ (Status 0x%08lx)\n", Name, Status);
        return;
    }

    /* Not again at every start */
    Status = NtQuerySecurityObject(Key, DACL_SECURITY_INFORMATION, Old, sizeof(Old), &Length);
    if (!NT_SUCCESS(Status) ||
        !(((PISECURITY_DESCRIPTOR_RELATIVE)Old)->Control & SE_DACL_PROTECTED))
    {
        Status = NtSetSecurityObject(Key, DACL_SECURITY_INFORMATION, SecurityDescriptor);
        if (!NT_SUCCESS(Status))
            ERR("Failed to protect %wZ (Status 0x%08lx)\n", Name, Status);
    }

    for (Index = 0;
         NT_SUCCESS(NtEnumerateKey(Key, Index, KeyBasicInformation, &Buffer, sizeof(Buffer), &Length));
         Index++)
    {
        SubKey.Buffer = Buffer.Info.Name;
        SubKey.Length = SubKey.MaximumLength = (USHORT)Buffer.Info.NameLength;
        SampProtectKey(Key, &SubKey, SecurityDescriptor);
    }
    NtClose(Key);
}

/* The hashes of the passwords and the system's secrets are nobody's business */
VOID
SampProtectRegistry(VOID)
{
    static UNICODE_STRING Sam = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SAM");
    static UNICODE_STRING Security = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SECURITY");
    PSECURITY_DESCRIPTOR SecurityDescriptor;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;CI;KA;;;SY)(A;CI;RCWD;;;BA)",
                                                              SDDL_REVISION_1,
                                                              &SecurityDescriptor,
                                                              NULL))
    {
        ERR("No security descriptor (Error %lu)\n", GetLastError());
        return;
    }
    SampProtectKey(NULL, &Sam, SecurityDescriptor);
    SampProtectKey(NULL, &Security, SecurityDescriptor);
    LocalFree(SecurityDescriptor);
}
