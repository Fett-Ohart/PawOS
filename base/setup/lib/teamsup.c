/*
 * PROJECT:     PawOS Setup Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Installing on a team of drives
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"

#include <driveteam/driveteam.h>

#include "setuplib.h"

#define NDEBUG
#include <debug.h>

/* The name of a team is \Device\Btrfs{id}. Gives the 16 bytes of the id, in the order they are on disk. */
BOOLEAN
NTAPI
GetTeamId(
    _In_ PCWSTR DeviceName,
    _Out_writes_opt_(16) PUCHAR Id)
{
    static const WCHAR Prefix[] = L"\\Device\\Btrfs{";
    PCWSTR p = DeviceName + _countof(Prefix) - 1;
    ULONG Digits = 0;
    UCHAR Value = 0;

    if (_wcsnicmp(DeviceName, Prefix, _countof(Prefix) - 1) != 0)
        return FALSE;

    for (; *p && *p != L'}'; p++)
    {
        WCHAR c = *p;

        if (c == L'-')
            continue;
        if (c >= L'0' && c <= L'9')
            c -= L'0';
        else if ((c | 0x20) >= L'a' && (c | 0x20) <= L'f')
            c = (c | 0x20) - L'a' + 10;
        else
            return FALSE;

        if (Digits >= 32)
            return FALSE;
        Value = (UCHAR)((Value << 4) | c);
        if ((Digits++ & 1) && Id)
            Id[Digits / 2 - 1] = Value;
    }

    return (*p == L'}' && Digits == 32);
}

BOOLEAN
NTAPI
IsTeamPartition(
    _In_ PPARTENTRY PartEntry)
{
    return PartEntry->Volume && GetTeamId(PartEntry->Volume->Info.DeviceName, NULL);
}

/* Every drive of a new team starts with a small partition for the boot loader */
NTSTATUS
NTAPI
FormatTeamBootPartitions(
    _In_reads_(Count) const ULONG* Disks,
    _In_ ULONG Count)
{
    WCHAR Path[64];
    NTSTATUS Status;
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        RtlStringCchPrintfW(Path, _countof(Path), L"\\Device\\Harddisk%lu\\Partition1", Disks[i]);
        Status = FormatFileSystem(Path, L"FAT32", FMIFS_HARDDISK, NULL, TRUE, 0, NULL);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Formatting %S failed, Status 0x%08lx\n", Path, Status);
            return Status;
        }
    }

    return STATUS_SUCCESS;
}

/*
 * PawOS on a team should start with whichever drive is left. So the boot loader,
 * already on the system partition, goes on the other drives of the team too.
 */
NTSTATUS
NTAPI
InstallTeamBootManagers(
    _In_ ARCHITECTURE_TYPE ArchType,
    _In_ PPARTLIST List,
    _In_ PPARTENTRY SystemPartition,
    _In_ PVOLENTRY InstallVolume,
    _In_ PCUNICODE_STRING SourceRootPath,
    _In_ PCUNICODE_STRING DestinationArcPath)
{
    NTSTATUS Status, Result = STATUS_SUCCESS;
    PLIST_ENTRY Entry;
    PVOLENTRY Volume;
    PPARTENTRY BootPart;
    UNICODE_STRING RootPath;
    WCHAR Path[MAX_PATH];

    if (!GetTeamId(InstallVolume->Info.DeviceName, NULL))
        return STATUS_SUCCESS;

    for (Entry = List->VolumesList.Flink; Entry != &List->VolumesList; Entry = Entry->Flink)
    {
        Volume = CONTAINING_RECORD(Entry, VOLENTRY, ListEntry);
        if (!Volume->PartEntry || Volume->PartEntry->DiskEntry == SystemPartition->DiskEntry ||
            _wcsicmp(Volume->Info.DeviceName, InstallVolume->Info.DeviceName) != 0)
        {
            continue;
        }

        BootPart = GetActiveDiskPartition(Volume->PartEntry->DiskEntry);
        if (!BootPart || !BootPart->Volume || IsTeamPartition(BootPart) ||
            _wcsnicmp(BootPart->Volume->Info.FileSystem, L"FAT", 3) != 0)
        {
            DPRINT1("No boot partition on disk %lu\n", Volume->PartEntry->DiskEntry->DiskNumber);
            continue;
        }

        RtlStringCchPrintfW(Path, _countof(Path), L"%s\\", BootPart->DeviceName);
        RtlInitUnicodeString(&RootPath, Path);
        Status = InstallBootManagerAndBootEntries(ArchType, &RootPath, SourceRootPath, DestinationArcPath, 1);
        if (Status != STATUS_SUCCESS)
        {
            DPRINT1("No boot loader on disk %lu, Status 0x%08lx\n",
                    Volume->PartEntry->DiskEntry->DiskNumber, Status);
            Result = Status;
        }
    }

    return Result;
}
