/*
 * PROJECT:     PawOS takeown
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Makes you, or the administrators, the owner of files and folders
 */

#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <wincon.h>
#include <conutils.h>

static SECURITY_DESCRIPTOR Descriptor;
static WCHAR OwnerName[600];
static int Failed;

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

static void Take(LPCWSTR Path)
{
    if (SetFileSecurityW(Path, OWNER_SECURITY_INFORMATION, &Descriptor))
        ConPrintf(StdOut, L"\nSUCCESS: The file (or folder): \"%s\" now owned by \"%s\".\n", Path, OwnerName);
    else
    {
        ConPrintf(StdErr, L"\nERROR: \"%s\": ", Path);
        ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_SYSTEM, NULL, GetLastError(), LANG_USER_DEFAULT);
        Failed = 1;
    }
}

/* Everything in the folder that fits Pattern. Links are taken, but not followed. */
static BOOL Each(LPCWSTR Folder, LPCWSTR Pattern, BOOL Recurse)
{
    size_t Length = wcslen(Folder);
    LPWSTR Path = malloc((Length + MAX_PATH + 2) * sizeof(WCHAR));
    WIN32_FIND_DATAW Data;
    HANDLE Find;
    BOOL Any = FALSE;

    if (!Path)
        return FALSE;
    wcscpy(Path, Folder);
    if (Length && Path[Length - 1] != L'\\' && Path[Length - 1] != L':')
        Path[Length++] = L'\\';
    wcscpy(Path + Length, Pattern);
    Find = FindFirstFileW(Path, &Data);
    if (Find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp(Data.cFileName, L".") || !wcscmp(Data.cFileName, L".."))
                continue;
            Any = TRUE;
            wcscpy(Path + Length, Data.cFileName);
            Take(Path);
            if (Recurse && (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                !(Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                Each(Path, L"*", TRUE);
        } while (FindNextFileW(Find, &Data));
        FindClose(Find);
    }
    free(Path);
    return Any;
}

int wmain(int argc, WCHAR* argv[])
{
    static BYTE User[256], Admins[SECURITY_MAX_SID_SIZE];
    LPWSTR File = NULL, Slash;
    BOOL ToAdmins = FALSE, Recurse = FALSE;
    WCHAR Name[256], Domain[256];
    DWORD Size = sizeof(User), NameSize = 256, DomainSize = 256;
    SID_NAME_USE Use;
    HANDLE Token;
    PSID Owner;
    int i;

    ConInitStdStreams();

    for (i = 1; i < argc; i++)
    {
        if (!_wcsicmp(argv[i], L"/F") && i + 1 < argc)
            File = argv[++i];
        else if (!_wcsicmp(argv[i], L"/A"))
            ToAdmins = TRUE;
        else if (!_wcsicmp(argv[i], L"/R"))
            Recurse = TRUE;
        else if (!_wcsicmp(argv[i], L"/SKIPSL"))
            ; /* links are never followed here */
        else if (!_wcsicmp(argv[i], L"/D") && i + 1 < argc)
            i++; /* the answer to a question this version doesn't ask */
        else if (!wcscmp(argv[i], L"/?"))
        {
            ConPuts(StdOut,
                L"TAKEOWN /F file [/A] [/R [/D Y]]\n\n"
                L"Makes you the owner of a file or folder, so that you can change who may use it.\n\n"
                L"  /F  The file or folder. * works.\n"
                L"  /A  Makes the administrators the owner, instead of you.\n"
                L"  /R  Also everything inside the folder.\n");
            return 0;
        }
        else
        {
            ConPrintf(StdErr, L"ERROR: Invalid argument/option - '%s'.\nType \"TAKEOWN /?\" for usage.\n", argv[i]);
            return 1;
        }
    }
    if (!File || !*File)
    {
        ConPuts(StdErr, L"ERROR: Say which file with /F. TAKEOWN /? shows help.\n");
        return 1;
    }

    Enable(SE_TAKE_OWNERSHIP_NAME);
    Enable(SE_RESTORE_NAME);
    Enable(SE_BACKUP_NAME);

    if (ToAdmins)
    {
        Size = sizeof(Admins);
        Owner = Admins;
        if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Owner, &Size))
            return 1;
    }
    else
    {
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token) ||
            !GetTokenInformation(Token, TokenUser, User, sizeof(User), &Size))
            return 1;
        CloseHandle(Token);
        Owner = ((PTOKEN_USER)User)->User.Sid;
    }
    if (LookupAccountSidW(NULL, Owner, Name, &NameSize, Domain, &DomainSize, &Use))
        _snwprintf(OwnerName, _countof(OwnerName) - 1, L"%s\\%s", Domain, Name);
    InitializeSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorOwner(&Descriptor, Owner, FALSE);

    if (wcspbrk(File, L"*?"))
    {
        LPWSTR Pattern = File;
        for (Slash = File; *Slash; Slash++)
            if (*Slash == L'\\' || *Slash == L'/' || *Slash == L':')
                Pattern = Slash + 1;
        LPWSTR Folder = _wcsdup(File);
        if (!Folder)
            return 1;
        Folder[Pattern - File] = 0;
        if (!Each(Folder, Pattern, Recurse))
        {
            ConPuts(StdErr, L"ERROR: The system cannot find the file specified.\n");
            Failed = 1;
        }
        free(Folder);
    }
    else
    {
        DWORD Attributes = GetFileAttributesW(File);
        Take(File);
        if (Recurse && Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & FILE_ATTRIBUTE_DIRECTORY) &&
            !(Attributes & FILE_ATTRIBUTE_REPARSE_POINT))
            Each(File, L"*", TRUE);
    }
    return Failed;
}
