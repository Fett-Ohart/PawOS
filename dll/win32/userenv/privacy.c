/*
 * PROJECT:     PawOS User Environment
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Keeps everybody's files and settings to themselves
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Like in Windows: a profile folder and what is in HKEY_CURRENT_USER belong to
 * the user, the system and the administrators, nobody else gets in. Whoever
 * wants to can also keep the other administrators out ("Make my files private"
 * in User Accounts). That isn't a safe: an administrator can take a folder
 * over, but not by accident and not without leaving a trace.
 */

#include "precomp.h"
#include <sddl.h>

#define NDEBUG
#include <debug.h>

/* Below ProfileList\<SID>, once the folder and the settings were done */
#define DONE_VALUE L"PawPrivate"

typedef struct _PRIVACY
{
    PACL Folder;    /* for the profile folder itself */
    PACL Child;     /* what the folders and files in it inherit */
    PACL Leaf;
    BYTE Buffer[3][256];
} PRIVACY, *PPRIVACY;

static BOOL
BuildAcl(PACL Acl, DWORD Size, BYTE Flags, ACCESS_MASK Access, PSID User, BOOL KeepAdminsOut)
{
    BYTE SystemSid[SECURITY_MAX_SID_SIZE], AdminSid[SECURITY_MAX_SID_SIZE];
    DWORD Length = sizeof(SystemSid);

    if (!CreateWellKnownSid(WinLocalSystemSid, NULL, SystemSid, &Length))
        return FALSE;
    Length = sizeof(AdminSid);
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminSid, &Length))
        return FALSE;

    return InitializeAcl(Acl, Size, ACL_REVISION) &&
           AddAccessAllowedAceEx(Acl, ACL_REVISION, Flags, Access, User) &&
           AddAccessAllowedAceEx(Acl, ACL_REVISION, Flags, Access, SystemSid) &&
           (KeepAdminsOut || AddAccessAllowedAceEx(Acl, ACL_REVISION, Flags, Access, AdminSid));
}

static BOOL
BuildPrivacy(PPRIVACY Privacy, ACCESS_MASK Access, PSID User, BOOL KeepAdminsOut)
{
    const BYTE Down = CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE;

    Privacy->Folder = (PACL)Privacy->Buffer[0];
    Privacy->Child = (PACL)Privacy->Buffer[1];
    Privacy->Leaf = (PACL)Privacy->Buffer[2];
    return BuildAcl(Privacy->Folder, sizeof(Privacy->Buffer[0]), Down, Access, User, KeepAdminsOut) &&
           BuildAcl(Privacy->Child, sizeof(Privacy->Buffer[1]), Down | INHERITED_ACE, Access, User, KeepAdminsOut) &&
           BuildAcl(Privacy->Leaf, sizeof(Privacy->Buffer[2]), INHERITED_ACE, Access, User, KeepAdminsOut);
}

static BOOL
MakeDescriptor(PSECURITY_DESCRIPTOR Descriptor, PACL Acl, BOOL Top)
{
    /* Protected: what the folder above allows doesn't come in here */
    return InitializeSecurityDescriptor(Descriptor, SECURITY_DESCRIPTOR_REVISION) &&
           SetSecurityDescriptorDacl(Descriptor, TRUE, Acl, FALSE) &&
           SetSecurityDescriptorControl(Descriptor,
                                        SE_DACL_PROTECTED | SE_DACL_AUTO_INHERITED,
                                        Top ? SE_DACL_PROTECTED | SE_DACL_AUTO_INHERITED : SE_DACL_AUTO_INHERITED);
}

static BOOL
HasOwnRules(PCWSTR Path)
{
    BYTE Buffer[1024];
    SECURITY_DESCRIPTOR_CONTROL Control;
    DWORD Length, Revision;

    return GetFileSecurityW(Path, DACL_SECURITY_INFORMATION, (PSECURITY_DESCRIPTOR)Buffer, sizeof(Buffer), &Length) &&
           GetSecurityDescriptorControl((PSECURITY_DESCRIPTOR)Buffer, &Control, &Revision) &&
           (Control & SE_DACL_PROTECTED);
}

static DWORD
SetTree(PWSTR Path, SIZE_T Length, PPRIVACY Privacy)
{
    SECURITY_DESCRIPTOR ForFolders, ForFiles;
    WIN32_FIND_DATAW Data;
    DWORD Failed = 0;
    HANDLE hFind;

    if (Length + 3 >= MAX_PATH ||
        !MakeDescriptor(&ForFolders, Privacy->Child, FALSE) ||
        !MakeDescriptor(&ForFiles, Privacy->Leaf, FALSE))
    {
        return 1;
    }

    wcscpy(Path + Length, L"\\*");
    hFind = FindFirstFileW(Path, &Data);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        do
        {
            SIZE_T Name = wcslen(Data.cFileName);
            BOOL Folder = !!(Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);

            if (wcscmp(Data.cFileName, L".") == 0 || wcscmp(Data.cFileName, L"..") == 0)
                continue;
            if (Length + 1 + Name >= MAX_PATH)
            {
                Failed++;
                continue;
            }
            wcscpy(Path + Length + 1, Data.cFileName);
            if (HasOwnRules(Path))
                continue;
            if (!SetFileSecurityW(Path, DACL_SECURITY_INFORMATION, Folder ? &ForFolders : &ForFiles))
                Failed++;
            /* Never through a link to somewhere else */
            if (Folder && !(Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                Failed += SetTree(Path, Length + 1 + Name, Privacy);
        } while (FindNextFileW(hFind, &Data));
        FindClose(hFind);
    }
    Path[Length] = UNICODE_NULL;
    return Failed;
}

/*
 * Gives a folder and everything in it to one user. FALSE if the drive can't
 * keep people apart (FAT32, exFAT) or if it didn't work for the folder itself.
 */
BOOL
WINAPI
PawSetFolderPrivacy(
    _In_ PCWSTR FolderPath,
    _In_ PSID User,
    _In_ BOOL KeepAdminsOut)
{
    SECURITY_DESCRIPTOR Descriptor;
    WCHAR Path[MAX_PATH], Root[MAX_PATH];
    PRIVACY Privacy;
    DWORD Flags = 0, Failed;

    if (!FolderPath || !User || FAILED(StringCchCopyW(Path, _countof(Path), FolderPath)))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!GetVolumePathNameW(Path, Root, _countof(Root)) ||
        !GetVolumeInformationW(Root, NULL, 0, NULL, NULL, &Flags, NULL, 0))
    {
        return FALSE;
    }
    if (!(Flags & FILE_PERSISTENT_ACLS))
    {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }

    if (!BuildPrivacy(&Privacy, FILE_ALL_ACCESS, User, KeepAdminsOut) ||
        !MakeDescriptor(&Descriptor, Privacy.Folder, TRUE) ||
        !SetFileSecurityW(Path, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, &Descriptor))
    {
        DPRINT1("Can't make '%S' private, error %lu\n", Path, GetLastError());
        return FALSE;
    }

    Failed = SetTree(Path, wcslen(Path), &Privacy);
    if (Failed)
        DPRINT1("'%S' is private, but %lu of the things in it kept their own rules\n", Path, Failed);
    return TRUE;
}

static VOID
SetKeyTree(HKEY hKey, PSECURITY_DESCRIPTOR Descriptor)
{
    WCHAR Name[256];
    DWORD Index, Length;
    HKEY hSubKey;

    for (Index = 0; ; Index++)
    {
        Length = _countof(Name);
        if (RegEnumKeyExW(hKey, Index, Name, &Length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (RegOpenKeyExW(hKey, Name, REG_OPTION_OPEN_LINK, KEY_ENUMERATE_SUB_KEYS | WRITE_DAC, &hSubKey) != ERROR_SUCCESS)
            continue;
        RegSetKeySecurity(hSubKey, DACL_SECURITY_INFORMATION, Descriptor);
        SetKeyTree(hSubKey, Descriptor);
        RegCloseKey(hSubKey);
    }
}

/* WHAT BELONGS TO EVERYBODY ***************************************************/

/*
 * A new Btrfs drive lets everybody who is logged on change everything on it.
 * With that, a limited account could swap a system program for one of its own
 * and be anybody from then on. So these folders get the rules of Windows:
 * everybody can use what's in them, only administrators and the system change it.
 */
enum { SYSTEM_READ, SYSTEM_TEMP, SYSTEM_CLOSED };

static BOOL
BuildSystemAcl(PACL Acl, DWORD Size, BYTE Flags, BOOL Leaf, INT Kind)
{
    static const struct { WELL_KNOWN_SID_TYPE Type; ACCESS_MASK Access; INT Kind; BYTE Flags; } Rules[] =
    {
        { WinLocalSystemSid, FILE_ALL_ACCESS, -1, 0 },
        { WinBuiltinAdministratorsSid, FILE_ALL_ACCESS, -1, 0 },
        { WinWorldSid, FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, SYSTEM_READ, 0 },
        /* Everyone, not Users: guests and services belong to no such group. Make files there, but not see those of others */
        { WinWorldSid, FILE_TRAVERSE | FILE_READ_ATTRIBUTES | FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | SYNCHRONIZE, SYSTEM_TEMP, OBJECT_INHERIT_ACE },
        { WinCreatorOwnerSid, FILE_ALL_ACCESS, SYSTEM_TEMP, INHERIT_ONLY_ACE },
        { WinCreatorOwnerSid, FILE_ALL_ACCESS, SYSTEM_READ, INHERIT_ONLY_ACE },
    };
    BYTE Sid[SECURITY_MAX_SID_SIZE];
    DWORD Length;
    INT i;

    if (!InitializeAcl(Acl, Size, ACL_REVISION))
        return FALSE;
    for (i = 0; i < _countof(Rules); i++)
    {
        BYTE AceFlags = Flags;

        if (Rules[i].Kind != -1 && Rules[i].Kind != Kind)
            continue;
        if (Rules[i].Flags & INHERIT_ONLY_ACE)
        {
            if (Leaf)
                continue;
            AceFlags |= INHERIT_ONLY_ACE;
        }
        if (Rules[i].Flags & OBJECT_INHERIT_ACE)
        {
            /* For folders only */
            if (Leaf)
                continue;
            AceFlags &= ~OBJECT_INHERIT_ACE;
        }
        Length = sizeof(Sid);
        if (!CreateWellKnownSid(Rules[i].Type, NULL, Sid, &Length) ||
            !AddAccessAllowedAceEx(Acl, ACL_REVISION, AceFlags, Rules[i].Access, Sid))
        {
            return FALSE;
        }
    }
    return TRUE;
}

static VOID
ProtectFolder(PCWSTR Folder, PCWSTR Below, INT Kind)
{
    const BYTE Down = CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE;
    SECURITY_DESCRIPTOR Descriptor;
    WCHAR Path[MAX_PATH];
    PRIVACY Privacy;

    if (FAILED(StringCchCopyW(Path, _countof(Path), Folder)) || wcslen(Path) < 4 ||
        FAILED(StringCchCatW(Path, _countof(Path), Below)) || GetFileAttributesW(Path) == INVALID_FILE_ATTRIBUTES)
    {
        return;
    }

    Privacy.Folder = (PACL)Privacy.Buffer[0];
    Privacy.Child = (PACL)Privacy.Buffer[1];
    Privacy.Leaf = (PACL)Privacy.Buffer[2];
    if (BuildSystemAcl(Privacy.Folder, sizeof(Privacy.Buffer[0]), Down, FALSE, Kind) &&
        BuildSystemAcl(Privacy.Child, sizeof(Privacy.Buffer[1]), Down | INHERITED_ACE, FALSE, Kind) &&
        BuildSystemAcl(Privacy.Leaf, sizeof(Privacy.Buffer[2]), INHERITED_ACE, TRUE, Kind) &&
        MakeDescriptor(&Descriptor, Privacy.Folder, TRUE) &&
        SetFileSecurityW(Path, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, &Descriptor))
    {
        SetTree(Path, wcslen(Path), &Privacy);
    }
}

/* Winlogon has no variable for this one */
static VOID
ProtectProgramFiles(PCWSTR Value)
{
    WCHAR Path[MAX_PATH] = L"";
    DWORD Size = sizeof(Path) - sizeof(WCHAR), Type;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion", 0,
                      KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
    {
        return;
    }
    if (RegQueryValueExW(hKey, Value, NULL, &Type, (PBYTE)Path, &Size) == ERROR_SUCCESS && Type == REG_SZ)
        ProtectFolder(Path, L"", SYSTEM_READ);
    RegCloseKey(hKey);
}

/* What starts the PC lies loose in the root of the drive */
static VOID
ProtectRootFiles(PWSTR Root)
{
    SECURITY_DESCRIPTOR Descriptor;
    BYTE Buffer[256];
    WCHAR Path[MAX_PATH];
    WIN32_FIND_DATAW Data;
    HANDLE hFind;

    if (!BuildSystemAcl((PACL)Buffer, sizeof(Buffer), 0, TRUE, SYSTEM_READ) ||
        !MakeDescriptor(&Descriptor, (PACL)Buffer, TRUE))
    {
        return;
    }
    StringCchPrintfW(Path, _countof(Path), L"%s*", Root);
    hFind = FindFirstFileW(Path, &Data);
    if (hFind == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        StringCchPrintfW(Path, _countof(Path), L"%s%s", Root, Data.cFileName);
        SetFileSecurityW(Path, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, &Descriptor);
    } while (FindNextFileW(hFind, &Data));
    FindClose(hFind);
}

/* Once per PC, the first time that anybody logs on */
VOID
ProtectSystemFolders(VOID)
{
    WCHAR Root[MAX_PATH], System[MAX_PATH];
    DWORD Done = 0, Size = sizeof(Done), Flags = 0;
    HKEY hList;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
                      0, KEY_QUERY_VALUE | KEY_SET_VALUE, &hList) != ERROR_SUCCESS)
    {
        return;
    }
    RegQueryValueExW(hList, L"PawProtected", NULL, NULL, (PBYTE)&Done, &Size);
    if (!Done && GetSystemWindowsDirectoryW(System, _countof(System)) && System[1] == L':')
    {
        StringCchCopyW(Root, _countof(Root), System);
        Root[3] = UNICODE_NULL;
        if (GetVolumeInformationW(Root, NULL, 0, NULL, NULL, &Flags, NULL, 0) && (Flags & FILE_PERSISTENT_ACLS) &&
            !(Flags & FILE_READ_ONLY_VOLUME))
        {
            /* The exceptions first: what has rules of its own is left alone afterwards */
            ProtectFolder(System, L"\\Temp", SYSTEM_TEMP);
            ProtectFolder(System, L"\\system32\\config", SYSTEM_CLOSED);
            ProtectFolder(System, L"", SYSTEM_READ);
            ProtectProgramFiles(L"ProgramFilesDir");
            ProtectProgramFiles(L"ProgramFilesDir (x86)");
            ProtectRootFiles(Root);
            Done = 1;
            RegSetValueExW(hList, L"PawProtected", 0, REG_DWORD, (PBYTE)&Done, sizeof(Done));
        }
    }
    RegCloseKey(hList);
}

/* Called when somebody logs on and their settings were just loaded */
VOID
MakeProfilePrivate(
    _In_ PCWSTR SidString)
{
    static const WCHAR List[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\";
    SECURITY_DESCRIPTOR Descriptor;
    WCHAR KeyName[MAX_PATH], Raw[MAX_PATH] = L"", Path[MAX_PATH];
    PRIVACY Privacy;
    DWORD Size, Done = 0;
    HKEY hList, hUser;
    PSID User = NULL;

    StringCchCopyW(KeyName, _countof(KeyName), List);
    StringCchCatW(KeyName, _countof(KeyName), SidString);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &hList) != ERROR_SUCCESS)
        return;

    Size = sizeof(Done);
    RegQueryValueExW(hList, DONE_VALUE, NULL, NULL, (PBYTE)&Done, &Size);
    Size = sizeof(Raw) - sizeof(WCHAR);
    if (Done || !ConvertStringSidToSidW(SidString, &User) ||
        RegQueryValueExW(hList, L"ProfileImagePath", NULL, NULL, (PBYTE)Raw, &Size) != ERROR_SUCCESS)
    {
        goto Quit;
    }

    if (RegOpenKeyExW(HKEY_USERS, SidString, 0, KEY_ENUMERATE_SUB_KEYS | WRITE_DAC, &hUser) == ERROR_SUCCESS)
    {
        if (BuildPrivacy(&Privacy, KEY_ALL_ACCESS, User, FALSE))
        {
            if (MakeDescriptor(&Descriptor, Privacy.Folder, TRUE))
                RegSetKeySecurity(hUser, DACL_SECURITY_INFORMATION, &Descriptor);
            if (MakeDescriptor(&Descriptor, Privacy.Child, FALSE))
                SetKeyTree(hUser, &Descriptor);
        }
        RegCloseKey(hUser);
    }

    if (ExpandEnvironmentStringsW(Raw, Path, _countof(Path)) && PawSetFolderPrivacy(Path, User, FALSE))
    {
        Done = 1;
        RegSetValueExW(hList, DONE_VALUE, 0, REG_DWORD, (PBYTE)&Done, sizeof(Done));
    }

Quit:
    if (User)
        LocalFree(User);
    RegCloseKey(hList);
}
