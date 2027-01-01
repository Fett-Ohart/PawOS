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

#ifdef GRAFT_KERNEL
/*
 * ---- A log that survives a freeze ----
 * A line printed by an ordinary thread is on the disk before that thread goes on, so when the PC stands still,
 * the last line in the file is the last thing that worked. Where writing isn't possible (interrupts, spinlocks)
 * the line waits in memory for the next ordinary one, or for our writer, who looks ten times a second.
 */
static char LogWaiting[65536];
static ULONG LogCount, LogLost;
static KSPIN_LOCK LogLock;
static KMUTEX LogTurn;      /* one writer at a time, so that the lines stay in order */
static HANDLE LogFile;
static PETHREAD LogWriter;
static KEVENT LogStop;

static void LogKeep(const char *line, ULONG n)
{
    KIRQL old;
    KeRaiseIrql(HIGH_LEVEL, &old);
    KeAcquireSpinLockAtDpcLevel(&LogLock);
    if (n <= sizeof(LogWaiting) - LogCount) { RtlCopyMemory(LogWaiting + LogCount, line, n); LogCount += n; }
    else LogLost++;
    KeReleaseSpinLockFromDpcLevel(&LogLock);
    KeLowerIrql(old);
}

/* "Everything really onto the disk now." NT has no Zw function for it that a driver may call. */
static void LogPush(void)
{
    PFILE_OBJECT file;
    PDEVICE_OBJECT device;
    IO_STATUS_BLOCK io;
    KEVENT done;
    PIRP irp;

    if (!NT_SUCCESS(ObReferenceObjectByHandle(LogFile, 0, *IoFileObjectType, KernelMode, (PVOID *)&file, NULL))) return;
    device = IoGetRelatedDeviceObject(file);
    KeInitializeEvent(&done, NotificationEvent, FALSE);
    if ((irp = IoBuildSynchronousFsdRequest(IRP_MJ_FLUSH_BUFFERS, device, NULL, 0, NULL, &done, &io)))
    {
        IoGetNextIrpStackLocation(irp)->FileObject = file;
        if (IoCallDriver(device, irp) == STATUS_PENDING) KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, NULL);
    }
    ObDereferenceObject(file);
}

static void LogWrite(void)
{
    static char now[4096]; /* guarded by LogTurn */
    LARGE_INTEGER end;
    IO_STATUS_BLOCK io;
    BOOLEAN any = FALSE;
    ULONG n, lost;
    KIRQL old;

    end.HighPart = -1;
    end.LowPart = FILE_WRITE_TO_END_OF_FILE;
    KeWaitForSingleObject(&LogTurn, Executive, KernelMode, FALSE, NULL);
    for (;;)
    {
        KeRaiseIrql(HIGH_LEVEL, &old);
        KeAcquireSpinLockAtDpcLevel(&LogLock);
        n = min(LogCount, sizeof(now) - 80);
        RtlCopyMemory(now, LogWaiting, n);
        LogCount -= n;
        RtlMoveMemory(LogWaiting, LogWaiting + n, LogCount);
        lost = LogCount ? 0 : LogLost;
        if (lost) LogLost = 0;
        KeReleaseSpinLockFromDpcLevel(&LogLock);
        KeLowerIrql(old);
        if (lost) n += _snprintf(now + n, 80, "graft: %lu lines came too fast and are missing here\r\n", lost);
        if (!n || !LogFile) break;
        ZwWriteFile(LogFile, NULL, NULL, NULL, &io, now, n, &end, NULL);
        any = TRUE;
    }
    if (any) LogPush();
    KeReleaseMutex(&LogTurn, FALSE);
}

static VOID NTAPI LogThread(PVOID nothing)
{
    LARGE_INTEGER often;
    often.QuadPart = -1000000; /* a tenth of a second */
    while (KeWaitForSingleObject(&LogStop, Executive, KernelMode, FALSE, &often) == STATUS_TIMEOUT) if (LogCount) LogWrite();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

int host_registry_text(void *registry_path, const unsigned short *name, char *text, size_t size)
{
    UNICODE_STRING us;
    OBJECT_ATTRIBUTES oa;
    HANDLE key;
    ULONG_PTR room[70];
    PKEY_VALUE_PARTIAL_INFORMATION v = (PVOID)room;
    ULONG n, i;

    InitializeObjectAttributes(&oa, registry_path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &oa))) return 0;
    RtlInitUnicodeString(&us, name);
    if (!NT_SUCCESS(ZwQueryValueKey(key, &us, KeyValuePartialInformation, v, sizeof(room), &n)) || v->Type != REG_SZ) v = NULL;
    ZwClose(key);
    if (!v) return 0;
    for (i = 0; i < v->DataLength / 2 && i + 1 < size; i++) text[i] = (char)((PWSTR)v->Data)[i];
    text[i] = 0;
    return 1;
}

static UNICODE_STRING OwnKey; /* the driver's own registry key */

void host_start_values(void (*each)(const char *name, const char *text))
{
    WCHAR wide[300];
    UNICODE_STRING us = { 0, sizeof(wide), wide };
    OBJECT_ATTRIBUTES oa;
    HANDLE key;
    ULONG_PTR room[70];
    PKEY_VALUE_FULL_INFORMATION v = (PVOID)room;
    char name[64], text[64];
    ULONG n, i, at;

    if (!OwnKey.Buffer) return;
    if (!NT_SUCCESS(RtlAppendUnicodeStringToString(&us, &OwnKey)) || !NT_SUCCESS(RtlAppendUnicodeToString(&us, L"\\StartValues"))) return;
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &oa))) return;
    for (at = 0; at < 32; at++)
    {
        NTSTATUS Status = ZwEnumerateValueKey(key, at, KeyValueFullInformation, v, sizeof(room), &n);
        if (Status == STATUS_NO_MORE_ENTRIES) break;
        if (!NT_SUCCESS(Status) || v->Type != REG_SZ || v->NameLength / 2 >= sizeof(name) || v->DataLength / 2 > sizeof(text)) continue;
        for (i = 0; i < v->NameLength / 2; i++) name[i] = (char)v->Name[i];
        name[i] = 0;
        for (i = 0; i < v->DataLength / 2 && i + 1 < sizeof(text); i++) text[i] = (char)((PWSTR)((PCHAR)v + v->DataOffset))[i];
        text[i] = 0;
        each(name, text);
    }
    ZwClose(key);
}

/* The value LogFile in the driver's own registry key says where. Without it there is no file, but GRAFT_ALL_ON has one for each driver: \SystemRoot\pawgrafts-NAME.log */
void host_log_open(void *registry_path)
{
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"LogFile"), path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    HANDLE key, thread;
    ULONG_PTR room[70];
    PKEY_VALUE_PARTIAL_INFORMATION v = (PVOID)room;
    ULONG n;

    if (!OwnKey.Buffer && (OwnKey.Buffer = ExAllocatePoolWithTag(NonPagedPool, ((PUNICODE_STRING)registry_path)->Length, 'yKrG')))
    {
        OwnKey.MaximumLength = ((PUNICODE_STRING)registry_path)->Length;
        RtlCopyUnicodeString(&OwnKey, registry_path);
    }

    InitializeObjectAttributes(&oa, registry_path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (LogFile || !NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &oa))) return;
    if (!NT_SUCCESS(ZwQueryValueKey(key, &name, KeyValuePartialInformation, v, sizeof(room), &n)) || v->Type != REG_SZ || v->DataLength < 4) v = NULL;
    ZwClose(key);
    if (v)
    {
        path.Buffer = (PWSTR)v->Data;
        path.Length = path.MaximumLength = (USHORT)(v->DataLength - sizeof(WCHAR));
    }
    else
    {
#ifdef GRAFT_ALL_ON
        static WCHAR own[120];
        UNICODE_STRING service = *(PUNICODE_STRING)registry_path;
        for (n = service.Length / sizeof(WCHAR); n && service.Buffer[n - 1] != L'\\'; n--) ;
        service.Buffer += n;
        service.Length -= (USHORT)(n * sizeof(WCHAR));
        path.Buffer = own;
        path.Length = 0;
        path.MaximumLength = sizeof(own);
        RtlAppendUnicodeToString(&path, L"\\SystemRoot\\pawgrafts-");
        RtlAppendUnicodeStringToString(&path, &service);
        RtlAppendUnicodeToString(&path, L".log");
#else
        return;
#endif
    }

    KeInitializeSpinLock(&LogLock);
    KeInitializeMutex(&LogTurn, 0);
    KeInitializeEvent(&LogStop, NotificationEvent, FALSE);
    LogCount = LogLost = 0;
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&key, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF,
                                 FILE_WRITE_THROUGH | FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0)))
    {
        host_log("graft: the log file can't be opened, so no log\n");
        return;
    }
    LogFile = key;
    if (NT_SUCCESS(PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, LogThread, NULL)))
    {
        ObReferenceObjectByHandle(thread, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&LogWriter, NULL);
        ZwClose(thread);
    }
    host_log("\ngraft: ---- log opened ----\n");
}

void host_log_close(void)
{
    HANDLE file = LogFile;
    if (OwnKey.Buffer) ExFreePoolWithTag(OwnKey.Buffer, 'yKrG');
    OwnKey.Buffer = NULL;
    if (!file) return;
    if (LogWriter)
    {
        KeSetEvent(&LogStop, 0, FALSE);
        KeWaitForSingleObject(LogWriter, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(LogWriter);
        LogWriter = NULL;
    }
    LogWrite();
    LogFile = NULL;
    ZwClose(file);
}
#endif

void host_log(const char *line)
{
    DbgPrint("%s", line);
#ifdef GRAFT_DEBUGCON
    /* Virtual machines only: QEMU writes port 0xE9 to a file (-debugcon file:NAME) */
    WRITE_PORT_BUFFER_UCHAR((PUCHAR)0xE9, (PUCHAR)line, (ULONG)strlen(line));
#endif
#ifdef GRAFT_KERNEL
    if (!LogFile) return;
    LogKeep(line, (ULONG)strlen(line));
    if (KeGetCurrentIrql() == PASSIVE_LEVEL && (__readeflags() & 0x200) && !KeAreAllApcsDisabled()) LogWrite();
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

NTSYSAPI NTSTATUS NTAPI ZwYieldExecution(VOID);
static volatile LONG ShortSleeps;
void host_msleep(unsigned int ms)
{
    LARGE_INTEGER t;
    if (KeGetCurrentIrql() > APC_LEVEL)
    {
        host_udelay(ms * 1000);
        return;
    }
    /* NT's clock ticks every 10 to 16 ms, Linux's every 1 to 4. A driver that looks 2000 times with msleep(1) between would take half a
     * minute instead of two seconds. So the short ones are counted out, letting others run; every eighth really sleeps, for those who get
     * no turn otherwise. */
    if (ms && ms <= 2 && KeGetCurrentIrql() == PASSIVE_LEVEL && (InterlockedIncrement(&ShortSleeps) & 7))
    {
        LARGE_INTEGER hz, end = KeQueryPerformanceCounter(&hz);
        end.QuadPart += hz.QuadPart * ms / 1000;
        do { KeStallExecutionProcessor(20); ZwYieldExecution(); } while (KeQueryPerformanceCounter(NULL).QuadPart < end.QuadPart);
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

void host_clock_fine(int on) { ExSetTimerResolution(10000, !!on); }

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

/* Drivers also ask for this in a DPC. There host_on_each_cpu would move, and then let go of, whichever thread it interrupted. */
static ULONG_PTR NTAPI EmptyCache(ULONG_PTR unused) { __wbinvd(); return 0; }
void host_empty_caches(void) { KeIpiGenericCall(EmptyCache, 0); }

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

    if (_snprintf(path, sizeof(path), *name == '/' ? "%s" : "\\SystemRoot\\%s", name) < 0) return -1;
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
    if (!p) return -2;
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

/* Is any of it ordinary memory, which NT gives to everybody? PASSIVE_LEVEL. */
int host_ram_in(h_u64 phys, h_u64 size)
{
    PPHYSICAL_MEMORY_RANGE r = MmGetPhysicalMemoryRanges(), i;
    int yes = 0;
    if (!r) return 0;
    for (i = r; i->NumberOfBytes.QuadPart; i++)
        if (phys < (h_u64)(i->BaseAddress.QuadPart + i->NumberOfBytes.QuadPart) && (h_u64)i->BaseAddress.QuadPart < phys + size) yes = 1;
    ExFreePool(r);
    return yes;
}

/*
 * ---- Tables the PC's own BIOS left in memory (ACPI) ----
 * PawOS's loader writes down where the list of them is. Drivers may read it, nobody has to run any ACPI code for that.
 */
static void AcpiRoots(h_u64 root[2])
{
    static const WCHAR Top[] = L"\\Registry\\Machine\\Hardware\\Description\\System\\MultifunctionAdapter\\%lu";
    UNICODE_STRING us, id = RTL_CONSTANT_STRING(L"Identifier"), data = RTL_CONSTANT_STRING(L"Configuration Data");
    WCHAR path[100];
    OBJECT_ATTRIBUTES oa;
    HANDLE key;
    ULONG i, n;
    PKEY_VALUE_PARTIAL_INFORMATION v = ExAllocatePoolWithTag(PagedPool, 65536, GRAFT_TAG);

    for (i = 0; v && !root[0] && !root[1] && i < 600; i++) /* the UEFI loader lists 256 PCI buses first */
    {
        _snwprintf(path, 100, Top, i);
        RtlInitUnicodeString(&us, path);
        InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        if (!NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &oa))) continue;
        if (NT_SUCCESS(ZwQueryValueKey(key, &id, KeyValuePartialInformation, v, 65536, &n)) &&
            v->DataLength >= 18 && !_wcsnicmp((PWSTR)v->Data, L"ACPI BIOS", 9) &&
            NT_SUCCESS(ZwQueryValueKey(key, &data, KeyValuePartialInformation, v, 65536, &n)) &&
            v->DataLength >= sizeof(CM_FULL_RESOURCE_DESCRIPTOR) + 2 * sizeof(h_u64))
        {
            PCM_FULL_RESOURCE_DESCRIPTOR d = (PVOID)v->Data;
            if (d->PartialResourceList.Count == 1 && d->PartialResourceList.PartialDescriptors[0].Type == CmResourceTypeDeviceSpecific)
                RtlCopyMemory(root, d + 1, 2 * sizeof(h_u64));
        }
        ZwClose(key);
    }
    if (v) ExFreePoolWithTag(v, GRAFT_TAG);
}

typedef struct { char Name[4]; ULONG Length; UCHAR Rest[28]; } ACPI_HEAD;

/* A copy of the whole table, or NULL. host_free gives it back. */
static ACPI_HEAD *AcpiCopy(h_u64 at)
{
    PHYSICAL_ADDRESS a;
    ACPI_HEAD *p, *copy = NULL;
    ULONG n, i;
    UCHAR sum = 0;

    a.QuadPart = at;
    if (!at || !(p = MmMapIoSpace(a, sizeof(*p), MmNonCached))) return NULL;
    n = p->Length;
    MmUnmapIoSpace(p, sizeof(*p));
    if (n < sizeof(*p) || n > 16 << 20 || !(p = MmMapIoSpace(a, n, MmNonCached))) return NULL;
    if ((copy = host_alloc(n))) RtlCopyMemory(copy, p, n);
    MmUnmapIoSpace(p, n);
    for (i = 0; copy && i < n; i++) sum += ((UCHAR *)copy)[i];
    if (copy && sum) { host_free(copy); copy = NULL; }
    return copy;
}

/* Finds a table by its four letters. Gives a copy, and where the real one lies. */
void *host_acpi_table(const char *name, h_u64 *phys, h_u32 *size)
{
    ACPI_HEAD *root = NULL, *t = NULL;
    h_u64 roots[2] = { 0 }; /* the newer loader notes the pointer to the list first and the list itself second, the older one only the list */
    ULONG wide, at, i;

    AcpiRoots(roots);
    for (i = 0; !root && i < 2; i++)
    {
        if (roots[i] < PAGE_SIZE) continue; /* the UEFI loader leaves the first one empty */
        root = AcpiCopy(roots[i]);
        if (root && memcmp(root->Name, "RSDT", 4) && memcmp(root->Name, "XSDT", 4)) { host_free(root); root = NULL; }
    }
    if (!root)
    {
        char line[120];
        _snprintf(line, sizeof(line), "graft: the PC's list of ACPI tables wasn't found (%I64x, %I64x)\n", roots[0], roots[1]);
        host_log(line);
        return NULL;
    }
    wide = root->Name[0] == 'X' ? 8 : 4;
    for (at = sizeof(*root); !t && at + wide <= root->Length; at += wide)
    {
        h_u64 where = 0;
        RtlCopyMemory(&where, (UCHAR *)root + at, wide);
        t = AcpiCopy(where);
        if (t && memcmp(t->Name, name, 4)) { host_free(t); t = NULL; }
        if (t) { *phys = where; *size = t->Length; }
    }
    host_free(root);
    return t;
}

/*
 * ---- The video BIOS of a laptop's second graphics chip ----
 * Many laptops keep it in the PC's own BIOS and hand it out through an ACPI method _ROM, 4 KB at a time, below the
 * chip's own ACPI name. PawOS's ACPI driver sits as a filter on every PCI device that has such a name, as in Windows,
 * and answers IOCTL_ACPI_EVAL_METHOD there. So the question goes to the top of the chip's own devices. Only reads.
 */
#include <acpiioct.h>

NTKERNELAPI NTSTATUS NTAPI ObReferenceObjectByName(PUNICODE_STRING, ULONG, PACCESS_STATE, ACCESS_MASK, POBJECT_TYPE, KPROCESSOR_MODE, PVOID, PVOID *);

/* The uppermost device of the chip at this place, for ObDereferenceObject */
static PDEVICE_OBJECT PciTop(ULONG bus, ULONG devfn)
{
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Driver\\PCI");
    PDEVICE_OBJECT list[256], top = NULL;
    PDRIVER_OBJECT pci;
    ULONG count = 0, i, n, at, address;

    if (!NT_SUCCESS(ObReferenceObjectByName(&name, OBJ_CASE_INSENSITIVE, NULL, 0, IoDriverObjectType, KernelMode, NULL, (PVOID *)&pci))) return NULL;
    if (!NT_SUCCESS(IoEnumerateDeviceObjectList(pci, list, sizeof(list), &count))) count = 0;
    for (i = 0; i < count; i++)
    {
        if (!top && (list[i]->Flags & DO_BUS_ENUMERATED_DEVICE) &&
            NT_SUCCESS(IoGetDeviceProperty(list[i], DevicePropertyBusNumber, sizeof(at), &at, &n)) && at == bus &&
            NT_SUCCESS(IoGetDeviceProperty(list[i], DevicePropertyAddress, sizeof(address), &address, &n)) &&
            address == ((devfn >> 3) << 16 | (devfn & 7)))
            top = IoGetAttachedDeviceReference(list[i]);
        ObDereferenceObject(list[i]);
    }
    ObDereferenceObject(pci);
    return top;
}

/* How many bytes came, 0 for none */
static ULONG AcpiRomPiece(PDEVICE_OBJECT ask, ULONG at, UCHAR *to, NTSTATUS *s)
{
    struct { ACPI_EVAL_OUTPUT_BUFFER Head; UCHAR Rest[PAGE_SIZE + 64]; } *out;
    ULONG in_space[(FIELD_OFFSET(ACPI_EVAL_INPUT_BUFFER_COMPLEX, Argument) + 2 * ACPI_METHOD_ARGUMENT_LENGTH(sizeof(ULONG)) + 7) / 4] = { 0 };
    PACPI_EVAL_INPUT_BUFFER_COMPLEX in = (PVOID)in_space;
    PACPI_METHOD_ARGUMENT arg = in->Argument;
    IO_STATUS_BLOCK io = { 0 };
    KEVENT done;
    PIRP irp;
    ULONG n = 0;

    *s = STATUS_NO_MEMORY;
    if (!(out = host_alloc(sizeof(*out)))) return 0;
    in->Signature = ACPI_EVAL_INPUT_BUFFER_COMPLEX_SIGNATURE;
    RtlCopyMemory(in->MethodName, "_ROM", 4);
    in->ArgumentCount = 2;
    ACPI_METHOD_SET_ARGUMENT_INTEGER(arg, at);
    arg = ACPI_METHOD_NEXT_ARGUMENT(arg);
    ACPI_METHOD_SET_ARGUMENT_INTEGER(arg, PAGE_SIZE);
    in->Size = 2 * ACPI_METHOD_ARGUMENT_LENGTH(sizeof(ULONG));
    KeInitializeEvent(&done, NotificationEvent, FALSE);
    irp = IoBuildDeviceIoControlRequest(IOCTL_ACPI_EVAL_METHOD, ask, in, sizeof(in_space), out, sizeof(*out), FALSE, &done, &io);
    if (irp)
    {
        *s = IoCallDriver(ask, irp);
        if (*s == STATUS_PENDING) { KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, NULL); *s = io.Status; }
        if (NT_SUCCESS(*s) && io.Information >= FIELD_OFFSET(ACPI_EVAL_OUTPUT_BUFFER, Argument[0].Data) && out->Head.Count == 1 &&
            out->Head.Argument[0].Type == ACPI_METHOD_ARGUMENT_BUFFER)
        {
            n = min(out->Head.Argument[0].DataLength, PAGE_SIZE);
            RtlCopyMemory(to, out->Head.Argument[0].Data, n);
        }
    }
    host_free(out);
    return n;
}

/* Is this the start of a video BIOS from this maker? (The model inside may be a sister's: PC makers don't always change it.) */
static BOOLEAN RomFits(const UCHAR *rom, ULONG n, USHORT vendor)
{
    ULONG at;
    if (n < 0x40 || rom[0] != 0x55 || rom[1] != 0xAA) return FALSE;
    at = rom[0x18] | rom[0x19] << 8;
    return at + 8 <= n && !memcmp(rom + at, "PCIR", 4) && (rom[at + 4] | rom[at + 5] << 8) == vendor;
}

/* Gives the BIOS in one piece of real memory, for host_acpi_rom_free */
void *host_acpi_rom(h_u32 bus, h_u32 devfn, h_u16 vendor, h_u64 *phys, h_u32 *size)
{
    enum { MOST = 1 << 20, QUIET = 64 << 10 };
    PHYSICAL_ADDRESS low = { .QuadPart = 0 }, high = { .QuadPart = 0xFFFFFFFF }, none = { .QuadPart = 0 };
    PDEVICE_OBJECT ask = PciTop(bus, devfn);
    ULONG got = 0, end, i, k;
    NTSTATUS s;
    UCHAR *rom;
    char line[160];

    if (!ask) { host_log("graft: PawOS doesn't know this chip as a device, so its BIOS can't be asked for\n"); return NULL; }
    rom = MmAllocateContiguousMemorySpecifyCache(MOST, low, high, none, MmNonCached); /* it is read uncached later too */
    if (rom)
    {
        end = AcpiRomPiece(ask, 0, rom, &s);
        _snprintf(line, sizeof(line), "graft: the PC's BIOS, asked for this chip's BIOS, says %08lx and gives %lu bytes%s\n", s, end,
                  !end ? "" : RomFits(rom, end, vendor) ? "" : ", not a video BIOS of this maker");
        host_log(line);
        if (RomFits(rom, end, vendor))
            for (got = end, i = end; end == PAGE_SIZE && i < MOST && i - got < QUIET; i += end)
            {   /* past its end some say nothing, some send zeros */
                if (!(end = AcpiRomPiece(ask, i, rom + i, &s))) break;
                for (k = 0; k < end && !rom[i + k]; k++) ;
                if (k < end) got = i + end;
            }
        if (!got) MmFreeContiguousMemorySpecifyCache(rom, MOST, MmNonCached);
    }
    ObDereferenceObject(ask);
    if (!got) return NULL;
    *phys = MmGetPhysicalAddress(rom).QuadPart;
    *size = got;
    return rom;
}
void host_acpi_rom_free(void *rom) { MmFreeContiguousMemorySpecifyCache(rom, 1 << 20, MmNonCached); }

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
