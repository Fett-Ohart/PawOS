/*
 * PROJECT:     FreeLoader UEFI Support
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Entry point and helpers
 * COPYRIGHT:   Copyright 2022 Justin Miller <justinmiller100@gmail.com>
 */

#include <uefildr.h>

#if defined(_M_ARM64)
#include <reactos/arm64/early_uart.h>
#endif

#include <debug.h>
DBG_DEFAULT_CHANNEL(WARNING);

/* GLOBALS ********************************************************************/

EFI_HANDLE GlobalImageHandle;
EFI_SYSTEM_TABLE *GlobalSystemTable;
PVOID UefiServiceStack;
PVOID BasicStack;
BOOLEAN UefiRamStart = FALSE;

void _changestack(VOID);

/* FUNCTIONS ******************************************************************/

static
PCSTR
UefiGetCommandLine(
    _In_ EFI_HANDLE ImageHandle,
    _In_ EFI_SYSTEM_TABLE *SystemTable)
{
    static CHAR CommandLine[512];
    EFI_GUID LoadedImageGuid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    EFI_LOADED_IMAGE_PROTOCOL *LoadedImage;
    const CHAR16 *Options;
    EFI_STATUS Status;
    ULONG Length, Index;

    Status = SystemTable->BootServices->HandleProtocol(ImageHandle,
                                                       &LoadedImageGuid,
                                                       (VOID**)&LoadedImage);
    if (EFI_ERROR(Status) || (LoadedImage->LoadOptions == NULL))
        return CommandLine;

    Options = LoadedImage->LoadOptions;
    Length = min(LoadedImage->LoadOptionsSize / sizeof(CHAR16),
                 RTL_NUMBER_OF(CommandLine) - 1);

    for (Index = 0; (Index < Length) && (Options[Index] != UNICODE_NULL); ++Index)
    {
        /* Boot entries may carry binary data here, ignore it */
        if ((Options[Index] != L'\t') && ((Options[Index] < L' ') || (Options[Index] > L'~')))
        {
            Index = 0;
            break;
        }

        /* Poor man's ANSI conversion */
        CommandLine[Index] = (CHAR)Options[Index];
    }
    CommandLine[Index] = ANSI_NULL;

    return CommandLine;
}

EFI_STATUS
EfiEntry(
    _In_ EFI_HANDLE ImageHandle,
    _In_ EFI_SYSTEM_TABLE *SystemTable)
{
    PCSTR CmdLine;

    GlobalImageHandle = ImageHandle;
    GlobalSystemTable = SystemTable;

#if defined(_M_ARM64)
    /* Detect the platform serial port from ACPI SPCR/DBG2 while the UEFI
     * configuration tables are still mapped. Everything downstream
     * (EarlyUartPuts diagnostics, the UART page-table mappings, the
     * loader-block hand-off to the kernel) keys off this detection; without
     * it EarlyUartBaseAddress stays 0 and all of it silently no-ops. */
    EarlyUartInitialize(0);
    /* EUART-DIAG (uncommitted): prove the detection outcome on the wire */
    EarlyUartPuts("[EFI] uefildr entry, early UART detected\n");
#endif
    CmdLine = UefiGetCommandLine(ImageHandle, SystemTable);

    /* A start from memory leaves this PC's drives and start menu alone.
     * Otherwise, if there is more than one system on it, ask which one to start. */
    UefiRamStart = UefiRamStartRequested(CmdLine);
    if (!UefiRamStart)
        UefiChooseSystem();

    /* Load the default settings from the command-line */
    LoadSettings(CmdLine);

    /* Debugger pre-initialization */
    DebugInit(BootMgrInfo.DebugString);

    MachInit(CmdLine);

    /* UI pre-initialization */
    if (!UiInitialize(FALSE))
    {
        UiMessageBoxCritical("Unable to initialize UI.");
        goto Quit;
    }

    /* Initialize memory manager */
    if (!MmInitializeMemoryManager())
    {
        UiMessageBoxCritical("Unable to initialize memory manager.");
        goto Quit;
    }

    /* Initialize I/O subsystem */
    FsInit();

    /* Initialize the module list */
    if (!PeLdrInitializeModuleList())
    {
        UiMessageBoxCritical("Unable to initialize module list.");
        goto Quit;
    }

    if (!MachInitializeBootDevices())
    {
        UiMessageBoxCritical("Error when detecting hardware.");
        goto Quit;
    }

    /* 0x32000 is what UEFI defines, but we can go smaller if we want */
    SIZE_T StackSize = 0x32000;
    PVOID AllocatedStackMem = MmAllocateMemoryWithType(StackSize, LoaderOsloaderStack);

    if (!AllocatedStackMem)
    {
        UiMessageBoxCritical("Unable to allocate OS loader stack.");
        goto Quit;
    }

    /* Stacks grow downward so set the initial stack pointer to the top of the allocated region */
    BasicStack = (PVOID)((ULONG_PTR)AllocatedStackMem + StackSize);
    _changestack();

Quit:
    /* If we reach this point, something went wrong before, therefore reboot */
    Reboot();

    UNREACHABLE;
    return 0;
}

DECLSPEC_NORETURN
void
ExecuteLoaderCleanly(PVOID PreviousStack)
{
    TRACE("ExecuteLoaderCleanly Entry\n");
    UefiServiceStack = PreviousStack;

    RunLoader();
    Reboot();
    UNREACHABLE;
}

DECLSPEC_NORETURN
VOID __cdecl Reboot(VOID)
{
    WARN("Performing cold reset\n");

    if (GlobalSystemTable && GlobalSystemTable->RuntimeServices)
    {
        /* Attempt a native firmware cold reset */
        GlobalSystemTable->RuntimeServices->ResetSystem(
            EfiResetCold,
            EFI_SUCCESS,
            0,
            NULL
        );
    }

    /* Fallback dead-loop if runtime services are missing or fail to respond */
    for (;;)
    {
#if defined(_M_IX86) || defined(_M_AMD64)
        __halt();
#else
        /* Fallback placeholder loop for other platforms */
        NOTHING;
#endif
    }
}
