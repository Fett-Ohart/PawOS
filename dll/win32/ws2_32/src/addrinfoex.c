/*
 * PROJECT:     PawOS WinSock 2 API
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Looking up names without waiting for the answer (GetAddrInfoExW)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * GetAddrInfoW does the looking up. A caller that doesn't want to wait gets a
 * thread that asks for it. Only the normal name service (DNS and the hosts
 * file) is asked, and a time limit counts for such callers only.
 */

#include <ws2_32.h>
#include <ws2tcpip.h>

#define NDEBUG
#include <debug.h>

typedef struct _LOOKUP
{
    LIST_ENTRY Entry;
    BOOL Listed;            /* Nobody has told the caller the end yet */
    LPOVERLAPPED Overlapped;
    LPLOOKUPSERVICE_COMPLETION_ROUTINE Routine;
    PADDRINFOEXW *Result;
    PWSTR Name;
    PWSTR Service;
    ADDRINFOW Hints;
    BOOL HaveHints;
    HANDLE Timer;           /* Tells the time limit's thread that it's over */
    DWORD Limit;
    LONG References;
} LOOKUP, *PLOOKUP;

static RTL_SRWLOCK LookupLock = RTL_SRWLOCK_INIT;
static LIST_ENTRY Lookups = { &Lookups, &Lookups };

VOID
WSAAPI
FreeAddrInfoExW(
    _In_opt_ PADDRINFOEXW Info)
{
    PADDRINFOEXW Next;

    for (; Info; Info = Next)
    {
        Next = Info->ai_next;
        if (Info->ai_canonname)
            HeapFree(WsSockHeap, 0, Info->ai_canonname);
        if (Info->ai_addr)
            HeapFree(WsSockHeap, 0, Info->ai_addr);
        HeapFree(WsSockHeap, 0, Info);
    }
}

static
INT
LookupNow(
    _In_opt_ PCWSTR Name,
    _In_opt_ PCWSTR Service,
    _In_opt_ const ADDRINFOW *Hints,
    _Out_ PADDRINFOEXW *Result)
{
    PADDRINFOW Plain, Item;
    PADDRINFOEXW *Link = Result, New;
    INT Error;

    *Result = NULL;
    Error = GetAddrInfoW(Name, Service, Hints, &Plain);
    if (Error)
        return Error;

    for (Item = Plain; Item; Item = Item->ai_next)
    {
        New = HeapAlloc(WsSockHeap, HEAP_ZERO_MEMORY, sizeof(*New));
        if (!New)
        {
            Error = WSA_NOT_ENOUGH_MEMORY;
            break;
        }
        New->ai_flags = Item->ai_flags;
        New->ai_family = Item->ai_family;
        New->ai_socktype = Item->ai_socktype;
        New->ai_protocol = Item->ai_protocol;
        New->ai_addrlen = Item->ai_addrlen;
        /* The new list takes these over */
        New->ai_canonname = Item->ai_canonname;
        New->ai_addr = Item->ai_addr;
        Item->ai_canonname = NULL;
        Item->ai_addr = NULL;
        *Link = New;
        Link = &New->ai_next;
    }

    freeaddrinfo((PADDRINFOA)Plain);
    if (Error)
    {
        FreeAddrInfoExW(*Result);
        *Result = NULL;
    }
    return Error;
}

static
VOID
LookupRelease(
    _In_ PLOOKUP Lookup)
{
    if (InterlockedDecrement(&Lookup->References))
        return;

    if (Lookup->Timer)
        CloseHandle(Lookup->Timer);
    if (Lookup->Name)
        HeapFree(WsSockHeap, 0, Lookup->Name);
    if (Lookup->Service)
        HeapFree(WsSockHeap, 0, Lookup->Service);
    HeapFree(WsSockHeap, 0, Lookup);
}

/* Whoever comes first (the answer, the time limit, the caller who gave up)
 * takes the lookup off the list and is the only one to tell the end */
static
BOOL
LookupClaim(
    _In_ PLOOKUP Lookup)
{
    BOOL First;

    RtlAcquireSRWLockExclusive(&LookupLock);
    First = Lookup->Listed;
    if (First)
    {
        RemoveEntryList(&Lookup->Entry);
        Lookup->Listed = FALSE;
    }
    RtlReleaseSRWLockExclusive(&LookupLock);
    return First;
}

/* After the caller heard of the end, its OVERLAPPED may be gone */
static
VOID
LookupTell(
    _In_ PLOOKUP Lookup,
    _In_ INT Error,
    _In_opt_ PADDRINFOEXW Result)
{
    LPOVERLAPPED Overlapped = Lookup->Overlapped;
    HANDLE Event = Overlapped->hEvent;

    *Lookup->Result = Result;
    Overlapped->InternalHigh = 0;
    InterlockedExchangePointer((PVOID*)&Overlapped->Internal, (PVOID)(ULONG_PTR)Error);

    if (Lookup->Routine)
        Lookup->Routine(Error, 0, Overlapped);
    else if (Event)
        SetEvent(Event);
}

static
DWORD
WINAPI
LookupThread(
    _In_ PVOID Parameter)
{
    PLOOKUP Lookup = Parameter;
    PADDRINFOEXW Result;
    INT Error;

    Error = LookupNow(Lookup->Name, Lookup->Service, Lookup->HaveHints ? &Lookup->Hints : NULL, &Result);
    if (LookupClaim(Lookup))
        LookupTell(Lookup, Error, Result);
    else
        FreeAddrInfoExW(Result);

    if (Lookup->Timer)
        SetEvent(Lookup->Timer);
    LookupRelease(Lookup);
    return 0;
}

static
DWORD
WINAPI
LookupLimitThread(
    _In_ PVOID Parameter)
{
    PLOOKUP Lookup = Parameter;

    if (WaitForSingleObject(Lookup->Timer, Lookup->Limit) == WAIT_TIMEOUT && LookupClaim(Lookup))
        LookupTell(Lookup, WSAETIMEDOUT, NULL);
    LookupRelease(Lookup);
    return 0;
}

static
PWSTR
LookupCopy(
    _In_ PCWSTR Text)
{
    SIZE_T Size = (wcslen(Text) + 1) * sizeof(WCHAR);
    PWSTR Copy = HeapAlloc(WsSockHeap, 0, Size);

    if (Copy)
        RtlCopyMemory(Copy, Text, Size);
    return Copy;
}

INT
WSAAPI
GetAddrInfoExW(
    _In_opt_ PCWSTR pName,
    _In_opt_ PCWSTR pServiceName,
    _In_ DWORD dwNameSpace,
    _In_opt_ LPGUID lpNspId,
    _In_opt_ const ADDRINFOEXW *hints,
    _Outptr_ PADDRINFOEXW *ppResult,
    _In_opt_ struct timeval *timeout,
    _In_opt_ LPOVERLAPPED lpOverlapped,
    _In_opt_ LPLOOKUPSERVICE_COMPLETION_ROUTINE lpCompletionRoutine,
    _Out_opt_ LPHANDLE lpHandle)
{
    ADDRINFOW Hints;
    PLOOKUP Lookup;
    HANDLE Thread;
    INT Error;

    UNREFERENCED_PARAMETER(lpNspId);

    if (lpHandle)
        *lpHandle = NULL;
    if (!ppResult || (!pName && !pServiceName))
        Error = !ppResult ? WSAEINVAL : WSAHOST_NOT_FOUND;
    else if (dwNameSpace != NS_ALL && dwNameSpace != NS_DNS)
        Error = WSASERVICE_NOT_FOUND;
    else if (!lpOverlapped && (lpCompletionRoutine || lpHandle))
        Error = WSAEINVAL;
    else
        Error = NO_ERROR;
    if (Error)
    {
        SetLastError(Error);
        return Error;
    }

    *ppResult = NULL;
    if (hints)
    {
        RtlZeroMemory(&Hints, sizeof(Hints));
        Hints.ai_flags = hints->ai_flags;
        Hints.ai_family = hints->ai_family;
        Hints.ai_socktype = hints->ai_socktype;
        Hints.ai_protocol = hints->ai_protocol;
    }

    if (!lpOverlapped)
    {
        Error = LookupNow(pName, pServiceName, hints ? &Hints : NULL, ppResult);
        SetLastError(Error);
        return Error;
    }

    Lookup = HeapAlloc(WsSockHeap, HEAP_ZERO_MEMORY, sizeof(*Lookup));
    if (!Lookup)
        goto NoMemory;
    Lookup->References = 1;
    Lookup->Overlapped = lpOverlapped;
    Lookup->Routine = lpCompletionRoutine;
    Lookup->Result = ppResult;
    if (hints)
    {
        Lookup->Hints = Hints;
        Lookup->HaveHints = TRUE;
    }
    if (pName && !(Lookup->Name = LookupCopy(pName)))
        goto NoMemory;
    if (pServiceName && !(Lookup->Service = LookupCopy(pServiceName)))
        goto NoMemory;
    if (timeout)
    {
        Lookup->Limit = timeout->tv_sec * 1000 + timeout->tv_usec / 1000;
        Lookup->Timer = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (!Lookup->Timer)
            goto NoMemory;
    }

    lpOverlapped->Internal = WSAEINPROGRESS;
    RtlAcquireSRWLockExclusive(&LookupLock);
    InsertTailList(&Lookups, &Lookup->Entry);
    Lookup->Listed = TRUE;
    RtlReleaseSRWLockExclusive(&LookupLock);

    /* The end may come before this function returns, so the handle goes first */
    if (lpHandle)
        *lpHandle = Lookup;

    /* Without its thread the limit just isn't kept */
    if (Lookup->Timer)
    {
        InterlockedIncrement(&Lookup->References);
        Thread = CreateThread(NULL, 0, LookupLimitThread, Lookup, 0, NULL);
        if (Thread)
            CloseHandle(Thread);
        else
            LookupRelease(Lookup);
    }

    Thread = CreateThread(NULL, 0, LookupThread, Lookup, 0, NULL);
    if (Thread)
    {
        CloseHandle(Thread);
        SetLastError(WSA_IO_PENDING);
        return WSA_IO_PENDING;
    }

    if (Lookup->Timer)
        SetEvent(Lookup->Timer);
    if (lpHandle)
        *lpHandle = NULL;
    if (!LookupClaim(Lookup))
    {
        /* The limit ran out already and the caller knows */
        LookupRelease(Lookup);
        SetLastError(WSA_IO_PENDING);
        return WSA_IO_PENDING;
    }

NoMemory:
    if (Lookup)
        LookupRelease(Lookup);
    SetLastError(WSA_NOT_ENOUGH_MEMORY);
    return WSA_NOT_ENOUGH_MEMORY;
}

INT
WSAAPI
GetAddrInfoExOverlappedResult(
    _In_ LPOVERLAPPED lpOverlapped)
{
    return lpOverlapped ? (INT)lpOverlapped->Internal : WSAEINVAL;
}

INT
WSAAPI
GetAddrInfoExCancel(
    _In_ LPHANDLE lpHandle)
{
    PLIST_ENTRY Entry;
    PLOOKUP Lookup = NULL;

    if (!lpHandle || !*lpHandle)
        return WSA_INVALID_HANDLE;

    /* The handle may be long over, so it's only compared */
    RtlAcquireSRWLockExclusive(&LookupLock);
    for (Entry = Lookups.Flink; Entry != &Lookups; Entry = Entry->Flink)
    {
        if (CONTAINING_RECORD(Entry, LOOKUP, Entry) == *lpHandle)
        {
            Lookup = *lpHandle;
            RemoveEntryList(&Lookup->Entry);
            Lookup->Listed = FALSE;
            InterlockedIncrement(&Lookup->References);
            break;
        }
    }
    RtlReleaseSRWLockExclusive(&LookupLock);

    if (!Lookup)
        return WSA_INVALID_HANDLE;

    LookupTell(Lookup, WSA_E_CANCELLED, NULL);
    LookupRelease(Lookup);
    return NO_ERROR;
}
