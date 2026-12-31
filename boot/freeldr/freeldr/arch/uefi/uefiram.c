/*
 * PROJECT:     FreeLoader UEFI Support
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Start from the picture of a drive that is held in memory
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The picture is one FAT32 volume without a partition table, with PawOS on it.
 * PawOS then uses that memory as its drive. Two ways lead here, and neither of
 * them writes to a drive of this PC:
 *  - over the network: iPXE hands us the image as a file called pawos.img
 *  - from a file on the partition we were started from (another system's boot
 *    menu can do that):  chainloader .../uefildr.efi rdfile=/path/to/pawos.img
 */

#include <uefildr.h>

#include <debug.h>
DBG_DEFAULT_CHANNEL(DISK);

extern EFI_SYSTEM_TABLE* GlobalSystemTable;
extern EFI_HANDLE GlobalImageHandle;

#define NET_IMAGE_NAME  L"pawos.img"
#define READ_CHUNK      (8 * 1024 * 1024)

static CHAR ImagePath[MAX_PATH];

/* See the UEFI specification, "Simple File System Protocol" and "File Protocol" */
typedef struct _RAM_EFI_FILE RAM_EFI_FILE;
struct _RAM_EFI_FILE
{
    UINT64 Revision;
    EFI_STATUS (EFIAPI *Open)(RAM_EFI_FILE*, RAM_EFI_FILE**, CHAR16*, UINT64 Mode, UINT64 Attributes);
    EFI_STATUS (EFIAPI *Close)(RAM_EFI_FILE*);
    EFI_STATUS (EFIAPI *Delete)(RAM_EFI_FILE*);
    EFI_STATUS (EFIAPI *Read)(RAM_EFI_FILE*, UINTN*, VOID*);
    EFI_STATUS (EFIAPI *Write)(RAM_EFI_FILE*, UINTN*, VOID*);
    EFI_STATUS (EFIAPI *GetPosition)(RAM_EFI_FILE*, UINT64*);
    EFI_STATUS (EFIAPI *SetPosition)(RAM_EFI_FILE*, UINT64);
    /* The rest is not needed here */
};

typedef struct _RAM_EFI_FILE_SYSTEM RAM_EFI_FILE_SYSTEM;
struct _RAM_EFI_FILE_SYSTEM
{
    UINT64 Revision;
    EFI_STATUS (EFIAPI *OpenVolume)(RAM_EFI_FILE_SYSTEM*, RAM_EFI_FILE**);
};

#define RAM_FILE_MODE_READ  1ULL

/* TRUE if this start is to run from memory. Called before anything else. */
BOOLEAN
UefiRamStartRequested(
    _In_ PCSTR CmdLine)
{
    static EFI_GUID ImageGuid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    static EFI_GUID FileSystemGuid = { 0x964e5b22, 0x6459, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
    EFI_BOOT_SERVICES* Boot = GlobalSystemTable->BootServices;
    EFI_LOADED_IMAGE_PROTOCOL* OurImage;
    RAM_EFI_FILE_SYSTEM* FileSystem;
    RAM_EFI_FILE *Root, *File;
    EFI_PHYSICAL_ADDRESS Base = 0x1FFFFFFFFULL; /* The loader reaches the first 8 GB */
    UINT64 Size = 0, Done = 0;
    EFI_STATUS Status;
    UINTN Chunk;
    PCSTR Path;

    Path = strstr(CmdLine, "rdfile=");
    if (Path)
    {
        Path += sizeof("rdfile=") - sizeof(ANSI_NULL);
        RtlStringCbCopyNA(ImagePath, sizeof(ImagePath), Path, strcspn(Path, " \t"));
        return (*ImagePath != ANSI_NULL);
    }

    if (EFI_ERROR(Boot->HandleProtocol(GlobalImageHandle, &ImageGuid, (VOID**)&OurImage)) ||
        EFI_ERROR(Boot->HandleProtocol(OurImage->DeviceHandle, &FileSystemGuid, (VOID**)&FileSystem)) ||
        EFI_ERROR(FileSystem->OpenVolume(FileSystem, &Root)))
    {
        return FALSE;
    }

    Status = Root->Open(Root, &File, NET_IMAGE_NAME, RAM_FILE_MODE_READ, 0);
    Root->Close(Root);
    if (EFI_ERROR(Status))
        return FALSE;

    /* The position at the end of the file is its size */
    if (!EFI_ERROR(File->SetPosition(File, ~0ULL)))
        File->GetPosition(File, &Size);

    if (Size != 0 && Size < 0xFFFFF000ULL &&
        !EFI_ERROR(File->SetPosition(File, 0)) &&
        !EFI_ERROR(Boot->AllocatePages(AllocateMaxAddress, EfiBootServicesData,
                                       (UINTN)((Size + EFI_PAGE_SIZE - 1) / EFI_PAGE_SIZE), &Base)))
    {
        while (Done < Size)
        {
            Chunk = (UINTN)min(Size - Done, READ_CHUNK);
            if (EFI_ERROR(File->Read(File, &Chunk, (VOID*)(ULONG_PTR)(Base + Done))) || Chunk == 0)
                break;
            Done += Chunk;
        }
        if (Done == Size)
        {
            gInitRamDiskBase = (PVOID)(ULONG_PTR)Base;
            gInitRamDiskSize = (ULONG)Size;
        }
    }
    File->Close(File);

    return (gInitRamDiskBase != NULL);
}

/* Read the image given with rdfile= from the partition at BootPath into memory */
static
BOOLEAN
UefiLoadRamImage(
    _In_ PCSTR BootPath)
{
    FILEINFORMATION Information;
    LARGE_INTEGER Position;
    ULONG FileId, Chunk, Count, Size, Done;
    PUCHAR Base;

    if (FsOpenFile(ImagePath, BootPath, OpenReadOnly, &FileId) != ESUCCESS)
        return FALSE;

    if (ArcGetFileInformation(FileId, &Information) != ESUCCESS ||
        Information.EndingAddress.HighPart != 0 ||
        Information.EndingAddress.LowPart == 0)
    {
        ArcClose(FileId);
        return FALSE;
    }
    Size = Information.EndingAddress.LowPart;

    /* Below 8 GB if it fits there in one piece, otherwise wherever it does */
    Base = MmAllocateUnmappedMemoryBelowAddress(Size, 0x200000000ULL, LoaderXIPRom);
    if (!Base)
        Base = MmAllocateUnmappedMemoryBelowAddress(Size, ~0ULL, LoaderXIPRom);
    if (!Base)
    {
        ArcClose(FileId);
        return FALSE;
    }

    UiDrawProgressBarCenter("Reading PawOS into memory...");
    Position.QuadPart = 0;
    ArcSeek(FileId, &Position, SeekAbsolute);
    for (Done = 0; Done < Size; Done += Chunk)
    {
        Chunk = min(Size - Done, READ_CHUNK);
        if (ArcRead(FileId, Base + Done, Chunk, &Count) != ESUCCESS || Count != Chunk)
        {
            ArcClose(FileId);
            return FALSE;
        }
        UiUpdateProgressBar((ULONG)(((ULONGLONG)Done + Chunk) * 100 / Size), NULL);
    }
    ArcClose(FileId);

    gInitRamDiskBase = Base;
    gInitRamDiskSize = Size;
    return TRUE;
}

/*
 * The image becomes a drive in memory as soon as one of these entries is started,
 * see RamDiskInitialize(). Until then there is nothing to read a freeldr.ini from.
 */
static CHAR RamIni[] =
    "[FREELOADER]\r\n"
    "DefaultOS=Ram\r\n"
    "TimeOut=5\r\n"
    "[Display]\r\n"
    "TitleText=PawOS from memory\r\n"
    "MinimalUI=Yes\r\n"
    "[Operating Systems]\r\n"
    "Ram=\"PawOS from memory\"\r\n"
    "Screen=\"PawOS from memory, showing every step on the screen\"\r\n"
    "OneCore=\"PawOS from memory with one processor core\"\r\n"
    "Com=\"PawOS from memory, telling the serial port (for testing)\"\r\n"
    "[Ram]\r\n"
    "BootType=Windows2003\r\n"
    "SystemPath=ramdisk(0)\\reactos\r\n"
    "Options=/FASTDETECT /MININT /HDBOOT /SOS /DEBUG /DEBUGPORT=FILE:\\SystemRoot\\debug.log /RDPATH=\r\n"
    "[Screen]\r\n"
    "BootType=Windows2003\r\n"
    "SystemPath=ramdisk(0)\\reactos\r\n"
    "Options=/FASTDETECT /MININT /HDBOOT /SOS /DEBUG /DEBUGPORT=SCREEN /RDPATH=\r\n"
    "[OneCore]\r\n"
    "BootType=Windows2003\r\n"
    "SystemPath=ramdisk(0)\\reactos\r\n"
    "Options=/FASTDETECT /MININT /HDBOOT /SOS /NUMPROC=1 /DEBUG /DEBUGPORT=FILE:\\SystemRoot\\debug.log /RDPATH=\r\n"
    "[Com]\r\n"
    "BootType=Windows2003\r\n"
    "SystemPath=ramdisk(0)\\reactos\r\n"
    "Options=/FASTDETECT /MININT /HDBOOT /SOS /DEBUG /DEBUGPORT=COM1 /BAUDRATE=115200 /RDPATH=\r\n";

BOOLEAN
UefiParseRamIni(VOID)
{
    return IniParseFile(RamIni, sizeof(RamIni) - 1);
}

/* Make the image in memory the device we start from */
BOOLEAN
UefiStartFromRam(
    _Inout_updates_bytes_(PathSize) PSTR BootPath,
    _In_ SIZE_T PathSize)
{
    if (gInitRamDiskBase)
    {
        /* It came over the network, before there was a memory manager.
         * The kernel finds its RAM disk by this type, see IopStartRamdisk(). */
        MmMarkPagesInLookupTable(PageLookupTableAddress,
                                 (PFN_NUMBER)((ULONG_PTR)gInitRamDiskBase >> MM_PAGE_SHIFT),
                                 (PFN_COUNT)MM_SIZE_TO_PAGES(gInitRamDiskSize),
                                 LoaderXIPRom);
    }
    else if (!UefiLoadRamImage(BootPath))
    {
        UiMessageBoxCritical("The PawOS image could not be read into memory.");
        return FALSE;
    }

    RtlStringCbCopyA(BootPath, PathSize, "ramdisk(0)");
    return TRUE;
}
