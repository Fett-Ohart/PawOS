/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * FILE:             drivers/net/afd/afd/context.c
 * PURPOSE:          Ancillary functions driver
 * PROGRAMMER:       Art Yerkes (ayerkes@speakeasy.net)
 * UPDATE HISTORY:
 * 20040708 Created
 */

#include "afd.h"

#ifdef _WIN64
/* SOCK_SHARED_INFO holds one window handle, which is 4 bytes in 32-bit programs.
 * Everything before it has the same layout, everything after it moves up. */
#define SHARED_INFO32_WINDOW  RTL_SIZEOF_THROUGH_FIELD(SOCK_SHARED_INFO, SocketLastError)
#define SHARED_INFO32_REST    (SHARED_INFO32_WINDOW + sizeof(ULONG))
#define SHARED_INFO_REST      FIELD_OFFSET(SOCK_SHARED_INFO, Unknown)
#define SHARED_INFO_REST_SIZE (RTL_SIZEOF_THROUGH_FIELD(SOCK_SHARED_INFO, WSRemoteAddress) - SHARED_INFO_REST)
#define SHARED_INFO32_SIZE    (SHARED_INFO32_REST + SHARED_INFO_REST_SIZE)

static VOID
CopySharedInfoTo32(PUCHAR Target, const SOCK_SHARED_INFO *Source)
{
    ULONG Window = HandleToULong(Source->hWnd);

    RtlCopyMemory(Target, Source, SHARED_INFO32_WINDOW);
    RtlCopyMemory(Target + SHARED_INFO32_WINDOW, &Window, sizeof(Window));
    RtlCopyMemory(Target + SHARED_INFO32_REST,
                  (const UCHAR *)Source + SHARED_INFO_REST,
                  SHARED_INFO_REST_SIZE);
}
#endif

NTSTATUS NTAPI
AfdGetContext( PDEVICE_OBJECT DeviceObject, PIRP Irp,
               PIO_STACK_LOCATION IrpSp ) {
    NTSTATUS Status = STATUS_INVALID_PARAMETER;
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    UINT ContextSize = IrpSp->Parameters.DeviceIoControl.OutputBufferLength;

    UNREFERENCED_PARAMETER(DeviceObject);

    if( !SocketAcquireStateLock( FCB ) ) return LostSocket( Irp );

#ifdef _WIN64
    if (IoIs32bitProcess(Irp) && ContextSize == SHARED_INFO32_SIZE)
    {
        CopySharedInfoTo32(Irp->UserBuffer, &FCB->SharedData);
        Status = STATUS_SUCCESS;
    }
    else
#endif
    if (ContextSize == sizeof(FCB->SharedData))
    {
        RtlCopyMemory(Irp->UserBuffer,
                      &FCB->SharedData,
                      ContextSize);
        Status = STATUS_SUCCESS;
    }
    else if (FCB->Context)
    {
        ContextSize = min(ContextSize, FCB->ContextSize);
        RtlCopyMemory( Irp->UserBuffer,
                       FCB->Context,
                       ContextSize );
        Status = STATUS_SUCCESS;
    }

    AFD_DbgPrint(MID_TRACE,("Returning %x\n", Status));

    return UnlockAndMaybeComplete( FCB, Status, Irp, ContextSize );
}

NTSTATUS NTAPI
AfdGetContextSize( PDEVICE_OBJECT DeviceObject, PIRP Irp,
                   PIO_STACK_LOCATION IrpSp )
{
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;

    UNREFERENCED_PARAMETER(DeviceObject);

    if( !SocketAcquireStateLock( FCB ) ) return LostSocket( Irp );

    if (IrpSp->Parameters.DeviceIoControl.OutputBufferLength < sizeof(ULONG))
    {
        AFD_DbgPrint(MIN_TRACE,("Buffer too small\n"));
        return UnlockAndMaybeComplete(FCB, STATUS_BUFFER_TOO_SMALL, Irp, sizeof(ULONG));
    }

    RtlCopyMemory(Irp->UserBuffer,
                  &FCB->ContextSize,
                  sizeof(ULONG));

    return UnlockAndMaybeComplete(FCB, STATUS_SUCCESS, Irp, sizeof(ULONG));
}

NTSTATUS NTAPI
AfdSetContext( PDEVICE_OBJECT DeviceObject, PIRP Irp,
               PIO_STACK_LOCATION IrpSp ) {
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_FCB FCB = FileObject->FsContext;
    PVOID Context = LockRequest(Irp, IrpSp, FALSE, NULL);

    UNREFERENCED_PARAMETER(DeviceObject);

    if( !SocketAcquireStateLock( FCB ) ) return LostSocket( Irp );

    if (!Context)
        return UnlockAndMaybeComplete(FCB, STATUS_NO_MEMORY, Irp, 0);

    if( FCB->Context ) {
        ExFreePoolWithTag(FCB->Context, TAG_AFD_SOCKET_CONTEXT);
        FCB->ContextSize = 0;
    }

    FCB->Context = ExAllocatePoolWithTag(PagedPool,
                                         IrpSp->Parameters.DeviceIoControl.InputBufferLength,
                                         TAG_AFD_SOCKET_CONTEXT);

    if( !FCB->Context ) return UnlockAndMaybeComplete( FCB, STATUS_NO_MEMORY, Irp, 0 );

    FCB->ContextSize = IrpSp->Parameters.DeviceIoControl.InputBufferLength;

    RtlCopyMemory( FCB->Context,
                   Context,
                   FCB->ContextSize );

    return UnlockAndMaybeComplete( FCB, STATUS_SUCCESS, Irp, 0 );
}
