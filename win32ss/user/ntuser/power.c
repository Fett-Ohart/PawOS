/*
 * PROJECT:         ReactOS Win32k subsystem
 * LICENSE:         GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:         Power management of the Win32 kernel-mode subsystem
 * COPYRIGHT:       Copyright 2024 George Bișoc <george.bisoc@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <win32k.h>
#include <poclass.h>
#include <drivers/pawlaptop.h>
DBG_DEFAULT_CHANNEL(UserPowerManager);

/* GLOBALS *******************************************************************/

LIST_ENTRY gPowerCalloutsQueueList;
PFAST_MUTEX gpPowerCalloutMutexLock;
PKEVENT gpPowerRequestCalloutEvent;
PKTHREAD gpPowerCalloutMutexOwnerThread;
BOOL gbAsleep = FALSE;
static ULONG gulAsleepSince;

/* A program that doesn't answer doesn't keep the PC awake */
#define SUSPEND_MSEC_PER_WINDOW     2000
#define SUSPEND_MSEC_TOTAL          6000
#define SUSPEND_MSEC_WINLOGON       3000

/* The power manager waits a little longer than all of that together */
#define POWER_STATE_TIMEOUT_MSEC    15000

/* The key that sent the PC to sleep is still down for a moment, and may repeat */
#define WAKE_GUARD_MSEC             1000

#define MAX_SUSPEND_DESKTOPS        8

/* PRIVATE FUNCTIONS *********************************************************/

/* Sends a WM_POWERBROADCAST to every window on every desktop, not only on the one in front */
static
VOID
co_IntTellAllWindows(
    _In_ WPARAM wParam,
    _In_ BOOL Wait)
{
    HWND *Lists[MAX_SUSPEND_DESKTOPS];
    PLIST_ENTRY Entry;
    PDESKTOP Desktop;
    ULONG Count = 0, i, Start;
    HWND *Child;
    ULONG_PTR Result;

    if (InputWindowStation == NULL)
        return;

    /* Note them all first: while a message is on its way, desktops can come and go */
    for (Entry = InputWindowStation->DesktopListHead.Flink;
         (Entry != &InputWindowStation->DesktopListHead) && (Count < MAX_SUSPEND_DESKTOPS);
         Entry = Entry->Flink)
    {
        Desktop = CONTAINING_RECORD(Entry, DESKTOP, ListEntry);
        if (Desktop->pDeskInfo->spwnd == NULL)
            continue;
        Lists[Count] = IntWinListChildren(Desktop->pDeskInfo->spwnd);
        if (Lists[Count] != NULL)
            Count++;
    }

    Start = EngGetTickCount32();
    for (i = 0; i < Count; i++)
    {
        for (Child = Lists[i]; *Child; Child++)
        {
            if (!Wait)
            {
                UserPostMessage(*Child, WM_POWERBROADCAST, wParam, 0);
                continue;
            }

            if (EngGetTickCount32() - Start > SUSPEND_MSEC_TOTAL)
            {
                WARN("The programs take too long, the PC sleeps now\n");
                break;
            }
            co_IntSendMessageTimeout(*Child, WM_POWERBROADCAST, wParam, 0,
                                     SMTO_ABORTIFHUNG, SUSPEND_MSEC_PER_WINDOW, &Result);
        }
        ExFreePoolWithTag(Lists[i], USERTAG_WINDOWLIST);
    }
}

/* All programs stand still by now, so the darkness stays */
static
VOID
IntPictureOff(VOID)
{
    gulAsleepSince = EngGetTickCount32();
    gbAsleep = TRUE;

    GreMovePointer(ScreenDeviceContext, -1, -1);
    NtGdiPatBlt(ScreenDeviceContext,
                UserGetSystemMetrics(SM_XVIRTUALSCREEN),
                UserGetSystemMetrics(SM_YVIRTUALSCREEN),
                UserGetSystemMetrics(SM_CXVIRTUALSCREEN),
                UserGetSystemMetrics(SM_CYVIRTUALSCREEN),
                BLACKNESS);
    IntDimForSleep(TRUE);
}

static
VOID
IntPictureOn(VOID)
{
    PUSER_MESSAGE_QUEUE Queue;

    if (!gbAsleep)
        return;
    gbAsleep = FALSE;
    IntDimForSleep(FALSE);

    /* The pointer comes back where it was, if the program in front shows one */
    Queue = IntGetFocusMessageQueue();
    if (!Queue || (Queue->iCursorLevel >= 0))
        GreMovePointer(ScreenDeviceContext, gpsi->ptCursor.x, gpsi->ptCursor.y);

    UserRedrawDesktop();
}

static
VOID
IntHandlePowerStateWorker(
    _In_ POWERSTATETASK Task)
{
    ULONG_PTR Result;

    switch (Task)
    {
        case PowerState_SuspendApps:
            /* Winlogon locks the PC now, if its user wants a password after the sleep */
            if (hwndSAS)
            {
                co_IntSendMessageTimeout(hwndSAS, WM_LOGONNOTIFY, LN_POWER, LN_POWER_SLEEPING,
                                         SMTO_ABORTIFHUNG, SUSPEND_MSEC_WINLOGON, &Result);
            }
            co_IntTellAllWindows(PBT_APMSUSPEND, TRUE);
            break;

        case PowerState_BlockInput:
            IntPictureOff();
            break;

        case PowerState_UnblockInput:
            IntPictureOn();
            break;

        case PowerState_ResumeApps:
            if (hwndSAS)
                UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_POWER, LN_POWER_AWAKE);
            co_IntTellAllWindows(PBT_APMRESUMEAUTOMATIC, FALSE);
            co_IntTellAllWindows(PBT_APMRESUMESUSPEND, FALSE);
            break;

        default:
            TRACE("Power state task %d does nothing\n", Task);
            break;
    }
}

static
VOID
IntReleasePowerCallout(
    _In_ PWIN32POWERCALLOUT pPowerCallout)
{
    if (InterlockedDecrement(&pPowerCallout->RefCount) == 0)
        ExFreePoolWithTag(pPowerCallout, USERTAG_POWER);
}

/**
 * @brief
 * Handles a power event as a result from an incoming power
 * callout from the kernel power manager.
 *
 * @param[in] pParameters
 * A pointer to the power event parameters containing the
 * power event type and sub-code serving as additional datum
 * for that power event type.
 */
static
VOID
IntHandlePowerEventWorker(
    _In_ PWIN32_POWEREVENT_PARAMETERS pParameters)
{
    PSPOWEREVENTTYPE PwrEventType;
    ULONG Code;

    /* Cache the power event parameters and handle the power callout */
    PwrEventType = pParameters->EventNumber;
    Code = pParameters->Code;
    switch (PwrEventType)
    {
        case PsW32SystemTime:
        {
            /*
             * The power manager of the kernel notified us of an impending
             * time change, broadcast this notification to all present windows.
             */
            UserSendNotifyMessage(HWND_BROADCAST,
                                  WM_TIMECHANGE,
                                  0,
                                  0);
            break;
        }

        case PsW32EventCode:
        {
            /* A button or the lid. The code is what the driver said (SYS_BUTTON_*). */
            ULONG What = (Code & SYS_BUTTON_LID) ? LN_POWER_LID_CLOSED :
                         (Code & SYS_BUTTON_SLEEP) ? LN_POWER_SLEEP_BUTTON : LN_POWER_BUTTON;

            if (hwndSAS)
                UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_POWER, What);
            break;
        }

        default:
        {
            TRACE("Power event of type %d is currently UNIMPLEMENTED (code %lu)\n", PwrEventType, Code);
            break;
        }
    }
}

/**
 * @brief
 * Validates the power event parameters that come from
 * a power callout from the kernel power manager.
 *
 * @param[in] pParameters
 * A pointer to the power event parameters containing the
 * power event type of which is to be validated against
 * valid power events.
 *
 * @return
 * Returns STATUS_INVALID_PARAMETER if the captured power
 * event type is unknown, otherwise STATUS_SUCCESS is returned.
 */
static
NTSTATUS
IntValidateWin32PowerParams(
    _In_ PWIN32_POWEREVENT_PARAMETERS pParameters)
{
    PSPOWEREVENTTYPE PwrEventType;

    /* Capture the event number and check if it is within bounds */
    PwrEventType = pParameters->EventNumber;
    if (PwrEventType < PsW32FullWake || PwrEventType > PsW32MonitorOff)
    {
        TRACE("Unknown event number found -> %d\n", PwrEventType);
        return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

/* Takes the first pending power callout out of the queue, or returns NULL */
static
PWIN32POWERCALLOUT
IntGetNextPowerCallout(VOID)
{
    PWIN32POWERCALLOUT pPowerCallout = NULL;

    IntAcquirePowerCalloutLock();
    if (!IsListEmpty(&gPowerCalloutsQueueList))
    {
        pPowerCallout = CONTAINING_RECORD(RemoveHeadList(&gPowerCalloutsQueueList),
                                          WIN32POWERCALLOUT,
                                          Link);
    }
    IntReleasePowerCalloutLock();
    return pPowerCallout;
}

/**
 * @brief
 * Deploys all pending power callouts to appropriate power
 * callout workers.
 */
static
VOID
IntDeployPowerCallout(VOID)
{
    PWIN32POWERCALLOUT pWin32PwrCallout;

    /* Lock the entire USER subsystem down as we do particular stuff.
     * The queue itself stays open: a worker may wait for a program to answer. */
    UserEnterExclusive();

    while ((pWin32PwrCallout = IntGetNextPowerCallout()) != NULL)
    {
        if (pWin32PwrCallout->Type == POWER_CALLOUT_EVENT)
            IntHandlePowerEventWorker(&pWin32PwrCallout->Params);
        else // POWER_CALLOUT_STATE
            IntHandlePowerStateWorker(pWin32PwrCallout->Task);

        KeSetEvent(&pWin32PwrCallout->Done, IO_NO_INCREMENT, FALSE);
        IntReleasePowerCallout(pWin32PwrCallout);
    }

    UserLeave();
}

/**
 * @brief
 * Enlists a newly allocated power callout into the queue list
 * for later processing.
 *
 * @param[in] pPowerCallout
 * A pointer to a power callout that is to be inserted into the
 * queue list.
 */
static
VOID
IntEnlistPowerCallout(
    _In_ PWIN32POWERCALLOUT pPowerCallout)
{
    PETHREAD CurrentThread;

    /* Enlist it to the queue already */
    IntAcquirePowerCalloutLock();
    InsertTailList(&gPowerCalloutsQueueList, &pPowerCallout->Link);
    IntReleasePowerCalloutLock();

    /*
     * We have to let CSRSS process this power callout if one of the
     * following conditions is TRUE for the current calling thread:
     *
     * - The process of the calling thread is a system process;
     * - The process of the calling thread is attached;
     * - The current calling thread is not a Win32 thread.
     *
     * For the second point, we cannot process the power callout ourselves
     * as we must lock down USER exclusively for our own purpose, which requires
     * us to be in a critical section. So we do not want to fiddle with a process
     * that is attached with others.
     */
    CurrentThread = PsGetCurrentThread();
    if (PsIsSystemThread(CurrentThread) ||
        KeIsAttachedProcess() ||
        !IntIsThreadWin32Thread(CurrentThread))
    {
        /* Alert CSRSS of the presence of an enqueued power callout */
        KeSetEvent(gpPowerRequestCalloutEvent, EVENT_INCREMENT, FALSE);
        return;
    }

    /* Handle this power callout ourselves */
    IntDeployPowerCallout();
}

/* PUBLIC FUNCTIONS **********************************************************/

/* A thread of CSRSS. The power manager is no window thread and can't do any of this itself. */
VOID
NTAPI
PowerThreadMain(VOID)
{
    for (;;)
    {
        IntDeployPowerCallout();
        IntDoSpecialKeys();
        KeWaitForSingleObject(gpPowerRequestCalloutEvent, UserRequest, KernelMode, FALSE, NULL);
    }
}

/*
 * Called for everything that comes from a keyboard or a mouse. Returns TRUE if
 * the PC was asleep: then the input does nothing but wake it. Only a key or a
 * button does that, a mouse that is bumped doesn't.
 */
BOOL
UserInputWakesPc(
    _In_ BOOL IsPress)
{
    if (!gbAsleep)
        return FALSE;

    if (IsPress && (EngGetTickCount32() - gulAsleepSince > WAKE_GUARD_MSEC))
        PoSetSystemState(ES_USER_PRESENT);
    return TRUE;
}

/**
 * @brief
 * Handles the power, sleep and wake keys of a keyboard.
 *
 * @return
 * TRUE if it was one of them, so that no program gets to see it.
 */
BOOL
UserPowerKey(
    _In_ WORD wScanCode,
    _In_ BOOL bIsBreak)
{
    static WORD wHeld = 0;

    /* Keyboards have no scan codes for these, hidparser makes them up. They repeat while held. */
    if ((wScanCode == PAWSCAN_BRIGHTER) || (wScanCode == PAWSCAN_DARKER))
    {
        if (!bIsBreak)
            UserSpecialKey((wScanCode == PAWSCAN_BRIGHTER) ? PAWKEY_BRIGHTER : PAWKEY_DARKER);
        return TRUE;
    }

    /* 0x5E is power, 0x5F is sleep, 0x63 is wake */
    if ((wScanCode != 0xE05E) && (wScanCode != 0xE05F) && (wScanCode != 0xE063))
        return FALSE;

    if (bIsBreak)
    {
        wHeld = 0;
    }
    else if (wHeld != wScanCode)
    {
        /* Only the first press counts, not the repeats while it is held */
        wHeld = wScanCode;
        if (hwndSAS && (wScanCode != 0xE063))
        {
            UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_POWER,
                            (wScanCode == 0xE05E) ? LN_POWER_BUTTON : LN_POWER_SLEEP_BUTTON);
        }
    }
    return TRUE;
}

/**
 * @brief
 * Initializes the power management side of Win32 kernel-mode
 * subsystem component. This enables communication between
 * the power manager of the NT kernel and Win32k.
 *
 * @param[in] hPowerRequestEvent
 * A handle to the global power request event, provided by the
 * Winsrv module. This allows CSRSS to be notified of power callouts
 * that cannot be handled by Win32k.
 *
 * @return
 * Returns STATUS_INSUFFICIENT_RESOURCES if pool allocation for the
 * power callout lock has failed due to lack of necessary memory.
 * A failure NTSTATUS code is returned if the power request event
 * could not be referenced. Otherwise STATUS_SUCCESS is returned to
 * indicate the power management has initialized successfully.
 */
NTSTATUS
NTAPI
IntInitWin32PowerManagement(
    _In_ HANDLE hPowerRequestEvent)
{
    NTSTATUS Status;

    /* Allocate memory pool for the power callout mutex */
    gpPowerCalloutMutexLock = ExAllocatePoolZero(NonPagedPool,
                                                 sizeof(FAST_MUTEX),
                                                 USERTAG_POWER);
    if (gpPowerCalloutMutexLock == NULL)
    {
        ERR("Failed to allocate pool of memory for the power callout mutex\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Initialize the mutex and owner thread */
    ExInitializeFastMutex(gpPowerCalloutMutexLock);
    gpPowerCalloutMutexOwnerThread = NULL;

    /* Initialize the global queue list and the power callout (aka request) event object */
    InitializeListHead(&gPowerCalloutsQueueList);
    Status = ObReferenceObjectByHandle(hPowerRequestEvent,
                                       EVENT_ALL_ACCESS,
                                       *ExEventObjectType,
                                       KernelMode,
                                       (PVOID *)&gpPowerRequestCalloutEvent,
                                       NULL);
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to reference the power callout event handle (Status 0x%08lx)\n", Status);
        ExFreePoolWithTag(gpPowerCalloutMutexLock, USERTAG_POWER);
        return Status;
    }

    IntInitSpecialKeys();
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Cleanup procedure that frees all the allocated resources by
 * the power manager. It is triggered during Win32k subsystem unloading.
 */
NTSTATUS
NTAPI
IntWin32PowerManagementCleanup(VOID)
{
    PWIN32POWERCALLOUT pWin32PwrCallout;

    /* Dereference the power request event */
    ObDereferenceObject(gpPowerRequestCalloutEvent);
    gpPowerRequestCalloutEvent = NULL;

    /*
     * Free all pending power callouts. The CSR process is torn apart during
     * Win32k cleanup, so no new ones come.
     */
    while ((pWin32PwrCallout = IntGetNextPowerCallout()) != NULL)
        IntReleasePowerCallout(pWin32PwrCallout);

    /* Tear apart the power callout lock mutex */
    ExFreePoolWithTag(gpPowerCalloutMutexLock, USERTAG_POWER);
    gpPowerCalloutMutexLock = NULL;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Handles an incoming power event callout from the NT power
 * manager.
 *
 * @param[in] pWin32PwrEventParams
 * A pointer to power event parameters that is given by the
 * NT power manager of the kernel.
 *
 * @return
 * Returns STATUS_UNSUCCESSFUL if the Client/Server subsystem is
 * not running, of which power callouts cannot be handled.
 * Returns STATUS_INVALID_PARAMETER if the provided power event
 * parameters are not valid. Returns STATUS_INSUFFICIENT_RESOURCES
 * if there is a lack of memory to allocate for the power callout.
 * Otherwise it returns STATUS_SUCCESS to indicate the power callout
 * was handled successfully.
 */
NTSTATUS
NTAPI
IntHandlePowerEvent(
    _In_ PWIN32_POWEREVENT_PARAMETERS pWin32PwrEventParams)
{
    PWIN32POWERCALLOUT pWin32PwrCallout;
    NTSTATUS Status;

    /*
     * CSRSS is not running. As a consequence, the USER subsystem is neither
     * up and running as the Client/Server subsystem is responsible to fire
     * up other subsystems. Another case is that the system undergoes shutdown
     * and Win32k cleanup is currently in effect. Either way, just quit.
     */
    if (!gpepCSRSS)
    {
        TRACE("CSRSS is not running, bailing out\n");
        return STATUS_UNSUCCESSFUL;
    }

    /* Validate the power event parameters, just to be sure we have not gotten anything else */
    Status = IntValidateWin32PowerParams(pWin32PwrEventParams);
    if (!NT_SUCCESS(Status))
    {
        ERR("Could not deploy power callout, invalid Win32 power parameters!\n");
        return Status;
    }

    /* Winlogon decides what a button does. Without it the kernel has to. */
    if ((pWin32PwrEventParams->EventNumber == PsW32EventCode) && !hwndSAS)
        return STATUS_UNSUCCESSFUL;

    /* Allocate pool of memory for this power callout */
    pWin32PwrCallout = ExAllocatePoolZero(NonPagedPool,
                                          sizeof(WIN32POWERCALLOUT),
                                          USERTAG_POWER);
    if (pWin32PwrCallout == NULL)
    {
        ERR("Allocating memory for Win32 power callout failed\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* Fill the necessary power datum */
    pWin32PwrCallout->Type = POWER_CALLOUT_EVENT;
    pWin32PwrCallout->Params.EventNumber = pWin32PwrEventParams->EventNumber;
    pWin32PwrCallout->Params.Code = pWin32PwrEventParams->Code;
    pWin32PwrCallout->RefCount = 1;
    KeInitializeEvent(&pWin32PwrCallout->Done, NotificationEvent, FALSE);

    /* Enqueue this power request for later processing */
    IntEnlistPowerCallout(pWin32PwrCallout);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Handles an incoming power state callout from the NT power
 * manager, and returns when it is done.
 *
 * @param[in] pWin32PwrStateParams
 * A pointer to power state parameters that is given by the
 * NT power manager of the kernel. Only PowerStateTask counts.
 *
 * @return
 * STATUS_UNSUCCESSFUL if CSRSS isn't running, STATUS_IO_TIMEOUT if the power
 * thread is still busy. STATUS_SUCCESS otherwise.
 */
NTSTATUS
NTAPI
IntHandlePowerState(
    _In_ PWIN32_POWERSTATE_PARAMETERS pWin32PwrStateParams)
{
    PWIN32POWERCALLOUT pWin32PwrCallout;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    if (!gpepCSRSS || !gpPowerRequestCalloutEvent)
        return STATUS_UNSUCCESSFUL;

    pWin32PwrCallout = ExAllocatePoolZero(NonPagedPool,
                                          sizeof(WIN32POWERCALLOUT),
                                          USERTAG_POWER);
    if (pWin32PwrCallout == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    pWin32PwrCallout->Type = POWER_CALLOUT_STATE;
    pWin32PwrCallout->Task = pWin32PwrStateParams->PowerStateTask;
    pWin32PwrCallout->RefCount = 2;
    KeInitializeEvent(&pWin32PwrCallout->Done, NotificationEvent, FALSE);

    /* Always the power thread, so that the tasks stay in order */
    IntAcquirePowerCalloutLock();
    InsertTailList(&gPowerCalloutsQueueList, &pWin32PwrCallout->Link);
    IntReleasePowerCalloutLock();
    KeSetEvent(gpPowerRequestCalloutEvent, EVENT_INCREMENT, FALSE);

    Timeout.QuadPart = -10000LL * POWER_STATE_TIMEOUT_MSEC;
    Status = KeWaitForSingleObject(&pWin32PwrCallout->Done, Executive, KernelMode, FALSE, &Timeout);
    if (Status == STATUS_TIMEOUT)
        Status = STATUS_IO_TIMEOUT;

    IntReleasePowerCallout(pWin32PwrCallout);
    return Status;
}

/* EOF */
