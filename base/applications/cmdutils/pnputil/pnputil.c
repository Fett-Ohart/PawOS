/*
 * PROJECT:     PawOS pnputil: put drivers in, list them, take them out again
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The command that makers' installers and guides use for drivers.
 *              Same words on the command line and same exit codes as in the
 *              public manual, the text is our own.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <newdev.h>
#include <dll/newdevp.h>
#include <stdio.h>
#include <strsafe.h>

BOOL WINAPI DiInstallDriverW(HWND, LPCWSTR, DWORD, PBOOL);
BOOL WINAPI DiUninstallDriverW(HWND, LPCWSTR, DWORD, PBOOL);

static BOOL g_Install, g_Subdirs, g_Reboot, g_NeedReboot;
static int g_Added, g_Failed;

static int
Help(void)
{
    wprintf(L"Adds drivers to PawOS, lists them and takes them out again.\n\n"
            L"  pnputil /add-driver FILE.inf [/subdirs] [/install] [/reboot]\n"
            L"      Keeps a copy of the driver. /install also gives it to the devices it fits.\n"
            L"      FILE may be *.inf, /subdirs looks in the folders below as well.\n"
            L"  pnputil /enum-drivers\n"
            L"      Lists the drivers that were added.\n"
            L"  pnputil /delete-driver oemN.inf [/uninstall] [/force] [/reboot]\n"
            L"      Takes a driver out again. /uninstall also takes it away from its devices.\n"
            L"  pnputil /enum-devices [/problem]\n"
            L"      Lists the devices, or only those with a problem.\n"
            L"  pnputil /scan-devices\n"
            L"      Looks for new devices.\n");
    return ERROR_SUCCESS;
}

static void
Explain(DWORD Error)
{
    WCHAR Text[512];

    if (FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, Error, 0,
                       Text, ARRAYSIZE(Text), NULL))
        wprintf(L"  Error %lu: %s", Error, Text);
    else
        wprintf(L"  Error %lu (0x%lx)\n", Error, Error);
}

static void
AddOne(PCWSTR Path)
{
    WCHAR Published[MAX_PATH];
    PWSTR Name = NULL;
    BOOL Reboot = FALSE;

    wprintf(L"Adding %s\n", Path);
    if (!SetupCopyOEMInfW(Path, NULL, SPOST_PATH, 0, Published, ARRAYSIZE(Published), NULL, &Name))
    {
        wprintf(L"  This driver couldn't be added.\n");
        Explain(GetLastError());
        g_Failed++;
        return;
    }
    wprintf(L"  Added as %s\n", Name ? Name : Published);
    g_Added++;
    if (g_Install)
    {
        if (DiInstallDriverW(NULL, Path, 0, &Reboot))
        {
            wprintf(L"  Offered to every device it fits.\n");
            g_NeedReboot |= Reboot;
        }
        else
        {
            wprintf(L"  Installing it didn't work.\n");
            Explain(GetLastError());
            g_Failed++;
        }
    }
}

static void
AddMatching(PCWSTR Directory, PCWSTR Pattern)
{
    WCHAR Path[MAX_PATH];
    WIN32_FIND_DATAW Data;
    HANDLE Find;

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", Directory, Pattern);
    Find = FindFirstFileW(Path, &Data);
    if (Find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", Directory, Data.cFileName);
            AddOne(Path);
        } while (FindNextFileW(Find, &Data));
        FindClose(Find);
    }
    if (!g_Subdirs)
        return;
    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\*", Directory);
    Find = FindFirstFileW(Path, &Data);
    if (Find == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (!(Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            !wcscmp(Data.cFileName, L".") || !wcscmp(Data.cFileName, L".."))
            continue;
        StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", Directory, Data.cFileName);
        AddMatching(Path, Pattern);
    } while (FindNextFileW(Find, &Data));
    FindClose(Find);
}

static void
Restart(void)
{
    HANDLE Token;
    TOKEN_PRIVILEGES Privileges;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
    {
        Privileges.PrivilegeCount = 1;
        Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        LookupPrivilegeValueW(NULL, SE_SHUTDOWN_NAME, &Privileges.Privileges[0].Luid);
        AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL);
        CloseHandle(Token);
    }
    ExitWindowsEx(EWX_REBOOT, SHTDN_REASON_MAJOR_HARDWARE | SHTDN_REASON_MINOR_HARDWARE_DRIVER | SHTDN_REASON_FLAG_PLANNED);
}

static int
Finish(int Result)
{
    if (Result == ERROR_SUCCESS && g_NeedReboot)
    {
        if (g_Reboot)
        {
            wprintf(L"Restarting now to finish.\n");
            Restart();
            return ERROR_SUCCESS_REBOOT_INITIATED;
        }
        wprintf(L"Restart PawOS to finish.\n");
        return ERROR_SUCCESS_REBOOT_REQUIRED;
    }
    return Result;
}

static int
AddDriver(PCWSTR File)
{
    WCHAR Full[MAX_PATH];
    PWSTR Pattern;
    DWORD Length = GetFullPathNameW(File, ARRAYSIZE(Full), Full, &Pattern);

    if (!Length || Length >= ARRAYSIZE(Full) || !Pattern)
    {
        wprintf(L"That isn't a file name PawOS understands.\n");
        return ERROR_INVALID_PARAMETER;
    }
    Pattern[-1] = UNICODE_NULL;
    AddMatching(Full, Pattern);
    if (!g_Added && !g_Failed)
    {
        wprintf(L"No driver file (.inf) found there.\n");
        return ERROR_FILE_NOT_FOUND;
    }
    wprintf(L"\nAdded: %d, didn't work: %d\n", g_Added, g_Failed);
    return Finish(g_Failed ? ERROR_GEN_FAILURE : ERROR_SUCCESS);
}

static void
PrintVersion(HINF Inf, PCWSTR Key, PCWSTR Label)
{
    WCHAR Text[LINE_LEN];

    if (SetupGetLineTextW(NULL, Inf, L"Version", Key, Text, ARRAYSIZE(Text), NULL))
        wprintf(L"  %-10s %s\n", Label, Text);
}

static int
EnumDrivers(void)
{
    WCHAR Directory[MAX_PATH], Path[MAX_PATH];
    WIN32_FIND_DATAW Data;
    HANDLE Find;
    HINF Inf;

    GetWindowsDirectoryW(Directory, ARRAYSIZE(Directory));
    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\inf\\oem*.inf", Directory);
    Find = FindFirstFileW(Path, &Data);
    if (Find == INVALID_HANDLE_VALUE)
    {
        wprintf(L"No drivers have been added.\n");
        return ERROR_SUCCESS;
    }
    do
    {
        wprintf(L"%s\n", Data.cFileName);
        StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\inf\\%s", Directory, Data.cFileName);
        if (SetupGetInfDriverStoreLocationW(Data.cFileName, NULL, NULL, Path, ARRAYSIZE(Path), NULL) &&
            wcsrchr(Path, L'\\'))
        {
            wprintf(L"  %-10s %s\n", L"File:", wcsrchr(Path, L'\\') + 1);
        }
        Inf = SetupOpenInfFileW(Path, NULL, INF_STYLE_WIN4, NULL);
        if (Inf != INVALID_HANDLE_VALUE)
        {
            PrintVersion(Inf, L"Provider", L"Made by:");
            PrintVersion(Inf, L"Class", L"Kind:");
            PrintVersion(Inf, L"DriverVer", L"Version:");
            SetupCloseInfFile(Inf);
        }
    } while (FindNextFileW(Find, &Data));
    FindClose(Find);
    return ERROR_SUCCESS;
}

static int
DeleteDriver(PCWSTR Name, BOOL Uninstall)
{
    WCHAR Path[MAX_PATH];
    BOOL Reboot = FALSE, Ok;

    if (wcschr(Name, L'\\') || wcschr(Name, L'/') || _wcsnicmp(Name, L"oem", 3))
    {
        wprintf(L"Give the name pnputil /enum-drivers shows, such as oem3.inf.\n");
        return ERROR_INVALID_PARAMETER;
    }
    GetWindowsDirectoryW(Path, ARRAYSIZE(Path));
    StringCchCatW(Path, ARRAYSIZE(Path), L"\\inf\\");
    StringCchCatW(Path, ARRAYSIZE(Path), Name);
    if (Uninstall)
        Ok = DiUninstallDriverW(NULL, Path, 0, &Reboot);
    else
        Ok = SetupUninstallOEMInfW(Name, SUOI_FORCEDELETE, NULL);
    if (!Ok)
    {
        DWORD Error = GetLastError();

        wprintf(L"%s couldn't be taken out.\n", Name);
        Explain(Error);
        return Error;
    }
    wprintf(L"%s is gone.\n", Name);
    g_NeedReboot |= Reboot;
    return Finish(ERROR_SUCCESS);
}

static int
EnumDevices(BOOL OnlyProblems)
{
    WCHAR Text[512];
    SP_DEVINFO_DATA Device;
    HDEVINFO Set;
    ULONG Status, Problem;
    DWORD i;

    Set = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (Set == INVALID_HANDLE_VALUE)
        return GetLastError();
    Device.cbSize = sizeof(Device);
    for (i = 0; SetupDiEnumDeviceInfo(Set, i, &Device); i++)
    {
        Status = Problem = 0;
        CM_Get_DevNode_Status(&Status, &Problem, Device.DevInst, 0);
        if (OnlyProblems && !(Status & DN_HAS_PROBLEM))
            continue;
        if (SetupDiGetDeviceInstanceIdW(Set, &Device, Text, ARRAYSIZE(Text), NULL))
            wprintf(L"%s\n", Text);
        if (SetupDiGetDeviceRegistryPropertyW(Set, &Device, SPDRP_DEVICEDESC, NULL, (PBYTE)Text, sizeof(Text), NULL))
            wprintf(L"  %-10s %s\n", L"Name:", Text);
        if (SetupDiGetDeviceRegistryPropertyW(Set, &Device, SPDRP_SERVICE, NULL, (PBYTE)Text, sizeof(Text), NULL))
            wprintf(L"  %-10s %s\n", L"Driver:", Text);
        if (Status & DN_HAS_PROBLEM)
            wprintf(L"  %-10s problem %lu\n", L"State:", Problem);
        else
            wprintf(L"  %-10s %s\n", L"State:", (Status & DN_STARTED) ? L"running" : L"not running");
    }
    SetupDiDestroyDeviceInfoList(Set);
    return ERROR_SUCCESS;
}

static int
ScanDevices(void)
{
    DWORD Found, Missing;
    BOOL Reboot;

    if (!PawInstallMissingDrivers(NULL, &Found, &Missing, &Reboot))
    {
        wprintf(L"Looking for new devices didn't work (%lu).\n", GetLastError());
        return ERROR_GEN_FAILURE;
    }
    wprintf(L"Looked for new devices.\n");
    wprintf(L"Found drivers for %lu devices. %lu still need one.\n", Found, Missing);
    if (Reboot)
        wprintf(L"Restart the PC to finish.\n");
    return ERROR_SUCCESS;
}

int
wmain(int argc, wchar_t **argv)
{
    enum { None, Add, EnumDrv, Delete, EnumDev, Scan } Action = None;
    BOOL Uninstall = FALSE, Problems = FALSE;
    PCWSTR File = NULL;
    int i;

    for (i = 1; i < argc; i++)
    {
        PCWSTR a = argv[i];

        if (*a != L'/' && *a != L'-')
        {
            File = a;
            continue;
        }
        a++;
        if (!_wcsicmp(a, L"add-driver") || !_wcsicmp(a, L"a")) Action = Add;
        else if (!_wcsicmp(a, L"enum-drivers") || !_wcsicmp(a, L"e")) Action = EnumDrv;
        else if (!_wcsicmp(a, L"delete-driver") || !_wcsicmp(a, L"d")) Action = Delete;
        else if (!_wcsicmp(a, L"enum-devices")) Action = EnumDev;
        else if (!_wcsicmp(a, L"scan-devices")) Action = Scan;
        else if (!_wcsicmp(a, L"install") || !_wcsicmp(a, L"i")) g_Install = TRUE;
        else if (!_wcsicmp(a, L"subdirs")) g_Subdirs = TRUE;
        else if (!_wcsicmp(a, L"reboot")) g_Reboot = TRUE;
        else if (!_wcsicmp(a, L"uninstall")) Uninstall = TRUE;
        else if (!_wcsicmp(a, L"problem")) Problems = TRUE;
        else if (!_wcsicmp(a, L"force") || !_wcsicmp(a, L"f")) ;
        else if (!_wcsicmp(a, L"?") || !_wcsicmp(a, L"h") || !_wcsicmp(a, L"help")) return Help();
        else
        {
            wprintf(L"pnputil doesn't know %s\n\n", argv[i]);
            Help();
            return ERROR_INVALID_PARAMETER;
        }
    }

    switch (Action)
    {
        case Add: return File ? AddDriver(File) : (Help(), ERROR_INVALID_PARAMETER);
        case Delete: return File ? DeleteDriver(File, Uninstall) : (Help(), ERROR_INVALID_PARAMETER);
        case EnumDrv: return EnumDrivers();
        case EnumDev: return EnumDevices(Problems);
        case Scan: return ScanDevices();
        default: return Help();
    }
}
