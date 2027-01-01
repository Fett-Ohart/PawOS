/*
 * PROJECT:     FreeLoader UEFI Support
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Video output
 * COPYRIGHT:   Copyright 2022 Justin Miller <justinmiller100@gmail.com>
 */

#include <uefildr.h>
#include "../vidfb.h"
#include "uefipaint.h"

#include <debug.h>
DBG_DEFAULT_CHANNEL(UI);

/* GLOBALS ********************************************************************/

extern EFI_SYSTEM_TABLE* GlobalSystemTable;
extern EFI_HANDLE GlobalImageHandle;
EFI_GUID EfiGraphicsOutputProtocol = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
EFI_GUID AppleGraphInfoProtocol = APPLE_GRAPH_INFO_PROTOCOL_GUID;

ULONG_PTR VramAddress;
ULONG VramSize;
PCM_FRAMEBUF_DEVICE_DATA FrameBufferData = NULL;

#define LOWEST_SUPPORTED_RES 1

static EFI_GRAPHICS_OUTPUT_PROTOCOL* UefiBltOnlyGop = NULL;
static EFI_GRAPHICS_OUTPUT_BLT_PIXEL* UefiBltOnlyBuffer = NULL;
static UINTN UefiBltOnlyDelta = 0;
static UINT32 UefiBltOnlyWidth = 0;
static UINT32 UefiBltOnlyHeight = 0;
static BOOLEAN UefiBltOnlyMode = FALSE;
static BOOLEAN UefiBltOnlyErrorLogged = FALSE;
static EFI_GRAPHICS_OUTPUT_PROTOCOL* UefiGop = NULL;
static UINT32 UefiGopWidth = 0;
static UINT32 UefiGopHeight = 0;
static ULONG_PTR UefiRenderAddress = 0;
static UINT32 UefiRenderPixelsPerScanLine = 0;

/* FUNCTIONS ******************************************************************/

/* EFI 1.x */
#ifdef EFI_UGA_DRAW_PROTOCOL_GUID

/* NOTE: EFI UGA does not support any other format than 32-bit xRGB, and
 * no direct access to the underlying hardware framebuffer is offered */
C_ASSERT(sizeof(EFI_UGA_PIXEL) == sizeof(ULONG));

#endif /* EFI */

/* UEFI support, see efi/GraphicsOutput.h */
#ifdef EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID // __GRAPHICS_OUTPUT_H__

C_ASSERT(sizeof(EFI_GRAPHICS_OUTPUT_BLT_PIXEL) == sizeof(ULONG));

/**
 * @brief   Maps UEFI GOP pixel format to pixel masks.
 * @see     EFI_PIXEL_BITMASK
 **/
static EFI_PIXEL_BITMASK EfiPixelMasks[] =
{ /* Red,        Green,      Blue,       Reserved */
    {0x000000FF, 0x0000FF00, 0x00FF0000, 0xFF000000},   // PixelRedGreenBlueReserved8BitPerColor
    {0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000},   // PixelBlueGreenRedReserved8BitPerColor
    {0,          0,          0,          0}             // PixelBitMask, PixelBltOnly, ...
};

#endif /* UEFI */

static
VOID
UefiVideoConfigureFramebufferCache(VOID)
{
    EFI_STATUS Status;
    EFI_STATUS FallbackStatus;
    EFI_CPU_ARCH_PROTOCOL* CpuProtocol;
    EFI_GUID CpuProtocolGuid = EFI_CPU_ARCH_PROTOCOL_GUID;
    EFI_PHYSICAL_ADDRESS FramebufferBase;
    EFI_PHYSICAL_ADDRESS AttributeBase;
    UINT64 AttributeLength;
    UINT64 EndOffset;

    if ((VramAddress == 0) || (VramSize == 0) ||
        (GlobalSystemTable == NULL) || (GlobalSystemTable->BootServices == NULL))
    {
        return;
    }

    FramebufferBase = (EFI_PHYSICAL_ADDRESS)VramAddress;
    AttributeBase = FramebufferBase & ~((EFI_PHYSICAL_ADDRESS)EFI_PAGE_SIZE - 1);
    EndOffset = (FramebufferBase - AttributeBase) + VramSize;
    AttributeLength = (EndOffset + EFI_PAGE_SIZE - 1) & ~((UINT64)EFI_PAGE_SIZE - 1);

    Status = GlobalSystemTable->BootServices->LocateProtocol(&CpuProtocolGuid,
                                                             NULL,
                                                             (VOID**)&CpuProtocol);
    if (Status != EFI_SUCCESS)
        return;

    if (CpuProtocol->SetMemoryAttributes == NULL)
        return;

    Status = CpuProtocol->SetMemoryAttributes(CpuProtocol,
                                              AttributeBase,
                                              AttributeLength,
                                              EFI_MEMORY_WC);
    if ((Status == EFI_UNSUPPORTED) || (Status == EFI_ACCESS_DENIED))
    {
        FallbackStatus = CpuProtocol->SetMemoryAttributes(CpuProtocol,
                                                          AttributeBase,
                                                          AttributeLength,
                                                          EFI_MEMORY_WB);
        if (FallbackStatus == EFI_SUCCESS)
            Status = FallbackStatus;
    }

    if (Status == EFI_SUCCESS)
    {
        TRACE("UEFI framebuffer cache attributes set for %p/%lu\n",
              (PVOID)(ULONG_PTR)VramAddress,
              VramSize);
    }
}

static
VOID
UefiBltPixelFromTextBackground(
    _In_ UCHAR Attr,
    _Out_ EFI_GRAPHICS_OUTPUT_BLT_PIXEL* Pixel)
{
    UCHAR Color = (Attr >> 4) & 0x0F;
    UCHAR Intensity = ((Color & 0x08) == 0) ? 127 : 255;

    Pixel->Blue = (Color & 0x01) ? Intensity : 0;
    Pixel->Green = (Color & 0x02) ? Intensity : 0;
    Pixel->Red = (Color & 0x04) ? Intensity : 0;
    Pixel->Reserved = 0;
}

static
BOOLEAN
UefiVideoFastScrollUp(
    _In_ UCHAR Attr)
{
    EFI_STATUS Status;
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL FillPixel;
    ULONG CellWidth, CellHeight;
    UINTN CopyHeight;

    if (UefiGop == NULL)
        return FALSE;

    FbConsGetCellSize(&CellWidth, &CellHeight);
    if ((CellHeight == 0) || (CellHeight >= UefiGopHeight))
        return FALSE;

    CopyHeight = UefiGopHeight - CellHeight;
    Status = UefiGop->Blt(UefiGop,
                          NULL,
                          EfiBltVideoToVideo,
                          0,
                          CellHeight,
                          0,
                          0,
                          UefiGopWidth,
                          CopyHeight,
                          0);
    if (Status != EFI_SUCCESS)
        return FALSE;

    UefiBltPixelFromTextBackground(Attr, &FillPixel);
    Status = UefiGop->Blt(UefiGop,
                          &FillPixel,
                          EfiBltVideoFill,
                          0,
                          0,
                          0,
                          CopyHeight,
                          UefiGopWidth,
                          CellHeight,
                          0);
    if (Status != EFI_SUCCESS)
    {
        ERR("GOP scroll clear failed: %lu\n", Status);
    }

    FbConsScrollTextCache(Attr);

    return TRUE;
}

static
VOID
UefiBltOnlyReset(VOID)
{
    if (UefiBltOnlyBuffer != NULL)
    {
        GlobalSystemTable->BootServices->FreePool(UefiBltOnlyBuffer);
    }

    UefiBltOnlyGop = NULL;
    UefiBltOnlyBuffer = NULL;
    UefiBltOnlyDelta = 0;
    UefiBltOnlyWidth = 0;
    UefiBltOnlyHeight = 0;
    UefiBltOnlyMode = FALSE;
    UefiBltOnlyErrorLogged = FALSE;
}

static
VOID
UefiBltOnlyFlushRect(
    _In_ UINTN X,
    _In_ UINTN Y,
    _In_ UINTN Width,
    _In_ UINTN Height)
{
    EFI_STATUS Status;

    if (!UefiBltOnlyMode || !UefiBltOnlyGop || !UefiBltOnlyBuffer)
        return;

    if ((Width == 0) || (Height == 0) ||
        (X >= UefiBltOnlyWidth) || (Y >= UefiBltOnlyHeight))
    {
        return;
    }

    Width = min(Width, UefiBltOnlyWidth - X);
    Height = min(Height, UefiBltOnlyHeight - Y);

    Status = UefiBltOnlyGop->Blt(UefiBltOnlyGop,
                                 UefiBltOnlyBuffer,
                                 EfiBltBufferToVideo,
                                 X,
                                 Y,
                                 X,
                                 Y,
                                 Width,
                                 Height,
                                 UefiBltOnlyDelta);
    if ((Status != EFI_SUCCESS) && !UefiBltOnlyErrorLogged)
    {
        ERR("GOP PixelBltOnly flush failed: %lu\n", Status);
        UefiBltOnlyErrorLogged = TRUE;
    }
}

static
VOID
UefiBltOnlyFlush(VOID)
{
    UefiBltOnlyFlushRect(0, 0, UefiBltOnlyWidth, UefiBltOnlyHeight);
}

static
BOOLEAN
UefiBltOnlyFlushDirty(VOID)
{
    ULONG X, Y, Width, Height;

    if (!FbConsTakeDirtyRect(&X, &Y, &Width, &Height))
        return FALSE;

    UefiBltOnlyFlushRect(X, Y, Width, Height);
    return TRUE;
}

static
EFI_STATUS
UefiInitializeBltOnlyGop(
    _In_ EFI_GRAPHICS_OUTPUT_PROTOCOL* Gop)
{
    EFI_STATUS Status;
    UINT32 Width, Height;
    ULONGLONG BufferSize;

    Width = Gop->Mode->Info->HorizontalResolution;
    Height = Gop->Mode->Info->VerticalResolution;

    if ((Width == 0) || (Height == 0))
        return EFI_UNSUPPORTED;

    if (Width > MAXULONGLONG / Height / sizeof(EFI_GRAPHICS_OUTPUT_BLT_PIXEL))
        return EFI_OUT_OF_RESOURCES;

    BufferSize = (ULONGLONG)Width * Height * sizeof(EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
    if (BufferSize > MAXULONG)
    {
        ERR("GOP PixelBltOnly shadow framebuffer is too large: %llu\n", BufferSize);
        return EFI_OUT_OF_RESOURCES;
    }

    UefiBltOnlyReset();

    Status = GlobalSystemTable->BootServices->AllocatePool(EfiLoaderData,
                                                           (UINTN)BufferSize,
                                                           (VOID**)&UefiBltOnlyBuffer);
    if (Status != EFI_SUCCESS)
    {
        ERR("Failed to allocate GOP PixelBltOnly shadow framebuffer: %lu\n", Status);
        return Status;
    }

    RtlZeroMemory(UefiBltOnlyBuffer, (SIZE_T)BufferSize);

    /*
     * PixelBltOnly has no firmware-owned linear framebuffer. Render into a
     * shadow buffer using the EFI BLT pixel layout, and do not expose it as
     * VramAddress/FrameBufferData to ntoskrnl.
     */
    UefiBltOnlyGop = Gop;
    UefiBltOnlyDelta = Width * sizeof(EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
    UefiBltOnlyWidth = Width;
    UefiBltOnlyHeight = Height;
    UefiBltOnlyMode = TRUE;
    VramAddress = 0;
    VramSize = 0;
    FrameBufferData = NULL;

    if (!VidFbInitializeVideo(NULL,
                              (ULONG_PTR)UefiBltOnlyBuffer,
                              (ULONG)BufferSize,
                              Width,
                              Height,
                              Width,
                              RTL_BITS_OF(EFI_GRAPHICS_OUTPUT_BLT_PIXEL),
                              (PPIXEL_BITMASK)&EfiPixelMasks[PixelBlueGreenRedReserved8BitPerColor]))
    {
        ERR("Couldn't initialize GOP PixelBltOnly shadow framebuffer\n");
        UefiBltOnlyReset();
        return EFI_UNSUPPORTED;
    }

    TRACE("Using GOP PixelBltOnly shadow framebuffer: %ux%u, size %llu\n",
          Width,
          Height,
          BufferSize);
    UefiBltOnlyFlush();
    return EFI_SUCCESS;
}

/* PawOS: the mode that the firmware started in, usually the screen's own resolution */
static UINT32 FirmwareGopMode = 0;

static
EFI_STATUS
UefiUseGopMode(
    _In_ EFI_GRAPHICS_OUTPUT_PROTOCOL* gop)
{
    EFI_STATUS Status = EFI_SUCCESS;
    EFI_GRAPHICS_PIXEL_FORMAT PixelFormat;
    EFI_PIXEL_BITMASK* pPixelBitmask;
    ULONG BitsPerPixel;

    /* Physical format of the pixel */
    PixelFormat = gop->Mode->Info->PixelFormat;
    switch (PixelFormat)
    {
        case PixelRedGreenBlueReserved8BitPerColor:
        case PixelBlueGreenRedReserved8BitPerColor:
        {
            pPixelBitmask = &EfiPixelMasks[PixelFormat];
            BitsPerPixel = RTL_BITS_OF(EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
            break;
        }

        case PixelBitMask:
        {
            /*
             * When the GOP pixel format is given by PixelBitMask, the pixel
             * element size _may be_ different from 4 bytes.
             * See UEFI Spec Rev.2.10 Section 12.9 "Graphics Output Protocol":
             * example code "GetPixelElementSize()" function.
             */
            pPixelBitmask = &gop->Mode->Info->PixelInformation;
            BitsPerPixel =
                PixelBitmasksToBpp(pPixelBitmask->RedMask,
                                   pPixelBitmask->GreenMask,
                                   pPixelBitmask->BlueMask,
                                   pPixelBitmask->ReservedMask);
            break;
        }

        case PixelBltOnly:
        {
            return UefiInitializeBltOnlyGop(gop);
        }

        default:
        {
            ERR("Unsupported UEFI GOP format %lu\n", PixelFormat);
            pPixelBitmask = NULL;
            BitsPerPixel = 0;
            break;
        }
    }

    VramAddress = (ULONG_PTR)gop->Mode->FrameBufferBase;
    VramSize = gop->Mode->FrameBufferSize;
    UefiGop = gop;
    UefiGopWidth = gop->Mode->Info->HorizontalResolution;
    UefiGopHeight = gop->Mode->Info->VerticalResolution;
    UefiVideoConfigureFramebufferCache();

    if (!VidFbInitializeVideo(&FrameBufferData,
                              VramAddress,
                              VramSize,
                              gop->Mode->Info->HorizontalResolution,
                              gop->Mode->Info->VerticalResolution,
                              gop->Mode->Info->PixelsPerScanLine,
                              BitsPerPixel,
                              (PPIXEL_BITMASK)pPixelBitmask))
    {
        ERR("Couldn't initialize video framebuffer\n");
        UefiGop = NULL;
        UefiGopWidth = 0;
        UefiGopHeight = 0;
        Status = EFI_UNSUPPORTED;
    }
    else
    {
        UefiRenderAddress = VramAddress;
        UefiRenderPixelsPerScanLine = gop->Mode->Info->PixelsPerScanLine;
    }
    return Status;
}

/* PawOS: what the screen says about itself, 128 bytes. FALSE if the firmware doesn't know. */
BOOLEAN
UefiVideoGetEdid(
    _Out_writes_bytes_(128) PUCHAR Edid)
{
    static const UCHAR Header[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
    /* EFI_EDID_ACTIVE_PROTOCOL */
    static EFI_GUID EdidActive = { 0xbd8c1056, 0x9f36, 0x44ec, { 0x92, 0xa8, 0xa6, 0x33, 0x7f, 0x81, 0x79, 0x86 } };
    struct { UINT32 SizeOfEdid; UINT8* Edid; } *Found = NULL;
    EFI_BOOT_SERVICES* Boot = GlobalSystemTable->BootServices;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop, *Used = NULL;
    EFI_HANDLE* Handles;
    UINTN i, Count;
    UCHAR Sum = 0;

    /* Prefer the screen that we draw on: its handle carries both */
    Boot->LocateProtocol(&EfiGraphicsOutputProtocol, 0, (void**)&Used);
    if (Boot->LocateHandleBuffer(ByProtocol, &EdidActive, NULL, &Count, &Handles) == EFI_SUCCESS)
    {
        for (i = 0; i < Count; ++i)
        {
            if (Boot->HandleProtocol(Handles[i], &EfiGraphicsOutputProtocol, (void**)&Gop) == EFI_SUCCESS && Gop == Used)
            {
                Boot->HandleProtocol(Handles[i], &EdidActive, (void**)&Found);
                break;
            }
        }
        if (!Found && Count == 1)
            Boot->HandleProtocol(Handles[0], &EdidActive, (void**)&Found);
        Boot->FreePool(Handles);
    }

    if (!Found || !Found->Edid || Found->SizeOfEdid < 128 || !RtlEqualMemory(Found->Edid, Header, sizeof(Header)))
        return FALSE;
    RtlCopyMemory(Edid, Found->Edid, 128);
    for (i = 0; i < 128; ++i)
        Sum += Edid[i];
    return Sum == 0;
}

/* PawOS: the screen itself knows best how big it is. Otherwise, the mode that the firmware uses. */
static
UINT32
UefiFindScreenMode(
    _In_ EFI_GRAPHICS_OUTPUT_PROTOCOL* gop)
{
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info;
    UINT32 Mode, Best = gop->Mode->Mode, Width, Height;
    UCHAR Edid[128];
    UINTN Size;

    /* The first detailed timing is the screen's own resolution */
    if (!UefiVideoGetEdid(Edid) || (!Edid[54] && !Edid[55]))
        return Best;
    Width = Edid[56] | ((Edid[58] & 0xF0) << 4);
    Height = Edid[59] | ((Edid[61] & 0xF0) << 4);
    if (Width == gop->Mode->Info->HorizontalResolution && Height == gop->Mode->Info->VerticalResolution)
        return Best;

    for (Mode = 0; Mode < gop->Mode->MaxMode; ++Mode)
    {
        if (gop->QueryMode(gop, Mode, &Size, &Info) != EFI_SUCCESS)
            continue;
        if (Info->HorizontalResolution == Width && Info->VerticalResolution == Height &&
            Info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor)
        {
            Best = Mode;
        }
        GlobalSystemTable->BootServices->FreePool(Info);
    }
    return Best;
}

static
EFI_STATUS
UefiInitializeGop(VOID)
{
    EFI_STATUS Status;
    EFI_GRAPHICS_OUTPUT_PROTOCOL* gop = NULL;
    UINT32 Mode;

    Status = GlobalSystemTable->BootServices->LocateProtocol(&EfiGraphicsOutputProtocol, 0, (void**)&gop);
    if (Status != EFI_SUCCESS)
    {
        TRACE("Failed to find GOP with status %d\n", Status);
        return Status;
    }

    /* PawOS: stay in the mode that the firmware uses. It is sharp, and the screen doesn't flicker. */
    FirmwareGopMode = gop->Mode->Mode;
    if (gop->Mode->Info && FirmwareGopMode < gop->Mode->MaxMode)
    {
        Mode = UefiFindScreenMode(gop);
        if (Mode != gop->Mode->Mode && gop->SetMode(gop, Mode) == EFI_SUCCESS)
            FirmwareGopMode = Mode;
        if (gop->Mode->Info->HorizontalResolution >= 640 && gop->Mode->Info->VerticalResolution >= 480)
            Status = UefiUseGopMode(gop);
        else
            Status = EFI_UNSUPPORTED;
    }
    else
    {
        Status = EFI_UNSUPPORTED;
    }

    /* As it always was: a low resolution */
    if (Status != EFI_SUCCESS)
    {
        gop->SetMode(gop, LOWEST_SUPPORTED_RES);
        Status = UefiUseGopMode(gop);
    }

    return Status;
}

/*
 * PawOS: the loader likes a low resolution, but the desktop wants the screen's own one,
 * because until there is a real graphics driver, it can't be changed anymore. The screen
 * itself knows best, then the firmware. A screen that says nothing gets no more than 1920x1200.
 * Without /HDBOOT (the text mode Setup) the system starts in a low one.
 */
VOID
UefiVideoSetBootMode(
    _In_ BOOLEAN HdBoot)
{
    EFI_STATUS Status;
    EFI_GRAPHICS_OUTPUT_PROTOCOL* gop = NULL;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info;
    UINTN Size;
    UINT32 Mode, OldMode, BestMode, Area, BestArea = 0, OwnWidth = 0, OwnHeight = 0;
    UCHAR Edid[128];

    Status = GlobalSystemTable->BootServices->LocateProtocol(&EfiGraphicsOutputProtocol, 0, (void**)&gop);
    if (Status != EFI_SUCCESS)
        return;

    /* The first detailed timing is the screen's own resolution */
    if (UefiVideoGetEdid(Edid) && (Edid[54] || Edid[55]))
    {
        OwnWidth = Edid[56] | ((Edid[58] & 0xF0) << 4);
        OwnHeight = Edid[59] | ((Edid[61] & 0xF0) << 4);
    }

    OldMode = gop->Mode->Mode;
    BestMode = LOWEST_SUPPORTED_RES;
    for (Mode = 0; HdBoot && Mode < gop->Mode->MaxMode; ++Mode)
    {
        if (gop->QueryMode(gop, Mode, &Size, &Info) != EFI_SUCCESS)
            continue;

        if ((Info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor) &&
            (Info->HorizontalResolution >= 640) && (Info->VerticalResolution >= 480))
        {
            Area = Info->HorizontalResolution * Info->VerticalResolution;
            if ((Info->HorizontalResolution == OwnWidth) && (Info->VerticalResolution == OwnHeight))
                Area = MAXULONG;
            else if (Mode == FirmwareGopMode)
                Area = MAXULONG - 1;
            else if ((Info->HorizontalResolution > 1920) || (Info->VerticalResolution > 1200))
                Area = 0;
            if (Area > BestArea)
            {
                BestArea = Area;
                BestMode = Mode;
            }
        }
        GlobalSystemTable->BootServices->FreePool(Info);
    }

    if (BestMode == OldMode)
        return;

    if ((gop->SetMode(gop, BestMode) != EFI_SUCCESS) ||
        (UefiUseGopMode(gop) != EFI_SUCCESS))
    {
        /* Back to what worked */
        gop->SetMode(gop, OldMode);
        UefiUseGopMode(gop);
    }
}

/* PawOS: all black, with the firmware's help, which is a lot faster than pixel by pixel */
static
VOID
UefiVideoMakeBlack(VOID)
{
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL Black = {0};

    if (UefiGop == NULL ||
        UefiGop->Blt(UefiGop, &Black, EfiBltVideoFill, 0, 0, 0, 0, UefiGopWidth, UefiGopHeight, 0) != EFI_SUCCESS)
    {
        VidFbClearScreenColor(0, TRUE);
        if (UefiBltOnlyMode)
            UefiBltOnlyFlush();
    }
}

static
EFI_STATUS
UefiInitializeAppleGraphics(VOID)
{
    EFI_STATUS Status;
    APPLE_GRAPH_INFO_PROTOCOL *AppleGraph = NULL;
    EFI_PIXEL_BITMASK* pPixelBitmask;

    UINT64 BaseAddress, FrameBufferSize;
    UINT32 BytesPerRow, Width, Height, Depth;

    Status = GlobalSystemTable->BootServices->LocateProtocol(&AppleGraphInfoProtocol, 0, (VOID**)&AppleGraph);
    if (Status != EFI_SUCCESS)
    {
        ERR("Failed to find Apple Graphics Info with status %d\n", Status);
        return Status;
    }

    Status = AppleGraph->GetInfo(AppleGraph,
                                 &BaseAddress,
                                 &FrameBufferSize,
                                 &BytesPerRow,
                                 &Width,
                                 &Height,
                                 &Depth);

    if (Status != EFI_SUCCESS)
    {
        ERR("Failed to get graphics info from Apple Scren Info: %d\n", Status);
        return Status;
    }

    /* All devices requiring Apple Graphics Info use PixelBlueGreenRedReserved8BitPerColor. */
    pPixelBitmask = &EfiPixelMasks[PixelBlueGreenRedReserved8BitPerColor];

    VramAddress = (ULONG_PTR)BaseAddress;
    VramSize = (ULONG)FrameBufferSize;
    UefiVideoConfigureFramebufferCache();

    if (!VidFbInitializeVideo(&FrameBufferData,
                              VramAddress,
                              VramSize,
                              Width,
                              Height,
                              (BytesPerRow / 4),
                              Depth,
                              (PPIXEL_BITMASK)pPixelBitmask))
    {
        ERR("Couldn't initialize video framebuffer\n");
        Status = EFI_UNSUPPORTED;
    }
    else
    {
        UefiRenderAddress = VramAddress;
        UefiRenderPixelsPerScanLine = BytesPerRow / 4;
    }

    return Status;
}

EFI_STATUS
UefiInitializeVideo(VOID)
{
    static BOOLEAN Done = FALSE;
    EFI_STATUS Status;

    /* PawOS: the question what to start needs the screen before anything else does */
    if (Done)
        return EFI_SUCCESS;

    /* First, try GOP */
    Status = UefiInitializeGop();
    if (Status != EFI_SUCCESS)
    {
        /* Try Apple Graphics Info if that fails */
        TRACE("Failed to detect GOP, trying Apple Graphics Info\n");
        Status = UefiInitializeAppleGraphics();
    }
    if (Status != EFI_SUCCESS)
    {
        /* We didn't find GOP or Apple Graphics Info, probably a UGA-only system */
        ERR("Cannot find framebuffer!\n");
        return Status;
    }

    Done = TRUE;
    GlobalSystemTable->ConOut->EnableCursor(GlobalSystemTable->ConOut, FALSE);
    UefiVideoMakeBlack();
    UefiPaintStart();
    return Status;
}

VOID
UefiVideoPrepareForExitBootServices(VOID)
{
    UefiGop = NULL;
    UefiGopWidth = 0;
    UefiGopHeight = 0;
    UefiBltOnlyGop = NULL;
    UefiBltOnlyMode = FALSE;
}

VOID
UefiVideoExitBootServices(VOID)
{
    UefiGop = NULL;
    UefiGopWidth = 0;
    UefiGopHeight = 0;
    UefiBltOnlyGop = NULL;
    UefiBltOnlyMode = FALSE;
}

VOID
UefiVideoClearScreen(UCHAR Attr)
{
    /* PawOS: there is nothing to clear but the picture */
    if (UiQuiet)
        return;

    FbConsClearScreen(Attr);
    if (UefiBltOnlyMode)
        UefiBltOnlyFlush();
}

VOID
UefiVideoPutChar(int Ch, UCHAR Attr, unsigned X, unsigned Y)
{
    FbConsPutChar(Ch, Attr, X, Y);
    if (UefiBltOnlyMode)
        UefiBltOnlyFlushDirty();
}

VOID
UefiVideoGetDisplaySize(PULONG Width, PULONG Height, PULONG Depth)
{
    FbConsGetDisplaySize(Width, Height, Depth);
}

VIDEODISPLAYMODE
UefiVideoSetDisplayMode(PCSTR DisplayMode, BOOLEAN Init)
{
    UNREFERENCED_PARAMETER(DisplayMode);
    UNREFERENCED_PARAMETER(Init);
    return VideoGraphicsMode;
}

ULONG
UefiVideoGetBufferSize(VOID)
{
    return FbConsGetBufferSize();
}

VOID
UefiVideoCopyOffScreenBufferToVRAM(PVOID Buffer)
{
    FbConsCopyOffScreenBufferToVRAM(Buffer);
    if (UefiBltOnlyMode)
        UefiBltOnlyFlushDirty();
}

VOID
UefiVideoSync(VOID)
{
    if (UefiBltOnlyMode)
        UefiBltOnlyFlushDirty();
}

VOID
UefiVideoScrollUp(UCHAR Attr)
{
    if (!UefiVideoFastScrollUp(Attr))
    {
        FbConsScrollUp(Attr);
        if (UefiBltOnlyMode)
            UefiBltOnlyFlushDirty();
    }
}

VOID
UefiVideoSetTextCursorPosition(UCHAR X, UCHAR Y)
{
    /* We don't have a cursor yet */
}

VOID
UefiVideoHideShowTextCursor(BOOLEAN Show)
{
    /* We don't have a cursor yet */
}

BOOLEAN
UefiVideoIsPaletteFixed(VOID)
{
    return 0;
}

VOID
UefiVideoSetPaletteColor(UCHAR Color, UCHAR Red,
                         UCHAR Green, UCHAR Blue)
{
    /* Not supported */
}

VOID
UefiVideoGetPaletteColor(UCHAR Color, UCHAR* Red,
                         UCHAR* Green, UCHAR* Blue)
{
    /* Not supported */
}
