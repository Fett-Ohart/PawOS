/*
 * PROJECT:     PawOS new hardware
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     PawOS's own driver steps in when the maker's doesn't start
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * The maker's driver goes first. If it can't be loaded (a function is missing) or says
 * no to the device, it is noted down for this device, which puts it at the end
 * of the list (setupapi), and the next best driver is installed. The maker's package
 * stays in the driver store, so the Device Manager can go back to it.
 *
 * Looked at right after an installation, and once after each start of the PC, because
 * some drivers only come to life with the next start.
 *
 * Not covered: a driver that hangs or crashes the PC. That is what F8 is for.
 */

#include "newdev_private.h"

#include <cfgmgr32.h>
#include <pawdriver.h>

#define WAIT_FOR_START  5000    /* Milliseconds a new driver gets to say yes or no */

/* The driver is the reason. Resources, a switched off device and the like are not. */
static BOOL
IsDriverProblem(
    _In_ ULONG Problem)
{
    switch (Problem)
    {
        case CM_PROB_FAILED_START:
        case CM_PROB_FAILED_ADD:
        case CM_PROB_FAILED_DRIVER_ENTRY:
        case CM_PROB_DRIVER_FAILED_PRIOR_UNLOAD:
        case CM_PROB_DRIVER_FAILED_LOAD:
        case CM_PROB_DRIVER_SERVICE_KEY_INVALID:
        case CM_PROB_FAILED_POST_START:
            return TRUE;
    }
    return FALSE;
}

/* TRUE: the driver had its chance and the device doesn't work with it */
static BOOL
DriverFailed(
    _In_ DEVINST DevInst,
    _In_ DWORD Wait)
{
    ULONG Status, Problem;
    DWORD Start = GetTickCount();

    for (;;)
    {
        if (CM_Get_DevNode_Status(&Status, &Problem, DevInst, 0) != CR_SUCCESS)
            return FALSE;
        if (Status & DN_HAS_PROBLEM)
            return IsDriverProblem(Problem);
        if ((Status & DN_STARTED) || GetTickCount() - Start >= Wait)
            return FALSE;
        Sleep(100);
    }
}

static BOOL
ReadText(
    _In_ HKEY hKey,
    _In_ PCWSTR Name,
    _Out_writes_(Length) PWSTR Text,
    _In_ DWORD Length)
{
    DWORD Type, Size = (Length - 1) * sizeof(WCHAR);

    ZeroMemory(Text, Length * sizeof(WCHAR));
    if (RegQueryValueExW(hKey, Name, NULL, &Type, (PBYTE)Text, &Size) == ERROR_SUCCESS && Type == REG_SZ)
        return TRUE;
    *Text = UNICODE_NULL;
    return FALSE;
}

/* The driver the device has now. FALSE: none, or one that is only a name, without a service */
static BOOL
ReadInstalledDriver(
    _In_ HDEVINFO Set,
    _In_ PSP_DEVINFO_DATA Device,
    _Out_ PBOOL Ours,
    _Out_writes_opt_(PAW_ID_LENGTH) PWSTR Id)
{
    WCHAR Inf[MAX_PATH], Provider[200], Version[64], Description[300];
    BOOL Found;
    HKEY hKey;

    if (!SetupDiGetDeviceRegistryPropertyW(Set, Device, SPDRP_SERVICE, NULL,
                                           (PBYTE)Inf, sizeof(Inf), NULL) || !*Inf)
    {
        return FALSE;
    }

    hKey = SetupDiOpenDevRegKey(Set, Device, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_QUERY_VALUE);
    if (hKey == INVALID_HANDLE_VALUE)
        return FALSE;
    Found = ReadText(hKey, REGSTR_VAL_INFPATH, Inf, ARRAYSIZE(Inf)) && *Inf;
    ReadText(hKey, REGSTR_VAL_PROVIDER_NAME, Provider, ARRAYSIZE(Provider));
    ReadText(hKey, L"DriverVersion", Version, ARRAYSIZE(Version));
    ReadText(hKey, REGSTR_VAL_DRVDESC, Description, ARRAYSIZE(Description));
    RegCloseKey(hKey);
    if (!Found)
        return FALSE;

    *Ours = PawIsOurInf(Inf);
    if (Id)
        PawMakeId(Id, Provider, Version, Description);
    return TRUE;
}

static VOID
WriteChoice(
    _In_ HKEY hKey,
    _In_opt_ PCWSTR Choice)
{
    if (Choice)
        RegSetValueExW(hKey, PAW_CHOICE, 0, REG_SZ, (const BYTE *)Choice, (wcslen(Choice) + 1) * sizeof(WCHAR));
    else
        RegDeleteValueW(hKey, PAW_CHOICE);
}

/* FALSE: it is on the list already */
static BOOL
RememberFailed(
    _In_ HKEY hKey,
    _In_ PCWSTR Id)
{
    PWSTR List, p;
    SIZE_T Used;
    BOOL New = FALSE;

    List = HeapAlloc(GetProcessHeap(), 0, PAW_MAX_FAILED * sizeof(WCHAR));
    if (!List)
        return FALSE;
    PawReadFailed(hKey, List);
    if (!PawHasFailed(List, Id))
    {
        for (p = List; *p; p += wcslen(p) + 1)
            ;
        Used = p - List;
        /* Full: start over, old versions are long gone */
        if (Used + wcslen(Id) + 3 > PAW_MAX_FAILED)
            Used = 0;
        wcscpy(List + Used, Id);
        Used += wcslen(Id) + 1;
        List[Used++] = UNICODE_NULL;
        New = RegSetValueExW(hKey, PAW_FAILED, 0, REG_MULTI_SZ, (const BYTE *)List,
                             Used * sizeof(WCHAR)) == ERROR_SUCCESS;
    }
    HeapFree(GetProcessHeap(), 0, List);
    return New;
}

static BOOL
SelectedIsOurs(
    _In_ PDEVINSTDATA Data,
    _In_ PSP_DRVINFO_DATA_W Driver,
    _Out_writes_opt_(PAW_ID_LENGTH) PWSTR Id)
{
    SP_DRVINFO_DETAIL_DATA_W Detail;

    if (Id)
        PawMakeIdFromInfo(Id, Driver->ProviderName, Driver->DriverVersion, Driver->Description);

    ZeroMemory(&Detail, sizeof(Detail));
    Detail.cbSize = sizeof(Detail);
    if (!SetupDiGetDriverInfoDetailW(Data->hDevInfo, &Data->devInfoData, Driver, &Detail, sizeof(Detail), NULL) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
    {
        return FALSE;
    }
    return PawIsOurInf(Detail.InfFileName);
}

/* A new list from the driver store, in the order that counts now */
static BOOL
SearchAgain(
    _In_ PDEVINSTDATA Data)
{
    SetupDiDestroyDriverInfoList(Data->hDevInfo, &Data->devInfoData, SPDIT_COMPATDRIVER);
    return SearchDriver(Data, NULL, NULL);
}

static BOOL
NeedsRestart(
    _In_ PDEVINSTDATA Data)
{
    SP_DEVINSTALL_PARAMS_W Params;

    Params.cbSize = sizeof(Params);
    return SetupDiGetDeviceInstallParamsW(Data->hDevInfo, &Data->devInfoData, &Params) &&
           (Params.Flags & (DI_NEEDRESTART | DI_NEEDREBOOT));
}

/* Filters belong to the driver that brought them: the next one can't start with half of it missing */
static VOID
RemoveFilters(
    _In_ PDEVINSTDATA Data)
{
    SetupDiSetDeviceRegistryPropertyW(Data->hDevInfo, &Data->devInfoData, SPDRP_UPPERFILTERS, NULL, 0);
    SetupDiSetDeviceRegistryPropertyW(Data->hDevInfo, &Data->devInfoData, SPDRP_LOWERFILTERS, NULL, 0);
}

static VOID
StepIn(
    _In_ PDEVINSTDATA Data,
    _In_ DWORD Wait)
{
    WCHAR Failed[PAW_ID_LENGTH], Next[PAW_ID_LENGTH];
    BOOL Ours, Changed = FALSE;
    HKEY hKey;

    /* Each round puts one more maker's driver on the list, so this ends */
    while (ReadInstalledDriver(Data->hDevInfo, &Data->devInfoData, &Ours, Failed) &&
           !Ours &&
           DriverFailed(Data->devInfoData.DevInst, Wait))
    {
        hKey = PawOpenParameters(Data->hDevInfo, &Data->devInfoData, TRUE);
        if (hKey == INVALID_HANDLE_VALUE)
            break;
        Ours = RememberFailed(hKey, Failed);
        if (PawReadChoice(hKey) == PawTheirs)
            WriteChoice(hKey, NULL);
        RegCloseKey(hKey);

        /* It was on the list and is back: nothing better is there */
        if (!Ours && Changed)
            break;

        if (!SearchAgain(Data))
            break;
        Ours = SelectedIsOurs(Data, &Data->drvInfoData, Next);
        if (!Ours && _wcsicmp(Next, Failed) == 0)
        {
            TRACE("No other driver for this device\n");
            break;
        }

        ERR("%S doesn't start, taking %S\n", Failed, Next);
        RemoveFilters(Data);
        if (!PrepareCurrentDriver(Data) || !RunInstall(Data))
        {
            ERR("The other driver couldn't be installed, error %lu\n", GetLastError());
            break;
        }
        Changed = TRUE;
        Wait = WAIT_FOR_START;
        if (Ours || NeedsRestart(Data))
            break;
    }

    if (Changed && !Data->bQuiet && ReadInstalledDriver(Data->hDevInfo, &Data->devInfoData, &Ours, NULL) && Ours)
        ShowStepInNotice(Data);
}

/* Called after every installation */
VOID
CheckNewDriver(
    _In_ PDEVINSTDATA Data)
{
    DWORD Error = GetLastError();

    if (!NeedsRestart(Data))
        StepIn(Data, WAIT_FOR_START);
    SetLastError(Error);
}

/* A setup program brings a driver. FALSE: the user said "ours" and nothing forces it in */
BOOL
MayInstallTheirs(
    _In_ PDEVINSTDATA Data,
    _In_ BOOL Force)
{
    BOOL May = TRUE;
    HKEY hKey;

    if (SelectedIsOurs(Data, &Data->drvInfoData, NULL))
        return TRUE;
    hKey = PawOpenParameters(Data->hDevInfo, &Data->devInfoData, FALSE);
    if (hKey == INVALID_HANDLE_VALUE)
        return TRUE;
    if (PawReadChoice(hKey) == PawOurs)
        May = Force;
    RegCloseKey(hKey);

    if (May && Force)
        ForgetChoice(Data);
    return May;
}

/* The user picks a driver by hand: from now on the best one goes first again */
VOID
ForgetChoice(
    _In_ PDEVINSTDATA Data)
{
    HKEY hKey = PawOpenParameters(Data->hDevInfo, &Data->devInfoData, TRUE);

    if (hKey == INVALID_HANDLE_VALUE)
        return;
    WriteChoice(hKey, NULL);
    RegDeleteValueW(hKey, PAW_FAILED);
    RegCloseKey(hKey);
}

/* rundll32 newdev.dll,CheckDrivers: started by the Plug and Play service after the PC has started */
VOID WINAPI
CheckDriversW(
    _In_ HWND hWndOwner,
    _In_ HINSTANCE hInstance,
    _In_ LPWSTR CommandLine,
    _In_ INT Show)
{
    DEVINSTDATA Data;
    DWORD i;

    UNREFERENCED_PARAMETER(hWndOwner);
    UNREFERENCED_PARAMETER(hInstance);
    UNREFERENCED_PARAMETER(CommandLine);
    UNREFERENCED_PARAMETER(Show);

    ZeroMemory(&Data, sizeof(Data));
    Data.hDevInfo = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (Data.hDevInfo == INVALID_HANDLE_VALUE)
        return;
    Data.devInfoData.cbSize = sizeof(Data.devInfoData);
    for (i = 0; SetupDiEnumDeviceInfo(Data.hDevInfo, i, &Data.devInfoData); i++)
        StepIn(&Data, 0);
    SetupDiDestroyDeviceInfoList(Data.hDevInfo);
}

static BOOL
OpenDevice(
    _In_ PCWSTR InstanceId,
    _Out_ PDEVINSTDATA Data)
{
    ZeroMemory(Data, sizeof(*Data));
    Data->hDevInfo = SetupDiCreateDeviceInfoListExW(NULL, NULL, NULL, NULL);
    if (Data->hDevInfo == INVALID_HANDLE_VALUE)
        return FALSE;
    Data->devInfoData.cbSize = sizeof(Data->devInfoData);
    if (SetupDiOpenDeviceInfoW(Data->hDevInfo, InstanceId, NULL, 0, &Data->devInfoData))
        return TRUE;
    SetupDiDestroyDeviceInfoList(Data->hDevInfo);
    return FALSE;
}

/* For the Device Manager: PAW_STATE_xxx. 0 if nobody can tell. */
DWORD WINAPI
PawDriverState(
    _In_ PCWSTR InstanceId)
{
    DEVINSTDATA Data;
    SP_DRVINFO_DATA_W Driver;
    DWORD State = 0, i;
    BOOL Ours;

    if (!OpenDevice(InstanceId, &Data))
        return 0;

    if (ReadInstalledDriver(Data.hDevInfo, &Data.devInfoData, &Ours, NULL))
        State |= Ours ? PAW_STATE_IS_OURS : PAW_STATE_IS_THEIRS;
    if (SearchDriver(&Data, NULL, NULL))
    {
        Driver.cbSize = sizeof(Driver);
        for (i = 0; SetupDiEnumDriverInfoW(Data.hDevInfo, &Data.devInfoData, SPDIT_COMPATDRIVER, i, &Driver); i++)
            State |= SelectedIsOurs(&Data, &Driver, NULL) ? PAW_STATE_HAVE_OURS : PAW_STATE_HAVE_THEIRS;
    }
    SetupDiDestroyDeviceInfoList(Data.hDevInfo);
    return State;
}

/* For the Device Manager: the user picked PawOS's own driver, or the maker's */
BOOL WINAPI
PawUseDriver(
    _In_ PCWSTR InstanceId,
    _In_ BOOL Ours,
    _Out_ PBOOL NeedReboot)
{
    DEVINSTDATA Data;
    BOOL Ok = FALSE;
    DWORD Error = ERROR_SUCCESS;
    HKEY hKey;

    *NeedReboot = FALSE;
    if (!OpenDevice(InstanceId, &Data))
        return FALSE;

    hKey = PawOpenParameters(Data.hDevInfo, &Data.devInfoData, TRUE);
    if (hKey == INVALID_HANDLE_VALUE)
    {
        Error = ERROR_ACCESS_DENIED;
        goto done;
    }
    WriteChoice(hKey, Ours ? L"ours" : L"theirs");
    /* Who asks for the maker's driver gives it a new chance */
    if (!Ours)
        RegDeleteValueW(hKey, PAW_FAILED);

    if (!SearchDriver(&Data, NULL, NULL) || SelectedIsOurs(&Data, &Data.drvInfoData, NULL) != Ours)
    {
        WriteChoice(hKey, NULL);
        Error = ERROR_NOT_FOUND;
    }
    else
    {
        RemoveFilters(&Data);
        Data.bQuiet = TRUE;
        Ok = InstallCurrentDriver(&Data);
        if (!Ok)
            Error = GetLastError();
        *NeedReboot = NeedsRestart(&Data);
    }
    RegCloseKey(hKey);

done:
    SetupDiDestroyDeviceInfoList(Data.hDevInfo);
    SetLastError(Error);
    return Ok;
}
