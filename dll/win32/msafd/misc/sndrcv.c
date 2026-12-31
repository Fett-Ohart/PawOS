/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS Ancillary Function Driver DLL
 * FILE:        dll/win32/msafd/misc/sndrcv.c
 * PURPOSE:     Send/receive routines
 * PROGRAMMERS: Casper S. Hornstrup (chorns@users.sourceforge.net)
 *              Alex Ionescu (alex@relsoft.net)
 * REVISIONS:
 *              CSH 01/09-2000 Created
 *              Alex 16/07/2004 - Complete Rewrite
 */

#include <msafd.h>

INT
WSPAPI
WSPAsyncSelect(IN  SOCKET Handle,
               IN  HWND hWnd,
               IN  UINT wMsg,
               IN  LONG lEvent,
               OUT LPINT lpErrno)
{
    PSOCKET_INFORMATION Socket = NULL;
    PASYNC_DATA                 AsyncData;
    BOOLEAN                     BlockMode;

    /* Get the Socket Structure associated to this Socket */
    Socket = GetSocketStructure(Handle);
    if (!Socket)
    {
       *lpErrno = WSAENOTSOCK;
       return SOCKET_ERROR;
    }

    /* Allocate the Async Data Structure to pass on to the Thread later */
    AsyncData = HeapAlloc(GetProcessHeap(), 0, sizeof(*AsyncData));
    if (!AsyncData)
    {
        MsafdReturnWithErrno( STATUS_INSUFFICIENT_RESOURCES, lpErrno, 0, NULL );
        return INVALID_SOCKET;
    }

    /* Change the Socket to Non Blocking */
    BlockMode = TRUE;
    SetSocketInformation(Socket, AFD_INFO_BLOCKING_MODE, &BlockMode, NULL, NULL, NULL, NULL);
    Socket->SharedData->NonBlocking = TRUE;

    /* Deactivate WSPEventSelect */
    if (Socket->SharedData->AsyncEvents)
    {
        if (WSPEventSelect(Handle, NULL, 0, lpErrno) == SOCKET_ERROR)
        {
            HeapFree(GetProcessHeap(), 0, AsyncData);
            return SOCKET_ERROR;
        }
    }

    /* Create the Asynch Thread if Needed */
    SockCreateOrReferenceAsyncThread();

    /* Open a Handle to AFD's Async Helper */
    SockGetAsyncSelectHelperAfdHandle();

    /* Store Socket Data */
    Socket->SharedData->hWnd = hWnd;
    Socket->SharedData->wMsg = wMsg;
    Socket->SharedData->AsyncEvents = lEvent;
    Socket->SharedData->AsyncDisabledEvents = 0;
    Socket->SharedData->SequenceNumber++;

    /* Return if there are no more Events */
    if ((Socket->SharedData->AsyncEvents & (~Socket->SharedData->AsyncDisabledEvents)) == 0)
    {
        HeapFree(GetProcessHeap(), 0, AsyncData);
        return 0;
    }

    /* Set up the Async Data */
    AsyncData->ParentSocket = Socket;
    AsyncData->SequenceNumber = Socket->SharedData->SequenceNumber;

    /* Begin Async Select by using I/O Completion */
    NtSetIoCompletion(SockAsyncCompletionPort,
                      (PVOID)&SockProcessQueuedAsyncSelect,
                      AsyncData,
                      0,
                      0);

    /* Return */
    return ERROR_SUCCESS;
}


BOOL
WSPAPI
WSPGetOverlappedResult(
    IN  SOCKET Handle,
    IN  LPWSAOVERLAPPED lpOverlapped,
    OUT LPDWORD lpdwBytes,
    IN  BOOL fWait,
    OUT LPDWORD lpdwFlags,
    OUT LPINT lpErrno)
{
    PSOCKET_INFORMATION     Socket;
    PIO_STATUS_BLOCK        IoStatusBlock;
    BOOL                    Ret;
    HANDLE                  WaitHandle;
    ULONG                   RetryCount;

    TRACE("Called (%x)\n", Handle);

    /* Get the Socket Structure associate to this Socket*/
    Socket = GetSocketStructure(Handle);
    if (!Socket)
    {
        if(lpErrno)
            *lpErrno = WSAENOTSOCK;
        return FALSE;
    }
    if (!lpOverlapped || !lpdwBytes || !lpdwFlags)
    {
        if (lpErrno)
            *lpErrno = WSAEFAULT;
        return FALSE;
    }

    IoStatusBlock = (PIO_STATUS_BLOCK)lpOverlapped;

    Ret = GetOverlappedResult((HANDLE)Handle, lpOverlapped, lpdwBytes, fWait);

    for (RetryCount = 0;
         !Ret && !fWait && IoStatusBlock->Status == STATUS_PENDING && RetryCount < 20;
         RetryCount++)
    {
        WaitHandle = lpOverlapped->hEvent ? lpOverlapped->hEvent : (HANDLE)Handle;
        WaitForSingleObjectEx(WaitHandle, 1, TRUE);
        Ret = GetOverlappedResult((HANDLE)Handle, lpOverlapped, lpdwBytes, FALSE);
    }

    if (!fWait && IoStatusBlock->Status == STATUS_PENDING)
    {
        if (lpErrno)
            *lpErrno = WSA_IO_INCOMPLETE;
        return FALSE;
    }

    if (Ret)
    {

        /* Re-enable Async Event */
        SockReenableAsyncSelectEvent(Socket, FD_OOB);
        SockReenableAsyncSelectEvent(Socket, FD_WRITE);
        SockReenableAsyncSelectEvent(Socket, FD_READ);
    }

    switch (IoStatusBlock->Status)
    {
        case STATUS_RECEIVE_EXPEDITED:
            *lpdwFlags = MSG_OOB;
            break;
        case STATUS_RECEIVE_PARTIAL_EXPEDITED:
            *lpdwFlags = MSG_PARTIAL | MSG_OOB;
            break;
        case STATUS_RECEIVE_PARTIAL:
            *lpdwFlags = MSG_PARTIAL;
            break;
        default:
            *lpdwFlags = 0;
            if (lpErrno)
                *lpErrno = TranslateNtStatusError(IoStatusBlock->Status);
            break;
    }

    return Ret;
}

static
VOID
NTAPI
MsafdRecvAPC(
    _In_ PVOID ApcContext,
    _In_ PIO_STATUS_BLOCK IoStatusBlock,
    _In_ ULONG Reserved)
{
    PMSAFD_RECV_APC_CONTEXT Context = ApcContext;

    TRACE("MsafdRecvAPC(%p %lx %lx)\n", ApcContext, IoStatusBlock->Status, IoStatusBlock->Information);

    /* Re-enable Async Event */
    if (IoStatusBlock->Status == STATUS_RECEIVE_EXPEDITED ||
        IoStatusBlock->Status == STATUS_RECEIVE_PARTIAL_EXPEDITED)
    {
        SockReenableAsyncSelectEvent(Context->lpSocket, FD_OOB);
    }
    else
    {
        SockReenableAsyncSelectEvent(Context->lpSocket, FD_READ);
    }

    if (Context->lpCompletionRoutine)
        Context->lpCompletionRoutine(IoStatusBlock->Status, IoStatusBlock->Information, (LPWSAOVERLAPPED)IoStatusBlock, 0);

    HeapFree(GlobalHeap, 0, ApcContext);
}

static
VOID
NTAPI
MsafdSendAPC(
    _In_ PVOID ApcContext,
    _In_ PIO_STATUS_BLOCK IoStatusBlock,
    _In_ ULONG Reserved)
{
    PMSAFD_SEND_APC_CONTEXT Context = ApcContext;

    TRACE("MsafdSendAPC(%p %lx %lx)\n", ApcContext, IoStatusBlock->Status, IoStatusBlock->Information);

    /* Re-enable Async Event */
    SockReenableAsyncSelectEvent(Context->lpSocket, FD_WRITE);

    if (Context->lpCompletionRoutine)
        Context->lpCompletionRoutine(IoStatusBlock->Status, IoStatusBlock->Information, (LPWSAOVERLAPPED)IoStatusBlock, 0);

    /* Free IOCTL buffers */
    HeapFree(GlobalHeap, 0, ApcContext);
}

int
WSPAPI
WSPRecv(SOCKET Handle,
        LPWSABUF lpBuffers,
        DWORD dwBufferCount,
        LPDWORD lpNumberOfBytesRead,
        LPDWORD ReceiveFlags,
        LPWSAOVERLAPPED lpOverlapped,
        LPWSAOVERLAPPED_COMPLETION_ROUTINE lpCompletionRoutine,
        LPWSATHREADID lpThreadId,
        LPINT lpErrno)
{
    PIO_STATUS_BLOCK        IOSB;
    IO_STATUS_BLOCK         DummyIOSB;
    AFD_RECV_INFO           RecvInfo;
    NTSTATUS                Status;
    PMSAFD_RECV_APC_CONTEXT APCContext;
    PIO_APC_ROUTINE         APCFunction = NULL;
    HANDLE                  Event = NULL;
    HANDLE                  SockEvent;
    PSOCKET_INFORMATION     Socket;
    DWORD                   NumberOfBytesRead;

    TRACE("WSPRecv(%x)\n", Handle);

    /* Get the Socket Structure associate to this Socket*/
    Socket = GetSocketStructure(Handle);
    if (!Socket)
    {
        if (lpErrno)
            *lpErrno = WSAENOTSOCK;
        return SOCKET_ERROR;
    }
    if (!lpNumberOfBytesRead && !lpOverlapped)
    {
        if (lpErrno)
            *lpErrno = WSAEFAULT;
        return SOCKET_ERROR;
    }
    if (Socket->SharedData->OobInline && ReceiveFlags && (*ReceiveFlags & MSG_OOB) != 0)
    {
        if (lpErrno)
            *lpErrno = WSAEINVAL;
        return SOCKET_ERROR;
    }

    memset(&RecvInfo, 0, sizeof(RecvInfo));

    Status = NtCreateEvent( &SockEvent, EVENT_ALL_ACCESS,
                            NULL, SynchronizationEvent, FALSE );

    if (!NT_SUCCESS(Status))
    {
        return SOCKET_ERROR;
    }

    /* Set up the Receive Structure */
    RecvInfo.BufferArray = (PAFD_WSABUF)lpBuffers;
    RecvInfo.BufferCount = dwBufferCount;
    RecvInfo.TdiFlags = 0;
    RecvInfo.AfdFlags = Socket->SharedData->NonBlocking ? AFD_IMMEDIATE : 0;

    /* Set the TDI Flags */
    if (!ReceiveFlags || *ReceiveFlags == 0)
    {
        RecvInfo.TdiFlags |= TDI_RECEIVE_NORMAL;
    }
    else
    {
        if (*ReceiveFlags & MSG_OOB)
        {
            RecvInfo.TdiFlags |= TDI_RECEIVE_EXPEDITED;
        }

        if (*ReceiveFlags & MSG_PEEK)
        {
            RecvInfo.TdiFlags |= TDI_RECEIVE_PEEK;
        }

        if (*ReceiveFlags & MSG_PARTIAL)
        {
            RecvInfo.TdiFlags |= TDI_RECEIVE_PARTIAL;
        }
    }

    /* Verify if we should use APC */
    if (!lpOverlapped)
    {
        /* Not using Overlapped structure, so use normal blocking on event */
        APCContext = NULL;
        APCFunction = NULL;
        Event = SockEvent;
        IOSB = &DummyIOSB;
    }
    else
    {
        /* Overlapped request for non overlapped opened socket */
        if ((Socket->SharedData->CreateFlags & SO_SYNCHRONOUS_NONALERT) != 0)
        {
            TRACE("Opened without flag WSA_FLAG_OVERLAPPED. Do nothing.\n");
            NtClose(SockEvent);
            return MsafdReturnWithErrno(STATUS_SUCCESS, lpErrno, 0, lpNumberOfBytesRead);
        }

        IOSB = (PIO_STATUS_BLOCK)lpOverlapped;
        if (lpCompletionRoutine)
        {
            RecvInfo.AfdFlags |= AFD_SKIP_FIO;
            APCFunction = &MsafdRecvAPC;
            APCContext = HeapAlloc(GlobalHeap, 0, sizeof(*APCContext));
            if (!APCContext)
            {
                ERR("Not enough memory for APC Context\n");
                NtClose(SockEvent);
                return MsafdReturnWithErrno(STATUS_INSUFFICIENT_RESOURCES, lpErrno, 0, lpNumberOfBytesRead);
            }
            APCContext->lpCompletionRoutine = lpCompletionRoutine;
            APCContext->lpOverlapped = lpOverlapped;
            APCContext->lpSocket = Socket;
            Event = NULL;
        }
        else
        {
            // .NET expects APCContext to be a pointer to lpOverlapped, because it adds some additional metadata past OVERLAPPED structure
            // Do not use APC when there is no completion context
            Event = lpOverlapped->hEvent;
            
            APCFunction = NULL;
            /* An event doesn't keep it off the completion port, only a set lowest bit does */
            if ((ULONG_PTR)Event & 1)
            {
                APCContext = NULL;
            }
            else
            {
                APCContext = (PMSAFD_RECV_APC_CONTEXT)lpOverlapped;
            }
        }

        RecvInfo.AfdFlags |= AFD_OVERLAPPED;
    }

    IOSB->Information = 0;
    IOSB->Status = STATUS_PENDING;

    /* Send IOCTL */
    Status = NtDeviceIoControlFile((HANDLE)Handle,
                                   Event,
                                   APCFunction,
                                   APCContext,
                                   IOSB,
                                   IOCTL_AFD_RECV,
                                   &RecvInfo,
                                   sizeof(RecvInfo),
                                   NULL,
                                   0);

    /* Wait for completion if not overlapped */
    if (!lpOverlapped && Status == STATUS_PENDING)
    {
        /* It's up to the protocol to time out recv. We must wait
         * until the protocol decides it's had enough. */
        MsafdWaitForAlert(SockEvent);
        Status = IOSB->Status;
    }

    NtClose(SockEvent);

    if (Status == STATUS_PENDING)
    {
        TRACE("Leaving (Pending)\n");
        return MsafdReturnWithErrno(Status, lpErrno, 0, NULL);
    }

    NumberOfBytesRead = (DWORD)IOSB->Information;

    /* Return the Flags */
    if (ReceiveFlags)
    {
        switch (Status)
        {
            case STATUS_RECEIVE_EXPEDITED:
                *ReceiveFlags = MSG_OOB;
                break;
            case STATUS_RECEIVE_PARTIAL_EXPEDITED:
                *ReceiveFlags = MSG_PARTIAL | MSG_OOB;
                break;
            case STATUS_RECEIVE_PARTIAL:
                *ReceiveFlags = MSG_PARTIAL;
                break;
            default:
                *ReceiveFlags = 0;
                break;
        }
    }

    /* Re-enable Async Event */
    if (ReceiveFlags && (*ReceiveFlags & MSG_OOB))
    {
        SockReenableAsyncSelectEvent(Socket, FD_OOB);
    }
    else
    {
        SockReenableAsyncSelectEvent(Socket, FD_READ);
    }

    TRACE("Leaving (%lx %ld)\n", Status, NumberOfBytesRead);
    return MsafdReturnWithErrno(Status, lpErrno, NumberOfBytesRead, lpNumberOfBytesRead);
}

int
WSPAPI
WSPRecvFrom(SOCKET Handle,
            LPWSABUF lpBuffers,
            DWORD dwBufferCount,
            LPDWORD lpNumberOfBytesRead,
            LPDWORD ReceiveFlags,
            struct sockaddr *SocketAddress,
            int *SocketAddressLength,
            LPWSAOVERLAPPED lpOverlapped,
            LPWSAOVERLAPPED_COMPLETION_ROUTINE lpCompletionRoutine,
            LPWSATHREADID lpThreadId,
            LPINT lpErrno )
{
    PIO_STATUS_BLOCK            IOSB;
    IO_STATUS_BLOCK             DummyIOSB;
    AFD_RECV_INFO_UDP           RecvInfo;
    NTSTATUS                    Status;
    PMSAFD_RECV_APC_CONTEXT     APCContext;
    PIO_APC_ROUTINE             APCFunction = NULL;
    HANDLE                      Event = NULL;
    HANDLE                      SockEvent;
    PSOCKET_INFORMATION         Socket;
    DWORD                       NumberOfBytesRead;

    TRACE("WSPRecvFrom(%x)\n", Handle);

    /* Get the Socket Structure associate to this Socket*/
    Socket = GetSocketStructure(Handle);
    if (!Socket)
    {
        if (lpErrno)
            *lpErrno = WSAENOTSOCK;
        return SOCKET_ERROR;
    }
    if (!lpNumberOfBytesRead && !lpOverlapped)
    {
        if (lpErrno)
            *lpErrno = WSAEFAULT;
        return SOCKET_ERROR;
    }
    if (Socket->SharedData->OobInline && ReceiveFlags && (*ReceiveFlags & MSG_OOB) != 0)
    {
        if (lpErrno)
            *lpErrno = WSAEINVAL;
        return SOCKET_ERROR;
    }

    if (!(Socket->SharedData->ServiceFlags1 & XP1_CONNECTIONLESS))
    {
        /* Call WSPRecv for a non-datagram socket */
        return WSPRecv(Handle,
                       lpBuffers,
                       dwBufferCount,
                       lpNumberOfBytesRead,
                       ReceiveFlags,
                       lpOverlapped,
                       lpCompletionRoutine,
                       lpThreadId,
                       lpErrno);
    }

    /* Bind us First */
    if (Socket->SharedData->State == SocketOpen)
    {
        Socket->HelperData->WSHGetWildcardSockaddr(Socket->HelperContext,
            SocketAddress,
            SocketAddressLength);
        /* Bind it */
        if (WSPBind(Handle, SocketAddress, *SocketAddressLength, lpErrno) == SOCKET_ERROR)
            return SOCKET_ERROR;
    }
    memset(&RecvInfo, 0, sizeof(RecvInfo));

    Status = NtCreateEvent( &SockEvent, EVENT_ALL_ACCESS,
                            NULL, SynchronizationEvent, FALSE );

    if( !NT_SUCCESS(Status) )
    {
        return SOCKET_ERROR;
    }

    /* Set up the Receive Structure */
    RecvInfo.BufferArray = (PAFD_WSABUF)lpBuffers;
    RecvInfo.BufferCount = dwBufferCount;
    RecvInfo.TdiFlags = 0;
    RecvInfo.AfdFlags = Socket->SharedData->NonBlocking ? AFD_IMMEDIATE : 0;
    RecvInfo.AddressLength = SocketAddressLength;
    RecvInfo.Address = SocketAddress;

    /* Set the TDI Flags */
    if (!ReceiveFlags || *ReceiveFlags == 0)
    {
        RecvInfo.TdiFlags |= TDI_RECEIVE_NORMAL;
    }
    else
    {
        if (*ReceiveFlags & MSG_OOB)
        {
            RecvInfo.TdiFlags |= TDI_RECEIVE_EXPEDITED;
        }

        if (*ReceiveFlags & MSG_PEEK)
        {
            RecvInfo.TdiFlags |= TDI_RECEIVE_PEEK;
        }

        if (*ReceiveFlags & MSG_PARTIAL)
        {
            RecvInfo.TdiFlags |= TDI_RECEIVE_PARTIAL;
        }
    }

    /* Verify if we should use APC */
    if (!lpOverlapped)
    {
        /* Not using Overlapped structure, so use normal blocking on event */
        APCContext = NULL;
        APCFunction = NULL;
        Event = SockEvent;
        IOSB = &DummyIOSB;
    }
    else
    {
        /* Overlapped request for non overlapped opened socket */
        if ((Socket->SharedData->CreateFlags & SO_SYNCHRONOUS_NONALERT) != 0)
        {
            TRACE("Opened without flag WSA_FLAG_OVERLAPPED. Do nothing.\n");
            NtClose(SockEvent);
            return MsafdReturnWithErrno(STATUS_SUCCESS, lpErrno, 0, lpNumberOfBytesRead);
        }

        IOSB = (PIO_STATUS_BLOCK)lpOverlapped;
        if (lpCompletionRoutine)
        {
            RecvInfo.AfdFlags |= AFD_SKIP_FIO;
            APCFunction = &MsafdRecvAPC;
            APCContext = HeapAlloc(GlobalHeap, 0, sizeof(*APCContext));
            if (!APCContext)
            {
                ERR("Not enough memory for APC Context\n");
                NtClose(SockEvent);
                return MsafdReturnWithErrno(STATUS_INSUFFICIENT_RESOURCES, lpErrno, 0, lpNumberOfBytesRead);
            }
            APCContext->lpCompletionRoutine = lpCompletionRoutine;
            APCContext->lpOverlapped = lpOverlapped;
            APCContext->lpSocket = Socket;
            Event = NULL;
        }
        else
        {
            // .NET expects APCContext to be a pointer to lpOverlapped, because it adds some additional metadata past OVERLAPPED structure
            // Do not use APC when there is no completion context
            Event = lpOverlapped->hEvent;
            
            APCFunction = NULL;
            /* An event doesn't keep it off the completion port, only a set lowest bit does */
            if ((ULONG_PTR)Event & 1)
            {
                APCContext = NULL;
            }
            else
            {
                APCContext = (PMSAFD_RECV_APC_CONTEXT)lpOverlapped;
            }
        }

        RecvInfo.AfdFlags |= AFD_OVERLAPPED;
    }

    IOSB->Information = 0;
    IOSB->Status = STATUS_PENDING;

    /* Send IOCTL */
    Status = NtDeviceIoControlFile((HANDLE)Handle,
                                    Event,
                                    APCFunction,
                                    APCContext,
                                    IOSB,
                                    IOCTL_AFD_RECV_DATAGRAM,
                                    &RecvInfo,
                                    sizeof(RecvInfo),
                                    NULL,
                                    0);

    /* Wait for completion if not overlapped */
    if (!lpOverlapped && Status == STATUS_PENDING)
    {
        /* FIXME: Shouldn't wait infinitely for receive... */
        MsafdWaitForAlert(SockEvent);
        Status = IOSB->Status;
    }

    /* Return the Flags */
    if (ReceiveFlags)
    {
        switch (Status)
        {
            case STATUS_RECEIVE_EXPEDITED:
                *ReceiveFlags = MSG_OOB;
                break;
            case STATUS_RECEIVE_PARTIAL_EXPEDITED:
                *ReceiveFlags = MSG_PARTIAL | MSG_OOB;
                break;
            case STATUS_RECEIVE_PARTIAL:
                *ReceiveFlags = MSG_PARTIAL;
                break;
            default:
                *ReceiveFlags = 0;
                break;
        }
    }

    NtClose(SockEvent);

    if (Status == STATUS_PENDING)
    {
        TRACE("Leaving (Pending)\n");
        *lpErrno = WSA_IO_PENDING;
        return MsafdReturnWithErrno(Status, lpErrno, 0, NULL);
    }

    NumberOfBytesRead = (DWORD)IOSB->Information;

    /* Re-enable Async Event */
    if (ReceiveFlags && (*ReceiveFlags & MSG_OOB))
    {
        SockReenableAsyncSelectEvent(Socket, FD_OOB);
    }
    else
    {
        SockReenableAsyncSelectEvent(Socket, FD_READ);
    }

    TRACE("Leaving (%lx %ld)\n", Status, NumberOfBytesRead);
    return MsafdReturnWithErrno(Status, lpErrno, NumberOfBytesRead, lpNumberOfBytesRead);
}


int
WSPAPI
WSPSend(SOCKET Handle,
        LPWSABUF lpBuffers,
        DWORD dwBufferCount,
        LPDWORD lpNumberOfBytesSent,
        DWORD iFlags,
        LPWSAOVERLAPPED lpOverlapped,
        LPWSAOVERLAPPED_COMPLETION_ROUTINE lpCompletionRoutine,
        LPWSATHREADID lpThreadId,
        LPINT lpErrno)
{
    PIO_STATUS_BLOCK        IOSB;
    IO_STATUS_BLOCK         DummyIOSB;
    AFD_SEND_INFO          SendInfo;
    NTSTATUS                Status;
    PMSAFD_SEND_APC_CONTEXT APCContext;
    PIO_APC_ROUTINE         APCFunction = NULL;
    HANDLE                  Event = NULL;
    HANDLE                  SockEvent;
    PSOCKET_INFORMATION     Socket;
    DWORD                   NumberOfBytesSent;
    
    TRACE("WSPSend(%x)\n", Handle);

    /* Get the Socket Structure associate to this Socket*/
    Socket = GetSocketStructure(Handle);
    if (!Socket)
    {
        if (lpErrno)
            *lpErrno = WSAENOTSOCK;
        return SOCKET_ERROR;
    }
    if (!lpNumberOfBytesSent && !lpOverlapped)
    {
        if (lpErrno)
            *lpErrno = WSAEFAULT;
        return SOCKET_ERROR;
    }

    memset(&SendInfo, 0, sizeof(SendInfo));

    Status = NtCreateEvent( &SockEvent, EVENT_ALL_ACCESS,
                            NULL, SynchronizationEvent, FALSE );

    if( !NT_SUCCESS(Status) )
    {
        return SOCKET_ERROR;
    }

    /* Set up the Send Structure */
    SendInfo.BufferArray = (PAFD_WSABUF)lpBuffers;
    SendInfo.BufferCount = dwBufferCount;
    SendInfo.TdiFlags = 0;
    SendInfo.AfdFlags = Socket->SharedData->NonBlocking ? AFD_IMMEDIATE : 0;

    /* Set the TDI Flags */
    if (iFlags)
    {
        if (iFlags & MSG_OOB)
        {
            SendInfo.TdiFlags |= TDI_SEND_EXPEDITED;
        }
        if (iFlags & MSG_PARTIAL)
        {
            SendInfo.TdiFlags |= TDI_SEND_PARTIAL;
        }
    }

    /* Verify if we should use APC */
    if (!lpOverlapped)
    {
        /* Not using Overlapped structure, so use normal blocking on event */
        APCContext = NULL;
        APCFunction = NULL;
        Event = SockEvent;
        IOSB = &DummyIOSB;
    }
    else
    {
        /* Overlapped request for non overlapped opened socket */
        if ((Socket->SharedData->CreateFlags & SO_SYNCHRONOUS_NONALERT) != 0)
        {
            TRACE("Opened without flag WSA_FLAG_OVERLAPPED. Do nothing.\n");
            NtClose(SockEvent);
            return MsafdReturnWithErrno(STATUS_SUCCESS, lpErrno, 0, lpNumberOfBytesSent);
        }

        IOSB = (PIO_STATUS_BLOCK)lpOverlapped;
        if (lpCompletionRoutine)
        {
            SendInfo.AfdFlags |= AFD_SKIP_FIO;
            APCFunction = &MsafdSendAPC;
            APCContext = HeapAlloc(GlobalHeap, 0, sizeof(*APCContext));
            if (!APCContext)
            {
                ERR("Not enough memory for APC Context\n");
                NtClose(SockEvent);
                return MsafdReturnWithErrno(STATUS_INSUFFICIENT_RESOURCES, lpErrno, 0, lpNumberOfBytesSent);
            }
            APCContext->lpCompletionRoutine = lpCompletionRoutine;
            APCContext->lpOverlapped = lpOverlapped;
            APCContext->lpSocket = Socket;
            APCContext->lpRemoteAddress = NULL;
            Event = NULL;
        }
        else
        {
            // .NET expects APCContext to be a pointer to lpOverlapped, because it adds some additional metadata past OVERLAPPED structure
            // Do not use APC when there is no completion context
            Event = lpOverlapped->hEvent;
            
            APCFunction = NULL;
            /* An event doesn't keep it off the completion port, only a set lowest bit does */
            if ((ULONG_PTR)Event & 1)
            {
                APCContext = NULL;
            }
            else
            {
                APCContext = (PMSAFD_SEND_APC_CONTEXT)lpOverlapped;
            }
        }

        SendInfo.AfdFlags |= AFD_OVERLAPPED;
    }

    IOSB->Information = 0;
    IOSB->Status = STATUS_PENDING;

    /* Send IOCTL */
    Status = NtDeviceIoControlFile((HANDLE)Handle,
                                    Event,
                                    APCFunction,
                                    APCContext,
                                    IOSB,
                                    IOCTL_AFD_SEND,
                                    &SendInfo,
                                    sizeof(SendInfo),
                                    NULL,
                                    0);

    /* Wait for completion if not overlapped */
    if (!lpOverlapped && Status == STATUS_PENDING)
    {
        /* FIXME: Shouldn't wait infinitely for send... */
        MsafdWaitForAlert(SockEvent);
        Status = IOSB->Status;
    }

    NtClose(SockEvent);

    if (Status == STATUS_PENDING)
    {
        TRACE("Leaving (Pending)\n");
        return MsafdReturnWithErrno(Status, lpErrno, 0, NULL);
    }

    NumberOfBytesSent = (DWORD)IOSB->Information;

    /* Re-enable Async Event */
    SockReenableAsyncSelectEvent(Socket, FD_WRITE);

    TRACE("Leaving (%lx %ld)\n", Status, NumberOfBytesSent);
    return MsafdReturnWithErrno(Status, lpErrno, NumberOfBytesSent, lpNumberOfBytesSent);
}

int
WSPAPI
WSPSendTo(SOCKET Handle,
          LPWSABUF lpBuffers,
          DWORD dwBufferCount,
          LPDWORD lpNumberOfBytesSent,
          DWORD iFlags,
          const struct sockaddr *SocketAddress,
          int SocketAddressLength,
          LPWSAOVERLAPPED lpOverlapped,
          LPWSAOVERLAPPED_COMPLETION_ROUTINE lpCompletionRoutine,
          LPWSATHREADID lpThreadId,
          LPINT lpErrno)
{
    PIO_STATUS_BLOCK        IOSB;
    IO_STATUS_BLOCK         DummyIOSB;
    AFD_SEND_INFO_UDP       SendInfo;
    NTSTATUS                Status;
    PMSAFD_SEND_APC_CONTEXT APCContext;
    PIO_APC_ROUTINE         APCFunction = NULL;
    HANDLE                  Event = NULL;
    PTRANSPORT_ADDRESS      RemoteAddress;
    HANDLE                  SockEvent;
    PSOCKET_INFORMATION     Socket;
    DWORD                   NumberOfBytesSent;
    UCHAR                   Buffer[128];

    TRACE("WSPSendTo(%x)\n", Handle);

    /* Get the Socket Structure associate to this Socket */
    Socket = GetSocketStructure(Handle);
    if (!Socket)
    {
        if (lpErrno)
            *lpErrno = WSAENOTSOCK;
        return SOCKET_ERROR;
    }
    if (!lpNumberOfBytesSent && !lpOverlapped)
    {
        if (lpErrno)
            *lpErrno = WSAEFAULT;
        return SOCKET_ERROR;
    }

    if (!(Socket->SharedData->ServiceFlags1 & XP1_CONNECTIONLESS))
    {
        /* Use WSPSend for connection-oriented sockets */
        return WSPSend(Handle,
                       lpBuffers,
                       dwBufferCount,
                       lpNumberOfBytesSent,
                       iFlags,
                       lpOverlapped,
                       lpCompletionRoutine,
                       lpThreadId,
                       lpErrno);
    }

    /* Bind us First */
    if (Socket->SharedData->State == SocketOpen)
    {
        INT BindAddressLength;
        PSOCKADDR BindAddress;
        INT BindError;

        /* Get the Wildcard Address */
        BindAddressLength = Socket->HelperData->MaxWSAddressLength;
        BindAddress = HeapAlloc(GlobalHeap, 0, BindAddressLength);
        if (!BindAddress)
        {
            MsafdReturnWithErrno(STATUS_INSUFFICIENT_RESOURCES, lpErrno, 0, NULL);
            return INVALID_SOCKET;
        }

        Socket->HelperData->WSHGetWildcardSockaddr(Socket->HelperContext,
                                                   BindAddress,
                                                   &BindAddressLength);
        /* Bind it */
        BindError = WSPBind(Handle, BindAddress, BindAddressLength, lpErrno);
        HeapFree(GlobalHeap, 0, BindAddress);
        if (BindError == SOCKET_ERROR)
            return SOCKET_ERROR;
    }

    Status = NtCreateEvent(&SockEvent,
                        EVENT_ALL_ACCESS,
                        NULL, SynchronizationEvent, FALSE);

    if (!NT_SUCCESS(Status))
    {
        return SOCKET_ERROR;
    }

    RemoteAddress = (PTRANSPORT_ADDRESS)Buffer;

    if (SocketAddressLength > 128 - sizeof(TRANSPORT_ADDRESS)) {
        *lpErrno = WSAEFAULT;
        return SOCKET_ERROR;
    }

    /* Fill TDI address */
    RemoteAddress->TAAddressCount = 1;
    RemoteAddress->Address[0].AddressLength = SocketAddressLength - sizeof(SocketAddress->sa_family);
    RtlCopyMemory(&RemoteAddress->Address[0].AddressType, SocketAddress, SocketAddressLength);

    /* Set up Structure */
    SendInfo.BufferArray = (PAFD_WSABUF)lpBuffers;
    SendInfo.AfdFlags = Socket->SharedData->NonBlocking ? AFD_IMMEDIATE : 0;
    SendInfo.BufferCount = dwBufferCount;
    SendInfo.TdiConnection.RemoteAddress = RemoteAddress;
    SendInfo.TdiConnection.RemoteAddressLength = Socket->HelperData->MaxTDIAddressLength;

    /* Verify if we should use APC */
    if (!lpOverlapped)
    {
        /* Not using Overlapped structure, so use normal blocking on event */
        APCContext = NULL;
        APCFunction = NULL;
        Event = SockEvent;
        IOSB = &DummyIOSB;
    }
    else
    {
        /* Overlapped request for non overlapped opened socket */
        if ((Socket->SharedData->CreateFlags & SO_SYNCHRONOUS_NONALERT) != 0)
        {
            TRACE("Opened without flag WSA_FLAG_OVERLAPPED. Do nothing.\n");
            NtClose(SockEvent);
            return MsafdReturnWithErrno(STATUS_SUCCESS, lpErrno, 0, lpNumberOfBytesSent);
        }

        IOSB = (PIO_STATUS_BLOCK)lpOverlapped;
        if (lpCompletionRoutine)
        {
            SendInfo.AfdFlags |= AFD_SKIP_FIO;
            APCFunction = &MsafdSendAPC;
            APCContext = HeapAlloc(GlobalHeap, 0, sizeof(*APCContext));
            if (!APCContext)
            {
                ERR("Not enough memory for APC Context\n");
                NtClose(SockEvent);
                return MsafdReturnWithErrno(STATUS_INSUFFICIENT_RESOURCES, lpErrno, 0, lpNumberOfBytesSent);
            }
            APCContext->lpCompletionRoutine = lpCompletionRoutine;
            APCContext->lpOverlapped = lpOverlapped;
            APCContext->lpSocket = Socket;
            APCContext->lpRemoteAddress = RemoteAddress;
            Event = NULL;
        }
        else
        {
            // .NET expects APCContext to be a pointer to lpOverlapped, because it adds some additional metadata past OVERLAPPED structure
            // Do not use APC when there is no completion context
            Event = lpOverlapped->hEvent;
            
            APCFunction = NULL;
            /* An event doesn't keep it off the completion port, only a set lowest bit does */
            if ((ULONG_PTR)Event & 1)
            {
                APCContext = NULL;
            }
            else
            {
                APCContext = (PMSAFD_SEND_APC_CONTEXT)lpOverlapped;
            }
        }

        SendInfo.AfdFlags |= AFD_OVERLAPPED;
    }

    IOSB->Information = 0;
    IOSB->Status = STATUS_PENDING;

    /* Send IOCTL */
    Status = NtDeviceIoControlFile((HANDLE)Handle,
                                   Event,
                                   APCFunction,
                                   APCContext,
                                   IOSB,
                                   IOCTL_AFD_SEND_DATAGRAM,
                                   &SendInfo,
                                   sizeof(SendInfo),
                                   NULL,
                                   0);

    /* Wait for completion if not overlapped */
    if (!lpOverlapped && Status == STATUS_PENDING)
    {
        /* FIXME: Shouldn't wait infinitely for send... */
        MsafdWaitForAlert(SockEvent);
        Status = IOSB->Status;
    }

    NtClose(SockEvent);

    if (Status == STATUS_PENDING)
    {
        TRACE("Leaving (Pending)\n");
        return MsafdReturnWithErrno(Status, lpErrno, 0, NULL);
    }

    NumberOfBytesSent = (DWORD)IOSB->Information;

    /* Re-enable Async Event */
    SockReenableAsyncSelectEvent(Socket, FD_WRITE);

    TRACE("Leaving (%lx %ld)\n", Status, NumberOfBytesSent);
    return MsafdReturnWithErrno(Status, lpErrno, NumberOfBytesSent, lpNumberOfBytesSent);
}

INT
WSPAPI
WSPRecvDisconnect(IN  SOCKET s,
                  OUT LPWSABUF lpInboundDisconnectData,
                  OUT LPINT lpErrno)
{
    UNIMPLEMENTED;
    return 0;
}



INT
WSPAPI
WSPSendDisconnect(IN  SOCKET s,
                  IN  LPWSABUF lpOutboundDisconnectData,
                  OUT LPINT lpErrno)
{
    UNIMPLEMENTED;
    return 0;
}
/*
 * These two aren't in the provider's table. Programs ask for them with
 * SIO_GET_EXTENSION_FUNCTION_POINTER and call them directly, so the error goes
 * to SetLastError.
 */
INT
WSPAPI
WSPRecvMsg(IN SOCKET s,
           IN OUT LPWSAMSG lpMsg,
           OUT LPDWORD lpdwNumberOfBytesRecvd,
           IN OUT LPWSAOVERLAPPED lpOverlapped,
           IN LPWSAOVERLAPPED_COMPLETION_ROUTINE lpCompletionRoutine)
{
    DWORD Received = 0;
    INT Ret, Errno = NO_ERROR;

    if (!lpMsg)
    {
        SetLastError(WSAEFAULT);
        return SOCKET_ERROR;
    }

    /* afd doesn't tell which of our addresses the packet came to */
    lpMsg->Control.len = 0;

    Ret = WSPRecvFrom(s,
                      lpMsg->lpBuffers,
                      lpMsg->dwBufferCount,
                      lpdwNumberOfBytesRecvd ? lpdwNumberOfBytesRecvd : &Received,
                      &lpMsg->dwFlags,
                      lpMsg->name,
                      lpMsg->name ? &lpMsg->namelen : NULL,
                      lpOverlapped,
                      lpCompletionRoutine,
                      NULL,
                      &Errno);
    if (Ret == SOCKET_ERROR)
        SetLastError(Errno);
    return Ret;
}

/* Sends everything and waits for it, also on sockets that don't wait by themselves */
static
INT
MsafdSendAll(IN SOCKET Handle,
             IN HANDLE Event,
             IN PVOID Data,
             IN DWORD Length)
{
    PCHAR Position = Data;

    while (Length)
    {
        WSABUF Buffer = { Length, Position };
        WSAOVERLAPPED Overlapped = { 0 };
        INT Errno = NO_ERROR;
        DWORD Sent = 0;

        /* The lowest bit keeps it off a completion port */
        Overlapped.hEvent = (HANDLE)((ULONG_PTR)Event | 1);
        if (WSPSend(Handle, &Buffer, 1, &Sent, 0, &Overlapped, NULL, NULL, &Errno) == SOCKET_ERROR)
        {
            if (Errno != WSA_IO_PENDING)
                return Errno;
            if (!GetOverlappedResult((HANDLE)Handle, &Overlapped, &Sent, TRUE))
                return GetLastError();
        }
        if (!Sent)
            return WSAECONNRESET;
        Position += Sent;
        Length -= Sent;
    }
    return NO_ERROR;
}

/* It returns once everything is sent. The caller's overlapped structure is
 * completed at the end, by sending nothing. */
BOOL
WSPAPI
WSPTransmitFile(IN SOCKET hSocket,
                IN HANDLE hFile,
                IN DWORD nNumberOfBytesToWrite,
                IN DWORD nNumberOfBytesPerSend,
                IN OUT LPOVERLAPPED lpOverlapped,
                IN LPTRANSMIT_FILE_BUFFERS lpTransmitBuffers,
                IN DWORD dwReserved)
{
    const DWORD ChunkSize = 0x10000;
    LARGE_INTEGER Position = { { 0 } };
    HANDLE SendEvent = NULL, ReadEvent = NULL;
    PVOID Chunk = NULL;
    DWORD Total = 0, Left = nNumberOfBytesToWrite, Read;
    INT Errno = NO_ERROR, Ignored;

    UNREFERENCED_PARAMETER(nNumberOfBytesPerSend);

    SendEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    ReadEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    Chunk = HeapAlloc(GlobalHeap, 0, ChunkSize);
    if (!SendEvent || !ReadEvent || !Chunk)
    {
        Errno = WSAENOBUFS;
        goto Done;
    }

    if (lpTransmitBuffers && lpTransmitBuffers->Head && lpTransmitBuffers->HeadLength)
    {
        Errno = MsafdSendAll(hSocket, SendEvent, lpTransmitBuffers->Head, lpTransmitBuffers->HeadLength);
        if (Errno != NO_ERROR) goto Done;
        Total += lpTransmitBuffers->HeadLength;
    }

    if (hFile)
    {
        if (lpOverlapped)
        {
            Position.LowPart = lpOverlapped->Offset;
            Position.HighPart = lpOverlapped->OffsetHigh;
        }
        else
        {
            SetFilePointerEx(hFile, Position, &Position, FILE_CURRENT);
        }

        /* No length means up to the end */
        while (!nNumberOfBytesToWrite || Left)
        {
            OVERLAPPED ReadAt = { 0 };

            ReadAt.Offset = Position.LowPart;
            ReadAt.OffsetHigh = Position.HighPart;
            ReadAt.hEvent = (HANDLE)((ULONG_PTR)ReadEvent | 1);
            Read = 0;
            if (!ReadFile(hFile, Chunk, nNumberOfBytesToWrite ? min(Left, ChunkSize) : ChunkSize, NULL, &ReadAt) &&
                GetLastError() != ERROR_IO_PENDING)
            {
                if (GetLastError() == ERROR_HANDLE_EOF) break;
                Errno = GetLastError();
                goto Done;
            }
            if (!GetOverlappedResult(hFile, &ReadAt, &Read, TRUE) && GetLastError() != ERROR_HANDLE_EOF)
            {
                Errno = GetLastError();
                goto Done;
            }
            if (!Read) break;

            Errno = MsafdSendAll(hSocket, SendEvent, Chunk, Read);
            if (Errno != NO_ERROR) goto Done;
            Position.QuadPart += Read;
            Total += Read;
            if (nNumberOfBytesToWrite) Left -= Read;
        }
        if (!lpOverlapped)
            SetFilePointerEx(hFile, Position, NULL, FILE_BEGIN);
    }

    if (lpTransmitBuffers && lpTransmitBuffers->Tail && lpTransmitBuffers->TailLength)
    {
        Errno = MsafdSendAll(hSocket, SendEvent, lpTransmitBuffers->Tail, lpTransmitBuffers->TailLength);
        if (Errno != NO_ERROR) goto Done;
        Total += lpTransmitBuffers->TailLength;
    }

    if (dwReserved & (TF_DISCONNECT | TF_REUSE_SOCKET))
        WSPShutdown(hSocket, SD_SEND, &Ignored);

    if (lpOverlapped)
    {
        WSABUF Nothing = { 0, Chunk };
        DWORD Sent;

        if (dwReserved & (TF_DISCONNECT | TF_REUSE_SOCKET))
        {
            /* Nothing can be sent any more: only the event and the result are left */
            lpOverlapped->Internal = 0;
            lpOverlapped->InternalHigh = Total;
            if (lpOverlapped->hEvent) SetEvent(lpOverlapped->hEvent);
        }
        else if (WSPSend(hSocket, &Nothing, 1, &Sent, 0, lpOverlapped, NULL, NULL, &Errno) != SOCKET_ERROR)
        {
            lpOverlapped->InternalHigh = Total;
            Errno = NO_ERROR;
        }
    }

Done:
    if (Chunk) HeapFree(GlobalHeap, 0, Chunk);
    if (SendEvent) CloseHandle(SendEvent);
    if (ReadEvent) CloseHandle(ReadEvent);
    if (Errno != NO_ERROR)
    {
        SetLastError(Errno);
        return FALSE;
    }
    return TRUE;
}
