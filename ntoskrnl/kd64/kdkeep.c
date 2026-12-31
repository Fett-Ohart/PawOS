/*
 * PROJECT:     PawOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The log that is still there after a crash
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Off unless CrashControl\KeepLog is 1 when the system starts. No debugger and no start option is
 * needed. What the system and its drivers print goes to %SystemRoot%\PawOS-log.txt; the log of the
 * start before is kept as PawOS-log-before.txt. Right before a blue screen, the reason and who
 * called whom are added, and the system waits up to two seconds for them to reach the drive.
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

#define KEEPLOG_RING_SIZE   (1024 * 1024)
#define KEEPLOG_CHUNK       (16 * 1024)
#define KEEPLOG_MAX_FILE    (32 * 1024 * 1024)

ULONG KdKeepLog;

static PCHAR KdpKeepBuffer;
static PKTHREAD KdpKeepThread;
static ULONG64 KdpKeepWritten;          /* how much of the log is safely on the drive */
static ULONG KdpKeepFileSize;
static LONG KdpKeepLastWords;

/* FUNCTIONS *****************************************************************/

static
VOID
KdpKeepPrint(
    _In_ PCSTR Format,
    ...)
{
    CHAR Text[320];
    STRING String;
    va_list Args;
    int Length;

    va_start(Args, Format);
    Length = _vsnprintf(Text, sizeof(Text), Format, Args);
    va_end(Args);
    if (Length < 0 || Length > (int)sizeof(Text))
        Length = sizeof(Text);

    String.Buffer = Text;
    String.Length = String.MaximumLength = (USHORT)Length;
    KdLogDbgPrint(&String);
}

static UNICODE_STRING KdpKeepName = RTL_CONSTANT_STRING(L"\\SystemRoot\\PawOS-log.txt");

/* Before a new file starts, the one that is there gets its second name */
static
VOID
KdpKeepRename(VOID)
{
    static const WCHAR Before[] = L"PawOS-log-before.txt";
    UCHAR Buffer[sizeof(FILE_RENAME_INFORMATION) + sizeof(Before)];
    PFILE_RENAME_INFORMATION Rename = (PFILE_RENAME_INFORMATION)Buffer;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    HANDLE Handle;

    InitializeObjectAttributes(&ObjectAttributes, &KdpKeepName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    Status = ZwOpenFile(&Handle,
                        DELETE | SYNCHRONIZE,
                        &ObjectAttributes,
                        &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(Buffer, sizeof(Buffer));
        Rename->ReplaceIfExists = TRUE;
        Rename->RootDirectory = NULL;
        Rename->FileNameLength = sizeof(Before) - sizeof(WCHAR);
        RtlCopyMemory(Rename->FileName, Before, Rename->FileNameLength);
        Status = ZwSetInformationFile(Handle, &Iosb, Rename, sizeof(Buffer), FileRenameInformation);
        ZwClose(Handle);
        if (!NT_SUCCESS(Status))
            KdpKeepPrint("*** The log of the last start couldn't be kept: 0x%08lx\n", Status);
    }

    KdpKeepFileSize = 0;
}

/* The file is only open while something is written, so that others can read and copy it.
 * If somebody holds on to it just then, the next try gets everything that is missing. */
static
NTSTATUS
KdpKeepWrite(
    _In_ PVOID Buffer,
    _In_ ULONG Length)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    LARGE_INTEGER Offset;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    HANDLE Handle;

    InitializeObjectAttributes(&ObjectAttributes, &KdpKeepName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateFile(&Handle,
                          FILE_WRITE_DATA | SYNCHRONIZE,
                          &ObjectAttributes,
                          &Iosb,
                          NULL,
                          FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                          KdpKeepFileSize ? FILE_OPEN_IF : FILE_OVERWRITE_IF,
                          FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_SEQUENTIAL_ONLY,
                          NULL,
                          0);
    if (!NT_SUCCESS(Status))
        return Status;

    Offset.QuadPart = KdpKeepFileSize;
    Status = ZwWriteFile(Handle, NULL, NULL, NULL, &Iosb, Buffer, Length, &Offset, NULL);
    if (NT_SUCCESS(Status))
        Status = ZwFlushBuffersFile(Handle, &Iosb);
    ZwClose(Handle);
    return Status;
}

static
VOID
NTAPI
KdpKeepLogThread(
    _In_ PVOID Context)
{
    LARGE_INTEGER Delay;
    ULONG64 Position = 0, Start, Lost;
    PCHAR Chunk = Context;
    ULONG Length, i;

    KdpKeepThread = KeGetCurrentThread();

    /* The drive is checked early in the start, and nobody may have a file open then. The first
     * paging file is made right after that. Without one, half a minute has to do. */
    Delay.QuadPart = -250 * 10000LL;
    for (i = 0; i < 120 && MmNumberOfPagingFiles == 0; i++)
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);

    KdpKeepRename();
    while (TRUE)
    {
        Start = Position;
        Length = KdpReadDbgPrintLog(&Position, Chunk, KEEPLOG_CHUNK, &Lost);
        if (Length != 0)
        {
            if (NT_SUCCESS(KdpKeepWrite(Chunk, Length)))
            {
                KdpKeepFileSize += Length;
                KdpKeepWritten = Position;
                if (KdpKeepFileSize >= KEEPLOG_MAX_FILE)
                    KdpKeepRename();
                if (Length == KEEPLOG_CHUNK)
                    continue;
            }
            else
            {
                Position = Start;
            }
        }
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    }
}

/* Called once memory and threads work, long before there are drives */
VOID
NTAPI
KdKeepLogInit(VOID)
{
    HANDLE ThreadHandle;
    PVOID Chunk;

    if (!KdKeepLog)
        return;

    /* Room for everything that is said before the drive can be written to */
    KdpKeepBuffer = ExAllocatePoolZero(NonPagedPool, KEEPLOG_RING_SIZE, TAG_KDBG);
    Chunk = ExAllocatePoolZero(NonPagedPool, KEEPLOG_CHUNK, TAG_KDBG);
    if (!KdpKeepBuffer || !Chunk)
    {
        if (KdpKeepBuffer) ExFreePoolWithTag(KdpKeepBuffer, TAG_KDBG);
        if (Chunk) ExFreePoolWithTag(Chunk, TAG_KDBG);
        KdKeepLog = 0;
        return;
    }
    KdpGrowDbgPrintLog(KdpKeepBuffer, KEEPLOG_RING_SIZE);

    if (NT_SUCCESS(PsCreateSystemThread(&ThreadHandle, THREAD_ALL_ACCESS, NULL, NULL, NULL, KdpKeepLogThread, Chunk)))
    {
        KPRIORITY Priority = LOW_REALTIME_PRIORITY;
        ZwSetInformationThread(ThreadHandle, ThreadPriority, &Priority, sizeof(Priority));
        ZwClose(ThreadHandle);
    }
    else
    {
        ExFreePoolWithTag(Chunk, TAG_KDBG);
        KdKeepLog = 0;
    }
}

/* A blue screen is next. The other processors still run, so the thread above may get this onto the drive. */
VOID
NTAPI
KdKeepLogLastWords(
    _In_ PCSTR Driver,
    _In_opt_ PKTRAP_FRAME TrapFrame)
{
    PVOID Frames[32];
    PLDR_DATA_TABLE_ENTRY LdrEntry;
    BOOLEAN InKernel;
    PVOID Base;
    ULONG Count, i;
    ULONG64 End;
    LARGE_INTEGER Delay;
    KIRQL Irql = KeGetCurrentIrql();
    BOOLEAN Enabled;

    if (!KdKeepLog || InterlockedExchange(&KdpKeepLastWords, 1))
        return;

    KdpKeepPrint("\n*** BLUE SCREEN 0x%08lx (0x%p, 0x%p, 0x%p, 0x%p)\n",
                 (ULONG)KiBugCheckData[0],
                 (PVOID)KiBugCheckData[1],
                 (PVOID)KiBugCheckData[2],
                 (PVOID)KiBugCheckData[3],
                 (PVOID)KiBugCheckData[4]);
    KdpKeepPrint("*** In: %s, process %.16s, IRQL %u, processor %u\n",
                 Driver[0] ? Driver : "(not known)",
                 PsGetCurrentProcess()->ImageFileName,
                 (ULONG)Irql,
                 (ULONG)KeGetCurrentProcessorNumber());

    if (TrapFrame)
    {
        Base = KiPcToFileHeader((PVOID)KeGetTrapFramePc(TrapFrame), &LdrEntry, FALSE, &InKernel);
        if (Base)
            KdpKeepPrint("*** At: %wZ+0x%Ix\n", &LdrEntry->BaseDllName, KeGetTrapFramePc(TrapFrame) - (ULONG_PTR)Base);
        else
            KdpKeepPrint("*** At: 0x%p\n", (PVOID)KeGetTrapFramePc(TrapFrame));
    }

    /* Unwinding reads the unwind tables of the drivers, which may be on the drive */
    if (Irql < DISPATCH_LEVEL)
    {
        Count = RtlWalkFrameChain(Frames, RTL_NUMBER_OF(Frames), 0);
        for (i = 0; i < Count; i++)
        {
            Base = KiPcToFileHeader(Frames[i], &LdrEntry, FALSE, &InKernel);
            if (Base)
                KdpKeepPrint("    %wZ+0x%Ix\n", &LdrEntry->BaseDllName, (ULONG_PTR)Frames[i] - (ULONG_PTR)Base);
        }
    }

    /* Nobody can write for us in these cases */
    Enabled = KeDisableInterrupts();
    KeRestoreInterrupts(Enabled);
    if (Irql > DISPATCH_LEVEL || !Enabled || KeGetCurrentThread() == KdpKeepThread ||
        (Irql == DISPATCH_LEVEL && KeNumberProcessors == 1))
    {
        return;
    }

    End = KdpGetDbgPrintLogEnd();
    Delay.QuadPart = -20 * 10000LL;
    for (i = 0; i < 100 && KdpKeepWritten < End; i++)
    {
        if (Irql < DISPATCH_LEVEL)
            KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        else
            KeStallExecutionProcessor(20 * 1000);
    }
}

/* EOF */
