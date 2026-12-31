/*
 * PROJECT:     PawOS pnputil
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Devices and drivers from the command line, with the options pnputil has on Windows
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winuser.h>
#include <objbase.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <newdev.h>
#include <regstr.h>
#include <conutils.h>

static BOOL g_NeedRestart;

static const WCHAR g_Usage[] =
    L"Devices and drivers. Everything except the lists needs administrator rights.\n\n"
    L"pnputil /enum-devices [/connected | /disconnected] [/problem] [/class NAME] [/instanceid ID] [/ids]\n"
    L"pnputil /enum-drivers                       drivers that were added, with their devices\n"
    L"pnputil /add-driver FILE.inf [/install]     FILE may be *.inf; /install also puts it on fitting devices\n"
    L"pnputil /delete-driver oemN.inf [/uninstall] [/force]\n"
    L"pnputil /enable-device ID\n"
    L"pnputil /disable-device ID\n"
    L"pnputil /restart-device ID\n"
    L"pnputil /remove-device ID\n"
    L"pnputil /scan-devices                       look for new and changed devices\n\n"
    L"The answer is 0 when it worked, 3010 when it worked but the PC has to be restarted.\n";

static int
Fail(PCWSTR What, DWORD Error)
{
    PWSTR Text = NULL;

    ConPrintf(StdErr, L"%ls failed: error %lu (0x%lx)\n", What, Error, Error);
    if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       NULL, Error, 0, (PWSTR)&Text, 0, NULL) && Text)
    {
        ConPrintf(StdErr, L"%ls", Text);
        LocalFree(Text);
    }
    return Error ? (int)Error : 1;
}

/* A text, or several with a zero at the end of each and two at the very end */
static PWSTR
DeviceText(HDEVINFO Set, PSP_DEVINFO_DATA Device, DWORD Property)
{
    DWORD Size = 0, Type;
    PWSTR Text;

    SetupDiGetDeviceRegistryPropertyW(Set, Device, Property, &Type, NULL, 0, &Size);
    if (!Size || !(Text = calloc(1, Size + 2 * sizeof(WCHAR))))
        return NULL;
    if (!SetupDiGetDeviceRegistryPropertyW(Set, Device, Property, &Type, (PBYTE)Text, Size, NULL) ||
        (Type != REG_SZ && Type != REG_MULTI_SZ) || !*Text)
    {
        free(Text);
        return NULL;
    }
    return Text;
}

static BOOL
DriverValue(HDEVINFO Set, PSP_DEVINFO_DATA Device, PCWSTR Name, PWSTR Text, DWORD Count)
{
    DWORD Size = (Count - 1) * sizeof(WCHAR), Type;
    BOOL Ok;
    HKEY hKey;

    ZeroMemory(Text, Count * sizeof(WCHAR));
    hKey = SetupDiOpenDevRegKey(Set, Device, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
    if (hKey == INVALID_HANDLE_VALUE)
        return FALSE;
    Ok = RegQueryValueExW(hKey, Name, NULL, &Type, (PBYTE)Text, &Size) == ERROR_SUCCESS && Type == REG_SZ && *Text;
    RegCloseKey(hKey);
    return Ok;
}

static VOID
Line(PCWSTR Name, PCWSTR Value)
{
    if (Value && *Value)
        ConPrintf(StdOut, L"%-28ls%ls\n", Name, Value);
}

static PCWSTR
ProblemText(ULONG Problem)
{
    switch (Problem)
    {
        case CM_PROB_NOT_CONFIGURED: return L"no driver chosen yet";
        case CM_PROB_OUT_OF_MEMORY: return L"driver broken or not enough memory";
        case CM_PROB_FAILED_START: return L"the driver couldn't start it";
        case CM_PROB_NORMAL_CONFLICT: return L"not enough free addresses or interrupts";
        case CM_PROB_NEED_RESTART: return L"needs a restart";
        case CM_PROB_REINSTALL: return L"driver has to be installed again";
        case CM_PROB_REGISTRY: return L"damaged settings";
        case CM_PROB_WILL_BE_REMOVED: return L"is being removed";
        case CM_PROB_DISABLED: return L"switched off";
        case CM_PROB_DEVICE_NOT_THERE: return L"not there or doesn't answer";
        case CM_PROB_FAILED_INSTALL: return L"no driver";
        case CM_PROB_HARDWARE_DISABLED: return L"switched off by the firmware";
        case CM_PROB_FAILED_ADD: return L"the driver can't be loaded for it";
        case CM_PROB_DISABLED_SERVICE: return L"its driver is switched off";
        case CM_PROB_FAILED_DRIVER_ENTRY: return L"the driver failed while starting";
        case CM_PROB_DRIVER_FAILED_LOAD: return L"the driver file is missing or can't be loaded";
        case CM_PROB_DRIVER_SERVICE_KEY_INVALID: return L"the driver's settings are damaged";
        case CM_PROB_LEGACY_SERVICE_NO_DEVICES: return L"the driver found no device";
        case CM_PROB_HALTED: return L"was stopped";
        case CM_PROB_PHANTOM: return L"not connected";
        case 43: return L"the driver reported a failure";
        default: return L"see the code";
    }
}

static int
EnumDevices(int argc, WCHAR *argv[])
{
    BOOL Connected = FALSE, Disconnected = FALSE, Problems = FALSE, Ids = FALSE;
    PCWSTR Class = NULL, Instance = NULL;
    SP_DEVINFO_DATA Device = { sizeof(Device) };
    WCHAR Id[MAX_DEVICE_ID_LEN], Text[MAX_PATH], Guid[64];
    ULONG Status, Problem, Shown = 0;
    HDEVINFO Set;
    DWORD i;
    int a;

    for (a = 2; a < argc; ++a)
    {
        if (!_wcsicmp(argv[a], L"/connected")) Connected = TRUE;
        else if (!_wcsicmp(argv[a], L"/disconnected")) Disconnected = TRUE;
        else if (!_wcsicmp(argv[a], L"/problem")) Problems = TRUE;
        else if (!_wcsicmp(argv[a], L"/ids")) Ids = TRUE;
        else if (!_wcsicmp(argv[a], L"/class") && a + 1 < argc) Class = argv[++a];
        else if (!_wcsicmp(argv[a], L"/instanceid") && a + 1 < argc) Instance = argv[++a];
        else
        {
            ConPrintf(StdErr, L"Not known: %ls\n", argv[a]);
            return ERROR_INVALID_PARAMETER;
        }
    }

    Set = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES | (Connected || Problems ? DIGCF_PRESENT : 0));
    if (Set == INVALID_HANDLE_VALUE)
        return Fail(L"Reading the list of devices", GetLastError());

    for (i = 0; SetupDiEnumDeviceInfo(Set, i, &Device); ++i)
    {
        PWSTR ClassName, Name, Service, Location, Maker, List, p;
        BOOL Present;

        if (!SetupDiGetDeviceInstanceIdW(Set, &Device, Id, _countof(Id), NULL))
            continue;
        if (Instance && _wcsicmp(Instance, Id))
            continue;
        Status = Problem = 0;
        Present = CM_Get_DevNode_Status(&Status, &Problem, Device.DevInst, 0) == CR_SUCCESS;
        if ((Disconnected && Present) || (Problems && !(Status & DN_HAS_PROBLEM)))
            continue;
        ClassName = DeviceText(Set, &Device, SPDRP_CLASS);
        if (Class && (!ClassName || _wcsicmp(Class, ClassName)))
        {
            free(ClassName);
            continue;
        }

        Name = DeviceText(Set, &Device, SPDRP_FRIENDLYNAME);
        if (!Name)
            Name = DeviceText(Set, &Device, SPDRP_DEVICEDESC);
        Maker = DeviceText(Set, &Device, SPDRP_MFG);
        Service = DeviceText(Set, &Device, SPDRP_SERVICE);
        Location = DeviceText(Set, &Device, SPDRP_LOCATION_INFORMATION);

        Line(L"Instance ID:", Id);
        Line(L"Device Description:", Name ? Name : L"(unknown)");
        Line(L"Class Name:", ClassName);
        if (StringFromGUID2(&Device.ClassGuid, Guid, _countof(Guid)) && wcsncmp(Guid, L"{00000000-0000-0000-0000-000000000000}", 38))
            Line(L"Class GUID:", Guid);
        Line(L"Manufacturer Name:", Maker);
        Line(L"Location:", Location);
        Line(L"Status:", !Present ? L"Disconnected" : (Status & DN_HAS_PROBLEM) ? L"Problem" :
                         (Status & DN_STARTED) ? L"Started" : L"Stopped");
        if (Status & DN_HAS_PROBLEM)
            ConPrintf(StdOut, L"%-28ls%lu (%ls)\n", L"Problem Code:", Problem, ProblemText(Problem));
        Line(L"Service:", Service);
        if (DriverValue(Set, &Device, REGSTR_VAL_INFPATH, Text, _countof(Text)))
            Line(L"Driver Name:", Text);
        if (DriverValue(Set, &Device, L"DriverVersion", Text, _countof(Text)))
            Line(L"Driver Version:", Text);
        if (Ids)
        {
            if ((List = DeviceText(Set, &Device, SPDRP_HARDWAREID)))
            {
                for (p = List; *p; p += wcslen(p) + 1)
                    Line(p == List ? L"Hardware IDs:" : L"", p);
                free(List);
            }
            if ((List = DeviceText(Set, &Device, SPDRP_COMPATIBLEIDS)))
            {
                for (p = List; *p; p += wcslen(p) + 1)
                    Line(p == List ? L"Compatible IDs:" : L"", p);
                free(List);
            }
        }
        ConPuts(StdOut, L"\n");
        ++Shown;

        free(ClassName); free(Name); free(Maker); free(Service); free(Location);
    }
    SetupDiDestroyDeviceInfoList(Set);

    if (!Shown)
        ConPuts(StdOut, Problems ? L"No device has a problem.\n" : L"No such device.\n");
    return Shown || Problems ? 0 : ERROR_NO_MORE_ITEMS;
}

static VOID
InfVersion(HINF Inf, PCWSTR Key, DWORD Field, PWSTR Text, DWORD Count)
{
    INFCONTEXT Context;

    *Text = 0;
    if (SetupFindFirstLineW(Inf, L"Version", Key, &Context))
        SetupGetStringFieldW(&Context, Field, Text, Count, NULL);
}

static int
EnumDrivers(VOID)
{
    WCHAR Path[MAX_PATH], Text[MAX_PATH], Date[64];
    WIN32_FIND_DATAW Find;
    HANDLE hFind;
    HDEVINFO Set;
    HINF Inf;
    DWORD i, Shown = 0;

    GetWindowsDirectoryW(Path, _countof(Path) - 20);
    wcscat(Path, L"\\inf\\oem*.inf");
    Set = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES);

    hFind = FindFirstFileW(Path, &Find);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        do
        {
            SP_DEVINFO_DATA Device = { sizeof(Device) };

            Line(L"Published Name:", Find.cFileName);
            Inf = SetupOpenInfFileW(Find.cFileName, NULL, INF_STYLE_WIN4 | INF_STYLE_OLDNT, NULL);
            if (Inf != INVALID_HANDLE_VALUE)
            {
                InfVersion(Inf, L"Provider", 1, Text, _countof(Text));
                Line(L"Provider Name:", Text);
                InfVersion(Inf, L"Class", 1, Text, _countof(Text));
                Line(L"Class Name:", Text);
                InfVersion(Inf, L"DriverVer", 1, Date, _countof(Date));
                InfVersion(Inf, L"DriverVer", 2, Text, _countof(Text));
                if (*Date || *Text)
                    ConPrintf(StdOut, L"%-28ls%ls %ls\n", L"Driver Version:", Date, Text);
                SetupCloseInfFile(Inf);
            }
            else
            {
                Line(L"Note:", L"this file can't be read as a driver");
            }
            for (i = 0; Set != INVALID_HANDLE_VALUE && SetupDiEnumDeviceInfo(Set, i, &Device); ++i)
            {
                if (DriverValue(Set, &Device, REGSTR_VAL_INFPATH, Text, _countof(Text)) && !_wcsicmp(Text, Find.cFileName) &&
                    SetupDiGetDeviceInstanceIdW(Set, &Device, Text, _countof(Text), NULL))
                {
                    Line(L"Used by:", Text);
                }
            }
            ConPuts(StdOut, L"\n");
            ++Shown;
        } while (FindNextFileW(hFind, &Find));
        FindClose(hFind);
    }
    if (Set != INVALID_HANDLE_VALUE)
        SetupDiDestroyDeviceInfoList(Set);
    if (!Shown)
        ConPuts(StdOut, L"No drivers were added, only the ones that came with the system are there.\n");
    return 0;
}

static BOOL
HasId(PCWSTR List, PCWSTR Id)
{
    for (; List && *List; List += wcslen(List) + 1)
    {
        if (!_wcsicmp(List, Id))
            return TRUE;
    }
    return FALSE;
}

/* Is there a device with this ID? */
static BOOL
IsPresent(HDEVINFO Set, PCWSTR Id)
{
    SP_DEVINFO_DATA Device = { sizeof(Device) };
    DWORD i;

    for (i = 0; SetupDiEnumDeviceInfo(Set, i, &Device); ++i)
    {
        PWSTR Hardware = DeviceText(Set, &Device, SPDRP_HARDWAREID), Compatible = DeviceText(Set, &Device, SPDRP_COMPATIBLEIDS);
        BOOL Found = HasId(Hardware, Id) || HasId(Compatible, Id);

        free(Hardware);
        free(Compatible);
        if (Found)
            return TRUE;
    }
    return FALSE;
}

/* Every ID in the models of a driver that belongs to a device in this PC */
static int
InstallOnDevices(PCWSTR InfPath)
{
    INFCONTEXT Maker, Model;
    WCHAR Base[LINE_LEN], Target[LINE_LEN], Section[2 * LINE_LEN], Id[MAX_DEVICE_ID_LEN];
    DWORD m, i, Error, Last = 0, Done = 0, Fitting = 0;
    BOOL Restart;
    HDEVINFO Set;
    HINF Inf;

    Inf = SetupOpenInfFileW(InfPath, NULL, INF_STYLE_WIN4, NULL);
    if (Inf == INVALID_HANDLE_VALUE)
        return Fail(InfPath, GetLastError());
    Set = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);

    if (SetupFindFirstLineW(Inf, L"Manufacturer", NULL, &Maker))
    {
        do
        {
            if (!SetupGetStringFieldW(&Maker, 1, Base, _countof(Base), NULL))
                continue;
            for (m = 1; m <= SetupGetFieldCount(&Maker); ++m)
            {
                wcscpy(Section, Base);
                if (m > 1)
                {
                    if (!SetupGetStringFieldW(&Maker, m, Target, _countof(Target), NULL))
                        continue;
                    wcscat(Section, L".");
                    wcscat(Section, Target);
                }
                if (!SetupFindFirstLineW(Inf, Section, NULL, &Model))
                    continue;
                do
                {
                    for (i = 2; i <= SetupGetFieldCount(&Model); ++i)
                    {
                        if (!SetupGetStringFieldW(&Model, i, Id, _countof(Id), NULL) || !*Id || !IsPresent(Set, Id))
                            continue;
                        ++Fitting;
                        Restart = FALSE;
                        if (UpdateDriverForPlugAndPlayDevicesW(NULL, Id, InfPath, INSTALLFLAG_FORCE | INSTALLFLAG_NONINTERACTIVE, &Restart))
                        {
                            ConPrintf(StdOut, L"Installed on:               %ls\n", Id);
                            g_NeedRestart |= Restart;
                            ++Done;
                        }
                        else
                        {
                            Error = GetLastError();
                            if (Error != ERROR_NO_SUCH_DEVINST && Error != ERROR_NO_MORE_ITEMS)
                                Last = Error;
                            ConPrintf(StdOut, L"Not installed on:           %ls (error 0x%lx)\n", Id, Error);
                        }
                    }
                } while (SetupFindNextLine(&Model, &Model));
            }
        } while (SetupFindNextLine(&Maker, &Maker));
    }
    SetupCloseInfFile(Inf);
    if (Set != INVALID_HANDLE_VALUE)
        SetupDiDestroyDeviceInfoList(Set);

    if (!Fitting)
        ConPuts(StdOut, L"No device in this PC needs this driver.\n");
    return Done || !Fitting ? 0 : (int)(Last ? Last : ERROR_NO_SUCH_DEVINST);
}

static int
AddDriver(int argc, WCHAR *argv[])
{
    WCHAR Full[MAX_PATH], Folder[MAX_PATH], Path[2 * MAX_PATH], Copied[MAX_PATH];
    PWSTR File = NULL;
    WIN32_FIND_DATAW Find;
    BOOL Install = FALSE;
    HANDLE hFind;
    int a, Result = 0, One;

    if (argc < 3)
        return ERROR_INVALID_PARAMETER;
    for (a = 3; a < argc; ++a)
    {
        if (!_wcsicmp(argv[a], L"/install")) Install = TRUE;
        else
        {
            ConPrintf(StdErr, L"Not known: %ls\n", argv[a]);
            return ERROR_INVALID_PARAMETER;
        }
    }

    if (!GetFullPathNameW(argv[2], _countof(Full), Full, &File) || !File)
        return Fail(argv[2], ERROR_FILE_NOT_FOUND);
    hFind = FindFirstFileW(Full, &Find);
    if (hFind == INVALID_HANDLE_VALUE)
        return Fail(Full, GetLastError());
    lstrcpynW(Folder, Full, (int)(File - Full) + 1);

    do
    {
        wcscpy(Path, Folder);
        wcscat(Path, Find.cFileName);
        Line(L"Driver:", Path);
        *Copied = 0;
        One = 0;
        if (!SetupCopyOEMInfW(Path, Folder, SPOST_PATH, 0, Copied, _countof(Copied), NULL, NULL) && GetLastError() != ERROR_FILE_EXISTS)
        {
            One = Fail(L"Adding it", GetLastError());
        }
        else
        {
            PCWSTR Name = wcsrchr(Copied, L'\\');
            Line(L"Published Name:", Name ? Name + 1 : Copied);
            if (Install)
                One = InstallOnDevices(Path);
        }
        if (One)
            Result = One;
        ConPuts(StdOut, L"\n");
    } while (FindNextFileW(hFind, &Find));
    FindClose(hFind);
    return Result;
}

static BOOL
NeedsRestart(HDEVINFO Set, PSP_DEVINFO_DATA Device)
{
    SP_DEVINSTALL_PARAMS_W Params = { sizeof(Params) };

    return SetupDiGetDeviceInstallParamsW(Set, Device, &Params) && (Params.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART));
}

static int
Remove(HDEVINFO Set, PSP_DEVINFO_DATA Device)
{
    SP_REMOVEDEVICE_PARAMS Params = { { sizeof(SP_CLASSINSTALL_HEADER), DIF_REMOVE }, DI_REMOVEDEVICE_GLOBAL, 0 };

    if (!SetupDiSetClassInstallParamsW(Set, Device, &Params.ClassInstallHeader, sizeof(Params)) ||
        !SetupDiCallClassInstaller(DIF_REMOVE, Set, Device))
    {
        return Fail(L"Removing the device", GetLastError());
    }
    g_NeedRestart |= NeedsRestart(Set, Device);
    return 0;
}

static int
Change(HDEVINFO Set, PSP_DEVINFO_DATA Device, DWORD State)
{
    SP_PROPCHANGE_PARAMS Params = { { sizeof(SP_CLASSINSTALL_HEADER), DIF_PROPERTYCHANGE }, State, DICS_FLAG_GLOBAL, 0 };

    if (State == DICS_PROPCHANGE)
        Params.Scope = DICS_FLAG_CONFIGSPECIFIC;
    if (!SetupDiSetClassInstallParamsW(Set, Device, &Params.ClassInstallHeader, sizeof(Params)) ||
        !SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, Set, Device))
    {
        return Fail(L"Changing the device", GetLastError());
    }
    g_NeedRestart |= NeedsRestart(Set, Device);
    return 0;
}

static int
Scan(VOID)
{
    DEVINST Root;
    CONFIGRET Result = CM_Locate_DevNodeW(&Root, NULL, CM_LOCATE_DEVNODE_NORMAL);

    if (Result == CR_SUCCESS)
        Result = CM_Reenumerate_DevNode(Root, CM_REENUMERATE_SYNCHRONOUS);
    if (Result != CR_SUCCESS)
    {
        ConPrintf(StdErr, L"Looking for devices failed: configuration manager error %lu\n", (ULONG)Result);
        return ERROR_GEN_FAILURE;
    }
    ConPuts(StdOut, L"Looked for new and changed devices.\n");
    return 0;
}

static int
OneDevice(PCWSTR Id, PCWSTR What)
{
    SP_DEVINFO_DATA Device = { sizeof(Device) };
    HDEVINFO Set = SetupDiCreateDeviceInfoList(NULL, NULL);
    int Result;

    if (!SetupDiOpenDeviceInfoW(Set, Id, NULL, 0, &Device))
    {
        Result = Fail(Id, GetLastError());
    }
    else if (!_wcsicmp(What, L"/remove-device"))
    {
        Result = Remove(Set, &Device);
    }
    else
    {
        Result = Change(Set, &Device, !_wcsicmp(What, L"/enable-device") ? DICS_ENABLE :
                                      !_wcsicmp(What, L"/disable-device") ? DICS_DISABLE : DICS_PROPCHANGE);
    }
    SetupDiDestroyDeviceInfoList(Set);
    if (!Result)
        ConPrintf(StdOut, L"Done: %ls\n", Id);
    return Result;
}

static int
DeleteDriver(int argc, WCHAR *argv[])
{
    BOOL Uninstall = FALSE, Force = FALSE, Used = FALSE;
    SP_DEVINFO_DATA Device = { sizeof(Device) };
    WCHAR Text[MAX_PATH];
    HDEVINFO Set;
    DWORD i;
    int a;

    if (argc < 3)
        return ERROR_INVALID_PARAMETER;
    for (a = 3; a < argc; ++a)
    {
        if (!_wcsicmp(argv[a], L"/uninstall")) Uninstall = TRUE;
        else if (!_wcsicmp(argv[a], L"/force")) Force = TRUE;
        else
        {
            ConPrintf(StdErr, L"Not known: %ls\n", argv[a]);
            return ERROR_INVALID_PARAMETER;
        }
    }
    if (_wcsnicmp(argv[2], L"oem", 3) || wcspbrk(argv[2], L"\\/:"))
    {
        ConPuts(StdErr, L"Only drivers that were added can be deleted. Their names are in pnputil /enum-drivers, like oem3.inf.\n");
        return ERROR_INVALID_PARAMETER;
    }

    Set = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES);
    for (i = 0; Set != INVALID_HANDLE_VALUE && SetupDiEnumDeviceInfo(Set, i, &Device); ++i)
    {
        if (!DriverValue(Set, &Device, REGSTR_VAL_INFPATH, Text, _countof(Text)) || _wcsicmp(Text, argv[2]))
            continue;
        SetupDiGetDeviceInstanceIdW(Set, &Device, Text, _countof(Text), NULL);
        if (Uninstall)
        {
            ConPrintf(StdOut, L"Taking it off:              %ls\n", Text);
            Remove(Set, &Device);
        }
        else
        {
            Line(L"Used by:", Text);
            Used = TRUE;
        }
    }
    if (Set != INVALID_HANDLE_VALUE)
        SetupDiDestroyDeviceInfoList(Set);

    if (Used && !Force)
    {
        ConPuts(StdErr, L"Not deleted, a device uses it. Add /uninstall to take it off the device first, or /force.\n");
        return ERROR_SHARING_VIOLATION;
    }
    if (!SetupUninstallOEMInfW(argv[2], SUOI_FORCEDELETE, NULL))
        return Fail(L"Deleting the driver", GetLastError());
    ConPrintf(StdOut, L"Deleted: %ls\n", argv[2]);

    /* The devices come back, with the system's own driver if there is one */
    return Uninstall ? Scan() : 0;
}

int
wmain(int argc, WCHAR *argv[])
{
    PCWSTR Command = argc > 1 ? argv[1] : L"";
    int Result;

    ConInitStdStreams();

    if (!_wcsicmp(Command, L"/enum-devices"))
        Result = EnumDevices(argc, argv);
    else if (!_wcsicmp(Command, L"/enum-drivers"))
        Result = EnumDrivers();
    else if (!_wcsicmp(Command, L"/add-driver"))
        Result = AddDriver(argc, argv);
    else if (!_wcsicmp(Command, L"/delete-driver"))
        Result = DeleteDriver(argc, argv);
    else if (!_wcsicmp(Command, L"/scan-devices"))
        Result = Scan();
    else if (argc == 3 && (!_wcsicmp(Command, L"/enable-device") || !_wcsicmp(Command, L"/disable-device") ||
                           !_wcsicmp(Command, L"/restart-device") || !_wcsicmp(Command, L"/remove-device")))
        Result = OneDevice(argv[2], Command);
    else
    {
        ConPuts(StdOut, g_Usage);
        return argc < 2 || !wcscmp(Command, L"/?") ? 0 : ERROR_INVALID_PARAMETER;
    }

    if (!Result && g_NeedRestart)
    {
        ConPuts(StdOut, L"The PC has to be restarted for this.\n");
        Result = ERROR_SUCCESS_REBOOT_REQUIRED;
    }
    return Result;
}
