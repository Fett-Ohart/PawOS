/*
 * PROJECT:     PawOS Disk Defragmenter
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Finds out where files lie, puts them back in one piece on hard drives, cleans up SSDs
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Every block in the picture comes from the file system's own answers, before and after each move.
 */

#define WIN32_NO_STATUS
#include "engine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <winreg.h>
#include <strsafe.h>
#include <shlwapi.h>
#include <ntddstor.h>
#define NTOS_MODE_USER
#include <ndk/iofuncs.h>
#include <ndk/rtlfuncs.h>
#include <btrfsioctl.h>
#include <reactos/drivers/fastfat/fattrim.h>

#define MB (1024ULL * 1024)

#define MOVE_UNIT       (16 * MB)   /* per request, so that stopping and the picture don't have to wait */
#define COMMIT_EVERY    (256 * MB)
#define PIECE_IS_FINE   (64 * MB)   /* pieces this big don't slow a hard drive down */
#define ONE_DAY         (24ULL * 60 * 60 * 10000000)

#define KEY_LAST L"SOFTWARE\\PawOS\\Defragmenter"

/* Room that belongs together. Btrfs: a chunk. FAT: the whole volume. */
typedef struct
{
    uint64_t Address, Length;       /* in the numbers of the file system */
    uint64_t Place;                 /* on the drive, for the picture */
    uint64_t Mirror;                /* the second copy, or -1 */
    ULONG Spread;                   /* lies on so many drives at once */
    BOOL Files;                     /* files may move here */
} AREA;

typedef struct { uint64_t Address, Length; ULONG Area; } GAP;

#define EXT_SHARED  1
#define EXT_AGAIN   2               /* the same room as an earlier one */
#define EXT_JOINED  4               /* a move may not start here */

typedef struct
{
    uint64_t Offset, Bytes;         /* in the file */
    uint64_t Address, Room;         /* on the disk */
    ULONG Flags;
} EXTENT;

typedef struct
{
    ULONG Parent;                   /* folder */
    ULONG Count;
    EXTENT *Extents;
    uint64_t Room;
    ULONG Pieces;
    BOOLEAN Broken, Fixed;
    PWSTR Name;
} ENTRY;

typedef struct { ULONG Parent; PWSTR Name; } FOLDER;

typedef struct _ENGINE
{
    HANDLE Volume;
    uint64_t Span;                  /* size of the picture in bytes */
    AREA *Areas;   ULONG AreaCount, AreaMax;
    GAP *Gaps;     ULONG GapCount, GapMax;
    ENTRY *Files;  ULONG FileCount, FileMax;
    FOLDER *Folders; ULONG FolderCount, FolderMax;
    uint64_t DevBase[64], DevId[64]; ULONG DevCount;
    BOOL ReadOnly;                  /* the whole drive */
    ULONG Cluster;                  /* FAT */
    uint64_t SinceCommit;
    DWORD LastNotify;
    void *Buffer;
} ENGINE;

#define BUFFER_SIZE (1024 * 1024)

/* Small helpers *************************************************************/

static BOOL
Grow(void *Array, ULONG *Max, ULONG Need, size_t Size)
{
    void **Pointer = Array, *New;
    ULONG NewMax = *Max ? *Max : 64;

    if (Need <= *Max)
        return TRUE;
    while (NewMax < Need)
        NewMax *= 2;
    New = realloc(*Pointer, NewMax * Size);
    if (!New)
        return FALSE;
    *Pointer = New;
    *Max = NewMax;
    return TRUE;
}

static BOOL
Ask(HANDLE Handle, DWORD Code, const void *In, DWORD InSize, void *Out, DWORD OutSize, DWORD *Got)
{
    DWORD Bytes = 0;
    BOOL Ok;

    /* The Btrfs driver's own requests are meant for a file system, but their numbers don't show it to DeviceIoControl */
    if (DEVICE_TYPE_FROM_CTL_CODE(Code) == FILE_DEVICE_UNKNOWN)
    {
        IO_STATUS_BLOCK Io = { { 0 } };
        NTSTATUS Status = NtFsControlFile(Handle, NULL, NULL, NULL, &Io, Code, (void *)In, InSize, Out, OutSize);

        if (Status == STATUS_PENDING)
        {
            WaitForSingleObject(Handle, INFINITE);
            Status = Io.Status;
        }
        Bytes = (DWORD)Io.Information;
        Ok = NT_SUCCESS(Status);
        if (!Ok)
            SetLastError(RtlNtStatusToDosError(Status));
    }
    else
        Ok = DeviceIoControl(Handle, Code, (void *)In, InSize, Out, OutSize, &Bytes, NULL);

    if (Got)
        *Got = Bytes;
    return Ok;
}

static void
TakePrivilege(PCWSTR Name)
{
    TOKEN_PRIVILEGES Privileges = { 1 };
    HANDLE Token;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
        return;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, Name, &Privileges.Privileges[0].Luid))
        AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL);
    CloseHandle(Token);
}

static void
Tell(DEFRAG *Job, BOOL Now)
{
    DWORD Tick = GetTickCount();

    if (!Now && Tick - Job->Engine->LastNotify < 120)
        return;
    Job->Engine->LastNotify = Tick;
    if (Job->Notify)
        Job->Notify(Job, Job->Context);
}

/* Waits while paused. TRUE if it's time to stop. */
static BOOL
Stopped(DEFRAG *Job)
{
    WaitForSingleObject(Job->GoOn, INFINITE);
    return Job->Stop != 0;
}

static void
SetPhase(DEFRAG *Job, PHASE Phase)
{
    EnterCriticalSection(&Job->Lock);
    Job->Phase = Phase;
    Job->Permille = 0;
    Job->File[0] = 0;
    Job->Writing = -1;
    LeaveCriticalSection(&Job->Lock);
    Tell(Job, TRUE);
}

/* About volumes *************************************************************/

static DRIVE_KIND
QueryDrive(HANDLE Drive, BOOL *CanTrim)
{
    STORAGE_PROPERTY_QUERY Query = { StorageDeviceTrimProperty, PropertyStandardQuery };
    DEVICE_TRIM_DESCRIPTOR Trim = { 0 };
    DEVICE_SEEK_PENALTY_DESCRIPTOR Seek = { 0 };
    DWORD Bytes;

    *CanTrim = Ask(Drive, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), &Trim, sizeof(Trim), &Bytes) &&
               Bytes >= sizeof(Trim) && Trim.TrimEnabled;

    Query.PropertyId = StorageDeviceSeekPenaltyProperty;
    if (Ask(Drive, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), &Seek, sizeof(Seek), &Bytes) && Bytes >= sizeof(Seek))
        return Seek.IncursSeekPenalty ? KIND_SPINS : KIND_SSD;

    /* Doesn't say. If it wants to know about free room, it's some kind of flash, or a drive of a virtual machine. */
    return *CanTrim ? KIND_SSD : KIND_UNKNOWN;
}

static DRIVE_KIND
QueryDriveNumber(ULONG Number, BOOL *CanTrim)
{
    WCHAR Path[64];
    HANDLE Drive;
    DRIVE_KIND Kind;

    *CanTrim = FALSE;
    StringCchPrintfW(Path, _countof(Path), L"\\\\.\\PhysicalDrive%lu", Number);
    Drive = CreateFileW(Path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Drive == INVALID_HANDLE_VALUE)
        return KIND_UNKNOWN;
    Kind = QueryDrive(Drive, CanTrim);
    CloseHandle(Drive);
    return Kind;
}

static HANDLE
OpenVolume(WCHAR Letter, DWORD Access)
{
    WCHAR Path[] = L"\\\\.\\X:";

    Path[4] = Letter;
    return CreateFileW(Path, Access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

/* Btrfs answers questions about itself on its root folder */
static HANDLE
OpenRoot(WCHAR Letter)
{
    WCHAR Path[] = L"\\\\.\\X:\\";

    Path[4] = Letter;
    return CreateFileW(Path, FILE_READ_ATTRIBUTES | FILE_TRAVERSE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
}

/* A team of drives counts as an SSD if any of them is one, and as unknown if any doesn't say */
static void
QueryBtrfsDrives(VOLUME_INFO *Info)
{
    HANDLE Root = OpenRoot(Info->Letter);
    btrfs_device *Devices = malloc(65536), *Device = Devices;
    BOOL Trim, First = TRUE;

    Info->Kind = KIND_UNKNOWN;
    if (Root != INVALID_HANDLE_VALUE && Devices && Ask(Root, FSCTL_BTRFS_GET_DEVICES, NULL, 0, Devices, 65536, NULL))
    {
        for (;;)
        {
            DRIVE_KIND Kind = Device->missing ? KIND_UNKNOWN : QueryDriveNumber(Device->device_number, &Trim);

            if (Device->missing)
                Trim = FALSE;
            if (First)
            {
                Info->Kind = Kind;
                Info->CanTrim = Trim;
            }
            else
            {
                if (Kind == KIND_UNKNOWN || Info->Kind == KIND_UNKNOWN)
                    Info->Kind = KIND_UNKNOWN;
                else if (Kind == KIND_SSD)
                    Info->Kind = KIND_SSD;
                Info->CanTrim = Info->CanTrim && Trim;
            }
            First = FALSE;
            if (!Device->next_entry)
                break;
            Device = (btrfs_device *)((BYTE *)Device + Device->next_entry);
        }
    }
    if (Root != INVALID_HANDLE_VALUE)
        CloseHandle(Root);
    free(Devices);
}

typedef struct { FILETIME When; uint64_t Mark; } LAST_RUN;

static void
LastRunName(WCHAR Letter, PWSTR Name, size_t Count)
{
    WCHAR Root[] = L"X:\\";
    DWORD Serial = 0;

    Root[0] = Letter;
    GetVolumeInformationW(Root, NULL, 0, &Serial, NULL, NULL, NULL, 0);
    StringCchPrintfW(Name, Count, L"%08lX", Serial);
}

static BOOL
ReadLastRun(WCHAR Letter, LAST_RUN *Last)
{
    WCHAR Name[16];
    DWORD Size = sizeof(*Last);

    LastRunName(Letter, Name, _countof(Name));
    ZeroMemory(Last, sizeof(*Last));
    return RegGetValueW(HKEY_LOCAL_MACHINE, KEY_LAST, Name, RRF_RT_REG_BINARY, NULL, Last, &Size) == ERROR_SUCCESS &&
           Size == sizeof(*Last);
}

static void
WriteLastRun(DEFRAG *Job, uint64_t Mark)
{
    LAST_RUN Last;
    WCHAR Name[16];
    HKEY Key;

    GetSystemTimeAsFileTime(&Last.When);
    Last.Mark = Mark;
    LastRunName(Job->Volume.Letter, Name, _countof(Name));
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, KEY_LAST, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(Key, Name, 0, REG_BINARY, (BYTE *)&Last, sizeof(Last));
        RegCloseKey(Key);
    }
    EnterCriticalSection(&Job->Lock);
    Job->Volume.LastRun = Last.When;
    LeaveCriticalSection(&Job->Lock);
}

BOOL
Volume_Query(WCHAR Letter, VOLUME_INFO *Info)
{
    WCHAR Root[] = L"X:\\";
    ULARGE_INTEGER Total, Free;
    LAST_RUN Last;
    HANDLE Volume;
    DWORD Flags;
    UINT Type;

    ZeroMemory(Info, sizeof(*Info));
    Info->Letter = Root[0] = towupper(Letter);
    Type = GetDriveTypeW(Root);
    if (Type != DRIVE_FIXED && Type != DRIVE_REMOVABLE)
        return FALSE;
    if (!GetVolumeInformationW(Root, Info->Label, _countof(Info->Label), NULL, NULL, &Flags, Info->FsName, _countof(Info->FsName)))
        return FALSE;
    if (GetDiskFreeSpaceExW(Root, NULL, &Total, &Free))
    {
        Info->Total = Total.QuadPart;
        Info->Free = Free.QuadPart;
    }
    Info->ReadOnly = (Flags & FILE_READ_ONLY_VOLUME) != 0;

    if (!lstrcmpiW(Info->FsName, L"Btrfs"))
        Info->Fs = FS_BTRFS;
    else if (!lstrcmpiW(Info->FsName, L"FAT32") || !lstrcmpiW(Info->FsName, L"FAT"))
        Info->Fs = FS_FAT;

    /* WinBtrfs can say NTFS to programs that insist on it, so ask */
    if (Info->Fs == FS_OTHER)
    {
        HANDLE Handle = OpenRoot(Info->Letter);
        BYTE Uuid[16];

        if (Handle != INVALID_HANDLE_VALUE)
        {
            if (Ask(Handle, FSCTL_BTRFS_GET_UUID, NULL, 0, Uuid, sizeof(Uuid), NULL))
            {
                Info->Fs = FS_BTRFS;
                StringCchCopyW(Info->FsName, _countof(Info->FsName), L"Btrfs");
            }
            CloseHandle(Handle);
        }
    }

    if (Info->Fs == FS_BTRFS)
        QueryBtrfsDrives(Info);
    else
    {
        STORAGE_DEVICE_NUMBER Number;

        Volume = OpenVolume(Info->Letter, 0);
        if (Volume != INVALID_HANDLE_VALUE)
        {
            if (Ask(Volume, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &Number, sizeof(Number), NULL))
                Info->Kind = QueryDriveNumber(Number.DeviceNumber, &Info->CanTrim);
            CloseHandle(Volume);
        }
    }

    ReadLastRun(Info->Letter, &Last);
    Info->LastRun = Last.When;
    return TRUE;
}

PCWSTR
Volume_WhyNot(const VOLUME_INFO *Info, JOB_KIND Kind)
{
    if (Info->Fs == FS_OTHER)
        return L"PawOS can only look after Btrfs and FAT32 drives. This one is left exactly as it is.";
    if (Kind == JOB_ANALYZE)
        return NULL;
    if (Info->ReadOnly)
        return L"PawOS only reads this drive, for example because another system made it. Nothing on it is changed.";
    if (Info->Kind == KIND_UNKNOWN)
        return L"This drive doesn't say whether it's a hard drive or an SSD. To be safe, nothing is moved on it.";
    if (Info->Kind == KIND_SSD && !Info->CanTrim)
        return L"This SSD takes care of itself: it doesn't accept clean-up messages. There's nothing to do.";
    return NULL;
}

/* The picture ***************************************************************/

static int
CellAt(const ENGINE *Engine, uint64_t Place)
{
    int Cell;

    if (!Engine->Span)
        return 0;
    Cell = (int)((double)Place * CELL_COUNT / Engine->Span);
    return Cell < 0 ? 0 : Cell >= CELL_COUNT ? CELL_COUNT - 1 : Cell;
}

static uint64_t
CellStart(const ENGINE *Engine, int Cell)
{
    return (uint64_t)((double)Engine->Span * Cell / CELL_COUNT);
}

/* Adds (or takes away) a stretch of the drive in one of the counters of the blocks it lies in */
static void
Paint(DEFRAG *Job, size_t Counter, uint64_t Place, uint64_t Length, BOOL Add)
{
    ENGINE *Engine = Job->Engine;
    uint64_t End = Place + Length;
    int i;

    for (i = CellAt(Engine, Place); i < CELL_COUNT && Place < End; i++)
    {
        uint64_t Next = i == CELL_COUNT - 1 ? End : CellStart(Engine, i + 1), Part;
        uint64_t *Value = (uint64_t *)((BYTE *)&Job->Cells[i] + Counter);

        if (Next <= Place)
            continue;
        Part = min(End, Next) - Place;
        if (Add)
            *Value += Part;
        else
            *Value -= min(*Value, Part);
        Place += Part;
    }
}

static const AREA *
AreaOf(const ENGINE *Engine, uint64_t Address)
{
    ULONG Low = 0, High = Engine->AreaCount;

    while (Low < High)
    {
        ULONG Middle = (Low + High) / 2;
        const AREA *Area = &Engine->Areas[Middle];

        if (Address < Area->Address)
            High = Middle;
        else if (Address >= Area->Address + Area->Length)
            Low = Middle + 1;
        else
            return Area;
    }
    return NULL;
}

static uint64_t
PlaceOf(const ENGINE *Engine, uint64_t Address)
{
    const AREA *Area = AreaOf(Engine, Address);

    return Area ? Area->Place + (Address - Area->Address) / Area->Spread : 0;
}

static void
PaintAddress(DEFRAG *Job, size_t Counter, uint64_t Address, uint64_t Length, BOOL Add)
{
    const AREA *Area = AreaOf(Job->Engine, Address);
    uint64_t Skip;

    if (!Area)
        return;
    Skip = (Address - Area->Address) / Area->Spread;
    Paint(Job, Counter, Area->Place + Skip, Length / Area->Spread, Add);
    if (Area->Mirror != (uint64_t)-1)
        Paint(Job, Counter, Area->Mirror + Skip, Length / Area->Spread, Add);
}

#define COUNTER(name) FIELD_OFFSET(CELL, name)

static void
PaintFile(DEFRAG *Job, const ENTRY *File, BOOL Add)
{
    ULONG i;

    if (File->Fixed)
        return; /* counts as "can't be moved": used, but not ours */
    for (i = 0; i < File->Count; i++)
    {
        if (!(File->Extents[i].Flags & EXT_AGAIN))
            PaintAddress(Job, File->Broken ? COUNTER(Broken) : COUNTER(Whole), File->Extents[i].Address, File->Extents[i].Room, Add);
    }
}

CELL_LOOK
Defrag_CellLook(const CELL *Cell)
{
    uint64_t Used = Cell->Used - min(Cell->Used, Cell->Leaving), Whole = Cell->Whole, Broken = Cell->Broken, Fixed;

    if (!Cell->Size)
        return LOOK_NONE;
    Fixed = Used - min(Used, Whole + Broken);
    if (!Used || Used < Cell->Size / 200)
        return Cell->Cleaned ? LOOK_CLEANED : LOOK_FREE;
    /* A few broken files among many whole ones still deserve to be seen */
    if (Broken && Broken >= Used / 8)
        return LOOK_BROKEN;
    if (Cell->Size - min(Used, Cell->Size) > Used * 3)
        return Cell->Cleaned ? LOOK_CLEANED : LOOK_FREE;
    return Fixed > Whole ? LOOK_FIXED : LOOK_WHOLE;
}

/* Which room is free ********************************************************/

static BOOL
AddArea(ENGINE *Engine, const AREA *Area)
{
    if (!Grow(&Engine->Areas, &Engine->AreaMax, Engine->AreaCount + 1, sizeof(AREA)))
        return FALSE;
    Engine->Areas[Engine->AreaCount++] = *Area;
    return TRUE;
}

static BOOL
AddGap(ENGINE *Engine, uint64_t Address, uint64_t Length, ULONG Area)
{
    if (!Grow(&Engine->Gaps, &Engine->GapMax, Engine->GapCount + 1, sizeof(GAP)))
        return FALSE;
    Engine->Gaps[Engine->GapCount].Address = Address;
    Engine->Gaps[Engine->GapCount].Length = Length;
    Engine->Gaps[Engine->GapCount++].Area = Area;
    return TRUE;
}

static uint64_t
BtrfsPlace(const ENGINE *Engine, const btrfs_space_map_stripe *Stripe)
{
    ULONG i;

    for (i = 0; i < Engine->DevCount; i++)
    {
        if (Engine->DevId[i] == Stripe->dev_id)
            return Engine->DevBase[i] + Stripe->offset;
    }
    return 0;
}

static BOOL
ReadBtrfsDevices(ENGINE *Engine)
{
    btrfs_device *Device = Engine->Buffer;

    Engine->Span = 0;
    Engine->DevCount = 0;
    if (!Ask(Engine->Volume, FSCTL_BTRFS_GET_DEVICES, NULL, 0, Engine->Buffer, BUFFER_SIZE, NULL))
        return FALSE;
    while (Engine->DevCount < _countof(Engine->DevId))
    {
        Engine->DevId[Engine->DevCount] = Device->dev_id;
        Engine->DevBase[Engine->DevCount++] = Engine->Span;
        Engine->Span += Device->size;
        if (!Device->next_entry)
            break;
        Device = (btrfs_device *)((BYTE *)Device + Device->next_entry);
    }
    return TRUE;
}

static BOOL
ReadBtrfsMap(DEFRAG *Job)
{
    ENGINE *Engine = Job->Engine;
    btrfs_space_map_in In = { 0 };
    btrfs_space_map *Map = Engine->Buffer;
    ULONG i;

    for (;;)
    {
        AREA Area;
        uint64_t Used;

        In.skip = 0;
        if (!Ask(Engine->Volume, FSCTL_BTRFS_GET_SPACE_MAP, &In, sizeof(In), Map, BUFFER_SIZE, NULL))
            return GetLastError() == ERROR_NO_MORE_ITEMS;

        Area.Address = Map->address;
        Area.Length = Map->length;
        Area.Place = BtrfsPlace(Engine, &Map->stripes[0]);
        Area.Mirror = (uint64_t)-1;
        Area.Spread = 1;
        if (Map->num_stripes > 1)
        {
            if (Map->data_stripes == 1)
                Area.Mirror = BtrfsPlace(Engine, &Map->stripes[1]);
            else
            {
                Area.Spread = Map->data_stripes;
                Area.Mirror = BtrfsPlace(Engine, &Map->stripes[1]); /* good enough for a picture of a team */
            }
        }
        Area.Files = Map->can_move_here;
        if (!AddArea(Engine, &Area))
            return FALSE;

        Used = Map->address;
        for (;;)
        {
            uint32_t Count = Map->num_free, Total = Map->total_free;

            for (i = 0; i < Count; i++)
            {
                if (Map->free[i].address > Used)
                    PaintAddress(Job, COUNTER(Used), Used, Map->free[i].address - Used, TRUE);
                Used = Map->free[i].address + Map->free[i].length;
                if (Area.Files && !AddGap(Engine, Map->free[i].address, Map->free[i].length, Engine->AreaCount - 1))
                    return FALSE;
            }
            In.skip += Count;
            In.address = Area.Address;
            if (!Count || In.skip >= Total)
                break;
            if (!Ask(Engine->Volume, FSCTL_BTRFS_GET_SPACE_MAP, &In, sizeof(In), Map, BUFFER_SIZE, NULL) || Map->address != Area.Address)
                return FALSE;
        }
        if (Used < Area.Address + Area.Length)
            PaintAddress(Job, COUNTER(Used), Used, Area.Address + Area.Length - Used, TRUE);
        In.address = Area.Address + Area.Length;
    }
}

static BOOL
ReadFatMap(DEFRAG *Job)
{
    ENGINE *Engine = Job->Engine;
    STARTING_LCN_INPUT_BUFFER In = { { { 0 } } };
    VOLUME_BITMAP_BUFFER *Map = Engine->Buffer;
    AREA Area = { 0 };
    uint64_t Start = 0;     /* of the current run */
    int State = -1;         /* 1 used, 0 free */

    Area.Mirror = (uint64_t)-1;
    Area.Spread = 1;
    Area.Files = TRUE;

    for (;;)
    {
        BOOL Ok = Ask(Engine->Volume, FSCTL_GET_VOLUME_BITMAP, &In, sizeof(In), Map, BUFFER_SIZE, NULL);
        uint64_t Count, i, Base;

        if (!Ok && GetLastError() != ERROR_MORE_DATA)
            return FALSE;
        Base = Map->StartingLcn.QuadPart;
        Count = Map->BitmapSize.QuadPart;
        if (!Engine->AreaCount)
        {
            Area.Length = Engine->Span = Count * Engine->Cluster;
            if (!AddArea(Engine, &Area))
                return FALSE;
        }
        if (!Ok)
            Count = min(Count, (BUFFER_SIZE - FIELD_OFFSET(VOLUME_BITMAP_BUFFER, Buffer)) * 8ULL);

        for (i = 0; i <= Count; i++)
        {
            BOOL End = i == Count;
            int Bit = End ? -1 : (Map->Buffer[i / 8] >> (i % 8)) & 1;

            if (Bit == State || (End && !Ok))
                continue;
            if (State >= 0)
            {
                uint64_t From = Start * Engine->Cluster, Length = (Base + i - Start) * Engine->Cluster;

                if (State)
                    PaintAddress(Job, COUNTER(Used), From, Length, TRUE);
                else if (!AddGap(Engine, From, Length, 0))
                    return FALSE;
            }
            State = Bit;
            Start = Base + i;
        }
        if (Ok)
            return TRUE;
        In.StartingLcn.QuadPart = Base + Count;
    }
}

static int __cdecl
CompareGaps(const void *A, const void *B)
{
    const GAP *Gap1 = A, *Gap2 = B;

    return Gap1->Address < Gap2->Address ? -1 : Gap1->Address > Gap2->Address;
}

/* Asks the file system anew which room is free, and starts the counters for it from scratch */
static BOOL
ReadMap(DEFRAG *Job)
{
    ENGINE *Engine = Job->Engine;
    BOOL Ok;
    int i;

    EnterCriticalSection(&Job->Lock);
    Engine->AreaCount = Engine->GapCount = 0;
    if (Job->Volume.Fs == FS_BTRFS && !ReadBtrfsDevices(Engine))
    {
        LeaveCriticalSection(&Job->Lock);
        return FALSE;
    }
    for (i = 0; i < CELL_COUNT; i++)
        Job->Cells[i].Used = Job->Cells[i].Leaving = 0;
    Ok = Job->Volume.Fs == FS_BTRFS ? ReadBtrfsMap(Job) : ReadFatMap(Job);
    for (i = 0; i < CELL_COUNT; i++)
        Job->Cells[i].Size = (i == CELL_COUNT - 1 ? Engine->Span : CellStart(Engine, i + 1)) - CellStart(Engine, i);
    if (Ok)
    {
        qsort(Engine->Gaps, Engine->GapCount, sizeof(GAP), CompareGaps);
        Job->Stats.LargestFree = 0;
        for (i = 0; i < (int)Engine->GapCount; i++)
            Job->Stats.LargestFree = max(Job->Stats.LargestFree, Engine->Gaps[i].Length);
        Job->HaveMap = TRUE;
    }
    LeaveCriticalSection(&Job->Lock);
    return Ok;
}

/* Where files lie ***********************************************************/

/* X:\folder\file, with \\?\ in front so that long names work */
static BOOL
PathOf(const DEFRAG *Job, ULONG Folder, PCWSTR Name, PWSTR Path, size_t Count)
{
    const ENGINE *Engine = Job->Engine;
    ULONG Chain[256], Depth = 0;

    while (Folder)
    {
        if (Depth == _countof(Chain))
            return FALSE;
        Chain[Depth++] = Folder;
        Folder = Engine->Folders[Folder].Parent;
    }
    if (FAILED(StringCchPrintfW(Path, Count, L"\\\\?\\%c:\\", Job->Volume.Letter)))
        return FALSE;
    while (Depth--)
    {
        if (FAILED(StringCchCatW(Path, Count, Engine->Folders[Chain[Depth]].Name)) || FAILED(StringCchCatW(Path, Count, L"\\")))
            return FALSE;
    }
    return !Name || SUCCEEDED(StringCchCatW(Path, Count, Name));
}

static HANDLE
OpenEntry(const DEFRAG *Job, const ENTRY *File)
{
    PWSTR Path = malloc(32768 * sizeof(WCHAR));
    HANDLE Handle = INVALID_HANDLE_VALUE;

    /* Asking for nothing but attributes also works for files that are in use */
    if (Path && PathOf(Job, File->Parent, File->Name, Path, 32768))
        Handle = CreateFileW(Path, FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                             OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    free(Path);
    return Handle;
}

static BOOL
AddExtent(ENTRY *File, ULONG *Max, const EXTENT *Extent)
{
    if (!Grow(&File->Extents, Max, File->Count + 1, sizeof(EXTENT)))
        return FALSE;
    File->Extents[File->Count++] = *Extent;
    return TRUE;
}

static BOOL
ReadBtrfsLayout(ENGINE *Engine, ENTRY *File, HANDLE Handle)
{
    btrfs_layout *Layout = Engine->Buffer;
    uint64_t Start = 0;
    ULONG Max = 0, i, j;

    do
    {
        if (!Ask(Handle, FSCTL_BTRFS_GET_LAYOUT, &Start, sizeof(Start), Layout, BUFFER_SIZE, NULL))
            return FALSE;
        /* On a drive that can only be read nothing moves anyway. Still tell the truth about its files */
        if (!Layout->can_move && !Engine->ReadOnly)
            File->Fixed = TRUE;
        for (i = 0; i < Layout->num_extents; i++)
        {
            const btrfs_layout_extent *From = &Layout->extents[i];
            EXTENT Extent = { From->file_offset, From->num_bytes, From->address, From->disk_bytes, 0 };

            if (From->flags & BTRFS_LAYOUT_SHARED)
                Extent.Flags |= EXT_SHARED;
            if (From->flags & BTRFS_LAYOUT_COMPRESSED)
            {
                /* Overwriting the middle of a compressed piece leaves two pointers to it. They have to move together. */
                for (j = File->Count; j-- > 0 && File->Extents[j].Offset + MB >= Extent.Offset;)
                {
                    if (File->Extents[j].Address == Extent.Address)
                    {
                        ULONG k;

                        Extent.Flags |= EXT_AGAIN | EXT_JOINED;
                        for (k = j + 1; k < File->Count; k++)
                            File->Extents[k].Flags |= EXT_JOINED;
                        break;
                    }
                }
            }
            if (!AddExtent(File, &Max, &Extent))
                return FALSE;
            Start = From->file_offset + From->num_bytes;
        }
    } while (Layout->more && Layout->num_extents);
    return TRUE;
}

static BOOL
ReadFatLayout(ENGINE *Engine, ENTRY *File, HANDLE Handle)
{
    STARTING_VCN_INPUT_BUFFER In = { { { 0 } } };
    RETRIEVAL_POINTERS_BUFFER *Map = Engine->Buffer;
    ULONG Max = 0, i;

    for (;;)
    {
        BOOL Ok = Ask(Handle, FSCTL_GET_RETRIEVAL_POINTERS, &In, sizeof(In), Map, BUFFER_SIZE, NULL);
        uint64_t Vcn;

        if (!Ok && GetLastError() != ERROR_MORE_DATA)
            return GetLastError() == ERROR_HANDLE_EOF; /* an empty file */
        Vcn = Map->StartingVcn.QuadPart;
        for (i = 0; i < Map->ExtentCount; i++)
        {
            uint64_t Next = Map->Extents[i].NextVcn.QuadPart;
            EXTENT Extent = { Vcn * Engine->Cluster, (Next - Vcn) * Engine->Cluster,
                              Map->Extents[i].Lcn.QuadPart * Engine->Cluster, (Next - Vcn) * Engine->Cluster, 0 };

            if (Map->Extents[i].Lcn.QuadPart != -1 && Next > Vcn && !AddExtent(File, &Max, &Extent))
                return FALSE;
            Vcn = Next;
        }
        if (Ok || !Map->ExtentCount)
            return TRUE;
        In.StartingVcn.QuadPart = Vcn;
    }
}

static void
Judge(ENTRY *File)
{
    uint64_t End = 0;
    ULONG i;

    File->Room = 0;
    File->Pieces = 0;
    for (i = 0; i < File->Count; i++)
    {
        const EXTENT *Extent = &File->Extents[i];

        if (Extent->Flags & EXT_SHARED)
            File->Fixed = TRUE;
        if (Extent->Flags & EXT_AGAIN)
            continue;
        if (!File->Pieces || Extent->Address != End)
            File->Pieces++;
        End = Extent->Address + Extent->Room;
        File->Room += Extent->Room;
    }
    File->Broken = File->Pieces > 1 && File->Pieces > (File->Room + PIECE_IS_FINE - 1) / PIECE_IS_FINE;
}

static BOOL
ReadLayout(DEFRAG *Job, ENTRY *File, HANDLE Handle)
{
    BOOL Ok;

    free(File->Extents);
    File->Extents = NULL;
    File->Count = 0;
    File->Fixed = FALSE;
    Ok = Job->Volume.Fs == FS_BTRFS ? ReadBtrfsLayout(Job->Engine, File, Handle) : ReadFatLayout(Job->Engine, File, Handle);
    if (!Ok)
        File->Count = 0;
    Judge(File);
    return Ok;
}

/* The program that starts PawOS reads these before there is a file system */
static BOOL
IsBootFile(const DEFRAG *Job, ULONG Folder, PCWSTR Name)
{
    static const PCWSTR Names[] = { L"freeldr.sys", L"rosload.exe", L"io.sys", L"msdos.sys", L"ibmbio.com", L"kernel.sys", L"ntldr", L"ldlinux.sys" };
    ULONG i;

    if (Folder || Job->Volume.Fs != FS_FAT)
        return FALSE;
    for (i = 0; i < _countof(Names); i++)
    {
        if (!lstrcmpiW(Name, Names[i]))
            return TRUE;
    }
    return FALSE;
}

static void
ShowFile(DEFRAG *Job, const ENTRY *File)
{
    PWSTR Path = malloc(32768 * sizeof(WCHAR));

    if (Path && PathOf(Job, File->Parent, File->Name, Path, 32768))
    {
        EnterCriticalSection(&Job->Lock);
        StringCchCopyW(Job->File, _countof(Job->File), Path + 4);
        LeaveCriticalSection(&Job->Lock);
    }
    free(Path);
}

static void
CountFile(DEFRAG *Job, const ENTRY *File, BOOL Add)
{
    STATS *Stats = &Job->Stats;
    int One = Add ? 1 : -1;

    if (!File->Pieces)
        return;
    Stats->Files += One;
    Stats->Bytes += Add ? File->Room : 0 - File->Room;
    if (File->Fixed)
    {
        Stats->SharedFiles += One;
        if (File->Broken)
            Stats->SharedBroken += One;
    }
    else if (File->Broken)
    {
        Stats->BrokenFiles += One;
        Stats->BrokenPieces += Add ? File->Pieces : 0 - (uint64_t)File->Pieces;
    }
}

static BOOL
ReadFiles(DEFRAG *Job)
{
    ENGINE *Engine = Job->Engine;
    PWSTR Path = malloc(32768 * sizeof(WCHAR));
    uint64_t Seen = 0, Expect = max(1, Job->Volume.Total - Job->Volume.Free);
    ULONG Folder;
    BOOL Ok = FALSE;

    if (!Path || !Grow(&Engine->Folders, &Engine->FolderMax, 1, sizeof(FOLDER)))
        goto Done;
    ZeroMemory(&Engine->Folders[0], sizeof(FOLDER));
    Engine->FolderCount = 1;

    for (Folder = 0; Folder < Engine->FolderCount; Folder++)
    {
        WIN32_FIND_DATAW Data;
        HANDLE Find;

        if (!PathOf(Job, Folder, L"*", Path, 32768))
            continue;
        Find = FindFirstFileW(Path, &Data);
        if (Find == INVALID_HANDLE_VALUE)
        {
            Job->Stats.Skipped++;
            continue;
        }
        do
        {
            if (Stopped(Job))
            {
                FindClose(Find);
                goto Done;
            }
            if (Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                continue;
            if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (!lstrcmpW(Data.cFileName, L".") || !lstrcmpW(Data.cFileName, L".."))
                    continue;
                /* Backup's paw prints, and the drive as it was before going back: not to be touched */
                if (!Folder && (!lstrcmpiW(Data.cFileName, L"$Tracks") || !lstrcmpiW(Data.cFileName, L"$Root")))
                    continue;
                if (!Grow(&Engine->Folders, &Engine->FolderMax, Engine->FolderCount + 1, sizeof(FOLDER)))
                {
                    FindClose(Find);
                    goto Done;
                }
                Engine->Folders[Engine->FolderCount].Parent = Folder;
                Engine->Folders[Engine->FolderCount].Name = _wcsdup(Data.cFileName);
                if (Engine->Folders[Engine->FolderCount].Name)
                    Engine->FolderCount++;
            }
            else if (Data.nFileSizeLow || Data.nFileSizeHigh)
            {
                ENTRY File = { Folder };
                HANDLE Handle;

                File.Name = _wcsdup(Data.cFileName);
                if (!File.Name)
                    continue;
                Handle = OpenEntry(Job, &File);
                if (Handle == INVALID_HANDLE_VALUE || !ReadLayout(Job, &File, Handle))
                {
                    Job->Stats.Skipped++;
                    File.Count = 0;
                }
                if (Handle != INVALID_HANDLE_VALUE)
                    CloseHandle(Handle);
                if (IsBootFile(Job, Folder, Data.cFileName))
                    File.Fixed = TRUE;

                /* Small files live in the tables of Btrfs, they take no room of their own */
                if (!File.Count || !Grow(&Engine->Files, &Engine->FileMax, Engine->FileCount + 1, sizeof(ENTRY)))
                {
                    free(File.Extents);
                    free(File.Name);
                    continue;
                }
                Engine->Files[Engine->FileCount++] = File;
                Seen += File.Room;

                EnterCriticalSection(&Job->Lock);
                PaintFile(Job, &File, TRUE);
                CountFile(Job, &File, TRUE);
                Job->Permille = (int)min(990, Seen * 1000 / Expect);
                LeaveCriticalSection(&Job->Lock);
                if (GetTickCount() - Engine->LastNotify >= 120)
                    ShowFile(Job, &File);
                Tell(Job, FALSE);
            }
        } while (FindNextFileW(Find, &Data));
        FindClose(Find);
    }
    Ok = TRUE;

Done:
    free(Path);
    return Ok;
}

/* Moving ********************************************************************/

static BOOL
Commit(DEFRAG *Job)
{
    Job->Engine->SinceCommit = 0;
    if (Job->Volume.Fs == FS_BTRFS)
        Ask(Job->Engine->Volume, FSCTL_BTRFS_COMMIT, NULL, 0, NULL, 0, NULL);
    return ReadMap(Job);
}

static BOOL
MoveRange(DEFRAG *Job, HANDLE Handle, uint64_t Offset, uint64_t Length, uint64_t Target)
{
    ENGINE *Engine = Job->Engine;

    if (Job->Volume.Fs == FS_BTRFS)
    {
        btrfs_move_extents Move = { Offset, Length, Target };

        return Ask(Handle, FSCTL_BTRFS_MOVE_EXTENTS, &Move, sizeof(Move), &Move, sizeof(Move), NULL);
    }
    else
    {
        MOVE_FILE_DATA Move = { 0 };

        Move.FileHandle = Handle;
        Move.StartingVcn.QuadPart = Offset / Engine->Cluster;
        Move.StartingLcn.QuadPart = Target / Engine->Cluster;
        Move.ClusterCount = (DWORD)(Length / Engine->Cluster);
        return Ask(Engine->Volume, FSCTL_MOVE_FILE, &Move, sizeof(Move), NULL, 0, NULL);
    }
}

/* The next stretch of the file that can move in one go: from *First up to the result. *Room is what it needs. */
static ULONG
NextStretch(const ENTRY *File, ULONG First, uint64_t Limit, uint64_t *Room)
{
    ULONG i, Last = First;
    uint64_t Sum = 0;

    *Room = 0;
    for (i = First; i < File->Count; i++)
    {
        const EXTENT *Extent = &File->Extents[i];

        if (i > First && !(Extent->Flags & EXT_JOINED))
        {
            Last = i;
            *Room = Sum;
            if (Sum + Extent->Room > Limit)
                return Last;
        }
        if (!(Extent->Flags & EXT_AGAIN))
            Sum += Extent->Room;
    }
    *Room = Sum;
    return File->Count;
}

/* Moves extents First up to Last to the target, 16 MB at a time. The caller made sure that there is room. */
static BOOL
MoveStretch(DEFRAG *Job, ENTRY *File, HANDLE Handle, ULONG First, ULONG Last, uint64_t Target)
{
    ENGINE *Engine = Job->Engine;

    while (First < Last)
    {
        const EXTENT *Extent = &File->Extents[First];
        uint64_t Room, Done;
        ULONG Next;

        if (Stopped(Job))
            return FALSE;

        EnterCriticalSection(&Job->Lock);
        Job->Writing = CellAt(Engine, PlaceOf(Engine, Target));
        LeaveCriticalSection(&Job->Lock);
        Tell(Job, FALSE);

        /* One big piece: cut it up, unless it is compressed (those are never bigger than 128 KB) */
        if (Extent->Room == Extent->Bytes && Extent->Room > MOVE_UNIT)
        {
            for (Done = 0; Done < Extent->Room; Done += Room)
            {
                if (Done && Stopped(Job))
                    return FALSE;
                Room = min(MOVE_UNIT, Extent->Room - Done);
                if (!MoveRange(Job, Handle, Extent->Offset + Done, Room, Target))
                    return FALSE;
                Target += Room;
                EnterCriticalSection(&Job->Lock);
                Job->Stats.MovedBytes += Room;
                Job->Writing = CellAt(Engine, PlaceOf(Engine, Target));
                LeaveCriticalSection(&Job->Lock);
                Tell(Job, FALSE);
            }
            Engine->SinceCommit += Extent->Room;
            First++;
            continue;
        }

        Next = NextStretch(File, First, MOVE_UNIT, &Room);
        if (Next > Last)
            Next = Last;
        if (!MoveRange(Job, Handle, Extent->Offset, File->Extents[Next - 1].Offset + File->Extents[Next - 1].Bytes - Extent->Offset, Target))
            return FALSE;
        Target += Room;
        Engine->SinceCommit += Room;
        EnterCriticalSection(&Job->Lock);
        Job->Stats.MovedBytes += Room;
        LeaveCriticalSection(&Job->Lock);
        First = Next;
    }
    return TRUE;
}

/* The first gap that is big enough, from the start of the drive */
static GAP *
FindGap(ENGINE *Engine, uint64_t Room, uint64_t Below)
{
    ULONG i;

    for (i = 0; i < Engine->GapCount && Engine->Gaps[i].Address < Below; i++)
    {
        if (Engine->Gaps[i].Length >= Room)
            return &Engine->Gaps[i];
    }
    return NULL;
}

/* After a move the file system is asked again where the file lies now. The picture never guesses. */
static void
LookAgain(DEFRAG *Job, ENTRY *File, HANDLE Handle)
{
    EXTENT *Old = File->Extents;
    ULONG OldCount = File->Count, i;

    EnterCriticalSection(&Job->Lock);
    PaintFile(Job, File, FALSE);
    CountFile(Job, File, FALSE);
    LeaveCriticalSection(&Job->Lock);

    File->Extents = NULL;
    ReadLayout(Job, File, Handle);

    EnterCriticalSection(&Job->Lock);
    for (i = 0; i < OldCount; i++)
    {
        if (!(Old[i].Flags & EXT_AGAIN))
            PaintAddress(Job, COUNTER(Leaving), Old[i].Address, Old[i].Room, TRUE);
    }
    for (i = 0; i < File->Count; i++)
    {
        const EXTENT *Extent = &File->Extents[i];
        ULONG j;
        BOOL Stayed = FALSE;

        if (Extent->Flags & EXT_AGAIN)
            continue;
        for (j = 0; j < OldCount && !Stayed && File->Count < 64 && OldCount < 64; j++)
            Stayed = Old[j].Address == Extent->Address;
        if (Stayed)
            PaintAddress(Job, COUNTER(Leaving), Extent->Address, Extent->Room, FALSE);
        else
            PaintAddress(Job, COUNTER(Used), Extent->Address, Extent->Room, TRUE);
    }
    PaintFile(Job, File, TRUE);
    CountFile(Job, File, TRUE);
    LeaveCriticalSection(&Job->Lock);
    free(Old);
}

static void
TakeFromGap(GAP *Gap, uint64_t Room)
{
    Gap->Address += Room;
    Gap->Length -= Room;
}

/* Puts one file back in one piece, or in pieces so big that it doesn't matter */
static void
JoinFile(DEFRAG *Job, ENTRY *File)
{
    ENGINE *Engine = Job->Engine;
    HANDLE Handle;
    ULONG First = 0, Pieces = File->Pieces;
    BOOL Ok = TRUE, Moved = FALSE;

    if (!FindGap(Engine, File->Room, (uint64_t)-1) && Engine->SinceCommit)
        Commit(Job);

    Handle = OpenEntry(Job, File);
    if (Handle == INVALID_HANDLE_VALUE)
        return;
    ShowFile(Job, File);

    /* It may have changed since the first look. FAT wants the current state in any case. */
    EnterCriticalSection(&Job->Lock);
    PaintFile(Job, File, FALSE);
    CountFile(Job, File, FALSE);
    LeaveCriticalSection(&Job->Lock);
    ReadLayout(Job, File, Handle);
    EnterCriticalSection(&Job->Lock);
    PaintFile(Job, File, TRUE);
    CountFile(Job, File, TRUE);
    LeaveCriticalSection(&Job->Lock);

    if (File->Broken && !File->Fixed && File->Count)
    {
        GAP *Gap = FindGap(Engine, File->Room, (uint64_t)-1);

        if (Gap)
        {
            uint64_t Target = Gap->Address;

            TakeFromGap(Gap, File->Room);
            Moved = TRUE;
            Ok = MoveStretch(Job, File, Handle, 0, File->Count, Target);
        }
        else
        {
            /* No gap for all of it: use several, but only if each part is big enough to be worth it */
            while (First < File->Count && Ok)
            {
                uint64_t Room, Rest;
                ULONG Last = NextStretch(File, First, PIECE_IS_FINE * 2, &Room);

                NextStretch(File, Last, (uint64_t)-1, &Rest);
                Gap = Room >= PIECE_IS_FINE || (First && !Rest) ? FindGap(Engine, Room, (uint64_t)-1) : NULL;
                if (!Gap)
                    break;
                TakeFromGap(Gap, Room);
                Moved = TRUE;
                Ok = MoveStretch(Job, File, Handle, First, Last, Gap->Address - Room);
                First = Last;
            }
        }
    }

    if (Moved)
        LookAgain(Job, File, Handle);
    CloseHandle(Handle);

    EnterCriticalSection(&Job->Lock);
    if (!File->Broken && Pieces > 1)
        Job->Stats.Joined++;
    else if (File->Broken && !File->Fixed && !Job->Stop)
        Job->Stats.NoRoomFiles++;
    LeaveCriticalSection(&Job->Lock);

    if (!Ok || Engine->SinceCommit >= COMMIT_EVERY)
        Commit(Job);
}

static void
JoinFiles(DEFRAG *Job)
{
    ENGINE *Engine = Job->Engine;
    uint64_t Total = 0, Done = 0;
    ULONG i;

    for (i = 0; i < Engine->FileCount; i++)
    {
        if (Engine->Files[i].Broken && !Engine->Files[i].Fixed)
            Total += Engine->Files[i].Room;
    }
    if (!Total)
        return;

    SetPhase(Job, PHASE_JOINING);
    for (i = 0; i < Engine->FileCount && !Stopped(Job); i++)
    {
        ENTRY *File = &Engine->Files[i];

        if (!File->Broken || File->Fixed)
            continue;
        Done += File->Room;
        JoinFile(Job, File);
        EnterCriticalSection(&Job->Lock);
        Job->Permille = (int)min(1000, Done * 1000 / Total);
        LeaveCriticalSection(&Job->Lock);
        Tell(Job, FALSE);
    }
    Commit(Job);
}

typedef struct { ULONG File; uint64_t Room, Address; } PACK;

static int __cdecl
ComparePacks(const void *A, const void *B)
{
    const PACK *Pack1 = A, *Pack2 = B;

    if (Pack1->Room != Pack2->Room)
        return Pack1->Room > Pack2->Room ? -1 : 1;
    return Pack1->Address > Pack2->Address ? -1 : Pack1->Address < Pack2->Address;
}

/*
 * Fills the gaps at the start of the drive with files from the end. If all the files were packed tightly, they would
 * reach up to a certain line. Only files that lie behind that line move, and only to gaps in front of it. So no file
 * moves for nothing, and the next time there is next to nothing left to do.
 */
static void
PackFiles(DEFRAG *Job)
{
    ENGINE *Engine = Job->Engine;
    uint64_t Used = 0, Line = 0, Total = 0, Done = 0;
    PACK *Packs;
    ULONG Count = 0, i;

    for (i = 0; i < Engine->AreaCount; i++)
    {
        if (Engine->Areas[i].Files)
            Used += Engine->Areas[i].Length;
    }
    for (i = 0; i < Engine->GapCount; i++)
        Used -= min(Used, Engine->Gaps[i].Length);
    for (i = 0; i < Engine->AreaCount; i++)
    {
        const AREA *Area = &Engine->Areas[i];

        if (!Area->Files)
            continue;
        if (Used <= Area->Length)
        {
            Line = Area->Address + Used;
            break;
        }
        Used -= Area->Length;
        Line = Area->Address + Area->Length;
    }

    Packs = malloc(max(1, Engine->FileCount) * sizeof(PACK));
    if (!Packs)
        return;
    for (i = 0; i < Engine->FileCount; i++)
    {
        const ENTRY *File = &Engine->Files[i];

        if (File->Fixed || File->Pieces != 1 || File->Extents[0].Address < Line)
            continue;
        Packs[Count].File = i;
        Packs[Count].Room = File->Room;
        Packs[Count++].Address = File->Extents[0].Address;
    }
    qsort(Packs, Count, sizeof(PACK), ComparePacks);

    /* How much of that fits at all? Biggest first, each into the first gap that takes it. */
    for (i = 0; i < Count; i++)
    {
        GAP *Gap = FindGap(Engine, Packs[i].Room, Line);

        if (Gap && Gap->Address + Packs[i].Room <= Line)
        {
            Packs[i].Address = Gap->Address;
            Total += Packs[i].Room;
            TakeFromGap(Gap, Packs[i].Room);
        }
        else
            Packs[i].File = (ULONG)-1;
    }

    /* A handful of small files isn't worth starting the drive for */
    if (Total >= MB)
    {
        SetPhase(Job, PHASE_PACKING);
        for (i = 0; i < Count && !Stopped(Job); i++)
        {
            ENTRY *File;
            HANDLE Handle;
            BOOL Ok = FALSE;

            if (Packs[i].File == (ULONG)-1)
                continue;
            File = &Engine->Files[Packs[i].File];
            Handle = OpenEntry(Job, File);
            Done += Packs[i].Room;
            if (Handle == INVALID_HANDLE_VALUE)
                continue;
            ShowFile(Job, File);

            /* Still the same size? Then the reserved gap still fits. */
            EnterCriticalSection(&Job->Lock);
            PaintFile(Job, File, FALSE);
            CountFile(Job, File, FALSE);
            LeaveCriticalSection(&Job->Lock);
            ReadLayout(Job, File, Handle);
            EnterCriticalSection(&Job->Lock);
            PaintFile(Job, File, TRUE);
            CountFile(Job, File, TRUE);
            LeaveCriticalSection(&Job->Lock);

            if (File->Pieces == 1 && !File->Fixed && File->Room == Packs[i].Room)
            {
                Ok = MoveStretch(Job, File, Handle, 0, File->Count, Packs[i].Address);
                LookAgain(Job, File, Handle);
            }
            CloseHandle(Handle);

            EnterCriticalSection(&Job->Lock);
            if (Ok)
                Job->Stats.Packed++;
            Job->Permille = (int)min(1000, Done * 1000 / Total);
            LeaveCriticalSection(&Job->Lock);
            Tell(Job, FALSE);

            if (Engine->SinceCommit >= COMMIT_EVERY)
                Commit(Job); /* the gaps kept for later stay free, or the move says no and the file stays where it is */
        }
    }
    Commit(Job);
    free(Packs);
}

/* SSDs **********************************************************************/

static void
MarkCleaned(DEFRAG *Job, uint64_t Place, uint64_t Length)
{
    int i, Last;

    if (!Length)
        return;
    Last = CellAt(Job->Engine, Place + Length - 1);
    for (i = CellAt(Job->Engine, Place); i <= Last; i++)
        Job->Cells[i].Cleaned = TRUE;
}

static BOOL
CleanBtrfs(DEFRAG *Job)
{
    ENGINE *Engine = Job->Engine;
    btrfs_trim_out Out;
    uint64_t Address;
    ULONG i;
    BOOL AnyClean = FALSE;

    for (i = 0; i <= Engine->AreaCount && !Stopped(Job); i++)
    {
        const AREA *Area = i < Engine->AreaCount ? &Engine->Areas[i] : NULL;

        Address = Area ? Area->Address : BTRFS_TRIM_UNALLOCATED;
        EnterCriticalSection(&Job->Lock);
        Job->Writing = Area ? CellAt(Engine, Area->Place) : -1;
        LeaveCriticalSection(&Job->Lock);

        if (Ask(Engine->Volume, FSCTL_BTRFS_TRIM, &Address, sizeof(Address), &Out, sizeof(Out), NULL))
            AnyClean = TRUE;
        else if (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_NOT_FOUND)
            continue; /* the chunk is gone since we looked */
        else if (!AnyClean)
            return FALSE;
        else
        {
            Job->Error = GetLastError();
            continue;
        }

        EnterCriticalSection(&Job->Lock);
        Job->Stats.Cleaned += Out.bytes;
        Job->Permille = (int)((i + 1) * 1000 / (Engine->AreaCount + 1));
        if (Area)
        {
            MarkCleaned(Job, Area->Place, Area->Length / Area->Spread);
            if (Area->Mirror != (uint64_t)-1)
                MarkCleaned(Job, Area->Mirror, Area->Length / Area->Spread);
        }
        else
            MarkCleaned(Job, 0, Engine->Span);
        LeaveCriticalSection(&Job->Lock);
        Tell(Job, FALSE);
    }
    return Job->Error == 0;
}

/* A number that changes when other room is free than before */
static uint64_t
GapMark(const ENGINE *Engine)
{
    uint64_t Mark = 14695981039346656037ULL;
    ULONG i;

    for (i = 0; i < Engine->GapCount; i++)
    {
        Mark = (Mark ^ Engine->Gaps[i].Address) * 1099511628211ULL;
        Mark = (Mark ^ Engine->Gaps[i].Length) * 1099511628211ULL;
    }
    return Mark;
}

/* Step by step, and the file system leaves out what isn't free any more */
static BOOL
CleanFat(DEFRAG *Job)
{
    ENGINE *Engine = Job->Engine;
    uint64_t Done = 0, All = 0;
    ULONG i;

    /* What was deleted a moment ago should be deleted on the drive too before it forgets the contents */
    if (!FlushFileBuffers(Engine->Volume) || !ReadMap(Job))
    {
        Job->Error = GetLastError();
        return FALSE;
    }
    for (i = 0; i < Engine->GapCount; i++)
        All += Engine->Gaps[i].Length;

    for (i = 0; i < Engine->GapCount && !Stopped(Job); i++)
    {
        uint64_t Address = Engine->Gaps[i].Address, End = Address + Engine->Gaps[i].Length;

        while (Address < End && !Stopped(Job))
        {
            uint64_t Step = min(End - Address, (uint64_t)FAT_TRIM_MAX_CLUSTERS * Engine->Cluster);
            FAT_TRIM_FREE_SPACE Room = { (ULONG)(Address / Engine->Cluster), (ULONG)(Step / Engine->Cluster) };
            ULONG Told;

            if (!Ask(Engine->Volume, FSCTL_FAT_TRIM_FREE_SPACE, &Room, sizeof(Room), &Told, sizeof(Told), NULL))
            {
                Job->Error = GetLastError();
                return FALSE;
            }
            Done += Step;

            EnterCriticalSection(&Job->Lock);
            Job->Stats.Cleaned += (uint64_t)Told * Engine->Cluster;
            MarkCleaned(Job, Address, Step);
            Job->Permille = (int)(Done * 1000 / All);
            LeaveCriticalSection(&Job->Lock);
            Tell(Job, FALSE);
            Address += Step;
        }
    }
    return TRUE;
}

static RESULT
CleanUp(DEFRAG *Job)
{
    ENGINE *Engine = Job->Engine;
    LAST_RUN Last;
    FILETIME Now;
    uint64_t Age;
    BOOL Before = ReadLastRun(Job->Volume.Letter, &Last), Ok;

    GetSystemTimeAsFileTime(&Now);
    Age = (((uint64_t)Now.dwHighDateTime << 32) | Now.dwLowDateTime) - (((uint64_t)Last.When.dwHighDateTime << 32) | Last.When.dwLowDateTime);

    /*
     * Btrfs tells the SSD about freed room by itself, every time. So once a day is more than enough, no matter how often
     * somebody presses the button. FAT doesn't, but there we can see whether any other room is free than last time.
     */
    if (Before && (Job->Volume.Fs == FS_BTRFS ? Age < ONE_DAY : Last.Mark == GapMark(Engine)))
    {
        EnterCriticalSection(&Job->Lock);
        MarkCleaned(Job, 0, Engine->Span);
        LeaveCriticalSection(&Job->Lock);
        return RESULT_TIDY;
    }

    SetPhase(Job, PHASE_CLEANING);
    Ok = Job->Volume.Fs == FS_BTRFS ? CleanBtrfs(Job) : CleanFat(Job);
    if (Job->Stop)
        return RESULT_STOPPED;
    if (!Ok)
    {
        if (!Job->Error)
            Job->Error = GetLastError();
        return RESULT_FAILED;
    }
    WriteLastRun(Job, GapMark(Engine));
    return Job->Stats.Cleaned ? RESULT_DONE : RESULT_TIDY;
}

/* The whole job *************************************************************/

static void
KeepWorst(DEFRAG *Job)
{
    ENGINE *Engine = Job->Engine;
    PWSTR Path = malloc(32768 * sizeof(WCHAR));
    ULONG i, j;

    EnterCriticalSection(&Job->Lock);
    Job->WorstCount = 0;
    for (i = 0; Path && i < Engine->FileCount; i++)
    {
        const ENTRY *File = &Engine->Files[i];

        if (!File->Broken || File->Fixed)
            continue;
        for (j = Job->WorstCount; j > 0 && Job->Worst[j - 1].Pieces < File->Pieces; j--)
        {
            if (j < WORST_COUNT)
                Job->Worst[j] = Job->Worst[j - 1];
        }
        if (j == WORST_COUNT || !PathOf(Job, File->Parent, File->Name, Path, 32768))
            continue;
        Job->Worst[j].Pieces = File->Pieces;
        Job->Worst[j].Bytes = File->Room;
        StringCchCopyW(Job->Worst[j].Path, MAX_PATH, Path + 4);
        if (Job->WorstCount < WORST_COUNT)
            Job->WorstCount++;
    }
    LeaveCriticalSection(&Job->Lock);
    free(Path);
}

static void
FreeEngine(ENGINE *Engine)
{
    ULONG i;

    for (i = 0; i < Engine->FileCount; i++)
    {
        free(Engine->Files[i].Extents);
        free(Engine->Files[i].Name);
    }
    for (i = 1; i < Engine->FolderCount; i++)
        free(Engine->Folders[i].Name);
    free(Engine->Files);
    free(Engine->Folders);
    free(Engine->Areas);
    free(Engine->Gaps);
    free(Engine->Buffer);
    if (Engine->Volume != INVALID_HANDLE_VALUE)
        CloseHandle(Engine->Volume);
    free(Engine);
}

static RESULT
Work(DEFRAG *Job)
{
    ENGINE *Engine = Job->Engine;
    int i;

    if (Job->Volume.Fs == FS_BTRFS)
        Engine->Volume = OpenRoot(Job->Volume.Letter);
    else
    {
        WCHAR Root[] = L"X:\\";
        DWORD Sectors, Bytes, Free, Total;

        Root[0] = Job->Volume.Letter;
        if (!GetDiskFreeSpaceW(Root, &Sectors, &Bytes, &Free, &Total))
            return RESULT_FAILED;
        Engine->Cluster = Sectors * Bytes;
        Engine->Volume = OpenVolume(Job->Volume.Letter, GENERIC_READ | GENERIC_WRITE);
    }
    if (Engine->Volume == INVALID_HANDLE_VALUE)
        return RESULT_FAILED;

    SetPhase(Job, PHASE_LOOKING);

    /* On an SSD it doesn't matter where files lie, so nobody has to look at each of them */
    if (Job->Volume.Kind == KIND_SSD)
    {
        if (!ReadMap(Job))
            return RESULT_FAILED;
        EnterCriticalSection(&Job->Lock);
        for (i = 0; i < CELL_COUNT; i++)
            Job->Cells[i].Whole = Job->Cells[i].Used;
        LeaveCriticalSection(&Job->Lock);
        Tell(Job, TRUE);
        return Job->Kind == JOB_ANALYZE ? RESULT_ANALYZED : CleanUp(Job);
    }

    if (Job->Kind == JOB_DEFRAGMENT ? !Commit(Job) : !ReadMap(Job))
        return RESULT_FAILED;
    if (!ReadFiles(Job))
        return Job->Stop ? RESULT_STOPPED : RESULT_FAILED;

    EnterCriticalSection(&Job->Lock);
    for (i = 0; i < CELL_COUNT; i++)
        Job->Before[i] = Defrag_CellLook(&Job->Cells[i]);
    Job->HaveBefore = TRUE;
    LeaveCriticalSection(&Job->Lock);

    if (Job->Kind == JOB_ANALYZE)
        return RESULT_ANALYZED;

    JoinFiles(Job);
    if (!Job->Stop)
        PackFiles(Job);
    if (Job->Stop)
        return RESULT_STOPPED;
    WriteLastRun(Job, 0);
    return Job->Stats.Joined || Job->Stats.Packed ? RESULT_DONE : RESULT_TIDY;
}

BOOL
Defrag_Init(DEFRAG *Job)
{
    ZeroMemory(Job, sizeof(*Job));
    Job->Writing = -1;
    InitializeCriticalSection(&Job->Lock);
    Job->GoOn = CreateEventW(NULL, TRUE, TRUE, NULL);
    return Job->GoOn != NULL;
}

void
Defrag_Free(DEFRAG *Job)
{
    if (Job->GoOn)
        CloseHandle(Job->GoOn);
    DeleteCriticalSection(&Job->Lock);
}

void
Defrag_Run(DEFRAG *Job)
{
    RESULT Result = RESULT_FAILED;

    TakePrivilege(L"SeManageVolumePrivilege");
    TakePrivilege(L"SeBackupPrivilege");
    TakePrivilege(L"SeRestorePrivilege");

    EnterCriticalSection(&Job->Lock);
    ZeroMemory(Job->Cells, sizeof(Job->Cells));
    ZeroMemory(&Job->Stats, sizeof(Job->Stats));
    Job->HaveMap = Job->HaveBefore = FALSE;
    Job->Result = RESULT_NONE;
    Job->Error = 0;
    Job->WorstCount = 0;
    LeaveCriticalSection(&Job->Lock);

    Job->Engine = calloc(1, sizeof(ENGINE));
    if (Job->Engine)
    {
        Job->Engine->Volume = INVALID_HANDLE_VALUE;
        Job->Engine->Buffer = malloc(BUFFER_SIZE);
        Job->Engine->ReadOnly = Job->Volume.ReadOnly;

        /* Checked here once more, so that no caller can forget it */
        if (Job->Engine->Buffer && !Volume_WhyNot(&Job->Volume, Job->Kind))
        {
            SetLastError(0);
            Result = Work(Job);
            if (Result == RESULT_FAILED && !Job->Error)
                Job->Error = GetLastError();
            KeepWorst(Job);
        }
    }

    EnterCriticalSection(&Job->Lock);
    Job->Phase = PHASE_IDLE;
    Job->Result = Result;
    Job->Writing = -1;
    Job->File[0] = 0;
    LeaveCriticalSection(&Job->Lock);

    if (Job->Engine)
    {
        Tell(Job, TRUE);
        FreeEngine(Job->Engine);
        Job->Engine = NULL;
    }
}

/* Words *********************************************************************/

void
Defrag_SizeText(uint64_t Bytes, PWSTR Text, size_t Count)
{
    StrFormatByteSizeW(Bytes, Text, (UINT)Count);
}

static PCWSTR
DayText(const FILETIME *When)
{
    FILETIME Local;
    SYSTEMTIME Then, Now;

    GetLocalTime(&Now);
    if (FileTimeToLocalFileTime(When, &Local) && FileTimeToSystemTime(&Local, &Then) &&
        Then.wYear == Now.wYear && Then.wMonth == Now.wMonth && Then.wDay == Now.wDay)
        return L"today";
    return L"a short while ago";
}

void
Defrag_Summary(DEFRAG *Job, PWSTR Text, size_t Count)
{
    const STATS *Stats = &Job->Stats;
    BOOL Ssd = Job->Volume.Kind == KIND_SSD;
    WCHAR Size[32], Extra[160] = L"";

    EnterCriticalSection(&Job->Lock);
    if (Stats->SharedBroken)
        StringCchPrintfW(Extra, _countof(Extra), L" %I64u more stay as they are, because a paw print or the system needs them where they are.", Stats->SharedBroken);

    switch (Job->Result)
    {
        case RESULT_ANALYZED:
            if (Ssd)
                StringCchCopyW(Text, Count, L"An SSD finds every file equally fast, so nothing has to be moved. Clean Up tells it which room is free.");
            else if (Stats->BrokenFiles)
                StringCchPrintfW(Text, Count, L"%I64u of %I64u files are in pieces.%s", Stats->BrokenFiles, Stats->Files, Extra);
            else
                StringCchPrintfW(Text, Count, L"All tidy: every file that can be moved is in one piece.%s", Extra);
            break;

        case RESULT_DONE:
            if (Ssd)
            {
                Defrag_SizeText(Stats->Cleaned, Size, _countof(Size));
                StringCchPrintfW(Text, Count, L"All clean. The SSD now knows about %s of free room. No file was moved.", Size);
            }
            else
            {
                Defrag_SizeText(Stats->MovedBytes, Size, _countof(Size));
                StringCchPrintfW(Text, Count, L"Done. %I64u files are back in one piece, %I64u moved up to fill gaps (%s in all).%s",
                                 Stats->Joined, Stats->Packed, Size, Extra);
            }
            if (Stats->NoRoomFiles)
                StringCchCatW(Text, Count, L" Some files are still in pieces, see the report.");
            break;

        case RESULT_TIDY:
            if (Ssd)
                StringCchPrintfW(Text, Count, L"All tidy, last cleaned %s. There was nothing to do, so nothing was done.", DayText(&Job->Volume.LastRun));
            else if (Stats->BrokenFiles)
                StringCchPrintfW(Text, Count, L"%I64u files are still in pieces: there's no gap big enough for them. Free some room and try again.%s",
                                 Stats->BrokenFiles, Extra);
            else
                StringCchPrintfW(Text, Count, L"All tidy. There was nothing to do, so nothing was moved.%s", Extra);
            break;

        case RESULT_STOPPED:
            StringCchCopyW(Text, Count, L"Stopped. Everything moved so far stays moved, and every file is whole.");
            break;

        case RESULT_FAILED:
            if (Job->Error == ERROR_BUSY)
                StringCchCopyW(Text, Count, L"Something on this drive is open. Close the programs that use it and try again.");
            else if (Job->Error == ERROR_ACCESS_DENIED || Job->Error == ERROR_PRIVILEGE_NOT_HELD)
                StringCchCopyW(Text, Count, L"Only an administrator of this PC can do that.");
            else
                StringCchPrintfW(Text, Count, L"That didn't work, and your files are as they were. (Error %lu)", Job->Error);
            break;

        default:
            Text[0] = 0;
    }
    LeaveCriticalSection(&Job->Lock);
}
