/*
 * PROJECT:     PawOS firewall
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Keeps uninvited network traffic out
 *
 * The idea: whatever this PC starts itself is fine, and so are the answers to
 * it. Everything else from outside is dropped without a word, unless the user
 * allowed the program it is meant for.
 *
 * - FwNoteOutgoing sees every datagram we send (IPSendDatagram) and remembers
 *   the conversation it belongs to.
 * - FwCheckIncoming sees every complete datagram we receive, after its
 *   fragments were put together (IPDispatchProtocol), and lets it in if it
 *   belongs to such a conversation or if a rule says so.
 * - A program can open a door for the home network only (sharing folders does).
 *   It belongs to a handle, so it can't stay open by accident.
 * - Traffic inside this PC (the loopback interface) is never touched.
 *
 * The incoming side never creates conversations. Someone who floods us from
 * outside can therefore not push our own conversations out of the table.
 */

#include "precomp.h"

/* FIXME: including pstypes.h without ntifs fails */
#include <ntifs.h>
#include <ndk/pstypes.h>
#include <ndk/obfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/rtlfuncs.h>

#include <firewall.h>
#include <drivers/pawfw/pawfw.h>

#define FW_TAG              'wFaP'

#define FW_MAX_FLOWS        16384
#define FW_BUCKETS          4096        /* a power of two */
#define FW_MAX_QUESTIONS    8
#define FW_MAX_ASKED        64
#define FW_MAX_DOORS        16

#define FW_TCP_FIN          0x01
#define FW_TCP_SYN          0x02
#define FW_TCP_RST          0x04
#define FW_TCP_ACK          0x10

typedef enum _FW_FLOW_STATE {
    FwOpening,      /* TCP: one side said hello */
    FwEstablished,  /* TCP: both sides are talking */
    FwClosing,      /* TCP: finished, a few stragglers may still arrive */
    FwDatagram,     /* UDP and everything without connections */
    FwBroadcast,    /* we asked everyone, anyone may answer for a moment */
    FwEcho,         /* a ping of ours */
    FwStateCount
} FW_FLOW_STATE;

/* How long a silent conversation is remembered, in seconds */
static const ULONG FwTimeout[FwStateCount] = { 120, 24 * 60 * 60, 120, 120, 10, 30 };

typedef struct _FW_FLOW {
    LIST_ENTRY BucketEntry;
    LIST_ENTRY AgeEntry;        /* FwAgeList, most recently used first */
    ULONG LocalAddress;         /* network byte order, as are the ports */
    ULONG RemoteAddress;        /* 0 = anyone (FwBroadcast) */
    USHORT LocalPort;           /* identifier for pings */
    USHORT RemotePort;
    UCHAR Protocol;
    UCHAR State;
    BOOLEAN FinIn, FinOut;
    ULONG LastSeen;             /* seconds since the start */
} FW_FLOW, *PFW_FLOW;

typedef struct _FW_RULE {
    LIST_ENTRY ListEntry;
    ULONG Action;
    PFW_PROGRAM Program;
} FW_RULE, *PFW_RULE;

typedef struct _FW_QUESTION {
    PFW_PROGRAM Program;
    ULONG RemoteAddress;
    USHORT LocalPort;
    UCHAR Protocol;
} FW_QUESTION, *PFW_QUESTION;

/* A program lets the home network in, see IOCTL_PAWFW_OPEN_HOME */
typedef struct _FW_DOOR {
    PFILE_OBJECT Owner;         /* the handle it lives with, NULL = free */
    PFW_PROGRAM Program;
    ULONG Address;              /* network byte order, as is the port */
    ULONG Router;
    USHORT LocalPort;
    UCHAR Protocol;
} FW_DOOR, *PFW_DOOR;

static PDEVICE_OBJECT FwDeviceObject = NULL;
static BOOLEAN FwReady = FALSE;
static volatile LONG FwEnabled = TRUE;      /* on, unless the user turned it off */
static LARGE_INTEGER FwStopped;

/* Conversations. FwFlowLock protects all of these. */
static KSPIN_LOCK FwFlowLock;
static PFW_FLOW FwFlows = NULL;
static LIST_ENTRY FwBuckets[FW_BUCKETS];
static LIST_ENTRY FwAgeList;
static LIST_ENTRY FwFreeList;
static ULONG FwFlowCount = 0;
static ULONG FwHashKey;

/* Decisions and questions. FwRuleLock protects all of these. */
static KSPIN_LOCK FwRuleLock;
static LIST_ENTRY FwRules;
static ULONG FwRuleCount = 0;
static FW_QUESTION FwQuestions[FW_MAX_QUESTIONS];
static ULONG FwQuestionCount = 0;
static PFW_PROGRAM FwAsked[FW_MAX_ASKED];
static ULONG FwAskedCount = 0;
static FW_DOOR FwDoors[FW_MAX_DOORS];

/* HKLM\SYSTEM\CurrentControlSet\Services\Tcpip\Parameters\Firewall */
static UNICODE_STRING FwKeyPath;
static UNICODE_STRING FwEnabledValue = RTL_CONSTANT_STRING(L"Enabled");

/* PROGRAMS *******************************************************************/

/* Paths of the system's own programs contain this: "\REACTOS\SYSTEM32\" */
static WCHAR FwSystemPath[MAX_PATH];
static ULONG FwSystemPathLength = 0;

static
VOID
FwInitSystemPath(VOID)
{
    PCWSTR Root = SharedUserData->NtSystemRoot;
    static const WCHAR Suffix[] = L"\\SYSTEM32\\";
    ULONG i;

    /* Skip "C:" */
    if (Root[0] != 0 && Root[1] == L':')
        Root += 2;

    while (*Root && FwSystemPathLength < RTL_NUMBER_OF(FwSystemPath) - RTL_NUMBER_OF(Suffix))
        FwSystemPath[FwSystemPathLength++] = RtlUpcaseUnicodeChar(*Root++);
    for (i = 0; Suffix[i]; i++)
        FwSystemPath[FwSystemPathLength++] = Suffix[i];
}

static
PFW_PROGRAM
FwCreateProgram(
    PCWSTR Path,
    USHORT Length)
{
    PFW_PROGRAM Program;
    ULONG i, Chars = Length / sizeof(WCHAR);

    PAGED_CODE();

    if (Chars == 0 || Chars >= PAWFW_MAX_PATH)
        return NULL;

    Program = ExAllocatePoolWithTag(NonPagedPool,
                                    sizeof(FW_PROGRAM) + 2 * (Chars + 1) * sizeof(WCHAR),
                                    FW_TAG);
    if (Program == NULL)
        return NULL;

    Program->RefCount = 1;
    Program->Quiet = FALSE;
    Program->Length = (USHORT)(Chars * sizeof(WCHAR));
    Program->Path = &Program->Key[Chars + 1];
    for (i = 0; i < Chars; i++)
    {
        Program->Path[i] = Path[i];
        Program->Key[i] = RtlUpcaseUnicodeChar(Path[i]);
    }
    Program->Path[Chars] = 0;
    Program->Key[Chars] = 0;

    if (FwSystemPathLength != 0 && wcsstr(Program->Key, FwSystemPath) != NULL)
        Program->Quiet = TRUE;

    return Program;
}

PFW_PROGRAM
FwGetCurrentProgram(VOID)
{
    PUNICODE_STRING ImageName;
    PFW_PROGRAM Program = NULL;
    ULONG Length = 0;

    PAGED_CODE();

    if (PsGetCurrentProcess() == PsInitialSystemProcess)
        return NULL;

    ZwQueryInformationProcess(NtCurrentProcess(), ProcessImageFileName, NULL, 0, &Length);
    if (Length <= sizeof(*ImageName) || Length > 0x20000)
        return NULL;

    ImageName = ExAllocatePoolWithTag(PagedPool, Length, FW_TAG);
    if (ImageName == NULL)
        return NULL;

    if (NT_SUCCESS(ZwQueryInformationProcess(NtCurrentProcess(), ProcessImageFileName,
                                             ImageName, Length, &Length)))
    {
        Program = FwCreateProgram(ImageName->Buffer, ImageName->Length);
    }
    ExFreePoolWithTag(ImageName, FW_TAG);
    return Program;
}

VOID
FwReleaseProgram(
    PFW_PROGRAM Program)
{
    if (Program != NULL && InterlockedDecrement(&Program->RefCount) == 0)
        ExFreePoolWithTag(Program, FW_TAG);
}

static
BOOLEAN
FwSameProgram(
    PFW_PROGRAM A,
    PFW_PROGRAM B)
{
    return A == B ||
           (A->Length == B->Length &&
            RtlCompareMemory(A->Key, B->Key, A->Length) == A->Length);
}

/* RULES **********************************************************************/

/* The caller holds FwRuleLock */
static
PFW_RULE
FwFindRule(
    PFW_PROGRAM Program)
{
    PLIST_ENTRY Entry;

    for (Entry = FwRules.Flink; Entry != &FwRules; Entry = Entry->Flink)
    {
        PFW_RULE Rule = CONTAINING_RECORD(Entry, FW_RULE, ListEntry);
        if (FwSameProgram(Rule->Program, Program))
            return Rule;
    }
    return NULL;
}

/* The caller holds FwRuleLock. Asks about each program only once. */
static
VOID
FwAskAbout(
    PFW_PROGRAM Program,
    ULONG RemoteAddress,
    USHORT LocalPort,
    UCHAR Protocol)
{
    PFW_QUESTION Question;
    ULONG i;

    if (Program->Quiet ||
        FwQuestionCount == FW_MAX_QUESTIONS ||
        FwAskedCount == FW_MAX_ASKED)
    {
        return;
    }

    for (i = 0; i < FwAskedCount; i++)
    {
        if (FwSameProgram(FwAsked[i], Program))
            return;
    }

    InterlockedIncrement(&Program->RefCount);
    FwAsked[FwAskedCount++] = Program;

    InterlockedIncrement(&Program->RefCount);
    Question = &FwQuestions[FwQuestionCount++];
    Question->Program = Program;
    Question->RemoteAddress = RemoteAddress;
    Question->LocalPort = LocalPort;
    Question->Protocol = Protocol;
}

/* Is there a program at this port that the user allowed to be reached? */
static
BOOLEAN
FwProgramAllows(
    PIP_INTERFACE Interface,
    PIP_PACKET IPPacket,
    UCHAR Protocol,
    USHORT LocalPort,
    BOOLEAN MayAsk)
{
    AF_SEARCH Search;
    PADDRESS_FILE AddrFile;
    BOOLEAN Allowed = FALSE;
    PFW_RULE Rule;
    KIRQL OldIrql;

    /* Only a knock on our own door is worth a question, not a shout to all */
    if (!AddrIsEqual(&IPPacket->DstAddr, &Interface->Unicast))
        MayAsk = FALSE;

    for (AddrFile = AddrSearchFirst(&IPPacket->DstAddr, LocalPort, Protocol, &Search);
         AddrFile != NULL;
         AddrFile = AddrSearchNext(&Search))
    {
        if (AddrFile->Program != NULL)
        {
            KeAcquireSpinLock(&FwRuleLock, &OldIrql);
            Rule = FwFindRule(AddrFile->Program);
            if (Rule != NULL)
            {
                if (Rule->Action == PAWFW_ALLOW)
                    Allowed = TRUE;
            }
            else if (MayAsk && AddrFile->ChosenPort)
            {
                FwAskAbout(AddrFile->Program,
                           IPPacket->SrcAddr.Address.IPv4Address,
                           WN2H(LocalPort),
                           Protocol);
            }
            KeReleaseSpinLock(&FwRuleLock, OldIrql);
        }
        DereferenceObject(AddrFile);
    }

    return Allowed;
}

/* 10.x, 172.16-31.x, 192.168.x and 169.254.x. The netmask comes from the router,
   and one that says 128.0.0.0 would make half the internet a neighbour. */
static
BOOLEAN
FwIsPrivate(
    ULONG Address)
{
    ULONG Host = DN2H(Address);

    return (Host >> 24) == 10 || (Host >> 20) == 0xAC1 ||
           (Host >> 16) == 0xC0A8 || (Host >> 16) == 0xA9FE;
}

/* Is this from a PC of our home network, and did the program ask for it? */
static
BOOLEAN
FwDoorAllows(
    PIP_INTERFACE Interface,
    PIP_PACKET IPPacket,
    UCHAR Protocol,
    USHORT LocalPort)
{
    PIPv4_HEADER Header = IPPacket->Header;
    ULONG Address = Interface->Unicast.Address.IPv4Address;
    ULONG Netmask = Interface->Netmask.Address.IPv4Address;
    ULONG Source = Header->SrcAddr;
    AF_SEARCH Search;
    PADDRESS_FILE AddrFile;
    BOOLEAN Allowed = FALSE;
    PFW_RULE Rule;
    KIRQL OldIrql;
    ULONG i;

    /* To exactly us, from a neighbour: not the network's own two addresses,
       and not from somebody who says to be us */
    if (Address == 0 || Netmask == 0 || Header->DstAddr != Address ||
        (Source & Netmask) != (Address & Netmask) || Source == Address ||
        (Source & ~Netmask) == 0 || (Source | Netmask) == 0xFFFFFFFF ||
        !FwIsPrivate(Source))
    {
        return FALSE;
    }

    for (AddrFile = AddrSearchFirst(&IPPacket->DstAddr, LocalPort, Protocol, &Search);
         AddrFile != NULL;
         AddrFile = AddrSearchNext(&Search))
    {
        if (AddrFile->Program != NULL)
        {
            KeAcquireSpinLock(&FwRuleLock, &OldIrql);
            for (i = 0; i < FW_MAX_DOORS && !Allowed; i++)
            {
                PFW_DOOR Door = &FwDoors[i];

                if (Door->Owner == NULL || Door->Address != Address ||
                    Door->LocalPort != LocalPort || Door->Protocol != Protocol ||
                    Door->Router == Source ||
                    !FwSameProgram(Door->Program, AddrFile->Program))
                {
                    continue;
                }
                Rule = FwFindRule(AddrFile->Program);
                Allowed = Rule == NULL || Rule->Action != PAWFW_BLOCK;
            }
            KeReleaseSpinLock(&FwRuleLock, OldIrql);
        }
        DereferenceObject(AddrFile);
    }

    return Allowed;
}

/* CONVERSATIONS **************************************************************/

static
ULONG
FwNow(VOID)
{
    return (ULONG)(KeQueryInterruptTime() / 10000000);
}

static
PLIST_ENTRY
FwBucket(
    UCHAR Protocol,
    ULONG LocalAddress,
    USHORT LocalPort,
    ULONG RemoteAddress,
    USHORT RemotePort)
{
    ULONG Hash = FwHashKey ^ Protocol;

    Hash = (Hash ^ LocalAddress) * 0x9E3779B1;
    Hash = (Hash ^ (Hash >> 15) ^ RemoteAddress) * 0x85EBCA77;
    Hash = (Hash ^ (Hash >> 13) ^ (((ULONG)LocalPort << 16) | RemotePort)) * 0xC2B2AE3D;
    Hash ^= Hash >> 16;
    return &FwBuckets[Hash & (FW_BUCKETS - 1)];
}

/* The caller holds FwFlowLock */
static
VOID
FwForget(
    PFW_FLOW Flow)
{
    RemoveEntryList(&Flow->BucketEntry);
    RemoveEntryList(&Flow->AgeEntry);
    InsertHeadList(&FwFreeList, &Flow->AgeEntry);
    FwFlowCount--;
}

/* The caller holds FwFlowLock */
static
PFW_FLOW
FwFindFlow(
    UCHAR Protocol,
    ULONG LocalAddress,
    USHORT LocalPort,
    ULONG RemoteAddress,
    USHORT RemotePort)
{
    PLIST_ENTRY Bucket, Entry;
    PFW_FLOW Flow;

    Bucket = FwBucket(Protocol, LocalAddress, LocalPort, RemoteAddress, RemotePort);
    for (Entry = Bucket->Flink; Entry != Bucket; Entry = Entry->Flink)
    {
        Flow = CONTAINING_RECORD(Entry, FW_FLOW, BucketEntry);
        if (Flow->Protocol == Protocol &&
            Flow->LocalPort == LocalPort && Flow->RemotePort == RemotePort &&
            Flow->LocalAddress == LocalAddress && Flow->RemoteAddress == RemoteAddress)
        {
            if (FwNow() - Flow->LastSeen > FwTimeout[Flow->State])
            {
                FwForget(Flow);
                return NULL;
            }
            return Flow;
        }
    }
    return NULL;
}

/* The caller holds FwFlowLock */
static
VOID
FwTouch(
    PFW_FLOW Flow)
{
    Flow->LastSeen = FwNow();
    RemoveEntryList(&Flow->AgeEntry);
    InsertHeadList(&FwAgeList, &Flow->AgeEntry);
}

/* The caller holds FwFlowLock */
static
PFW_FLOW
FwNewFlow(
    UCHAR Protocol,
    ULONG LocalAddress,
    USHORT LocalPort,
    ULONG RemoteAddress,
    USHORT RemotePort,
    UCHAR State)
{
    PLIST_ENTRY Entry;
    PFW_FLOW Flow, Victim;
    ULONG i;

    if (IsListEmpty(&FwFreeList))
    {
        /* Full. Give up an old conversation, if possible not a live connection */
        Victim = CONTAINING_RECORD(FwAgeList.Blink, FW_FLOW, AgeEntry);
        for (i = 0, Entry = FwAgeList.Blink;
             i < 128 && Entry != &FwAgeList;
             i++, Entry = Entry->Blink)
        {
            Flow = CONTAINING_RECORD(Entry, FW_FLOW, AgeEntry);
            if (Flow->State != FwEstablished)
            {
                Victim = Flow;
                break;
            }
        }
        FwForget(Victim);
    }

    Flow = CONTAINING_RECORD(RemoveHeadList(&FwFreeList), FW_FLOW, AgeEntry);
    Flow->Protocol = Protocol;
    Flow->LocalAddress = LocalAddress;
    Flow->LocalPort = LocalPort;
    Flow->RemoteAddress = RemoteAddress;
    Flow->RemotePort = RemotePort;
    Flow->State = State;
    Flow->FinIn = Flow->FinOut = FALSE;
    Flow->LastSeen = FwNow();
    InsertHeadList(FwBucket(Protocol, LocalAddress, LocalPort, RemoteAddress, RemotePort),
                   &Flow->BucketEntry);
    InsertHeadList(&FwAgeList, &Flow->AgeEntry);
    FwFlowCount++;
    return Flow;
}

/* DOORS FOR THE HOME NETWORK **************************************************/

/* Closes the doors of one handle (or of all) for one address (0 = all), and
   ends the conversations that came through them */
static
VOID
FwCloseDoors(
    PFILE_OBJECT Owner,
    ULONG Address)
{
    FW_DOOR Door;
    PLIST_ENTRY Entry, Next;
    KIRQL OldIrql;
    ULONG i;

    for (i = 0; i < FW_MAX_DOORS; i++)
    {
        KeAcquireSpinLock(&FwRuleLock, &OldIrql);
        Door = FwDoors[i];
        if (Door.Owner != NULL &&
            (Owner == NULL || Door.Owner == Owner) &&
            (Address == 0 || Door.Address == Address))
        {
            RtlZeroMemory(&FwDoors[i], sizeof(FwDoors[i]));
        }
        else
        {
            Door.Owner = NULL;
        }
        KeReleaseSpinLock(&FwRuleLock, OldIrql);

        if (Door.Owner == NULL)
            continue;
        FwReleaseProgram(Door.Program);

        KeAcquireSpinLock(&FwFlowLock, &OldIrql);
        for (Entry = FwAgeList.Flink; Entry != &FwAgeList; Entry = Next)
        {
            PFW_FLOW Flow = CONTAINING_RECORD(Entry, FW_FLOW, AgeEntry);

            Next = Entry->Flink;
            if (Flow->Protocol == Door.Protocol && Flow->LocalPort == Door.LocalPort &&
                Flow->LocalAddress == Door.Address)
            {
                FwForget(Flow);
            }
        }
        KeReleaseSpinLock(&FwFlowLock, OldIrql);
    }
}

static
NTSTATUS
FwOpenDoor(
    PFILE_OBJECT Owner,
    const PAWFW_HOME_DOOR *Wish)
{
    IP_ADDRESS Address;
    PIP_INTERFACE Interface;
    PFW_PROGRAM Program;
    NTSTATUS Status = STATUS_INSUFFICIENT_RESOURCES;
    KIRQL OldIrql;
    ULONG i;

    if (Wish->LocalPort == 0 || Wish->Address == 0 ||
        (Wish->Protocol != IPPROTO_TCP && Wish->Protocol != IPPROTO_UDP))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Program = FwGetCurrentProgram();
    if (Program == NULL)
        return STATUS_ACCESS_DENIED;

    /* Asking again for the same door is fine: an address that comes back after a
       renewal needs that, and the service can't know that it was away */
    KeAcquireSpinLock(&FwRuleLock, &OldIrql);
    for (i = 0; i < FW_MAX_DOORS; i++)
    {
        if (FwDoors[i].Owner == Owner &&
            FwDoors[i].Address == Wish->Address &&
            FwDoors[i].Router == Wish->Router &&
            FwDoors[i].LocalPort == WH2N(Wish->LocalPort) &&
            FwDoors[i].Protocol == (UCHAR)Wish->Protocol &&
            FwSameProgram(FwDoors[i].Program, Program))
        {
            KeReleaseSpinLock(&FwRuleLock, OldIrql);
            FwReleaseProgram(Program);
            return STATUS_SUCCESS;
        }
    }
    for (i = 0; i < FW_MAX_DOORS; i++)
    {
        if (FwDoors[i].Owner == NULL)
        {
            FwDoors[i].Program = Program;
            FwDoors[i].Address = Wish->Address;
            FwDoors[i].Router = Wish->Router;
            FwDoors[i].LocalPort = WH2N(Wish->LocalPort);
            FwDoors[i].Protocol = (UCHAR)Wish->Protocol;
            FwDoors[i].Owner = Owner;
            Status = STATUS_SUCCESS;
            break;
        }
    }
    KeReleaseSpinLock(&FwRuleLock, OldIrql);

    if (!NT_SUCCESS(Status))
    {
        FwReleaseProgram(Program);
        return Status;
    }

    /* Looked up only now, so that an address which goes away in this moment
       can't leave an open door behind */
    AddrInitIPv4(&Address, Wish->Address);
    Interface = AddrLocateInterface(&Address);
    if (Interface == NULL || Interface == Loopback)
    {
        FwCloseDoors(Owner, Wish->Address);
        return STATUS_INVALID_ADDRESS;
    }
    return STATUS_SUCCESS;
}

/* Call it after the interface has let go of the address: a door that somebody
   opens before that would stay */
VOID
FwAddressGone(
    ULONG Address)
{
    if (Address != 0)
        FwCloseDoors(NULL, Address);
}

/* THE TWO HOOKS **************************************************************/

/* Reads the parts of a datagram that we look at. FALSE if it is damaged. */
static
BOOLEAN
FwParse(
    UCHAR Protocol,
    const UCHAR *Data,
    UINT Size,
    PUSHORT SourcePort,
    PUSHORT DestPort,
    PUCHAR Flags)
{
    *SourcePort = *DestPort = 0;
    *Flags = 0;

    switch (Protocol)
    {
        case IPPROTO_TCP:
            if (Size < 20) return FALSE;
            *Flags = Data[13];
            break;

        case IPPROTO_UDP:
            if (Size < sizeof(UDP_HEADER)) return FALSE;
            break;

        case IPPROTO_ICMP:
            if (Size < sizeof(ICMP_HEADER)) return FALSE;
            *Flags = ((PICMP_HEADER)Data)->Type;
            RtlCopyMemory(SourcePort, &((PICMP_HEADER)Data)->Identifier, sizeof(USHORT));
            return TRUE;

        default:
            return TRUE;
    }

    RtlCopyMemory(SourcePort, Data, sizeof(USHORT));
    RtlCopyMemory(DestPort, Data + 2, sizeof(USHORT));
    return TRUE;
}

static
BOOLEAN
FwIsBroadcast(
    PIP_INTERFACE Interface,
    ULONG Address)
{
    return Address == 0xFFFFFFFF ||
           Address == Interface->Broadcast.Address.IPv4Address ||
           (DN2H(Address) >> 28) == 0xE;
}

VOID
FwNoteOutgoing(
    PIP_INTERFACE Interface,
    PIP_PACKET IPPacket)
{
    PIPv4_HEADER Header = IPPacket->Header;
    USHORT LocalPort, RemotePort;
    ULONG LocalAddress, RemoteAddress;
    UCHAR Protocol, Flags, State;
    PFW_FLOW Flow;
    KIRQL OldIrql;

    if (!FwReady || Interface == Loopback || IPPacket->TotalSize < IPPacket->HeaderSize)
        return;

    Protocol = Header->Protocol;
    if (!FwParse(Protocol, (PUCHAR)Header + IPPacket->HeaderSize,
                 IPPacket->TotalSize - IPPacket->HeaderSize,
                 &LocalPort, &RemotePort, &Flags))
    {
        return;
    }

    LocalAddress = Header->SrcAddr;
    RemoteAddress = Header->DstAddr;

    if (Protocol == IPPROTO_ICMP)
    {
        if (Flags != ICMP_TYPE_ECHO_REQUEST)
            return;
        State = FwEcho;
    }
    else if (Protocol == IPPROTO_TCP)
    {
        State = (Flags & FW_TCP_SYN) ? FwOpening : FwEstablished;
    }
    else if (FwIsBroadcast(Interface, RemoteAddress))
    {
        RemoteAddress = 0;
        State = FwBroadcast;
    }
    else
    {
        State = FwDatagram;
    }

    KeAcquireSpinLock(&FwFlowLock, &OldIrql);

    Flow = FwFindFlow(Protocol, LocalAddress, LocalPort, RemoteAddress, RemotePort);

    if (Protocol == IPPROTO_TCP && (Flags & FW_TCP_RST))
    {
        /* We hang up. That is no reason to start remembering anything. */
        if (Flow != NULL)
            Flow->State = FwClosing;
    }
    else
    {
        if (Flow == NULL)
            Flow = FwNewFlow(Protocol, LocalAddress, LocalPort, RemoteAddress, RemotePort, State);
        else
            FwTouch(Flow);

        if (Protocol == IPPROTO_TCP)
        {
            if (Flags & FW_TCP_SYN)
            {
                Flow->State = FwOpening;
                Flow->FinIn = Flow->FinOut = FALSE;
            }
            if (Flags & FW_TCP_FIN)
                Flow->FinOut = TRUE;

            if (Flow->FinIn && Flow->FinOut)
                Flow->State = FwClosing;
            else if (Flow->State == FwClosing)
                Flow->State = FwEstablished;    /* a forged hang-up, we still talk */
        }
    }

    KeReleaseSpinLock(&FwFlowLock, OldIrql);
}

/* An error report belongs to us if it quotes something that we sent */
static
BOOLEAN
FwIsOurError(
    const UCHAR *Data,
    UINT Size)
{
    IPv4_HEADER Quoted;
    const UCHAR *Inner;
    UINT HeaderSize;
    USHORT LocalPort = 0, RemotePort = 0;
    BOOLEAN Ours;
    KIRQL OldIrql;

    if (Size < sizeof(ICMP_HEADER) + sizeof(IPv4_HEADER))
        return FALSE;

    RtlCopyMemory(&Quoted, Data + sizeof(ICMP_HEADER), sizeof(Quoted));
    HeaderSize = (Quoted.VerIHL & 0x0F) << 2;
    if ((Quoted.VerIHL >> 4) != 4 || HeaderSize < sizeof(IPv4_HEADER) ||
        Size < sizeof(ICMP_HEADER) + HeaderSize + 8)
    {
        return FALSE;
    }

    Inner = Data + sizeof(ICMP_HEADER) + HeaderSize;
    if (Quoted.Protocol == IPPROTO_ICMP)
    {
        RtlCopyMemory(&LocalPort, Inner + 4, sizeof(USHORT));
    }
    else if (Quoted.Protocol == IPPROTO_TCP || Quoted.Protocol == IPPROTO_UDP)
    {
        RtlCopyMemory(&LocalPort, Inner, sizeof(USHORT));
        RtlCopyMemory(&RemotePort, Inner + 2, sizeof(USHORT));
    }

    KeAcquireSpinLock(&FwFlowLock, &OldIrql);
    Ours = FwFindFlow(Quoted.Protocol, Quoted.SrcAddr, LocalPort,
                      Quoted.DstAddr, RemotePort) != NULL;
    KeReleaseSpinLock(&FwFlowLock, OldIrql);
    return Ours;
}

/* Does this belong to a conversation that we are having? */
static
BOOLEAN
FwIsExpected(
    PIP_INTERFACE Interface,
    UCHAR Protocol,
    ULONG LocalAddress,
    USHORT LocalPort,
    ULONG RemoteAddress,
    USHORT RemotePort,
    UCHAR Flags)
{
    PFW_FLOW Flow;
    BOOLEAN Expected = FALSE;
    KIRQL OldIrql;

    KeAcquireSpinLock(&FwFlowLock, &OldIrql);

    Flow = FwFindFlow(Protocol, LocalAddress, LocalPort, RemoteAddress, RemotePort);

    if (Flow != NULL && Protocol == IPPROTO_TCP)
    {
        BOOLEAN Hello = (Flags & (FW_TCP_SYN | FW_TCP_ACK)) == FW_TCP_SYN;

        if (Flow->State == FwClosing)
        {
            /* Stragglers are welcome, a new connection is a new question */
            Expected = !Hello;
        }
        else
        {
            Expected = TRUE;
            if (Flags & FW_TCP_FIN)
                Flow->FinIn = TRUE;

            if (Flags & FW_TCP_RST)
                Flow->State = FwClosing;
            else if (Flow->FinIn && Flow->FinOut)
                Flow->State = FwClosing;
            else if (Flow->State == FwOpening && (Flags & FW_TCP_ACK))
                Flow->State = FwEstablished;

            FwTouch(Flow);
        }
    }
    else if (Flow != NULL)
    {
        Expected = TRUE;
        FwTouch(Flow);
    }
    else if (Protocol == IPPROTO_UDP &&
             FwFindFlow(Protocol, LocalAddress, LocalPort, 0, RemotePort) != NULL)
    {
        /* An answer to something we asked everyone. Not touched on purpose:
           answers must not keep this door open. */
        Expected = TRUE;
    }
    else if (RemoteAddress == Interface->Unicast.Address.IPv4Address &&
             FwFindFlow(Protocol, RemoteAddress, RemotePort, LocalAddress, LocalPort) != NULL)
    {
        /* We are talking to ourselves by our own network address */
        Expected = TRUE;
    }

    KeReleaseSpinLock(&FwFlowLock, OldIrql);
    return Expected;
}

BOOLEAN
FwCheckIncoming(
    PIP_INTERFACE Interface,
    PIP_PACKET IPPacket)
{
    PIPv4_HEADER Header = IPPacket->Header;
    const UCHAR *Data = (PUCHAR)IPPacket->Header + IPPacket->HeaderSize;
    UINT Size = IPPacket->TotalSize - IPPacket->HeaderSize;
    USHORT LocalPort, RemotePort;
    UCHAR Protocol = Header->Protocol, Flags;
    BOOLEAN Allowed = FALSE;

    if (Interface == Loopback)
        return TRUE;

    if (!FwReady || !FwEnabled)
        return TRUE;

    /* 127.x.x.x only exists inside a PC. From outside it is a forgery. */
    if ((DN2H(Header->SrcAddr) >> 24) == 127 || (DN2H(Header->DstAddr) >> 24) == 127)
        goto Done;

    if (!FwParse(Protocol, Data, Size, &RemotePort, &LocalPort, &Flags))
        goto Done;

    if (Protocol == IPPROTO_ICMP)
    {
        switch (Flags)
        {
            case ICMP_TYPE_ECHO_REPLY:
                Allowed = FwIsExpected(Interface, Protocol, Header->DstAddr, RemotePort,
                                       Header->SrcAddr, 0, 0);
                break;

            case ICMP_TYPE_DEST_UNREACH:
            case ICMP_TYPE_TIME_EXCEEDED:
            case ICMP_TYPE_PARAMETER:
                Allowed = FwIsOurError(Data, Size);
                break;
        }
        goto Done;
    }

    Allowed = FwIsExpected(Interface, Protocol, Header->DstAddr, LocalPort,
                           Header->SrcAddr, RemotePort, Flags);
    if (Allowed)
        goto Done;

    if (Protocol == IPPROTO_UDP)
    {
        /* The router tells us our address (DHCP). Its answer comes from an
           address that we could not know when we asked. */
        if (RemotePort == WH2N(67) && LocalPort == WH2N(68))
            Allowed = TRUE;
        else
            Allowed = FwDoorAllows(Interface, IPPacket, Protocol, LocalPort) ||
                      FwProgramAllows(Interface, IPPacket, Protocol, LocalPort, TRUE);
    }
    else if (Protocol == IPPROTO_TCP)
    {
        Allowed = FwDoorAllows(Interface, IPPacket, Protocol, LocalPort) ||
                  FwProgramAllows(Interface, IPPacket, Protocol, LocalPort,
                                  (Flags & (FW_TCP_SYN | FW_TCP_ACK | FW_TCP_RST)) == FW_TCP_SYN);
    }

Done:
    if (!Allowed)
        ExInterlockedAddLargeStatistic(&FwStopped, 1);
    return Allowed;
}

/* SETTINGS *******************************************************************/

static
NTSTATUS
FwOpenKey(
    BOOLEAN Programs,
    PHANDLE KeyHandle)
{
    UNICODE_STRING ProgramsName = RTL_CONSTANT_STRING(L"Programs");
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE ParentHandle;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, &FwKeyPath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateKey(&ParentHandle, KEY_ALL_ACCESS, &ObjectAttributes, 0, NULL,
                         REG_OPTION_NON_VOLATILE, NULL);
    if (!NT_SUCCESS(Status) || !Programs)
    {
        *KeyHandle = ParentHandle;
        return Status;
    }

    InitializeObjectAttributes(&ObjectAttributes, &ProgramsName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, ParentHandle, NULL);
    Status = ZwCreateKey(KeyHandle, KEY_ALL_ACCESS, &ObjectAttributes, 0, NULL,
                         REG_OPTION_NON_VOLATILE, NULL);
    ZwClose(ParentHandle);
    return Status;
}

/* Changes the rules in memory */
static
NTSTATUS
FwApplyRule(
    PFW_PROGRAM Program,
    ULONG Action)
{
    PFW_PROGRAM OldProgram = NULL;
    PFW_RULE Rule, NewRule = NULL, OldRule = NULL;
    NTSTATUS Status = STATUS_SUCCESS;
    KIRQL OldIrql;
    ULONG i;

    if (Action != PAWFW_FORGET)
    {
        NewRule = ExAllocatePoolWithTag(NonPagedPool, sizeof(*NewRule), FW_TAG);
        if (NewRule == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;
    }

    KeAcquireSpinLock(&FwRuleLock, &OldIrql);
    Rule = FwFindRule(Program);
    if (Action == PAWFW_FORGET)
    {
        if (Rule != NULL)
        {
            RemoveEntryList(&Rule->ListEntry);
            FwRuleCount--;
            OldRule = Rule;
        }

        /* Forgotten means that we may ask again */
        for (i = 0; i < FwAskedCount; i++)
        {
            if (FwSameProgram(FwAsked[i], Program))
            {
                OldProgram = FwAsked[i];
                FwAsked[i] = FwAsked[--FwAskedCount];
                break;
            }
        }
    }
    else if (Rule != NULL)
    {
        Rule->Action = Action;
    }
    else if (FwRuleCount >= PAWFW_MAX_RULES)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    else
    {
        InterlockedIncrement(&Program->RefCount);
        NewRule->Program = Program;
        NewRule->Action = Action;
        InsertTailList(&FwRules, &NewRule->ListEntry);
        FwRuleCount++;
        NewRule = NULL;
    }
    KeReleaseSpinLock(&FwRuleLock, OldIrql);

    if (NewRule != NULL)
        ExFreePoolWithTag(NewRule, FW_TAG);
    if (OldRule != NULL)
    {
        FwReleaseProgram(OldRule->Program);
        ExFreePoolWithTag(OldRule, FW_TAG);
    }
    FwReleaseProgram(OldProgram);
    return Status;
}

/* A request to change a rule: applies it and writes it down */
static
NTSTATUS
FwSetRule(
    PPAWFW_RULE Request)
{
    UNICODE_STRING ValueName;
    PFW_PROGRAM Program;
    HANDLE KeyHandle;
    NTSTATUS Status;
    ULONG Chars;

    for (Chars = 0; Chars < PAWFW_MAX_PATH && Request->Program[Chars]; Chars++);
    if (Chars == PAWFW_MAX_PATH || Request->Program[0] != L'\\' || Request->Action > PAWFW_FORGET)
        return STATUS_INVALID_PARAMETER;

    Program = FwCreateProgram(Request->Program, (USHORT)(Chars * sizeof(WCHAR)));
    if (Program == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = FwApplyRule(Program, Request->Action);
    if (NT_SUCCESS(Status))
    {
        Status = FwOpenKey(TRUE, &KeyHandle);
        if (NT_SUCCESS(Status))
        {
            RtlInitUnicodeString(&ValueName, Program->Path);
            if (Request->Action == PAWFW_FORGET)
            {
                Status = ZwDeleteValueKey(KeyHandle, &ValueName);
                if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
                    Status = STATUS_SUCCESS;
            }
            else
            {
                Status = ZwSetValueKey(KeyHandle, &ValueName, 0, REG_DWORD,
                                       &Request->Action, sizeof(ULONG));
            }
            ZwClose(KeyHandle);
        }
    }

    FwReleaseProgram(Program);
    return Status;
}

static
VOID
FwLoadSettings(VOID)
{
    PKEY_VALUE_FULL_INFORMATION Info;
    UCHAR Small[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Enabled = (PKEY_VALUE_PARTIAL_INFORMATION)Small;
    PFW_PROGRAM Program;
    HANDLE KeyHandle;
    ULONG Length, Index, InfoSize;
    NTSTATUS Status;

    if (NT_SUCCESS(FwOpenKey(FALSE, &KeyHandle)))
    {
        /* Anything but a clear "off" means on */
        Status = ZwQueryValueKey(KeyHandle, &FwEnabledValue, KeyValuePartialInformation,
                                 Enabled, sizeof(Small), &Length);
        if (NT_SUCCESS(Status) && Enabled->Type == REG_DWORD &&
            Enabled->DataLength == sizeof(ULONG) && *(PULONG)Enabled->Data == 0)
        {
            FwEnabled = FALSE;
        }
        ZwClose(KeyHandle);
    }

    InfoSize = sizeof(*Info) + (PAWFW_MAX_PATH + 8) * sizeof(WCHAR);
    Info = ExAllocatePoolWithTag(PagedPool, InfoSize, FW_TAG);
    if (Info == NULL)
        return;

    if (NT_SUCCESS(FwOpenKey(TRUE, &KeyHandle)))
    {
        for (Index = 0; Index < 4 * PAWFW_MAX_RULES; Index++)
        {
            Status = ZwEnumerateValueKey(KeyHandle, Index, KeyValueFullInformation,
                                         Info, InfoSize, &Length);
            if (Status == STATUS_BUFFER_OVERFLOW || Status == STATUS_BUFFER_TOO_SMALL)
                continue;
            if (!NT_SUCCESS(Status))
                break;
            if (Info->Type != REG_DWORD || Info->DataLength != sizeof(ULONG) ||
                *(PULONG)((PUCHAR)Info + Info->DataOffset) > PAWFW_ALLOW)
            {
                continue;
            }

            Program = FwCreateProgram(Info->Name, (USHORT)Info->NameLength);
            if (Program != NULL)
            {
                FwApplyRule(Program, *(PULONG)((PUCHAR)Info + Info->DataOffset));
                FwReleaseProgram(Program);
            }
        }
        ZwClose(KeyHandle);
    }
    ExFreePoolWithTag(Info, FW_TAG);
}

/* REQUESTS *******************************************************************/

static
NTSTATUS
FwDeviceControl(
    PIRP Irp,
    PIO_STACK_LOCATION IrpSp)
{
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG InputLength = IrpSp->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputLength = IrpSp->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS Status = STATUS_SUCCESS;
    KIRQL OldIrql;

    switch (IrpSp->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_PAWFW_GET_STATUS:
        {
            PPAWFW_STATUS FwStatus = Buffer;

            if (OutputLength < sizeof(*FwStatus))
                return STATUS_BUFFER_TOO_SMALL;

            RtlZeroMemory(FwStatus, sizeof(*FwStatus));
            FwStatus->Enabled = FwEnabled;
            FwStatus->RuleCount = FwRuleCount;
            FwStatus->Stopped = FwStopped.QuadPart;
            FwStatus->Following = FwFlowCount;
            Irp->IoStatus.Information = sizeof(*FwStatus);
            return STATUS_SUCCESS;
        }

        case IOCTL_PAWFW_SET_ENABLED:
        {
            ULONG Enabled;
            HANDLE KeyHandle;

            if (InputLength != sizeof(ULONG))
                return STATUS_INVALID_PARAMETER;

            Enabled = *(PULONG)Buffer ? 1 : 0;
            InterlockedExchange(&FwEnabled, Enabled);

            Status = FwOpenKey(FALSE, &KeyHandle);
            if (NT_SUCCESS(Status))
            {
                Status = ZwSetValueKey(KeyHandle, &FwEnabledValue, 0, REG_DWORD,
                                       &Enabled, sizeof(Enabled));
                ZwClose(KeyHandle);
            }
            return Status;
        }

        case IOCTL_PAWFW_GET_RULE:
        {
            PPAWFW_RULE Out = Buffer;
            PLIST_ENTRY Entry;
            ULONG Index;

            if (InputLength != sizeof(ULONG))
                return STATUS_INVALID_PARAMETER;
            if (OutputLength < sizeof(*Out))
                return STATUS_BUFFER_TOO_SMALL;

            Index = *(PULONG)Buffer;
            RtlZeroMemory(Out, sizeof(*Out));
            Status = STATUS_NO_MORE_ENTRIES;

            KeAcquireSpinLock(&FwRuleLock, &OldIrql);
            for (Entry = FwRules.Flink; Entry != &FwRules; Entry = Entry->Flink)
            {
                PFW_RULE Rule = CONTAINING_RECORD(Entry, FW_RULE, ListEntry);
                if (Index-- == 0)
                {
                    Out->Action = Rule->Action;
                    RtlCopyMemory(Out->Program, Rule->Program->Path, Rule->Program->Length);
                    Status = STATUS_SUCCESS;
                    break;
                }
            }
            KeReleaseSpinLock(&FwRuleLock, OldIrql);

            if (NT_SUCCESS(Status))
                Irp->IoStatus.Information = sizeof(*Out);
            return Status;
        }

        case IOCTL_PAWFW_SET_RULE:
            if (InputLength != sizeof(PAWFW_RULE))
                return STATUS_INVALID_PARAMETER;
            return FwSetRule(Buffer);

        case IOCTL_PAWFW_OPEN_HOME:
            if (InputLength != sizeof(PAWFW_HOME_DOOR))
                return STATUS_INVALID_PARAMETER;
            return FwOpenDoor(IrpSp->FileObject, Buffer);

        case IOCTL_PAWFW_NEXT_QUESTION:
        {
            PPAWFW_QUESTION Out = Buffer;
            FW_QUESTION Question = {0};

            if (OutputLength < sizeof(*Out))
                return STATUS_BUFFER_TOO_SMALL;

            KeAcquireSpinLock(&FwRuleLock, &OldIrql);
            if (FwQuestionCount != 0)
            {
                Question = FwQuestions[0];
                FwQuestionCount--;
                RtlMoveMemory(&FwQuestions[0], &FwQuestions[1],
                              FwQuestionCount * sizeof(FW_QUESTION));
            }
            KeReleaseSpinLock(&FwRuleLock, OldIrql);

            if (Question.Program == NULL)
                return STATUS_NO_MORE_ENTRIES;

            RtlZeroMemory(Out, sizeof(*Out));
            Out->RemoteAddress = Question.RemoteAddress;
            Out->LocalPort = Question.LocalPort;
            Out->Protocol = Question.Protocol;
            RtlCopyMemory(Out->Program, Question.Program->Path, Question.Program->Length);
            FwReleaseProgram(Question.Program);
            Irp->IoStatus.Information = sizeof(*Out);
            return STATUS_SUCCESS;
        }
    }

    return STATUS_INVALID_DEVICE_REQUEST;
}

BOOLEAN
FwDispatch(
    PDEVICE_OBJECT DeviceObject,
    PIRP Irp,
    PNTSTATUS Status)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);

    if (FwDeviceObject == NULL || DeviceObject != FwDeviceObject)
        return FALSE;

    Irp->IoStatus.Information = 0;
    switch (IrpSp->MajorFunction)
    {
        case IRP_MJ_CREATE:
            *Status = STATUS_SUCCESS;
            break;

        /* The last handle is gone, also when the program just ended */
        case IRP_MJ_CLEANUP:
        case IRP_MJ_CLOSE:
            FwCloseDoors(IrpSp->FileObject, 0);
            *Status = STATUS_SUCCESS;
            break;

        case IRP_MJ_DEVICE_CONTROL:
            *Status = FwDeviceControl(Irp, IrpSp);
            break;

        default:
            *Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }
    return TRUE;
}

/* START AND STOP *************************************************************/

/* Only the system and administrators may talk to the firewall */
static
NTSTATUS
FwSecureDevice(VOID)
{
    UCHAR AclBuffer[sizeof(ACL) + 2 * (sizeof(ACCESS_ALLOWED_ACE) + SECURITY_MAX_SID_SIZE)];
    PACL Dacl = (PACL)AclBuffer;
    SECURITY_DESCRIPTOR Absolute;
    PSECURITY_DESCRIPTOR Relative;
    ULONG Length = 0;
    NTSTATUS Status;

    Status = RtlCreateSecurityDescriptor(&Absolute, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlCreateAcl(Dacl, sizeof(AclBuffer), ACL_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, FILE_ALL_ACCESS, SeExports->SeLocalSystemSid);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION, FILE_ALL_ACCESS, SeExports->SeAliasAdminsSid);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(&Absolute, TRUE, Dacl, FALSE);
    if (NT_SUCCESS(Status))
        Status = RtlSetOwnerSecurityDescriptor(&Absolute, SeExports->SeAliasAdminsSid, FALSE);
    if (NT_SUCCESS(Status))
        Status = RtlSetGroupSecurityDescriptor(&Absolute, SeExports->SeLocalSystemSid, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlAbsoluteToSelfRelativeSD(&Absolute, NULL, &Length);
    Relative = ExAllocatePoolWithTag(PagedPool, Length, FW_TAG);
    if (Relative == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = RtlAbsoluteToSelfRelativeSD(&Absolute, Relative, &Length);
    if (NT_SUCCESS(Status))
    {
        Status = ObSetSecurityObjectByPointer(FwDeviceObject,
                                              OWNER_SECURITY_INFORMATION |
                                              GROUP_SECURITY_INFORMATION |
                                              DACL_SECURITY_INFORMATION,
                                              Relative);
    }
    ExFreePoolWithTag(Relative, FW_TAG);
    return Status;
}

NTSTATUS
FwStartup(
    PDRIVER_OBJECT DriverObject,
    PUNICODE_STRING RegistryPath)
{
    static const WCHAR SubKey[] = L"\\Parameters\\Firewall";
    UNICODE_STRING DeviceName = RTL_CONSTANT_STRING(PAWFW_DEVICE_NAME);
    UNICODE_STRING LinkName = RTL_CONSTANT_STRING(PAWFW_LINK_NAME);
    UNICODE_STRING ParametersPath;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE KeyHandle;
    LARGE_INTEGER Counter;
    NTSTATUS Status;
    ULONG i;

    KeInitializeSpinLock(&FwFlowLock);
    KeInitializeSpinLock(&FwRuleLock);
    InitializeListHead(&FwRules);
    InitializeListHead(&FwAgeList);
    InitializeListHead(&FwFreeList);
    for (i = 0; i < FW_BUCKETS; i++)
        InitializeListHead(&FwBuckets[i]);

    Counter = KeQueryPerformanceCounter(NULL);
    FwHashKey = Counter.LowPart * 0x9E3779B1;
    FwInitSystemPath();

    FwFlows = ExAllocatePoolWithTag(NonPagedPool, FW_MAX_FLOWS * sizeof(FW_FLOW), FW_TAG);
    if (FwFlows == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    for (i = 0; i < FW_MAX_FLOWS; i++)
        InsertTailList(&FwFreeList, &FwFlows[i].AgeEntry);

    FwKeyPath.MaximumLength = RegistryPath->Length + sizeof(SubKey);
    FwKeyPath.Length = 0;
    FwKeyPath.Buffer = ExAllocatePoolWithTag(PagedPool, FwKeyPath.MaximumLength, FW_TAG);
    if (FwKeyPath.Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyUnicodeString(&FwKeyPath, RegistryPath);
    RtlAppendUnicodeToString(&FwKeyPath, SubKey);

    /* Make sure that the Parameters key above ours exists */
    ParametersPath = FwKeyPath;
    ParametersPath.Length -= sizeof(L"\\Firewall") - sizeof(WCHAR);
    InitializeObjectAttributes(&ObjectAttributes, &ParametersPath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateKey(&KeyHandle, KEY_READ, &ObjectAttributes, 0, NULL,
                               REG_OPTION_NON_VOLATILE, NULL)))
    {
        ZwClose(KeyHandle);
    }

    FwLoadSettings();

    Status = IoCreateDevice(DriverObject, 0, &DeviceName, FILE_DEVICE_NETWORK,
                            FILE_DEVICE_SECURE_OPEN, FALSE, &FwDeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;
    FwDeviceObject->Flags |= DO_BUFFERED_IO;

    Status = FwSecureDevice();
    if (!NT_SUCCESS(Status))
        return Status;

    Status = IoCreateSymbolicLink(&LinkName, &DeviceName);
    if (!NT_SUCCESS(Status))
        return Status;

    FwReady = TRUE;
    return STATUS_SUCCESS;
}

VOID
FwShutdown(VOID)
{
    UNICODE_STRING LinkName = RTL_CONSTANT_STRING(PAWFW_LINK_NAME);

    FwReady = FALSE;

    if (FwDeviceObject != NULL)
    {
        IoDeleteSymbolicLink(&LinkName);
        IoDeleteDevice(FwDeviceObject);
        FwDeviceObject = NULL;
    }

    if (FwFlows != NULL)
        FwCloseDoors(NULL, 0);
    while (FwQuestionCount != 0)
        FwReleaseProgram(FwQuestions[--FwQuestionCount].Program);
    while (FwAskedCount != 0)
        FwReleaseProgram(FwAsked[--FwAskedCount]);
    while (FwRules.Flink != NULL && !IsListEmpty(&FwRules))
    {
        PFW_RULE Rule = CONTAINING_RECORD(RemoveHeadList(&FwRules), FW_RULE, ListEntry);
        FwReleaseProgram(Rule->Program);
        ExFreePoolWithTag(Rule, FW_TAG);
    }

    if (FwKeyPath.Buffer != NULL)
        ExFreePoolWithTag(FwKeyPath.Buffer, FW_TAG);
    FwKeyPath.Buffer = NULL;
    if (FwFlows != NULL)
        ExFreePoolWithTag(FwFlows, FW_TAG);
    FwFlows = NULL;
}

/* EOF */
