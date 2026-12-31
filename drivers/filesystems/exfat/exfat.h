/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The part that talks to the kernel: main header
 *
 * Locks, in the order they are taken:
 *   Vcb->Lock      which files are open, names, mounting. Exclusive for open, close, rename...
 *   Fcb->Main      sizes and contents of a file, for everything a program asks for
 *   Fcb->Paging    held by paging I/O, exclusive while the size changes
 *   Fcb->ExtendLock only one paging write at a time may move the valid data length
 *   Vcb->Core      every call into core/ and what it keeps in memory. Nothing is taken after it.
 */

#ifndef _EXFAT_H_
#define _EXFAT_H_

#include "core/exfat_core.h"
#include <ntdddisk.h>
#include <pseh/pseh2.h>

#define EX_TAG 'tafX'
#define EX_TAG_VPB ' BPV'        /* the kernel frees it and checks this */

#define NODE_FILE   1       /* a file or directory */
#define NODE_VOLUME 2       /* the volume itself, opened as "\\.\X:" */

typedef struct _FCB
{
    FSRTL_ADVANCED_FCB_HEADER Header;
    SECTION_OBJECT_POINTERS Sop;
    FAST_MUTEX HeaderMutex;
    ERESOURCE Main, Paging, ExtendLock;
    struct _VCB *Vcb;
    struct _FCB *Parent;
    LIST_ENTRY Children;            /* files below that are in memory */
    LIST_ENTRY Link;                /* in the parent's Children */
    ULONG Refs;                     /* file objects + children */
    ULONG Handles;                  /* open handles */
    SHARE_ACCESS Share;
    FILE_LOCK FileLock;
    BOOLEAN DeletePending;
    BOOLEAN Written;                /* since it was opened */
    EXNODE Node;
    UNICODE_STRING Name;            /* without the path */
} FCB, *PFCB;

typedef struct _CCB
{
    BOOLEAN DeleteOnClose;
    BOOLEAN AllowExtendedDasd;
    BOOLEAN PatternSet, MatchAll;
    BOOLEAN UserTimeM;              /* date set by the program, leave it alone */
    BOOLEAN CleanedUp;
    ULONG Index;                    /* directories: 0 ".", 1 "..", then entry index + 2 */
    UNICODE_STRING Pattern;
    UNICODE_STRING NotifyPath;      /* what a program watches for changes */
} CCB, *PCCB;

typedef struct _VCB
{
    EXVOL Vol;                      /* first, os_ functions rely on it */
    PDEVICE_OBJECT Device;          /* ours */
    PDEVICE_OBJECT Target;          /* the drive */
    PVPB Vpb, SpareVpb;
    LIST_ENTRY Link;                /* in ExGlobal.Volumes */
    ERESOURCE Lock, Core;
    PFCB Root;
    FCB VolumeFcb;
    ULONG FileCount;                /* file objects */
    ULONG Handles;                  /* open handles, volume handles included */
    PFILE_OBJECT LockedBy;
    BOOLEAN Gone;                   /* pulled out, or another medium is in the reader */
    BOOLEAN Dismounted;             /* nothing new may be opened */
    BOOLEAN Deleted;
    BOOLEAN LossReported;
    BOOLEAN NoFlush;                /* the device doesn't know that command */
    BOOLEAN Verifying;              /* mounting: read whatever is in there */
    ULONG DevSector;
    NTSTATUS LastError;
    LIST_ENTRY NotifyList;
    PNOTIFY_SYNC NotifySync;
    /* writing changes to the device soon after they were made */
    KTIMER Timer;
    KDPC Dpc;
    WORK_QUEUE_ITEM Work;
    LONG TimerOn;
    BOOLEAN StopTimer;
} VCB, *PVCB;

typedef struct _EXGLOBAL
{
    PDRIVER_OBJECT Driver;
    PDEVICE_OBJECT FsDevice;
    ERESOURCE Lock;
    LIST_ENTRY Volumes;
    CACHE_MANAGER_CALLBACKS CacheCallbacks;
    FAST_IO_DISPATCH FastIo;
} EXGLOBAL;
extern EXGLOBAL ExGlobal;

#define LOCK_EX(r) ExAcquireResourceExclusiveLite(&(r), TRUE)
#define LOCK_SH(r) ExAcquireResourceSharedLite(&(r), TRUE)
#define UNLOCK(r)  ExReleaseResourceLite(&(r))

#define IS_DIR(f) (!!((f)->Node.attr & EXATTR_DIR))

/* block.c */
NTSTATUS ExReadWrite(PVCB Vcb, BOOLEAN Write, ULONGLONG Offset, PVOID Buffer, ULONG Length);
NTSTATUS ExReadWriteMdl(PVCB Vcb, BOOLEAN Write, ULONGLONG Offset, PMDL Mdl, ULONG MdlOffset, ULONG Length);
NTSTATUS ExIoctl(PDEVICE_OBJECT Device, ULONG Code, PVOID In, ULONG InLen, PVOID Out, ULONG OutLen);
NTSTATUS ExStatus(PVCB Vcb, int Result);
VOID ExUpdateTimeZone(PVCB Vcb);

/* fcb.c */
VOID ExInitFcb(PFCB Fcb, PVCB Vcb, CSHORT Type);
VOID ExUninitFcb(PFCB Fcb);
PFCB ExFindChild(PFCB Dir, ULONG Entry);
PFCB ExNewChild(PFCB Dir, const EXINFO *Info);
VOID ExDerefFcb(PFCB Fcb);
NTSTATUS ExSetFcbName(PFCB Fcb, PCWCH Name, ULONG Chars);
NTSTATUS ExBuildPath(PFCB Fcb, PUNICODE_STRING Path);
VOID ExNotify(PFCB Fcb, ULONG Filter, ULONG Action);
VOID ExSizesFromNode(PFCB Fcb);
ULONG ExNtAttributes(const EXNODE *Node);

/* volume.c */
NTSTATUS ExFsControl(PDEVICE_OBJECT Device, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS ExPnp(PDEVICE_OBJECT Device, PIRP Irp, PIO_STACK_LOCATION Stack, PBOOLEAN Completed);
NTSTATUS ExFlushVolume(PVCB Vcb, BOOLEAN MarkClean);
VOID ExDismount(PVCB Vcb);
VOID ExCheckDelete(PVCB Vcb, ULONG Residual);
VOID ExArmTimer(PVCB Vcb);
NTSTATUS ExCheckMedium(PVCB Vcb);
IO_WORKITEM_ROUTINE ExDelayedClose;

/* create.c, close.c, rw.c, info.c, dir.c, volinfo.c */
NTSTATUS ExCreate(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS ExCleanup(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS ExClose(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS ExRead(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS ExWrite(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS ExFlushFile(PVCB Vcb, PFCB Fcb);
NTSTATUS ExFlush(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS ExSetSize(PFCB Fcb, PFILE_OBJECT FileObject, ULONGLONG Size);
NTSTATUS ExSetAllocation(PFCB Fcb, ULONGLONG Size);
NTSTATUS ExQueryInfo(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS ExSetInfo(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS ExDirControl(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack, PBOOLEAN Completed);
NTSTATUS ExQueryVolumeInfo(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack);
NTSTATUS ExSetVolumeInfo(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack);
FAST_IO_POSSIBLE ExFastIoState(PFCB Fcb);
VOID ExInitFastIo(VOID);

PVOID ExIrpBuffer(PIRP Irp);
NTSTATUS ExLockIrpBuffer(PIRP Irp, ULONG Length, LOCK_OPERATION Operation);

#endif
