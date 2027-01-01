/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     KSE 'VersionLie' shim implementation
 * COPYRIGHT:   Copyright 2026 Mark Jansen (mark.jansen@reactos.org)
 *              Copyright 2026 Adam Słaboń (asaillen@protonmail.com)
 */

/*
 * Some drivers refuse to load when the kernel reports a version that they do
 * not know about. For example, DriverEntry of the XP / 2003 x64 NVIDIA driver
 * (nv4_mini.sys) fails when PsGetVersion returns a major version above 5.
 * These shims report a fixed version to the shimmed driver.
 *
 * And the other way round: a maker's driver for Windows 10 leaves when it
 * hears of 5.2. Such a driver calls functions that came after that version, so
 * it can't have been made for it; it hears of Windows 10 (KseNeedsNewWindows).
 */

#include <ntoskrnl.h>
#include <initguid.h>

#define NDEBUG
#include <debug.h>

DEFINE_GUID(KseWin2k3VersionLieGuid, 0xb120afe6, 0x7bdd, 0x4672, 0xa9, 0x90, 0x00, 0xb1, 0x3d, 0x50, 0x78, 0x05);

DEFINE_GUID(KseWin10VersionLieGuid, 0x6b0d2f5e, 0x31c7, 0x4c0e, 0x9d, 0x52, 0x70, 0x61, 0x77, 0x6f, 0x73, 0x0a);

typedef struct _KSE_VERSION_LIE
{
    ULONG MajorVersion;
    ULONG MinorVersion;
    ULONG BuildNumber;
    USHORT ServicePackMajor;
    UNICODE_STRING CSDVersion;
} KSE_VERSION_LIE, *PKSE_VERSION_LIE;

static KSE_VERSION_LIE KseWin2k3VersionLie = { 5, 2, 3790, 2, RTL_CONSTANT_STRING(L"Service Pack 2") };

/* Windows 10 22H2, the last one: what makers still build for */
static KSE_VERSION_LIE KseWin10VersionLie = { 10, 0, 19045, 0, RTL_CONSTANT_STRING(L"") };

static NTSTATUS
KseCommonRtlGetVersion(
    IN OUT PRTL_OSVERSIONINFOW lpVersionInformation,
    IN PKSE_VERSION_LIE VersionLie)
{
    PRTL_OSVERSIONINFOEXW InfoEx;
    NTSTATUS Status;

    /* Let the kernel fill in the fields that are not faked */
    Status = RtlGetVersion(lpVersionInformation);
    if (!NT_SUCCESS(Status))
        return Status;

    lpVersionInformation->dwMajorVersion = VersionLie->MajorVersion;
    lpVersionInformation->dwMinorVersion = VersionLie->MinorVersion;
    lpVersionInformation->dwBuildNumber = VersionLie->BuildNumber;
    lpVersionInformation->dwPlatformId = VER_PLATFORM_WIN32_NT;

    RtlZeroMemory(lpVersionInformation->szCSDVersion, sizeof(lpVersionInformation->szCSDVersion));
    RtlCopyMemory(lpVersionInformation->szCSDVersion,
                  VersionLie->CSDVersion.Buffer,
                  min(VersionLie->CSDVersion.Length, sizeof(lpVersionInformation->szCSDVersion) - sizeof(WCHAR)));

    if (lpVersionInformation->dwOSVersionInfoSize == sizeof(RTL_OSVERSIONINFOEXW))
    {
        InfoEx = (PRTL_OSVERSIONINFOEXW)lpVersionInformation;
        InfoEx->wServicePackMajor = VersionLie->ServicePackMajor;
        InfoEx->wServicePackMinor = 0;
    }

    return STATUS_SUCCESS;
}

static BOOLEAN
KseCommonPsGetVersion(
    OUT PULONG MajorVersion OPTIONAL,
    OUT PULONG MinorVersion OPTIONAL,
    OUT PULONG BuildNumber OPTIONAL,
    OUT PUNICODE_STRING CSDVersion OPTIONAL,
    IN PKSE_VERSION_LIE VersionLie)
{
    if (MajorVersion) *MajorVersion = VersionLie->MajorVersion;
    if (MinorVersion) *MinorVersion = VersionLie->MinorVersion;
    if (BuildNumber ) *BuildNumber  = VersionLie->BuildNumber;
    if (CSDVersion  ) *CSDVersion   = VersionLie->CSDVersion;

    /* Still report whether this is a checked build */
    return PsGetVersion(NULL, NULL, NULL, NULL);
}

static NTSTATUS
NTAPI
KseWin2k3RtlGetVersion(IN OUT PRTL_OSVERSIONINFOW lpVersionInformation)
{
    return KseCommonRtlGetVersion(lpVersionInformation, &KseWin2k3VersionLie);
}

static BOOLEAN
NTAPI
KseWin2k3PsGetVersion(OUT PULONG MajorVersion OPTIONAL,
                      OUT PULONG MinorVersion OPTIONAL,
                      OUT PULONG BuildNumber  OPTIONAL,
                      OUT PUNICODE_STRING CSDVersion OPTIONAL)
{
    return KseCommonPsGetVersion(MajorVersion, MinorVersion, BuildNumber, CSDVersion, &KseWin2k3VersionLie);
}

static NTSTATUS
NTAPI
KseWin10RtlGetVersion(IN OUT PRTL_OSVERSIONINFOW lpVersionInformation)
{
    return KseCommonRtlGetVersion(lpVersionInformation, &KseWin10VersionLie);
}

static BOOLEAN
NTAPI
KseWin10PsGetVersion(OUT PULONG MajorVersion OPTIONAL,
                     OUT PULONG MinorVersion OPTIONAL,
                     OUT PULONG BuildNumber  OPTIONAL,
                     OUT PUNICODE_STRING CSDVersion OPTIONAL)
{
    return KseCommonPsGetVersion(MajorVersion, MinorVersion, BuildNumber, CSDVersion, &KseWin10VersionLie);
}

static BOOLEAN
NTAPI
KseWin10RtlIsNtDdiVersionAvailable(IN ULONG Version)
{
    return (Version & 0xFFFF0000) <= 0x0A000000;
}

/* WDM 6.0 came with Vista and is the last */
static BOOLEAN
NTAPI
KseWin10IoIsWdmVersionAvailable(IN UCHAR MajorVersion,
                                IN UCHAR MinorVersion)
{
    return MajorVersion < 6 || (MajorVersion == 6 && MinorVersion == 0);
}

/* Functions that Windows XP x64 and 2003 don't have, as the public
 * documentation says. Sorted by nothing but what drivers like to use. */
static const PCSTR KseNewFunctions[] =
{
    "EtwRegister", "EtwWrite", "EtwWriteTransfer", "EtwSetInformation",
    "IoInitializeWorkItem", "IoSizeofWorkItem", "IoSetDevicePropertyData",
    "IoGetDevicePropertyData", "IoQueryFullDriverPath", "IoOpenDriverRegistryKey",
    "ExAllocateTimer", "ExSetTimer", "ExAllocatePool2", "ExAllocatePool3",
    "KeQueryActiveProcessorCountEx", "KeQueryMaximumProcessorCountEx",
    "KeGetProcessorNumberFromIndex", "KeGetCurrentProcessorNumberEx",
    "KeQuerySystemTimePrecise", "KeQueryInterruptTimePrecise",
    "KeQueryUnbiasedInterruptTime", "KeQueryLogicalProcessorRelationship",
    "MmMapIoSpaceEx", "MmGetPhysicalMemoryRangesEx", "PsSetCreateProcessNotifyRoutineEx",
    "PoRegisterPowerSettingCallback", "PoFxRegisterDevice", "RtlIsNtDdiVersionAvailable",
};

BOOLEAN
NTAPI
KseNeedsNewWindows(
    _In_ PLDR_DATA_TABLE_ENTRY LdrEntry)
{
    PUCHAR Base = LdrEntry->DllBase;
    PIMAGE_IMPORT_DESCRIPTOR Import;
    PIMAGE_THUNK_DATA Name;
    ULONG Size, i;

    Import = RtlImageDirectoryEntryToData(Base, TRUE, IMAGE_DIRECTORY_ENTRY_IMPORT, &Size);
    if (!Import)
        return FALSE;

    for (; Import->Name != 0; Import++)
    {
        if (Import->OriginalFirstThunk == 0 || _stricmp((PCSTR)(Base + Import->Name), "ntoskrnl.exe") != 0)
            continue;

        for (Name = (PIMAGE_THUNK_DATA)(Base + Import->OriginalFirstThunk); Name->u1.AddressOfData != 0; Name++)
        {
            PIMAGE_IMPORT_BY_NAME ByName;

            /* The loader has turned the offset into an address. That one has
             * its top bit set like an ordinal, so look at it first. */
            if (Name->u1.AddressOfData >= (ULONG_PTR)Base &&
                Name->u1.AddressOfData < (ULONG_PTR)Base + LdrEntry->SizeOfImage)
                ByName = (PIMAGE_IMPORT_BY_NAME)(ULONG_PTR)Name->u1.AddressOfData;
            else if (!IMAGE_SNAP_BY_ORDINAL(Name->u1.Ordinal) && Name->u1.AddressOfData < LdrEntry->SizeOfImage)
                ByName = (PIMAGE_IMPORT_BY_NAME)(Base + Name->u1.AddressOfData);
            else
                continue;
            for (i = 0; i < RTL_NUMBER_OF(KseNewFunctions); i++)
            {
                if (strcmp((PCSTR)ByName->Name, KseNewFunctions[i]) == 0)
                    return TRUE;
            }
        }
    }
    return FALSE;
}

static KSE_HOOK KseWin10VersionLieHooksNT[] = {
    { KseHookFunction, { "RtlGetVersion" }, (PVOID)(ULONG_PTR)KseWin10RtlGetVersion },
    { KseHookFunction, { "PsGetVersion" }, (PVOID)(ULONG_PTR)KseWin10PsGetVersion },
    { KseHookFunction, { "RtlIsNtDdiVersionAvailable" }, (PVOID)(ULONG_PTR)KseWin10RtlIsNtDdiVersionAvailable },
    { KseHookFunction, { "IoIsWdmVersionAvailable" }, (PVOID)(ULONG_PTR)KseWin10IoIsWdmVersionAvailable },
    { KseHookInvalid }
};

static KSE_HOOK_COLLECTION KseWin10VersionLieShimCollections[] = {
    { KseCollectionNtExport, NULL, KseWin10VersionLieHooksNT },
    { KseCollectionInvalid },
};

static KSE_HOOK KseWin2k3VersionLieHooksNT[] = {
    { KseHookFunction, { "RtlGetVersion" }, (PVOID)(ULONG_PTR)KseWin2k3RtlGetVersion },
    { KseHookFunction, { "PsGetVersion" }, (PVOID)(ULONG_PTR)KseWin2k3PsGetVersion },
    { KseHookInvalid }
};

static KSE_HOOK_COLLECTION KseWin2k3VersionLieShimCollections[] = {
    { KseCollectionNtExport, NULL, KseWin2k3VersionLieHooksNT },
    { KseCollectionInvalid },
};

static KSE_SHIM KseVersionLieShims[] = {
    { sizeof(KSE_SHIM), &KseWin2k3VersionLieGuid, L"KmWin2k3VersionLie", NULL, NULL, NULL, KseWin2k3VersionLieShimCollections },
    { sizeof(KSE_SHIM), &KseWin10VersionLieGuid, L"KmWin10VersionLie", NULL, NULL, NULL, KseWin10VersionLieShimCollections },
};

CODE_SEG("INIT")
NTSTATUS
NTAPI
KseVersionLieInitialize(VOID)
{
    NTSTATUS Status, Result = STATUS_SUCCESS;
    ULONG n;

    for (n = 0; n < RTL_NUMBER_OF(KseVersionLieShims); n++)
    {
        Status = KseRegisterShim(&KseVersionLieShims[n], NULL, 0);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("KSE: Unable to register %S shim (0x%lx)\n", KseVersionLieShims[n].ShimName, Status);
            Result = Status;
        }
    }

    return Result;
}
