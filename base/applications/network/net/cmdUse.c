/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS net command
 * FILE:            base/applications/network/net/cmdUse.c
 * PURPOSE:
 *
 * PROGRAMMERS:     Pierre Schweitzer
 */

#include "net.h"

static
DWORD
EnumerateConnections(LPCWSTR Local)
{
    DWORD dRet;
    HANDLE hEnum;
    LPNETRESOURCE lpRes;
    DWORD dSize = 0x1000;
    DWORD dCount = -1;
    LPNETRESOURCE lpCur;

    ConPrintf(StdOut, L"%s\t\t\t%s\t\t\t\t%s\n", L"Local", L"Remote", L"Provider");

    dRet = WNetOpenEnum(RESOURCE_CONNECTED, RESOURCETYPE_DISK, 0, NULL, &hEnum);
    if (dRet != WN_SUCCESS)
    {
        return 1;
    }

    lpRes = HeapAlloc(GetProcessHeap(), 0, dSize);
    if (!lpRes)
    {
        WNetCloseEnum(hEnum);
        return 1;
    }

    do
    {
        dSize = 0x1000;
        dCount = -1;

        memset(lpRes, 0, dSize);
        dRet = WNetEnumResource(hEnum, &dCount, lpRes, &dSize);
        if (dRet == WN_SUCCESS || dRet == WN_MORE_DATA)
        {
            lpCur = lpRes;
            for (; dCount; dCount--)
            {
                if (!Local || (lpCur->lpLocalName && _wcsicmp(lpCur->lpLocalName, Local) == 0))
                {
                    ConPrintf(StdOut, L"%s\t\t\t%s\t\t%s\n", lpCur->lpLocalName ? lpCur->lpLocalName : L"", lpCur->lpRemoteName, lpCur->lpProvider);
                }

                lpCur++;
            }
        }
    } while (dRet != WN_NO_MORE_ENTRIES);

    HeapFree(GetProcessHeap(), 0, lpRes);
    WNetCloseEnum(hEnum);

    return 0;
}

static
VOID
PrintError(DWORD Status)
{
    WCHAR szStatusBuffer[16];
    LPWSTR Buffer;

    _swprintf(szStatusBuffer, L"%lu", Status);
    PrintMessageStringV(3502, szStatusBuffer);

    if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                       FORMAT_MESSAGE_IGNORE_INSERTS, NULL,
                       Status, LANG_USER_DEFAULT, (LPWSTR)&Buffer, 0, NULL))
    {
        ConPrintf(StdErr, L"\n%s", Buffer);
        LocalFree(Buffer);
    }
}

static
BOOL
ValidateDeviceName(PWSTR DevName)
{
    /* Check for "X:" format */
    return (DevName[0] && iswalpha(DevName[0]) && DevName[1] == L':' && !DevName[2]);
}

/* "Remember these drives" is on unless somebody turned it off with /PERSISTENT:NO */
static const WCHAR PersistentKey[] =
    L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Network\\Persistent Connections";

static
BOOL
GetPersistentDefault(VOID)
{
    WCHAR Value[8] = L"";
    DWORD Size = sizeof(Value) - sizeof(WCHAR);
    BOOL Persist = TRUE;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, PersistentKey, 0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(hKey, L"SaveConnections", NULL, NULL, (LPBYTE)Value, &Size) == ERROR_SUCCESS)
            Persist = _wcsicmp(Value, L"no") != 0;
        RegCloseKey(hKey);
    }
    return Persist;
}

static
VOID
SetPersistentDefault(BOOL Persist)
{
    PCWSTR Value = Persist ? L"yes" : L"no";
    HKEY hKey;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, PersistentKey, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(hKey, L"SaveConnections", 0, REG_SZ, (const BYTE *)Value,
                       (DWORD)(wcslen(Value) + 1) * sizeof(WCHAR));
        RegCloseKey(hKey);
    }
}

static
BOOL
ReadAnswer(PCWSTR Question, PWSTR Buffer, DWORD Count, BOOL Echo)
{
    HANDLE hInput = GetStdHandle(STD_INPUT_HANDLE);
    DWORD Mode, Read = 0;
    BOOL Ok;

    if (!GetConsoleMode(hInput, &Mode))
        return FALSE;
    ConPuts(StdOut, Question);
    SetConsoleMode(hInput, ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT | (Echo ? ENABLE_ECHO_INPUT : 0));
    Ok = ReadConsoleW(hInput, Buffer, Count - 1, &Read, NULL);
    SetConsoleMode(hInput, Mode);
    if (!Echo)
        ConPuts(StdOut, L"\n");
    Buffer[Ok ? Read : 0] = UNICODE_NULL;
    Buffer[wcscspn(Buffer, L"\r\n")] = UNICODE_NULL;
    return Ok;
}

static
BOOL
NeedsLogin(DWORD Status)
{
    return Status == ERROR_ACCESS_DENIED || Status == ERROR_LOGON_FAILURE ||
           Status == ERROR_INVALID_PASSWORD || Status == ERROR_BAD_USERNAME;
}

static
DWORD
Disconnect(PWSTR Name, BOOL Persist, BOOL Yes)
{
    DWORD Flags = Persist ? CONNECT_UPDATE_PROFILE : 0, Status;
    WCHAR Answer[8];

    Status = WNetCancelConnection2W(Name, Flags, FALSE);
    if (Status == ERROR_OPEN_FILES &&
        (Yes || (ReadAnswer(L"There are open files. Disconnect anyway? (Y/N) ", Answer, ARRAYSIZE(Answer), TRUE) &&
                 towupper(Answer[0]) == L'Y')))
    {
        Status = WNetCancelConnection2W(Name, Flags, TRUE);
    }
    return Status;
}

static
DWORD
DisconnectAll(BOOL Yes)
{
    DWORD Status, Result = NO_ERROR;
    WCHAR Drive[3] = L"A:", Remote[MAX_PATH];

    for (; Drive[0] <= L'Z'; ++Drive[0])
    {
        DWORD Count = ARRAYSIZE(Remote);

        if (WNetGetConnectionW(Drive, Remote, &Count) == ERROR_BAD_DEVICE)
            continue;
        Status = Disconnect(Drive, TRUE, Yes);
        if (Status != NO_ERROR && Status != ERROR_NOT_CONNECTED)
            Result = Status;
    }
    return Result;
}

/*
 * NET USE [device | *] [\\server\share [password | *]] [/USER:[domain\]name] [/SAVECRED] [/PERSISTENT:YES|NO]
 * NET USE device | \\server\share | * /DELETE [/Y]
 */
INT
cmdUse(
    INT argc,
    WCHAR **argv)
{
    PWSTR Device = NULL, Remote = NULL, Password = NULL, User = NULL;
    BOOL Delete = FALSE, Yes = FALSE, SaveCred = FALSE, Persist, PersistGiven = FALSE;
    WCHAR UserBuffer[256], PasswordBuffer[256], Access[MAX_PATH];
    DWORD Status, OutFlags = 0, Size = ARRAYSIZE(Access), Flags;
    NETRESOURCEW Net = { 0 };
    INT i;

    Persist = GetPersistentDefault();
    for (i = 2; i < argc; ++i)
    {
        PWSTR Arg = argv[i];

        if (Arg[0] == L'/')
        {
            if (!_wcsicmp(Arg, L"/DELETE") || !_wcsicmp(Arg, L"/D"))
                Delete = TRUE;
            else if (!_wcsicmp(Arg, L"/Y") || !_wcsicmp(Arg, L"/YES"))
                Yes = TRUE;
            else if (!_wcsicmp(Arg, L"/SAVECRED"))
                SaveCred = TRUE;
            else if (!_wcsnicmp(Arg, L"/USER:", 6))
                User = Arg + 6;
            else if (!_wcsicmp(Arg, L"/PERSISTENT:YES") || !_wcsicmp(Arg, L"/P:YES") || !_wcsicmp(Arg, L"/P:Y"))
                Persist = PersistGiven = TRUE;
            else if (!_wcsicmp(Arg, L"/PERSISTENT:NO") || !_wcsicmp(Arg, L"/P:NO") || !_wcsicmp(Arg, L"/P:N"))
                Persist = FALSE, PersistGiven = TRUE;
            else
            {
                PrintMessageStringV(3952, Arg);
                return 1;
            }
        }
        else if (!Device && !Remote && (ValidateDeviceName(Arg) || !wcscmp(Arg, L"*")))
        {
            Device = Arg;
        }
        else if (!Remote && Arg[0] == L'\\' && Arg[1] == L'\\' && wcslen(Arg) >= 4)
        {
            Remote = Arg;
        }
        else if (Remote && !Password)
        {
            Password = Arg;
        }
        else
        {
            PrintMessageStringV(3952, Remote ? L"Password" : Device ? L"Name" : L"DeviceName");
            return 1;
        }
    }

    if (Delete)
    {
        if (!Device && !Remote)
        {
            PrintMessageStringV(3952, L"DeviceName");
            return 1;
        }
        if (!Remote && Device[0] == L'*')
            Status = DisconnectAll(Yes);
        else
            Status = Disconnect(Remote ? Remote : Device, TRUE, Yes);
        if (Status != NO_ERROR)
            PrintError(Status);
        else
            PrintErrorMessage(ERROR_SUCCESS);
        return Status;
    }

    if (!Remote)
    {
        if (User || Password || (Device && Device[0] == L'*'))
        {
            PrintMessageStringV(3952, L"Name");
            return 1;
        }
        if (PersistGiven)
        {
            SetPersistentDefault(Persist);
            if (!Device)
            {
                PrintErrorMessage(ERROR_SUCCESS);
                return 0;
            }
        }
        Status = EnumerateConnections(Device);
        if (Status == NO_ERROR)
            PrintErrorMessage(ERROR_SUCCESS);
        else
            PrintError(Status);
        return 0;
    }

    if (PersistGiven)
        SetPersistentDefault(Persist);
    if (Password && !wcscmp(Password, L"*"))
    {
        WCHAR Question[MAX_PATH + 40];

        _snwprintf(Question, ARRAYSIZE(Question) - 1, L"Type the password for %s: ", Remote);
        Question[ARRAYSIZE(Question) - 1] = UNICODE_NULL;
        if (!ReadAnswer(Question, PasswordBuffer, ARRAYSIZE(PasswordBuffer), FALSE))
            return 1;
        Password = PasswordBuffer;
    }

    Net.dwType = RESOURCETYPE_DISK;
    Net.lpLocalName = (Device && Device[0] != L'*') ? Device : NULL;
    Net.lpRemoteName = Remote;

    Flags = (Persist && Device) ? CONNECT_UPDATE_PROFILE : 0;
    if (Device && Device[0] == L'*')
        Flags |= CONNECT_REDIRECT;
    if (SaveCred)
        Flags |= CONNECT_CMD_SAVECRED;

    Status = WNetUseConnectionW(NULL, &Net, Password, User, Flags, Access, &Size, &OutFlags);
    if (NeedsLogin(Status) && !Password)
    {
        /* Like XP: ask for what's missing, if somebody sits in front of it */
        if (!User && ReadAnswer(L"User name: ", UserBuffer, ARRAYSIZE(UserBuffer), TRUE) && UserBuffer[0])
            User = UserBuffer;
        if (User && ReadAnswer(L"Password: ", PasswordBuffer, ARRAYSIZE(PasswordBuffer), FALSE))
        {
            Size = ARRAYSIZE(Access);
            Status = WNetUseConnectionW(NULL, &Net, PasswordBuffer, User, Flags, Access, &Size, &OutFlags);
        }
    }
    SecureZeroMemory(PasswordBuffer, sizeof(PasswordBuffer));

    if (Status != NO_ERROR)
        PrintError(Status);
    else if (Device && Device[0] == L'*' && (OutFlags & CONNECT_LOCALDRIVE))
        PrintMessageStringV(3919, Remote, Access);
    else
        PrintErrorMessage(ERROR_SUCCESS);
    return Status;
}
