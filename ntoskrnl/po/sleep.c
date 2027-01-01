/*
 * PROJECT:     PawOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sleep
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * This is the sleep every PC can do: the programs stand still, the picture is
 * dark, what was to be written is on the drive, and the processors rest in the
 * deepest state they have. The devices keep their power, so none of them has
 * to be started again. It is what ACPI calls S1, and we report it as that.
 *
 * Order matters. The programs hear of it first, while they can still do
 * something. Then they stand still, and only then the picture goes dark, or
 * somebody would paint over the darkness. CSRSS is never stopped: it reads the
 * keyboard and the mouse, and they wake us.
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

#define TAG_SLEEP 'lSoP'

/* Programs can start others while we go through the list. This many rounds are enough. */
#define MAX_FREEZE_ROUNDS 4

typedef struct _POP_FROZEN_LIST
{
    ULONG Count;
    ULONG Capacity;
    PEPROCESS Process[ANYSIZE_ARRAY];
} POP_FROZEN_LIST, *PPOP_FROZEN_LIST;

PKWIN32_POWERSTATE_CALLOUT PopStateCallout;
extern PEPROCESS ExpDefaultErrorPortProcess;

/* One sleep at a time */
static LONG PopSleepBusy;
static volatile LONG PopAsleep;
static KEVENT PopWakeEvent;
static KEVENT PopSleepDoneEvent;
static NTSTATUS PopSleepStatus;
static ULONGLONG PopAsleepSince;

/* A press this soon after falling asleep is still the one that asked for it */
#define WAKE_GUARD_TIME (1 * 1000 * 10000ULL)

/* A lid closed no longer ago than this is why we go to sleep */
#define LID_REASON_TIME (15 * 1000 * 10000ULL)

/* A shut lid keeps the PC asleep: in a bag the screen presses on the keys */
static volatile BOOLEAN PopLidHolds;
static volatile BOOLEAN PopLidShut;
static ULONGLONG PopLidShutSince;

/* PRIVATE FUNCTIONS *********************************************************/

CODE_SEG("INIT")
VOID
NTAPI
PopInitSleep(VOID)
{
    KeInitializeEvent(&PopWakeEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&PopSleepDoneEvent, NotificationEvent, TRUE);
    PopCapabilities.SystemS1 = TRUE;
}

/*
 * Up to DISPATCH_LEVEL. Tells if we were asleep, so that a press that woke us
 * does nothing else. The power button always wakes the PC, a key only if the
 * lid isn't shut.
 */
BOOLEAN
NTAPI
PopWakeUp(
    _In_ BOOLEAN PowerButton)
{
    if (!PopAsleep)
        return FALSE;

    if ((PowerButton || !PopLidHolds) &&
        (KeQueryInterruptTime() - PopAsleepSince > WAKE_GUARD_TIME))
    {
        KeSetEvent(&PopWakeEvent, IO_NO_INCREMENT, FALSE);
    }
    return TRUE;
}

/* The lid was opened or closed. Opening it wakes the PC, also if it is only on its way to sleep. */
VOID
NTAPI
PopLidMoved(
    _In_ BOOLEAN Shut)
{
    PopLidShut = Shut;
    if (Shut)
    {
        PopLidShutSince = KeQueryInterruptTime();
        if (PopSleepBusy)
            PopLidHolds = TRUE;
    }
    else
    {
        PopLidHolds = FALSE;
        KeSetEvent(&PopWakeEvent, IO_NO_INCREMENT, FALSE);
    }
}

static
NTSTATUS
PopTellWin32k(
    _In_ POWERSTATETASK Task)
{
    WIN32_POWERSTATE_PARAMETERS Parameters;

    if (PopStateCallout == NULL)
        return STATUS_UNSUCCESSFUL;

    RtlZeroMemory(&Parameters, sizeof(Parameters));
    Parameters.SystemAction = PowerActionSleep;
    Parameters.MinSystemState = PowerSystemSleeping1;
    Parameters.PowerStateTask = Task;
    return PopStateCallout(&Parameters);
}

static
BOOLEAN
PopIsFrozen(
    _In_ PPOP_FROZEN_LIST List,
    _In_ PEPROCESS Process)
{
    ULONG i;

    for (i = 0; i < List->Count; i++)
    {
        if (List->Process[i] == Process)
            return TRUE;
    }
    return FALSE;
}

static
PPOP_FROZEN_LIST
PopFreezePrograms(VOID)
{
    PPOP_FROZEN_LIST List;
    PEPROCESS Process;
    ULONG Capacity = 64, Round;
    BOOLEAN More = TRUE;

    PAGED_CODE();

    /* Room for twice as many as there are now */
    for (Process = PsGetNextProcess(NULL); Process; Process = PsGetNextProcess(Process))
        Capacity += 2;

    List = ExAllocatePoolWithTag(PagedPool,
                                 FIELD_OFFSET(POP_FROZEN_LIST, Process[Capacity]),
                                 TAG_SLEEP);
    if (List == NULL)
        return NULL;
    List->Count = 0;
    List->Capacity = Capacity;

    for (Round = 0; More && (Round < MAX_FREEZE_ROUNDS); Round++)
    {
        More = FALSE;
        for (Process = PsGetNextProcess(NULL); Process; Process = PsGetNextProcess(Process))
        {
            if ((Process == PsInitialSystemProcess) ||
                (Process == PsIdleProcess) ||
                (Process == ExpDefaultErrorPortProcess) ||
                (List->Count == List->Capacity) ||
                PopIsFrozen(List, Process) ||
                !NT_SUCCESS(PsSuspendProcess(Process)))
            {
                continue;
            }

            ObReferenceObject(Process);
            List->Process[List->Count++] = Process;
            More = TRUE;
        }
    }

    return List;
}

static
VOID
PopThawPrograms(
    _In_ PPOP_FROZEN_LIST List)
{
    PAGED_CODE();

    /* The system's own programs were started first, and go first */
    for (ULONG i = 0; i < List->Count; i++)
    {
        PsResumeProcess(List->Process[i]);
        ObDereferenceObject(List->Process[i]);
    }
    ExFreePoolWithTag(List, TAG_SLEEP);
}

static KSTART_ROUTINE PopSleepThread;
static
VOID
NTAPI
PopSleepThread(
    _In_ PVOID Context)
{
    PPOP_FROZEN_LIST Frozen;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Context);

    /* Tell the programs, and lock the PC if its user wants that */
    Status = PopTellWin32k(PowerState_SuspendApps);
    if (!NT_SUCCESS(Status))
        DPRINT1("Not every program could be told about the sleep: 0x%08lx\n", Status);

    Frozen = PopFreezePrograms();
    if (Frozen == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto TellPrograms;
    }

    PopAsleepSince = KeQueryInterruptTime();
    InterlockedExchange(&PopAsleep, TRUE);

    Status = PopTellWin32k(PowerState_BlockInput);
    if (NT_SUCCESS(Status))
    {
        /* If the battery runs out, nothing is lost that was saved */
        PopFlushVolumes(FALSE);

        DPRINT1("Asleep, %lu programs stand still\n", Frozen->Count);
        PopAsleepSince = KeQueryInterruptTime();
        KeWaitForSingleObject(&PopWakeEvent, Executive, KernelMode, FALSE, NULL);
        DPRINT1("Awake\n");
    }
    else
    {
        /* Without the keyboard nobody could wake us */
        DPRINT1("No sleep, the picture stays on: 0x%08lx\n", Status);
    }

    InterlockedExchange(&PopAsleep, FALSE);
    PopTellWin32k(PowerState_UnblockInput);
    PopThawPrograms(Frozen);

TellPrograms:
    PopTellWin32k(PowerState_ResumeApps);

    PopSleepStatus = Status;
    InterlockedExchange(&PopSleepBusy, FALSE);
    KeSetEvent(&PopSleepDoneEvent, IO_NO_INCREMENT, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* Goes to sleep. If Wait is set, it returns after waking up. */
NTSTATUS
NTAPI
PopSleep(
    _In_ BOOLEAN Wait)
{
    HANDLE ThreadHandle;
    NTSTATUS Status;

    PAGED_CODE();

    /* Nothing of the window system, nobody to wake us */
    if ((PopStateCallout == NULL) || (ExpDefaultErrorPortProcess == NULL))
        return STATUS_NOT_SUPPORTED;

    if (InterlockedExchange(&PopSleepBusy, TRUE))
        return STATUS_DEVICE_BUSY;

    KeClearEvent(&PopSleepDoneEvent);
    KeClearEvent(&PopWakeEvent);
    PopLidHolds = PopLidShut && (KeQueryInterruptTime() - PopLidShutSince < LID_REASON_TIME);

    /* Not in the caller's thread: its program stands still too */
    Status = PsCreateSystemThread(&ThreadHandle,
                                  THREAD_ALL_ACCESS,
                                  NULL,
                                  NULL,
                                  NULL,
                                  PopSleepThread,
                                  NULL);
    if (!NT_SUCCESS(Status))
    {
        InterlockedExchange(&PopSleepBusy, FALSE);
        KeSetEvent(&PopSleepDoneEvent, IO_NO_INCREMENT, FALSE);
        return Status;
    }
    ZwClose(ThreadHandle);

    if (Wait)
    {
        KeWaitForSingleObject(&PopSleepDoneEvent, Executive, KernelMode, FALSE, NULL);
        Status = PopSleepStatus;
    }
    return Status;
}

/* EOF */
