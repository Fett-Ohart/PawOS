/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Notices ransomware by what it does, and holds it until somebody has decided
 *
 * Ransomware turns one document after the other into noise. However it goes about that, two things
 * have to happen in one place: a readable document goes away, and noise comes. So this keeps two
 * short lists, "a good document was here" and "noise is here now", and counts for each program how
 * often one meets the other. An ordinary program hardly ever does that once, because pictures,
 * archives and even documents with a password begin with a mark that says what they are.
 *
 * Nothing of this is written down: the lists only hold numbers made from names, for half an hour.
 * A program that is held can do everything except touching documents.
 */

#include "pg.h"
#include "judge.h"

#define NDEBUG
#include <debug.h>

#define SECOND              10000000ULL

/* When it's enough. The documents before that are lost, so it has to be few. */
#define MANY_FAST           5
#define FAST_SECONDS        60
#define MANY_SLOW           10
#define SLOW_SECONDS        3600
/* A document deleted beside new noise with an unrelated name is a weaker sign */
#define MANY_WEAK           20
#define WEAK_PAIR_SECONDS   10
#define OTHER_PAIR_SECONDS 10       /* noise by one program and the document deleted by another: only a script is that fast */

#define REMEMBER_SECONDS    1800        /* good documents and noise */
#define MINE_SECONDS        3600        /* "It's mine" counts for this long */
#define ANSWER_SECONDS      600         /* then the program hears "no", until somebody answers */

#define MAX_SPOTS           4096        /* a power of two */
#define SPOT_WAYS           8           /* places where one may be kept */
#define MAX_OPEN            1024
#define OPEN_BUCKETS        256
#define MAX_PROGRAMS        48
#define MAX_STRIKES         32
#define MAX_HELD            8

/* Where something was seen. Places are numbers made from the path without the drive. */
typedef struct _PW_SPOT
{
    ULONGLONG Place;
    ULONGLONG Document;     /* the whole name of what this is about */
    ULONGLONG Folder;
    ULONGLONG Program;
    ULONGLONG Time;         /* 0: free */
    BOOLEAN bGone;          /* good: it isn't here any more */
    BOOLEAN bWhole;         /* noise: under its whole name, not a shortened one */
    BOOLEAN bUsed;
} PW_SPOT, *PPW_SPOT;

/* An open file that has to be looked at when it's closed */
typedef struct _PW_OPEN
{
    LIST_ENTRY Link;
    PFILE_OBJECT FileObject;        /* only compared */
    BOOLEAN bNoise;                 /* known already */
} PW_OPEN, *PPW_OPEN;

typedef struct _PW_PROCESS
{
    ULONG Id;
    ULONGLONG Time;
} PW_PROCESS;

typedef struct _PW_PROGRAM
{
    ULONGLONG Hash;                 /* of its path. 0: free */
    ULONGLONG LastTime;
    ULONGLONG MineUntil;
    struct
    {
        ULONGLONG Document;
        ULONGLONG Time;
    } Strikes[MAX_STRIKES], Weak[MAX_STRIKES];
    ULONG Next, NextWeak;
    ULONG ProcessCount;
    PW_PROCESS Processes[PAWGUARD_MAX_HELD_IDS];
} PW_PROGRAM, *PPW_PROGRAM;

typedef enum _PW_STATE
{
    HeldFree,
    HeldAsking,
    HeldStopped,
} PW_STATE;

typedef struct _PW_HELD
{
    PW_STATE State;
    BOOLEAN bHandedOut;
    BOOLEAN bMine;                  /* for those who still wait after it was released */
    ULONG Waiting;
    ULONGLONG Program;
    ULONGLONG Deadline;
    KEVENT Answered;
    PAWGUARD_HELD Out;
} PW_HELD, *PPW_HELD;

typedef struct _PW_NAME
{
    PWCH Buffer;
    ULONG Length;                   /* characters */
    ULONG Start;                    /* behind the drive */
} PW_NAME, *PPW_NAME;

static FAST_MUTEX PwLock;           /* for all of the below */
static volatile LONG PwListeners;   /* without one this file does nothing */
static volatile LONG PwHeldCount;
static volatile LONG PwOpenCount;
static volatile LONG PwStrikes;
static PPW_SPOT PwGood, PwNoise;
static LIST_ENTRY PwOpen[OPEN_BUCKETS];
static PPW_PROGRAM PwPrograms;
static PW_HELD PwHeld[MAX_HELD];
static ULONGLONG PwLastNoise;
static KSEMAPHORE PwWork;
static ULONGLONG PwNextId;

static
ULONGLONG
PwNow(VOID)
{
    return KeQueryInterruptTime() + 1;
}

/* NAMES **********************************************************************/

static
ULONGLONG
PwHash(
    _In_reads_(Length) PCWCH Text,
    _In_ ULONG Length)
{
    ULONGLONG Hash = 14695981039346656037ULL;
    ULONG i;

    for (i = 0; i < Length; i++)
    {
        Hash ^= RtlUpcaseUnicodeChar(Text[i]);
        Hash *= 1099511628211ULL;
    }
    return Hash ? Hash : 1;
}

/* "\Device\HarddiskVolume1\Folder\File" and "\??\C:\Folder\File" both become "\Folder\File" */
static
VOID
PwFindStart(
    _Inout_ PPW_NAME Name)
{
    ULONG i, Slashes = 0;

    for (i = 0; i < Name->Length; i++)
    {
        if (Name->Buffer[i] == L'\\' && ++Slashes == 3)
            break;
    }
    Name->Start = i;
}

static
VOID
PwFreeName(
    _Inout_ PPW_NAME Name)
{
    if (Name->Buffer)
        ExFreePoolWithTag(Name->Buffer, PG_TAG);
    Name->Buffer = NULL;
    Name->Length = Name->Start = 0;
}

/* First (an object, may be NULL) + "\" + Second */
static
BOOLEAN
PwMakeName(
    _In_opt_ PVOID Object,
    _In_reads_opt_(Length) PCWCH Second,
    _In_ ULONG Length,
    _Out_ PPW_NAME Name)
{
    ULONG cbInfo = sizeof(OBJECT_NAME_INFORMATION) + 600, cbNeeded = 0, cchFirst = 0;
    POBJECT_NAME_INFORMATION Info = NULL;
    NTSTATUS Status;

    Name->Buffer = NULL;
    Name->Length = Name->Start = 0;
    if (Object)
    {
        Info = ExAllocatePoolWithTag(PagedPool, cbInfo, PG_TAG);
        if (!Info)
            return FALSE;
        Status = ObQueryNameString(Object, Info, cbInfo, &cbNeeded);
        if (!NT_SUCCESS(Status) && cbNeeded > cbInfo && cbNeeded <= 0x11000)
        {
            /* Long names are allowed, and hiding in a deep folder isn't */
            ExFreePoolWithTag(Info, PG_TAG);
            Info = ExAllocatePoolWithTag(PagedPool, cbNeeded, PG_TAG);
            if (!Info)
                return FALSE;
            Status = ObQueryNameString(Object, Info, cbNeeded, &cbNeeded);
        }
        if (!NT_SUCCESS(Status) || !Info->Name.Buffer)
        {
            ExFreePoolWithTag(Info, PG_TAG);
            return FALSE;
        }
        cchFirst = Info->Name.Length / sizeof(WCHAR);
    }

    Name->Buffer = ExAllocatePoolWithTag(PagedPool, (cchFirst + Length + 2) * sizeof(WCHAR), PG_TAG);
    if (Name->Buffer)
    {
        if (cchFirst)
            RtlCopyMemory(Name->Buffer, Info->Name.Buffer, cchFirst * sizeof(WCHAR));
        if (cchFirst && Length && Name->Buffer[cchFirst - 1] == L'\\')
            cchFirst--;
        if (cchFirst && Length && Second[0] != L'\\')
            Name->Buffer[cchFirst++] = L'\\';
        if (Length)
            RtlCopyMemory(Name->Buffer + cchFirst, Second, Length * sizeof(WCHAR));
        Name->Length = cchFirst + Length;
        Name->Buffer[Name->Length] = 0;
        PwFindStart(Name);
    }
    if (Info)
        ExFreePoolWithTag(Info, PG_TAG);
    return Name->Buffer != NULL;
}

static
BOOLEAN
PwNameOfEvent(
    _In_ PPAW_FILE_EVENT Event,
    _Out_ PPW_NAME Name)
{
    PFILE_OBJECT File = Event->FileObject;

    if (Event->bOpen)
        return PwMakeName(File, NULL, 0, Name);
    return PwMakeName(File->RelatedFileObject ? (PVOID)File->RelatedFileObject : (PVOID)File->DeviceObject,
                      File->FileName.Buffer, File->FileName.Length / sizeof(WCHAR), Name);
}

static
JUDGE_KIND
PwKind(
    _In_ PPW_NAME Name)
{
    return JudgeName(Name->Buffer, Name->Length);
}

/* The place of a name, with so many extensions taken off. 0 if there aren't that many */
static
ULONGLONG
PwPlace(
    _In_ PPW_NAME Name,
    _In_ ULONG Shorter)
{
    ULONG Length = Name->Length, Start;

    while (Shorter--)
    {
        if (!JudgeExtension(Name->Buffer, Length, &Start) || Start - 1 <= Name->Start)
            return 0;
        Length = Start - 1;
    }
    return PwHash(Name->Buffer + Name->Start, Length - Name->Start);
}

static
ULONGLONG
PwFolder(
    _In_ PPW_NAME Name)
{
    ULONG Length = Name->Length;

    while (Length > Name->Start && Name->Buffer[Length - 1] != L'\\')
        Length--;
    return PwHash(Name->Buffer + Name->Start, Length - Name->Start);
}

/* LOOKING INTO FILES *********************************************************/

static
JUDGE_LOOKS
PwLookInto(
    _In_ PFILE_OBJECT FileObject)
{
    JUDGE_LOOKS Looks = LooksUnknown;
    PUCHAR Buffer;
    ULONG Read;

    C_ASSERT(JUDGE_HEAD >= PAGE_SIZE);
    Buffer = ExAllocatePoolWithTag(NonPagedPool, JUDGE_HEAD, PG_TAG);
    if (!Buffer)
        return LooksUnknown;
    if (NT_SUCCESS(PawReadFileObject(FileObject, 0, Buffer, JUDGE_HEAD, &Read)) && Read)
        Looks = JudgeHead(Buffer, Read);
    else
        Looks = LooksEmpty;
    ExFreePoolWithTag(Buffer, PG_TAG);
    return Looks;
}

/* LooksEmpty if there is no such file */
static
JUDGE_LOOKS
PwLookAtName(
    _In_ PPW_NAME Name)
{
    JUDGE_LOOKS Looks = LooksEmpty;
    OBJECT_ATTRIBUTES Attributes;
    PFILE_OBJECT FileObject;
    IO_STATUS_BLOCK Iosb;
    UNICODE_STRING Text;
    HANDLE Handle;

    if (Name->Length >= 0x7FFF)
        return LooksEmpty;
    Text.Buffer = Name->Buffer;
    Text.Length = (USHORT)(Name->Length * sizeof(WCHAR));
    Text.MaximumLength = Text.Length;
    InitializeObjectAttributes(&Attributes, &Text, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&Handle, FILE_READ_DATA | SYNCHRONIZE, &Attributes, &Iosb, NULL, 0,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                                 FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0)))
    {
        return LooksEmpty;
    }
    if (NT_SUCCESS(ObReferenceObjectByHandle(Handle, FILE_READ_DATA, *IoFileObjectType, KernelMode,
                                             (PVOID*)&FileObject, NULL)))
    {
        Looks = PwLookInto(FileObject);
        ObDereferenceObject(FileObject);
    }
    ZwClose(Handle);
    return Looks;
}

static
BOOLEAN
PwIsGood(
    _In_ JUDGE_LOOKS Looks)
{
    return Looks == LooksKnown || Looks == LooksUnknown;
}

/* THE TWO LISTS **************************************************************/

static
PPW_SPOT
PwFindSpot(
    _In_ PPW_SPOT List,
    _In_ ULONGLONG Place)
{
    ULONGLONG Now = PwNow();
    ULONG i;

    if (!Place)
        return NULL;
    for (i = 0; i < SPOT_WAYS; i++)
    {
        PPW_SPOT Spot = &List[((ULONG)(Place >> 20) + i) & (MAX_SPOTS - 1)];
        if (Spot->Time && Spot->Place == Place && Now - Spot->Time < REMEMBER_SECONDS * SECOND)
            return Spot;
    }
    return NULL;
}

static
PPW_SPOT
PwNewSpot(
    _In_ PPW_SPOT List,
    _In_ ULONGLONG Place)
{
    PPW_SPOT Spot = PwFindSpot(List, Place);
    ULONG i;

    if (!Spot)
    {
        /* The oldest makes room */
        Spot = &List[(ULONG)(Place >> 20) & (MAX_SPOTS - 1)];
        for (i = 1; i < SPOT_WAYS; i++)
        {
            PPW_SPOT Other = &List[((ULONG)(Place >> 20) + i) & (MAX_SPOTS - 1)];
            if (Other->Time < Spot->Time)
                Spot = Other;
        }
        RtlZeroMemory(Spot, sizeof(*Spot));
        Spot->Place = Place;
    }
    Spot->Time = PwNow();
    return Spot;
}

/* PROGRAMS *******************************************************************/

/* Who is doing this? With the lock held only the number may be used. */
static
ULONGLONG
PwCurrentProgram(
    _Out_writes_(PAWGUARD_MAX_PATH) PWCHAR Path)
{
    RtlZeroMemory(Path, PAWGUARD_MAX_PATH * sizeof(WCHAR));
    PgGetProcessPath(PsGetCurrentProcess(), Path);
    return Path[0] ? PwHash(Path, (ULONG)wcslen(Path)) : (ULONG_PTR)PsGetCurrentProcessId();
}

static
PPW_PROGRAM
PwFindProgram(
    _In_ ULONGLONG Hash,
    _In_ BOOLEAN bMake)
{
    PPW_PROGRAM Oldest = NULL;
    ULONG i;

    for (i = 0; i < MAX_PROGRAMS; i++)
    {
        PPW_PROGRAM Program = &PwPrograms[i];
        if (Program->Hash == Hash)
            return Program;
        /* One that the user has allowed stays, else the question comes again */
        if (!Oldest || max(Program->LastTime, Program->MineUntil) < max(Oldest->LastTime, Oldest->MineUntil))
            Oldest = Program;
    }
    if (!bMake)
        return NULL;
    RtlZeroMemory(Oldest, sizeof(*Oldest));
    Oldest->Hash = Hash;
    Oldest->LastTime = PwNow();
    return Oldest;
}

static
VOID
PwAddProcess(
    _Inout_ PULONG Count,
    _Inout_updates_(PAWGUARD_MAX_HELD_IDS) PW_PROCESS *List)
{
    PW_PROCESS Me = { HandleToUlong(PsGetCurrentProcessId()), PsGetProcessCreateTimeQuadPart(PsGetCurrentProcess()) };
    ULONG i;

    for (i = 0; i < *Count; i++)
    {
        if (List[i].Id == Me.Id && List[i].Time == Me.Time)
            return;
    }
    if (*Count == PAWGUARD_MAX_HELD_IDS)
        RtlMoveMemory(List, List + 1, --*Count * sizeof(*List));
    List[(*Count)++] = Me;
}

static
PPW_HELD
PwFindHeld(
    _In_ ULONGLONG Program)
{
    ULONG i;

    for (i = 0; i < MAX_HELD; i++)
    {
        if (PwHeld[i].State != HeldFree && PwHeld[i].Program == Program)
            return &PwHeld[i];
    }
    return NULL;
}

/* From now on it has to wait */
static
BOOLEAN
PwHold(
    _In_ PPW_PROGRAM Program,
    _In_z_ PCWSTR Path,
    _In_ PPW_NAME Document,
    _In_ ULONG Files)
{
    PPW_HELD Held = NULL;
    ULONG i;

    for (i = 0; i < MAX_HELD && !Held; i++)
    {
        if (PwHeld[i].State == HeldFree && PwHeld[i].Waiting == 0)
            Held = &PwHeld[i];
    }
    if (!Held)
        return FALSE;

    Held->State = HeldAsking;
    Held->bHandedOut = Held->bMine = FALSE;
    Held->Program = Program->Hash;
    Held->Deadline = PwNow() + ANSWER_SECONDS * SECOND;
    KeClearEvent(&Held->Answered);
    RtlZeroMemory(&Held->Out, sizeof(Held->Out));
    Held->Out.Id = ++PwNextId;
    Held->Out.Files = Files;
    Held->Out.ProcessCount = Program->ProcessCount;
    for (i = 0; i < Program->ProcessCount; i++)
    {
        Held->Out.Processes[i].Id = Program->Processes[i].Id;
        Held->Out.Processes[i].Time = Program->Processes[i].Time;
    }
    RtlCopyMemory(Held->Out.Path, Path, sizeof(Held->Out.Path));
    if (Document->Length < PAWGUARD_MAX_PATH)
        RtlCopyMemory(Held->Out.Document, Document->Buffer, Document->Length * sizeof(WCHAR));
    InterlockedIncrement(&PwHeldCount);
    return TRUE;
}

/* One more document turned into noise */
static
VOID
PwStrike(
    _In_ ULONGLONG Document,
    _In_ BOOLEAN bWeak,
    _In_z_ PCWSTR Path,
    _In_ ULONGLONG Hash,
    _In_ PPW_NAME Name)
{
    PPW_PROGRAM Program;
    ULONGLONG Now = PwNow();
    ULONG i, Fast = 0, Slow = 0;
    BOOLEAN bNew = FALSE;

    ExAcquireFastMutex(&PwLock);
    Program = PwFindProgram(Hash, TRUE);
    Program->LastTime = Now;
    PwAddProcess(&Program->ProcessCount, Program->Processes);
    if (Now >= Program->MineUntil && !PwFindHeld(Hash))
    {
        /* The same one twice counts once, unless the first time was long ago */
        for (i = 0; i < MAX_STRIKES; i++)
        {
            if ((Program->Strikes[i].Document == Document && Now - Program->Strikes[i].Time < SLOW_SECONDS * SECOND) ||
                (bWeak && Program->Weak[i].Document == Document && Now - Program->Weak[i].Time < SLOW_SECONDS * SECOND))
            {
                break;
            }
        }
        if (i == MAX_STRIKES && !bWeak)
        {
            i = Program->Next++ % MAX_STRIKES;
            Program->Strikes[i].Document = Document;
            Program->Strikes[i].Time = Now;
            InterlockedIncrement(&PwStrikes);
        }
        else if (i == MAX_STRIKES)
        {
            i = Program->NextWeak++ % MAX_STRIKES;
            Program->Weak[i].Document = Document;
            Program->Weak[i].Time = Now;
            InterlockedIncrement(&PwStrikes);
        }

        for (i = 0; i < MAX_STRIKES; i++)
        {
            ULONGLONG Time = bWeak ? Program->Weak[i].Time : Program->Strikes[i].Time;
            if (Time && Now - Time < FAST_SECONDS * SECOND)
                Fast++;
            if (Time && Now - Time < SLOW_SECONDS * SECOND)
                Slow++;
        }
        if (bWeak ? Fast >= MANY_WEAK : Fast >= MANY_FAST || Slow >= MANY_SLOW)
            bNew = PwHold(Program, Path, Name, max(Fast, Slow));
    }
    ExReleaseFastMutex(&PwLock);

    DPRINT("%S: document into noise%s: %S (%lu, %lu)\n", Path, bWeak ? ", maybe" : "", Name->Buffer, Fast, Slow);
    if (bNew)
    {
        DPRINT1("%S scrambles documents, held. The last one was %S\n", Path, Name->Buffer);
        KeReleaseSemaphore(&PwWork, IO_NO_INCREMENT, 1, FALSE);
    }
}

/* If the current program is held, this waits for the answer */
static
NTSTATUS
PwWaitIfHeld(VOID)
{
    NTSTATUS Status = STATUS_SUCCESS;
    LARGE_INTEGER Timeout;
    ULONGLONG Hash, Now;
    PPW_HELD Held;
    PWCHAR Path;
    ULONG i;

    if (PwHeldCount == 0)
        return STATUS_SUCCESS;
    Path = ExAllocatePoolWithTag(PagedPool, PAWGUARD_MAX_PATH * sizeof(WCHAR), PG_TAG);
    if (!Path)
        return STATUS_INSUFFICIENT_RESOURCES;
    Hash = PwCurrentProgram(Path);
    ExFreePoolWithTag(Path, PG_TAG);

    ExAcquireFastMutex(&PwLock);
    Held = PwFindHeld(Hash);
    if (Held)
    {
        PW_PROCESS List[PAWGUARD_MAX_HELD_IDS];

        /* So that the checker knows about all who take part */
        for (i = 0; i < Held->Out.ProcessCount; i++)
        {
            List[i].Id = Held->Out.Processes[i].Id;
            List[i].Time = Held->Out.Processes[i].Time;
        }
        PwAddProcess(&Held->Out.ProcessCount, List);
        for (i = 0; i < Held->Out.ProcessCount; i++)
        {
            Held->Out.Processes[i].Id = List[i].Id;
            Held->Out.Processes[i].Time = List[i].Time;
        }

        Now = PwNow();
        if (Held->State == HeldStopped || Now >= Held->Deadline)
        {
            Status = STATUS_ACCESS_DENIED;
        }
        else
        {
            Held->Waiting++;
            Timeout.QuadPart = -(LONGLONG)(Held->Deadline - Now);
            ExReleaseFastMutex(&PwLock);

            /* UserMode: whoever wants to close the program must be able to */
            Status = KeWaitForSingleObject(&Held->Answered, UserRequest, UserMode, FALSE, &Timeout);

            ExAcquireFastMutex(&PwLock);
            Held->Waiting--;
            Status = Status == STATUS_SUCCESS && Held->bMine ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
        }
    }
    ExReleaseFastMutex(&PwLock);
    return Status;
}

/* WHAT HAPPENED **************************************************************/

/*
 * Is what this program does now the other half of what happened there? Somebody who tidies up deletes documents beside
 * the locked copies that another program made long ago, and didn't scramble anything.
 */
static
BOOLEAN
PwBelongs(
    _In_ PPW_SPOT Spot,
    _In_ ULONGLONG Program)
{
    return Spot->Program == Program || PwNow() - Spot->Time < OTHER_PAIR_SECONDS * SECOND;
}

/* A good document is here, and may not be for much longer */
static
VOID
PwGoodHere(
    _In_ PPW_NAME Name,
    _In_ BOOLEAN bGone)
{
    ULONGLONG Whole = PwPlace(Name, 0), Shorter = bGone ? PwPlace(Name, 1) : 0, Hash = 0;
    PPW_SPOT Spot, Weak = NULL;
    BOOLEAN bStrike = FALSE;
    PWCHAR Path = NULL;
    ULONG i;

    if (bGone)
    {
        Path = ExAllocatePoolWithTag(PagedPool, PAWGUARD_MAX_PATH * sizeof(WCHAR), PG_TAG);
        if (Path)
            Hash = PwCurrentProgram(Path);
    }

    ExAcquireFastMutex(&PwLock);
    Spot = PwNewSpot(PwGood, Whole);
    Spot->Document = Whole;
    Spot->Program = Hash;
    Spot->bGone = bGone;
    if (Shorter)
    {
        Spot = PwNewSpot(PwGood, Shorter);
        Spot->Document = Whole;
        Spot->Program = Hash;
        Spot->bGone = TRUE;
    }

    /* The noise may have come first: "a.doc.locked" is written, then "a.doc" is deleted */
    if (bGone && Path)
    {
        ULONGLONG Folder = PwFolder(Name), Now = PwNow();

        Spot = PwFindSpot(PwNoise, Whole);
        if (!Spot)
            Spot = PwFindSpot(PwNoise, Shorter);
        if (Spot && !Spot->bWhole)
        {
            bStrike = PwBelongs(Spot, Hash);
        }
        else for (i = 0; i < MAX_SPOTS && Now - PwLastNoise < WEAK_PAIR_SECONDS * SECOND; i++)
        {
            Spot = &PwNoise[i];
            if (Spot->Time && Spot->bWhole && !Spot->bUsed && Spot->Folder == Folder && Spot->Program == Hash &&
                Now - Spot->Time < WEAK_PAIR_SECONDS * SECOND)
            {
                Spot->bUsed = TRUE;
                Weak = Spot;
                break;
            }
        }
    }
    ExReleaseFastMutex(&PwLock);

    if (bStrike || Weak)
        PwStrike(Whole, !bStrike, Path, Hash, Name);
    if (Path)
        ExFreePoolWithTag(Path, PG_TAG);
}

/* Noise is here. Was there a document? */
static
VOID
PwNoiseHere(
    _In_ PPW_NAME Name)
{
    ULONGLONG Hash, Places[4], Document = 0;
    PPW_SPOT Spot;
    PWCHAR Path;
    ULONG i;

    Path = ExAllocatePoolWithTag(PagedPool, PAWGUARD_MAX_PATH * sizeof(WCHAR), PG_TAG);
    if (!Path)
        return;
    Hash = PwCurrentProgram(Path);
    for (i = 0; i < RTL_NUMBER_OF(Places); i++)
        Places[i] = PwPlace(Name, i);

    ExAcquireFastMutex(&PwLock);
    for (i = 0; i < RTL_NUMBER_OF(Places) && !Document; i++)
    {
        Spot = PwFindSpot(PwGood, Places[i]);
        if (Spot && (Spot->bGone ? PwBelongs(Spot, Hash) : i == 0))
            Document = Spot->Document;
    }
    if (!Document)
    {
        PwLastNoise = PwNow();
        for (i = 0; i < RTL_NUMBER_OF(Places); i++)
        {
            if (!Places[i])
                continue;
            Spot = PwNewSpot(PwNoise, Places[i]);
            Spot->bWhole = i == 0;
            Spot->bUsed = FALSE;
            Spot->Folder = PwFolder(Name);
            Spot->Program = Hash;
        }
    }
    ExReleaseFastMutex(&PwLock);

    if (Document)
        PwStrike(Document, FALSE, Path, Hash, Name);
    ExFreePoolWithTag(Path, PG_TAG);
}

/* OPEN FILES *****************************************************************/

static
PLIST_ENTRY
PwBucket(
    _In_ PFILE_OBJECT FileObject)
{
    return &PwOpen[((ULONG_PTR)FileObject >> 5) % OPEN_BUCKETS];
}

static
PPW_OPEN
PwFindOpen(
    _In_ PFILE_OBJECT FileObject)
{
    PLIST_ENTRY Bucket = PwBucket(FileObject), Entry;

    for (Entry = Bucket->Flink; Entry != Bucket; Entry = Entry->Flink)
    {
        PPW_OPEN Open = CONTAINING_RECORD(Entry, PW_OPEN, Link);
        if (Open->FileObject == FileObject)
            return Open;
    }
    return NULL;
}

static
VOID
PwRemember(
    _In_ PFILE_OBJECT FileObject)
{
    PPW_OPEN Open;

    if (PwOpenCount >= MAX_OPEN)
        return;
    Open = ExAllocatePoolWithTag(PagedPool, sizeof(*Open), PG_TAG);
    if (!Open)
        return;
    Open->FileObject = FileObject;
    Open->bNoise = FALSE;

    ExAcquireFastMutex(&PwLock);
    if (PwFindOpen(FileObject))
    {
        ExReleaseFastMutex(&PwLock);
        ExFreePoolWithTag(Open, PG_TAG);
        return;
    }
    InsertHeadList(PwBucket(FileObject), &Open->Link);
    InterlockedIncrement(&PwOpenCount);
    ExReleaseFastMutex(&PwLock);
}

/* Returns what was known about it: 0 = nothing, 1 = remembered, 2 = and known as noise */
static
ULONG
PwLookUp(
    _In_ PFILE_OBJECT FileObject,
    _In_ BOOLEAN bSetNoise,
    _In_ BOOLEAN bForget)
{
    PPW_OPEN Open;
    ULONG Known = 0;

    if (PwOpenCount == 0)
        return 0;
    ExAcquireFastMutex(&PwLock);
    Open = PwFindOpen(FileObject);
    if (Open)
    {
        Known = Open->bNoise ? 2 : 1;
        if (bSetNoise)
            Open->bNoise = TRUE;
        if (bForget)
        {
            RemoveEntryList(&Open->Link);
            InterlockedDecrement(&PwOpenCount);
        }
    }
    ExReleaseFastMutex(&PwLock);
    if (Open && bForget)
        ExFreePoolWithTag(Open, PG_TAG);
    return Known;
}

/* WATCHING *******************************************************************/

/* What a program is about to write. It can change or take away the memory meanwhile, so this looks at a copy. */
static
JUDGE_LOOKS
PwJudge(
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length,
    _In_ BOOLEAN bStart,
    _Out_ PBOOLEAN bReadable)
{
    JUDGE_LOOKS Looks = LooksUnknown;
    PUCHAR Copy;

    *bReadable = FALSE;
    Copy = ExAllocatePoolWithTag(PagedPool, Length, PG_TAG);
    if (!Copy)
        return LooksUnknown;
    _SEH2_TRY
    {
        RtlCopyMemory(Copy, Data, Length);
        Looks = JudgeData(Copy, Length, bStart);
        *bReadable = JudgeReadable(Copy, Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Looks = LooksEmpty;         /* the write fails anyway */
    }
    _SEH2_END;
    ExFreePoolWithTag(Copy, PG_TAG);
    return Looks;
}

static
NTSTATUS
PwWriting(
    _In_ PPAW_FILE_EVENT Event)
{
    PFILE_OBJECT File = Event->FileObject;
    JUDGE_KIND Kind = JudgeName(File->FileName.Buffer, File->FileName.Length / sizeof(WCHAR));
    ULONG Length = min(Event->Length, JUDGE_LOOK), Known;
    BOOLEAN bStart = Event->Offset.QuadPart == 0, bReadable = FALSE;
    JUDGE_LOOKS Looks;
    NTSTATUS Status;
    PW_NAME Name;

    /* Most writes end here */
    if (Kind == KindOther && !bStart && Event->Offset.QuadPart >= 0)
    {
        /* Right behind a short beginning, such as somebody's mark: if this is noise, look at all of it when it's closed */
        if (Event->Offset.QuadPart < JUDGE_LOOK && Length >= JUDGE_ENOUGH && Event->Data &&
            PwOpenCount < MAX_OPEN && PwJudge(Event->Data, Length, FALSE, &bReadable) == LooksScrambled)
        {
            PwRemember(File);
        }
        return STATUS_SUCCESS;
    }

    if (Kind != KindOther)
    {
        Status = PwWaitIfHeld();
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Known = PwLookUp(File, FALSE, FALSE);
    if (Known == 2)
        return STATUS_SUCCESS;

    if (Kind != KindOther && Known == 0)
    {
        /* The first time: is there something to lose? */
        PwRemember(File);
        if (PwIsGood(PwLookInto(File)) && PwMakeName(File, NULL, 0, &Name))
        {
            PwGoodHere(&Name, FALSE);
            PwFreeName(&Name);
        }
    }

    /* The beginning gives it away. In a text every part does. */
    if (!Event->Data || Length == 0 || (!bStart && Kind != KindText))
    {
        if (Kind == KindOther && Known == 0)
            PwRemember(File);       /* look when it's closed */
        return STATUS_SUCCESS;
    }

    Looks = PwJudge(Event->Data, Length, bStart, &bReadable);
    if (Looks == LooksScrambled)
    {
        if (Known == 0 && Kind == KindOther)
            PwRemember(File);
        PwLookUp(File, TRUE, FALSE);
        if (PwMakeName(File, NULL, 0, &Name))
        {
            PwNoiseHere(&Name);
            PwFreeName(&Name);
        }
        /* If that was one too many, this write is the first that has to wait */
        return PwWaitIfHeld();
    }
    if (Kind == KindOther && Known == 0 && Looks == LooksUnknown && Length < JUDGE_LOOK && !bReadable)
        PwRemember(File);
    return STATUS_SUCCESS;
}

/* A document is about to be emptied, cut off or deleted */
static
NTSTATUS
PwLosing(
    _In_ PPAW_FILE_EVENT Event)
{
    PFILE_OBJECT File = Event->FileObject;
    JUDGE_KIND Kind = JudgeName(File->FileName.Buffer, File->FileName.Length / sizeof(WCHAR));
    JUDGE_LOOKS Looks;
    NTSTATUS Status;
    PW_NAME Name;

    /* Not open yet: it could still be a pipe that only sounds like a document */
    if (!Event->bOpen)
    {
        ULONG Type = File->DeviceObject->DeviceType;

        if (Type != FILE_DEVICE_DISK && Type != FILE_DEVICE_VIRTUAL_DISK && Type != FILE_DEVICE_DISK_FILE_SYSTEM &&
            Type != FILE_DEVICE_NETWORK_FILE_SYSTEM)
        {
            return STATUS_SUCCESS;
        }
    }

    /* A file that is called by its number can't be told by its name. Those are rare. */
    if (Kind == KindOther && !(File->FileName.Length == 8 && Event->bOpen))
        return STATUS_SUCCESS;
    if (Event->Act == PawFileCutting && Event->Offset.QuadPart >= JUDGE_HEAD)
        return STATUS_SUCCESS;
    Status = PwWaitIfHeld();
    if (!NT_SUCCESS(Status))
        return Status;

    if (!PwNameOfEvent(Event, &Name))
        return STATUS_SUCCESS;
    if (PwKind(&Name) != KindOther)
    {
        Looks = Event->bOpen ? PwLookInto(File) : PwLookAtName(&Name);
        if (PwIsGood(Looks))
        {
            PwGoodHere(&Name, Event->Act == PawFileDeleting);
            /* Too late for the noise, but the document can still be saved */
            Status = PwWaitIfHeld();
        }
    }
    PwFreeName(&Name);
    return Status;
}

static
BOOLEAN
PwNewName(
    _In_ PPAW_FILE_EVENT Event,
    _In_ PPW_NAME Old,
    _Out_ PPW_NAME New)
{
    PFILE_RENAME_INFORMATION Info;
    ULONG Length = 0, Folder;
    BOOLEAN bOk = FALSE;
    PVOID Root = NULL;

    New->Buffer = NULL;
    if (Event->Length < FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) || Event->Length > 0x11000)
        return FALSE;
    Info = ExAllocatePoolWithTag(PagedPool, Event->Length + sizeof(FILE_RENAME_INFORMATION), PG_TAG);
    if (!Info)
        return FALSE;
    _SEH2_TRY
    {
        RtlCopyMemory(Info, Event->Data, Event->Length);
        Length = Info->FileNameLength;
        bOk = Length >= sizeof(WCHAR) && Length <= Event->Length - FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        bOk = FALSE;
    }
    _SEH2_END;
    Length /= sizeof(WCHAR);

    if (bOk && Info->RootDirectory)
    {
        bOk = NT_SUCCESS(ObReferenceObjectByHandle(Info->RootDirectory, 0, *IoFileObjectType, UserMode, &Root, NULL));
        if (bOk)
        {
            bOk = PwMakeName(Root, Info->FileName, Length, New);
            ObDereferenceObject(Root);
        }
    }
    else if (bOk && Info->FileName[0] == L'\\')
    {
        bOk = PwMakeName(NULL, Info->FileName, Length, New);
    }
    else if (bOk)
    {
        /* Only a name: it stays in its folder */
        for (Folder = Old->Length; Folder && Old->Buffer[Folder - 1] != L'\\'; Folder--);
        New->Buffer = ExAllocatePoolWithTag(PagedPool, (Folder + Length + 1) * sizeof(WCHAR), PG_TAG);
        bOk = New->Buffer != NULL;
        if (bOk)
        {
            RtlCopyMemory(New->Buffer, Old->Buffer, Folder * sizeof(WCHAR));
            RtlCopyMemory(New->Buffer + Folder, Info->FileName, Length * sizeof(WCHAR));
            New->Length = Folder + Length;
            New->Buffer[New->Length] = 0;
            PwFindStart(New);
        }
    }
    ExFreePoolWithTag(Info, PG_TAG);
    return bOk;
}

static
NTSTATUS
PwRenaming(
    _In_ PPAW_FILE_EVENT Event)
{
    PFILE_OBJECT File = Event->FileObject;
    NTSTATUS Status = STATUS_SUCCESS;
    BOOLEAN bOldDoc, bNewDoc;
    PW_NAME Old, New;
    JUDGE_LOOKS Looks;

    if (!PwMakeName(File, NULL, 0, &Old))
        return STATUS_SUCCESS;
    if (PwNewName(Event, &Old, &New))
    {
        bOldDoc = PwKind(&Old) != KindOther;
        bNewDoc = PwKind(&New) != KindOther;
        if (bOldDoc || bNewDoc)
            Status = PwWaitIfHeld();
        if (NT_SUCCESS(Status) && !(bOldDoc && bNewDoc && PwPlace(&Old, 0) == PwPlace(&New, 0)))
        {
            Looks = PwLookInto(File);
            if (Looks == LooksScrambled)
            {
                /* Over a good document? */
                if (bNewDoc && PwIsGood(PwLookAtName(&New)))
                    PwGoodHere(&New, FALSE);
                PwNoiseHere(&New);
                Status = PwWaitIfHeld();
            }
            else if (bOldDoc && !bNewDoc && PwIsGood(Looks))
            {
                ULONGLONG Document = PwPlace(&Old, 0), Place = PwPlace(&New, 0);
                PPW_SPOT Spot;

                /* It loses its name first, and maybe its content later */
                PwGoodHere(&Old, TRUE);
                ExAcquireFastMutex(&PwLock);
                Spot = PwNewSpot(PwGood, Place);
                Spot->Document = Document;
                Spot->bGone = FALSE;
                ExReleaseFastMutex(&PwLock);
            }
        }
        PwFreeName(&New);
    }
    PwFreeName(&Old);
    return Status;
}

static
NTSTATUS
PwMapping(
    _In_ PPAW_FILE_EVENT Event)
{
    PFILE_OBJECT File = Event->FileObject;
    NTSTATUS Status;
    PW_NAME Name;

    if (JudgeName(File->FileName.Buffer, File->FileName.Length / sizeof(WCHAR)) == KindOther)
        return STATUS_SUCCESS;
    Status = PwWaitIfHeld();
    if (!NT_SUCCESS(Status))
        return Status;
    PwRemember(File);
    if (PwIsGood(PwLookInto(File)) && PwMakeName(File, NULL, 0, &Name))
    {
        PwGoodHere(&Name, FALSE);
        PwFreeName(&Name);
    }
    return STATUS_SUCCESS;
}

/* Somebody has finished writing. What is in the file now? */
static
VOID
PwFinished(
    _In_ PPAW_FILE_EVENT Event)
{
    PFILE_OBJECT File = Event->FileObject;
    JUDGE_LOOKS Looks;
    PW_NAME Name;

    if (Event->Act == PawFileClosing)
    {
        if (PwLookUp(File, FALSE, TRUE) != 1)
            return;
    }
    else if (JudgeName(File->FileName.Buffer, File->FileName.Length / sizeof(WCHAR)) == KindOther)
    {
        return;
    }
    if (!PwMakeName(File, NULL, 0, &Name))
        return;
    /* After its last handle the file can't be read this way any more, but by its name */
    Looks = Event->Act == PawFileClosing ? PwLookInto(File) : PwLookAtName(&Name);
    if (Looks == LooksScrambled)
        PwNoiseHere(&Name);
    PwFreeName(&Name);
}

static
NTSTATUS
NTAPI
PwFileWatch(
    _In_ PPAW_FILE_EVENT Event)
{
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    /* Closing has to go on even if the watch has ended, to forget what was remembered */
    if (PwListeners == 0)
    {
        if (Event->Act == PawFileClosing)
            PwLookUp(Event->FileObject, FALSE, TRUE);
        return STATUS_SUCCESS;
    }
    if (PgIsChecker())
        return STATUS_SUCCESS;

    switch (Event->Act)
    {
        case PawFileWriting:
            Status = PwWriting(Event);
            break;
        case PawFileReplacing:
        case PawFileDeleting:
        case PawFileCutting:
            Status = PwLosing(Event);
            break;
        case PawFileRenaming:
            Status = PwRenaming(Event);
            break;
        case PawFileMapping:
            Status = PwMapping(Event);
            break;
        case PawFileUnmapped:
        case PawFileClosing:
            PwFinished(Event);
            break;
    }
    return Status;
}

ULONG
PwCount(VOID)
{
    return PwStrikes;
}

/* THE CHECKER'S SIDE *********************************************************/

/* The first call on a handle signs it up, closing it signs it off */
NTSTATUS
PwNextHeld(
    _In_ PFILE_OBJECT Handle,
    _Out_ PPAWGUARD_HELD Held,
    _Out_ PULONG_PTR Information)
{
    LARGE_INTEGER Timeout;
    NTSTATUS Status;
    ULONG i;

    if (!PwGood)
        return STATUS_INSUFFICIENT_RESOURCES;
    ExAcquireFastMutex(&PwLock);
    if (Handle->FsContext2 == NULL)
    {
        Handle->FsContext2 = &PwWork;
        InterlockedIncrement(&PwListeners);
    }
    ExReleaseFastMutex(&PwLock);

    Timeout.QuadPart = -(LONGLONG)SECOND;
    Status = KeWaitForSingleObject(&PwWork, UserRequest, UserMode, FALSE, &Timeout);
    if (Status != STATUS_SUCCESS)
        return Status == STATUS_TIMEOUT ? STATUS_SUCCESS : Status;

    ExAcquireFastMutex(&PwLock);
    for (i = 0; i < MAX_HELD; i++)
    {
        if (PwHeld[i].State == HeldAsking && !PwHeld[i].bHandedOut)
        {
            PwHeld[i].bHandedOut = TRUE;
            *Held = PwHeld[i].Out;
            *Information = sizeof(*Held);
            break;
        }
    }
    ExReleaseFastMutex(&PwLock);
    return STATUS_SUCCESS;
}

/* Called with the lock held */
static
VOID
PwRelease(
    _Inout_ PPW_HELD Held,
    _In_ BOOLEAN bMine)
{
    PPW_PROGRAM Program = PwFindProgram(Held->Program, TRUE);

    /* Start counting from zero */
    RtlZeroMemory(Program->Strikes, sizeof(Program->Strikes));
    RtlZeroMemory(Program->Weak, sizeof(Program->Weak));
    Program->ProcessCount = 0;
    Program->MineUntil = bMine ? PwNow() + MINE_SECONDS * SECOND : 0;
    Held->bMine = bMine;
    Held->State = HeldFree;
    InterlockedDecrement(&PwHeldCount);
    KeSetEvent(&Held->Answered, IO_NO_INCREMENT, FALSE);
}

NTSTATUS
PwAnswerHeld(
    _In_ PPAWGUARD_ANSWER Answer)
{
    NTSTATUS Status = STATUS_NOT_FOUND;
    ULONG i;

    ExAcquireFastMutex(&PwLock);
    for (i = 0; i < MAX_HELD; i++)
    {
        PPW_HELD Held = &PwHeld[i];

        if (Held->State == HeldFree || Held->Out.Id != Answer->Id)
            continue;
        Status = STATUS_SUCCESS;
        if (Answer->Verdict == PAWGUARD_HELD_MINE)
        {
            PwRelease(Held, TRUE);
        }
        else if (Answer->Verdict == PAWGUARD_HELD_STOP)
        {
            Held->State = HeldStopped;
            KeSetEvent(&Held->Answered, IO_NO_INCREMENT, FALSE);
        }
        else if (Answer->Verdict == PAWGUARD_HELD_DONE)
        {
            PwRelease(Held, FALSE);
        }
        else
        {
            Status = STATUS_INVALID_PARAMETER;
        }
        break;
    }
    ExReleaseFastMutex(&PwLock);
    return Status;
}

/* A broken guard must not lock anybody out: without a listener everybody may go on */
VOID
PwSignOff(
    _In_ PFILE_OBJECT Handle)
{
    ULONG i;

    ExAcquireFastMutex(&PwLock);
    if (Handle->FsContext2 == &PwWork)
    {
        Handle->FsContext2 = NULL;
        if (InterlockedDecrement(&PwListeners) == 0)
        {
            for (i = 0; i < MAX_HELD; i++)
            {
                if (PwHeld[i].State != HeldFree)
                    PwRelease(&PwHeld[i], TRUE);
            }
            RtlZeroMemory(PwPrograms, MAX_PROGRAMS * sizeof(*PwPrograms));
            RtlZeroMemory(PwGood, MAX_SPOTS * sizeof(*PwGood));
            RtlZeroMemory(PwNoise, MAX_SPOTS * sizeof(*PwNoise));
        }
    }
    ExReleaseFastMutex(&PwLock);
}

CODE_SEG("INIT")
VOID
PwInit(VOID)
{
    NTSTATUS Status;
    ULONG i;

    ExInitializeFastMutex(&PwLock);
    KeInitializeSemaphore(&PwWork, 0, MAXLONG);
    for (i = 0; i < OPEN_BUCKETS; i++)
        InitializeListHead(&PwOpen[i]);
    for (i = 0; i < MAX_HELD; i++)
        KeInitializeEvent(&PwHeld[i].Answered, NotificationEvent, FALSE);

    PwGood = ExAllocatePoolWithTag(PagedPool, MAX_SPOTS * sizeof(*PwGood), PG_TAG);
    PwNoise = ExAllocatePoolWithTag(PagedPool, MAX_SPOTS * sizeof(*PwNoise), PG_TAG);
    PwPrograms = ExAllocatePoolWithTag(PagedPool, MAX_PROGRAMS * sizeof(*PwPrograms), PG_TAG);
    Status = PwGood && PwNoise && PwPrograms ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(PwGood, MAX_SPOTS * sizeof(*PwGood));
        RtlZeroMemory(PwNoise, MAX_SPOTS * sizeof(*PwNoise));
        RtlZeroMemory(PwPrograms, MAX_PROGRAMS * sizeof(*PwPrograms));
        Status = PawSetFileWatch(PwFileWatch);
    }
    if (!NT_SUCCESS(Status))
    {
        /* The rest of the guard works without it */
        DPRINT1("No watch for ransomware, status 0x%08lx\n", Status);
        if (PwGood) ExFreePoolWithTag(PwGood, PG_TAG);
        if (PwNoise) ExFreePoolWithTag(PwNoise, PG_TAG);
        if (PwPrograms) ExFreePoolWithTag(PwPrograms, PG_TAG);
        PwGood = PwNoise = NULL;
        PwPrograms = NULL;
    }
}
