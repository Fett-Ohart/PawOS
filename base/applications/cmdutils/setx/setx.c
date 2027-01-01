/*
 * PROJECT:     PawOS setx
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sets an environment variable for good, for one user or for the whole PC
 */

#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <wincon.h>
#include <winuser.h>
#include <conutils.h>

static int Usage(void)
{
    ConPuts(StdOut,
        L"SETX variable value [/M]\n"
        L"SETX variable /K HKLM\\path\\value | HKCU\\path\\value [/M]\n\n"
        L"Sets an environment variable that programs started from now on will see.\n\n"
        L"  /M  Sets it for everybody on this PC, instead of only for you.\n"
        L"  /K  Takes the value from the registry.\n");
    return 0;
}

static int Fail(LPCWSTR What, DWORD Error)
{
    ConPrintf(StdErr, L"ERROR: %s\n", What);
    if (Error)
        ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_SYSTEM, NULL, Error, LANG_USER_DEFAULT);
    return 1;
}

/* HKLM\path\value, as text */
static DWORD ReadKey(LPWSTR Path, LPWSTR* Value)
{
    HKEY Root, Key;
    LPWSTR Sub = wcschr(Path, L'\\'), Name;
    DWORD Error, Type, Size = 0;

    *Value = NULL;
    if (!Sub)
        return ERROR_INVALID_PARAMETER;
    *Sub++ = 0;
    if (!_wcsicmp(Path, L"HKLM") || !_wcsicmp(Path, L"HKEY_LOCAL_MACHINE"))
        Root = HKEY_LOCAL_MACHINE;
    else if (!_wcsicmp(Path, L"HKCU") || !_wcsicmp(Path, L"HKEY_CURRENT_USER"))
        Root = HKEY_CURRENT_USER;
    else
        return ERROR_INVALID_PARAMETER;
    Name = wcsrchr(Sub, L'\\');
    if (!Name)
        return ERROR_INVALID_PARAMETER;
    *Name++ = 0;

    Error = RegOpenKeyExW(Root, Sub, 0, KEY_QUERY_VALUE, &Key);
    if (Error)
        return Error;
    Error = RegQueryValueExW(Key, Name, NULL, &Type, NULL, &Size);
    if (!Error)
    {
        *Value = calloc(1, max(Size, 32) + 2 * sizeof(WCHAR));
        if (!*Value)
            Error = ERROR_NOT_ENOUGH_MEMORY;
        else if (Type == REG_DWORD)
        {
            DWORD Number = 0;
            Size = sizeof(Number);
            Error = RegQueryValueExW(Key, Name, NULL, NULL, (LPBYTE)&Number, &Size);
            _ultow(Number, *Value, 10);
        }
        else if (Type == REG_SZ || Type == REG_EXPAND_SZ)
            Error = RegQueryValueExW(Key, Name, NULL, NULL, (LPBYTE)*Value, &Size);
        else
            Error = ERROR_INVALID_DATATYPE;
    }
    RegCloseKey(Key);
    return Error;
}

int wmain(int argc, WCHAR* argv[])
{
    LPWSTR Name = NULL, Value = NULL, Path = NULL;
    BOOL Machine = FALSE;
    HKEY Key;
    DWORD Error;
    DWORD_PTR Result;
    int i;

    ConInitStdStreams();

    for (i = 1; i < argc; i++)
    {
        /* Only what stands after the name can be a switch: the value may look like one */
        if (!wcscmp(argv[i], L"/?") || !wcscmp(argv[i], L"-?"))
            return Usage();
        if (!_wcsicmp(argv[i], L"/M") || !_wcsicmp(argv[i], L"-M"))
            Machine = TRUE;
        else if ((!_wcsicmp(argv[i], L"/K") || !_wcsicmp(argv[i], L"-K")) && i + 1 < argc)
            Path = argv[++i];
        else if (!_wcsicmp(argv[i], L"/S") || !_wcsicmp(argv[i], L"/F"))
            return Fail(L"This version of SETX can't do that (/S and /F are missing).", 0);
        else if (!Name)
            Name = argv[i];
        else if (!Value)
            Value = argv[i];
        else
            return Fail(L"Too much was typed. Put a value with spaces in quotes. SETX /? shows help.", 0);
    }

    if (!Name || !*Name || wcschr(Name, L'=') || (!Value && !Path) || (Value && Path))
        return Fail(L"Type a name and a value. SETX /? shows help.", 0);

    if (Path)
    {
        Error = ReadKey(Path, &Value);
        if (Error)
            return Fail(L"That registry value can't be read.", Error);
    }

    Error = RegCreateKeyExW(Machine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER,
                            Machine ? L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment" : L"Environment",
                            0, NULL, 0, KEY_SET_VALUE, NULL, &Key, NULL);
    if (!Error)
    {
        Error = RegSetValueExW(Key, Name, 0, wcschr(Value, L'%') ? REG_EXPAND_SZ : REG_SZ,
                               (const BYTE*)Value, (DWORD)(wcslen(Value) + 1) * sizeof(WCHAR));
        RegCloseKey(Key);
    }
    if (Error)
        return Fail(L"The variable was not set.", Error);

    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"Environment",
                        SMTO_ABORTIFHUNG, 1000, &Result);
    ConPuts(StdOut, L"\nSUCCESS: Specified value was saved.\n");
    return 0;
}
