/*
 * PROJECT:     PawOS drive teams
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Makes several whole drives work as one, for Setup and Disk Management
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Only native calls are used, because the text-mode Setup has nothing else.
 */

#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <wchar.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winioctl.h>
#include <winreg.h>
#include <ntddstor.h>
#define NTOS_MODE_USER
#include <ndk/cmfuncs.h>
#include <ndk/exfuncs.h>
#include <ndk/iofuncs.h>
#include <ndk/kefuncs.h>
#include <ndk/mmfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ndk/sefuncs.h>
#include <ndk/setypes.h>
#include <ndk/umtypes.h>
#include <ntstrsafe.h>

#include <btrfsioctl.h>
#include <driveteam/driveteam.h>

#define NDEBUG
#include <debug.h>

#define ONE_MB          (1024 * 1024ULL)
#define MBR_MAX_SECTORS 0xFFFFFFFFULL
#define MAX_PARTITIONS  128

static const GUID EfiSystemPartition = { 0xC12A7328, 0xF81F, 0x11D2, { 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B } };
static const GUID BasicDataPartition = { 0xEBD0A0A2, 0xB9E5, 0x4433, { 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7 } };

static PVOID
Allocate(_In_ SIZE_T Size)
{
    return RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

static VOID
Free(_In_opt_ PVOID Memory)
{
    if (Memory)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Memory);
}

static NTSTATUS
OpenDevice(
    _In_ PCWSTR Name,
    _In_ ACCESS_MASK Access,
    _Out_ PHANDLE Handle)
{
    UNICODE_STRING String;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;

    RtlInitUnicodeString(&String, Name);
    InitializeObjectAttributes(&Attributes, &String, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtOpenFile(Handle,
                      Access | SYNCHRONIZE,
                      &Attributes,
                      &Iosb,
                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                      FILE_SYNCHRONOUS_IO_NONALERT);
}

static NTSTATUS
OpenPartition(
    _In_ ULONG Disk,
    _In_ ULONG Partition,
    _In_ ACCESS_MASK Access,
    _Out_ PHANDLE Handle)
{
    WCHAR Name[64];

    RtlStringCchPrintfW(Name, RTL_NUMBER_OF(Name), L"\\Device\\Harddisk%lu\\Partition%lu", Disk, Partition);
    return OpenDevice(Name, Access, Handle);
}

static NTSTATUS
DeviceControl(
    _In_ HANDLE Handle,
    _In_ ULONG Code,
    _In_opt_ PVOID In,
    _In_ ULONG InLength,
    _Out_opt_ PVOID Out,
    _In_ ULONG OutLength)
{
    IO_STATUS_BLOCK Iosb;

    return NtDeviceIoControlFile(Handle, NULL, NULL, NULL, &Iosb, Code, In, InLength, Out, OutLength);
}

static NTSTATUS
FsControl(
    _In_ HANDLE Handle,
    _In_ ULONG Code,
    _In_opt_ PVOID In,
    _In_ ULONG InSize,
    _Out_opt_ PVOID Out,
    _In_ ULONG OutSize)
{
    IO_STATUS_BLOCK Iosb;

    return NtFsControlFile(Handle, NULL, NULL, NULL, &Iosb, Code, In, InSize, Out, OutSize);
}

static VOID
Pause(_In_ ULONG Milliseconds)
{
    LARGE_INTEGER Time;

    Time.QuadPart = -10000LL * Milliseconds;
    NtDelayExecution(FALSE, &Time);
}

/* Everything that Btrfs has open, or NULL */
static btrfs_filesystem*
GetFileSystems(VOID)
{
    btrfs_filesystem* List = NULL;
    ULONG Length = 0;
    NTSTATUS Status = STATUS_UNSUCCESSFUL;
    HANDLE Handle;

    if (!NT_SUCCESS(OpenDevice(L"\\Btrfs", FILE_READ_ATTRIBUTES, &Handle)))
        return NULL;

    do
    {
        Free(List);
        Length += 4096;
        List = Allocate(Length);
        if (!List)
            break;
        Status = DeviceControl(Handle, IOCTL_BTRFS_QUERY_FILESYSTEMS, NULL, 0, List, Length);
    } while (Status == STATUS_BUFFER_OVERFLOW && Length < 1024 * 1024);

    NtClose(Handle);

    if (List && (!NT_SUCCESS(Status) || List->num_devices == 0))
    {
        Free(List);
        List = NULL;
    }
    return List;
}

/* Calls back for each drive of each file system: Found(name of the device, id, context) */
static BOOLEAN
FindTeam(
    _In_ BOOLEAN (*Found)(PCUNICODE_STRING Device, const UCHAR* Id, PVOID Context),
    _In_ PVOID Context)
{
    btrfs_filesystem *List = GetFileSystems(), *Entry;
    btrfs_filesystem_device* Device;
    UNICODE_STRING Name;
    BOOLEAN Result = FALSE;
    ULONG i;

    if (List)
    {
        for (Entry = List; !Result; Entry = (btrfs_filesystem*)((PUCHAR)Entry + Entry->next_entry))
        {
            Device = &Entry->device;
            for (i = 0; i < Entry->num_devices && !Result; i++)
            {
                if (!Device->missing)
                {
                    Name.Buffer = Device->name;
                    Name.Length = Name.MaximumLength = Device->name_length;
                    Result = Found(&Name, Entry->uuid, Context);
                }
                Device = (btrfs_filesystem_device*)((PUCHAR)Device + FIELD_OFFSET(btrfs_filesystem_device, name) + Device->name_length);
            }

            if (Entry->next_entry == 0)
                break;
        }
    }

    Free(List);
    return Result;
}

static BOOLEAN
IsOnDisk(
    _In_ PCUNICODE_STRING Device,
    _In_ ULONG Disk)
{
    WCHAR Prefix[40];
    UNICODE_STRING String;

    RtlStringCchPrintfW(Prefix, RTL_NUMBER_OF(Prefix), L"\\Device\\Harddisk%lu\\", Disk);
    RtlInitUnicodeString(&String, Prefix);
    return RtlPrefixUnicodeString(&String, Device, TRUE);
}

typedef struct
{
    ULONG Disk;
    UCHAR Id[16];
} TEAM_SEARCH;

static BOOLEAN
TeamIsOnDisk(PCUNICODE_STRING Device, const UCHAR* Id, PVOID Context)
{
    TEAM_SEARCH* Search = Context;

    if (!IsOnDisk(Device, Search->Disk))
        return FALSE;
    RtlCopyMemory(Search->Id, Id, sizeof(Search->Id));
    return TRUE;
}

static VOID
FormatTeamName(
    _In_ const UCHAR* Id,
    _Out_writes_(DRIVETEAM_NAME_LENGTH) PWSTR Name)
{
    ULONG i;
    PWSTR End;

    wcscpy(Name, L"\\Device\\Btrfs{");
    End = Name + wcslen(Name);
    for (i = 0; i < 16; i++)
    {
        *End++ = L"0123456789abcdef"[Id[i] >> 4];
        *End++ = L"0123456789abcdef"[Id[i] & 0xF];
        if (i == 3 || i == 5 || i == 7 || i == 9)
            *End++ = L'-';
    }
    *End++ = L'}';
    *End = UNICODE_NULL;
}

/* On which disk is the partition with this device name? */
static BOOLEAN
GetDiskNumber(
    _In_ PCWSTR Partition,
    _In_ ULONG Length,
    _Out_ PULONG Disk)
{
    STORAGE_DEVICE_NUMBER Number;
    WCHAR Name[128];
    NTSTATUS Status;
    HANDLE Handle;

    if (Length >= sizeof(Name))
        return FALSE;
    RtlCopyMemory(Name, Partition, Length);
    Name[Length / sizeof(WCHAR)] = UNICODE_NULL;

    Status = OpenDevice(Name, FILE_READ_ATTRIBUTES, &Handle);
    if (!NT_SUCCESS(Status))
        return FALSE;
    Status = DeviceControl(Handle, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &Number, sizeof(Number));
    NtClose(Handle);

    *Disk = Number.DeviceNumber;
    return NT_SUCCESS(Status);
}

BOOLEAN
NTAPI
DriveTeamEnum(
    _In_ ULONG Index,
    _Out_ PDRIVETEAM_INFO Team)
{
    btrfs_filesystem *List = GetFileSystems(), *Entry;
    btrfs_filesystem_device* Device;
    BOOLEAN Result = FALSE;
    ULONG i, Disk, Here;

    for (Entry = List; Entry; Entry = (btrfs_filesystem*)((PUCHAR)Entry + Entry->next_entry))
    {
        if (Entry->num_devices > 1 && Index-- == 0)
        {
            RtlZeroMemory(Team, sizeof(*Team));
            FormatTeamName(Entry->uuid, Team->Name);
            Team->Members = Entry->num_devices;

            Device = &Entry->device;
            Here = 0;
            for (i = 0; i < Entry->num_devices; i++)
            {
                if (Device->missing)
                {
                    Team->Missing++;
                }
                else if (Here < RTL_NUMBER_OF(Team->Disks) &&
                         GetDiskNumber(Device->name, Device->name_length, &Disk))
                {
                    Team->Disks[Here++] = Disk;
                }
                Device = (btrfs_filesystem_device*)((PUCHAR)Device + FIELD_OFFSET(btrfs_filesystem_device, name) + Device->name_length);
            }
            Result = TRUE;
            break;
        }

        if (Entry->next_entry == 0)
            break;
    }

    Free(List);
    return Result;
}

BOOLEAN
NTAPI
DriveTeamOfPartition(
    _In_ HANDLE Partition,
    _Out_writes_(DRIVETEAM_NAME_LENGTH) PWSTR Name)
{
    static const UCHAR Magic[8] = { '_', 'B', 'H', 'R', 'f', 'S', '_', 'M' };
    ULONGLONG Buffer[4096 / sizeof(ULONGLONG)];
    PUCHAR Block = (PUCHAR)Buffer;
    LARGE_INTEGER Position;
    IO_STATUS_BLOCK Iosb;

    /* Id at 32, magic at 64, number of drives at 136 */
    Position.QuadPart = 0x10000;
    if (!NT_SUCCESS(NtReadFile(Partition, NULL, NULL, NULL, &Iosb, Buffer, sizeof(Buffer), &Position, NULL)) ||
        Iosb.Information != sizeof(Buffer) ||
        RtlCompareMemory(Block + 64, Magic, sizeof(Magic)) != sizeof(Magic) ||
        Buffer[136 / sizeof(ULONGLONG)] < 2)
    {
        return FALSE;
    }

    FormatTeamName(Block + 32, Name);
    return TRUE;
}

/* A volume, or a file on it, by its device name is on this disk or on a team that the disk belongs to */
static BOOLEAN
NameIsOnDisk(
    _In_ PCUNICODE_STRING Name,
    _In_ ULONG Disk)
{
    TEAM_SEARCH Search;
    WCHAR Team[DRIVETEAM_NAME_LENGTH];
    UNICODE_STRING TeamName;

    if (IsOnDisk((PUNICODE_STRING)Name, Disk))
        return TRUE;

    Search.Disk = Disk;
    if (!FindTeam(TeamIsOnDisk, &Search))
        return FALSE;
    FormatTeamName(Search.Id, Team);
    RtlInitUnicodeString(&TeamName, Team);
    return RtlPrefixUnicodeString(&TeamName, Name, TRUE);
}

/* The volume the running system was started from is on this disk */
static BOOLEAN
HoldsRunningSystem(_In_ ULONG Disk)
{
    UNICODE_STRING String = RTL_CONSTANT_STRING(L"\\SystemRoot");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle;
    NTSTATUS Status;
    struct { OBJECT_NAME_INFORMATION Info; WCHAR Buffer[MAX_PATH]; } Name;

    InitializeObjectAttributes(&Attributes, &String, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Handle, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &Attributes, &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_DIRECTORY_FILE);
    if (!NT_SUCCESS(Status))
        return FALSE;

    Status = NtQueryObject(Handle, ObjectNameInformation, &Name, sizeof(Name), NULL);
    NtClose(Handle);
    if (!NT_SUCCESS(Status))
        return FALSE;

    return NameIsOnDisk(&Name.Info.Name, Disk);
}

/* One of the running system's page files is on this disk */
static BOOLEAN
HoldsPageFile(_In_ ULONG Disk)
{
    union { SYSTEM_PAGEFILE_INFORMATION Info; UCHAR Bytes[4096]; } Buffer;
    PSYSTEM_PAGEFILE_INFORMATION Info = &Buffer.Info;
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING Link, Target;
    WCHAR TargetBuffer[MAX_PATH];
    ULONG Length = 0;
    NTSTATUS Status;
    HANDLE Handle;

    Status = NtQuerySystemInformation(SystemPageFileInformation, &Buffer, sizeof(Buffer), &Length);
    if (!NT_SUCCESS(Status) || Length < sizeof(*Info))
        return FALSE;

    for (;;)
    {
        /* Either \Device\...\pagefile.sys or \??\C:\pagefile.sys */
        if (NameIsOnDisk(&Info->PageFileName, Disk))
            return TRUE;

        Link = Info->PageFileName;
        if (Link.Length >= 6 * sizeof(WCHAR) && Link.Buffer[5] == L':')
        {
            Link.Length = 6 * sizeof(WCHAR);
            InitializeObjectAttributes(&Attributes, &Link, OBJ_CASE_INSENSITIVE, NULL, NULL);
            if (NT_SUCCESS(NtOpenSymbolicLinkObject(&Handle, SYMBOLIC_LINK_QUERY, &Attributes)))
            {
                RtlInitEmptyUnicodeString(&Target, TargetBuffer, sizeof(TargetBuffer));
                Status = NtQuerySymbolicLinkObject(Handle, &Target, NULL);
                NtClose(Handle);
                if (NT_SUCCESS(Status) && NameIsOnDisk(&Target, Disk))
                    return TRUE;
            }
        }

        if (Info->NextEntryOffset == 0)
            return FALSE;
        Info = (PSYSTEM_PAGEFILE_INFORMATION)((PUCHAR)Info + Info->NextEntryOffset);
    }
}

NTSTATUS
NTAPI
DriveTeamQueryDisk(
    _In_ ULONG Number,
    _Out_ PDRIVETEAM_DISK Disk)
{
    union
    {
        STORAGE_DEVICE_DESCRIPTOR Descriptor;
        UCHAR Buffer[1024];
    } Storage;
    STORAGE_PROPERTY_QUERY Query = { StorageDeviceProperty, PropertyStandardQuery };
    GET_LENGTH_INFORMATION Length;
    DISK_GEOMETRY Geometry;
    NTSTATUS Status;
    HANDLE Handle;
    ULONG i, j;

    RtlZeroMemory(Disk, sizeof(*Disk));
    Disk->Number = Number;

    Status = OpenPartition(Number, 0, FILE_GENERIC_READ, &Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = DeviceControl(Handle, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &Geometry, sizeof(Geometry));
    if (NT_SUCCESS(Status))
        Status = DeviceControl(Handle, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Length, sizeof(Length));
    if (!NT_SUCCESS(Status))
    {
        NtClose(Handle);
        return Status;
    }

    Disk->Size = Length.Length.QuadPart;
    Disk->SectorSize = Geometry.BytesPerSector;
    Disk->Removable = (Geometry.MediaType != FixedMedia);

    RtlZeroMemory(&Storage, sizeof(Storage));
    if (NT_SUCCESS(DeviceControl(Handle, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), &Storage, sizeof(Storage) - 1)))
    {
        Disk->External = (Storage.Descriptor.BusType == BusTypeUsb || Storage.Descriptor.BusType == BusType1394);

        /* Many SATA drives keep the maker's name apart. "ATA" and "NVMe" only say how the drive is connected. */
        j = 0;
        i = Storage.Descriptor.VendorIdOffset;
        if (i != 0 && i < sizeof(Storage) - 8 &&
            _strnicmp((PCHAR)&Storage.Buffer[i], "ATA ", 4) != 0 && _strnicmp((PCHAR)&Storage.Buffer[i], "NVMe", 4) != 0)
        {
            for (; j < 8 && Storage.Buffer[i] >= ' '; i++, j++)
                Disk->Model[j] = Storage.Buffer[i];
            while (j > 0 && Disk->Model[j - 1] == L' ')
                j--;
            if (j > 0)
                Disk->Model[j++] = L' ';
        }

        i = Storage.Descriptor.ProductIdOffset;
        if (i != 0 && i < sizeof(Storage))
        {
            while (Storage.Buffer[i] == ' ')
                i++;
            for (; j < RTL_NUMBER_OF(Disk->Model) - 1 && i < sizeof(Storage) && Storage.Buffer[i] >= ' '; i++, j++)
                Disk->Model[j] = Storage.Buffer[i];
            while (j > 0 && Disk->Model[j - 1] == L' ')
                j--;
            Disk->Model[j] = UNICODE_NULL;
        }
    }

    NtClose(Handle);

    Disk->HasSystem = HoldsRunningSystem(Number) || HoldsPageFile(Number);
    return STATUS_SUCCESS;
}

ULONGLONG
NTAPI
DriveTeamCapacity(
    _In_reads_(Count) const ULONGLONG* Sizes,
    _In_ ULONG Count,
    _In_ BTRFS_TEAM_KIND Kind)
{
    ULONGLONG Left[BTRFS_TEAM_MAX], Total = 0, Largest = 0, Result = 0, Smallest, Done = 0;
    ULONG i, Taking;

    if (Count < 2 || Count > BTRFS_TEAM_MAX)
        return 0;

    for (i = 0; i < Count; i++)
    {
        Left[i] = Sizes[i];
        Total += Sizes[i];
        Largest = max(Largest, Sizes[i]);
    }

    switch (Kind)
    {
        case BtrfsTeamBig:
            return Total;

        case BtrfsTeamSafe:
            /* Both copies have to be on different drives */
            return min(Total / 2, Total - Largest);

        case BtrfsTeamFast:
            /* Pieces go over all drives that still have room, two at least */
            for (;;)
            {
                Smallest = ~0ULL;
                Taking = 0;
                for (i = 0; i < Count; i++)
                {
                    if (Left[i] > Done)
                    {
                        Taking++;
                        Smallest = min(Smallest, Left[i]);
                    }
                }
                if (Taking < 2)
                    return Result;
                Result += (Smallest - Done) * Taking;
                Done = Smallest;
            }
    }

    return 0;
}

/* Writes zeros to a part of a disk */
static NTSTATUS
Wipe(
    _In_ HANDLE Handle,
    _In_ ULONGLONG Offset,
    _In_ ULONG Length)
{
    LARGE_INTEGER Position;
    IO_STATUS_BLOCK IoStatus;
    PVOID Zeros = NULL;
    SIZE_T Size = Length;
    NTSTATUS Status;

    Status = NtAllocateVirtualMemory(NtCurrentProcess(), &Zeros, 0, &Size, MEM_COMMIT, PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
        return Status;

    Position.QuadPart = Offset;
    Status = NtWriteFile(Handle, NULL, NULL, NULL, &IoStatus, Zeros, Length, &Position, NULL);

    Size = 0;
    NtFreeVirtualMemory(NtCurrentProcess(), &Zeros, &Size, MEM_RELEASE);
    return Status;
}

/* Wipes the marks that make Btrfs know a partition. Without this an older team comes
 * back to life as soon as a new partition starts at the same place. */
static VOID
WipeMarks(_In_ HANDLE Handle)
{
    static const ULONGLONG Places[] = { 0x10000ULL, 0x4000000ULL, 0x4000000000ULL };
    GET_LENGTH_INFORMATION Length;
    ULONG i;

    if (!NT_SUCCESS(DeviceControl(Handle, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Length, sizeof(Length))))
        return;

    for (i = 0; i < RTL_NUMBER_OF(Places); i++)
    {
        if (Places[i] + 4096 <= (ULONGLONG)Length.Length.QuadPart)
            Wipe(Handle, Places[i], 4096);
    }
}

/* Locks and dismounts what is on a disk. Fails if something on it is in use. */
static NTSTATUS
ReleaseDisk(
    _In_ ULONG Disk,
    _In_ BOOLEAN JustTry)
{
    TEAM_SEARCH Search;
    WCHAR Name[DRIVETEAM_NAME_LENGTH];
    NTSTATUS Status;
    HANDLE Handle;
    ULONG i;

    /* The disk can be part of an older team, which has a volume of its own */
    Search.Disk = Disk;
    if (FindTeam(TeamIsOnDisk, &Search))
    {
        FormatTeamName(Search.Id, Name);
        if (NT_SUCCESS(OpenDevice(Name, FILE_GENERIC_READ | FILE_GENERIC_WRITE, &Handle)))
        {
            Status = FsControl(Handle, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0);
            if (NT_SUCCESS(Status))
            {
                if (!JustTry)
                    FsControl(Handle, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0);
                FsControl(Handle, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0);
            }
            NtClose(Handle);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("The team on disk %lu is in use (0x%08lx)\n", Disk, Status);
                return STATUS_DEVICE_BUSY;
            }
        }
    }

    for (i = 1; i <= MAX_PARTITIONS; i++)
    {
        Status = OpenPartition(Disk, i, FILE_GENERIC_READ | FILE_GENERIC_WRITE, &Handle);
        if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND || Status == STATUS_NO_SUCH_DEVICE)
            break;
        if (!NT_SUCCESS(Status))
            continue;

        Status = FsControl(Handle, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0);
        if (Status == STATUS_ACCESS_DENIED)
        {
            /* Something has a file or folder open. Explorer alone keeps an eye on every drive,
             * so this is normal. The system's own disks were ruled out and the user has agreed
             * to lose everything on this one: close it under them, like formatting does. */
            Status = STATUS_SUCCESS;
            if (!JustTry)
            {
                WipeMarks(Handle);
                Status = FsControl(Handle, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0);
            }
        }
        else if (NT_SUCCESS(Status))
        {
            if (!JustTry)
            {
                WipeMarks(Handle);
                FsControl(Handle, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0);
            }
            FsControl(Handle, FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0);
        }
        NtClose(Handle);

        /* Without a file system there is nothing to lock, and nothing to lose either */
        if (Status == STATUS_ACCESS_DENIED || Status == STATUS_SHARING_VIOLATION)
        {
            DPRINT1("Partition %lu of disk %lu is in use (0x%08lx)\n", i, Disk, Status);
            return STATUS_DEVICE_BUSY;
        }
    }

    return STATUS_SUCCESS;
}

static ULONG s_Seed;

static VOID
MakeRandomGuid(_Out_ GUID* Guid)
{
    LARGE_INTEGER Time;
    PUCHAR Bytes = (PUCHAR)Guid;
    ULONG i;

    if (s_Seed == 0)
    {
        NtQuerySystemTime(&Time);
        s_Seed = Time.LowPart ^ NtGetTickCount();
    }

    for (i = 0; i < sizeof(*Guid); i++)
        Bytes[i] = (UCHAR)(RtlRandom(&s_Seed) >> 8);

    /* Mark it as a random one */
    Guid->Data3 = (Guid->Data3 & 0x0FFF) | 0x4000;
    Guid->Data4[0] = (Guid->Data4[0] & 0x3F) | 0x80;
}

/* Tells the mount manager that a partition gets no drive letter. The team as a whole has one,
 * and its pieces would only look like broken drives. */
static VOID
KeepWithoutLetter(
    _In_reads_bytes_(Length) const VOID* UniqueId,
    _In_ ULONG Length)
{
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\MountedDevices");
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING GuidString, ValueName;
    WCHAR Name[42];
    GUID Guid;
    NTSTATUS Status;
    HANDLE Key;

    /* Such entries are called # and any GUID */
    MakeRandomGuid(&Guid);
    if (!NT_SUCCESS(RtlStringFromGUID(&Guid, &GuidString)))
        return;
    RtlStringCchPrintfW(Name, RTL_NUMBER_OF(Name), L"#%wZ", &GuidString);
    RtlFreeUnicodeString(&GuidString);
    RtlInitUnicodeString(&ValueName, Name);

    InitializeObjectAttributes(&Attributes, &KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenKey(&Key, KEY_SET_VALUE, &Attributes);
    if (NT_SUCCESS(Status))
    {
        Status = NtSetValueKey(Key, &ValueName, 0, REG_BINARY, (PVOID)UniqueId, Length);
        NtClose(Key);
    }
    if (!NT_SUCCESS(Status))
        DPRINT1("A part of the team may get a drive letter (0x%08lx)\n", Status);
}

/* Gives a disk a new partition table with the team partition, and a boot partition before it if wanted */
static NTSTATUS
PartitionDisk(
    _In_ ULONG Disk,
    _In_ BOOLEAN Gpt,
    _In_ ULONGLONG BootSize)
{
    struct { DRIVE_LAYOUT_INFORMATION_EX Layout; PARTITION_INFORMATION_EX More[3]; } Buffer;
    PDRIVE_LAYOUT_INFORMATION_EX Layout = &Buffer.Layout;
    PPARTITION_INFORMATION_EX Partition;
    DRIVETEAM_DISK Info;
    CREATE_DISK Create;
    /* What the mount manager knows partitions by */
#include <pshpack1.h>
    struct { ULONG Signature; ULONGLONG StartingOffset; } MbrId;
    struct { CHAR Magic[8]; GUID PartitionId; } GptId;
#include <poppack.h>
    ULONGLONG Start, End;
    ULONG Team = BootSize ? 1 : 0, i;
    NTSTATUS Status;
    HANDLE Handle;

    Status = DriveTeamQueryDisk(Disk, &Info);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = OpenPartition(Disk, 0, FILE_GENERIC_READ | FILE_GENERIC_WRITE, &Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(&Create, sizeof(Create));
    Create.PartitionStyle = Gpt ? PARTITION_STYLE_GPT : PARTITION_STYLE_MBR;
    if (Gpt)
    {
        MakeRandomGuid(&Create.Gpt.DiskId);
        Create.Gpt.MaxPartitionCount = MAX_PARTITIONS;
    }
    else
    {
        GUID Random;

        MakeRandomGuid(&Random);
        Create.Mbr.Signature = Random.Data1 | 1;
    }

    Status = DeviceControl(Handle, IOCTL_DISK_CREATE_DISK, &Create, sizeof(Create), NULL, 0);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Disk %lu: no new partition table (0x%08lx)\n", Disk, Status);
        NtClose(Handle);
        return Status;
    }

    /* Reading it makes the partition manager aware of the new kind of table */
    DeviceControl(Handle, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, Layout, sizeof(Buffer));

    /* A GPT that was here before leaves its headers at both ends. Some programs fall for them. */
    if (!Gpt)
    {
        Wipe(Handle, Info.SectorSize, ONE_MB - Info.SectorSize);
        Wipe(Handle, Info.Size - ONE_MB, ONE_MB);
    }

    /* The boot partition starts where an older team may have been. Its marks have to go,
     * or that team comes back as a ghost. The team partition gets new ones anyway. */
    if (BootSize)
    {
        Status = Wipe(Handle, ONE_MB, ONE_MB);
        if (NT_SUCCESS(Status) && BootSize > 65 * ONE_MB)
            Status = Wipe(Handle, 65 * ONE_MB, 64 * 1024);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Disk %lu: old marks not wiped (0x%08lx)\n", Disk, Status);
            NtClose(Handle);
            return Status;
        }
    }

    /* A whole megabyte stays free at both ends */
    Start = ONE_MB;
    End = Info.Size;
    if (!Gpt)
        End = min(End, MBR_MAX_SECTORS * Info.SectorSize);
    End = (End - ONE_MB) & ~(ONE_MB - 1);

    RtlZeroMemory(&Buffer, sizeof(Buffer));
    Layout->PartitionStyle = Create.PartitionStyle;
    Layout->PartitionCount = Gpt ? Team + 1 : 4;
    if (Gpt)
    {
        Layout->Gpt.DiskId = Create.Gpt.DiskId;
        Layout->Gpt.MaxPartitionCount = MAX_PARTITIONS;
        Layout->Gpt.StartingUsableOffset.QuadPart = 2 * Info.SectorSize + MAX_PARTITIONS * 128;
        Layout->Gpt.UsableLength.QuadPart = End - Layout->Gpt.StartingUsableOffset.QuadPart;
    }
    else
    {
        Layout->Mbr.Signature = Create.Mbr.Signature;
    }

    for (i = 0; i < Layout->PartitionCount; i++)
    {
        Partition = &Layout->PartitionEntry[i];
        Partition->PartitionStyle = Create.PartitionStyle;
        Partition->RewritePartition = TRUE;
        if (i > Team)
            continue;

        Partition->PartitionNumber = i + 1;
        Partition->StartingOffset.QuadPart = Start;
        Partition->PartitionLength.QuadPart = (i == Team) ? End - Start : BootSize;
        Start += Partition->PartitionLength.QuadPart;

        if (Gpt)
        {
            Partition->Gpt.PartitionType = (i == Team) ? BasicDataPartition : EfiSystemPartition;
            MakeRandomGuid(&Partition->Gpt.PartitionId);
            wcscpy(Partition->Gpt.Name, (i == Team) ? L"PawOS drive team" : L"EFI system partition");

            RtlCopyMemory(GptId.Magic, "DMIO:ID:", sizeof(GptId.Magic));
            GptId.PartitionId = Partition->Gpt.PartitionId;
            KeepWithoutLetter(&GptId, sizeof(GptId));
        }
        else
        {
            Partition->Mbr.PartitionType = (i == Team) ? PARTITION_IFS : PARTITION_FAT32_XINT13;
            Partition->Mbr.BootIndicator = (i != Team);
            Partition->Mbr.RecognizedPartition = TRUE;
            Partition->Mbr.HiddenSectors = (ULONG)(Partition->StartingOffset.QuadPart / Info.SectorSize);

            MbrId.Signature = Create.Mbr.Signature;
            MbrId.StartingOffset = Partition->StartingOffset.QuadPart;
            KeepWithoutLetter(&MbrId, sizeof(MbrId));
        }
    }

    Status = DeviceControl(Handle, IOCTL_DISK_SET_DRIVE_LAYOUT_EX, Layout, sizeof(Buffer), Layout, sizeof(Buffer));
    if (!NT_SUCCESS(Status))
        DPRINT1("Disk %lu: partitions not written (0x%08lx)\n", Disk, Status);

    NtClose(Handle);
    return Status;
}

/* Normally the driver is loaded when the first Btrfs file system is seen. With only blank disks there is none yet. */
static NTSTATUS
LoadBtrfsDriver(VOID)
{
    UNICODE_STRING Service = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\btrfs");
    NTSTATUS Status;
    BOOLEAN WasEnabled;
    HANDLE Handle;

    Status = OpenDevice(L"\\Btrfs", FILE_READ_ATTRIBUTES, &Handle);
    if (NT_SUCCESS(Status))
    {
        NtClose(Handle);
        return Status;
    }

    RtlAdjustPrivilege(SE_LOAD_DRIVER_PRIVILEGE, TRUE, FALSE, &WasEnabled);
    Status = NtLoadDriver(&Service);
    if (Status == STATUS_IMAGE_ALREADY_LOADED)
        Status = STATUS_SUCCESS;
    if (!NT_SUCCESS(Status))
        DPRINT1("The Btrfs driver doesn't load (0x%08lx)\n", Status);
    return Status;
}

NTSTATUS
NTAPI
DriveTeamCreate(
    _In_reads_(Count) const ULONG* Disks,
    _In_ ULONG Count,
    _In_ BTRFS_TEAM_KIND Kind,
    _In_opt_ PCWSTR Label,
    _In_ BOOLEAN Gpt,
    _In_ ULONGLONG BootSize,
    _Out_ GUID* FileSystemId)
{
    WCHAR Names[BTRFS_TEAM_MAX][40];
    UNICODE_STRING Volumes[BTRFS_TEAM_MAX], LabelString;
    DRIVETEAM_DISK Info;
    NTSTATUS Status;
    HANDLE Handle;
    BOOLEAN WasEnabled;
    ULONG i, j;

    if (Count < 2 || Count > BTRFS_TEAM_MAX)
        return STATUS_INVALID_PARAMETER;

    BootSize = (BootSize + ONE_MB - 1) & ~(ONE_MB - 1);

    /* The driver only listens to those who may manage volumes. That right has to be switched on. */
    Status = RtlAdjustPrivilege(SE_MANAGE_VOLUME_PRIVILEGE, TRUE, FALSE, &WasEnabled);
    if (!NT_SUCCESS(Status))
        DPRINT1("No right to manage volumes (0x%08lx)\n", Status);

    Status = LoadBtrfsDriver();
    if (!NT_SUCCESS(Status))
        return Status;

    /* Look at everything before the first change: a refusal must leave all disks as they were */
    for (i = 0; i < Count; i++)
    {
        for (j = 0; j < i; j++)
        {
            if (Disks[i] == Disks[j])
                return STATUS_INVALID_PARAMETER;
        }

        Status = DriveTeamQueryDisk(Disks[i], &Info);
        if (!NT_SUCCESS(Status))
            return Status;
        if (Info.HasSystem)
            return STATUS_DEVICE_BUSY;
        if (Info.Removable || Info.SectorSize > 4096)
            return STATUS_NOT_SUPPORTED;
        if (Info.Size < BootSize + BTRFS_TEAM_MIN_SIZE + 4 * ONE_MB)
            return STATUS_DISK_FULL;

        Status = ReleaseDisk(Disks[i], TRUE);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    for (i = 0; i < Count; i++)
    {
        Status = ReleaseDisk(Disks[i], FALSE);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    for (i = 0; i < Count; i++)
    {
        Status = PartitionDisk(Disks[i], Gpt, BootSize);
        if (!NT_SUCCESS(Status))
            return Status;

        RtlStringCchPrintfW(Names[i], RTL_NUMBER_OF(Names[i]), L"\\Device\\Harddisk%lu\\Partition%lu",
                            Disks[i], BootSize ? 2 : 1);
        RtlInitUnicodeString(&Volumes[i], Names[i]);
    }

    /* The devices of the new partitions can take a moment */
    for (i = 0; i < Count; i++)
    {
        for (j = 0; j < 50; j++)
        {
            Status = OpenDevice(Names[i], FILE_READ_ATTRIBUTES, &Handle);
            if (NT_SUCCESS(Status))
            {
                NtClose(Handle);
                break;
            }
            Pause(100);
        }
        if (!NT_SUCCESS(Status))
            return Status;
    }

    RtlInitUnicodeString(&LabelString, Label);
    return BtrfsFormatTeam(Volumes, Count, Kind, &LabelString, FileSystemId);
}

NTSTATUS
NTAPI
DriveTeamGetName(
    _In_ const GUID* FileSystemId,
    _Out_writes_(DRIVETEAM_NAME_LENGTH) PWSTR Name,
    _In_ ULONG WaitSeconds)
{
    WCHAR Root[DRIVETEAM_NAME_LENGTH + 1];
    NTSTATUS Status;
    HANDLE Handle;
    ULONG i;

    FormatTeamName((const UCHAR*)FileSystemId, Name);

    wcscpy(Root, Name);
    wcscat(Root, L"\\");

    for (i = 0; ; i++)
    {
        Status = OpenDevice(Root, FILE_READ_ATTRIBUTES, &Handle);
        if (NT_SUCCESS(Status))
        {
            NtClose(Handle);
            return Status;
        }
        if (i >= WaitSeconds * 5)
            return Status;
        Pause(200);
    }
}

/* The program in front of the partition table, but not the table itself */
static NTSTATUS
CopyBootCode(
    _In_ HANDLE From,
    _In_ HANDLE To,
    _In_ ULONG SectorSize)
{
    ULONGLONG Old[4096 / sizeof(ULONGLONG)], New[4096 / sizeof(ULONGLONG)];
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER Position;
    NTSTATUS Status;

    Position.QuadPart = 0;
    Status = NtReadFile(From, NULL, NULL, NULL, &Iosb, Old, SectorSize, &Position, NULL);
    if (NT_SUCCESS(Status))
        Status = NtReadFile(To, NULL, NULL, NULL, &Iosb, New, SectorSize, &Position, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The signature of the disk starts at 440 */
    RtlCopyMemory(New, Old, 440);
    return NtWriteFile(To, NULL, NULL, NULL, &Iosb, New, SectorSize, &Position, NULL);
}

/* The number of a member that is gone, or 0 */
static ULONGLONG
FindMissing(
    _In_ HANDLE Root)
{
    const ULONG Size = 16 * 1024;
    btrfs_device *Devices, *Device;
    ULONGLONG Missing = 0;

    Devices = Allocate(Size);
    if (!Devices)
        return 0;

    if (NT_SUCCESS(FsControl(Root, FSCTL_BTRFS_GET_DEVICES, NULL, 0, Devices, Size)))
    {
        for (Device = Devices; ; Device = (btrfs_device*)((PUCHAR)Device + Device->next_entry))
        {
            if (Device->missing)
            {
                Missing = Device->dev_id;
                break;
            }
            if (Device->next_entry == 0)
                break;
        }
    }

    Free(Devices);
    return Missing;
}

NTSTATUS
NTAPI
DriveTeamOpen(
    _In_ PCWSTR Name,
    _Out_ PHANDLE Root)
{
    WCHAR Path[DRIVETEAM_NAME_LENGTH + 1];
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING String;
    IO_STATUS_BLOCK Iosb;

    RtlStringCchPrintfW(Path, RTL_NUMBER_OF(Path), L"%s\\", Name);
    RtlInitUnicodeString(&String, Path);
    InitializeObjectAttributes(&ObjectAttributes, &String, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtOpenFile(Root, FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &ObjectAttributes, &Iosb,
                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                      FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
}

/* Copies Length bytes at Offset from one disk to another */
static NTSTATUS
CopyBytes(
    _In_ HANDLE From,
    _In_ HANDLE To,
    _In_ ULONGLONG Offset,
    _In_ ULONGLONG Length)
{
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER Position;
    NTSTATUS Status = STATUS_SUCCESS;
    PVOID Buffer;
    ULONG Part;

    Buffer = Allocate(ONE_MB);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    while (Length && NT_SUCCESS(Status))
    {
        Part = (ULONG)min(Length, ONE_MB);
        Position.QuadPart = Offset;
        Status = NtReadFile(From, NULL, NULL, NULL, &Iosb, Buffer, Part, &Position, NULL);
        if (NT_SUCCESS(Status))
            Status = NtWriteFile(To, NULL, NULL, NULL, &Iosb, Buffer, Part, &Position, NULL);
        Offset += Part;
        Length -= Part;
    }

    Free(Buffer);
    return Status;
}

NTSTATUS
NTAPI
DriveTeamReplaceMissing(
    _In_ PCWSTR Name,
    _In_ ULONG NewDisk)
{
    struct { DRIVE_LAYOUT_INFORMATION_EX Layout; PARTITION_INFORMATION_EX More[7]; } Buffer;
    PDRIVE_LAYOUT_INFORMATION_EX Layout = &Buffer.Layout;
    ULONGLONG BootSize = 0, Missing;
    DRIVETEAM_INFO Team;
    DRIVETEAM_DISK Info;
    WCHAR Partition[64];
    HANDLE Root = NULL, Model = NULL, New = NULL;
    BOOLEAN WasEnabled, Gpt;
    NTSTATUS Status;
    ULONG i;

    for (i = 0; ; i++)
    {
        if (!DriveTeamEnum(i, &Team))
            return STATUS_NO_SUCH_DEVICE;
        if (_wcsicmp(Team.Name, Name) == 0)
            break;
    }
    if (Team.Missing == 0 || Team.Missing == Team.Members)
        return STATUS_INVALID_PARAMETER;
    for (i = 0; i < min(Team.Members - Team.Missing, BTRFS_TEAM_MAX); i++)
    {
        if (Team.Disks[i] == NewDisk)
            return STATUS_INVALID_PARAMETER;
    }

    Status = DriveTeamQueryDisk(NewDisk, &Info);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Info.HasSystem)
        return STATUS_DEVICE_BUSY;
    if (Info.Removable || Info.SectorSize > 4096)
        return STATUS_NOT_SUPPORTED;

    RtlAdjustPrivilege(SE_MANAGE_VOLUME_PRIVILEGE, TRUE, FALSE, &WasEnabled);

    Status = DriveTeamOpen(Name, &Root);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The new drive gets the same partitions as those that are still here */
    Status = OpenPartition(Team.Disks[0], 0, FILE_GENERIC_READ, &Model);
    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(&Buffer, sizeof(Buffer));
        Status = DeviceControl(Model, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, Layout, sizeof(Buffer));
    }
    if (!NT_SUCCESS(Status))
        goto Quit;
    Gpt = (Layout->PartitionStyle == PARTITION_STYLE_GPT);
    if (Layout->PartitionCount > 1 && Layout->PartitionEntry[1].PartitionLength.QuadPart != 0 &&
        Layout->PartitionEntry[0].StartingOffset.QuadPart == ONE_MB &&
        Layout->PartitionEntry[0].PartitionLength.QuadPart <= 1024 * ONE_MB)
    {
        BootSize = Layout->PartitionEntry[0].PartitionLength.QuadPart;
    }

    if (Info.Size < BootSize + BTRFS_TEAM_MIN_SIZE + 4 * ONE_MB)
    {
        Status = STATUS_DISK_FULL;
        goto Quit;
    }

    Status = ReleaseDisk(NewDisk, FALSE);
    if (NT_SUCCESS(Status))
        Status = PartitionDisk(NewDisk, Gpt, BootSize);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* It should be able to start the computer too. Not worth giving up for if it fails. */
    if (BootSize)
    {
        if (NT_SUCCESS(OpenPartition(NewDisk, 0, FILE_GENERIC_READ | FILE_GENERIC_WRITE, &New)))
        {
            Status = CopyBytes(Model, New, ONE_MB, BootSize);
            if (NT_SUCCESS(Status) && !Gpt)
                Status = CopyBootCode(Model, New, Info.SectorSize);
            if (!NT_SUCCESS(Status))
                DPRINT1("Disk %lu won't start the computer (0x%08lx)\n", NewDisk, Status);
            NtClose(New);
            New = NULL;
        }
    }

    RtlStringCchPrintfW(Partition, RTL_NUMBER_OF(Partition), L"\\Device\\Harddisk%lu\\Partition%lu",
                        NewDisk, BootSize ? 2 : 1);
    for (i = 0; i < 50; i++)
    {
        Status = OpenDevice(Partition, FILE_GENERIC_READ | FILE_GENERIC_WRITE, &New);
        if (NT_SUCCESS(Status))
            break;
        Pause(100);
    }
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = FsControl(Root, FSCTL_BTRFS_ADD_DEVICE, &New, sizeof(New), NULL, 0);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("The team didn't take disk %lu (0x%08lx)\n", NewDisk, Status);
        goto Quit;
    }

    /* Forgetting the missing one makes the driver fill the new one with the second copies */
    Missing = FindMissing(Root);
    if (Missing)
        Status = FsControl(Root, FSCTL_BTRFS_REMOVE_DEVICE, &Missing, sizeof(Missing), NULL, 0);

Quit:
    if (New)
        NtClose(New);
    if (Model)
        NtClose(Model);
    NtClose(Root);
    return Status;
}

ULONG
NTAPI
DriveTeamRepairProgress(
    _In_ PCWSTR Name)
{
    btrfs_query_balance Balance;
    HANDLE Root;
    ULONG Percent = 100;

    if (!NT_SUCCESS(DriveTeamOpen(Name, &Root)))
        return 100;

    RtlZeroMemory(&Balance, sizeof(Balance));
    if (NT_SUCCESS(FsControl(Root, FSCTL_BTRFS_QUERY_BALANCE, NULL, 0, &Balance, sizeof(Balance))) &&
        (Balance.status & (BTRFS_BALANCE_RUNNING | BTRFS_BALANCE_PAUSED)))
    {
        Percent = 0;
        if (Balance.total_chunks)
            Percent = (ULONG)min(99, (Balance.total_chunks - min(Balance.total_chunks, Balance.chunks_left)) * 100 / Balance.total_chunks);
    }

    NtClose(Root);
    return Percent;
}
