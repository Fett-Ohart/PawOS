/*
 * PROJECT:     PawOS Display Driver Model
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     DxgkCbEvalAcpiMethod: a graphics driver's questions to the PC's firmware
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * Laptops keep a lot about their graphics chip in ACPI: the chip's BIOS image
 * (_ROM), its power switch and hybrid setup (_DSM), the screen's brightness
 * levels (_BCL). The ACPI driver sits as a filter on the card's stack and
 * answers IOCTL_ACPI_EVAL_METHOD for it. Written from Microsoft's public
 * documentation of DXGKCB_EVAL_ACPI_METHOD and the ACPI control codes, and
 * from the ACPI specification, appendix B (video extensions).
 */

#include "dxgkrnl_private.h"
#include <acpiioct.h>

#define NDEBUG
#include <debug.h>

#define TAG_DXGK_ACPI 'AxgD'

/* A BIOS image comes in pieces of 4 KB, a package rarely has more. */
#define DXGKP_ACPI_LIST_SIZE  (64 * 1024)

/* Waits for the answer. */
static NTSTATUS
DxgkpAcpiCall(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_ ULONG Code,
    _In_reads_bytes_(InputSize) PVOID Input,
    _In_ ULONG InputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_ ULONG OutputSize)
{
    IO_STATUS_BLOCK IoStatus;
    PDEVICE_OBJECT Top;
    NTSTATUS Status;
    KEVENT Event;
    PIRP Irp;

    PAGED_CODE();

    Top = Adapter->LowerDeviceObject;
    if (Top == NULL)
        return STATUS_DEVICE_NOT_READY;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoStatus.Status = STATUS_NOT_SUPPORTED;
    Irp = IoBuildDeviceIoControlRequest(Code, Top, Input, InputSize, Output, OutputSize,
                                        FALSE, &Event, &IoStatus);
    if (Irp == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = IoCallDriver(Top, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }
    return Status;
}

/*
 * Finds the full ACPI name of the card's output whose _ADR has the same low
 * 16 bits as the miniport's number for it.
 */
static NTSTATUS
DxgkpAcpiFindChild(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_ ULONG DeviceUid,
    _Out_writes_z_(NameSize) PCHAR Name,
    _In_ ULONG NameSize)
{
    ACPI_ENUM_CHILDREN_INPUT_BUFFER Request = { 0 };
    PACPI_ENUM_CHILDREN_OUTPUT_BUFFER List;
    PACPI_EVAL_INPUT_BUFFER_EX Query;
    PACPI_ENUM_CHILD Child;
    PUCHAR End;
    NTSTATUS Status;
    ULONG Index;

    PAGED_CODE();

    List = ExAllocatePoolWithTag(PagedPool, DXGKP_ACPI_LIST_SIZE, TAG_DXGK_ACPI);
    Query = ExAllocatePoolWithTag(PagedPool, sizeof(*Query), TAG_DXGK_ACPI);
    if (List == NULL || Query == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }

    Request.Signature = ACPI_ENUM_CHILDREN_INPUT_BUFFER_SIGNATURE;
    Request.Flags = ENUM_CHILDREN_IMMEDIATE_ONLY;
    Status = DxgkpAcpiCall(Adapter, IOCTL_ACPI_ENUM_CHILDREN, &Request, sizeof(Request),
                           List, DXGKP_ACPI_LIST_SIZE);
    if (Status == STATUS_BUFFER_OVERFLOW)
        Status = STATUS_BUFFER_TOO_SMALL;
    if (!NT_SUCCESS(Status))
        goto Done;

    Status = STATUS_OBJECT_NAME_NOT_FOUND;
    End = (PUCHAR)List + DXGKP_ACPI_LIST_SIZE;
    Child = (PACPI_ENUM_CHILD)List->Children;
    for (Index = 0; Index < List->NumberOfChildren; Index++)
    {
        /* Room for a 64-bit number, which this kind of question answers with. */
        union
        {
            ACPI_EVAL_OUTPUT_BUFFER Buffer;
            ULONG64 Room[4];
        } Answer;
        ULONG Length;

        if ((PUCHAR)Child->Name > End || Child->NameLength == 0 ||
            Child->NameLength > (ULONG)(End - (PUCHAR)Child->Name))
        {
            break;
        }
        Length = Child->NameLength - 1;

        /* The list starts with the card itself and holds its methods as well;
         * only a device with an address has the answer. */
        if (Index != 0 && Length + sizeof("._ADR") <= sizeof(Query->MethodName) && Length < NameSize)
        {
            RtlZeroMemory(Query, sizeof(*Query));
            Query->Signature = ACPI_EVAL_INPUT_BUFFER_SIGNATURE_EX;
            RtlCopyMemory(Query->MethodName, Child->Name, Length);
            RtlCopyMemory(Query->MethodName + Length, "._ADR", sizeof("._ADR"));

            RtlZeroMemory(&Answer, sizeof(Answer));
            if (NT_SUCCESS(DxgkpAcpiCall(Adapter, IOCTL_ACPI_EVAL_METHOD_EX, Query, sizeof(*Query),
                                         &Answer, sizeof(Answer))) &&
                Answer.Buffer.Count != 0 &&
                Answer.Buffer.Argument[0].Type == ACPI_METHOD_ARGUMENT_INTEGER &&
                (Answer.Buffer.Argument[0].Argument & 0xFFFF) == (DeviceUid & 0xFFFF))
            {
                RtlCopyMemory(Name, Child->Name, Length);
                Name[Length] = ANSI_NULL;
                Status = STATUS_SUCCESS;
                break;
            }
        }
        Child = (PACPI_ENUM_CHILD)((PUCHAR)Child->Name + Child->NameLength);
    }

Done:
    if (Query != NULL)
        ExFreePoolWithTag(Query, TAG_DXGK_ACPI);
    if (List != NULL)
        ExFreePoolWithTag(List, TAG_DXGK_ACPI);
    return Status;
}

/*
 * Questions by full name are answered with 64-bit numbers, but the miniport
 * asked the short way and expects 32 bits: closes the gaps in place.
 */
static VOID
DxgkpAcpiNarrowAnswer(
    _Inout_ PACPI_EVAL_OUTPUT_BUFFER Answer,
    _In_ ULONG Size)
{
    PUCHAR End, From, To;
    ULONG Index;

    if (Size < (ULONG)FIELD_OFFSET(ACPI_EVAL_OUTPUT_BUFFER, Argument))
        return;

    End = (PUCHAR)Answer + min(Size, Answer->Length);
    From = To = (PUCHAR)Answer->Argument;
    for (Index = 0; Index < Answer->Count; Index++)
    {
        PACPI_METHOD_ARGUMENT Argument = (PACPI_METHOD_ARGUMENT)From;
        ULONG Length;

        if (From + FIELD_OFFSET(ACPI_METHOD_ARGUMENT, Data) > End)
            break;
        Length = ACPI_METHOD_ARGUMENT_LENGTH((ULONG)Argument->DataLength);
        if (Length > (ULONG)(End - From))
            break;

        From += Length;
        if (Argument->Type == ACPI_METHOD_ARGUMENT_INTEGER && Argument->DataLength == sizeof(ULONG64))
        {
            Argument->DataLength = sizeof(ULONG);
            Length = ACPI_METHOD_ARGUMENT_LENGTH(sizeof(ULONG));
        }
        RtlMoveMemory(To, Argument, Length);
        To += Length;
    }
    Answer->Length = (ULONG)(To - (PUCHAR)Answer);
}

/* The miniport asked one of the card's outputs. */
static NTSTATUS
DxgkpAcpiEvalChild(
    _In_ PDXGKRNL_ADAPTER Adapter,
    _In_ ULONG DeviceUid,
    _In_reads_bytes_(InputSize) PACPI_EVAL_INPUT_BUFFER_COMPLEX Input,
    _In_ ULONG InputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_ ULONG OutputSize)
{
    const ULONG Head = FIELD_OFFSET(ACPI_EVAL_INPUT_BUFFER_COMPLEX, Argument);
    const ULONG LongHead = FIELD_OFFSET(ACPI_EVAL_INPUT_BUFFER_COMPLEX_EX, Argument);
    PACPI_EVAL_INPUT_BUFFER_COMPLEX_EX Question;
    ULONG Arguments = 0, Length, AnswerSize;
    PACPI_EVAL_OUTPUT_BUFFER Answer = NULL;
    NTSTATUS Status;

    PAGED_CODE();

    if (Input->Signature == ACPI_EVAL_INPUT_BUFFER_COMPLEX_SIGNATURE && InputSize > Head)
        Arguments = InputSize - Head;
    else if (Input->Signature != ACPI_EVAL_INPUT_BUFFER_COMPLEX_SIGNATURE &&
             Input->Signature != ACPI_EVAL_INPUT_BUFFER_SIGNATURE)
        return STATUS_NOT_SUPPORTED;
    if (Arguments > DXGKP_ACPI_LIST_SIZE || OutputSize > MAXULONG / 4)
        return STATUS_INVALID_PARAMETER;

    /* Twice the room, for the wider numbers. */
    AnswerSize = OutputSize != 0 ? OutputSize * 2 + sizeof(ULONG64) : 0;
    Question = ExAllocatePoolWithTag(PagedPool, LongHead + Arguments, TAG_DXGK_ACPI);
    if (AnswerSize != 0)
        Answer = ExAllocatePoolWithTag(PagedPool, AnswerSize, TAG_DXGK_ACPI);
    if (Question == NULL || (AnswerSize != 0 && Answer == NULL))
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }
    RtlZeroMemory(Question, LongHead + Arguments);
    if (Answer != NULL)
        RtlZeroMemory(Answer, AnswerSize);

    Status = DxgkpAcpiFindChild(Adapter, DeviceUid, Question->MethodName,
                                sizeof(Question->MethodName) - sizeof(".XXXX"));
    if (!NT_SUCCESS(Status))
        goto Done;

    Length = (ULONG)strlen(Question->MethodName);
    Question->MethodName[Length++] = '.';
    RtlCopyMemory(Question->MethodName + Length, Input->MethodName, sizeof(Input->MethodName));
    Question->Signature = ACPI_EVAL_INPUT_BUFFER_COMPLEX_SIGNATURE_EX;
    if (Arguments != 0)
    {
        Question->Size = Input->Size;
        Question->ArgumentCount = Input->ArgumentCount;
        RtlCopyMemory(Question->Argument, Input->Argument, Arguments);
    }
    else if (Input->Signature == ACPI_EVAL_INPUT_BUFFER_COMPLEX_SIGNATURE)
    {
        Question->ArgumentCount = 0;
    }

    Status = DxgkpAcpiCall(Adapter, IOCTL_ACPI_EVAL_METHOD_EX, Question, LongHead + Arguments,
                           Answer, AnswerSize);
    if (NT_SUCCESS(Status) && Answer != NULL)
    {
        DxgkpAcpiNarrowAnswer(Answer, AnswerSize);
        if (Answer->Length > OutputSize)
            Status = STATUS_BUFFER_OVERFLOW;
    }
    if ((NT_SUCCESS(Status) || Status == STATUS_BUFFER_OVERFLOW) && Answer != NULL)
        RtlCopyMemory(Output, Answer, min(OutputSize, Answer->Length));

Done:
    if (Answer != NULL)
        ExFreePoolWithTag(Answer, TAG_DXGK_ACPI);
    if (Question != NULL)
        ExFreePoolWithTag(Question, TAG_DXGK_ACPI);
    return Status;
}

NTSTATUS
APIENTRY
DxgkCbEvalAcpiMethod(
    _In_ HANDLE DeviceHandle,
    _In_ ULONG DeviceUid,
    _In_reads_bytes_(AcpiInputSize) PACPI_EVAL_INPUT_BUFFER_COMPLEX AcpiInputBuffer,
    _In_ ULONG AcpiInputSize,
    _Out_writes_bytes_opt_(AcpiOutputSize) PVOID AcpiOutputBuffer,
    _In_ ULONG AcpiOutputSize)
{
    PDXGKRNL_ADAPTER Adapter = DxgkpHandleToAdapter(DeviceHandle);
    ULONG Code = IOCTL_ACPI_EVAL_METHOD;
    NTSTATUS Status;
    ULONG Name;

    PAGED_CODE();

    if (Adapter == NULL || AcpiInputBuffer == NULL || AcpiInputSize < sizeof(ACPI_EVAL_INPUT_BUFFER))
        return STATUS_INVALID_PARAMETER;
    if (AcpiOutputBuffer == NULL)
        AcpiOutputSize = 0;

    switch (AcpiInputBuffer->Signature)
    {
        case ACPI_EVAL_INPUT_BUFFER_SIGNATURE:
        case ACPI_EVAL_INPUT_BUFFER_SIMPLE_INTEGER_SIGNATURE:
        case ACPI_EVAL_INPUT_BUFFER_SIMPLE_STRING_SIGNATURE:
        case ACPI_EVAL_INPUT_BUFFER_COMPLEX_SIGNATURE:
            break;

        case ACPI_EVAL_INPUT_BUFFER_SIGNATURE_EX:
        case ACPI_EVAL_INPUT_BUFFER_SIMPLE_INTEGER_SIGNATURE_EX:
        case ACPI_EVAL_INPUT_BUFFER_SIMPLE_STRING_SIGNATURE_EX:
        case ACPI_EVAL_INPUT_BUFFER_COMPLEX_SIGNATURE_EX:
            Code = IOCTL_ACPI_EVAL_METHOD_EX;
            break;

        default:
            /* DXGK_ACPI_PASS_ARGS_TO_CHILDREN: documented to be a
             * complex question, and to come back marked as one. */
            AcpiInputBuffer->Signature = ACPI_EVAL_INPUT_BUFFER_COMPLEX_SIGNATURE;
            break;
    }

    Name = AcpiInputBuffer->MethodNameAsUlong;
    if (DeviceUid == DISPLAY_ADAPTER_HW_ID || Code == IOCTL_ACPI_EVAL_METHOD_EX)
    {
        Status = DxgkpAcpiCall(Adapter, Code, AcpiInputBuffer, AcpiInputSize,
                               AcpiOutputBuffer, AcpiOutputSize);
    }
    else
    {
        Status = DxgkpAcpiEvalChild(Adapter, DeviceUid, AcpiInputBuffer, AcpiInputSize,
                                    AcpiOutputBuffer, AcpiOutputSize);
    }

    DXGKRNL_TRACE("DxgkCbEvalAcpiMethod: %.4s on 0x%lx: 0x%08lx\n", (PCHAR)&Name, DeviceUid, Status);
    return Status;
}
