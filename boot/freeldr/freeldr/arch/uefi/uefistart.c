/*
 * PROJECT:     FreeLoader UEFI Support
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Start the PawOS on this PC's drive from the install stick or disc
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * Beside another system, Setup gives PawOS an EFI system partition of its own
 * and leaves the other one, and what the PC starts by default, as they are.
 * Most firmware does not find that second partition by itself. So when the PC
 * is started from the install medium, offer the PawOS on the drive first, and
 * add it to the END of the firmware's boot menu once it is chosen.
 *
 * This runs before anything else of FreeLoader, as that takes all free memory.
 */

#include <uefildr.h>

extern EFI_SYSTEM_TABLE* GlobalSystemTable;
extern EFI_HANDLE GlobalImageHandle;

/* See the UEFI specification, "Simple File System Protocol" and "File Protocol" */
typedef struct _PAW_EFI_FILE PAW_EFI_FILE;
struct _PAW_EFI_FILE
{
    UINT64 Revision;
    EFI_STATUS (EFIAPI *Open)(PAW_EFI_FILE*, PAW_EFI_FILE**, CHAR16*, UINT64 Mode, UINT64 Attributes);
    EFI_STATUS (EFIAPI *Close)(PAW_EFI_FILE*);
};

typedef struct _PAW_EFI_FILE_SYSTEM PAW_EFI_FILE_SYSTEM;
struct _PAW_EFI_FILE_SYSTEM
{
    UINT64 Revision;
    EFI_STATUS (EFIAPI *OpenVolume)(PAW_EFI_FILE_SYSTEM*, PAW_EFI_FILE**);
};

#define PAW_FILE_MODE_READ  1ULL

#if defined(_M_AMD64)
#define LOADER_PATH L"\\EFI\\BOOT\\bootx64.efi"
#elif defined(_M_ARM64)
#define LOADER_PATH L"\\EFI\\BOOT\\bootaa64.efi"
#elif defined(_M_ARM)
#define LOADER_PATH L"\\EFI\\BOOT\\bootarm.efi"
#else
#define LOADER_PATH L"\\EFI\\BOOT\\bootia32.efi"
#endif
#define NOTE_PATH   L"\\PawOS.txt" /* Written by Setup, see InstallEfiBootManager() */

#define MAX_FOUND       9
#define WAIT_SECONDS    10
#define MAX_PATH_BYTES  512

static EFI_GUID FileSystemGuid = { 0x964e5b22, 0x6459, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
static EFI_GUID DevicePathGuid = { 0x09576e91, 0x6d3f, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
static EFI_GUID ImageGuid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
static EFI_GUID VariableGuid = { 0x8be4df61, 0x93ca, 0x11d2, { 0xaa, 0x0d, 0x00, 0xe0, 0x98, 0x03, 0x2b, 0x8c } };

static const CHAR16 LoaderPath[] = LOADER_PATH;
static const CHAR16 EntryName[] = L"PawOS";

/* The stack is small, and nothing here runs twice at a time */
static UINT8 PathBuffer[MAX_PATH_BYTES];
static UINT8 Option[1024], OtherOption[1024];
static UINT16 BootOrder[256];

#define NODE_LENGTH(Node)   ((Node)->Length[0] | ((Node)->Length[1] << 8))

static
VOID
Print(
    _In_ PCWSTR Text)
{
    GlobalSystemTable->ConOut->OutputString(GlobalSystemTable->ConOut, (CHAR16*)Text);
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
BOOLEAN
HasFile(
    _In_ EFI_HANDLE Device,
    _In_ PCWSTR Name)
{
    PAW_EFI_FILE_SYSTEM* FileSystem;
    PAW_EFI_FILE *Root, *File;
    BOOLEAN Found;

    if (EFI_ERROR(GlobalSystemTable->BootServices->HandleProtocol(Device, &FileSystemGuid, (VOID**)&FileSystem)) ||
        EFI_ERROR(FileSystem->OpenVolume(FileSystem, &Root)))
    {
        return FALSE;
    }
    Found = !EFI_ERROR(Root->Open(Root, &File, (CHAR16*)Name, PAW_FILE_MODE_READ, 0));
    if (Found)
        File->Close(File);
    Root->Close(Root);
    return Found;
}

/* Add the nodes for our loader's file and the end of the path. Returns their size. */
static
UINTN
AppendLoader(
    _Out_ UINT8* Buffer)
{
    EFI_DEVICE_PATH_PROTOCOL* Node = (EFI_DEVICE_PATH_PROTOCOL*)Buffer;
    UINTN Length = sizeof(*Node) + sizeof(LoaderPath);

    Node->Type = MEDIA_DEVICE_PATH;
    Node->SubType = MEDIA_FILEPATH_DP;
    Node->Length[0] = (UINT8)Length;
    Node->Length[1] = (UINT8)(Length >> 8);
    RtlCopyMemory(Node + 1, LoaderPath, sizeof(LoaderPath));

    Node = (EFI_DEVICE_PATH_PROTOCOL*)(Buffer + Length);
    Node->Type = END_DEVICE_PATH_TYPE;
    Node->SubType = END_ENTIRE_DEVICE_PATH_SUBTYPE;
    Node->Length[0] = sizeof(*Node);
    Node->Length[1] = 0;
    return Length + sizeof(*Node);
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

/* Put PawOS into the firmware's boot menu, after everything that is there already */
static
VOID
AddToBootMenu(
    _In_ EFI_DEVICE_PATH_PROTOCOL* Partition)
{
    EFI_RUNTIME_SERVICES* Runtime = GlobalSystemTable->RuntimeServices;
    const UINTN Header = sizeof(UINT32) + sizeof(UINT16);
    const UINT32 VariableFlags = EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS;
    UINTN PartitionLength = NODE_LENGTH(Partition);
    UINTN Size, OrderSize, PathLength;
    CHAR16 Name[9];
    EFI_STATUS Status;
    ULONG Number, i;

    if (PartitionLength > 128)
        return;

    /* Attributes, length of the path, name, path */
    PathLength = PartitionLength + AppendLoader(Option + Header + sizeof(EntryName) + PartitionLength);
    RtlCopyMemory(Option + Header, EntryName, sizeof(EntryName));
    RtlCopyMemory(Option + Header + sizeof(EntryName), Partition, PartitionLength);
    *(UINT32*)Option = LOAD_OPTION_ACTIVE;
    *(UINT16*)(Option + sizeof(UINT32)) = (UINT16)PathLength;

    OrderSize = sizeof(BootOrder) - sizeof(UINT16);
    Status = Runtime->GetVariable(L"BootOrder", &VariableGuid, NULL, &OrderSize, BootOrder);
    if (Status == EFI_NOT_FOUND)
        OrderSize = 0;
    else if (EFI_ERROR(Status))
        return;

    /* Is it there already? */
    for (i = 0; i < OrderSize / sizeof(UINT16); ++i)
    {
        EntryVariableName(Name, BootOrder[i]);
        Size = sizeof(OtherOption);
        if (!EFI_ERROR(Runtime->GetVariable(Name, &VariableGuid, NULL, &Size, OtherOption)) &&
            Size >= Header + sizeof(EntryName) + PartitionLength &&
            RtlEqualMemory(OtherOption + Header, Option + Header, sizeof(EntryName) + PartitionLength))
        {
            return;
        }
    }

    /* Take the first number that nobody uses */
    for (Number = 0; Number < 0x1000; ++Number)
    {
        EntryVariableName(Name, Number);
        Size = sizeof(OtherOption);
        if (Runtime->GetVariable(Name, &VariableGuid, NULL, &Size, OtherOption) == EFI_NOT_FOUND)
            break;
    }
    if (Number == 0x1000)
        return;

    Size = Header + sizeof(EntryName) + PathLength;
    if (EFI_ERROR(Runtime->SetVariable(Name, &VariableGuid, VariableFlags, Size, Option)))
        return;

    BootOrder[OrderSize / sizeof(UINT16)] = (UINT16)Number;
    Status = Runtime->SetVariable(L"BootOrder", &VariableGuid, VariableFlags, OrderSize + sizeof(UINT16), BootOrder);
    if (EFI_ERROR(Status))
    {
        /* Leave nothing half done */
        Runtime->SetVariable(Name, &VariableGuid, VariableFlags, 0, NULL);
        return;
    }

    Print(L"PawOS is now in this PC's boot menu, after the other systems.\r\n");
}

static
VOID
StartFrom(
    _In_ EFI_HANDLE Device)
{
    EFI_DEVICE_PATH_PROTOCOL* Path = GetPath(Device);
    EFI_DEVICE_PATH_PROTOCOL* Partition;
    EFI_HANDLE Image = NULL;
    EFI_STATUS Status;
    UINTN Size;

    Partition = FindNode(Path, MEDIA_DEVICE_PATH, MEDIA_HARDDRIVE_DP, &Size);
    if (Size > MAX_PATH_BYTES - 128)
        return;

    AddToBootMenu(Partition);

    RtlCopyMemory(PathBuffer, Path, Size);
    AppendLoader(PathBuffer + Size);
    Status = GlobalSystemTable->BootServices->LoadImage(FALSE,
                                                        GlobalImageHandle,
                                                        (EFI_DEVICE_PATH_PROTOCOL*)PathBuffer,
                                                        NULL,
                                                        0,
                                                        &Image);
    if (!EFI_ERROR(Status))
        GlobalSystemTable->BootServices->StartImage(Image, NULL, NULL);

    Print(L"PawOS on the drive could not be started.\r\n");
    GlobalSystemTable->BootServices->Stall(3000000);
}

VOID
UefiStartInstalledSystem(VOID)
{
    EFI_BOOT_SERVICES* Boot = GlobalSystemTable->BootServices;
    EFI_LOADED_IMAGE_PROTOCOL* OurImage;
    EFI_HANDLE Found[MAX_FOUND];
    EFI_HANDLE* Handles;
    EFI_DEVICE_PATH_PROTOCOL* Path;
    EFI_INPUT_KEY Key;
    UINTN HandleCount, i;
    ULONG Count = 0, Choice = 0, Tenths;
    CHAR16 Text[8];

    /* An installed PawOS just starts */
    if (EFI_ERROR(Boot->HandleProtocol(GlobalImageHandle, &ImageGuid, (VOID**)&OurImage)) ||
        HasFile(OurImage->DeviceHandle, NOTE_PATH))
    {
        return;
    }

    if (EFI_ERROR(Boot->LocateHandleBuffer(ByProtocol, &FileSystemGuid, NULL, &HandleCount, &Handles)))
        return;
    for (i = 0; i < HandleCount && Count < MAX_FOUND; ++i)
    {
        if (Handles[i] == OurImage->DeviceHandle)
            continue;
        Path = GetPath(Handles[i]);
        if (Path && FindNode(Path, MEDIA_DEVICE_PATH, MEDIA_HARDDRIVE_DP, NULL) &&
            HasFile(Handles[i], NOTE_PATH) && HasFile(Handles[i], LoaderPath))
        {
            Found[Count++] = Handles[i];
        }
    }
    Boot->FreePool(Handles);
    if (Count == 0)
        return;

    GlobalSystemTable->ConOut->ClearScreen(GlobalSystemTable->ConOut);
    Print(L"\r\nPawOS is installed on this PC.\r\n\r\n");
    if (Count > 1)
        Print(L"There is more than one: press 1, 2 and so on to choose which one starts.\r\n");
    Print(L"It starts by itself in a moment.\r\n"
          L"Press any other key to use the install stick or disc instead.\r\n\r\n");

    /* Forget keys from before the question */
    while (!EFI_ERROR(GlobalSystemTable->ConIn->ReadKeyStroke(GlobalSystemTable->ConIn, &Key)))
        NOTHING;

    for (Tenths = WAIT_SECONDS * 10; Tenths > 0; --Tenths)
    {
        if (Tenths % 10 == 0)
        {
            Text[0] = L'\r';
            Text[1] = (Tenths >= 100) ? L'1' : L' ';
            Text[2] = L'0' + (CHAR16)((Tenths / 10) % 10);
            Text[3] = L' ';
            Text[4] = 0;
            Print(Text);
        }
        if (!EFI_ERROR(GlobalSystemTable->ConIn->ReadKeyStroke(GlobalSystemTable->ConIn, &Key)))
        {
            if (Key.UnicodeChar == L'\r')
                break;
            if (Count > 1 && Key.UnicodeChar >= L'1' && Key.UnicodeChar < L'1' + Count)
            {
                Choice = Key.UnicodeChar - L'1';
                break;
            }
            Print(L"\r\n");
            return;
        }
        Boot->Stall(100000);
    }

    Print(L"\r\nStarting PawOS...\r\n");
    StartFrom(Found[Choice]);
}
