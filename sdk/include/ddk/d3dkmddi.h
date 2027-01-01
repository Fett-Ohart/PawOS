/*
 * PROJECT:     ReactOS Display Driver Model
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel-mode DDI structures for WDDM display miniport drivers.
 *              Defines DXGKARG_*, DXGK_SEGMENTDESCRIPTOR, DXGK_DRIVERCAPS,
 *              DXGK_QUERYADAPTERINFOTYPE, DXGK_INTERRUPT_TYPE and all
 *              related types consumed by the DXGKDDI_* callbacks.
 * COPYRIGHT:   Copyright 2024 Justin Miller <justin.miller@reactos.org>
 *
 * REFERENCES:
 *   [WDK81]  d3dkmddi.h from the Windows 8.1 WDK
 *   [MSWDK]  Windows Driver Kit - Display Drivers (WDDM)
 *            https://docs.microsoft.com/en-us/windows-hardware/drivers/display/
 */

#ifndef _D3DKMDDI_H_
#define _D3DKMDDI_H_

#include <d3dkmdt.h>

#pragma warning(push)
#pragma warning(disable:4201) /* nameless struct/union */
#pragma warning(disable:4200) /* zero-sized array     */
#pragma warning(disable:4214) /* bit-field type other than int */

typedef struct _DXGK_ALLOCATIONINFOFLAGS_WDDM2_0
{
    union
    {
        struct
        {
            UINT    CpuVisible                      : 1;
            UINT    PermanentSysMem                 : 1;
            UINT    Cached                          : 1;
            UINT    Protected                       : 1;
            UINT    ExistingSysMem                  : 1;
            UINT    ExistingKernelSysMem            : 1;
            UINT    FromEndOfSegment                : 1;
            UINT    DisableLargePageMapping         : 1;
            UINT    Overlay                         : 1;
            UINT    Capture                         : 1;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_1)
            UINT    CreateInVpr                     : 1;
#else
            UINT    Reserved00                      : 1;
#endif
            UINT    DXGK_ALLOC_RESERVED17           : 1;
            UINT    Reserved02                      : 1;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_9)
            UINT    MapApertureCpuVisible           : 1;
#else
            UINT    Reserved03                      : 1;
#endif
            UINT    HistoryBuffer                   : 1;
            UINT    AccessedPhysically              : 1;
            UINT    ExplicitResidencyNotification   : 1;
            UINT    HardwareProtected               : 1;
            UINT    CpuVisibleOnDemand              : 1;
            UINT    DXGK_ALLOC_RESERVED16           : 1;
            UINT    DXGK_ALLOC_RESERVED15           : 1;
            UINT    DXGK_ALLOC_RESERVED14           : 1;
            UINT    DXGK_ALLOC_RESERVED13           : 1;
            UINT    DXGK_ALLOC_RESERVED12           : 1;
            UINT    DXGK_ALLOC_RESERVED11           : 1;
            UINT    DXGK_ALLOC_RESERVED10           : 1;
            UINT    DXGK_ALLOC_RESERVED9            : 1;
            UINT    DXGK_ALLOC_RESERVED4            : 1;
            UINT    DXGK_ALLOC_RESERVED3            : 1;
            UINT    DXGK_ALLOC_RESERVED2            : 1;
            UINT    DXGK_ALLOC_RESERVED1            : 1;
            UINT    DXGK_ALLOC_RESERVED0            : 1;
        };
        UINT Value;
    };
} DXGK_ALLOCATIONINFOFLAGS_WDDM2_0;
C_ASSERT(sizeof(DXGK_ALLOCATIONINFOFLAGS_WDDM2_0) == 0x4);

typedef struct _DXGK_SEGMENTPREFERENCE
{
    union
    {
        struct
        {
            UINT SegmentId0 : 5;
            UINT Direction0 : 1;
            UINT SegmentId1 : 5;
            UINT Direction1 : 1;
            UINT SegmentId2 : 5;
            UINT Direction2 : 1;
            UINT SegmentId3 : 5;
            UINT Direction3 : 1;
            UINT SegmentId4 : 5;
            UINT Direction4 : 1;
            UINT Reserved   : 2;
        };
        UINT Value;
    };
} DXGK_SEGMENTPREFERENCE, *PDXGK_SEGMENTPREFERENCE;
C_ASSERT(sizeof(DXGK_SEGMENTPREFERENCE) == 0x4);

typedef struct _DXGK_SEGMENTBANKPREFERENCE
{
    union
    {
        struct
        {
            UINT Bank0          : 7;
            UINT Direction0     : 1;
            UINT Bank1          : 7;
            UINT Direction1     : 1;
            UINT Bank2          : 7;
            UINT Direction2     : 1;
            UINT Bank3          : 7;
            UINT Direction3     : 1;
        };
        UINT Value;
    };
} DXGK_SEGMENTBANKPREFERENCE;
C_ASSERT(sizeof(DXGK_SEGMENTBANKPREFERENCE) == 0x4);

typedef struct _DXGK_ALLOCATIONINFOFLAGS
{
    union
    {
        struct
        {
            UINT CpuVisible              : 1;
            UINT PermanentSysMem         : 1;
            UINT Cached                  : 1;
            UINT Protected               : 1;
            UINT ExistingSysMem          : 1;
            UINT ExistingKernelSysMem    : 1;
            UINT FromEndOfSegment        : 1;
            UINT Swizzled                : 1;
            UINT Overlay                 : 1;
            UINT Capture                 : 1;
            UINT UseAlternateVA          : 1;
            UINT SynchronousPaging       : 1;
            UINT LinkMirrored            : 1;
            UINT LinkInstanced           : 1;
            UINT HistoryBuffer           : 1;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_0)
            UINT AccessedPhysically      : 1;
            UINT ExplicitResidencyNotification : 1;
            UINT HardwareProtected       : 1;
            UINT CpuVisibleOnDemand      : 1;
#else
            UINT Reserved                : 4;
#endif
            UINT DXGK_ALLOC_RESERVED16   : 1;
            UINT DXGK_ALLOC_RESERVED15   : 1;
            UINT DXGK_ALLOC_RESERVED14   : 1;
            UINT DXGK_ALLOC_RESERVED13   : 1;
            UINT DXGK_ALLOC_RESERVED12   : 1;
            UINT DXGK_ALLOC_RESERVED11   : 1;
            UINT DXGK_ALLOC_RESERVED10   : 1;
            UINT DXGK_ALLOC_RESERVED9    : 1;
            UINT DXGK_ALLOC_RESERVED4    : 1;
            UINT DXGK_ALLOC_RESERVED3    : 1;
            UINT DXGK_ALLOC_RESERVED2    : 1;
            UINT DXGK_ALLOC_RESERVED1    : 1;
            UINT DXGK_ALLOC_RESERVED0    : 1;
        };
        UINT Value;
    };
} DXGK_ALLOCATIONINFOFLAGS;
C_ASSERT(sizeof(DXGK_ALLOCATIONINFOFLAGS) == 0x4);

typedef struct _DXGK_ALLOCATIONUSAGEINFO1
{
    union
    {
        struct
        {
            UINT PrivateFormat  : 1;
            UINT Swizzled       : 1;
            UINT MipMap         : 1;
            UINT Cube           : 1;
            UINT Volume         : 1;
            UINT Vertex         : 1;
            UINT Index          : 1;
            UINT Reserved       : 25;
        };
        UINT Value;
    } Flags;
    union
    {
        D3DDDIFORMAT Format;
        UINT         PrivateFormat;
    };
    UINT SwizzledFormat;
    UINT ByteOffset;
    UINT Width;
    UINT Height;
    UINT Pitch;
    UINT Depth;
    UINT SlicePitch;
} DXGK_ALLOCATIONUSAGEINFO1;
C_ASSERT(sizeof(DXGK_ALLOCATIONUSAGEINFO1) == 0x24);

typedef struct _DXGK_ALLOCATIONUSAGEHINT
{
    UINT                      Version;
    DXGK_ALLOCATIONUSAGEINFO1 v1;
} DXGK_ALLOCATIONUSAGEHINT;
C_ASSERT(sizeof(DXGK_ALLOCATIONUSAGEHINT) == 0x28);

typedef struct _DXGK_ALLOCATIONINFO
{
    VOID*                      pPrivateDriverData;
    UINT                       PrivateDriverDataSize;
    UINT                       Alignment;
    SIZE_T                     Size;
    SIZE_T                     PitchAlignedSize;
    DXGK_SEGMENTBANKPREFERENCE HintedBank;
    DXGK_SEGMENTPREFERENCE     PreferredSegment;
    UINT                       SupportedReadSegmentSet;
    UINT                       SupportedWriteSegmentSet;
    UINT                       EvictionSegmentSet;
    union
    {
        UINT MaximumRenamingListLength;
        UINT PhysicalAdapterIndex;
    };
    HANDLE hAllocation;
    union
    {
        DXGK_ALLOCATIONINFOFLAGS Flags;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_0)
        DXGK_ALLOCATIONINFOFLAGS_WDDM2_0 FlagsWddm2;
#endif
    };
    DXGK_ALLOCATIONUSAGEHINT* pAllocationUsageHint;
    UINT                      AllocationPriority;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM3_0)
    DXGK_ALLOCATIONINFOFLAGS2 Flags2;
#endif
} DXGK_ALLOCATIONINFO;

#ifdef _WIN64
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM3_0)
C_ASSERT(sizeof(DXGK_ALLOCATIONINFO) == 0x5C);
#else
C_ASSERT(sizeof(DXGK_ALLOCATIONINFO) == 0x58);
#endif
#else
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM3_0)
C_ASSERT(sizeof(DXGK_ALLOCATIONINFO) == 0x40);
#else
C_ASSERT(sizeof(DXGK_ALLOCATIONINFO) == 0x3C);
#endif
#endif


/* =========================================================================
 * DXGK_INTERRUPT_TYPE
 *
 * Identifies the GPU event type carried by DXGKARGCB_NOTIFY_INTERRUPT_DATA.
 * =========================================================================
 */
typedef enum _DXGK_INTERRUPT_TYPE
{
    DXGK_INTERRUPT_DMA_COMPLETED                        = 1,
    DXGK_INTERRUPT_DMA_PREEMPTED                        = 2,
    DXGK_INTERRUPT_CRTC_VSYNC                           = 3,
    DXGK_INTERRUPT_DMA_FAULTED                          = 4,
    DXGK_INTERRUPT_DISPLAYONLY_VSYNC                    = 5,
    DXGK_INTERRUPT_DISPLAYONLY_PRESENT_PROGRESS         = 6,
    DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY   = 7,
    DXGK_INTERRUPT_MICACAST_CHUNK_PROCESSING_COMPLETE   = 8,
    DXGK_INTERRUPT_DMA_PAGE_FAULTED                     = 9,
    DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2  = 10,
    DXGK_INTERRUPT_MONITORED_FENCE_SIGNALED             = 11,
    DXGK_INTERRUPT_HWQUEUE_PAGE_FAULTED                 = 12,
    DXGK_INTERRUPT_HWCONTEXTLIST_SWITCH_COMPLETED       = 13,
    DXGK_INTERRUPT_PERIODIC_MONITORED_FENCE_SIGNALED    = 14,
    DXGK_INTERRUPT_SCHEDULING_LOG_INTERRUPT             = 15,
    DXGK_INTERRUPT_GPU_ENGINE_TIMEOUT                   = 16,
    DXGK_INTERRUPT_SUSPEND_CONTEXT_COMPLETED            = 17,
    DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY3  = 18,
    DXGK_INTERRUPT_NATIVE_FENCE_SIGNALED                = 19,
    DXGK_INTERRUPT_GPU_ENGINE_STATE_CHANGE              = 20,
} DXGK_INTERRUPT_TYPE;


/* =========================================================================
 * DXGK_QUERYADAPTERINFOTYPE
 *
 * Selects which piece of adapter information DxgkDdiQueryAdapterInfo
 * should return.
 * =========================================================================
 */
typedef enum _DXGK_QUERYADAPTERINFOTYPE
{
    DXGKQAITYPE_UMDRIVERPRIVATE                  = 0,
    DXGKQAITYPE_DRIVERCAPS                       = 1,
    DXGKQAITYPE_QUERYSEGMENT                     = 2,
    DXGKQAITYPE_RESERVED                         = 3,
    DXGKQAITYPE_QUERYSEGMENT2                    = 4,
    DXGKQAITYPE_QUERYSEGMENT3                    = 5,
    DXGKQAITYPE_NUMPOWERCOMPONENTS               = 6,
    DXGKQAITYPE_POWERCOMPONENTINFO               = 7,
    DXGKQAITYPE_PREFERREDGPUNODE                 = 8,
    DXGKQAITYPE_POWERCOMPONENTPSTATEINFO         = 9,
    DXGKQAITYPE_HISTORYBUFFERPRECISION           = 10,
    DXGKQAITYPE_QUERYSEGMENT4                    = 11,
    DXGKQAITYPE_SEGMENTMEMORYSTATE               = 12,
    DXGKQAITYPE_GPUMMUCAPS                       = 13,
    DXGKQAITYPE_PAGETABLELEVELDESC               = 14,
    DXGKQAITYPE_PHYSICALADAPTERCAPS              = 15,
    DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION     = 16,
    DXGKQAITYPE_INTEGRATED_DISPLAY_DESCRIPTOR    = 17,
    DXGKQAITYPE_UEFIFRAMEBUFFERRANGES            = 18,
    DXGKQAITYPE_QUERYCOLORIMETRYOVERRIDES        = 19,
    DXGKQAITYPE_DISPLAYID_DESCRIPTOR             = 20,
    DXGKQAITYPE_FRAMEBUFFERSAVESIZE              = 21,
    DXGKQAITYPE_HARDWARERESERVEDRANGES           = 22,
    DXGKQAITYPE_INTEGRATED_DISPLAY_DESCRIPTOR2   = 23,
    DXGKQAITYPE_NODEPERFDATA                     = 24,
    DXGKQAITYPE_ADAPTERPERFDATA                  = 25,
    DXGKQAITYPE_ADAPTERPERFDATA_CAPS             = 26,
    DXGKQAITYPE_GPUVERSION                       = 27,
    DXGKQAITYPE_DEVICE_TYPE_CAPS                 = 28,
    DXGKQAITYPE_WDDMDEVICECAPS                   = 29,
    DXGKQAITYPE_GPUPCAPS                         = 30,
    DXGKQAITYPE_QUERYTARGETGAMMACAPS             = 31,
    DXGKQAITYPE_SCANOUT_CAPS                     = 33,
    DXGKQAITYPE_PHYSICAL_MEMORY_CAPS             = 34,
    DXGKQAITYPE_IOMMU_CAPS                       = 35,
    DXGKQAITYPE_HARDWARERESERVEDRANGES2          = 36,
    DXGKQAITYPE_NATIVE_FENCE_CAPS                = 37,
    DXGKQAITYPE_USERMODESUBMISSION_CAPS          = 38,
    DXGKQAITYPE_DIRTYBITTRACKINGCAPS             = 39,
    DXGKQAITYPE_DIRTYBITTRACKINGSEGMENTCAPS      = 40,
    DXGKQAITYPE_SCATTER_RESERVE                  = 41,
    DXGKQAITYPE_QUERYPAGINGBUFFERINFO            = 42,
    DXGKQAITYPE_QUERYSEGMENTCOUNT                = 43,
    DXGKQAITYPE_QUERYSEGMENT5                    = 44,
    DXGKQAITYPE_QUERYMMUCOUNT                    = 45,
    DXGKQAITYPE_QUERYMMUS                        = 46,
    DXGKQAITYPE_64BITONLYCAPS                    = 47,
    DXGKQAITYPE_PAGINGPROCESSGPUVASIZE           = 48,
} DXGK_QUERYADAPTERINFOTYPE;


/* =========================================================================
 * DXGKARG_QUERYADAPTERINFO
 * =========================================================================
 */
typedef struct _DXGK_QUERYADAPTERINFOFLAGS
{
    union
    {
        struct
        {
            UINT    VirtualMachineData                      : 1;
            UINT    SecureVirtualMachine                    : 1;
            UINT    Reserved                                : 30;
        };
        UINT    Value;
    };
} DXGK_QUERYADAPTERINFOFLAGS;

typedef struct _DXGKARG_QUERYADAPTERINFO
{
    DXGK_QUERYADAPTERINFOTYPE   Type;
    PVOID                       pInputData;
    UINT                        InputDataSize;
    PVOID                       pOutputData;
    UINT                        OutputDataSize;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_4)
    DXGK_QUERYADAPTERINFOFLAGS  Flags;
    HANDLE                      hKmdProcessHandle;
#endif
} DXGKARG_QUERYADAPTERINFO, *PDXGKARG_QUERYADAPTERINFO;


/* =========================================================================
 * DXGK_POINTERFLAGS  -  hardware cursor capabilities
 * =========================================================================
 */
typedef struct _DXGK_POINTERFLAGS
{
    union
    {
        struct
        {
            UINT    Monochrome      : 1;
            UINT    Color           : 1;
            UINT    MaskedColor     : 1;
            UINT    Reserved        : 29;
        };
        UINT    Value;
    };
} DXGK_POINTERFLAGS, *PDXGK_POINTERFLAGS;


/* =========================================================================
 * DXGK_PRESENTATIONCAPS  -  hardware present/flip capabilities
 * =========================================================================
 */
/*
 * Only the first ten bits are spelled out. The documentation doesn't say how
 * wide AlignmentShift, MaxTextureWidthShift and MaxTextureHeightShift are, so
 * the place of everything from AlignmentShift on is unknown to us.
 */
typedef struct _DXGK_PRESENTATIONCAPS
{
    union
    {
        struct
        {
            UINT    NoScreenToScreenBlt                     : 1;
            UINT    NoOverlapScreenBlt                      : 1;
            UINT    SupportKernelModeCommandBuffer          : 1;
            UINT    NoSameBitmapAlphaBlend                  : 1;
            UINT    NoSameBitmapStretchBlt                  : 1;
            UINT    NoSameBitmapTransparentBlt              : 1;
            UINT    NoSameBitmapOverlappedAlphaBlend        : 1;
            UINT    NoSameBitmapOverlappedStretchBlt        : 1;
            UINT    DriverSupportsCddDwmInterop             : 1;
            UINT    Reserved0                               : 1;
            UINT    NotDescribed                            : 22;
        };
        UINT    Value;
    };
} DXGK_PRESENTATIONCAPS, *PDXGK_PRESENTATIONCAPS;

typedef struct _DXGK_FLIPCAPS
{
    union
    {
        struct
        {
            UINT    FlipOnVSyncWithNoWait                   : 1;
            UINT    FlipOnVSyncMmIo                         : 1;
            UINT    FlipInterval                            : 1;
            UINT    FlipImmediateMmIo                       : 1;
            UINT    FlipIndependent                         : 1;
            UINT    DdiPresentForIFlip                      : 1;
            UINT    FlipImmediateOnHSync                    : 1;
            UINT    Reserved                                : 25;
        };
        UINT    Value;
    };
} DXGK_FLIPCAPS, *PDXGK_FLIPCAPS;

/* HwQueuePacketCap and what follows it aren't spelled out: its width isn't documented. */
typedef struct _DXGK_VIDSCHCAPS
{
    union
    {
        struct
        {
            UINT    MultiEngineAware                        : 1;
            UINT    VSyncPowerSaveAware                     : 1;
            UINT    PreemptionAware                         : 1;
            UINT    NoDmaPatching                           : 1;
            UINT    CancelCommandAware                      : 1;
            UINT    No64BitAtomics                          : 1;
            UINT    LowIrqlPreemptCommand                   : 1;
            UINT    NotDescribed                            : 25;
        };
        UINT    Value;
    };
} DXGK_VIDSCHCAPS, *PDXGK_VIDSCHCAPS;

typedef struct _DXGK_VIDMMCAPS
{
    union
    {
        struct
        {
            UINT    OutOfOrderLock                          : 1;
            UINT    DedicatedPagingEngine                   : 1;
            UINT    PagingEngineCanSwizzle                  : 1;
            UINT    SectionBackedPrimary                    : 1;
            UINT    CrossAdapterResource                    : 1;
            UINT    VirtualAddressingSupported              : 1;
            UINT    GpuMmuSupported                         : 1;
            UINT    IoMmuSupported                          : 1;
            UINT    ReplicateGdiContent                     : 1;
            UINT    NonCpuVisiblePrimary                    : 1;
            UINT    ParavirtualizationSupported             : 1;
            UINT    IoMmuSecureModeSupported                : 1;
            UINT    DisableSelfRefreshVRAMInS3              : 1;
            UINT    IoMmuSecureModeRequired                 : 1;
            UINT    MapAperture2Supported                   : 1;
            UINT    CrossAdapterResourceTexture             : 1;
            UINT    CrossAdapterResourceScanout             : 1;
            UINT    Reserved                                : 15;
        };
        UINT    Value;
    };
    UINT        PagingNode;
} DXGK_VIDMMCAPS, *PDXGK_VIDMMCAPS;

#define DXGK_MAX_ASYMETRICAL_PROCESSING_NODES   64

typedef struct _DXGK_GPUENGINETOPOLOGY
{
    UINT    NbAsymetricProcessingNodes;
    UINT    Reserved[DXGK_MAX_ASYMETRICAL_PROCESSING_NODES];
} DXGK_GPUENGINETOPOLOGY, *PDXGK_GPUENGINETOPOLOGY;

typedef struct _DXGK_GAMMARAMPCAPS
{
    union
    {
        struct
        {
            UINT    Gamma_Rgb256x3x16                       : 1;
            UINT    Reserved                                : 31;
        };
        UINT    Value;
    };
} DXGK_GAMMARAMPCAPS, *PDXGK_GAMMARAMPCAPS;


/* =========================================================================
 * DXGK_DRIVERCAPS
 *
 * Capability record returned by
 * DxgkDdiQueryAdapterInfo(DXGKQAITYPE_DRIVERCAPS).
 * =========================================================================
 */
/*
 * Members and their order: Microsoft's documentation of DXGK_DRIVERCAPS.
 * Watched on 64-bit with Red Hat's open viogpudo: it writes WDDMVersion at
 * 0x150, which the documented members before it add up to, and SupportNonVGA
 * and SupportSmoothRotation (its source sets both) as two bytes at 0x218. The
 * documentation gives no size for Reserved and Reserved1; together they fill
 * the space that leaves.
 */
typedef struct _DXGK_DRIVERCAPS
{
    PHYSICAL_ADDRESS            HighestAcceptableAddress;
    UINT                        MaxAllocationListSlotId;
    SIZE_T                      ApertureSegmentCommitLimit;
    UINT                        MaxPointerWidth;
    UINT                        MaxPointerHeight;
    DXGK_POINTERFLAGS           PointerCaps;
    UINT                        InterruptMessageNumber;
    UINT                        NumberOfSwizzlingRanges;
    UINT                        MaxOverlays;
    union
    {
        DXGK_GAMMARAMPCAPS      GammaRampCaps;
        UINT                    ColorTransformCaps;
    };
    DXGK_PRESENTATIONCAPS       PresentationCaps;
    UINT                        MaxQueuedFlipOnVSync;
    DXGK_FLIPCAPS               FlipCaps;
    DXGK_VIDSCHCAPS             SchedulingCaps;
    DXGK_VIDMMCAPS              MemoryManagementCaps;
    DXGK_GPUENGINETOPOLOGY      GpuEngineTopology;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN7)
    UINT                        WDDMVersion;            /* DXGKDDI_WDDMv... */
#endif
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN8)
    UINT                        Reserved[47];
    D3DKMDT_PREEMPTION_CAPS     PreemptionCaps;
    BOOLEAN                     SupportNonVGA;
    BOOLEAN                     SupportSmoothRotation;
    BOOLEAN                     SupportPerEngineTDR;
    BOOLEAN                     SupportDirectFlip;
    BOOLEAN                     SupportMultiPlaneOverlay;
    BOOLEAN                     SupportRuntimePowerManagement;
    BOOLEAN                     SupportSurpriseRemovalInHibernation;
    BOOLEAN                     HybridDiscrete;
    UINT                        MaxOverlayPlanes;
    /* From here on nothing has been watched yet, only the order is documented. */
    BOOLEAN                     HybridIntegrated;
    ULONGLONG                   InternalGpuVirtualAddressRangeStart;
    ULONGLONG                   InternalGpuVirtualAddressRangeEnd;
    BOOLEAN                     SupportSurpriseRemoval;
    BOOLEAN                     SupportMultiPlaneOverlayImmediateFlip;
    BOOLEAN                     CursorScaledWithMultiPlaneOverlayPlane0;
    BOOLEAN                     HybridAcpiChainingRequired;
    UINT                        MaxQueuedMultiPlaneOverlayFlipVSync;
    union
    {
        struct
        {
            UINT                SupportContextlessPresent       : 1;
            UINT                Detachable                      : 1;
            UINT                VirtualGpuOnly                  : 1;
            UINT                ComputeOnly                     : 1;
            UINT                IndependentVidPnVSyncControl    : 1;
            UINT                NoHybridDiscreteDListDllSupport : 1;
            UINT                DisplayableSupport              : 1;
            UINT                Reserved                        : 25;
        };
        UINT                    Value;
    } MiscCaps;
    UINT                        MaxHwQueuedFlips;
    UINT                        HwQueuedFlipCaps;
#endif
} DXGK_DRIVERCAPS, *PDXGK_DRIVERCAPS;

#if defined(_WIN64) && (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN8)
C_ASSERT(FIELD_OFFSET(DXGK_DRIVERCAPS, WDDMVersion) == 0x150);
C_ASSERT(FIELD_OFFSET(DXGK_DRIVERCAPS, SupportNonVGA) == 0x218);
#endif


/* =========================================================================
 * DXGK_SEGMENTFLAGS  -  per-segment capability bits
 * =========================================================================
 */
typedef struct _DXGK_SEGMENTFLAGS
{
    union
    {
        struct
        {
            UINT    Aperture                                : 1;
            UINT    Agp                                     : 1;
            UINT    CpuVisible                              : 1;
            UINT    UseBanking                              : 1;
            UINT    CacheCoherent                           : 1;
            UINT    PitchAlignment                          : 1;
            UINT    PopulatedFromSystemMemory               : 1;
            UINT    PreservedDuringStandby                  : 1;
            UINT    PreservedDuringHibernate                : 1;
            UINT    PartiallyPreservedDuringHibernate       : 1;
            UINT    DirectFlip                              : 1;
            UINT    Use64KBPages                            : 1;
            UINT    ReservedSysMem                          : 1;
            UINT    SupportsCpuHostAperture                 : 1;
            UINT    SupportsCachedCpuHostAperture           : 1;
            UINT    ApplicationTarget                       : 1;
            UINT    VprSupported                            : 1;
            UINT    VprPreservedDuringStandby               : 1;
            UINT    EncryptedPagingSupported                : 1;
            UINT    LocalBudgetGroup                        : 1;
            UINT    NonLocalBudgetGroup                     : 1;
            UINT    PopulatedByReservedDDRByFirmware        : 1;
            UINT    Reserved                                : 10;
        };
        UINT    Value;
    };
} DXGK_SEGMENTFLAGS, *PDXGK_SEGMENTFLAGS;


/* =========================================================================
 * DXGK_SEGMENTDESCRIPTOR
 *
 * Describes one GPU memory segment.  Miniport fills an array of these in
 * DxgkDdiQueryAdapterInfo(DXGKQAITYPE_QUERYSEGMENT).
 * =========================================================================
 */
typedef struct _DXGK_SEGMENTDESCRIPTOR
{
    PHYSICAL_ADDRESS    BaseAddress;            /* segment base (physical)      */
    PHYSICAL_ADDRESS    CpuTranslatedAddress;   /* CPU-accessible base, if any  */
    SIZE_T              Size;                   /* segment size in bytes        */
    UINT                NbOfBanks;
    SIZE_T             *pBankRangeTable;
    SIZE_T              CommitLimit;            /* max committed (aperture segs) */
    DXGK_SEGMENTFLAGS   Flags;
} DXGK_SEGMENTDESCRIPTOR, *PDXGK_SEGMENTDESCRIPTOR;

typedef struct _DXGK_SEGMENTDESCRIPTOR3
{
    DXGK_SEGMENTFLAGS   Flags;
    PHYSICAL_ADDRESS    BaseAddress;
    PHYSICAL_ADDRESS    CpuTranslatedAddress;
    SIZE_T              Size;
    UINT                NbOfBanks;
    SIZE_T             *pBankRangeTable;
    SIZE_T              CommitLimit;
    SIZE_T              SystemMemoryEndAddress;
    SIZE_T              Reserved;               /* documented without a type */
} DXGK_SEGMENTDESCRIPTOR3, *PDXGK_SEGMENTDESCRIPTOR3;

typedef struct _DXGK_CPUHOSTAPERTURE
{
    PHYSICAL_ADDRESS    PhysicalAddress;
    UINT                SizeInPages;
} DXGK_CPUHOSTAPERTURE, *PDXGK_CPUHOSTAPERTURE;

typedef struct _DXGK_SEGMENTDESCRIPTOR4
{
    DXGK_SEGMENTFLAGS           Flags;
    PHYSICAL_ADDRESS            BaseAddress;
    SIZE_T                      Size;
    SIZE_T                      CommitLimit;
    SIZE_T                      SystemMemoryEndAddress;
    union
    {
        PHYSICAL_ADDRESS        CpuTranslatedAddress;
        DXGK_CPUHOSTAPERTURE    CpuHostAperture;
    };
    UINT                        NumInvalidMemoryRanges;
    SIZE_T                      VprRangeStartOffset;
    SIZE_T                      VprRangeSize;
    UINT                        VprAlignment;
    UINT                        NumVprSupported;
    UINT                        VprReserveSize;
    UINT                        NumUEFIFrameBufferRanges;
} DXGK_SEGMENTDESCRIPTOR4, *PDXGK_SEGMENTDESCRIPTOR4;


/* =========================================================================
 * DXGK_QUERYSEGMENTOUT
 *
 * Output structure for DXGKQAITYPE_QUERYSEGMENT.
 * On first call pSegmentDescriptor == NULL; miniport sets NbSegment.
 * On second call dxgkrnl provides the filled-in array.
 * =========================================================================
 */
typedef struct _DXGK_QUERYSEGMENTIN
{
    PHYSICAL_ADDRESS    AgpApertureBase;
    LARGE_INTEGER       AgpApertureSize;
    DXGK_SEGMENTFLAGS   AgpFlags;
} DXGK_QUERYSEGMENTIN, *PDXGK_QUERYSEGMENTIN;

typedef struct _DXGK_QUERYSEGMENTIN4
{
    UINT                PhysicalAdapterIndex;
} DXGK_QUERYSEGMENTIN4, *PDXGK_QUERYSEGMENTIN4;

typedef struct _DXGK_QUERYSEGMENTOUT
{
    UINT                        NbSegment;
    DXGK_SEGMENTDESCRIPTOR     *pSegmentDescriptor;
    UINT                        PagingBufferSegmentId;
    SIZE_T                      PagingBufferSize;
    UINT                        PagingBufferPrivateDataSize;
} DXGK_QUERYSEGMENTOUT, *PDXGK_QUERYSEGMENTOUT;

typedef struct _DXGK_QUERYSEGMENTOUT3
{
    UINT                        NbSegment;
    DXGK_SEGMENTDESCRIPTOR3    *pSegmentDescriptor;
    UINT                        PagingBufferSegmentId;
    SIZE_T                      PagingBufferSize;
    UINT                        PagingBufferPrivateDataSize;
} DXGK_QUERYSEGMENTOUT3, *PDXGK_QUERYSEGMENTOUT3;

typedef struct _DXGK_QUERYSEGMENTOUT4
{
    UINT                        NbSegment;
    BYTE                       *pSegmentDescriptor;     /* step by SegmentDescriptorStride */
    UINT                        PagingBufferSegmentId;
    SIZE_T                      PagingBufferSize;
    UINT                        PagingBufferPrivateDataSize;
    SIZE_T                      SegmentDescriptorStride;
} DXGK_QUERYSEGMENTOUT4, *PDXGK_QUERYSEGMENTOUT4;


/* DXGK_NODEMETADATA and DXGK_ENGINE_TYPE are in d3dkmdt.h. */
#ifdef _DXGK_NODEMETADATA_DEFINED
typedef DXGKARG_GETNODEMETADATA *PDXGKARG_GETNODEMETADATA;
#endif


/* =========================================================================
 * DXGKARG_CREATEDEVICE
 * =========================================================================
 */
typedef struct _DXGK_CREATEDEVICEFLAGS
{
    union
    {
        struct
        {
            UINT    SystemDevice                            : 1;
            UINT    GdiDevice                               : 1;
            UINT    Reserved                                : 29;
            UINT    DXGK_DEVICE_RESERVED0                   : 1;
        };
        UINT    Value;
    };
} DXGK_CREATEDEVICEFLAGS;

typedef struct _DXGK_DEVICEINFOFLAGS
{
    union
    {
        struct
        {
            UINT    GuaranteedDmaBufferContract             : 1;
            UINT    Reserved                                : 31;
        };
        UINT    Value;
    };
} DXGK_DEVICEINFOFLAGS;

typedef struct _DXGK_DEVICEINFO
{
    UINT                    DmaBufferSize;
    UINT                    DmaBufferSegmentSet;
    UINT                    DmaBufferPrivateDataSize;
    UINT                    AllocationListSize;
    UINT                    PatchLocationListSize;
    DXGK_DEVICEINFOFLAGS    Flags;
} DXGK_DEVICEINFO, *PDXGK_DEVICEINFO;

typedef struct _DXGKARG_CREATEDEVICE
{
    HANDLE                  hDevice;        /* in: ours, out: the miniport's */
    DXGK_CREATEDEVICEFLAGS  Flags;
    DXGK_DEVICEINFO        *pInfo;          /* the miniport fills it in */
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_0)
    ULONG                   Pasid;
    HANDLE                  hKmdProcess;
#endif
} DXGKARG_CREATEDEVICE, *PDXGKARG_CREATEDEVICE;


/* =========================================================================
 * DXGKARG_CREATEALLOCATION / DXGKARG_DESTROYALLOCATION
 * =========================================================================
 */
typedef union _DXGK_CREATEALLOCATIONFLAGS
{
    struct
    {
        UINT Resource     : 1;
        UINT Reserved     : 31;
    };
    UINT Value;
} DXGK_CREATEALLOCATIONFLAGS, *PDXGK_CREATEALLOCATIONFLAGS;

typedef struct _DXGKARG_CREATEALLOCATION
{
    PVOID               pPrivateDriverData;
    UINT                PrivateDriverDataSize;
    UINT                NumAllocations;
    DXGK_ALLOCATIONINFO *pAllocationInfo;
    HANDLE              hResource;
    DXGK_CREATEALLOCATIONFLAGS Flags;
} DXGKARG_CREATEALLOCATION, *PDXGKARG_CREATEALLOCATION;

typedef union _DXGK_DESTROYALLOCATIONFLAGS
{
    struct
    {
        UINT DestroyResource  : 1;
        UINT Reserved         : 31;
    };
    UINT Value;
} DXGK_DESTROYALLOCATIONFLAGS, *PDXGK_DESTROYALLOCATIONFLAGS;

typedef struct _DXGKARG_DESTROYALLOCATION
{
    UINT                        NumAllocations;
    CONST HANDLE               *pAllocationList;
    HANDLE                      hResource;
    DXGK_DESTROYALLOCATIONFLAGS Flags;
} DXGKARG_DESTROYALLOCATION, *PDXGKARG_DESTROYALLOCATION;


/* =========================================================================
 * DXGKARG_DESCRIBEALLOCATION
 * =========================================================================
 */
typedef struct _DXGKARG_DESCRIBEALLOCATION
{
    HANDLE                      hAllocation;
    UINT                        Width;
    UINT                        Height;
    D3DDDIFORMAT                Format;
    D3DDDI_MULTISAMPLINGMETHOD  MultisampleMethod;
    D3DDDI_RATIONAL             RefreshRate;
    UINT                        PrivateDriverFormatAttribute;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN8)
    UINT                        Flags;
    D3DDDI_ROTATION             Rotation;
#endif
} DXGKARG_DESCRIBEALLOCATION, *PDXGKARG_DESCRIBEALLOCATION;


/* =========================================================================
 * DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA
 * =========================================================================
 */
/* The types and what goes with each are in d3dkmdt.h (D3DKMDT_...). */

typedef struct _DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA
{
    D3DKMDT_STANDARDALLOCATION_TYPE     StandardAllocationType;
    union
    {
        D3DKMDT_SHAREDPRIMARYSURFACEDATA   *pCreateSharedPrimarySurfaceData;
        D3DKMDT_SHADOWSURFACEDATA          *pCreateShadowSurfaceData;
        D3DKMDT_STAGINGSURFACEDATA         *pCreateStagingSurfaceData;
        D3DKMDT_GDISURFACEDATA             *pCreateGdiSurfaceData;
        PVOID                               pCreateVirtualGpuSurfaceData;
        PVOID                               pCreateFenceStorageData;
    };
    PVOID                               pAllocationPrivateDriverData;
    UINT                                AllocationPrivateDriverDataSize;
    PVOID                               pResourcePrivateDriverData;
    UINT                                ResourcePrivateDriverDataSize;
    UINT                                PhysicalAdapterIndex;
} DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA, *PDXGKARG_GETSTANDARDALLOCATIONDRIVERDATA;


/* =========================================================================
 * DXGKARG_OPENALLOCATION / DXGKARG_CLOSEALLOCATION
 * =========================================================================
 */
typedef struct _DXGK_OPENALLOCATIONINFO
{
    D3DKMT_HANDLE hAllocation;
    CONST VOID *pPrivateDriverData;
    UINT        PrivateDriverDataSize;
    HANDLE      hDeviceSpecificAllocation;  /* out */
} DXGK_OPENALLOCATIONINFO, *PDXGK_OPENALLOCATIONINFO;

typedef struct _DXGK_OPENALLOCATIONFLAGS
{
    union
    {
        struct
        {
            UINT    Create                                  : 1;
            UINT    ReadOnly                                : 1;
            UINT    Reserved                                : 30;
        };
        UINT    Value;
    };
} DXGK_OPENALLOCATIONFLAGS;

typedef struct _DXGKARG_OPENALLOCATION
{
    UINT                        NumAllocations;
    DXGK_OPENALLOCATIONINFO    *pOpenAllocation;
    PVOID                       pPrivateDriverData;
    UINT                        PrivateDriverSize;
    DXGK_OPENALLOCATIONFLAGS    Flags;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN8)
    UINT                        SubresourceIndex;
    SIZE_T                      SubresourceOffset;      /* out */
    UINT                        Pitch;                  /* out */
#endif
} DXGKARG_OPENALLOCATION, *PDXGKARG_OPENALLOCATION;

typedef struct _DXGKARG_CLOSEALLOCATION
{
    UINT            NumAllocations;
    CONST HANDLE   *pOpenHandleList;
} DXGKARG_CLOSEALLOCATION, *PDXGKARG_CLOSEALLOCATION;


/* =========================================================================
 * DXGKARG_PATCH
 * =========================================================================
 */
typedef struct _DXGK_ALLOCATIONLIST
{
    HANDLE hDeviceSpecificAllocation;
    union
    {
        struct
        {
            UINT WriteOperation : 1;
            UINT SegmentId      : 5;
            UINT Reserved       : 26;
        };
        UINT Value;
    };
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_0)
    union
    {
        PHYSICAL_ADDRESS        PhysicalAddress;
        D3DGPU_VIRTUAL_ADDRESS  VirtualAddress;
    };
#else
    PHYSICAL_ADDRESS            PhysicalAddress;
#endif
} DXGK_ALLOCATIONLIST, *PDXGK_ALLOCATIONLIST;

typedef struct _DXGK_PATCHFLAGS
{
    union
    {
        struct
        {
            UINT    Paging                                  : 1;
            UINT    Present                                 : 1;
            UINT    RedirectedPresent                       : 1;
            UINT    NullRendering                           : 1;
            UINT    Reserved                                : 28;
        };
        UINT    Value;
    };
} DXGK_PATCHFLAGS, *PDXGK_PATCHFLAGS;

typedef struct _DXGKARG_PATCH
{
    union
    {
        HANDLE                          hDevice;
        HANDLE                          hContext;
    };
    UINT                                DmaBufferSegmentId;
    PHYSICAL_ADDRESS                    DmaBufferPhysicalAddress;
    VOID                               *pDmaBuffer;
    UINT                                DmaBufferSize;
    UINT                                DmaBufferSubmissionStartOffset;
    UINT                                DmaBufferSubmissionEndOffset;
    VOID                               *pDmaBufferPrivateData;
    UINT                                DmaBufferPrivateDataSize;
    UINT                                DmaBufferPrivateDataSubmissionStartOffset;
    UINT                                DmaBufferPrivateDataSubmissionEndOffset;
    CONST DXGK_ALLOCATIONLIST          *pAllocationList;
    UINT                                AllocationListSize;
    CONST D3DDDI_PATCHLOCATIONLIST     *pPatchLocationList;
    UINT                                PatchLocationListSize;
    UINT                                PatchLocationListSubmissionStart;
    UINT                                PatchLocationListSubmissionLength;
    UINT                                SubmissionFenceId;
    DXGK_PATCHFLAGS                     Flags;
    UINT                                EngineOrdinal;
} DXGKARG_PATCH, *PDXGKARG_PATCH;


/* =========================================================================
 * DXGKARG_SUBMITCOMMAND
 * =========================================================================
 */
typedef struct _DXGK_SUBMITCOMMANDFLAGS
{
    union
    {
        struct
        {
            UINT    Paging                                  : 1;
            UINT    Present                                 : 1;
            UINT    RedirectedPresent                       : 1;
            UINT    NullRendering                           : 1;
            UINT    Flip                                    : 1;
            UINT    FlipWithNoWait                          : 1;
            UINT    ContextSwitch                           : 1;
            UINT    Resubmission                            : 1;
            UINT    VirtualMachineData                      : 1;
            UINT    Reserved                                : 23;
        };
        UINT    Value;
    };
} DXGK_SUBMITCOMMANDFLAGS, *PDXGK_SUBMITCOMMANDFLAGS;

typedef struct _DXGKARG_SUBMITCOMMAND
{
    union
    {
        HANDLE                          hDevice;
        HANDLE                          hContext;
    };
    UINT                                DmaBufferSegmentId;
    PHYSICAL_ADDRESS                    DmaBufferPhysicalAddress;
    UINT                                DmaBufferSize;
    UINT                                DmaBufferSubmissionStartOffset;
    UINT                                DmaBufferSubmissionEndOffset;
    VOID                               *pDmaBufferPrivateData;
    UINT                                DmaBufferPrivateDataSize;
    UINT                                DmaBufferPrivateDataSubmissionStartOffset;
    UINT                                DmaBufferPrivateDataSubmissionEndOffset;
    UINT                                SubmissionFenceId;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID      VidPnSourceId;
    D3DDDI_FLIPINTERVAL_TYPE            FlipInterval;
    DXGK_SUBMITCOMMANDFLAGS             Flags;
    UINT                                EngineOrdinal;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN7)
    D3DGPU_VIRTUAL_ADDRESS              DmaBufferVirtualAddress;
#endif
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN8)
    UINT                                NodeOrdinal;
#endif
} DXGKARG_SUBMITCOMMAND, *PDXGKARG_SUBMITCOMMAND;

/* DXGK_SUBMITCOMMANDFLAGS is further up. */


/* =========================================================================
 * DXGKARG_PREEMPTCOMMAND
 * =========================================================================
 */
typedef struct _DXGKARG_PREEMPTCOMMAND
{
    UINT    PreemptionFenceId;
    UINT    NodeOrdinal;
    UINT    EngineOrdinal;
    UINT    Flags;
} DXGKARG_PREEMPTCOMMAND, *PDXGKARG_PREEMPTCOMMAND;

typedef struct _DXGKARG_CANCELCOMMAND
{
    HANDLE                              hContext;
    VOID                               *pDmaBuffer;
    UINT                                DmaBufferSize;
    UINT                                DmaBufferSubmissionStartOffset;
    UINT                                DmaBufferSubmissionEndOffset;
    VOID                               *pDmaBufferPrivateData;
    UINT                                DmaBufferPrivateDataSize;
    UINT                                DmaBufferPrivateDataSubmissionStartOffset;
    UINT                                DmaBufferPrivateDataSubmissionEndOffset;
    CONST DXGK_ALLOCATIONLIST          *pAllocationList;
    UINT                                AllocationListSize;
    CONST D3DDDI_PATCHLOCATIONLIST     *pPatchLocationList;
    UINT                                PatchLocationListSize;
    UINT                                PatchLocationListSubmissionStart;
    UINT                                PatchLocationListSubmissionLength;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_0)
    D3DGPU_VIRTUAL_ADDRESS              DmaBufferVirtualAddress;
    UINT                                DmaBufferUmdPrivateDataSize;
#endif
} DXGKARG_CANCELCOMMAND, *PDXGKARG_CANCELCOMMAND;


/* =========================================================================
 * DXGKARG_BUILDPAGINGBUFFER
 * =========================================================================
 */
typedef enum _DXGK_BUILDPAGINGBUFFER_OPERATION
{
    DXGK_OPERATION_TRANSFER                     = 0,
    DXGK_OPERATION_FILL                         = 1,
    DXGK_OPERATION_DISCARD_CONTENT              = 2,
    DXGK_OPERATION_READ_PHYSICAL                = 3,
    DXGK_OPERATION_WRITE_PHYSICAL               = 4,
    DXGK_OPERATION_MAP_APERTURE_SEGMENT         = 5,
    DXGK_OPERATION_UNMAP_APERTURE_SEGMENT       = 6,
    DXGK_OPERATION_SPECIAL_LOCK_TRANSFER        = 7,
    DXGK_OPERATION_VIRTUAL_TRANSFER             = 8,
    DXGK_OPERATION_VIRTUAL_FILL                 = 9,
    DXGK_OPERATION_INIT_CONTEXT_RESOURCE        = 10,
    DXGK_OPERATION_UPDATE_PAGE_TABLE            = 11,
    DXGK_OPERATION_FLUSH_TLB                    = 12,
    DXGK_OPERATION_UPDATE_CONTEXT_ALLOCATION    = 13,
    DXGK_OPERATION_COPY_PAGE_TABLE_ENTRIES      = 14,
    DXGK_OPERATION_NOTIFY_RESIDENCY             = 15,
    DXGK_OPERATION_SIGNAL_MONITORED_FENCE       = 16,
    DXGK_OPERATION_MAP_APERTURE_SEGMENT2        = 17,
    DXGK_OPERATION_NOTIFY_FENCE_RESIDENCY       = 18,
    DXGK_OPERATION_MAP_MMU                      = 19,
    DXGK_OPERATION_UNMAP_MMU                    = 20,
    DXGK_OPERATION_NOTIFY_RESIDENCY2            = 21,
    DXGK_OPERATION_NOTIFY_ALLOC                 = 22,
} DXGK_BUILDPAGINGBUFFER_OPERATION;

typedef struct _DXGK_TRANSFERFLAGS
{
    union
    {
        struct
        {
            UINT    Swizzle                                 : 1;
            UINT    Unswizzle                               : 1;
            UINT    AllocationIsIdle                        : 1;
            UINT    TransferStart                           : 1;
            UINT    TransferEnd                             : 1;
            UINT    Reserved                                : 27;
        };
        UINT    Value;
    };
} DXGK_TRANSFERFLAGS;

typedef struct _DXGK_DISCARDCONTENTFLAGS
{
    union
    {
        struct
        {
            UINT    AllocationIsIdle                        : 1;
            UINT    Reserved                                : 31;
        };
        UINT    Value;
    };
} DXGK_DISCARDCONTENTFLAGS;

typedef struct _DXGK_MAPAPERTUREFLAGS
{
    union
    {
        struct
        {
            UINT    CacheCoherent                           : 1;
            UINT    Reserved                                : 31;
        };
        UINT    Value;
    };
} DXGK_MAPAPERTUREFLAGS;

/* One end of a transfer: a place in a segment, or (SegmentId 0) an MDL. */
typedef struct _DXGK_BUILDPAGINGBUFFER_PLACE
{
    UINT                        SegmentId;
    union
    {
        LARGE_INTEGER           SegmentAddress;
        MDL                    *pMdl;
    };
} DXGK_BUILDPAGINGBUFFER_PLACE;

#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_0)
/*
 * GPU page tables (WDDM 2.0).
 *
 * Members, their order and meaning follow Microsoft's public documentation
 * (windows-driver-docs-ddi, d3dkmddi) and its open-source sample driver
 * (graphics-driver-samples, compute-only-sample, MIT). The documentation shows
 * no types. Inferred by us: counts, levels and indices are UINT, sizes, offsets
 * and GPU addresses are 64 bits wide, enumerations count from 0 in the order of
 * the documentation.
 */
typedef enum _DXGK_PAGETABLEUPDATEMODE
{
    DXGK_PAGETABLEUPDATE_CPU_VIRTUAL            = 0,
    DXGK_PAGETABLEUPDATE_GPU_VIRTUAL            = 1,
    DXGK_PAGETABLEUPDATE_GPU_PHYSICAL           = 2,
} DXGK_PAGETABLEUPDATEMODE;

typedef struct _DXGK_QUERYGPUMMUCAPSIN
{
    UINT                        PhysicalAdapterIndex;
} DXGK_QUERYGPUMMUCAPSIN;

typedef struct _DXGK_GPUMMUCAPS
{
    union
    {
        struct
        {
            UINT    ReadOnlyMemorySupported                 : 1;
            UINT    NoExecuteMemorySupported                : 1;
            UINT    ZeroInPteSupported                      : 1;
            UINT    ExplicitPageTableInvalidation           : 1;
            UINT    CacheCoherentMemorySupported            : 1;
            UINT    PageTableUpdateRequireAddressSpaceIdle  : 1;
            UINT    LargePageSupported                      : 1;
            UINT    DualPteSupported                        : 1;
            UINT    AllowNonAlignedLargePageAddress         : 1;
            UINT    SysMem64KBPageSupported                 : 1;
            UINT    InvalidTlbEntriesNotCached              : 1;
            UINT    SysMemLargePageSupported                : 1;
            UINT    CachedPageTables                        : 1;
            UINT    Reserved                                : 19;
        };
        UINT    Value;
    };
    DXGK_PAGETABLEUPDATEMODE    PageTableUpdateMode;
    UINT                        VirtualAddressBitCount;
    UINT                        LeafPageTableSizeFor64KPagesInBytes;
    UINT                        PageTableLevelCount;
    struct
    {
        UINT                    SourcePageTableVaInTransfer : 1;
        UINT                    Reserved                    : 31;
    } LegacyBehaviors;
} DXGK_GPUMMUCAPS;

typedef struct _DXGK_QUERYPAGETABLELEVELDESCIN
{
    UINT                        LevelIndex;             /* 0: the leaf tables */
    UINT                        PhysicalAdapterIndex;
} DXGK_QUERYPAGETABLELEVELDESCIN;

typedef struct _DXGK_PAGE_TABLE_LEVEL_DESC
{
    UINT                        PageTableIndexBitCount;
    UINT                        PageTableSegmentId;
    UINT                        PagingProcessPageTableSegmentId;
    UINT                        PageTableSizeInBytes;
    UINT                        PageTableAlignmentInBytes;
} DXGK_PAGE_TABLE_LEVEL_DESC;

typedef struct _DXGKARGCB_RESERVEGPUVIRTUALADDRESSRANGE
{
    HANDLE                      hDxgkProcess;           /* in  */
    D3DGPU_SIZE_T               SizeInBytes;            /* in  */
    D3DGPU_SIZE_T               Alignment;              /* in  */
    D3DGPU_VIRTUAL_ADDRESS      StartVirtualAddress;    /* out */
    D3DGPU_VIRTUAL_ADDRESS      BaseAddress;            /* in  */
    union
    {
        struct
        {
            UINT                AllowUserModeMapping : 1;
            UINT                Reserved             : 31;
        };
        UINT                    Flags;
    };
} DXGKARGCB_RESERVEGPUVIRTUALADDRESSRANGE;

/* One of the three, by the update mode. */
typedef union _DXGK_PAGETABLEUPDATEADDRESS
{
    VOID                       *CpuVirtual;
    D3DGPU_PHYSICAL_ADDRESS     GpuPhysical;
    D3DGPU_VIRTUAL_ADDRESS      GpuVirtual;
} DXGK_PAGETABLEUPDATEADDRESS;

typedef struct _DXGK_UPDATEPAGETABLEFLAGS
{
    union
    {
        struct
        {
            UINT    Repeat                                  : 1;
            UINT    InitialUpdate                           : 1;
            UINT    NotifyEviction                          : 1;
            UINT    Use64KBPages                            : 1;
            UINT    Reserved                                : 28;
        };
        UINT    Value;
    };
} DXGK_UPDATEPAGETABLEFLAGS;

typedef enum _DXGK_MEMORY_TRANSFER_DIRECTION
{
    DXGK_MEMORY_TRANSFER_LOCAL_TO_SYSTEM        = 0,
    DXGK_MEMORY_TRANSFER_SYSTEM_TO_LOCAL        = 1,
    DXGK_MEMORY_TRANSFER_LOCAL_TO_LOCAL         = 2,
} DXGK_MEMORY_TRANSFER_DIRECTION;

typedef struct _DXGK_TRANSFERVIRTUALFLAGS
{
    union
    {
        struct
        {
            UINT    Src64KBPages                            : 1;
            UINT    Dst64KBPages                            : 1;
            UINT    Reserved                                : 30;
        };
        UINT    Value;
    };
} DXGK_TRANSFERVIRTUALFLAGS;

typedef struct _DXGK_BUILDPAGINGBUFFER_TRANSFERVIRTUAL
{
    HANDLE                          hAllocation;
    UINT64                          AllocationOffsetInBytes;
    UINT64                          TransferSizeInBytes;
    D3DGPU_VIRTUAL_ADDRESS          SourceVirtualAddress;
    D3DGPU_VIRTUAL_ADDRESS          DestinationVirtualAddress;
    D3DGPU_VIRTUAL_ADDRESS          SourcePageTable;
    DXGK_MEMORY_TRANSFER_DIRECTION  TransferDirection;
    DXGK_TRANSFERVIRTUALFLAGS       Flags;
    D3DGPU_VIRTUAL_ADDRESS          DestinationPageTable;
} DXGK_BUILDPAGINGBUFFER_TRANSFERVIRTUAL;

typedef struct _DXGK_BUILDPAGINGBUFFER_FILLVIRTUAL
{
    HANDLE                          hAllocation;
    UINT64                          AllocationOffsetInBytes;
    UINT64                          FillSizeInBytes;
    UINT                            FillPattern;
    D3DGPU_VIRTUAL_ADDRESS          DestinationVirtualAddress;
} DXGK_BUILDPAGINGBUFFER_FILLVIRTUAL;

typedef struct _DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE
{
    UINT                            PageTableLevel;
    HANDLE                          hAllocation;
    DXGK_PAGETABLEUPDATEADDRESS     PageTableAddress;
    DXGK_PTE                       *pPageTableEntries;
    UINT                            StartIndex;
    UINT                            NumPageTableEntries;
    UINT                            Reserved0;
    DXGK_UPDATEPAGETABLEFLAGS       Flags;
    UINT64                          DriverProtection;
    UINT64                          AllocationOffsetInBytes;
    HANDLE                          hProcess;
    DXGK_PAGETABLEUPDATEMODE        UpdateMode;
    DXGK_PTE                       *pPageTableEntries64KB;
    D3DGPU_VIRTUAL_ADDRESS          FirstPteVirtualAddress;
} DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE;

typedef struct _DXGK_BUILDPAGINGBUFFER_FLUSHTLB
{
    D3DGPU_PHYSICAL_ADDRESS         RootPageTableAddress;
    HANDLE                          hProcess;
    D3DGPU_VIRTUAL_ADDRESS          StartVirtualAddress;
    D3DGPU_VIRTUAL_ADDRESS          EndVirtualAddress;      /* both 0: everything */
} DXGK_BUILDPAGINGBUFFER_FLUSHTLB;
#endif /* WDDM 2.0 */

/*
 * The documentation gives no size for the union, so where hSystemContext and
 * what follows it lie is our best reading, not proven.
 */
typedef struct _DXGKARG_BUILDPAGINGBUFFER
{
    VOID                               *pDmaBuffer;
    UINT                                DmaSize;
    VOID                               *pDmaBufferPrivateData;
    UINT                                DmaBufferPrivateDataSize;
    DXGK_BUILDPAGINGBUFFER_OPERATION    Operation;
    UINT                                MultipassOffset;
    union
    {
        struct
        {
            HANDLE                          hAllocation;
            UINT                            TransferOffset;
            SIZE_T                          TransferSize;
            DXGK_BUILDPAGINGBUFFER_PLACE    Source;
            DXGK_BUILDPAGINGBUFFER_PLACE    Destination;
            DXGK_TRANSFERFLAGS              Flags;
            UINT                            MdlOffset;
        } Transfer;
        struct
        {
            HANDLE                          hAllocation;
            SIZE_T                          FillSize;
            UINT                            FillPattern;
            struct
            {
                UINT                        SegmentId;
                LARGE_INTEGER               SegmentAddress;
            } Destination;
        } Fill;
        struct
        {
            HANDLE                          hAllocation;
            DXGK_DISCARDCONTENTFLAGS        Flags;
            UINT                            SegmentId;
            PHYSICAL_ADDRESS                SegmentAddress;
        } DiscardContent;
        struct
        {
            UINT                            SegmentId;
            PHYSICAL_ADDRESS                PhysicalAddress;
        } ReadPhysical;
        struct
        {
            UINT                            SegmentId;
            PHYSICAL_ADDRESS                PhysicalAddress;
        } WritePhysical;
        struct
        {
            HANDLE                          hDevice;
            HANDLE                          hAllocation;
            UINT                            SegmentId;
            SIZE_T                          OffsetInPages;
            SIZE_T                          NumberOfPages;
            MDL                            *pMdl;
            DXGK_MAPAPERTUREFLAGS           Flags;
            ULONG                           MdlOffset;
        } MapApertureSegment;
        struct
        {
            HANDLE                          hDevice;
            HANDLE                          hAllocation;
            UINT                            SegmentId;
            SIZE_T                          OffsetInPages;
            SIZE_T                          NumberOfPages;
            PHYSICAL_ADDRESS                DummyPage;
        } UnmapApertureSegment;
        struct
        {
            HANDLE                          hAllocation;
            UINT                            TransferOffset;
            SIZE_T                          TransferSize;
            DXGK_BUILDPAGINGBUFFER_PLACE    Source;
            DXGK_BUILDPAGINGBUFFER_PLACE    Destination;
            DXGK_TRANSFERFLAGS              Flags;
            UINT                            SwizzlingRangeId;
            UINT                            SwizzlingRangeData;
        } SpecialLockTransfer;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN8)
        struct
        {
            HANDLE                          hAllocation;
            struct
            {
                UINT                        SegmentId;
                union
                {
                    PHYSICAL_ADDRESS        SegmentAddress;
                    MDL                    *pMdl;
                };
                PVOID                       VirtualAddress;
                D3DGPU_VIRTUAL_ADDRESS      GpuVirtualAddress;
            } Destination;
        } InitContextResource;
#endif
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_0)
        DXGK_BUILDPAGINGBUFFER_TRANSFERVIRTUAL      TransferVirtual;
        DXGK_BUILDPAGINGBUFFER_FILLVIRTUAL          FillVirtual;
        DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE      UpdatePageTable;
        DXGK_BUILDPAGINGBUFFER_FLUSHTLB             FlushTlb;
#endif
    };
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN8)
    HANDLE                              hSystemContext;
#endif
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_0)
    D3DGPU_VIRTUAL_ADDRESS              DmaBufferGpuVirtualAddress;
    UINT                                DmaBufferWriteOffset;
#endif
} DXGKARG_BUILDPAGINGBUFFER, *PDXGKARG_BUILDPAGINGBUFFER;

/* DXGK_ALLOCATIONLIST is further up. */
typedef D3DDDI_PATCHLOCATIONLIST DXGK_PATCHLOCATIONLIST, *PDXGK_PATCHLOCATIONLIST;


/* =========================================================================
 * DXGKARG_SETPALETTE
 * =========================================================================
 * Defined in d3dkmdt.h (included via d3dkmdt.h -> this file).
 * We only add the pointer typedef here.
 */
typedef DXGKARG_SETPALETTE *PDXGKARG_SETPALETTE;


/* =========================================================================
 * DXGKARG_SETPOINTERPOSITION / DXGKARG_SETPOINTERSHAPE
 * =========================================================================
 */
typedef struct _DXGKARG_SETPOINTERPOSITION
{
    D3DDDI_VIDEO_PRESENT_SOURCE_ID  VidPnSourceId;
    INT     X;
    INT     Y;
    struct {
        UINT    Visible  : 1;
        UINT    Procedural : 1;
        UINT    Reserved : 30;
    } Flags;
} DXGKARG_SETPOINTERPOSITION, *PDXGKARG_SETPOINTERPOSITION;

typedef struct _DXGK_POINTERINFO
{
    union
    {
        struct
        {
            UINT    Monochrome  : 1;
            UINT    Color       : 1;
            UINT    MaskedColor : 1;
            UINT    Reserved    : 29;
        };
        UINT    Value;
    };
} DXGK_POINTERINFO;

typedef struct _DXGKARG_SETPOINTERSHAPE
{
    DXGK_POINTERINFO                Flags;
    UINT                            Width;
    UINT                            Height;
    UINT                            Pitch;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID  VidPnSourceId;
    CONST VOID                     *pPixels;
    UINT                            XHot;
    UINT                            YHot;
} DXGKARG_SETPOINTERSHAPE, *PDXGKARG_SETPOINTERSHAPE;


/* =========================================================================
 * DXGKARG_ESCAPE
 * =========================================================================
 */
typedef struct _DXGKARG_ESCAPE
{
    HANDLE                          hDevice;
    D3DDDI_ESCAPEFLAGS              Flags;
    PVOID                           pPrivateDriverData;
    UINT                            PrivateDriverDataSize;
    HANDLE                          hContext;
#if defined(DXGKDDI_INTERFACE_VERSION_WDDM2_2) && (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_2)
    HANDLE                          hKmdProcessHandle;
#endif
} DXGKARG_ESCAPE, *PDXGKARG_ESCAPE;


/* =========================================================================
 * DXGKARG_COLLECTDBGINFO
 * =========================================================================
 */
typedef struct _DXGKARG_COLLECTDBGINFO_EXT
{
    UINT    BucketingKey;
    UINT    CurrentDmaBufferOffset;
    UINT    Reserved2;
    UINT    Reserved3;
    UINT    Reserved4;
    UINT    Reserved5;
    UINT    Reserved6;
    UINT    Reserved7;
} DXGKARG_COLLECTDBGINFO_EXT, *PDXGKARG_COLLECTDBGINFO_EXT;

typedef struct _DXGKARG_COLLECTDBGINFO
{
    UINT                            Reason;
    PVOID                           pBuffer;
    SIZE_T                          BufferSize;
    DXGKARG_COLLECTDBGINFO_EXT     *pExtension;
} DXGKARG_COLLECTDBGINFO, *PDXGKARG_COLLECTDBGINFO;


/* =========================================================================
 * DXGKARG_QUERYCURRENTFENCE
 * =========================================================================
 */
typedef struct _DXGKARG_QUERYCURRENTFENCE
{
    UINT    CurrentFence;   /* out: latest fence completed by GPU */
    UINT    NodeOrdinal;
    UINT    EngineOrdinal;
} DXGKARG_QUERYCURRENTFENCE, *PDXGKARG_QUERYCURRENTFENCE;


/* =========================================================================
 * DXGKARG_ISSUPPORTEDVIDPN
 * =========================================================================
 */
typedef struct _DXGKARG_ISSUPPORTEDVIDPN
{
    D3DKMDT_HVIDPN  hDesiredVidPn;
    BOOLEAN         IsVidPnSupported;   /* out */
} DXGKARG_ISSUPPORTEDVIDPN, *PDXGKARG_ISSUPPORTEDVIDPN;


/* =========================================================================
 * DXGKARG_RECOMMENDFUNCTIONALVIDPN
 * =========================================================================
 */
typedef struct _DXGKARG_RECOMMENDFUNCTIONALVIDPN
{
    UINT                                    NumberOfVidPnTargets;
    CONST D3DDDI_VIDEO_PRESENT_TARGET_ID   *pVidPnTargetPrioritizationVector;
    D3DKMDT_HVIDPN                          hRecommendedFunctionalVidPn;
    UINT                                    RequestReason;  /* DXGK_RECOMMENDFUNCTIONALVIDPN_REASON */
    PVOID                                   pPrivateDriverData;
    UINT                                    PrivateDriverDataSize;
} DXGKARG_RECOMMENDFUNCTIONALVIDPN, *PDXGKARG_RECOMMENDFUNCTIONALVIDPN;


/* =========================================================================
 * DXGKARG_ENUMVIDPNCOFUNCMODALITY
 * =========================================================================
 */
/* D3DKMDT_ENUMCOFUNCMODALITY_PIVOT_TYPE is defined in d3dkmdt.h */

typedef struct _D3DKMDT_ENUMCOFUNCMODALITY_PIVOT_VIDPNSOURCE
{
    D3DDDI_VIDEO_PRESENT_SOURCE_ID       VidPnSourceId;
    D3DKMDT_VIDEO_PRESENT_SOURCE_MODE_ID VidPnPinnedSourceModeId;
} D3DKMDT_ENUMCOFUNCMODALITY_PIVOT_VIDPNSOURCE;

typedef struct _D3DKMDT_ENUMCOFUNCMODALITY_PIVOT_VIDPNTARGET
{
    D3DDDI_VIDEO_PRESENT_TARGET_ID       VidPnTargetId;
    D3DKMDT_VIDEO_PRESENT_TARGET_MODE_ID VidPnPinnedTargetModeId;
} D3DKMDT_ENUMCOFUNCMODALITY_PIVOT_VIDPNTARGET;

typedef struct _D3DKMDT_VIDPN_PRESENT_PATH_COFUNCMODALITY_PIVOT
{
    D3DKMDT_ENUMCOFUNCMODALITY_PIVOT_TYPE Type;
    union
    {
        D3DKMDT_ENUMCOFUNCMODALITY_PIVOT_VIDPNSOURCE    VidPnSource;
        D3DKMDT_ENUMCOFUNCMODALITY_PIVOT_VIDPNTARGET    VidPnTarget;
    };
} D3DKMDT_VIDPN_PRESENT_PATH_COFUNCMODALITY_PIVOT;

typedef struct _DXGKARG_ENUMVIDPNCOFUNCMODALITY
{
    D3DKMDT_HVIDPN                                      hConstrainingVidPn;
    D3DKMDT_ENUMCOFUNCMODALITY_PIVOT_TYPE               EnumPivotType;
    union {
        D3DDDI_VIDEO_PRESENT_SOURCE_ID                  VidPnSourceId;
        D3DDDI_VIDEO_PRESENT_TARGET_ID                  VidPnTargetId;
    } EnumPivot;
} DXGKARG_ENUMVIDPNCOFUNCMODALITY, *PDXGKARG_ENUMVIDPNCOFUNCMODALITY;


/* =========================================================================
 * DXGKARG_SETVIDPNSOURCEADDRESS
 * =========================================================================
 */
typedef struct _DXGK_SETVIDPNSOURCEADDRESS_FLAGS
{
    union
    {
        struct
        {
            UINT ModeChange               : 1;
            UINT FlipImmediate            : 1;
            UINT FlipOnNextVSync          : 1;
            UINT FlipStereo               : 1;
            UINT FlipStereoTemporaryMono  : 1;
            UINT FlipStereoPreferRight    : 1;
            UINT SharedPrimaryTransition  : 1;
            UINT IndependentFlipExclusive : 1;
            UINT MoveFlip                 : 1;
            UINT Reserved                 : 23;
        };
        UINT Value;
    };
} DXGK_SETVIDPNSOURCEADDRESS_FLAGS, *PDXGK_SETVIDPNSOURCEADDRESS_FLAGS;

typedef struct _DXGKARG_SETVIDPNSOURCEADDRESS
{
    D3DDDI_VIDEO_PRESENT_SOURCE_ID      VidPnSourceId;
    UINT                                PrimarySegment;
    PHYSICAL_ADDRESS                    PrimaryAddress;
    HANDLE                              hAllocation;
    UINT                                ContextCount;
    HANDLE                              Context[1 + D3DDDI_MAX_BROADCAST_CONTEXT];
    DXGK_SETVIDPNSOURCEADDRESS_FLAGS    Flags;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM1_3)
    UINT                                Duration;
#endif
} DXGKARG_SETVIDPNSOURCEADDRESS, *PDXGKARG_SETVIDPNSOURCEADDRESS;


/* =========================================================================
 * DXGKARG_SETVIDPNSOURCEVISIBILITY
 * =========================================================================
 */
typedef struct _DXGKARG_SETVIDPNSOURCEVISIBILITY
{
    D3DDDI_VIDEO_PRESENT_SOURCE_ID  VidPnSourceId;
    BOOLEAN                         Visible;
} DXGKARG_SETVIDPNSOURCEVISIBILITY, *PDXGKARG_SETVIDPNSOURCEVISIBILITY;


/* =========================================================================
 * DXGKARG_COMMITVIDPN
 * =========================================================================
 */
typedef struct _DXGKARG_COMMITVIDPN_FLAGS
{
    UINT PathPowerTransition    : 1;
    UINT PathPoweredOff         : 1;
    UINT Reserved               : 30;
} DXGKARG_COMMITVIDPN_FLAGS;

typedef struct _DXGKARG_COMMITVIDPN
{
    D3DKMDT_HVIDPN                      hFunctionalVidPn;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID      AffectedVidPnSourceId;
    D3DKMDT_MONITOR_CONNECTIVITY_CHECKS MonitorConnectivityChecks;
    HANDLE                              hPrimaryAllocation;
    DXGKARG_COMMITVIDPN_FLAGS           Flags;
} DXGKARG_COMMITVIDPN, *PDXGKARG_COMMITVIDPN;


/* =========================================================================
 * DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH
 * =========================================================================
 */
typedef struct _DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH
{
    D3DKMDT_VIDPN_PRESENT_PATH  VidPnPresentPathInfo;
} DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH, *PDXGKARG_UPDATEACTIVEVIDPNPRESENTPATH;


/* =========================================================================
 * DXGKARG_RECOMMENDMONITORMODES
 * =========================================================================
 */

/* Forward declaration; full definition in VidPN management headers. */
typedef struct _DXGK_MONITORSOURCEMODESET_INTERFACE
    DXGK_MONITORSOURCEMODESET_INTERFACE;

typedef struct _DXGKARG_RECOMMENDMONITORMODES
{
    D3DDDI_VIDEO_PRESENT_TARGET_ID              VideoPresentTargetId;
    D3DKMDT_HMONITORSOURCEMODESET               hMonitorSourceModeSet;
    CONST DXGK_MONITORSOURCEMODESET_INTERFACE  *pMonitorSourceModeSetInterface;
} DXGKARG_RECOMMENDMONITORMODES, *PDXGKARG_RECOMMENDMONITORMODES;


/* =========================================================================
 * DXGKARG_RECOMMENDVIDPNTOPOLOGY
 * =========================================================================
 */

/* Forward declaration; full definition in VidPN topology headers. */
typedef struct _DXGK_VIDPNTOPOLOGY_INTERFACE DXGK_VIDPNTOPOLOGY_INTERFACE;

typedef struct _DXGKARG_RECOMMENDVIDPNTOPOLOGY
{
    D3DKMDT_HVIDPN                  hVidPn;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID  VidPnSourceId;
    UINT                            RequestReason;  /* DXGK_RECOMMENDVIDPNTOPOLOGY_REASON */
    D3DKMDT_HVIDPNTOPOLOGY          hFallbackTopology;
} DXGKARG_RECOMMENDVIDPNTOPOLOGY, *PDXGKARG_RECOMMENDVIDPNTOPOLOGY;


/* =========================================================================
 * DXGKARG_GETSCANLINE
 * =========================================================================
 */
typedef struct _DXGKARG_GETSCANLINE
{
    D3DDDI_VIDEO_PRESENT_TARGET_ID  VidPnTargetId;
    BOOLEAN                         InVerticalBlank;    /* out */
    UINT                            ScanLine;           /* out */
} DXGKARG_GETSCANLINE, *PDXGKARG_GETSCANLINE;


/* =========================================================================
 * DXGKARG_CONTROLINTERRUPT
 * =========================================================================
 */
typedef struct _DXGKARG_CONTROLINTERRUPT
{
    ULONG                           InterruptType;  /* DXGK_INTERRUPT_* constant */
    D3DDDI_VIDEO_PRESENT_SOURCE_ID  VidPnSourceId;
    BOOLEAN                         EnableInterrupt;
} DXGKARG_CONTROLINTERRUPT, *PDXGKARG_CONTROLINTERRUPT;


/* =========================================================================
 * DXGKARG_CREATECONTEXT
 * =========================================================================
 */
typedef struct _DXGK_CREATECONTEXTFLAGS
{
    union
    {
        struct
        {
            UINT    SystemContext                           : 1;
            UINT    GdiContext                              : 1;
            UINT    VirtualAddressing                       : 1;
            UINT    SystemProtectedContext                  : 1;
            UINT    HwQueueSupported                        : 1;
            UINT    TestContext                             : 1;
            UINT    Reserved                                : 26;
        };
        UINT    Value;
    };
} DXGK_CREATECONTEXTFLAGS;

/*
 * DXGK_CONTEXTINFO
 *
 * DMA buffer geometry returned by the miniport via DxgkDdiCreateContext.
 * Governs the size of the DMA command buffer and the auxiliary lists that
 * dxgkrnl allocates for the context's execution ring.
 *
 * Matches the Vista WDK layout (WDDM 1.0).
 */
typedef struct _DXGK_CONTEXTINFO_CAPS
{
    union
    {
        struct
        {
            UINT    NoPatchingRequired                      : 1;
            UINT    DriverManagesResidency                  : 1;
            UINT    UseIoMmu                                : 1;
            UINT    Reserved                                : 29;
        };
        UINT    Value;
    };
} DXGK_CONTEXTINFO_CAPS;

typedef struct _DXGK_CONTEXTINFO
{
    UINT                    DmaBufferSize;              /* bytes per DMA command buffer        */
    UINT                    DmaBufferSegmentSet;        /* segment bitmask for DMA buffer      */
    UINT                    DmaBufferPrivateDataSize;   /* private data appended to DMA buffer */
    UINT                    AllocationListSize;         /* entries in the allocation list      */
    UINT                    PatchLocationListSize;      /* entries in the patch location list  */
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN7)
    UINT                    Reserved;
#endif
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_0)
    DXGK_CONTEXTINFO_CAPS   Caps;
    UINT                    PagingCompanionNodeId;
#endif
} DXGK_CONTEXTINFO, *PDXGK_CONTEXTINFO;

#ifndef DXGK_ALLOCATION_LIST_SIZE_GDICONTEXT
#define DXGK_ALLOCATION_LIST_SIZE_GDICONTEXT 256
#endif

typedef struct _DXGKARG_CREATECONTEXT
{
    /*
     * hContext (in/out):
     *   IN:  dxgkrnl passes a kernel-mode token identifying the context
     *        (the DXGKRNL_CONTEXT pointer cast to HANDLE).
     *   OUT: the miniport overwrites this with its own opaque per-context
     *        handle, which dxgkrnl stores as hMiniportContext.
     *
     * This matches the Vista WDK (WDDM 1.0) DXGKARG_CREATECONTEXT layout.
     */
    HANDLE                      hContext;

    UINT                        NodeOrdinal;
    UINT                        EngineAffinity;
    DXGK_CREATECONTEXTFLAGS     Flags;
    PVOID                       pPrivateDriverData;
    UINT                        PrivateDriverDataSize;

    /*
     * ContextInfo (out):
     *   The miniport writes DMA buffer geometry here on successful return.
     *   dxgkrnl reads it to set up the submission ring for this context.
     */
    DXGK_CONTEXTINFO            ContextInfo;
} DXGKARG_CREATECONTEXT, *PDXGKARG_CREATECONTEXT;


/* =========================================================================
 * DXGKARG_DESTROYCONTEXT
 * =========================================================================
 */
typedef struct _DXGKARG_DESTROYCONTEXT
{
    HANDLE  hContext;
} DXGKARG_DESTROYCONTEXT, *PDXGKARG_DESTROYCONTEXT;


/* =========================================================================
 * DXGKARG_PRESENT / DXGKARG_RENDER
 * =========================================================================
 */
typedef struct _DXGK_PRESENTFLAGS
{
    union
    {
        struct
        {
            UINT    Blt                                     : 1;
            UINT    ColorFill                               : 1;
            UINT    Flip                                    : 1;
            UINT    FlipWithNoWait                          : 1;
            UINT    SrcColorKey                             : 1;
            UINT    DstColorKey                             : 1;
            UINT    LinearToSrgb                            : 1;
            UINT    Rotate                                  : 1;
            UINT    FlipStereo                              : 1;
            UINT    FlipStereoTemporaryMono                 : 1;
            UINT    FlipStereoPreferRight                   : 1;
            UINT    BltStereoUseRight                       : 1;
            UINT    FlipWithMultiPlaneOverlay               : 1;
            UINT    RedirectedFlip                          : 1;
            UINT    Reserved                                : 18;
        };
        UINT    Value;
    };
} DXGK_PRESENTFLAGS;

#ifndef DXGK_PRESENT_SOURCE_INDEX
#define DXGK_PRESENT_SOURCE_INDEX 1
#endif

#ifndef DXGK_PRESENT_DESTINATION_INDEX
#define DXGK_PRESENT_DESTINATION_INDEX 2
#endif

typedef struct _DXGKARG_PRESENT
{
    PVOID                       pDmaBuffer;
    UINT                        DmaSize;
    PVOID                       pDmaBufferPrivateData;
    UINT                        DmaBufferPrivateDataSize;
    union
    {
        DXGK_ALLOCATIONLIST        *pAllocationList;
        PVOID                       pAllocationInfo;
        PVOID                       pPresentMultiPlaneOverlayInfo;
    };
    D3DDDI_PATCHLOCATIONLIST   *pPatchLocationListOut;
    UINT                        PatchLocationListOutSize;
    UINT                        MultipassOffset;
    UINT                        Color;
    RECT                        DstRect;
    RECT                        SrcRect;
    UINT                        SubRectCnt;
    CONST RECT                 *pDstSubRects;
    D3DDDI_FLIPINTERVAL_TYPE    FlipInterval;
    DXGK_PRESENTFLAGS           Flags;
    UINT                        DmaBufferSegmentId;
    PHYSICAL_ADDRESS            DmaBufferPhysicalAddress;
    union
    {
        UINT                    Reserved;
        D3DGPU_VIRTUAL_ADDRESS  DmaBufferGpuVirtualAddress;
    };
    UINT                        NumSrcAllocations;
    UINT                        NumDstAllocations;
    UINT                        PrivateDriverDataSize;
    PVOID                       pPrivateDriverData;
} DXGKARG_PRESENT, *PDXGKARG_PRESENT;

typedef struct _DXGKARG_RENDER
{
    CONST VOID                 *pCommand;
    UINT                        CommandLength;
    PVOID                       pDmaBuffer;
    UINT                        DmaSize;
    PVOID                       pDmaBufferPrivateData;
    UINT                        DmaBufferPrivateDataSize;
    DXGK_ALLOCATIONLIST        *pAllocationList;
    UINT                        AllocationListSize;
    D3DDDI_PATCHLOCATIONLIST   *pPatchLocationListIn;
    UINT                        PatchLocationListInSize;
    D3DDDI_PATCHLOCATIONLIST   *pPatchLocationListOut;
    UINT                        PatchLocationListOutSize;
    UINT                        MultipassOffset;
    UINT                        DmaBufferSegmentId;
    PHYSICAL_ADDRESS            DmaBufferPhysicalAddress;
} DXGKARG_RENDER, *PDXGKARG_RENDER;


/* =========================================================================
 * DXGKARG_ACQUIRESWIZZLINGRANGE / DXGKARG_RELEASESWIZZLINGRANGE
 * =========================================================================
 */
typedef struct _DXGKARG_ACQUIRESWIZZLINGRANGE
{
    HANDLE              hAllocation;
    UINT                PrivateDriverData;
    UINT                RangeId;
    UINT                SegmentId;
    SIZE_T              RangeSize;
    PHYSICAL_ADDRESS    CPUTranslatedAddress;   /* in, out */
} DXGKARG_ACQUIRESWIZZLINGRANGE, *PDXGKARG_ACQUIRESWIZZLINGRANGE;

typedef struct _DXGKARG_RELEASESWIZZLINGRANGE
{
    HANDLE  hAllocation;
    UINT    PrivateDriverData;
    UINT    RangeId;
} DXGKARG_RELEASESWIZZLINGRANGE, *PDXGKARG_RELEASESWIZZLINGRANGE;


/* =========================================================================
 * DXGKARG_SETDISPLAYPRIVATEDRIVERFORMAT
 * =========================================================================
 */
typedef struct _DXGKARG_SETDISPLAYPRIVATEDRIVERFORMAT
{
    D3DDDI_VIDEO_PRESENT_SOURCE_ID  VidPnSourceId;
    HANDLE                          PrimaryAllocation;
    UINT                            PrivateDriverFormatAttribute;
} DXGKARG_SETDISPLAYPRIVATEDRIVERFORMAT, *PDXGKARG_SETDISPLAYPRIVATEDRIVERFORMAT;


/* =========================================================================
 * DXGKARG_QUERYVIDPNHWCAPABILITY  (WDDM 1.1 / Win7)
 * =========================================================================
 */
typedef struct _DXGK_VIDPN_HW_CAPABILITY
{
    union
    {
        struct
        {
            UINT    DriverRotation                  : 1;
            UINT    DriverScaling                   : 1;
            UINT    DriverCloning                   : 1;
            UINT    DriverColorConvert              : 1;
            UINT    DriverLinkedAdapaterOutput      : 1;
            UINT    DriverRemoteDisplay             : 1;
            UINT    Reserved                        : 26;
        };
        UINT    Value;
    };
} DXGK_VIDPN_HW_CAPABILITY;

typedef struct _DXGKARG_QUERYVIDPNHWCAPABILITY
{
    D3DKMDT_HVIDPN                  hFunctionalVidPn;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID  SourceId;
    D3DDDI_VIDEO_PRESENT_TARGET_ID  TargetId;
    DXGK_VIDPN_HW_CAPABILITY        VidPnHWCaps;    /* out */
} DXGKARG_QUERYVIDPNHWCAPABILITY, *PDXGKARG_QUERYVIDPNHWCAPABILITY;


/* =========================================================================
 * DXGKARG_GETMULTISAMPLEANALYSISMASK
 * =========================================================================
 */
typedef struct _DXGKARG_GETMULTISAMPLEANALYSISMASK
{
    HANDLE  hAllocation;
    UINT    SubResourceIndex;
    UINT    MultiSampleCount;
    UINT    AnalysisMask;   /* out */
} DXGKARG_GETMULTISAMPLEANALYSISMASK, *PDXGKARG_GETMULTISAMPLEANALYSISMASK;


/* =========================================================================
 * DXGKARG_QUERYENGINESTATUS / DXGKARG_RESETENGINE  (WDDM 1.1 / Win7 TDR)
 * =========================================================================
 */
typedef struct _DXGK_ENGINESTATUS
{
    union
    {
        struct
        {
            UINT    Responsive                              : 1;
            UINT    Reserved                                : 31;
        };
        UINT    Value;
    };
} DXGK_ENGINESTATUS;

typedef struct _DXGKARG_QUERYENGINESTATUS
{
    UINT                NodeOrdinal;
    UINT                EngineOrdinal;
    DXGK_ENGINESTATUS   EngineStatus;       /* out */
} DXGKARG_QUERYENGINESTATUS, *PDXGKARG_QUERYENGINESTATUS;

typedef struct _DXGKARG_RESETENGINE
{
    UINT    NodeOrdinal;
    UINT    EngineOrdinal;
    UINT    LastAbortedFenceId; /* out */
} DXGKARG_RESETENGINE, *PDXGKARG_RESETENGINE;


/* =========================================================================
 * DXGKARG_QUERYPHYSICALADAPTERINFO  (WDDM 2.0+ placeholder)
 * =========================================================================
 */
typedef struct _DXGKARG_QUERYPHYSICALADAPTERINFO
{
    UINT    Type;
    PVOID   pOutputData;
    UINT    OutputDataSize;
} DXGKARG_QUERYPHYSICALADAPTERINFO, *PDXGKARG_QUERYPHYSICALADAPTERINFO;


/* =========================================================================
 * DXGKARGCB_NOTIFY_INTERRUPT_DATA
 *
 * Describes the GPU event passed to DxgkCbNotifyInterrupt.
 * =========================================================================
 */
typedef struct _DXGKCB_NOTIFY_INTERRUPT_DATA_FLAGS
{
    union
    {
        struct
        {
            UINT    ValidPhysicalAdapterMask                : 1;
            UINT    HsyncFlipCompletion                     : 1;
            UINT    EvaluateLegacyMonitoredFences           : 1;
            UINT    Reserved                                : 29;
        };
        UINT    Value;
    };
} DXGKCB_NOTIFY_INTERRUPT_DATA_FLAGS;

/*
 * Only the members we read. The union is bigger in newer versions, so don't
 * read Flags before the rest of the union is described here.
 */
typedef struct _DXGKARGCB_NOTIFY_INTERRUPT_DATA
{
    DXGK_INTERRUPT_TYPE InterruptType;
    union
    {
        struct
        {
            UINT                            SubmissionFenceId;
            UINT                            NodeOrdinal;
            UINT                            EngineOrdinal;
        } DmaCompleted;
        struct
        {
            UINT                            PreemptionFenceId;
            UINT                            LastCompletedFenceId;
            UINT                            NodeOrdinal;
            UINT                            EngineOrdinal;
        } DmaPreempted;
        struct
        {
            UINT                            FaultedFenceId;
            NTSTATUS                        Status;
            UINT                            NodeOrdinal;
            UINT                            EngineOrdinal;
        } DmaFaulted;
        struct
        {
            D3DDDI_VIDEO_PRESENT_TARGET_ID  VidPnTargetId;
            PHYSICAL_ADDRESS                PhysicalAddress;
            UINT                            PhysicalAdapterMask;
        } CrtcVsync;
        struct
        {
            D3DDDI_VIDEO_PRESENT_TARGET_ID  VidPnTargetId;
        } DisplayOnlyVsync;
        struct
        {
            D3DDDI_VIDEO_PRESENT_TARGET_ID  VidPnTargetId;
            UINT                            PhysicalAdapterMask;
            UINT                            MultiPlaneOverlayVsyncInfoCount;
            VOID                           *pMultiPlaneOverlayVsyncInfo;
        } CrtcVsyncWithMultiPlaneOverlay;
        struct      /* DXGKARGCB_PRESENT_DISPLAYONLY_PROGRESS (dispmprt.h) */
        {
            D3DDDI_VIDEO_PRESENT_SOURCE_ID  VidPnSourceId;
            UINT                            ProgressId;
        } DisplayOnlyPresentProgress;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_0)
        struct      /* more follows that we don't use; its types aren't documented */
        {
            UINT                            FaultedFenceId;
        } DmaPageFaulted;
#endif
    };
    DXGKCB_NOTIFY_INTERRUPT_DATA_FLAGS      Flags;
} DXGKARGCB_NOTIFY_INTERRUPT_DATA, *PDXGKARGCB_NOTIFY_INTERRUPT_DATA;


/* =========================================================================
 * Memory for the miniport
 *
 * Arguments of the DxgkCb* memory callbacks: WDDM 2.4 (what the card may reach
 * through an IOMMU) and WDDM 3.0 (memory objects and address lists). Members
 * and their order follow the public documentation of d3dkmddi.h.
 * =========================================================================
 */
typedef enum _DXGK_MEMORY_CACHING_TYPE
{
    DXGK_MEMORY_CACHING_TYPE_NON_CACHED     = 0,
    DXGK_MEMORY_CACHING_TYPE_CACHED         = 1,
    DXGK_MEMORY_CACHING_TYPE_WRITE_COMBINED = 2,
} DXGK_MEMORY_CACHING_TYPE;

typedef struct _DXGKARGCB_ALLOCATECONTIGUOUSMEMORY
{
    SIZE_T                      NumberOfBytes;              /* in  */
    PHYSICAL_ADDRESS            LowestAcceptableAddress;    /* in  */
    PHYSICAL_ADDRESS            HighestAcceptableAddress;   /* in  */
    PHYSICAL_ADDRESS            BoundaryAddressMultiple;    /* in  */
    DXGK_MEMORY_CACHING_TYPE    CacheType;                  /* in  */
    HANDLE                      hMemoryHandle;              /* out */
    PVOID                       pMemory;                    /* out */
} DXGKARGCB_ALLOCATECONTIGUOUSMEMORY, *PDXGKARGCB_ALLOCATECONTIGUOUSMEMORY;

typedef struct _DXGKARGCB_FREECONTIGUOUSMEMORY
{
    HANDLE                      hMemoryHandle;
} DXGKARGCB_FREECONTIGUOUSMEMORY, *PDXGKARGCB_FREECONTIGUOUSMEMORY;

typedef struct _DXGKARGCB_ALLOCATEPAGESFORMDL
{
    PHYSICAL_ADDRESS            LowAddress;                 /* in  */
    PHYSICAL_ADDRESS            HighAddress;                /* in  */
    PHYSICAL_ADDRESS            SkipBytes;                  /* in  */
    SIZE_T                      TotalBytes;                 /* in  */
    DXGK_MEMORY_CACHING_TYPE    CacheType;                  /* in  */
    ULONG                       Flags;                      /* in: MM_ALLOCATE_xxx */
    HANDLE                      hMemoryHandle;              /* out */
    PMDL                        pMdl;                       /* out */
} DXGKARGCB_ALLOCATEPAGESFORMDL, *PDXGKARGCB_ALLOCATEPAGESFORMDL;

typedef struct _DXGKARGCB_FREEPAGESFROMMDL
{
    HANDLE                      hMemoryHandle;
} DXGKARGCB_FREEPAGESFROMMDL, *PDXGKARGCB_FREEPAGESFROMMDL;

typedef struct _DXGKARGCB_MAPMDLTOIOMMU
{
    PMDL                        pMdl;                       /* in  */
    HANDLE                      hMemoryHandle;              /* out */
} DXGKARGCB_MAPMDLTOIOMMU, *PDXGKARGCB_MAPMDLTOIOMMU;

typedef struct _DXGKARGCB_UNMAPMDLFROMIOMMU
{
    HANDLE                      hMemoryHandle;
} DXGKARGCB_UNMAPMDLFROMIOMMU, *PDXGKARGCB_UNMAPMDLFROMIOMMU;

typedef enum _DXGK_PHYSICAL_MEMORY_TYPE
{
    DXGK_PHYSICAL_MEMORY_TYPE_MDL                   = 0,
    DXGK_PHYSICAL_MEMORY_TYPE_CONTIGUOUS_MEMORY     = 1,
    DXGK_PHYSICAL_MEMORY_TYPE_SECTION               = 2,
    DXGK_PHYSICAL_MEMORY_TYPE_IO_SPACE              = 3,
} DXGK_PHYSICAL_MEMORY_TYPE;

typedef struct _DXGKARGCB_CREATE_PHYSICAL_MEMORY_OBJECT
{
    HANDLE                      hAdapter;                   /* in, optional */
    SIZE_T                      Size;                       /* in  */
    HANDLE                      Context;                    /* in, for debugging */
    DXGK_PHYSICAL_MEMORY_TYPE   Type;                       /* in  */
    DXGK_MEMORY_CACHING_TYPE    CacheType;                  /* in  */
    union
    {
        struct
        {
            PHYSICAL_ADDRESS    LowAddress;
            PHYSICAL_ADDRESS    HighAddress;
            PHYSICAL_ADDRESS    SkipBytes;
            ULONG               Flags;
        } Mdl;
        struct
        {
            PHYSICAL_ADDRESS    LowestAcceptableAddress;
            PHYSICAL_ADDRESS    HighestAcceptableAddress;
            PHYSICAL_ADDRESS    BoundaryAddressMultiple;
        } ContiguousMemory;
        struct
        {
            ACCESS_MASK         DesiredAccess;
            POBJECT_ATTRIBUTES  ObjectAttributes;
            ULONG               PageProtection;
            ULONG               AllocationAttributes;
        } Section;
        struct
        {
            PHYSICAL_ADDRESS    BaseAddress;
        } IOSpace;
    };
    HANDLE                      hPhysicalMemoryObject;      /* out */
    HANDLE                      hAdapterMemoryObject;       /* out */
} DXGKARGCB_CREATE_PHYSICAL_MEMORY_OBJECT, *PDXGKARGCB_CREATE_PHYSICAL_MEMORY_OBJECT;

typedef struct _DXGKARGCB_DESTROY_PHYSICAL_MEMORY_OBJECT
{
    HANDLE                      hPhysicalMemoryObject;
    HANDLE                      hAdapterMemoryObject;       /* optional */
} DXGKARGCB_DESTROY_PHYSICAL_MEMORY_OBJECT, *PDXGKARGCB_DESTROY_PHYSICAL_MEMORY_OBJECT;

typedef struct _DXGKARGCB_OPEN_PHYSICAL_MEMORY_OBJECT
{
    HANDLE                      hPhysicalMemoryObject;      /* in  */
    HANDLE                      hAdapter;                   /* in  */
    HANDLE                      hAdapterMemoryObject;       /* out */
} DXGKARGCB_OPEN_PHYSICAL_MEMORY_OBJECT, *PDXGKARGCB_OPEN_PHYSICAL_MEMORY_OBJECT;

typedef struct _DXGKARGCB_CLOSE_PHYSICAL_MEMORY_OBJECT
{
    HANDLE                      hAdapterMemoryObject;
} DXGKARGCB_CLOSE_PHYSICAL_MEMORY_OBJECT, *PDXGKARGCB_CLOSE_PHYSICAL_MEMORY_OBJECT;

typedef enum _DXGK_ACCESS_MODE
{
    DXGK_ACCESS_MODE_KERNEL_MODE = 0,
    DXGK_ACCESS_MODE_USER_MODE   = 1,
} DXGK_ACCESS_MODE;

typedef struct _DXGKARGCB_MAP_PHYSICAL_MEMORY
{
    HANDLE                      hPhysicalMemoryObject;      /* in  */
    DXGK_ACCESS_MODE            AccessMode;                 /* in  */
    SIZE_T                      Offset;                     /* in, out */
    SIZE_T                      Size;                       /* in, out */
    PVOID                       pMappedAddress;             /* out */
} DXGKARGCB_MAP_PHYSICAL_MEMORY, *PDXGKARGCB_MAP_PHYSICAL_MEMORY;

typedef struct _DXGKARGCB_UNMAP_PHYSICAL_MEMORY
{
    HANDLE                      hPhysicalMemoryObject;
    PVOID                       pBaseAddress;
    SIZE_T                      Size;
} DXGKARGCB_UNMAP_PHYSICAL_MEMORY, *PDXGKARGCB_UNMAP_PHYSICAL_MEMORY;

typedef ULONG_PTR DXGK_PAGE_NUMBER; /* a PFN_NUMBER, which wow64win, a program, does not know */

typedef struct _DXGK_ADL_FLAGS
{
    union
    {
        struct
        {
            UINT                Contiguous : 1;
            UINT                Reserved : 31;
        };
        UINT                    Value;
    };
} DXGK_ADL_FLAGS;

/* Address descriptor list: like an MDL, but as the card sees the pages */
typedef struct _DXGK_ADL
{
    UINT                        PageCount;
    DXGK_ADL_FLAGS              Flags;
    union
    {
        DXGK_PAGE_NUMBER        BasePageNumber;             /* Flags.Contiguous */
        DXGK_PAGE_NUMBER       *Pages;                      /* otherwise */
    };
} DXGK_ADL, *PDXGK_ADL;

typedef struct _DXGKARGCB_ALLOCATE_ADL
{
    HANDLE                      hAdapterMemoryObject;       /* in  */
    SIZE_T                      Offset;                     /* in  */
    SIZE_T                      Size;                       /* in  */
    union
    {
        struct
        {
            UINT                RequireContiguous : 1;
            UINT                PreferContiguous : 1;
            UINT                Reserved : 30;
        };
        UINT                    Value;
    } Flags;                                                /* in  */
    DXGK_ADL                   *pAdl;                       /* out */
} DXGKARGCB_ALLOCATE_ADL, *PDXGKARGCB_ALLOCATE_ADL;

typedef struct _DXGKARGCB_FREE_ADL
{
    HANDLE                      hAdapterMemoryObject;
    DXGK_ADL                   *pAdl;
} DXGKARGCB_FREE_ADL, *PDXGKARGCB_FREE_ADL;


/* =========================================================================
 * Hardware overlay DDI argument structures (optional capability)
 * =========================================================================
 */
typedef struct _DXGK_OVERLAYINFO
{
    HANDLE           hAllocation;
    PHYSICAL_ADDRESS PhysicalAddress;
    UINT             SegmentId;
    RECT             DstRect;
    RECT             SrcRect;
    PVOID            pPrivateDriverData;
    UINT             PrivateDriverDataSize;
} DXGK_OVERLAYINFO;

typedef struct _DXGKARG_CREATEOVERLAY
{
    D3DDDI_VIDEO_PRESENT_SOURCE_ID  VidPnSourceId;
    DXGK_OVERLAYINFO                OverlayInfo;
    HANDLE                          hOverlay;   /* out */
} DXGKARG_CREATEOVERLAY, *PDXGKARG_CREATEOVERLAY;

typedef struct _DXGKARG_UPDATEOVERLAY
{
    DXGK_OVERLAYINFO    OverlayInfo;
} DXGKARG_UPDATEOVERLAY, *PDXGKARG_UPDATEOVERLAY;

typedef struct _DXGKARG_FLIPOVERLAY
{
    HANDLE           hSource;
    PHYSICAL_ADDRESS SrcPhysicalAddress;
    UINT             SrcSegmentId;
    PVOID            pPrivateDriverData;
    UINT             PrivateDriverDataSize;
} DXGKARG_FLIPOVERLAY, *PDXGKARG_FLIPOVERLAY;

typedef struct _DXGKARG_DESTROYOVERLAY
{
    HANDLE  hOverlay;
} DXGKARG_DESTROYOVERLAY, *PDXGKARG_DESTROYOVERLAY;


/* =========================================================================
 * DXGK_PRESENT_DISPLAYONLY_PROGRESS_ID constants
 * =========================================================================
 */
#define DXGK_PRESENT_DISPLAYONLY_PROGRESS_ID_COMPLETE   0
#define DXGK_PRESENT_DISPLAYONLY_PROGRESS_ID_FAILED     1


/* =========================================================================
 * WDDM version constants (WDDMVersion field of DXGK_DRIVERCAPS)
 * =========================================================================
 */
#ifndef DXGKDDI_WDDMv1
#define DXGKDDI_WDDMv1      0x1000
#define DXGKDDI_WDDMv1_2    0x1200
#define DXGKDDI_WDDMv1_3    0x1300
#define DXGKDDI_WDDMv2_0    0x2000
#endif

/* =========================================================================
 * DXGK_DISPLAY_DRIVERCAPS_EXTENSION
 *
 * Returned by DxgkDdiQueryAdapterInfo(DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION).
 * Contains extended display driver capabilities for DOD drivers.
 * =========================================================================
 */
typedef struct _DXGK_DISPLAY_DRIVERCAPS_EXTENSION
{
    union
    {
        struct
        {
            UINT    SecureDisplaySupport                    : 1;
            UINT    VirtualModeSupport                      : 1;
            UINT    NonSpecificPrimarySupport               : 1;
            UINT    HdrFP16ScanoutSupport                   : 1;
            UINT    HdrARGB10ScanoutSupport                 : 1;
            UINT    Hdr10MetadataSupport                    : 1;
            UINT    VirtualRefreshRateSupport               : 1;
            UINT    SupportUsb4Targets                      : 1;
            UINT    Reserved                                : 24;
        };
        UINT    Value;
    };
} DXGK_DISPLAY_DRIVERCAPS_EXTENSION, *PDXGK_DISPLAY_DRIVERCAPS_EXTENSION;


/* =========================================================================
 * WDDM 2.0 DDI argument structures and function typedefs
 *
 * These definitions enable miniport drivers to implement GPU virtual
 * addressing, per-process GPU state, GDI rendering, CPU host aperture
 * mapping, and multi-plane overlay v2 support.
 *
 * Layout matches Windows 10 WDK (10.0.16299.0) d3dkmddi.h exactly.
 * =========================================================================
 */

#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_0)

typedef _In_ CONST HANDLE IN_CONST_HANDLE;

typedef struct _DXGK_MULTIPLANE_OVERLAY_FLAGS
{
    union
    {
        struct
        {
            UINT VerticalFlip   : 1;
            UINT HorizontalFlip : 1;
#if defined(DXGKDDI_INTERFACE_VERSION_WDDM3_0) && (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM3_0)
            UINT StaticCheck    : 1;
            UINT Reserved       : 29;
#else
            UINT Reserved       : 30;
#endif
        };
        UINT Value;
    };
} DXGK_MULTIPLANE_OVERLAY_FLAGS, *PDXGK_MULTIPLANE_OVERLAY_FLAGS;

typedef enum _DXGK_MULTIPLANE_OVERLAY_STEREO_FORMAT
{
    DXGK_MULTIPLANE_OVERLAY_STEREO_FORMAT_MONO               = 0,
    DXGK_MULTIPLANE_OVERLAY_STEREO_FORMAT_HORIZONTAL         = 1,
    DXGK_MULTIPLANE_OVERLAY_STEREO_FORMAT_VERTICAL           = 2,
    DXGK_MULTIPLANE_OVERLAY_STEREO_FORMAT_SEPARATE           = 3,
    DXGK_MULTIPLANE_OVERLAY_STEREO_FORMAT_MONO_OFFSET        = 4,
    DXGK_MULTIPLANE_OVERLAY_STEREO_FORMAT_ROW_INTERLEAVED    = 5,
    DXGK_MULTIPLANE_OVERLAY_STEREO_FORMAT_COLUMN_INTERLEAVED = 6,
    DXGK_MULTIPLANE_OVERLAY_STEREO_FORMAT_CHECKERBOARD       = 7
} DXGK_MULTIPLANE_OVERLAY_STEREO_FORMAT;

typedef enum _DXGK_MULTIPLANE_OVERLAY_STEREO_FLIP_MODE
{
    DXGK_MULTIPLANE_OVERLAY_STEREO_FLIP_NONE   = 0,
    DXGK_MULTIPLANE_OVERLAY_STEREO_FLIP_FRAME0 = 1,
    DXGK_MULTIPLANE_OVERLAY_STEREO_FLIP_FRAME1 = 2,
} DXGK_MULTIPLANE_OVERLAY_STEREO_FLIP_MODE;

typedef enum _DXGK_MULTIPLANE_OVERLAY_STRETCH_QUALITY
{
    DXGK_MULTIPLANE_OVERLAY_STRETCH_QUALITY_BILINEAR = 0x1,
    DXGK_MULTIPLANE_OVERLAY_STRETCH_QUALITY_HIGH     = 0x2,
} DXGK_MULTIPLANE_OVERLAY_STRETCH_QUALITY;

typedef struct _DXGK_CHECK_MULTIPLANE_OVERLAY_SUPPORT_RETURN_INFO
{
    union
    {
        struct
        {
            UINT FailingPlane : 4;
            UINT TryAgain     : 1;
            UINT Reserved     : 27;
        };
        UINT Value;
    };
} DXGK_CHECK_MULTIPLANE_OVERLAY_SUPPORT_RETURN_INFO;

/* --- DxgkDdiSetRootPageTable ------------------------------------------ */

typedef struct _DXGKARG_SETROOTPAGETABLE
{
    HANDLE                   hContext;
    D3DGPU_PHYSICAL_ADDRESS  Address;
    UINT                     NumEntries;
} DXGKARG_SETROOTPAGETABLE;

typedef _In_ CONST DXGKARG_SETROOTPAGETABLE* IN_CONST_PDXGKARG_SETROOTPAGETABLE;

typedef
    VOID
    (APIENTRY *PDXGKDDI_SETROOTPAGETABLE)(
        IN_CONST_HANDLE                     hAdapter,
        IN_CONST_PDXGKARG_SETROOTPAGETABLE  pSetPageTable);

/* --- DxgkDdiGetRootPageTableSize -------------------------------------- */

typedef struct _DXGKARG_GETROOTPAGETABLESIZE
{
    UINT    NumberOfPte;            /* In/Out */
    UINT    PhysicalAdapterIndex;   /* In     */
} DXGKARG_GETROOTPAGETABLESIZE;

typedef _Inout_ DXGKARG_GETROOTPAGETABLESIZE* INOUT_PDXGKARG_GETROOTPAGETABLESIZE;

typedef
    SIZE_T
    (APIENTRY *PDXGKDDI_GETROOTPAGETABLESIZE)(
        IN_CONST_HANDLE                         hAdapter,
        INOUT_PDXGKARG_GETROOTPAGETABLESIZE     pArgs);

/* --- DxgkDdiCreateProcess / DxgkDdiDestroyProcess --------------------- */

typedef struct _DXGK_CREATEPROCESSFLAGS
{
    union
    {
        struct
        {
            UINT    SystemProcess                           : 1;
            UINT    GdiProcess                              : 1;
            UINT    VirtualMachineProcess                   : 1;
            UINT    VirtualMachineWorkerProcess             : 1;
            UINT    SessionIsolatedContainer                : 1;
            UINT    Reserved                                : 27;
        };
        UINT    Value;
    };
} DXGK_CREATEPROCESSFLAGS;

typedef struct _DXGKARG_CREATEPROCESS
{
    HANDLE                  hDxgkProcess;   /* in  */
    HANDLE                  hKmdProcess;    /* out */
    DXGK_CREATEPROCESSFLAGS Flags;          /* in  */
    UINT                    NumPasid;       /* in  */
    ULONG*                  pPasid;         /* in  */
    HANDLE                  hKmdVmWorkerProcess;    /* in, virtual machines only */
    UINT                    ProcessNameLength;      /* in  */
    WCHAR*                  pProcessName;           /* in, may be NULL */
} DXGKARG_CREATEPROCESS;

typedef _Inout_ DXGKARG_CREATEPROCESS* INOUT_PDXGKARG_CREATEPROCESS;

typedef
    _Check_return_
    NTSTATUS
    (APIENTRY *PDXGKDDI_CREATEPROCESS)(
        IN_CONST_HANDLE               hAdapter,
        INOUT_PDXGKARG_CREATEPROCESS  pArgs);

typedef
    _Check_return_
    NTSTATUS
    (APIENTRY *PDXGKDDI_DESTROYPROCESS)(
        IN_CONST_HANDLE hAdapter,
        IN_CONST_HANDLE hKmdProcess);

/* --- DxgkDdiSubmitCommandVirtual -------------------------------------- */

typedef struct _DXGKARG_SUBMITCOMMANDVIRTUAL
{
    HANDLE                          hContext;
    D3DGPU_VIRTUAL_ADDRESS          DmaBufferVirtualAddress;
    UINT                            DmaBufferSize;
    VOID*                           pDmaBufferPrivateData;
    UINT                            DmaBufferPrivateDataSize;
    UINT                            DmaBufferUmdPrivateDataSize;
    UINT                            SubmissionFenceId;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID  VidPnSourceId;
    D3DDDI_FLIPINTERVAL_TYPE        FlipInterval;
    DXGK_SUBMITCOMMANDFLAGS         Flags;
    UINT                            EngineOrdinal;
    UINT                            NodeOrdinal;
} DXGKARG_SUBMITCOMMANDVIRTUAL;

typedef _In_ CONST DXGKARG_SUBMITCOMMANDVIRTUAL* IN_CONST_PDXGKARG_SUBMITCOMMANDVIRTUAL;

typedef
    _Check_return_
    NTSTATUS
    (APIENTRY *PDXGKDDI_SUBMITCOMMANDVIRTUAL)(
        IN_CONST_HANDLE                         hAdapter,
        IN_CONST_PDXGKARG_SUBMITCOMMANDVIRTUAL  pSubmitCommand);

/* --- DxgkDdiRenderGdi ------------------------------------------------- */

typedef struct _DXGKARG_RENDERGDI
{
    CONST VOID* CONST           pCommand;
    CONST UINT                  CommandLength;
    VOID*                       pDmaBuffer;
    D3DGPU_VIRTUAL_ADDRESS      DmaBufferGpuVirtualAddress;
    UINT                        DmaSize;
    VOID*                       pDmaBufferPrivateData;
    UINT                        DmaBufferPrivateDataSize;
    DXGK_ALLOCATIONLIST*        pAllocationList;
    UINT                        AllocationListSize;
    UINT                        MultipassOffset;
} DXGKARG_RENDERGDI;

typedef _Inout_ DXGKARG_RENDERGDI* INOUT_PDXGKARG_RENDERGDI;

typedef
    _Check_return_
    NTSTATUS
    (APIENTRY *PDXGKDDI_RENDERGDI)(
        IN_CONST_HANDLE           hContext,
        INOUT_PDXGKARG_RENDERGDI  pRenderGdi);

/* --- DxgkDdiMapCpuHostAperture / DxgkDdiUnmapCpuHostAperture --------- */

typedef struct _DXGKARG_MAPCPUHOSTAPERTURE
{
    HANDLE  hAllocation;
    USHORT  SegmentId;
    USHORT  PhysicalAdapterIndex;
    UINT64  NumberOfPages;
    UINT32* pCpuHostAperturePages;
    UINT64* pMemorySegmentPages;
} DXGKARG_MAPCPUHOSTAPERTURE;

typedef _In_ CONST DXGKARG_MAPCPUHOSTAPERTURE* IN_CONST_PDXGKARG_MAPCPUHOSTAPERTURE;

typedef
    _Check_return_
    NTSTATUS
    (APIENTRY *PDXGKDDI_MAPCPUHOSTAPERTURE)(
        IN_CONST_HANDLE                       hAdapter,
        IN_CONST_PDXGKARG_MAPCPUHOSTAPERTURE  pArgs);

typedef struct _DXGKARG_UNMAPCPUHOSTAPERTURE
{
    UINT64  NumberOfPages;
    UINT32* pCpuHostAperturePages;
    USHORT  SegmentId;
    USHORT  PhysicalAdapterIndex;
} DXGKARG_UNMAPCPUHOSTAPERTURE;

typedef _In_ CONST DXGKARG_UNMAPCPUHOSTAPERTURE* IN_CONST_PDXGKARG_UNMAPCPUHOSTAPERTURE;

typedef
    _Check_return_
    NTSTATUS
    (APIENTRY *PDXGKDDI_UNMAPCPUHOSTAPERTURE)(
        IN_CONST_HANDLE                          hAdapter,
        IN_CONST_PDXGKARG_UNMAPCPUHOSTAPERTURE   pArgs);

/* --- DxgkDdiCheckMultiPlaneOverlaySupport2 ---------------------------- */

typedef struct _DXGK_MULTIPLANE_OVERLAY_BLEND
{
    union
    {
        struct
        {
            UINT    AlphaBlend                              : 1;
            UINT    Reserved                                : 31;
        };
        UINT    Value;
    };
} DXGK_MULTIPLANE_OVERLAY_BLEND;

typedef enum _DXGK_MULTIPLANE_OVERLAY_VIDEO_FRAME_FORMAT
{
    DXGK_MULTIPLANE_OVERLAY_VIDEO_FRAME_FORMAT_PROGRESSIVE                   = 0,
    DXGK_MULTIPLANE_OVERLAY_VIDEO_FRAME_FORMAT_INTERLACED_TOP_FIELD_FIRST    = 1,
    DXGK_MULTIPLANE_OVERLAY_VIDEO_FRAME_FORMAT_INTERLACED_BOTTOM_FIELD_FIRST = 2,
} DXGK_MULTIPLANE_OVERLAY_VIDEO_FRAME_FORMAT;

typedef struct _DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES2
{
    DXGK_MULTIPLANE_OVERLAY_FLAGS            Flags;
    RECT                                     SrcRect;
    RECT                                     DstRect;
    RECT                                     ClipRect;
    D3DDDI_ROTATION                          Rotation;
    DXGK_MULTIPLANE_OVERLAY_BLEND            Blend;
    DXGK_MULTIPLANE_OVERLAY_VIDEO_FRAME_FORMAT VideoFrameFormat;
    D3DDDI_COLOR_SPACE_TYPE                  ColorSpaceType;
    DXGK_MULTIPLANE_OVERLAY_STEREO_FORMAT    StereoFormat;
    BOOL                                     StereoLeftViewFrame0;
    BOOL                                     StereoBaseViewFrame0;
    DXGK_MULTIPLANE_OVERLAY_STEREO_FLIP_MODE StereoFlipMode;
    DXGK_MULTIPLANE_OVERLAY_STRETCH_QUALITY  StretchQuality;
    UINT                                     Reserved1;
} DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES2;

typedef struct _DXGK_MULTIPLANE_OVERLAY_PLANE_WITH_SOURCE
{
    HANDLE                                  hAllocation;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID          VidPnSourceId;
    UINT                                    LayerIndex;
    DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES2     PlaneAttributes;
} DXGK_MULTIPLANE_OVERLAY_PLANE_WITH_SOURCE;

typedef struct _DXGKARG_CHECKMULTIPLANEOVERLAYSUPPORT2
{
    UINT                                                PlaneCount;
    DXGK_MULTIPLANE_OVERLAY_PLANE_WITH_SOURCE*          pPlanes;
    BOOL                                                Supported;
    DXGK_CHECK_MULTIPLANE_OVERLAY_SUPPORT_RETURN_INFO   ReturnInfo;
} DXGKARG_CHECKMULTIPLANEOVERLAYSUPPORT2;

typedef _Inout_ DXGKARG_CHECKMULTIPLANEOVERLAYSUPPORT2* IN_OUT_PDXGKARG_CHECKMULTIPLANEOVERLAYSUPPORT2;

typedef
    _Check_return_
    NTSTATUS
    (APIENTRY *PDXGKDDI_CHECKMULTIPLANEOVERLAYSUPPORT2)(
        IN_CONST_HANDLE                                  hAdapter,
        IN_OUT_PDXGKARG_CHECKMULTIPLANEOVERLAYSUPPORT2   pCheckMultiPlaneOverlaySupport);

/* --- DxgkDdiSetVidPnSourceAddressWithMultiPlaneOverlay2 --------------- */

typedef struct _DXGK_MULTIPLANE_OVERLAY_PLANE2
{
    UINT                                 LayerIndex;
    BOOL                                 Enabled;
    UINT                                 AllocationSegment;
    PHYSICAL_ADDRESS                     AllocationAddress;
    HANDLE                               hAllocation;
    DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES2  PlaneAttributes;
} DXGK_MULTIPLANE_OVERLAY_PLANE2;

typedef struct _DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY2
{
    UINT                             ContextCount;
    HANDLE                           Context[1+D3DDDI_MAX_BROADCAST_CONTEXT];
    DXGK_SETVIDPNSOURCEADDRESS_FLAGS Flags;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID   VidPnSourceId;
    UINT                             PlaneCount;
    DXGK_MULTIPLANE_OVERLAY_PLANE2*  pPlanes;
    UINT                             Duration;
} DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY2;

typedef _In_ CONST DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY2*
    IN_CONST_PDXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY2;

typedef
    _Check_return_
    NTSTATUS
    (APIENTRY *PDXGKDDI_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY2)(
        IN_CONST_HANDLE hAdapter,
        IN_CONST_PDXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY2
            pSetVidPnSourceAddressWithMultiPlaneOverlay);

#endif /* DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM2_0 */


#pragma warning(pop)

#endif /* _D3DKMDDI_H_ */
