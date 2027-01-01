/*
 * PROJECT:     PawOS Setup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The folders "Drivers" and "Extra Files" on the install stick
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * Like the $OEM$ folder of Windows XP. syssetup (TakeDriversFromStick) has added the drivers to the PawOS that runs
 * from the stick before Setup started, so drives that need them are in the list. Here they are taken along:
 * - a driver that runs here and starts with the PC does so in the new PawOS too, it may be the one of the very drive
 *   PawOS is on;
 * - the packages are copied too, and Setup's second half installs them the usual way.
 */

#include "reactos.h"
#include <setupapi.h>
#include <ndk/cmfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/setypes.h>

#define NDEBUG
#include <debug.h>

#define NEW_SYSTEM L"PawNewSystem"

static NTSTATUS
MakeFolder(
    _In_ PCWSTR NtPath)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Folder;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, NtPath);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateFile(&Folder, FILE_LIST_DIRECTORY | SYNCHRONIZE, &ObjectAttributes, &Iosb, NULL,
                          FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF,
                          FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (NT_SUCCESS(Status))
        NtClose(Folder);
    return Status;
}

/* The source is a path like C:\Drivers, the destination one like \Device\Harddisk1\Partition2\PawOS\ExtraDrivers */
static BOOL
CopyFolder(
    _In_ PCWSTR Source,
    _In_ PCWSTR NtSource,
    _In_ PCWSTR NtTarget,
    _In_ BOOL bRoot)
{
    WCHAR Path[MAX_PATH], From[MAX_PATH], To[MAX_PATH];
    WIN32_FIND_DATAW Data;
    HANDLE Find;
    NTSTATUS Status;
    BOOL Good = TRUE;

    if (FAILED(StringCchPrintfW(Path, _countof(Path), L"%s\\*", Source)))
        return FALSE;
    Find = FindFirstFileW(Path, &Data);
    if (Find == INVALID_HANDLE_VALUE)
        return TRUE;

    /* C: itself is there already, and its name without a backslash at the end means the whole volume */
    Status = bRoot ? STATUS_SUCCESS : MakeFolder(NtTarget);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Couldn't make %S (0x%lx)\n", NtTarget, Status);
        FindClose(Find);
        return FALSE;
    }

    do
    {
        if (!wcscmp(Data.cFileName, L".") || !wcscmp(Data.cFileName, L".."))
            continue;
        /* It explains the folder to people (make-usb-stick.sh) */
        if (bRoot && !_wcsicmp(Data.cFileName, L"READ ME.txt"))
            continue;
        if (FAILED(StringCchPrintfW(Path, _countof(Path), L"%s\\%s", Source, Data.cFileName)) ||
            FAILED(StringCchPrintfW(From, _countof(From), L"%s\\%s", NtSource, Data.cFileName)) ||
            FAILED(StringCchPrintfW(To, _countof(To), L"%s\\%s", NtTarget, Data.cFileName)))
        {
            DPRINT1("The path of %S is too long\n", Data.cFileName);
            Good = FALSE;
            continue;
        }

        if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            if (!CopyFolder(Path, From, To, FALSE))
                Good = FALSE;
            continue;
        }

        /* An empty file can't be copied that way, and nobody misses it */
        if (!Data.nFileSizeLow && !Data.nFileSizeHigh)
            continue;
        Status = SetupCopyFile(From, To, FALSE);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Couldn't copy %S (0x%lx)\n", From, Status);
            Good = FALSE;
        }
    } while (FindNextFileW(Find, &Data));

    FindClose(Find);
    return Good;
}

static VOID
CopyKey(
    _In_ HKEY From,
    _In_ HKEY To)
{
    WCHAR Name[256];
    DWORD Index, NameLength, Size, Type, Biggest = 0;
    PBYTE Data;
    HKEY FromSub, ToSub;

    if (RegQueryInfoKeyW(From, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, &Biggest, NULL, NULL) != ERROR_SUCCESS)
        return;
    Data = HeapAlloc(GetProcessHeap(), 0, Biggest + sizeof(WCHAR));
    if (!Data)
        return;

    for (Index = 0; ; ++Index)
    {
        NameLength = _countof(Name);
        Size = Biggest;
        if (RegEnumValueW(From, Index, Name, &NameLength, NULL, &Type, Data, &Size) != ERROR_SUCCESS)
            break;
        RegSetValueExW(To, Name, 0, Type, Data, Size);
    }
    HeapFree(GetProcessHeap(), 0, Data);

    for (Index = 0; ; ++Index)
    {
        NameLength = _countof(Name);
        if (RegEnumKeyExW(From, Index, Name, &NameLength, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        /* The list of devices that run with this driver right now */
        if (!_wcsicmp(Name, L"Enum"))
            continue;
        if (RegOpenKeyExW(From, Name, 0, KEY_READ, &FromSub) != ERROR_SUCCESS)
            continue;
        if (RegCreateKeyExW(To, Name, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &ToSub, NULL) == ERROR_SUCCESS)
        {
            CopyKey(FromSub, ToSub);
            RegCloseKey(ToSub);
        }
        RegCloseKey(FromSub);
    }
}

static VOID
GetText(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _Out_writes_(Count) PWSTR Text,
    _In_ DWORD Count)
{
    DWORD Size = (Count - 1) * sizeof(WCHAR), Type;

    ZeroMemory(Text, Count * sizeof(WCHAR));
    if (RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)Text, &Size) != ERROR_SUCCESS ||
        (Type != REG_SZ && Type != REG_EXPAND_SZ))
    {
        *Text = UNICODE_NULL;
    }
}

/* One service with its file, as it is here */
static BOOL
TakeService(
    _In_ PUSETUP_DATA Setup,
    _In_ ULONG ControlSet,
    _In_ PCWSTR Service)
{
    WCHAR Path[MAX_PATH], Image[MAX_PATH], From[MAX_PATH], To[MAX_PATH];
    PCWSTR File = Image;
    HKEY Here, There;
    DWORD Start = SERVICE_DEMAND_START, Size = sizeof(Start);
    NTSTATUS Status;

    StringCchPrintfW(Path, _countof(Path), L"SYSTEM\\CurrentControlSet\\Services\\%s", Service);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &Here) != ERROR_SUCCESS)
        return FALSE;
    GetText(Here, L"ImagePath", Image, _countof(Image));

    /* Only what has to be there from the first moment on. The rest waits for Setup's second half, which does more
     * than start the driver: a network card, say, also gets its connection. */
    RegQueryValueExW(Here, L"Start", NULL, NULL, (PBYTE)&Start, &Size);
    if (Start != SERVICE_BOOT_START)
    {
        RegCloseKey(Here);
        return FALSE;
    }

    /* The file first: a service without one would stop the start of PawOS */
    if (!_wcsnicmp(File, L"\\SystemRoot\\", 12))
        File += 12;
    else if (!_wcsnicmp(File, L"%SystemRoot%\\", 13))
        File += 13;
    if (_wcsnicmp(File, L"system32\\", 9) || wcsstr(File, L"..") ||
        FAILED(StringCchPrintfW(From, _countof(From), L"\\SystemRoot\\%s", File)) ||
        !NT_SUCCESS(CombinePaths(To, _countof(To), 2, Setup->DestinationPath.Buffer, File)))
    {
        DPRINT1("%S has its file in an unusual place: %S\n", Service, Image);
        RegCloseKey(Here);
        return FALSE;
    }
    Status = SetupCopyFile(From, To, FALSE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Couldn't copy %S to %S (0x%lx)\n", From, To, Status);
        RegCloseKey(Here);
        return FALSE;
    }

    StringCchPrintfW(Path, _countof(Path), NEW_SYSTEM L"\\ControlSet%03lu\\Services\\%s", ControlSet, Service);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, Path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &There, NULL) != ERROR_SUCCESS)
    {
        RegCloseKey(Here);
        return FALSE;
    }
    CopyKey(Here, There);
    RegCloseKey(There);
    RegCloseKey(Here);
    return TRUE;
}

/* Every device that runs with a driver added here. PawOS's own drivers have no name like oem3.inf. */
static VOID
TakeRunningDrivers(
    _In_ PUSETUP_DATA Setup,
    _In_ ULONG ControlSet)
{
    HDEVINFO Devices;
    SP_DEVINFO_DATA Device = { sizeof(Device) };
    WCHAR Inf[MAX_PATH], Id[MAX_PATH], Service[128], Class[64], Path[MAX_PATH];
    PWCHAR p;
    HKEY Key;
    DWORD Index;

    Devices = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (Devices == INVALID_HANDLE_VALUE)
        return;

    for (Index = 0; SetupDiEnumDeviceInfo(Devices, Index, &Device); ++Index)
    {
        Key = SetupDiOpenDevRegKey(Devices, &Device, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
        if (Key == INVALID_HANDLE_VALUE)
            continue;
        GetText(Key, L"InfPath", Inf, _countof(Inf));
        GetText(Key, L"MatchingDeviceId", Id, _countof(Id));
        RegCloseKey(Key);
        if (_wcsnicmp(Inf, L"oem", 3) || !*Id)
            continue;

        ZeroMemory(Service, sizeof(Service));
        ZeroMemory(Class, sizeof(Class));
        if (!SetupDiGetDeviceRegistryPropertyW(Devices, &Device, SPDRP_SERVICE, NULL, (PBYTE)Service,
                                               sizeof(Service) - sizeof(WCHAR), NULL) || !*Service ||
            !SetupDiGetDeviceRegistryPropertyW(Devices, &Device, SPDRP_CLASSGUID, NULL, (PBYTE)Class,
                                               sizeof(Class) - sizeof(WCHAR), NULL) || !*Class ||
            !TakeService(Setup, ControlSet, Service))
        {
            continue;
        }

        /* So the kernel finds the driver before anything can be installed */
        for (p = Id; *p; ++p)
        {
            if (*p == L'\\')
                *p = L'#';
        }
        StringCchPrintfW(Path, _countof(Path), NEW_SYSTEM L"\\ControlSet%03lu\\Control\\CriticalDeviceDatabase\\%s",
                         ControlSet, Id);
        if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, Path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL) == ERROR_SUCCESS)
        {
            RegSetValueExW(Key, L"Service", 0, REG_SZ, (PBYTE)Service, (wcslen(Service) + 1) * sizeof(WCHAR));
            RegSetValueExW(Key, L"ClassGUID", 0, REG_SZ, (PBYTE)Class, (wcslen(Class) + 1) * sizeof(WCHAR));
            RegCloseKey(Key);
        }
        DPRINT1("Taking the driver %S along for %S\n", Service, Id);
    }
    SetupDiDestroyDeviceInfoList(Devices);
}

static VOID
TakeDriversAlong(
    _In_ PUSETUP_DATA Setup)
{
    WCHAR Path[MAX_PATH];
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\" NEW_SYSTEM), FileName;
    OBJECT_ATTRIBUTES KeyObject, FileObject;
    BOOLEAN OldRestore, OldBackup;
    DWORD ControlSet = 1, Size = sizeof(ControlSet);
    NTSTATUS Status;
    HKEY Key;

    if (!NT_SUCCESS(CombinePaths(Path, _countof(Path), 2, Setup->DestinationPath.Buffer, L"system32\\config\\SYSTEM")))
        return;
    RtlInitUnicodeString(&FileName, Path);
    InitializeObjectAttributes(&KeyObject, &KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    InitializeObjectAttributes(&FileObject, &FileName, OBJ_CASE_INSENSITIVE, NULL, NULL);

    RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, TRUE, FALSE, &OldRestore);
    RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, TRUE, FALSE, &OldBackup);
    Status = NtLoadKey(&KeyObject, &FileObject);
    if (NT_SUCCESS(Status))
    {
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, NEW_SYSTEM L"\\Select", 0, KEY_READ, &Key) == ERROR_SUCCESS)
        {
            if (RegQueryValueExW(Key, L"Current", NULL, NULL, (PBYTE)&ControlSet, &Size) != ERROR_SUCCESS)
                ControlSet = 1;
            RegCloseKey(Key);
        }
        TakeRunningDrivers(Setup, ControlSet);
        Status = NtUnloadKey(&KeyObject);
        if (!NT_SUCCESS(Status))
            DPRINT1("Couldn't close the new registry (0x%lx)\n", Status);
    }
    else
    {
        DPRINT1("Couldn't open the new registry (0x%lx)\n", Status);
    }
    RtlAdjustPrivilege(SE_BACKUP_PRIVILEGE, OldBackup, FALSE, &OldBackup);
    RtlAdjustPrivilege(SE_RESTORE_PRIVILEGE, OldRestore, FALSE, &OldRestore);
}

/**
 * @brief
 * Takes along what somebody has put into the folders of the install stick.
 * Call it when the files and the registry of the new PawOS are complete.
 *
 * @return  FALSE if something couldn't be copied. PawOS itself is fine then.
 **/
BOOL
TakeStickExtras(
    _In_ PUSETUP_DATA Setup)
{
    WCHAR Root[MAX_PATH], Source[MAX_PATH], NtSource[MAX_PATH], NtTarget[MAX_PATH];
    BOOL Good = TRUE;

    /* The drive that Setup runs from */
    if (!GetModuleFileNameW(NULL, Root, _countof(Root)) || Root[1] != L':')
        return TRUE;
    Root[2] = UNICODE_NULL;

    StringCchPrintfW(Source, _countof(Source), L"%s\\Drivers", Root);
    if (GetFileAttributesW(Source) != INVALID_FILE_ATTRIBUTES)
    {
        TakeDriversAlong(Setup);
        StringCchPrintfW(NtSource, _countof(NtSource), L"\\??\\%s", Source);
        if (!NT_SUCCESS(CombinePaths(NtTarget, _countof(NtTarget), 2, Setup->DestinationPath.Buffer, L"ExtraDrivers")) ||
            !CopyFolder(Source, NtSource, NtTarget, FALSE))
            Good = FALSE;
    }

    StringCchPrintfW(Source, _countof(Source), L"%s\\Extra Files", Root);
    if (GetFileAttributesW(Source) != INVALID_FILE_ATTRIBUTES)
    {
        StringCchPrintfW(NtSource, _countof(NtSource), L"\\??\\%s", Source);
        StringCchCopyW(NtTarget, _countof(NtTarget), Setup->DestinationRootPath.Buffer);
        if (*NtTarget && NtTarget[wcslen(NtTarget) - 1] == L'\\')
            NtTarget[wcslen(NtTarget) - 1] = UNICODE_NULL;
        if (!CopyFolder(Source, NtSource, NtTarget, TRUE))
            Good = FALSE;
    }
    return Good;
}
