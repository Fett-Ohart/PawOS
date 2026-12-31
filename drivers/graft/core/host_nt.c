/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Memory, time and deferred work, taken from the NT kernel
 */

#ifdef GRAFT_KERNEL
#include <ntifs.h>
#include <ndk/exfuncs.h>
#else
#include <ntddk.h>
#endif
#include <stdio.h>
#include <graft/host.h>

#ifdef GRAFT_KERNEL
NTHALAPI VOID NTAPI HalReturnToFirmware(FIRMWARE_REENTRY Action);
#endif
#define GRAFT_TAG 'tfrG'

NTKERNELAPI VOID NTAPI KeFlushQueuedDpcs(VOID);

void host_log(const char *line)
{
    DbgPrint("%s", line);
#ifdef GRAFT_DEBUGCON
    /* Virtual machines only: QEMU writes port 0xE9 to a file (-debugcon file:NAME) */
    WRITE_PORT_BUFFER_UCHAR((PUCHAR)0xE9, (PUCHAR)line, (ULONG)strlen(line));
#endif
}

void *host_alloc(size_t size)
{
    void *p = ExAllocatePoolWithTag(NonPagedPool, size, GRAFT_TAG);
    if (p) RtlZeroMemory(p, size);
    return p;
}

void host_free(void *p)
{
    ExFreePoolWithTag(p, GRAFT_TAG);
}

void *host_dma_alloc(size_t size, h_u64 *phys)
{
    PHYSICAL_ADDRESS low, high, boundary;
    void *p;

    low.QuadPart = 0;
    high.QuadPart = 0xFFFFFFFF;
    boundary.QuadPart = 0;
    p = MmAllocateContiguousMemorySpecifyCache(size, low, high, boundary, MmCached);
    if (!p) return NULL;
    RtlZeroMemory(p, size);
    *phys = MmGetPhysicalAddress(p).QuadPart;
    return p;
}

void host_dma_free(void *p, size_t size)
{
    MmFreeContiguousMemorySpecifyCache(p, size, MmCached);
}

void *host_iomap(h_u64 phys, size_t size)
{
    PHYSICAL_ADDRESS a;
    a.QuadPart = phys;
    return MmMapIoSpace(a, size, MmNonCached);
}

void host_iounmap(void *p, size_t size)
{
    MmUnmapIoSpace(p, size);
}

h_u64 host_time_ms(void)
{
    return KeQueryInterruptTime() / 10000;
}

void host_udelay(unsigned int us)
{
    /* The kernel doesn't like long stalls in one piece */
    for (; us > 50; us -= 50) KeStallExecutionProcessor(50);
    KeStallExecutionProcessor(us);
}

void host_msleep(unsigned int ms)
{
    LARGE_INTEGER t;
    if (KeGetCurrentIrql() > APC_LEVEL)
    {
        host_udelay(ms * 1000);
        return;
    }
    t.QuadPart = -10000LL * ms;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}

h_u8 host_raise_dispatch(void)
{
    KIRQL old = KeGetCurrentIrql();
    if (old < DISPATCH_LEVEL) KeRaiseIrql(DISPATCH_LEVEL, &old);
    return old;
}

void host_lower_irql(h_u8 old)
{
    if (old < DISPATCH_LEVEL) KeLowerIrql(old);
}

/* ---- Deferred calls, timers, work ---- */

typedef struct { KDPC Dpc; host_fn Fn; void *Arg; } HOST_DPC;
typedef struct { KTIMER Timer; HOST_DPC Dpc; } HOST_TIMER;
typedef struct { WORK_QUEUE_ITEM Item; } HOST_WORK;
C_ASSERT(sizeof(HOST_DPC) <= sizeof(host_opaque));
C_ASSERT(sizeof(HOST_TIMER) <= sizeof(host_opaque));
C_ASSERT(sizeof(HOST_WORK) <= sizeof(host_opaque));
C_ASSERT(sizeof(KMUTEX) <= sizeof(host_opaque));

static VOID NTAPI DpcRoutine(PKDPC Dpc, PVOID Context, PVOID A1, PVOID A2)
{
    HOST_DPC *d = Context;
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(A1);
    UNREFERENCED_PARAMETER(A2);
    d->Fn(d->Arg);
}

static void InitDpc(HOST_DPC *d, host_fn fn, void *arg)
{
    d->Fn = fn;
    d->Arg = arg;
    KeInitializeDpc(&d->Dpc, DpcRoutine, d);
}

void host_dpc_init(host_opaque *d, host_fn fn, void *arg)
{
    InitDpc((HOST_DPC *)d, fn, arg);
}

void host_dpc_queue(host_opaque *d)
{
    KeInsertQueueDpc(&((HOST_DPC *)d)->Dpc, NULL, NULL);
}

void host_dpc_flush(void)
{
    KeFlushQueuedDpcs();
}

void host_timer_init(host_opaque *t, host_fn fn, void *arg)
{
    HOST_TIMER *h = (HOST_TIMER *)t;
    KeInitializeTimer(&h->Timer);
    InitDpc(&h->Dpc, fn, arg);
}

void host_timer_set(host_opaque *t, h_u32 ms)
{
    HOST_TIMER *h = (HOST_TIMER *)t;
    LARGE_INTEGER due;
    due.QuadPart = -10000LL * ms;
    KeSetTimer(&h->Timer, due, &h->Dpc.Dpc);
}

int host_timer_cancel(host_opaque *t)
{
    return KeCancelTimer(&((HOST_TIMER *)t)->Timer);
}

void host_work_init(host_opaque *w, host_fn fn, void *arg)
{
    ExInitializeWorkItem(&((HOST_WORK *)w)->Item, (PWORKER_THREAD_ROUTINE)fn, arg);
}

void host_work_queue(host_opaque *w)
{
    ExQueueWorkItem(&((HOST_WORK *)w)->Item, DelayedWorkQueue);
}

void host_mutex_init(host_opaque *m)
{
    KeInitializeMutex((PKMUTEX)m, 0);
}

void host_mutex_lock(host_opaque *m)
{
    KeWaitForSingleObject(m, Executive, KernelMode, FALSE, NULL);
}

void host_mutex_unlock(host_opaque *m)
{
    KeReleaseMutex((PKMUTEX)m, FALSE);
}

/* ---- For drivers built on Linux's real headers ---- */

#ifdef GRAFT_KERNEL

void *host_thread_id(void) { return KeGetCurrentThread(); }
int host_cpu(void) { return KeGetCurrentProcessorNumber(); }
int host_cpu_count(void) { return KeNumberProcessors; }
int host_irql(void) { return KeGetCurrentIrql(); }

typedef struct { host_fn Fn; void *Arg; } THREAD_START;

static VOID NTAPI ThreadStart(PVOID Context)
{
    THREAD_START t = *(THREAD_START *)Context;
    host_free(Context);
    t.Fn(t.Arg);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* Every thread's NT object, so that the driver only goes once none of them runs in it any more */
typedef struct THREAD_NOTE { struct THREAD_NOTE *Next; PVOID Thread; } THREAD_NOTE;
static THREAD_NOTE *Threads;

void host_threads_wait(void)
{
    THREAD_NOTE *n = InterlockedExchangePointer((PVOID *)&Threads, NULL), *next;
    for (; n; n = next)
    {
        next = n->Next;
        KeWaitForSingleObject(n->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(n->Thread);
        host_free(n);
    }
}

int host_thread_start(host_fn fn, void *arg)
{
    HANDLE h;
    THREAD_NOTE *note;
    THREAD_START *t = host_alloc(sizeof(*t));
    if (!t) return 0;
    t->Fn = fn;
    t->Arg = arg;
    if (!NT_SUCCESS(PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, ThreadStart, t)))
    {
        host_free(t);
        return 0;
    }
    note = host_alloc(sizeof(*note));
    if (note && NT_SUCCESS(ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, NULL, KernelMode, &note->Thread, NULL)))
    {
        do note->Next = Threads;
        while (InterlockedCompareExchangePointer((PVOID *)&Threads, note, note->Next) != note->Next);
    }
    ZwClose(h);
    return 1;
}

void host_event_init(host_opaque *e) { KeInitializeEvent((PKEVENT)e, SynchronizationEvent, FALSE); }
void host_event_set(host_opaque *e) { KeSetEvent((PKEVENT)e, IO_NO_INCREMENT, FALSE); }

void host_event_wait(host_opaque *e, h_u64 ms)
{
    LARGE_INTEGER t;
    t.QuadPart = -10000LL * (LONGLONG)ms;
    KeWaitForSingleObject(e, Executive, KernelMode, FALSE, ms ? &t : NULL);
}

h_u64 host_time_ns(void)
{
    LARGE_INTEGER f, c = KeQueryPerformanceCounter(&f);
    return (h_u64)(c.QuadPart / f.QuadPart) * 1000000000ULL +
           (h_u64)(c.QuadPart % f.QuadPart) * 1000000000ULL / f.QuadPart;
}

h_u64 host_wall_ns(void)
{
    LARGE_INTEGER t;
    KeQuerySystemTime(&t);
    return (t.QuadPart - 116444736000000000LL) * 100;
}

h_u64 host_ram_pages(void)
{
    SYSTEM_BASIC_INFORMATION i;
    if (!NT_SUCCESS(ZwQuerySystemInformation(SystemBasicInformation, &i, sizeof(i), NULL))) return 65536;
    return i.NumberOfPhysicalPages;
}

static const MEMORY_CACHING_TYPE CacheTypes[] = { MmCached, MmNonCached, MmWriteCombined };

void *host_iomap_as(h_u64 phys, size_t size, int cache)
{
    PHYSICAL_ADDRESS a;
    a.QuadPart = phys;
    return MmMapIoSpace(a, size, CacheTypes[cache]);
}

void *host_block_alloc(size_t size, h_u64 max_phys)
{
    PHYSICAL_ADDRESS low, high, boundary;
    void *p;

    /* A block that may not cross a multiple of its own size has to start on one */
    low.QuadPart = 0;
    high.QuadPart = max_phys;
    boundary.QuadPart = size;
    p = MmAllocateContiguousMemorySpecifyCache(size, low, high, boundary, MmCached);
    if (p && (MmGetPhysicalAddress(p).QuadPart & (size - 1)))
    {
        MmFreeContiguousMemory(p);
        p = NULL;
    }
    return p;
}

void host_block_free(void *p) { MmFreeContiguousMemory(p); }
h_u64 host_phys(void *p) { return MmGetPhysicalAddress(p).QuadPart; }

/* IoAllocateMdl's own size field ends at 32 MB */
static PMDL list_new(const h_u64 *pfns, unsigned int count)
{
    PMDL mdl = ExAllocatePoolWithTag(NonPagedPool, sizeof(MDL) + count * sizeof(PFN_NUMBER), GRAFT_TAG);
    PPFN_NUMBER list;
    unsigned int i;

    if (!mdl) return NULL;
    MmInitializeMdl(mdl, NULL, (SIZE_T)count * PAGE_SIZE);
    list = MmGetMdlPfnArray(mdl);
    for (i = 0; i < count; i++) list[i] = (PFN_NUMBER)pfns[i];
    mdl->MdlFlags |= MDL_PAGES_LOCKED;
    return mdl;
}

void *host_map_pages(const h_u64 *pfns, unsigned int count, int cache, void **cookie)
{
    PMDL mdl = list_new(pfns, count);
    void *p;

    if (!mdl) return NULL;
    p = MmMapLockedPagesSpecifyCache(mdl, KernelMode, CacheTypes[cache], NULL, FALSE, NormalPagePriority);
    if (!p) { ExFreePoolWithTag(mdl, GRAFT_TAG); return NULL; }
    *cookie = mdl;
    return p;
}

void host_unmap_pages(void *p, void *cookie)
{
    MmUnmapLockedPages(p, cookie);
    ExFreePoolWithTag(cookie, GRAFT_TAG);
}

void host_on_each_cpu(host_fn fn, void *arg)
{
    KAFFINITY all = KeQueryActiveProcessors(), one;
    for (one = 1; one; one <<= 1)
    {
        if (!(all & one)) continue;
        KeSetSystemAffinityThread(one);
        fn(arg);
    }
    KeRevertToUserAffinityThread();
}

/*
 * The page tables show themselves in memory at a fixed place, one entry of 8 bytes for each page.
 * Bits 3 and 4 pick the kind of memory: PawOS and Linux number the four kinds alike (KiInitializeCpu sets them up).
 */
#define ENTRY_OF(va, base) ((volatile LONG64 *)((base) + (((ULONG64)(va) >> ((base) == PDE_BASE ? 18 : 9)) & \
                            ((base) == PDE_BASE ? 0x3FFFFFF8ULL : 0x7FFFFFFFF8ULL))))
#define ENTRY_KIND 0x18
#define ENTRY_BIG  0x80
static const LONG64 EntryKinds[] = { 0, 0x18, 0x08 }; /* cached, uncached, write combining */

static volatile LONG64 *entry_of(void *page)
{
    if (*ENTRY_OF(page, PDE_BASE) & ENTRY_BIG) return NULL; /* 2 MB at once: can't change a part of it */
    return ENTRY_OF(page, PTE_BASE);
}

int host_get_cache(void *page)
{
    volatile LONG64 *e = entry_of(page);
    int i;
    for (i = 0; e && i < 3; i++) if ((*e & ENTRY_KIND) == EntryKinds[i]) return i;
    return -1;
}

struct pages { void *const *list; unsigned int count; };
static BORDER void forget_entries(void *arg)
{
    struct pages *p = arg;
    unsigned int i;
    for (i = 0; i < p->count; i++) __invlpg(p->list[i]);
}

unsigned int host_set_cache(void *const *list, unsigned int count, int cache)
{
    struct pages all = { list, count };
    unsigned int i, at, left = 0;

    for (i = 0; i < count; i++)
    {
        volatile LONG64 *e = entry_of(list[i]);
        LONG64 was;
        if (!e) { left++; continue; }
        /* The processor may mark the entry as used at any moment. Don't lose that. */
        do was = *e; while (InterlockedCompareExchange64(e, (was & ~(LONG64)ENTRY_KIND) | EntryKinds[cache], was) != was);
    }
    host_on_each_cpu(forget_entries, &all);
    /* Every processor's cache lets go of these lines, whoever does the asking */
    _mm_mfence();
    for (i = 0; i < count; i++)
        for (at = 0; at < PAGE_SIZE; at += 64) __asm__ __volatile__("clflush %0" : "+m"(*((char *)list[i] + at)));
    _mm_mfence();
    return left;
}

int host_pci_space(h_u32 bus, h_u32 devfn, h_u32 at, void *data, h_u32 size, int write)
{
    PCI_SLOT_NUMBER slot;
    slot.u.AsULONG = 0;
    slot.u.bits.DeviceNumber = devfn >> 3;
    slot.u.bits.FunctionNumber = devfn & 7;
    return write ? HalSetBusDataByOffset(PCIConfiguration, bus, slot.u.AsULONG, data, at, size)
                 : HalGetBusDataByOffset(PCIConfiguration, bus, slot.u.AsULONG, data, at, size);
}

int host_file_read(const char *name, void **data, size_t *size)
{
    char path[256];
    WCHAR wide[256];
    UNICODE_STRING us;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    FILE_STANDARD_INFORMATION info;
    HANDLE h;
    LARGE_INTEGER zero;
    void *p = NULL;
    int i;

    if (_snprintf(path, sizeof(path), "\\SystemRoot\\%s", name) < 0) return -1;
    path[sizeof(path) - 1] = 0;
    for (i = 0; (wide[i] = path[i] == '/' ? '\\' : (UCHAR)path[i]); i++) ;
    RtlInitUnicodeString(&us, wide);
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&h, GENERIC_READ | SYNCHRONIZE, &oa, &io, NULL, 0, FILE_SHARE_READ, FILE_OPEN,
                                 FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0))) return -1;
    zero.QuadPart = 0;
    if (NT_SUCCESS(ZwQueryInformationFile(h, &io, &info, sizeof(info), FileStandardInformation)) &&
        info.EndOfFile.QuadPart > 0 && info.EndOfFile.QuadPart < 256 << 20 && (p = host_alloc((size_t)info.EndOfFile.QuadPart)))
    {
        if (!NT_SUCCESS(ZwReadFile(h, NULL, NULL, NULL, &io, p, info.EndOfFile.LowPart, &zero, NULL)) ||
            io.Information != info.EndOfFile.LowPart)
        {
            host_free(p);
            p = NULL;
        }
    }
    ZwClose(h);
    if (!p) return -1;
    *data = p;
    *size = info.EndOfFile.LowPart;
    return 0;
}

int host_is_ram(h_u64 pfn)
{
    PPHYSICAL_MEMORY_RANGE r = MmGetPhysicalMemoryRanges(), i;
    int yes = 0;
    if (!r) return 0;
    for (i = r; i->NumberOfBytes.QuadPart; i++)
        if (pfn - (i->BaseAddress.QuadPart >> PAGE_SHIFT) < (h_u64)(i->NumberOfBytes.QuadPart >> PAGE_SHIFT)) yes = 1;
    ExFreePool(r);
    return yes;
}

void host_power(int restart)
{
    if (restart) HalReturnToFirmware(HalRebootRoutine);
    NtShutdownSystem(ShutdownPowerOff);
}

void host_stay_loaded(void *driver_object) { ObReferenceObject(driver_object); }

void host_panic(const char *why)
{
    host_log(why);
    KeBugCheckEx(0xDEADDEAD, 'tfrG', (ULONG_PTR)why, 0, 0);
}

#endif
