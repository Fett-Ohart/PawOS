/*
 * PROJECT:     PawOS exFAT formatting and checking
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the format and disk check tools call
 */

#include <stdio.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#define NTOS_MODE_USER
#include <ndk/iofuncs.h>
#include <ndk/kefuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <fslib/exfatlib.h>

#include "exdisk.h"

#define NDEBUG
#include <debug.h>

typedef struct
{
    HANDLE Handle;
    PFMIFSCALLBACK Callback;
    ULONG Percent;
    NTSTATUS Status;
} CONTEXT_EX;

static int DiskRead(void *ctx, uint64_t off, void *buf, uint32_t len)
{
    CONTEXT_EX *c = ctx;
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER Pos;

    Pos.QuadPart = off;
    c->Status = NtReadFile(c->Handle, NULL, NULL, NULL, &Iosb, buf, len, &Pos, NULL);
    if (NT_SUCCESS(c->Status) && Iosb.Information != len) c->Status = STATUS_END_OF_FILE;
    if (!NT_SUCCESS(c->Status)) DPRINT1("exfat: reading at %I64x: 0x%08lx\n", off, c->Status);
    return !NT_SUCCESS(c->Status);
}

static int DiskWrite(void *ctx, uint64_t off, const void *buf, uint32_t len)
{
    CONTEXT_EX *c = ctx;
    IO_STATUS_BLOCK Iosb;
    LARGE_INTEGER Pos;

    Pos.QuadPart = off;
    c->Status = NtWriteFile(c->Handle, NULL, NULL, NULL, &Iosb, (PVOID)buf, len, &Pos, NULL);
    if (!NT_SUCCESS(c->Status)) DPRINT1("exfat: writing at %I64x: 0x%08lx\n", off, c->Status);
    return !NT_SUCCESS(c->Status);
}

static int DiskFlush(void *ctx)
{
    CONTEXT_EX *c = ctx;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status = NtFlushBuffersFile(c->Handle, &Iosb);
    /* many sticks don't know this command and simply write everything at once */
    return Status == STATUS_NO_SUCH_DEVICE || Status == STATUS_DEVICE_NOT_CONNECTED || Status == STATUS_IO_DEVICE_ERROR;
}

static void *MemAlloc(void *ctx, size_t len) { return RtlAllocateHeap(RtlGetProcessHeap(), 0, len); }
static void MemFree(void *ctx, void *p) { RtlFreeHeap(RtlGetProcessHeap(), 0, p); }

static int Progress(void *ctx, unsigned percent)
{
    CONTEXT_EX *c = ctx;
    if (percent == c->Percent) return 0;
    c->Percent = percent;
    if (c->Callback) c->Callback(PROGRESS, 0, &c->Percent);
    return 0;
}

static NTSTATUS
Ioctl(HANDLE Handle, ULONG Code, PVOID In, ULONG InLen, PVOID Out, ULONG OutLen)
{
    IO_STATUS_BLOCK Iosb;
    return NtDeviceIoControlFile(Handle, NULL, NULL, NULL, &Iosb, Code, In, InLen, Out, OutLen);
}

static NTSTATUS
Fsctl(HANDLE Handle, ULONG Code)
{
    IO_STATUS_BLOCK Iosb;
    return NtFsControlFile(Handle, NULL, NULL, NULL, &Iosb, Code, NULL, 0, NULL, 0);
}

static BOOLEAN
OpenVolume(PUNICODE_STRING Name, BOOLEAN Write, EXDISK *d, CONTEXT_EX *c)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    GET_LENGTH_INFORMATION Length;
    DISK_GEOMETRY Geometry;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&c->Handle, FILE_GENERIC_READ | (Write ? FILE_GENERIC_WRITE : 0) | SYNCHRONIZE, &ObjectAttributes, &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_ALERT);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("exfat: opening %wZ: 0x%08lx\n", Name, Status);
        return FALSE;
    }
    Status = Ioctl(c->Handle, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &Geometry, sizeof(Geometry));
    if (NT_SUCCESS(Status)) Status = Ioctl(c->Handle, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Length, sizeof(Length));
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("exfat: size of %wZ: 0x%08lx\n", Name, Status);
        NtClose(c->Handle);
        return FALSE;
    }
    d->ctx = c;
    d->sect = Geometry.BytesPerSector;
    d->size = Length.Length.QuadPart;
    d->read = DiskRead;
    d->write = DiskWrite;
    d->flush = DiskFlush;
    d->alloc = MemAlloc;
    d->free = MemFree;
    d->progress = Progress;
    return TRUE;
}

BOOLEAN
NTAPI
ExfatFormat(
    IN PUNICODE_STRING DriveRoot,
    IN PFMIFSCALLBACK Callback,
    IN BOOLEAN QuickFormat,
    IN BOOLEAN BackwardCompatible,
    IN MEDIA_TYPE MediaType,
    IN PUNICODE_STRING Label,
    IN ULONG ClusterSize)
{
    PARTITION_INFORMATION_EX Part;
    CONTEXT_EX Context = { NULL, Callback, ~0u, STATUS_SUCCESS };
    LARGE_INTEGER Time;
    EXDISK Disk;
    BOOLEAN HavePart;
    ULONG i, Chars = Label ? Label->Length / sizeof(WCHAR) : 0;
    int err;

    UNREFERENCED_PARAMETER(BackwardCompatible);
    UNREFERENCED_PARAMETER(MediaType);

    if (Chars > 11) Chars = 11;
    for (i = 0; i < Chars; i++)
    {
        /* the same letters that aren't allowed in file names */
        if (Label->Buffer[i] < 32 || wcschr(L"\"*/:<>?\\|", Label->Buffer[i])) return FALSE;
    }
    if (!OpenVolume(DriveRoot, TRUE, &Disk, &Context)) return FALSE;
    HavePart = NT_SUCCESS(Ioctl(Context.Handle, IOCTL_DISK_GET_PARTITION_INFO_EX, NULL, 0, &Part, sizeof(Part)));

    /* An open folder window is no reason to refuse: whoever formats wants everything gone */
    if (!NT_SUCCESS(Fsctl(Context.Handle, FSCTL_LOCK_VOLUME)))
    {
        DPRINT1("exfat: %wZ is in use, letting go of it anyway\n", DriveRoot);
        Fsctl(Context.Handle, FSCTL_DISMOUNT_VOLUME);
    }

    NtQuerySystemTime(&Time);
    err = exd_format(&Disk, ClusterSize, HavePart ? Part.StartingOffset.QuadPart : 0,
                     (ULONG)(Time.QuadPart >> 16) ^ Time.LowPart, (const uint16_t *)(Label ? Label->Buffer : NULL), Chars, !QuickFormat);
    if (err) DPRINT1("exfat: formatting %wZ: %d, 0x%08lx\n", DriveRoot, err, Context.Status);

    /* Old partition tables say what's inside; other systems and cameras look at it.
     * (A stick without partitions has none: the first sector belongs to the file system.) */
    if (!err && HavePart && Part.PartitionStyle == PARTITION_STYLE_MBR && Part.StartingOffset.QuadPart &&
        Part.Mbr.PartitionType != PARTITION_IFS && Part.Mbr.PartitionType != PARTITION_ENTRY_UNUSED)
    {
        SET_PARTITION_INFORMATION Set;
        NTSTATUS Status;
        Set.PartitionType = PARTITION_IFS;
        Status = Ioctl(Context.Handle, IOCTL_DISK_SET_PARTITION_INFO, &Set, sizeof(Set), NULL, 0);
        if (!NT_SUCCESS(Status)) DPRINT1("exfat: partition type of %wZ: 0x%08lx\n", DriveRoot, Status);
    }

    Fsctl(Context.Handle, FSCTL_DISMOUNT_VOLUME);
    Fsctl(Context.Handle, FSCTL_UNLOCK_VOLUME);
    NtClose(Context.Handle);
    if (err == EXD_CLUSTER && Callback) Callback(CLUSTERSIZETOOSMALL, 0, NULL);
    return !err;
}

static VOID
Say(PFMIFSCALLBACK Callback, PCSTR Format, ...)
{
    TEXTOUTPUT Out;
    CHAR Text[256];
    va_list Args;

    va_start(Args, Format);
    _vsnprintf(Text, sizeof(Text) - 1, Format, Args);
    va_end(Args);
    Text[sizeof(Text) - 1] = 0;
    Out.Lines = 1;
    Out.Output = Text;
    if (Callback) Callback(OUTPUT, 0, &Out);
}

BOOLEAN
NTAPI
ExfatChkdsk(
    IN PUNICODE_STRING DriveRoot,
    IN PFMIFSCALLBACK Callback,
    IN BOOLEAN FixErrors,
    IN BOOLEAN Verbose,
    IN BOOLEAN CheckOnlyIfDirty,
    IN BOOLEAN ScanDrive,
    IN PVOID pUnknown1,
    IN PVOID pUnknown2,
    IN PVOID pUnknown3,
    IN PVOID pUnknown4,
    IN PULONG ExitStatus)
{
    CONTEXT_EX Context = { NULL, Callback, ~0u, STATUS_SUCCESS };
    BOOLEAN Locked = FALSE;
    ULONG Problems;
    EXDREPORT r;
    EXDISK Disk;
    int err;

    *ExitStatus = (ULONG)STATUS_DISK_CORRUPT_ERROR;
    if (!OpenVolume(DriveRoot, FixErrors, &Disk, &Context)) return FALSE;
    if (FixErrors)
    {
        Locked = NT_SUCCESS(Fsctl(Context.Handle, FSCTL_LOCK_VOLUME));
        if (!Locked)
        {
            /* Repairing below open files would do harm. Looking doesn't. */
            Say(Callback, "The drive is in use, so nothing can be repaired now. Close everything that uses it and try again.\n");
            FixErrors = FALSE;
        }
    }
    err = exd_check(&Disk, FixErrors, CheckOnlyIfDirty, &r);
    if (Locked)
    {
        /* whatever the driver had in memory may be out of date */
        if (r.fixed) Fsctl(Context.Handle, FSCTL_DISMOUNT_VOLUME);
        Fsctl(Context.Handle, FSCTL_UNLOCK_VOLUME);
    }
    NtClose(Context.Handle);

    if (err)
    {
        Say(Callback, err == EXD_IO ? "The drive could not be read or written.\n" : err == EXD_NOMEM ? "Not enough memory.\n" : "This does not look like an exFAT drive any more.\n");
        return FALSE;
    }
    Problems = r.damaged + r.twins + r.crossed + r.cut + r.tails + r.unmarked + r.boot_bad;
    if (r.files || r.dirs || !CheckOnlyIfDirty) Say(Callback, "%lu files in %lu folders.\n", r.files, r.dirs + 1);
    if (r.boot_bad) Say(Callback, "The start of the drive was damaged%s.\n", FixErrors ? " and is repaired from its copy" : "");
    if (r.twins) Say(Callback, "%lu files had two names after an interrupted rename%s.\n", r.twins, FixErrors ? ", one is left" : "");
    if (r.cut) Say(Callback, "%lu files end too early%s.\n", r.cut, FixErrors ? ", their size is right now" : "");
    if (r.tails) Say(Callback, "%lu files had too much space%s.\n", r.tails, FixErrors ? ", it is free again" : "");
    if (r.lost) Say(Callback, "%I64u KB were marked as used, but belong to no file%s.\n", (ULONGLONG)r.lost * r.cluster / 1024, FixErrors && !r.left ? ". They are free again" : "");
    if (r.unmarked) Say(Callback, "Some files were not marked as used space%s.\n", FixErrors && !r.left ? ", now they are" : "");
    if (r.left) Say(Callback, "%lu problems could not be repaired. Copy your files to another drive, then format this one.\n", r.left);
    else if (!Problems && !r.lost) Say(Callback, "No problems found.\n");
    *ExitStatus = r.left || (!FixErrors && Problems) ? (ULONG)STATUS_DISK_CORRUPT_ERROR : (ULONG)STATUS_SUCCESS;
    return TRUE;
}
