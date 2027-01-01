/*
 * PROJECT:     ReactOS GUI first stage setup application
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     "Install next to the other system" page
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * Looks for the systems that are on the drives already and for empty space,
 * and says in plain words what an installation there would do. The drive page
 * then makes the partition (see PSN_SETACTIVE there). Nothing here writes.
 */

#include "reactos.h"
#include <ntddstor.h>
#include <shlwapi.h>

#define NTOS_MODE_USER
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>

#include "resource.h"

/* Smaller empty spaces are not worth offering */
#define MINIMUM_SPACE       (4096ULL * MB)
/* Below this, say that it's tight */
#define COMFORTABLE_SPACE   (30ULL * GB)
/* What makers call 16 GB is 14.9, or a bit less */
#define MINIMUM_STICK       (14ULL * GB)
/* Some sticks say that they are fixed. Anything larger is rather a drive with a backup. */
#define MAXIMUM_FIXED_STICK (240ULL * GB)

#define MAX_SYSTEMS 4

typedef struct _BESIDE_INFO
{
    WCHAR Systems[MAX_SYSTEMS][48];
    PDISKENTRY SystemDisk[MAX_SYSTEMS];
    ULONG SystemCount;
    BOOL AnyPartition;      /* Something is on one of the drives */
    BOOL UnknownData;       /* A drive has no partitions, but isn't blank */
    BOOL SmallSpace;        /* There is empty space, but not enough */
    BOOL WrongStyle;        /* There is enough, but we couldn't start from that drive */
    PPARTENTRY Space;       /* The empty space for PawOS */
    PDISKENTRY UsedDisk;    /* The drive with partitions, if it is only one */
    ULONG UsedDisks;
    PDISKENTRY Stick;       /* A USB stick that PawOS could go on */
    ULONG Sticks;           /* How many of them there are */
    ULONG OtherUsb;         /* All drives on USB besides our own, also the ones that don't fit */
} BESIDE_INFO, *PBESIDE_INFO;

/* Is there such a file on a partition, for which there may be no drive letter? And read its start, if Buffer isn't NULL.
 * Don't read only to find out: on FAT that changes the day the file was last opened, and it's the other system's file. */
static BOOL
ReadPartitionFile(
    _In_ PPARTENTRY PartEntry,
    _In_ PCWSTR FileName,
    _Out_writes_opt_z_(Size) PSTR Buffer,
    _In_ ULONG Size)
{
    WCHAR Path[MAX_PATH + 64];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    LARGE_INTEGER Offset;
    HANDLE hFile;
    NTSTATUS Status;

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s%s", PartEntry->DeviceName, FileName);
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&hFile, Buffer ? FILE_GENERIC_READ : FILE_READ_ATTRIBUTES | SYNCHRONIZE, &ObjectAttributes, &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
    if (!NT_SUCCESS(Status))
        return FALSE;
    if (!Buffer)
    {
        NtClose(hFile);
        return TRUE;
    }

    Offset.QuadPart = 0;
    IoStatusBlock.Information = 0;
    Status = NtReadFile(hFile, NULL, NULL, NULL, &IoStatusBlock, Buffer, Size - 1, &Offset, NULL);
    NtClose(hFile);
    if (!NT_SUCCESS(Status))
        return FALSE;
    Buffer[min(IoStatusBlock.Information, Size - 1)] = ANSI_NULL;
    return TRUE;
}

/* Every modern Linux says its name in /etc/os-release, as NAME="Linux Mint" */
static BOOL
GetLinuxName(
    _In_ PPARTENTRY PartEntry,
    _Out_writes_z_(cchName) PWSTR Name,
    _In_ ULONG cchName)
{
    /* The first one is often a link to the second. With Btrfs, the system may be in "@". */
    static const PCWSTR Files[] =
    {
        L"\\usr\\lib\\os-release", L"\\etc\\os-release",
        L"\\@\\usr\\lib\\os-release", L"\\@\\etc\\os-release"
    };
    CHAR Text[1024];
    PSTR Line, End;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Files); ++i)
    {
        if (!ReadPartitionFile(PartEntry, Files[i], Text, sizeof(Text)))
            continue;

        for (Line = Text; Line; Line = strchr(Line, '\n'))
        {
            if (*Line == '\n')
                ++Line;
            if (strncmp(Line, "NAME=", 5) != 0)
                continue;
            Line += 5;
            if (*Line == '"' || *Line == '\'')
                ++Line;
            End = Line + strcspn(Line, "\"'\r\n");
            if (End == Line)
                break;
            *End = ANSI_NULL;
            if (!MultiByteToWideChar(CP_UTF8, 0, Line, -1, Name, cchName))
                break;
            return TRUE;
        }
    }
    return FALSE;
}

static VOID
AddSystem(
    _Inout_ PBESIDE_INFO Info,
    _In_ PDISKENTRY DiskEntry,
    _In_ PCWSTR Name)
{
    ULONG i;

    /* SteamOS is there twice, for example */
    for (i = 0; i < Info->SystemCount; ++i)
    {
        if (Info->SystemDisk[i] == DiskEntry && _wcsicmp(Info->Systems[i], Name) == 0)
            return;
    }
    if (Info->SystemCount == MAX_SYSTEMS)
        return;
    StringCchCopyW(Info->Systems[Info->SystemCount], ARRAYSIZE(Info->Systems[0]), Name);
    Info->SystemDisk[Info->SystemCount++] = DiskEntry;
}

static VOID
LookForSystem(
    _Inout_ PBESIDE_INFO Info,
    _In_ PPARTENTRY PartEntry)
{
    WCHAR Name[48];

    /* A Linux partition may have no Volume here, but can be read all the same */
    if (PartEntry->New || IsEfiSystemPartition(PartEntry) || !*PartEntry->DeviceName)
        return;

    if (ReadPartitionFile(PartEntry, L"\\ReactOS\\system32\\ntoskrnl.exe", NULL, 0))
        AddSystem(Info, PartEntry->DiskEntry, L"the other PawOS");
    else if (ReadPartitionFile(PartEntry, L"\\Windows\\system32\\ntoskrnl.exe", NULL, 0))
        AddSystem(Info, PartEntry->DiskEntry, L"Windows");
    else if (GetLinuxName(PartEntry, Name, ARRAYSIZE(Name)))
        AddSystem(Info, PartEntry->DiskEntry, Name);
}

/*
 * We can't read every Linux partition (newer ext4, LUKS, XFS and so on). But what
 * is in the EFI partition tells the name, too. This is the same list as in
 * the start menu of FreeLoader, see uefistart.c there.
 */
static VOID
LookForLoaders(
    _Inout_ PBESIDE_INFO Info,
    _In_ PPARTENTRY PartEntry)
{
    static const struct { PCWSTR Folder; PCWSTR Name; } Known[] =
    {
        { L"steamos",   L"SteamOS" },
        { L"ubuntu",    L"Linux Mint or Ubuntu" },
        { L"linuxmint", L"Linux Mint" },
        { L"debian",    L"Debian" },
        { L"fedora",    L"Fedora" },
        { L"arch",      L"Arch Linux" },
        { L"systemd",   L"Linux" },
    };
    static const PCWSTR Loaders[] =
    {
        L"steamcl.efi", L"shimx64.efi", L"grubx64.efi", L"systemd-bootx64.efi"
    };
    WCHAR Path[MAX_PATH];
    ULONG i, j;

    if (PartEntry->New || !IsEfiSystemPartition(PartEntry) || !*PartEntry->DeviceName)
        return;

    for (i = 0; i < Info->SystemCount; ++i)
    {
        /* Windows is found by itself, and may have a Linux beside it */
        if (Info->SystemDisk[i] == PartEntry->DiskEntry && wcscmp(Info->Systems[i], L"Windows") != 0)
            return;
    }

    for (i = 0; i < ARRAYSIZE(Known); ++i)
    {
        for (j = 0; j < ARRAYSIZE(Loaders); ++j)
        {
            StringCchPrintfW(Path, ARRAYSIZE(Path), L"\\EFI\\%s\\%s", Known[i].Folder, Loaders[j]);
            if (ReadPartitionFile(PartEntry, Path, NULL, 0))
            {
                AddSystem(Info, PartEntry->DiskEntry, Known[i].Name);
                break;
            }
        }
    }
}

/* The drive that Setup itself runs from, or ~0. *IsDisc says that this can't be a stick. */
static ULONG
GetSetupDisk(
    _Out_ PBOOL IsDisc)
{
    WCHAR Path[MAX_PATH], Drive[] = L"\\\\.\\C:";
    STORAGE_DEVICE_NUMBER Number;
    HANDLE hDevice;
    DWORD Length;
    BOOL Success;

    *IsDisc = FALSE;
    if (!GetWindowsDirectoryW(Path, ARRAYSIZE(Path)) || Path[1] != L':')
        return ~0;
    Path[2] = L'\\';
    Path[3] = UNICODE_NULL;
    *IsDisc = (GetDriveTypeW(Path) == DRIVE_CDROM);
    Drive[4] = Path[0];
    hDevice = CreateFileW(Drive, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hDevice == INVALID_HANDLE_VALUE)
        return ~0;
    Success = DeviceIoControl(hDevice, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0,
                              &Number, sizeof(Number), &Length, NULL);
    CloseHandle(hDevice);
    return (Success && Number.DeviceType == FILE_DEVICE_DISK) ? Number.DeviceNumber : ~0;
}

/* Ask the drive itself, as many sticks say that they are fixed */
static BOOL
IsUsbDisk(
    _In_ ULONG DiskNumber)
{
    WCHAR Name[64];
    UCHAR Buffer[512] = {0};
    PSTORAGE_DEVICE_DESCRIPTOR Descriptor = (PSTORAGE_DEVICE_DESCRIPTOR)Buffer;
    STORAGE_PROPERTY_QUERY Query = {0};
    HANDLE hDevice;
    DWORD Length;
    BOOL Success;

    StringCchPrintfW(Name, ARRAYSIZE(Name), L"\\\\.\\PhysicalDrive%lu", DiskNumber);
    hDevice = CreateFileW(Name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hDevice == INVALID_HANDLE_VALUE)
        return FALSE;

    Query.PropertyId = StorageDeviceProperty;
    Query.QueryType = PropertyStandardQuery;
    Success = DeviceIoControl(hDevice, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query),
                              Buffer, sizeof(Buffer), &Length, NULL);
    CloseHandle(hDevice);
    return Success && Descriptor->BusType == BusTypeUsb;
}

/* PawOS can live on a stick that goes from PC to PC. That needs a start partition, so UEFI. */
static VOID
LookAtStick(
    _Inout_ PBESIDE_INFO Info,
    _In_ PDISKENTRY DiskEntry,
    _In_ BOOL IsEfi)
{
    ULONGLONG Size = GetDiskSizeInBytes(DiskEntry);

    if (!IsUsbDisk(DiskEntry->DiskNumber))
        return;
    ++Info->OtherUsb;
    if (!IsEfi || Size < MINIMUM_STICK)
        return;
    if (DiskEntry->MediaType == FixedMedia && (Size > MAXIMUM_FIXED_STICK || DiskEntry->UnknownData))
        return;
    ++Info->Sticks;
    Info->Stick = DiskEntry;
}

static VOID
LookAtDrives(
    _In_ PSETUPDATA pSetupData,
    _Out_ PBESIDE_INFO Info)
{
    PPARTLIST List = pSetupData->PartitionList;
    BOOL IsDisc;
    ULONG SetupDisk = GetSetupDisk(&IsDisc);
    PLIST_ENTRY DiskLink, PartLink;
    BOOL IsEfi = (pSetupData->USetupData.ArchType == ARCH_Efi);
    BOOL Used;

    ZeroMemory(Info, sizeof(*Info));

    for (DiskLink = List->DiskListHead.Flink; DiskLink != &List->DiskListHead; DiskLink = DiskLink->Flink)
    {
        PDISKENTRY DiskEntry = CONTAINING_RECORD(DiskLink, DISKENTRY, ListEntry);

        /* Without knowing which stick is our own, offer none */
        if (DiskEntry->DiskNumber != SetupDisk && (SetupDisk != ~0 || IsDisc))
            LookAtStick(Info, DiskEntry, IsEfi);

        /* Leave sticks alone, above all our own */
        if (DiskEntry->MediaType != FixedMedia || DiskEntry->DiskNumber == SetupDisk)
            continue;
        Used = FALSE;

        for (PartLink = DiskEntry->PrimaryPartListHead.Flink;
             PartLink != &DiskEntry->PrimaryPartListHead;
             PartLink = PartLink->Flink)
        {
            PPARTENTRY PartEntry = CONTAINING_RECORD(PartLink, PARTENTRY, ListEntry);
            ULONGLONG Size = GetPartEntrySizeInBytes(PartEntry);

            if (PartEntry->IsPartitioned)
            {
                Info->AnyPartition = Used = TRUE;
                LookForSystem(Info, PartEntry);
                continue;
            }

            /* A gap for alignment is nothing to talk about */
            if (Size < 64 * MB)
                continue;
            /* Somebody's backup, or part of a RAID: never offer that */
            if (DiskEntry->UnknownData)
            {
                Info->AnyPartition = Info->UnknownData = Used = TRUE;
                continue;
            }
            if (Size < MINIMUM_SPACE)
            {
                Info->SmallSpace = TRUE;
                continue;
            }
            /* An empty drive gets a new table, so it isn't MBR here any more */
            if (PartitionCreateChecks(PartEntry, 0ULL, 0) != NOT_AN_ERROR ||
                (IsEfi && DiskEntry->DiskStyle == PARTITION_STYLE_MBR))
            {
                Info->WrongStyle = TRUE;
                continue;
            }
            if (!Info->Space || Size > GetPartEntrySizeInBytes(Info->Space))
                Info->Space = PartEntry;
        }

        for (PartLink = DiskEntry->LogicalPartListHead.Flink;
             PartLink != &DiskEntry->LogicalPartListHead;
             PartLink = PartLink->Flink)
        {
            PPARTENTRY PartEntry = CONTAINING_RECORD(PartLink, PARTENTRY, ListEntry);
            if (PartEntry->IsPartitioned)
                LookForSystem(Info, PartEntry);
        }

        for (PartLink = DiskEntry->PrimaryPartListHead.Flink;
             PartLink != &DiskEntry->PrimaryPartListHead;
             PartLink = PartLink->Flink)
        {
            PPARTENTRY PartEntry = CONTAINING_RECORD(PartLink, PARTENTRY, ListEntry);
            if (PartEntry->IsPartitioned)
                LookForLoaders(Info, PartEntry);
        }

        if (Used)
        {
            ++Info->UsedDisks;
            Info->UsedDisk = DiskEntry;
        }
    }
}

/* "Samsung SSD 860 EVO 1TB". Many SATA drives keep the maker's name apart from the model. */
BOOL
GetDriveModel(
    _In_ ULONG DiskNumber,
    _Out_writes_z_(cchModel) PSTR Model,
    _In_ ULONG cchModel)
{
    WCHAR Name[64];
    UCHAR Buffer[512] = {0};
    PSTORAGE_DEVICE_DESCRIPTOR Descriptor = (PSTORAGE_DEVICE_DESCRIPTOR)Buffer;
    STORAGE_PROPERTY_QUERY Query = {0};
    HANDLE hDevice;
    DWORD Length;
    CHAR Vendor[32] = "", Product[64] = "";

    *Model = ANSI_NULL;
    StringCchPrintfW(Name, ARRAYSIZE(Name), L"\\\\.\\PhysicalDrive%lu", DiskNumber);
    hDevice = CreateFileW(Name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hDevice == INVALID_HANDLE_VALUE)
        return FALSE;

    Query.PropertyId = StorageDeviceProperty;
    Query.QueryType = PropertyStandardQuery;
    if (DeviceIoControl(hDevice, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query),
                        Buffer, sizeof(Buffer) - 1, &Length, NULL))
    {
        if (Descriptor->VendorIdOffset && Descriptor->VendorIdOffset < sizeof(Buffer))
            StringCchCopyA(Vendor, ARRAYSIZE(Vendor), (PSTR)&Buffer[Descriptor->VendorIdOffset]);
        if (Descriptor->ProductIdOffset && Descriptor->ProductIdOffset < sizeof(Buffer))
            StringCchCopyA(Product, ARRAYSIZE(Product), (PSTR)&Buffer[Descriptor->ProductIdOffset]);
    }
    CloseHandle(hDevice);

    StrTrimA(Vendor, " ");
    StrTrimA(Product, " ");
    if (!*Product)
        return FALSE;

    /* These two only say how the drive is connected */
    if (*Vendor && lstrcmpiA(Vendor, "ATA") != 0 && lstrcmpiA(Vendor, "NVMe") != 0)
        StringCchPrintfA(Model, cchModel, "%s %s", Vendor, Product);
    else
        StringCchCopyA(Model, cchModel, Product);
    return TRUE;
}

/* "Samsung SSD 970 EVO (drive 0, 931 GB)" */
static VOID
DescribeDisk(
    _In_ PDISKENTRY DiskEntry,
    _Out_writes_z_(cchText) PWSTR Text,
    _In_ ULONG cchText)
{
    WCHAR Size[32];
    CHAR Model[100];

    if (!GetDriveModel(DiskEntry->DiskNumber, Model, ARRAYSIZE(Model)))
        StringCchCopyA(Model, ARRAYSIZE(Model), "Drive");
    if (!StrFormatByteSizeW(GetDiskSizeInBytes(DiskEntry), Size, ARRAYSIZE(Size)))
        *Size = UNICODE_NULL;
    StringCchPrintfW(Text, cchText, L"%S (drive %lu, %s)", Model, DiskEntry->DiskNumber, Size);
}

/* "Linux Mint", or "Windows and SteamOS". With DiskEntry, only what is on that drive. */
static ULONG
ListSystems(
    _In_ const BESIDE_INFO* Info,
    _In_opt_ PDISKENTRY DiskEntry,
    _Out_writes_z_(cchText) PWSTR Text,
    _In_ ULONG cchText)
{
    ULONG i, Left = 0, Count = 0;

    *Text = UNICODE_NULL;
    for (i = 0; i < Info->SystemCount; ++i)
        Left += (!DiskEntry || Info->SystemDisk[i] == DiskEntry);
    for (i = 0; i < Info->SystemCount; ++i)
    {
        if (DiskEntry && Info->SystemDisk[i] != DiskEntry)
            continue;
        if (Count)
            StringCchCatW(Text, cchText, (Count + 1 == Left) ? L" and " : L", ");
        StringCchCatW(Text, cchText, Info->Systems[i]);
        ++Count;
    }
    return Count;
}

static VOID
ShowPlan(
    _In_ HWND hwndDlg,
    _In_ PSETUPDATA pSetupData)
{
    BESIDE_INFO Info;
    WCHAR Names[160], DiskText[128], Size[32], Used[32];
    WCHAR Title[256], Text[1024];
    PCWSTR Problem = NULL;
    ULONG Count;
    BOOL SameDisk = FALSE, ShowErase;

    LookAtDrives(pSetupData, &Info);
    pSetupData->BesideSpace = Info.Space;

    Count = ListSystems(&Info, NULL, Names, ARRAYSIZE(Names));
    if (Count == 0)
        StringCchCopyW(Names, ARRAYSIZE(Names), Info.AnyPartition ? L"what is there already" : L"");

    if (!Info.Space)
    {
        if (Info.WrongStyle)
            Problem = L"There is empty space, but this PC could not start PawOS from that drive, "
                      L"because its partition table is of the old kind (MBR).\n\n";
        else if (Info.UnknownData)
            Problem = L"There is a drive without partitions, but it isn't blank: it may be a backup, or part "
                      L"of a RAID. PawOS leaves it alone.\n\n";
        else if (Info.SmallSpace)
            Problem = L"There is empty space, but too little.\n\n";
        else
            Problem = L"There is no empty space on the drives of this PC.\n\n";
    }
    else if (pSetupData->USetupData.ArchType != ARCH_Efi && Info.AnyPartition)
    {
        /* There is only one place to start from, and it belongs to the other system */
        Problem = L"This PC starts the old way (BIOS). There, PawOS can't leave the start of "
                  L"the other system alone.\n\n";
        pSetupData->BesideSpace = NULL;
    }

    if (Problem)
    {
        StringCchPrintfW(Title, ARRAYSIZE(Title), L"&Install PawOS next to %s", Names);
        StringCchPrintfW(Text, ARRAYSIZE(Text),
                         L"%sTo make room, start the other system or its stick, and make one of its partitions "
                         L"smaller with its own partition program. Leave at least 30 GB empty (64 GB is better), "
                         L"make no partition in it, and start Setup again.",
                         Problem);
    }
    else
    {
        PDISKENTRY DiskEntry = Info.Space->DiskEntry;
        PLIST_ENTRY Link;
        ULONGLONG UsedBytes = 0;
        ULONGLONG SpaceBytes = GetPartEntrySizeInBytes(Info.Space);
        BOOL Tight = (SpaceBytes < COMFORTABLE_SPACE);

        for (Link = DiskEntry->PrimaryPartListHead.Flink;
             Link != &DiskEntry->PrimaryPartListHead;
             Link = Link->Flink)
        {
            PPARTENTRY PartEntry = CONTAINING_RECORD(Link, PARTENTRY, ListEntry);
            if (PartEntry->IsPartitioned)
                UsedBytes += GetPartEntrySizeInBytes(PartEntry);
        }
        SameDisk = (UsedBytes != 0);

        DescribeDisk(DiskEntry, DiskText, ARRAYSIZE(DiskText));
        StrFormatByteSizeW(SpaceBytes, Size, ARRAYSIZE(Size));
        StrFormatByteSizeW(UsedBytes, Used, ARRAYSIZE(Used));

        if (*Names)
            StringCchPrintfW(Title, ARRAYSIZE(Title), L"&Install PawOS next to %s (recommended)", Names);
        else
            StringCchCopyW(Title, ARRAYSIZE(Title), L"&Install PawOS on the empty drive (recommended)");

        StringCchPrintfW(Text, ARRAYSIZE(Text), L"%s\nthe empty %s%s\n",
                         DiskText, Size, Tight ? L" (enough, but tight for big games)" : L"");
        if (SameDisk)
        {
            WCHAR Here[160];
            StringCchCatW(Text, ARRAYSIZE(Text), L"the other ");
            StringCchCatW(Text, ARRAYSIZE(Text), Used);
            if (ListSystems(&Info, DiskEntry, Here, ARRAYSIZE(Here)))
            {
                StringCchCatW(Text, ARRAYSIZE(Text), L", with ");
                StringCchCatW(Text, ARRAYSIZE(Text), Here);
            }
            if (Info.SystemCount && ListSystems(&Info, DiskEntry, Here, ARRAYSIZE(Here)) != Count)
                StringCchCatW(Text, ARRAYSIZE(Text), L", and all other drives");
        }
        else
        {
            StringCchCatW(Text, ARRAYSIZE(Text), *Names ? L"every other drive" : L"nothing is on this drive yet");
        }
        SetDlgItemTextW(hwndDlg, IDC_BESIDEFACTS, Text);

        *Text = UNICODE_NULL;
        if (*Names)
        {
            StringCchCatW(Text, ARRAYSIZE(Text),
                          L"PawOS brings its own start partition, so the files and the start of the other "
                          L"system are not touched. When you switch the PC on, you choose which one starts. ");
        }
        StringCchCatW(Text, ARRAYSIZE(Text), L"Nothing is written before you press Install on the next page.");
    }

    /* With more than one used drive, it would be too easy to erase the wrong one.
     * Who has a stick plugged in may want PawOS there, and not on the drive inside. */
    pSetupData->EraseDisk = ~0;
    if (Info.UsedDisks == 1 && Info.OtherUsb == 0 &&
        !(pSetupData->USetupData.ArchType == ARCH_Efi && Info.UsedDisk->DiskStyle == PARTITION_STYLE_MBR))
    {
        WCHAR EraseText[256];

        pSetupData->EraseDisk = Info.UsedDisk->DiskNumber;
        DescribeDisk(Info.UsedDisk, DiskText, ARRAYSIZE(DiskText));
        StringCchPrintfW(EraseText, ARRAYSIZE(EraseText), L"&Erase %s and give PawOS the whole drive",
                         Count ? Names : L"everything");
        SetDlgItemTextW(hwndDlg, IDC_ERASEDRIVE, EraseText);
        StringCchPrintfW(EraseText, ARRAYSIZE(EraseText), L"Everything on %s will be gone.", DiskText);
        SetDlgItemTextW(hwndDlg, IDC_ERASETEXT, EraseText);
    }

    /* The same goes for sticks: with two of them, the user has to pick one from the list */
    pSetupData->StickDisk = ~0;
    if (Info.Sticks == 1)
    {
        WCHAR StickText[256];

        pSetupData->StickDisk = Info.Stick->DiskNumber;
        DescribeDisk(Info.Stick, DiskText, ARRAYSIZE(DiskText));
        StringCchPrintfW(StickText, ARRAYSIZE(StickText), L"Everything on the stick %s will be gone.", DiskText);
        SetDlgItemTextW(hwndDlg, IDC_STICKTEXT, StickText);
    }
    else
    {
        SetDlgItemTextW(hwndDlg, IDC_STICKTEXT,
                        (pSetupData->USetupData.ArchType != ARCH_Efi) ? L"This PC starts the old way (BIOS). A stick with PawOS needs UEFI." :
                        (Info.Sticks > 1) ? L"More than one fits. Leave only the right one plugged in and start Setup again."
                                          : L"The one that is plugged in doesn't fit. It has to be a stick of 16 GB or more.");
    }
    EnableWindow(GetDlgItem(hwndDlg, IDC_USBSTICK), pSetupData->StickDisk != ~0);
    ShowWindow(GetDlgItem(hwndDlg, IDC_USBSTICK), Info.OtherUsb ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hwndDlg, IDC_STICKTEXT), Info.OtherUsb ? SW_SHOW : SW_HIDE);

    ShowErase = (pSetupData->EraseDisk != ~0);
    if (!ShowErase && Info.UsedDisks == 1 && Info.OtherUsb != 0)
    {
        SetDlgItemTextW(hwndDlg, IDC_ERASEDRIVE, L"&Erase the drive inside this PC");
        SetDlgItemTextW(hwndDlg, IDC_ERASETEXT, L"Not while a second USB drive is plugged in. Take it out and start Setup again.");
        ShowErase = TRUE;
    }
    EnableWindow(GetDlgItem(hwndDlg, IDC_ERASEDRIVE), pSetupData->EraseDisk != ~0);
    ShowWindow(GetDlgItem(hwndDlg, IDC_ERASEDRIVE), ShowErase ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hwndDlg, IDC_ERASETEXT), ShowErase ? SW_SHOW : SW_HIDE);

    SetDlgItemTextW(hwndDlg, IDC_BESIDE, Title);
    SetDlgItemTextW(hwndDlg, Problem ? IDC_BESIDEPROBLEM : IDC_BESIDETEXT, Text);
    ShowWindow(GetDlgItem(hwndDlg, IDC_BESIDEPROBLEM), Problem ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hwndDlg, IDC_BESIDELABELS), Problem ? SW_HIDE : SW_SHOW);
    ShowWindow(GetDlgItem(hwndDlg, IDC_BESIDEFACTS), Problem ? SW_HIDE : SW_SHOW);
    ShowWindow(GetDlgItem(hwndDlg, IDC_BESIDETEXT), Problem ? SW_HIDE : SW_SHOW);
    EnableWindow(GetDlgItem(hwndDlg, IDC_BESIDE), !Problem);
    /* With a stick there, don't suggest the drive inside: the user may want either */
    CheckRadioButton(hwndDlg, IDC_BESIDE, IDC_CHOOSEMYSELF,
                     (Problem || Info.OtherUsb) ? IDC_CHOOSEMYSELF : IDC_BESIDE);
}

INT_PTR
CALLBACK
BesideDlgProc(
    _In_ HWND hwndDlg,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    PSETUPDATA pSetupData = (PSETUPDATA)GetWindowLongPtrW(hwndDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            pSetupData = (PSETUPDATA)((LPPROPSHEETPAGEW)lParam)->lParam;
            SetWindowLongPtrW(hwndDlg, DWLP_USER, (LONG_PTR)pSetupData);
            if (pSetupData->hBoldFont)
            {
                SendDlgItemMessageW(hwndDlg, IDC_BESIDE, WM_SETFONT, (WPARAM)pSetupData->hBoldFont, TRUE);
                SendDlgItemMessageW(hwndDlg, IDC_ERASEDRIVE, WM_SETFONT, (WPARAM)pSetupData->hBoldFont, TRUE);
                SendDlgItemMessageW(hwndDlg, IDC_USBSTICK, WM_SETFONT, (WPARAM)pSetupData->hBoldFont, TRUE);
                SendDlgItemMessageW(hwndDlg, IDC_CHOOSEMYSELF, WM_SETFONT, (WPARAM)pSetupData->hBoldFont, TRUE);
            }
            return TRUE;
        }

        case WM_NOTIFY:
        {
            switch (((LPNMHDR)lParam)->code)
            {
                case PSN_SETACTIVE:
                    /* Coming back here means starting over. Above all, a partition that was only
                     * planned to be deleted must not be offered as empty space. */
                    if (pSetupData->BesideSeen && !ReloadDrives(pSetupData))
                    {
                        DisplayMessage(GetParent(hwndDlg), MB_ICONERROR | MB_OK, NULL,
                                       L"The drives could not be listed again. Nothing has been written.\n"
                                       L"Please close Setup and start it once more.");
                        PropSheet_SetWizButtons(GetParent(hwndDlg), 0);
                        return TRUE;
                    }
                    pSetupData->BesideSeen = TRUE;
                    pSetupData->BesideState = BesideNotChosen;
                    ShowPlan(hwndDlg, pSetupData);
                    PropSheet_SetWizButtons(GetParent(hwndDlg), PSWIZB_BACK | PSWIZB_NEXT);
                    return TRUE;

                case PSN_QUERYINITIALFOCUS:
                    SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT,
                                      (LONG_PTR)GetDlgItem(hwndDlg, IsDlgButtonChecked(hwndDlg, IDC_BESIDE) == BST_CHECKED
                                                                      ? IDC_BESIDE : IDC_CHOOSEMYSELF));
                    return TRUE;

                case PSN_WIZNEXT:
                    if (pSetupData->BesideSpace && IsDlgButtonChecked(hwndDlg, IDC_BESIDE) == BST_CHECKED)
                    {
                        pSetupData->BesideState = BesideChosen;
                    }
                    else if (pSetupData->EraseDisk != ~0 && IsDlgButtonChecked(hwndDlg, IDC_ERASEDRIVE) == BST_CHECKED)
                    {
                        WCHAR What[256];

                        GetDlgItemTextW(hwndDlg, IDC_ERASETEXT, What, ARRAYSIZE(What));
                        if (DisplayMessage(GetParent(hwndDlg), MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2,
                                           L"Erase the whole drive?",
                                           L"%s\nThat means every system on it, and all files. Nobody can bring them back.\n\n"
                                           L"Are your files saved somewhere else, and do you want to go on?",
                                           What) != IDYES)
                        {
                            SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, -1);
                            return TRUE;
                        }
                        pSetupData->BesideState = EraseChosen;
                    }
                    else if (pSetupData->StickDisk != ~0 && IsDlgButtonChecked(hwndDlg, IDC_USBSTICK) == BST_CHECKED)
                    {
                        WCHAR What[256];

                        GetDlgItemTextW(hwndDlg, IDC_STICKTEXT, What, ARRAYSIZE(What));
                        if (DisplayMessage(GetParent(hwndDlg), MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2,
                                           L"Erase the USB stick?",
                                           L"%s\nThe drives inside this PC stay as they are.\n\n"
                                           L"Is this the right stick, and are its files saved somewhere else?",
                                           What) != IDYES)
                        {
                            SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, -1);
                            return TRUE;
                        }
                        pSetupData->EraseDisk = pSetupData->StickDisk;
                        pSetupData->BesideState = EraseChosen;
                    }
                    return TRUE;

                case PSN_QUERYCANCEL:
                    if (DisplayMessage(GetParent(hwndDlg),
                                       MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2,
                                       MAKEINTRESOURCEW(IDS_ABORTSETUP2),
                                       MAKEINTRESOURCEW(IDS_ABORTSETUP)) == IDYES)
                    {
                        PropSheet_SetCurSelByID(GetParent(hwndDlg), IDD_ABORTPAGE);
                    }
                    SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, TRUE);
                    return TRUE;
            }
            break;
        }
    }

    return FALSE;
}

/* EOF */
