/*
 * PROJECT:     ReactOS system libraries
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Waiting for a value in memory to change (WaitOnAddress)
 * COPYRIGHT:   Copyright 2026 The PawOS project
 */

/*
 * Waiters live on the stack of the waiting thread and hang in one of a fixed
 * number of buckets, picked by the address they wait on. Each waiter sleeps on
 * a keyed event, with the waiter itself as the key.
 *
 * The value is compared while the bucket is locked, and a waker takes the same
 * lock after changing the value. So either the waiter sees the new value, or
 * the waker sees the waiter: a wake can't get lost.
 *
 * Whoever takes a waiter off its list owes it exactly one release of the keyed
 * event. A waiter that times out has to collect that release if a waker was
 * faster, because its stack must not go away before.
 */

/* INCLUDES *****************************************************************/

#include <rtl_vista.h>

#define NDEBUG
#include <debug.h>

/* TYPES AND GLOBALS ********************************************************/

typedef struct _RTLP_ADDRESS_WAITER
{
    LIST_ENTRY ListEntry; /* Has to be first: its alignment makes a valid key */
    const volatile VOID *Address;
    BOOLEAN Queued;
} RTLP_ADDRESS_WAITER, *PRTLP_ADDRESS_WAITER;

typedef struct _RTLP_ADDRESS_BUCKET
{
    RTL_SRWLOCK Lock;
    LIST_ENTRY Waiters; /* Zeroed until the first waiter comes */
} RTLP_ADDRESS_BUCKET, *PRTLP_ADDRESS_BUCKET;

#define RTLP_ADDRESS_BUCKETS 128

static RTLP_ADDRESS_BUCKET RtlpAddressBuckets[RTLP_ADDRESS_BUCKETS];

/* INTERNAL FUNCTIONS ********************************************************/

static
PRTLP_ADDRESS_BUCKET
RtlpGetAddressBucket(
    _In_ const volatile VOID *Address)
{
    ULONG_PTR Key = (ULONG_PTR)Address;

    /* Objects are often 16 or 4096 bytes apart, so mix in the higher bits */
    Key = (Key >> 2) ^ (Key >> 9) ^ (Key >> 16);
    return &RtlpAddressBuckets[Key % RTLP_ADDRESS_BUCKETS];
}

static
BOOLEAN
RtlpAddressValueEquals(
    _In_ const volatile VOID *Address,
    _In_ PVOID CompareAddress,
    _In_ SIZE_T AddressSize)
{
    switch (AddressSize)
    {
        case 1:
            return *(const volatile UCHAR *)Address == *(PUCHAR)CompareAddress;
        case 2:
            return *(const volatile USHORT *)Address == *(PUSHORT)CompareAddress;
        case 4:
            return *(const volatile ULONG *)Address == *(PULONG)CompareAddress;
        default:
#ifdef _WIN64
            return *(const volatile ULONG64 *)Address == *(PULONG64)CompareAddress;
#else
            /* A plain 64-bit read could be torn in two here */
            return InterlockedCompareExchange64((volatile LONG64 *)Address, 0, 0) ==
                   *(PLONG64)CompareAddress;
#endif
    }
}

static
VOID
RtlpWakeAddress(
    _In_ const volatile VOID *Address,
    _In_ BOOLEAN WakeAll)
{
    PRTLP_ADDRESS_BUCKET Bucket = RtlpGetAddressBucket(Address);
    PRTLP_ADDRESS_WAITER Waiter;
    PLIST_ENTRY Entry, Next;
    LIST_ENTRY WakeList;

    /* The other threads are gone by now, some maybe in the middle of a wait.
       Releasing one of those would never return. */
    if (RtlDllShutdownInProgress())
        return;

    InitializeListHead(&WakeList);

    RtlAcquireSRWLockExclusive(&Bucket->Lock);
    if (Bucket->Waiters.Flink != NULL)
    {
        for (Entry = Bucket->Waiters.Flink; Entry != &Bucket->Waiters; Entry = Next)
        {
            Next = Entry->Flink;
            Waiter = CONTAINING_RECORD(Entry, RTLP_ADDRESS_WAITER, ListEntry);
            if (Waiter->Address != Address)
                continue;

            RemoveEntryList(Entry);
            Waiter->Queued = FALSE;
            InsertTailList(&WakeList, Entry);
            if (!WakeAll)
                break;
        }
    }
    RtlReleaseSRWLockExclusive(&Bucket->Lock);

    while (!IsListEmpty(&WakeList))
    {
        /* The waiter is gone once it's released, so unlink it first */
        Entry = RemoveHeadList(&WakeList);
        Waiter = CONTAINING_RECORD(Entry, RTLP_ADDRESS_WAITER, ListEntry);
        NtReleaseKeyedEvent(NULL, Waiter, FALSE, NULL);
    }
}

/* EXPORTED FUNCTIONS ********************************************************/

NTSTATUS
NTAPI
RtlWaitOnAddress(
    _In_ const volatile VOID *Address,
    _In_ PVOID CompareAddress,
    _In_ SIZE_T AddressSize,
    _In_opt_ PLARGE_INTEGER Timeout)
{
    PRTLP_ADDRESS_BUCKET Bucket;
    RTLP_ADDRESS_WAITER Waiter;
    BOOLEAN StillQueued;
    NTSTATUS Status;

    if (AddressSize != 1 && AddressSize != 2 && AddressSize != 4 && AddressSize != 8)
        return STATUS_INVALID_PARAMETER;

    /* Look before locking. This also means that a bad pointer raises its
       exception while the bucket isn't locked. */
    if (!RtlpAddressValueEquals(Address, CompareAddress, AddressSize))
        return STATUS_SUCCESS;

    Bucket = RtlpGetAddressBucket(Address);
    Waiter.Address = Address;
    Waiter.Queued = TRUE;

    RtlAcquireSRWLockExclusive(&Bucket->Lock);
    if (!RtlpAddressValueEquals(Address, CompareAddress, AddressSize))
    {
        RtlReleaseSRWLockExclusive(&Bucket->Lock);
        return STATUS_SUCCESS;
    }
    if (Bucket->Waiters.Flink == NULL)
        InitializeListHead(&Bucket->Waiters);
    InsertTailList(&Bucket->Waiters, &Waiter.ListEntry);
    RtlReleaseSRWLockExclusive(&Bucket->Lock);

    Status = NtWaitForKeyedEvent(NULL, &Waiter, FALSE, Timeout);
    if (Status == STATUS_SUCCESS)
        return STATUS_SUCCESS;

    /* Nobody released us: the time is up, or the wait failed */
    RtlAcquireSRWLockExclusive(&Bucket->Lock);
    StillQueued = Waiter.Queued;
    if (StillQueued)
        RemoveEntryList(&Waiter.ListEntry);
    RtlReleaseSRWLockExclusive(&Bucket->Lock);

    if (!StillQueued)
    {
        /* A waker was faster and is about to release us, or already is */
        NtWaitForKeyedEvent(NULL, &Waiter, FALSE, NULL);
        return STATUS_SUCCESS;
    }

    return Status;
}

VOID
NTAPI
RtlWakeAddressAll(
    _In_ const volatile VOID *Address)
{
    RtlpWakeAddress(Address, TRUE);
}

VOID
NTAPI
RtlWakeAddressSingle(
    _In_ const volatile VOID *Address)
{
    RtlpWakeAddress(Address, FALSE);
}

/* EOF */
