/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Memory, time and deferred work, taken from the NT kernel
 */

#include <ntddk.h>
#include <graft/host.h>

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
