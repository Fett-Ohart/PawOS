/*
 * PROJECT:     PawOS exFAT driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Mounting, dismounting, locking, and what happens when a stick is pulled out
 */

#include "exfat.h"
#include <mountmgr.h>
#define NDEBUG
#include <debug.h>

/* So long after a change it is written; after the same time without changes the volume is
 * marked as clean. Then pulling the stick does no harm at all. */
#define COMMIT_DELAY_MS 700

static WORKER_THREAD_ROUTINE ExCommitWork;

VOID
ExArmTimer(PVCB Vcb)
{
    LARGE_INTEGER Due;

    if (Vcb->StopTimer || InterlockedExchange(&Vcb->TimerOn, 1)) return;
    Due.QuadPart = -10000LL * COMMIT_DELAY_MS;
    KeSetTimer(&Vcb->Timer, Due, &Vcb->Dpc);
}

static VOID NTAPI
ExTimerDpc(PKDPC Dpc, PVOID Context, PVOID Arg1, PVOID Arg2)
{
    PVCB Vcb = Context;
    ExQueueWorkItem(&Vcb->Work, DelayedWorkQueue);
}

static VOID NTAPI
ExCommitWork(PVOID Context)
{
    PVCB Vcb = Context;
    BOOLEAN Again = FALSE;
    int err;

    FsRtlEnterFileSystem();
    LOCK_EX(Vcb->Core);
    if (!Vcb->Gone && !Vcb->Dismounted && !Vcb->Vol.readonly)
    {
        if (Vcb->Vol.changed || Vcb->Vol.need_flush)
        {
            err = exfat_commit(&Vcb->Vol);
            Again = TRUE;
        }
        else err = exfat_mark_clean(&Vcb->Vol);
        if (err)
        {
            DPRINT1("exfat: writing the directories failed: %d\n", err);
            Again = !Vcb->Gone;
        }
    }
    InterlockedExchange(&Vcb->TimerOn, 0);
    if (Again && !Vcb->StopTimer) ExArmTimer(Vcb);
    UNLOCK(Vcb->Core);
    FsRtlExitFileSystem();
}

static VOID
ExStopTimer(PVCB Vcb)
{
    LARGE_INTEGER Wait;

    Vcb->StopTimer = TRUE;
    Wait.QuadPart = -10000LL * 10;
    if (!KeCancelTimer(&Vcb->Timer))
        while (Vcb->TimerOn) KeDelayExecutionThread(KernelMode, FALSE, &Wait);
    /* let the worker get out of its lock */
    LOCK_EX(Vcb->Core);
    UNLOCK(Vcb->Core);
}

static NTSTATUS
ExFlushTree(PVCB Vcb, PFCB Dir)
{
    PLIST_ENTRY e;
    NTSTATUS Status = STATUS_SUCCESS, s;

    for (e = Dir->Children.Flink; e != &Dir->Children; e = e->Flink)
    {
        PFCB Fcb = CONTAINING_RECORD(e, FCB, Link);
        if (IS_DIR(Fcb)) s = ExFlushTree(Vcb, Fcb);
        else
        {
            LOCK_EX(Fcb->Main);
            s = ExFlushFile(Vcb, Fcb);
            UNLOCK(Fcb->Main);
        }
        if (!NT_SUCCESS(s)) Status = s;
    }
    return Status;
}

/* Vcb->Lock exclusive */
NTSTATUS
ExFlushVolume(PVCB Vcb, BOOLEAN MarkClean)
{
    NTSTATUS Status, s;

    if (Vcb->Gone || Vcb->Dismounted || Vcb->Vol.readonly) return STATUS_SUCCESS;
    Status = ExFlushTree(Vcb, Vcb->Root);
    LOCK_EX(Vcb->Core);
    s = ExStatus(Vcb, MarkClean ? exfat_mark_clean(&Vcb->Vol) : exfat_commit(&Vcb->Vol));
    UNLOCK(Vcb->Core);
    return NT_SUCCESS(Status) ? s : Status;
}

/* Throw closed files out of the cache, so that nobody holds on to the volume */
static BOOLEAN
ExPurgeOne(PFCB Dir)
{
    PLIST_ENTRY e;
    BOOLEAN Done;

    for (e = Dir->Children.Flink; e != &Dir->Children; e = e->Flink)
    {
        PFCB Fcb = CONTAINING_RECORD(e, FCB, Link);
        if (ExPurgeOne(Fcb)) return TRUE;
        if (IS_DIR(Fcb) || Fcb->Handles || !(Fcb->Sop.DataSectionObject || Fcb->Sop.ImageSectionObject || Fcb->Sop.SharedCacheMap)) continue;
        Fcb->Refs++;
        MmFlushImageSection(&Fcb->Sop, MmFlushForWrite);
        CcPurgeCacheSection(&Fcb->Sop, NULL, 0, FALSE);
        MmForceSectionClosed(&Fcb->Sop, TRUE);
        Done = !(Fcb->Sop.DataSectionObject || Fcb->Sop.ImageSectionObject);
        ExDerefFcb(Fcb);
        if (Done) return TRUE;      /* the list may have changed, start again */
    }
    return FALSE;
}

/* Vcb->Lock exclusive; it is let go for moments. Mine = handles the caller has himself. */
static NTSTATUS
ExMakeAlone(PVCB Vcb, ULONG Mine)
{
    LARGE_INTEGER Wait;
    ULONG Try;

    if (Vcb->Handles > Mine) return STATUS_ACCESS_DENIED;
    ExFlushVolume(Vcb, TRUE);
    for (Try = 0; Try < 20 && Vcb->FileCount > Mine; Try++)
    {
        ULONG Limit = 10000;
        while (Limit-- && ExPurgeOne(Vcb->Root));
        if (Vcb->FileCount <= Mine) break;
        UNLOCK(Vcb->Lock);
        Wait.QuadPart = -10000LL * 50;
        KeDelayExecutionThread(KernelMode, FALSE, &Wait);
        LOCK_EX(Vcb->Lock);
        if (Vcb->Handles > Mine) return STATUS_ACCESS_DENIED;
    }
    if (Vcb->FileCount > Mine)
    {
        DPRINT1("exfat: still %lu files in memory\n", Vcb->FileCount);
        return STATUS_ACCESS_DENIED;
    }
    return ExFlushVolume(Vcb, TRUE);
}

/* Vcb->Lock exclusive. From now on the drive can be mounted anew. */
VOID
ExDismount(PVCB Vcb)
{
    KIRQL Irql;
    PVPB Vpb = Vcb->Vpb;

    if (Vcb->Dismounted) return;
    Vcb->Dismounted = TRUE;
    LOCK_EX(Vcb->Core);
    Vcb->Vol.readonly = 1;
    UNLOCK(Vcb->Core);
    IoAcquireVpbSpinLock(&Irql);
    Vpb->Flags &= ~(VPB_MOUNTED | VPB_LOCKED);
    if (Vpb->RealDevice->Vpb == Vpb && Vcb->SpareVpb)
    {
        RtlZeroMemory(Vcb->SpareVpb, sizeof(VPB));
        Vcb->SpareVpb->Type = IO_TYPE_VPB;
        Vcb->SpareVpb->Size = sizeof(VPB);
        Vcb->SpareVpb->RealDevice = Vpb->RealDevice;
        Vcb->SpareVpb->Flags = Vpb->Flags & VPB_REMOVE_PENDING;
        Vpb->RealDevice->Vpb = Vcb->SpareVpb;
        Vcb->SpareVpb = NULL;
    }
    Vpb->Flags |= VPB_PERSISTENT;       /* ours to free now */
    IoReleaseVpbSpinLock(Irql);
}

/* Let go of the volume when it's dismounted and nobody uses it. No locks held.
 * Residual: 1 inside of a create, which holds the VPB itself. */
VOID
ExCheckDelete(PVCB Vcb, ULONG Residual)
{
    KIRQL Irql;
    BOOLEAN Delete = FALSE, FreeVpb = FALSE;

    if (!Vcb->Gone && !Vcb->Dismounted) return;
    LOCK_EX(ExGlobal.Lock);
    if (Vcb->Deleted)
    {
        UNLOCK(ExGlobal.Lock);
        return;
    }
    LOCK_EX(Vcb->Lock);
    ExDismount(Vcb);
    if (!Vcb->FileCount)
    {
        IoAcquireVpbSpinLock(&Irql);
        if (Vcb->Vpb->ReferenceCount <= Residual)
        {
            Delete = TRUE;
            Vcb->Vpb->DeviceObject = NULL;
            Vcb->Vpb->Flags &= ~VPB_PERSISTENT;
            FreeVpb = !Vcb->Vpb->ReferenceCount && Vcb->Vpb->RealDevice->Vpb != Vcb->Vpb;
        }
        IoReleaseVpbSpinLock(Irql);
    }
    if (Delete)
    {
        Vcb->Deleted = TRUE;
        RemoveEntryList(&Vcb->Link);
    }
    UNLOCK(Vcb->Lock);
    UNLOCK(ExGlobal.Lock);
    if (!Delete) return;

    DPRINT1("exfat: volume %08x is gone\n", Vcb->Vol.serial);
    ExStopTimer(Vcb);
    exfat_node_free(&Vcb->Root->Node);
    ExUninitFcb(Vcb->Root);
    ExFreePoolWithTag(Vcb->Root, EX_TAG);
    ExUninitFcb(&Vcb->VolumeFcb);
    exfat_unmount(&Vcb->Vol);
    FsRtlNotifyUninitializeSync(&Vcb->NotifySync);
    if (Vcb->SpareVpb) ExFreePool(Vcb->SpareVpb);
    if (FreeVpb) ExFreePool(Vcb->Vpb);
    ExDeleteResourceLite(&Vcb->Lock);
    ExDeleteResourceLite(&Vcb->Core);
    ObDereferenceObject(Vcb->Target);
    IoDeleteDevice(Vcb->Device);
}

static NTSTATUS
ExMount(PIO_STACK_LOCATION Stack)
{
    PDEVICE_OBJECT Target = Stack->Parameters.MountVolume.DeviceObject, Device;
    PVPB Vpb = Stack->Parameters.MountVolume.Vpb;
    GET_LENGTH_INFORMATION Length;
    DISK_GEOMETRY Geometry;
    NTSTATUS Status;
    EXINFO Info;
    PVCB Vcb;
    u8 LabelLength;
    int err;

    Status = ExIoctl(Target, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &Geometry, sizeof(Geometry));
    if (!NT_SUCCESS(Status)) return Status;
    if (Geometry.BytesPerSector < 512 || Geometry.BytesPerSector > 4096 || (Geometry.BytesPerSector & (Geometry.BytesPerSector - 1)))
        return STATUS_UNRECOGNIZED_VOLUME;
    if (!NT_SUCCESS(ExIoctl(Target, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &Length, sizeof(Length)))) Length.Length.QuadPart = 0;

    Status = IoCreateDevice(ExGlobal.Driver, sizeof(VCB), NULL, FILE_DEVICE_DISK_FILE_SYSTEM, 0, FALSE, &Device);
    if (!NT_SUCCESS(Status)) return Status;
    Vcb = Device->DeviceExtension;
    RtlZeroMemory(Vcb, sizeof(*Vcb));
    Vcb->Device = Device;
    Vcb->Target = Target;
    Vcb->Vpb = Vpb;
    Vcb->DevSector = Geometry.BytesPerSector;
    Vcb->Verifying = TRUE;
    ObReferenceObject(Target);
    ExInitializeResourceLite(&Vcb->Lock);
    ExInitializeResourceLite(&Vcb->Core);
    InitializeListHead(&Vcb->NotifyList);
    FsRtlNotifyInitializeSync(&Vcb->NotifySync);
    KeInitializeTimer(&Vcb->Timer);
    KeInitializeDpc(&Vcb->Dpc, ExTimerDpc, Vcb);
    ExInitializeWorkItem(&Vcb->Work, ExCommitWork, Vcb);
    ExInitFcb(&Vcb->VolumeFcb, Vcb, NODE_VOLUME);

    err = exfat_mount(&Vcb->Vol, NULL, Length.Length.QuadPart,
                      ExIoctl(Target, IOCTL_DISK_IS_WRITABLE, NULL, 0, NULL, 0) == STATUS_MEDIA_WRITE_PROTECTED);
    if (!err && Vcb->Vol.sect < Vcb->DevSector) err = EX_CORRUPT;
    if (err)
    {
        Status = err == EX_IO || err == EX_NOMEM ? ExStatus(Vcb, err) : STATUS_UNRECOGNIZED_VOLUME;
        if (err != EX_NOTEXFAT) DPRINT1("exfat: can't open this volume: %d, 0x%08lx\n", err, Status);
        goto Fail;
    }
    Vcb->SpareVpb = ExAllocatePoolWithTag(NonPagedPool, sizeof(VPB), EX_TAG_VPB);
    Vcb->Root = ExAllocatePoolWithTag(NonPagedPool, sizeof(FCB), EX_TAG);
    if (!Vcb->SpareVpb || !Vcb->Root)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }
    RtlZeroMemory(Vcb->SpareVpb, sizeof(VPB));

    /* The core has a root of its own already. Work with the one inside our FCB. */
    ExInitFcb(Vcb->Root, Vcb, NODE_FILE);
    RtlZeroMemory(&Info, sizeof(Info));
    Info.attr = EXATTR_DIR;
    Info.size = Info.valid = Vcb->Vol.root.size;
    Info.first = Vcb->Vol.root.first;
    exfat_node_init(&Vcb->Root->Node, &Vcb->Vol.root, &Info);
    Vcb->Root->Node.parent = NULL;
    Vcb->Root->Node.is_root = 1;
    Vcb->Vol.top = &Vcb->Root->Node;
    Vcb->Root->Refs = 1;
    ExSizesFromNode(Vcb->Root);

    Vpb->SerialNumber = Vcb->Vol.serial;
    exfat_get_label(&Vcb->Vol, (u16 *)Vpb->VolumeLabel, &LabelLength);
    Vpb->VolumeLabelLength = LabelLength * sizeof(WCHAR);
    ExUpdateTimeZone(Vcb);

    Vcb->Verifying = FALSE;
    Target->Flags &= ~DO_VERIFY_VOLUME;
    Vpb->DeviceObject = Device;
    Device->Vpb = NULL;
    Device->StackSize = Target->StackSize + 1;
    if (Target->AlignmentRequirement > Device->AlignmentRequirement) Device->AlignmentRequirement = Target->AlignmentRequirement;
    LOCK_EX(ExGlobal.Lock);
    InsertTailList(&ExGlobal.Volumes, &Vcb->Link);
    UNLOCK(ExGlobal.Lock);
    Device->Flags &= ~DO_DEVICE_INITIALIZING;
    DPRINT1("exfat: volume %08x, %I64u MB, clusters of %u bytes%s%s\n", Vcb->Vol.serial, Vcb->Vol.vol_bytes >> 20, Vcb->Vol.csize,
            Vcb->Vol.readonly ? ", read only" : "", Vcb->Vol.was_dirty ? ", not cleanly removed" : "");
    return STATUS_SUCCESS;

Fail:
    exfat_unmount(&Vcb->Vol);
    if (Vcb->SpareVpb) ExFreePool(Vcb->SpareVpb);
    if (Vcb->Root) ExFreePoolWithTag(Vcb->Root, EX_TAG);
    ExUninitFcb(&Vcb->VolumeFcb);
    FsRtlNotifyUninitializeSync(&Vcb->NotifySync);
    ExDeleteResourceLite(&Vcb->Lock);
    ExDeleteResourceLite(&Vcb->Core);
    ObDereferenceObject(Target);
    IoDeleteDevice(Device);
    return Status;
}

static NTSTATUS
ExVerify(PIO_STACK_LOCATION Stack)
{
    PVCB Vcb = Stack->Parameters.VerifyVolume.DeviceObject->DeviceExtension;
    NTSTATUS Status;

    if (Vcb->Deleted) return STATUS_WRONG_VOLUME;
    LOCK_EX(Vcb->Lock);
    if (Vcb->Dismounted || Vcb->Gone) Status = STATUS_WRONG_VOLUME;
    else if (!(Vcb->Target->Flags & DO_VERIFY_VOLUME)) Status = STATUS_SUCCESS;
    else Status = ExCheckMedium(Vcb);
    if (Vcb->Gone)
    {
        ExDismount(Vcb);
        if (Stack->Flags & SL_ALLOW_RAW_MOUNT) Status = STATUS_WRONG_VOLUME;
    }
    UNLOCK(Vcb->Lock);
    return Status;
}

static NTSTATUS
ExUserFsControl(PVCB Vcb, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    PFILE_OBJECT FileObject = Stack->FileObject;
    PFCB Fcb = FileObject->FsContext;
    PCCB Ccb = FileObject->FsContext2;
    ULONG Code = Stack->Parameters.FileSystemControl.FsControlCode;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Fcb || !Ccb) return STATUS_INVALID_PARAMETER;
    if (Code != FSCTL_IS_VOLUME_MOUNTED && Fcb != &Vcb->VolumeFcb) return STATUS_INVALID_DEVICE_REQUEST;

    switch (Code)
    {
        case FSCTL_IS_VOLUME_MOUNTED:
            return Vcb->Gone || Vcb->Dismounted ? STATUS_VOLUME_DISMOUNTED : STATUS_SUCCESS;

        case FSCTL_ALLOW_EXTENDED_DASD_IO:
            Ccb->AllowExtendedDasd = TRUE;
            return STATUS_SUCCESS;

        case FSCTL_LOCK_VOLUME:
            FsRtlNotifyVolumeEvent(FileObject, FSRTL_VOLUME_LOCK);
            LOCK_EX(Vcb->Lock);
            if (Vcb->LockedBy || Vcb->Dismounted) Status = STATUS_ACCESS_DENIED;
            else Status = ExMakeAlone(Vcb, 1);
            if (NT_SUCCESS(Status))
            {
                KIRQL Irql;
                Vcb->LockedBy = FileObject;
                IoAcquireVpbSpinLock(&Irql);
                Vcb->Vpb->Flags |= VPB_LOCKED;
                IoReleaseVpbSpinLock(Irql);
            }
            UNLOCK(Vcb->Lock);
            if (!NT_SUCCESS(Status)) FsRtlNotifyVolumeEvent(FileObject, FSRTL_VOLUME_LOCK_FAILED);
            return Status;

        case FSCTL_UNLOCK_VOLUME:
            LOCK_EX(Vcb->Lock);
            if (Vcb->LockedBy != FileObject) Status = STATUS_NOT_LOCKED;
            else
            {
                KIRQL Irql;
                Vcb->LockedBy = NULL;
                IoAcquireVpbSpinLock(&Irql);
                Vcb->Vpb->Flags &= ~VPB_LOCKED;
                IoReleaseVpbSpinLock(Irql);
            }
            UNLOCK(Vcb->Lock);
            if (NT_SUCCESS(Status)) FsRtlNotifyVolumeEvent(FileObject, FSRTL_VOLUME_UNLOCK);
            return Status;

        case FSCTL_DISMOUNT_VOLUME:
            FsRtlNotifyVolumeEvent(FileObject, FSRTL_VOLUME_DISMOUNT);
            LOCK_EX(Vcb->Lock);
            if (!Vcb->Dismounted)
            {
                ExFlushVolume(Vcb, TRUE);
                ExDismount(Vcb);
            }
            UNLOCK(Vcb->Lock);
            return STATUS_SUCCESS;

        case FSCTL_IS_VOLUME_DIRTY:
        {
            PULONG Out = Irp->AssociatedIrp.SystemBuffer;
            if (Stack->Parameters.FileSystemControl.OutputBufferLength < sizeof(ULONG)) return STATUS_BUFFER_TOO_SMALL;
            *Out = Vcb->Vol.was_dirty ? VOLUME_IS_DIRTY : 0;
            Irp->IoStatus.Information = sizeof(ULONG);
            return STATUS_SUCCESS;
        }

        case FSCTL_MARK_VOLUME_DIRTY:
            LOCK_EX(Vcb->Core);
            Status = ExStatus(Vcb, exfat_begin(&Vcb->Vol));
            if (NT_SUCCESS(Status)) Vcb->Vol.was_dirty = 1;
            UNLOCK(Vcb->Core);
            return Status;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

NTSTATUS
ExFsControl(PDEVICE_OBJECT Device, PIRP Irp, PIO_STACK_LOCATION Stack)
{
    switch (Stack->MinorFunction)
    {
        case IRP_MN_MOUNT_VOLUME:
            return Device == ExGlobal.FsDevice ? ExMount(Stack) : STATUS_INVALID_DEVICE_REQUEST;
        case IRP_MN_VERIFY_VOLUME:
            return ExVerify(Stack);
        case IRP_MN_USER_FS_REQUEST:
        case IRP_MN_KERNEL_CALL:
            if (Device != ExGlobal.FsDevice) return ExUserFsControl(Device->DeviceExtension, Irp, Stack);
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS NTAPI
ExPnpDone(PDEVICE_OBJECT DeviceObject, PIRP Irp, PVOID Context)
{
    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS
ExForwardAndWait(PVCB Vcb, PIRP Irp)
{
    KEVENT Event;
    NTSTATUS Status;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, ExPnpDone, &Event, TRUE, TRUE, TRUE);
    Status = IoCallDriver(Vcb->Target, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = Irp->IoStatus.Status;
    }
    return Status;
}

NTSTATUS
ExPnp(PDEVICE_OBJECT Device, PIRP Irp, PIO_STACK_LOCATION Stack, PBOOLEAN Completed)
{
    PVCB Vcb = Device->DeviceExtension;
    NTSTATUS Status;

    switch (Stack->MinorFunction)
    {
        case IRP_MN_QUERY_REMOVE_DEVICE:
            /* "Safely remove": everything gets written, then the volume lets go */
            LOCK_EX(Vcb->Lock);
            Status = Vcb->Gone || Vcb->Dismounted ? STATUS_SUCCESS : ExMakeAlone(Vcb, 0);
            if (NT_SUCCESS(Status)) ExDismount(Vcb);
            UNLOCK(Vcb->Lock);
            if (!NT_SUCCESS(Status)) return Status;
            Status = ExForwardAndWait(Vcb, Irp);
            ExCheckDelete(Vcb, 0);
            return Status;

        case IRP_MN_SURPRISE_REMOVAL:
        case IRP_MN_REMOVE_DEVICE:
            LOCK_EX(Vcb->Lock);
            Vcb->Gone = TRUE;
            ExDismount(Vcb);
            UNLOCK(Vcb->Lock);
            Status = ExForwardAndWait(Vcb, Irp);
            ExCheckDelete(Vcb, 0);
            return Status;
    }
    *Completed = TRUE;
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Vcb->Target, Irp);
}
