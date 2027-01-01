/*
 * PROJECT:     PawOS new device installer (newdev.dll)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Whole driver packages: DiInstallDriver, DiUninstallDriver and
 *              their relatives, which makers' installers call since Vista
 */

#include "newdev_private.h"

#include <winnls.h>
#include <stdlib.h>
#include <cfgmgr32.h>
#include <strsafe.h>

#ifndef DIIRFLAG_FORCE_INF
#define DIIRFLAG_FORCE_INF 0x00000002
#endif
#define DIIRFLAG_ALLOWED         0x0000001F
#define DIURFLAG_NO_REMOVE_INF   0x00000001
#define DIIDFLAG_ALLOWED         0x0000000F
#define DIIDFLAG_INSTALL_NULL    0x00000004

/* A sorted list of the hardware IDs an INF has drivers for */
typedef struct _ID_LIST
{
    PWSTR *Ids;
    DWORD Count, Room;
} ID_LIST, *PID_LIST;

static int __cdecl
CompareIds(const void *a, const void *b)
{
    return _wcsicmp(*(PWSTR const *)a, *(PWSTR const *)b);
}

static BOOL
AddId(PID_LIST List, PCWSTR Id)
{
    SIZE_T Size = (wcslen(Id) + 1) * sizeof(WCHAR);
    PWSTR Copy;

    if (List->Count == List->Room)
    {
        DWORD Room = List->Room ? List->Room * 2 : 256;
        PWSTR *New = List->Ids ? HeapReAlloc(GetProcessHeap(), 0, List->Ids, Room * sizeof(PWSTR))
                               : HeapAlloc(GetProcessHeap(), 0, Room * sizeof(PWSTR));
        if (!New)
            return FALSE;
        List->Ids = New;
        List->Room = Room;
    }
    Copy = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Copy)
        return FALSE;
    memcpy(Copy, Id, Size);
    List->Ids[List->Count++] = Copy;
    return TRUE;
}

static VOID
FreeIds(PID_LIST List)
{
    DWORD i;

    for (i = 0; i < List->Count; i++)
        HeapFree(GetProcessHeap(), 0, List->Ids[i]);
    HeapFree(GetProcessHeap(), 0, List->Ids);
    ZeroMemory(List, sizeof(*List));
}

static BOOL
HasId(PID_LIST List, PCWSTR Id)
{
    return List->Count && bsearch(&Id, List->Ids, List->Count, sizeof(PWSTR), CompareIds) != NULL;
}

/* Reads the models that fit this Windows version and processor */
static BOOL
ReadIds(PCWSTR InfPath, PID_LIST List)
{
    INFCONTEXT Maker, Model;
    WCHAR Section[LINE_LEN], Id[MAX_DEVICE_ID_LEN];
    DWORD Field, Fields;
    HINF Inf;
    BOOL Ok = TRUE;

    Inf = SetupOpenInfFileW(InfPath, NULL, INF_STYLE_WIN4, NULL);
    if (Inf == INVALID_HANDLE_VALUE)
        return FALSE;

    if (SetupFindFirstLineW(Inf, L"Manufacturer", NULL, &Maker))
    {
        do
        {
            if (!SetupDiGetActualModelsSectionW(&Maker, NULL, Section, ARRAYSIZE(Section), NULL, NULL) ||
                !SetupFindFirstLineW(Inf, Section, NULL, &Model))
            {
                continue;
            }
            do
            {
                Fields = SetupGetFieldCount(&Model);
                for (Field = 2; Field <= Fields && Ok; Field++)
                {
                    if (SetupGetStringFieldW(&Model, Field, Id, ARRAYSIZE(Id), NULL) && *Id)
                        Ok = AddId(List, Id);
                }
            } while (Ok && SetupFindNextLine(&Model, &Model));
        } while (Ok && SetupFindNextLine(&Maker, &Maker));
    }
    SetupCloseInfFile(Inf);
    if (!Ok)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    if (List->Count)
        qsort(List->Ids, List->Count, sizeof(PWSTR), CompareIds);
    return TRUE;
}

static BOOL
DeviceFits(HDEVINFO Set, PSP_DEVINFO_DATA Device, PID_LIST List)
{
    static const DWORD Properties[] = { SPDRP_HARDWAREID, SPDRP_COMPATIBLEIDS };
    DWORD i, Size;
    PWSTR Buffer, Id;
    BOOL Fits = FALSE;

    for (i = 0; i < ARRAYSIZE(Properties) && !Fits; i++)
    {
        Size = 0;
        SetupDiGetDeviceRegistryPropertyW(Set, Device, Properties[i], NULL, NULL, 0, &Size);
        if (!Size)
            continue;
        Buffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size + 2 * sizeof(WCHAR));
        if (!Buffer)
            break;
        if (SetupDiGetDeviceRegistryPropertyW(Set, Device, Properties[i], NULL, (PBYTE)Buffer, Size, NULL))
        {
            for (Id = Buffer; *Id && !Fits; Id += wcslen(Id) + 1)
                Fits = HasId(List, Id);
        }
        HeapFree(GetProcessHeap(), 0, Buffer);
    }
    return Fits;
}

static VOID
NoteReboot(HDEVINFO Set, PSP_DEVINFO_DATA Device, PBOOL Reboot)
{
    SP_DEVINSTALL_PARAMS_W Params;

    Params.cbSize = sizeof(Params);
    if (SetupDiGetDeviceInstallParamsW(Set, Device, &Params) &&
        (Params.Flags & (DI_NEEDRESTART | DI_NEEDREBOOT)))
    {
        *Reboot = TRUE;
    }
}

BOOL WINAPI
DiInstallDriverW(
    HWND hwndParent,
    LPCWSTR InfPath,
    DWORD Flags,
    PBOOL NeedReboot)
{
    WCHAR FullPath[MAX_PATH];
    DEVINSTDATA Data;
    ID_LIST List = { 0 };
    BOOL Reboot = FALSE;
    DWORD i, Length;

    TRACE("(%p, %s, 0x%lx, %p)\n", hwndParent, debugstr_w(InfPath), Flags, NeedReboot);

    if (NeedReboot)
        *NeedReboot = FALSE;
    if (!InfPath || !*InfPath)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (Flags & ~DIIRFLAG_ALLOWED)
    {
        SetLastError(ERROR_INVALID_FLAGS);
        return FALSE;
    }
    Length = GetFullPathNameW(InfPath, ARRAYSIZE(FullPath), FullPath, NULL);
    if (Length == 0 || Length >= ARRAYSIZE(FullPath))
    {
        if (Length)
            SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }

    /* Into the driver store first: the device may be plugged in next week */
    if (!SetupCopyOEMInfW(FullPath, NULL, SPOST_PATH, 0, NULL, 0, NULL, NULL))
    {
        ERR("SetupCopyOEMInf(%s) failed with error %lu\n", debugstr_w(FullPath), GetLastError());
        return FALSE;
    }

    if (!ReadIds(FullPath, &List))
        return FALSE;

    ZeroMemory(&Data, sizeof(Data));
    Data.hDevInfo = SetupDiGetClassDevsW(NULL, NULL, hwndParent, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (Data.hDevInfo != INVALID_HANDLE_VALUE)
    {
        Data.devInfoData.cbSize = sizeof(Data.devInfoData);
        for (i = 0; SetupDiEnumDeviceInfo(Data.hDevInfo, i, &Data.devInfoData); i++)
        {
            if (!DeviceFits(Data.hDevInfo, &Data.devInfoData, &List))
                continue;
            if (!SearchDriver(&Data, NULL, FullPath))
                continue;
            if (!MayInstallTheirs(&Data, (Flags & DIIRFLAG_FORCE_INF) != 0))
                continue;
            if (!InstallCurrentDriver(&Data))
            {
                /* The package is in the store, that is what TRUE stands for */
                ERR("A device that fits didn't take the driver, error %lu\n", GetLastError());
                continue;
            }
            NoteReboot(Data.hDevInfo, &Data.devInfoData, &Reboot);
        }
        SetupDiDestroyDeviceInfoList(Data.hDevInfo);
    }
    FreeIds(&List);

    if (NeedReboot)
        *NeedReboot = Reboot;
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

/* The bytes of two files are the same */
static BOOL
SameFile(PCWSTR Path1, PCWSTR Path2)
{
    BYTE Buffer1[4096], Buffer2[4096];
    DWORD Read1 = 0, Read2 = 0;
    HANDLE File1, File2;
    BOOL Same = FALSE;

    File1 = CreateFileW(Path1, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    File2 = CreateFileW(Path2, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File1 != INVALID_HANDLE_VALUE && File2 != INVALID_HANDLE_VALUE &&
        GetFileSize(File1, NULL) == GetFileSize(File2, NULL))
    {
        do
        {
            Same = ReadFile(File1, Buffer1, sizeof(Buffer1), &Read1, NULL) &&
                   ReadFile(File2, Buffer2, sizeof(Buffer2), &Read2, NULL) &&
                   Read1 == Read2 && !memcmp(Buffer1, Buffer2, Read1);
        } while (Same && Read1);
    }
    if (File1 != INVALID_HANDLE_VALUE)
        CloseHandle(File1);
    if (File2 != INVALID_HANDLE_VALUE)
        CloseHandle(File2);
    return Same;
}

/* The oemN.inf that a package was published as */
static BOOL
FindPublishedInf(PCWSTR InfPath, PWSTR Name, DWORD Chars)
{
    WCHAR Directory[MAX_PATH], Path[MAX_PATH];
    WIN32_FIND_DATAW Data;
    HANDLE Find;
    BOOL Found = FALSE;

    if (!GetWindowsDirectoryW(Directory, ARRAYSIZE(Directory) - 20))
        return FALSE;
    wcscat(Directory, L"\\inf\\");
    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%soem*.inf", Directory);
    Find = FindFirstFileW(Path, &Data);
    if (Find == INVALID_HANDLE_VALUE)
        return FALSE;
    do
    {
        StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s%s", Directory, Data.cFileName);
        Found = !_wcsicmp(Path, InfPath) || SameFile(Path, InfPath);
        if (Found)
            StringCchCopyW(Name, Chars, Data.cFileName);
    } while (!Found && FindNextFileW(Find, &Data));
    FindClose(Find);
    return Found;
}

static BOOL
DeviceUsesInf(HDEVINFO Set, PSP_DEVINFO_DATA Device, PCWSTR InfName)
{
    WCHAR Value[MAX_PATH];
    DWORD Size = sizeof(Value) - sizeof(WCHAR);
    HKEY Key;
    BOOL Uses = FALSE;

    Key = SetupDiOpenDevRegKey(Set, Device, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
    if (Key == INVALID_HANDLE_VALUE)
        return FALSE;
    ZeroMemory(Value, sizeof(Value));
    if (RegQueryValueExW(Key, L"InfPath", NULL, NULL, (PBYTE)Value, &Size) == ERROR_SUCCESS)
        Uses = !_wcsicmp(Value, InfName);
    RegCloseKey(Key);
    return Uses;
}

BOOL WINAPI
DiUninstallDevice(
    HWND hwndParent,
    HDEVINFO DeviceInfoSet,
    PSP_DEVINFO_DATA DeviceInfoData,
    DWORD Flags,
    PBOOL NeedReboot)
{
    SP_REMOVEDEVICE_PARAMS Remove;
    BOOL Reboot = FALSE, Ok;

    if (NeedReboot)
        *NeedReboot = FALSE;
    if (Flags)
    {
        SetLastError(ERROR_INVALID_FLAGS);
        return FALSE;
    }
    Remove.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
    Remove.ClassInstallHeader.InstallFunction = DIF_REMOVE;
    Remove.Scope = DI_REMOVEDEVICE_GLOBAL;
    Remove.HwProfile = 0;
    Ok = SetupDiSetClassInstallParamsW(DeviceInfoSet, DeviceInfoData, &Remove.ClassInstallHeader, sizeof(Remove)) &&
         SetupDiCallClassInstaller(DIF_REMOVE, DeviceInfoSet, DeviceInfoData);
    if (Ok)
    {
        NoteReboot(DeviceInfoSet, DeviceInfoData, &Reboot);
        if (NeedReboot)
            *NeedReboot = Reboot;
    }
    return Ok;
}

BOOL WINAPI
DiUninstallDriverW(
    HWND hwndParent,
    LPCWSTR InfPath,
    DWORD Flags,
    PBOOL NeedReboot)
{
    WCHAR FullPath[MAX_PATH], Name[MAX_PATH];
    SP_DEVINFO_DATA Device;
    BOOL Reboot = FALSE, One, Removed = FALSE;
    HDEVINFO Set;
    DEVINST Root;
    DWORD i, Length;

    TRACE("(%p, %s, 0x%lx, %p)\n", hwndParent, debugstr_w(InfPath), Flags, NeedReboot);

    if (NeedReboot)
        *NeedReboot = FALSE;
    if (!InfPath || !*InfPath)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (Flags & ~DIURFLAG_NO_REMOVE_INF)
    {
        SetLastError(ERROR_INVALID_FLAGS);
        return FALSE;
    }
    Length = GetFullPathNameW(InfPath, ARRAYSIZE(FullPath), FullPath, NULL);
    if (Length == 0 || Length >= ARRAYSIZE(FullPath))
        return FALSE;
    if (!FindPublishedInf(FullPath, Name, ARRAYSIZE(Name)))
    {
        SetLastError(ERROR_FILE_NOT_FOUND);
        return FALSE;
    }

    /* Also devices that aren't plugged in right now */
    Set = SetupDiGetClassDevsW(NULL, NULL, hwndParent, DIGCF_ALLCLASSES);
    if (Set != INVALID_HANDLE_VALUE)
    {
        Device.cbSize = sizeof(Device);
        for (i = 0; SetupDiEnumDeviceInfo(Set, i, &Device); i++)
        {
            if (DeviceUsesInf(Set, &Device, Name) &&
                DiUninstallDevice(hwndParent, Set, &Device, 0, &One))
            {
                Removed = TRUE;
                Reboot |= One;
            }
        }
        SetupDiDestroyDeviceInfoList(Set);
    }

    if (!(Flags & DIURFLAG_NO_REMOVE_INF) && !SetupUninstallOEMInfW(Name, SUOI_FORCEDELETE, NULL))
        return FALSE;

    /* The devices come back with whatever else fits them */
    if (Removed && CM_Locate_DevNodeW(&Root, NULL, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS)
        CM_Reenumerate_DevNode(Root, 0);

    if (NeedReboot)
        *NeedReboot = Reboot;
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL WINAPI
DiInstallDevice(
    HWND hwndParent,
    HDEVINFO DeviceInfoSet,
    PSP_DEVINFO_DATA DeviceInfoData,
    PSP_DRVINFO_DATA_W DriverInfoData,
    DWORD Flags,
    PBOOL NeedReboot)
{
    DEVINSTDATA Data;
    BOOL Reboot = FALSE, Ok;

    if (NeedReboot)
        *NeedReboot = FALSE;
    if (Flags & ~DIIDFLAG_ALLOWED)
    {
        SetLastError(ERROR_INVALID_FLAGS);
        return FALSE;
    }

    ZeroMemory(&Data, sizeof(Data));
    Data.hDevInfo = DeviceInfoSet;
    Data.devInfoData = *DeviceInfoData;

    if (Flags & DIIDFLAG_INSTALL_NULL)
    {
        Ok = SetupDiSetSelectedDriverW(DeviceInfoSet, DeviceInfoData, NULL) &&
             SetupDiCallClassInstaller(DIF_INSTALLDEVICE, DeviceInfoSet, DeviceInfoData);
    }
    else if (DriverInfoData)
    {
        Data.drvInfoData = *DriverInfoData;
        Ok = SetupDiSetSelectedDriverW(DeviceInfoSet, DeviceInfoData, DriverInfoData) &&
             InstallPreparedDriver(&Data);
    }
    else
    {
        Ok = SearchDriver(&Data, NULL, NULL) && InstallCurrentDriver(&Data);
    }
    if (Ok)
    {
        NoteReboot(DeviceInfoSet, DeviceInfoData, &Reboot);
        if (NeedReboot)
            *NeedReboot = Reboot;
    }
    return Ok;
}

BOOL WINAPI
DiRollbackDriver(
    HDEVINFO DeviceInfoSet,
    PSP_DEVINFO_DATA DeviceInfoData,
    HWND hwndParent,
    DWORD Flags,
    PBOOL NeedReboot)
{
    /* No copy of the driver before this one is kept: "nothing to go back to" */
    if (NeedReboot)
        *NeedReboot = FALSE;
    SetLastError(ERROR_NO_MORE_ITEMS);
    return FALSE;
}

static PWSTR
WidePath(LPCSTR Path)
{
    PWSTR Wide;
    int Length;

    if (!Path)
        return NULL;
    Length = MultiByteToWideChar(CP_ACP, 0, Path, -1, NULL, 0);
    Wide = HeapAlloc(GetProcessHeap(), 0, Length * sizeof(WCHAR));
    if (Wide)
        MultiByteToWideChar(CP_ACP, 0, Path, -1, Wide, Length);
    return Wide;
}

BOOL WINAPI
DiInstallDriverA(HWND hwndParent, LPCSTR InfPath, DWORD Flags, PBOOL NeedReboot)
{
    PWSTR Path = WidePath(InfPath);
    BOOL Ok = DiInstallDriverW(hwndParent, Path, Flags, NeedReboot);
    DWORD Error = GetLastError();

    HeapFree(GetProcessHeap(), 0, Path);
    SetLastError(Error);
    return Ok;
}

BOOL WINAPI
DiUninstallDriverA(HWND hwndParent, LPCSTR InfPath, DWORD Flags, PBOOL NeedReboot)
{
    PWSTR Path = WidePath(InfPath);
    BOOL Ok = DiUninstallDriverW(hwndParent, Path, Flags, NeedReboot);
    DWORD Error = GetLastError();

    HeapFree(GetProcessHeap(), 0, Path);
    SetLastError(Error);
    return Ok;
}
