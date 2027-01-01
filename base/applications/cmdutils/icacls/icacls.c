/*
 * PROJECT:     PawOS icacls
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shows and changes who may use files and folders
 *
 * The list is always worked out here in full, entries from the parent folder
 * included, and then stored as it is. Nothing depends on others filling it in.
 */

#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <wincon.h>
#include <sddl.h>
#include <conutils.h>

#define INHERIT_BITS (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | NO_PROPAGATE_INHERIT_ACE | INHERIT_ONLY_ACE)

typedef enum { opGrant, opReplace, opDeny, opRemove, opRemoveGrant, opRemoveDeny } OPERATION;
typedef struct { OPERATION Op; PSID Sid; DWORD Mask; BYTE Flags; } CHANGE;

/* A list of entries that grows. All entry kinds we touch have the ACCESS_ALLOWED_ACE layout. */
typedef struct { BYTE* Data; DWORD Size, Count; BOOL Bad; } LIST;

typedef struct { LPCWSTR Name; DWORD Mask; } RIGHT;
static const RIGHT Simple[] =
{
    { L"F", FILE_ALL_ACCESS },
    { L"M", FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE },
    { L"RX", FILE_GENERIC_READ | FILE_GENERIC_EXECUTE },
    { L"R", FILE_GENERIC_READ },
    { L"W", FILE_GENERIC_WRITE & ~READ_CONTROL },
    { L"D", DELETE | SYNCHRONIZE },
    { L"N", 0 },
};
static const RIGHT Single[] =
{
    { L"DE", DELETE }, { L"RC", READ_CONTROL }, { L"WDAC", WRITE_DAC }, { L"WO", WRITE_OWNER },
    { L"S", SYNCHRONIZE }, { L"AS", ACCESS_SYSTEM_SECURITY }, { L"MA", MAXIMUM_ALLOWED },
    { L"GR", GENERIC_READ }, { L"GW", GENERIC_WRITE }, { L"GE", GENERIC_EXECUTE }, { L"GA", GENERIC_ALL },
    { L"RD", FILE_READ_DATA }, { L"WD", FILE_WRITE_DATA }, { L"AD", FILE_APPEND_DATA },
    { L"REA", FILE_READ_EA }, { L"WEA", FILE_WRITE_EA }, { L"X", FILE_EXECUTE }, { L"DC", FILE_DELETE_CHILD },
    { L"RA", FILE_READ_ATTRIBUTES }, { L"WA", FILE_WRITE_ATTRIBUTES },
};

static CHANGE Changes[64];
static int ChangeCount;
static BOOL Recurse, Continue, Links, Quiet, Reset;
static WCHAR Inheritance; /* e, d, r or 0 */
static PSID NewOwner;
static DWORD Done, Failures;
static GENERIC_MAPPING Mapping = { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };

/* PARTS **********************************************************************/

static BOOL Known(BYTE Type)
{
    return Type == ACCESS_ALLOWED_ACE_TYPE || Type == ACCESS_DENIED_ACE_TYPE;
}

static void Add(LIST* List, const ACE_HEADER* Ace, BYTE Flags)
{
    BYTE* New = realloc(List->Data, List->Size + Ace->AceSize);
    if (!New || List->Size + Ace->AceSize > 0xFFFF - sizeof(ACL))
    {
        if (New)
            List->Data = New;
        List->Bad = TRUE;
        return;
    }
    List->Data = New;
    memcpy(New + List->Size, Ace, Ace->AceSize);
    ((ACE_HEADER*)(New + List->Size))->AceFlags = Flags;
    List->Size += Ace->AceSize;
    List->Count++;
}

static void AddNew(LIST* List, BYTE Type, BYTE Flags, DWORD Mask, PSID Sid)
{
    BYTE Buffer[sizeof(ACCESS_ALLOWED_ACE) + SECURITY_MAX_SID_SIZE];
    ACCESS_ALLOWED_ACE* Ace = (ACCESS_ALLOWED_ACE*)Buffer;
    DWORD Length = GetLengthSid(Sid);

    Ace->Header.AceType = Type;
    Ace->Header.AceSize = (WORD)(FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + Length);
    Ace->Mask = Mask;
    CopySid(Length, &Ace->SidStart, Sid);
    Add(List, &Ace->Header, Flags);
}

/* Is there an entry that says the same? Where it came from doesn't matter. */
static BOOL Has(const LIST* List, const ACE_HEADER* Ace, BYTE Flags)
{
    DWORD At;
    for (At = 0; At < List->Size; At += ((ACE_HEADER*)(List->Data + At))->AceSize)
    {
        const ACE_HEADER* Other = (ACE_HEADER*)(List->Data + At);
        if (Other->AceType == Ace->AceType && Other->AceSize == Ace->AceSize &&
            !((Other->AceFlags ^ Flags) & ~INHERITED_ACE) &&
            !memcmp(Other + 1, Ace + 1, Ace->AceSize - sizeof(*Ace)))
            return TRUE;
    }
    return FALSE;
}

static BOOL AddAll(LIST* List, const LIST* More)
{
    DWORD At;
    for (At = 0; At < More->Size; At += ((ACE_HEADER*)(More->Data + At))->AceSize)
        Add(List, (ACE_HEADER*)(More->Data + At), ((ACE_HEADER*)(More->Data + At))->AceFlags);
    return !List->Bad && !More->Bad;
}

static PSECURITY_DESCRIPTOR Read(LPCWSTR Path, SECURITY_INFORMATION What)
{
    PSECURITY_DESCRIPTOR Descriptor;
    DWORD Size = 0;

    GetFileSecurityW(Path, What, NULL, 0, &Size);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return NULL;
    Descriptor = malloc(Size);
    if (Descriptor && !GetFileSecurityW(Path, What, Descriptor, Size, &Size))
    {
        DWORD Error = GetLastError();
        free(Descriptor);
        SetLastError(Error);
        return NULL;
    }
    return Descriptor;
}

static PACL Dacl(PSECURITY_DESCRIPTOR Descriptor)
{
    PACL Acl = NULL;
    BOOL Present = FALSE, Defaulted;

    if (!Descriptor || !GetSecurityDescriptorDacl(Descriptor, &Present, &Acl, &Defaulted) || !Present)
        return NULL;
    return Acl;
}

/* What a file or folder gets from the folder it lies in */
static BOOL FromParent(LPCWSTR Path, BOOL Folder, LIST* List)
{
    PSECURITY_DESCRIPTOR Descriptor;
    ACE_HEADER* Ace;
    WCHAR* Full;
    WCHAR* Slash;
    PACL Acl;
    DWORD Length, i;

    Length = GetFullPathNameW(Path, 0, NULL, NULL);
    Full = malloc((Length + 2) * sizeof(WCHAR));
    if (!Full || !GetFullPathNameW(Path, Length + 1, Full, NULL))
    {
        free(Full);
        return FALSE;
    }
    Length = (DWORD)wcslen(Full);
    if (Length <= 3) /* a whole drive has no parent */
    {
        free(Full);
        return TRUE;
    }
    if (Full[Length - 1] == L'\\')
        Full[Length - 1] = 0;
    Slash = wcsrchr(Full, L'\\');
    if (!Slash)
    {
        free(Full);
        return FALSE;
    }
    Slash[1] = 0;
    Descriptor = Read(Full, DACL_SECURITY_INFORMATION);
    free(Full);
    if (!Descriptor)
        return FALSE;
    Acl = Dacl(Descriptor);
    for (i = 0; Acl && i < Acl->AceCount; i++)
    {
        BYTE Flags;
        if (!GetAce(Acl, i, (LPVOID*)&Ace))
            break;
        Flags = Ace->AceFlags;
        if (Folder)
        {
            if (Flags & CONTAINER_INHERIT_ACE)
                Flags &= ~INHERIT_ONLY_ACE;
            else if ((Flags & OBJECT_INHERIT_ACE) && !(Flags & NO_PROPAGATE_INHERIT_ACE))
                Flags |= INHERIT_ONLY_ACE;
            else
                continue;
            if (Flags & NO_PROPAGATE_INHERIT_ACE)
                Flags &= ~INHERIT_BITS;
        }
        else
        {
            if (!(Flags & OBJECT_INHERIT_ACE))
                continue;
            Flags &= ~INHERIT_BITS;
        }
        if (!Has(List, Ace, Flags))
            Add(List, Ace, Flags | INHERITED_ACE);
    }
    free(Descriptor);
    return !List->Bad;
}

static BOOL Store(LPCWSTR Path, LIST* List, BOOL Protected)
{
    SECURITY_DESCRIPTOR Descriptor;
    SECURITY_DESCRIPTOR_CONTROL Control = SE_DACL_AUTO_INHERITED | SE_DACL_AUTO_INHERIT_REQ;
    DWORD Size = sizeof(ACL) + List->Size;
    PACL Acl;
    BOOL Ret;

    if (List->Bad || !(Acl = malloc(Size)))
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    InitializeAcl(Acl, Size, ACL_REVISION);
    if (List->Count)
        memcpy(Acl + 1, List->Data, List->Size);
    Acl->AceCount = (WORD)List->Count;
    InitializeSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorDacl(&Descriptor, TRUE, Acl, FALSE);
    if (Protected)
        Control |= SE_DACL_PROTECTED;
    SetSecurityDescriptorControl(&Descriptor, Control | SE_DACL_PROTECTED, Control);
    Ret = SetFileSecurityW(Path, DACL_SECURITY_INFORMATION, &Descriptor);
    free(Acl);
    return Ret;
}

static BOOL Same(PACL Acl, LIST* List)
{
    DWORD Size = 0, i;
    ACE_HEADER* Ace;

    if (!Acl || Acl->AceCount != List->Count)
        return FALSE;
    for (i = 0; i < Acl->AceCount; i++)
    {
        if (!GetAce(Acl, i, (LPVOID*)&Ace) || Size + Ace->AceSize > List->Size ||
            memcmp(Ace, List->Data + Size, Ace->AceSize))
            return FALSE;
        Size += Ace->AceSize;
    }
    return TRUE;
}

typedef BOOL (*VISIT)(LPCWSTR Path, BOOL Folder, BOOL Link);

/* Calls Visit for all that lies directly in Folder and fits Pattern */
static BOOL Each(LPCWSTR Folder, LPCWSTR Pattern, VISIT Visit, BOOL* Found)
{
    size_t Length = wcslen(Folder);
    LPWSTR Path = malloc((Length + MAX_PATH + 2) * sizeof(WCHAR));
    WIN32_FIND_DATAW Data;
    HANDLE Find;
    BOOL Go = TRUE;

    if (!Path)
        return FALSE;
    wcscpy(Path, Folder);
    if (Length && Path[Length - 1] != L'\\' && Path[Length - 1] != L'/' && Path[Length - 1] != L':')
        Path[Length++] = L'\\';
    wcscpy(Path + Length, Pattern);
    Find = FindFirstFileW(Path, &Data);
    if (Find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp(Data.cFileName, L".") || !wcscmp(Data.cFileName, L".."))
                continue;
            if (Found)
                *Found = TRUE;
            wcscpy(Path + Length, Data.cFileName);
            Go = Visit(Path, !!(Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY),
                       !!(Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT));
        } while (Go && FindNextFileW(Find, &Data));
        FindClose(Find);
    }
    free(Path);
    return Go;
}

/* The folder above changed: renew the entries that come from it */
static BOOL Renew(LPCWSTR Path, BOOL Folder, BOOL Link)
{
    PSECURITY_DESCRIPTOR Descriptor = Read(Path, DACL_SECURITY_INFORMATION);
    SECURITY_DESCRIPTOR_CONTROL Control;
    LIST List = { 0 }, Parent = { 0 };
    ACE_HEADER* Ace;
    DWORD Revision, i;
    PACL Acl = Dacl(Descriptor);

    if (Acl && GetSecurityDescriptorControl(Descriptor, &Control, &Revision) && !(Control & SE_DACL_PROTECTED) &&
        FromParent(Path, Folder, &Parent))
    {
        for (i = 0; i < Acl->AceCount; i++)
            if (GetAce(Acl, i, (LPVOID*)&Ace) && !(Ace->AceFlags & INHERITED_ACE) && !Has(&Parent, Ace, Ace->AceFlags))
                Add(&List, Ace, Ace->AceFlags);
        if (AddAll(&List, &Parent) && !Same(Acl, &List) && Store(Path, &List, FALSE) && Folder && !Link)
            Each(Path, L"*", Renew, NULL);
    }
    free(Parent.Data);
    free(List.Data);
    free(Descriptor);
    return TRUE;
}

/* SHOW ***********************************************************************/

static void Show(LPCWSTR Path, PACL Acl)
{
    int Indent = (int)wcslen(Path), n = 0;
    ACCESS_ALLOWED_ACE* Ace;
    DWORD i, k;

    ConPuts(StdOut, Path);
    if (!Acl)
        ConPuts(StdOut, L" Everyone:(F)\n");
    for (i = 0; Acl && i < Acl->AceCount; i++)
    {
        WCHAR Name[256], Domain[256], Rights[200] = L"";
        DWORD NameSize = 256, DomainSize = 256, Mask;
        LPWSTR Text = NULL;
        SID_NAME_USE Use;
        BYTE Flags;

        if (!GetAce(Acl, i, (LPVOID*)&Ace) || !Known(Ace->Header.AceType))
            continue;
        ConPrintf(StdOut, L"%*s ", n++ ? Indent : 0, L"");
        if (LookupAccountSidW(NULL, &Ace->SidStart, Name, &NameSize, Domain, &DomainSize, &Use))
            ConPrintf(StdOut, *Domain ? L"%s\\%s:" : L"%s%s:", Domain, Name);
        else if (ConvertSidToStringSidW(&Ace->SidStart, &Text))
        {
            ConPrintf(StdOut, L"%s:", Text);
            LocalFree(Text);
        }
        Flags = Ace->Header.AceFlags;
        ConPrintf(StdOut, L"%s%s%s%s%s", Flags & INHERITED_ACE ? L"(I)" : L"", Flags & OBJECT_INHERIT_ACE ? L"(OI)" : L"",
                  Flags & CONTAINER_INHERIT_ACE ? L"(CI)" : L"", Flags & INHERIT_ONLY_ACE ? L"(IO)" : L"",
                  Flags & NO_PROPAGATE_INHERIT_ACE ? L"(NP)" : L"");
        Mask = Ace->Mask;
        if (Ace->Header.AceType == ACCESS_DENIED_ACE_TYPE)
        {
            if ((Mask | SYNCHRONIZE) == FILE_ALL_ACCESS)
            {
                ConPuts(StdOut, L"(N)\n");
                continue;
            }
            ConPuts(StdOut, L"(DENY)");
        }
        for (k = 0; k < _countof(Simple) - 1; k++)
            if ((Mask | SYNCHRONIZE) == (Simple[k].Mask | SYNCHRONIZE))
                break;
        if (k < _countof(Simple) - 1)
            wcscpy(Rights, Simple[k].Name);
        else
            for (k = 0; k < _countof(Single); k++)
                if (Mask & Single[k].Mask)
                {
                    if (*Rights)
                        wcscat(Rights, L",");
                    wcscat(Rights, Single[k].Name);
                }
        ConPrintf(StdOut, L"(%s)\n", Rights);
    }
    if (Acl && !n)
        ConPuts(StdOut, L"\n");
    ConPuts(StdOut, L"\n");
}

/* CHANGE *********************************************************************/

static BOOL Hit(const ACE_HEADER* Ace)
{
    PSID Sid = &((ACCESS_ALLOWED_ACE*)Ace)->SidStart;
    BOOL Allow = Ace->AceType == ACCESS_ALLOWED_ACE_TYPE;
    int i;

    if (!Known(Ace->AceType))
        return FALSE;
    for (i = 0; i < ChangeCount; i++)
    {
        if (!EqualSid(Sid, Changes[i].Sid))
            continue;
        if (Changes[i].Op == opRemove || (Allow && (Changes[i].Op == opRemoveGrant || Changes[i].Op == opReplace)) ||
            (!Allow && Changes[i].Op == opRemoveDeny))
            return TRUE;
    }
    return FALSE;
}

static BOOL Change(LPCWSTR Path, BOOL Folder, BOOL Link)
{
    PSECURITY_DESCRIPTOR Descriptor = Read(Path, DACL_SECURITY_INFORMATION);
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    LIST List = { 0 }, Parent = { 0 };
    ACE_HEADER* Ace;
    DWORD Revision, i, Pass;
    PACL Acl = Dacl(Descriptor);
    BOOL Ok = TRUE, Protected, Keep;
    int k;

    /* Somebody without the right to look may still have the right to change it */
    if (!Descriptor && !Reset)
        return FALSE;
    if (Descriptor)
        GetSecurityDescriptorControl(Descriptor, &Control, &Revision);
    Protected = !!(Control & SE_DACL_PROTECTED);
    if (Reset || Inheritance == L'e')
        Protected = FALSE;
    else if (Inheritance)
        Protected = TRUE;
    if (!Protected)
        Ok = FromParent(Path, Folder, &Parent);

    if (!Reset)
    {
        if (!Acl)
        {
            /* No list at all means that everybody may do everything. Keep that. */
            SID_IDENTIFIER_AUTHORITY World = { SECURITY_WORLD_SID_AUTHORITY };
            PSID Everyone;
            if (AllocateAndInitializeSid(&World, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &Everyone))
            {
                AddNew(&List, ACCESS_ALLOWED_ACE_TYPE, Folder ? OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE : 0, FILE_ALL_ACCESS, Everyone);
                FreeSid(Everyone);
            }
        }
        /* The order is: denied, allowed, then what comes from the parent */
        for (Pass = 0; Pass < 2; Pass++)
        {
            BYTE Type = Pass ? ACCESS_ALLOWED_ACE_TYPE : ACCESS_DENIED_ACE_TYPE;
            for (k = 0; k < ChangeCount; k++)
            {
                BYTE Flags = Folder ? Changes[k].Flags : 0;
                if ((Changes[k].Op == opDeny) == Pass || Changes[k].Op >= opRemove || (Pass && !Changes[k].Mask) ||
                    (!Folder && (Changes[k].Flags & INHERIT_ONLY_ACE)))
                    continue;
                AddNew(&List, Type, Flags, Changes[k].Mask, Changes[k].Sid);
            }
            for (i = 0; Acl && i < Acl->AceCount; i++)
            {
                if (!GetAce(Acl, i, (LPVOID*)&Ace) || (Ace->AceType == ACCESS_DENIED_ACE_TYPE) == Pass)
                    continue;
                Keep = !(Ace->AceFlags & INHERITED_ACE);
                if (!Keep && Inheritance == L'd')
                    Keep = TRUE; /* becomes the file's own */
                /* New files get copies of the folder's entries without the mark */
                if (!Keep || Hit(Ace) || Has(&Parent, Ace, Ace->AceFlags) || Has(&List, Ace, Ace->AceFlags))
                    continue;
                /* The same person with the same scope: one entry with both rights */
                for (k = 0; k < ChangeCount && Known(Ace->AceType); k++)
                    if (Changes[k].Op == (Pass ? opGrant : opDeny) && Changes[k].Flags == (Ace->AceFlags & INHERIT_BITS) &&
                        !((ACCESS_ALLOWED_ACE*)Ace)->Mask == !Changes[k].Mask &&
                        EqualSid(Changes[k].Sid, &((ACCESS_ALLOWED_ACE*)Ace)->SidStart) &&
                        (((ACCESS_ALLOWED_ACE*)Ace)->Mask | Changes[k].Mask) == Changes[k].Mask)
                        break;
                if (k < ChangeCount && Known(Ace->AceType))
                    continue;
                Add(&List, Ace, Ace->AceFlags & ~INHERITED_ACE);
            }
        }
    }
    Ok = Ok && AddAll(&List, &Parent) && Store(Path, &List, Protected);
    if (Ok && Folder && !Link && !Recurse)
        Each(Path, L"*", Renew, NULL);
    free(Parent.Data);
    free(List.Data);
    if (!Ok && Descriptor)
    {
        DWORD Error = GetLastError();
        free(Descriptor);
        SetLastError(Error);
        return FALSE;
    }
    free(Descriptor);
    return Ok;
}

static BOOL One(LPCWSTR Path, BOOL Folder, BOOL Link)
{
    BOOL Ok = TRUE, Work = ChangeCount || Reset || Inheritance;

    if (NewOwner)
    {
        SECURITY_DESCRIPTOR Descriptor;
        InitializeSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION);
        SetSecurityDescriptorOwner(&Descriptor, NewOwner, FALSE);
        Ok = SetFileSecurityW(Path, OWNER_SECURITY_INFORMATION, &Descriptor);
    }
    if (Ok && Work)
        Ok = Change(Path, Folder, Link);
    if (Ok && !Work && !NewOwner)
    {
        PSECURITY_DESCRIPTOR Descriptor = Read(Path, DACL_SECURITY_INFORMATION);
        Ok = Descriptor != NULL;
        if (Ok)
            Show(Path, Dacl(Descriptor));
        free(Descriptor);
    }
    else if (Ok && !Quiet)
        ConPrintf(StdOut, L"processed file: %s\n", Path);

    if (Ok)
        Done++;
    else
    {
        DWORD Error = GetLastError();
        Failures++;
        ConPrintf(StdErr, L"%s: ", Path);
        ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_SYSTEM, NULL, Error, LANG_USER_DEFAULT);
        if (!Continue)
            return FALSE;
    }
    if (Recurse && Folder && !Link)
        return Each(Path, L"*", One, NULL);
    return TRUE;
}

/* COMMAND LINE ***************************************************************/

static PSID FindSid(LPWSTR Name)
{
    BYTE* Sid = NULL;
    WCHAR Domain[256];
    DWORD Size = SECURITY_MAX_SID_SIZE, DomainSize = 256;
    SID_NAME_USE Use;

    if (*Name == L'*')
        return ConvertStringSidToSidW(Name + 1, (PSID*)&Sid) ? Sid : NULL;
    Sid = malloc(Size);
    if (Sid && LookupAccountNameW(NULL, Name, Sid, &Size, Domain, &DomainSize, &Use))
        return Sid;
    free(Sid);
    return ConvertStringSidToSidW(Name, (PSID*)&Sid) ? Sid : NULL;
}

static BOOL FindRight(LPCWSTR Name, size_t Length, const RIGHT* Table, int Count, DWORD* Mask)
{
    int i;
    for (i = 0; i < Count; i++)
        if (wcslen(Table[i].Name) == Length && !_wcsnicmp(Table[i].Name, Name, Length))
        {
            *Mask |= Table[i].Mask;
            return TRUE;
        }
    return FALSE;
}

/* (OI)(CI)F, (OI)(RX,W), F */
static BOOL ParseRights(LPCWSTR p, CHANGE* Item)
{
    BOOL Any = FALSE;

    while (*p)
    {
        BOOL Bracket = *p == L'(';
        size_t Length;
        if (Bracket)
            p++;
        for (;;)
        {
            Length = wcscspn(p, L",()");
            if (Length == 2 && Bracket && !_wcsnicmp(p, L"OI", 2))
                Item->Flags |= OBJECT_INHERIT_ACE;
            else if (Length == 2 && Bracket && !_wcsnicmp(p, L"CI", 2))
                Item->Flags |= CONTAINER_INHERIT_ACE;
            else if (Length == 2 && Bracket && !_wcsnicmp(p, L"IO", 2))
                Item->Flags |= INHERIT_ONLY_ACE;
            else if (Length == 2 && Bracket && !_wcsnicmp(p, L"NP", 2))
                Item->Flags |= NO_PROPAGATE_INHERIT_ACE;
            else if (FindRight(p, Length, Simple, _countof(Simple), &Item->Mask) ||
                     FindRight(p, Length, Single, _countof(Single), &Item->Mask))
                Any = TRUE;
            else
                return FALSE;
            p += Length;
            if (*p != L',')
                break;
            p++;
        }
        if (Bracket)
        {
            if (*p != L')')
                return FALSE;
            p++;
        }
    }
    MapGenericMask(&Item->Mask, &Mapping);
    if (Item->Mask && Item->Op != opDeny)
        Item->Mask |= SYNCHRONIZE;
    if (Item->Op == opDeny && !Item->Mask)
        Item->Mask = FILE_ALL_ACCESS;
    return Any;
}

static int Bad(LPCWSTR What)
{
    ConPrintf(StdErr, L"Invalid parameter \"%s\"\n", What);
    return ERROR_INVALID_PARAMETER;
}

static int Usage(void)
{
    ConPuts(StdOut,
        L"ICACLS name [changes] [/T] [/C] [/L] [/Q]\n\n"
        L"Shows who may use a file or folder, or changes it. * works in names.\n\n"
        L"  /grant[:r] who:rights    Allows it. With :r it replaces what was allowed before.\n"
        L"  /deny who:rights         Forbids it.\n"
        L"  /remove[:g|:d] who       Forgets what was allowed (g), forbidden (d), or both.\n"
        L"  /reset                   Only what the folder above says counts again.\n"
        L"  /inheritance:e|d|r       Takes over (e) the folder above, stops and keeps a copy (d),\n"
        L"                           or stops and forgets it (r).\n"
        L"  /setowner who            Makes somebody else the owner.\n\n"
        L"  /T  Also everything inside.      /C  Goes on after errors.\n"
        L"  /L  Links themselves.            /Q  Says less.\n\n"
        L"who is a name, or a number like *S-1-1-0.\n"
        L"rights are F (everything), M (change), RX (read and start), R, W, D or N (nothing),\n"
        L"or several in brackets, like (RD,WD,X).\n"
        L"For folders, (OI) passes it on to files and (CI) to folders inside,\n"
        L"(IO) means only inside, (NP) only one level.\n");
    return 0;
}

static void Enable(LPCWSTR Name)
{
    HANDLE Token;
    TOKEN_PRIVILEGES Privileges = { 1 };

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
        return;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, Name, &Privileges.Privileges[0].Luid))
        AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL);
    CloseHandle(Token);
}

int wmain(int argc, WCHAR* argv[])
{
    LPWSTR File, Pattern, p;
    BOOL Found = FALSE;
    int i;

    ConInitStdStreams();
    if (argc < 2 || !wcscmp(argv[1], L"/?"))
        return Usage();
    File = argv[1];

    for (i = 2; i < argc; i++)
    {
        LPWSTR Arg = argv[i];
        OPERATION Op;

        if (!_wcsicmp(Arg, L"/T")) { Recurse = TRUE; continue; }
        if (!_wcsicmp(Arg, L"/C")) { Continue = TRUE; continue; }
        if (!_wcsicmp(Arg, L"/L")) { Links = TRUE; continue; }
        if (!_wcsicmp(Arg, L"/Q")) { Quiet = TRUE; continue; }
        if (!_wcsicmp(Arg, L"/reset")) { Reset = TRUE; continue; }
        if (!_wcsnicmp(Arg, L"/inheritance:", 13))
        {
            Inheritance = towlower(Arg[13]);
            if (!Inheritance || !wcschr(L"edr", Inheritance) || Arg[14])
                return Bad(Arg);
            continue;
        }
        if (!_wcsicmp(Arg, L"/setowner") && i + 1 < argc)
        {
            NewOwner = FindSid(argv[++i]);
            if (!NewOwner)
                goto NoSid;
            continue;
        }
        if (!_wcsicmp(Arg, L"/grant")) Op = opGrant;
        else if (!_wcsicmp(Arg, L"/grant:r")) Op = opReplace;
        else if (!_wcsicmp(Arg, L"/deny")) Op = opDeny;
        else if (!_wcsicmp(Arg, L"/remove")) Op = opRemove;
        else if (!_wcsicmp(Arg, L"/remove:g")) Op = opRemoveGrant;
        else if (!_wcsicmp(Arg, L"/remove:d")) Op = opRemoveDeny;
        else
            return Bad(Arg);
        if (i + 1 >= argc || argv[i + 1][0] == L'/')
            return Bad(Arg);
        while (i + 1 < argc && argv[i + 1][0] != L'/')
        {
            CHANGE* Item = &Changes[ChangeCount];
            if (ChangeCount == _countof(Changes))
                return Bad(argv[i + 1]);
            Arg = argv[++i];
            Item->Op = Op;
            if (Op < opRemove)
            {
                p = wcsrchr(Arg, L':');
                if (!p || !ParseRights(p + 1, Item))
                    return Bad(Arg);
                *p = 0;
            }
            Item->Sid = FindSid(Arg);
            if (!Item->Sid)
            {
                i--;
                goto NoSid;
            }
            ChangeCount++;
        }
        continue;
NoSid:
        ConPrintf(StdErr, L"%s: ", argv[i + 0]);
        ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_SYSTEM, NULL, ERROR_NONE_MAPPED, LANG_USER_DEFAULT);
        ConPuts(StdOut, L"Successfully processed 0 files; Failed processing 1 files\n");
        return ERROR_NONE_MAPPED;
    }
    if (Reset && (ChangeCount || Inheritance))
        return Bad(L"/reset");

    if (ChangeCount || Reset || Inheritance || NewOwner)
    {
        Enable(SE_TAKE_OWNERSHIP_NAME);
        Enable(SE_RESTORE_NAME);
        Enable(SE_BACKUP_NAME);
    }

    if (wcspbrk(File, L"*?"))
    {
        LPWSTR Folder = _wcsdup(File);
        if (!Folder)
            return ERROR_NOT_ENOUGH_MEMORY;
        for (Pattern = p = File; *p; p++)
            if (*p == L'\\' || *p == L'/' || *p == L':')
                Pattern = p + 1;
        Folder[Pattern - File] = 0;
        Each(Folder, Pattern, One, &Found);
        free(Folder);
    }
    else
    {
        DWORD Attributes = GetFileAttributesW(File);
        Found = Attributes != INVALID_FILE_ATTRIBUTES || GetLastError() == ERROR_ACCESS_DENIED;
        if (Attributes == INVALID_FILE_ATTRIBUTES)
            Attributes = 0;
        if (Found)
            One(File, !!(Attributes & FILE_ATTRIBUTE_DIRECTORY), !!(Attributes & FILE_ATTRIBUTE_REPARSE_POINT));
    }
    if (!Found)
    {
        Failures++;
        ConPrintf(StdErr, L"%s: ", File);
        ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_SYSTEM, NULL, ERROR_FILE_NOT_FOUND, LANG_USER_DEFAULT);
    }
    ConPrintf(StdOut, L"Successfully processed %lu files; Failed processing %lu files\n", Done, Failures);
    return Failures ? (Found ? ERROR_ACCESS_DENIED : ERROR_FILE_NOT_FOUND) : 0;
}
