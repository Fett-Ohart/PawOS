/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         File Management IFS Utility functions
 * FILE:            reactos/dll/win32/fmifs/format.c
 * PURPOSE:         Volume format
 *
 * PROGRAMMERS:     Emanuele Aliberti
 *                  Hervé Poussineau (hpoussin@reactos.org)
 */

#include "precomp.h"
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ntstrsafe.h>

#define NDEBUG
#include <debug.h>

/* FMIFS.6 */
VOID NTAPI
Format(
    IN PWCHAR DriveRoot,
    IN FMIFS_MEDIA_FLAG MediaFlag,
    IN PWCHAR Format,
    IN PWCHAR Label,
    IN BOOLEAN QuickFormat,
    IN PFMIFSCALLBACK Callback)
{
    FormatEx(DriveRoot,
             MediaFlag,
             Format,
             Label,
             QuickFormat,
             0,
             Callback);
}

/* A team of drives (Btrfs on several of them) is one volume. Formatting just one of its pieces while the team is in use
 * would take a drive out from under it, or everything if nothing is kept twice. */
static BOOLEAN
IsPieceOfRunningTeam(
    _In_ PUNICODE_STRING Volume)
{
    static const UCHAR Magic[8] = { '_', 'B', 'H', 'R', 'f', 'S', '_', 'M' };
    ULONGLONG Buffer[4096 / sizeof(ULONGLONG)];
    const UCHAR* Id = (PUCHAR)Buffer + 32;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER Position;
    UNICODE_STRING TeamName;
    WCHAR Name[64];
    NTSTATUS Status;
    HANDLE Handle;

    InitializeObjectAttributes(&ObjectAttributes, Volume, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Handle, FILE_READ_DATA | SYNCHRONIZE, &ObjectAttributes, &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
        return FALSE;

    /* The superblock: id at 32, magic at 64, number of drives at 136 */
    Position.QuadPart = 0x10000;
    Status = NtReadFile(Handle, NULL, NULL, NULL, &Iosb, Buffer, sizeof(Buffer), &Position, NULL);
    NtClose(Handle);
    if (!NT_SUCCESS(Status) || Iosb.Information != sizeof(Buffer) ||
        memcmp((PUCHAR)Buffer + 64, Magic, sizeof(Magic)) != 0 ||
        Buffer[136 / sizeof(ULONGLONG)] < 2)
    {
        return FALSE;
    }

    /* In use means that the team can be opened */
    RtlStringCchPrintfW(Name, ARRAYSIZE(Name),
                        L"\\Device\\Btrfs{%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x}\\",
                        Id[0], Id[1], Id[2], Id[3], Id[4], Id[5], Id[6], Id[7],
                        Id[8], Id[9], Id[10], Id[11], Id[12], Id[13], Id[14], Id[15]);
    RtlInitUnicodeString(&TeamName, Name);
    InitializeObjectAttributes(&ObjectAttributes, &TeamName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Handle, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &ObjectAttributes, &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
        return FALSE;

    NtClose(Handle);
    return TRUE;
}

/* FMIFS.7 */
VOID
NTAPI
FormatEx(
    IN PWCHAR DriveRoot,
    IN FMIFS_MEDIA_FLAG MediaFlag,
    IN PWCHAR Format,
    IN PWCHAR Label,
    IN BOOLEAN QuickFormat,
    IN ULONG ClusterSize,
    IN PFMIFSCALLBACK Callback)
{
    PIFS_PROVIDER Provider;
    UNICODE_STRING usDriveRoot;
    UNICODE_STRING usLabel;
    BOOLEAN Success = FALSE;
    BOOLEAN BackwardCompatible = FALSE; // Default to latest FS versions.
    MEDIA_TYPE MediaType;
    WCHAR DriveName[MAX_PATH];
    WCHAR VolumeName[MAX_PATH];

//
// TODO: Convert filesystem Format into ULIB format string.
//

    Provider = LoadProvider(Format);
    if (!Provider)
    {
        /* Unknown file system */
        goto Quit;
    }

    if (!NT_SUCCESS(RtlStringCchCopyW(DriveName, ARRAYSIZE(DriveName), DriveRoot)))
        goto Quit;

    if (DriveName[wcslen(DriveName) - 1] != L'\\')
    {
        /* Append the trailing backslash for GetVolumeNameForVolumeMountPointW */
        if (!NT_SUCCESS(RtlStringCchCatW(DriveName, ARRAYSIZE(DriveName), L"\\")))
            goto Quit;
    }

    if (!GetVolumeNameForVolumeMountPointW(DriveName, VolumeName, ARRAYSIZE(VolumeName)))
    {
        /* Couldn't get a volume GUID path, try formatting using a parameter provided path */
        DPRINT1("Couldn't get a volume GUID path for drive %S\n", DriveName);
        wcscpy(VolumeName, DriveName);
    }

    if (!RtlDosPathNameToNtPathName_U(VolumeName, &usDriveRoot, NULL, NULL))
        goto Quit;

    /* Trim the trailing backslash since we will work with a device object */
    usDriveRoot.Length -= sizeof(WCHAR);

    if (IsPieceOfRunningTeam(&usDriveRoot))
    {
        DPRINT1("%wZ belongs to a team of drives that is in use, not formatting it\n", &usDriveRoot);
        RtlFreeUnicodeString(&usDriveRoot);
        goto Quit;
    }

    RtlInitUnicodeString(&usLabel, Label);

    /* Set the BackwardCompatible flag in case we format with older FAT12/16 */
    if (_wcsicmp(Format, L"FAT") == 0)
        BackwardCompatible = TRUE;
    // else if (wcsicmp(Format, L"FAT32") == 0)
        // BackwardCompatible = FALSE;

    /* Convert the FMIFS MediaFlag to a NT MediaType */
    // FIXME: Actually covert all the possible flags.
    switch (MediaFlag)
    {
    case FMIFS_FLOPPY:
        MediaType = F5_320_1024; // FIXME: This is hardfixed!
        break;
    case FMIFS_REMOVABLE:
        MediaType = RemovableMedia;
        break;
    case FMIFS_HARDDISK:
        MediaType = FixedMedia;
        break;
    default:
        DPRINT1("Unknown FMIFS MediaFlag %d, converting 1-to-1 to NT MediaType\n",
                MediaFlag);
        MediaType = (MEDIA_TYPE)MediaFlag;
        break;
    }

    DPRINT("Format() - %S\n", Format);
    Success = Provider->Format(&usDriveRoot,
                               Callback,
                               QuickFormat,
                               BackwardCompatible,
                               MediaType,
                               &usLabel,
                               ClusterSize);
    if (!Success)
        DPRINT1("Format() failed\n");

    RtlFreeUnicodeString(&usDriveRoot);

Quit:
    if (Provider)
        UnloadProvider(Provider);

    /* Report result */
    Callback(DONE, 0, &Success);
}

/* EOF */
