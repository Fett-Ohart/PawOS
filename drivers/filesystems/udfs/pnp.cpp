/*
 * PROJECT:     PawOS UDF file system driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What to do when the drive under a disc goes away
 *
 * The plug and play manager sends the news about a drive to the file system
 * that is mounted on it, and the file system hands it on to the drive. Without
 * this the drivers below never heard that their drive was unplugged.
 */

#include "udffs.h"

static
NTSTATUS
NTAPI
UDFPnpCompletionRoutine(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PVOID Context)
{
    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* Hands the request on to the drive and comes back with its answer */
static
NTSTATUS
UDFPnpPassDown(
    IN PDEVICE_OBJECT TargetDevice,
    IN PIRP Irp)
{
    KEVENT Event;
    NTSTATUS Status;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, UDFPnpCompletionRoutine, &Event, TRUE, TRUE, TRUE);
    Status = IoCallDriver(TargetDevice, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = Irp->IoStatus.Status;
    }
    return Status;
}

static
VOID
UDFPnpCloseDelayed(
    IN PVCB Vcb)
{
    if (!(Vcb->VCBFlags & UDF_VCB_FLAGS_RAW_DISK) && Vcb->RootDirFCB)
        UDFCloseAllSystemDelayedInDir(Vcb, Vcb->RootDirFCB->FileInfo);
#ifdef UDF_DELAYED_CLOSE
    UDFCloseAllDelayed(Vcb);
#endif
}

/* The disc is no longer there. Under GlobalDataResource. The Vcb may be gone
   afterwards, else the last close of a file takes it away (UDFCommonClose). */
static
VOID
UDFPnpDismount(
    IN PtrUDFIrpContext IrpContext,
    IN PVCB Vcb)
{
    PPREVENT_MEDIA_REMOVAL_USER_IN Buf;

    UDFAcquireResourceExclusive(&(Vcb->VCBResource), TRUE);
    if (Vcb->VCBFlags & UDF_VCB_FLAGS_VOLUME_MOUNTED)
    {
        Vcb->Vpb->RealDevice->Flags |= DO_VERIFY_VOLUME;
        Buf = (PPREVENT_MEDIA_REMOVAL_USER_IN)MyAllocatePool__(NonPagedPool, sizeof(PREVENT_MEDIA_REMOVAL_USER_IN));
        if (Buf)
        {
            UDFDoDismountSequence(Vcb, Buf, FALSE);
            MyFreePool__(Buf);
        }
        Vcb->VCBFlags &= ~UDF_VCB_FLAGS_VOLUME_MOUNTED;
        Vcb->WriteSecurity = FALSE;
    }
    UDFReleaseResource(&(Vcb->VCBResource));
    UDFStopEjectWaiter(Vcb);
    UDFCheckForDismount(IrpContext, Vcb, FALSE);
}

NTSTATUS
NTAPI
UDFPnp(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    UCHAR Minor = IrpSp->MinorFunction;
    PVCB Vcb = (PVCB)DeviceObject->DeviceExtension;
    PtrUDFIrpContext IrpContext = NULL;
    PDEVICE_OBJECT TargetDevice;
    BOOLEAN AreWeTopLevel;
    NTSTATUS Status;

    /* Our own device objects, the ones without a disc, get nothing of this */
    if (!Vcb || Vcb->NodeIdentifier.NodeType != UDF_NODE_TYPE_VCB)
    {
        Status = STATUS_INVALID_DEVICE_REQUEST;
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    TargetDevice = Vcb->TargetDeviceObject;
    if (Minor != IRP_MN_QUERY_REMOVE_DEVICE && Minor != IRP_MN_SURPRISE_REMOVAL && Minor != IRP_MN_REMOVE_DEVICE)
    {
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(TargetDevice, Irp);
    }

    FsRtlEnterFileSystem();
    AreWeTopLevel = UDFIsIrpTopLevel(Irp);
    ObReferenceObject(TargetDevice);

    IrpContext = UDFAllocateIrpContext(Irp, DeviceObject);
    if (!IrpContext && Minor == IRP_MN_QUERY_REMOVE_DEVICE)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    else
    {
        /* Nobody else can take the Vcb away while we have this */
        UDFAcquireResourceExclusive(&(UDFGlobalData.GlobalDataResource), TRUE);
        UDFPnpCloseDelayed(Vcb);

        if (Minor == IRP_MN_QUERY_REMOVE_DEVICE && Vcb->VCBOpenCount > UDF_RESIDUAL_REFERENCE)
        {
            Status = STATUS_DEVICE_BUSY; /* somebody still has a file open */
        }
        else
        {
            /* First the drive: after this it answers nothing that takes time.
               Only when asked before the removal we can still write to it. */
            if (Minor != IRP_MN_QUERY_REMOVE_DEVICE)
                Vcb->ForgetVolume = TRUE;
            Status = UDFPnpPassDown(TargetDevice, Irp);
            if (IrpContext && (NT_SUCCESS(Status) || Minor != IRP_MN_QUERY_REMOVE_DEVICE))
                UDFPnpDismount(IrpContext, Vcb);
        }
        UDFReleaseResource(&(UDFGlobalData.GlobalDataResource));
    }

    if (IrpContext)
        UDFReleaseIrpContext(IrpContext);
    ObDereferenceObject(TargetDevice);

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);

    if (AreWeTopLevel)
        IoSetTopLevelIrp(NULL);
    FsRtlExitFileSystem();
    return Status;
}
