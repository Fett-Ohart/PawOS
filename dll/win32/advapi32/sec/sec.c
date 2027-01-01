/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS system libraries
 * FILE:            lib/advapi32/sec/sec.c
 * PURPOSE:         Security descriptor functions
 * PROGRAMMER:      Ariadne ( ariadne@xs4all.nl)
 *                  Steven Edwards ( Steven_Ed4153@yahoo.com )
 *                  Andrew Greenwood ( silverblade_uk@hotmail.com )
 * UPDATE HISTORY:
 *                  Created 01/11/98
 */

#include <advapi32.h>
WINE_DEFAULT_DEBUG_CHANNEL(advapi);

/*
 * @implemented
 */
BOOL
WINAPI
GetSecurityDescriptorControl(PSECURITY_DESCRIPTOR pSecurityDescriptor,
                             PSECURITY_DESCRIPTOR_CONTROL pControl,
                             LPDWORD lpdwRevision)
{
    NTSTATUS Status;

    Status = RtlGetControlSecurityDescriptor(pSecurityDescriptor,
                                             pControl,
                                             (PULONG)lpdwRevision);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}


/*
 * @implemented
 */
BOOL
WINAPI
GetSecurityDescriptorDacl(PSECURITY_DESCRIPTOR pSecurityDescriptor,
                          LPBOOL lpbDaclPresent,
                          PACL *pDacl,
                          LPBOOL lpbDaclDefaulted)
{
    BOOLEAN DaclPresent;
    BOOLEAN DaclDefaulted;
    NTSTATUS Status;

    Status = RtlGetDaclSecurityDescriptor(pSecurityDescriptor,
                                          &DaclPresent,
                                          pDacl,
                                          &DaclDefaulted);
    *lpbDaclPresent = (BOOL)DaclPresent;
    *lpbDaclDefaulted = (BOOL)DaclDefaulted;

    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}


/*
 * @implemented
 */
BOOL
WINAPI
GetSecurityDescriptorGroup(PSECURITY_DESCRIPTOR pSecurityDescriptor,
                           PSID *pGroup,
                           LPBOOL lpbGroupDefaulted)
{
    BOOLEAN GroupDefaulted;
    NTSTATUS Status;

    Status = RtlGetGroupSecurityDescriptor(pSecurityDescriptor,
                                           pGroup,
                                           &GroupDefaulted);
    *lpbGroupDefaulted = (BOOL)GroupDefaulted;

    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}


/*
 * @implemented
 */
BOOL
WINAPI
GetSecurityDescriptorOwner(PSECURITY_DESCRIPTOR pSecurityDescriptor,
                           PSID *pOwner,
                           LPBOOL lpbOwnerDefaulted)
{
    BOOLEAN OwnerDefaulted;
    NTSTATUS Status;

    Status = RtlGetOwnerSecurityDescriptor(pSecurityDescriptor,
                                           pOwner,
                                           &OwnerDefaulted);
    *lpbOwnerDefaulted = (BOOL)OwnerDefaulted;

    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}


/*
 * @implemented
 */
DWORD
WINAPI
GetSecurityDescriptorRMControl(PSECURITY_DESCRIPTOR SecurityDescriptor,
                               PUCHAR RMControl)
{
    if (!RtlGetSecurityDescriptorRMControl(SecurityDescriptor,
                                           RMControl))
        return ERROR_INVALID_DATA;

    return ERROR_SUCCESS;
}


/*
 * @implemented
 */
BOOL
WINAPI
GetSecurityDescriptorSacl(PSECURITY_DESCRIPTOR pSecurityDescriptor,
                          LPBOOL lpbSaclPresent,
                          PACL *pSacl,
                          LPBOOL lpbSaclDefaulted)
{
    BOOLEAN SaclPresent;
    BOOLEAN SaclDefaulted;
    NTSTATUS Status;

    Status = RtlGetSaclSecurityDescriptor(pSecurityDescriptor,
                                          &SaclPresent,
                                          pSacl,
                                          &SaclDefaulted);
    *lpbSaclPresent = (BOOL)SaclPresent;
    *lpbSaclDefaulted = (BOOL)SaclDefaulted;

    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}

/*
 * @implemented
 */
BOOL
WINAPI
IsValidSecurityDescriptor(PSECURITY_DESCRIPTOR pSecurityDescriptor)
{
    BOOLEAN Result;

    Result = RtlValidSecurityDescriptor (pSecurityDescriptor);
    if (Result == FALSE)
        SetLastError(RtlNtStatusToDosError(STATUS_INVALID_SECURITY_DESCR));

    return (BOOL)Result;
}

/*
 * @implemented
 */
BOOL
WINAPI
MakeAbsoluteSD2(IN OUT PSECURITY_DESCRIPTOR pSelfRelativeSecurityDescriptor,
                OUT LPDWORD lpdwBufferSize)
{
    NTSTATUS Status;

    Status = RtlSelfRelativeToAbsoluteSD2(pSelfRelativeSecurityDescriptor,
                                          lpdwBufferSize);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}


/*
 * @implemented
 */
BOOL
WINAPI
MakeSelfRelativeSD(PSECURITY_DESCRIPTOR pAbsoluteSecurityDescriptor,
                   PSECURITY_DESCRIPTOR pSelfRelativeSecurityDescriptor,
                   LPDWORD lpdwBufferLength)
{
    NTSTATUS Status;

    Status = RtlAbsoluteToSelfRelativeSD(pAbsoluteSecurityDescriptor,
                                         pSelfRelativeSecurityDescriptor,
                                         (PULONG)lpdwBufferLength);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}


/*
 * @implemented
 */
BOOL
WINAPI
SetSecurityDescriptorControl(PSECURITY_DESCRIPTOR pSecurityDescriptor,
                             SECURITY_DESCRIPTOR_CONTROL ControlBitsOfInterest,
                             SECURITY_DESCRIPTOR_CONTROL ControlBitsToSet)
{
    NTSTATUS Status;

    Status = RtlSetControlSecurityDescriptor(pSecurityDescriptor,
                                             ControlBitsOfInterest,
                                             ControlBitsToSet);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}


/*
 * @implemented
 */
BOOL
WINAPI
SetSecurityDescriptorDacl(PSECURITY_DESCRIPTOR pSecurityDescriptor,
                          BOOL bDaclPresent,
                          PACL pDacl,
                          BOOL bDaclDefaulted)
{
    NTSTATUS Status;

    Status = RtlSetDaclSecurityDescriptor(pSecurityDescriptor,
                                          bDaclPresent,
                                          pDacl,
                                          bDaclDefaulted);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}


/*
 * @implemented
 */
BOOL
WINAPI
SetSecurityDescriptorGroup(PSECURITY_DESCRIPTOR pSecurityDescriptor,
                           PSID pGroup,
                           BOOL bGroupDefaulted)
{
    NTSTATUS Status;

    Status = RtlSetGroupSecurityDescriptor(pSecurityDescriptor,
                                           pGroup,
                                           bGroupDefaulted);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}


/*
 * @implemented
 */
BOOL
WINAPI
SetSecurityDescriptorOwner(PSECURITY_DESCRIPTOR pSecurityDescriptor,
                           PSID pOwner,
                           BOOL bOwnerDefaulted)
{
    NTSTATUS Status;

    Status = RtlSetOwnerSecurityDescriptor(pSecurityDescriptor,
                                           pOwner,
                                           bOwnerDefaulted);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}


/*
 * @implemented
 */
DWORD
WINAPI
SetSecurityDescriptorRMControl(PSECURITY_DESCRIPTOR SecurityDescriptor,
                               PUCHAR RMControl)
{
    RtlSetSecurityDescriptorRMControl(SecurityDescriptor,
                                      RMControl);

    return ERROR_SUCCESS;
}


/*
 * @implemented
 */
BOOL
WINAPI
SetSecurityDescriptorSacl(PSECURITY_DESCRIPTOR pSecurityDescriptor,
                          BOOL bSaclPresent,
                          PACL pSacl,
                          BOOL bSaclDefaulted)
{
    NTSTATUS Status;

    Status = RtlSetSaclSecurityDescriptor(pSecurityDescriptor,
                                          bSaclPresent,
                                          pSacl,
                                          bSaclDefaulted);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}


/*
 * @implemented
 */
VOID
WINAPI
QuerySecurityAccessMask(IN SECURITY_INFORMATION SecurityInformation,
                        OUT LPDWORD DesiredAccess)
{
    *DesiredAccess = 0;

    if (SecurityInformation & (OWNER_SECURITY_INFORMATION |
                               GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION))
    {
        *DesiredAccess |= READ_CONTROL;
    }

    if (SecurityInformation & SACL_SECURITY_INFORMATION)
        *DesiredAccess |= ACCESS_SYSTEM_SECURITY;
}


/*
 * @implemented
 */
VOID
WINAPI
SetSecurityAccessMask(IN SECURITY_INFORMATION SecurityInformation,
                      OUT LPDWORD DesiredAccess)
{
    *DesiredAccess = 0;

    if (SecurityInformation & (OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION))
        *DesiredAccess |= WRITE_OWNER;

    if (SecurityInformation & DACL_SECURITY_INFORMATION)
        *DesiredAccess |= WRITE_DAC;

    if (SecurityInformation & SACL_SECURITY_INFORMATION)
        *DesiredAccess |= ACCESS_SYSTEM_SECURITY;
}


/*
 * @unimplemented
 */
BOOL
WINAPI
ConvertToAutoInheritPrivateObjectSecurity(IN PSECURITY_DESCRIPTOR ParentDescriptor,
                                          IN PSECURITY_DESCRIPTOR CurrentSecurityDescriptor,
                                          OUT PSECURITY_DESCRIPTOR* NewSecurityDescriptor,
                                          IN GUID* ObjectType,
                                          IN BOOLEAN IsDirectoryObject,
                                          IN PGENERIC_MAPPING GenericMapping)
{
    UNIMPLEMENTED;
    return FALSE;
}


/* Turns a list of entries into an ACL, on top of an old one */
static
DWORD
BuildAcl(IN BOOL Ansi,
         IN ULONG Count,
         IN PVOID Entries,
         IN PACL OldAcl  OPTIONAL,
         OUT PACL* NewAcl)
{
    return Ansi ? SetEntriesInAclA(Count, Entries, OldAcl, NewAcl)
                : SetEntriesInAclW(Count, Entries, OldAcl, NewAcl);
}

/* A trustee can be a name, a SID and more. Building an ACL with one entry
 * looks it up; the entry holds the SID then. */
static
DWORD
BuildAclForTrustee(IN BOOL Ansi,
                   IN PVOID Trustee,
                   OUT PACL* Acl,
                   OUT PSID* Sid)
{
    EXPLICIT_ACCESSW Entry = { 0 };
    PACCESS_ALLOWED_ACE Ace;
    DWORD Error;

    /* Both kinds of trustee are laid out alike */
    C_ASSERT(sizeof(TRUSTEE_A) == sizeof(TRUSTEE_W));
    Entry.grfAccessPermissions = GENERIC_READ;
    Entry.grfAccessMode = SET_ACCESS;
    Entry.Trustee = *(PTRUSTEE_W)Trustee;

    Error = BuildAcl(Ansi, 1, &Entry, NULL, Acl);
    if (Error != ERROR_SUCCESS)
        return Error;
    if (!GetAce(*Acl, 0, (LPVOID*)&Ace))
        return GetLastError();

    *Sid = (PSID)&Ace->SidStart;
    return ERROR_SUCCESS;
}

static
DWORD
BuildDescriptor(IN BOOL Ansi,
                IN PVOID Owner  OPTIONAL,
                IN PVOID Group  OPTIONAL,
                IN ULONG AccessCount,
                IN PVOID AccessEntries  OPTIONAL,
                IN ULONG AuditCount,
                IN PVOID AuditEntries  OPTIONAL,
                IN PSECURITY_DESCRIPTOR OldSD  OPTIONAL,
                OUT PULONG NewSize,
                OUT PSECURITY_DESCRIPTOR* NewSD)
{
    const SECURITY_DESCRIPTOR_CONTROL Inheritance = SE_DACL_PROTECTED | SE_SACL_PROTECTED |
                                                    SE_DACL_AUTO_INHERITED | SE_SACL_AUTO_INHERITED;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    SECURITY_DESCRIPTOR Absolute;
    PACL Dacl = NULL, Sacl = NULL, OwnerAcl = NULL, GroupAcl = NULL, NewDacl = NULL, NewSacl = NULL;
    BOOL HasDacl = FALSE, HasSacl = FALSE, DaclDefaulted = FALSE, SaclDefaulted = FALSE;
    BOOL OwnerDefaulted = FALSE, GroupDefaulted = FALSE;
    PSID OwnerSid = NULL, GroupSid = NULL;
    DWORD Error = ERROR_SUCCESS, Revision, Size = 0;

    if (!NewSize || !NewSD)
        return ERROR_INVALID_PARAMETER;

    if (OldSD)
    {
        if (!GetSecurityDescriptorControl(OldSD, &Control, &Revision))
            return GetLastError();
        if (!(Control & SE_SELF_RELATIVE))
            return ERROR_INVALID_SECURITY_DESCR;
        if (!GetSecurityDescriptorOwner(OldSD, &OwnerSid, &OwnerDefaulted) ||
            !GetSecurityDescriptorGroup(OldSD, &GroupSid, &GroupDefaulted) ||
            !GetSecurityDescriptorDacl(OldSD, &HasDacl, &Dacl, &DaclDefaulted) ||
            !GetSecurityDescriptorSacl(OldSD, &HasSacl, &Sacl, &SaclDefaulted))
            return GetLastError();
        if (!HasDacl) Dacl = NULL;
        if (!HasSacl) Sacl = NULL;
    }

    if (Owner)
    {
        Error = BuildAclForTrustee(Ansi, Owner, &OwnerAcl, &OwnerSid);
        if (Error != ERROR_SUCCESS) goto Done;
        OwnerDefaulted = FALSE;
    }
    if (Group)
    {
        Error = BuildAclForTrustee(Ansi, Group, &GroupAcl, &GroupSid);
        if (Error != ERROR_SUCCESS) goto Done;
        GroupDefaulted = FALSE;
    }
    if (AccessCount && AccessEntries)
    {
        Error = BuildAcl(Ansi, AccessCount, AccessEntries, Dacl, &NewDacl);
        if (Error != ERROR_SUCCESS) goto Done;
        Dacl = NewDacl;
        HasDacl = TRUE;
        DaclDefaulted = FALSE;
    }
    if (AuditCount && AuditEntries)
    {
        Error = BuildAcl(Ansi, AuditCount, AuditEntries, Sacl, &NewSacl);
        if (Error != ERROR_SUCCESS) goto Done;
        Sacl = NewSacl;
        HasSacl = TRUE;
        SaclDefaulted = FALSE;
    }

    if (!InitializeSecurityDescriptor(&Absolute, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorOwner(&Absolute, OwnerSid, OwnerDefaulted) ||
        !SetSecurityDescriptorGroup(&Absolute, GroupSid, GroupDefaulted) ||
        (HasDacl && !SetSecurityDescriptorDacl(&Absolute, TRUE, Dacl, DaclDefaulted)) ||
        (HasSacl && !SetSecurityDescriptorSacl(&Absolute, TRUE, Sacl, SaclDefaulted)) ||
        !SetSecurityDescriptorControl(&Absolute, Inheritance, Control & Inheritance))
    {
        Error = GetLastError();
        goto Done;
    }

    Size = RtlLengthSecurityDescriptor(&Absolute);
    *NewSD = LocalAlloc(LMEM_FIXED, Size);
    if (!*NewSD)
    {
        Error = ERROR_NOT_ENOUGH_MEMORY;
        goto Done;
    }
    if (!MakeSelfRelativeSD(&Absolute, *NewSD, &Size))
    {
        Error = GetLastError();
        LocalFree(*NewSD);
        *NewSD = NULL;
        goto Done;
    }
    *NewSize = Size;

Done:
    LocalFree(OwnerAcl);
    LocalFree(GroupAcl);
    LocalFree(NewDacl);
    LocalFree(NewSacl);
    return Error;
}

/*
 * @implemented
 */
DWORD
WINAPI
BuildSecurityDescriptorW(IN PTRUSTEE_W pOwner  OPTIONAL,
                         IN PTRUSTEE_W pGroup  OPTIONAL,
                         IN ULONG cCountOfAccessEntries,
                         IN PEXPLICIT_ACCESS_W pListOfAccessEntries  OPTIONAL,
                         IN ULONG cCountOfAuditEntries,
                         IN PEXPLICIT_ACCESS_W pListOfAuditEntries  OPTIONAL,
                         IN PSECURITY_DESCRIPTOR pOldSD  OPTIONAL,
                         OUT PULONG pSizeNewSD,
                         OUT PSECURITY_DESCRIPTOR* pNewSD)
{
    return BuildDescriptor(FALSE, pOwner, pGroup, cCountOfAccessEntries, pListOfAccessEntries,
                           cCountOfAuditEntries, pListOfAuditEntries, pOldSD, pSizeNewSD, pNewSD);
}

/*
 * @implemented
 */
DWORD
WINAPI
BuildSecurityDescriptorA(IN PTRUSTEE_A pOwner  OPTIONAL,
                         IN PTRUSTEE_A pGroup  OPTIONAL,
                         IN ULONG cCountOfAccessEntries,
                         IN PEXPLICIT_ACCESS_A pListOfAccessEntries  OPTIONAL,
                         IN ULONG cCountOfAuditEntries,
                         IN PEXPLICIT_ACCESS_A pListOfAuditEntries  OPTIONAL,
                         IN PSECURITY_DESCRIPTOR pOldSD  OPTIONAL,
                         OUT PULONG pSizeNewSD,
                         OUT PSECURITY_DESCRIPTOR* pNewSD)
{
    return BuildDescriptor(TRUE, pOwner, pGroup, cCountOfAccessEntries, pListOfAccessEntries,
                           cCountOfAuditEntries, pListOfAuditEntries, pOldSD, pSizeNewSD, pNewSD);
}

/* EOF */
