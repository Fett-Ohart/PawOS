/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * FILE:             drivers/net/afd/afd/select.c
 * PURPOSE:          Ancillary functions driver
 * PROGRAMMER:       Art Yerkes (ayerkes@speakeasy.net)
 * UPDATE HISTORY:
 * 20040708 Created
 */

#include "afd.h"

static VOID PrintEvents( ULONG Events ) {
#if DBG
    char *events_list[] = { "AFD_EVENT_RECEIVE",
                            "AFD_EVENT_OOB_RECEIVE",
                            "AFD_EVENT_SEND",
                            "AFD_EVENT_DISCONNECT",
                            "AFD_EVENT_ABORT",
                            "AFD_EVENT_CLOSE",
                            "AFD_EVENT_CONNECT",
                            "AFD_EVENT_ACCEPT",
                            "AFD_EVENT_CONNECT_FAIL",
                            "AFD_EVENT_QOS",
                            "AFD_EVENT_GROUP_QOS",
                            NULL };
    int i;

    for( i = 0; events_list[i]; i++ )
        if( Events & (1 << i) ) AFD_DbgPrint(MID_TRACE,("%s ", events_list[i] ));
#endif
}

VOID ZeroEvents(PAFD_POLL_INFO PollReq,
                BOOLEAN Wow64Is32Bit) 
{
    UINT i;
#ifdef _WIN64
    PAFD_POLL_INFO32 PollReq32 = (PVOID)PollReq;

    if (Wow64Is32Bit)
    {
        for(i = 0; i < PollReq32->HandleCount; i++) 
        {
            PollReq32->Handles[i].Status = 0;
            PollReq32->Handles[i].Events = 0;
        }
        
        return;
    }
#endif
    
    for(i = 0; i < PollReq->HandleCount; i++) 
    {
        PollReq->Handles[i].Status = 0;
        PollReq->Handles[i].Events = 0;
    }
}


/* you must pass either Poll OR Irp */
VOID SignalSocket(PAFD_ACTIVE_POLL Poll OPTIONAL,
                  PIRP _Irp OPTIONAL,
                  PAFD_HANDLE AfdHandles,
                  PAFD_POLL_INFO PollReq,
                  NTSTATUS Status)
{
#ifdef _WIN64
    PAFD_POLL_INFO32 PollReq32 = (PVOID)PollReq;
#endif
    UINT i, Count = 0;
    ULONG HandleCount;
    KIRQL CancelIrql;
    PIRP Irp = _Irp ? _Irp : Poll->Irp;
    AFD_DbgPrint(MID_TRACE,("Called (Status %x)\n", Status));

    if (Poll)
    {
        ASSERT(Poll->AfdHandles == AfdHandles);
        
        /* If it has just run out, its DPC may be waiting already, or even running: see SelectTimeout */
        if (!KeCancelTimer( &Poll->Timer ))
            KeRemoveQueueDpc( &Poll->TimeoutDpc );
        RemoveEntryList( &Poll->ListEntry );
        ExFreePoolWithTag(Poll, TAG_AFD_ACTIVE_POLL);
    }

    Irp->IoStatus.Status = Status;
#ifdef _WIN64
    if (IoIs32bitProcess(Irp))
    {
        HandleCount = PollReq32->HandleCount;
        
        Irp->IoStatus.Information =
            FIELD_OFFSET(AFD_POLL_INFO32, Handles) + sizeof(AFD_HANDLE32) * PollReq32->HandleCount;

        for(i = 0; i < PollReq32->HandleCount; i++) 
        {
            PollReq32->Handles[i].Events = PollReq32->Handles[i].Status;
            PollReq32->Handles[i].Status = 0;
            
            AFD_DbgPrint(MAX_TRACE, ("Handle(%x): Got %x,%x\n",
                         PollReq32->Handles[i].Handle,
                         PollReq32->Handles[i].Events,
                         PollReq32->Handles[i].Status));

            /* Only those with something to tell are reported, at the front */
            if (PollReq32->Handles[i].Events)
                PollReq32->Handles[Count++] = PollReq32->Handles[i];
        }
        PollReq32->HandleCount = Count;
    }
    else
#endif
    {
        HandleCount = PollReq->HandleCount;

        Irp->IoStatus.Information =
            FIELD_OFFSET(AFD_POLL_INFO, Handles) + sizeof(AFD_HANDLE) * PollReq->HandleCount;
        
        for(i = 0; i < PollReq->HandleCount; i++) 
        {
            PollReq->Handles[i].Events = PollReq->Handles[i].Status;
            PollReq->Handles[i].Status = 0;
            
            AFD_DbgPrint(MAX_TRACE, ("Handle(%x): Got %x,%x\n",
                                     PollReq->Handles[i].Handle,
                                     PollReq->Handles[i].Events,
                                     PollReq->Handles[i].Status));

            if (PollReq->Handles[i].Events)
                PollReq->Handles[Count++] = PollReq->Handles[i];
        }
        PollReq->HandleCount = Count;
    }                    

    UnlockHandles(AfdHandles, HandleCount);
    if( Irp->MdlAddress ) UnlockRequest( Irp, IoGetCurrentIrpStackLocation( Irp ) );
    AFD_DbgPrint(MID_TRACE,("Completing\n"));
    if (!IoSetCancelRoutine(Irp, NULL) && Irp->Cancel)
    {
        /* AfdCancelHandler() is looking at the request right now, under this lock */
        IoAcquireCancelSpinLock(&CancelIrql);
        IoReleaseCancelSpinLock(CancelIrql);
    }
    IoCompleteRequest( Irp, IO_NETWORK_INCREMENT );
    AFD_DbgPrint(MID_TRACE,("Done\n"));
}

static KDEFERRED_ROUTINE SelectTimeout;
static VOID NTAPI SelectTimeout( PKDPC Dpc,
                           PVOID DeferredContext,
                           PVOID SystemArgument1,
                           PVOID SystemArgument2 ) {
    /* Somebody else may be done with the poll, and it may be gone: don't touch it before it's found in the list */
    PAFD_ACTIVE_POLL Poll = CONTAINING_RECORD(Dpc, AFD_ACTIVE_POLL, TimeoutDpc);
    PAFD_DEVICE_EXTENSION DeviceExt = DeferredContext;
    PAFD_POLL_INFO PollReq;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    AFD_DbgPrint(MID_TRACE,("Called\n"));

    KeAcquireSpinLock( &DeviceExt->Lock, &OldIrql );
    for (Entry = DeviceExt->Polls.Flink; Entry != &DeviceExt->Polls; Entry = Entry->Flink)
    {
        if (Entry != &Poll->ListEntry)
            continue;

        PollReq = Poll->Irp->AssociatedIrp.SystemBuffer;
        ZeroEvents(PollReq, IoIs32bitProcess(Poll->Irp));
        SignalSocket(Poll, NULL, Poll->AfdHandles, PollReq, STATUS_TIMEOUT);
        break;
    }
    KeReleaseSpinLock( &DeviceExt->Lock, OldIrql );

    AFD_DbgPrint(MID_TRACE,("Timeout\n"));
}

VOID KillSelectsForFCB( PAFD_DEVICE_EXTENSION DeviceExt,
                        PFILE_OBJECT FileObject,
                        BOOLEAN OnlyExclusive ) {
    KIRQL OldIrql;
    PLIST_ENTRY ListEntry;
    PAFD_ACTIVE_POLL Poll;
    PIRP Irp;
    PAFD_POLL_INFO PollReq;
    PAFD_HANDLE HandleArray;
    UINT i;

    AFD_DbgPrint(MID_TRACE,("Killing selects that refer to %p\n", FileObject));

    KeAcquireSpinLock( &DeviceExt->Lock, &OldIrql );

    ListEntry = DeviceExt->Polls.Flink;
    while ( ListEntry != &DeviceExt->Polls ) {
        Poll = CONTAINING_RECORD(ListEntry, AFD_ACTIVE_POLL, ListEntry);
        ListEntry = ListEntry->Flink;
        Irp = Poll->Irp;
        PollReq = Irp->AssociatedIrp.SystemBuffer;
        HandleArray = Poll->AfdHandles;

        for( i = 0; i < PollReq->HandleCount; i++ ) {
            AFD_DbgPrint(MAX_TRACE,("Req: %u, This %p\n",
                                    HandleArray[i].Handle, FileObject));
            if( (PVOID)HandleArray[i].Handle == FileObject &&
                (!OnlyExclusive || (OnlyExclusive && Poll->Exclusive)) ) {
                ZeroEvents(PollReq, IoIs32bitProcess(Irp));
                /* A newer exclusive poll replaces this one, which is no error: it just has nothing to tell */
                SignalSocket( Poll, NULL, Poll->AfdHandles, PollReq,
                              OnlyExclusive ? STATUS_SUCCESS : STATUS_CANCELLED );
                /* The poll and its handles are gone now */
                break;
            }
        }
    }

    KeReleaseSpinLock( &DeviceExt->Lock, OldIrql );

    AFD_DbgPrint(MID_TRACE,("Done\n"));
}

NTSTATUS NTAPI
AfdSelect( PDEVICE_OBJECT DeviceObject, PIRP Irp,
           PIO_STACK_LOCATION IrpSp ) {
    NTSTATUS Status = STATUS_NO_MEMORY;
    PAFD_FCB FCB;
    PFILE_OBJECT FileObject;
    PAFD_POLL_INFO PollReq = Irp->AssociatedIrp.SystemBuffer;
    PAFD_HANDLE AfdHandles = NULL;
#ifdef _WIN64
    PAFD_POLL_INFO32 PollReq32 = Irp->AssociatedIrp.SystemBuffer;
#endif
    PAFD_DEVICE_EXTENSION DeviceExt = DeviceObject->DeviceExtension;
    KIRQL OldIrql;
    UINT i, Signalled = 0;
    ULONG Exclusive;
    ULONG HandleCount;
    
    ULONG Length = min(IrpSp->Parameters.DeviceIoControl.InputBufferLength,
                       IrpSp->Parameters.DeviceIoControl.OutputBufferLength);
    ULONG Offset = FIELD_OFFSET(AFD_POLL_INFO, Handles), Size = sizeof(AFD_HANDLE);

#ifdef _WIN64
    if (IoIs32bitProcess(Irp))
    {
        Offset = FIELD_OFFSET(AFD_POLL_INFO32, Handles);
        Size = sizeof(AFD_HANDLE32);
    }
#endif
    /* The count comes from the program, don't believe it. It's at the same place for 32 bits */
    if (!PollReq || Length < Offset || PollReq->HandleCount == 0 || PollReq->HandleCount > (Length - Offset) / Size)
    {
        Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest( Irp, IO_NO_INCREMENT );
        return STATUS_INVALID_PARAMETER;
    }

#ifdef _WIN64
    if (IoIs32bitProcess(Irp))
    {
        Exclusive = PollReq32->Exclusive;
        HandleCount = PollReq32->HandleCount;
    
        AFD_DbgPrint(MID_TRACE, ("Called (HandleCount %u Timeout %d)\n",
                                 PollReq32->HandleCount,
                                 (INT)(PollReq32->Timeout.QuadPart)));

        AfdHandles = LockHandles((PVOID)PollReq32->Handles, PollReq->HandleCount, TRUE);
    }
    else
#endif
    {
        Exclusive = PollReq->Exclusive;
        HandleCount = PollReq->HandleCount;
        
        AFD_DbgPrint(MID_TRACE, ("Called (HandleCount %u Timeout %d)\n",
                                 PollReq->HandleCount,
                                 (INT)(PollReq->Timeout.QuadPart)));

        AfdHandles = LockHandles(PollReq->Handles, PollReq->HandleCount, FALSE);
    }
    
    if(!AfdHandles) 
    {
        Irp->IoStatus.Status = STATUS_NO_MEMORY;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest( Irp, IO_NETWORK_INCREMENT );
        return STATUS_NO_MEMORY;
    }

    /* Any handle may have been given, but only our own files have an FCB */
    for(i = 0; i < HandleCount; i++)
    {
        FileObject = (PFILE_OBJECT)AfdHandles[i].Handle;
        if(FileObject && (FileObject->DeviceObject != DeviceObject || !FileObject->FsContext))
        {
            UnlockHandles(AfdHandles, HandleCount);
            Irp->IoStatus.Status = STATUS_INVALID_HANDLE;
            Irp->IoStatus.Information = 0;
            IoCompleteRequest( Irp, IO_NO_INCREMENT );
            return STATUS_INVALID_HANDLE;
        }
    }

    if(Exclusive) 
    {
        for(i = 0; i < HandleCount; i++) 
        {
            if(!AfdHandles[i].Handle) continue;

            KillSelectsForFCB(DeviceExt,
                              (PFILE_OBJECT)AfdHandles[i].Handle,
                              TRUE);
        }
    }

    KeAcquireSpinLock(&DeviceExt->Lock, &OldIrql);

    for(i = 0; i < HandleCount; i++) 
    {
        if(!AfdHandles[i].Handle) continue;

        FileObject = (PFILE_OBJECT)AfdHandles[i].Handle;
        FCB = FileObject->FsContext;

#ifdef _WIN64
        if (IoIs32bitProcess(Irp))
        {
            AFD_DbgPrint(MID_TRACE, ("AFD: Select Events: "));
            PrintEvents(PollReq32->Handles[i].Events);
            AFD_DbgPrint(MID_TRACE,("\n"));

            PollReq32->Handles[i].Status =
                PollReq32->Handles[i].Events & FCB->PollState;
            
            if(PollReq32->Handles[i].Status) 
            {
                AFD_DbgPrint(MID_TRACE,("Signalling %p with %x\n",
                                        FCB, FCB->PollState));
                Signalled++;
            }
        }
        else
#endif
        {
            AFD_DbgPrint(MID_TRACE, ("AFD: Select Events: "));
            PrintEvents(PollReq->Handles[i].Events);
            AFD_DbgPrint(MID_TRACE,("\n"));

            PollReq->Handles[i].Status =
                PollReq->Handles[i].Events & FCB->PollState;
            
            if(PollReq->Handles[i].Status) 
            {
                AFD_DbgPrint(MID_TRACE,("Signalling %p with %x\n",
                                        FCB, FCB->PollState));
                Signalled++;
            }
        }
    }

    if( Signalled ) {
        Status = STATUS_SUCCESS;
        Irp->IoStatus.Status = Status;
        SignalSocket( NULL, Irp, AfdHandles, PollReq, Status );
    } else {

       PAFD_ACTIVE_POLL Poll = NULL;

       Poll = ExAllocatePoolWithTag(NonPagedPool,
                                    sizeof(AFD_ACTIVE_POLL),
                                    TAG_AFD_ACTIVE_POLL);

       if (Poll){
          Poll->Irp = Irp;
          Poll->DeviceExt = DeviceExt;
          Poll->Exclusive = Exclusive;
          Poll->AfdHandles = AfdHandles;

          KeInitializeTimerEx( &Poll->Timer, NotificationTimer );

          KeInitializeDpc( (PRKDPC)&Poll->TimeoutDpc, SelectTimeout, DeviceExt );

          InsertTailList( &DeviceExt->Polls, &Poll->ListEntry );

#ifdef _WIN64
          if (IoIs32bitProcess(Irp))
          {
              KeSetTimer(&Poll->Timer, PollReq32->Timeout, &Poll->TimeoutDpc);
          }
          else
#endif
          {
              KeSetTimer(&Poll->Timer, PollReq->Timeout, &Poll->TimeoutDpc);
          }
          
          Status = STATUS_PENDING;
          IoMarkIrpPending( Irp );
          (void)IoSetCancelRoutine(Irp, AfdCancelHandler);
       } else {
          AFD_DbgPrint(MAX_TRACE, ("FIXME: do something with the IRP!\n"));
          Status = STATUS_NO_MEMORY;
       }
    }

    KeReleaseSpinLock( &DeviceExt->Lock, OldIrql );

    AFD_DbgPrint(MID_TRACE,("Returning %x\n", Status));

    return Status;
}

NTSTATUS NTAPI
AfdEventSelect( PDEVICE_OBJECT DeviceObject, PIRP Irp,
                PIO_STACK_LOCATION IrpSp ) {
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    NTSTATUS Status = STATUS_NO_MEMORY;
    PAFD_EVENT_SELECT_INFO EventSelectInfo =
        (PAFD_EVENT_SELECT_INFO)LockRequest( Irp, IrpSp, FALSE, NULL );
    PAFD_FCB FCB = FileObject->FsContext;
    HANDLE EventObject;
    ULONG Events;

    UNREFERENCED_PARAMETER(DeviceObject);

    if( !SocketAcquireStateLock( FCB ) ) {
        return LostSocket( Irp );
    }

    if ( !EventSelectInfo ) {
         return UnlockAndMaybeComplete( FCB, STATUS_NO_MEMORY, Irp,
                                        0 );
    }

#ifdef _WIN64
    if (IoIs32bitProcess(Irp))
    {
        PAFD_EVENT_SELECT_INFO32 EventSelectInfo32 = (PAFD_EVENT_SELECT_INFO32)EventSelectInfo;

        EventObject = ULongToHandle(EventSelectInfo32->EventObject);
        Events = EventSelectInfo32->Events;
    }
    else
#endif
    {
        EventObject = EventSelectInfo->EventObject;
        Events = EventSelectInfo->Events;
    }

    AFD_DbgPrint(MID_TRACE,("Called (Event %p Triggers %u)\n",
                            EventObject,
                            Events));

    if( FCB->EventSelect ) ObDereferenceObject( FCB->EventSelect );
    FCB->EventSelect = NULL;

    if( EventObject && Events ) {
        Status = ObReferenceObjectByHandle( EventObject,
                                            EVENT_ALL_ACCESS,
                                            *ExEventObjectType,
                                            UserMode,
                                            (PVOID *)&FCB->EventSelect,
                                            NULL );

        if( !NT_SUCCESS(Status) )
        {
            AFD_DbgPrint(MIN_TRACE,("Failed reference event (0x%x)\n", Status));
            FCB->EventSelect = NULL;
        }
        else
            FCB->EventSelectTriggers = Events;
    } else {
        FCB->EventSelect = NULL;
        FCB->EventSelectTriggers = 0;
        Status = STATUS_SUCCESS;
    }

    if((FCB->EventSelect) &&
       (FCB->PollState & (FCB->EventSelectTriggers & ~FCB->EventSelectDisabled)))
    {
        AFD_DbgPrint(MID_TRACE,("Setting event %p\n", FCB->EventSelect));

        /* Set the application's event */
        KeSetEvent( FCB->EventSelect, IO_NETWORK_INCREMENT, FALSE );
    }

    AFD_DbgPrint(MID_TRACE,("Returning %x\n", Status));

    return UnlockAndMaybeComplete( FCB, Status, Irp,
                                   0 );
}

NTSTATUS NTAPI
AfdEnumEvents( PDEVICE_OBJECT DeviceObject, PIRP Irp,
               PIO_STACK_LOCATION IrpSp ) {
    PFILE_OBJECT FileObject = IrpSp->FileObject;
    PAFD_ENUM_NETWORK_EVENTS_INFO EnumReq =
        (PAFD_ENUM_NETWORK_EVENTS_INFO)LockRequest( Irp, IrpSp, TRUE, NULL );
    PAFD_FCB FCB = FileObject->FsContext;
    PKEVENT UserEvent;
    HANDLE EventHandle;
#ifdef _WIN64
    PAFD_ENUM_NETWORK_EVENTS_INFO32 EnumReq32 = (PAFD_ENUM_NETWORK_EVENTS_INFO32)EnumReq;
#endif
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    AFD_DbgPrint(MID_TRACE,("Called (FCB %p)\n", FCB));

    if( !SocketAcquireStateLock( FCB ) ) {
        return LostSocket( Irp );
    }

    if ( !EnumReq ) {
         return UnlockAndMaybeComplete( FCB, STATUS_NO_MEMORY, Irp, 0 );
    }

#ifdef _WIN64
    if (IoIs32bitProcess(Irp))
        EventHandle = ULongToHandle(EnumReq32->Event);
    else
#endif
        EventHandle = EnumReq->Event;

    /* An event may optionally be provided for us to clear */
    if (EventHandle != NULL)
    {
        Status = ObReferenceObjectByHandle(EventHandle,
                                           EVENT_ALL_ACCESS,
                                           *ExEventObjectType,
                                           UserMode,
                                           (PVOID *)&UserEvent,
                                           NULL);
        if (!NT_SUCCESS(Status))
        {
            AFD_DbgPrint(MIN_TRACE,("Unable to reference event %x\n", Status));
            return UnlockAndMaybeComplete(FCB, Status, Irp, 0);
        }

        /* Clear the event */
        KeClearEvent(UserEvent);
        ObDereferenceObject(UserEvent);
    }

    /* Copy the poll state, masking out disabled events */
#ifdef _WIN64
    if (IoIs32bitProcess(Irp))
    {
        EnumReq32->PollEvents = (FCB->PollState & ~FCB->EventSelectDisabled);
        RtlCopyMemory(EnumReq32->EventStatus,
                      FCB->PollStatus,
                      sizeof(EnumReq32->EventStatus));
    }
    else
#endif
    {
        EnumReq->PollEvents = (FCB->PollState & ~FCB->EventSelectDisabled);
        RtlCopyMemory( EnumReq->EventStatus,
                       FCB->PollStatus,
                       sizeof(EnumReq->EventStatus) );
    }

    /* Disable the events that triggered the select until the reenabling function is called */
    FCB->EventSelectDisabled |= (FCB->PollState & FCB->EventSelectTriggers);

    return UnlockAndMaybeComplete( FCB, STATUS_SUCCESS, Irp, 0 );
}

/* * * NOTE ALWAYS CALLED AT DISPATCH_LEVEL * * */
static BOOLEAN UpdatePollWithFCB( PAFD_ACTIVE_POLL Poll, PFILE_OBJECT FileObject ) {
    UINT i;
    PAFD_FCB FCB;
    UINT Signalled = 0;
    PAFD_POLL_INFO PollReq = Poll->Irp->AssociatedIrp.SystemBuffer;
#ifdef _WIN64
    PAFD_POLL_INFO32 PollReq32 = Poll->Irp->AssociatedIrp.SystemBuffer;
#endif

    PAFD_HANDLE AfdHandles = Poll->AfdHandles;

    ASSERT( KeGetCurrentIrql() == DISPATCH_LEVEL );

    for( i = 0; i < PollReq->HandleCount; i++ ) {
        if( !AfdHandles[i].Handle ) continue;

        FileObject = (PFILE_OBJECT)AfdHandles[i].Handle;
        FCB = FileObject->FsContext;

#ifdef _WIN64
        if (IoIs32bitProcess(Poll->Irp))
        {
            PollReq32->Handles[i].Status = PollReq32->Handles[i].Events & FCB->PollState;
            if(PollReq32->Handles[i].Status) 
            {
                AFD_DbgPrint(MID_TRACE,("Signalling %p with %x\n",
                                        FCB, FCB->PollState));
                Signalled++;
            }
        }
        else
#endif
        {
            PollReq->Handles[i].Status = PollReq->Handles[i].Events & FCB->PollState;
            if(PollReq->Handles[i].Status) 
            {
                AFD_DbgPrint(MID_TRACE,("Signalling %p with %x\n",
                                        FCB, FCB->PollState));
                Signalled++;
            }
        }
    }

    return Signalled ? 1 : 0;
}

VOID PollReeval( PAFD_DEVICE_EXTENSION DeviceExt, PFILE_OBJECT FileObject ) {
    PAFD_ACTIVE_POLL Poll = NULL;
    PLIST_ENTRY ThePollEnt = NULL;
    PAFD_FCB FCB;
    KIRQL OldIrql;
    PAFD_POLL_INFO PollReq;

    AFD_DbgPrint(MID_TRACE,("Called: DeviceExt %p FileObject %p\n",
                            DeviceExt, FileObject));

    KeAcquireSpinLock( &DeviceExt->Lock, &OldIrql );

    /* Take care of any event select signalling */
    FCB = (PAFD_FCB)FileObject->FsContext;

    if( !FCB ) {
        KeReleaseSpinLock( &DeviceExt->Lock, OldIrql );
        return;
    }

    /* Now signal normal select irps */
    ThePollEnt = DeviceExt->Polls.Flink;

    while( ThePollEnt != &DeviceExt->Polls ) {
        Poll = CONTAINING_RECORD( ThePollEnt, AFD_ACTIVE_POLL, ListEntry );
        PollReq = Poll->Irp->AssociatedIrp.SystemBuffer;
        AFD_DbgPrint(MID_TRACE,("Checking poll %p\n", Poll));

        if( UpdatePollWithFCB( Poll, FileObject ) ) {
            ThePollEnt = ThePollEnt->Flink;
            AFD_DbgPrint(MID_TRACE,("Signalling socket\n"));
            SignalSocket( Poll, NULL, Poll->AfdHandles, PollReq, STATUS_SUCCESS );
        } else
            ThePollEnt = ThePollEnt->Flink;
    }

    KeReleaseSpinLock( &DeviceExt->Lock, OldIrql );

    if((FCB->EventSelect) &&
       (FCB->PollState & (FCB->EventSelectTriggers & ~FCB->EventSelectDisabled)))
    {
        AFD_DbgPrint(MID_TRACE,("Setting event %p\n", FCB->EventSelect));

        /* Set the application's event */
        KeSetEvent( FCB->EventSelect, IO_NETWORK_INCREMENT, FALSE );
    }

    AFD_DbgPrint(MID_TRACE,("Leaving\n"));
}
