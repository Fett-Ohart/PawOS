/*
 * PROJECT:     PawOS DirectX Graphics Kernel, tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What a program sees of cards with their own page tables (WDDM 2)
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * Runs on every pretend card (mmucard.sys) in the PC, one after the other.
 *
 *   mmutest           everything below, then "together" and "die" as extra programs
 *   mmutest N [what]  only the N-th card; what: base, faults, update, full, hang,
 *                     garbage, or (for the extra programs) together, die
 */

#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#ifndef NT_SUCCESS
#define NT_SUCCESS(s) ((LONG)(s) >= 0)
#endif
#include <d3dkmthk.h>
#include "mmucard.h"

#define MB          0x100000u
#define STAGE       MB                      /* size of what the CPU looks into */
#define CMD_BYTES   0x10000u

static HMODULE Gdi;
#define CALL(n)     ((NTSTATUS (APIENTRY *)(void *))GetProcAddress(Gdi, "D3DKMT" #n))

static D3DKMT_HANDLE Adapter;
static LUID AdapterLuid;
static int Good, Bad, Number;

typedef UINT64 VA;

typedef struct
{
    D3DKMT_HANDLE Device, Context, Queue;
    D3DKMT_HANDLE Cmd, In, Out;             /* system memory */
    VA CmdVa, InVa, OutVa;
    CARD_COMMAND List[256];
    UINT Count;
} ENGINE;

static void Say(const char *Format, ...)
{
    char Text[512];
    va_list Args;
    int n = sprintf(Text, "MMUTEST %d: ", Number);

    va_start(Args, Format);
    vsprintf(Text + n, Format, Args);
    va_end(Args);
    OutputDebugStringA(Text);
    printf("%s", Text);
    fflush(stdout);
}

static int Ok(int Right, const char *What, NTSTATUS Status)
{
    if (Right)
        Good++;
    else
        Bad++;
    Say("%s %s (%08lx)\n", Right ? "PASS" : "FAIL", What, Status);
    return Right;
}

static NTSTATUS Diary(CARD_DIARY *D)
{
    D3DKMT_ESCAPE Escape = {0};

    memset(D, 0, sizeof(*D));
    D->Magic = ESCAPE_MAGIC;
    Escape.hAdapter = Adapter;
    Escape.pPrivateDriverData = D;
    Escape.PrivateDriverDataSize = sizeof(*D);
    return CALL(Escape)(&Escape);
}

/* ONE CALL EACH **************************************************************/

static NTSTATUS Make(ENGINE *E, UINT64 Size, UINT Flags, D3DKMT_HANDLE *Handle)
{
    D3DKMT_CREATEALLOCATION Create = {0};
    D3DDDI_ALLOCATIONINFO Info = {0};
    CARD_ALLOC_DATA Data = {0};
    NTSTATUS Status;

    Data.Size = Size;
    Data.Flags = Flags;
    Info.pPrivateDriverData = &Data;
    Info.PrivateDriverDataSize = sizeof(Data);
    Create.hDevice = E->Device;
    Create.NumAllocations = 1;
    Create.pAllocationInfo = &Info;
    Status = CALL(CreateAllocation)(&Create);
    *Handle = NT_SUCCESS(Status) ? Info.hAllocation : 0;
    return Status;
}

static NTSTATUS Drop(ENGINE *E, D3DKMT_HANDLE Handle)
{
    D3DKMT_DESTROYALLOCATION Destroy = {0};

    Destroy.hDevice = E->Device;
    Destroy.phAllocationList = &Handle;
    Destroy.AllocationCount = 1;
    return CALL(DestroyAllocation)(&Destroy);
}

static NTSTATUS Resident(ENGINE *E, D3DKMT_HANDLE Handle)
{
    D3DDDI_MAKERESIDENT Args = {0};

    Args.hPagingQueue = E->Queue;
    Args.NumAllocations = 1;
    Args.AllocationList = &Handle;
    return CALL(MakeResident)(&Args);
}

static NTSTATUS Evict(ENGINE *E, D3DKMT_HANDLE Handle)
{
    D3DKMT_EVICT Args = {0};

    Args.hDevice = E->Device;
    Args.NumAllocations = 1;
    Args.AllocationList = &Handle;
    return CALL(Evict)(&Args);
}

#define PROT_READ   0
#define PROT_WRITE  1
#define PROT_ZERO   4
#define PROT_NONE   8

/* *Va 0: anywhere. */
static NTSTATUS Map(ENGINE *E, D3DKMT_HANDLE Handle, UINT64 Offset, UINT64 Size, UINT64 Protection, VA *Va)
{
    D3DDDI_MAPGPUVIRTUALADDRESS Args;
    NTSTATUS Status;

    memset(&Args, 0, sizeof(Args));
    Args.hPagingQueue = E->Queue;
    Args.BaseAddress = *Va;
    Args.hAllocation = Handle;
    Args.OffsetInPages = Offset >> 12;
    Args.SizeInPages = Size >> 12;
    *(UINT64 *)&Args.Protection = Protection;
    Status = CALL(MapGpuVirtualAddress)(&Args);
    if (NT_SUCCESS(Status))
        *Va = Args.VirtualAddress;
    return Status;
}

static NTSTATUS Reserve(ENGINE *E, UINT64 Size, UINT Type, VA *Va)
{
    D3DDDI_RESERVEGPUVIRTUALADDRESS Args;
    NTSTATUS Status;

    memset(&Args, 0, sizeof(Args));
    Args.hPagingQueue = E->Queue;
    Args.BaseAddress = *Va;
    Args.Size = Size;
    Args.ReservationType = Type;
    Status = CALL(ReserveGpuVirtualAddress)(&Args);
    if (NT_SUCCESS(Status))
        *Va = Args.VirtualAddress;
    return Status;
}

static NTSTATUS Free(VA Va, UINT64 Size)
{
    D3DKMT_FREEGPUVIRTUALADDRESS Args = {0};

    Args.hAdapter = Adapter;
    Args.BaseAddress = Va;
    Args.Size = Size;
    return CALL(FreeGpuVirtualAddress)(&Args);
}

static UINT64 *Lock(ENGINE *E, D3DKMT_HANDLE Handle, NTSTATUS *Status)
{
    D3DKMT_LOCK Args = {0};

    Args.hDevice = E->Device;
    Args.hAllocation = Handle;
    *Status = CALL(Lock)(&Args);
    return NT_SUCCESS(*Status) ? Args.pData : NULL;
}

static void Unlock(ENGINE *E, D3DKMT_HANDLE Handle)
{
    D3DKMT_UNLOCK Args = {0};

    Args.hDevice = E->Device;
    Args.NumAllocations = 1;
    Args.phAllocations = &Handle;
    CALL(Unlock)(&Args);
}

/* FALSE: the device is lost. */
static BOOL Wait(ENGINE *E)
{
    D3DKMT_WAITFORIDLE Idle = {0};

    Idle.hDevice = E->Device;
    return NT_SUCCESS(CALL(WaitForIdle)(&Idle));
}

/* JOBS ***********************************************************************/

static void Put(ENGINE *E, UINT Op, UINT64 A, UINT64 B, UINT64 C)
{
    CARD_COMMAND *Command = &E->List[E->Count++];

    memset(Command, 0, sizeof(*Command));
    Command->Op = Op;
    Command->Size = sizeof(*Command);
    Command->A = A;
    Command->B = B;
    Command->C = C;
}

static NTSTATUS Submit(ENGINE *E, VA Va, UINT Size, UINT Magic)
{
    D3DKMT_SUBMITCOMMAND Args;
    CARD_JOB_DATA Data = {0};

    memset(&Args, 0, sizeof(Args));
    Data.Magic = Magic;
    Args.Commands = Va;
    Args.CommandLength = Size;
    Args.BroadcastContextCount = 1;
    Args.BroadcastContext[0] = E->Context;
    Args.pPrivateDriverData = &Data;
    Args.PrivateDriverDataSize = sizeof(Data);
    return CALL(SubmitCommand)(&Args);
}

/* Hands over what was Put. */
static NTSTATUS Go(ENGINE *E)
{
    UINT Size = E->Count * sizeof(CARD_COMMAND);
    NTSTATUS Status;
    void *Memory = Lock(E, E->Cmd, &Status);

    E->Count = 0;
    if (Memory == NULL)
        return Status;
    memcpy(Memory, E->List, Size);
    Unlock(E, E->Cmd);
    return Submit(E, E->CmdVa, Size, JOB_MAGIC);
}

/* Is the context still good? A job that touches nothing tells. */
static BOOL Alive(ENGINE *E)
{
    NTSTATUS Status;

    Wait(E);
    E->Count = 0;
    Put(E, CMD_NOP, 0, 0, 0);
    Status = Go(E);
    return NT_SUCCESS(Status) && Wait(E);
}

static NTSTATUS OpenMemory(ENGINE *E, D3DKMT_HANDLE *Handle, VA *Va, UINT Size, UINT64 Protection)
{
    NTSTATUS Status = Make(E, Size, ALLOC_SYSTEM | ALLOC_VISIBLE, Handle);

    *Va = 0;
    if (NT_SUCCESS(Status))
        Status = Resident(E, *Handle);
    if (NT_SUCCESS(Status))
        Status = Map(E, *Handle, 0, Size, Protection, Va);
    return Status;
}

static NTSTATUS Open(ENGINE *E)
{
    D3DKMT_CREATEDEVICE Device = {0};
    D3DKMT_CREATEPAGINGQUEUE Queue;
    D3DKMT_CREATECONTEXTVIRTUAL Context;
    NTSTATUS Status;

    memset(E, 0, sizeof(*E));
    Device.hAdapter = Adapter;
    Status = CALL(CreateDevice)(&Device);
    if (!NT_SUCCESS(Status))
        return Status;
    E->Device = Device.hDevice;
    memset(&Queue, 0, sizeof(Queue));
    Queue.hDevice = E->Device;
    Status = CALL(CreatePagingQueue)(&Queue);
    if (!NT_SUCCESS(Status))
        return Status;
    E->Queue = Queue.hPagingQueue;
    memset(&Context, 0, sizeof(Context));
    Context.hDevice = E->Device;
    Status = CALL(CreateContextVirtual)(&Context);
    if (!NT_SUCCESS(Status))
        return Status;
    E->Context = Context.hContext;

    Status = OpenMemory(E, &E->Cmd, &E->CmdVa, CMD_BYTES, PROT_READ);
    if (NT_SUCCESS(Status))
        Status = OpenMemory(E, &E->In, &E->InVa, STAGE, PROT_WRITE);
    if (NT_SUCCESS(Status))
        Status = OpenMemory(E, &E->Out, &E->OutVa, STAGE, PROT_WRITE);
    return Status;
}

static void Close(ENGINE *E)
{
    D3DKMT_DESTROYCONTEXT Context = {0};
    D3DKMT_DESTROYDEVICE Device = {0};

    Context.hContext = E->Context;
    if (E->Context != 0)
        CALL(DestroyContext)(&Context);
    Device.hDevice = E->Device;
    if (E->Device != 0)
        CALL(DestroyDevice)(&Device);
    memset(E, 0, sizeof(*E));
}

/* PICTURES *******************************************************************/

static UINT64 Pattern(UINT64 Seed, UINT i)
{
    return (Seed * 0x9E3779B97F4A7C15ull) ^ (i * 0xD6E8FEB86659FD93ull);
}

static BOOL FillIn(ENGINE *E, UINT64 Seed, NTSTATUS *Status)
{
    UINT64 *p = Lock(E, E->In, Status);
    UINT i;

    if (p == NULL)
        return FALSE;
    for (i = 0; i < STAGE / 8; ++i)
        p[i] = Pattern(Seed, i);
    Unlock(E, E->In);
    return TRUE;
}

/* How many of Out's words from Word on aren't the pattern's from First on; Seed 0: aren't Value. */
static int Wrong(ENGINE *E, UINT Word, UINT First, UINT Count, UINT64 Seed, UINT64 Value)
{
    NTSTATUS Status;
    UINT64 *p = Lock(E, E->Out, &Status);
    UINT i, Last = 0;
    int Wrong = 0;

    if (p == NULL)
        return -1;
    for (i = 0; i < Count; ++i)
    {
        UINT64 Right = Seed != 0 ? Pattern(Seed, First + i) : Value;

        if (p[Word + i] == Right)
            continue;
        if (Wrong++ == 0)
            Say("word %X is %I64x instead of %I64x\n", Word + i, p[Word + i], Right);
        Last = i;
    }
    if (Wrong != 0)
        Say("%d wrong, the last one is %X\n", Wrong, Word + Last);
    Unlock(E, E->Out);
    return Wrong;
}

/* In to there, there to Out. 0: all right. */
static int RoundTrip(ENGINE *E, VA Va, UINT Size, UINT64 Seed, NTSTATUS *Status)
{
    if (!FillIn(E, Seed, Status))
        return -1;
    Put(E, CMD_FILL, E->OutVa, Size, 0xEEEEEEEEEEEEEEEEull);
    Put(E, CMD_COPY, Va, E->InVa, Size);
    Put(E, CMD_COPY, E->OutVa, Va, Size);
    *Status = Go(E);
    if (!NT_SUCCESS(*Status))
        return -2;
    if (!Wait(E))
        return -3;
    return Wrong(E, 0, 0, Size / 8, Seed, 0);
}

/* A fresh start: after something that costs the context. */
static BOOL Reopen(ENGINE *E)
{
    NTSTATUS Status;

    Close(E);
    Status = Open(E);
    if (!NT_SUCCESS(Status))
        Ok(0, "a new device and context", Status);
    return NT_SUCCESS(Status);
}

/* THE TESTS ******************************************************************/

static void TestBase(void)
{
    D3DKMT_HANDLE V = 0, W = 0;
    VA Va = 0, Wa = 0, Half = 0, Chosen;
    ENGINE E;
    NTSTATUS Status;
    DWORD Time;
    int i, r;

    Status = Open(&E);
    if (!Ok(NT_SUCCESS(Status), "device, paging queue, context, memory", Status))
        return;
    Say("addresses: commands %I64x, in %I64x, out %I64x\n", E.CmdVa, E.InVa, E.OutVa);

    Ok(Alive(&E), "a job that does nothing", 0);
    Status = Make(&E, MB, 0, &V);
    Ok(NT_SUCCESS(Status), "card memory", Status);
    Status = Resident(&E, V);
    Ok(NT_SUCCESS(Status), "make it resident", Status);
    Status = Map(&E, V, 0, MB, PROT_WRITE, &Va);
    Ok(NT_SUCCESS(Status) && Va != 0, "map it", Status);
    r = RoundTrip(&E, Va, MB, 1, &Status);
    if (!Ok(r == 0, "1 MB into the card and back", Status))
        Say("result %d\n", r);

    /* The same memory twice, the second time from the middle. */
    Status = Map(&E, V, MB / 2, MB / 4, PROT_READ, &Half);
    Ok(NT_SUCCESS(Status), "map a piece of it again", Status);
    Put(&E, CMD_COPY, E.OutVa, Half, MB / 4);
    Status = Go(&E);
    Wait(&E);
    r = Wrong(&E, 0, MB / 2 / 8, MB / 4 / 8, 1, 0);
    Ok(r == 0, "the piece shows the middle", Status);

    Put(&E, CMD_FILL, Va, MB, 0x1122334455667788ull);
    Put(&E, CMD_COPY, E.OutVa, Va, MB);
    Status = Go(&E);
    Wait(&E);
    Ok(Wrong(&E, 0, 0, MB / 8, 0, 0x1122334455667788ull) == 0, "the card fills", Status);

    /* An address of our own choice, across the border of a leaf table. */
    Status = Make(&E, MB, 0, &W);
    if (NT_SUCCESS(Status))
        Status = Resident(&E, W);
    Chosen = Wa = (3ull << 30) - MB / 2;
    if (NT_SUCCESS(Status))
        Status = Map(&E, W, 0, MB, PROT_WRITE, &Wa);
    Ok(NT_SUCCESS(Status) && Wa == Chosen, "an address of our choice", Status);
    r = RoundTrip(&E, Wa, MB, 2, &Status);
    Ok(r == 0, "and back from there", Status);
    Wa += MB;
    Status = Map(&E, W, 0, MB + 4096, PROT_WRITE, &Wa);
    Ok(!NT_SUCCESS(Status), "more than there is: refused", Status);

    /* Another one at the same place: the card may not remember the old one. */
    Status = Map(&E, V, 0, MB, PROT_WRITE, &Chosen);
    Ok(NT_SUCCESS(Status), "another picture at the same address", Status);
    Put(&E, CMD_COPY, E.OutVa, Chosen, MB);
    Status = Go(&E);
    Wait(&E);
    Ok(Wrong(&E, 0, 0, MB / 8, 0, 0x1122334455667788ull) == 0, "the new one is seen", Status);

    Status = Submit(&E, E.CmdVa, sizeof(CARD_COMMAND), 0x666);
    Wait(&E);
    Say("a job the driver refuses: %08lx\n", Status);
    if (!Alive(&E))
    {
        Say("it cost the context\n");
        if (!Reopen(&E))
            return;
    }
    Ok(Alive(&E), "fine after a job the driver refuses", 0);

    Time = GetTickCount();
    for (i = 0; i < 300; ++i)
    {
        Put(&E, CMD_NOP, 0, 0, 0);
        Status = Go(&E);
        if (!NT_SUCCESS(Status))
            break;
    }
    Ok(i == 300 && Wait(&E), "300 little jobs", Status);
    Say("%lu ms\n", GetTickCount() - Time);

    Time = GetTickCount();
    for (i = 0; i < 100; ++i)
    {
        VA Here = 0;
        D3DKMT_HANDLE H;

        Status = Make(&E, 0x30000, 0, &H);
        if (!NT_SUCCESS(Status))
            break;
        Status = Resident(&E, H);
        if (NT_SUCCESS(Status))
            Status = Map(&E, H, 0, 0x30000, PROT_WRITE, &Here);
        if (!NT_SUCCESS(Status) || (r = RoundTrip(&E, Here, 0x30000, 100 + i, &Status)) != 0)
            break;
        /* Every second one goes while it is still mapped. */
        if (i & 1)
            Free(Here, 0x30000);
        Status = Drop(&E, H);
        if (!NT_SUCCESS(Status))
            break;
    }
    Ok(i == 100, "100 come and go", Status);
    Say("%lu ms\n", GetTickCount() - Time);
    Close(&E);
}

/* A job that must cost the context, then a new one. */
static void MustFault(ENGINE *E, const char *What, UINT Op, VA A, UINT64 B, UINT64 C)
{
    CARD_DIARY Before, After;
    NTSTATUS Status;

    Diary(&Before);
    Put(E, Op, A, B, C);
    Status = Go(E);
    Wait(E);
    Diary(&After);
    Ok(After.Faults == Before.Faults + 1 && !Alive(E), What, Status);
}

static void TestFaults(void)
{
    D3DKMT_HANDLE V = 0;
    VA Va, Ro, Zero, None, After;
    ENGINE E, Other;
    CARD_DIARY D;
    NTSTATUS Status;
    int r;

    Diary(&D);
    Status = Open(&E);
    if (!Ok(NT_SUCCESS(Status), "device for the faults", Status))
        return;

    Zero = 0;
    Status = Reserve(&E, 0x40000, D3DDDIGPUVIRTUALADDRESS_RESERVE_ZERO, &Zero);
    Ok(NT_SUCCESS(Status), "addresses that read as zero", Status);
    Put(&E, CMD_FILL, E.OutVa, 0x40000, ~0ull);
    Put(&E, CMD_COPY, E.OutVa, Zero, 0x40000);
    Status = Go(&E);
    Wait(&E);
    Ok(Wrong(&E, 0, 0, 0x40000 / 8, 0, 0) == 0, "and they do", Status);

    Ro = 0;
    Status = Make(&E, 0x40000, 0, &V);
    if (NT_SUCCESS(Status))
        Status = Resident(&E, V);
    if (NT_SUCCESS(Status))
        Status = Map(&E, V, 0, 0x40000, PROT_READ, &Ro);
    Ok(NT_SUCCESS(Status), "a read-only map", Status);
    MustFault(&E, "writing there is a fault", CMD_FILL, Ro, 8, 1);
    if (!Reopen(&E))
        return;

    None = 0;
    Status = Reserve(&E, 0x40000, D3DDDIGPUVIRTUALADDRESS_RESERVE_NO_ACCESS, &None);
    Ok(NT_SUCCESS(Status), "reserve without access", Status);
    MustFault(&E, "reading there is a fault", CMD_COPY, E.OutVa, None, 8);
    if (!Reopen(&E))
        return;

    /* The entry the card just saw as invalid becomes valid. */
    Status = Make(&E, 0x40000, 0, &V);
    if (NT_SUCCESS(Status))
        Status = Resident(&E, V);
    After = None;
    if (NT_SUCCESS(Status))
        Status = Map(&E, V, 0, 0x40000, PROT_WRITE, &After);
    Ok(NT_SUCCESS(Status) && After == None, "map where the fault was", Status);
    r = RoundTrip(&E, After, 0x40000, 5, &Status);
    Ok(r == 0, "and it works", Status);

    Status = Free(After, 0x40000);
    Ok(NT_SUCCESS(Status), "free it", Status);
    MustFault(&E, "freed addresses are a fault", CMD_COPY, E.OutVa, After, 8);
    if (!Reopen(&E))
        return;

    /* Out of place, then back. */
    Status = Make(&E, 0x40000, 0, &V);
    Va = 0;
    if (NT_SUCCESS(Status))
        Status = Map(&E, V, 0, 0x40000, PROT_WRITE, &Va);
    Ok(NT_SUCCESS(Status), "map before it is resident", Status);
    Status = Resident(&E, V);
    Ok(NT_SUCCESS(Status), "then make it resident", Status);
    r = RoundTrip(&E, Va, 0x40000, 6, &Status);
    Ok(r == 0, "and use it", Status);

    MustFault(&E, "nonsense for commands is a fault", 99, 0, 0, 0);
    if (!Reopen(&E))
        return;
    MustFault(&E, "a page table command from a program is a fault", CMD_SETPTE, 0, 0, 0);
    if (!Reopen(&E))
        return;
    Status = Submit(&E, 0x7777000, 64, JOB_MAGIC);
    Wait(&E);
    Ok(!Alive(&E), "commands at no address are a fault", Status);

    /* Does a fault cost the neighbour? Not on a card with an engine reset. */
    if (!Reopen(&E))
        return;
    Status = Open(&Other);
    if (Ok(NT_SUCCESS(Status), "a neighbour", Status))
    {
        UINT Resets = D.CardResets;
        BOOL Lives;

        Diary(&D);
        Resets = D.CardResets;
        Submit(&E, 0x7777000, 64, JOB_MAGIC);
        Wait(&E);
        Lives = Alive(&Other);
        Diary(&D);
        Ok(Lives == (D.CardResets == Resets), "the neighbour hears of it only if the whole card was reset", 0);
        Close(&Other);
    }
    Close(&E);
}

static NTSTATUS Update(ENGINE *E, D3DDDI_UPDATEGPUVIRTUALADDRESS_OPERATION *Operations, UINT Count,
                       D3DKMT_HANDLE Fence, UINT64 Value)
{
    D3DKMT_UPDATEGPUVIRTUALADDRESS Args;

    memset(&Args, 0, sizeof(Args));
    Args.hDevice = E->Device;
    Args.hContext = E->Context;
    Args.hFenceObject = Fence;
    Args.FenceValue = Value;
    Args.NumOperations = Count;
    Args.Operations = Operations;
    return CALL(UpdateGpuVirtualAddress)(&Args);
}

static void TestUpdate(void)
{
    D3DDDI_UPDATEGPUVIRTUALADDRESS_OPERATION Op[4];
    D3DKMT_CREATESYNCHRONIZATIONOBJECT2 Sync;
    D3DKMT_HANDLE V = 0;
    volatile UINT64 *Seen;
    VA Tiles = 0, Copy = 0;
    ENGINE E;
    NTSTATUS Status;
    CARD_DIARY D;
    int r, i;

    Status = Open(&E);
    if (!Ok(NT_SUCCESS(Status), "device for the updates", Status))
        return;
    memset(&Sync, 0, sizeof(Sync));
    Sync.hDevice = E.Device;
    Sync.Info.Type = D3DDDI_MONITORED_FENCE;
    Status = CALL(CreateSynchronizationObject2)(&Sync);
    Seen = Sync.Info.MonitoredFence.FenceValueCPUVirtualAddress;
    Ok(NT_SUCCESS(Status) && Seen != NULL, "a fence", Status);

    Status = Make(&E, 0x40000, 0, &V);
    if (NT_SUCCESS(Status))
        Status = Resident(&E, V);
    if (NT_SUCCESS(Status))
        Status = Reserve(&E, 0x80000, D3DDDIGPUVIRTUALADDRESS_RESERVE_ZERO, &Tiles);
    if (NT_SUCCESS(Status))
        Status = Reserve(&E, 0x80000, D3DDDIGPUVIRTUALADDRESS_RESERVE_NO_ACCESS, &Copy);
    Ok(NT_SUCCESS(Status), "two places for tiles", Status);

    memset(Op, 0, sizeof(Op));
    Op[0].OperationType = D3DDDI_UPDATEGPUVIRTUALADDRESS_MAP;
    Op[0].Map.BaseAddress = Tiles + 0x10000;
    Op[0].Map.SizeInBytes = 0x40000;
    Op[0].Map.hAllocation = V;
    Op[0].Map.AllocationSizeInBytes = 0x40000;
    Status = Update(&E, Op, 1, Sync.hSyncObject, 0);
    Ok(NT_SUCCESS(Status), "map by update", Status);
    Ok(Seen != NULL && *Seen == 1, "its fence moved on", 0);
    r = RoundTrip(&E, Tiles + 0x10000, 0x40000, 7, &Status);
    Ok(r == 0, "the tiles work", Status);

    /* One after the other: copy the map, then take a piece of the first away. */
    Op[0].OperationType = D3DDDI_UPDATEGPUVIRTUALADDRESS_COPY;
    memset(&Op[0].Map, 0, sizeof(Op[0].Map));
    Op[0].Copy.SourceAddress = Tiles + 0x10000;
    Op[0].Copy.DestAddress = Copy;
    Op[0].Copy.SizeInBytes = 0x40000;
    Op[1].OperationType = D3DDDI_UPDATEGPUVIRTUALADDRESS_UNMAP;
    Op[1].Unmap.BaseAddress = Tiles + 0x20000;
    Op[1].Unmap.SizeInBytes = 0x10000;
    Op[1].Unmap.Protection.Zero = 1;
    Status = Update(&E, Op, 2, Sync.hSyncObject, 1);
    Ok(NT_SUCCESS(Status) && Seen != NULL && *Seen == 2, "copy a map and take a tile away", Status);
    Put(&E, CMD_COPY, E.OutVa, Copy, 0x40000);
    Put(&E, CMD_COPY, E.OutVa + 0x40000, Tiles + 0x10000, 0x40000);
    Status = Go(&E);
    Wait(&E);
    Ok(Wrong(&E, 0, 0, 0x8000, 7, 0) == 0, "the copy shows all of it", Status);
    Ok(Wrong(&E, 0x8000, 0, 0x2000, 7, 0) == 0 && Wrong(&E, 0xA000, 0, 0x2000, 0, 0) == 0 &&
       Wrong(&E, 0xC000, 0x4000, 0x4000, 7, 0) == 0, "the first one has a hole of zeros", 0);

    /* 64 KB of it laid out four times, read-only. */
    memset(Op, 0, sizeof(Op));
    Op[0].OperationType = D3DDDI_UPDATEGPUVIRTUALADDRESS_MAP_PROTECT;
    Op[0].MapProtect.BaseAddress = Copy + 0x40000;
    Op[0].MapProtect.SizeInBytes = 0x40000;
    Op[0].MapProtect.hAllocation = V;
    Op[0].MapProtect.AllocationOffsetInBytes = 0x10000;
    Op[0].MapProtect.AllocationSizeInBytes = 0x10000;
    Status = Update(&E, Op, 1, 0, 0);
    Ok(NT_SUCCESS(Status), "one tile four times", Status);
    Put(&E, CMD_COPY, E.OutVa, Copy + 0x40000, 0x40000);
    Status = Go(&E);
    Wait(&E);
    for (i = r = 0; i < 4; ++i)
        r |= Wrong(&E, i * 0x2000, 0x2000, 0x2000, 7, 0);
    Ok(r == 0, "and it shows four times", Status);

    Op[0].OperationType = 77;
    Status = Update(&E, Op, 1, 0, 0);
    Ok(!NT_SUCCESS(Status), "an unknown update is refused", Status);

    /* What isn't ours. */
    Diary(&D);
    if (D.DriverRange != 0)
    {
        VA Theirs = D.DriverRange;

        Status = Map(&E, V, 0, 0x10000, PROT_WRITE, &Theirs);
        Ok(!NT_SUCCESS(Status), "the driver's own addresses are refused", Status);
        Status = Free(D.DriverRange, D.DriverRangeSize);
        Ok(!NT_SUCCESS(Status), "and can't be freed", Status);
    }
    Close(&E);
}

/* More than fits. */
static void TestFull(void)
{
    enum { MANY = 60 };
    D3DKMT_HANDLE H[MANY];
    VA Va[MANY];
    CARD_DIARY D;
    ENGINE E;
    NTSTATUS Status;
    int i, r, n, wrong = 0;
    DWORD Time = GetTickCount();

    Diary(&D);
    Status = Open(&E);
    if (!Ok(NT_SUCCESS(Status), "device for the big heap", Status))
        return;
    n = (int)min(MANY, D.VideoMemory / MB * 3 / 2);
    for (i = 0; i < n; ++i)
    {
        Va[i] = 0;
        Status = Make(&E, MB, 0, &H[i]);
        if (NT_SUCCESS(Status))
            Status = Map(&E, H[i], 0, MB, PROT_WRITE, &Va[i]);
        if (!NT_SUCCESS(Status))
            break;
    }
    Ok(i == n, "half as much again as the card has", Status);
    Say("%d MB for %I64u MB\n", n, D.VideoMemory / MB);
    n = i;
    for (i = 0; i < n; ++i)
    {
        Status = Resident(&E, H[i]);
        if (!NT_SUCCESS(Status) || (r = RoundTrip(&E, Va[i], MB, 200 + i, &Status)) != 0)
        {
            Say("%d: %08lx\n", i, Status);
            wrong++;
        }
        Evict(&E, H[i]);
    }
    Ok(wrong == 0, "each of them in turn", Status);
    for (i = 0; i < n; ++i)
    {
        Status = Resident(&E, H[i]);
        Put(&E, CMD_COPY, E.OutVa, Va[i], MB);
        if (!NT_SUCCESS(Status) || !NT_SUCCESS(Status = Go(&E)) || !Wait(&E) ||
            (r = Wrong(&E, 0, 0, MB / 8, 200 + i, 0)) != 0)
        {
            Say("%d: %08lx\n", i, Status);
            wrong++;
        }
        Evict(&E, H[i]);
    }
    Ok(wrong == 0, "nothing got lost on the way out and back", Status);
    Say("%lu ms\n", GetTickCount() - Time);

    /* All at once can't work and must say so. */
    for (i = 0; i < n; ++i)
    {
        Status = Resident(&E, H[i]);
        if (!NT_SUCCESS(Status))
            break;
    }
    Ok(i < n, "all of them at once: refused", Status);
    Say("%d were in\n", i);
    Ok(Alive(&E), "and the card goes on", 0);
    Close(&E);

    Status = Open(&E);
    Ok(NT_SUCCESS(Status) && Alive(&E), "room again after the program let go", Status);
    Close(&E);
}

static void TestHang(void)
{
    CARD_DIARY D, N;
    D3DKMT_HANDLE V = 0;
    VA Va = 0;
    ENGINE E;
    NTSTATUS Status;
    DWORD Time;
    int i, r;

    for (i = 0; i < 2; ++i)
    {
        Status = Open(&E);
        if (!Ok(NT_SUCCESS(Status), "device for the hang", Status))
            return;
        Diary(&D);
        Put(&E, CMD_HANG, 0, 0, 0);
        Status = Go(&E);
        Time = GetTickCount();
        Wait(&E);
        Time = GetTickCount() - Time;
        Diary(&N);
        Ok(!Alive(&E) && N.EngineResets + N.CardResets > D.EngineResets + D.CardResets,
           "a hung job costs its context", Status);
        Say("after %lu ms, engine resets %u, card resets %u\n", Time, N.EngineResets, N.CardResets);
        if (!Reopen(&E))
            return;
        Status = Make(&E, MB, 0, &V);
        if (NT_SUCCESS(Status))
            Status = Resident(&E, V);
        Va = 0;
        if (NT_SUCCESS(Status))
            Status = Map(&E, V, 0, MB, PROT_WRITE, &Va);
        r = NT_SUCCESS(Status) ? RoundTrip(&E, Va, MB, 300 + i, &Status) : -9;
        Ok(r == 0, "and the card works again", Status);
        Close(&E);
    }
}

/* As an extra program: the same address in each, its own picture. */
static int Together(UINT Seed)
{
    D3DKMT_HANDLE V = 0;
    VA Va = 1ull << 30;
    ENGINE E;
    NTSTATUS Status = Open(&E);
    int i, r = -1;

    if (NT_SUCCESS(Status))
        Status = Make(&E, MB, 0, &V);
    if (NT_SUCCESS(Status))
        Status = Resident(&E, V);
    if (NT_SUCCESS(Status))
        Status = Map(&E, V, 0, MB, PROT_WRITE, &Va);
    for (i = 0; i < 20 && NT_SUCCESS(Status); ++i)
        if ((r = RoundTrip(&E, Va, MB, Seed * 1000 + i, &Status)) != 0)
            break;
    if (i != 20)
        Say("together %u: round %d, %d, %08lx\n", Seed, i, r, Status);
    return i == 20 ? 0 : 1;
}

/* As an extra program: leaves everything behind, a job still running. */
static int Die(void)
{
    D3DKMT_HANDLE V = 0;
    VA Va = 0;
    ENGINE E;
    NTSTATUS Status = Open(&E);

    if (NT_SUCCESS(Status))
        Status = Make(&E, MB, 0, &V);
    if (NT_SUCCESS(Status))
        Status = Resident(&E, V);
    if (NT_SUCCESS(Status))
        Status = Map(&E, V, 0, MB, PROT_WRITE, &Va);
    Put(&E, CMD_SLEEP, 300, 0, 0);
    Put(&E, CMD_FILL, Va, MB, 9);
    if (NT_SUCCESS(Status))
        Status = Go(&E);
    Say("leaving without cleaning up (%08lx)\n", Status);
    ExitProcess(NT_SUCCESS(Status) ? 0 : 1);
}

static HANDLE Start(const char *What, UINT Seed)
{
    char Me[MAX_PATH], Line[MAX_PATH + 64];
    STARTUPINFOA Info = { sizeof(Info) };
    PROCESS_INFORMATION Process;

    GetModuleFileNameA(NULL, Me, MAX_PATH);
    sprintf(Line, "\"%s\" %d %s %u", Me, Number, What, Seed);
    if (!CreateProcessA(NULL, Line, NULL, NULL, FALSE, 0, NULL, NULL, &Info, &Process))
        return NULL;
    CloseHandle(Process.hThread);
    return Process.hProcess;
}

static void TestPrograms(void)
{
    CARD_DIARY D, N;
    HANDLE Process[3];
    DWORD Code, Sum = 0;
    ENGINE E;
    NTSTATUS Status;
    int i;

    Diary(&D);
    for (i = 0; i < 3; ++i)
        Process[i] = Start("together", i + 1);
    for (i = 0; i < 3; ++i)
    {
        Code = 99;
        WaitForSingleObject(Process[i], 120000);
        GetExitCodeProcess(Process[i], &Code);
        Sum += Code;
        CloseHandle(Process[i]);
    }
    Ok(Sum == 0, "three programs at the same address", 0);
    for (i = 0, Sum = 0; i < 3; ++i)
    {
        Process[0] = Start("die", i);
        Code = 99;
        WaitForSingleObject(Process[0], 60000);
        GetExitCodeProcess(Process[0], &Code);
        Sum += Code;
        CloseHandle(Process[0]);
    }
    Ok(Sum == 0, "three that leave in the middle of it", 0);
    Sleep(500);
    Diary(&N);
    Ok(N.Processes == D.Processes, "the driver knows they are gone", 0);
    Say("processes before %u, after %u\n", D.Processes, N.Processes);
    Status = Open(&E);
    Ok(NT_SUCCESS(Status) && Alive(&E), "fine after them", Status);
    Close(&E);
}

/* Nothing may come of these but error codes, and the card must go on. */
static void TestGarbage(void)
{
    static const char *const Names[] =
    {
        "MapGpuVirtualAddress", "ReserveGpuVirtualAddress", "FreeGpuVirtualAddress",
        "UpdateGpuVirtualAddress", "MakeResident", "Evict", "SubmitCommand", "CreateContextVirtual",
        "CreatePagingQueue", "CreateDevice", "DestroyAllocation", "Lock", "Unlock", "Escape",
        "CreateAllocation", "WaitForIdle"
    };
    UINT64 *Mine = VirtualAlloc(NULL, 0x10000, MEM_COMMIT, PAGE_READWRITE);
    UINT64 *Args = VirtualAlloc(NULL, 0x10000, MEM_COMMIT, PAGE_READWRITE);
    void *Gone = VirtualAlloc(NULL, 0x10000, MEM_RESERVE, PAGE_NOACCESS);
    UINT Seed = 4711 + Number, i, j, k, Worked = 0;
    D3DKMT_HANDLE V = 0;
    CARD_DIARY D;
    VA Va = 0;
    ENGINE E;
    NTSTATUS Status = Open(&E);

    if (NT_SUCCESS(Status))
        Status = Make(&E, 0x40000, 0, &V);
    if (NT_SUCCESS(Status))
        Status = Map(&E, V, 0, 0x40000, PROT_WRITE, &Va);
    if (!Ok(NT_SUCCESS(Status), "device for the garbage", Status))
        return;
    Diary(&D);

#define RANDOM  (Seed = Seed * 1103515245 + 12345, Seed >> 8)
    for (i = 0; i < RTL_NUMBER_OF(Names); ++i)
    {
        NTSTATUS (APIENTRY *Call)(void *);
        char Name[64];

        sprintf(Name, "D3DKMT%s", Names[i]);
        Call = (void *)GetProcAddress(Gdi, Name);
        if (Call == NULL)
        {
            Say("no %s\n", Name);
            continue;
        }
        for (j = 0; j < 250; ++j)
        {
            UINT64 Values[] =
            {
                0, 1, 2, 8, 16, 0x1000, 0x10000, 0xFFFFFFFF, ~0ull, 0xFFFFFFFFFFFFF000ull, 1ull << 47,
                Adapter, E.Device, E.Context, E.Queue, V, E.Cmd, Va, E.CmdVa, D.DriverRange,
                (UINT_PTR)Mine, (UINT_PTR)Gone, 0xFFFFF80000123000ull, (UINT_PTR)Mine + 0xFFF8
            };

            for (k = 0; k < 64; ++k)
            {
                Args[k] = Values[RANDOM % RTL_NUMBER_OF(Values)];
                Mine[k] = Values[RANDOM % RTL_NUMBER_OF(Values)];
                if (RANDOM & 1)
                    Args[k] = (UINT)Args[k] | (UINT64)(UINT)Values[RANDOM % 16] << 32;
            }
            *(UINT *)Args = (UINT)Values[11 + RANDOM % 5];
            Worked += NT_SUCCESS(Call(Args));
        }
    }
    Say("%u calls with garbage, %u of them made sense\n", i * j, Worked);
    Reopen(&E);
    Ok(Alive(&E), "fine after the garbage", 0);
    V = 0;
    Va = 0;
    Status = Make(&E, MB, 0, &V);
    if (NT_SUCCESS(Status))
        Status = Resident(&E, V);
    if (NT_SUCCESS(Status))
        Status = Map(&E, V, 0, MB, PROT_WRITE, &Va);
    Ok(NT_SUCCESS(Status) && RoundTrip(&E, Va, MB, 400, &Status) == 0, "and a picture goes through", Status);
    Close(&E);
}

/* ****************************************************************************/

static int Card(const char *What, UINT Seed)
{
    CARD_DIARY D;
    NTSTATUS Status = Diary(&D);

#define WANTED(Name)    (What == NULL || strcmp(What, Name) == 0)
    if (!NT_SUCCESS(Status))
        return 0;
    if (What != NULL && strcmp(What, "together") == 0)
        return Together(Seed);
    if (What != NULL && strcmp(What, "die") == 0)
        return Die();

    Say("card %u: %u levels, tables written %s, %I64u MB\n", D.Config, D.Levels,
        D.UpdateMode == 0 ? "by CPU" : D.UpdateMode == 1 ? "by GPU virtual" : "by GPU physical",
        D.VideoMemory / MB);
    if (WANTED("base"))
        TestBase();
    if (WANTED("faults"))
        TestFaults();
    if (WANTED("update"))
        TestUpdate();
    if (WANTED("full"))
        TestFull();
    if (WANTED("programs"))
        TestPrograms();
    if (WANTED("hang"))
        TestHang();
    if (WANTED("garbage"))
        TestGarbage();

    Diary(&D);
    Ok(D.Stale == 0, "no old address was used", D.Stale);
    Ok(D.BadEntries == 0, "every entry made sense", D.BadEntries);
    Ok(D.BadMemory == 0, "no entry led out of memory", D.BadMemory);
    Ok(D.BadCalls == 0, "the graphics core kept the rules", D.BadCalls);
    Ok(D.PagingFaults == 0, "paging never missed", D.PagingFaults);
    Say("jobs %u, paging %u, faults %u, flushes %u, entries %u, resets %u + %u\n", D.Jobs, D.PagingJobs,
        D.Faults, D.Flushes, D.EntriesWritten, D.EngineResets, D.CardResets);
    return 0;
}

int main(int argc, char **argv)
{
    D3DKMT_ADAPTERINFO Infos[16];
    D3DKMT_ENUMADAPTERS2 Enum;
    int Only = argc > 1 ? atoi(argv[1]) : -1, Code = 0;
    CARD_DIARY D;
    NTSTATUS Status;
    ULONG i;

    Gdi = LoadLibraryA("gdi32.dll");
    memset(&Enum, 0, sizeof(Enum));
    memset(Infos, 0, sizeof(Infos));
    Enum.NumAdapters = RTL_NUMBER_OF(Infos);
    Enum.pAdapters = Infos;
    Status = CALL(EnumAdapters2)(&Enum);
    if (!NT_SUCCESS(Status))
    {
        Ok(0, "list the cards", Status);
        return 1;
    }
    for (i = 0, Number = -1; i < Enum.NumAdapters; ++i)
    {
        Adapter = Infos[i].hAdapter;
        AdapterLuid = Infos[i].AdapterLuid;
        if (!NT_SUCCESS(Diary(&D)))
            continue;
        ++Number;
        if (Only < 0 || Only == Number)
            Code |= Card(argc > 2 ? argv[2] : NULL, argc > 3 ? atoi(argv[3]) : 0);
    }
    if (argc < 3 || (strcmp(argv[2], "together") != 0 && strcmp(argv[2], "die") != 0))
        Say("DONE %lu adapters, %d pretend cards, %d good, %d bad\n", Enum.NumAdapters, Number + 1, Good, Bad);
    return Code;
}
