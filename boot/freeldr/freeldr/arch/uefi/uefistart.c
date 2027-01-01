/*
 * PROJECT:     FreeLoader UEFI Support
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Choose between PawOS and the other systems on this PC
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * Beside another system, Setup gives PawOS an EFI system partition of its own
 * and doesn't touch the other one. This is where the two meet:
 *
 * - Started from the install medium while PawOS is on the drive already: offer
 *   that PawOS, and put it at the start of the firmware's boot order, because
 *   most firmware doesn't find a second EFI system partition by itself.
 * - Started from the drive: if there are other systems, ask which one starts.
 *   They are started with their own, unchanged files. If this partition ever
 *   goes away, the firmware goes on with the other system by itself.
 *
 * This runs before anything else of FreeLoader, as that takes all free memory.
 */

#include <uefildr.h>
#include "../vidfb.h"
#include "uefipaint.h"

extern EFI_SYSTEM_TABLE* GlobalSystemTable;
extern EFI_HANDLE GlobalImageHandle;

/* Whether the user was already asked what to start */
BOOLEAN UefiSystemChosen = FALSE;

/* See the UEFI specification, "Simple File System Protocol" and "File Protocol" */
typedef struct _PAW_EFI_FILE PAW_EFI_FILE;
struct _PAW_EFI_FILE
{
    UINT64 Revision;
    EFI_STATUS (EFIAPI *Open)(PAW_EFI_FILE*, PAW_EFI_FILE**, CHAR16*, UINT64 Mode, UINT64 Attributes);
    EFI_STATUS (EFIAPI *Close)(PAW_EFI_FILE*);
    EFI_STATUS (EFIAPI *Delete)(PAW_EFI_FILE*);
    EFI_STATUS (EFIAPI *Read)(PAW_EFI_FILE*, UINTN*, VOID*);
    /* The rest is not needed here */
};

typedef struct _PAW_EFI_FILE_SYSTEM PAW_EFI_FILE_SYSTEM;
struct _PAW_EFI_FILE_SYSTEM
{
    UINT64 Revision;
    EFI_STATUS (EFIAPI *OpenVolume)(PAW_EFI_FILE_SYSTEM*, PAW_EFI_FILE**);
};

typedef struct _PAW_EFI_FILE_INFO
{
    UINT64 Size;
    UINT64 FileSize;
    UINT64 PhysicalSize;
    EFI_TIME Times[3];
    UINT64 Attribute;
    CHAR16 FileName[1];
} PAW_EFI_FILE_INFO;

#define PAW_FILE_MODE_READ  1ULL
#define PAW_FILE_DIRECTORY  0x10ULL

#if defined(_M_AMD64)
#define ARCH_SUFFIX L"x64"
#elif defined(_M_ARM64)
#define ARCH_SUFFIX L"aa64"
#elif defined(_M_ARM)
#define ARCH_SUFFIX L"arm"
#else
#define ARCH_SUFFIX L"ia32"
#endif
#define LOADER_PATH     L"\\EFI\\BOOT\\boot" ARCH_SUFFIX L".efi"
#define WINDOWS_PATH    L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi"
#define NOTE_PATH       L"\\PawOS.txt" /* Written by Setup, see InstallEfiBootManager() */

/* Our headers have a 32-bit error bit in EFI_NOT_FOUND, but a 64-bit PC says it in 64 bits */
#define IS_NOT_FOUND(Status)    (EFI_ERROR(Status) && ((Status) & 0xFFFF) == 14)

#define MAX_SYSTEMS     9
#define ORDER_UNKNOWN   ((UINTN)-1)
#define MAX_NAME        48
#define MAX_LOADER      128
#define WAIT_SECONDS    10
#define MAX_PATH_BYTES  1024

typedef struct _SYSTEM_ENTRY
{
    EFI_HANDLE Device;
    CHAR16 Name[MAX_NAME];
    CHAR16 Loader[MAX_LOADER];
} SYSTEM_ENTRY;

static EFI_GUID FileSystemGuid = { 0x964e5b22, 0x6459, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
static EFI_GUID DevicePathGuid = { 0x09576e91, 0x6d3f, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
static EFI_GUID BlockIoGuid = { 0x964e5b21, 0x6459, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
static EFI_GUID ImageGuid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
static EFI_GUID VariableGuid = EFI_GLOBAL_VARIABLE;
/* Our own: what was started last */
static EFI_GUID PawGuid = { 0x5d1c1d0a, 0x7a77, 0x4f53, { 0x9b, 0x1e, 0x50, 0x61, 0x77, 0x4f, 0x53, 0x01 } };
#define LAST_VARIABLE   L"PawLastStart"
/* Exists only from one loader to the next: the question has been answered */
#define ASKED_VARIABLE  L"PawAsked"

#define VARIABLE_FLAGS  (EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS)

/* The stack is small, and nothing here runs twice at a time */
static SYSTEM_ENTRY Systems[MAX_SYSTEMS];
static ULONG SystemCount;
static UINT8 PathBuffer[MAX_PATH_BYTES];
static UINT8 Option[1024], OtherOption[2048];
static UINT16 BootOrder[256];
static UINT64 InfoBuffer[128];

/*
 * The question is painted at the screen's own size. Only if that doesn't work, it is the firmware's text.
 * All places are for a 1920x1080 screen.
 */
static BOOLEAN Painted = FALSE;

#define TITLE_Y         590
#define FIRST_Y         672
#define LINE_HEIGHT     56
#define MANY_SYSTEMS    5       /* More than this, and there is no room for the big paw */
#define COLOR_TITLE     0xF4F0FF
#define COLOR_CHOSEN    0x8DF9E8
#define COLOR_OTHERS    0xB9AEE6
#define COLOR_HINT      0x9A8FC4
#define COLOR_PROBLEM   0xFF8FBC

#define NODE_LENGTH(Node)   ((Node)->Length[0] | ((Node)->Length[1] << 8))

static
VOID
Print(
    _In_ PCWSTR Text)
{
    GlobalSystemTable->ConOut->OutputString(GlobalSystemTable->ConOut, (CHAR16*)Text);
}

static
VOID
PrintColored(
    _In_ UINTN Color,
    _In_ PCWSTR Text)
{
    GlobalSystemTable->ConOut->SetAttribute(GlobalSystemTable->ConOut, Color);
    Print(Text);
    GlobalSystemTable->ConOut->SetAttribute(GlobalSystemTable->ConOut, EFI_LIGHTGRAY);
}

static
BOOLEAN
SameName(
    _In_ PCWSTR First,
    _In_ PCWSTR Second)
{
    CHAR16 a, b;

    do
    {
        a = *First++;
        b = *Second++;
        if (a >= L'A' && a <= L'Z') a += L'a' - L'A';
        if (b >= L'A' && b <= L'Z') b += L'a' - L'A';
        if (a != b)
            return FALSE;
    } while (a);
    return TRUE;
}

/* Add to the end of a text, as much as fits */
static
VOID
Append(
    _Inout_ CHAR16* Text,
    _In_ ULONG Size,
    _In_ PCWSTR More)
{
    ULONG i = 0;

    while (Text[i])
        ++i;
    while (*More && i + 1 < Size)
        Text[i++] = *More++;
    Text[i] = 0;
}

static
EFI_DEVICE_PATH_PROTOCOL*
GetPath(
    _In_ EFI_HANDLE Device)
{
    EFI_DEVICE_PATH_PROTOCOL* Path = NULL;

    if (EFI_ERROR(GlobalSystemTable->BootServices->HandleProtocol(Device, &DevicePathGuid, (VOID**)&Path)))
        return NULL;
    return Path;
}

/* Find the last node of a kind. *Size gets the length of the path without its end. */
static
EFI_DEVICE_PATH_PROTOCOL*
FindNode(
    _In_ EFI_DEVICE_PATH_PROTOCOL* Path,
    _In_ UINT8 Type,
    _In_ UINT8 SubType,
    _Out_opt_ UINTN* Size)
{
    EFI_DEVICE_PATH_PROTOCOL* Node = Path;
    EFI_DEVICE_PATH_PROTOCOL* Found = NULL;

    while (Node->Type != END_DEVICE_PATH_TYPE && NODE_LENGTH(Node) >= sizeof(*Node))
    {
        if (Node->Type == Type && Node->SubType == SubType)
            Found = Node;
        Node = (EFI_DEVICE_PATH_PROTOCOL*)((UINT8*)Node + NODE_LENGTH(Node));
    }
    if (Size)
        *Size = (UINT8*)Node - (UINT8*)Path;
    return Found;
}

static
PAW_EFI_FILE*
OpenPath(
    _In_ EFI_HANDLE Device,
    _In_ PCWSTR Name)
{
    PAW_EFI_FILE_SYSTEM* FileSystem;
    PAW_EFI_FILE *Root, *File;
    EFI_STATUS Status;

    if (EFI_ERROR(GlobalSystemTable->BootServices->HandleProtocol(Device, &FileSystemGuid, (VOID**)&FileSystem)) ||
        EFI_ERROR(FileSystem->OpenVolume(FileSystem, &Root)))
    {
        return NULL;
    }
    Status = Root->Open(Root, &File, (CHAR16*)Name, PAW_FILE_MODE_READ, 0);
    Root->Close(Root);
    return EFI_ERROR(Status) ? NULL : File;
}

static
BOOLEAN
HasFile(
    _In_ EFI_HANDLE Device,
    _In_ PCWSTR Name)
{
    PAW_EFI_FILE* File = OpenPath(Device, Name);

    if (!File)
        return FALSE;
    File->Close(File);
    return TRUE;
}

/* Add the nodes for a loader's file and the end of the path. Returns their size. */
static
UINTN
AppendLoader(
    _Out_ UINT8* Buffer,
    _In_ PCWSTR Loader)
{
    EFI_DEVICE_PATH_PROTOCOL* Node = (EFI_DEVICE_PATH_PROTOCOL*)Buffer;
    UINTN Bytes = (wcslen(Loader) + 1) * sizeof(CHAR16);
    UINTN Length = sizeof(*Node) + Bytes;

    Node->Type = MEDIA_DEVICE_PATH;
    Node->SubType = MEDIA_FILEPATH_DP;
    Node->Length[0] = (UINT8)Length;
    Node->Length[1] = (UINT8)(Length >> 8);
    RtlCopyMemory(Node + 1, Loader, Bytes);

    Node = (EFI_DEVICE_PATH_PROTOCOL*)(Buffer + Length);
    Node->Type = END_DEVICE_PATH_TYPE;
    Node->SubType = END_ENTIRE_DEVICE_PATH_SUBTYPE;
    Node->Length[0] = sizeof(*Node);
    Node->Length[1] = 0;
    return Length + sizeof(*Node);
}

static
VOID
AddSystem(
    _In_ EFI_HANDLE Device,
    _In_ PCWSTR Name,
    _In_opt_ PCWSTR Detail,
    _In_ PCWSTR Loader)
{
    SYSTEM_ENTRY* System = &Systems[SystemCount];

    if (SystemCount == MAX_SYSTEMS)
        return;
    System->Device = Device;
    System->Name[0] = System->Loader[0] = 0;
    Append(System->Name, MAX_NAME, Name);
    if (Detail)
    {
        Append(System->Name, MAX_NAME - 1, L" (");
        Append(System->Name, MAX_NAME - 1, Detail);
        Append(System->Name, MAX_NAME, L")");
    }
    Append(System->Loader, MAX_LOADER, Loader);
    ++SystemCount;
}

/* Look for the boot loaders of other systems on a partition */
static
VOID
FindOtherSystems(
    _In_ EFI_HANDLE Device)
{
    static const struct { PCWSTR Folder; PCWSTR Name; BOOLEAN Detail; } Known[] =
    {
        { L"ubuntu",    L"Linux Mint or Ubuntu", FALSE },
        { L"linuxmint", L"Linux Mint", FALSE },
        { L"debian",    L"Debian", FALSE },
        { L"fedora",    L"Fedora", FALSE },
        { L"arch",      L"Arch Linux", FALSE },
        { L"systemd",   L"Linux", FALSE },
        { NULL,         L"Linux", TRUE },
    };
    static const PCWSTR Loaders[] =
    {
        L"shim" ARCH_SUFFIX L".efi",
        L"grub" ARCH_SUFFIX L".efi",
        L"systemd-boot" ARCH_SUFFIX L".efi",
    };
    PAW_EFI_FILE_INFO* Info = (PAW_EFI_FILE_INFO*)InfoBuffer;
    PAW_EFI_FILE* Folder;
    CHAR16 Loader[MAX_LOADER];
    ULONG Before = SystemCount;
    BOOLEAN SteamOs = FALSE;
    UINTN Size;
    ULONG i, k;

    if (HasFile(Device, WINDOWS_PATH))
        AddSystem(Device, L"Windows", NULL, WINDOWS_PATH);

    Folder = OpenPath(Device, L"\\EFI");
    if (!Folder)
        return;
    for (;;)
    {
        Size = sizeof(InfoBuffer) - sizeof(UINT64);
        if (EFI_ERROR(Folder->Read(Folder, &Size, Info)) || Size == 0)
            break;
        if (!(Info->Attribute & PAW_FILE_DIRECTORY) || Info->FileName[0] == L'.' ||
            SameName(Info->FileName, L"BOOT") || SameName(Info->FileName, L"Microsoft"))
        {
            continue;
        }

        /* SteamOS has GRUB on more partitions, but this is what starts all of it */
        if (SameName(Info->FileName, L"steamos"))
        {
            SteamOs = TRUE;
            if (HasFile(Device, L"\\EFI\\steamos\\steamcl.efi"))
                AddSystem(Device, L"SteamOS", NULL, L"\\EFI\\steamos\\steamcl.efi");
            continue;
        }

        for (i = 0; i < RTL_NUMBER_OF(Loaders); ++i)
        {
            Loader[0] = 0;
            Append(Loader, MAX_LOADER, L"\\EFI\\");
            Append(Loader, MAX_LOADER, Info->FileName);
            Append(Loader, MAX_LOADER, L"\\");
            Append(Loader, MAX_LOADER, Loaders[i]);
            if (!HasFile(Device, Loader))
                continue;

            for (k = 0; Known[k].Folder && !SameName(Known[k].Folder, Info->FileName); ++k)
                NOTHING;
            AddSystem(Device, Known[k].Name, Known[k].Detail ? Info->FileName : NULL, Loader);
            break;
        }
    }
    Folder->Close(Folder);

    /* Something starts from here, but we don't know its name */
    if (SystemCount == Before && !SteamOs && HasFile(Device, LOADER_PATH))
        AddSystem(Device, L"The other system on this PC", NULL, LOADER_PATH);
}

static
VOID
EntryVariableName(
    _Out_ CHAR16* Name,
    _In_ ULONG Number)
{
    static const CHAR16 Digits[] = L"0123456789ABCDEF";

    Name[0] = L'B'; Name[1] = L'o'; Name[2] = L'o'; Name[3] = L't';
    Name[4] = Digits[(Number >> 12) & 15];
    Name[5] = Digits[(Number >> 8) & 15];
    Name[6] = Digits[(Number >> 4) & 15];
    Name[7] = Digits[Number & 15];
    Name[8] = 0;
}

/*
 * Find the firmware's boot entry for a loader on a partition.
 * BootOrder and *OrderSize are filled in as well, whether or not it is found.
 */
static
BOOLEAN
FindBootEntry(
    _In_ EFI_DEVICE_PATH_PROTOCOL* Partition,
    _In_ PCWSTR Loader,
    _Out_ UINTN* OrderSize,
    _Out_ ULONG* Index)
{
    EFI_RUNTIME_SERVICES* Runtime = GlobalSystemTable->RuntimeServices;
    EFI_DEVICE_PATH_PROTOCOL *Node, *Next;
    CHAR16 Name[9];
    EFI_STATUS Status;
    UINTN Size, Offset;
    ULONG i;

    *OrderSize = sizeof(BootOrder) - sizeof(UINT16);
    Status = Runtime->GetVariable(L"BootOrder", &VariableGuid, NULL, OrderSize, BootOrder);
    if (EFI_ERROR(Status))
    {
        /* None yet, or something that is better left alone */
        *OrderSize = IS_NOT_FOUND(Status) ? 0 : ORDER_UNKNOWN;
        return FALSE;
    }

    for (i = 0; i < *OrderSize / sizeof(UINT16); ++i)
    {
        EntryVariableName(Name, BootOrder[i]);
        Size = sizeof(OtherOption) - 2 * sizeof(UINT32);
        RtlZeroMemory(OtherOption, sizeof(OtherOption));
        if (EFI_ERROR(Runtime->GetVariable(Name, &VariableGuid, NULL, &Size, OtherOption)))
            continue;

        /* Attributes, length of the path, name, path: skip the name */
        Offset = sizeof(UINT32) + sizeof(UINT16);
        while (Offset + sizeof(CHAR16) <= Size && *(CHAR16 UNALIGNED*)(OtherOption + Offset))
            Offset += sizeof(CHAR16);
        Offset += sizeof(CHAR16);
        if (Offset + NODE_LENGTH(Partition) + sizeof(*Next) >= Size)
            continue;

        Node = (EFI_DEVICE_PATH_PROTOCOL*)(OtherOption + Offset);
        if (!RtlEqualMemory(Node, Partition, NODE_LENGTH(Partition)))
            continue;
        Next = (EFI_DEVICE_PATH_PROTOCOL*)((UINT8*)Node + NODE_LENGTH(Node));
        if (Next->Type == MEDIA_DEVICE_PATH && Next->SubType == MEDIA_FILEPATH_DP &&
            SameName((PCWSTR)(Next + 1), Loader))
        {
            *Index = i;
            return TRUE;
        }
    }
    return FALSE;
}

/*
 * Make PawOS the first in the firmware's boot order, so that its question comes
 * when the PC is switched on. All other entries stay, in their order.
 */
static
VOID
PutFirstInBootOrder(
    _In_ EFI_DEVICE_PATH_PROTOCOL* Partition)
{
    static const CHAR16 EntryName[] = L"PawOS";
    EFI_RUNTIME_SERVICES* Runtime = GlobalSystemTable->RuntimeServices;
    const UINTN Header = sizeof(UINT32) + sizeof(UINT16);
    UINTN PartitionLength = NODE_LENGTH(Partition);
    UINTN Size, OrderSize, PathLength;
    CHAR16 Name[9];
    EFI_STATUS Status;
    ULONG Number, Index, Count;
    BOOLEAN Found;

    if (PartitionLength > 128)
        return;

    Found = FindBootEntry(Partition, LOADER_PATH, &OrderSize, &Index);
    if (OrderSize == ORDER_UNKNOWN)
        return;
    Count = (ULONG)(OrderSize / sizeof(UINT16));

    if (Found)
    {
        if (Index == 0)
            return;
        Number = BootOrder[Index];
        RtlMoveMemory(&BootOrder[1], &BootOrder[0], Index * sizeof(UINT16));
        BootOrder[0] = (UINT16)Number;
        Runtime->SetVariable(L"BootOrder", &VariableGuid, VARIABLE_FLAGS, OrderSize, BootOrder);
        return;
    }

    /* Take the first number that nobody uses */
    for (Number = 0; Number < 0x1000; ++Number)
    {
        EntryVariableName(Name, Number);
        Size = 0;
        Status = Runtime->GetVariable(Name, &VariableGuid, NULL, &Size, NULL);
        if (IS_NOT_FOUND(Status))
            break;
    }
    if (Number == 0x1000)
        return;

    /* Attributes, length of the path, name, path */
    PathLength = PartitionLength + AppendLoader(Option + Header + sizeof(EntryName) + PartitionLength, LOADER_PATH);
    RtlCopyMemory(Option + Header, EntryName, sizeof(EntryName));
    RtlCopyMemory(Option + Header + sizeof(EntryName), Partition, PartitionLength);
    *(UINT32*)Option = LOAD_OPTION_ACTIVE;
    *(UINT16*)(Option + sizeof(UINT32)) = (UINT16)PathLength;
    Size = Header + sizeof(EntryName) + PathLength;
    if (EFI_ERROR(Runtime->SetVariable(Name, &VariableGuid, VARIABLE_FLAGS, Size, Option)))
        return;

    RtlMoveMemory(&BootOrder[1], &BootOrder[0], Count * sizeof(UINT16));
    BootOrder[0] = (UINT16)Number;
    Status = Runtime->SetVariable(L"BootOrder", &VariableGuid, VARIABLE_FLAGS, OrderSize + sizeof(UINT16), BootOrder);
    if (EFI_ERROR(Status))
    {
        /* Leave nothing half done */
        Runtime->SetVariable(Name, &VariableGuid, VARIABLE_FLAGS, 0, NULL);
    }
}

static
VOID
RememberStart(
    _In_ PCWSTR Name)
{
    CHAR16 Last[MAX_NAME];
    UINTN Size = sizeof(Last);

    /* Don't wear out the firmware's memory */
    if (!EFI_ERROR(GlobalSystemTable->RuntimeServices->GetVariable(LAST_VARIABLE, &PawGuid, NULL, &Size, Last)) &&
        Size == (wcslen(Name) + 1) * sizeof(CHAR16) && RtlEqualMemory(Last, Name, Size))
    {
        return;
    }
    GlobalSystemTable->RuntimeServices->SetVariable(LAST_VARIABLE, &PawGuid, VARIABLE_FLAGS,
                                                    (wcslen(Name) + 1) * sizeof(CHAR16), (VOID*)Name);
}

/* From the title on, or all of it */
static
VOID
EraseQuestion(VOID)
{
    ULONG Top = (SystemCount > MANY_SYSTEMS) ? 0 : UefiPaintY(TITLE_Y - 50);

    UefiPaintErase(Top, MAXLONG);
}

/* Start another boot loader. Comes back only if that didn't work. */
static
VOID
StartSystem(
    _In_ const SYSTEM_ENTRY* System)
{
    EFI_BOOT_SERVICES* Boot = GlobalSystemTable->BootServices;
    EFI_DEVICE_PATH_PROTOCOL* Path = GetPath(System->Device);
    EFI_DEVICE_PATH_PROTOCOL* Partition;
    EFI_HANDLE Image = NULL;
    CHAR16 Text[MAX_NAME + 16];
    UINTN Size, OrderSize;
    ULONG Index;

    /* One of the names is "Start PawOS from the drive" */
    Text[0] = 0;
    if (!(System->Name[0] == L'S' && System->Name[4] == L't' && System->Name[5] == L' '))
        Append(Text, RTL_NUMBER_OF(Text), L"Starting ");
    Append(Text, RTL_NUMBER_OF(Text), System->Name);
    Append(Text, RTL_NUMBER_OF(Text), L"...");
    if (Painted)
    {
        EraseQuestion();
        UefiPaintCentered(UefiPaintY(TITLE_Y), UefiPaintSize(32), COLOR_OTHERS, Text);
    }
    else
    {
        Print(L"\r\n   ");
        Print(Text);
        Print(L"\r\n");
    }

    Partition = FindNode(Path, MEDIA_DEVICE_PATH, MEDIA_HARDDRIVE_DP, &Size);

    /*
     * Windows may keep its drive locked to exactly the way the firmware starts it
     * (BitLocker). So let the firmware do it, just this once.
     */
    if (SameName(System->Loader, WINDOWS_PATH) && Partition &&
        FindBootEntry(Partition, System->Loader, &OrderSize, &Index) &&
        !EFI_ERROR(GlobalSystemTable->RuntimeServices->SetVariable(L"BootNext", &VariableGuid, VARIABLE_FLAGS,
                                                                   sizeof(UINT16), &BootOrder[Index])))
    {
        GlobalSystemTable->RuntimeServices->ResetSystem(EfiResetCold, EFI_SUCCESS, 0, NULL);
    }

    if (Size <= MAX_PATH_BYTES - MAX_LOADER * sizeof(CHAR16) - 2 * sizeof(*Path))
    {
        RtlCopyMemory(PathBuffer, Path, Size);
        AppendLoader(PathBuffer + Size, System->Loader);
        if (!EFI_ERROR(Boot->LoadImage(TRUE, GlobalImageHandle, (EFI_DEVICE_PATH_PROTOCOL*)PathBuffer, NULL, 0, &Image)))
        {
            Boot->SetWatchdogTimer(300, 0, 0, NULL);
            Boot->StartImage(Image, NULL, NULL);
            Boot->SetWatchdogTimer(0, 0, 0, NULL);
        }
    }

    if (Painted)
    {
        EraseQuestion();
        UefiPaintCentered(UefiPaintY(TITLE_Y), UefiPaintSize(32), COLOR_PROBLEM, L"It could not be started.");
    }
    else
    {
        PrintColored(EFI_LIGHTMAGENTA, L"   It could not be started.\r\n");
    }
    Boot->Stall(3000000);
}

/* Only drives that were needed so far have been looked at. Wake up the others. */
static
VOID
ConnectDrives(VOID)
{
    EFI_BOOT_SERVICES* Boot = GlobalSystemTable->BootServices;
    EFI_HANDLE* Handles;
    UINTN Count, i;

    if (EFI_ERROR(Boot->LocateHandleBuffer(AllHandles, NULL, NULL, &Count, &Handles)))
        return;
    for (i = 0; i < Count; ++i)
        Boot->ConnectController(Handles[i], NULL, NULL, TRUE);
    Boot->FreePool(Handles);
}

/* A partition of a drive that is built in, or at least isn't a stick */
static
BOOLEAN
IsFixedPartition(
    _In_ EFI_HANDLE Device)
{
    EFI_DEVICE_PATH_PROTOCOL* Path = GetPath(Device);
    EFI_BLOCK_IO_PROTOCOL* BlockIo;

    return Path && FindNode(Path, MEDIA_DEVICE_PATH, MEDIA_HARDDRIVE_DP, NULL) &&
           !EFI_ERROR(GlobalSystemTable->BootServices->HandleProtocol(Device, &BlockIoGuid, (VOID**)&BlockIo)) &&
           !BlockIo->Media->RemovableMedia;
}

/* A stick or another drive on USB. It belongs to no PC, so it leaves no notes in the firmware. */
static
BOOLEAN
IsUsbPartition(
    _In_ EFI_HANDLE Device)
{
    EFI_DEVICE_PATH_PROTOCOL* Path = GetPath(Device);

    return Path && FindNode(Path, MEDIA_DEVICE_PATH, MEDIA_HARDDRIVE_DP, NULL) &&
           (FindNode(Path, MESSAGING_DEVICE_PATH, MSG_USB_DP, NULL) ||
            FindNode(Path, MESSAGING_DEVICE_PATH, MSG_USB_WWID_DP, NULL));
}

/* The line under the question. Seconds is 0 when nothing starts by itself. */
static
VOID
PaintHint(
    _In_ ULONG Seconds)
{
    ULONG Up = (SystemCount > MANY_SYSTEMS) ? 300 : 0;
    ULONG Y = UefiPaintY(FIRST_Y + SystemCount * LINE_HEIGHT + 24 - Up);
    CHAR16 Text[96] = L"Arrow keys and Enter, or press a number.";
    CHAR16 Digits[] = L"10";

    if (Seconds)
    {
        Append(Text, RTL_NUMBER_OF(Text), L" Starts by itself in ");
        if (Seconds < 10)
        {
            Digits[0] = L'0' + (CHAR16)Seconds;
            Digits[1] = 0;
        }
        Append(Text, RTL_NUMBER_OF(Text), Digits);
        Append(Text, RTL_NUMBER_OF(Text), (Seconds == 1) ? L" second." : L" seconds.");
    }
    UefiPaintErase(Y - UefiPaintSize(20), UefiPaintSize(40));
    UefiPaintCentered(Y, UefiPaintSize(25), COLOR_OTHERS, Text);
}

static
VOID
PaintMenu(
    _In_ ULONG Selected,
    _In_ BOOLEAN FromMedium,
    _In_ BOOLEAN All)
{
    static ULONG Before;
    CHAR16 Number[] = L"1";
    ULONG Up = (SystemCount > MANY_SYSTEMS) ? 300 : 0;
    ULONG Width = 0, Left, Center, Depth, Y, i;

    for (i = 0; i < SystemCount; ++i)
        Width = max(Width, UefiPaintText(0, 0, UefiPaintSize(32), 0, Systems[i].Name));
    Width += UefiPaintSize(44);
    VidFbGetDisplaySize(&Center, &Y, &Depth);
    Center /= 2;
    Left = Center - min(Width / 2, Center - UefiPaintSize(60));

    if (All)
    {
        EraseQuestion();
        if (!Up)
            UefiPaintPaw(0);
        UefiPaintCentered(UefiPaintY(TITLE_Y - Up), UefiPaintSize(44), COLOR_TITLE,
                          FromMedium ? L"PawOS is installed already" : L"What should this PC start?");
    }
    for (i = 0; i < SystemCount; ++i)
    {
        if (!All && i != Selected && i != Before)
            continue;
        Y = UefiPaintY(FIRST_Y + i * LINE_HEIGHT - Up);
        Number[0] = L'1' + (CHAR16)i;
        UefiPaintErase(Y - UefiPaintSize(LINE_HEIGHT / 2), UefiPaintSize(LINE_HEIGHT));
        if (i == Selected)
            UefiPaintMark(Left - UefiPaintSize(36), Y, UefiPaintSize(28), COLOR_CHOSEN);
        UefiPaintText(Left, Y, UefiPaintSize(32), (i == Selected) ? COLOR_CHOSEN : COLOR_HINT, Number);
        UefiPaintText(Left + UefiPaintSize(44), Y, UefiPaintSize(32),
                      (i == Selected) ? COLOR_CHOSEN : COLOR_OTHERS, Systems[i].Name);
    }
    Before = Selected;
}

static
VOID
DrawMenu(
    _In_ ULONG Selected,
    _In_ BOOLEAN FromMedium)
{
    CHAR16 Number[] = L"  1  ";
    ULONG i;

    if (Painted)
    {
        PaintMenu(Selected, FromMedium, FALSE);
        return;
    }

    GlobalSystemTable->ConOut->SetCursorPosition(GlobalSystemTable->ConOut, 0, 0);
    PrintColored(EFI_LIGHTCYAN, FromMedium ? L"\r\n   PawOS is installed already\r\n\r\n"
                                           : L"\r\n   What should this PC start?\r\n\r\n");
    for (i = 0; i < SystemCount; ++i)
    {
        Number[2] = L'1' + (CHAR16)i;
        Print(L"  ");
        GlobalSystemTable->ConOut->SetAttribute(GlobalSystemTable->ConOut,
                                                i == Selected ? EFI_WHITE | EFI_BACKGROUND_MAGENTA : EFI_LIGHTGRAY);
        Print(Number);
        Print(Systems[i].Name);
        Print(L"  ");
        GlobalSystemTable->ConOut->SetAttribute(GlobalSystemTable->ConOut, EFI_LIGHTGRAY);
        Print(L"\r\n");
    }
    Print(L"\r\n   Arrow keys and Enter, or press a number.\r\n");
}

/* Returns the number of the chosen system */
static
ULONG
ChooseSystem(
    _In_ ULONG Selected,
    _In_ BOOLEAN FromMedium)
{
    EFI_SIMPLE_TEXT_INPUT_PROTOCOL* Keyboard = GlobalSystemTable->ConIn;
    CHAR16 Text[] = L"\r   Starts by itself in 10 seconds. ";
    ULONG Waits = WAIT_SECONDS * 100; /* 1/100 second */
    BOOLEAN Counting = TRUE;
    EFI_INPUT_KEY Key;

    if (Painted)
    {
        PaintMenu(Selected, FromMedium, TRUE);
    }
    else
    {
        GlobalSystemTable->ConOut->SetAttribute(GlobalSystemTable->ConOut, EFI_LIGHTGRAY);
        GlobalSystemTable->ConOut->ClearScreen(GlobalSystemTable->ConOut);
        GlobalSystemTable->ConOut->EnableCursor(GlobalSystemTable->ConOut, FALSE);
        DrawMenu(Selected, FromMedium);
    }

    /* Forget keys from before the question */
    while (!EFI_ERROR(Keyboard->ReadKeyStroke(Keyboard, &Key)))
        NOTHING;

    for (;;)
    {
        if (Counting && Waits % 100 == 0)
        {
            if (Waits == 0)
                return Selected;
            if (Painted)
            {
                PaintHint(Waits / 100);
            }
            else
            {
                Text[24] = (Waits >= 1000) ? L'1' : L' ';
                Text[25] = L'0' + (CHAR16)((Waits / 100) % 10);
                Print(Text);
            }
        }

        if (!EFI_ERROR(Keyboard->ReadKeyStroke(Keyboard, &Key)))
        {
            if (Key.UnicodeChar == L'\r')
                return Selected;
            if (Key.UnicodeChar >= L'1' && Key.UnicodeChar < L'1' + SystemCount)
                return Key.UnicodeChar - L'1';
            if (Key.ScanCode == SCAN_UP)
                Selected = (Selected + SystemCount - 1) % SystemCount;
            else if (Key.ScanCode == SCAN_DOWN)
                Selected = (Selected + 1) % SystemCount;

            /* Somebody is there, so there is no hurry */
            if (Counting)
            {
                Counting = FALSE;
                if (Painted)
                    PaintHint(0);
                else
                    Print(L"\r                                       ");
            }
            DrawMenu(Selected, FromMedium);
            continue;
        }

        GlobalSystemTable->BootServices->Stall(10000);
        if (Painted && SystemCount <= MANY_SYSTEMS)
            UefiPaintWaiting();
        if (Counting)
            --Waits;
    }
}

VOID
UefiChooseSystem(VOID)
{
    EFI_BOOT_SERVICES* Boot = GlobalSystemTable->BootServices;
    EFI_LOADED_IMAGE_PROTOCOL* OurImage;
    EFI_HANDLE* Handles;
    CHAR16 Last[MAX_NAME + 1];
    BOOLEAN Installed;
    UINT8 Asked = 1;
    UINTN HandleCount, Size, i;
    ULONG Selected;

    if (EFI_ERROR(Boot->HandleProtocol(GlobalImageHandle, &ImageGuid, (VOID**)&OurImage)))
        return;
    Installed = HasFile(OurImage->DeviceHandle, NOTE_PATH);

    /* Started by the install medium, which has asked already */
    Size = sizeof(Asked);
    if (Installed &&
        !EFI_ERROR(GlobalSystemTable->RuntimeServices->GetVariable(ASKED_VARIABLE, &PawGuid, NULL, &Size, &Asked)))
    {
        GlobalSystemTable->RuntimeServices->SetVariable(ASKED_VARIABLE, &PawGuid, EFI_VARIABLE_BOOTSERVICE_ACCESS, 0, NULL);
        UefiSystemChosen = TRUE;
        return;
    }

    /* PawOS on a stick is a guest on this PC. Somebody has just picked the stick,
     * so there is nothing to ask, and the PC's own systems are none of its business. */
    if (Installed && IsUsbPartition(OurImage->DeviceHandle))
        return;

    ConnectDrives();
    if (EFI_ERROR(Boot->LocateHandleBuffer(ByProtocol, &FileSystemGuid, NULL, &HandleCount, &Handles)))
        return;

    /* "We" are always in the list: PawOS on the drive, or what is on the install medium */
    SystemCount = 0;
    if (Installed)
        AddSystem(OurImage->DeviceHandle, L"PawOS", NULL, LOADER_PATH);
    for (i = 0; i < HandleCount; ++i)
    {
        if (Handles[i] == OurImage->DeviceHandle)
            continue;
        if (IsUsbPartition(Handles[i]) && HasFile(Handles[i], NOTE_PATH))
        {
            /* Setup has just put PawOS on it, or it is plugged in together with the install stick */
            if (!Installed && HasFile(Handles[i], LOADER_PATH))
                AddSystem(Handles[i], L"Start PawOS from the other USB stick", NULL, LOADER_PATH);
            continue;
        }
        if (!IsFixedPartition(Handles[i]))
            continue;
        if (!HasFile(Handles[i], NOTE_PATH))
        {
            if (Installed)
                FindOtherSystems(Handles[i]);
        }
        else if (HasFile(Handles[i], LOADER_PATH))
        {
            AddSystem(Handles[i], Installed ? L"The other PawOS" : L"Start PawOS from the drive", NULL, LOADER_PATH);
        }
    }
    Boot->FreePool(Handles);

    if (SystemCount == 0 || (Installed && SystemCount == 1))
        return;
    if (!Installed)
        AddSystem(OurImage->DeviceHandle, L"Use the install stick or disc", NULL, LOADER_PATH);

    Painted = (UefiInitializeVideo() == EFI_SUCCESS) && UefiPaintOpenFont();

    for (;;)
    {
        /* Suggest what was started last time */
        Selected = 0;
        Size = sizeof(Last) - sizeof(CHAR16);
        RtlZeroMemory(Last, sizeof(Last));
        if (Installed &&
            !EFI_ERROR(GlobalSystemTable->RuntimeServices->GetVariable(LAST_VARIABLE, &PawGuid, NULL, &Size, Last)))
        {
            for (i = 0; i < SystemCount; ++i)
            {
                if (SameName(Last, Systems[i].Name))
                {
                    Selected = (ULONG)i;
                    break;
                }
            }
        }

        Selected = ChooseSystem(Selected, !Installed);
        if (!Painted)
            Print(L"\r\n");

        if (Systems[Selected].Device == OurImage->DeviceHandle)
        {
            UefiSystemChosen = Installed;
            if (Installed)
                RememberStart(Systems[Selected].Name);
            if (Painted)
            {
                /* The paw stays and fills up */
                EraseQuestion();
                UefiPaintCloseFont();
            }
            return;
        }

        if (Installed)
        {
            RememberStart(Systems[Selected].Name);
        }
        else
        {
            if (!IsUsbPartition(Systems[Selected].Device))
            {
                PutFirstInBootOrder(FindNode(GetPath(Systems[Selected].Device), MEDIA_DEVICE_PATH, MEDIA_HARDDRIVE_DP, NULL));
                /* It has just been asked for, or Setup isn't finished yet */
                RememberStart(L"PawOS");
            }
            Asked = 1;
            GlobalSystemTable->RuntimeServices->SetVariable(ASKED_VARIABLE, &PawGuid, EFI_VARIABLE_BOOTSERVICE_ACCESS,
                                                            sizeof(Asked), &Asked);
        }
        StartSystem(&Systems[Selected]);
    }
}
