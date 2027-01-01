/*
 * PROJECT:     ReactOS WDDM DirectX Graphics Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Memory for miniport drivers: the DxgkCb* callbacks of WDDM 2.4
 *              (memory the card may reach) and 3.0 (memory objects)
 *
 * Written from the public documentation of d3dkmddi.h and its article
 * "IOMMU DMA remapping". Without an IOMMU in use, what the card sees is what
 * is there: a page's logical number is its physical number.
 *
 * All of these are called at APC_LEVEL or below.
 */

#include "dxgkrnl_private.h"

#define TAG_MEMORY          'mMxD'
#define DXGKP_MEMORY_MAGIC  'OMGD'
#define DXGKP_VIEW_MAGIC    'VMGD'

#ifndef MM_ALLOCATE_FULLY_REQUIRED
#define MM_ALLOCATE_FULLY_REQUIRED 0x00000004
#endif

/* One stretch of memory. Exactly one of Mdl, Contiguous and IoSpace is used. */
typedef struct _DXGKP_MEMORY
{
    ULONG Magic;
    DXGK_PHYSICAL_MEMORY_TYPE Type;
    MEMORY_CACHING_TYPE CacheType;
    SIZE_T Size;
    PVOID DriverContext;        /* what the miniport calls it, for debugging */
    PMDL Mdl;                   /* TYPE_MDL */
    PVOID Contiguous;           /* TYPE_CONTIGUOUS_MEMORY */
    PFN_NUMBER FirstPage;       /* TYPE_CONTIGUOUS_MEMORY, TYPE_IO_SPACE */
    LONG AdlCount;
    FAST_MUTEX Lock;
    LIST_ENTRY Mappings;        /* DXGKP_MAPPING */
} DXGKP_MEMORY, *PDXGKP_MEMORY;

/* The same memory as one adapter sees it (hAdapterMemoryObject) */
typedef struct _DXGKP_ADAPTER_VIEW
{
    ULONG Magic;
    PDXGKP_MEMORY Memory;
    HANDLE Adapter;
} DXGKP_ADAPTER_VIEW, *PDXGKP_ADAPTER_VIEW;

typedef struct _DXGKP_MAPPING
{
    LIST_ENTRY Entry;
    PVOID Address;
    PMDL Mdl;
} DXGKP_MAPPING, *PDXGKP_MAPPING;

/* THE MEMORY ITSELF *********************************************************/

static
MEMORY_CACHING_TYPE
DxgkpCacheType(_In_ DXGK_MEMORY_CACHING_TYPE Type)
{
    switch (Type)
    {
        case DXGK_MEMORY_CACHING_TYPE_NON_CACHED:       return MmNonCached;
        case DXGK_MEMORY_CACHING_TYPE_WRITE_COMBINED:   return MmWriteCombined;
        default:                                        return MmCached;
    }
}

static
PDXGKP_MEMORY
DxgkpNewMemory(
    _In_ DXGK_PHYSICAL_MEMORY_TYPE Type,
    _In_ DXGK_MEMORY_CACHING_TYPE CacheType,
    _In_ SIZE_T Size)
{
    PDXGKP_MEMORY Memory;

    Memory = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Memory), TAG_MEMORY);
    if (Memory == NULL)
        return NULL;

    RtlZeroMemory(Memory, sizeof(*Memory));
    Memory->Magic = DXGKP_MEMORY_MAGIC;
    Memory->Type = Type;
    Memory->CacheType = DxgkpCacheType(CacheType);
    Memory->Size = ROUND_TO_PAGES(Size);
    ExInitializeFastMutex(&Memory->Lock);
    InitializeListHead(&Memory->Mappings);
    return Memory;
}

static
PDXGKP_MEMORY
DxgkpGetMemory(_In_opt_ HANDLE Handle)
{
    PDXGKP_MEMORY Memory = Handle;

    return (Memory != NULL && Memory->Magic == DXGKP_MEMORY_MAGIC) ? Memory : NULL;
}

static
VOID
DxgkpDeleteMapping(_In_ PDXGKP_MAPPING Mapping)
{
    if (Mapping->Mdl != NULL)
    {
        MmUnmapLockedPages(Mapping->Address, Mapping->Mdl);
        IoFreeMdl(Mapping->Mdl);
    }
    ExFreePoolWithTag(Mapping, TAG_MEMORY);
}

static
VOID
DxgkpDeleteMemory(_In_ PDXGKP_MEMORY Memory)
{
    PDXGKP_MAPPING Mapping;

    if (Memory->AdlCount != 0)
        DPRINT1("DXGKRNL: memory %p of the graphics driver goes with %ld lists still out\n",
                Memory, Memory->AdlCount);

    while (!IsListEmpty(&Memory->Mappings))
    {
        Mapping = CONTAINING_RECORD(RemoveHeadList(&Memory->Mappings), DXGKP_MAPPING, Entry);
        DxgkpDeleteMapping(Mapping);
    }

    if (Memory->Contiguous != NULL)
        MmFreeContiguousMemorySpecifyCache(Memory->Contiguous, Memory->Size, Memory->CacheType);

    if (Memory->Mdl != NULL)
    {
        MmFreePagesFromMdl(Memory->Mdl);
        ExFreePool(Memory->Mdl);
    }

    Memory->Magic = 0;
    ExFreePoolWithTag(Memory, TAG_MEMORY);
}

static
NTSTATUS
DxgkpAllocatePages(
    _Inout_ PDXGKP_MEMORY Memory,
    _In_ PHYSICAL_ADDRESS Low,
    _In_ PHYSICAL_ADDRESS High,
    _In_ PHYSICAL_ADDRESS Skip,
    _In_ ULONG Flags)
{
    if (High.QuadPart == 0)
        High.QuadPart = MAXLONGLONG;

    Memory->Mdl = MmAllocatePagesForMdlEx(Low, High, Skip, Memory->Size, Memory->CacheType,
                                          Flags | MM_ALLOCATE_FULLY_REQUIRED);
    if (Memory->Mdl == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (MmGetMdlByteCount(Memory->Mdl) < Memory->Size)
        return STATUS_INSUFFICIENT_RESOURCES;
    return STATUS_SUCCESS;
}

static
NTSTATUS
DxgkpAllocateContiguous(
    _Inout_ PDXGKP_MEMORY Memory,
    _In_ PHYSICAL_ADDRESS Low,
    _In_ PHYSICAL_ADDRESS High,
    _In_ PHYSICAL_ADDRESS Boundary)
{
    if (High.QuadPart == 0)
        High.QuadPart = MAXLONGLONG;

    Memory->Contiguous = MmAllocateContiguousMemorySpecifyCache(Memory->Size, Low, High,
                                                                Boundary, Memory->CacheType);
    if (Memory->Contiguous == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Memory->FirstPage = (PFN_NUMBER)(MmGetPhysicalAddress(Memory->Contiguous).QuadPart >> PAGE_SHIFT);
    return STATUS_SUCCESS;
}

static
PFN_NUMBER
DxgkpMemoryPage(_In_ PDXGKP_MEMORY Memory, _In_ SIZE_T Index)
{
    return (Memory->Mdl != NULL) ? MmGetMdlPfnArray(Memory->Mdl)[Index]
                                 : Memory->FirstPage + Index;
}

/* WDDM 2.4 ******************************************************************/

static
NTSTATUS
APIENTRY
DxgkCbAllocateContiguousMemory(
    _In_ HANDLE Adapter,
    _Inout_ PDXGKARGCB_ALLOCATECONTIGUOUSMEMORY Args)
{
    PDXGKP_MEMORY Memory;
    NTSTATUS Status;

    PAGED_CODE();
    UNREFERENCED_PARAMETER(Adapter);

    if (Args == NULL || Args->NumberOfBytes == 0)
        return STATUS_INVALID_PARAMETER;

    Memory = DxgkpNewMemory(DXGK_PHYSICAL_MEMORY_TYPE_CONTIGUOUS_MEMORY,
                            Args->CacheType, Args->NumberOfBytes);
    if (Memory == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = DxgkpAllocateContiguous(Memory, Args->LowestAcceptableAddress,
                                     Args->HighestAcceptableAddress,
                                     Args->BoundaryAddressMultiple);
    if (!NT_SUCCESS(Status))
    {
        DxgkpDeleteMemory(Memory);
        return Status;
    }

    Args->hMemoryHandle = Memory;
    Args->pMemory = Memory->Contiguous;
    return STATUS_SUCCESS;
}

static
NTSTATUS
APIENTRY
DxgkCbAllocatePagesForMdl(
    _In_ HANDLE Adapter,
    _Inout_ PDXGKARGCB_ALLOCATEPAGESFORMDL Args)
{
    PDXGKP_MEMORY Memory;
    NTSTATUS Status;

    PAGED_CODE();
    UNREFERENCED_PARAMETER(Adapter);

    if (Args == NULL || Args->TotalBytes == 0)
        return STATUS_INVALID_PARAMETER;

    Memory = DxgkpNewMemory(DXGK_PHYSICAL_MEMORY_TYPE_MDL, Args->CacheType, Args->TotalBytes);
    if (Memory == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = DxgkpAllocatePages(Memory, Args->LowAddress, Args->HighAddress,
                                Args->SkipBytes, Args->Flags);
    if (!NT_SUCCESS(Status))
    {
        DxgkpDeleteMemory(Memory);
        return Status;
    }

    Args->hMemoryHandle = Memory;
    Args->pMdl = Memory->Mdl;
    return STATUS_SUCCESS;
}

/* DxgkCbFreeContiguousMemory and DxgkCbFreePagesFromMdl: both get the handle */
static
NTSTATUS
APIENTRY
DxgkCbFreeMemory(
    _In_ HANDLE Adapter,
    _In_ const DXGKARGCB_FREECONTIGUOUSMEMORY *Args)
{
    PDXGKP_MEMORY Memory;

    PAGED_CODE();
    UNREFERENCED_PARAMETER(Adapter);

    Memory = (Args != NULL) ? DxgkpGetMemory(Args->hMemoryHandle) : NULL;
    if (Memory == NULL)
        return STATUS_INVALID_PARAMETER;

    DxgkpDeleteMemory(Memory);
    return STATUS_SUCCESS;
}

/* No IOMMU in use: the card reaches the pages as they are */
static
NTSTATUS
APIENTRY
DxgkCbMapMdlToIoMmu(
    _In_ HANDLE Adapter,
    _Inout_ PDXGKARGCB_MAPMDLTOIOMMU Args)
{
    UNREFERENCED_PARAMETER(Adapter);

    if (Args == NULL || Args->pMdl == NULL)
        return STATUS_INVALID_PARAMETER;

    Args->hMemoryHandle = Args->pMdl;
    return STATUS_SUCCESS;
}

static
VOID
APIENTRY
DxgkCbUnmapMdlFromIoMmu(
    _In_ HANDLE Adapter,
    _In_ const DXGKARGCB_UNMAPMDLFROMIOMMU *Args)
{
    UNREFERENCED_PARAMETER(Adapter);
    UNREFERENCED_PARAMETER(Args);
}

/* WDDM 3.0: MEMORY OBJECTS **************************************************/

static
NTSTATUS
APIENTRY
DxgkCbOpenPhysicalMemoryObject(_Inout_ PDXGKARGCB_OPEN_PHYSICAL_MEMORY_OBJECT Args)
{
    PDXGKP_ADAPTER_VIEW View;
    PDXGKP_MEMORY Memory;

    PAGED_CODE();

    Memory = (Args != NULL) ? DxgkpGetMemory(Args->hPhysicalMemoryObject) : NULL;
    if (Memory == NULL || Args->hAdapter == NULL)
        return STATUS_INVALID_PARAMETER;

    View = ExAllocatePoolWithTag(NonPagedPool, sizeof(*View), TAG_MEMORY);
    if (View == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    View->Magic = DXGKP_VIEW_MAGIC;
    View->Memory = Memory;
    View->Adapter = Args->hAdapter;
    Args->hAdapterMemoryObject = View;
    return STATUS_SUCCESS;
}

static
VOID
APIENTRY
DxgkCbClosePhysicalMemoryObject(_In_ const DXGKARGCB_CLOSE_PHYSICAL_MEMORY_OBJECT *Args)
{
    PDXGKP_ADAPTER_VIEW View = (Args != NULL) ? Args->hAdapterMemoryObject : NULL;

    PAGED_CODE();

    if (View != NULL && View->Magic == DXGKP_VIEW_MAGIC)
    {
        View->Magic = 0;
        ExFreePoolWithTag(View, TAG_MEMORY);
    }
}

static
NTSTATUS
APIENTRY
DxgkCbCreatePhysicalMemoryObject(_Inout_ PDXGKARGCB_CREATE_PHYSICAL_MEMORY_OBJECT Args)
{
    DXGKARGCB_OPEN_PHYSICAL_MEMORY_OBJECT Open;
    PDXGKP_MEMORY Memory;
    NTSTATUS Status;

    PAGED_CODE();

    if (Args == NULL)
        return STATUS_INVALID_PARAMETER;

    DXGKRNL_TRACE("DxgkCbCreatePhysicalMemoryObject: adapter %p size 0x%Ix type %d cache %d "
                  "(0x%I64x 0x%I64x 0x%I64x 0x%lx)\n",
                  Args->hAdapter, Args->Size, Args->Type, Args->CacheType,
                  Args->Mdl.LowAddress.QuadPart, Args->Mdl.HighAddress.QuadPart,
                  Args->Mdl.SkipBytes.QuadPart, Args->Mdl.Flags);

    Args->hPhysicalMemoryObject = NULL;
    Args->hAdapterMemoryObject = NULL;
    if (Args->Size == 0)
        return STATUS_INVALID_PARAMETER;

    Memory = DxgkpNewMemory(Args->Type, Args->CacheType, Args->Size);
    if (Memory == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Memory->DriverContext = Args->Context;

    switch (Args->Type)
    {
        case DXGK_PHYSICAL_MEMORY_TYPE_MDL:
            Status = DxgkpAllocatePages(Memory, Args->Mdl.LowAddress, Args->Mdl.HighAddress,
                                        Args->Mdl.SkipBytes, Args->Mdl.Flags);
            break;

        case DXGK_PHYSICAL_MEMORY_TYPE_CONTIGUOUS_MEMORY:
            Status = DxgkpAllocateContiguous(Memory,
                                             Args->ContiguousMemory.LowestAcceptableAddress,
                                             Args->ContiguousMemory.HighestAcceptableAddress,
                                             Args->ContiguousMemory.BoundaryAddressMultiple);
            break;

        case DXGK_PHYSICAL_MEMORY_TYPE_IO_SPACE:
            Memory->FirstPage = (PFN_NUMBER)(Args->IOSpace.BaseAddress.QuadPart >> PAGE_SHIFT);
            Status = (Args->IOSpace.BaseAddress.QuadPart & (PAGE_SIZE - 1))
                         ? STATUS_DATATYPE_MISALIGNMENT : STATUS_SUCCESS;
            break;

        default:
            DPRINT1("DXGKRNL: the graphics driver wants memory of type %d, not there yet\n",
                    Args->Type);
            Status = STATUS_NOT_SUPPORTED;
            break;
    }

    if (NT_SUCCESS(Status) && Args->hAdapter != NULL)
    {
        Open.hPhysicalMemoryObject = Memory;
        Open.hAdapter = Args->hAdapter;
        Status = DxgkCbOpenPhysicalMemoryObject(&Open);
        if (NT_SUCCESS(Status))
            Args->hAdapterMemoryObject = Open.hAdapterMemoryObject;
    }

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("DXGKRNL: no memory of type %d, 0x%Ix bytes, for the graphics driver: 0x%lx\n",
                Args->Type, Args->Size, Status);
        DxgkpDeleteMemory(Memory);
        return Status;
    }

    Args->hPhysicalMemoryObject = Memory;
    return STATUS_SUCCESS;
}

static
VOID
APIENTRY
DxgkCbDestroyPhysicalMemoryObject(_In_ const DXGKARGCB_DESTROY_PHYSICAL_MEMORY_OBJECT *Args)
{
    DXGKARGCB_CLOSE_PHYSICAL_MEMORY_OBJECT Close;
    PDXGKP_MEMORY Memory;

    PAGED_CODE();

    if (Args == NULL)
        return;

    DXGKRNL_TRACE("DxgkCbDestroyPhysicalMemoryObject: %p %p\n",
                  Args->hPhysicalMemoryObject, Args->hAdapterMemoryObject);

    Close.hAdapterMemoryObject = Args->hAdapterMemoryObject;
    DxgkCbClosePhysicalMemoryObject(&Close);

    Memory = DxgkpGetMemory(Args->hPhysicalMemoryObject);
    if (Memory != NULL)
        DxgkpDeleteMemory(Memory);
}

static
NTSTATUS
APIENTRY
DxgkCbMapPhysicalMemory(_Inout_ PDXGKARGCB_MAP_PHYSICAL_MEMORY Args)
{
    PDXGKP_MAPPING Mapping;
    PDXGKP_MEMORY Memory;
    PPFN_NUMBER Pages;
    SIZE_T First, Count, i;
    KPROCESSOR_MODE Mode;

    PAGED_CODE();

    if (Args == NULL)
        return STATUS_INVALID_PARAMETER;

    DXGKRNL_TRACE("DxgkCbMapPhysicalMemory: %p mode %d offset 0x%Ix size 0x%Ix\n",
                  Args->hPhysicalMemoryObject, Args->AccessMode, Args->Offset, Args->Size);

    Memory = DxgkpGetMemory(Args->hPhysicalMemoryObject);
    if (Memory == NULL || Args->Size == 0 || Args->Offset >= Memory->Size ||
        Args->Size > Memory->Size - Args->Offset)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Args->pMappedAddress = NULL;
    Mode = (Args->AccessMode == DXGK_ACCESS_MODE_USER_MODE) ? UserMode : KernelMode;
    First = Args->Offset >> PAGE_SHIFT;
    Count = ADDRESS_AND_SIZE_TO_SPAN_PAGES(Args->Offset, Args->Size);

    Mapping = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Mapping), TAG_MEMORY);
    if (Mapping == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Mapping->Mdl = NULL;

    if (Memory->Contiguous != NULL && Mode == KernelMode)
    {
        /* It has an address already */
        Mapping->Address = (PUCHAR)Memory->Contiguous + (First << PAGE_SHIFT);
    }
    else
    {
        if (Count > (MAXULONG >> PAGE_SHIFT))
        {
            ExFreePoolWithTag(Mapping, TAG_MEMORY);
            return STATUS_INVALID_PARAMETER;
        }

        Mapping->Mdl = IoAllocateMdl(NULL, (ULONG)(Count << PAGE_SHIFT), FALSE, FALSE, NULL);
        if (Mapping->Mdl == NULL)
        {
            ExFreePoolWithTag(Mapping, TAG_MEMORY);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        Pages = MmGetMdlPfnArray(Mapping->Mdl);
        for (i = 0; i < Count; i++)
            Pages[i] = DxgkpMemoryPage(Memory, First + i);
        Mapping->Mdl->MdlFlags |= MDL_PAGES_LOCKED;

        _SEH2_TRY
        {
            Mapping->Address = MmMapLockedPagesSpecifyCache(Mapping->Mdl, Mode, Memory->CacheType,
                                                            NULL, FALSE, NormalPagePriority);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Mapping->Address = NULL;
        }
        _SEH2_END;

        if (Mapping->Address == NULL)
        {
            IoFreeMdl(Mapping->Mdl);
            ExFreePoolWithTag(Mapping, TAG_MEMORY);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    ExAcquireFastMutex(&Memory->Lock);
    InsertTailList(&Memory->Mappings, &Mapping->Entry);
    ExReleaseFastMutex(&Memory->Lock);

    Args->pMappedAddress = Mapping->Address;
    Args->Offset = BYTE_OFFSET(Args->Offset);
    Args->Size = Count << PAGE_SHIFT;
    return STATUS_SUCCESS;
}

static
VOID
APIENTRY
DxgkCbUnmapPhysicalMemory(_In_ const DXGKARGCB_UNMAP_PHYSICAL_MEMORY *Args)
{
    PDXGKP_MAPPING Mapping, Found = NULL;
    PDXGKP_MEMORY Memory;
    PLIST_ENTRY Entry;

    PAGED_CODE();

    Memory = (Args != NULL) ? DxgkpGetMemory(Args->hPhysicalMemoryObject) : NULL;
    if (Memory == NULL)
        return;

    ExAcquireFastMutex(&Memory->Lock);
    for (Entry = Memory->Mappings.Flink; Entry != &Memory->Mappings; Entry = Entry->Flink)
    {
        Mapping = CONTAINING_RECORD(Entry, DXGKP_MAPPING, Entry);
        if (Mapping->Address == PAGE_ALIGN(Args->pBaseAddress))
        {
            RemoveEntryList(Entry);
            Found = Mapping;
            break;
        }
    }
    ExReleaseFastMutex(&Memory->Lock);

    if (Found != NULL)
        DxgkpDeleteMapping(Found);
    else
        DPRINT1("DXGKRNL: the graphics driver unmaps %p, which isn't mapped\n", Args->pBaseAddress);
}

/* The list and its page numbers are one block of memory */
static
NTSTATUS
APIENTRY
DxgkCbAllocateAdl(_Inout_ PDXGKARGCB_ALLOCATE_ADL Args)
{
    PDXGKP_ADAPTER_VIEW View = (Args != NULL) ? Args->hAdapterMemoryObject : NULL;
    PDXGKP_MEMORY Memory;
    SIZE_T First, Count, i;
    BOOLEAN Contiguous = TRUE;
    PDXGK_ADL Adl;

    PAGED_CODE();

    if (View == NULL || View->Magic != DXGKP_VIEW_MAGIC)
        return STATUS_INVALID_PARAMETER;
    Memory = View->Memory;

    DXGKRNL_TRACE("DxgkCbAllocateAdl: %p offset 0x%Ix size 0x%Ix flags 0x%x\n",
                  View, Args->Offset, Args->Size, Args->Flags.Value);

    if (Args->Size == 0 || BYTE_OFFSET(Args->Offset) != 0 || BYTE_OFFSET(Args->Size) != 0 ||
        Args->Offset >= Memory->Size || Args->Size > Memory->Size - Args->Offset ||
        (Args->Size >> PAGE_SHIFT) > MAXULONG)
    {
        return STATUS_INVALID_PARAMETER;
    }

    First = Args->Offset >> PAGE_SHIFT;
    Count = Args->Size >> PAGE_SHIFT;
    if (Memory->Mdl != NULL)
    {
        if (Args->Flags.RequireContiguous)
            return STATUS_INVALID_PARAMETER;

        for (i = 1; i < Count && Contiguous; i++)
            Contiguous = (DxgkpMemoryPage(Memory, First + i) == DxgkpMemoryPage(Memory, First) + i);
    }
    if (!Args->Flags.RequireContiguous && !Args->Flags.PreferContiguous)
        Contiguous = FALSE;

    Adl = ExAllocatePoolWithTag(NonPagedPool,
                                sizeof(*Adl) + (Contiguous ? 0 : Count * sizeof(DXGK_PAGE_NUMBER)),
                                TAG_MEMORY);
    if (Adl == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Adl->PageCount = (UINT)Count;
    Adl->Flags.Value = 0;
    if (Contiguous)
    {
        Adl->Flags.Contiguous = TRUE;
        Adl->BasePageNumber = DxgkpMemoryPage(Memory, First);
    }
    else
    {
        Adl->Pages = (DXGK_PAGE_NUMBER *)(Adl + 1);
        for (i = 0; i < Count; i++)
            Adl->Pages[i] = DxgkpMemoryPage(Memory, First + i);
    }

    InterlockedIncrement(&Memory->AdlCount);
    Args->pAdl = Adl;
    return STATUS_SUCCESS;
}

static
VOID
APIENTRY
DxgkCbFreeAdl(_In_ const DXGKARGCB_FREE_ADL *Args)
{
    PDXGKP_ADAPTER_VIEW View = (Args != NULL) ? Args->hAdapterMemoryObject : NULL;

    PAGED_CODE();

    if (View == NULL || View->Magic != DXGKP_VIEW_MAGIC || Args->pAdl == NULL)
        return;

    ExFreePoolWithTag(Args->pAdl, TAG_MEMORY);
    InterlockedDecrement(&View->Memory->AdlCount);
}

/* THE TABLE *****************************************************************/

VOID
DxgkpFillMemoryCallbacks(_Inout_ PDXGK_INTERFACE Interface)
{
    if (Interface->Version >= DXGKDDI_INTERFACE_VERSION_WDDM2_4)
    {
        Interface->DxgkCbAllocateContiguousMemory = (PVOID)DxgkCbAllocateContiguousMemory;
        Interface->DxgkCbFreeContiguousMemory = (PVOID)DxgkCbFreeMemory;
        Interface->DxgkCbAllocatePagesForMdl = (PVOID)DxgkCbAllocatePagesForMdl;
        Interface->DxgkCbFreePagesFromMdl = (PVOID)DxgkCbFreeMemory;
        Interface->DxgkCbMapMdlToIoMmu = (PVOID)DxgkCbMapMdlToIoMmu;
        Interface->DxgkCbUnmapMdlFromIoMmu = (PVOID)DxgkCbUnmapMdlFromIoMmu;
    }

    if (Interface->Version >= DXGKDDI_INTERFACE_VERSION_WDDM2_9)
    {
        Interface->DxgkCbCreatePhysicalMemoryObject = (PVOID)DxgkCbCreatePhysicalMemoryObject;
        Interface->DxgkCbDestroyPhysicalMemoryObject = (PVOID)DxgkCbDestroyPhysicalMemoryObject;
        Interface->DxgkCbMapPhysicalMemory = (PVOID)DxgkCbMapPhysicalMemory;
        Interface->DxgkCbUnmapPhysicalMemory = (PVOID)DxgkCbUnmapPhysicalMemory;
        Interface->DxgkCbAllocateAdl = (PVOID)DxgkCbAllocateAdl;
        Interface->DxgkCbFreeAdl = (PVOID)DxgkCbFreeAdl;
        Interface->DxgkCbOpenPhysicalMemoryObject = (PVOID)DxgkCbOpenPhysicalMemoryObject;
        Interface->DxgkCbClosePhysicalMemoryObject = (PVOID)DxgkCbClosePhysicalMemoryObject;
    }
}
